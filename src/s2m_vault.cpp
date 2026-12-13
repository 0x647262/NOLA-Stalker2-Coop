#include "s2m_vault.h"
#include "nola_fastcdc.h"
#include "nola_fs.h"
#include "s2m_csave_logic.h"
#include "s2m_savescan_logic.h"
#include "s2m_damage.h"
#include "s2m_lock.h"
#include "s2m_oodle.h"
#include "s2m_quest.h"
#include "s2m_quest_kit_logic.h"
#include "s2m_save.h"
#include "s2m_savefile.h"
#include "s2m_text.h"
#include "s2m_vault_backup.h"
#include "s2m_vault_meta.h"
#include "s2m_wpkg.h"
#include "s2n_save_api.h"
#include "s2r_eos.h"
#include "s2r_steam.h"
#include "s2r_x0.h"
#ifndef S2M_VAULT_TEST
#include "s2r_net.h"
#endif
#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_hot.h"
#include "s2x_hot_reg.h"
#include "s2x_hot_logic.h"
#include "s2x_istate.h"
#include "s2x_istate_nat.h"
#include "s2x_modbus.h"
#include "s2x_modsub.h"
#include "s2n_join_api.h"
#include "nola_hash.h"
#include "nola_utf.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

extern "C" void s2m_vault_no_reanchor_dose()
{
}
#pragma comment(linker, "/alternatename:s2m_loadscreen_reanchor_dose=s2m_vault_no_reanchor_dose")
extern "C" void s2m_vault_no_damage_enqueue(const char *, const wchar_t *)
{
}
extern "C" void s2m_vault_no_damage_load(const char *, const wchar_t *)
{
}
#pragma comment(linker, "/alternatename:s2m_damage_on_save_enqueue=s2m_vault_no_damage_enqueue")
#pragma comment(linker, "/alternatename:s2m_damage_on_world_load=s2m_vault_no_damage_load")

namespace s2m
{
std::vector<std::string> world_export_dobj_broken();
void world_restore_dobj_broken(const std::vector<std::string> &keys);
} // namespace s2m

namespace s2m_items
{
void roleChanged();
}

namespace s2m_session
{
std::string mod_status();
}

namespace s2m_vault
{
namespace
{
constexpr size_t kChunk = 200;
constexpr int kMaxChunks = 512;
constexpr int kMaxVsModChunks = 4096; // #VS M| carries the binary mod blob (<= 2 MB raw, b64 in 700 B chunks)
constexpr double kKickGap = 0.35;
constexpr double kTxTimeout = 25.0;
constexpr double kTxAbsTimeout = 90.0;
constexpr double kLockHbTimeout = 5.0;
// Client upload idle limit. Kept well under kLockCommitTimeout so the Host outlives one Client retry window.
constexpr double kClientCommitTimeout = 18.0;
// Host drops a stalled commit only after the Client's single retry window has passed.
constexpr double kLockCommitTimeout = 28.0;
constexpr double kLockCommitAbsTimeout = 90.0;
constexpr double kPeriodicGap = 30.0;

x0::Flag F_on("hostinvsave");
x0::Flag F_stash("sharedstash");
x0::Flag F_modsub("vaultmodsub");
x0::Flag F_loadswap("loadswap");

bool enabled()
{
    return F_on.i() == 1;
}
bool stash_on()
{
    return F_stash.i() == 1;
}
bool modsub_on()
{
    return F_modsub.i() == 1;
}
bool loadswap_on()
{
    return F_loadswap.i() == 1;
}

std::wstring wide(std::string_view s)
{
    return nola::utf::u2w(s);
}

bool tok_ok(const std::string &s, size_t maxLen = 64)
{
    if (s.empty() || s.size() > maxLen)
        return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-'))
            return false;
    return true;
}

bool ieq_ascii(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z')
            ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z')
            cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb)
            return false;
    }
    return true;
}

std::string sub8(const std::string &s)
{
    return s.size() <= 8 ? s : s.substr(0, 8);
}

std::vector<std::string> split(std::string_view s, char sep)
{
    std::vector<std::string> out;
    size_t p = 0;
    while (true)
    {
        size_t e = s.find(sep, p);
        if (e == std::string_view::npos)
        {
            out.emplace_back(s.substr(p));
            break;
        }
        out.emplace_back(s.substr(p, e - p));
        p = e + 1;
    }
    return out;
}

std::vector<std::string> chunk_str(const std::string &data)
{
    std::vector<std::string> c;
    if (data.empty())
    {
        c.push_back("");
        return c;
    }
    for (size_t i = 0; i < data.size(); i += kChunk)
        c.push_back(data.substr(i, std::min(kChunk, data.size() - i)));
    return c;
}

bool parse_chunk_hdr(std::string_view idxTot, int &idx, int &tot, int maxTot = kMaxChunks)
{
    auto it = split(idxTot, '/');
    if (it.size() != 2)
        return false;
    idx = std::atoi(it[0].c_str());
    tot = std::atoi(it[1].c_str());
    return tot > 0 && tot <= maxTot && idx >= 0 && idx < tot;
}

std::string join_tail(const std::vector<std::string> &f, size_t start)
{
    std::string out = f[start];
    for (size_t k = start + 1; k < f.size(); ++k)
    {
        out += '|';
        out += f[k];
    }
    return out;
}

enum class StashLock : uint8_t
{
    Idle = 0,
    Open = 1,
    Syncing = 2
};

const char *stash_lock_name(StashLock s)
{
    switch (s)
    {
    case StashLock::Idle:
        return "idle";
    case StashLock::Open:
        return "open";
    case StashLock::Syncing:
        return "syncing";
    }
    return "idle";
}

StashLock parse_stash_lock(int v)
{
    if (v == 1)
        return StashLock::Open;
    if (v == 2)
        return StashLock::Syncing;
    return StashLock::Idle;
}

using nola::lf_q;

enum class AckRes
{
    ignored,
    advanced,
    completed
};

struct ChunkTx
{
    bool on = false;
    uint64_t id = 0;
    std::vector<std::string> chunks;
    int idx = 0;
    double startedAt = 0;
    double progressAt = 0; // refreshed only when ack() advances to a new chunk index
    double kickAt = 0;

    void start(uint64_t newId, std::vector<std::string> c, double now)
    {
        on = true;
        id = newId;
        chunks = std::move(c);
        idx = 0;
        startedAt = now;
        progressAt = now;
        kickAt = now;
    }

    void start_empty(uint64_t newId, double now)
    {
        on = true;
        id = newId;
        chunks.clear();
        idx = 0;
        startedAt = now;
        progressAt = now;
        kickAt = now;
    }

    void reset()
    {
        on = false;
        chunks.clear();
        idx = 0;
    }

    AckRes ack(uint64_t ackId, int ackIdx, double now, size_t *outCount = nullptr)
    {
        if (!on || id != ackId || ackIdx != idx)
            return AckRes::ignored;
        ++idx;
        progressAt = now;
        kickAt = now;
        if (idx >= (int)chunks.size())
        {
            if (outCount)
                *outCount = chunks.size();
            on = false;
            chunks.clear();
            return AckRes::completed;
        }
        return AckRes::advanced;
    }

    bool timed_out(double now, double limit = kTxTimeout) const
    {
        return on && ((now - progressAt > limit) || (now - startedAt > kTxAbsTimeout));
    }

    bool due_kick(double now)
    {
        if (!on || now - kickAt < kKickGap)
            return false;
        kickAt = now;
        return true;
    }

    bool has_chunk() const
    {
        return on && idx >= 0 && idx < (int)chunks.size();
    }

    std::string frame() const
    {
        return std::to_string(idx) + "/" + std::to_string((int)chunks.size()) + "|" + chunks[(size_t)idx];
    }
};

struct ChunkRx
{
    bool on = false;
    uint64_t id = 0;
    int tot = 0;
    int got = 0;
    std::vector<std::string> chunks;
    std::vector<uint8_t> have;
    int lastAck = -1;
    double ackUntil = 0;
    double at = 0;

    void begin(uint64_t newId, int total, double now)
    {
        on = true;
        id = newId;
        tot = total;
        got = 0;
        chunks.assign((size_t)total, {});
        have.assign((size_t)total, 0);
        at = now;
    }

    bool is_done_dup(uint64_t reqId, int total) const
    {
        return !on && id == reqId && lastAck >= total - 1;
    }

    void bump_ack(double now, double ttl)
    {
        ackUntil = now + ttl;
    }

    void set_ack(uint64_t ackId, int ackIdx, double now, double ttl)
    {
        id = ackId;
        lastAck = ackIdx;
        ackUntil = now + ttl;
    }

    bool accept(int idx, std::string &&chunk, double now, double ackTtl = 0.0)
    {
        if (idx >= 0 && idx < tot && !have[(size_t)idx])
        {
            have[(size_t)idx] = 1;
            chunks[(size_t)idx] = std::move(chunk);
            ++got;
        }
        lastAck = idx;
        if (ackTtl > 0.0)
            ackUntil = now + ackTtl;
        at = now;
        return got >= tot;
    }

    std::string take()
    {
        std::string full;
        for (auto &c : chunks)
            full += c;
        on = false;
        chunks.clear();
        have.clear();
        return full;
    }

    void abort()
    {
        on = false;
        chunks.clear();
        have.clear();
    }

    void reset()
    {
        abort();
        lastAck = -1;
        ackUntil = 0;
    }

    bool expire(double now, double limit = kTxTimeout)
    {
        if (!on || now - at <= limit)
            return false;
        abort();
        return true;
    }

    bool ack_active(double now) const
    {
        return lastAck >= 0 && now < ackUntil;
    }
};

int count_recs(const std::string &payload)
{
    int n = 0;
    for (char c : payload)
        if (c == ';')
            ++n;
    return n;
}

bool is_intrinsic_sid(const std::string &sid)
{
    if (sid.empty())
        return true;
    static const std::unordered_set<std::string> kIntr = {
        "Bolt",      "Item_Bolt",  "GunKnife",         "Knife",  "PlayerKnife",  "PDA",
        "PlayerPDA", "Flashlight", "PlayerFlashlight", "Guitar", "PlayerGuitar", "GunPM_SP"};
    if (kIntr.count(sid) > 0)
        return true;
    if (sid.size() >= 6 && sid.compare(0, 6, "Quest_") == 0)
        return true;
    return false;
}

bool is_protected_item(uint32_t uid, const std::string &sid)
{
    if (is_intrinsic_sid(sid))
        return true;
    if (uid != 0 && uid < 0xfffffff0u && s2x_isn::is_quest_item(uid))
        return true;
    if (s2m_quest::is_quest_item(sid))
        return true;
    return false;
}

x0::Ref local_pawn()
{
    x0::Ref pc = x0::first_of(L"PC");
    if (!pc)
        pc = x0::first_of(L"PlayerController");
    x0::Ref pw;
    if (pc && x0::prop<x0::Ref>(pc, "Pawn", pw) && pw.valid())
        return pw;
    pw = x0::first_of(L"BP_Stalker2Character_C");
    return pw.valid() ? pw : x0::Ref{};
}

bool close_loot_ui()
{
    x0::Ref pw = local_pawn();
    if (pw && x0::call0(pw, L"CloseLootMenu"))
        return true;
    x0::Ref pc = x0::first_of(L"PlayerController");
    if (!pc)
        pc = x0::first_of(L"PC");
    return pc && x0::call0(pc, L"CloseLootMenu");
}

bool get_money(const x0::Ref &pw, long long &out)
{
    if (!pw)
        return false;
    x0::Call c(pw, L"GetMoney");
    if (!c.run())
        return false;
    out = (long long)std::llround((double)c.rf());
    return true;
}

bool mod_money(const x0::Ref &pw, long long delta)
{
    if (!pw)
        return false;
    if (delta == 0)
        return true;
    x0::Call c(pw, L"ModifyMoney");
    c.i(L"Delta", delta);
    return c.run();
}

bool get_hp(const x0::Ref &pw, int &out)
{
    if (!pw)
        return false;
    x0::Call c(pw, L"GetHP");
    if (!c.run())
        return false;
    out = (int)std::lround((double)c.rf());
    return true;
}

bool call_get_f(const x0::Ref &pw, const wchar_t *fn, float &out)
{
    if (!pw)
        return false;
    x0::Call c(pw, fn);
    if (!c.run())
        return false;
    out = c.rf();
    return true;
}

bool call_set_f(const x0::Ref &pw, const wchar_t *fn, const wchar_t *arg, float v)
{
    if (!pw)
        return false;
    x0::Call c(pw, fn);
    c.f(arg, v);
    return c.run();
}

bool call_set_i(const x0::Ref &pw, const wchar_t *fn, const wchar_t *arg, int64_t v)
{
    if (!pw)
        return false;
    x0::Call c(pw, fn);
    c.i(arg, v);
    return c.run();
}

std::wstring norm_rel(std::wstring rel)
{
    for (wchar_t &c : rel)
        if (c == L'/')
            c = L'\\';
    return rel;
}

struct CloudMirrorState : cloud::MirrorQueue
{
    PTP_WORK work = nullptr;
    meta::WorkGate gate; // guarded by mu: one pool callback at a time drains `pending`
    bool restoreDone = false;
    std::wstring lastMirrorDir;
} CM;

bool is_win_dir(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool resolve_save_plat_dir(std::wstring &platDirOut, std::wstring &wcdOut)
{
    platDirOut.clear();
    wcdOut.clear();
    std::string dir, stamp, plat;
    if (!s2n_save_api_info(&dir, &stamp, &plat, nullptr) || dir.empty())
        return false;
    std::wstring wdir = wide(dir);
    if (!wdir.empty() && !csx::is_sep(wdir.back()))
        wdir.push_back(L'\\');
    std::wstring wcd = wide(x0::fs("coopsavedir", "SaveGamesNOLA"));
    std::wstring dummy;
    if (!csx::coop_path(L"SaveGames\\", wcd, dummy))
        wcd = L"SaveGamesNOLA";
    std::wstring wplat = wide(plat);
    if (wplat.empty())
    {
        if (is_win_dir(wdir + L"STEAM\\" + wcd + L"\\Host\\NolaMeta") || is_win_dir(wdir + L"STEAM\\" + wcd) ||
            is_win_dir(wdir + L"STEAM\\SaveGames") || is_win_dir(wdir + L"STEAM"))
            wplat = L"STEAM";
        else if (is_win_dir(wdir + L"NULL\\" + wcd + L"\\Host\\NolaMeta") || is_win_dir(wdir + L"NULL\\" + wcd) ||
                 is_win_dir(wdir + L"NULL\\SaveGames") || is_win_dir(wdir + L"NULL"))
            wplat = L"NULL";
        else
            return false;
    }
    platDirOut = wdir + wplat;
    wcdOut = wcd;
    return true;
}

std::wstring resolve_mirror_dir()
{
    std::wstring platDir, wcd;
    if (!resolve_save_plat_dir(platDir, wcd))
        return {};
    return platDir + L"\\" + wcd + L"\\Host\\NolaMeta\\";
}

bool is_active_host_store(std::wstring *hostRootOut = nullptr)
{
    if (hostRootOut)
        hostRootOut->clear();
    std::wstring platDir, wcd;
    if (!resolve_save_plat_dir(platDir, wcd))
        return false;
    std::wstring curFolder;
    (void)s2n_save_api_folder(&curFolder);
    const bool coopSavesOff = x0::fi("coopsaves", 1) == 0;
    const csx::Store st = csx::detect_store(curFolder, wcd);
    if (st == csx::Store::coop_host)
    {
        if (hostRootOut)
            *hostRootOut = platDir + L"\\" + wcd + L"\\Host\\";
        return true;
    }
    if (coopSavesOff && x0::is_host())
    {
        if (hostRootOut)
            *hostRootOut = platDir + L"\\" + wcd + L"\\Host\\";
        return false; // coopsaves=0 while hosting: NolaMeta writes allowed, GC strictly disabled!
    }
    return false;
}

// Root of the active coop store (<...>\Host\) or empty when the save API/platform dir is unavailable.
std::wstring active_host_root()
{
    std::wstring hostRoot;
    (void)is_active_host_store(&hostRoot);
    if (hostRoot.empty())
    {
        std::wstring platDir, wcd;
        if (resolve_save_plat_dir(platDir, wcd))
            hostRoot = platDir + L"\\" + wcd + L"\\Host\\";
    }
    return hostRoot;
}

// FILETIME (1601, 100 ns) of the unix epoch. Shared by every unix-time conversion in this file (load stamp,
// .sav write times, NolaMeta save stamp).
constexpr uint64_t kUnixEpochFiletime = 116444736000000000ULL;

// Size and write time (unix ms) of a file, false when it cannot be stat'ed.
bool stat_file_unix_ms(const std::wstring &path, uint64_t &size, uint64_t &mtimeMs)
{
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) ||
        (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return false;
    const uint64_t ft =
        (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) | fad.ftLastWriteTime.dwLowDateTime;
    if (ft <= kUnixEpochFiletime)
        return false;
    size = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    mtimeMs = (ft - kUnixEpochFiletime) / 10000ULL;
    return true;
}

// Removes a NolaMeta file; a read-only attribute (a copied or cloud-restored file) must not keep a stale one alive.
bool delete_meta_file(const std::wstring &path)
{
    if (DeleteFileW(path.c_str()))
        return true;
    if (GetLastError() != ERROR_ACCESS_DENIED)
        return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_READONLY))
        return false;
    return SetFileAttributesW(path.c_str(), attrs & ~DWORD(FILE_ATTRIBUTE_READONLY)) && DeleteFileW(path.c_str());
}

bool write_binary_atomic(const std::filesystem::path &dst, std::span<const uint8_t> bytes)
{
    return !dst.empty() && nola::fs::write_atomic(dst, bytes, {.durable = true, .replace = true, .createDirs = true});
}

bool read_binary_all(const std::filesystem::path &src, std::vector<uint8_t> &out)
{
    out.clear();
    std::ifstream in(src, std::ios::binary | std::ios::ate);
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

std::string upper_hex32(std::string s)
{
    for (char &c : s)
        if (c >= 'a' && c <= 'f')
            c = static_cast<char>(c - 'a' + 'A');
    return s;
}

// xxh64 of a file's bytes, nullopt when it cannot be read.
std::optional<uint64_t> hash_file_xxh64(const std::wstring &path)
{
    std::vector<uint8_t> bytes;
    if (!read_binary_all(path, bytes))
        return std::nullopt;
    return nola::hash::xxh64(bytes.data(), bytes.size());
}

// Size, write time and content hash of a .sav that is (or may still be) being written: the three reads must agree
// with a stat taken after the hash, otherwise the file moved under us and the attempt is repeated.
// On success the bytes read can be handed on through `bytesOut`.
bool compute_sav_stamp(const std::wstring &path, uint64_t &size, uint64_t &mtimeMs, uint64_t &hash,
                       std::vector<uint8_t> *bytesOut = nullptr)
{
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        uint64_t s1 = 0, m1 = 0, s2 = 0, m2 = 0;
        std::vector<uint8_t> bytes;
        if (stat_file_unix_ms(path, s1, m1) && read_binary_all(path, bytes) && stat_file_unix_ms(path, s2, m2) &&
            s1 == s2 && m1 == m2 && bytes.size() == s1 && s1 > 0)
        {
            size = s1;
            mtimeMs = m1;
            hash = nola::hash::xxh64(bytes.data(), bytes.size());
            if (bytesOut)
                *bytesOut = std::move(bytes);
            return true;
        }
        if (attempt + 1 < 3)
            Sleep(50);
    }
    return false;
}

std::string slot_key(const std::string &hguid)
{
    std::string k = hguid;
    for (char &c : k)
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    return k;
}

// Host stash backup files (one per save) sit next to the save envelopes and live exactly as long as they do.
const wchar_t kStashBakPrefix[] = L"nola_stash_bak_";

#ifdef S2M_VAULT_TEST
void cdc_gc_probe();
#endif

// Callers hold CDC.ioMu: the scan and its deletes must not interleave with an envelope write or delete.
size_t run_nola_meta_gc(const std::wstring &hostRoot, bool isHostStore)
{
    if (!isHostStore || x0::fi("coopsaves", 1) == 0 || hostRoot.empty())
        return 0;
#ifdef S2M_VAULT_TEST
    cdc_gc_probe();
#endif
    const std::wstring dataDir = hostRoot + L"Data\\";
    const std::wstring metaDir = hostRoot + L"NolaMeta\\";

    std::unordered_set<std::string> dataHguids;
    const bool dataOpened = s2m_savescan::for_each_file(dataDir + L"*.sav", [&](const WIN32_FIND_DATAW &fd) {
        const std::wstring_view fn = fd.cFileName;
        if (fn.size() <= 4)
            return true;
        std::string stem = nola::utf::w2u(s2m_savescan::sav_stem(fn));
        if (tok_ok(stem, 40))
            dataHguids.insert(upper_hex32(stem));
        return true;
    });
    if (!dataOpened || dataHguids.empty())
        return 0;

    std::vector<meta::MetaGcEntry> entries;
    std::unordered_map<std::string, std::wstring> pathByKey;
    s2m_savescan::for_each_file(metaDir + L"nola_*.sav", [&](const WIN32_FIND_DATAW &fd) {
        std::wstring fn = fd.cFileName;
        if (fn.size() <= 9) // "nola_" + ".sav"
            return true;
        std::string stem = nola::utf::w2u(std::wstring_view(fn).substr(5, fn.size() - 9));
        if (!tok_ok(stem, 40))
            return true;
        std::string key = upper_hex32(stem);
        entries.push_back({key, s2m_savescan::mtime_of(fd)});
        pathByKey[key] = metaDir + fn;
        return true;
    });

    auto dels = meta::select_nola_meta_gc_deletes(true, 1, dataHguids, entries, 5);
    size_t deleted = 0;
    std::unordered_set<std::string> kept;
    for (const auto &e : entries)
        kept.insert(e.hguid);
    for (const std::string &k : dels)
    {
        auto it = pathByKey.find(k);
        if (it != pathByKey.end() && delete_meta_file(it->second))
        {
            ++deleted;
            kept.erase(k);
        }
    }
    // A stash backup stays while its save (.sav) or its envelope does.
    size_t bakDeleted = 0;
    const std::wstring bakPrefix = kStashBakPrefix;
    s2m_savescan::for_each_file(metaDir + bakPrefix + L"*.txt", [&](const WIN32_FIND_DATAW &fd) {
        std::wstring fn = fd.cFileName;
        if (fn.size() <= bakPrefix.size() + 4)
            return true;
        const std::string stem =
            nola::utf::w2u(std::wstring_view(fn).substr(bakPrefix.size(), fn.size() - bakPrefix.size() - 4));
        const std::string key = upper_hex32(stem);
        // LATEST holds backups made before a new game's first save; it has no .sav to keep it alive.
        if (key != "LATEST" && tok_ok(stem, 40) && !dataHguids.count(key) && !kept.count(key) &&
            delete_meta_file(metaDir + fn))
            ++bakDeleted;
        return true;
    });
    // Rolling copies of an envelope stay while its save (.sav) or its envelope does, and never more than kKeep.
    size_t copiesDeleted = 0;
    s2m_savescan::for_each_file(metaDir + L"nola_*.bak*", [&](const WIN32_FIND_DATAW &fd) {
        std::wstring guid;
        size_t n = 0;
        if (!meta_backup::parse_backup_name(fd.cFileName, guid, n))
            return true;
        const std::string stem = nola::utf::w2u(guid);
        const std::string key = upper_hex32(stem);
        const bool keep =
            n <= meta_backup::kKeep && tok_ok(stem, 40) && (dataHguids.count(key) != 0 || kept.count(key) != 0);
        if (!keep && delete_meta_file(metaDir + fd.cFileName))
            ++copiesDeleted;
        return true;
    });
    if (deleted > 0 || bakDeleted > 0 || copiesDeleted > 0)
        x0::logf("vault.meta_gc deleted=%zu stash_bak=%zu data_sav=%zu meta_sav=%zu copies=%zu", deleted, bakDeleted,
                 dataHguids.size(), entries.size(), copiesDeleted);
    return deleted + bakDeleted + copiesDeleted;
}

struct CdcState
{
    // One NolaMeta file operation. `key` + (enqSeq, ver) order it against every other operation on the same GUID:
    // enqSeq names the save write it belongs to (a newer enqueue supersedes all older ones), ver orders the writes
    // of one enqueue (the enqueue itself, the post-#VS rewrite, the post-write stamp).
    struct PendingMetaWrite
    {
        std::string key;
        std::wstring path;
        std::shared_ptr<const meta::EnvEnvelope> env; // null for a delete
        const char *delWhy = nullptr;                 // non-null: remove the file instead of writing it
        uint64_t enqSeq = 0;
        uint64_t ver = 0;
        std::wstring hostRootForGc;
        bool isHostStoreForGc = false;
    };
    struct PendingStamp
    {
        std::string key;
        uint64_t enqSeq = 0;
    };
    // Per save-slot (GUID) bookkeeping, guarded by CDC.mu.
    struct MetaSlot
    {
        std::wstring metaPath;
        std::wstring savPath;
        std::wstring hostRoot;
        bool isHostStore = false;
        uint64_t enqSeq = 0;       // latest enqueue (or delete) for this GUID
        uint64_t ver = 0;          // last version handed out
        uint64_t committedVer = 0; // last version written to (or deleted from) disk
        uint64_t diskSeq = 0;      // enqSeq of the envelope currently on disk (0 = unknown / older save)
        uint64_t enqueueUnixMs = 0;
        bool open = false; // the save-time rewrite may still replace the envelope (closed by a newer save or a load)
        const char *delWhy = nullptr; // set when the newest operation is a delete
        bool stamped = false;
        uint64_t savSize = 0, savMtimeMs = 0, savHash = 0;
        std::shared_ptr<const meta::EnvEnvelope> env; // latest queued envelope (recent slots only)
    };
    struct PendingIndex
    {
        std::string hguid;
        std::vector<uint8_t> raw;
    };

    std::mutex mu;
    std::mutex ioMu; // serializes NolaMeta file operations across worker threads; taken before mu, never under it
    PTP_WORK work = nullptr;
    std::atomic<bool> accepting{false};
    meta::WorkGate gate; // guarded by mu: one pool callback at a time drains the queues
    std::vector<PendingMetaWrite> metaWrites;
    std::vector<PendingStamp> stampQueue;
    std::unordered_map<std::string, MetaSlot> slots;
    uint64_t nextEnqSeq = 0;
    std::vector<PendingIndex> indexQueue;
    std::string preloadGuid;
    std::wstring preloadSavPath;
    uint32_t busy = 0;
    std::vector<nola::cdc::WorldIndex> ring; // newest at back, cap 6
} CDC;

constexpr size_t kCdcRingCap = 6;

void cdc_push_index_locked(nola::cdc::WorldIndex &&idx)
{
    if (idx.hguid.empty() || idx.raw.empty())
        return;
    for (auto it = CDC.ring.begin(); it != CDC.ring.end(); ++it)
    {
        // Slot GUIDs repeat across autosave overwrites, so only an identical raw payload (same digest) replaces
        // the older ring entry; a reused GUID with new contents is appended next to it.
        if (it->hguid == idx.hguid && it->contentId == idx.contentId)
        {
            CDC.ring.erase(it);
            break;
        }
    }
    CDC.ring.push_back(std::move(idx));
    if (CDC.ring.size() > kCdcRingCap)
        CDC.ring.erase(CDC.ring.begin(), CDC.ring.begin() + (CDC.ring.size() - kCdcRingCap));
}

bool sav_split_raw(const std::string &file, uint32_t &rawSize, std::string &stream)
{
    if (file.size() < 12)
        return false;
    const uint8_t *p = reinterpret_cast<const uint8_t *>(file.data());
    rawSize = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
              (static_cast<uint32_t>(p[3]) << 24);
    stream.assign(file.data() + 4, file.size() - 8);
    return true;
}

constexpr size_t kMetaSlotCap = 64;
constexpr size_t kMetaSlotEnvCap = 4; // slots that keep their envelope in RAM for the stamp/#VS rewrite

// Registers a new save write for `hguid` (or a delete when delWhy is set) and returns the op to queue. CDC.mu held.
CdcState::PendingMetaWrite cdc_new_slot_op_locked(const std::string &hguid, const std::wstring &hostRoot,
                                                  bool isHostStore, const char *delWhy)
{
    const std::string key = slot_key(hguid);
    // Only the newest save of the session can still be rewritten from the shadow: close the others, which also
    // lets the cap below evict slots that have nothing pending.
    for (auto &kv : CDC.slots)
        if (kv.first != key)
            kv.second.open = false;
    if (CDC.slots.size() >= kMetaSlotCap && CDC.slots.find(key) == CDC.slots.end())
    {
        for (auto it = CDC.slots.begin(); it != CDC.slots.end();)
            it = (!it->second.open && it->second.committedVer == it->second.ver) ? CDC.slots.erase(it) : std::next(it);
    }
    CdcState::MetaSlot &s = CDC.slots[key];
    s.metaPath = hostRoot + L"NolaMeta\\nola_" + wide(hguid) + L".sav";
    s.savPath = hostRoot + L"Data\\" + wide(hguid) + L".sav";
    s.hostRoot = hostRoot;
    s.isHostStore = isHostStore;
    s.enqSeq = ++CDC.nextEnqSeq;
    ++s.ver;
    s.stamped = false;
    s.savSize = s.savMtimeMs = s.savHash = 0;
    s.open = delWhy == nullptr;
    s.delWhy = delWhy;
    s.env.reset();
    CdcState::PendingMetaWrite w;
    w.key = key;
    w.path = s.metaPath;
    w.delWhy = delWhy;
    w.enqSeq = s.enqSeq;
    w.ver = s.ver;
    w.hostRootForGc = hostRoot;
    w.isHostStoreForGc = isHostStore;
    return w;
}

// Keeps the envelope of the kMetaSlotEnvCap most recent enqueues; older slots fall back to the enqueue-window proof.
void cdc_trim_slot_envs_locked()
{
    size_t withEnv = 0;
    for (const auto &kv : CDC.slots)
        withEnv += kv.second.env ? 1 : 0;
    while (withEnv > kMetaSlotEnvCap)
    {
        // A slot with an uncommitted operation keeps its envelope: a host load may have to write it itself.
        CdcState::MetaSlot *oldest = nullptr;
        for (auto &kv : CDC.slots)
            if (kv.second.env && kv.second.committedVer == kv.second.ver &&
                (!oldest || kv.second.enqSeq < oldest->enqSeq))
                oldest = &kv.second;
        if (!oldest)
            break;
        oldest->env.reset();
        --withEnv;
    }
}

// Writes (or deletes) one NolaMeta file, unless a newer operation on the same GUID has already gone through.
// The slot's stamp is injected at write time, so a rewrite queued before the stamp landed still carries it. With
// `gc` the directory GC is recorded for the caller to run once per root; without it the GC runs here.
void cdc_commit_meta(const CdcState::PendingMetaWrite &w, meta::GcOwed *gc = nullptr)
{
    std::lock_guard<std::mutex> io(CDC.ioMu);
    meta::EnvHeader hdr;
    uint64_t diskSeq = 0;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        auto it = CDC.slots.find(w.key);
        if (it == CDC.slots.end() ||
            meta::write_superseded(it->second.enqSeq, it->second.committedVer, w.enqSeq, w.ver))
            return;
        const CdcState::MetaSlot &s = it->second;
        diskSeq = s.diskSeq;
        if (w.env)
        {
            hdr = w.env->header;
            if (s.stamped && w.enqSeq == s.enqSeq)
            {
                hdr.sav_size = s.savSize;
                hdr.sav_mtime_ms = s.savMtimeMs;
                hdr.sav_hash = s.savHash;
            }
        }
    }
    bool ok = true;
    bool removed = false;
    size_t bytesOut = 0;
    if (w.delWhy)
    {
        removed = delete_meta_file(w.path);
        // A deliberate removal must not leave copies a later load could bring back.
        meta_backup::remove_all(w.path);
    }
    else
    {
        const std::vector<uint8_t> bytes = meta::encode_envelope_with_header(*w.env, hdr);
        bytesOut = bytes.size();
        if (meta_backup::rotate_before_write(w.path, bytes))
            NOLA_LOG_DEBUG("vault.meta_backup act=rotate save=%s seq=%llu ver=%llu", sub8(w.key).c_str(),
                           (unsigned long long)w.enqSeq, (unsigned long long)w.ver);
        ok = write_binary_atomic(w.path, bytes);
        // A failed first write for this save leaves the previous save's envelope on disk, which would be trusted as
        // exact for the slot on the next load: remove it. A failed rewrite of an envelope that already landed keeps
        // that (same-save) file.
        if (!ok && diskSeq != w.enqSeq)
            removed = delete_meta_file(w.path);
    }
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        auto it = CDC.slots.find(w.key);
        if (it != CDC.slots.end())
        {
            it->second.committedVer = std::max(it->second.committedVer, w.ver);
            if (w.delWhy || (!ok && removed))
                it->second.diskSeq = 0;
            else if (ok)
                it->second.diskSeq = w.enqSeq;
        }
    }
    if (w.delWhy)
    {
        if (removed)
            x0::logf("vault.meta_invalidate save=%s why=%s", sub8(w.key).c_str(), w.delWhy);
        return;
    }
    if (!ok)
    {
        x0::logf(x0::LogLevel::Warn, "vault.meta_write ok=0 save=%s seq=%llu ver=%llu", sub8(w.key).c_str(),
                 (unsigned long long)w.enqSeq, (unsigned long long)w.ver);
        if (removed)
            x0::logf("vault.meta_invalidate save=%s why=write_failed", sub8(w.key).c_str());
        return;
    }
    NOLA_LOG_DEBUG("vault.meta_write ok=1 save=%s seq=%llu ver=%llu stamped=%d bytes=%zu", sub8(w.key).c_str(),
                   (unsigned long long)w.enqSeq, (unsigned long long)w.ver, hdr.stamped() ? 1 : 0, bytesOut);
    if (gc)
        gc->add(w.hostRootForGc, w.isHostStoreForGc);
    else
        (void)run_nola_meta_gc(w.hostRootForGc, w.isHostStoreForGc);
}

// The .sav bytes a stamp job read, kept for the preload of the same slot in the same batch.
struct StampBytes
{
    std::string key;
    std::vector<uint8_t> bytes;
};

// Stamps the slot's envelope with the .sav that followed its enqueue and rewrites it. Runs on the CDC worker: the
// hash reads the whole file; `keep` receives those bytes when the job's slot is `keepKey`.
void cdc_commit_stamp(const CdcState::PendingStamp &sj, meta::GcOwed *gc, const std::string &keepKey, StampBytes *keep)
{
    std::wstring savPath;
    uint64_t enqueueMs = 0;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        auto it = CDC.slots.find(sj.key);
        if (it == CDC.slots.end() || it->second.enqSeq != sj.enqSeq || it->second.stamped || !it->second.env)
            return;
        savPath = it->second.savPath;
        enqueueMs = it->second.enqueueUnixMs;
    }
    uint64_t size = 0, mtimeMs = 0, hash = 0;
    std::vector<uint8_t> savBytes;
    const bool wantBytes = keep && !keepKey.empty() && sj.key == keepKey;
    if (!compute_sav_stamp(savPath, size, mtimeMs, hash, wantBytes ? &savBytes : nullptr))
    {
        x0::log_everyf(x0::LogLevel::Warn, "vault.meta_stamp_unreadable", 30.0,
                       "vault.meta_stamp ok=0 save=%s why=unreadable", sub8(sj.key).c_str());
        return;
    }
    // A watcher tick that still names the previous version of a reused slot lands before the new write; that file
    // is not this envelope's save.
    if (!meta::sav_mtime_in_window(enqueueMs, mtimeMs))
    {
        x0::logf("vault.meta_stamp ok=0 save=%s why=outside_window sav_at=%llu enq_at=%llu", sub8(sj.key).c_str(),
                 (unsigned long long)mtimeMs, (unsigned long long)enqueueMs);
        return;
    }
    CdcState::PendingMetaWrite w;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        auto it = CDC.slots.find(sj.key);
        if (it == CDC.slots.end() || it->second.enqSeq != sj.enqSeq || it->second.stamped || !it->second.env)
            return;
        CdcState::MetaSlot &s = it->second;
        s.stamped = true;
        s.savSize = size;
        s.savMtimeMs = mtimeMs;
        s.savHash = hash;
        w.key = sj.key;
        w.path = s.metaPath;
        w.env = s.env;
        w.enqSeq = s.enqSeq;
        w.ver = ++s.ver;
        w.hostRootForGc = s.hostRoot;
        w.isHostStoreForGc = s.isHostStore;
    }
    x0::logf("vault.meta_stamp ok=1 save=%s seq=%llu size=%llu sav_at=%llu", sub8(sj.key).c_str(),
             (unsigned long long)w.enqSeq, (unsigned long long)size, (unsigned long long)mtimeMs);
    if (wantBytes)
    {
        keep->key = sj.key;
        keep->bytes = std::move(savBytes);
    }
    cdc_commit_meta(w, gc);
}

