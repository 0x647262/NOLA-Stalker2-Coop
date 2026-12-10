#include "s2m_vault.h"
#include "nola_fastcdc.h"
#include "s2m_csave_logic.h"
#include "s2m_lock.h"
#include "s2m_oodle.h"
#include "s2m_quest.h"
#include "s2m_save.h"
#include "s2m_text.h"
#include "s2m_vault_meta.h"
#include "s2m_wpkg.h"
#include "s2n_save_api.h"
#include "s2r_x0.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_hot.h"
#include "s2x_hot_reg.h"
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
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

extern "C" int s2m_load_begins(char *guid33);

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
constexpr double kLockHbTimeout = 5.0;
constexpr double kLockCommitTimeout = 25.0;
constexpr double kPeriodicGap = 30.0;
constexpr size_t kMaxKeepFiles = 60;

x0::Flag F_on("hostinvsave");
x0::Flag F_stash("sharedstash");
x0::Flag F_modsub("vaultmodsub");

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
    double at = 0;
    double kickAt = 0;

    void start(uint64_t newId, std::vector<std::string> c, double now)
    {
        on = true;
        id = newId;
        chunks = std::move(c);
        idx = 0;
        at = now;
        kickAt = now;
    }

    void start_empty(uint64_t newId, double now)
    {
        on = true;
        id = newId;
        chunks.clear();
        idx = 0;
        at = now;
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
        return on && (now - at > limit);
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
    struct InFlightEntry
    {
        uint64_t gen = 0;
        bool remove = false;
        std::optional<std::string> bytes;
    };
    PTP_WORK work = nullptr;
    bool restoreDone = false;
    bool localPrunePending = false;
    uint64_t nextGen = 1;
    std::wstring lastMirrorDir;
    std::unordered_map<std::wstring, InFlightEntry> inFlight;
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

bool write_binary_atomic(const std::filesystem::path &dst, std::span<const uint8_t> bytes)
{
    if (dst.empty())
        return false;
    std::error_code ec;
    if (!dst.parent_path().empty())
        std::filesystem::create_directories(dst.parent_path(), ec);
    std::filesystem::path tmp = dst;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        if (!bytes.empty())
            out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out)
        {
            out.close();
            DeleteFileW(tmp.c_str());
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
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

size_t run_nola_meta_gc(const std::wstring &hostRoot, bool isHostStore)
{
    if (!isHostStore || x0::fi("coopsaves", 1) == 0 || hostRoot.empty())
        return 0;
    const std::wstring dataDir = hostRoot + L"Data\\";
    const std::wstring metaDir = hostRoot + L"NolaMeta\\";

    std::unordered_set<std::string> dataHguids;
    WIN32_FIND_DATAW fd{};
    HANDLE hData = FindFirstFileW((dataDir + L"*.sav").c_str(), &fd);
    if (hData == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring fn = fd.cFileName;
        if (fn.size() <= 4)
            continue;
        std::string stem = nola::utf::w2u(std::wstring_view(fn).substr(0, fn.size() - 4));
        if (tok_ok(stem, 40))
            dataHguids.insert(upper_hex32(stem));
    } while (FindNextFileW(hData, &fd));
    FindClose(hData);
    if (dataHguids.empty())
        return 0;

    std::vector<meta::MetaGcEntry> entries;
    std::unordered_map<std::string, std::wstring> pathByKey;
    HANDLE hMeta = FindFirstFileW((metaDir + L"nola_*.sav").c_str(), &fd);
    if (hMeta == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring fn = fd.cFileName;
        if (fn.size() <= 9) // "nola_" + ".sav"
            continue;
        std::string stem = nola::utf::w2u(std::wstring_view(fn).substr(5, fn.size() - 9));
        if (!tok_ok(stem, 40))
            continue;
        std::string key = upper_hex32(stem);
        ULONGLONG mt = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        entries.push_back({key, mt});
        pathByKey[key] = metaDir + fn;
    } while (FindNextFileW(hMeta, &fd));
    FindClose(hMeta);

    auto dels = meta::select_nola_meta_gc_deletes(true, 1, dataHguids, entries, 5);
    size_t deleted = 0;
    for (const std::string &k : dels)
    {
        auto it = pathByKey.find(k);
        if (it != pathByKey.end() && DeleteFileW(it->second.c_str()))
            ++deleted;
    }
    if (deleted > 0)
        x0::logf("vault.meta_gc deleted=%zu data_sav=%zu meta_sav=%zu", deleted, dataHguids.size(), entries.size());
    return deleted;
}

struct CdcState
{
    struct PendingMetaWrite
    {
        std::wstring path;
        std::vector<uint8_t> bytes;
        std::wstring hostRootForGc;
        bool isHostStoreForGc = false;
    };
    struct PendingIndex
    {
        std::string hguid;
        std::vector<uint8_t> raw;
    };

    std::mutex mu;
    PTP_WORK work = nullptr;
    std::atomic<bool> accepting{false};
    std::vector<PendingMetaWrite> metaWrites;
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
        if (it->hguid == idx.hguid)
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

void cdc_drain_pending()
{
    for (;;)
    {
        std::vector<CdcState::PendingMetaWrite> writes;
        std::vector<CdcState::PendingIndex> idxJobs;
        std::string loadGuid;
        std::wstring loadPath;
        {
            std::lock_guard<std::mutex> lk(CDC.mu);
            if (CDC.metaWrites.empty() && CDC.indexQueue.empty() && CDC.preloadGuid.empty())
                break;
            writes.swap(CDC.metaWrites);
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
        for (const auto &w : writes)
        {
            if (write_binary_atomic(w.path, w.bytes))
                (void)run_nola_meta_gc(w.hostRootForGc, w.isHostStoreForGc);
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
            if (read_binary_all(loadPath, rawDisk) && !rawDisk.empty())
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
    cdc_drain_pending();
}

void cdc_submit_work_locked()
{
    if (!CDC.accepting.load(std::memory_order_acquire))
        return;
    if (!CDC.work)
        CDC.work = CreateThreadpoolWork(&cdc_work_cb, nullptr, nullptr);
    if (CDC.work)
        SubmitThreadpoolWork(CDC.work);
}

size_t prune_vault_disk(const std::wstring &vaultDir, std::unordered_map<std::wstring, cloud::PendingOp> &batch,
                        bool &doPrune)
{
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((vaultDir + L"*.txt").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    std::vector<std::pair<ULONGLONG, std::wstring>> files;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring nm = fd.cFileName;
        if ((nm.size() >= 7 && cloud::same_ci(std::wstring_view(nm).substr(0, 7), L"latest_")) ||
            (nm.size() >= 5 && cloud::same_ci(std::wstring_view(nm).substr(0, 5), L"meta_")) ||
            cloud::same_ci(nm, L"shared_stash.txt"))
            continue;
        ULONGLONG mt = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        files.push_back({mt, nm});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (files.size() <= kMaxKeepFiles + 20)
        return 0;
    std::sort(files.begin(), files.end(), [](const auto &a, const auto &b) {
        if (a.first != b.first)
            return a.first > b.first;
        return a.second > b.second;
    });
    size_t pruned = 0;
    for (size_t i = kMaxKeepFiles; i < files.size(); ++i)
    {
        const std::wstring rel = L"vault\\" + files[i].second;
        uint64_t tombGen = 0;
        {
            std::lock_guard<std::mutex> lk(CM.mu);
            if (CM.pending.count(rel) > 0 || CM.inFlight.count(rel) > 0)
                continue;
            tombGen = CM.nextGen++;
            CM.inFlight[rel] = CloudMirrorState::InFlightEntry{tombGen, true, std::nullopt};
        }
        const BOOL delOk = DeleteFileW((vaultDir + files[i].second).c_str());
        const DWORD delErr = delOk ? 0 : GetLastError();
        {
            std::lock_guard<std::mutex> lk(CM.mu);
            auto it = CM.inFlight.find(rel);
            if (it != CM.inFlight.end() && it->second.gen == tombGen)
                CM.inFlight.erase(it);
        }
        if (delOk || delErr == ERROR_FILE_NOT_FOUND)
        {
            ++pruned;
            if (batch.find(rel) == batch.end())
            {
                cloud::PendingOp rmOp;
                rmOp.remove = true;
                batch[rel] = std::move(rmOp);
            }
            doPrune = true;
        }
    }
    return pruned;
}

size_t cloud_drain_pending()
{
    size_t batches = 0;
    for (;;)
    {
        std::unordered_map<std::wstring, cloud::PendingOp> batch;
        bool doPrune = false;
        bool doLocalPrune = false;
        {
            std::lock_guard<std::mutex> lk(CM.mu);
            if (CM.pending.empty() && !CM.prunePending && !CM.localPrunePending)
                break;
            batch.swap(CM.pending);
            doPrune = CM.prunePending;
            CM.prunePending = false;
            doLocalPrune = CM.localPrunePending;
            CM.localPrunePending = false;
            nola::threads::stats().vault_q.store(0, std::memory_order_relaxed);
        }
        std::wstring bdir = x0::bridge_dir();
        std::wstring mdir = resolve_mirror_dir();
        if (bdir.empty())
        {
            std::lock_guard<std::mutex> lk(CM.mu);
            for (const auto &kv : batch)
            {
                if (kv.second.gen != 0)
                {
                    auto it = CM.inFlight.find(kv.first);
                    if (it != CM.inFlight.end() && it->second.gen == kv.second.gen)
                        CM.inFlight.erase(it);
                }
            }
            continue;
        }

        double minEnq = 0.0;
        for (const auto &kv : batch)
        {
            if (kv.second.enqueuedAt > 0.0 && (minEnq == 0.0 || kv.second.enqueuedAt < minEnq))
                minEnq = kv.second.enqueuedAt;
        }
        const double qWaitMs = minEnq > 0.0 ? std::max(0.0, (x0::now() - minEnq) * 1000.0) : 0.0;

        const auto t0 = std::chrono::steady_clock::now();
        std::filesystem::path bpath(bdir);
        size_t localOk = 0;
        size_t localFail = 0;
        size_t prunedLocal = 0;
        cloud::BatchStats mirrorStats;

        {
            std::lock_guard<std::mutex> ioLk(CM.ioMu);
            CreateDirectoryW((bpath / L"vault").c_str(), nullptr);

            // Step 1: Execute local writes & tombstoned deletes even when mdir is empty.
            for (auto &kv : batch)
            {
                if (kv.second.remove)
                {
                    bool shouldDelete = true;
                    if (kv.second.gen != 0)
                    {
                        std::lock_guard<std::mutex> lk(CM.mu);
                        auto it = CM.inFlight.find(kv.first);
                        if (it != CM.inFlight.end() && it->second.gen != kv.second.gen)
                            shouldDelete = false;
                    }
                    if (shouldDelete)
                        DeleteFileW((bpath / kv.first).c_str());
                    if (kv.second.gen != 0)
                    {
                        std::lock_guard<std::mutex> lk(CM.mu);
                        auto it = CM.inFlight.find(kv.first);
                        if (it != CM.inFlight.end() && it->second.gen == kv.second.gen)
                            CM.inFlight.erase(it);
                    }
                    continue;
                }
                if (kv.second.writeLocal && kv.second.bytes.has_value())
                {
                    const std::filesystem::path dst = bpath / kv.first;
                    if (x0::write_text(dst.wstring(), *kv.second.bytes, true))
                    {
                        ++localOk;
                        nola::threads::stats().vault_writes.fetch_add(1, std::memory_order_relaxed);
                        std::error_code ec;
                        auto mt = std::filesystem::last_write_time(dst, ec);
                        if (!ec)
                            kv.second.mtime = mt;
                    }
                    else
                    {
                        ++localFail;
                    }
                    if (kv.second.gen != 0)
                    {
                        std::lock_guard<std::mutex> lk(CM.mu);
                        auto it = CM.inFlight.find(kv.first);
                        if (it != CM.inFlight.end() && it->second.gen == kv.second.gen)
                            CM.inFlight.erase(it);
                    }
                }
            }

            // Step 2: Run local vault pruning on worker thread even when mdir is empty.
            if (doLocalPrune)
                prunedLocal = prune_vault_disk((bpath / L"vault").wstring() + L"\\", batch, doPrune);

            // Step 3: Mirror to NolaMeta\*.sav only when cloud mirror dir is configured.
            if (!mdir.empty())
                mirrorStats =
                    cloud::apply_batch_stats(bpath, std::filesystem::path(mdir), batch, doPrune, kMaxKeepFiles);
        }

        const auto t1 = std::chrono::steady_clock::now();
        const uint64_t ioUs =
            static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
        nola::threads::atomic_max(nola::threads::stats().vault_max_us, ioUs);
        const double ioMs = static_cast<double>(ioUs) / 1000.0;
        const size_t totalFail = localFail + mirrorStats.fail;
        const size_t totalPruned = prunedLocal > 0 ? prunedLocal : mirrorStats.pruned;
        if (totalFail > 0)
        {
            x0::logf(x0::LogLevel::Warn,
                     "vault.io_slow files=%zu local_ok=%zu mirror_ok=%zu fail=%zu pruned=%zu q_wait_ms=%.1f "
                     "io_ms=%.1f",
                     batch.size(), localOk, mirrorStats.ok, totalFail, totalPruned, qWaitMs, ioMs);
        }
        else if (ioMs > 25.0)
        {
            x0::log_everyf(x0::LogLevel::Warn, "vault.io_slow", 5.0,
                           "vault.io_slow files=%zu local_ok=%zu mirror_ok=%zu fail=%zu pruned=%zu q_wait_ms=%.1f "
                           "io_ms=%.1f",
                           batch.size(), localOk, mirrorStats.ok, totalFail, totalPruned, qWaitMs, ioMs);
        }
        else
        {
            NOLA_LOG_DEBUG("vault.io_batch files=%zu local_ok=%zu mirror_ok=%zu fail=%zu pruned=%zu q_wait_ms=%.1f "
                           "io_ms=%.1f",
                           batch.size(), localOk, mirrorStats.ok, totalFail, totalPruned, qWaitMs, ioMs);
        }
        ++batches;
    }
    return batches;
}

VOID CALLBACK cloud_work_cb(PTP_CALLBACK_INSTANCE, PVOID, PTP_WORK)
{
    cloud_drain_pending();
}

void cloud_init_worker()
{
    {
        std::lock_guard<std::mutex> lk(CM.mu);
        CM.accepting.store(true, std::memory_order_release);
        if (!CM.work)
            CM.work = CreateThreadpoolWork(&cloud_work_cb, nullptr, nullptr);
    }
    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        CDC.accepting.store(true, std::memory_order_release);
        if (!CDC.work)
            CDC.work = CreateThreadpoolWork(&cdc_work_cb, nullptr, nullptr);
    }
}

void cloud_shutdown_worker()
{
    s2r::x0_set_sx_ram_builder(nullptr);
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
    }
    const size_t drained = cloud_drain_pending();
    cdc_drain_pending();
    const double elapsedMs =
        static_cast<double>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count()) /
        1000.0;
    x0::logf("vault.io_shutdown drained=%zu elapsed_ms=%.1f", drained, elapsedMs);
}

void cloud_enqueue(const std::wstring &localRel, std::optional<std::string> bytes)
{
    if (!x0::is_host() || localRel.empty() || !CM.accepting.load(std::memory_order_acquire))
        return;
    std::wstring rel = norm_rel(localRel);
    std::wstring savName;
    if (!cloud::local_to_mirror_name(rel, savName))
        return;
    cloud::PendingOp op;
    op.enqueuedAt = x0::now();
    op.bytes = std::move(bytes);
    if (op.bytes.has_value())
    {
        std::wstring bdir = x0::bridge_dir();
        if (!bdir.empty())
        {
            std::error_code ec;
            auto mt = std::filesystem::last_write_time(std::filesystem::path(bdir) / rel, ec);
            if (!ec)
                op.mtime = mt;
        }
    }
    std::lock_guard<std::mutex> lk(CM.mu);
    if (!CM.accepting.load(std::memory_order_acquire))
        return;
    auto it = CM.pending.find(rel);
    if (it != CM.pending.end() && (it->second.writeLocal || it->second.remove))
    {
        // Never let mirror-only ops overwrite a pending local write/delete or clear its payload.
        if (!it->second.mtime.has_value() && op.mtime.has_value())
            it->second.mtime = op.mtime;
    }
    else
    {
        CM.pending[rel] = std::move(op);
    }
    const uint32_t q = static_cast<uint32_t>(CM.pending.size());
    nola::threads::stats().vault_q.store(q, std::memory_order_relaxed);
    nola::threads::atomic_max(nola::threads::stats().vault_hwm, q);
    if (!CM.work)
        CM.work = CreateThreadpoolWork(&cloud_work_cb, nullptr, nullptr);
    if (CM.work)
        SubmitThreadpoolWork(CM.work);
}

void cloud_enqueue_prune(const std::vector<std::wstring> &removedRels)
{
    if (!x0::is_host() || !CM.accepting.load(std::memory_order_acquire))
        return;
    std::lock_guard<std::mutex> lk(CM.mu);
    if (!CM.accepting.load(std::memory_order_acquire))
        return;
    const double nowT = x0::now();
    for (const auto &rawRel : removedRels)
    {
        std::wstring rel = norm_rel(rawRel);
        std::wstring savName;
        if (!cloud::local_to_mirror_name(rel, savName))
            continue;
        const uint64_t g = CM.nextGen++;
        cloud::PendingOp op;
        op.remove = true;
        op.gen = g;
        op.enqueuedAt = nowT;
        CM.pending[rel] = std::move(op);
        CM.inFlight[rel] = CloudMirrorState::InFlightEntry{g, true, std::nullopt};
    }
    CM.prunePending = true;
    const uint32_t q = static_cast<uint32_t>(CM.pending.size());
    nola::threads::stats().vault_q.store(q, std::memory_order_relaxed);
    nola::threads::atomic_max(nola::threads::stats().vault_hwm, q);
    if (!CM.work)
        CM.work = CreateThreadpoolWork(&cloud_work_cb, nullptr, nullptr);
    if (CM.work)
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

bool stash_apply(uintptr_t ctr, uint64_t widgetAddr, const std::string &payload, const char *who, uint64_t ver)
{
    if (!ctr || !s2x_isn::ready() || payload.rfind("S1", 0) != 0)
        return false;
    auto recs = split(payload, ';');
    if (recs.empty() || recs[0] != "S1")
        return false;

    std::vector<std::pair<long long, s2x_is::IState>> want;
    for (size_t i = 1; i < recs.size(); ++i)
    {
        if (recs[i].empty())
            continue;
        auto f = split(recs[i], '|');
        if (f.size() < 2)
            continue;
        long long n = std::strtoll(f[0].c_str(), nullptr, 10);
        s2x_is::IState st;
        if (n > 0 && s2x_is::decSid(f[1], st) && !st.sid.empty())
            want.push_back({n, std::move(st)});
    }

    std::vector<s2x_is::Inst> cur;
    int wiped = 0, keptQ = 0, created = 0, fail = 0;
    if (s2x_isn::list(ctr, false, false, cur))
    {
        for (const auto &it : cur)
        {
            if (it.n <= 0)
                continue;
            if (it.uid != 0 && it.uid < 0xfffffff0u && s2x_isn::is_quest_item(it.uid))
            {
                ++keptQ;
                continue;
            }
            long long done = 0;
            if (s2x_isn::remove(ctr, it.uid, it.n, done) && done > 0)
                ++wiped;
        }
    }
    for (const auto &w : want)
    {
        uint32_t uid = 0;
        if (s2x_isn::create(ctr, w.second, w.first, uid))
            ++created;
        else
            ++fail;
    }
    if (widgetAddr)
        s2m_items_refresh_widget(widgetAddr);
    x0::logf("stash.apply ok=1 who=%s ver=%llu wiped=%d kept_q=%d created=%d fail=%d", who, (unsigned long long)ver,
             wiped, keptQ, created, fail);
    return true;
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
    bool isOpen = false;
    std::string openSnap, liveSnap;
    double lastPollAt = 0;

    // Authoritative 1-at-a-time lock (#SS)
    int lockHolder = -1; // -1 free, 0 host, >0 client pid
    int lockView = -1;   // view index if client holds, -1 otherwise
    StashLock lockState = StashLock::Idle;
    uint64_t lockCommitSeq = 0;
    double lockAt = 0;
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
    meta::EnvWorld curWorld;
    std::string loadedPakSig;

    // GameThread-refreshed snapshot cache so host_build_sx_pkg / host_snapshot_envelope never touch UE or session
    // mutexes off-thread
    std::string cachedCurGuid = "latest";
    std::string cachedCurCid;
    int cachedCurKh = -1;
    int cachedSaveKh = -1; // kh of the newest saved/loaded .sav (CDC target), not the live kh
    // Hguid of the exact .nola_meta the current H.shadow came from (empty when the loaded .sav had none).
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
        }
    }
    H.shadow.erase(fit);
}

struct TimelineMeta
{
    std::string cid;
    int firstKh = -1;
    int latestKh = -1;
    bool valid = false;
};

std::string encode_timeline_meta(const TimelineMeta &m)
{
    return "T1|" + (m.cid.empty() ? std::string("-") : m.cid) + "|" + std::to_string(m.firstKh) + "|" +
           std::to_string(m.latestKh) + "\n";
}

bool parse_timeline_meta(const std::string &raw, TimelineMeta &out)
{
    out = TimelineMeta{};
    std::string s = raw;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
        s.pop_back();
    auto f = split(s, '|');
    if (f.size() < 4 || f[0] != "T1")
        return false;
    out.cid = (f[1] == "-" || !tok_ok(f[1], 64)) ? std::string() : f[1];
    out.firstKh = std::atoi(f[2].c_str());
    out.latestKh = std::atoi(f[3].c_str());
    out.valid = true;
    return true;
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

bool load_timeline_meta(const std::string &ckey, TimelineMeta &out)
{
    out = TimelineMeta{};
    if (!tok_ok(ckey, 32))
        return false;
    std::string raw;
    if (vault_read_cached(L"vault\\meta_" + wide(ckey) + L".txt", raw) && parse_timeline_meta(raw, out))
        return true;
    std::string latestPayload;
    if (vault_read_cached(L"vault\\latest_" + wide(ckey) + L".txt", latestPayload) &&
        latestPayload.rfind("V1|", 0) == 0)
    {
        std::string embCid;
        int embKh = -1;
        if (parse_v1_embedded_timeline(latestPayload, embCid, embKh))
        {
            out.cid = std::move(embCid);
            out.firstKh = embKh;
            out.latestKh = embKh;
            out.valid = true;
            return true;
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
    H.stash.lockAt = 0;
    H.stash.lockHbAt = 0;
    x0::io_urgent("stash_lock");
}

std::string host_out_ss()
{
    if (!x0::is_host() || !stash_on())
        return {};
    return std::to_string(H.stash.lockHolder) + "|" + std::to_string(H.stash.ver) + "|" +
           std::to_string((int)H.stash.lockState);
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
            H.stash.lockAt = now;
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
                H.stash.lockState = StashLock::Syncing;
                H.stash.lockCommitSeq = seq;
                H.stash.lockAt = now;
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
        bool done = hv.stRx.accept(idx, std::move(chunk), now, 2.0);
        if (H.stash.lockHolder == pid)
            H.stash.lockHbAt = now;
        if (done)
        {
            std::string full = hv.stRx.take();
            if (full.rfind("S1", 0) == 0)
            {
                H.stash.payload = std::move(full);
                ++H.stash.ver;
                hv.stClientVer = H.stash.ver;
                hv.stRxDoneVer = H.stash.ver;
                vault_enqueue_write(L"vault\\shared_stash.txt", H.stash.payload);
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
            host_unfence_vs(vi, "peer_synced", hguid);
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
        std::lock_guard<std::mutex> lk(g_shadowMu);
        const std::string normCid = (!H.curCid.empty() && (dstCid.empty() || dstCid == "-" || dstCid == "default"))
                                        ? H.curCid
                                        : ((dstCid.empty() || dstCid == "-") ? std::string("default") : dstCid);
        meta::EnvPlayer &dst = H.shadow[normCid][dstKey];
        if (dst.ckey.empty())
            dst.ckey = dstKey;
        dst.player_mod_blobs = std::move(modStr);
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
                return "E|" + std::to_string(hv.tx.id) + "|" + hv.txGuid;
            if (hv.tx.has_chunk())
                return "R|" + std::to_string(hv.tx.id) + "|" + hv.txGuid + "|" + hv.txSrc + "|" + hv.tx.frame();
        }
        if (hv.rx.ack_active(now))
            return "A|" + std::to_string(hv.rx.id) + "|" + std::to_string(hv.rx.lastAck);
        if (hv.askOn)
            return "Q|" + std::to_string(hv.askSeq) + "|" + hv.askGuid;
    }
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
    if (enabled() && !hv.vsAckStr.empty() && now < hv.vsAckUntil)
        return hv.vsAckStr;
    return {};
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
        else if (H.stash.lockState == StashLock::Syncing && now - H.stash.lockAt > kLockCommitTimeout)
            host_release_lock("commit_timeout_25s");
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
        if (!H.stash.isOpen)
        {
            H.stash.lockHolder = 0;
            H.stash.lockView = -1;
            H.stash.lockState = StashLock::Open;
            H.stash.lockCommitSeq = 0;
            H.stash.lockAt = now;
            H.stash.lockHbAt = now;
            x0::logf("stash.lock act=acquire pid=0 ver=%llu", (unsigned long long)H.stash.ver);
            x0::io_urgent("stash_lock");
            if (H.stash.ver > 0 && H.stash.hostAppliedVer < H.stash.ver && !H.stash.payload.empty())
            {
                if (stash_apply(ctr, w, H.stash.payload, "host", H.stash.ver))
                    H.stash.hostAppliedVer = H.stash.ver;
                std::string post;
                if (stash_capture(ctr, post))
                {
                    H.stash.openSnap = post;
                    H.stash.liveSnap = post;
                }
                else
                {
                    H.stash.openSnap = H.stash.payload;
                    H.stash.liveSnap = H.stash.payload;
                }
            }
            else
            {
                std::string snap;
                if (stash_capture(ctr, snap))
                {
                    H.stash.openSnap = snap;
                    H.stash.liveSnap = snap;
                }
            }
            H.stash.isOpen = true;
            H.stash.lastPollAt = now;
        }
        else if (now - H.stash.lastPollAt >= 0.25)
        {
            H.stash.lastPollAt = now;
            std::string snap;
            if (stash_capture(ctr, snap))
                H.stash.liveSnap = std::move(snap);
        }
    }
    else if (H.stash.isOpen)
    {
        H.stash.isOpen = false;
        if (!H.stash.liveSnap.empty() && (H.stash.liveSnap != H.stash.openSnap || H.stash.ver == 0))
        {
            H.stash.payload = H.stash.liveSnap;
            ++H.stash.ver;
            H.stash.hostAppliedVer = H.stash.ver;
            vault_enqueue_write(L"vault\\shared_stash.txt", H.stash.payload);
            x0::logf("stash.update ok=1 ver=%llu bytes=%zu items=%d", (unsigned long long)H.stash.ver,
                     H.stash.payload.size(), count_recs(H.stash.payload));
        }
        if (H.stash.lockHolder == 0)
            host_release_lock("host_closed");
    }
    else if (H.stash.lockHolder == 0)
    {
        host_release_lock("host_not_open");
    }
}

const std::string &client_key();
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
        const int curLb = s2m_load_begins(nullptr);
        if (H.lastLoadBegins < 0)
            H.lastLoadBegins = curLb;
        else if (curLb > H.lastLoadBegins)
        {
            H.lastLoadBegins = curLb;
            H.loadBeginsBusy = true;
        }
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
            const std::string hkey = client_key();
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

    // Shared stash lock state (#SS / #SC)
    int ssHolder = -1;
    uint64_t ssVer = 0;
    StashLock ssState = StashLock::Idle;
    bool ssSeen = false;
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

    const std::wstring bdir = x0::bridge_dir();
    if (!bdir.empty())
    {
        (void)x0::read_text(bdir + L"taken_mine.txt", pOut.taken_mine);
        std::wstring qmFile = x0::is_host() ? L"qshare_mine.txt" : L"client_qshare_mine.txt";
        (void)x0::read_text(bdir + qmFile, pOut.qshare_mine);
    }

    pOut.player_mod_kv = s2x_modbus::export_player_kv(-1);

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
        const auto &modCache = g_modCap.entries;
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

    if (modsub_on())
    {
        s2x_modsub::restore_all(mods);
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
             wipeFail, unequipped, keptProtected, mods.size(), curMoney, wantMoney);
    return true;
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
        C.rRx.set_ack(seq, 0, now, 1.5);
        std::string hg = C.rGuid;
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
    // Post-restore sync confirm (#VB P|<seq>|<guid>|<ckey>) — lifts the Host's #VS fence for this peer.
    if (C.rs == RState::none && C.vsSyncSeq != 0 && now < C.vsSyncUntil)
        return "P|" + std::to_string(C.vsSyncSeq) + "|" + C.vsSyncGuid + "|" + client_key();
    if (enabled())
    {
        if (C.rs == RState::requesting)
            return "G|" + std::to_string(C.rSeq) + "|" + C.rGuid + "|" + client_key();
        if (C.rs == RState::receiving || C.rRx.ack_active(now))
            return "K|" + std::to_string(C.rRx.id) + "|" + std::to_string(C.rRx.lastAck);
        if (C.tx.has_chunk())
            return "S|" + std::to_string(C.tx.id) + "|" + C.txGuid + "|" + client_key() + "|" + C.tx.frame();
    }
    if (stash_on())
    {
        if (C.stash.rx.on || C.stash.rx.ack_active(now))
            return "TK|" + std::to_string(C.stash.rx.id) + "|" + std::to_string(C.stash.rx.lastAck);
        if (C.stash.tx.has_chunk())
            return "TS|" + std::to_string(C.stash.tx.id) + "|" + C.stash.tx.frame();
        if (C.rs == RState::none && C.stash.pullOn && !C.stash.rx.on && !C.stash.tx.on && C.stash.pullSeq != 0)
            return "SP|" + std::to_string(C.stash.pullSeq) + "|" + std::to_string(C.stash.ver);
    }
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
        const bool txLockLost = (C.stash.ssHolder != -1 && C.stash.ssHolder != txMyPid);
        const bool txVerStale = (C.stash.ssVer != 0 && C.stash.ssVer != C.stash.ver);
        if (C.stash.tx.timed_out(now) || !peerUp || txLockLost || txVerStale)
        {
            const char *why =
                !peerUp ? "peer_down" : (txLockLost ? "lock_lost" : (txVerStale ? "ver_stale" : "timeout_25s"));
            x0::logf(x0::LogLevel::Warn, "stash.upload ok=0 why=%s seq=%llu", why, (unsigned long long)C.stash.tx.id);
            C.stash.tx.reset();
            C.stash.txPayload.clear();
            C.stash.appliedVer = 0;
            x0::io_urgent("stash_lock");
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
        if (C.stash.isOpen)
        {
            if (lockBusy || verStale)
            {
                bool closed = close_loot_ui();
                C.stash.isOpen = false;
                C.stash.claimSeq = 0;
                C.stash.appliedVer = 0;
                C.stash.openSnap.clear();
                C.stash.liveSnap.clear();
                ++C.stash.blockedOpens;
                x0::ui_msg("stash",
                           nola_text::tx((verStale && !lockBusy) ? nola_text::T::stash_syncing
                                                                 : nola_text::T::stash_opened_same_time),
                           3.0);
                if (now - C.stash.tieLogAt >= 2.0)
                {
                    C.stash.tieLogAt = now;
                    x0::logf("stash.open act=discard why=%s holder=%d state=%s ss_ver=%llu ver=%llu pid=%d closed=%d",
                             lockBusy ? "tiebreak_lost" : "ver_updated", C.stash.ssHolder,
                             stash_lock_name(C.stash.ssState), (unsigned long long)C.stash.ssVer,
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
        if (lockBusy || needSync)
        {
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
                nola_text::T tid = lockBusy
                                       ? (C.stash.ssState == StashLock::Syncing ? nola_text::T::stash_syncing_other
                                                                                : nola_text::T::stash_in_use)
                                       : (C.stash.tx.on ? nola_text::T::stash_saving : nola_text::T::stash_syncing);
                x0::ui_msg("stash", nola_text::tx(tid), 3.0);
                x0::logf("stash.open ok=0 why=%s holder=%d state=%s synced=%d rx=%d tx=%d ver=%llu ss_ver=%llu pull=%d "
                         "closed=%d total=%d",
                         lockBusy ? "busy" : "need_sync", C.stash.ssHolder, stash_lock_name(C.stash.ssState),
                         C.stash.synced ? 1 : 0, C.stash.rx.on ? 1 : 0, C.stash.tx.on ? 1 : 0,
                         (unsigned long long)C.stash.ver, (unsigned long long)C.stash.ssVer, C.stash.pullOn ? 1 : 0,
                         closed ? 1 : 0, C.stash.blockedOpens);
            }
            return;
        }
        if (C.stash.ver > 0 && C.stash.appliedVer != C.stash.ver && !C.stash.payload.empty())
        {
            if (stash_apply(ctr, w, C.stash.payload, "client", C.stash.ver))
                C.stash.appliedVer = C.stash.ver;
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
            client_start_stash_upload(C.stash.liveSnap);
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

void client_tick()
{
    double now = x0::now();
    client_stash_tick(now);
    if (!enabled())
        return;
    sync_client_peer_session();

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
                const std::string ckey = client_key();
                auto pit = C.prefetchedEnv->players.find(ckey);
                if (pit != C.prefetchedEnv->players.end())
                {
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
                // No envelope entry for this ckey (e.g. first Round 11 join before nola_<hguid>.sav existed): the Host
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
    env.header.unix_ms = static_cast<uint64_t>(x0::wall_ms());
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
                if (ieq_ascii(it->hguid, base_hguid))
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
    if (!nola::cdc::encode_delta(target, hasBase ? &base : nullptr, &cdcCodec, deltaFrame, &st, &err))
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
    x0::logf("vault.cdc_build save=%s base=%s chunks=%zu hits=%zu lit_b=%zu enc_b=%zu wire_b=%zu",
             sub8(target.hguid).c_str(), hasBase ? sub8(base.hguid).c_str() : "-", st.totalChunks, st.hitChunks,
             st.literalBytes, st.encodedLiteralBytes, out_buf.size());
    return true;
}

void init()
{
    cloud_init_worker();
    {
        std::vector<uint8_t> shadowBlob;
        if (x0::hot::handoff::take_shadow_blob(x0::hot::handoff::take(), shadowBlob) && !shadowBlob.empty())
        {
            meta::EnvEnvelope env;
            if (meta::decode_envelope(shadowBlob, env))
            {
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
        const std::string hkey = client_key();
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
    x0::hot::on_shutdown([] { cloud_shutdown_worker(); });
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
    x0::on_tag_view(x0::Mod::save, "VB", [](std::string_view val, const x0::Snap &, int v) { host_in_vb(v, val); });
    x0::on_tag_view(x0::Mod::save, "VS", [](std::string_view val, const x0::Snap &, int v) { host_in_vs(v, val); });
    x0::on_tag(x0::Mod::save, "VA", [](std::string_view val, const x0::Snap &) { client_in_va(val); });
    x0::on_tag_view(x0::Mod::save, "SC", [](std::string_view val, const x0::Snap &, int v) { host_in_sc(v, val); });
    x0::on_tag(x0::Mod::save, "SS", [](std::string_view val, const x0::Snap &) { client_in_ss(val); });
    x0::every(x0::Mod::save, "vaultTick", x0::Rate::t100, [] {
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
        const uint64_t hSeq = H.nextSeq;
        const uint64_t cSeq = C.nextSeq;
        std::string ckey = std::move(C.ckey);
        {
            std::lock_guard<std::mutex> lk(g_shadowMu);
            H = HostState{};
        }
        H.nextSeq = hSeq;
        C = ClientState{};
        C.nextSeq = cSeq;
        C.ckey = std::move(ckey);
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

bool vault_direct_write(const std::wstring &rel, const std::string &payload)
{
    std::lock_guard<std::mutex> ioLk(CM.ioMu);
    {
        std::lock_guard<std::mutex> lk(CM.mu);
        if (CM.pending.erase(rel) > 0)
            nola::threads::stats().vault_q.store(static_cast<uint32_t>(CM.pending.size()), std::memory_order_relaxed);
        CM.inFlight.erase(rel);
    }
    const std::wstring bdir = x0::bridge_dir();
    if (bdir.empty())
        return false;
    const std::filesystem::path dst = std::filesystem::path(bdir) / rel;
    CreateDirectoryW((std::filesystem::path(bdir) / L"vault").c_str(), nullptr);
    if (!x0::write_text(dst.wstring(), payload, true))
        return false;
    nola::threads::stats().vault_writes.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool vault_direct_delete(const std::wstring &rel)
{
    std::lock_guard<std::mutex> ioLk(CM.ioMu);
    {
        std::lock_guard<std::mutex> lk(CM.mu);
        if (CM.pending.erase(rel) > 0)
            nola::threads::stats().vault_q.store(static_cast<uint32_t>(CM.pending.size()), std::memory_order_relaxed);
        CM.inFlight.erase(rel);
    }
    const std::wstring bdir = x0::bridge_dir();
    if (bdir.empty())
        return false;
    return DeleteFileW((std::filesystem::path(bdir) / rel).c_str()) != 0;
}

bool vault_enqueue_write(std::wstring relPath, std::string payload, bool requestLocalPrune)
{
    std::wstring rel = norm_rel(std::move(relPath));
    if (rel.empty())
        return false;
    if (!CM.accepting.load(std::memory_order_acquire))
        return vault_direct_write(rel, payload);
    const double nowT = x0::now();
    std::unique_lock<std::mutex> lk(CM.mu);
    if (!CM.accepting.load(std::memory_order_acquire))
    {
        lk.unlock();
        return vault_direct_write(rel, payload);
    }
    const uint64_t g = CM.nextGen++;
    cloud::PendingOp op;
    op.remove = false;
    op.writeLocal = true;
    op.gen = g;
    op.enqueuedAt = nowT;
    op.bytes = payload;
    CM.pending[rel] = std::move(op);
    CM.inFlight[rel] = CloudMirrorState::InFlightEntry{g, false, std::move(payload)};
    if (requestLocalPrune)
        CM.localPrunePending = true;
    const uint32_t q = static_cast<uint32_t>(CM.pending.size());
    nola::threads::stats().vault_q.store(q, std::memory_order_relaxed);
    nola::threads::atomic_max(nola::threads::stats().vault_hwm, q);
    if (!CM.work)
        CM.work = CreateThreadpoolWork(&cloud_work_cb, nullptr, nullptr);
    if (CM.work)
        SubmitThreadpoolWork(CM.work);
    return true;
}

bool vault_enqueue_delete(std::wstring relPath)
{
    std::wstring rel = norm_rel(std::move(relPath));
    if (rel.empty())
        return false;
    if (!CM.accepting.load(std::memory_order_acquire))
        return vault_direct_delete(rel);
    const double nowT = x0::now();
    std::unique_lock<std::mutex> lk(CM.mu);
    if (!CM.accepting.load(std::memory_order_acquire))
    {
        lk.unlock();
        return vault_direct_delete(rel);
    }
    const uint64_t g = CM.nextGen++;
    cloud::PendingOp op;
    op.remove = true;
    op.gen = g;
    op.enqueuedAt = nowT;
    CM.pending[rel] = std::move(op);
    CM.inFlight[rel] = CloudMirrorState::InFlightEntry{g, true, std::nullopt};
    const uint32_t q = static_cast<uint32_t>(CM.pending.size());
    nola::threads::stats().vault_q.store(q, std::memory_order_relaxed);
    nola::threads::atomic_max(nola::threads::stats().vault_hwm, q);
    if (!CM.work)
        CM.work = CreateThreadpoolWork(&cloud_work_cb, nullptr, nullptr);
    if (CM.work)
        SubmitThreadpoolWork(CM.work);
    return true;
}

bool vault_read_cached(const std::wstring &relPath, std::string &out)
{
    out.clear();
    std::wstring rel = norm_rel(relPath);
    if (rel.empty())
        return false;
    const char *hitSrc = nullptr;
    {
        std::lock_guard<std::mutex> lk(CM.mu);
        auto pit = CM.pending.find(rel);
        if (pit != CM.pending.end())
        {
            if (pit->second.remove)
                return false;
            if (pit->second.bytes.has_value())
            {
                out = *pit->second.bytes;
                hitSrc = "pending";
            }
        }
        if (!hitSrc)
        {
            auto iit = CM.inFlight.find(rel);
            if (iit != CM.inFlight.end())
            {
                if (iit->second.remove)
                    return false;
                if (iit->second.bytes.has_value())
                {
                    out = *iit->second.bytes;
                    hitSrc = "inflight";
                }
            }
        }
    }
    if (hitSrc)
    {
        nola::threads::stats().vault_mem_hits.fetch_add(1, std::memory_order_relaxed);
        NOLA_LOG_DEBUG("vault.io_mem_hit rel=%s src=%s bytes=%zu", nola::lf_q(cloud::ascii_rel(rel)).c_str(), hitSrc,
                       out.size());
        return true;
    }
    const std::wstring bdir = x0::bridge_dir();
    if (bdir.empty())
        return false;
    return x0::read_text((std::filesystem::path(bdir) / rel).wstring(), out);
}

void vault_flush_sync()
{
    PTP_WORK w = nullptr;
    {
        std::lock_guard<std::mutex> lk(CM.mu);
        w = CM.work;
    }
    if (w)
        WaitForThreadpoolWorkCallbacks(w, FALSE);
    cloud_drain_pending();
}

void host_set_timeline(const std::string &cid, int kh, bool loadBusy)
{
    if (!x0::is_host())
        return;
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
    // This timeline now differs from what the peers last saw (a load began, or it was rewound). Fence every
    // peer's #VS stream until it confirms the restore onto H.curGuid (#VB P).
    const bool rewound = H.curKh >= 0 && prevKh >= 0 && H.curKh < prevKh;
    if ((loadBusy && !prevBusy) || rewound)
        host_fence_vs(loadBusy ? "timeline_busy" : "timeline_rewind");
}

void host_save_payload(int view, const std::string &hguid, const std::string &ckey, const std::string &payload)
{
    if (!tok_ok(ckey, 32) || payload.rfind("V1|", 0) != 0)
        return;
    const bool hasExact = (hguid != "latest" && tok_ok(hguid, 40));
    TimelineMeta meta;
    const bool hadMeta = load_timeline_meta(ckey, meta);
    const bool diffCamp = hadMeta && !H.curCid.empty() && !meta.cid.empty() && H.curCid != meta.cid;
    const bool preClientKh = hadMeta && meta.firstKh > 0 && H.curKh >= 0 && H.curKh < meta.firstKh;
    const bool pastLatestKh = hadMeta && meta.latestKh > 0 && H.curKh >= 0 && H.curKh < meta.latestKh;
    const bool viewPreClient = (view >= 0 && view < x0::kMaxClients && H.v[view].preClientClone);
    const bool blockLatest = viewPreClient || diffCamp || preClientKh || pastLatestKh;

    bool okLatest = false;
    if (!blockLatest)
    {
        std::wstring latestName = L"latest_" + wide(ckey) + L".txt";
        okLatest = vault_enqueue_write(L"vault\\" + latestName, payload, !hasExact);

        if (!H.curCid.empty() || H.curKh >= 0)
        {
            TimelineMeta nextMeta = meta;
            if (!hadMeta)
            {
                nextMeta.cid = H.curCid;
                nextMeta.firstKh = H.curKh;
                nextMeta.latestKh = H.curKh;
                nextMeta.valid = true;
            }
            else
            {
                if (nextMeta.cid.empty() && !H.curCid.empty())
                    nextMeta.cid = H.curCid;
                if (nextMeta.firstKh < 0 && H.curKh >= 0)
                    nextMeta.firstKh = H.curKh;
                if (H.curKh >= 0 && (nextMeta.latestKh < 0 || H.curKh > nextMeta.latestKh))
                    nextMeta.latestKh = H.curKh;
            }
            if (!hadMeta || nextMeta.cid != meta.cid || nextMeta.firstKh != meta.firstKh ||
                nextMeta.latestKh != meta.latestKh)
            {
                vault_enqueue_write(L"vault\\meta_" + wide(ckey) + L".txt", encode_timeline_meta(nextMeta));
            }
        }
    }

    bool okExact = false;
    if (hasExact)
    {
        std::wstring exactName = wide(hguid) + L"_" + wide(ckey) + L".txt";
        okExact = vault_enqueue_write(L"vault\\" + exactName, payload, true);
    }
    ++H.savedN;
    x0::logf("vault.save ok=1 view=%d ckey=%s save=%s bytes=%zu recs=%d exact=%d latest=%d pre_client_skip=%d", view,
             ckey.c_str(), sub8(hguid).c_str(), payload.size(), count_recs(payload), okExact ? 1 : 0, okLatest ? 1 : 0,
             blockLatest ? 1 : 0);
}

bool host_load_payload(const std::string &hguid, const std::string &ckey, std::string &out, std::string &src)
{
    out.clear();
    src.clear();
    if (!tok_ok(ckey, 32))
        return false;
    cloud_restore_on_boot();
    if (!hguid.empty() && hguid != "latest" && tok_ok(hguid, 40))
    {
        if (vault_read_cached(L"vault\\" + wide(hguid) + L"_" + wide(ckey) + L".txt", out) && out.rfind("V1|", 0) == 0)
        {
            src = "exact";
            return true;
        }
        out.clear();
    }
    TimelineMeta meta;
    const bool hasMeta = load_timeline_meta(ckey, meta);
    const bool diffCamp = hasMeta && !H.curCid.empty() && !meta.cid.empty() && H.curCid != meta.cid;
    const bool preClientKh = hasMeta && meta.firstKh > 0 && H.curKh >= 0 && H.curKh < meta.firstKh;
    const bool pastLatestKh = hasMeta && meta.latestKh > 0 && H.curKh >= 0 && H.curKh < meta.latestKh;
    if (hasMeta && (diffCamp || preClientKh || pastLatestKh))
    {
        src = "pre_client_clone";
        const char *reason = diffCamp ? "diff_cid" : (preClientKh ? "pre_client_kh" : "past_latest_kh");
        x0::logf("vault.timeline act=gate ckey=%s save=%s cid=%s vault_cid=%s kh=%d first_kh=%d latest_kh=%d "
                 "reason=%s",
                 ckey.c_str(), sub8(hguid).c_str(), H.curCid.empty() ? "-" : H.curCid.c_str(),
                 meta.cid.empty() ? "-" : meta.cid.c_str(), H.curKh, meta.firstKh, meta.latestKh, reason);
        return false;
    }
    if (vault_read_cached(L"vault\\latest_" + wide(ckey) + L".txt", out) && out.rfind("V1|", 0) == 0)
    {
        src = "latest";
        return true;
    }
    {
        std::lock_guard<std::mutex> lk(g_shadowMu);
        auto cit = H.shadow.find(active_shadow_cid_locked());
        if (cit != H.shadow.end())
        {
            auto pit = cit->second.find(ckey);
            if (pit != cit->second.end() && !pit->second.legacy_v1_payload.empty() &&
                pit->second.legacy_v1_payload.rfind("V1|", 0) == 0)
            {
                out = pit->second.legacy_v1_payload;
                src = "nola_meta";
                return true;
            }
        }
    }
    out.clear();
    return false;
}

void import_legacy_world_readonly(meta::EnvWorld &wOut, bool importStashFromDisk)
{
    const std::wstring bdir = x0::bridge_dir();
    if (bdir.empty())
        return;
    if (importStashFromDisk && wOut.shared_stash.empty())
        (void)vault_read_cached(L"vault\\shared_stash.txt", wOut.shared_stash);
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

void host_on_load(const std::string &hguid)
{
    if (!x0::is_host())
        return;
    modcap_invalidate();
    cloud_restore_on_boot();
    H.loadBeginsBusy = false;
    const int curLb = s2m_load_begins(nullptr);
    if (curLb > H.lastLoadBegins)
        H.lastLoadBegins = curLb;
    for (int i = 0; i < x0::kMaxClients; ++i)
        H.v[i].preClientClone = false;
    bool metaLoaded = false;
    std::string metaStashPayload;
    if (enabled())
    {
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
            std::wstring hostRoot;
            (void)is_active_host_store(&hostRoot);
            if (hostRoot.empty())
            {
                std::wstring platDir, wcd;
                if (resolve_save_plat_dir(platDir, wcd))
                    hostRoot = platDir + L"\\" + wcd + L"\\Host\\";
            }
            if (!hostRoot.empty())
            {
                const std::wstring metaPath = hostRoot + L"NolaMeta\\nola_" + wide(hguid) + L".sav";
                std::vector<uint8_t> rawMeta;
                meta::EnvEnvelope env;
                std::string decErr;
                auto [curPak, curMan] = extract_mod_sig_and_manifest();
                const std::string hkey = client_key();
                if (read_binary_all(metaPath, rawMeta) && meta::decode_envelope(rawMeta, env, &decErr))
                {
                    metaLoaded = true;
                    metaStashPayload = env.world.shared_stash;
                    if (!env.header.pak_sig.empty() && !curPak.empty() && env.header.pak_sig != curPak)
                    {
                        x0::logf(x0::LogLevel::Warn, "save.mod_drift save=%s saved_pak=%s cur_pak=%s",
                                 sub8(hguid).c_str(), env.header.pak_sig.c_str(), curPak.c_str());
                    }
                    H.loadedPakSig = env.header.pak_sig;
                    s2m::world_restore_dobj_broken(env.world.dobj_broken);
                    H.curCid = env.header.cid;
                    const std::wstring bdir = x0::bridge_dir();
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
                    }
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
                        H.cachedSaveKh = env.header.kh;
                        H.cachedMetaGuid = hguid;
                        // Host's own cached capture belongs to the pre-load pawn; force a fresh one.
                        H.cachedHostPlayer.reset();
                        H.cachedHostSnapAt = -1e9;
                        H.curWorld = std::move(env.world);
                        H.shadow[cidKey] = std::move(env.players);
                        playerCount = H.shadow[cidKey].size();
                        dobjSize = H.curWorld.dobj_broken.size();
                    }
                    x0::logf("vault.meta_load ok=1 save=%s players=%zu dobj=%zu", sub8(hguid).c_str(), playerCount,
                             dobjSize);
                }
                else
                {
                    (void)s2x_modbus::import_world_kv({});
                    (void)s2x_modbus::import_player_kv(-1, {});
                    meta::EnvWorld legacyW;
                    import_legacy_world_readonly(legacyW, true);
                    size_t dropped = 0;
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
                    }
                    x0::logf("vault.timeline act=shadow_clear why=no_nola_meta save=%s players=%zu",
                             sub8(hguid).c_str(), dropped);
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
        else if (tok_ok(hguid, 40) && vault_read_cached(L"vault\\" + wide(hguid) + L"_stash.txt", saved) &&
                 saved.rfind("S1", 0) == 0)
        {
            hasSaved = true;
        }
        if (hasSaved)
        {
            H.stash.payload = std::move(saved);
            ++H.stash.ver;
            H.stash.hostAppliedVer = 0;
            x0::logf("stash.host_load ok=1 src=%s save=%s ver=%llu items=%d", metaLoaded ? "nola_meta" : "vault_txt",
                     sub8(hguid).c_str(), (unsigned long long)H.stash.ver, count_recs(H.stash.payload));
        }
        else
        {
            H.stash.ver = 0;
            H.stash.hostAppliedVer = 0;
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

void host_on_save(const std::string &hguid)
{
    if (!x0::is_host())
        return;
    if (stash_on() && H.stash.ver > 0 && !H.stash.payload.empty() && tok_ok(hguid, 40))
    {
        std::wstring stashName = wide(hguid) + L"_stash.txt";
        vault_enqueue_write(L"vault\\" + stashName, H.stash.payload);
        x0::logf("stash.host_save ok=1 save=%s ver=%llu items=%d", sub8(hguid).c_str(), (unsigned long long)H.stash.ver,
                 count_recs(H.stash.payload));
    }
    if (!enabled())
        return;
    H.curGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
    {
        std::lock_guard<std::mutex> lk(g_shadowMu);
        H.cachedCurGuid = H.curGuid;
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

void client_on_host_save_loaded(const std::string &hguid, int hs, int kh)
{
    if (!x0::is_client())
        return;
    modcap_invalidate();
    C.stash.ver = 0;
    C.stash.appliedVer = 0;
    C.stash.payload.clear();
    C.stash.isOpen = false;
    C.stash.openSnap.clear();
    C.stash.liveSnap.clear();
    C.stash.rx.reset();
    C.stash.tx.reset();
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
        return;
    if (modsub_on())
        s2x_modsub::arm_client_load_guard();
    else
        s2x_modsub::disarm_client_load_guard();
    x0::Ref pw = local_pawn();
    C.oldPawn = pw ? pw.address() : 0;
    C.rGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
    C.rHs = hs;
    C.rKh = kh;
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

void host_on_enqueue_save(const std::string &hguid, const void *rawBytes, size_t rawLen)
{
    if (!x0::is_host() || !enabled() || !tok_ok(hguid, 40))
        return;
    std::wstring hostRoot;
    const bool activeHostStore = is_active_host_store(&hostRoot);
    if (hostRoot.empty())
        return;

    H.curGuid = hguid;
    auto [curPak, curMan] = extract_mod_sig_and_manifest();
    const std::string hkey = client_key();
    meta::EnvPlayer hostP;
    std::string v1;
    int wn = 0, pn = 0;
    long long mon = 0;
    uint64_t ih = 0, mh = 0;
    const bool hasHost = capture_env_player(hkey, true, hostP, v1, wn, pn, mon, ih, mh, true);

    meta::EnvWorld worldSnap;
    if (stash_on() && !H.stash.payload.empty())
        worldSnap.shared_stash = H.stash.payload;
    import_legacy_world_readonly(worldSnap, false);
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
    std::vector<uint8_t> envBytes = meta::encode_envelope(env);

    CdcState::PendingMetaWrite mw;
    mw.path = hostRoot + L"NolaMeta\\nola_" + wide(hguid) + L".sav";
    mw.bytes = std::move(envBytes);
    mw.hostRootForGc = hostRoot;
    mw.isHostStoreForGc = activeHostStore;

    const bool hasRaw = rawBytes && rawLen >= 16 && rawLen <= 256u * 1024u * 1024u;
    CdcState::PendingIndex idxJob;
    if (hasRaw)
    {
        idxJob.hguid = hguid;
        const auto *p = reinterpret_cast<const uint8_t *>(rawBytes);
        idxJob.raw.assign(p, p + rawLen);
    }

    {
        std::lock_guard<std::mutex> lk(CDC.mu);
        CDC.metaWrites.push_back(std::move(mw));
        if (hasRaw)
            CDC.indexQueue.push_back(std::move(idxJob));
        cdc_submit_work_locked();
    }
    x0::logf("vault.enqueue_save save=%s players=%zu raw_b=%zu store_gc=%d", sub8(hguid).c_str(), env.players.size(),
             rawLen, activeHostStore ? 1 : 0);
}

std::string client_cdc_base_hguid()
{
    std::lock_guard<std::mutex> lk(g_cdcClientMu);
    if (!g_cdcClientHguid.empty() && !g_cdcClientRaw.empty())
        return g_cdcClientHguid;
    const std::wstring bdir = x0::bridge_dir();
    if (bdir.empty())
        return {};
    std::string hguid;
    if (x0::read_text(bdir + L"wp_raw_cache.hguid", hguid))
    {
        while (!hguid.empty() && (hguid.back() == '\n' || hguid.back() == '\r' || hguid.back() == ' '))
            hguid.pop_back();
        std::vector<uint8_t> raw;
        if (tok_ok(hguid, 40) && read_binary_all(bdir + L"wp_raw_cache.bin", raw) && raw.size() >= 16)
        {
            g_cdcClientHguid = hguid;
            g_cdcClientRaw = std::move(raw);
            return g_cdcClientHguid;
        }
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
    const std::string ckey = client_key();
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
    {
        std::lock_guard<std::mutex> lk(g_cdcClientMu);
        if (!nola::cdc::decode_delta(deltaSpan, g_cdcClientRaw, g_cdcClientHguid, &cdcCodec, outVec, &err))
            return false;
        g_cdcClientHguid = hguidOut;
        g_cdcClientRaw = outVec;
    }
    outRaw.assign(reinterpret_cast<const char *>(outVec.data()), outVec.size());

    std::string questLog;
    bool envImported = false;
    if (!envSpan.empty())
    {
        meta::EnvEnvelope env;
        if (meta::decode_envelope(envSpan, env))
        {
            questLog = env.world.quest_log;
            (void)s2x_modbus::import_world_kv(env.world.world_mod_kv);
            auto pit = env.players.find(client_key());
            (void)s2x_modbus::import_player_kv(-1, pit != env.players.end() ? pit->second.player_mod_kv
                                                                            : std::string_view{});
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

    const std::wstring bdir = x0::bridge_dir();
    if (!bdir.empty() && tok_ok(hguidOut, 40))
    {
        (void)x0::write_text(bdir + L"wp_raw_cache.hguid", hguidOut + "\n", true);
        (void)write_binary_atomic(bdir + L"wp_raw_cache.bin", outVec);
    }
    x0::logf("vault.cdc_recv ok=1 save=%s wire_b=%zu raw_b=%zu has_env=%d", sub8(hguidOut).c_str(), pkg.size(),
             outRaw.size(), C.prefetchedEnv.has_value() ? 1 : 0);
    return true;
}

void cloud_restore_on_boot()
{
    if (!x0::is_host())
        return;
    std::wstring mdir = resolve_mirror_dir();
    std::wstring bdir = x0::bridge_dir();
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

void cloud_mirror_async(const std::wstring &localRel, const std::string &bytes)
{
    cloud_enqueue(localRel, bytes);
}

void cloud_mirror_file_async(const std::wstring &localRel)
{
    cloud_enqueue(localRel, std::nullopt);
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
