#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

// Atomic file replacement. Bytes go to a unique sibling temp file, which is flushed and checked by postCheck, then
// moved over the destination. A reader observes either the old contents or the new ones, never a partial file.
namespace nola::fs
{
struct WriteOpts
{
    bool durable = true;    // FlushFileBuffers before the move, MOVEFILE_WRITE_THROUGH on the move
    bool replace = true;    // allow overwriting an existing destination
    bool createDirs = true; // create missing parent directories first
    // readback check of the temp file, run before the move so a failure leaves the destination untouched
    bool (*postCheck)(const std::wstring &path, std::span<const uint8_t> expected) = nullptr;
    unsigned long *lastErr = nullptr; // optional Win32 error out; set to 0 on success
};

namespace detail
{
inline constexpr uint64_t kFnvOffset = 1469598103934665603ull;
inline constexpr uint64_t kFnvPrime = 1099511628211ull;
inline constexpr int kMoveAttempts = 6;

inline std::atomic<uint64_t> &tmp_seq()
{
    static std::atomic<uint64_t> s{0};
    return s;
}

inline std::wstring make_tmp_path(const std::wstring &dst)
{
    const std::wstring suffix = L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                                std::to_wstring(GetCurrentThreadId()) + L"." +
                                std::to_wstring(tmp_seq().fetch_add(1, std::memory_order_relaxed)) + L".tmp";
    return dst + suffix;
}

inline bool fail(unsigned long *out, unsigned long code)
{
    if (out)
        *out = code ? code : ERROR_GEN_FAILURE;
    return false;
}

inline bool is_transient(DWORD err)
{
    return err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION;
}

inline uint64_t fnv64_update(uint64_t h, std::span<const uint8_t> data)
{
    for (uint8_t b : data)
    {
        h ^= b;
        h *= kFnvPrime;
    }
    return h;
}
} // namespace detail

inline uint64_t fnv64(std::span<const uint8_t> data)
{
    return detail::fnv64_update(detail::kFnvOffset, data);
}

// Reads `path` back in fixed-size chunks and accepts it only if the length and FNV-1a 64 hash match `expected`.
inline bool verify_fnv64_readback(const std::wstring &path, std::span<const uint8_t> expected)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz{};
    bool ok = GetFileSizeEx(h, &sz) && sz.QuadPart >= 0 && static_cast<uint64_t>(sz.QuadPart) == expected.size();
    std::array<uint8_t, 64 * 1024> buf;
    uint64_t hash = detail::kFnvOffset;
    uint64_t got = 0;
    while (ok)
    {
        DWORD r = 0;
        if (!ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &r, nullptr))
        {
            ok = false;
            break;
        }
        if (r == 0)
            break;
        got += r;
        hash = detail::fnv64_update(hash, std::span<const uint8_t>(buf.data(), r));
    }
    CloseHandle(h);
    return ok && got == expected.size() && hash == fnv64(expected);
}

inline bool write_atomic(const std::wstring &dst, std::span<const uint8_t> bytes, WriteOpts opts = {})
{
    if (opts.lastErr)
        *opts.lastErr = 0;
    if (dst.empty())
        return detail::fail(opts.lastErr, ERROR_INVALID_PARAMETER);
    if (opts.createDirs)
    {
        const auto parent = std::filesystem::path(dst).parent_path();
        std::error_code ec;
        if (!parent.empty())
        {
            std::filesystem::create_directories(parent, ec);
            if (ec)
                return detail::fail(opts.lastErr, static_cast<unsigned long>(ec.value()));
        }
    }

    const std::wstring tmp = detail::make_tmp_path(dst);
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return detail::fail(opts.lastErr, GetLastError());

    constexpr size_t kChunk = size_t{16} << 20;
    size_t off = 0;
    while (off < bytes.size())
    {
        size_t n = bytes.size() - off;
        if (n > kChunk)
            n = kChunk;
        DWORD put = 0;
        const BOOL wrote = WriteFile(h, bytes.data() + off, static_cast<DWORD>(n), &put, nullptr);
        if (!wrote || put == 0)
        {
            const DWORD err = wrote ? ERROR_WRITE_FAULT : GetLastError();
            CloseHandle(h);
            DeleteFileW(tmp.c_str());
            return detail::fail(opts.lastErr, err);
        }
        off += put;
    }
    if (opts.durable && !FlushFileBuffers(h))
    {
        const DWORD err = GetLastError();
        CloseHandle(h);
        DeleteFileW(tmp.c_str());
        return detail::fail(opts.lastErr, err);
    }
    CloseHandle(h);
    if (opts.postCheck && !opts.postCheck(tmp, bytes))
    {
        DeleteFileW(tmp.c_str());
        return detail::fail(opts.lastErr, ERROR_INVALID_DATA);
    }

    const DWORD moveFlags =
        (opts.replace ? MOVEFILE_REPLACE_EXISTING : 0) | (opts.durable ? MOVEFILE_WRITE_THROUGH : 0);
    DWORD mvErr = ERROR_GEN_FAILURE;
    bool moved = false;
    for (int attempt = 0; attempt < detail::kMoveAttempts && !moved; ++attempt)
    {
        if (MoveFileExW(tmp.c_str(), dst.c_str(), moveFlags))
        {
            moved = true;
            break;
        }
        mvErr = GetLastError();
        if (!detail::is_transient(mvErr))
            break;
        // ReplaceFileW can swap a target that a plain move cannot, but it needs the destination to exist.
        // Its error is not reported: mvErr stays the original move failure.
        if (opts.replace &&
            ReplaceFileW(dst.c_str(), tmp.c_str(), nullptr,
                         REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr, nullptr))
        {
            moved = true;
            break;
        }
        if (attempt + 1 < detail::kMoveAttempts)
            Sleep(attempt < 3 ? 2 : 5);
    }
    if (!moved)
    {
        DeleteFileW(tmp.c_str());
        return detail::fail(opts.lastErr, mvErr);
    }
    return true;
}

inline bool write_atomic(const std::filesystem::path &dst, std::span<const uint8_t> bytes, WriteOpts opts = {})
{
    return write_atomic(dst.wstring(), bytes, opts);
}

inline bool write_atomic(const std::wstring &dst, std::string_view bytes, WriteOpts opts = {})
{
    return write_atomic(dst, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()),
                        opts);
}

inline bool write_atomic(const std::filesystem::path &dst, std::string_view bytes, WriteOpts opts = {})
{
    return write_atomic(dst.wstring(), bytes, opts);
}
} // namespace nola::fs