// Makes the newest NolaMeta operation of one GUID land on disk before a host load reads it. The slot holds the
// newest operation whether it is still queued or already taken by the worker (which may be waiting behind other
// files), so it is committed here on the calling thread; whatever the worker then does with its copy is superseded.
void cdc_commit_pending_for(const std::string &key)
{
    CdcState::PendingMetaWrite w;
    bool have = false;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        for (auto it = CDC.metaWrites.begin(); it != CDC.metaWrites.end();)
            it = it->key == key ? CDC.metaWrites.erase(it) : std::next(it);
        auto it = CDC.slots.find(key);
        if (it != CDC.slots.end() && it->second.committedVer < it->second.ver && (it->second.env || it->second.delWhy))
        {
            const CdcState::MetaSlot &s = it->second;
            w.key = key;
            w.path = s.metaPath;
            w.env = s.env;
            w.delWhy = s.delWhy;
            w.enqSeq = s.enqSeq;
            w.ver = s.ver;
            w.hostRootForGc = s.hostRoot;
            w.isHostStoreForGc = s.isHostStore;
            have = true;
        }
    }
    if (have)
        cdc_commit_meta(w);
}

#ifdef S2M_VAULT_TEST
// Test support: while set, the worker thread holds each batch it has taken from the queues without committing it.
std::atomic<bool> g_cdcWorkerPause{false};
std::atomic<int> g_cdcCallbacks{0};
std::atomic<bool> g_cloudWorkerPause{false};
std::atomic<int> g_cloudCallbacks{0};
std::atomic<int> g_gcRuns{0};
std::atomic<int> g_gcUnlockedRuns{0};

// Called at the start of every directory GC: records whether another thread can still take the NolaMeta file lock
// (then the caller does not hold it).
void cdc_gc_probe()
{
    g_gcRuns.fetch_add(1);
    bool held = false;
    std::thread t([&held] {
        if (CDC.ioMu.try_lock())
            CDC.ioMu.unlock();
        else
            held = true;
    });
    t.join();
    if (!held)
        g_gcUnlockedRuns.fetch_add(1);
}
#endif

// `fromWorker`: the pool callback. It releases the work gate in the same critical section that sees the queues
// empty, so a request made after that submits a new callback and one made before is drained by this loop.
void cdc_drain_pending(bool fromWorker = false)
{
    for (;;)
    {
        std::vector<CdcState::PendingMetaWrite> writes;
        std::vector<CdcState::PendingStamp> stamps;
        std::vector<CdcState::PendingIndex> idxJobs;
        std::string loadGuid;
        std::wstring loadPath;
        {
            std::lock_guard<std::mutex> lk(CDC.mu);
            if (CDC.metaWrites.empty() && CDC.stampQueue.empty() && CDC.indexQueue.empty() && CDC.preloadGuid.empty())
            {
                if (fromWorker)
                    CDC.gate.idle();
                break;
            }
            writes.swap(CDC.metaWrites);
            stamps.swap(CDC.stampQueue);
            idxJobs.swap(CDC.indexQueue);
            loadGuid = std::move(CDC.preloadGuid);
            loadPath = std::move(CDC.preloadSavPath);
            CDC.preloadGuid.clear();
            CDC.preloadSavPath.clear();
            ++CDC.busy;
        }
        struct BusyGuard
        {
            ~BusyGuard()
            {
                std::lock_guard<std::mutex> lk(CDC.mu);
                if (CDC.busy > 0)
                    --CDC.busy;
            }
        } busyGuard;
#ifdef S2M_VAULT_TEST
        while (fromWorker && g_cdcWorkerPause.load(std::memory_order_acquire))
            Sleep(1);
#endif
        meta::GcOwed gc;
        StampBytes stampBytes;
        {
            // Only the newest operation per GUID needs to reach the disk; the older ones in the same batch are
            // superseded (cdc_commit_meta re-checks against what already committed).
            std::unordered_map<std::string, size_t> newest;
            for (size_t i = 0; i < writes.size(); ++i)
            {
                auto [it, fresh] = newest.try_emplace(writes[i].key, i);
                if (!fresh && meta::write_newer(writes[i].enqSeq, writes[i].ver, writes[it->second].enqSeq,
                                                writes[it->second].ver))
                    it->second = i;
            }
            for (size_t i = 0; i < writes.size(); ++i)
                if (newest[writes[i].key] == i)
                    cdc_commit_meta(writes[i], &gc);
        }
        const std::string preloadKey = loadGuid.empty() ? std::string() : slot_key(loadGuid);
        for (const auto &sj : stamps)
            cdc_commit_stamp(sj, &gc, preloadKey, &stampBytes);
        for (const meta::GcOwed::Root &r : gc.roots)
        {
            std::lock_guard<std::mutex> io(CDC.ioMu);
            (void)run_nola_meta_gc(r.path, r.isHostStore);
        }
        for (auto &job : idxJobs)
        {
            nola::cdc::WorldIndex wi = nola::cdc::build_index(std::move(job.hguid), std::move(job.raw));
            std::lock_guard<std::mutex> lk(CDC.mu);
            cdc_push_index_locked(std::move(wi));
        }
        if (!loadGuid.empty() && !loadPath.empty())
        {
            std::string fileBytes, rawStr, err, st;
            std::vector<uint8_t> rawDisk;
            uint32_t rs = 0;
            // A stamp job of this batch already read the same file: reuse its bytes.
            const bool reuse = !stampBytes.bytes.empty() && stampBytes.key == slot_key(loadGuid);
            if (reuse)
                rawDisk = std::move(stampBytes.bytes);
            if ((reuse || read_binary_all(loadPath, rawDisk)) && !rawDisk.empty())
            {
                fileBytes.assign(reinterpret_cast<const char *>(rawDisk.data()), rawDisk.size());
                if (sav_split_raw(fileBytes, rs, st) && rs >= 16 && rs <= 256u * 1024u * 1024u &&
                    s2m_oodle::ready(err) && s2m_oodle::codec().dec(st, rs, rawStr, err) && rawStr.size() == rs)
                {
                    std::vector<uint8_t> rawVec(rawStr.begin(), rawStr.end());
                    nola::cdc::WorldIndex wi = nola::cdc::build_index(loadGuid, std::move(rawVec));
                    std::lock_guard<std::mutex> lk(CDC.mu);
                    cdc_push_index_locked(std::move(wi));
                }
            }
        }
    }
}

VOID CALLBACK cdc_work_cb(PTP_CALLBACK_INSTANCE, PVOID, PTP_WORK)
{
#ifdef S2M_VAULT_TEST
    g_cdcCallbacks.fetch_add(1);
#endif
    cdc_drain_pending(true);
}

// CDC.mu held, after the caller queued its operation.
void cdc_submit_work_locked()
{
    if (!CDC.accepting.load(std::memory_order_acquire))
        return;
    if (!CDC.work)
        CDC.work = CreateThreadpoolWork(&cdc_work_cb, nullptr, nullptr);
    if (CDC.work && CDC.gate.request())
        SubmitThreadpoolWork(CDC.work);
}

// Mirrors the queued bridge files (taken.txt / art_taken.txt) into the Steam-Cloud NolaMeta directory. The save
// envelopes themselves are written directly by cdc_drain_pending.
size_t cloud_drain_pending(bool fromWorker = false)
{
    size_t batches = 0;
    for (;;)
    {
        std::unordered_map<std::wstring, cloud::PendingOp> batch;
        {
            std::lock_guard<std::mutex> lk(CM.mu);
            if (CM.pending.empty())
            {
                if (fromWorker)
                    CM.gate.idle();
                break;
            }
            batch.swap(CM.pending);
            nola::threads::stats().vault_q.store(0, std::memory_order_relaxed);
        }
#ifdef S2M_VAULT_TEST
        while (fromWorker && g_cloudWorkerPause.load(std::memory_order_acquire))
            Sleep(1);
#endif
        const std::wstring &bdir = x0::bridge_dir();
        const std::wstring mdir = resolve_mirror_dir();
        if (bdir.empty())
            continue;

        double minEnq = 0.0;
        for (const auto &kv : batch)
        {
            if (kv.second.enqueuedAt > 0.0 && (minEnq == 0.0 || kv.second.enqueuedAt < minEnq))
                minEnq = kv.second.enqueuedAt;
        }
        const double qWaitMs = minEnq > 0.0 ? std::max(0.0, (x0::now() - minEnq) * 1000.0) : 0.0;

        const auto t0 = std::chrono::steady_clock::now();
        cloud::BatchStats mirrorStats;
        if (!mdir.empty())
        {
            std::lock_guard<std::mutex> ioLk(CM.ioMu);
            mirrorStats =
                cloud::apply_batch_stats(std::filesystem::path(bdir), std::filesystem::path(mdir), batch, false, 0);
        }

        const auto t1 = std::chrono::steady_clock::now();
        const uint64_t ioUs =
            static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
        nola::threads::atomic_max(nola::threads::stats().vault_max_us, ioUs);
        const double ioMs = static_cast<double>(ioUs) / 1000.0;
        if (mirrorStats.fail > 0)
        {
            x0::logf(x0::LogLevel::Warn, "vault.io_slow files=%zu mirror_ok=%zu fail=%zu q_wait_ms=%.1f io_ms=%.1f",
                     batch.size(), mirrorStats.ok, mirrorStats.fail, qWaitMs, ioMs);
        }
        else if (ioMs > 25.0)
        {
            x0::log_everyf(x0::LogLevel::Warn, "vault.io_slow", 5.0,
                           "vault.io_slow files=%zu mirror_ok=%zu fail=%zu q_wait_ms=%.1f io_ms=%.1f", batch.size(),
                           mirrorStats.ok, mirrorStats.fail, qWaitMs, ioMs);
        }
        else
        {
            NOLA_LOG_DEBUG("vault.io_batch files=%zu mirror_ok=%zu fail=%zu q_wait_ms=%.1f io_ms=%.1f", batch.size(),
                           mirrorStats.ok, mirrorStats.fail, qWaitMs, ioMs);
        }
        ++batches;
    }
    return batches;
}

VOID CALLBACK cloud_work_cb(PTP_CALLBACK_INSTANCE, PVOID, PTP_WORK)
{
#ifdef S2M_VAULT_TEST
    g_cloudCallbacks.fetch_add(1);
#endif
    cloud_drain_pending(true);
}

void cloud_init_worker()
{
    {
        std::lock_guard<std::mutex> lk(CM.mu);
        CM.accepting.store(true, std::memory_order_release);
        // The gate belongs to the pool object: a live one may have a callback queued or running that still owns it.
        if (!CM.work)
        {
            CM.gate.reset();
            CM.work = CreateThreadpoolWork(&cloud_work_cb, nullptr, nullptr);
        }
    }
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        CDC.accepting.store(true, std::memory_order_release);
        if (!CDC.work)
        {
            CDC.gate.reset();
            CDC.work = CreateThreadpoolWork(&cdc_work_cb, nullptr, nullptr);
        }
    }
}

void quick_shutdown();

void cloud_shutdown_worker()
{
    s2r::x0_set_sx_ram_builder(nullptr);
    quick_shutdown();
    const auto t0 = std::chrono::steady_clock::now();
    PTP_WORK w = nullptr;
    {
        std::lock_guard<std::mutex> lk(CM.mu);
        CM.accepting.store(false, std::memory_order_release);
        w = CM.work;
        CM.work = nullptr;
    }
    if (w)
    {
        WaitForThreadpoolWorkCallbacks(w, FALSE);
        CloseThreadpoolWork(w);
        std::lock_guard<std::mutex> lk(CM.mu);
        CM.gate.reset();
    }
    PTP_WORK cw = nullptr;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        CDC.accepting.store(false, std::memory_order_release);
        cw = CDC.work;
        CDC.work = nullptr;
    }
    if (cw)
    {
        WaitForThreadpoolWorkCallbacks(cw, FALSE);
        CloseThreadpoolWork(cw);
        std::lock_guard<std::mutex> lk(CDC.mu);
        CDC.gate.reset();
    }
    const size_t drained = cloud_drain_pending();
    {
        // Only the envelopes must land before the DLL goes away. The save preload, index and stamp jobs would
        // read and decode whole saves for results nobody will use (a lost stamp falls back to the enqueue window).
        std::lock_guard<std::mutex> lk(CDC.mu);
        CDC.preloadGuid.clear();
        CDC.preloadSavPath.clear();
        CDC.indexQueue.clear();
        CDC.stampQueue.clear();
    }
    cdc_drain_pending();
    const double elapsedMs =
        static_cast<double>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count()) /
        1000.0;
    x0::logf("vault.io_shutdown drained=%zu elapsed_ms=%.1f", drained, elapsedMs);
}

void cloud_enqueue(const std::wstring &localRel)
{
    if (!x0::is_host() || localRel.empty() || !CM.accepting.load(std::memory_order_acquire))
        return;
    std::wstring rel = norm_rel(localRel);
    std::wstring savName;
    if (!cloud::local_to_mirror_name(rel, savName))
        return;
    cloud::PendingOp op;
    op.enqueuedAt = x0::now();
    std::lock_guard<std::mutex> lk(CM.mu);
    if (!CM.accepting.load(std::memory_order_acquire))
        return;
    CM.pending[rel] = std::move(op);
    const uint32_t q = static_cast<uint32_t>(CM.pending.size());
    nola::threads::stats().vault_q.store(q, std::memory_order_relaxed);
    nola::threads::atomic_max(nola::threads::stats().vault_hwm, q);
    if (!CM.work)
        CM.work = CreateThreadpoolWork(&cloud_work_cb, nullptr, nullptr);
    if (CM.work && CM.gate.request())
        SubmitThreadpoolWork(CM.work);
}

// -------------------------------------------------------------------------
// Shared Stash container capture & apply (full IState)
// -------------------------------------------------------------------------
bool stash_capture(uintptr_t ctr, std::string &payload)
{
    payload.clear();
    if (!ctr || !s2x_isn::ready())
        return false;
    std::vector<s2x_is::Inst> insts;
    if (!s2x_isn::list(ctr, false, true, insts))
        return false;
    std::vector<std::string> recs;
    recs.reserve(insts.size());
    for (const auto &it : insts)
    {
        if (it.n <= 0 || it.st.sid.empty())
            continue;
        if (it.uid != 0 && it.uid < 0xfffffff0u && s2x_isn::is_quest_item(it.uid))
            continue;
        // The starting kit is never shared: a copy of it in the payload would duplicate it on the other peer.
        if (s2m_quest_kit::base_kit(it.st.sid))
            continue;
        recs.push_back(std::to_string(it.n) + "|" + s2x_is::encSid(it.st));
    }
    std::sort(recs.begin(), recs.end());
    std::string out = "S1";
    for (const auto &r : recs)
    {
        out += ';';
        out += r;
    }
    payload = std::move(out);
    return true;
}

// The container's records after an apply, split by outcome. `unapplied` holds the records the container did not
// take, verbatim ("<n>|<encSid>"), so a later snapshot of the container can carry them through unchanged.
struct StashApplyRes
{
    bool ok = false;
    int wiped = 0, keptQ = 0, keptKit = 0, created = 0, fail = 0, skipped = 0, skipKit = 0;
    std::vector<std::string> unapplied;
    std::vector<std::string> wipedSids, createdSids, failSids; // failSids keeps the first 5 only
};

// Compact SID list for logs: the first `max` names, then "+N" for the rest, "-" when empty.
std::string sid_list(const std::vector<std::string> &v, size_t max)
{
    if (v.empty())
        return "-";
    std::string out;
    for (size_t i = 0; i < v.size() && i < max; ++i)
    {
        if (i)
            out += ',';
        out += v[i];
    }
    if (v.size() > max)
        out += "+" + std::to_string(v.size() - max);
    return out;
}

// The SID of a "<n>|<sid>=<state>" record, for diagnostics only.
std::string rec_sid(const std::string &rec)
{
    size_t a = rec.find('|');
    a = a == std::string::npos ? 0 : a + 1;
    size_t b = rec.find('=', a);
    return rec.substr(a, std::min<size_t>(b == std::string::npos ? rec.size() - a : b - a, 48));
}

// Records of two snapshots ("S1;<rec>;..."), compared as multisets: shared, and left over on each side.
struct StashDiff
{
    size_t onlyA = 0, onlyB = 0, shared = 0;
};

StashDiff stash_diff(const std::string &a, const std::string &b)
{
    std::unordered_map<std::string, int> left;
    size_t na = 0;
    for (auto &r : split(a, ';'))
        if (!r.empty() && r != "S1")
        {
            ++left[r];
            ++na;
        }
    StashDiff d;
    for (auto &r : split(b, ';'))
    {
        if (r.empty() || r == "S1")
            continue;
        auto it = left.find(r);
        if (it != left.end() && it->second > 0)
        {
            --it->second;
            ++d.shared;
        }
        else
            ++d.onlyB;
    }
    d.onlyA = na - d.shared;
    return d;
}

// A container snapshot ("S1;<rec>;...") plus records the container could not hold, in the canonical sorted order.
// A carried record the container already holds (matched by count) is not added a second time.
std::string stash_merge(const std::string &snap, const std::vector<std::string> &extra)
{
    if (extra.empty() || snap.rfind("S1", 0) != 0)
        return snap;
    std::vector<std::string> body;
    std::unordered_map<std::string, int> held;
    for (auto &r : split(snap, ';'))
        if (!r.empty() && r != "S1")
        {
            ++held[r];
            body.push_back(std::move(r));
        }
    for (const auto &r : extra)
    {
        auto it = held.find(r);
        if (it != held.end() && it->second > 0)
            --it->second;
        else
            body.push_back(r);
    }
    std::sort(body.begin(), body.end());
    std::string out = "S1";
    for (const auto &r : body)
    {
        out += ';';
        out += r;
    }
    return out;
}

// `have` (the container's current snapshot) switches to add mode: nothing is wiped and only the payload records the
// container lacks are created.
StashApplyRes stash_apply(uintptr_t ctr, uint64_t widgetAddr, const std::string &payload, const char *who, uint64_t ver,
                          const std::string *have = nullptr)
{
    StashApplyRes res;
    if (!ctr || !s2x_isn::ready() || payload.rfind("S1", 0) != 0)
        return res;
    const auto recs = split(payload, ';');
    if (recs.empty() || recs[0] != "S1")
        return res;

    struct Want
    {
        long long n;
        s2x_is::IState st;
        const std::string *raw;
    };
    std::vector<Want> want;
    std::unordered_map<std::string, int> held;
    if (have)
        for (auto &r : split(*have, ';'))
            if (!r.empty() && r != "S1")
                ++held[r];
    for (size_t i = 1; i < recs.size(); ++i)
    {
        if (recs[i].empty())
            continue;
        if (have)
        {
            auto it = held.find(recs[i]);
            if (it != held.end() && it->second > 0)
            {
                --it->second;
                continue;
            }
        }
        const auto f = split(recs[i], '|');
        const long long n = f.size() >= 2 ? std::strtoll(f[0].c_str(), nullptr, 10) : 0;
        s2x_is::IState st;
        if (n > 0 && s2x_is::decSid(f[1], st) && !st.sid.empty())
        {
            // A payload from before the starting kit was left out of it may still carry the record.
            if (s2m_quest_kit::base_kit(st.sid))
            {
                ++res.skipKit;
                continue;
            }
            want.push_back({n, std::move(st), &recs[i]});
            continue;
        }
        ++res.skipped;
        if (res.failSids.size() < 5)
            res.failSids.push_back(rec_sid(recs[i]));
        if (n > 0)
            res.unapplied.push_back(recs[i]);
    }

    std::vector<s2x_is::Inst> cur;
    if (!have && s2x_isn::list(ctr, false, false, cur))
    {
        for (const auto &it : cur)
        {
            if (it.n <= 0)
                continue;
            if (it.uid != 0 && it.uid < 0xfffffff0u && s2x_isn::is_quest_item(it.uid))
            {
                ++res.keptQ;
                continue;
            }
            // The starting kit is not part of the shared payload, so a wipe must not delete it either.
            if (s2m_quest_kit::base_kit(it.st.sid))
            {
                ++res.keptKit;
                continue;
            }
            long long done = 0;
            if (s2x_isn::remove(ctr, it.uid, it.n, done) && done > 0)
            {
                ++res.wiped;
                res.wipedSids.push_back(it.st.sid);
            }
        }
    }
    for (const auto &w : want)
    {
        uint32_t uid = 0;
        if (s2x_isn::create(ctr, w.st, w.n, uid))
        {
            ++res.created;
            res.createdSids.push_back(w.st.sid);
            continue;
        }
        ++res.fail;
        if (res.failSids.size() < 5)
            res.failSids.push_back(w.st.sid);
        if (uid != 0)
        {
            // A half-built copy would be captured next to the verbatim record that is carried instead.
            long long done = 0;
            (void)s2x_isn::remove(ctr, uid, w.n, done);
        }
        res.unapplied.push_back(*w.raw);
    }
    if (widgetAddr)
        s2m_items_refresh_widget(widgetAddr);
    x0::logf(res.fail + res.skipped > 0 ? x0::LogLevel::Warn : x0::LogLevel::Info,
             "stash.apply ok=1 who=%s mode=%s ver=%llu wiped=%d kept_q=%d kept_kit=%d created=%d fail=%d skip=%d "
             "unapplied=%zu skip_kit=%d wiped_sids=%s created_sids=%s fail_sids=%s",
             who, have ? "add" : "wipe", (unsigned long long)ver, res.wiped, res.keptQ, res.keptKit, res.created,
             res.fail, res.skipped, res.unapplied.size(), res.skipKit, sid_list(res.wipedSids, 8).c_str(),
             sid_list(res.createdSids, 8).c_str(), sid_list(res.failSids, 5).c_str());
    // The summary above names the first 8; the full lists are on Debug.
    if (res.wipedSids.size() > 8 || res.createdSids.size() > 8)
        x0::logf(x0::LogLevel::Debug, "stash.apply_sids who=%s ver=%llu wiped_sids=%s created_sids=%s", who,
                 (unsigned long long)ver, sid_list(res.wipedSids, SIZE_MAX).c_str(),
                 sid_list(res.createdSids, SIZE_MAX).c_str());
    res.ok = true;
    return res;
}

// -------------------------------------------------------------------------
// Host stash backup ring: the last kStashBakGens container states the Host's stash held before a wipe (and
// payloads set aside instead of applied), one text file per save next to its NolaMeta envelope.
//   <unix ms> TAB <kind> TAB <items> LF <payload> ... (oldest first)
// -------------------------------------------------------------------------
constexpr size_t kStashBakGens = 5;

struct StashBak
{
    uint64_t unixMs = 0;
    std::string kind; // "host": the container before a wipe; "payload": a payload set aside unapplied
    std::string payload;
    std::string guid; // owning save, filled when read
};

std::wstring stash_bak_dir()
{
    const std::wstring root = active_host_root();
    return root.empty() ? std::wstring() : root + L"NolaMeta\\";
}

std::wstring stash_bak_file(const std::string &guid)
{
    return stash_bak_dir() + kStashBakPrefix + wide(tok_ok(guid, 40) ? slot_key(guid) : std::string("LATEST")) +
           L".txt";
}

std::vector<StashBak> stash_bak_read(const std::wstring &path, const std::string &guid)
{
    std::vector<StashBak> out;
    std::vector<uint8_t> raw;
    if (path.empty() || !read_binary_all(path, raw))
        return out;
    const std::string text(raw.begin(), raw.end());
    for (const auto &line : split(text, '\n'))
    {
        const auto f = split(line, '\t');
        if (f.size() < 4 || f[3].rfind("S1", 0) != 0)
            continue;
        StashBak b;
        b.unixMs = std::strtoull(f[0].c_str(), nullptr, 10);
        b.kind = f[1];
        b.payload = f[3];
        b.guid = guid;
        out.push_back(std::move(b));
    }
    return out;
}

// Appends one generation (dropping the oldest past kStashBakGens). Returns the generation number (1 = oldest kept),
// or 0 when nothing was written; `why` names the reason.
int stash_bak_push(const std::string &guid, const char *kind, const std::string &payload, const char *&why)
{
    why = "";
    const std::wstring path = stash_bak_file(guid);
    if (stash_bak_dir().empty())
    {
        why = "no_dir";
        return 0;
    }
    auto gens = stash_bak_read(path, guid);
    if (!gens.empty() && gens.back().payload == payload && gens.back().kind == kind)
    {
        why = "same";
        return 0;
    }
    StashBak b;
    b.unixMs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count());
    b.kind = kind;
    b.payload = payload;
    gens.push_back(std::move(b));
    if (gens.size() > kStashBakGens)
        gens.erase(gens.begin(), gens.end() - static_cast<std::ptrdiff_t>(kStashBakGens));
    std::string text;
    for (const auto &g : gens)
        text += std::to_string(g.unixMs) + "\t" + g.kind + "\t" + std::to_string(count_recs(g.payload)) + "\t" +
                g.payload + "\n";
    if (!write_binary_atomic(path,
                             std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(text.data()), text.size())))
    {
        why = "write";
        return 0;
    }
    return static_cast<int>(gens.size());
}

// Every generation in the NolaMeta directory across saves, newest first.
std::vector<StashBak> stash_bak_all()
{
    std::vector<StashBak> all;
    const std::wstring dir = stash_bak_dir();
    if (dir.empty())
        return all;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        const std::wstring name = it->path().filename().wstring();
        const size_t pl = wcslen(kStashBakPrefix);
        if (name.size() <= pl + 4 || name.compare(0, pl, kStashBakPrefix) != 0 ||
            name.compare(name.size() - 4, 4, L".txt") != 0)
            continue;
        auto g = stash_bak_read(it->path().wstring(), nola::utf::w2u(name.substr(pl, name.size() - pl - 4)));
        all.insert(all.end(), std::make_move_iterator(g.begin()), std::make_move_iterator(g.end()));
    }
    std::stable_sort(all.begin(), all.end(), [](const StashBak &a, const StashBak &b) { return a.unixMs > b.unixMs; });
    return all;
}

// -------------------------------------------------------------------------
// Host state
// -------------------------------------------------------------------------
struct HostView
{
    // Incoming inventory upload (#VB S)
    ChunkRx rx;
    std::string rxGuid, rxCkey;

    // Outgoing inventory restore (#VA R / E)
    ChunkTx tx;
    bool txEmpty = false;
    bool preClientClone = false;
    std::string txGuid, txSrc;

    // Outgoing inventory snapshot request (#VA Q)
    bool askOn = false;
    uint64_t askSeq = 0;
    std::string askGuid;
    double askAt = 0;
    double periodicAt = 0;

    // Shared stash per-view sync (#VA SR / TA / SE, #VB TK / TS / SP)
    uint64_t stClientVer = 0;
    ChunkTx stTx;
    uint64_t stSeSeq = 0;
    uint64_t stSeVer = 0;
    double stSeUntil = 0;
    uint64_t stSpLogSeq = 0;
    double stSpLogAt = 0;

    ChunkRx stRx;
    uint64_t stRxDoneVer = 0;

    // Shared stash lock claim state (#SC)
    int scMode = 0;
    uint64_t scSeq = 0;
    uint64_t scCver = 0;
    double scAt = 0;
    double stDenyLogAt = -1e9;

    // Clean-Sheet RAM Shadow stream (#VS)
    std::string ckey;
    ChunkRx vsIRx;
    ChunkRx vsMRx;
    std::string vsICid, vsICkey, vsMCid, vsMCkey;
    uint64_t vsLastISeq = 0;
    uint64_t vsLastMSeq = 0;
    std::string vsAckStr;
    double vsAckUntil = 0;
    // Host fence. Set whenever the Host timeline moves under the peers (save load / rollback) and cleared
    // only once this peer confirms it finished restoring onto Host's current H.curGuid (#VB P). While it stands,
    // the peer's #VS I|/M| stream belongs to the previous save and must not be merged into H.shadow.
    bool vsFence = false;
    double vsFenceAt = 0;
    double vsFenceLogAt = -1e9;
};

struct HostStash
{
    uint64_t ver = 0;
    uint64_t hostAppliedVer = 0;
    std::string payload;
    // The payload descends from a capture of the Host's own container. Only such a payload may replace it.
    bool hostBase = false;
    // Records the last apply could not put into the Host's container; they ride along into the next payload.
    std::vector<std::string> unapplied;
    bool isOpen = false;
    bool baselined = false;       // openSnap is a real capture of the open container
    bool closeCapUnknown = false; // the last close could not be captured: its edits are unknown
    uintptr_t lastCtr = 0;        // container of the last open tick, for the final capture on close
    int capFails = 0;
    bool hintShown = false;
    std::string openSnap, liveSnap;
    double lastPollAt = 0;

    // Authoritative 1-at-a-time lock (#SS)
    int lockHolder = -1; // -1 free, 0 host, >0 client pid
    int lockView = -1;   // view index if client holds, -1 otherwise
    StashLock lockState = StashLock::Idle;
    uint64_t lockCommitSeq = 0;
    double lockStartedAt = 0;  // set when the commit lock is acquired or enters Syncing
    double lockProgressAt = 0; // refreshed only when a new TS| chunk index is accepted
    double lockHbAt = 0;
    double hostBlockToastAt = -1e9;
    int hostBlockedOpens = 0;
};

std::mutex g_shadowMu;
std::mutex g_cdcClientMu;
std::string g_cdcClientHguid;
std::vector<uint8_t> g_cdcClientRaw;

struct HostState
{
    std::string curGuid = "latest";
    std::string curCid;
    int curKh = -1;
    bool hostLoadBusy = false;
    bool loadBeginsBusy = false;
    int lastLoadBegins = -1;
    uint64_t nextSeq = 1;
    HostView v[x0::kMaxClients];
    HostStash stash;
    int savedN = 0, servedN = 0, emptyN = 0;

    std::unordered_map<std::string, std::map<std::string, meta::EnvPlayer>> shadow; // [cid][ckey]
    // Client records the Host stored for a save when that save was written (newest last, bounded). A load of the
    // exact same guid that finds no usable .nola_meta restores from here instead of wiping the shadow.
    struct SavedPlayers
    {
        std::string guid;
        std::map<std::string, meta::EnvPlayer> players; // [ckey]
    };
    std::vector<SavedPlayers> savedPlayers;
    meta::EnvWorld curWorld;
    std::string loadedPakSig;

    // Timeline of the last host load, used to reject save-watcher ticks that name files already on disk.
    double hostLoadFileTime = 0.0; // unix seconds when the current save finished loading
    std::string preLoadGuid;       // H.curGuid just before that load
    int busyStartKh = -1;          // H.curKh when the running load began (curKh is -1 while busy)

    // GameThread-refreshed snapshot cache so host_build_sx_pkg / host_snapshot_envelope never touch UE or session
    // mutexes off-thread
    std::string cachedCurGuid = "latest";
    std::string cachedCurCid;
    int cachedCurKh = -1;
    int cachedSaveKh = -1; // kh of the newest saved/loaded .sav (CDC target), not the live kh
    // Hguid of the exact .nola_meta (or the records stored at that save, H.savedPlayers) the current H.shadow came
    // from; empty when the loaded .sav had neither.
    std::string cachedMetaGuid;
    bool cachedLoadBusy = false;
    std::string cachedPakSig;
    std::string cachedModManifest;
    std::string cachedHostCkey;
    std::optional<meta::EnvPlayer> cachedHostPlayer;
    double cachedHostSnapAt = -1e9;
} H;

std::string active_shadow_cid_locked()
{
    return H.curCid.empty() ? std::string("default") : H.curCid;
}

constexpr size_t kMaxSavedGuids = 8;

// Caller holds g_shadowMu.
void saved_players_forget_locked(const std::string &guid)
{
    for (auto it = H.savedPlayers.begin(); it != H.savedPlayers.end();)
        it = ieq_ascii(it->guid, guid) ? H.savedPlayers.erase(it) : it + 1;
}

// Caller holds g_shadowMu.
void saved_players_put_locked(const std::string &guid, const std::string &ckey, const meta::EnvPlayer &ep)
{
    for (auto &sp : H.savedPlayers)
    {
        if (ieq_ascii(sp.guid, guid))
        {
            sp.players[ckey] = ep;
            return;
        }
    }
    if (H.savedPlayers.size() >= kMaxSavedGuids)
        H.savedPlayers.erase(H.savedPlayers.begin());
    H.savedPlayers.push_back({guid, {{ckey, ep}}});
}

// Events in quest_log.txt text (same `<digits/.>\t<event>` line rule as s2m_wpkg::build_ap).
int count_quest_events(std::string_view log)
{
    int n = 0;
    size_t p = 0;
    while (p < log.size())
    {
        size_t e = log.find('\n', p);
        std::string_view ln = log.substr(p, e == std::string_view::npos ? std::string_view::npos : e - p);
        p = e == std::string_view::npos ? log.size() : e + 1;
        size_t i = 0;
        while (i < ln.size() && ((ln[i] >= '0' && ln[i] <= '9') || ln[i] == '.'))
            ++i;
        if (i > 0 && i + 1 < ln.size() && ln[i] == '\t')
            ++n;
    }
    return n;
}

// Caller holds g_shadowMu. Entering a load invalidates the saved-kh latch (it belongs to the previous .sav).
void set_cached_load_busy_locked(bool busy)
{
    if (busy && !H.cachedLoadBusy)
        H.cachedSaveKh = -1;
    H.cachedLoadBusy = busy;
}

// Host-side rejoin timeline, seconds from the moment a load began: the loaded save was ready to send, the first
// package was built, the transfer ended (the send queue drained) and the peer confirmed it is in game.
struct RejoinTl
{
    bool on = false;
    double t0 = 0, save = -1, tx = -1, done = -1;
    bool sawBusy = false;
};
std::mutex g_rtlMu;
RejoinTl g_rtl;

double rtl_clock()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void rtl_begin()
{
    std::lock_guard<std::mutex> lk(g_rtlMu);
    g_rtl = RejoinTl{};
    g_rtl.on = true;
    g_rtl.t0 = rtl_clock();
}

void rtl_mark_save()
{
    std::lock_guard<std::mutex> lk(g_rtlMu);
    if (g_rtl.on && g_rtl.save < 0)
        g_rtl.save = rtl_clock() - g_rtl.t0;
}

// Net thread: the first package built after the save became ready is the start of the transfer.
void rtl_mark_tx_start()
{
    std::lock_guard<std::mutex> lk(g_rtlMu);
    if (g_rtl.on && g_rtl.save >= 0 && g_rtl.tx < 0)
        g_rtl.tx = rtl_clock() - g_rtl.t0;
}

bool rtl_wants_busy_poll()
{
    std::lock_guard<std::mutex> lk(g_rtlMu);
    return g_rtl.on && g_rtl.tx >= 0 && g_rtl.done < 0;
}

void rtl_note_busy(bool busy)
{
    std::lock_guard<std::mutex> lk(g_rtlMu);
    if (!g_rtl.on || g_rtl.tx < 0 || g_rtl.done >= 0)
        return;
    if (busy)
        g_rtl.sawBusy = true;
    else if (g_rtl.sawBusy)
        g_rtl.done = rtl_clock() - g_rtl.t0;
}

void rtl_emit_in_game()
{
    RejoinTl r;
    {
        std::lock_guard<std::mutex> lk(g_rtlMu);
        if (!g_rtl.on)
            return;
        r = g_rtl;
        g_rtl.on = false;
    }
    auto fmtT = [](double v) {
        char b[32];
        if (v < 0)
            return std::string("-");
        std::snprintf(b, sizeof b, "%.1f", v);
        return std::string(b);
    };
    x0::logf("vault.rejoin_tl side=host t_save=%s t_tx_start=%s t_tx_done=%s t_in_game=%s", fmtT(r.save).c_str(),
             fmtT(r.tx).c_str(), fmtT(r.done).c_str(), fmtT(rtl_clock() - r.t0).c_str());
}

