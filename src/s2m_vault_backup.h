#pragma once
#include "nola_fs.h"
#include "s2m_vault_meta.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// Rolling local copies of a save's co-op data file (NolaMeta\nola_<guid>.sav). They sit beside it as
// nola_<guid>.bak1 (newest) .. .bak<kKeep>: a non-.sav extension keeps them out of Steam Cloud's save folders.
// A copy is only used when the current file is unreadable or belongs to another version of the save, and then only
// when its own stamp proves it was written for the .sav now on disk.
namespace s2m_vault::meta_backup
{
inline constexpr size_t kKeep = 3;

inline std::filesystem::path backup_path(const std::filesystem::path &metaPath, size_t n)
{
    std::filesystem::path p = metaPath;
    p.replace_extension(L".bak" + std::to_wstring(n));
    return p;
}

// "nola_<guid>.bak<n>" -> guid and n (n >= 1). False for any other name.
inline bool parse_backup_name(std::wstring_view fn, std::wstring &guid, size_t &n)
{
    constexpr std::wstring_view kPre = L"nola_";
    constexpr std::wstring_view kExt = L".bak";
    if (fn.size() <= kPre.size() + kExt.size() + 1 || fn.substr(0, kPre.size()) != kPre)
        return false;
    const size_t dot = fn.rfind(L'.');
    if (dot == std::wstring_view::npos || dot <= kPre.size() || fn.substr(dot, kExt.size()) != kExt)
        return false;
    const std::wstring_view num = fn.substr(dot + kExt.size());
    if (num.empty() || num.size() > 3)
        return false;
    size_t v = 0;
    for (wchar_t c : num)
    {
        if (c < L'0' || c > L'9')
            return false;
        v = v * 10 + static_cast<size_t>(c - L'0');
    }
    if (v == 0)
        return false;
    guid.assign(fn.substr(kPre.size(), dot - kPre.size()));
    n = v;
    return true;
}

inline bool read_bytes(const std::filesystem::path &p, std::vector<uint8_t> &out)
{
    out.clear();
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in)
        return false;
    const std::streamoff sz = in.tellg();
    if (sz < 0 || sz > static_cast<std::streamoff>(256u * 1024u * 1024u))
        return false;
    out.resize(static_cast<size_t>(sz));
    in.seekg(0, std::ios::beg);
    if (sz > 0 && !in.read(reinterpret_cast<char *>(out.data()), sz))
    {
        out.clear();
        return false;
    }
    return true;
}

inline bool same_bytes(std::span<const uint8_t> a, std::span<const uint8_t> b)
{
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
}

// Called with the bytes about to replace `metaPath`: keeps the file being replaced as the newest copy and shifts the
// older ones down, dropping the oldest. Only a stamped envelope is kept: the unstamped one written at enqueue can
// never pass the stamp proof, so it would only spend a slot. A file that does not decode is never kept (it would
// push a good copy out), and neither is one the new write repeats or the newest copy already holds. True when a
// copy was made.
inline bool rotate_before_write(const std::filesystem::path &metaPath, std::span<const uint8_t> incoming,
                                size_t keep = kKeep)
{
    if (keep == 0)
        return false;
    std::vector<uint8_t> cur;
    if (!read_bytes(metaPath, cur) || cur.empty() || same_bytes(cur, incoming))
        return false;
    ::s2m_vault::meta::EnvEnvelope probe;
    if (!::s2m_vault::meta::decode_envelope(cur, probe) || !probe.header.stamped())
        return false;
    std::vector<uint8_t> newest;
    if (read_bytes(backup_path(metaPath, 1), newest) && same_bytes(newest, cur))
        return false;
    std::error_code ec;
    for (size_t i = keep; i > 1; --i)
    {
        const std::filesystem::path from = backup_path(metaPath, i - 1);
        if (!std::filesystem::exists(from, ec))
            continue;
        std::filesystem::rename(from, backup_path(metaPath, i), ec);
        if (ec)
        {
            std::filesystem::remove(backup_path(metaPath, i), ec);
            std::filesystem::rename(from, backup_path(metaPath, i), ec);
        }
    }
    return nola::fs::write_atomic(backup_path(metaPath, 1), std::span<const uint8_t>(cur),
                                  {.durable = false, .replace = true, .createDirs = false});
}

inline void remove_all(const std::filesystem::path &metaPath, size_t keep = kKeep)
{
    std::error_code ec;
    for (size_t i = 1; i <= keep; ++i)
        std::filesystem::remove(backup_path(metaPath, i), ec);
}

struct Pick
{
    size_t slot = 0; // 1 = newest copy
    ::s2m_vault::meta::EnvEnvelope env;
};

// The newest copy that decodes and whose own stamp `verdictOf(header, copyPath)` proves belongs to the save now on
// disk. Unstamped copies (written at enqueue, before the .sav landed) and copies with any other verdict are skipped:
// a later overwrite of the slot inside the enqueue window would pass the window proof too.
template <class VerdictFn>
inline std::optional<Pick> pick_usable(const std::filesystem::path &metaPath, VerdictFn &&verdictOf,
                                       size_t keep = kKeep)
{
    for (size_t i = 1; i <= keep; ++i)
    {
        const std::filesystem::path p = backup_path(metaPath, i);
        std::vector<uint8_t> bytes;
        if (!read_bytes(p, bytes) || bytes.empty())
            continue;
        Pick pk;
        pk.slot = i;
        if (!::s2m_vault::meta::decode_envelope(bytes, pk.env))
            continue;
        const ::s2m_vault::meta::MetaVerdict v = verdictOf(pk.env.header, p);
        if (v == ::s2m_vault::meta::MetaVerdict::StampMatch)
            return pk;
    }
    return std::nullopt;
}
} // namespace s2m_vault::meta_backup
