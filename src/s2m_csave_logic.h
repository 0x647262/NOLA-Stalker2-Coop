#pragma once
#include "nola_fs.h"
#include <array>
#include <chrono>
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

// One-time copy of the normal save folder into an empty Host store, so a first co-op session lists the player's
// existing campaigns. Runs synchronously on the game thread, so it is bounded: a file/byte cap checked before any
// byte is copied, and a wall-clock deadline during the copy, shared by every platform and kept below the hang
// watchdog's first stage. The campaign index goes last, and only when every other file arrived, so the game never
// lists a campaign whose slots are missing. The files an incomplete copy created are removed again, so the Host store
// is either a full copy or as it was. A marker file ends further attempts after a copy, a cap, or a deadline that ran
// out part-way; a failed file copy (a locked slot) or a deadline spent before any copy leaves no marker, so the next
// boot tries again.
struct SeedLimits
{
    int max_files = 512;
    uint64_t max_bytes = 768ULL << 20;
    double max_seconds = 4.0;
    // When set, the copy stops at this point instead of max_seconds after its own start.
    std::chrono::steady_clock::time_point deadline{};
};

enum class SeedWhy : uint8_t
{
    copied,
    already_seeded,
    host_has_saves,
    no_source,
    over_cap,
    time_budget,
    copy_failed,
    dir_failed
};

inline const char *seed_why_name(SeedWhy w)
{
    switch (w)
    {
    case SeedWhy::copied:
        return "copied";
    case SeedWhy::already_seeded:
        return "already_seeded";
    case SeedWhy::host_has_saves:
        return "host_has_saves";
    case SeedWhy::no_source:
        return "no_source";
    case SeedWhy::over_cap:
        return "over_cap";
    case SeedWhy::time_budget:
        return "time_budget";
    case SeedWhy::copy_failed:
        return "copy_failed";
    case SeedWhy::dir_failed:
        return "dir_failed";
    }
    return "?";
}

struct SeedResult
{
    SeedWhy why = SeedWhy::no_source;
    int files = 0;      // files copied
    int failed = 0;     // files that could not be copied
    int candidates = 0; // files found in the source
    int skipped_reparse = 0;
    uint64_t bytes = 0;   // bytes of the files found in the source
    bool partial = false; // the Host store was left without the campaign index
    bool reparse_root = false;
    bool marker = false; // the marker file was written by this call
};

inline constexpr wchar_t kSeedMarker[] = L"nola_seeded.txt";

inline bool is_reparse_point(const std::filesystem::path &p)
{
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

// "Has saves" means the campaign index or a slot file exists; the pre-created, empty Data\ folder or a NolaMeta-only
// store does not count.
inline bool host_has_saves(const std::filesystem::path &host)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::is_regular_file(host / L"CampaignsSave.sav", ec))
        return true;
    for (auto it = fs::directory_iterator(host / L"Data", ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        std::error_code fec;
        if (it->is_regular_file(fec) && same_ci(it->path().extension().wstring(), L".sav"))
            return true;
    }
    return false;
}

struct SeedFile
{
    std::filesystem::path src, dst;
    uint64_t size = 0;
};

// Collects regular files below `dir` (mirrored under `dstDir`). Reparse points (junctions, symlinks) found below the
// source root are skipped: the root itself may be one.
inline void seed_collect(const std::filesystem::path &dir, const std::filesystem::path &dstDir,
                         std::vector<SeedFile> &out, SeedResult &r)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        const fs::path p = it->path();
        const std::wstring name = p.filename().wstring();
        if (is_reparse_point(p))
        {
            ++r.skipped_reparse;
            continue;
        }
        std::error_code sec;
        if (it->is_directory(sec))
        {
            seed_collect(p, dstDir / name, out, r);
            continue;
        }
        if (!it->is_regular_file(sec) || (name.size() >= 4 && same_ci(name.substr(name.size() - 4), L".tmp")))
            continue;
        const uint64_t sz = static_cast<uint64_t>(it->file_size(sec));
        if (!sec)
            out.push_back({p, dstDir / name, sz});
    }
}