// "<class tail>:<raw bytes>:<hash>" per mod record, comma separated: lets a log line show which blob a record
// carries (the hash is the one modsub.restore / modsub.verify print).
std::string mod_blobs_brief(std::string_view blobs)
{
    std::string out;
    for (const auto &r : meta::split_mod_records(blobs))
    {
        const size_t b64At = r.rec.find('|', 2 + r.cls.size() + 1);
        s2x_modsub::Entry e;
        e.class_path = std::string(r.cls);
        e.fmt = "bin";
        if (b64At != std::string_view::npos)
            e.b64_data = std::string(r.rec.substr(b64At + 1));
        const s2x_modsub::BlobId id = s2x_modsub::entry_blob_id(e);
        const size_t tail = r.cls.find_last_of("./");
        char hash[24];
        std::snprintf(hash, sizeof hash, "%016llx", static_cast<unsigned long long>(id.hash));
        if (!out.empty())
            out += ',';
        out += std::string(tail == std::string_view::npos ? r.cls : r.cls.substr(tail + 1));
        out += ':' + std::to_string(id.bytes) + ':' + hash;
    }
    return out.empty() ? std::string("-") : out;
}

void merge_shadow_player_locked(std::map<std::string, meta::EnvPlayer> &pm, const std::string &ckey,
                                meta::EnvPlayer &&np)
{
    auto it = pm.find(ckey);
    if (it != pm.end())
    {
        if (np.player_mod_blobs.empty())
            np.player_mod_blobs = std::move(it->second.player_mod_blobs);
        if (!s2x_modbus::is_kv_populated(np.player_mod_kv) && s2x_modbus::is_kv_populated(it->second.player_mod_kv))
            np.player_mod_kv = std::move(it->second.player_mod_kv);
        if (it->second.first_kh > 0 && (np.first_kh < 0 || it->second.first_kh < np.first_kh))
            np.first_kh = it->second.first_kh;
        if (it->second.latest_kh > np.latest_kh)
            np.latest_kh = it->second.latest_kh;
        // A periodic #VS I| is a lightweight update: it drops the legacy V1 loadout text (and carries the ledger
        // tails only when they exist locally). An empty field therefore means "unchanged", not "cleared" —
        // overwriting it makes host_load_payload() reject the record and the Client fall back to the save-native
        // loadout (the Host's gear).
        if (np.legacy_v1_payload.empty())
            np.legacy_v1_payload = std::move(it->second.legacy_v1_payload);
        if (np.legacy_ckey.empty())
            np.legacy_ckey = std::move(it->second.legacy_ckey);
        if (np.taken_mine.empty())
            np.taken_mine = std::move(it->second.taken_mine);
        if (np.qshare_mine.empty())
            np.qshare_mine = std::move(it->second.qshare_mine);
        if (!np.quick_known && it->second.quick_known)
        {
            np.quick = std::move(it->second.quick);
            np.quick_known = true;
        }
    }
    pm[ckey] = std::move(np);
}

void migrate_shadow_key_locked(const std::string &fromCid, const std::string &toCid)
{
    if (fromCid == toCid || toCid.empty())
        return;
    auto fit = H.shadow.find(fromCid);
    if (fit == H.shadow.end())
        return;
    auto &dst = H.shadow[toCid];
    for (auto &[k, v] : fit->second)
    {
        auto dit = dst.find(k);
        if (dit == dst.end())
        {
            dst.emplace(k, std::move(v));
        }
        else
        {
            if (dit->second.player_mod_blobs.empty())
                dit->second.player_mod_blobs = std::move(v.player_mod_blobs);
            if (!s2x_modbus::is_kv_populated(dit->second.player_mod_kv) && s2x_modbus::is_kv_populated(v.player_mod_kv))
                dit->second.player_mod_kv = std::move(v.player_mod_kv);
            if (v.first_kh > 0 && (dit->second.first_kh < 0 || v.first_kh < dit->second.first_kh))
                dit->second.first_kh = v.first_kh;
            if (v.latest_kh > dit->second.latest_kh)
                dit->second.latest_kh = v.latest_kh;
            // Same rule as merge_shadow_player_locked(): the destination record is often the lightweight
            // #VS I| copy, so an empty field must not shadow the archived value the source still holds.
            if (dit->second.legacy_v1_payload.empty())
                dit->second.legacy_v1_payload = std::move(v.legacy_v1_payload);
            if (dit->second.legacy_ckey.empty())
                dit->second.legacy_ckey = std::move(v.legacy_ckey);
            if (dit->second.taken_mine.empty())
                dit->second.taken_mine = std::move(v.taken_mine);
            if (dit->second.qshare_mine.empty())
                dit->second.qshare_mine = std::move(v.qshare_mine);
            if (!dit->second.quick_known && v.quick_known)
            {
                dit->second.quick = std::move(v.quick);
                dit->second.quick_known = true;
            }
        }
    }
    H.shadow.erase(fit);
}

bool parse_v1_embedded_timeline(const std::string &payload, std::string &cidOut, int &khOut)
{
    cidOut.clear();
    khOut = -1;
    auto recs = split(payload, ';');
    if (recs.empty())
        return false;
    auto hdr = split(recs[0], '|');
    if (hdr.size() >= 5 && hdr[0] == "V1")
    {
        if (hdr[3] != "-" && tok_ok(hdr[3], 64))
            cidOut = hdr[3];
        khOut = std::atoi(hdr[4].c_str());
        return !cidOut.empty() || khOut >= 0;
    }
    for (size_t i = 1; i < recs.size(); ++i)
    {
        auto f = split(recs[i], '|');
        if (f.size() >= 3 && f[0] == "T")
        {
            if (f[1] != "-" && tok_ok(f[1], 64))
                cidOut = f[1];
            khOut = std::atoi(f[2].c_str());
            return !cidOut.empty() || khOut >= 0;
        }
    }
    return false;
}

void host_ask_view(int vi, const std::string &hguid)
{
    if (vi < 0 || vi >= x0::kMaxClients)
        return;
    const x0::Peer &p = x0::peer(vi);
    if (p.state != x0::Peer::up || !p.live)
        return;
    HostView &hv = H.v[vi];
    if (hv.tx.on)
        return;
    hv.askOn = true;
    hv.askSeq = ++H.nextSeq;
    hv.askGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
    hv.askAt = x0::now();
}

void host_release_lock(const char *why)
{
    if (H.stash.lockHolder == -1 && H.stash.lockState == StashLock::Idle)
        return;
    x0::logf("stash.lock act=release why=%s pid=%d state=%s ver=%llu", why, H.stash.lockHolder,
             stash_lock_name(H.stash.lockState), (unsigned long long)H.stash.ver);
    H.stash.lockHolder = -1;
    H.stash.lockView = -1;
    H.stash.lockState = StashLock::Idle;
    H.stash.lockCommitSeq = 0;
    H.stash.lockStartedAt = 0;
    H.stash.lockProgressAt = 0;
    H.stash.lockHbAt = 0;
    x0::io_urgent("stash_lock");
}

// The payload reflects the Host's own container: it started from a capture, and no Host close since then went
// unread. Until then a client gets no lock (it could take items the Host already took).
bool host_stash_ready()
{
    return H.stash.ver > 0 && H.stash.hostBase && !H.stash.closeCapUnknown;
}

std::string host_out_ss()
{
    if (!x0::is_host() || !stash_on())
        return {};
    return std::to_string(H.stash.lockHolder) + "|" + std::to_string(H.stash.ver) + "|" +
           std::to_string((int)H.stash.lockState) + "|" + (host_stash_ready() ? "1" : "0");
}

// A client wants the shared stash while NOLA holds no capture of the Host's own container: no lock is granted, and
// the Host is told once to open the stash so its items become the baseline.
void host_note_uncaptured(int vi, int pid, double now)
{
    HostView &hv = H.v[vi];
    if (now - hv.stDenyLogAt >= 2.0)
    {
        hv.stDenyLogAt = now;
        x0::logf("stash.lock act=deny why=%s pid=%d view=%d ver=%llu base=%d",
                 H.stash.closeCapUnknown ? "host_close_unread" : "host_uncaptured", pid, vi,
                 (unsigned long long)H.stash.ver, H.stash.hostBase ? 1 : 0);
    }
    if (!H.stash.hintShown)
    {
        H.stash.hintShown = true;
        x0::ui_msg("stash", nola_text::tx(nola_text::T::stash_host_hint), 8.0);
    }
}

void host_in_sc(int vi, std::string_view val)
{
    if (!x0::is_host() || !stash_on() || vi < 0 || vi >= x0::kMaxClients || val.empty())
        return;
    double now = x0::now();
    int pid = x0::view_pid(vi);
    if (pid <= 0)
        return;
    HostView &hv = H.v[vi];
    auto f = split(val, '|');
    if (f.empty())
        return;
    int mode = std::atoi(f[0].c_str());

    if (mode == 0)
    {
        hv.scMode = 0;
        hv.scSeq = 0;
        hv.scAt = now;
        if (H.stash.lockHolder == pid)
            host_release_lock("client_idle");
        return;
    }

    if (mode == 3)
    {
        // A client is waiting at the stash because the Host's baseline is missing; it holds no lock.
        hv.scAt = now;
        if (!host_stash_ready())
            host_note_uncaptured(vi, pid, now);
        return;
    }

    if (mode == 1 && f.size() >= 3)
    {
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        uint64_t cver = std::strtoull(f[2].c_str(), nullptr, 10);
        hv.scMode = 1;
        hv.scSeq = seq;
        hv.scCver = cver;
        hv.scAt = now;

        if (H.stash.lockHolder == pid)
        {
            H.stash.lockHbAt = now;
            return;
        }
        if (H.stash.lockHolder == -1 && H.stash.lockState == StashLock::Idle)
        {
            if (!host_stash_ready())
            {
                host_note_uncaptured(vi, pid, now);
                return;
            }
            if (H.stash.ver > 0 && cver != H.stash.ver)
            {
                if (now - hv.stDenyLogAt >= 2.0)
                {
                    hv.stDenyLogAt = now;
                    x0::logf("stash.lock act=deny why=stale_ver pid=%d view=%d cver=%llu ver=%llu", pid, vi,
                             (unsigned long long)cver, (unsigned long long)H.stash.ver);
                }
                return;
            }
            H.stash.lockHolder = pid;
            H.stash.lockView = vi;
            H.stash.lockState = StashLock::Open;
            H.stash.lockCommitSeq = 0;
            H.stash.lockStartedAt = now;
            H.stash.lockProgressAt = now;
            H.stash.lockHbAt = now;
            x0::logf("stash.lock act=acquire pid=%d view=%d seq=%llu ver=%llu", pid, vi, (unsigned long long)seq,
                     (unsigned long long)H.stash.ver);
            x0::io_urgent("stash_lock");
        }
        else if (now - hv.stDenyLogAt >= 2.0)
        {
            hv.stDenyLogAt = now;
            x0::logf("stash.lock act=deny why=busy pid=%d view=%d holder=%d state=%s", pid, vi, H.stash.lockHolder,
                     stash_lock_name(H.stash.lockState));
        }
        return;
    }

    if (mode == 2 && f.size() >= 2)
    {
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        hv.scMode = 2;
        hv.scSeq = seq;
        hv.scAt = now;

        if (H.stash.lockHolder == pid)
        {
            H.stash.lockHbAt = now;
            if (seq != 0 && hv.stRx.id == seq && !hv.stRx.on && hv.stRxDoneVer != 0)
            {
                x0::logf("stash.lock act=already_committed pid=%d seq=%llu done_ver=%llu", pid, (unsigned long long)seq,
                         (unsigned long long)hv.stRxDoneVer);
                host_release_lock("commit_already_done");
                return;
            }
            if (H.stash.lockState != StashLock::Syncing || H.stash.lockCommitSeq != seq)
            {
                if (H.stash.lockState != StashLock::Syncing)
                    H.stash.lockStartedAt = now; // the 90 s cap runs from entering Syncing; a retry never restarts it
                H.stash.lockState = StashLock::Syncing;
                H.stash.lockCommitSeq = seq;
                H.stash.lockProgressAt = now;
                x0::logf("stash.lock act=syncing pid=%d view=%d seq=%llu", pid, vi, (unsigned long long)seq);
                x0::io_urgent("stash_lock");
            }
        }
        return;
    }
}

// Host-side #VS fence. A save load / rollback moves the timeline under every peer, so an in-flight #VS I|
// from a Client still standing on the previous save would be stamped with the new H.curKh and contaminate
// H.shadow (and the next envelope / .nola_meta) with a loadout that never existed in the rolled-back timeline.
constexpr double kVsFenceMaxSec = 300.0; // safety valve: a lost confirm can never mute a peer for the session
constexpr double kVsFenceLogGap = 5.0;
constexpr double kVsTxTimeout = 5.0; // #VS payloads are <1 KB: re-send quickly when the Host drops without acking

// No kh stamp can be trusted while a load begins/owns the timeline, or before the first kh is known.
bool vs_timeline_unsettled()
{
    return H.hostLoadBusy || H.loadBeginsBusy || H.curKh < 0;
}

// Peer-latched fence on every view: abort half-reassembled payloads so nothing straddles the rollback.
void host_fence_vs(const char *why)
{
    const double now = x0::now();
    for (int i = 0; i < x0::kMaxClients; ++i)
    {
        HostView &hv = H.v[i];
        // The aborted stream must never be accepted later: its seq is burnt even though it never completed.
        if (hv.vsIRx.on && hv.vsIRx.id > hv.vsLastISeq)
            hv.vsLastISeq = hv.vsIRx.id;
        if (hv.vsMRx.on && hv.vsMRx.id > hv.vsLastMSeq)
            hv.vsLastMSeq = hv.vsMRx.id;
        hv.vsIRx.reset();
        hv.vsMRx.reset();
        hv.vsICid.clear();
        hv.vsICkey.clear();
        hv.vsMCid.clear();
        hv.vsMCkey.clear();
        hv.vsAckStr.clear();
        hv.vsAckUntil = 0;
        hv.vsFence = true;
        hv.vsFenceAt = now;
    }
    x0::logf("vault.vs_fence act=set why=%s save=%s", why, sub8(H.curGuid).c_str());
}

void host_unfence_vs(int vi, const char *why, const std::string &guid)
{
    HostView &hv = H.v[vi];
    if (!hv.vsFence)
        return;
    hv.vsFence = false;
    hv.vsFenceAt = 0;
    x0::logf("vault.vs_fence act=clear view=%d why=%s save=%s peer_save=%s", vi, why, sub8(H.curGuid).c_str(),
             sub8(guid).c_str());
}

// Does the save guid the peer reports actually line up with the timeline the Host is serving?
bool vs_peer_guid_matches(const std::string &guid)
{
    if (guid.empty() || H.curGuid.empty())
        return false;
    return ieq_ascii(guid, H.curGuid);
}

void host_in_vb(int vi, std::string_view val)
{
    if (!x0::is_host() || vi < 0 || vi >= x0::kMaxClients || val.empty())
        return;
    double now = x0::now();
    HostView &hv = H.v[vi];
    auto f = split(val, '|');
    if (f.size() < 2)
        return;
    const std::string &op = f[0];

    // Shared stash ops (#VB TS / TK)
    if (op == "TS" && stash_on() && f.size() >= 4)
    {
        // TS|<seq>|<idx>/<tot>|<chunk...>
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        int idx = 0, tot = 0;
        if (seq == 0 || !parse_chunk_hdr(f[2], idx, tot))
            return;
        std::string chunk = join_tail(f, 3);

        if (hv.stRx.is_done_dup(seq, tot))
        {
            hv.stRx.bump_ack(now, 1.5);
            return;
        }
        const int pid = x0::view_pid(vi);
        if (H.stash.lockHolder != pid)
        {
            if (now - hv.stDenyLogAt >= 2.0)
            {
                hv.stDenyLogAt = now;
                x0::logf(x0::LogLevel::Warn, "stash.ts ok=0 why=not_holder pid=%d view=%d seq=%llu holder=%d state=%s",
                         pid, vi, (unsigned long long)seq, H.stash.lockHolder, stash_lock_name(H.stash.lockState));
            }
            return;
        }
        if (!hv.stRx.on || hv.stRx.id != seq)
        {
            hv.stRx.begin(seq, tot, now);
            hv.stRxDoneVer = 0;
        }
        const int gotBefore = hv.stRx.got;
        bool done = hv.stRx.accept(idx, std::move(chunk), now, 2.0);
        if (H.stash.lockHolder == pid)
        {
            H.stash.lockHbAt = now;
            if (hv.stRx.got > gotBefore)
                H.stash.lockProgressAt = now;
        }
        if (done)
        {
            std::string full = hv.stRx.take();
            if (full.rfind("S1", 0) == 0)
            {
                H.stash.payload = std::move(full);
                ++H.stash.ver;
                hv.stClientVer = H.stash.ver;
                hv.stRxDoneVer = H.stash.ver;
                x0::logf("stash.ts ok=1 pid=%d view=%d seq=%llu ver=%llu bytes=%zu items=%d", pid, vi,
                         (unsigned long long)seq, (unsigned long long)H.stash.ver, H.stash.payload.size(),
                         count_recs(H.stash.payload));
                if (H.stash.lockHolder == pid)
                    host_release_lock("commit_ts_done");
            }
            else
            {
                x0::logf(x0::LogLevel::Warn, "stash.ts ok=0 why=malformed pid=%d view=%d seq=%llu", pid, vi,
                         (unsigned long long)seq);
                if (H.stash.lockHolder == pid)
                    host_release_lock("commit_invalid_payload");
            }
        }
        return;
    }

    if (op == "TK" && stash_on() && f.size() >= 3)
    {
        // TK|<ver>|<idx>
        uint64_t ver = std::strtoull(f[1].c_str(), nullptr, 10);
        int idx = std::atoi(f[2].c_str());
        AckRes ar = hv.stTx.ack(ver, idx, now);
        if (ar == AckRes::completed)
        {
            hv.stClientVer = ver;
            x0::logf("stash.push ok=1 view=%d ver=%llu", vi, (unsigned long long)ver);
        }
        return;
    }

    if (op == "SP" && stash_on() && f.size() >= 3)
    {
        // SP|<seq>|<ver>
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        uint64_t cver = std::strtoull(f[2].c_str(), nullptr, 10);
        if (seq == 0)
            return;
        if (H.stash.ver > 0 && !H.stash.payload.empty() && cver != H.stash.ver)
        {
            if (!hv.stTx.on || hv.stTx.id != H.stash.ver)
            {
                hv.stClientVer = 0;
                hv.stTx.reset();
                hv.stSeUntil = 0;
                if (hv.stSpLogSeq != seq || now - hv.stSpLogAt >= 5.0)
                {
                    hv.stSpLogSeq = seq;
                    hv.stSpLogAt = now;
                    x0::logf("stash.sp act=trigger_sr view=%d seq=%llu cver=%llu ver=%llu", vi, (unsigned long long)seq,
                             (unsigned long long)cver, (unsigned long long)H.stash.ver);
                }
            }
        }
        else
        {
            bool fresh = (hv.stSeSeq != seq || now >= hv.stSeUntil);
            hv.stSeSeq = seq;
            hv.stSeVer = H.stash.ver;
            hv.stSeUntil = now + 1.5;
            if (fresh)
                x0::logf("stash.sp act=send_se view=%d seq=%llu cver=%llu ver=%llu", vi, (unsigned long long)seq,
                         (unsigned long long)cver, (unsigned long long)H.stash.ver);
        }
        return;
    }

    if (!enabled())
        return;

    if (op == "P" && f.size() >= 4)
    {
        // P|<seq>|<hguid>|<ckey> — peer finished restoring onto <hguid>; lift its #VS fence when it is our save.
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        const std::string &hguid = f[2];
        const std::string &ckey = f[3];
        if (seq == 0 || hguid.empty() || !tok_ok(ckey, 32))
            return;
        hv.ckey = ckey;
        if (vs_peer_guid_matches(hguid))
        {
            host_unfence_vs(vi, "peer_synced", hguid);
            rtl_emit_in_game();
        }
        else if (hv.vsFence && now - hv.vsFenceLogAt >= kVsFenceLogGap)
        {
            hv.vsFenceLogAt = now;
            x0::logf("vault.vs_fence act=hold view=%d why=guid_mismatch save=%s peer_save=%s", vi,
                     sub8(H.curGuid).c_str(), sub8(hguid).c_str());
        }
        return;
    }

    if (op == "N" && f.size() >= 2)
    {
        // N|<seq> (client periodic upload unchanged no-op reply)
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        if (seq != 0 && hv.askOn && hv.askSeq == seq)
            hv.askOn = false;
        return;
    }

    if (op == "S" && f.size() >= 6)
    {
        // S|<seq>|<hguid>|<ckey>|<idx>/<tot>|<chunk...>
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        const std::string &hguid = f[2];
        const std::string &ckey = f[3];
        int idx = 0, tot = 0;
        if (seq == 0 || !tok_ok(hguid, 40) || !tok_ok(ckey, 32) || !parse_chunk_hdr(f[4], idx, tot))
            return;
        hv.ckey = ckey;
        // An upload naming Host's current save proves this peer already finished restoring onto it (the
        // Client never uploads mid-restore) — lift the #VS fence even when the #VB P confirm was lost.
        if (hv.vsFence && vs_peer_guid_matches(hguid))
            host_unfence_vs(vi, "peer_upload_guid", hguid);
        std::string chunk = join_tail(f, 5);

        if (hv.askOn && hv.askSeq == seq)
            hv.askOn = false;
        if (!hv.rx.on || hv.rx.id != seq)
        {
            if (hv.rx.is_done_dup(seq, tot))
            {
                hv.rx.bump_ack(now, 1.5);
                return;
            }
            hv.rx.begin(seq, tot, now);
            hv.rxGuid = hguid;
            hv.rxCkey = ckey;
        }
        if (hv.rx.accept(idx, std::move(chunk), now, 2.0))
        {
            std::string full = hv.rx.take();
            host_save_payload(vi, hv.rxGuid, hv.rxCkey, full);
        }
        return;
    }

    if (op == "G" && f.size() >= 4)
    {
        // G|<seq>|<hguid>|<ckey>
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        const std::string &hguid = f[2];
        const std::string &ckey = f[3];
        if (seq == 0 || !tok_ok(ckey, 32))
            return;
        hv.ckey = ckey;
        if (hv.tx.on && hv.tx.id == seq)
            return;
        std::string payload, src;
        hv.txGuid = tok_ok(hguid, 40) ? hguid : H.curGuid;
        hv.askOn = false;
        hv.stClientVer = 0;
        hv.stTx.reset();
        hv.stSeUntil = 0;
        if (host_load_payload(hv.txGuid, ckey, payload, src))
        {
            hv.preClientClone = false;
            hv.txEmpty = false;
            hv.txSrc = src;
            hv.tx.start(seq, chunk_str(payload), now);
            ++H.servedN;
            x0::logf("vault.serve ok=1 view=%d src=%s ckey=%s save=%s bytes=%zu chunks=%zu", vi, src.c_str(),
                     ckey.c_str(), sub8(hv.txGuid).c_str(), payload.size(), hv.tx.chunks.size());
        }
        else
        {
            hv.preClientClone = (src == "pre_client_clone");
            hv.txEmpty = true;
            hv.txSrc = src.empty() ? std::string("none") : src;
            hv.tx.start_empty(seq, now);
            ++H.emptyN;
            x0::logf("vault.serve ok=1 src=%s view=%d ckey=%s save=%s",
                     hv.preClientClone ? "pre_client_clone" : "empty", vi, ckey.c_str(), sub8(hv.txGuid).c_str());
        }
        return;
    }

    if (op == "K" && f.size() >= 3)
    {
        // K|<seq>|<idx>
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        int idx = std::atoi(f[2].c_str());
        if (!hv.tx.on || hv.tx.id != seq)
            return;
        if (hv.txEmpty)
        {
            hv.tx.reset();
            return;
        }
        AckRes ar = hv.tx.ack(seq, idx, now);
        if (ar == AckRes::completed)
            x0::logf("vault.restore_tx ok=1 view=%d seq=%llu", vi, (unsigned long long)seq);
        return;
    }
}

void host_in_vs(int vi, std::string_view val)
{
    if (!x0::is_host() || !enabled() || vi < 0 || vi >= x0::kMaxClients || val.empty())
        return;
    double now = x0::now();
    HostView &hv = H.v[vi];
    // A merge is stamped with H.curKh, so while the timeline is unsettled the stamp is meaningless, and
    // while the fence stands this peer is still live on the pre-rollback save. Drop without acking: the Client's
    // #VS tx then times out and re-sends once the Host can take it (no silent loss, no contamination).
    if (hv.vsFence || vs_timeline_unsettled())
    {
        if (now - hv.vsFenceLogAt >= kVsFenceLogGap)
        {
            hv.vsFenceLogAt = now;
            x0::logf("vault.vs act=drop view=%d fenced=%d busy=%d kh=%d save=%s", vi, hv.vsFence ? 1 : 0,
                     (H.hostLoadBusy || H.loadBeginsBusy) ? 1 : 0, H.curKh, sub8(H.curGuid).c_str());
        }
        return;
    }
    auto f = split(val, '|');
    if (f.size() < 6)
        return;
    const std::string &kind = f[0];
    if (kind != "I" && kind != "M")
        return;
    uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
    const std::string &cid = f[2];
    const std::string &ckey = f[3];
    int idx = 0, tot = 0;
    if (seq == 0 || cid.empty() || !tok_ok(ckey, 32) || !parse_chunk_hdr(f[4], idx, tot, kMaxVsModChunks))
        return;
    std::string chunk = join_tail(f, 5);
    hv.ckey = ckey;

    uint64_t &lastSeq = (kind == "I") ? hv.vsLastISeq : hv.vsLastMSeq;
    ChunkRx &rx = (kind == "I") ? hv.vsIRx : hv.vsMRx;
    if (seq < lastSeq)
        return;

    if (!rx.on || rx.id != seq)
    {
        if (rx.is_done_dup(seq, tot))
        {
            hv.vsAckStr = "VSA|" + kind + "|" + std::to_string(seq) + "|" + std::to_string(idx);
            hv.vsAckUntil = now + 1.5;
            return;
        }
        rx.begin(seq, tot, now);
        if (kind == "I")
        {
            hv.vsICid = cid;
            hv.vsICkey = ckey;
        }
        else
        {
            hv.vsMCid = cid;
            hv.vsMCkey = ckey;
        }
    }
    const bool done = rx.accept(idx, std::move(chunk), now, 1.5);
    hv.vsAckStr = "VSA|" + kind + "|" + std::to_string(seq) + "|" + std::to_string(idx);
    hv.vsAckUntil = now + 1.5;
    if (!done)
        return;

    lastSeq = seq;
    std::string b64 = rx.take();
    std::vector<uint8_t> raw;
    if (!x0::modsub::b64url_decode(b64, raw))
        return;

    const std::string &dstCid = (kind == "I") ? hv.vsICid : hv.vsMCid;
    const std::string &dstKey = (kind == "I") ? hv.vsICkey : hv.vsMCkey;
    if (kind == "I")
    {
        meta::EnvPlayer np;
        if (!meta::decode_player_blob(raw, np) || np.ckey.empty())
            return;
        std::lock_guard<std::mutex> lk(g_shadowMu);
        const std::string normCid = (!H.curCid.empty() && (dstCid.empty() || dstCid == "-" || dstCid == "default"))
                                        ? H.curCid
                                        : ((dstCid.empty() || dstCid == "-") ? std::string("default") : dstCid);
        if (H.curKh >= 0)
        {
            if (np.first_kh < 0)
                np.first_kh = H.curKh;
            if (H.curKh > np.latest_kh)
                np.latest_kh = H.curKh;
            // Keep the snapshot header kh in step with the timeline stamp we just wrote, so the envelope
            // gate never reads a stale-low header and drops this client's fresh record.
            if (H.curKh > H.cachedCurKh)
                H.cachedCurKh = H.curKh;
        }
        merge_shadow_player_locked(H.shadow[normCid], dstKey, std::move(np));
    }
    else
    {
        std::string modStr(reinterpret_cast<const char *>(raw.data()), raw.size());
        bool changed = false;
        std::string briefNow;
        {
            std::lock_guard<std::mutex> lk(g_shadowMu);
            const std::string normCid = (!H.curCid.empty() && (dstCid.empty() || dstCid == "-" || dstCid == "default"))
                                            ? H.curCid
                                            : ((dstCid.empty() || dstCid == "-") ? std::string("default") : dstCid);
            meta::EnvPlayer &dst = H.shadow[normCid][dstKey];
            if (dst.ckey.empty())
                dst.ckey = dstKey;
            changed = dst.player_mod_blobs != modStr;
            dst.player_mod_blobs = std::move(modStr);
            if (changed)
                briefNow = mod_blobs_brief(dst.player_mod_blobs);
        }
        if (changed)
            x0::logf("vault.mods act=bind src=vs_m view=%d ckey=%s seq=%llu mods=%s", vi, dstKey.c_str(),
                     (unsigned long long)seq, lf_q(briefNow).c_str());
    }
}

std::string host_out_va(int vi)
{
    if (!x0::is_host() || vi < 0 || vi >= x0::kMaxClients)
        return {};
    double now = x0::now();
    HostView &hv = H.v[vi];
    if (enabled())
    {
        if (hv.tx.on)
        {
            if (hv.txEmpty)
                return "E|" + std::to_string(hv.tx.id) + "|" + hv.txGuid + (hv.preClientClone ? "|c" : "");
            if (hv.tx.has_chunk())
                return "R|" + std::to_string(hv.tx.id) + "|" + hv.txGuid + "|" + hv.txSrc + "|" + hv.tx.frame();
        }
        if (hv.rx.ack_active(now))
            return "A|" + std::to_string(hv.rx.id) + "|" + std::to_string(hv.rx.lastAck);
    }
    // Stash frames are interactive (lock handshake, chunk acks), so they go ahead of the periodic ask.
    if (stash_on())
    {
        if (hv.stRx.ack_active(now))
            return "TA|" + std::to_string(hv.stRx.id) + "|" + std::to_string(hv.stRx.lastAck) + "|" +
                   std::to_string(hv.stRxDoneVer);
        if (hv.stTx.has_chunk())
            return "SR|" + std::to_string(hv.stTx.id) + "|" + hv.stTx.frame();
        if (hv.stSeSeq != 0 && now < hv.stSeUntil)
            return "SE|" + std::to_string(hv.stSeSeq) + "|" + std::to_string(hv.stSeVer);
    }
    if (enabled() && hv.askOn)
        return "Q|" + std::to_string(hv.askSeq) + "|" + hv.askGuid;
    if (enabled() && !hv.vsAckStr.empty() && now < hv.vsAckUntil)
        return hv.vsAckStr;
    return {};
}

void host_capture_failed(const char *why)
{
    ++H.stash.capFails;
    x0::log_everyf(x0::LogLevel::Warn, "stash.capture.fail", 5.0, "stash.capture ok=0 who=host why=%s fails=%d", why,
                   H.stash.capFails);
}

// Sets a container state (or a payload that was not applied) aside before it is replaced.
void host_stash_backup(const char *kind, const std::string &snap)
{
    const char *why = "";
    const int gen = stash_bak_push(H.curGuid, kind, snap, why);
    if (gen > 0)
        x0::logf("stash.backup ok=1 gen=%d kind=%s items=%d save=%s", gen, kind, count_recs(snap),
                 sub8(H.curGuid).c_str());
    else if (std::string_view(why) == "same")
        x0::logf("stash.backup act=skip why=same kind=%s items=%d", kind, count_recs(snap));
    else
        x0::logf(x0::LogLevel::Warn, "stash.backup ok=0 why=%s kind=%s items=%d", why, kind, count_recs(snap));
}

// The Host's container state becomes the payload, so every later payload descends from it.
void host_stash_set_payload(const std::string &snap, bool baseline, const char *why)
{
    H.stash.payload = stash_merge(snap, H.stash.unapplied);
    ++H.stash.ver;
    H.stash.hostBase = true;
    H.stash.hostAppliedVer = H.stash.ver;
    if (baseline)
        x0::logf("stash.baseline act=capture why=%s ver=%llu items=%d", why, (unsigned long long)H.stash.ver,
                 count_recs(H.stash.payload));
    else
        x0::logf("stash.update ok=1 why=%s ver=%llu bytes=%zu items=%d", why, (unsigned long long)H.stash.ver,
                 H.stash.payload.size(), count_recs(H.stash.payload));
}

// Under half of the smaller snapshot's records are in the other one (nothing to compare when either is empty).
bool stash_low_overlap(const std::string &payload, const std::string &snap)
{
    const StashDiff d = stash_diff(payload, snap);
    const size_t nP = d.shared + d.onlyA, nS = d.shared + d.onlyB;
    const size_t smaller = std::min(nP, nS);
    return smaller > 0 && d.shared * 2 < smaller;
}

// First look at the container the Host just opened: decides what the Host's stash becomes. False while the container
// cannot be read (tried again on the next tick); nothing is wiped or replaced then.
bool host_stash_baseline(uintptr_t ctr, uint64_t w)
{
    HostStash &S = H.stash;
    std::string pre;
    if (!stash_capture(ctr, pre))
    {
        host_capture_failed("open");
        return false;
    }
    const int preItems = count_recs(pre);
    const bool pending = S.ver > 0 && S.hostAppliedVer < S.ver && !S.payload.empty();
    if (S.ver == 0)
    {
        S.unapplied.clear();
        host_stash_set_payload(pre, true, "open");
    }
    else if (pending && pre == S.payload)
    {
        if (!S.hostBase)
            x0::logf("stash.baseline act=adopt why=same ver=%llu items=%d", (unsigned long long)S.ver, preItems);
        S.hostBase = true;
        S.hostAppliedVer = S.ver;
        S.unapplied.clear();
        x0::logf("stash.apply act=skip why=same who=host ver=%llu items=%d", (unsigned long long)S.ver, preItems);
    }
    else if (pending && !S.hostBase && stash_low_overlap(S.payload, pre))
    {
        // A payload that shares (almost) nothing with the Host's own stash is another character's stash, not an
        // edit of this one.
        x0::logf(x0::LogLevel::Warn,
                 "stash.apply act=refuse why=no_host_base who=host ver=%llu host_items=%d payload_items=%d",
                 (unsigned long long)S.ver, preItems, count_recs(S.payload));
        host_stash_backup("payload", S.payload);
        x0::ui_msg("stash", nola_text::tx(nola_text::T::stash_set_aside), 8.0);
        S.unapplied.clear();
        host_stash_set_payload(pre, true, "refuse");
    }
    else if (pending)
    {
        // A container that only lacks payload records (the previous load could not create some) is topped up; any
        // other difference replaces the container, after it is set aside.
        const bool add = stash_diff(pre, S.payload).onlyA == 0;
        if (!add && preItems > 0)
            host_stash_backup("host", pre);
        StashApplyRes res = stash_apply(ctr, w, S.payload, "host", S.ver, add ? &pre : nullptr);
        if (res.ok)
        {
            S.hostAppliedVer = S.ver;
            S.unapplied = std::move(res.unapplied);
            if (!S.hostBase)
            {
                S.hostBase = true;
                // The payload holds everything the container holds (the Host already applied it, or had nothing).
                x0::logf("stash.baseline act=adopt why=%s ver=%llu", preItems == 0 ? "empty_host" : "overlap",
                         (unsigned long long)S.ver);
            }
        }
        std::string post;
        if (!stash_capture(ctr, post))
        {
            // The container was just rewritten and cannot be read back: look again on the next tick.
            host_capture_failed("apply");
            return false;
        }
        S.closeCapUnknown = false;
        S.openSnap = post;
        S.liveSnap = std::move(post);
        S.baselined = true;
        return true;
    }
    else if (S.closeCapUnknown && stash_merge(pre, S.unapplied) != S.payload)
    {
        // The previous close could not be read: whatever the container holds now is the Host's latest state.
        host_stash_set_payload(pre, false, "late_capture");
    }
    S.closeCapUnknown = false;
    S.openSnap = pre;
    S.liveSnap = std::move(pre);
    S.baselined = true;
    return true;
}

