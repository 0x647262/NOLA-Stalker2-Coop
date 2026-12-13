#pragma once
#include "nola_loglevel.h"
#include "s2m_digest_logic.h"
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace s2m_save
{
using Id = uint64_t;
using Counts = std::map<std::string, int>;

struct V3
{
    double x = 0, y = 0, z = 0;
};

struct QuestResult
{
    bool ok = true;
    int r = -1;
    std::string why;
    bool hasWhy = false;
};

struct Pair
{
    enum Kind : uint8_t
    {
        none = 0,
        force,
        yes,
        table
    } kind = none;
    uint64_t serial = 0;
    int hs = 0;
    int kh = 0;
    std::string cid;
    std::string wp;
    double at = 0;
};

struct CsWait
{
    double at = 0;
    std::optional<std::string> sig;
    Pair tag;
    std::optional<double> okAt;
    bool emHeld = false;
};

struct RbWait
{
    double at = 0;
    Id addr = 0;
    int n = -1;
    std::optional<double> readyAt;
};

struct BootRec
{
    std::optional<std::string> cid;
    int n = 0;
    Id addr = 0;
    std::optional<std::string> wc;
    bool done = false;
};

// A held quest event with its host identity; seq 0 = unindexed (no #J tag, boot-time Q.pend).
struct QEv
{
    std::string ev;
    uint64_t ep = 0;
    uint64_t seq = 0;
};

struct QState
{
    Counts ap;
    bool apInit = false;
    std::optional<Id> apAddr;
    std::optional<std::string> apCid;
    std::optional<std::string> apW;
    bool apFresh = false;
    bool csDirty = false;
    std::optional<Counts> csSnap;
    std::optional<CsWait> csWait;
    std::optional<std::vector<QEv>> csQueue;
    std::optional<Counts> csAhead;
    std::optional<int> csRefused;
    bool csBlind = false;
    int csLoads = 0;
    // The catch-up replay is done for this host log position ("<peer>/<events>"); cuDone and cuKey reset together.
    bool cuDone = false;
    std::string cuKey;
    std::optional<std::string> cuStale;
    double cuStaleAt = 0;
    std::optional<BootRec> bootRec;
    std::optional<Id> csAddr;
    double csNext = 0;
    bool csNextSet = false;
    std::string csPeerWas;
    bool csLeave = false;
    std::optional<double> csAt;
    std::optional<int> csBase;
    std::optional<double> n7SavedAt;
    Pair n7Pair;
    double gapChk = 0;
    int gapN = 0;
    double gapAt = 0;
    std::optional<RbWait> rbWait;
    std::optional<std::vector<QEv>> rbQueue;
    // Host identity of applied quest events: log index `seq` in epoch `evAppliedEp`. Events at or below `evBase`
    // are inside the loaded save (see ev_covered); evBase = UINT64_MAX when the loaded save's kh is unknown.
    std::unordered_set<uint64_t> evApplied;
    uint64_t evAppliedEp = 0;
    uint64_t evBase = 0;
    int applied = 0;
    int skipped = 0;
    std::map<long long, double> seen;
    double seenPruneAt = -10;
    int rx = 0;
    bool csRb = false;
    bool cs1Warn = false;
    bool qlOk = false;
    std::optional<double> qlT0;
    bool rbCheckPending = false;
    bool rbAddrKnown = false;
    bool lvOn = false;
    double lvAt = 0;
};

// Client autosave hold: quest events wait while a save flush is pending or queued.
inline bool ev_held(const QState &Q)
{
    return Q.csWait || (Q.csQueue && !Q.csQueue->empty());
}

// A new host epoch renumbers the log, so the applied seqs of the old epoch are forgotten.
inline void ev_sync_epoch(QState &Q, uint64_t ep)
{
    if (Q.evAppliedEp == ep)
        return;
    Q.evApplied.clear();
    Q.evAppliedEp = ep;
}

// True when an indexed seq lies above the loaded save. Untagged events (seq 0) are never above it, and an unknown base
// (UINT64_MAX) counts every indexed seq as above it.
inline bool above_base(const QState &Q, uint64_t seq)
{
    return seq > 0 && (Q.evBase == UINT64_MAX || seq > Q.evBase);
}

// Records one applied event: the string count feeds qgap "have"; an indexed event above the base also takes its seq.
inline void ev_mark(QState &Q, const std::string &ev, uint64_t ep, uint64_t seq)
{
    Q.ap[ev] += 1;
    if (above_base(Q, seq))
    {
        ev_sync_epoch(Q, ep);
        Q.evApplied.insert(seq);
    }
}

// True when this delivery must be skipped as already covered. Tagged events at or below a known evBase are inside the
// loaded save, so the save's string counts decide. Above the base each (ep, seq) applies once while the same string at
// another seq applies again; an unknown base never falls back to string counts for tagged events. Untagged events (seq
// 0) carry no identity: only a #S ahead-count can cover them. A #S ahead-count, when present, covers one occurrence and
// is consumed here. Callers must sync Q.ap to the current pawn (applied()) first.
inline bool ev_covered(QState &Q, const std::string &ev, uint64_t ep, uint64_t seq)
{
    if (seq > 0 && !above_base(Q, seq))
    {
        auto it = Q.ap.find(ev);
        return it != Q.ap.end() && it->second > 0;
    }
    if (seq > 0)
    {
        ev_sync_epoch(Q, ep);
        if (Q.evApplied.count(seq))
            return true;
    }
    if (Q.csAhead && Q.csAhead->count(ev) && (*Q.csAhead)[ev] > 0)
    {
        (*Q.csAhead)[ev] -= 1;
        ev_mark(Q, ev, ep, seq);
        return true;
    }
    return false;
}

// Loaded-save kh the client #EV cursor seeds from, or -1 while the seed must wait. A recorded kh seeds at once and a
// cursor already seeded keeps its value. The 0 fallback, for a vault that never records a kh, waits until the pawn is
// in the world, no load is holding and no vault restore runs: a joiner's host save may still be on its way.
inline int64_t ev_cli_seed_kh(int loadedKh, int64_t seededKh, bool hasPawn, bool loadHold, bool rbReady, bool vaultBusy)
{
    if (loadedKh >= 0)
        return loadedKh;
    if (seededKh >= 0)
        return seededKh;
    if (!hasPawn || loadHold || !rbReady || vaultBusy)
        return -1;
    return 0;
}

// First blocking gate while ev_cli_seed_kh() returns -1, or "" when a seed is ready (exact biconditional).
inline const char *ev_cli_wait_why(int loadedKh, int64_t seededKh, bool hasPawn, bool loadHold, bool rbReady,
                                   bool vaultBusy)
{
    if (loadedKh >= 0 || seededKh >= 0)
        return "";
    if (!hasPawn)
        return "pawn";
    if (loadHold)
        return "lshold";
    if (!rbReady)
        return "rb";
    if (vaultBusy)
        return "vault";
    return "";
}

// Order-independent digest of quest-event counts. Each event string folds in with its positive count, so zero entries
// add nothing. The host's quest log and the client's applied counts both hash through here.
template <typename CountMap> inline uint64_t applied_digest(const CountMap &counts)
{
    uint64_t h = 0;
    for (const auto &kv : counts)
        if (kv.second > 0)
            h = s2m::digest::set_add(h, s2m::digest::fnv64_i64(kv.second, s2m::digest::fnv64_str(kv.first)));
    return h;
}

// Digest of a host quest log: equal event strings count together before hashing as applied_digest does.
template <typename Log, typename EvOf> inline uint64_t applied_digest_log(const Log &log, EvOf evOf)
{
    std::map<std::string_view, int> counts;
    for (const auto &x : log)
        ++counts[evOf(x)];
    return applied_digest(counts);
}

class Env
{
  public:
    virtual ~Env() = default;
    virtual double now() = 0;
    virtual double flag(const char *key, double def) = 0;
    virtual std::string flagText(const char *key, const char *def) = 0;
    virtual bool isHost() = 0;
    virtual bool coop()
    {
        return true;
    }
    virtual void log(const std::string &line) = 0;
    virtual void log(nola::LogLevel, const std::string &line)
    {
        log(line);
    }
    virtual void screen(const char *, const std::string &, double)
    {
    }
    virtual void screenClear(const char *)
    {
    }
    virtual bool readText(const std::string &name, std::string &out) = 0;
    virtual bool writeText(const std::string &name, const std::string &text) = 0;
    virtual bool writeBin(const std::string &name, const std::string &bytes) = 0;
    virtual bool readAbs(const std::string &path, std::string &out, bool bin) = 0;
    virtual bool writeAbs(const std::string &path, const std::string &bytes) = 0;
    virtual bool statTail(const std::string &path, long long &size, std::string &tail16) = 0;
    virtual void statTailInvalidate(const std::string & /*path*/)
    {
    }
    struct SvScanResult
    {
        bool ok = false;
        std::vector<std::string> names;
        std::map<std::string, std::string> sigs;
    };
    virtual bool svScanStart(uint64_t &seq)
    {
        seq = 0;
        return false;
    }
    virtual bool svScanPoll(uint64_t /*seq*/, bool &done, SvScanResult &out)
    {
        done = false;
        out = {};
        return false;
    }
    virtual bool saveInfo(std::string &dir, std::string &stamp, std::string &plat, std::string &newest) = 0;
    virtual bool saveInfoNoNewest(std::string &dir, std::string &stamp, std::string &plat)
    {
        std::string nw;
        return saveInfo(dir, stamp, plat, nw);
    }
    virtual std::string saveList() = 0;
    virtual std::string saveFolder()
    {
        return "SaveGames";
    }
    virtual std::string dateText() = 0;

    virtual std::string sxHost(int kh) = 0;
    virtual bool sxSnap(Id pawn, const std::string &sids, const std::string &wc, std::string &id, int &n, double &money,
                        std::string &hand, bool &reused, std::string &err) = 0;
    virtual std::string sxGet(std::string &id, double &money, std::string &items, std::string &qs, std::string &hand,
                              std::string &w) = 0;
    virtual bool sxWorn(std::string &out)
    {
        out.clear();
        return false;
    }
    virtual bool worn(Id, std::string &out)
    {
        out.clear();
        return false;
    }
    virtual bool unequip(Id, int, std::string &err)
    {
        err = "sem api";
        return false;
    }
    virtual bool equip(Id, const std::string &, int, std::string &err)
    {
        err = "sem api";
        return false;
    }
    virtual bool sxMark(const std::string &id, const std::string &state) = 0;
    virtual bool sxWant(const std::string &id) = 0;
    virtual std::string sxIn(const std::string &id, std::string &detail) = 0;
    virtual bool sxInstall(const std::string &id, std::string &guid, int &kh, std::string &cid, std::string &err) = 0;
    virtual bool sxUndo(const std::string &guid) = 0;
    virtual bool wpFreeze(int, int, std::string &, std::string &err)
    {
        err = "unsupported";
        return false;
    }
    virtual bool wpFreezeGuid(int hs, int kh, const std::string &, std::string &guid, std::string &err)
    {
        return wpFreeze(hs, kh, guid, err);
    }
    virtual bool wpFreezeStart(int hs, int kh, const std::string &wantGuid, uint64_t &seq, std::string &guid,
                               std::string &err)
    {
        seq = 0;
        return wpFreezeGuid(hs, kh, wantGuid, guid, err);
    }
    virtual bool wpFreezePoll(uint64_t, bool &done, bool &ok, std::string &guid, std::string &err)
    {
        done = false;
        ok = false;
        guid.clear();
        err.clear();
        return false;
    }
    virtual bool wpTake(const std::string &, int &, int &, std::string &, long long &, std::string &err)
    {
        err = "unsupported";
        return false;
    }
    virtual bool wpLast(std::string &, std::string &, int &, int &)
    {
        return false;
    }
    virtual bool lsholdBusy()
    {
        return false;
    }
    virtual void lsholdRearm()
    {
    }
    virtual void vaultHostLoad(const std::string &)
    {
    }
    // The loaded save carries a usable NolaMeta envelope, so vaultHostLoad() may run before the quest rollback
    // check settles (the load replaces the log that check would cut).
    virtual bool vaultHostMetaReady(const std::string &)
    {
        return false;
    }
    // The host's current timeline kh (-1 unknown), for the link identity peers log.
    virtual void linkTimeline(int)
    {
    }
    virtual void vaultHostSave(const std::string &)
    {
    }
    virtual bool vaultRestorePending()
    {
        return false;
    }
    virtual bool wspStart(const std::string &, const std::string &, const std::string &, bool, bool, std::string &err)
    {
        err = "unsupported";
        return false;
    }
    virtual std::string wspPoll(std::string &detail)
    {
        detail.clear();
        return "none";
    }
    virtual void wspCancel()
    {
    }

    virtual Id localPawn() = 0;
    virtual bool pawnAlive(Id pw)
    {
        (void)pw;
        return true;
    }
    virtual bool hp(Id pawn, double &out) = 0;
    virtual bool movementMode(Id pawn, int &out) = 0;
    virtual bool setMovementMode(Id pawn, int mode) = 0;
    virtual bool location(Id pawn, V3 &out) = 0;
    virtual bool localPos(V3 &out) = 0;
    virtual bool money(Id pawn, double &out) = 0;
    virtual bool modifyMoney(Id pawn, long long delta) = 0;
    virtual bool itemCount(Id pawn, const std::string &sid, int &out) = 0;
    virtual bool ammoLoaded(Id, const std::string &, int &)
    {
        return false;
    }
    virtual bool createItem(const std::string &sid, int n, std::string &err) = 0;
    virtual bool forcedAutoSave(std::string &err) = 0;
    virtual bool joinAutoSave(std::string &err) = 0;
    virtual bool loadLastSave(std::string &err) = 0;
    virtual int loadBegins(std::string &guid) = 0;

    virtual bool part(const char *tag, std::string &out) = 0;
    virtual int peerState() = 0;
    virtual bool peerLiveFalse() = 0;
    virtual int peerSessions() = 0;
    virtual bool remotePos(V3 &out) = 0;

    virtual QuestResult questApply(const std::string &kind, const std::optional<std::string> &a,
                                   const std::optional<std::string> &b, const std::optional<std::string> &c,
                                   const std::optional<std::string> &sid, bool live) = 0;
    virtual void rbDone(const std::string &why) = 0;
    virtual int hostLogSize() = 0;
    virtual std::optional<long long> hostGen() = 0;
    virtual void qiReset() = 0;
    virtual bool questTableOn() = 0;
    virtual bool isQuestItem(const std::string &sid) = 0;
    virtual void itemRemove(const std::string &sid, int n) = 0;
    virtual bool itemsBusy() = 0;
    virtual int questsHeld() = 0;
    virtual bool cineFrozen() = 0;
    virtual bool cineJoinBusy() = 0;
    virtual bool uiBusy()
    {
        return false;
    }
    virtual bool downed() = 0;
    virtual bool emNoSave() = 0;
    virtual void emSaveBegin(const char * /*why*/)
    {
    }
    virtual void emSaveEnd(const char * /*why*/)
    {
    }
    virtual bool leaveStoreOk()
    {
        return true;
    }
    virtual bool lsHostUp() const
    {
        return true;
    }
    virtual void leashSet(const std::string &name, double m, double secs, const std::string &why, bool hard) = 0;
    virtual void leashDrop(const std::string &name, const std::string &why) = 0;
    virtual bool leashPull(const std::string &name, double m, double secs, const std::string &why) = 0;
};

enum PeerSt : int
{
    peerNone = 0,
    peerUp = 1,
    peerSilent = 2
};

void bind(Env *env);
Env *env();
QState &qs();
void reset();
void roleChanged();
void host_session_end();
void setLootSids(std::vector<std::string> sids);
const std::vector<std::string> &lootSids();

void joinTick();
void kitTick();
void questIn();
void csTick();
void n7Tick();
std::string csOut();
std::string n7B();
std::string n7HL();
Counts &applied();
bool qlSettled();
bool n7Rw(const std::string &quest);
void n7Follow();
bool n7Idle();
bool joinBusy();
int leaveAsk(std::string &why);
bool leaveWait();
bool joinPending();
void n7DieFollow();
void n7Go(const std::string &v);
void vaultArchiveSave();
void tick100();
void tick100_join();
void tick100_mid();
void tick100_kit();
std::string status();
} // namespace s2m_save
