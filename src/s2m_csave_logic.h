#pragma once
#include "nola_fs.h"
#include <array>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace csx
{
enum class Store : uint8_t
{
    normal = 0,
    coop_host = 1,
    coop = 1,
    coop_client = 2
};

inline const char *store_name(Store s)
{
    switch (s)
    {
    case Store::normal:
        return "normal";
    case Store::coop_host:
        return "coop_host";
    case Store::coop_client:
        return "coop_client";
    }
    return "normal";
}

enum class Block : uint8_t
{
    ok = 0,
    noobj,
    mismatch,
    nologin,
    writing,
    world,
    pending
};

inline const char *block_name(Block b)
{
    switch (b)
    {
    case Block::ok:
        return "ok";
    case Block::noobj:
        return "sem CampaignManager/SaveLoadManager";
    case Block::mismatch:
        return "SaveGamesPath do jogo nao e o nome esperado";
    case Block::nologin:
        return "indice de saves ainda nao lido (antes do login)";
    case Block::writing:
        return "indice de saves sendo gravado";
    case Block::world:
        return "mundo carregado (so troca no menu principal)";
    case Block::pending:
        return "releitura do indice em andamento";
    }
    return "?";
}

inline Store want(bool on, bool has_override, Store ov, Store menu)
{
    if (!on)
        return Store::normal;
    return has_override ? ov : menu;
}

struct Probe
{
    bool objs = false;
    bool paths_match = false;
    int32_t campaigns = 0;
    uint8_t writing = 0, write_again = 0;
    bool pawn = false;
    bool pending = false;
    bool logged_in = false;
};

inline Block safe(const Probe &p)
{
    if (p.pending)
        return Block::pending;
    if (!p.objs)
        return Block::noobj;
    if (!p.paths_match)
        return Block::mismatch;
    if (!p.logged_in && p.campaigns <= 0)
        return Block::nologin;
    if (p.writing || p.write_again)
        return Block::writing;
    if (p.pawn)
        return Block::world;
    return Block::ok;
}

inline bool is_sep(wchar_t c)
{
    return c == L'\\' || c == L'/';
}

inline std::wstring folder_of(const std::wstring &path)
{
    std::wstring f = path;
    while (!f.empty() && is_sep(f.back()))
        f.pop_back();
    return f;
}

inline bool same_ci(const std::wstring &a, const std::wstring &b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::towlower(a[i]) != std::towlower(b[i]))
            return false;
    return true;
}

inline bool valid_segment(const std::wstring &seg, size_t maxLen = 48)
{
    if (seg.empty() || seg.size() > maxLen)
        return false;
    if (seg == L"." || seg == L"..")
        return false;
    for (wchar_t c : seg)
    {
        if (c < 0x20 || c >= 0x7f || c == L'\\' || c == L'/' || c == L':' || c == L'*' || c == L'?' || c == L'"' ||
            c == L'<' || c == L'>' || c == L'|')
            return false;
    }
    if (seg.back() == L'.' || seg.back() == L' ' || seg.front() == L' ')
        return false;
    return true;
}

inline bool coop_path(const std::wstring &normal, const std::wstring &dir, std::wstring &out)
{
    out.clear();
    std::wstring nf = folder_of(normal);
    if (nf.empty() || !valid_segment(dir, 48))
        return false;
    if (same_ci(dir, nf))
        return false;
    wchar_t sep = is_sep(normal.empty() ? 0 : normal.back()) ? normal.back() : L'\\';
    out = dir + sep;
    return true;
}

inline bool coop_subpath(const std::wstring &normal, const std::wstring &rel, std::wstring &out)
{
    out.clear();
    std::wstring nf = folder_of(normal);
    if (nf.empty() || rel.empty() || rel.size() > 64)
        return false;
    if (is_sep(rel.front()) || is_sep(rel.back()))
        return false;
    size_t sepPos = std::wstring::npos;
    for (size_t i = 0; i < rel.size(); ++i)
    {
        if (is_sep(rel[i]))
        {
            if (sepPos != std::wstring::npos)
                return false; // reject double separators or >1 subfolder level
            sepPos = i;
        }
    }
    wchar_t sep = is_sep(normal.empty() ? 0 : normal.back()) ? normal.back() : L'\\';
    if (sepPos == std::wstring::npos)
    {
        if (!valid_segment(rel, 48) || same_ci(rel, nf))
            return false;
        out = rel + sep;
        return true;
    }
    std::wstring seg1 = rel.substr(0, sepPos);
    std::wstring seg2 = rel.substr(sepPos + 1);
    if (!valid_segment(seg1, 48) || !valid_segment(seg2, 48))
        return false;
    if (same_ci(seg1, nf))
        return false;
    out = seg1 + sep + seg2 + sep;
    return true;
}

inline bool store_path(const std::wstring &normal, const std::wstring &coopDir, Store st, std::wstring &out)
{
    out.clear();
    if (folder_of(normal).empty())
        return false;
    if (st == Store::normal)
    {
        out = normal;
        return true;
    }
    std::wstring base;
    if (!coop_path(normal, coopDir, base))
        return false;
    const wchar_t *sub = (st == Store::coop_client) ? L"Client" : L"Host";
    return coop_subpath(normal, coopDir + L"\\" + sub, out);
}

inline std::wstring norm_rel(const std::wstring &path)
{
    std::wstring f = folder_of(path);
    for (wchar_t &c : f)
    {
        if (c == L'/')
            c = L'\\';
    }
    return f;
}