// The Host closed the stash: its last state (a final capture, then the last poll) becomes the payload when it changed.
void host_stash_on_close()
{
    HostStash &S = H.stash;
    if (!S.baselined)
        return;
    // The container pointer comes from a widget that is already gone: it may no longer be the stash. The capture
    // counts only when it stays close to the last poll; anything else is dropped and the poll stands.
    constexpr size_t kCloseMaxDiff = 3;
    std::string fin;
    bool finOk = S.lastCtr && stash_capture(S.lastCtr, fin);
    bool unreadable = !finOk;
    if (unreadable)
        host_capture_failed("close");
    else if (const StashDiff d = stash_diff(fin, S.liveSnap); d.onlyA + d.onlyB > kCloseMaxDiff)
    {
        x0::logf(x0::LogLevel::Warn, "stash.update act=skip why=close_skip diff=%zu", d.onlyA + d.onlyB);
        finOk = false;
        // The last edits before the close are unknown: the next open republishes the container (late_capture).
        S.closeCapUnknown = true;
        S.hintShown = false; // a waiting client gets the Host the open-it-again hint
    }
    const std::string &snap = finOk ? fin : S.liveSnap;
    if (snap != S.openSnap)
        host_stash_set_payload(snap, false, finOk ? "close" : "close_poll");
    else if (unreadable)
    {
        S.closeCapUnknown = true;
        S.hintShown = false; // a waiting client gets the Host the open-it-again hint
    }
}

void host_stash_tick(double now)
{
    if (!stash_on())
    {
        H.stash.isOpen = false;
        if (H.stash.lockHolder != -1)
            host_release_lock("sharedstash_off");
        return;
    }
    if (H.stash.lockHolder > 0)
    {
        if (H.stash.lockState == StashLock::Open && now - H.stash.lockHbAt > kLockHbTimeout)
            host_release_lock("heartbeat_timeout_5s");
        else if (H.stash.lockState == StashLock::Syncing && now - H.stash.lockProgressAt > kLockCommitTimeout)
            host_release_lock("commit_idle_28s");
        else if (H.stash.lockState == StashLock::Syncing && now - H.stash.lockStartedAt > kLockCommitAbsTimeout)
            host_release_lock("commit_abs_90s");
    }
    uintptr_t ctr = 0;
    uint64_t w = 0;
    bool open = s2m_items_open_stash(&ctr, &w);
    if (open)
    {
        if (H.stash.lockHolder > 0)
        {
            bool closed = close_loot_ui();
            H.stash.isOpen = false;
            H.stash.baselined = false;
            H.stash.openSnap.clear();
            H.stash.liveSnap.clear();
            ++H.stash.hostBlockedOpens;
            if (now - H.stash.hostBlockToastAt >= 2.0)
            {
                H.stash.hostBlockToastAt = now;
                x0::ui_msg("stash",
                           nola_text::tx(H.stash.lockState == StashLock::Syncing ? nola_text::T::stash_syncing_other
                                                                                 : nola_text::T::stash_in_use),
                           3.0);
                x0::logf("stash.open ok=0 why=host_blocked holder=%d state=%s closed=%d total=%d", H.stash.lockHolder,
                         stash_lock_name(H.stash.lockState), closed ? 1 : 0, H.stash.hostBlockedOpens);
            }
            return;
        }
        H.stash.lastCtr = ctr;
        if (!H.stash.isOpen)
        {
            H.stash.lockHolder = 0;
            H.stash.lockView = -1;
            H.stash.lockState = StashLock::Open;
            H.stash.lockCommitSeq = 0;
            H.stash.lockStartedAt = now;
            H.stash.lockProgressAt = now;
            H.stash.lockHbAt = now;
            x0::logf("stash.lock act=acquire pid=0 ver=%llu", (unsigned long long)H.stash.ver);
            x0::io_urgent("stash_lock");
            H.stash.isOpen = true;
            H.stash.baselined = false;
            H.stash.openSnap.clear();
            H.stash.liveSnap.clear();
            H.stash.lastPollAt = now;
        }
        if (!H.stash.baselined)
            (void)host_stash_baseline(ctr, w);
        else if (now - H.stash.lastPollAt >= 0.25)
        {
            H.stash.lastPollAt = now;
            std::string snap;
            if (stash_capture(ctr, snap))
                H.stash.liveSnap = std::move(snap);
            else
                host_capture_failed("poll");
        }
    }
    else if (H.stash.isOpen)
    {
        H.stash.isOpen = false;
        host_stash_on_close();
        H.stash.baselined = false;
        H.stash.lastCtr = 0;
        if (H.stash.lockHolder == 0)
            host_release_lock("host_closed");
    }
    else if (H.stash.lockHolder == 0)
    {
        host_release_lock("host_not_open");
    }
}

// "nola debug stashrestore [list|<k>|<save8>#<k>]": puts a backed-up stash back as the shared payload. Backups are
// numbered per save, newest first (k=1); with no selector the current save's newest is used. The Host's container takes
// the payload the next time the Host opens the stash (the container is backed up first, so this is itself undoable).
std::string stash_restore_command(const std::vector<std::string> &a)
{
    if (!x0::is_host() || !stash_on())
        return "stashrestore: host with sharedstash=1 only";
    const std::string cur = tok_ok(H.curGuid, 40) ? slot_key(H.curGuid) : std::string("LATEST");
    const auto all = stash_bak_all();
    const std::string arg = a.size() >= 2 ? a[1] : std::string();
    if (arg == "list")
    {
        std::string out = "stashrestore: " + std::to_string(all.size()) + " backup(s), current save " + sub8(cur);
        std::unordered_map<std::string, int> rank;
        for (const auto &b : all)
        {
            char when[32] = "?";
            const __time64_t t = static_cast<__time64_t>(b.unixMs / 1000);
            tm utc{};
            if (_gmtime64_s(&utc, &t) == 0)
                std::strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &utc);
            out += "\n  " + std::string(ieq_ascii(b.guid, cur) ? "* " : "  ") + sub8(b.guid) + "#" +
                   std::to_string(++rank[b.guid]) + " " + when + " UTC kind=" + b.kind +
                   " items=" + std::to_string(count_recs(b.payload));
        }
        return out;
    }
    std::string save = cur;
    std::string num = arg;
    if (const size_t hash = arg.find('#'); hash != std::string::npos)
    {
        save = upper_hex32(arg.substr(0, hash));
        num = arg.substr(hash + 1);
        // Another save is named by its 8-character prefix, which must match exactly one save.
        std::unordered_set<std::string> hits;
        if (save.size() >= 8)
            for (const auto &b : all)
                if (b.guid.rfind(save, 0) == 0)
                    hits.insert(b.guid);
        if (hits.size() != 1)
            return "stashrestore: '" + arg.substr(0, hash) +
                   "' must be an 8-character save prefix that matches one save (try 'stashrestore list')";
        save = *hits.begin();
    }
    const size_t k = num.empty() ? 1 : static_cast<size_t>(std::strtoull(num.c_str(), nullptr, 10));
    const StashBak *pick = nullptr;
    size_t seen = 0;
    for (const auto &b : all)
        if (k >= 1 && b.guid.rfind(save, 0) == 0 && ++seen == k)
        {
            pick = &b;
            break;
        }
    if (!pick)
        return "stashrestore: no such backup for save " + sub8(save) + " (try 'stashrestore list')";
    if (H.stash.isOpen || H.stash.lockHolder != -1)
    {
        x0::logf(x0::LogLevel::Warn, "stash.restore ok=0 why=busy gen=%zu", k);
        return "stashrestore: close the shared stash first (it is open or in use)";
    }
    H.stash.payload = pick->payload;
    ++H.stash.ver;
    H.stash.hostBase = true;
    H.stash.hostAppliedVer = 0;
    H.stash.unapplied.clear();
    x0::logf("stash.restore ok=1 gen=%zu kind=%s save=%s items=%d ver=%llu", k, pick->kind.c_str(),
             sub8(pick->guid).c_str(), count_recs(pick->payload), (unsigned long long)H.stash.ver);
    return "stashrestore: restored " + std::to_string(count_recs(pick->payload)) +
           " item record(s); open the shared stash to apply them";
}

// The shared stash as the Host would persist it now. While the Host has the stash open its container is the newest
// state, ahead of the payload. `handoff` adds the counters a hot reload needs to resume without a new baseline.
void stash_fill_world(meta::EnvWorld &w, bool handoff)
{
    if (!stash_on())
        return;
    const HostStash &S = H.stash;
    if (handoff)
    {
        // The envelope may still carry the stash of an earlier reload: only the live state is handed over.
        w.shared_stash.clear();
        w.stash_host_base = false;
        w.stash_ver = 0;
        w.stash_applied = false;
    }
    uint64_t ver = S.ver;
    bool applied = S.ver > 0 && S.hostAppliedVer >= S.ver;
    if (S.isOpen && S.baselined && !S.liveSnap.empty())
    {
        w.shared_stash = stash_merge(S.liveSnap, S.unapplied);
        w.stash_host_base = true;
        if (w.shared_stash != S.payload)
            ++ver;
        applied = true;
        x0::logf("stash.meta src=live ver=%llu items=%d", (unsigned long long)S.ver, count_recs(w.shared_stash));
    }
    else if (!S.payload.empty())
    {
        w.shared_stash = S.payload;
        w.stash_host_base = S.hostBase;
    }
    if (handoff && !w.shared_stash.empty())
    {
        w.stash_ver = ver;
        w.stash_applied = applied;
    }
}

const std::string &client_key();
void swap_abandon(const char *why);
void swap_note_timeline(const std::string &cid, int kh, bool busy);
void swap_note_save();
std::pair<std::string, std::string> extract_mod_sig_and_manifest();
bool capture_env_player(const std::string &ckey, bool includeMods, meta::EnvPlayer &pOut, std::string &v1PayloadOut,
                        int &wornNOut, int &packNOut, long long &moneyOut, uint64_t &invHashOut, uint64_t &modHashOut,
                        bool freshMods = false);

void host_tick()
{
    double now = x0::now();
    host_stash_tick(now);

    if (enabled())
    {
        char lbGuid[40] = {};
        const int curLb = s2m_load_begins(lbGuid);
        if (H.lastLoadBegins < 0)
            H.lastLoadBegins = curLb;
        else if (curLb > H.lastLoadBegins)
        {
            H.lastLoadBegins = curLb;
            H.loadBeginsBusy = true;
            rtl_begin();
            host_on_load_begin(lbGuid);
        }
        host_load_swap_tick(now);
#ifndef S2M_VAULT_TEST
        if (rtl_wants_busy_poll())
        {
            s2r::Stats st;
            if (s2r::x0_stats(st))
                rtl_note_busy(st.sx_busy);
        }
#endif
        {
            std::lock_guard<std::mutex> lk(g_shadowMu);
            set_cached_load_busy_locked(H.hostLoadBusy || H.loadBeginsBusy);
        }
        if (!H.hostLoadBusy && !H.loadBeginsBusy &&
            (now - H.cachedHostSnapAt >= 2.0 || !H.cachedHostPlayer.has_value()))
        {
            H.cachedHostSnapAt = now;
            std::string wantLog;
            bool needLog = false;
            {
                std::lock_guard<std::mutex> lk(g_shadowMu);
                needLog = H.curWorld.quest_log.empty();
            }
            if (needLog) // first-upgrade load: no nola_<hguid>.sav yet, quest_log.txt may not have existed at
                         // host_on_load
                (void)x0::read_text(x0::bridge_dir() + L"quest_log.txt", wantLog);
            auto [pak, man] = extract_mod_sig_and_manifest();
            const std::string &hkey = client_key();
            meta::EnvPlayer hostP;
            std::string v1;
            int wn = 0, pn = 0;
            long long mon = 0;
            uint64_t ih = 0, mh = 0;
            const bool hasHost = capture_env_player(hkey, true, hostP, v1, wn, pn, mon, ih, mh);
            std::lock_guard<std::mutex> lk(g_shadowMu);
            H.cachedCurGuid = H.curGuid;
            H.cachedCurCid = H.curCid;
            H.cachedCurKh = H.curKh;
            H.cachedPakSig = std::move(pak);
            H.cachedModManifest = std::move(man);
            H.cachedHostCkey = hkey;
            if (!wantLog.empty() && H.curWorld.quest_log.empty())
                H.curWorld.quest_log = std::move(wantLog);
            if (hasHost)
                H.cachedHostPlayer = std::move(hostP);
        }
    }

    int n = x0::hub() ? x0::views() : 1;
    if (n > x0::kMaxClients)
        n = x0::kMaxClients;
    for (int vi = 0; vi < n; ++vi)
    {
        HostView &hv = H.v[vi];
        const x0::Peer &p = x0::peer(vi);
        // Safety valve — a lost #VB P confirm must never leave this peer's #VS stream muted for the session.
        if (hv.vsFence && now - hv.vsFenceAt > kVsFenceMaxSec)
            host_unfence_vs(vi, "fence_timeout", H.curGuid);
        if (p.state != x0::Peer::up)
        {
            if (H.stash.lockHolder > 0 && (H.stash.lockView == vi || H.stash.lockHolder == x0::view_pid(vi)))
                host_release_lock("peer_disconnect");
            hv.tx.reset();
            hv.txEmpty = false;
            hv.preClientClone = false;
            hv.rx.reset();
            hv.askOn = false;
            hv.stTx.reset();
            hv.stRx.reset();
            hv.stRxDoneVer = 0;
            hv.stClientVer = 0;
            hv.stSeSeq = 0;
            hv.stSeVer = 0;
            hv.stSeUntil = 0;
            hv.scMode = 0;
            hv.scSeq = 0;
            hv.scCver = 0;
            hv.scAt = 0;
            hv.vsIRx.reset();
            hv.vsMRx.reset();
            hv.vsAckStr.clear();
            hv.vsAckUntil = 0;
            // A reconnecting Client restarts its #VS sequence at 1: drop the old high-water marks or every packet
            // it sends this session would look stale. The fence itself stays until the new session confirms.
            hv.vsLastISeq = 0;
            hv.vsLastMSeq = 0;
            continue;
        }
        if (enabled())
        {
            hv.vsIRx.expire(now);
            hv.vsMRx.expire(now);
            if (!hv.ckey.empty())
            {
                const x0::Snap &rs = x0::remote(vi);
                if (rs.ok && rs.has_pos)
                {
                    std::lock_guard<std::mutex> lk(g_shadowMu);
                    auto &pm = H.shadow[active_shadow_cid_locked()];
                    auto pit = pm.find(hv.ckey);
                    if (pit != pm.end())
                    {
                        pit->second.x = rs.x;
                        pit->second.y = rs.y;
                        pit->second.z = rs.z;
                        pit->second.yaw = static_cast<float>(rs.yaw);
                    }
                }
            }
            if (hv.tx.timed_out(now, hv.txEmpty ? 4.0 : kTxTimeout))
                hv.tx.reset();
            else
                (void)hv.tx.due_kick(now);
            hv.rx.expire(now);
            if (hv.askOn && now - hv.askAt > 12.0)
                hv.askOn = false;
            const bool loadBusy = H.hostLoadBusy || H.loadBeginsBusy;
            if (!loadBusy && p.live && !hv.tx.on && !hv.rx.on && !hv.askOn && now >= hv.periodicAt)
            {
                hv.periodicAt = now + kPeriodicGap;
                host_ask_view(vi, "latest");
            }
        }
        if (stash_on())
        {
            hv.stRx.expire(now);
            if (hv.stTx.on)
            {
                if (hv.stTx.timed_out(now))
                    hv.stTx.reset();
                else
                    (void)hv.stTx.due_kick(now);
            }
            else if (p.live && H.stash.ver > 0 && !H.stash.payload.empty() && hv.stClientVer != H.stash.ver &&
                     !hv.tx.on && !hv.rx.on && !hv.stRx.on)
            {
                auto chunks = chunk_str(H.stash.payload);
                if ((int)chunks.size() <= kMaxChunks)
                {
                    hv.stTx.start(H.stash.ver, std::move(chunks), now);
                }
                else
                {
                    x0::logf(x0::LogLevel::Error, "stash.push ok=0 why=too_large view=%d ver=%llu chunks=%zu max=%d",
                             vi, (unsigned long long)H.stash.ver, chunks.size(), kMaxChunks);
                    hv.stClientVer = H.stash.ver;
                    if (hv.stSpLogSeq != 0)
                    {
                        hv.stSeSeq = hv.stSpLogSeq;
                        hv.stSeVer = 0;
                        hv.stSeUntil = now + 1.5;
                    }
                }
            }
        }
    }
}

// -------------------------------------------------------------------------
// Client state
// -------------------------------------------------------------------------
enum class RState : uint8_t
{
    none = 0,
    wait_pawn,
    settle,
    requesting,
    receiving
};

struct ClientStash
{
    uint64_t ver = 0;
    uint64_t appliedVer = 0;
    std::string payload;
    bool isOpen = false;
    std::string openSnap, liveSnap;
    double lastPollAt = 0;

    // Incoming SR
    ChunkRx rx;

    // Outgoing TS
    ChunkTx tx;
    std::string txPayload;
    int txRetries = 0; // automatic re-sends of txPayload after a non-conflict transport timeout

    // Shared stash lock state (#SS / #SC)
    int ssHolder = -1;
    uint64_t ssVer = 0;
    StashLock ssState = StashLock::Idle;
    bool ssSeen = false;
    bool ssBase = true;                 // the Host's payload descends from a capture of the Host's own container
    double hostWaitUntil = 0;           // while in the future, #SC tells the Host a player waits for its baseline
    std::vector<std::string> unapplied; // records of the applied payload this container could not take, verbatim
    uint64_t claimSeq = 0;
    double tieLogAt = -1e9;

    // Post-reload / connect pull handshake (#VB SP / #VA SE)
    bool synced = false;
    bool pullOn = false;
    uint64_t pullSeq = 0;
    double pullKickAt = 0;
    double blockToastAt = -1e9;
    int blockedOpens = 0;
    bool peerWasUp = false;
};

struct ClientState
{
    std::string ckey;
    uint64_t nextSeq = 100;
    uint64_t lastAskSeq = 0;

    // Upload (#VB S)
    ChunkTx tx;
    std::string txGuid;
    uint64_t txHash64 = 0;
    std::string lastAckedGuid;
    uint64_t lastAckedHash64 = 0;
    // Payload of the upload in flight, and the newest one the Host acked (with the Host it was acked by). The
    // acked copy outlives restores and is the only record of this character a Host that answers "empty" can
    // be corrected with.
    std::string txPayload;
    std::string ownRecord;
    std::string ownRecordPeerId;
    // The mod blob of each class in the newest record this client sent or restored, with its hash: what an upload
    // falls back to when a fresh capture turns out to be the host's own copy of that class.
    struct ModUp
    {
        s2x_modsub::Entry e;
        uint64_t hash = 0;
    };
    std::unordered_map<std::string, ModUp> modUp;
    // Hash of each profile-scoped class last handed to the profile store (or seeded from it).
    std::unordered_map<std::string, uint64_t> profHash;
    uint64_t noopSeq = 0;
    double noopUntil = 0;
    int lastPeerSessions = -1;
    std::string lastPeerId;

    // Restore (#VB G / #VA R / #VB K / curtain hydration)
    RState rs = RState::none;
    bool hydrationBusy = false;
    uint64_t oldPawn = 0;
    std::string rGuid;
    int rHs = -1, rKh = -1;
    uint64_t rKhGen = 0;
    uint64_t rSeq = 0;
    std::string rSrc;
    ChunkRx rRx;
    double rAt = 0;
    double rSettleAt = 0;
    double rKickAt = 0;
    // Quiet window after a completed vault.restore so recreated items never re-fire quest item events.
    double restoreQuietUntil = 0;

    ClientStash stash;

    // Clean-Sheet RAM Shadow (#VS) & Stage 2 Prefetch
    uint64_t vsSeq = 1;
    ChunkTx vsInvTx;
    ChunkTx vsModTx;
    std::string vsCid;
    std::string vsModHashHex;
    uint64_t vsLastInvHash = 0;
    uint64_t vsLastModHash = 0;
    double vsInvCheckAt = 0;
    double vsModCheckAt = 0;
    double vsForceUntil = 0;
    // Post-restore sync confirm (#VB P|<seq>|<guid>|<ckey>) that lifts the Host's #VS fence for this peer.
    std::string vsSyncGuid;
    uint64_t vsSyncSeq = 0;
    double vsSyncUntil = 0;
    // Host advertised a save guid this Client has not loaded yet (#VA Q|<seq>|<guid>): hold #VS until the
    // SaveXfer lands and C.rGuid catches up. Bounded so a missed transfer can never mute the stream for a session.
    std::string vsHoldGuid;
    double vsHoldUntil = 0;
    std::optional<meta::EnvEnvelope> prefetchedEnv;

    double archiveAt = 0;
    int restoresOk = 0, uploadsOk = 0;
} C;

// The host save a reloaded DLL's client session had loaded, kept until that session's role is set.
struct HotLoaded
{
    int kh = -1;
    uint64_t gen = 0;
    bool pending = false;
} g_hotLoaded;

std::string client_cur_cid();

const std::string &client_key()
{
    if (!C.ckey.empty())
        return C.ckey;
    std::wstring p = x0::bridge_dir() + L"vault_cid.txt";
    std::string s;
    if (x0::read_text(p, s))
    {
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
            s.pop_back();
        if (tok_ok(s, 32))
        {
            C.ckey = s;
            return C.ckey;
        }
    }
    std::random_device rd;
    uint64_t a = ((uint64_t)rd() << 32) ^ (uint64_t)rd() ^ GetTickCount64() ^ ((uint64_t)GetCurrentProcessId() << 17);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%012llx", (unsigned long long)(a & 0xFFFFFFFFFFFFULL));
    C.ckey = buf;
    x0::write_text(p, C.ckey + "\n", true);
    x0::logf("vault.ckey act=created ckey=%s", C.ckey.c_str());
    return C.ckey;
}

std::vector<std::string> chunk_str_cap(const std::string &data, size_t maxChunk)
{
    std::vector<std::string> c;
    if (data.empty())
    {
        c.push_back("");
        return c;
    }
    const size_t cap = maxChunk > 0 ? maxChunk : kChunk;
    for (size_t i = 0; i < data.size(); i += cap)
        c.push_back(data.substr(i, std::min(cap, data.size() - i)));
    return c;
}

// 30 s modsub capture cache; dropped on every load/restore/role boundary so stale blobs never cross one.
struct ModCapState
{
    std::vector<s2x_modsub::Entry> entries;
    double at = -1e9;
    std::string lastCapSig;
} g_modCap;

void modcap_invalidate()
{
    g_modCap.entries.clear();
    g_modCap.lastCapSig.clear();
    g_modCap.at = -1e9;
}

// Key the player's profile file is stored under: the platform account (SteamID64, else the EOS product user id), so
// it follows the player to another install; the install key while no platform is up. Settled once a platform is up;
// until then each call looks again, and a change of owner starts the profile bookkeeping over.
struct ProfileOwner
{
    std::string key;
    const char *kind = "";
    bool settled = false;
} g_profileOwner;

const std::string &profile_owner()
{
    if (g_profileOwner.settled)
        return g_profileOwner.key;
    std::string key;
    const char *kind = "install";
    if (const uint64_t sid = s2r::steam_self_id(); sid != 0)
    {
        key = std::to_string(sid);
        kind = "steam";
    }
    else if (std::string puid = s2r::eos_puid(); tok_ok(puid, 32))
    {
        key = std::move(puid);
        kind = "eos";
    }
    const bool platform = kind[0] != 'i';
    if (!platform)
        key = client_key();
    if (key != g_profileOwner.key)
    {
        C.profHash.clear();
        x0::logf("vault.profile act=owner kind=%s key=%.6s...%s", kind, key.c_str(),
                 platform ? "" : " why=no_platform");
    }
    g_profileOwner.key = std::move(key);
    g_profileOwner.kind = kind;
    g_profileOwner.settled = platform;
    return g_profileOwner.key;
}

// The stored profile blob of `cls`. A class the account has no blob for yet is copied once from the install key's
// profile (the old one stays): profiles written before the account key existed live there.
bool profile_read(const std::string &owner, const std::string &cls, std::string &out)
{
    if (s2x_modsub::profile_blob(owner, cls, out) && !out.empty())
        return true;
    const std::string &install = client_key();
    std::string old;
    if (owner == install || !s2x_modsub::profile_blob(install, cls, old) || old.empty())
        return false;
    s2x_modsub::profile_store(owner, cls, old);
    x0::logf("vault.profile act=migrate cls=%s bytes=%zu from=install", lf_q(cls).c_str(), old.size());
    out = std::move(old);
    return true;
}

// Per-class rules for the mod blobs a client is about to upload (record and #VS), applied to a fresh capture:
//  * a blob equal to the host's own copy of that class that the game itself put there (a save load, not the player's
//    own edit) is not uploaded unless the record this client holds already had that exact blob; the previous blob
//    of the class is sent instead (none: the class is left out);
//  * a profile-scoped blob whose hash changed is handed to the profile store, unless it equals a hash the host
//    reported or the host's hashes for the class are not known yet (it is looked at again at the next capture).
// Returns true when `out` replaces `live` as the list to upload.
bool client_filter_mod_capture(const std::vector<s2x_modsub::Entry> &live, std::vector<s2x_modsub::Entry> &out)
{
    bool changed = false;
    out.reserve(live.size());
    for (const auto &e : live)
    {
        const s2x_modsub::BlobId id = s2x_modsub::entry_blob_id(e);
        auto up = C.modUp.find(e.class_path);
        const bool hostCopy = s2x_modsub::is_host_copy(e.class_path, id.hash);
        if (hostCopy && s2x_modsub::changed_by_game_load(e.class_path, id.hash) &&
            (up == C.modUp.end() || up->second.hash != id.hash))
        {
            changed = true;
            x0::log_everyf(x0::LogLevel::Warn, "vault.mod_upload.refuse." + e.class_path, 60.0,
                           "vault.mod_upload act=refuse_host_copy cls=%s hash=%016llx bytes=%zu kept=%d",
                           lf_q(e.class_path).c_str(), static_cast<unsigned long long>(id.hash), id.bytes,
                           up != C.modUp.end() ? 1 : 0);
            if (up != C.modUp.end())
                out.push_back(up->second.e);
            continue;
        }
        if (up == C.modUp.end())
            up = C.modUp.emplace(e.class_path, ClientState::ModUp{}).first;
        if (up->second.hash != id.hash || up->second.e.b64_data.empty())
        {
            up->second.e = e;
            up->second.hash = id.hash;
        }
        out.push_back(e);
        if (!s2x_modsub::is_profile_scope(e.class_path))
            continue;
        auto ph = C.profHash.find(e.class_path);
        if (ph != C.profHash.end() && ph->second == id.hash)
            continue;
        // A blob the game's own load put there and the host reported is the host's, whoever it came from; one the
        // player made equal to it is theirs.
        if (hostCopy && s2x_modsub::changed_by_game_load(e.class_path, id.hash))
            continue;
        if (!s2x_modsub::host_hashes_known(e.class_path))
        {
            x0::log_everyf(x0::LogLevel::Info, "vault.profile.wait." + e.class_path, 120.0,
                           "vault.profile act=wait cls=%s why=host_hashes_unknown", lf_q(e.class_path).c_str());
            continue;
        }
        std::vector<uint8_t> raw;
        if (x0::modsub::b64url_decode(e.b64_data, raw) && !raw.empty())
        {
            s2x_modsub::profile_store(profile_owner(), e.class_path,
                                      std::string_view(reinterpret_cast<const char *>(raw.data()), raw.size()));
            x0::logf("vault.profile act=store cls=%s bytes=%zu hash=%016llx", lf_q(e.class_path).c_str(), raw.size(),
                     static_cast<unsigned long long>(id.hash));
        }
        C.profHash[e.class_path] = id.hash;
    }
    return changed;
}

// For every profile-scoped class the live subsystems hold, the player's profile file wins over the record's blob: it
// is the player's own newest settings, where a record only holds what that campaign last saw. A record blob that
// equals a hash the host reported is the host's copy (it leaked into the record earlier): the profile replaces it,
// and with no profile the class is left out of the restore (the live state already is that copy). While the host's
// hashes for the class are unknown (an older host never sends them) the profile may be frozen and nothing is
// stored into it, so a record that has the class keeps its blob and the profile only fills a class it lacks.
void seed_profile_mods(std::vector<s2x_modsub::Entry> &mods)
{
    std::vector<s2x_modsub::Entry> live;
    if (!s2x_modsub::capture_all(live))
        return;
    const std::string &owner = profile_owner();
    for (const auto &e : live)
    {
        if (!s2x_modsub::is_profile_scope(e.class_path))
            continue;
        auto rec = std::find_if(mods.begin(), mods.end(),
                                [&](const s2x_modsub::Entry &m) { return m.class_path == e.class_path; });
        if (rec != mods.end() && !s2x_modsub::host_hashes_known(e.class_path))
            continue;
        const bool recHost =
            rec != mods.end() && s2x_modsub::is_host_copy(e.class_path, s2x_modsub::entry_blob_id(*rec).hash);
        std::string blob;
        if (!profile_read(owner, e.class_path, blob))
        {
            if (recHost)
            {
                x0::logf("vault.profile act=skip_host_copy cls=%s why=no_profile", lf_q(e.class_path).c_str());
                mods.erase(rec);
            }
            continue;
        }
        s2x_modsub::Entry s;
        s.class_path = e.class_path;
        s.fmt = "bin";
        s.b64_data = x0::modsub::b64url_encode(reinterpret_cast<const uint8_t *>(blob.data()), blob.size());
        const s2x_modsub::BlobId id = s2x_modsub::entry_blob_id(s);
        const bool replaced = rec != mods.end();
        if (replaced)
        {
            if (s2x_modsub::entry_blob_id(*rec).hash == id.hash)
            {
                C.profHash[s.class_path] = id.hash;
                continue;
            }
            if (recHost)
                x0::logf("vault.profile act=skip_host_copy cls=%s why=profile", lf_q(e.class_path).c_str());
            *rec = std::move(s);
        }
        else
        {
            if (mods.size() >= s2x_modsub::kMaxEntries)
                break;
            mods.push_back(std::move(s));
        }
        C.profHash[e.class_path] = id.hash;
        x0::logf("vault.profile act=seed cls=%s bytes=%zu hash=%016llx replaced=%d", lf_q(e.class_path).c_str(),
                 blob.size(), static_cast<unsigned long long>(id.hash), replaced ? 1 : 0);
    }
}

// ---- The client's own quickslots -------------------------------------------------------------------------------
// The game does not expose the quickslots to anything NOLA reads live, so they come from the newest save this client
// itself wrote after joining: a worker reads that file and parses the character block. The newest result is kept for
// the record the client uploads and for patching the save it loads when it joins again.
struct QuickWatch
{
    std::mutex mu;
    bool known = false; // read from a save written this session
    std::array<std::string, 4> quick;
    std::string peerId; // host session `quick` belongs to
    bool envKnown = false;
    std::array<std::string, 4> envQuick; // from the record that came with the host's world package
    uint64_t epoch = 1;                  // bumped on every role change: a read started earlier is dropped
    // The scan job (set under mu before it is submitted) and the worker's per-save bookkeeping.
    std::wstring jobDir;
    uint64_t jobBaseMs = 0;
    uint64_t jobEpoch = 0;
    std::string jobPeer;
    std::string seenKey; // newest save version already read
    std::string tryKey;  // newest save version being tried, and how often
    int tries = 0;
    PTP_WORK work = nullptr;
    std::atomic<bool> busy{false};
    // Game thread only.
    uint64_t baseMs = 0; // saves older than the join are not this session's
    double nextAt = 0;
    std::wstring dirCache;
    std::wstring dirFolder;
    double dirAt = -1e9;
} g_qw;

constexpr double kQuickPollGap = 4.0;
constexpr double kQuickDirRecheckS = 30.0; // resolving the save folder walks the platform directories
constexpr uint64_t kQuickJoinSlackMs = 2000;
constexpr int kQuickMaxTries = 3;

#ifdef S2M_VAULT_TEST
bool (*g_quickReaderHook)(const std::string &raw, std::array<std::string, 4> &out) = nullptr;
#endif

bool read_quick_raw(const std::string &raw, std::array<std::string, 4> &out)
{
#ifdef S2M_VAULT_TEST
    if (g_quickReaderHook)
        return g_quickReaderHook(raw, out);
#endif
    return s2m_savefile::read_quick(raw, out);
}

size_t quick_set_count(const std::array<std::string, 4> &q)
{
    return static_cast<size_t>(std::count_if(q.begin(), q.end(), [](const std::string &s) { return !s.empty(); }));
}

bool quick_read_save(const std::wstring &path, std::array<std::string, 4> &q, const char *&why)
{
    uint64_t size = 0, mtimeMs = 0, hash = 0;
    std::vector<uint8_t> bytes;
    if (!compute_sav_stamp(path, size, mtimeMs, hash, &bytes))
    {
        why = "unreadable";
        return false;
    }
    const std::string file(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    uint32_t rawSize = 0;
    std::string stream, raw, err;
    if (!sav_split_raw(file, rawSize, stream) || rawSize < 16 || rawSize > 256u * 1024u * 1024u)
    {
        why = "container";
        return false;
    }
    if (!s2m_oodle::ready(err) || !s2m_oodle::codec().dec(stream, rawSize, raw, err) || raw.size() != rawSize)
    {
        why = "decode";
        return false;
    }
    if (!read_quick_raw(raw, q))
    {
        why = "parse";
        return false;
    }
    return true;
}

// Worker: finds the newest save of the client's save folder, and reads it when it is a version not read yet.
VOID CALLBACK quick_work_cb(PTP_CALLBACK_INSTANCE, PVOID, PTP_WORK)
{
    struct BusyGuard
    {
        ~BusyGuard()
        {
            g_qw.busy.store(false, std::memory_order_release);
        }
    } busyGuard;
    std::wstring dir;
    uint64_t baseMs = 0, epoch = 0;
    std::string peer;
    {
        std::lock_guard<std::mutex> lk(g_qw.mu);
        dir = g_qw.jobDir;
        baseMs = g_qw.jobBaseMs;
        epoch = g_qw.jobEpoch;
        peer = g_qw.jobPeer;
    }
    std::wstring bestPath;
    uint64_t bestMt = 0;
    s2m_savescan::for_each_file(dir + L"*.sav", [&](const WIN32_FIND_DATAW &fd) {
        const uint64_t mt = s2m_savescan::mtime_of(fd);
        if (bestPath.empty() || mt > bestMt)
        {
            bestPath = dir + fd.cFileName;
            bestMt = mt;
        }
        return true;
    });
    if (bestPath.empty())
        return;
    uint64_t size = 0, mtimeMs = 0;
    if (!stat_file_unix_ms(bestPath, size, mtimeMs) || mtimeMs + kQuickJoinSlackMs < baseMs)
        return;
    const std::string key = nola::utf::w2u(bestPath) + "|" + std::to_string(size) + "|" + std::to_string(mtimeMs);
    {
        std::lock_guard<std::mutex> lk(g_qw.mu);
        if (epoch != g_qw.epoch || key == g_qw.seenKey)
            return;
        if (key != g_qw.tryKey)
        {
            g_qw.tryKey = key;
            g_qw.tries = 0;
        }
        if (g_qw.tries >= kQuickMaxTries)
            return;
        ++g_qw.tries;
    }
    std::array<std::string, 4> q;
    const char *why = "";
    const bool ok = quick_read_save(bestPath, q, why);
    bool stale = false;
    {
        std::lock_guard<std::mutex> lk(g_qw.mu);
        stale = epoch != g_qw.epoch;
        if (ok && !stale)
        {
            g_qw.quick = q;
            g_qw.known = true;
            g_qw.peerId = peer;
            g_qw.seenKey = key;
        }
    }
    if (stale)
        return;
    if (ok)
        x0::logf("vault.quick act=capture src=save file=%s set=%zu",
                 lf_q(nola::utf::w2u(std::filesystem::path(bestPath).filename().wstring())).c_str(),
                 quick_set_count(q));
    else
        x0::logf(x0::LogLevel::Warn, "vault.quick act=capture ok=0 why=%s", why);
}

// Data directory of the save folder the game writes this client's saves to.
bool client_data_dir(std::wstring &out)
{
    std::wstring platDir, wcd;
    if (!resolve_save_plat_dir(platDir, wcd))
        return false;
    std::wstring folder;
    if (!s2n_save_api_folder(&folder) || folder.empty())
        return false;
    while (!folder.empty() && csx::is_sep(folder.back()))
        folder.pop_back();
    if (folder.empty())
        return false;
    out = platDir + L"\\" + folder + L"\\Data\\";
    return true;
}

// Hands the scan to the worker every few seconds. Only the cheap parts run on the game thread: the save folder is
// resolved at most every 30 s (or when the game switches folder), the directory listing, the file reads and the
// parse all run on the worker.
void client_quick_tick(double now)
{
    if (now < g_qw.nextAt)
        return;
    g_qw.nextAt = now + kQuickPollGap;
    if (g_qw.busy.load(std::memory_order_acquire))
        return;
    if (g_qw.baseMs == 0)
        g_qw.baseMs = static_cast<uint64_t>(host_now_unix_sec() * 1000.0);
    std::wstring folder;
    if (!s2n_save_api_folder(&folder) || folder.empty())
        return;
    if (g_qw.dirCache.empty() || folder != g_qw.dirFolder || now < g_qw.dirAt || now - g_qw.dirAt >= kQuickDirRecheckS)
    {
        g_qw.dirAt = now;
        g_qw.dirFolder = folder;
        if (!client_data_dir(g_qw.dirCache))
            g_qw.dirCache.clear();
    }
    if (g_qw.dirCache.empty())
        return;
    PTP_WORK work = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_qw.mu);
        if (!g_qw.work)
            g_qw.work = CreateThreadpoolWork(&quick_work_cb, nullptr, nullptr);
        work = g_qw.work;
        g_qw.jobDir = g_qw.dirCache;
        g_qw.jobBaseMs = g_qw.baseMs;
        g_qw.jobEpoch = g_qw.epoch;
        g_qw.jobPeer = x0::peer().id;
    }
    if (!work)
        return;
    g_qw.busy.store(true, std::memory_order_release);
    SubmitThreadpoolWork(work);
}

