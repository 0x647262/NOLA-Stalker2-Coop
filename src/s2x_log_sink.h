#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "nola_loglevel.h"
#include "nola_utf.h"

namespace nola::log
{

/// Parsed early boot flags read directly from flags.txt before flags_poll().
struct BootLogFlags
{
    int64_t keep = 20;
    int64_t ue4ss_all = 0;
    int64_t async = 1;
};

/// Parse `logkeep`, `logue4ssall`, and `logasync` from raw flags.txt text.
inline BootLogFlags parse_boot_log_flags(std::string_view text)
{
    BootLogFlags out;
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos)
            nl = text.size();
        std::string_view ln = text.substr(pos, nl - pos);
        pos = nl + 1;
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t'))
            ln.remove_suffix(1);
        while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t'))
            ln.remove_prefix(1);
        if (ln.empty() || ln.front() == '#' || ln.front() == ';')
            continue;
        size_t cmt = ln.find('#');
        if (cmt != std::string_view::npos)
            ln = ln.substr(0, cmt);
        size_t eq = ln.find('=');
        if (eq == std::string_view::npos)
            continue;
        std::string_view k = ln.substr(0, eq);
        std::string_view v = ln.substr(eq + 1);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t'))
            k.remove_suffix(1);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
            v.remove_prefix(1);
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t'))
            v.remove_suffix(1);
        if (v.empty())
            continue;
        char *endp = nullptr;
        long long n = std::strtoll(std::string(v).c_str(), &endp, 10);
        if (!endp || *endp != '\0')
            continue;
        if (k == "logkeep")
            out.keep = n;
        else if (k == "logue4ssall")
            out.ue4ss_all = n;
        else if (k == "logasync")
            out.async = n;
    }
    return out;
}

