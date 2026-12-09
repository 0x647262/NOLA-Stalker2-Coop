#include "s2m_vault.h"
#include "s2m_csave_logic.h"
#include "s2m_quest.h"
#include "s2m_save.h"
#include "s2m_text.h"
#include "s2n_save_api.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_hot.h"
#include "s2x_istate.h"
#include "s2x_istate_nat.h"
#include "s2x_modsub.h"
#include "s2n_join_api.h"
#include "nola_utf.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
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

namespace s2m_vault
{
namespace
{
constexpr size_t kChunk = 200;
constexpr int kMaxChunks = 512;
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

bool parse_chunk_hdr(std::string_view idxTot, int &idx, int &tot)
{
    auto it = split(idxTot, '/');
    if (it.size() != 2)
        return false;
    idx = std::atoi(it[0].c_str());
    tot = std::atoi(it[1].c_str());
    return tot > 0 && tot <= kMaxChunks && idx >= 0 && idx < tot;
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

std::wstring vault_dir()
{
    std::wstring d = x0::bridge_dir() + L"vault\\";
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

struct CloudMirrorState : cloud::MirrorQueue
{
    PTP_WORK work = nullptr;
    bool restoreDone = false;
    std::wstring lastMirrorDir;
} CM;

bool is_win_dir(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::wstring resolve_mirror_dir()
{
    std::string dir, stamp, plat;
    if (!s2n_save_api_info(&dir, &stamp, &plat, nullptr) || dir.empty())
        return {};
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
            return {};
    }
    return wdir + wplat + L"\\" + wcd + L"\\Host\\NolaMeta\\";
}

void cloud_drain_pending()
{
    for (;;)
    {
        std::unordered_map<std::wstring, cloud::PendingOp> batch;
        bool doPrune = false;
        {
            std::lock_guard<std::mutex> lk(CM.mu);
            if (CM.pending.empty() && !CM.prunePending)
                break;
            batch.swap(CM.pending);
            doPrune = CM.prunePending;
            CM.prunePending = false;
        }
        std::wstring mdir = resolve_mirror_dir();
        std::wstring bdir = x0::bridge_dir();
        if (mdir.empty() || bdir.empty())
            continue;
        std::filesystem::path mpath(mdir);
        std::filesystem::path bpath(bdir);
        std::lock_guard<std::mutex> ioLk(CM.ioMu);
        cloud::apply_batch(bpath, mpath, batch, doPrune, kMaxKeepFiles);
    }
}

VOID CALLBACK cloud_work_cb(PTP_CALLBACK_INSTANCE, PVOID, PTP_WORK)
{
    cloud_drain_pending();
}

void cloud_init_worker()
{
    std::lock_guard<std::mutex> lk(CM.mu);
    CM.accepting.store(true, std::memory_order_release);
    if (!CM.work)
        CM.work = CreateThreadpoolWork(&cloud_work_cb, nullptr, nullptr);
}

void cloud_shutdown_worker()
{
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
    cloud_drain_pending();
}

void cloud_enqueue(const std::wstring &localRel, std::optional<std::string> bytes)
{
    if (!x0::is_host() || localRel.empty() || !CM.accepting.load(std::memory_order_acquire))
        return;
    std::wstring savName;
    if (!cloud::local_to_mirror_name(localRel, savName))
        return;
    cloud::PendingOp op;
    op.bytes = std::move(bytes);
    if (op.bytes.has_value())
    {
        std::wstring bdir = x0::bridge_dir();
        if (!bdir.empty())
        {
            std::error_code ec;
            auto mt = std::filesystem::last_write_time(std::filesystem::path(bdir) / localRel, ec);
            if (!ec)
                op.mtime = mt;
        }
    }
    std::lock_guard<std::mutex> lk(CM.mu);
    if (!CM.accepting.load(std::memory_order_acquire))
        return;
    CM.pending[localRel] = std::move(op);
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
    for (const auto &rel : removedRels)
    {
        std::wstring savName;
        if (!cloud::local_to_mirror_name(rel, savName))
            continue;
        cloud::PendingOp op;
        op.remove = true;
        CM.pending[rel] = std::move(op);
    }
    CM.prunePending = true;
    if (!CM.work)
        CM.work = CreateThreadpoolWork(&cloud_work_cb, nullptr, nullptr);
    if (CM.work)
        SubmitThreadpoolWork(CM.work);
}

void prune_vault(const std::wstring &dir)
{
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"*.txt").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    std::vector<std::pair<ULONGLONG, std::wstring>> files;
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::wstring nm = fd.cFileName;
        if (nm.rfind(L"latest_", 0) == 0 || nm == L"shared_stash.txt")
            continue;
        ULONGLONG mt = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        files.push_back({mt, nm});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (files.size() <= kMaxKeepFiles + 20)
        return;
    std::sort(files.begin(), files.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    std::vector<std::wstring> removedRels;
    removedRels.reserve(files.size() - kMaxKeepFiles);
    for (size_t i = kMaxKeepFiles; i < files.size(); ++i)
    {
        DeleteFileW((dir + files[i].second).c_str());
        removedRels.push_back(L"vault\\" + files[i].second);
    }
    cloud_enqueue_prune(removedRels);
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

struct HostState
{
    std::string curGuid = "latest";
    uint64_t nextSeq = 1;
    HostView v[x0::kMaxClients];
    HostStash stash;
    int savedN = 0, servedN = 0, emptyN = 0;
} H;

void host_save_payload(int view, const std::string &hguid, const std::string &ckey, const std::string &payload)
{
    if (!tok_ok(ckey, 32) || payload.rfind("V1|", 0) != 0)
        return;
    std::wstring d = vault_dir();
    std::wstring latestName = L"latest_" + wide(ckey) + L".txt";
    bool okLatest = x0::write_text(d + latestName, payload, true);
    if (okLatest)
        cloud_mirror_async(L"vault\\" + latestName, payload);
    bool okExact = false;
    if (hguid != "latest" && tok_ok(hguid, 40))
    {
        std::wstring exactName = wide(hguid) + L"_" + wide(ckey) + L".txt";
        okExact = x0::write_text(d + exactName, payload, true);
        if (okExact)
            cloud_mirror_async(L"vault\\" + exactName, payload);
    }
    prune_vault(d);
    ++H.savedN;
    x0::logf("vault.save ok=1 view=%d ckey=%s save=%s bytes=%zu recs=%d exact=%d latest=%d", view, ckey.c_str(),
             sub8(hguid).c_str(), payload.size(), count_recs(payload), okExact ? 1 : 0, okLatest ? 1 : 0);
}

bool host_load_payload(const std::string &hguid, const std::string &ckey, std::string &out, std::string &src)
{
    out.clear();
    src.clear();
    if (!tok_ok(ckey, 32))
        return false;
    cloud_restore_on_boot();
    std::wstring d = vault_dir();
    if (!hguid.empty() && hguid != "latest" && tok_ok(hguid, 40))
    {
        if (x0::read_text(d + wide(hguid) + L"_" + wide(ckey) + L".txt", out) && out.rfind("V1|", 0) == 0)
        {
            src = "exact";
            return true;
        }
    }
    if (x0::read_text(d + L"latest_" + wide(ckey) + L".txt", out) && out.rfind("V1|", 0) == 0)
    {
        src = "latest";
        return true;
    }
    out.clear();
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
    x0::io_urgent("vault");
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
    x0::io_urgent("vault");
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
            x0::io_urgent("vault");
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
                x0::io_urgent("vault");
            }
        }
        return;
    }
}

void host_in_vb(int vi, std::string_view val)
{
    if (!x0::is_host() || vi < 0 || vi >= x0::kMaxClients || val.empty())
        return;
    double now = x0::now();
    HostView &hv = H.v[vi];
    auto f = split(val, '|');
    if (f.size() < 3)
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
            x0::io_urgent("vault");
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
                x0::write_text(vault_dir() + L"shared_stash.txt", H.stash.payload, true);
                cloud_mirror_async(L"vault\\shared_stash.txt", H.stash.payload);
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
        x0::io_urgent("vault");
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
        else if (ar == AckRes::advanced)
            x0::io_urgent("vault");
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
                x0::io_urgent("vault");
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
            x0::io_urgent("vault");
        }
        return;
    }