// A role change starts a new session: nothing read before it describes the next host's save.
void quick_reset()
{
    {
        std::lock_guard<std::mutex> lk(g_qw.mu);
        g_qw.known = false;
        g_qw.quick = {};
        g_qw.peerId.clear();
        g_qw.envKnown = false;
        g_qw.envQuick = {};
        g_qw.seenKey.clear();
        g_qw.tryKey.clear();
        g_qw.tries = 0;
        ++g_qw.epoch;
    }
    g_qw.baseMs = 0;
    g_qw.nextAt = 0;
    g_qw.dirCache.clear();
}

// Waits for a read in flight and releases the pool object (module shutdown).
void quick_shutdown()
{
    PTP_WORK w = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_qw.mu);
        w = g_qw.work;
        g_qw.work = nullptr;
    }
    if (w)
    {
        WaitForThreadpoolWorkCallbacks(w, FALSE);
        CloseThreadpoolWork(w);
    }
    g_qw.busy.store(false);
}

bool capture_env_player(const std::string &ckey, bool includeMods, meta::EnvPlayer &pOut, std::string &v1PayloadOut,
                        int &wornNOut, int &packNOut, long long &moneyOut, uint64_t &invHashOut, uint64_t &modHashOut,
                        bool freshMods)
{
    pOut = meta::EnvPlayer{};
    pOut.ckey = ckey;
    v1PayloadOut.clear();
    wornNOut = 0;
    packNOut = 0;
    moneyOut = 0;
    invHashOut = 0;
    modHashOut = 0;

    x0::Ref pw = local_pawn();
    if (!pw || !s2x_isn::ready())
        return false;
    if (!x0::call_b(pw, L"IsAlive", true))
        return false;
    uintptr_t ctr = s2x_isn::pawnCtr(pw.address());
    if (!ctr)
        return false;

    x0::Vec3 pos{};
    if (x0::call_v(pw, L"K2_GetActorLocation", pos))
    {
        pOut.x = pos.x;
        pOut.y = pos.y;
        pOut.z = pos.z;
    }
    x0::Call rc(pw, L"K2_GetActorRotation");
    x0::Rot rot{};
    if (rc.run() && rc.rr(rot))
        pOut.yaw = static_cast<float>(rot.yaw);

    long long money = 0;
    get_money(pw, money);
    pOut.money = money;
    moneyOut = money;
    int hp = 100;
    get_hp(pw, hp);
    float fhp = static_cast<float>(hp);
    (void)call_get_f(pw, L"GetHP", fhp);
    pOut.hp = fhp;
    (void)call_get_f(pw, L"GetBleeding", pOut.bleeding);
    (void)call_get_f(pw, L"GetRadiation", pOut.radiation);
    (void)call_get_f(pw, L"GetCurrentHungerPoints", pOut.hunger);
    (void)call_get_f(pw, L"GetCurrentSleepinessPoints", pOut.sleepiness);
    if (!call_get_f(pw, L"GetCurrentThirstPoints", pOut.thirst))
        pOut.thirst = -1.0f;

    std::string out = "V1|" + std::to_string(money) + "|" + std::to_string(static_cast<int>(std::lround(fhp)));

    std::vector<s2x_is::Inst> insts;
    if (!s2x_isn::list(ctr, false, true, insts))
        return false;
    std::unordered_map<uint32_t, long long> uidCount;
    uidCount.reserve(insts.size());
    for (const auto &it : insts)
        if (it.uid != 0 && it.n > 0)
            uidCount[it.uid] = it.n;

    char handSid[128] = {};
    const bool hasHand = s2n_hand_sid(handSid, static_cast<int>(sizeof handSid)) && handSid[0] != '\0';

    std::unordered_set<uint32_t> wornUids;
    uint32_t eqIds[17] = {};
    if (s2x_isn::eq_uids(static_cast<uintptr_t>(pw.address()), eqIds))
    {
        for (int s = 1; s <= 16; ++s)
        {
            uint32_t uid = eqIds[s];
            if (uid == 0 || uid >= 0xfffffff0u)
                continue;
            s2x_is::IState st;
            if (!s2x_isn::capture(uid, st) || st.sid.empty())
                continue;
            if (is_protected_item(uid, st.sid))
                continue;
            long long cnt = 1;
            if (auto cit = uidCount.find(uid); cit != uidCount.end() && cit->second > 1)
                cnt = cit->second;
            wornUids.insert(uid);
            std::string enc = s2x_is::encSid(st);
            if (hasHand && pOut.active_hand_slot < 0 && st.sid == handSid)
                pOut.active_hand_slot = s;
            pOut.worn.push_back({s, cnt, enc});
            out += ";W|" + std::to_string(s) + "|" + enc;
            if (cnt > 1)
                out += "|" + std::to_string(cnt);
            ++wornNOut;
        }
    }

    for (const auto &it : insts)
    {
        if (it.n <= 0 || it.st.sid.empty())
            continue;
        if (wornUids.count(it.uid) > 0)
            continue;
        if (is_protected_item(it.uid, it.st.sid))
            continue;
        std::string enc = s2x_is::encSid(it.st);
        pOut.pack.push_back({it.n, enc});
        out += ";I|" + std::to_string(it.n) + "|" + enc;
        ++packNOut;
    }

    const std::wstring &bdir = x0::bridge_dir();
    if (!bdir.empty())
    {
        (void)x0::read_text(bdir + L"taken_mine.txt", pOut.taken_mine);
        std::wstring qmFile = x0::is_host() ? L"qshare_mine.txt" : L"client_qshare_mine.txt";
        (void)x0::read_text(bdir + qmFile, pOut.qshare_mine);
    }

    pOut.player_mod_kv = s2x_modbus::export_player_kv(-1);

    if (x0::is_client())
    {
        std::lock_guard<std::mutex> lk(g_qw.mu);
        if (g_qw.known)
        {
            pOut.quick = g_qw.quick;
            pOut.quick_known = true;
        }
    }

    // Compute inv+vitals hash BEFORE appending player_mod_blobs so #VS stays <1 KB decoupled.
    {
        std::vector<uint8_t> invBlob = meta::encode_player_blob(pOut);
        invHashOut = nola::hash::xxh64(invBlob.data(), invBlob.size());
    }

    if (includeMods && modsub_on())
    {
        // capture_all walks live UObjects: re-run only on save/restore boundaries (freshMods) or every 30 s.
        const double nowT = x0::now();
        if (freshMods || nowT < g_modCap.at || nowT - g_modCap.at >= 30.0)
        {
            std::vector<s2x_modsub::Entry> fresh;
            if (!s2x_modsub::capture_all(fresh))
                fresh.clear();
            g_modCap.entries = std::move(fresh);
            g_modCap.at = nowT;
        }
        const auto &liveCache = g_modCap.entries;
        std::vector<s2x_modsub::Entry> filtered;
        const bool useFiltered =
            x0::is_client() && !liveCache.empty() && client_filter_mod_capture(liveCache, filtered);
        const auto &modCache = useFiltered ? filtered : liveCache;
        if (!modCache.empty())
        {
            // Binary envelope blob: generous caps. Legacy V1 text payload keeps the 24 KB / 100 KB caps.
            const size_t baseBytes = out.size();
            (void)s2x_modsub::append_mod_entries(out, modCache);
            auto ar = s2x_modsub::append_mod_entries(pOut.player_mod_blobs, modCache, nullptr, true);
            if (ar.dropped_cap > 0 || ar.dropped_invalid > 0)
            {
                const char *topCls = "-";
                size_t topB64 = 0;
                for (const auto &me : modCache)
                {
                    if (me.b64_data.size() >= topB64)
                    {
                        topB64 = me.b64_data.size();
                        topCls = me.class_path.c_str();
                    }
                }
                const std::string sig = std::string(topCls) + "/" + std::to_string(topB64) + "/" +
                                        std::to_string(ar.dropped_cap) + "/" + std::to_string(ar.dropped_invalid);
                if (sig != g_modCap.lastCapSig)
                {
                    g_modCap.lastCapSig = sig;
                    x0::logf(x0::LogLevel::Warn,
                             "vault.modsub_cap ok=0 kept=%zu drop_cap=%zu drop_bad=%zu mod_bytes=%zu base_bytes=%zu "
                             "top_cls=%s top_b64=%zu",
                             ar.appended, ar.dropped_cap, ar.dropped_invalid, ar.mod_bytes, baseBytes,
                             lf_q(topCls).c_str(), topB64);
                }
            }
        }
    }
    if (!pOut.player_mod_blobs.empty())
        modHashOut = nola::hash::xxh64(pOut.player_mod_blobs.data(), pOut.player_mod_blobs.size());

    pOut.legacy_v1_payload = out;
    v1PayloadOut = std::move(out);
    return true;
}

bool client_capture(std::string &payload, int &wornN, int &packN, long long &moneyOut, bool fresh)
{
    meta::EnvPlayer dummy;
    uint64_t h1 = 0, h2 = 0;
    return capture_env_player(client_key(), true, dummy, payload, wornN, packN, moneyOut, h1, h2, fresh);
}

void sync_client_peer_session()
{
    const x0::Peer &p = x0::peer();
    if (p.state != x0::Peer::up || p.sessions != C.lastPeerSessions || p.id != C.lastPeerId)
    {
        if (p.state != x0::Peer::up || C.lastPeerSessions != -1)
        {
            C.lastAckedGuid.clear();
            C.lastAckedHash64 = 0;
            C.noopSeq = 0;
            C.noopUntil = 0;
        }
        if (p.state == x0::Peer::up)
        {
            C.lastPeerSessions = p.sessions;
            C.lastPeerId = p.id;
        }
        else
        {
            C.lastPeerSessions = -1;
            C.lastPeerId.clear();
        }
    }
}

void client_start_upload(uint64_t seq, const std::string &hguid, const char *why)
{
    if (!x0::is_client() || !enabled())
        return;
    if (C.rs != RState::none)
        return;
    sync_client_peer_session();
    std::string payload;
    int wn = 0, pn = 0;
    long long money = 0;
    if (!client_capture(payload, wn, pn, money, !(why && std::strcmp(why, "periodic") == 0)))
    {
        x0::logf("vault.upload ok=0 why=not_ready trigger=%s", why);
        return;
    }
    const std::string normGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
    const uint64_t hash64 = nola::hash::xxh64(payload.data(), payload.size());
    if (why && std::strcmp(why, "periodic") == 0 && !C.lastAckedGuid.empty() && C.lastAckedGuid == normGuid &&
        C.lastAckedHash64 == hash64)
    {
        if (seq != 0)
        {
            C.noopSeq = seq;
            C.noopUntil = x0::now() + 2.0;
        }
        x0::logf("vault.upload act=skip why=unchanged_periodic seq=%llu save=%s hash=%016llx", (unsigned long long)seq,
                 sub8(normGuid).c_str(), (unsigned long long)hash64);
        return;
    }
    auto chunks = chunk_str(payload);
    if ((int)chunks.size() > kMaxChunks)
    {
        x0::logf(x0::LogLevel::Warn, "vault.upload ok=0 why=too_large bytes=%zu chunks=%zu", payload.size(),
                 chunks.size());
        return;
    }
    C.tx.start(seq ? seq : ++C.nextSeq, std::move(chunks), x0::now());
    C.txGuid = normGuid;
    C.txHash64 = hash64;
    C.noopSeq = 0;
    C.noopUntil = 0;
    x0::logf("vault.upload act=start trigger=%s seq=%llu save=%s worn=%d pack=%d money=%lld bytes=%zu chunks=%zu", why,
             (unsigned long long)C.tx.id, sub8(C.txGuid).c_str(), wn, pn, money, payload.size(), C.tx.chunks.size());
    C.txPayload = std::move(payload);
}

void client_start_stash_upload(const std::string &payload)
{
    if (!x0::is_client() || !stash_on() || x0::peer().state != x0::Peer::up)
        return;
    auto chunks = chunk_str(payload);
    if ((int)chunks.size() > kMaxChunks)
    {
        x0::logf(x0::LogLevel::Warn, "stash.upload ok=0 why=too_large bytes=%zu", payload.size());
        return;
    }
    C.stash.tx.start(++C.nextSeq, std::move(chunks), x0::now());
    C.stash.txPayload = payload;
    x0::logf("stash.upload act=start seq=%llu bytes=%zu items=%d chunks=%zu", (unsigned long long)C.stash.tx.id,
             payload.size(), count_recs(payload), C.stash.tx.chunks.size());
}

struct WornRec
{
    int slot = 0;
    s2x_is::IState st;
    long long n = 1;
};
struct PackRec
{
    long long n = 0;
    s2x_is::IState st;
};

bool apply_items_and_mods_common(const x0::Ref &pw, uintptr_t ctr, long long wantMoney,
                                 const std::vector<WornRec> &worn, const std::vector<PackRec> &pack,
                                 const std::vector<s2x_modsub::Entry> &mods, const meta::EnvPlayer *optPlayer,
                                 const char *logSrc)
{
    if (!pw || !ctr)
        return false;

    if (optPlayer)
    {
        const meta::EnvPlayer &ep = *optPlayer;
        if (ep.x != 0.0 || ep.y != 0.0 || ep.z != 0.0)
        {
            x0::Vec3 curPos{};
            bool moveOk = !x0::call_v(pw, L"K2_GetActorLocation", curPos);
            if (!moveOk)
            {
                const double dx = curPos.x - ep.x, dy = curPos.y - ep.y, dz = curPos.z - ep.z;
                const double dist2 = dx * dx + dy * dy + dz * dz;
                if (dist2 > 200.0 * 200.0)
                {
                    const x0::Snap &r = x0::remote(0);
                    const double maxLeashCm = x0::fd("leashm", 350.0) * 100.0;
                    bool withinLeash = !r.ok || !r.has_pos;
                    if (!withinLeash)
                    {
                        const double rx = ep.x - r.x, ry = ep.y - r.y, rz = ep.z - r.z;
                        withinLeash = (rx * rx + ry * ry + rz * rz) <= maxLeashCm * maxLeashCm;
                    }
                    moveOk = withinLeash;
                }
            }
            if (moveOk)
            {
                x0::Call tc(pw, L"K2_TeleportTo");
                tc.v(L"DestLocation", {ep.x, ep.y, ep.z}).r(L"DestRotation", {0.0, (double)ep.yaw, 0.0});
                (void)tc.run();
            }
        }
        (void)call_set_i(pw, L"ForceSetHP", L"HP", static_cast<int64_t>(std::llround((double)ep.hp)));
        (void)call_set_f(pw, L"ForceSetBleeding", L"Bleeding", ep.bleeding);
        (void)call_set_f(pw, L"ForceSetRadiation", L"Radiation", ep.radiation);
        s2m_loadscreen_reanchor_dose();
        (void)call_set_f(pw, L"ForceSetCurrentHungerPoints", L"HungerPoints", ep.hunger);
        (void)call_set_f(pw, L"SetCurrentSleepinessPoints", L"SleepinessPoints", ep.sleepiness);
        if (ep.thirst >= 0.0f)
            (void)call_set_f(pw, L"SetCurrentThirstPoints", L"ThirstPoints", ep.thirst);
    }

    int unequipped = 0, keptProtected = 0;
    uint32_t eqIds[17] = {};
    if (s2x_isn::eq_uids(static_cast<uintptr_t>(pw.address()), eqIds))
    {
        for (int s = 1; s <= 16; ++s)
        {
            uint32_t uid = eqIds[s];
            if (uid == 0 || uid >= 0xfffffff0u)
                continue;
            s2x_is::IState curSt;
            std::string sid;
            if (s2x_isn::capture(uid, curSt))
                sid = curSt.sid;
            if (is_protected_item(uid, sid))
            {
                ++keptProtected;
                continue;
            }
            std::string err;
            if (s2n_join_api_unequip(pw.address(), s, &err))
                ++unequipped;
        }
    }

    std::vector<s2x_is::Inst> cur;
    int wiped = 0, wipeFail = 0;
    if (s2x_isn::list(ctr, false, false, cur))
    {
        for (const auto &it : cur)
        {
            if (it.n <= 0)
                continue;
            if (is_protected_item(it.uid, it.st.sid))
            {
                ++keptProtected;
                continue;
            }
            long long done = 0;
            if (s2x_isn::remove(ctr, it.uid, it.n, done) && done > 0)
                ++wiped;
            else
                ++wipeFail;
        }
    }

    const int activeHandSlot = (optPlayer && optPlayer->active_hand_slot > 0) ? optPlayer->active_hand_slot : -1;
    std::vector<const WornRec *> wornOrder;
    wornOrder.reserve(worn.size());
    for (const auto &w : worn)
        if (w.slot != activeHandSlot)
            wornOrder.push_back(&w);
    for (const auto &w : worn)
        if (w.slot == activeHandSlot)
            wornOrder.push_back(&w);

    int created = 0, createFail = 0, eqOk = 0, eqFail = 0;
    for (const WornRec *wp : wornOrder)
    {
        const WornRec &w = *wp;
        uint32_t uid = 0;
        if (!s2x_isn::create(ctr, w.st, w.n, uid) || uid == 0)
        {
            ++createFail;
            x0::logf(x0::LogLevel::Warn, "vault.restore act=skip_sid kind=worn sid=%s slot=%d n=%lld", w.st.sid.c_str(),
                     w.slot, w.n);
            continue;
        }
        ++created;
        std::string err;
        bool ok = s2n_join_api_equip_uid(pw.address(), uid, w.slot, &err);
        if (!ok)
            ok = s2n_join_api_equip(pw.address(), &w.st.sid, w.slot, &err);
        if (ok)
            ++eqOk;
        else
        {
            ++eqFail;
            x0::logf(x0::LogLevel::Warn, "vault.restore ok=0 act=equip sid=%s slot=%d uid=%u err=%s", w.st.sid.c_str(),
                     w.slot, uid, lf_q(err).c_str());
        }
    }

    for (const auto &p : pack)
    {
        uint32_t uid = 0;
        if (s2x_isn::create(ctr, p.st, p.n, uid))
            ++created;
        else
        {
            ++createFail;
            x0::logf(x0::LogLevel::Warn, "vault.restore act=skip_sid kind=pack sid=%s n=%lld", p.st.sid.c_str(), p.n);
        }
    }

    if (createFail > 0)
        x0::ui_msg("vault_skip", nola_text::tx(nola_text::T::sess_modstrict), 6.0);

    long long curMoney = 0;
    if (get_money(pw, curMoney) && curMoney != wantMoney)
        mod_money(pw, wantMoney - curMoney);

    std::vector<s2x_modsub::Entry> seededMods;
    if (modsub_on())
    {
        // A profile class the record lacks comes from this player's profile; every class restored here is what the
        // next upload may fall back to.
        seededMods = mods;
        seed_profile_mods(seededMods);
        C.modUp.clear();
        for (const auto &m : seededMods)
        {
            ClientState::ModUp &u = C.modUp[m.class_path];
            u.e = m;
            u.hash = s2x_modsub::entry_blob_id(m).hash;
        }
        s2x_modsub::restore_all(seededMods);
        modcap_invalidate();
    }
    else
        s2x_modsub::disarm_client_load_guard();

    ++C.restoresOk;
    // The items recreated above are not "new" pickups — keep quest item events quiet for a short settle
    // window so vault.restore never advances an OnPlayerGetItem quest branch.
    C.restoreQuietUntil = x0::now() + 2.0;
    x0::logf("vault.restore ok=1 src=%s save=%s worn=%d/%zu created=%d fail=%d wiped=%d wipe_fail=%d unreq=%d "
             "kept_q=%d mods=%zu money_from=%lld money_to=%lld",
             logSrc ? logSrc : C.rSrc.c_str(), sub8(C.rGuid).c_str(), eqOk, worn.size(), created, createFail, wiped,
             wipeFail, unequipped, keptProtected, modsub_on() ? seededMods.size() : mods.size(), curMoney, wantMoney);
    return true;
}

// Which record a restore is about to apply: the envelope's enqueue sequence and age (the Host's stamp against this
// PC's clock), the player's timeline stamps and the mod blobs it carries.
void log_restore_record(const meta::EnvHeader &h, const meta::EnvPlayer &ep)
{
    const double ageS =
        h.unix_ms != 0 ? std::max(0.0, host_now_unix_sec() - static_cast<double>(h.unix_ms) / 1000.0) : -1.0;
    x0::logf("vault.record src=cdc_env save=%s seq=%llu age_s=%.0f kh=%d first_kh=%d latest_kh=%d money=%lld "
             "worn=%zu pack=%zu mods=%s",
             sub8(h.hguid).c_str(), (unsigned long long)h.enq_seq, ageS, h.kh, ep.first_kh, ep.latest_kh,
             (long long)ep.money, ep.worn.size(), ep.pack.size(), lf_q(mod_blobs_brief(ep.player_mod_blobs)).c_str());
}

bool client_apply_env_player(const meta::EnvPlayer &ep)
{
    x0::Ref pw = local_pawn();
    if (!pw || !s2x_isn::ready())
        return false;
    uintptr_t ctr = s2x_isn::pawnCtr(pw.address());
    if (!ctr)
        return false;

    std::vector<WornRec> worn;
    worn.reserve(ep.worn.size());
    for (const auto &wi : ep.worn)
    {
        s2x_is::IState st;
        if (!s2x_is::decSid(wi.enc_sid, st) || st.sid.empty())
            continue;
        if (wi.slot >= 1 && wi.slot <= 16)
            worn.push_back({wi.slot, std::move(st), wi.stack_count < 1 ? 1 : wi.stack_count});
    }

    std::vector<PackRec> pack;
    pack.reserve(ep.pack.size());
    for (const auto &pi : ep.pack)
    {
        s2x_is::IState st;
        if (!s2x_is::decSid(pi.enc_sid, st) || st.sid.empty())
            continue;
        if (pi.count > 0)
            pack.push_back({pi.count, std::move(st)});
    }

    std::vector<s2x_modsub::Entry> mods;
    if (!ep.player_mod_blobs.empty())
    {
        auto mrecs = split(ep.player_mod_blobs, ';');
        for (const auto &r : mrecs)
        {
            if (r.empty())
                continue;
            auto f = split(r, '|');
            if (f.size() >= 3 && f[0] == "M")
            {
                s2x_modsub::Entry ent;
                if (mods.size() < s2x_modsub::kMaxEntries && s2x_modsub::parse_mod_record(f, ent, true))
                    mods.push_back(std::move(ent));
            }
        }
    }

    const bool ok = apply_items_and_mods_common(pw, ctr, ep.money, worn, pack, mods, &ep, "cdc_env");
    if (ok)
        (void)s2x_modbus::import_player_kv(-1, ep.player_mod_kv);
    return ok;
}

bool client_apply_payload(const std::string &payload)
{
    x0::Ref pw = local_pawn();
    if (!pw || !s2x_isn::ready())
        return false;
    uintptr_t ctr = s2x_isn::pawnCtr(pw.address());
    if (!ctr)
        return false;

    auto recs = split(payload, ';');
    if (recs.empty())
        return false;
    auto hdr = split(recs[0], '|');
    if (hdr.size() < 2 || hdr[0] != "V1")
        return false;
    long long wantMoney = std::strtoll(hdr[1].c_str(), nullptr, 10);

    std::vector<WornRec> worn;
    std::vector<PackRec> pack;
    std::vector<s2x_modsub::Entry> mods;
    for (size_t i = 1; i < recs.size(); ++i)
    {
        if (recs[i].empty())
            continue;
        auto f = split(recs[i], '|');
        if (f.size() < 3)
            continue;
        if (f[0] == "M")
        {
            s2x_modsub::Entry ent;
            if (mods.size() < s2x_modsub::kMaxEntries && s2x_modsub::parse_mod_record(f, ent))
                mods.push_back(std::move(ent));
            continue;
        }
        if (f[0] == "T")
            continue;
        s2x_is::IState st;
        if (!s2x_is::decSid(f[2], st) || st.sid.empty())
            continue;
        if (f[0] == "W")
        {
            int slot = std::atoi(f[1].c_str());
            long long wn = (f.size() >= 4) ? std::strtoll(f[3].c_str(), nullptr, 10) : 1;
            if (wn < 1)
                wn = 1;
            if (slot >= 1 && slot <= 16)
                worn.push_back({slot, std::move(st), wn});
        }
        else if (f[0] == "I")
        {
            long long n = std::strtoll(f[1].c_str(), nullptr, 10);
            if (n > 0)
                pack.push_back({n, std::move(st)});
        }
    }

    return apply_items_and_mods_common(pw, ctr, wantMoney, worn, pack, mods, nullptr, C.rSrc.c_str());
}

void client_finish_restore(bool scheduleArchive)
{
    s2x_modsub::disarm_client_load_guard();
    C.rs = RState::none;
    C.hydrationBusy = false;
    s2m_loadscreen_reanchor_dose();
    C.rRx.abort();
    C.lastAckedGuid.clear();
    C.lastAckedHash64 = 0;
    C.txHash64 = 0;
    C.noopSeq = 0;
    C.noopUntil = 0;
    x0::screen_text_clear("vault");
    if (scheduleArchive)
        C.archiveAt = x0::now() + 3.0;
}

// After a successful restore this peer is standing on H.curGuid, so tell the Host to lift its #VS fence
// (#VB P). Repeated for a short burst because #VB is a single unreliable datagram.
void client_arm_vs_sync()
{
    if (!x0::is_client() || !enabled())
        return;
    C.vsSyncGuid = C.rGuid.empty() ? std::string("latest") : C.rGuid;
    C.vsSyncSeq = ++C.nextSeq;
    C.vsSyncUntil = x0::now() + 2.0;
}

void client_in_ss(std::string_view val)
{
    if (!x0::is_client() || !stash_on() || val.empty())
        return;
    auto f = split(val, '|');
    if (f.size() < 3)
        return;
    int holder = std::atoi(f[0].c_str());
    uint64_t ver = std::strtoull(f[1].c_str(), nullptr, 10);
    int state = std::atoi(f[2].c_str());
    C.stash.ssHolder = holder;
    C.stash.ssVer = ver;
    C.stash.ssState = parse_stash_lock(state);
    C.stash.ssBase = f.size() < 4 || f[3] != "0"; // a Host that sends no flag cannot be told apart: trust it
    C.stash.ssSeen = true;
    if (ver != 0 && ver != C.stash.ver && !C.stash.rx.on && !C.stash.tx.on && !C.stash.pullOn && C.rs == RState::none)
    {
        C.stash.pullOn = true;
        C.stash.pullSeq = ++C.nextSeq;
        C.stash.pullKickAt = 0;
    }
}

std::string client_out_sc()
{
    if (!x0::is_client() || !stash_on())
        return {};
    if (C.stash.tx.on && C.stash.tx.id != 0)
        return "2|" + std::to_string(C.stash.tx.id);
    if (C.stash.isOpen && C.stash.claimSeq != 0)
        return "1|" + std::to_string(C.stash.claimSeq) + "|" + std::to_string(C.stash.ver);
    if (x0::now() < C.stash.hostWaitUntil)
        return "3";
    return "0";
}

void client_in_va(std::string_view val)
{
    if (!x0::is_client() || val.empty())
        return;
    double now = x0::now();
    auto f = split(val, '|');
    if (f.size() < 2)
        return;
    const std::string &op = f[0];
    if (op != "Q")
    {
        C.noopSeq = 0;
        C.noopUntil = 0;
    }

    // Clean-Sheet RAM Shadow ACKs (#VA VSA)
    if (op == "VSA" && f.size() >= 4)
    {
        uint64_t seq = std::strtoull(f[2].c_str(), nullptr, 10);
        int idx = std::atoi(f[3].c_str());
        if (f[1] == "I")
            (void)C.vsInvTx.ack(seq, idx, now);
        else if (f[1] == "M")
            (void)C.vsModTx.ack(seq, idx, now);
        return;
    }

    // Shared stash ops (#VA SR / TA / SE)
    if (op == "SE" && stash_on())
    {
        // SE|<seq>|<ver>
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        uint64_t ver = std::strtoull(f[2].c_str(), nullptr, 10);
        if (seq != 0 && seq == C.stash.pullSeq)
        {
            if (!C.stash.synced || C.stash.pullOn)
                x0::logf("stash.se ok=1 seq=%llu ver=%llu local_ver=%llu", (unsigned long long)seq,
                         (unsigned long long)ver, (unsigned long long)C.stash.ver);
            if (ver == 0)
            {
                C.stash.ver = 0;
                C.stash.appliedVer = 0;
                C.stash.payload.clear();
                C.stash.unapplied.clear();
            }
            C.stash.synced = true;
            C.stash.pullOn = false;
        }
        return;
    }

    if (op == "TA" && stash_on())
    {
        // TA|<seq>|<idx>[|<doneVer>]
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        int idx = std::atoi(f[2].c_str());
        uint64_t doneVer = f.size() >= 4 ? std::strtoull(f[3].c_str(), nullptr, 10) : 0;
        size_t nChunks = 0;
        AckRes ar = C.stash.tx.ack(seq, idx, now, &nChunks);
        if (ar == AckRes::completed)
        {
            C.stash.txRetries = 0;
            if (!C.stash.txPayload.empty())
            {
                C.stash.payload = std::move(C.stash.txPayload);
                C.stash.txPayload.clear();
            }
            if (doneVer > 0)
            {
                C.stash.ver = doneVer;
                C.stash.appliedVer = doneVer;
                C.stash.synced = true;
            }
            x0::logf("stash.upload ok=1 seq=%llu ver=%llu chunks=%zu", (unsigned long long)seq,
                     (unsigned long long)C.stash.ver, nChunks);
        }
        return;
    }

    if (op == "SR" && stash_on() && f.size() >= 4)
    {
        // SR|<ver>|<idx>/<tot>|<chunk...>
        uint64_t ver = std::strtoull(f[1].c_str(), nullptr, 10);
        int idx = 0, tot = 0;
        if (ver == 0 || !parse_chunk_hdr(f[2], idx, tot))
            return;
        std::string chunk = join_tail(f, 3);

        if (ver == C.stash.ver && !C.stash.rx.on)
        {
            C.stash.synced = true;
            C.stash.pullOn = false;
            C.stash.rx.set_ack(ver, idx, now, 1.5);
            return;
        }
        if (!C.stash.rx.on || C.stash.rx.id != ver)
            C.stash.rx.begin(ver, tot, now);
        if (C.stash.rx.accept(idx, std::move(chunk), now))
        {
            std::string full = C.stash.rx.take();
            C.stash.rx.bump_ack(now, 1.5);
            if (full.rfind("S1", 0) == 0)
            {
                C.stash.ver = ver;
                C.stash.payload = std::move(full);
                C.stash.synced = true;
                C.stash.pullOn = false;
                x0::logf("stash.cache ok=1 ver=%llu bytes=%zu items=%d", (unsigned long long)ver,
                         C.stash.payload.size(), count_recs(C.stash.payload));
            }
        }
        return;
    }

    if (!enabled())
        return;

    if (op == "Q")
    {
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        const std::string &hguid = f[2];
        if (seq == 0 || seq == C.lastAskSeq)
            return;
        if (seq != C.noopSeq)
        {
            C.noopSeq = 0;
            C.noopUntil = 0;
        }
        if (C.rs != RState::none)
            return;
        // The Host names a save this Client has not loaded (a rollback/advertised target). Its #VS would be
        // stamped for the previous timeline, so hold until the restore lands and C.rGuid catches up.
        if (tok_ok(hguid, 40) && !ieq_ascii(hguid, "latest") && !C.rGuid.empty() && !ieq_ascii(hguid, C.rGuid))
        {
            C.vsHoldGuid = hguid;
            C.vsHoldUntil = now + 30.0;
        }
        C.lastAskSeq = seq;
        client_start_upload(seq, hguid, hguid == "latest" ? "periodic" : "host_save");
        return;
    }

    if (op == "A")
    {
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        int idx = std::atoi(f[2].c_str());
        size_t nChunks = 0;
        AckRes ar = C.tx.ack(seq, idx, now, &nChunks);
        if (ar == AckRes::completed)
        {
            ++C.uploadsOk;
            C.lastAckedGuid = C.txGuid;
            C.lastAckedHash64 = C.txHash64;
            C.ownRecord = C.txPayload;
            C.ownRecordPeerId = x0::peer().id;
            x0::logf("vault.upload ok=1 seq=%llu save=%s chunks=%zu", (unsigned long long)seq, sub8(C.txGuid).c_str(),
                     nChunks);
        }
        return;
    }

    if (op == "E")
    {
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        if (C.rs != RState::requesting || C.rSeq != seq)
            return;
        std::string hg = C.rGuid;
        // "|c" marks a Host that withheld the record on purpose (the loaded save predates this character). Any
        // other empty answer only says the Host holds nothing: a client the Host already acked an upload from
        // keeps that character rather than adopting the Host's own equipment as its record.
        const bool hostWithheld = f.size() >= 4 && f[3] == "c";
        if (!hostWithheld && !C.ownRecord.empty() && C.ownRecordPeerId == x0::peer().id)
        {
            std::string ownCid, loadedCid = client_cur_cid();
            int ownKh = -1;
            (void)parse_v1_embedded_timeline(C.ownRecord, ownCid, ownKh);
            if (ownCid.empty() || loadedCid.empty() || ownCid == loadedCid)
            {
                if (client_apply_payload(C.ownRecord))
                {
                    C.rRx.set_ack(seq, 0, now, 1.5);
                    x0::logf("vault.restore act=keep_own why=empty_serve_after_ack save=%s bytes=%zu", sub8(hg).c_str(),
                             C.ownRecord.size());
                    client_finish_restore(true);
                    C.vsForceUntil = now + 2.0;
                    client_arm_vs_sync();
                    // The Host holds nothing for this save: hand it the record that was just re-applied.
                    auto chunks = chunk_str(C.ownRecord);
                    if ((int)chunks.size() <= kMaxChunks)
                    {
                        C.txPayload = C.ownRecord;
                        C.txGuid = tok_ok(hg, 40) ? hg : std::string("latest");
                        C.txHash64 = nola::hash::xxh64(C.txPayload.data(), C.txPayload.size());
                        C.tx.start(++C.nextSeq, std::move(chunks), now);
                        x0::logf("vault.upload act=start trigger=keep_own seq=%llu save=%s bytes=%zu chunks=%zu",
                                 (unsigned long long)C.tx.id, sub8(C.txGuid).c_str(), C.txPayload.size(),
                                 C.tx.chunks.size());
                    }
                }
                else
                {
                    // Pawn or item layer not ready: stay in the request; the Host repeats the empty answer until
                    // it times out, and each repeat retries.
                    x0::logf(x0::LogLevel::Warn, "vault.restore act=keep_own ok=0 why=apply_fail save=%s",
                             sub8(hg).c_str());
                }
                return;
            }
        }
        C.rRx.set_ack(seq, 0, now, 1.5);
        x0::logf("vault.restore act=first_join_seed save=%s", sub8(hg).c_str());
        client_finish_restore(true);
        C.vsForceUntil = now + 2.0;
        client_arm_vs_sync();
        client_start_upload(0, hg, "first_join_seed");
        return;
    }

    if (op == "R" && f.size() >= 6)
    {
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        const std::string &src = f[3];
        int idx = 0, tot = 0;
        if ((C.rs != RState::requesting && C.rs != RState::receiving) || C.rSeq != seq ||
            !parse_chunk_hdr(f[4], idx, tot))
            return;
        std::string chunk = join_tail(f, 5);

        if (C.rs == RState::requesting)
        {
            C.rs = RState::receiving;
            C.rSrc = src;
            C.rRx.begin(seq, tot, now);
        }
        bool done = C.rRx.accept(idx, std::move(chunk), now);
        C.rKickAt = now;
        if (done)
        {
            std::string full = C.rRx.take();
            C.rRx.bump_ack(now, 1.5);
            bool ok = client_apply_payload(full);
            if (!ok)
                x0::logf(x0::LogLevel::Warn, "vault.restore ok=0 why=apply_fail bytes=%zu", full.size());
            client_finish_restore(s2x_modsub::should_schedule_archive(ok));
            if (ok)
            {
                C.vsForceUntil = now + 2.0;
                client_arm_vs_sync();
            }
        }
        return;
    }
}