namespace detail
{
inline std::wstring ensure_trailing_sep(std::wstring p)
{
    if (!p.empty() && p.back() != L'\\' && p.back() != L'/')
        p.push_back(L'\\');
    return p;
}

inline std::wstring get_env_w(const wchar_t *name)
{
    wchar_t buf[1024] = {};
    DWORD n = GetEnvironmentVariableW(name, buf, (DWORD)std::size(buf));
    if (n == 0 || n >= std::size(buf))
        return {};
    return std::wstring(buf, n);
}

inline void create_dir_tree(const std::wstring &dir)
{
    if (dir.empty())
        return;
    std::wstring cur;
    cur.reserve(dir.size());
    size_t i = 0;
    if (dir.size() >= 2 && dir[1] == L':')
    {
        cur.assign(dir, 0, 2);
        i = 2;
        if (i < dir.size() && (dir[i] == L'\\' || dir[i] == L'/'))
        {
            cur.push_back(L'\\');
            ++i;
        }
    }
    else if (dir.size() >= 2 && dir[0] == L'\\' && dir[1] == L'\\')
    {
        size_t s = dir.find(L'\\', 2);
        if (s != std::wstring::npos)
            s = dir.find(L'\\', s + 1);
        if (s == std::wstring::npos)
            return;
        cur.assign(dir, 0, s + 1);
        i = s + 1;
    }
    while (i < dir.size())
    {
        size_t nxt = dir.find_first_of(L"\\/", i);
        if (nxt == std::wstring::npos)
            nxt = dir.size();
        if (nxt > i)
        {
            if (!cur.empty() && cur.back() != L'\\' && cur.back() != L'/')
                cur.push_back(L'\\');
            cur.append(dir, i, nxt - i);
            CreateDirectoryW(cur.c_str(), nullptr);
        }
        i = nxt + 1;
    }
}

inline std::wstring module_dir_w(HMODULE mod)
{
    wchar_t b[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(mod, b, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return {};
    std::wstring s(b, n);
    size_t p = s.find_last_of(L"\\/");
    return (p == std::wstring::npos) ? std::wstring{} : s.substr(0, p + 1);
}

inline std::string make_hex_id()
{
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    uint64_t x = static_cast<uint64_t>(qpc.QuadPart) ^ (static_cast<uint64_t>(GetCurrentProcessId()) << 32) ^
                 (static_cast<uint64_t>(GetCurrentThreadId()) << 16) ^ GetTickCount64();
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    x = x ^ (x >> 31);
    char buf[20];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(x));
    return std::string(buf);
}

inline std::wstring parent_dir_w(const std::wstring &filePath)
{
    size_t p = filePath.find_last_of(L"\\/");
    return (p == std::wstring::npos) ? std::wstring{} : filePath.substr(0, p + 1);
}

inline std::wstring file_name_w(const std::wstring &filePath)
{
    size_t p = filePath.find_last_of(L"\\/");
    return (p == std::wstring::npos) ? filePath : filePath.substr(p + 1);
}

inline void format_ts(const SYSTEMTIME &st, std::string &dst)
{
    char ts[32];
    int n = std::snprintf(ts, sizeof ts, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] ", (unsigned)st.wYear,
                          (unsigned)st.wMonth, (unsigned)st.wDay, (unsigned)st.wHour, (unsigned)st.wMinute,
                          (unsigned)st.wSecond, (unsigned)st.wMilliseconds);
    if (n > 0)
        dst.append(ts, static_cast<size_t>(n));
}

inline bool equal_icase_w(const std::wstring &a, const std::wstring &b)
{
    return a.size() == b.size() &&
           CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

struct LogEntryInfo
{
    std::wstring path;
    std::wstring name;
    uint64_t mtime = 0;
};

/// Remove old `nola-*.log` files in `dir`, retaining at most `keep` total session logs (never deleting `activePath`).
inline void prune_old_logs(const std::wstring &dir, int64_t keep, const std::wstring &activePath)
{
    if (keep <= 0 || dir.empty())
        return;
    std::wstring d = ensure_trailing_sep(dir);
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((d + L"nola-*.log").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    std::vector<LogEntryInfo> others;
    std::wstring activeName = file_name_w(activePath);
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring nm(fd.cFileName);
        if (equal_icase_w(nm, activeName) || equal_icase_w(nm, L"nola.log"))
            continue;
        uint64_t mt =
            (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
        others.push_back({d + nm, nm, mt});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    const size_t maxOthers = static_cast<size_t>(keep > 1 ? keep - 1 : 0);
    if (others.size() <= maxOthers)
        return;
    std::sort(others.begin(), others.end(), [](const LogEntryInfo &a, const LogEntryInfo &b) {
        if (a.mtime != b.mtime)
            return a.mtime > b.mtime;
        return a.name > b.name;
    });
    for (size_t i = maxOthers; i < others.size(); ++i)
        DeleteFileW(others[i].path.c_str());
}

inline HANDLE open_append_handle(const std::wstring &path, DWORD *errOut = nullptr)
{
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA | SYNCHRONIZE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (errOut)
        *errOut = (h == INVALID_HANDLE_VALUE) ? GetLastError() : ERROR_SUCCESS;
    return h;
}
} // namespace detail

struct LogConfig
{
    std::wstring primary_dir;
    std::wstring fallback_dir;
    std::string session_id;
    int64_t keep = 20;
    bool respect_env_override = true;
};

struct SinkCallbacks
{
    std::function<void(nola::LogLevel, const std::string &)> ue4ss_out;
    std::function<bool()> async_enabled;
    std::function<bool()> ue4ss_all_enabled;
    std::function<void(uint32_t qsz)> on_q_depth;
    std::function<void(uint64_t count, uint64_t max_us)> on_sent;
    std::function<void()> on_drop;
    std::function<std::string()> role_fn;
};

/// Batched async persistent UTF-8 session log writer (`nola-<epoch>-<log_id>.log` + `nola.log` hardlink) with optional
/// UE4SS dual-pipe mirror.
class AsyncLogSink
{
  public:
    static constexpr size_t kSoftCap = 8192;
    static constexpr size_t kWarnHardCap = 16384;

    struct Item
    {
        nola::LogLevel lvl = nola::LogLevel::Info;
        SYSTEMTIME ts{};
        std::string line;
        bool force_ue4ss = false;
    };

    ~AsyncLogSink()
    {
        stop_and_flush("dtor");
    }

    void set_callbacks(SinkCallbacks cbs)
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        cbs_ = std::move(cbs);
    }

    /// Initialize file target (honoring `NOLA_LOG_DIR` & `NOLA_LOG_ACTIVE_PATH` hot-reload env vars) and start worker
    /// thread.
    bool start(const LogConfig &cfg = {})
    {
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            if (running_)
                return true;
        }
        {
            std::lock_guard<std::mutex> slk(sendMu_);
            if (!init_target_locked(cfg))
                return false;
        }
        std::lock_guard<std::mutex> qlk(qMu_);
        if (running_)
            return true;
        stop_ = false;
        running_ = true;
        th_ = std::thread([this] { worker(); });
        return true;
    }

    /// Enqueue a log line; captures enqueue-time wall clock and bypasses queue on Error or async==0.
    void enqueue(nola::LogLevel lvl, const std::string &line, bool force_ue4ss = false)
    {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        const bool asyncOn = !cbs_.async_enabled || cbs_.async_enabled();
        if (lvl == nola::LogLevel::Error || !asyncOn)
        {
            std::lock_guard<std::mutex> slk(sendMu_);
            flush_locked(lvl == nola::LogLevel::Error ? "error" : "sync");
            Item one{lvl, st, line, force_ue4ss};
            write_batch_locked(&one, 1);
            return;
        }
        bool notify = false;
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            if (running_ && !stop_)
            {
                const size_t cur = q_.size();
                if (cur >= kSoftCap && (lvl != nola::LogLevel::Warn || cur >= kWarnHardCap))
                {
                    ++pendingDrop_;
                    if (cbs_.on_drop)
                        cbs_.on_drop();
                    return;
                }
                q_.push_back({lvl, st, line, force_ue4ss});
                const uint32_t sz = static_cast<uint32_t>(q_.size());
                if (sz > hwm_)
                    hwm_ = sz;
                if (cbs_.on_q_depth)
                    cbs_.on_q_depth(sz);
                notify = true;
            }
        }
        if (notify)
        {
            cv_.notify_one();
            return;
        }
        std::lock_guard<std::mutex> slk(sendMu_);
        flush_locked("sync");
        Item one{lvl, st, line, force_ue4ss};
        write_batch_locked(&one, 1);
    }