    if (!enabled())
        return;

    if (op == "S" && f.size() >= 6)
    {
        // S|<seq>|<hguid>|<ckey>|<idx>/<tot>|<chunk...>
        uint64_t seq = std::strtoull(f[1].c_str(), nullptr, 10);
        const std::string &hguid = f[2];
        const std::string &ckey = f[3];
        int idx = 0, tot = 0;
        if (seq == 0 || !tok_ok(hguid, 40) || !tok_ok(ckey, 32) || !parse_chunk_hdr(f[4], idx, tot))
            return;
        std::string chunk = join_tail(f, 5);

        if (hv.askOn && hv.askSeq == seq)
            hv.askOn = false;
        if (!hv.rx.on || hv.rx.id != seq)
        {
            if (hv.rx.is_done_dup(seq, tot))
            {
                hv.rx.bump_ack(now, 1.5);
                x0::io_urgent("vault");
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
        x0::io_urgent("vault");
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
            hv.txEmpty = false;
            hv.txSrc = src;
            hv.tx.start(seq, chunk_str(payload), now);
            ++H.servedN;
            x0::logf("vault.serve ok=1 view=%d src=%s ckey=%s save=%s bytes=%zu chunks=%zu", vi, src.c_str(),
                     ckey.c_str(), sub8(hv.txGuid).c_str(), payload.size(), hv.tx.chunks.size());
        }
        else
        {
            hv.txEmpty = true;
            hv.txSrc = "none";
            hv.tx.start_empty(seq, now);
            ++H.emptyN;
            x0::logf("vault.serve ok=1 src=empty view=%d ckey=%s save=%s", vi, ckey.c_str(), sub8(hv.txGuid).c_str());
        }
        x0::io_urgent("vault");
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
        else if (ar == AckRes::advanced)
            x0::io_urgent("vault");
        return;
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
            x0::io_urgent("vault");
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
            x0::write_text(vault_dir() + L"shared_stash.txt", H.stash.payload, true);
            cloud_mirror_async(L"vault\\shared_stash.txt", H.stash.payload);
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

void host_tick()
{
    double now = x0::now();
    host_stash_tick(now);

    int n = x0::hub() ? x0::views() : 1;
    if (n > x0::kMaxClients)
        n = x0::kMaxClients;
    for (int vi = 0; vi < n; ++vi)
    {
        HostView &hv = H.v[vi];
        const x0::Peer &p = x0::peer(vi);
        if (p.state != x0::Peer::up)
        {
            if (H.stash.lockHolder > 0 && (H.stash.lockView == vi || H.stash.lockHolder == x0::view_pid(vi)))
                host_release_lock("peer_disconnect");
            hv.tx.reset();
            hv.txEmpty = false;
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
            continue;
        }
        if (enabled())
        {
            if (hv.tx.timed_out(now, hv.txEmpty ? 4.0 : kTxTimeout))
                hv.tx.reset();
            else if (hv.tx.due_kick(now))
                x0::io_urgent("vault");
            hv.rx.expire(now);
            if (hv.askOn && now - hv.askAt > 12.0)
                hv.askOn = false;
            if (p.live && !hv.tx.on && !hv.rx.on && !hv.askOn && now >= hv.periodicAt)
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
                else if (hv.stTx.due_kick(now))
                    x0::io_urgent("vault");
            }
            else if (p.live && H.stash.ver > 0 && !H.stash.payload.empty() && hv.stClientVer != H.stash.ver &&
                     !hv.tx.on && !hv.rx.on && !hv.stRx.on)
            {
                auto chunks = chunk_str(H.stash.payload);
                if ((int)chunks.size() <= kMaxChunks)
                {
                    hv.stTx.start(H.stash.ver, std::move(chunks), now);
                    x0::io_urgent("vault");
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
                        x0::io_urgent("vault");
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

    // Restore (#VB G / #VA R / #VB K)
    RState rs = RState::none;
    uint64_t oldPawn = 0;
    std::string rGuid;
    int rHs = -1, rKh = -1;
    uint64_t rSeq = 0;
    std::string rSrc;
    ChunkRx rRx;
    double rAt = 0;
    double rSettleAt = 0;
    double rKickAt = 0;

    ClientStash stash;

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

bool client_capture(std::string &payload, int &wornN, int &packN, long long &moneyOut)
{
    payload.clear();
    wornN = 0;
    packN = 0;
    moneyOut = 0;
    x0::Ref pw = local_pawn();
    if (!pw || !s2x_isn::ready())
        return false;
    if (!x0::call_b(pw, L"IsAlive", true))
        return false;
    uintptr_t ctr = s2x_isn::pawnCtr(pw.address());
    if (!ctr)
        return false;

    long long money = 0;
    get_money(pw, money);
    int hp = 100;
    get_hp(pw, hp);
    moneyOut = money;

    std::string out = "V1|" + std::to_string(money) + "|" + std::to_string(hp);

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
            wornUids.insert(uid);
            out += ";W|" + std::to_string(s) + "|" + s2x_is::encSid(st);
            ++wornN;
        }
    }

    std::vector<s2x_is::Inst> insts;
    if (!s2x_isn::list(ctr, false, true, insts))
        return false;
    for (const auto &it : insts)
    {
        if (it.n <= 0 || it.st.sid.empty())
            continue;
        if (wornUids.count(it.uid) > 0)
            continue;
        if (is_protected_item(it.uid, it.st.sid))
            continue;
        out += ";I|" + std::to_string(it.n) + "|" + s2x_is::encSid(it.st);
        ++packN;
    }

    if (modsub_on())
    {
        std::vector<s2x_modsub::Entry> modEntries;
        if (s2x_modsub::capture_all(modEntries) && !modEntries.empty())
        {
            const size_t baseBytes = out.size();
            auto ar = s2x_modsub::append_mod_entries(out, modEntries);
            if (ar.dropped_cap > 0 || ar.dropped_invalid > 0)
            {
                const char *topCls = "-";
                size_t topB64 = 0;
                for (const auto &me : modEntries)
                {
                    if (me.b64_data.size() >= topB64)
                    {
                        topB64 = me.b64_data.size();
                        topCls = me.class_path.c_str();
                    }
                }
                x0::logf(x0::LogLevel::Warn,
                         "vault.modsub_cap ok=0 kept=%zu drop_cap=%zu drop_bad=%zu mod_bytes=%zu base_bytes=%zu "
                         "top_cls=%s top_b64=%zu",
                         ar.appended, ar.dropped_cap, ar.dropped_invalid, ar.mod_bytes, baseBytes, lf_q(topCls).c_str(),
                         topB64);
            }
        }
    }

    payload = std::move(out);
    return true;
}

void client_start_upload(uint64_t seq, const std::string &hguid, const char *why)
{
    if (!x0::is_client() || !enabled())
        return;
    if (C.rs != RState::none)
        return;
    std::string payload;
    int wn = 0, pn = 0;
    long long money = 0;
    if (!client_capture(payload, wn, pn, money))
    {
        x0::logf("vault.upload ok=0 why=not_ready trigger=%s", why);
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
    C.txGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
    x0::logf("vault.upload act=start trigger=%s seq=%llu save=%s worn=%d pack=%d money=%lld bytes=%zu chunks=%zu", why,
             (unsigned long long)C.tx.id, sub8(C.txGuid).c_str(), wn, pn, money, payload.size(), C.tx.chunks.size());
    x0::io_urgent("vault");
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
    x0::io_urgent("vault");
}

struct WornRec
{
    int slot = 0;
    s2x_is::IState st;
};
struct PackRec
{
    long long n = 0;
    s2x_is::IState st;
};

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
        s2x_is::IState st;
        if (!s2x_is::decSid(f[2], st) || st.sid.empty())
            continue;
        if (f[0] == "W")
        {
            int slot = std::atoi(f[1].c_str());
            if (slot >= 1 && slot <= 16)
                worn.push_back({slot, std::move(st)});
        }
        else if (f[0] == "I")
        {
            long long n = std::strtoll(f[1].c_str(), nullptr, 10);
            if (n > 0)
                pack.push_back({n, std::move(st)});
        }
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

    int created = 0, createFail = 0, eqOk = 0, eqFail = 0;
    for (const auto &w : worn)
    {
        uint32_t uid = 0;
        if (!s2x_isn::create(ctr, w.st, 1, uid) || uid == 0)
        {
            ++createFail;
            x0::logf(x0::LogLevel::Warn, "vault.restore ok=0 act=create_worn sid=%s slot=%d", w.st.sid.c_str(), w.slot);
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
            x0::logf(x0::LogLevel::Warn, "vault.restore ok=0 act=create_pack sid=%s n=%lld", p.st.sid.c_str(), p.n);
        }
    }

    long long curMoney = 0;
    if (get_money(pw, curMoney) && curMoney != wantMoney)
        mod_money(pw, wantMoney - curMoney);

    if (modsub_on())
        s2x_modsub::restore_all(mods);
    else
        s2x_modsub::disarm_client_load_guard();

    ++C.restoresOk;
    x0::logf("vault.restore ok=1 src=%s save=%s worn=%d/%zu created=%d fail=%d wiped=%d wipe_fail=%d unreq=%d "
             "kept_q=%d mods=%zu money_from=%lld money_to=%lld",
             C.rSrc.c_str(), sub8(C.rGuid).c_str(), eqOk, worn.size(), created, createFail, wiped, wipeFail, unequipped,
             keptProtected, mods.size(), curMoney, wantMoney);
    return true;
}

void client_finish_restore(bool scheduleArchive)
{
    s2x_modsub::disarm_client_load_guard();
    C.rs = RState::none;
    C.rRx.abort();
    x0::screen_text_clear("vault");
    if (scheduleArchive)
        C.archiveAt = x0::now() + 3.0;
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
    if (f.size() < 3)
        return;
    const std::string &op = f[0];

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
            x0::io_urgent("vault");
        }
        else if (ar == AckRes::advanced)
            x0::io_urgent("vault");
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
            x0::io_urgent("vault");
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
        x0::io_urgent("vault");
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
        if (C.rs != RState::none)
            return;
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
            x0::logf("vault.upload ok=1 seq=%llu save=%s chunks=%zu", (unsigned long long)seq, sub8(C.txGuid).c_str(),
                     nChunks);
        }
        else if (ar == AckRes::advanced)
            x0::io_urgent("vault");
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
        client_start_upload(0, hg, "first_join_seed");
        x0::io_urgent("vault");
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
        }
        x0::io_urgent("vault");
        return;
    }
}

std::string client_out_vb()
{
    if (!x0::is_client())
        return {};
    double now = x0::now();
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
            x0::io_urgent("vault");
        }
        else if (C.stash.tx.due_kick(now))
            x0::io_urgent("vault");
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
            x0::io_urgent("vault");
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
                x0::io_urgent("vault");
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
        x0::io_urgent("vault");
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
            x0::io_urgent("vault");
        }
        else if (!safeToUpload)
        {
            x0::logf("stash.close act=skip why=not_synced synced=%d ver=%llu applied=%llu", C.stash.synced ? 1 : 0,
                     (unsigned long long)C.stash.ver, (unsigned long long)C.stash.appliedVer);
            x0::io_urgent("vault");
        }
        else if (!C.stash.liveSnap.empty() && C.stash.liveSnap != C.stash.openSnap)
        {
            client_start_stash_upload(C.stash.liveSnap);
        }
        else
        {
            x0::io_urgent("vault");
        }
    }
}