std::string client_out_vb()
{
    if (!x0::is_client())
        return {};
    double now = x0::now();
    // The legacy restore ACK (K|) must never be starved by the post-restore confirm (P|): the Host's tx only
    // advances on K|, and a pending P| window can outlive the restore it confirmed.
    if (enabled() && (C.rs == RState::receiving || C.rRx.ack_active(now)))
        return "K|" + std::to_string(C.rRx.id) + "|" + std::to_string(C.rRx.lastAck);
    // Post-restore sync confirm (#VB P|<seq>|<guid>|<ckey>) — lifts the Host's #VS fence for this peer.
    if (C.rs == RState::none && C.vsSyncSeq != 0 && now < C.vsSyncUntil)
        return "P|" + std::to_string(C.vsSyncSeq) + "|" + C.vsSyncGuid + "|" + client_key();
    if (enabled() && C.rs == RState::requesting)
        return "G|" + std::to_string(C.rSeq) + "|" + C.rGuid + "|" + client_key();
    // Interactive stash frames hold the shared lock, so they go ahead of the periodic inventory backup (S|).
    if (stash_on())
    {
        if (C.stash.rx.on || C.stash.rx.ack_active(now))
            return "TK|" + std::to_string(C.stash.rx.id) + "|" + std::to_string(C.stash.rx.lastAck);
        if (C.stash.tx.has_chunk())
            return "TS|" + std::to_string(C.stash.tx.id) + "|" + C.stash.tx.frame();
    }
    if (enabled() && C.tx.has_chunk())
        return "S|" + std::to_string(C.tx.id) + "|" + C.txGuid + "|" + client_key() + "|" + C.tx.frame();
    if (stash_on() && C.rs == RState::none && C.stash.pullOn && !C.stash.rx.on && !C.stash.tx.on &&
        C.stash.pullSeq != 0)
        return "SP|" + std::to_string(C.stash.pullSeq) + "|" + std::to_string(C.stash.ver);
    if (enabled() && C.rs == RState::none && !C.tx.on && C.noopSeq != 0 && now < C.noopUntil)
        return "N|" + std::to_string(C.noopSeq);
    return {};
}

void client_stash_tick(double now)
{
    if (!stash_on())
    {
        C.stash.isOpen = false;
        return;
    }
    bool peerUp = x0::peer().state == x0::Peer::up;
    if (!peerUp)
    {
        if (C.stash.peerWasUp)
        {
            C.stash.peerWasUp = false;
            C.stash.synced = false;
            C.stash.ver = 0;
            C.stash.appliedVer = 0;
            C.stash.payload.clear();
            C.stash.unapplied.clear();
            C.stash.txPayload.clear();
            C.stash.rx.abort();
            C.stash.ssHolder = -1;
            C.stash.ssVer = 0;
            C.stash.ssState = StashLock::Idle;
            C.stash.ssSeen = false;
            C.stash.claimSeq = 0;
        }
    }
    else if (!C.stash.peerWasUp)
    {
        C.stash.peerWasUp = true;
        if (!C.stash.synced && !C.stash.pullOn && !C.stash.rx.on && !C.stash.tx.on)
        {
            C.stash.pullOn = true;
            C.stash.pullSeq = ++C.nextSeq;
            C.stash.pullKickAt = 0;
            x0::logf("stash.pull act=arm why=peer_up seq=%llu ver=%llu", (unsigned long long)C.stash.pullSeq,
                     (unsigned long long)C.stash.ver);
        }
    }
    C.stash.rx.expire(now);
    if (C.stash.tx.on)
    {
        const int txMyPid = x0::my_pid();
        const bool txLockLost = C.stash.ssSeen && C.stash.ssHolder != txMyPid; // Host released (or moved) the lock
        const bool txVerStale = (C.stash.ssVer != 0 && C.stash.ssVer != C.stash.ver);
        const bool conflict = txLockLost || txVerStale;
        if (conflict || !peerUp || C.stash.tx.timed_out(now, kClientCommitTimeout))
        {
            const char *why =
                !peerUp ? "peer_down" : (txLockLost ? "lock_lost" : (txVerStale ? "ver_stale" : "timeout"));
            if (!conflict && peerUp && C.stash.txRetries == 0)
            {
                // Transport timeout while lock and version still match: re-send the same snapshot once.
                // openSnap is kept, so the close path still compares against the snapshot the user saw.
                C.stash.txRetries = 1;
                x0::logf(x0::LogLevel::Warn, "stash.upload ok=0 why=%s seq=%llu retry=%d", why,
                         (unsigned long long)C.stash.tx.id, C.stash.txRetries);
                std::string payload = std::move(C.stash.txPayload);
                C.stash.tx.reset();
                client_start_stash_upload(payload);
            }
            else
            {
                x0::logf(x0::LogLevel::Warn, "stash.upload ok=0 why=%s seq=%llu retry=%d", why,
                         (unsigned long long)C.stash.tx.id, C.stash.txRetries);
                C.stash.tx.reset();
                C.stash.txPayload.clear();
                C.stash.appliedVer = 0;
                if (conflict)
                {
                    // Never re-send over a peer's newer commit: drop the baseline, a later open re-captures it.
                    C.stash.openSnap.clear();
                    C.stash.txRetries = 0;
                }
                x0::io_urgent("stash_lock");
            }
        }
        else
            (void)C.stash.tx.due_kick(now);
    }
    if (C.rs != RState::none)
        return;

    if (peerUp && C.stash.pullOn && !C.stash.rx.on && !C.stash.tx.on)
    {
        if (C.stash.pullSeq == 0)
            C.stash.pullSeq = ++C.nextSeq;
        if (C.stash.pullKickAt == 0 || now - C.stash.pullKickAt >= 1.0)
        {
            if (C.stash.pullKickAt == 0)
                x0::logf("stash.pull act=send seq=%llu ver=%llu", (unsigned long long)C.stash.pullSeq,
                         (unsigned long long)C.stash.ver);
            C.stash.pullKickAt = now;
        }
    }

    uintptr_t ctr = 0;
    uint64_t w = 0;
    bool open = s2m_items_open_stash(&ctr, &w);
    const int myPid = x0::my_pid();
    if (open)
    {
        const bool lockBusy = (C.stash.ssHolder != -1 && C.stash.ssHolder != myPid);
        const bool verStale = (C.stash.ssVer != 0 && C.stash.ver != C.stash.ssVer);
        // The Host has no capture of its own stash: the view must come from the Host, never from this save.
        const bool hostUncaptured = C.stash.ssSeen && (C.stash.ssVer == 0 || !C.stash.ssBase);
        if (C.stash.isOpen)
        {
            if (lockBusy || verStale || hostUncaptured)
            {
                bool closed = close_loot_ui();
                C.stash.isOpen = false;
                C.stash.claimSeq = 0;
                C.stash.appliedVer = 0;
                C.stash.openSnap.clear();
                C.stash.liveSnap.clear();
                ++C.stash.blockedOpens;
                if (hostUncaptured && !lockBusy)
                    C.stash.hostWaitUntil = now + 1.5;
                x0::ui_msg(
                    "stash",
                    nola_text::tx(lockBusy ? nola_text::T::stash_opened_same_time
                                           : (verStale ? nola_text::T::stash_syncing : nola_text::T::stash_host_first)),
                    3.0);
                if (now - C.stash.tieLogAt >= 2.0)
                {
                    C.stash.tieLogAt = now;
                    x0::logf("stash.open act=discard why=%s holder=%d state=%s ss_ver=%llu ver=%llu pid=%d closed=%d",
                             lockBusy ? "tiebreak_lost" : (verStale ? "ver_updated" : "host_uncaptured"),
                             C.stash.ssHolder, stash_lock_name(C.stash.ssState), (unsigned long long)C.stash.ssVer,
                             (unsigned long long)C.stash.ver, myPid, closed ? 1 : 0);
                }
                x0::io_urgent("stash_lock");
                return;
            }
            if (now - C.stash.lastPollAt >= 0.25)
            {
                C.stash.lastPollAt = now;
                std::string snap;
                if (stash_capture(ctr, snap))
                    C.stash.liveSnap = std::move(snap);
            }
            return;
        }
        const bool needSync =
            (!C.stash.synced && (peerUp || C.stash.pullOn)) || C.stash.rx.on || C.stash.tx.on || verStale;
        if (lockBusy || needSync || hostUncaptured)
        {
            if (hostUncaptured && !lockBusy)
                C.stash.hostWaitUntil = now + 1.5;
            bool closed = close_loot_ui();
            C.stash.isOpen = false;
            C.stash.claimSeq = 0;
            C.stash.openSnap.clear();
            C.stash.liveSnap.clear();
            ++C.stash.blockedOpens;
            if (needSync && !C.stash.pullOn && !C.stash.rx.on && !C.stash.tx.on && peerUp)
            {
                C.stash.pullOn = true;
                C.stash.pullSeq = ++C.nextSeq;
                C.stash.pullKickAt = 0;
            }
            if (now - C.stash.blockToastAt >= 2.0)
            {
                C.stash.blockToastAt = now;
                nola_text::T tid =
                    lockBusy ? (C.stash.ssState == StashLock::Syncing ? nola_text::T::stash_syncing_other
                                                                      : nola_text::T::stash_in_use)
                             : (needSync ? (C.stash.tx.on ? nola_text::T::stash_saving : nola_text::T::stash_syncing)
                                         : nola_text::T::stash_host_first);
                x0::ui_msg("stash", nola_text::tx(tid), 3.0);
                x0::logf("stash.open ok=0 why=%s holder=%d state=%s synced=%d rx=%d tx=%d ver=%llu ss_ver=%llu pull=%d "
                         "closed=%d total=%d",
                         lockBusy ? "busy" : (needSync ? "need_sync" : "host_uncaptured"), C.stash.ssHolder,
                         stash_lock_name(C.stash.ssState), C.stash.synced ? 1 : 0, C.stash.rx.on ? 1 : 0,
                         C.stash.tx.on ? 1 : 0, (unsigned long long)C.stash.ver, (unsigned long long)C.stash.ssVer,
                         C.stash.pullOn ? 1 : 0, closed ? 1 : 0, C.stash.blockedOpens);
            }
            return;
        }
        if (C.stash.ver > 0 && C.stash.appliedVer != C.stash.ver && !C.stash.payload.empty())
        {
            StashApplyRes res = stash_apply(ctr, w, C.stash.payload, "client", C.stash.ver);
            if (res.ok)
            {
                C.stash.appliedVer = C.stash.ver;
                C.stash.unapplied = std::move(res.unapplied);
            }
            std::string post;
            if (stash_capture(ctr, post))
            {
                C.stash.openSnap = post;
                C.stash.liveSnap = post;
            }
            else
            {
                C.stash.openSnap = C.stash.payload;
                C.stash.liveSnap = C.stash.payload;
            }
        }
        else
        {
            std::string snap;
            if (stash_capture(ctr, snap))
            {
                C.stash.openSnap = snap;
                C.stash.liveSnap = snap;
            }
        }
        C.stash.isOpen = true;
        C.stash.claimSeq = ++C.nextSeq;
        C.stash.lastPollAt = now;
        x0::logf("stash.open act=claim seq=%llu ver=%llu pid=%d", (unsigned long long)C.stash.claimSeq,
                 (unsigned long long)C.stash.ver, myPid);
        x0::io_urgent("stash_lock");
    }
    else if (C.stash.isOpen)
    {
        C.stash.isOpen = false;
        C.stash.claimSeq = 0;
        C.stash.txRetries = 0;
        const bool lostLock = (C.stash.ssHolder != -1 && C.stash.ssHolder != myPid);
        const bool safeToUpload = !lostLock && C.stash.synced && !C.stash.rx.on && !C.stash.tx.on &&
                                  (C.stash.ver == 0 || C.stash.appliedVer == C.stash.ver);
        if (lostLock)
        {
            C.stash.appliedVer = 0;
            x0::logf("stash.close act=discard why=tiebreak_lost holder=%d pid=%d", C.stash.ssHolder, myPid);
            x0::io_urgent("stash_lock");
        }
        else if (!safeToUpload)
        {
            x0::logf("stash.close act=skip why=not_synced synced=%d ver=%llu applied=%llu", C.stash.synced ? 1 : 0,
                     (unsigned long long)C.stash.ver, (unsigned long long)C.stash.appliedVer);
            x0::io_urgent("stash_lock");
        }
        else if (!C.stash.liveSnap.empty() && C.stash.liveSnap != C.stash.openSnap)
        {
            // Records this container could not take go back up exactly as received.
            client_start_stash_upload(stash_merge(C.stash.liveSnap, C.stash.unapplied));
        }
        else
        {
            x0::io_urgent("stash_lock");
        }
    }
}

std::string client_out_vs()
{
    if (!x0::is_client() || !enabled() || C.rs != RState::none)
        return {};
    if (C.vsInvTx.has_chunk())
        return "I|" + std::to_string(C.vsInvTx.id) + "|" + (C.vsCid.empty() ? std::string("-") : C.vsCid) + "|" +
               client_key() + "|" + C.vsInvTx.frame();
    if (C.vsModTx.has_chunk())
        return "M|" + std::to_string(C.vsModTx.id) + "|" + (C.vsCid.empty() ? std::string("-") : C.vsCid) + "|" +
               client_key() + "|" + C.vsModTx.frame();
    return {};
}

std::string client_cur_cid()
{
    std::string b;
    if (!x0::rpart("B", b) || b.empty())
        return {};
    size_t c1 = b.find(',');
    if (c1 == std::string::npos)
        return {};
    size_t c2 = b.find(',', c1 + 1);
    if (c2 == std::string::npos)
        return {};
    size_t c3 = b.find(',', c2 + 1);
    if (c3 == std::string::npos || c3 <= c2 + 1)
        return {};
    std::string cid = b.substr(c2 + 1, c3 - c2 - 1);
    return tok_ok(cid, 64) ? cid : std::string();
}

void client_tick_vs(double now)
{
    if (C.vsInvTx.on)
    {
        if (C.vsInvTx.timed_out(now, kVsTxTimeout) || x0::peer().state != x0::Peer::up)
        {
            C.vsInvTx.reset();
            // The Host drops #VS while its timeline is unsettled or fenced and does not ack. Re-arm the
            // dedupe so the stream is re-sent instead of being swallowed by the unchanged-inventory hash.
            C.vsLastInvHash = 0;
        }
        else
            (void)C.vsInvTx.due_kick(now);
    }
    if (C.vsModTx.on)
    {
        if (C.vsModTx.timed_out(now, kVsTxTimeout) || x0::peer().state != x0::Peer::up)
        {
            C.vsModTx.reset();
            C.vsLastModHash = 0;
        }
        else
            (void)C.vsModTx.due_kick(now);
    }
    if (C.rs != RState::none || x0::peer().state != x0::Peer::up)
        return;
    // The Host named a save this Client has not loaded yet — stay silent rather than stamp the previous
    // timeline's loadout with the new kh (bounded hold, see C.vsHoldUntil).
    if (now < C.vsHoldUntil && !C.vsHoldGuid.empty() && !ieq_ascii(C.vsHoldGuid, C.rGuid))
        return;

    const bool forceNow = now < C.vsForceUntil;
    const bool dueInv = forceNow || (now - C.vsInvCheckAt >= 1.5);
    const bool dueMod = forceNow || (now - C.vsModCheckAt >= 15.0);
    if (!dueInv && !dueMod)
        return;

    meta::EnvPlayer ep;
    std::string v1;
    int wn = 0, pn = 0;
    long long money = 0;
    uint64_t invH = 0, modH = 0;
    if (!capture_env_player(client_key(), dueMod, ep, v1, wn, pn, money, invH, modH, forceNow))
        return;

    std::string cid = client_cur_cid();
    if (!cid.empty())
        C.vsCid = cid;
    if (C.vsCid.empty())
        C.vsCid = "default";

    if (dueInv)
    {
        C.vsInvCheckAt = now;
        if (!C.vsInvTx.on && (forceNow || invH != C.vsLastInvHash))
        {
            meta::EnvPlayer light = ep;
            light.player_mod_blobs.clear();
            light.legacy_v1_payload.clear();
            std::vector<uint8_t> bin = meta::encode_player_blob(light);
            std::string b64 = x0::modsub::b64url_encode(bin.data(), bin.size());
            auto chunks = chunk_str_cap(b64, 700);
            if ((int)chunks.size() <= kMaxChunks)
            {
                C.vsLastInvHash = invH;
                C.vsInvTx.start(++C.vsSeq, std::move(chunks), now);
            }
        }
    }

    if (dueMod && modsub_on())
    {
        C.vsModCheckAt = now;
        // A forced capture (leave, restore, host save) is the freshest state: it replaces a stream still in flight
        // with an older blob instead of queueing behind it.
        if (forceNow && C.vsModTx.on && !ep.player_mod_blobs.empty() && modH != C.vsLastModHash)
            C.vsModTx.reset();
        if (!C.vsModTx.on && !ep.player_mod_blobs.empty() && (forceNow || modH != C.vsLastModHash))
        {
            std::string b64 = x0::modsub::b64url_encode(reinterpret_cast<const uint8_t *>(ep.player_mod_blobs.data()),
                                                        ep.player_mod_blobs.size());
            auto chunks = chunk_str_cap(b64, 700);
            if ((int)chunks.size() <= kMaxVsModChunks)
            {
                char hbuf[24];
                std::snprintf(hbuf, sizeof hbuf, "%016llx", (unsigned long long)modH);
                C.vsModHashHex = hbuf;
                C.vsLastModHash = modH;
                C.vsModTx.start(++C.vsSeq, std::move(chunks), now);
            }
        }
    }
}

// After a restore: confirms the subsystem state took, retries the load once, warns when it still differs.
void client_verify_mods()
{
    if (C.rs != RState::none)
        return;
    x0::Ref pw = local_pawn();
    const bool ready =
        pw && s2x_isn::ready() && s2x_isn::pawnCtr(pw.address()) != 0 && x0::call_b(pw, L"IsAlive", true);
    const auto act = s2x_modsub::verify_tick(ready);
    if (act == s2x_modsub::RestoreVerify::Act::none)
        return;
    // Captures taken while the record stood in for the live state are stale now.
    modcap_invalidate();
    if (act == s2x_modsub::RestoreVerify::Act::warn)
        x0::ui_msg("vault_mod", nola_text::tx(nola_text::T::vault_mod_state), 8.0);
}

void client_tick()
{
    g_hotLoaded.pending = false; // the reload's session is running: later role switches are real
    double now = x0::now();
    client_stash_tick(now);
    if (!enabled())
    {
        if (C.hydrationBusy || C.rs != RState::none)
            client_finish_restore(false);
        return;
    }
    sync_client_peer_session();
    client_quick_tick(now);
    if (modsub_on() && s2x_modsub::verify_active())
        client_verify_mods();

    if (C.tx.on)
    {
        if (C.tx.timed_out(now) || x0::peer().state != x0::Peer::up)
        {
            x0::logf(x0::LogLevel::Warn, "vault.upload ok=0 why=timeout_or_left seq=%llu", (unsigned long long)C.tx.id);
            C.tx.reset();
        }
        else
            (void)C.tx.due_kick(now);
    }

    if (C.rs == RState::wait_pawn)
    {
        if (now - C.rAt > 90.0)
        {
            x0::log(x0::LogLevel::Warn, "vault.restore ok=0 why=pawn_timeout");
            client_finish_restore(false);
            return;
        }
        x0::Ref pw = local_pawn();
        if (pw && pw.address() != C.oldPawn && s2x_isn::ready() && s2x_isn::pawnCtr(pw.address()) != 0)
        {
            if (C.prefetchedEnv.has_value() &&
                (ieq_ascii(C.prefetchedEnv->header.hguid, C.rGuid) || C.rGuid == "latest"))
            {
                const std::string &ckey = client_key();
                auto pit = C.prefetchedEnv->players.find(ckey);
                if (pit != C.prefetchedEnv->players.end())
                {
                    log_restore_record(C.prefetchedEnv->header, pit->second);
                    const bool ok = client_apply_env_player(pit->second);
                    C.prefetchedEnv.reset();
                    if (ok)
                    {
                        C.vsForceUntil = now + 2.0;
                        client_arm_vs_sync();
                    }
                    client_finish_restore(s2x_modsub::should_schedule_archive(ok));
                    return;
                }
                // No envelope entry for this ckey (e.g. first join before nola_<hguid>.sav existed): the Host
                // may still hold this Client's legacy vault (exact -> latest). Ask via G|; only its E| reply seeds.
                C.prefetchedEnv.reset();
            }
            C.rs = RState::settle;
            C.rSettleAt = now + 0.6;
            x0::ui_msg("vault", nola_text::tx(nola_text::T::vault_restoring), 15.0);
        }
        return;
    }

    if (C.rs == RState::settle)
    {
        if (now < C.rSettleAt)
            return;
        if (x0::peer().state != x0::Peer::up)
        {
            if (now - C.rAt > 30.0)
            {
                x0::log(x0::LogLevel::Warn, "vault.restore ok=0 why=host_not_up");
                client_finish_restore(false);
            }
            return;
        }
        C.rs = RState::requesting;
        C.rSeq = ++C.nextSeq;
        C.rAt = now;
        C.rKickAt = now;
        x0::logf("vault.restore act=request seq=%llu save=%s ckey=%s", (unsigned long long)C.rSeq,
                 sub8(C.rGuid).c_str(), client_key().c_str());
        return;
    }

    if (C.rs == RState::requesting || C.rs == RState::receiving)
    {
        if (now - C.rAt > kTxTimeout)
        {
            x0::logf(x0::LogLevel::Warn, "vault.restore ok=0 why=timeout seq=%llu got=%d tot=%d",
                     (unsigned long long)C.rSeq, C.rRx.got, C.rRx.tot);
            client_finish_restore(false);
            return;
        }
        if (now - C.rKickAt >= kKickGap)
        {
            C.rKickAt = now;
        }
        return;
    }

    client_tick_vs(now);

    if (C.archiveAt > 0 && now >= C.archiveAt)
    {
        C.archiveAt = 0;
        s2m_save::vaultArchiveSave();
        x0::log("vault.archive act=scheduled");
    }
}

std::pair<std::string, std::string> extract_mod_sig_and_manifest()
{
    std::string ms = s2m_session::mod_status();
    std::string pak;
    size_t p = ms.find("pak_sig=");
    if (p != std::string::npos)
    {
        p += 8;
        size_t e = ms.find_first_of(" \r\n\t", p);
        pak = (e == std::string::npos) ? ms.substr(p) : ms.substr(p, e - p);
        if (pak == "none")
            pak.clear();
    }
    return {std::move(pak), std::move(ms)};
}

meta::EnvEnvelope host_snapshot_envelope(const std::string &hguid, const meta::EnvPlayer *extraHost)
{
    meta::EnvEnvelope env;
    env.header.hguid = hguid;
    env.header.unix_ms = static_cast<uint64_t>(host_now_unix_sec() * 1000.0);
    std::optional<meta::EnvPlayer> cachedHost;
    int envKh = -1;
    bool metaExact = false;
    {
        std::lock_guard<std::mutex> lk(g_shadowMu);
        env.header.cid = H.cachedCurCid;
        env.header.kh = H.cachedCurKh;
        env.header.pak_sig = H.cachedPakSig;
        env.header.mod_manifest = H.cachedModManifest;
        env.header.host_ckey = (extraHost && !extraHost->ckey.empty()) ? extraHost->ckey : H.cachedHostCkey;
        env.world = H.curWorld;
        envKh = env.header.kh;
        // The in-memory shadow is only timeless when it came from this exact save's .nola_meta.
        metaExact = !H.cachedMetaGuid.empty() && !hguid.empty() && ieq_ascii(H.cachedMetaGuid, hguid);
        const std::string cidKey = env.header.cid.empty() ? std::string("default") : env.header.cid;
        auto it = H.shadow.find(cidKey);
        if (it == H.shadow.end() && !env.header.cid.empty())
            it = H.shadow.find("default");
        if (it != H.shadow.end())
            env.players = it->second;
        cachedHost = H.cachedHostPlayer;
    }
    // Without an exact .nola_meta for this save the shadow may hold players carried over from a later
    // timeline (a rollback to an un-archived .sav). Same invariants as host_load_payload(): a client record whose
    // timeline is ahead of the loaded save must not be replayed into it — and neither may one that carries no
    // timeline stamp at all (it cannot be proven to belong to this save).
    if (!metaExact && envKh >= 0)
    {
        for (auto it = env.players.begin(); it != env.players.end();)
        {
            const meta::EnvPlayer &ep = it->second;
            const bool hostKey = !env.header.host_ckey.empty() && ieq_ascii(it->first, env.header.host_ckey);
            const bool future = !hostKey && ep.latest_kh > envKh;
            const bool preClient = !hostKey && ep.first_kh > 0 && envKh < ep.first_kh;
            const bool unstamped = !hostKey && ep.latest_kh < 0;
            if (!future && !preClient && !unstamped)
            {
                ++it;
                continue;
            }
            x0::logf("vault.timeline act=gate_env save=%s ckey=%s kh=%d first_kh=%d latest_kh=%d reason=%s",
                     sub8(env.header.hguid).c_str(), it->first.c_str(), envKh, ep.first_kh, ep.latest_kh,
                     future ? "future_kh" : (preClient ? "pre_client_kh" : "unstamped_kh"));
            it = env.players.erase(it);
        }
    }
    if (extraHost && !extraHost->ckey.empty())
        env.players[extraHost->ckey] = *extraHost;
    else if (cachedHost.has_value() && !cachedHost->ckey.empty() &&
             env.players.find(cachedHost->ckey) == env.players.end())
        env.players[cachedHost->ckey] = *cachedHost;
    return env;
}

// Delta for a base whose content digest equals the target's: one copy-all op over the whole base and no literals,
// so neither the chunk scan nor the codec runs. Same TLV layout as nola::cdc::encode_delta.
std::vector<uint8_t> encode_identical_delta(const nola::cdc::WorldIndex &target, const nola::cdc::WorldIndex &base)
{
    std::vector<uint8_t> ops;
    ops.reserve(16u);
    ::nola::tlv::detail::append_u64(ops, target.rawHash64);
    ::nola::tlv::detail::append_u32(ops, static_cast<uint32_t>(target.raw.size()));
    ::nola::tlv::detail::append_u32(ops, 0u);

    ::nola::tlv::Writer w;
    w.write_str(nola::cdc::kTagBaseHguid, base.contentId);
    w.write_u32(nola::cdc::kTagRawLen, static_cast<uint32_t>(target.raw.size()));
    w.write_u64(nola::cdc::kTagRawHash, target.rawHash64);
    w.write_u32(nola::cdc::kTagLitLen, 0u);
    w.write_u8(nola::cdc::kTagLitsCompressed, 0);
    w.write_span(nola::cdc::kTagOps, ops);
    w.write_span(nola::cdc::kTagCompLits, std::span<const uint8_t>());
    return ::nola::tlv::pack_frame(w.bytes());
}

bool host_build_sx_pkg(const std::string &, const std::string &base_hguid, std::string &out_buf)
{
    out_buf.clear();
    if (!x0::is_host() || !enabled())
        return false;
    bool cdcBusy = false;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        cdcBusy = CDC.busy > 0 || !CDC.indexQueue.empty() || !CDC.preloadGuid.empty();
    }
    if (cdcBusy)
    {
        out_buf = "WAIT";
        return false;
    }

    std::string curGuid, curCid;
    int curKh = -1;
    bool loadBusy = false;
    std::optional<meta::EnvPlayer> cachedHost;
    {
        std::lock_guard<std::mutex> lk(g_shadowMu);
        curGuid = H.cachedCurGuid;
        curCid = H.cachedCurCid;
        curKh = H.cachedSaveKh >= 0 ? H.cachedSaveKh : H.cachedCurKh;
        loadBusy = H.cachedLoadBusy;
        cachedHost = H.cachedHostPlayer;
    }
    // Never hand out (and let SaveXfer cache) a package whose kh/quest_log is not settled: the Client would get an
    // empty ap and replay every historical quest event. Signal transient WAIT when a load is settling.
    if (loadBusy)
    {
        out_buf = "WAIT";
        return false;
    }
    if (curKh < 0)
        return false;

    nola::cdc::WorldIndex target;
    nola::cdc::WorldIndex base;
    bool hasTarget = false, hasBase = false;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        for (auto it = CDC.ring.rbegin(); it != CDC.ring.rend(); ++it)
        {
            if (ieq_ascii(it->hguid, curGuid) || curGuid == "latest")
            {
                target = *it;
                hasTarget = true;
                break;
            }
        }
        if (!hasTarget && !CDC.ring.empty() && (curGuid.empty() || curGuid == "latest"))
        {
            target = CDC.ring.back();
            hasTarget = true;
        }
        if (!base_hguid.empty())
        {
            for (auto it = CDC.ring.rbegin(); it != CDC.ring.rend(); ++it)
            {
                // Content-digest base key only: a slot GUID is not unique across autosave overwrites, and a
                // legacy peer that still sends one must miss here and get a clean full literal delta.
                if (!it->contentId.empty() && ieq_ascii(it->contentId, base_hguid))
                {
                    base = *it;
                    hasBase = true;
                    break;
                }
            }
        }
    }
    if (!hasTarget || target.raw.empty())
        return false;

    std::string err;
    if (!s2m_oodle::ready(err))
        return false;
    auto c = s2m_oodle::codec();
    nola::cdc::Codec cdcCodec{c.enc, c.dec};
    std::vector<uint8_t> deltaFrame;
    nola::cdc::DeltaStats st;
    const bool sameCid = hasTarget && hasBase && !target.contentId.empty() &&
                         ieq_ascii(target.contentId, base.contentId) && target.raw.size() == base.raw.size();
    if (sameCid)
    {
        deltaFrame = encode_identical_delta(target, base);
        st.totalChunks = target.chunks.size();
        st.hitChunks = target.chunks.size();
    }
    else if (!nola::cdc::encode_delta(target, hasBase ? &base : nullptr, &cdcCodec, deltaFrame, &st, &err))
        return false;

    const meta::EnvPlayer *extraHost = cachedHost.has_value() ? &*cachedHost : nullptr;
    meta::EnvEnvelope env = host_snapshot_envelope(target.hguid, extraHost);
    if (count_quest_events(env.world.quest_log) < curKh)
        return false;
    std::vector<uint8_t> envBytes = meta::encode_envelope(env);

    ::nola::tlv::Writer w;
    w.write_str(meta::kPkgHguid, target.hguid);
    if (!curCid.empty())
        w.write_str(meta::kPkgCid, curCid);
    w.write_i32(meta::kPkgKh, curKh);
    w.write_i32(meta::kPkgHs, 0);
    if (extraHost && (extraHost->x != 0.0 || extraHost->y != 0.0 || extraHost->z != 0.0))
    {
        w.write_u8(meta::kPkgHasHostPos, 1);
        w.write_f64(meta::kPkgHostPosX, extraHost->x);
        w.write_f64(meta::kPkgHostPosY, extraHost->y);
        w.write_f64(meta::kPkgHostPosZ, extraHost->z);
    }
    w.write_span(meta::kPkgDeltas, deltaFrame);
    w.write_span(meta::kPkgEnv, envBytes);

    std::vector<uint8_t> packed = ::nola::tlv::pack_frame(w.bytes());
    out_buf.assign("NOLA_CDC1", 9);
    out_buf.append(reinterpret_cast<const char *>(packed.data()), packed.size());
    x0::logf("vault.cdc_build save=%s base=%s same_cid=%d chunks=%zu hits=%zu lit_b=%zu enc_b=%zu wire_b=%zu",
             sub8(target.hguid).c_str(), hasBase ? sub8(base.contentId).c_str() : "-", sameCid ? 1 : 0, st.totalChunks,
             st.hitChunks, st.literalBytes, st.encodedLiteralBytes, out_buf.size());
    rtl_mark_tx_start();
    return true;
}