    void flush(const char *reason)
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        flush_locked(reason);
    }

    bool try_flush(const char *reason)
    {
        std::unique_lock<std::mutex> slk(sendMu_, std::try_to_lock);
        if (!slk.owns_lock())
            return false;
        flush_locked(reason);
        return true;
    }

    /// Drain queue, flush to disk, join worker thread, and close file handle (future post-shutdown writes reopen
    /// append-only).
    void stop_and_flush(const char *reason)
    {
        std::thread joinTh;
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            if (running_)
            {
                stop_ = true;
                running_ = false;
                joinTh = std::move(th_);
            }
        }
        cv_.notify_all();
        if (joinTh.joinable())
            joinTh.join();
        std::lock_guard<std::mutex> slk(sendMu_);
        flush_locked(reason);
        if (hFile_ != INVALID_HANDLE_VALUE)
        {
            CloseHandle(hFile_);
            hFile_ = INVALID_HANDLE_VALUE;
        }
    }

    std::wstring active_wpath() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return activePath_;
    }

    std::string active_path() const
    {
        return nola::utf::w2u(active_wpath());
    }

    std::wstring link_wpath() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return linkPath_;
    }

    std::string session_id() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return sessionId_;
    }

    bool reattached() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return reattached_;
    }

    bool used_fallback() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return usedFallback_;
    }

    bool hardlink_ok() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return hardlinkOk_;
    }

    int64_t keep_limit() const
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        return keep_;
    }

  private:
    bool init_target_locked(const LogConfig &cfg)
    {
        if (hFile_ != INVALID_HANDLE_VALUE)
        {
            CloseHandle(hFile_);
            hFile_ = INVALID_HANDLE_VALUE;
        }
        reattached_ = false;
        usedFallback_ = false;
        hardlinkOk_ = false;
        keep_ = cfg.keep;
        linkPath_.clear();

        if (cfg.respect_env_override)
        {
            std::wstring activeEnv = detail::get_env_w(L"NOLA_LOG_ACTIVE_PATH");
            if (!activeEnv.empty())
            {
                DWORD err = ERROR_SUCCESS;
                HANDLE h = detail::open_append_handle(activeEnv, &err);
                if (h != INVALID_HANDLE_VALUE)
                {
                    hFile_ = h;
                    activePath_ = activeEnv;
                    std::wstring idEnv = detail::get_env_w(L"NOLA_LOG_ID");
                    sessionId_ = idEnv.empty() ? (!cfg.session_id.empty() ? cfg.session_id : detail::make_hex_id())
                                               : nola::utf::w2u(idEnv);
                    std::wstring candidateLink = detail::parent_dir_w(activeEnv) + L"nola.log";
                    DWORD attr = GetFileAttributesW(candidateLink.c_str());
                    if (attr != INVALID_FILE_ATTRIBUTES)
                    {
                        linkPath_ = candidateLink;
                        hardlinkOk_ = true;
                    }
                    reattached_ = true;
                    return true;
                }
            }
        }

        std::wstring dir;
        if (cfg.respect_env_override)
            dir = detail::get_env_w(L"NOLA_LOG_DIR");
        if (dir.empty())
            dir = cfg.primary_dir;
        if (dir.empty())
        {
            std::wstring ue = detail::module_dir_w(GetModuleHandleW(L"UE4SS.dll"));
            if (!ue.empty())
                dir = ue + L"logs\\";
        }
        if (dir.empty())
        {
            std::wstring exe = detail::module_dir_w(nullptr);
            if (!exe.empty())
                dir = exe + L"ue4ss\\logs\\";
        }
        if (dir.empty())
            dir = cfg.fallback_dir;
        dir = detail::ensure_trailing_sep(dir);
        detail::create_dir_tree(dir);

        sessionId_ = cfg.session_id.empty() ? detail::make_hex_id() : cfg.session_id;
        const uint64_t epoch = static_cast<uint64_t>(std::time(nullptr));
        const std::wstring baseName = L"nola-" + std::to_wstring(epoch) + L"-" + nola::utf::u2w(sessionId_) + L".log";

        DWORD err = ERROR_SUCCESS;
        std::wstring chosenDir = dir;
        std::wstring candidatePath = chosenDir + baseName;
        HANDLE h = detail::open_append_handle(candidatePath, &err);
        if (h == INVALID_HANDLE_VALUE && !cfg.fallback_dir.empty())
        {
            std::wstring fb = detail::ensure_trailing_sep(cfg.fallback_dir);
            if (!detail::equal_icase_w(fb, chosenDir))
            {
                detail::create_dir_tree(fb);
                chosenDir = fb;
                candidatePath = chosenDir + baseName;
                h = detail::open_append_handle(candidatePath, &err);
                if (h != INVALID_HANDLE_VALUE)
                    usedFallback_ = true;
            }
        }
        if (h == INVALID_HANDLE_VALUE)
            return false;

        hFile_ = h;
        activePath_ = candidatePath;

        detail::prune_old_logs(chosenDir, cfg.keep, activePath_);

        std::wstring lnk = chosenDir + L"nola.log";
        DeleteFileW(lnk.c_str());
        if (CreateHardLinkW(lnk.c_str(), activePath_.c_str(), nullptr))
        {
            linkPath_ = lnk;
            hardlinkOk_ = true;
        }

        SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", activePath_.c_str());
        SetEnvironmentVariableW(L"NOLA_LOG_ID", nola::utf::u2w(sessionId_).c_str());
        return true;
    }

    void write_batch_locked(const Item *items, size_t n)
    {
        if (!items || n == 0)
            return;
        const auto t0 = std::chrono::steady_clock::now();

        if (!activePath_.empty())
        {
            std::string buf;
            buf.reserve(n * 128);
            for (size_t i = 0; i < n; ++i)
            {
                detail::format_ts(items[i].ts, buf);
                buf.append(items[i].line);
                buf.push_back('\n');
            }
            HANDLE h = hFile_;
            bool closeTemp = false;
            if (h == INVALID_HANDLE_VALUE)
            {
                h = detail::open_append_handle(activePath_);
                closeTemp = (h != INVALID_HANDLE_VALUE);
            }
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD written = 0;
                WriteFile(h, buf.data(), static_cast<DWORD>(buf.size()), &written, nullptr);
                if (closeTemp)
                    CloseHandle(h);
            }
        }

        if (cbs_.ue4ss_out)
        {
            const bool allToUe4ss = cbs_.ue4ss_all_enabled && cbs_.ue4ss_all_enabled();
            for (size_t i = 0; i < n; ++i)
            {
                if (items[i].force_ue4ss || allToUe4ss || items[i].lvl >= nola::LogLevel::Warn)
                    cbs_.ue4ss_out(items[i].lvl, items[i].line);
            }
        }

        const uint64_t us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
        if (cbs_.on_sent)
            cbs_.on_sent(static_cast<uint64_t>(n), us);
    }

    void emit_direct_meta_locked(nola::LogLevel lvl, const char *body)
    {
        const char *pfx = (lvl == nola::LogLevel::Warn) ? "[WARN] " : "[DBG] ";
        std::string r = cbs_.role_fn ? cbs_.role_fn() : "none";
        SYSTEMTIME st{};
        GetLocalTime(&st);
        Item one{lvl, st, "[NOLA:" + r + "] " + pfx + body, false};
        write_batch_locked(&one, 1);
    }

    void flush_locked(const char *reason)
    {
        std::vector<Item> batch;
        uint64_t droppedNow = 0;
        uint32_t hwmSnap = 0;
        {
            std::lock_guard<std::mutex> qlk(qMu_);
            if (!q_.empty())
            {
                batch.reserve(q_.size());
                while (!q_.empty())
                {
                    batch.push_back(std::move(q_.front()));
                    q_.pop_front();
                }
                if (cbs_.on_q_depth)
                    cbs_.on_q_depth(0);
            }
            if (pendingDrop_ > 0)
            {
                droppedNow = pendingDrop_;
                pendingDrop_ = 0;
                hwmSnap = hwm_;
            }
        }
        const auto t0 = std::chrono::steady_clock::now();
        write_batch_locked(batch.data(), batch.size());
        if (droppedNow > 0)
        {
            char db[160];
            std::snprintf(db, sizeof db, "log.async_drop dropped=%llu hwm=%u cap=%zu kept_warn_err=1",
                          (unsigned long long)droppedNow, (unsigned)hwmSnap, kSoftCap);
            emit_direct_meta_locked(nola::LogLevel::Warn, db);
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (!batch.empty() && ms > 50.0)
        {
            char fb[160];
            std::snprintf(fb, sizeof fb, "log.async_flush why=%s drained=%zu ms=%.1f", reason ? reason : "flush",
                          batch.size(), ms);
            emit_direct_meta_locked(nola::LogLevel::Warn, fb);
        }
    }

    void worker()
    {
        std::vector<Item> batch;
        batch.reserve(256);
        for (;;)
        {
            {
                std::unique_lock<std::mutex> qlk(qMu_);
                cv_.wait(qlk, [&] { return !q_.empty() || stop_; });
                if (q_.empty() && stop_)
                    break;
            }
            std::lock_guard<std::mutex> slk(sendMu_);
            batch.clear();
            uint64_t droppedNow = 0;
            uint32_t hwmSnap = 0;
            {
                std::lock_guard<std::mutex> qlk(qMu_);
                const size_t n = std::min<size_t>(q_.size(), 256);
                for (size_t i = 0; i < n; ++i)
                {
                    batch.push_back(std::move(q_.front()));
                    q_.pop_front();
                }
                if (cbs_.on_q_depth)
                    cbs_.on_q_depth(static_cast<uint32_t>(q_.size()));
                if (pendingDrop_ > 0 && q_.size() < kSoftCap / 2)
                {
                    droppedNow = pendingDrop_;
                    pendingDrop_ = 0;
                    hwmSnap = hwm_;
                }
            }
            write_batch_locked(batch.data(), batch.size());
            if (droppedNow > 0)
            {
                char db[160];
                std::snprintf(db, sizeof db, "log.async_drop dropped=%llu hwm=%u cap=%zu kept_warn_err=1",
                              (unsigned long long)droppedNow, (unsigned)hwmSnap, kSoftCap);
                emit_direct_meta_locked(nola::LogLevel::Warn, db);
            }
        }
    }

    mutable std::mutex sendMu_;
    std::mutex qMu_;
    std::condition_variable cv_;
    std::deque<Item> q_;
    bool stop_ = false;
    bool running_ = false;
    uint64_t pendingDrop_ = 0;
    uint32_t hwm_ = 0;
    std::thread th_;

    HANDLE hFile_ = INVALID_HANDLE_VALUE;
    std::wstring activePath_;
    std::wstring linkPath_;
    std::string sessionId_;
    bool reattached_ = false;
    bool usedFallback_ = false;
    bool hardlinkOk_ = false;
    int64_t keep_ = 20;
    SinkCallbacks cbs_;
};

} // namespace nola::log