inline SeedResult seed_host_from_vanilla(const std::wstring &normalRoot, const std::wstring &hostRoot,
                                         const SeedLimits &lim = {})
{
    namespace fs = std::filesystem;
    SeedResult r;
    std::error_code ec;
    const fs::path src(normalRoot), host(hostRoot);
    auto write_marker = [&]() {
        fs::create_directories(host, ec);
        std::string txt = "seeded=1\nwhy=" + std::string(seed_why_name(r.why)) + "\nfiles=" + std::to_string(r.files) +
                          "\nfailed=" + std::to_string(r.failed) + "\nbytes=" + std::to_string(r.bytes) +
                          "\npartial=" + (r.partial ? "1" : "0") + "\n";
        r.marker = nola::fs::write_atomic(host / kSeedMarker, std::string_view(txt));
    };

    if (fs::exists(host / kSeedMarker, ec))
    {
        r.why = SeedWhy::already_seeded;
        return r;
    }
    if (host_has_saves(host))
    {
        r.why = SeedWhy::host_has_saves;
        write_marker();
        return r;
    }
    const fs::path srcIdx = src / L"CampaignsSave.sav";
    if (!fs::is_regular_file(srcIdx, ec))
    {
        r.why = SeedWhy::no_source;
        return r;
    }
    r.reparse_root = is_reparse_point(src);

    std::vector<SeedFile> slots, top;
    for (auto it = fs::directory_iterator(src, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        const fs::path p = it->path();
        const std::wstring name = p.filename().wstring();
        if (is_reparse_point(p))
        {
            ++r.skipped_reparse;
            continue;
        }
        std::error_code sec;
        if (it->is_directory(sec))
        {
            // Only the slot and thumbnail folders hold campaign data; editor backups and scratch folders stay behind.
            if (same_ci(name, L"Data") || same_ci(name, L"Thumbnails"))
                seed_collect(p, host / name, slots, r);
        }
        else if (it->is_regular_file(sec) && !same_ci(name, L"CampaignsSave.sav") &&
                 !(name.size() >= 4 && same_ci(name.substr(name.size() - 4), L".tmp")))
        {
            const uint64_t sz = static_cast<uint64_t>(it->file_size(sec));
            if (!sec)
                top.push_back({p, host / name, sz});
        }
    }
    uint64_t srcIdxSize = static_cast<uint64_t>(fs::file_size(srcIdx, ec));
    r.candidates = static_cast<int>(slots.size() + top.size() + 1);
    r.bytes = srcIdxSize;
    for (const auto &f : slots)
        r.bytes += f.size;
    for (const auto &f : top)
        r.bytes += f.size;

    if (r.candidates > lim.max_files || r.bytes > lim.max_bytes)
    {
        r.why = SeedWhy::over_cap;
        r.partial = true;
        write_marker();
        return r;
    }
    fs::create_directories(host / L"Data", ec);
    if (ec)
    {
        r.why = SeedWhy::dir_failed;
        return r;
    }

    const auto deadline =
        lim.deadline != std::chrono::steady_clock::time_point{}
            ? lim.deadline
            : std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                     std::chrono::duration<double>(lim.max_seconds));
    bool timedOut = false;
    std::vector<fs::path> made;
    for (const auto *batch : {&slots, &top})
    {
        for (const auto &f : *batch)
        {
            if (std::chrono::steady_clock::now() >= deadline)
            {
                timedOut = true;
                break;
            }
            // Only a file this call created may be removed again; one that already existed is left alone.
            std::error_code xec;
            const bool existed = fs::exists(f.dst, xec);
            if (copy_file_non_destructive(f.src, f.dst))
            {
                ++r.files;
                if (!existed)
                    made.push_back(f.dst);
            }
            else
                ++r.failed;
        }
        if (timedOut)
            break;
    }
    if (!timedOut && r.failed == 0)
    {
        if (copy_file_non_destructive(srcIdx, host / L"CampaignsSave.sav"))
        {
            ++r.files;
            r.why = SeedWhy::copied;
        }
        else
        {
            ++r.failed;
        }
    }
    if (r.why != SeedWhy::copied)
    {
        // Without the index the copied slots are orphans that would also make the store look seeded: remove them.
        r.partial = true;
        r.why = timedOut ? SeedWhy::time_budget : SeedWhy::copy_failed;
        const bool attempted = r.files > 0 || r.failed > 0;
        for (const auto &p : made)
            fs::remove(p, ec);
        r.files = 0;
        // A failed copy, or a deadline already spent before this store got a turn, is tried again next boot; a
        // copy that ran out of time part-way is not, so a save set too big for the deadline does not stall every boot.
        if (r.why == SeedWhy::copy_failed || !attempted)
            return r;
    }
    write_marker();
    return r;
}
} // namespace csx

namespace s2m_csave
{
void want_store(csx::Store st);
csx::Store active_store();
} // namespace s2m_csave