void init()
{
    cloud_init_worker();
    {
        std::vector<uint8_t> shadowBlob;
        if (x0::hot::handoff::take_shadow_blob(x0::hot::handoff::take(), shadowBlob) && !shadowBlob.empty())
        {
            if (auto dec = meta::decode_envelope_expected(shadowBlob); dec)
            {
                meta::EnvEnvelope env = std::move(*dec);
                std::string worldKv;
                std::string hostPkv;
                {
                    std::lock_guard<std::mutex> lk(g_shadowMu);
                    H.curWorld = std::move(env.world);
                    if (!env.header.cid.empty())
                    {
                        H.curCid = env.header.cid;
                        H.cachedCurCid = H.curCid;
                    }
                    const std::string cidKey = env.header.cid.empty() ? std::string("default") : env.header.cid;
                    for (auto &kv : env.players)
                        H.shadow[cidKey][kv.first] = std::move(kv.second);
                    worldKv = H.curWorld.world_mod_kv;
                    if (stash_on() && H.curWorld.shared_stash.rfind("S1", 0) == 0 && H.curWorld.stash_ver > 0)
                    {
                        // A DLL reload leaves the Host's container as it was: resume the payload, its version and
                        // whether the container already holds it, so peers neither re-sync nor wait for a baseline.
                        H.stash.payload = H.curWorld.shared_stash;
                        H.stash.ver = H.curWorld.stash_ver;
                        H.stash.hostBase = H.curWorld.stash_host_base;
                        H.stash.hostAppliedVer = H.curWorld.stash_applied ? H.stash.ver : 0;
                        x0::logf("stash.hot_restore ok=1 ver=%llu items=%d base=%d applied=%d",
                                 (unsigned long long)H.stash.ver, count_recs(H.stash.payload), H.stash.hostBase ? 1 : 0,
                                 H.curWorld.stash_applied ? 1 : 0);
                    }
                    const std::string hkey = !env.header.host_ckey.empty() ? env.header.host_ckey : client_key();
                    if (!hkey.empty())
                    {
                        auto it = H.shadow[cidKey].find(hkey);
                        if (it != H.shadow[cidKey].end())
                            hostPkv = it->second.player_mod_kv;
                    }
                }
                (void)s2x_modbus::import_world_kv(worldKv);
                (void)s2x_modbus::import_player_kv(-1, hostPkv);
                x0::logf("vault.hot_restore ok=1 players=%zu bytes=%zu", env.players.size(), shadowBlob.size());
            }
        }
    }
    x0::hot::handoff::register_capturer([](x0::hot::HotSessionHandoff &h) {
        if (!x0::is_host())
            return;
        std::string snapGuid;
        {
            std::lock_guard<std::mutex> lk(g_shadowMu);
            snapGuid = H.cachedCurGuid;
        }
        meta::EnvEnvelope env = host_snapshot_envelope(snapGuid, nullptr);
        env.world.world_mod_kv = s2x_modbus::export_world_kv();
        stash_fill_world(env.world, true);
        const std::string &hkey = client_key();
        if (!hkey.empty())
        {
            std::string pkv = s2x_modbus::export_player_kv(-1);
            if (pkv.size() > s2x_modbus::kKvSentinelLen || env.players.find(hkey) != env.players.end())
            {
                auto &hp = env.players[hkey];
                if (hp.ckey.empty())
                    hp.ckey = hkey;
                hp.player_mod_kv = std::move(pkv);
            }
        }
        if (env.players.empty() && env.world.shared_stash.empty() && env.world.quest_log.empty() &&
            env.world.world_mod_kv.size() <= s2x_modbus::kKvSentinelLen)
            return;
        std::vector<uint8_t> blob = meta::encode_envelope(env);
        if (x0::hot::handoff::save_shadow_blob(h, blob.data(), blob.size()))
            x0::logf("vault.hot_capture ok=1 players=%zu bytes=%zu", env.players.size(), blob.size());
    });
    {
        // A client keeps the identity of the host save it loaded across a DLL reload: without it the quest event
        // cursor reseeds from zero and the host's whole quest history replays onto a live world.
        const x0::hot::HotSessionHandoff &h = x0::hot::handoff::take();
        const std::string v = x0::hot::logic::take("VLK");
        const size_t cm = v.find(',');
        if (h.active && h.role == "client" && cm != std::string::npos)
        {
            const int kh = std::atoi(v.c_str());
            const uint64_t gen = std::strtoull(v.c_str() + cm + 1, nullptr, 10);
            if (kh >= 0)
            {
                C.rKh = kh;
                C.rKhGen = gen;
                g_hotLoaded = {kh, gen, true};
                x0::logf("vault.hot_restore act=loaded_kh kh=%d gen=%llu", kh, (unsigned long long)gen);
            }
        }
    }
    x0::hot::on_shutdown([] {
        if (x0::is_client() && C.rKh >= 0)
            (void)x0::hot::logic::keep("VLK", std::to_string(C.rKh) + "," + std::to_string(C.rKhGen));
        cloud_shutdown_worker();
    });
    cloud_restore_on_boot();
    s2x_modsub::init();
    s2x_modbus::on_host_rx_player_kv([](int view, int sender_pid, std::string_view kvBlob) {
        if (!x0::is_host() || !enabled() || !s2x_modbus::is_kv_populated(kvBlob))
            return;
        std::string ckey;
        if (view == -1 || sender_pid == 0 || sender_pid == x0::my_pid())
            ckey = client_key();
        else if (view >= 0 && view < x0::kMaxClients)
            ckey = H.v[view].ckey;
        if (ckey.empty())
            return;
        std::lock_guard<std::mutex> lk(g_shadowMu);
        const std::string cidKey = active_shadow_cid_locked();
        meta::EnvPlayer &dst = H.shadow[cidKey][ckey];
        if (dst.ckey.empty())
            dst.ckey = ckey;
        dst.player_mod_kv.assign(kvBlob.data(), kvBlob.size());
    });
    s2r::x0_set_sx_ram_builder(&host_build_sx_pkg);
    x0::own_tag(x0::Mod::save, "VA", [] { return host_out_va(0); });
    x0::own_tag_hub(x0::Mod::save, "VA", [](int v) { return host_out_va(v); });
    x0::own_tag(x0::Mod::save, "VB", [] { return client_out_vb(); });
    x0::own_tag(x0::Mod::save, "VS", [] { return client_out_vs(); });
    x0::own_tag(x0::Mod::save, "SS", [] { return host_out_ss(); });
    x0::own_tag(x0::Mod::save, "SC", [] { return client_out_sc(); });
    x0::cmd(x0::Mod::save, "stashrestore", [](const std::vector<std::string> &a) { return stash_restore_command(a); });
    x0::on_tag_view(x0::Mod::save, "VB", [](std::string_view val, const x0::Snap &, int v) { host_in_vb(v, val); });
    x0::on_tag_view(x0::Mod::save, "VS", [](std::string_view val, const x0::Snap &, int v) { host_in_vs(v, val); });
    x0::on_tag(x0::Mod::save, "VA", [](std::string_view val, const x0::Snap &) { client_in_va(val); });
    x0::on_tag_view(x0::Mod::save, "SC", [](std::string_view val, const x0::Snap &, int v) { host_in_sc(v, val); });
    x0::on_tag(x0::Mod::save, "SS", [](std::string_view val, const x0::Snap &) { client_in_ss(val); });
    x0::every(x0::Mod::save, "vaultTick", x0::Rate::t100, [] {
        if (!enabled() && x0::is_client() && (C.hydrationBusy || C.rs != RState::none))
            client_finish_restore(false);
        if (!enabled() && !stash_on())
            return;
        if (x0::is_host())
            host_tick();
        else if (x0::is_client())
            client_tick();
    });
    x0::on_role(x0::Mod::save, [](const std::string &, const std::string &) {
        s2x_modsub::disarm_client_load_guard();
        modcap_invalidate();
        quick_reset();
        swap_abandon("role_change");
        g_profileOwner = ProfileOwner{};
        const uint64_t hSeq = H.nextSeq;
        const uint64_t cSeq = C.nextSeq;
        std::string ckey = std::move(C.ckey);
        {
            std::lock_guard<std::mutex> lk(g_shadowMu);
            H = HostState{};
        }
        {
            // Save slots belong to the host session that queued them. Slots with an uncommitted operation stay so
            // that operation can still land.
            std::lock_guard<std::mutex> lk(CDC.mu);
            CDC.stampQueue.clear();
            for (auto it = CDC.slots.begin(); it != CDC.slots.end();)
            {
                it->second.open = false;
                it = it->second.committedVer == it->second.ver ? CDC.slots.erase(it) : std::next(it);
            }
        }
        H.nextSeq = hSeq;
        C = ClientState{};
        C.nextSeq = cSeq;
        C.ckey = std::move(ckey);
        // The role switch a DLL reload performs to resume its client session must keep the save the client loaded;
        // only that first switch does, a later one is a real leave or join.
        if (g_hotLoaded.pending && x0::is_client())
        {
            C.rKh = g_hotLoaded.kh;
            C.rKhGen = g_hotLoaded.gen;
            x0::logf("vault.hot_restore act=loaded_kh_kept kh=%d", g_hotLoaded.kh);
        }
        g_hotLoaded.pending = false;
        s2m_loadscreen_reanchor_dose();
        x0::screen_text_clear("vault");
        x0::screen_text_clear("stash");
        {
            std::lock_guard<std::mutex> lk(CM.mu);
            CM.restoreDone = false;
        }
        if (x0::is_host())
            cloud_restore_on_boot();
    });
    x0::status(x0::Mod::save, [] {
        std::string st;
        if (!stash_on())
            st = " sharedstash=0";
        else if (x0::is_host())
            st = " sharedstash=1 ver=" + std::to_string(H.stash.ver) + " lock=" + std::to_string(H.stash.lockHolder) +
                 ":" + stash_lock_name(H.stash.lockState) + " blocked=" + std::to_string(H.stash.hostBlockedOpens);
        else
            st = " sharedstash=1 ver=" + std::to_string(C.stash.ver) +
                 " synced=" + std::to_string(C.stash.synced ? 1 : 0) + " ss=" + std::to_string(C.stash.ssHolder) + ":" +
                 stash_lock_name(C.stash.ssState) + " pull=" + std::to_string(C.stash.pullOn ? 1 : 0) +
                 " blocked=" + std::to_string(C.stash.blockedOpens);
        if (!enabled())
            return "vault: off" + st;
        if (x0::is_host())
            return "vault: host guid=" + sub8(H.curGuid) + " saved=" + std::to_string(H.savedN) +
                   " served=" + std::to_string(H.servedN) + " empty=" + std::to_string(H.emptyN) + st;
        return "vault: client ckey=" + (C.ckey.empty() ? "-" : C.ckey) + " rs=" + std::to_string((int)C.rs) +
               " restored=" + std::to_string(C.restoresOk) + " uploaded=" + std::to_string(C.uploadsOk) + st;
    });
}

::x0::ModReg g_reg(::x0::Mod::save, "vault", &init);
} // namespace

void vault_flush_sync()
{
    PTP_WORK w = nullptr;
    PTP_WORK cw = nullptr;
    PTP_WORK qw = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_qw.mu);
        qw = g_qw.work;
    }
    if (qw)
        WaitForThreadpoolWorkCallbacks(qw, FALSE);
    {
        std::lock_guard<std::mutex> lk(CM.mu);
        w = CM.work;
    }
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        cw = CDC.work;
    }
    if (w)
        WaitForThreadpoolWorkCallbacks(w, FALSE);
    if (cw)
        WaitForThreadpoolWorkCallbacks(cw, FALSE);
    cloud_drain_pending();
    cdc_drain_pending();
}

#ifdef S2M_VAULT_TEST
void vault_test_pause_cdc_worker(bool pause)
{
    g_cdcWorkerPause.store(pause, std::memory_order_release);
}

int vault_test_cdc_worker_callbacks()
{
    return g_cdcCallbacks.load();
}

void vault_test_pause_cloud_worker(bool pause)
{
    g_cloudWorkerPause.store(pause, std::memory_order_release);
}

int vault_test_cloud_worker_callbacks()
{
    return g_cloudCallbacks.load();
}

void vault_test_restart_workers()
{
    cloud_init_worker();
}

void vault_test_gc_runs(int &runs, int &unlocked)
{
    runs = g_gcRuns.exchange(0);
    unlocked = g_gcUnlockedRuns.exchange(0);
}
#endif

void host_set_timeline(const std::string &cid, int kh, bool loadBusy)
{
    if (!x0::is_host())
        return;
    swap_note_timeline(cid, kh, loadBusy);
    const bool prevBusy = H.hostLoadBusy;
    const std::string prevCid = H.curCid;
    const int prevKh = H.curKh;

    if (!cid.empty() && cid != "-" && tok_ok(cid, 64))
        H.curCid = cid;
    H.hostLoadBusy = loadBusy;
    if (!loadBusy)
        H.loadBeginsBusy = false;
    if (kh >= 0)
        H.curKh = kh;
    else if (loadBusy)
        H.curKh = -1;

    {
        std::lock_guard<std::mutex> lk(g_shadowMu);
        H.cachedCurCid = H.curCid;
        H.cachedCurKh = H.curKh;
        set_cached_load_busy_locked(H.hostLoadBusy || H.loadBeginsBusy);
        if (!H.curCid.empty())
        {
            migrate_shadow_key_locked("default", H.curCid);
            migrate_shadow_key_locked("-", H.curCid);
        }
    }

    if (H.hostLoadBusy != prevBusy || H.curCid != prevCid || H.curKh != prevKh)
    {
        x0::logf("vault.timeline act=set cid=%s kh=%d busy=%d", H.curCid.empty() ? "-" : H.curCid.c_str(), H.curKh,
                 H.hostLoadBusy ? 1 : 0);
    }
    // This timeline differs from what the peers last saw only when it was rewound to an older kh. A normal
    // forward autosave just flips busy=1 -> busy=0 and never asks a peer to reload, so fencing there would wait
    // for a #VB P confirm for the new autosave guid that no Client ever sends — muting #VS for the whole fence
    // window after every autosave. While busy == 1, vs_timeline_unsettled() already drops the stream, and a real
    // load fences itself in host_on_load().
    if (loadBusy && !prevBusy)
        H.busyStartKh = prevKh; // remember the settled kh so a load that stays busy is still judged by it
    // A load leaves curKh unknown while it runs, so a busy cycle is judged against the kh it began from.
    const int rewindFromKh = prevBusy ? H.busyStartKh : prevKh;
    const bool rewound = H.curKh >= 0 && rewindFromKh >= 0 && H.curKh < rewindFromKh;
    if (rewound)
        host_fence_vs("timeline_rewind");
}

// A peer's reply to the save-time ask just refreshed H.shadow. The envelope the enqueue wrote was built from the
// shadow as it stood before that reply (up to kPeriodicGap old for a connected peer), so queue it again with the
// fresh shadow. The rewrite keeps the enqueue's identity (header, world, enqSeq) and is ordered after it by version,
// so it can neither be overtaken by an older envelope nor outlive a newer save of the slot; the stamp is injected at
// write time.
void host_rewrite_meta_after_save_reply(const std::string &hguid)
{
    if (!x0::is_host() || !enabled() || !tok_ok(hguid, 40) || !ieq_ascii(hguid, H.curGuid))
        return;
    const std::string key = slot_key(hguid);
    std::shared_ptr<const meta::EnvEnvelope> prev;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        auto it = CDC.slots.find(key);
        if (it == CDC.slots.end() || !it->second.open || !it->second.env)
            return;
        prev = it->second.env;
    }
    meta::EnvEnvelope env = host_snapshot_envelope(hguid, nullptr);
    env.header = prev->header;
    env.world = prev->world;
    // The host's own record is the fresh capture the enqueue took; the shadow may still hold the one loaded with
    // the previous save.
    if (!prev->header.host_ckey.empty())
    {
        const auto hit = prev->players.find(prev->header.host_ckey);
        if (hit != prev->players.end())
            env.players[hit->first] = hit->second;
    }
    const size_t players = env.players.size();
    auto sp = std::make_shared<const meta::EnvEnvelope>(std::move(env));
    CdcState::PendingMetaWrite mw;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        auto it = CDC.slots.find(key);
        if (it == CDC.slots.end() || !it->second.open || it->second.enqSeq != prev->header.enq_seq)
            return;
        CdcState::MetaSlot &s = it->second;
        s.env = sp;
        mw.key = key;
        mw.path = s.metaPath;
        mw.env = sp;
        mw.enqSeq = s.enqSeq;
        mw.ver = ++s.ver;
        mw.hostRootForGc = s.hostRoot;
        mw.isHostStoreForGc = s.isHostStore;
        CDC.metaWrites.push_back(std::move(mw));
        cdc_submit_work_locked();
    }
    x0::logf("vault.meta_rewrite save=%s players=%zu seq=%llu", sub8(hguid).c_str(), players,
             (unsigned long long)prev->header.enq_seq);
}

void host_save_payload(int view, const std::string &hguid, const std::string &ckey, const std::string &payload)
{
    if (!tok_ok(ckey, 32) || payload.rfind("V1|", 0) != 0)
        return;
    // The legacy V1 loadout text has no sidecar file of its own: it rides inside the save envelope
    // (NolaMeta\nola_<hguid>.sav), so the merge target is the shadow record the next host save serializes.
    if (view >= 0 && view < x0::kMaxClients && (H.v[view].vsFence || vs_timeline_unsettled()))
    {
        // The peer is still on the pre-load save (or the timeline is settling): its loadout belongs to the
        // previous timeline and would contaminate this envelope.
        x0::logf("vault.save act=skip why=fenced view=%d save=%s", view, sub8(hguid).c_str());
        return;
    }
    std::string cid;
    int kh = -1;
    (void)parse_v1_embedded_timeline(payload, cid, kh);
    if (!H.curCid.empty() && !cid.empty() && H.curCid != cid)
    {
        x0::logf("vault.save act=skip why=diff_cid view=%d save=%s cid=%s host_cid=%s", view, sub8(hguid).c_str(),
                 cid.c_str(), H.curCid.c_str());
        return;
    }
    // Only the reply to the save-time ask (it names the save whose envelope is still open) is authoritative for the
    // structured fields the restore reads; a periodic upload must not overwrite the newer #VS stream with an older
    // snapshot.
    bool saveReply = false;
    if (tok_ok(hguid, 40) && ieq_ascii(hguid, H.curGuid))
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        auto sit = CDC.slots.find(slot_key(hguid));
        saveReply = sit != CDC.slots.end() && sit->second.open && sit->second.env;
    }
    int firstKh = -1, latestKh = -1;
    size_t modsBound = 0;
    std::string modsNow;
    {
        std::lock_guard<std::mutex> lk(g_shadowMu);
        const std::string normCid = (!H.curCid.empty() && (cid.empty() || cid == "-" || cid == "default"))
                                        ? H.curCid
                                        : ((cid.empty() || cid == "-") ? std::string("default") : cid);
        meta::EnvPlayer &np = H.shadow[normCid][ckey];
        if (np.ckey.empty())
            np.ckey = ckey;
        np.legacy_v1_payload = payload;
        if (saveReply)
        {
            // The save-time reply is captured fresh, so its mod records are newer than whatever the #VS M| stream
            // delivered (up to ~45 s ago): they win per class. Classes only the stream carries stay.
            modsBound = meta::merge_mod_records(np.player_mod_blobs, meta::v1_mod_records(payload));
            (void)meta::apply_v1_loadout(payload, np);
        }
        const bool exactSave = tok_ok(hguid, 40) && !ieq_ascii(hguid, "latest") && ieq_ascii(hguid, H.curGuid);
        if (kh >= 0)
        {
            if (np.first_kh < 0)
                np.first_kh = kh;
            if (kh > np.latest_kh)
                np.latest_kh = kh;
        }
        if (H.curKh >= 0)
        {
            if (np.first_kh < 0)
                np.first_kh = H.curKh;
            if (H.curKh > np.latest_kh)
                np.latest_kh = H.curKh;
        }
        firstKh = np.first_kh;
        latestKh = np.latest_kh;
        if (saveReply)
            modsNow = np.player_mod_blobs;
        if (exactSave)
            saved_players_put_locked(hguid, ckey, np);
        ++H.savedN;
    }
    if (saveReply)
        x0::logf("vault.mods act=bind src=save_reply view=%d ckey=%s save=%s changed=%zu mods=%s", view, ckey.c_str(),
                 sub8(hguid).c_str(), modsBound, lf_q(mod_blobs_brief(modsNow)).c_str());
    x0::logf("vault.save ok=1 view=%d ckey=%s save=%s bytes=%zu recs=%d store=envelope first_kh=%d latest_kh=%d", view,
             ckey.c_str(), sub8(hguid).c_str(), payload.size(), count_recs(payload), firstKh, latestKh);
    if (saveReply)
        host_rewrite_meta_after_save_reply(hguid);
}

bool host_peer_worn_sids(int view, std::vector<std::string> &sids)
{
    sids.clear();
    if (view < 0 || view >= x0::kMaxClients)
        return false;
    std::lock_guard<std::mutex> lk(g_shadowMu);
    const std::string &ckey = H.v[view].ckey;
    if (ckey.empty())
        return false;
    auto cit = H.shadow.find(active_shadow_cid_locked());
    if (cit == H.shadow.end())
        return false;
    auto pit = cit->second.find(ckey);
    if (pit == cit->second.end())
        return false;
    for (const meta::EnvWornItem &w : pit->second.worn)
        sids.push_back(w.enc_sid.substr(0, w.enc_sid.find('=')));
    return true;
}

bool host_load_payload(const std::string &hguid, const std::string &ckey, std::string &out, std::string &src)
{
    out.clear();
    src.clear();
    if (!tok_ok(ckey, 32))
        return false;
    bool gated = false;
    int firstKh = -1, latestKh = -1;
    {
        std::lock_guard<std::mutex> lk(g_shadowMu);
        const std::string cidKey = active_shadow_cid_locked();
        auto cit = H.shadow.find(cidKey);
        if (cit == H.shadow.end() && cidKey != "default")
            cit = H.shadow.find("default");
        if (cit == H.shadow.end())
            return false;
        auto pit = cit->second.find(ckey);
        if (pit == cit->second.end() || pit->second.legacy_v1_payload.rfind("V1|", 0) != 0)
            return false;
        const meta::EnvPlayer &ep = pit->second;
        firstKh = ep.first_kh;
        latestKh = ep.latest_kh;
        // Only an exact envelope for this save is timeless. Otherwise a record stamped ahead of the loaded
        // timeline belongs to a later save (a rollback) and must not be replayed into this one.
        const bool metaExact = !H.cachedMetaGuid.empty() && !hguid.empty() && ieq_ascii(H.cachedMetaGuid, hguid);
        const bool preClientKh = !metaExact && ep.first_kh > 0 && H.curKh >= 0 && H.curKh < ep.first_kh;
        const bool pastLatestKh = !metaExact && ep.latest_kh > 0 && H.curKh >= 0 && H.curKh < ep.latest_kh;
        gated = preClientKh || pastLatestKh;
        if (!gated)
        {
            out = ep.legacy_v1_payload;
            src = (!hguid.empty() && hguid != "latest" && ieq_ascii(hguid, H.curGuid)) ? "exact" : "latest";
        }
    }
    if (gated)
    {
        src = "pre_client_clone";
        x0::logf("vault.timeline act=gate ckey=%s save=%s kh=%d first_kh=%d latest_kh=%d reason=%s", ckey.c_str(),
                 sub8(hguid).c_str(), H.curKh, firstKh, latestKh,
                 (H.curKh >= 0 && firstKh > 0 && H.curKh < firstKh) ? "pre_client_kh" : "past_latest_kh");
        return false;
    }
    return true;
}

void import_legacy_world_readonly(meta::EnvWorld &wOut)
{
    const std::wstring &bdir = x0::bridge_dir();
    if (bdir.empty())
        return;
    if (wOut.loot_taken.empty())
        (void)x0::read_text(bdir + L"taken.txt", wOut.loot_taken);
    if (wOut.art_taken.empty())
        (void)x0::read_text(bdir + L"art_taken.txt", wOut.art_taken);
    if (wOut.world_stash_ops.empty())
        (void)x0::read_text(bdir + L"stash_ledger.txt", wOut.world_stash_ops);
    if (wOut.quest_log.empty())
        (void)x0::read_text(bdir + L"quest_log.txt", wOut.quest_log);
    if (wOut.rw_ledger.empty())
        (void)x0::read_text(bdir + L"rw_ledger.txt", wOut.rw_ledger);
    if (wOut.blk_ledger.empty())
        (void)x0::read_text(bdir + L"s2_blk_ledger.txt", wOut.blk_ledger);
    if (wOut.dobj_broken.empty())
        wOut.dobj_broken = s2m::world_export_dobj_broken();
}

// One timebase for both sides of the staleness guard: Windows FILETIME counts 100 ns ticks from 1601, unix
// epoch seconds from 1970. A load stamp in either unit compared against the other never matches, so both
// host_now_unix_sec() and host_sav_file_time() subtract this exact offset (kUnixEpochFiletime, above).

// Unix (1970) seconds of "now", in the same unit as a .sav write time. x0::wall_ms() deliberately keeps its
// own FILETIME-based epoch for the scheduler, so the load stamp cannot reuse it.
double host_now_unix_sec()
{
    FILETIME ft{};
    GetSystemTimePreciseAsFileTime(&ft);
    const uint64_t t = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return t <= kUnixEpochFiletime ? 0.0 : static_cast<double>(t - kUnixEpochFiletime) / 1e7;
}

// The newest rolling copy of a save's NolaMeta file that its own stamp proves was written for the .sav now on disk.
// Used when the current file does not decode or is stale. `why` names that failure for the log.
std::optional<meta::EnvEnvelope> meta_backup_fallback(const std::string &hguid, const std::wstring &metaPath,
                                                      const std::wstring &savPath, const char *why, bool quiet)
{
    meta::SavFileId sf;
    sf.present = stat_file_unix_ms(savPath, sf.size, sf.mtime_ms);
    std::lock_guard<std::mutex> io(CDC.ioMu);
    auto pick = meta_backup::pick_usable(
        std::filesystem::path(metaPath), [&](const meta::EnvHeader &h, const std::filesystem::path &copy) {
            uint64_t copySize = 0, copyAt = 0;
            (void)stat_file_unix_ms(copy.wstring(), copySize, copyAt);
            return meta::judge_meta(h, sf, copyAt, [&] { return hash_file_xxh64(savPath); });
        });
    if (!pick)
    {
        if (!quiet)
            x0::logf(x0::LogLevel::Warn, "vault.meta_backup act=none save=%s why=%s", sub8(hguid).c_str(), why);
        return std::nullopt;
    }
    if (!quiet)
        x0::logf(x0::LogLevel::Warn, "vault.meta_backup act=used save=%s slot=%zu why=%s seq=%llu kh=%d",
                 sub8(hguid).c_str(), pick->slot, why, (unsigned long long)pick->env.header.enq_seq,
                 pick->env.header.kh);
    return std::move(pick->env);
}

// Reads and judges the NolaMeta envelope stored for <hguid>. Absent envelopes, and undecodable or stale ones with no
// proven rolling copy, all come back as "no usable meta". `quiet` is for probes that must not repeat the log of the
// real load.
std::expected<meta::EnvEnvelope, meta::MetaErr> host_read_meta(const std::string &hguid, const std::wstring &hostRoot,
                                                               bool quiet)
{
    const std::wstring metaPath = hostRoot + L"NolaMeta\\nola_" + wide(hguid) + L".sav";
    const std::wstring judgeSavPath = hostRoot + L"Data\\" + wide(hguid) + L".sav";
    std::vector<uint8_t> rawMeta;
    std::expected<meta::EnvEnvelope, meta::MetaErr> dec = std::unexpected(meta::MetaErr{});
    // A save made just before this load may still be queued: read the envelope it wrote.
    cdc_commit_pending_for(slot_key(hguid));
    const bool haveFile = read_binary_all(metaPath, rawMeta);
    if (haveFile)
        dec = meta::decode_envelope_expected(rawMeta);
    if (!dec)
    {
        // A file that is there but does not decode: its earlier versions may still be good. A missing file is
        // not a failure (a save made before this feature, or one that was removed on purpose).
        if (haveFile)
            if (auto b = meta_backup_fallback(hguid, metaPath, judgeSavPath, "undecodable", quiet))
                return std::move(*b);
        return dec;
    }
    // The game reuses a slot GUID when it overwrites a save, so a same-named envelope may belong to an
    // older version of the slot. Stale ones take the no_nola_meta path of host_on_load.
    meta::SavFileId sf;
    sf.present = stat_file_unix_ms(judgeSavPath, sf.size, sf.mtime_ms);
    uint64_t metaSize = 0, metaFileAt = 0;
    (void)stat_file_unix_ms(metaPath, metaSize, metaFileAt);
    const char *why = "";
    // Hashing the .sav (only when its size matches but its write time does not, e.g. a copied
    // slot) is the one expensive step on the game thread: it is timed and logged.
    bool hashed = false;
    const auto t0 = std::chrono::steady_clock::now();
    const meta::MetaVerdict verdict = meta::judge_meta(
        dec->header, sf, metaFileAt,
        [&] {
            hashed = true;
            return hash_file_xxh64(judgeSavPath);
        },
        &why);
    const long long judgeMs = static_cast<long long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    if (verdict == meta::MetaVerdict::Stale)
    {
        if (!quiet)
            x0::logf(x0::LogLevel::Warn,
                     "vault.meta_stale save=%s why=%s stamped=%d seq=%llu meta_file_at=%llu save_at=%llu "
                     "hashed=%d ms=%lld",
                     sub8(hguid).c_str(), why, dec->header.stamped() ? 1 : 0, (unsigned long long)dec->header.enq_seq,
                     (unsigned long long)metaFileAt, (unsigned long long)sf.mtime_ms, hashed ? 1 : 0, judgeMs);
        if (auto b = meta_backup_fallback(hguid, metaPath, judgeSavPath, "stale", quiet))
            return std::move(*b);
        return std::unexpected(meta::MetaErr{});
    }
    if (quiet)
        return dec;
    if (hashed)
        x0::logf("vault.meta_verdict save=%s why=%s hashed=1 ms=%lld", sub8(hguid).c_str(), why, judgeMs);
    else
        NOLA_LOG_DEBUG("vault.meta_verdict save=%s why=%s", sub8(hguid).c_str(), why);
    return dec;
}

bool host_meta_ready(const std::string &hguid)
{
    if (!x0::is_host() || !enabled() || !tok_ok(hguid, 40))
        return false;
    const std::wstring hostRoot = active_host_root();
    return !hostRoot.empty() && host_read_meta(hguid, hostRoot, true).has_value();
}

bool host_saved_world(const std::string &hguid, meta::EnvWorld &out)
{
    out = meta::EnvWorld{};
    if (!x0::is_host() || !enabled() || !tok_ok(hguid, 40))
        return false;
    const std::wstring hostRoot = active_host_root();
    if (hostRoot.empty())
        return false;
    std::expected<meta::EnvEnvelope, meta::MetaErr> dec = host_read_meta(hguid, hostRoot, true);
    if (!dec)
        return false;
    out = std::move(dec->world);
    return true;
}

// Load-start swap of the world lists a tick acts on before host_on_load. A list is in the swap when a tick of
// another module changes the loaded world from it:
//   loot_taken, art_taken  the ground sweep hides containers and the artifact hider parks artifacts (the hide is
//                          not undone by a later list swap)
//   dobj_broken            the destructible breaker destroys the actors of every key it holds
//   world_mod_kv           mods read and act on their world state
// Not in it, each acted on only by an interaction, an event or a peer message, never by a sweep of the world:
//   quest_log, rw_ledger   the quest module (its own rollback check, reset in host_on_load) and quest rewards
//   world_stash_ops, shared_stash   the stash book, read when the stash box is opened (rolled back by game time)
//   blk_ledger             a history of the NPCs the lock module switched off (a recovery list for a scan)
namespace
{
struct LoadSwap
{
    bool armed = false;
    bool sawBusy = false; // the save module has reported the load as in flight since the swap
    std::string guid;
    std::string taken, art, kv; // the lists of the world that was running, kept for an abandoned load
    bool kvSwapped = false;
    // The world running when the swap began: the load has reached its new level once this one is gone.
    x0::Ref world0;
    // dobj_broken goes in only then. The breaker destroys the actors of every key it holds, so the new save's list
    // must not meet the old world still running.
    bool dobjPending = false;
    std::vector<std::string> dobjNew;
};
LoadSwap g_swap;

std::string strip_cr(std::string s)
{
    s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
    return s;
}

// Writes a bridge ledger when its text differs. `prev` gets the text it replaced.
bool swap_ledger(const wchar_t *name, const std::string &text, std::string &prev)
{
    const std::wstring &bdir = x0::bridge_dir();
    prev.clear();
    if (bdir.empty())
        return false;
    (void)x0::read_text(bdir + name, prev);
    if (strip_cr(prev) == strip_cr(text))
        return false;
    (void)x0::write_text(bdir + name, text, true);
    cloud_mirror_file_async(name);
    return true;
}

std::vector<std::string> sorted_keys(std::vector<std::string> v)
{
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
}

// An empty key-value map exports as its 4-byte header.
bool kv_same(const std::string &cur, const std::string &stored)
{
    return cur == stored || (stored.empty() && cur.size() <= 4);
}

// Hands the lists of the world that was running back: the load was abandoned before it reached its new level.
// `why` is the evidence: a timeline report that the load ended without settling, a new load that has no envelope,
// the end of the session. Nothing is undone on elapsed time alone: a slow load (a big modpack, a slow disk) is
// still a load.
void swap_abandon(const char *why)
{
    if (!g_swap.armed)
        return;
    g_swap.armed = false;
    std::string ignored;
    const bool tk = swap_ledger(L"taken.txt", g_swap.taken, ignored);
    const bool ar = swap_ledger(L"art_taken.txt", g_swap.art, ignored);
    if (g_swap.kvSwapped)
        (void)s2x_modbus::import_world_kv(g_swap.kv);
    if (tk || ar)
        s2m_items::roleChanged();
    x0::logf("vault.load_swap act=undo why=%s save=%s", why, sub8(g_swap.guid).c_str());
}

// A save the game starts writing while a swap is armed and the old world is still the running one: the load did not
// happen (or has not reached its level), and the envelope written now is the old world's. The ledgers it reads must
// be the old world's, not the lists of the load that never arrived.
void swap_note_save()
{
    if (!g_swap.armed)
        return;
    const x0::Ref w = x0::first_of(L"World");
    if (w.valid() && g_swap.world0.valid() && w.same(g_swap.world0))
        swap_abandon("save_while_pending");
}

// The save module's report of the load state (host_set_timeline): busy marks a load in flight, and busy going
// false with no host_on_load in between is a load that ended without settling. Its session-end report (no cid, no
// kh) is the end of the session.
void swap_note_timeline(const std::string &cid, int kh, bool busy)
{
    if (!g_swap.armed)
        return;
    if (busy)
        g_swap.sawBusy = true;
    else if (g_swap.sawBusy)
        swap_abandon("load_ended_unsettled");
    else if (cid.empty() && kh < 0)
        swap_abandon("session_end");
}
} // namespace

void host_on_load_begin(const std::string &hguid)
{
    if (!x0::is_host() || !enabled() || !loadswap_on() || hguid.size() != 32 || !tok_ok(hguid, 40))
        return;
    // This is a read of the stored envelope on the game thread, once per load start. A load travels to a new level
    // for seconds after this point, and the read is the one host_on_load repeats; the .sav is hashed only when its
    // size matches the stamp but its write time does not.
    meta::EnvWorld w;
    if (!host_saved_world(hguid, w))
    {
        x0::logf("vault.load_swap act=keep why=no_envelope save=%s", sub8(hguid).c_str());
        // The lists a swap for an earlier load put in place belong to another save.
        swap_abandon("superseded_no_envelope");
        return;
    }
    std::string pTaken, pArt;
    const bool tk = swap_ledger(L"taken.txt", w.loot_taken, pTaken);
    const bool ar = swap_ledger(L"art_taken.txt", w.art_taken, pArt);
    const std::vector<std::string> pDobj = s2m::world_export_dobj_broken();
    const std::vector<std::string> wantDobj = sorted_keys(w.dobj_broken);
    const bool dj = sorted_keys(pDobj) != wantDobj;
    const std::string pKv = s2x_modbus::export_world_kv();
    const bool kv = !kv_same(pKv, w.world_mod_kv);
    if (!tk && !ar && !dj && !kv)
    {
        x0::logf("vault.load_swap act=keep why=same_world save=%s", sub8(hguid).c_str());
        return;
    }
    // A swap that no load has confirmed yet keeps the lists of the world that was really running.
    if (!g_swap.armed)
    {
        g_swap.taken = std::move(pTaken);
        g_swap.art = std::move(pArt);
        g_swap.kv = pKv;
        g_swap.kvSwapped = false;
        g_swap.sawBusy = false;
        g_swap.world0 = x0::first_of(L"World");
    }
    g_swap.armed = true;
    g_swap.kvSwapped = g_swap.kvSwapped || kv;
    g_swap.guid = hguid;
    g_swap.dobjPending = dj;
    g_swap.dobjNew = dj ? w.dobj_broken : std::vector<std::string>{};
    if (kv)
        (void)s2x_modbus::import_world_kv(w.world_mod_kv);
    if (tk || ar)
        s2m_items::roleChanged();
    x0::logf("vault.load_swap act=swap save=%s taken=%d art=%d dobj=%d kv=%d", sub8(hguid).c_str(), tk ? 1 : 0,
             ar ? 1 : 0, dj ? 1 : 0, kv ? 1 : 0);
}

// Once the world running at the swap is gone the load has reached its new level: the broken-object list goes in
// and the swap is final (host_on_load rewrites every list when the load settles).
void host_load_swap_tick(double)
{
    if (!g_swap.armed)
        return;
    const x0::Ref w = x0::first_of(L"World");
    if (!w.valid() || (g_swap.world0.valid() && w.same(g_swap.world0)))
        return;
    g_swap.armed = false;
    if (g_swap.dobjPending)
        s2m::world_restore_dobj_broken(g_swap.dobjNew);
    x0::logf("vault.load_swap act=level_changed save=%s dobj=%zu", sub8(g_swap.guid).c_str(),
             g_swap.dobjPending ? g_swap.dobjNew.size() : size_t(0));
}