inline Store detect_store(const std::wstring &seen, const std::wstring &coopDir)
{
    std::wstring f = norm_rel(seen);
    if (same_ci(f, coopDir + L"\\Host"))
        return Store::coop_host;
    if (same_ci(f, coopDir + L"\\Client"))
        return Store::coop_client;
    return Store::normal;
}

inline bool is_legacy_flat(const std::wstring &seen, const std::wstring &coopDir)
{
    return same_ci(norm_rel(seen), coopDir);
}

inline bool ensure_store_dirs(const std::wstring &platRoot, const std::wstring &storeRel)
{
    if (platRoot.empty() || storeRel.empty())
        return false;
    std::error_code ec;
    std::filesystem::path dataDir = std::filesystem::path(platRoot) / norm_rel(storeRel) / L"Data";
    std::filesystem::create_directories(dataDir, ec);
    return !ec && std::filesystem::is_directory(dataDir, ec);
}

struct MigrateResult
{
    bool needed = false;
    bool ok = true;
    int files = 0;
    int failed = 0;
};

// Copies src to dst unless dst already exists. Bytes stream in 64 KiB blocks into a sibling temp file that is then
// moved into place without replacement, so a file created concurrently at dst is never overwritten.
inline bool copy_file_non_destructive(const std::filesystem::path &src, const std::filesystem::path &dst)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(dst, ec))
        return true;
    const std::wstring srcW = src.wstring();
    HANDLE in = CreateFileW(srcW.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE)
        return false;
    const auto mt = fs::last_write_time(src, ec);
    const bool haveMt = !ec;
    if (!dst.parent_path().empty())
    {
        fs::create_directories(dst.parent_path(), ec);
        if (ec)
        {
            CloseHandle(in);
            return false;
        }
    }
    const std::wstring dstW = dst.wstring();
    const std::wstring tmp = nola::fs::detail::make_tmp_path(dstW);
    HANDLE out = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE)
    {
        CloseHandle(in);
        return false;
    }
    std::array<uint8_t, 64 * 1024> buf;
    bool ok = true;
    while (ok)
    {
        DWORD got = 0;
        if (!ReadFile(in, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr))
            ok = false;
        if (!ok || got == 0)
            break;
        DWORD off = 0;
        while (ok && off < got)
        {
            DWORD put = 0;
            ok = WriteFile(out, buf.data() + off, got - off, &put, nullptr) && put != 0;
            off += put;
        }
    }
    CloseHandle(in);
    CloseHandle(out);
    if (ok && haveMt)
    {
        std::error_code mtEc;
        fs::last_write_time(tmp, mt, mtEc);
    }
    if (!ok || !MoveFileExW(tmp.c_str(), dstW.c_str(), 0))
    {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

inline MigrateResult migrate_legacy_flat_to_host(const std::wstring &legacyRoot)
{
    namespace fs = std::filesystem;
    MigrateResult r;
    std::error_code ec;
    fs::path leg(legacyRoot);
    fs::path legIdx = leg / L"CampaignsSave.sav";
    fs::path host = leg / L"Host";
    fs::path hostIdx = host / L"CampaignsSave.sav";
    if (!fs::is_regular_file(legIdx, ec) || fs::is_regular_file(hostIdx, ec))
        return r;

    r.needed = true;
    fs::create_directories(host / L"Data", ec);
    if (ec)
    {
        r.ok = false;
        r.failed = 1;
        return r;
    }

    std::vector<std::pair<fs::path, fs::path>> subFiles;
    std::vector<std::pair<fs::path, fs::path>> topFiles;
    std::vector<std::pair<fs::path, fs::path>> idxFile;

    auto is_tmp = [](const std::wstring &name) {
        return name.size() >= 4 && same_ci(name.substr(name.size() - 4), L".tmp");
    };

    for (auto it = fs::directory_iterator(leg, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        const fs::path p = it->path();
        const std::wstring name = p.filename().wstring();
        std::error_code sec;
        if (it->is_directory(sec))
        {
            if (same_ci(name, L"Host") || same_ci(name, L"Client") || same_ci(name, L"NolaMeta"))
                continue;
            for (auto rit = fs::recursive_directory_iterator(p, sec); !sec && rit != fs::recursive_directory_iterator();
                 rit.increment(sec))
            {
                std::error_code fec;
                if (!rit->is_regular_file(fec))
                    continue;
                const std::wstring fn = rit->path().filename().wstring();
                if (is_tmp(fn))
                    continue;
                fs::path rel = fs::relative(rit->path(), leg, fec);
                if (!fec && !rel.empty())
                    subFiles.push_back({rit->path(), host / rel});
            }
        }
        else if (it->is_regular_file(sec))
        {
            if (is_tmp(name))
                continue;
            if (same_ci(name, L"CampaignsSave.sav"))
                idxFile.push_back({p, host / name});
            else
                topFiles.push_back({p, host / name});
        }
    }

    auto copy_batch = [&](const std::vector<std::pair<fs::path, fs::path>> &batch) {
        for (const auto &kv : batch)
        {
            if (copy_file_non_destructive(kv.first, kv.second))
                ++r.files;
            else
                ++r.failed;
        }
    };
    copy_batch(subFiles);
    copy_batch(topFiles);
    if (r.failed == 0)
        copy_batch(idxFile);

    std::error_code checkEc;
    r.ok = (r.failed == 0) && fs::is_regular_file(hostIdx, checkEc);
    return r;
}
} // namespace csx

namespace s2m_csave
{
void want_store(csx::Store st);
csx::Store active_store();
} // namespace s2m_csave