void client_tick()
{
    double now = x0::now();
    client_stash_tick(now);
    if (!enabled())
        return;

    if (C.tx.on)
    {
        if (C.tx.timed_out(now) || x0::peer().state != x0::Peer::up)
        {
            x0::logf(x0::LogLevel::Warn, "vault.upload ok=0 why=timeout_or_left seq=%llu", (unsigned long long)C.tx.id);
            C.tx.reset();
        }
        else if (C.tx.due_kick(now))
            x0::io_urgent("vault");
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
        x0::io_urgent("vault");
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
            x0::io_urgent("vault");
        }
        return;
    }

    if (C.archiveAt > 0 && now >= C.archiveAt)
    {
        C.archiveAt = 0;
        s2m_save::vaultArchiveSave();
        x0::log("vault.archive act=scheduled");
    }
}

void init()
{
    cloud_init_worker();
    x0::hot::on_shutdown([] { cloud_shutdown_worker(); });
    cloud_restore_on_boot();
    s2x_modsub::init();
    x0::own_tag(x0::Mod::save, "VA", [] { return host_out_va(0); });
    x0::own_tag_hub(x0::Mod::save, "VA", [](int v) { return host_out_va(v); });
    x0::own_tag(x0::Mod::save, "VB", [] { return client_out_vb(); });
    x0::own_tag(x0::Mod::save, "SS", [] { return host_out_ss(); });
    x0::own_tag(x0::Mod::save, "SC", [] { return client_out_sc(); });
    x0::on_tag_view(x0::Mod::save, "VB", [](std::string_view val, const x0::Snap &, int v) { host_in_vb(v, val); });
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
        const uint64_t hSeq = H.nextSeq;
        const uint64_t cSeq = C.nextSeq;
        std::string ckey = std::move(C.ckey);
        H = HostState{};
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

void host_on_load(const std::string &hguid)
{
    if (!x0::is_host())
        return;
    cloud_restore_on_boot();
    if (enabled())
    {
        H.curGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
        x0::logf("vault.host_load save=%s", sub8(H.curGuid).c_str());
    }
    if (stash_on())
    {
        H.stash.isOpen = false;
        host_release_lock("host_on_load");
        std::string saved;
        if (tok_ok(hguid, 40) && x0::read_text(vault_dir() + wide(hguid) + L"_stash.txt", saved) &&
            saved.rfind("S1", 0) == 0)
        {
            H.stash.payload = std::move(saved);
            ++H.stash.ver;
            H.stash.hostAppliedVer = 0;
            x0::logf("stash.host_load ok=1 save=%s ver=%llu items=%d", sub8(hguid).c_str(),
                     (unsigned long long)H.stash.ver, count_recs(H.stash.payload));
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
        x0::write_text(vault_dir() + stashName, H.stash.payload, true);
        cloud_mirror_async(L"vault\\" + stashName, H.stash.payload);
        x0::logf("stash.host_save ok=1 save=%s ver=%llu items=%d", sub8(hguid).c_str(), (unsigned long long)H.stash.ver,
                 count_recs(H.stash.payload));
    }
    if (!enabled())
        return;
    H.curGuid = tok_ok(hguid, 40) ? hguid : std::string("latest");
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
    C.rAt = x0::now();
    C.archiveAt = 0;
    C.tx.reset();
    x0::logf("vault.restore act=arm save=%s hs=%d kh=%d old_pawn=0x%llx", sub8(C.rGuid).c_str(), hs, kh,
             (unsigned long long)C.oldPawn);
}

void client_push_now(const std::string &why)
{
    if (!x0::is_client() || !enabled())
        return;
    if (x0::peer().state != x0::Peer::up)
        return;
    client_start_upload(0, "latest", why.c_str());
}

bool client_upload_busy()
{
    return x0::is_client() && ((enabled() && C.tx.on) || (stash_on() && C.stash.tx.on));
}

bool client_restore_pending()
{
    return x0::is_client() && enabled() && C.rs != RState::none;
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