void host_on_load(const std::string &hguid)
{
    if (!x0::is_host())
        return;
    g_swap.armed = false; // the lists of this load are applied below
    {
        const std::wstring dgRoot = active_host_root();
        s2m_damage_on_world_load(hguid.c_str(), dgRoot.empty() ? nullptr : (dgRoot + L"NolaMeta\\").c_str());
    }
    modcap_invalidate();
    cloud_restore_on_boot();
    {
        // The timeline moves: no queued envelope may be refreshed from the shadow of the save being left.
        std::lock_guard<std::mutex> lk(CDC.mu);
        for (auto &kv : CDC.slots)
            kv.second.open = false;
    }
    H.loadBeginsBusy = false;
    const int curLb = s2m_load_begins(nullptr);
    if (curLb > H.lastLoadBegins)
        H.lastLoadBegins = curLb;
    for (int i = 0; i < x0::kMaxClients; ++i)
        H.v[i].preClientClone = false;
    bool metaLoaded = false;
    std::string metaStashPayload;
    bool metaStashBase = false;
    if (enabled())
    {
        // The save watcher's next tick may name a .sav that was already on disk before this load (the game
        // keeps the previous autosave next to the loaded one). Stamp the load so host_on_save can reject it.
        H.preLoadGuid = H.curGuid;
        H.hostLoadFileTime = host_now_unix_sec();
        H.curGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
        {
            std::lock_guard<std::mutex> lk(g_shadowMu);
            H.cachedCurGuid = H.curGuid;
        }
        x0::logf("vault.host_load save=%s cid=%s kh=%d", sub8(H.curGuid).c_str(),
                 H.curCid.empty() ? "-" : H.curCid.c_str(), H.curKh);
        // The timeline just moved under every peer. Fence their #VS streams so nothing stamped for the
        // previous save can be merged (and persisted) into this one.
        host_fence_vs("host_on_load");

        if (tok_ok(hguid, 40))
        {
            const std::wstring hostRoot = active_host_root();
            if (!hostRoot.empty())
            {
                std::expected<meta::EnvEnvelope, meta::MetaErr> dec = host_read_meta(hguid, hostRoot, false);
                auto [curPak, curMan] = extract_mod_sig_and_manifest();
                const std::string &hkey = client_key();
                if (dec)
                {
                    meta::EnvEnvelope env = std::move(*dec);
                    metaLoaded = true;
                    metaStashPayload = env.world.shared_stash;
                    metaStashBase = env.world.stash_host_base;
                    if (!env.header.pak_sig.empty() && !curPak.empty() && env.header.pak_sig != curPak)
                    {
                        x0::logf(x0::LogLevel::Warn, "save.mod_drift save=%s saved_pak=%s cur_pak=%s",
                                 sub8(hguid).c_str(), env.header.pak_sig.c_str(), curPak.c_str());
                    }
                    H.loadedPakSig = env.header.pak_sig;
                    s2m::world_restore_dobj_broken(env.world.dobj_broken);
                    H.curCid = env.header.cid;
                    const std::wstring &bdir = x0::bridge_dir();
                    if (!bdir.empty())
                    {
                        if (!env.header.cid.empty())
                            (void)x0::write_text(bdir + L"quest_log.id", env.header.cid + "\n", true);
                        else
                            (void)DeleteFileW((bdir + L"quest_log.id").c_str());
                        const std::pair<const wchar_t *, const std::string &> ledgers[] = {
                            {L"quest_log.txt", env.world.quest_log},
                            {L"rw_ledger.txt", env.world.rw_ledger},
                            {L"taken.txt", env.world.loot_taken},
                            {L"art_taken.txt", env.world.art_taken},
                            {L"stash_ledger.txt", env.world.world_stash_ops},
                            {L"s2_blk_ledger.txt", env.world.blk_ledger},
                        };
                        for (const auto &[fname, txt] : ledgers)
                            (void)x0::write_text(bdir + fname, txt, true);
                        // Mirror the rolled-back ledgers, empty ones included: a stale mirror of the future timeline
                        // must not be restored over the empty ledger of a clean save.
                        cloud_mirror_file_async(L"taken.txt");
                        cloud_mirror_file_async(L"art_taken.txt");
                    }
                    // The unpacked quest_log is the authoritative event count for this timeline; the on-disk
                    // quest_log.txt read before the load may still hold a later session's events. An empty
                    // ledger means the save carried no events at all, so the envelope's own kh names it.
                    const int logKh = count_quest_events(env.world.quest_log);
                    const int loadedKh = (!env.world.quest_log.empty() || env.header.kh < 0) ? logKh : env.header.kh;
                    H.curKh = loadedKh;
                    H.busyStartKh = loadedKh;
                    s2m_quest::role_changed();
                    s2m_items::roleChanged();
                    s2m_lock::reload_ledger();
                    (void)s2x_modbus::import_world_kv(env.world.world_mod_kv);
                    auto hpit = env.players.find(hkey);
                    (void)s2x_modbus::import_player_kv(-1, hpit != env.players.end() ? hpit->second.player_mod_kv
                                                                                     : std::string_view{});
                    for (int vi = 0; vi < x0::kMaxClients; ++vi)
                    {
                        if (H.v[vi].ckey.empty())
                            continue;
                        const int vpid = x0::view_pid(vi);
                        if (vpid <= 0 || vpid == x0::my_pid())
                            continue;
                        auto vpit = env.players.find(H.v[vi].ckey);
                        (void)s2x_modbus::import_player_kv(vpid, vpit != env.players.end() ? vpit->second.player_mod_kv
                                                                                           : std::string_view{});
                    }
                    const std::string cidKey = !env.header.cid.empty()
                                                   ? env.header.cid
                                                   : (H.curCid.empty() ? std::string("default") : H.curCid);
                    size_t playerCount = 0;
                    size_t dobjSize = 0;
                    {
                        std::lock_guard<std::mutex> lk(g_shadowMu);
                        H.cachedCurGuid = H.curGuid;
                        H.cachedCurCid = H.curCid;
                        H.cachedPakSig = curPak;
                        H.cachedModManifest = curMan;
                        H.cachedHostCkey = hkey;
                        H.cachedSaveKh = loadedKh;
                        H.cachedCurKh = loadedKh;
                        H.cachedMetaGuid = hguid;
                        // Host's own cached capture belongs to the pre-load pawn; force a fresh one.
                        H.cachedHostPlayer.reset();
                        H.cachedHostSnapAt = -1e9;
                        H.curWorld = std::move(env.world);
                        H.shadow[cidKey] = std::move(env.players);
                        // A record stamped by a stale pre-load kh (a later timeline) must not gate its own
                        // timeline: clamp the high-water marks to the events this envelope actually carries.
                        for (auto &[who, ep] : H.shadow[cidKey])
                        {
                            (void)who;
                            if (ep.first_kh > loadedKh)
                                ep.first_kh = loadedKh;
                            if (ep.latest_kh > loadedKh)
                                ep.latest_kh = loadedKh;
                        }
                        playerCount = H.shadow[cidKey].size();
                        dobjSize = H.curWorld.dobj_broken.size();
                    }
                    x0::logf("vault.meta_load ok=1 save=%s players=%zu dobj=%zu kh=%d", sub8(hguid).c_str(),
                             playerCount, dobjSize, loadedKh);
                }
                else
                {
                    (void)s2x_modbus::import_world_kv({});
                    (void)s2x_modbus::import_player_kv(-1, {});
                    meta::EnvWorld legacyW;
                    import_legacy_world_readonly(legacyW);
                    size_t dropped = 0;
                    size_t kept = 0;
                    {
                        std::lock_guard<std::mutex> lk(g_shadowMu);
                        H.cachedCurGuid = H.curGuid;
                        H.cachedPakSig = curPak;
                        H.cachedModManifest = curMan;
                        H.cachedHostCkey = hkey;
                        H.cachedSaveKh = -1;
                        H.cachedMetaGuid.clear();
                        H.cachedHostPlayer.reset();
                        H.cachedHostSnapAt = -1e9;
                        H.curWorld = std::move(legacyW);
                        // This .sav carries no .nola_meta, so nothing in H.shadow can be proven to belong to
                        // its timeline. Drop the whole cid bucket (players from a later, rolled-back timeline must
                        // not survive into an un-archived save).
                        const std::string cidKey = active_shadow_cid_locked();
                        auto sit = H.shadow.find(cidKey);
                        if (sit != H.shadow.end())
                        {
                            dropped += sit->second.size();
                            H.shadow.erase(sit);
                        }
                        if (cidKey != "default")
                        {
                            auto dit = H.shadow.find("default");
                            if (dit != H.shadow.end())
                            {
                                dropped += dit->second.size();
                                H.shadow.erase(dit);
                            }
                        }
                        // The records this Host stored for exactly this save are its own timeline: keep them.
                        for (const auto &sp : H.savedPlayers)
                        {
                            if (!ieq_ascii(sp.guid, hguid) || sp.players.empty())
                                continue;
                            H.shadow[cidKey] = sp.players;
                            H.cachedMetaGuid = hguid;
                            kept = sp.players.size();
                            break;
                        }
                    }
                    x0::logf("vault.timeline act=shadow_clear why=no_nola_meta save=%s players=%zu kept=%zu",
                             sub8(hguid).c_str(), dropped, kept);
                    if (kept > 0)
                        x0::logf("vault.timeline act=shadow_restore why=saved_this_session save=%s players=%zu",
                                 sub8(hguid).c_str(), kept);
                }

                // Queue background pre-index of Data\<hguid>.sav so FastCDC deltas work immediately after load
                const std::wstring savPath = hostRoot + L"Data\\" + wide(hguid) + L".sav";
                std::lock_guard<std::mutex> lk(CDC.mu);
                CDC.preloadGuid = hguid;
                CDC.preloadSavPath = savPath;
                cdc_submit_work_locked();
            }
        }
    }
    rtl_mark_save();
    if (stash_on())
    {
        H.stash.isOpen = false;
        host_release_lock("host_on_load");
        std::string saved;
        bool hasSaved = false;
        if (metaLoaded)
        {
            if (metaStashPayload.rfind("S1", 0) == 0)
            {
                saved = std::move(metaStashPayload);
                hasSaved = true;
            }
        }
        H.stash.baselined = false;
        H.stash.closeCapUnknown = false;
        H.stash.lastCtr = 0;
        H.stash.hintShown = false;
        H.stash.unapplied.clear();
        if (hasSaved)
        {
            H.stash.payload = std::move(saved);
            ++H.stash.ver;
            H.stash.hostAppliedVer = 0;
            H.stash.hostBase = metaStashBase;
            x0::logf("stash.host_load ok=1 src=nola_meta save=%s ver=%llu items=%d base=%d", sub8(hguid).c_str(),
                     (unsigned long long)H.stash.ver, count_recs(H.stash.payload), metaStashBase ? 1 : 0);
        }
        else
        {
            H.stash.ver = 0;
            H.stash.hostAppliedVer = 0;
            H.stash.hostBase = false;
            H.stash.payload.clear();
        }
        for (int i = 0; i < x0::kMaxClients; ++i)
        {
            H.v[i].stClientVer = 0;
            H.v[i].stTx.reset();
            H.v[i].stRx.abort();
            H.v[i].stRxDoneVer = 0;
            H.v[i].stSeUntil = 0;
            H.v[i].scMode = 0;
            H.v[i].scSeq = 0;
            H.v[i].scCver = 0;
            H.v[i].scAt = 0;
        }
    }
}

// Unix (epoch seconds) write time of <hguid>.sav under the active coop store, 0 when it cannot be read.
double host_sav_file_time(const std::string &hguid)
{
    if (!tok_ok(hguid, 40))
        return 0.0;
    const std::wstring hostRoot = active_host_root();
    if (hostRoot.empty())
        return 0.0;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    const std::wstring path = hostRoot + L"Data\\" + wide(hguid) + L".sav";
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad))
        return 0.0;
    const uint64_t ft =
        (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) | fad.ftLastWriteTime.dwLowDateTime;
    if (ft <= kUnixEpochFiletime)
        return 0.0;
    return static_cast<double>(ft - kUnixEpochFiletime) / 1e7;
}

// The save watcher names whatever .sav the game just wrote. Anything whose write time predates the load that is
// now current was already on disk before it: an older timeline's file that must not re-point H.curGuid (that
// would fence every peer on a guid mismatch and drop their #VS uploads until the next load).
bool host_save_stale(const std::string &hguid, double fileWriteTime)
{
    if (!tok_ok(hguid, 40) || H.hostLoadFileTime <= 0.0)
        return false;
    if (fileWriteTime > 0.0)
    {
        // NTFS write times can land a few ms before the wall clock read that stamped the load, and a save that
        // completed in the same second as the load is still a genuine post-load file. Pre-load files are
        // seconds-to-minutes older, so a small slack separates the two cleanly.
        constexpr double kSaveMtimeSlackSec = 0.05;
        if (fileWriteTime + kSaveMtimeSlackSec >= H.hostLoadFileTime)
            return false;
        x0::logf("vault.host_save_skip reason=stale_mtime save=%s wrote_at=%.3f loaded_at=%.3f", sub8(hguid).c_str(),
                 fileWriteTime, H.hostLoadFileTime);
        return true;
    }
    if (!H.preLoadGuid.empty() && ieq_ascii(hguid, H.preLoadGuid))
    {
        x0::logf("vault.host_save_skip reason=preload_guid save=%s loaded_at=%.3f", sub8(hguid).c_str(),
                 H.hostLoadFileTime);
        return true;
    }
    return false;
}

void host_on_save(const std::string &hguid, double fileWriteTime)
{
    if (!x0::is_host() || !enabled())
        return;
    const double candFt = fileWriteTime > 0.0 ? fileWriteTime : host_sav_file_time(hguid);
    if (host_save_stale(hguid, candFt))
        return;
    H.curGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
    {
        std::lock_guard<std::mutex> lk(g_shadowMu);
        H.cachedCurGuid = H.curGuid;
        // A slot GUID is reused when the game overwrites a save: records kept for the older version are stale.
        saved_players_forget_locked(H.curGuid);
    }
    if (tok_ok(hguid, 40))
    {
        // The .sav has landed: stamp the envelope the enqueue wrote for it with the file's identity, and index the
        // file for FastCDC deltas (the enqueue carries no save bytes, so the index can only come from the disk).
        const std::wstring root = active_host_root();
        std::lock_guard<std::mutex> lk(CDC.mu);
        if (!root.empty())
        {
            CDC.preloadGuid = hguid;
            CDC.preloadSavPath = root + L"Data\\" + wide(hguid) + L".sav";
            cdc_submit_work_locked();
        }
        const std::string key = slot_key(hguid);
        auto it = CDC.slots.find(key);
        if (it != CDC.slots.end() && !it->second.stamped && it->second.env)
        {
            bool queued = false;
            for (const auto &sj : CDC.stampQueue)
                queued = queued || (sj.key == key && sj.enqSeq == it->second.enqSeq);
            if (!queued)
            {
                CDC.stampQueue.push_back({key, it->second.enqSeq});
                cdc_submit_work_locked();
            }
        }
    }
    int n = x0::hub() ? x0::views() : 1;
    if (n > x0::kMaxClients)
        n = x0::kMaxClients;
    int asked = 0;
    for (int vi = 0; vi < n; ++vi)
    {
        if (x0::peer(vi).state == x0::Peer::up && x0::peer(vi).live)
        {
            host_ask_view(vi, H.curGuid);
            ++asked;
        }
    }
    x0::logf("vault.host_save save=%s asked=%d", sub8(H.curGuid).c_str(), asked);
}

int client_loaded_kh()
{
    return x0::is_client() ? C.rKh : H.curKh;
}

uint64_t client_loaded_gen()
{
    return x0::is_client() ? C.rKhGen : 0;
}

void client_note_loaded_kh(int kh)
{
    if (!x0::is_client())
        return;
    const int clamped = kh < 0 ? -1 : kh;
    C.rKh = clamped;
    if (clamped >= 0)
        ++C.rKhGen;
}

void client_on_host_save_loaded(const std::string &hguid, int hs, int kh)
{
    if (!x0::is_client())
        return;
    client_note_loaded_kh(kh);
    modcap_invalidate();
    C.stash.ver = 0;
    C.stash.appliedVer = 0;
    C.stash.payload.clear();
    C.stash.unapplied.clear();
    C.stash.isOpen = false;
    C.stash.openSnap.clear();
    C.stash.liveSnap.clear();
    C.stash.rx.reset();
    C.stash.tx.reset();
    C.stash.txRetries = 0;
    C.stash.txPayload.clear();
    C.stash.claimSeq = 0;
    C.stash.ssHolder = -1;
    C.stash.ssVer = 0;
    C.stash.ssState = StashLock::Idle;
    C.stash.synced = false;
    C.stash.pullOn = true;
    C.stash.pullSeq = ++C.nextSeq;
    C.stash.pullKickAt = 0;
    if (stash_on())
        x0::logf("stash.pull act=arm why=host_save_load seq=%llu hs=%d kh=%d", (unsigned long long)C.stash.pullSeq, hs,
                 kh);
    if (!enabled())
    {
        if (C.hydrationBusy || C.rs != RState::none)
            client_finish_restore(false);
        return;
    }
    if (modsub_on())
        s2x_modsub::arm_client_load_guard();
    else
        s2x_modsub::disarm_client_load_guard();
    x0::Ref pw = local_pawn();
    C.oldPawn = pw ? pw.address() : 0;
    C.rGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
    C.rHs = hs;
    C.rs = RState::wait_pawn;
    C.hydrationBusy = true;
    C.rAt = x0::now();
    C.archiveAt = 0;
    // The previous restore's confirm/pause belong to the save being replaced.
    C.vsSyncSeq = 0;
    C.vsSyncUntil = 0;
    C.vsHoldGuid.clear();
    C.vsHoldUntil = 0;
    C.tx.reset();
    C.lastAckedGuid.clear();
    C.lastAckedHash64 = 0;
    C.txHash64 = 0;
    C.noopSeq = 0;
    C.noopUntil = 0;
    x0::logf("vault.restore act=arm save=%s hs=%d kh=%d old_pawn=0x%llx", sub8(C.rGuid).c_str(), hs, kh,
             (unsigned long long)C.oldPawn);
}

void client_push_now(const std::string &why)
{
    if (!x0::is_client() || !enabled())
        return;
    if (x0::peer().state != x0::Peer::up)
        return;
    C.vsForceUntil = x0::now() + 2.0;
    client_tick_vs(x0::now());
    client_start_upload(0, "latest", why.c_str());
}

bool client_upload_busy()
{
    return x0::is_client() &&
           ((enabled() && (C.tx.on || C.vsInvTx.on || C.vsModTx.on)) || (stash_on() && C.stash.tx.on));
}

bool client_restore_pending()
{
    return x0::is_client() && enabled() && C.rs != RState::none;
}

bool client_hydration_busy()
{
    return x0::is_client() && enabled() && C.hydrationBusy;
}

bool restore_suppress_active()
{
    if (!x0::is_client() || !enabled())
        return false;
    // Covers the whole restore state machine plus a short settle window after vault.restore ok=1: items recreated
    // there are re-materialisations of possessions, not new pickups.
    return C.rs != RState::none || x0::now() < C.restoreQuietUntil;
}

std::string host_env_player_mods(const std::string &hguid, const std::string &ckey)
{
    if (!x0::is_host() || ckey.empty())
        return {};
    const meta::EnvEnvelope env = host_snapshot_envelope(hguid, nullptr);
    auto it = env.players.find(ckey);
    return it == env.players.end() ? std::string() : it->second.player_mod_blobs;
}

bool host_env_player_snapshot(const std::string &hguid, const std::string &ckey, int64_t &moneyOut, int &firstKhOut,
                              int &latestKhOut)
{
    moneyOut = 0;
    firstKhOut = -1;
    latestKhOut = -1;
    if (!x0::is_host() || ckey.empty())
        return false;
    const meta::EnvEnvelope env = host_snapshot_envelope(hguid, nullptr);
    auto it = env.players.find(ckey);
    if (it == env.players.end())
        return false;
    moneyOut = it->second.money;
    firstKhOut = it->second.first_kh;
    latestKhOut = it->second.latest_kh;
    return true;
}

void host_on_slm_enqueue(const uint8_t *saveDesc, const void *completionDelegate, bool shutDown, bool onGameThread,
                         bool (*readGuid)(const uint8_t *saveDesc, char guid33[33]))
{
    // completionDelegate is the write's completion delegate, not save bytes (the enqueue carries none): the
    // envelope is written from the host's own state and the disk CDC index is built from the .sav afterwards.
    (void)completionDelegate;
    if (shutDown)
        return;
    if (!onGameThread)
    {
        x0::log_everyf(x0::LogLevel::Warn, "vault.enqueue_skip.not_gt", 30.0, "vault.enqueue_skip why=not_game_thread");
        return;
    }
    if (!x0::is_host())
    {
        x0::log_everyf(x0::LogLevel::Debug, "vault.enqueue_skip.not_host", 60.0, "vault.enqueue_skip why=not_host");
        return;
    }
    if (!saveDesc || !readGuid)
    {
        x0::log_everyf(x0::LogLevel::Warn, "vault.enqueue_skip.no_desc", 30.0, "vault.enqueue_skip why=no_descriptor");
        return;
    }
    char guid33[33] = {};
    if (!readGuid(saveDesc, guid33))
    {
        x0::log_everyf(x0::LogLevel::Warn, "vault.enqueue_skip.guid_read", 30.0,
                       "vault.enqueue_skip why=guid_read_fail");
        return;
    }
    host_on_enqueue_save(guid33, nullptr, 0);
    const std::wstring dgRoot = active_host_root();
    s2m_damage_on_save_enqueue(guid33, dgRoot.empty() ? nullptr : (dgRoot + L"NolaMeta\\").c_str());
}

void host_on_enqueue_save(const std::string &hguid, const void *rawBytes, size_t rawLen)
{
    const auto enqT0 = std::chrono::steady_clock::now();
    if (!x0::is_host())
    {
        x0::log_everyf(x0::LogLevel::Debug, "vault.enqueue_skip.not_host", 60.0, "vault.enqueue_skip why=not_host");
        return;
    }
    swap_note_save();
    if (!tok_ok(hguid, 40))
    {
        x0::log_everyf(x0::LogLevel::Warn, "vault.enqueue_skip.bad_token", 30.0,
                       "vault.enqueue_skip why=bad_token len=%zu", hguid.size());
        return;
    }
    std::wstring hostRoot;
    const bool activeHostStore = is_active_host_store(&hostRoot);
    if (hostRoot.empty())
    {
        x0::log_everyf(x0::LogLevel::Warn, "vault.enqueue_skip.no_host_root", 30.0,
                       "vault.enqueue_skip why=no_host_root save=%s", sub8(hguid).c_str());
        return;
    }
    if (!enabled())
    {
        // This save is not getting an envelope, and the slot may hold one from an older save that the next load
        // would trust: drop it.
        CdcState::PendingMetaWrite del;
        {
            std::lock_guard<std::mutex> lk(CDC.mu);
            del = cdc_new_slot_op_locked(hguid, hostRoot, activeHostStore, "disabled");
            CDC.metaWrites.push_back(std::move(del));
            cdc_submit_work_locked();
        }
        x0::log_everyf(x0::LogLevel::Info, "vault.enqueue_skip.disabled", 30.0,
                       "vault.enqueue_skip why=disabled save=%s", sub8(hguid).c_str());
        return;
    }

    H.curGuid = hguid;
    auto [curPak, curMan] = extract_mod_sig_and_manifest();
    const std::string &hkey = client_key();
    meta::EnvPlayer hostP;
    std::string v1;
    int wn = 0, pn = 0;
    long long mon = 0;
    uint64_t ih = 0, mh = 0;
    const bool hasHost = capture_env_player(hkey, true, hostP, v1, wn, pn, mon, ih, mh, true);

    meta::EnvWorld worldSnap;
    stash_fill_world(worldSnap, false);
    import_legacy_world_readonly(worldSnap);
    worldSnap.dobj_broken = s2m::world_export_dobj_broken();
    worldSnap.world_mod_kv = s2x_modbus::export_world_kv();
    // H.curKh can still be the previous save's value here (n7 kh settles after the enqueue); the quest_log just
    // read is the authoritative event count for this .sav.
    const int logKh = worldSnap.quest_log.empty() ? -1 : count_quest_events(worldSnap.quest_log);
    const int saveKh = logKh >= 0 ? logKh : H.curKh;
    {
        std::lock_guard<std::mutex> lk(g_shadowMu);
        H.cachedCurGuid = H.curGuid;
        H.cachedCurCid = H.curCid;
        H.cachedCurKh = saveKh;
        H.cachedSaveKh = saveKh;
        H.cachedPakSig = curPak;
        H.cachedModManifest = curMan;
        H.cachedHostCkey = hkey;
        // The .nola_meta being written below belongs to this .sav, so its shadow is exact for this hguid.
        H.cachedMetaGuid = hguid;
        if (hasHost)
            H.cachedHostPlayer = hostP;
        H.cachedHostSnapAt = x0::now();
        H.curWorld = worldSnap;
    }

    meta::EnvEnvelope env = host_snapshot_envelope(hguid, hasHost ? &hostP : nullptr);
    env.world = std::move(worldSnap);
    const size_t playerCount = env.players.size();

    const bool hasRaw = rawBytes && rawLen >= 16 && rawLen <= 256u * 1024u * 1024u;
    CdcState::PendingIndex idxJob;
    if (hasRaw)
    {
        idxJob.hguid = hguid;
        const auto *p = reinterpret_cast<const uint8_t *>(rawBytes);
        idxJob.raw.assign(p, p + rawLen);
    }

    uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        CdcState::PendingMetaWrite mw = cdc_new_slot_op_locked(hguid, hostRoot, activeHostStore, nullptr);
        seq = mw.enqSeq;
        env.header.enq_seq = mw.enqSeq;
        mw.env = std::make_shared<const meta::EnvEnvelope>(std::move(env));
        CdcState::MetaSlot &slot = CDC.slots[mw.key];
        slot.enqueueUnixMs = mw.env->header.unix_ms;
        slot.env = mw.env;
        cdc_trim_slot_envs_locked();
        CDC.metaWrites.push_back(std::move(mw));
        if (hasRaw)
            CDC.indexQueue.push_back(std::move(idxJob));
        cdc_submit_work_locked();
    }
    // The capture, ledger reads and envelope build run inside the game's own enqueue call: report the hitch.
    const double enqMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - enqT0).count();
    x0::logf("vault.enqueue_save save=%s seq=%llu players=%zu raw_b=%zu store_gc=%d ms=%.1f", sub8(hguid).c_str(),
             (unsigned long long)seq, playerCount, rawLen, activeHostStore ? 1 : 0, enqMs);
}

std::string client_cdc_base_hguid()
{
    std::lock_guard<std::mutex> lk(g_cdcClientMu);
    if (!g_cdcClientRaw.empty())
    {
        if (g_cdcClientHguid.empty())
            g_cdcClientHguid = nola::cdc::content_id(g_cdcClientRaw);
        return g_cdcClientHguid;
    }
    const std::wstring &bdir = x0::bridge_dir();
    if (bdir.empty())
        return {};
    // The base key is a digest of the raw bytes, so a cache written by a build that stored the slot GUID heals on
    // this first read (and a matching slot GUID with different contents can never masquerade as this base).
    std::vector<uint8_t> raw;
    if (read_binary_all(bdir + L"wp_raw_cache.bin", raw) && raw.size() >= 16)
    {
        g_cdcClientHguid = nola::cdc::content_id(raw);
        g_cdcClientRaw = std::move(raw);
        return g_cdcClientHguid;
    }
    return {};
}

bool client_prefetched_spawn_input(const std::string &hguid, bool &sameCampaignOut, bool &hasClientPosOut,
                                   double clientPosOut[3])
{
    sameCampaignOut = false;
    hasClientPosOut = false;
    clientPosOut[0] = clientPosOut[1] = clientPosOut[2] = 0.0;
    if (!C.prefetchedEnv.has_value())
        return false;
    if (!hguid.empty() && hguid != "latest" && !ieq_ascii(C.prefetchedEnv->header.hguid, hguid))
        return false;
    const std::string &ckey = client_key();
    auto pit = C.prefetchedEnv->players.find(ckey);
    sameCampaignOut = !C.prefetchedEnv->header.cid.empty() || pit != C.prefetchedEnv->players.end();
    if (pit != C.prefetchedEnv->players.end() && (pit->second.x != 0.0 || pit->second.y != 0.0 || pit->second.z != 0.0))
    {
        hasClientPosOut = true;
        clientPosOut[0] = pit->second.x;
        clientPosOut[1] = pit->second.y;
        clientPosOut[2] = pit->second.z;
    }
    return true;
}

bool own_quick_for_load(std::array<std::string, 4> &out)
{
    const std::string peer = x0::peer().id;
    const char *src = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_qw.mu);
        if (g_qw.known && g_qw.peerId == peer)
        {
            out = g_qw.quick;
            src = "own";
        }
        else if (g_qw.envKnown)
        {
            out = g_qw.envQuick;
            src = "record";
        }
    }
    if (!src)
        return false;
    x0::logf("vault.quick act=serve src=%s set=%zu", src, quick_set_count(out));
    return true;
}

#ifdef S2M_VAULT_TEST
void vault_test_set_quick_reader(bool (*fn)(const std::string &raw, std::array<std::string, 4> &out))
{
    g_quickReaderHook = fn;
}
#endif

bool client_take_raw_world(std::string_view pkg, std::string &hguidOut, std::string &cidOut, int &hsOut, int &khOut,
                           std::string &apOut, bool &hasPosOut, double hostPosOut[3], std::string &outRaw,
                           std::string &err)
{
    hguidOut.clear();
    cidOut.clear();
    apOut.clear();
    outRaw.clear();
    err.clear();
    hsOut = 0;
    khOut = 0;
    hasPosOut = false;
    hostPosOut[0] = hostPosOut[1] = hostPosOut[2] = 0.0;

    if (pkg.size() < 9 || pkg.substr(0, 9) != "NOLA_CDC1")
    {
        err = "not NOLA_CDC1";
        return false;
    }
    std::span<const uint8_t> frame(reinterpret_cast<const uint8_t *>(pkg.data() + 9), pkg.size() - 9);
    std::span<const uint8_t> body;
    if (!::nola::tlv::unpack_frame(frame, body, nullptr, &err))
        return false;

    std::span<const uint8_t> deltaSpan;
    std::span<const uint8_t> envSpan;
    ::nola::tlv::Reader r(body);
    uint16_t tag = 0;
    std::span<const uint8_t> val;
    uint8_t hasPosU8 = 0;
    while (r.next(tag, val))
    {
        switch (tag)
        {
        case meta::kPkgHguid:
            hguidOut.assign(::nola::tlv::Reader::as_str(val));
            break;
        case meta::kPkgCid:
            cidOut.assign(::nola::tlv::Reader::as_str(val));
            break;
        case meta::kPkgKh:
            (void)::nola::tlv::Reader::as_i32(val, khOut);
            break;
        case meta::kPkgHs:
            (void)::nola::tlv::Reader::as_i32(val, hsOut);
            break;
        case meta::kPkgHasHostPos:
            (void)::nola::tlv::Reader::as_u8(val, hasPosU8);
            hasPosOut = hasPosU8 != 0;
            break;
        case meta::kPkgHostPosX:
            (void)::nola::tlv::Reader::as_f64(val, hostPosOut[0]);
            break;
        case meta::kPkgHostPosY:
            (void)::nola::tlv::Reader::as_f64(val, hostPosOut[1]);
            break;
        case meta::kPkgHostPosZ:
            (void)::nola::tlv::Reader::as_f64(val, hostPosOut[2]);
            break;
        case meta::kPkgDeltas:
            deltaSpan = val;
            break;
        case meta::kPkgEnv:
            envSpan = val;
            break;
        default:
            break;
        }
    }
    if (!r.eof() || deltaSpan.empty() || !s2m_oodle::ready(err))
    {
        if (err.empty())
            err = "bad_cdc_pkg";
        return false;
    }

    auto oc = s2m_oodle::codec();
    nola::cdc::Codec cdcCodec{oc.enc, oc.dec};
    std::vector<uint8_t> outVec;
    std::string wantCid;
    size_t baseSz = 0;
    std::string baseCid;
    bool decoded = false;
    nola::cdc::DecodeStats cdcSt;
    {
        std::lock_guard<std::mutex> lk(g_cdcClientMu);
        if (!g_cdcClientRaw.empty() && g_cdcClientHguid.empty())
            g_cdcClientHguid = nola::cdc::content_id(g_cdcClientRaw);
        baseSz = g_cdcClientRaw.size();
        baseCid = g_cdcClientHguid;
        decoded = nola::cdc::decode_delta(deltaSpan, g_cdcClientRaw, g_cdcClientHguid, &cdcCodec, outVec, &err,
                                          &wantCid, &cdcSt);
        if (decoded)
        {
            g_cdcClientHguid = nola::cdc::content_id(outVec);
            g_cdcClientRaw = outVec;
        }
        else
        {
            g_cdcClientHguid.clear();
            g_cdcClientRaw.clear();
        }
    }
    if (!decoded)
    {
        // The cached base cannot reconstruct this package (an overwritten slot, a truncated cache, or a corrupt
        // one). Drop it in RAM and on disk so the next join starts from a clean full copy instead of repeating
        // the same failure forever.
        const std::wstring &bdir = x0::bridge_dir();
        if (!bdir.empty())
        {
            (void)DeleteFileW((bdir + L"wp_raw_cache.hguid").c_str());
            (void)DeleteFileW((bdir + L"wp_raw_cache.bin").c_str());
        }
        if (err.empty())
            err = "decode_failed";
        x0::logf(x0::LogLevel::Warn,
                 "vault.cdc_recv ok=0 err=%s base_sz=%zu base_cid=%s want_cid=%s delta_sz=%zu out_sz=0 act=purge_cache",
                 lf_q(err).c_str(), baseSz, lf_q(baseCid.empty() ? std::string("-") : baseCid).c_str(),
                 lf_q(wantCid.empty() ? std::string("-") : wantCid).c_str(), deltaSpan.size());
        return false;
    }
    outRaw.assign(reinterpret_cast<const char *>(outVec.data()), outVec.size());

    std::string questLog;
    bool envImported = false;
    if (!envSpan.empty())
    {
        if (auto dec = meta::decode_envelope_expected(envSpan); dec)
        {
            meta::EnvEnvelope env = std::move(*dec);
            questLog = env.world.quest_log;
            (void)s2x_modbus::import_world_kv(env.world.world_mod_kv);
            auto pit = env.players.find(client_key());
            (void)s2x_modbus::import_player_kv(-1, pit != env.players.end() ? pit->second.player_mod_kv
                                                                            : std::string_view{});
            {
                std::lock_guard<std::mutex> lk(g_qw.mu);
                g_qw.envKnown = pit != env.players.end() && pit->second.quick_known;
                g_qw.envQuick = g_qw.envKnown ? pit->second.quick : std::array<std::string, 4>{};
            }
            C.prefetchedEnv = std::move(env);
            envImported = true;
        }
    }
    if (!envImported)
    {
        (void)s2x_modbus::import_world_kv({});
        (void)s2x_modbus::import_player_kv(-1, {});
    }

    // Same ap as legacy NOLA_WPKG (Host build_ap): per-event counts for the first kh log lines, so the Client's
    // client_applied.txt tells s2m_quest those events are already in the splice and catchup does not replay them.
    int haveEv = 0;
    apOut = s2m_wpkg::build_ap(questLog, khOut, cidOut, haveEv);
    if (haveEv < khOut)
        x0::logf(x0::LogLevel::Warn, "vault.cdc_recv ap_short have=%d kh=%d", haveEv, khOut);

    const std::wstring &bdir = x0::bridge_dir();
    if (!bdir.empty() && tok_ok(hguidOut, 40))
    {
        (void)x0::write_text(bdir + L"wp_raw_cache.hguid", hguidOut + "\n", true);
        (void)write_binary_atomic(bdir + L"wp_raw_cache.bin", outVec);
    }
    x0::logf("vault.cdc_recv ok=1 save=%s base_sz=%zu base_cid=%s want_cid=%s delta_sz=%zu out_sz=%zu wire_b=%zu "
             "raw_b=%zu chunks=%u hits=%u lit_b=%llu base_hit=%d has_env=%d act=apply",
             sub8(hguidOut).c_str(), baseSz, lf_q(baseCid.empty() ? std::string("-") : baseCid).c_str(),
             lf_q(wantCid.empty() ? std::string("-") : wantCid).c_str(), deltaSpan.size(), outVec.size(), pkg.size(),
             outRaw.size(), cdcSt.chunks, cdcSt.hits, (unsigned long long)cdcSt.litBytes, cdcSt.baseHit ? 1 : 0,
             C.prefetchedEnv.has_value() ? 1 : 0);
    return true;
}

void cloud_restore_on_boot()
{
    if (!x0::is_host())
        return;
    std::wstring mdir = resolve_mirror_dir();
    const std::wstring &bdir = x0::bridge_dir();
    if (mdir.empty() || bdir.empty())
        return;
    {
        std::lock_guard<std::mutex> lk(CM.mu);
        if (CM.restoreDone && CM.lastMirrorDir == mdir)
            return;
        CM.restoreDone = true;
        CM.lastMirrorDir = mdir;
    }
    cloud::RestoreReport rep = CM.restore(std::filesystem::path(bdir), std::filesystem::path(mdir));
    for (const auto &f : rep.restoredFiles)
        x0::logf("vault.cloud_restore file=%s", f.c_str());
    if (rep.failed > 0)
        x0::logf(x0::LogLevel::Warn, "vault.cloud_restore ok=0 restored=%d failed=%d", rep.restored, rep.failed);
}

void cloud_mirror_file_async(const std::wstring &localRel)
{
    cloud_enqueue(localRel);
}
} // namespace s2m_vault

extern "C" void s2m_vault_cloud_mirror_file(const char *rel)
{
    if (!rel || !*rel)
        return;
    s2m_vault::cloud_mirror_file_async(nola::utf::u2w(rel));
}

extern "C" void s2m_vault_cloud_ensure_restored()
{
    s2m_vault::cloud_restore_on_boot();
}
