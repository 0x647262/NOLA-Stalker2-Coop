// Internal declarations shared by the .cpp files of this module.
// Each definition lives in exactly one owning .cpp; the other .cpp files
// only see these declarations.
#pragma once

#include "s2m_items.h"
#include "s2m_worn.h"
#include "s2m_equip_parse.h"
#include "s2x_extern.h"
#include "s2x_hot_logic.h"
#include "nola_diag.h"
#include "nola_parse.h"
#include "nola_time.h"
#include "s2m_items_a4_logic.h"
#include "s2m_items_cl_logic.h"
#include "s2m_items_drop_logic.h"
#include "s2m_items_ground_logic.h"
#include "s2m_quest_pickup.h"
#include "s2m_quest_share_logic.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <stdexcept>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// Optional vault cloud hooks. When the vault module is absent the linker aliases these to the
// no-op stubs defined by the module that owns the item state.
extern "C"
{
    void s2m_vault_cloud_mirror_file(const char *rel);
    void s2m_vault_cloud_ensure_restored();
}

namespace s2m_items
{

namespace pure
{
std::string numStr(double v);
std::string stripWs(const std::string &s);
long long qgGive(long long n, long long tot, long long have);
std::string qgKey(const char *kind, const std::string &src, const std::string &sid, long long n, long long tot,
                  const std::string &who);
bool qgParse(const std::string &k, std::string &kind, std::string &src, std::string &sid, long long &n, long long &tot,
             std::string &who);
std::vector<XItem> xItems(const std::string &s);
std::vector<SignItem> signItems(const std::string &s);
std::vector<XItem> starItems(const std::string &s);
std::string stripGuid(const std::string &op);
bool idCoords(const std::string &id, double &x, double &y, double &z);
void ssOps(Counts &led, const std::string &ops);
std::string ssText(const Counts &led);
std::vector<std::string> nodeBits(const std::string &prefix, const std::string &sid, long long n);
std::vector<std::string> ylChunks(std::string txt);

// A corpse carries several interaction components at once. The single-click search prompt
// (UDeadBody) competes with the hold prompt that picks the body up (UDeadBodyHoldComponent) for
// the first interaction slot: whichever component became active first owns the tap, so the search
// has to be activated before the hold prompt is (re-)activated.
enum class InterRole : int
{
    Other = 0,
    Search = 1,
    Drag = 2,
    LiveNpc = 3,
    Container = 4, // the item-container prompt (ItemContainerInteractionComponent), not a quest or examine prompt
};

// MaxHP window clTick uses to recognize a freshly spawned proxy corpse. ObjPrototype
// VitalParams::MaxHP for the proxy has to stay inside it or the spawn times out; the sweep
// recognizes its own corpses by the exact sentinel.
inline constexpr double kProxyHp = 5000.0;
inline constexpr double kProxyHpMin = 4000.0;
inline constexpr double kProxyHpMax = 6000.0;

inline bool interHas(const std::string &s, const char *part)
{
    return s.find(part) != std::string::npos;
}

inline InterRole interRole(const std::string &cls)
{
    if (interHas(cls, "NPCComponent") || interHas(cls, "DialogComponent"))
        return InterRole::LiveNpc;
    if (interHas(cls, "DeadBodyHold") || interHas(cls, "DragDeadBody"))
        return InterRole::Drag;
    if (interHas(cls, "DeadBody"))
        return InterRole::Search;
    if (interHas(cls, "ItemContainerInteraction"))
        return InterRole::Container;
    return InterRole::Other;
}

constexpr const char *interRoleName(InterRole r)
{
    switch (r)
    {
    case InterRole::Search:
        return "search";
    case InterRole::Drag:
        return "drag";
    case InterRole::LiveNpc:
        return "npc";
    case InterRole::Container:
        return "container";
    case InterRole::Other:
        break;
    }
    return "other";
}

struct InterOp
{
    int slot = 0;
    bool on = true;
};

// Activation plan for a corpse that holds loot. The state the game itself uses for such a body is the search
// prompt alone: the pickup hold and the item-container prompt are off, and a corpse with both a search and a pickup
// hold active does not loot on a tap (the tap walks the components in order and lands on the hold). So the plan only
// enables the search; a hold or item-container prompt that is active next to it is switched off, never switched on.
// Any other component (a quest or examine prompt the game enabled) is left as it is.
// That is done when the search had to be enabled, and with `forceOrder` (first arming of a bound corpse) also when
// the search is already active. A body without any search component (a mutant) is looted through its other
// component, which is enabled when the game left it off. Live NPC talk/trade components are never touched.
inline std::vector<InterOp> interPlan(const std::vector<InterRole> &roles, const std::vector<bool> &active, bool on,
                                      bool forceOrder = false)
{
    std::vector<InterOp> ops;
    const size_t n = roles.size();
    auto isActive = [&](size_t i) { return i < active.size() && active[i]; };
    if (!on)
    {
        for (size_t i = 0; i < n; ++i)
            if (roles[i] != InterRole::Search && isActive(i))
                ops.push_back({(int)i, false});
        return ops;
    }
    bool hasSearch = false, needSearch = false;
    for (size_t i = 0; i < n; ++i)
        if (roles[i] == InterRole::Search)
        {
            hasSearch = true;
            needSearch = needSearch || !isActive(i);
        }
    if (!hasSearch)
    {
        for (size_t i = 0; i < n; ++i)
            if (roles[i] == InterRole::Other && !isActive(i))
                ops.push_back({(int)i, true});
        return ops;
    }
    // Off first, so the search registers ahead of anything left on.
    if (needSearch || forceOrder)
        for (size_t i = 0; i < n; ++i)
            if ((roles[i] == InterRole::Drag || roles[i] == InterRole::Container) && isActive(i))
                ops.push_back({(int)i, false});
    for (size_t i = 0; i < n; ++i)
        if (roles[i] == InterRole::Search && !isActive(i))
            ops.push_back({(int)i, true});
    return ops;
}

// Equipped items that no other source counts. `extra` is the "slot=sid,slot=sid" list of equipped items; a slot whose
// item uid (`slotUid`, indexed by slot) is already one of the inventory's instances (`held`) is the same item, so it
// is left out, but only when `confirm(sid)` agrees (empty: always): the other count source has to account for every
// instance of that sid too, or leaving the slot out would make an equip read as a drop. `dropped` (optional)
// receives the left-out "slot=sid" entries.
inline std::string wornExtraUnique(const std::string &extra, const std::vector<uint32_t> &slotUid,
                                   const std::set<uint32_t> &held, std::string *dropped = nullptr,
                                   const std::function<bool(const std::string &)> &confirm = {})
{
    std::string kept;
    size_t p = 0;
    while (p < extra.size())
    {
        size_t e = extra.find(',', p);
        const std::string t = extra.substr(p, e == std::string::npos ? std::string::npos : e - p);
        p = e == std::string::npos ? extra.size() : e + 1;
        const size_t q = t.find('=');
        long slot = -1;
        if (q != std::string::npos && q > 0)
        {
            char *end = nullptr;
            slot = std::strtol(t.c_str(), &end, 10);
            if (end != t.c_str() + q)
                slot = -1;
        }
        const bool dup = slot >= 0 && (size_t)slot < slotUid.size() && held.count(slotUid[(size_t)slot]) != 0 &&
                         (!confirm || confirm(t.substr(q + 1)));
        std::string *dst = dup ? dropped : &kept;
        if (!dst)
            continue;
        if (!dst->empty())
            *dst += ",";
        *dst += t;
    }
    return kept;
}

// Number of search components that are switched off. On a corpse whose interactions were already
// armed this is the loss the game causes by itself (a zombie body kept the pickup hold and lost the
// search prompt while nothing of ours had switched it off).
inline int interSearchOff(const std::vector<InterRole> &roles, const std::vector<bool> &active)
{
    int off = 0;
    for (size_t i = 0; i < roles.size(); ++i)
        if (roles[i] == InterRole::Search && !(i < active.size() && active[i]))
            ++off;
    return off;
}
} // namespace pure

namespace detail
{

using namespace pure;

extern Env *g_env;
std::string sf(const char *fmt, ...);
bool isW(char c);
bool isD(char c);
bool allOf(const std::string &s, bool (*f)(char));
std::vector<std::string> splitAll(const std::string &s, char sep);
std::vector<std::string> splitNE(const std::string &s, char sep);
std::vector<std::string> lines(const std::string &text);
bool has(const std::string &s, const char *p);
std::string lld(long long v);
double sq(double v);
template <class M> int cnt(const M &m)
{
    return (int)m.size();
}
Env &E();
double F(const char *k, double d);
long long FI(const char *k, double d);
bool FON(const char *k);
bool HOST();
const char *ROLE();
inline const char *qgMineFile()
{
    return HOST() ? "qshare_mine.txt" : "client_qshare_mine.txt";
}
enum class InvWhere : int
{
    Pawn = 0,
    Container = 1,
    Ground = 2,
};
constexpr int inv_where_id(InvWhere w)
{
    return static_cast<int>(w);
}
constexpr const char *inv_where_name(int w)
{
    switch (static_cast<InvWhere>(w))
    {
    case InvWhere::Pawn:
        return "pawn";
    case InvWhere::Container:
        return "container";
    case InvWhere::Ground:
        return "ground";
    }
    return "unknown";
}
constexpr const char *inv_where_name(InvWhere w)
{
    return inv_where_name(inv_where_id(w));
}
constexpr const char *inv_ui_state_name(int s)
{
    switch (s)
    {
    case 0:
        return "none";
    case 1:
        return "hidden";
    case 2:
        return "visible";
    case 3:
        return "unreadable";
    }
    return "unknown";
}
using nola::lf_q;
void LOG(const std::string &s);
void LOGW(const std::string &s);
void LOGD(const std::string &s);
void LOGE(const std::string &s);
double NOW();
std::string ST();
bool VAL(Obj o);
bool PART(const char *tag, std::string &out);
bool PARTV(const char *tag, std::string &out, int v);
std::string vTok(int v);
struct GFindDiag
{
    int nCls = 0, nMeshRej = 0, nDistRej = 0, nAmbig = 0;
    double bestDist = -1.0;
    std::string bestRej, bestMesh;
    std::string spot;   // spawn point the key resolves to, empty when none
    int nSpotCands = 0; // visible unbound items that belong to that spawn point
};
struct DropBindDiag
{
    int nCand = 0, nBefore = 0, nDistRej = 0, nMeshRej = 0;
    double bestDist = -1.0;
    std::string bestMesh;
};
struct Taken
{
    bool loaded = false;
    std::set<std::string> set;
    std::vector<std::string> list;
    uint64_t gen = 0;
    uint64_t epoch = 0;     // host: bumped on every taken.txt reload; mirrored on #X as g=<epoch>
    uint64_t peerEpoch = 0; // client: last host epoch seen on #X (0 = none yet)
    // Keys added by a live take of this session, with the epoch (host: `epoch`, client: `peerEpoch`) they were
    // added in. A key loaded from taken.txt, or synced as part of the ledger, has no entry.
    std::unordered_map<std::string, uint64_t> born;
    bool mineLoaded = false;
    std::set<std::string> mine;
    std::optional<std::string> cid;
};
struct LootReply
{
    long long seq = 0;
    std::string id, str;
    std::optional<double> at;
};
struct LootReq
{
    long long seq = 0;
    std::string id;
    double untilT = 0;
};
struct Loot
{
    bool init = false;
    long long seq = 0;
    std::map<double, double> done, applied;
    std::set<std::string> given, qkeep;
    std::string corpses;
    std::optional<LootReq> req;
    bool keyDown = false;
    double lastScan = 0;
    std::deque<LootReply> replyQ;
    long long xi = 0;
    double xAt = 0;
    double xWinAt = -1e9;
    double xFastUntil = -1e9;
    uint8_t prevLoadingMask = 0; // bit v set while view v was loading at the last host tick
    double tkLogAt = -1e9;
    int tkLogBatch = 0;
    std::string xCached;
    std::deque<std::pair<std::string, double>> xUrgent;
    long long xBatches = 0;
    long long xSuppressed = 0;
    size_t xPeakBytes = 0;
    double reqSeen = 0;
    std::optional<double> latchUsed;
    bool hotIn = false;
};
struct TOut
{
    std::string id;
    double untilT = 0;
};
struct GCand
{
    Obj o = 0;
    std::string cls, local, dkey;
    double x = 0, y = 0, z = 0, t = 0;
    std::optional<std::string> mesh;
};
struct GOut
{
    std::string e;
    double untilT = 0;
};
struct GTake
{
    std::string e;
    double untilT = 0;
};
struct GPend
{
    double x = 0, y = 0, z = 0;
    std::string cls, mesh, e;
    double untilT = 0, nextT = 0;
};
struct Ground
{
    struct Copy
    {
        std::string local, cls, mesh;
        V3 pos;
    };
    struct SweepKey
    {
        std::string raw, body, cls, mesh;
        double x = 0, y = 0, z = 0;
    };
    long long seq = 0;
    std::map<std::string, GCand> cand;
    std::vector<GOut> out;
    std::vector<GTake> takes;
    std::map<std::string, double> seen;
    std::vector<GPend> pend;
    std::map<std::string, Copy> used;
    std::unordered_set<std::string> usedLocal;
    std::map<std::string, Copy> gone;
    std::string wk;
    double sweepAt = 0;
    uint64_t sweepTkGen = UINT64_MAX;
    std::vector<SweepKey> sweepKeys;
    double dupAt = -1e9;
    long long dupN = 0;
    double unblockAt = -1e9;
    long long unblockN = 0;
    s2m_items::ground::SpTable spots; // static loot spawn points, loaded on first use
    bool spotsLoaded = false;
    s2m_quest_pickup::Table qpick; // quest pickups only the host collects, loaded on first use
    bool qpickLoaded = false;
};
struct ContRow
{
    std::string sid;
    std::string kind, cls; // diagnostic only: s2u_cont.tsv row kind/class
    double x = 0, y = 0, z = 0;
};
struct ItOutE
{
    double t = 0;
    std::string s;
};
struct It
{
    long long seq = 0;
    std::vector<ItOutE> list;
    std::map<double, double> seen;
    std::optional<double> pruneAt;
    std::deque<std::string> run;
    long long sent = 0, applied = 0;
    bool contLoaded = false;
    bool contLogged = false;
    std::vector<ContRow> cont;
};
struct Pt
{
    std::set<std::string> applied, base;
    double checkAt = 0;
    bool init = false;
    size_t ix = 0;
    std::vector<std::string> retry;
};
struct LsRow
{
    double x = 0, y = 0, z = 0;
};
struct CkRow
{
    double x = 0, y = 0, z = 0;
    std::set<std::string> set;
};
struct LsRead
{
    std::string sid, id;
    double ta = 0;
    bool body = false;
};
struct LsHold
{
    Counts snap;
    Counts last;
    bool hasLast = false;
    bool openActive = false;
    uint64_t lru = 0;
};
struct Ls
{
    static constexpr size_t kHoldCap = 64;
    std::map<std::string, std::string> canon, mine, cb;
    std::set<std::string> done, rc, emp;
    size_t ix = 0;
    std::map<std::string, bool> nog;
    std::map<std::string, LsHold> hold;
    std::map<std::string, Counts> tookBySid;
    uint64_t holdTick = 0;
    uint64_t throwSeq = 0;
    uint64_t worldEpoch = 0;
    double at = 0;
    int err = 0;
    std::optional<LsRead> crd;
    bool rowsLoaded = false;
    std::map<std::string, LsRow> rows;
    bool ckLoaded = false;
    double ckAt = 0;
    std::map<std::string, CkRow> ck;
};
struct ClW
{
    double x = 0, y = 0, z = 0;
    std::string str;
    long long ver = 0;
    bool block = false;
};

struct Lock
{
    Obj widget = 0;
    uint64_t snapAddr = 0; // diagnostic only: pawn address at the container snapshot
    std::optional<std::string> mine, denied, psid;
    std::optional<Counts> psnap;
    Counts wornSnap;
    bool hasWorn = false;
    bool psnapInf = false;
    long long denies = 0, grants = 0;
    double toastAt = -1e9;
    std::optional<Counts> cfirst, clast, plast;
    Counts plastWorn;
    bool hasPlastWorn = false;
    Counts ceq, cpre;
    size_t cix = 0;
    std::optional<std::vector<s2x_is::Inst>> pinst;
    std::vector<s2x_is::Inst> winst;
};
struct SsHist
{
    double t = 0;
    std::string op;
};
struct SsYl
{
    std::vector<std::string> chunks, hashes;
    size_t rr = 0;
};
struct SsOpen
{
    std::string id;
    Counts snap;
    Counts wornSnap;
    bool hasWorn = false;
    std::optional<std::string> guid;
};
struct Ss
{
    bool init = false;
    Counts led;
    long long seq = 0;
    std::vector<ItOutE> out;
    std::map<double, double> seen;
    std::optional<double> pruneAt;
    std::vector<SsHist> hist;
    std::optional<SsYl> yl;
    std::optional<uint64_t> addr;
    double addrAt = 0;
    long long addrN = 0;
    std::optional<SsOpen> open;
    double rbAt = 0;
    std::optional<uint64_t> rbAddr, fillAddr;
    std::optional<std::string> ylSeen;
    bool ylOk = false;
    bool boxLoaded = false;
    Counts box;
    bool suppressedLog = false;
};
struct ApPlace
{
    std::string sid;
    std::string proto;
    double x = 0, y = 0, z = 0;
    bool single = false;
};
struct ApTrack
{
    std::optional<int> place;
    bool done = false;
    std::optional<double> pd;
};
struct ApTake
{
    double until = 0;
    int count = 0;
    int myCount = 0;
};
struct AuthArt
{
    std::string hostKey;
    std::string actorName;
    Obj o = 0;
    std::string sid;
    std::string cls;
    V3 pos;
    V3 moveLogPos;
    double t = 0;
    bool revealed = true;
    std::vector<V3> hopPoints;
    double fleeAt = -1e9;
    bool weird = false;
    bool remoteDetRev = false;
    bool detByHost = false;
    bool hidByUs = false;
    double revAt = -1e9;
    int fleeLeft = 0;
    double moveLogAt = -1e9;
    // Last native (engine) hop or teleport seen for this artifact; NOLA flee hops stay spaced at
    // least 1.5 s after it so they do not stack on a settling native jump.
    double natHopAt = -1e9;
};
struct AuthWinner
{
    int pid = 0;
    std::string sid;
    double t = 0;
};
struct AuthRevoke
{
    long long seq = 0;
    int pid = 0;
    std::string tok;
    std::string hostKey;
    std::string sid;
    double t = 0;
};
struct AuthMirror
{
    std::string hostKey;
    std::string sid;
    Obj o = 0;
    V3 pos;
    V3 spawnPos;
    V3 visPos;
    bool hasVisPos = false;
    bool wait = false;
    bool hostRev = true;
    bool clientDetRevealed = false;
    bool revealed = true;
    bool weird = false;
    // Pickup/physics gate: interaction and artifact physics only turn on once the host stopped
    // fleeing (`hostRev`) or the artifact ignores detectors (`weird`).
    bool takeableOn = false;
    // Chase hysteresis: a mirror revealed by a detector stays visible for at least 2 s after each
    // detected move (>10 cm) and until the client walks past showRad * 1.35 + 450 cm.
    double hopGraceUntil = -1e9;
    V3 hopAnchor{};
    bool hasHopAnchor = false;
    // Smooth mirror arc (see pure::hopAdvance/hopAt): from -> to over arcLen cm.
    V3 arcFrom{};
    V3 arcTo{};
    double arcLen = 0.0;
    double arcT = 1.0;
    double spawnT = 0;
    std::set<std::string> before;
    Obj localObj = 0;
    V3 lastLocalPos{};
    bool hasLastLocalPos = false;
};
struct AuthParked
{
    Obj o = 0;
    V3 origPos{};
};
struct Ap
{
    bool init = false;
    double maxDetWork = 10000.0;
    std::map<std::string, double> detShowRad;
    int lastMode = 0;
    uint64_t authEpoch = 0;
    std::string authWk;
    long long authSeq = 0;
    long long authRevSeq = 0;
    double arUrgentAt = -1e9;
    double lastFrameAt = -1e9;
    double prevFrameAt = -1e9;
    bool inspOn = false;
    double inspStartAt = -1e9;
    std::string inspActorName;
    std::map<std::string, double> firstSeenAt;
    uint64_t inspEpoch = 0;
    std::string inspWk;
    std::vector<ApPlace> places;
    std::map<int, ApTake> taken;
    std::map<int, int> myCount;
    std::map<int, std::pair<int, double>> myPend;
    std::map<std::string, ApTrack> track;
    std::map<std::string, Obj> hid;
    std::map<std::string, V3> origPos;
    std::map<std::string, std::map<std::string, std::vector<bool>>> was;
    std::map<std::string, AuthArt> authLive;
    std::map<std::string, std::string> authByActor;
    std::set<std::string> authClaimedActors;
    std::map<std::string, AuthWinner> authWinners;
    std::vector<AuthRevoke> authRevokes;
    std::map<std::string, AuthMirror> authMirrors;
    std::unordered_set<Obj> authMirrorObjs;
    std::map<std::string, double> authClaimedKeys;
    std::map<std::string, AuthParked> authParked;
    std::map<std::string, double> authRevSeen;
    std::set<std::string> retiredMirrors;
    std::set<std::string> authSkippedActors;
    double at = 0, quiet = 0;
    std::optional<V3> pp;
    std::optional<uint64_t> paddr;
};
struct ClE
{
    uint64_t ad = 0;
    long long uid = 0;
    long long ver = 1;
    Counts canon, q;
    std::string str;
    double rc = 0;
    double x = 0, y = 0, z = 0, d2 = 0;
    bool hasD2 = false;
    bool sw = false, off = false;
    // A recount has read this corpse's inventory and found it empty: only then does an empty list mean
    // "empty" rather than "not read yet" to a client that sees it at version 1.
    bool emptyRead = false;
    std::vector<std::string> acks; // host: last accepted client take ids (<=4), mirrored on CL as 9th field
};
struct ClXe
{
    uint64_t ad = 0;
    std::string nm;
};
struct ClZ
{
    uint64_t ad = 0;
    std::string nm;
    std::optional<long long> uid;
    double at = 0;
};
struct ClR
{
    double x = 0, y = 0, z = 0;
    long long uid = 0, ver = 0;
    bool o = false;
    std::string str;
    std::optional<double> gone;
    int twTry = 0, cpTry = 0;
    double first = 0;
    bool hasAck = false;
    std::vector<std::string> ack;
};
struct ClB
{
    uint64_t ad = 0;
    std::string nm, st, wstr, hstr;
    long long ver = 0;
    std::optional<long long> uid;
    bool mh = false, open = false, sw = false;
    bool hasGv = false;
    Counts gv, held;
    bool nat = false;
    bool interOrdered = false; // corpse search/hold order already forced for this bind
    double at = 0, rcAt = 0, natAt = -1e9;
};
struct ClM
{
    uint64_t ad = 0;
    std::string nm;
    double at = 0;
};
struct ClTk
{
    std::string id, hid, str;
    long long ver = 0;
    double at = 0;
};
struct ClPend
{
    std::string hid, st, str;
    double at = 0, x = 0, y = 0, z = 0, nx = 0;
    long long ver = 0;
    std::set<std::string> before;
    int kills = 0;
    Counts want;
    std::set<std::string> am;
};
struct ClLate
{
    std::string hid;
    std::set<std::string> before;
    double x = 0, y = 0, to = 0;
};
struct ClCnt
{
    std::string hid, kind;
    double at = 0;
};
struct ClStat
{
    double at = 0;
    long long spawn = 0, live = 0, drop = 0, fail = 0, take = 0, tin = 0, trej = 0, rc = 0, deny = 0, copy = 0,
              inert = 0, hold = 0;
    long long nat = 0, rmv = 0, gone = 0, hrm = 0;
    double ms = 0;
};
struct Cl
{
    std::string wk;
    std::map<std::string, ClE> K;
    std::map<std::string, ClR> R;
    std::map<std::string, ClB> B;
    std::map<std::string, ClZ> Z;
    std::map<std::string, ClM> M;
    std::map<std::string, uint64_t> L;
    std::map<std::string, double> X, xdone;
    std::string gcLast;
    std::set<std::string> had;
    std::set<std::string> left;
    std::map<uint64_t, std::string> own;
    std::vector<ClTk> T;
    std::map<std::string, double> done, fail;
    std::map<std::string, int> tries;
    std::map<std::string, std::string> cp;
    std::map<std::string, bool> lsb;
    long long seq = 0;
    double lt = 0, ht = 0, gap = 0;
    std::string nonce;
    ClStat s;
    std::optional<ClPend> pend;
    std::optional<std::string> co, raw, open, openK;
    bool silent = false;
    std::optional<ClCnt> cnt;
    std::optional<std::vector<ClLate>> late;
    std::optional<std::map<std::string, uint64_t>> tw;
    int swN = 0;
    std::optional<double> swAt;
    std::set<std::string> natNo;
    // Emptied local native corpses (host list is empty) with the emptied actor, at most 256. A different
    // actor under the same hid (a remade corpse) is emptied again.
    std::map<std::string, ClXe> xe;
    // When the host list of a not yet emptied corpse first read empty, to hold the empty list for a moment.
    std::unordered_map<std::string, double> xeSince;
    double denyLog = -1e9;
    int err = 0;
    bool mapOk = false;
    double mapAt = -1;
    std::unordered_map<uint64_t, Obj> map;
};
struct McRel
{
    double t = 0;
    std::string s;
};
struct McHold
{
    int pid = 0;
    std::string key;
    double since = 0;
};
struct McGOwn
{
    int pid = 0;
    double x = 0, y = 0, z = 0, t = 0;
    std::string cls, mesh, local;
};
struct McOff
{
    Obj o = 0;
    std::string key;
    int n = 0;
    int pid = -1;
};
struct Mc
{
    std::vector<McHold> kh, gh;
    std::vector<McRel> ur, yr, gr;
    std::map<std::string, double> useen, yseen;
    std::vector<McGOwn> gown;
    std::vector<McHold> co;
    std::map<std::string, int> clh;
    std::vector<McOff> goff;
    std::vector<McOff> koff;
    std::optional<std::string> kclaim;
    std::map<std::string, int> kcls;
    std::set<std::string> kexp;
    std::string kbRaw;
    double kbAt = -1e9;
    std::string ghRaw;
    double ghAt = -1e9;
    std::optional<std::string> gc;
    std::optional<double> uPrune, yPrune;
    long long gdup = 0, kGive = 0, kKeep = 0, gGive = 0, uIn = 0, yIn = 0, grIn = 0, coGive = 0;
    std::map<std::string, std::vector<std::string>> hq;
    std::map<std::string, std::map<std::string, double>> hqSeen;
    bool hqHeld = false;
    long long hqParked = 0;
};
struct DEnt
{
    std::string id, sid, mesh, st;
    int owner = -1;
    long long seq = 0, n = 1;
    double x = 0, y = 0, z = 0, t = 0, gs = -1;
    bool bf = false;
    Rot3 rot{};
    bool hasRot = false;
    long long posSeq = 0;
    int movePid = -1;
    double posLogAt = -1e9;
};
struct DTake
{
    std::string id;
    int pid = 0;
    double t = 0;
};
struct DKept
{
    DEnt e;
    double gs = 0;
    bool restored = false;
};
struct DPre
{
    Obj o = 0;
    std::string sid, mesh, st;
    long long n = 1;
    V3 p;
    double since = 0, born = 0;
};
struct DLoc
{
    std::string id;
    long long seq = 0;
    Obj o = 0;
    bool mine = false, wait = false, gone = false, iset = false;
    bool left = false, bf = false;
    double leftAt = 0.0;
    std::string sid, mesh, st;
    long long n = 1;
    V3 p, last;
    double born = 0, nextT = 0, spawnT = 0;
    double bindAt = -1e9, posSendAt = -1e9, suppressMoveUntil = -1e9, moveSince = 0, moveBorn = 0, moveSendT = -1e9;
    double visAt = -1e9; // when the follow-up visibility line is due, -1e9 when none is
    V3 moveAnchor, movePos, posBase, visPos{}, prevVisPos{};
    Rot3 rot{}, moveRot{}, visRot{}, prevVisRot{};
    bool movePending = false, posBaseSet = false, hasVisPos = false, physPaused = false, rolling = false;
    bool hasRot = false, hasVisRot = false, rebaseAfterSuppress = false;
    long long posSeq = 0, appliedPosSeq = 0, sentPosSeq = 0;
    double lastRollAt = -1e9, recvAt = -1e9, prevRecvAt = -1e9, posLogAt = -1e9;
    int tries = 0;
    std::set<std::string> before;
};
struct DClaim
{
    std::string id, sid, st;
    long long n = 1, base = 0, cseq = 0, peak = 0;
    double t = 0;
    int verdict = 0;
    bool done = false;
    std::set<uint32_t> before;
    bool hasBefore = false;
    bool baseKnown = false;
    bool hostPend = false;
};
struct InvUi
{
    std::vector<Obj> ws;
    double scanAt = -1e9;
    uint64_t keyGen = 0;
    Obj lastIa = 0;
    int state = 0;
    bool open = false;
    Obj visWidget = 0;
    Obj stashWidget = 0;
    uintptr_t stashCtr = 0;
};
struct Drop
{
    bool loaded = false, armed = false, wasOpen = false, ever = false, snap = false;
    bool wornWarn = false;
    std::string snapEpoch;
    std::string lastBody, lastRaw;
    std::map<int, std::string> frameIdrRaw;
    std::map<int, std::string> frameIdmRaw;
    long long snapSeq = 0, snapSeen = -1;
    double silentAt = -1e9;
    std::map<std::string, std::vector<std::string>> m2s;
    std::map<std::string, std::string> s2m;
    std::map<std::string, std::vector<std::string>> bp2s;
    std::map<std::string, std::string> s2bp;
    std::string wk;
    double lastOpen = -1e9, scanAt = 0, baseAt = -1e9;
    int wState = -1;
    Counts base, tb;
    std::map<uint32_t, s2x_is::Inst> binst;
    std::map<std::string, std::set<uint32_t>> tbi;

    std::unordered_map<Obj, bool> known;
    std::unordered_set<Obj> winKnown;
    std::unordered_map<Obj, int> rej;
    std::vector<DPre> pre;
    std::vector<DLoc> loc;
    std::vector<DEnt> ents;
    std::vector<DTake> takes;
    std::vector<DKept> kept;
    // Client: ids the registry held when the world changed. The next snapshots carry them again and
    // their items are most likely still in the reloaded level, so they wait to be adopted before a
    // spawn (the same wait a first snapshot gets).
    std::set<std::string> reloadBf;
    double reloadBfT = 0;
    double rbAt = 0;
    double rbGs = 0;
    bool rbGsOk = false;
    double lastFrameAt = -1e9;
    double prevFrameAt = -1e9;
    // Drop motion policy state: per-drop rest points, published snapshot positions, #IDM rows sent.
    dropmot::State mot;
    std::vector<DClaim> cl;
    std::map<std::string, double> rseen, useen, fail;
    std::map<Obj, double> done;
    std::map<std::string, AuthParked> parked;
    std::unordered_set<Obj> parkedObjs;
    long long seq = 0, cseq = 0, nReg = 0, nSpawn = 0, nTake = 0, nLose = 0, nFix = 0;
    int err = 0;
    double nearCapAt = -1e9;
};
struct QgWin
{
    std::string src;
    Counts c;
    double at = 0;
    bool hasC = false;
};
struct Qg
{
    bool loaded = false, based = false, nat = false, fresh = false, freshCid = false;
    std::set<std::string> mine, seenC;
    Counts base, put;
    std::optional<uint64_t> pAddr;
    double at = 0, waitT = 0, freshAt = -1e9;
    size_t ix = 0;
    std::optional<QgWin> win;
    std::vector<std::pair<std::string, double>> g;
    std::map<std::string, std::vector<std::string>> led;
    std::map<std::string, double> hold;
    std::vector<std::string> todo;
    std::map<std::string, std::vector<std::string>> rel;
    // Copies this peer was granted that it has not used up: the quest-item mirror never takes them away.
    s2m_quest_share::Pins pins;
    long long claims = 0, grants = 0, dups = 0, rms = 0, nosrc = 0;
    int err = 0;
};
struct State
{
    Mc mc;
    Taken tk;
    Loot loot;
    std::vector<TOut> tList;
    std::optional<TOut> tOut;
    Ground ground;
    bool groundOn = false;
    Drop drop;
    It it;
    Pt pt;
    Ls ls;
    Lock lock;
    bool lockOn = false;
    InvUi invUi;
    Ss ss;
    Ap ap;
    std::optional<Cl> cl;
    s2m_items::cl::MarkLatch markLatch; // corpse compass marker refresh, off for the session after repeated faults
    int clOutErr = 0;
    int lootErr = 0, gErr = 0, c22err = 0, b6err = 0;
    int lockErr = 0;
    int peerSessions = -1;
    bool peerWasSilent = false;
    bool sidsLoaded = false;
    std::vector<std::string> sids;
    bool qtLoaded = false;
    std::map<std::string, long long> qS;
    std::vector<std::string> qList;
    std::set<std::string> sidS;
    std::set<std::string> qSh;
    std::set<std::string> modSidLogged;
    Qg qg;
    bool eqLoaded = false;
    std::map<std::string, pure::EqRow> eq;
    long long invGuard = 0;
    int lsErrLogs = 0;
};
extern State *g_st;
State &S();
const std::vector<std::string> &sids();
bool qs(const std::string &sid);
bool qsh(const std::string &sid);
bool isOn();
std::vector<s2x_is::Inst> isRead(Obj o, InvWhere where, bool &ok, bool state = true);
Counts countAll(Obj o, bool all = true);
bool wornCounts(Obj pw, Counts &out);
bool fullNum(const std::string &f, double &v);
bool fullInt(const std::string &f, double &v);
bool wq(const std::string &s);
std::string join(const std::vector<std::string> &v, const char *sep);
long long g0(const Counts &c, const std::string &k);
void takenLoad();
// `live` marks a key added by a take happening now (not loaded or synced as ledger history).
bool takenAdd(const std::string &key, bool live = false);
// True when the key was added live in the epoch the ledger is in now.
bool takenFresh(const std::string &key);
// Quest pickups only the host collects (see s2m_quest_pickup.h); both are false without the table.
bool questNativeInv(const std::string &sid);
bool questHostGround(double x, double y, double z, const std::string &cls, const std::string &mesh);
bool dropHas(Obj o);
bool dropSeen(Obj o);
// Key under which ground sync records a local actor (see Ground::usedLocal).
std::string gLocal(Obj o);
std::string dKey(Obj o);
bool dropClaimPending(double x, double y, double z, const std::string &mesh, Obj actor, const std::string &dkey,
                      double now);
void dropClear(const char *why);
void qgReset(const char *why);
void qgClaim(const std::string &k, int pid);
bool gHide(Obj o);
std::string meshOf(Obj o);
std::optional<std::string> contSidOfId(const std::string &id);
void rmP(const std::string &sid, long long n);
int invWidgetState();
// Address of the actor the player's open inventory/loot window is bound to; nullopt while no window is open.
std::optional<uint64_t> clOpenAddr(Obj lp);
std::string isShow(const std::vector<s2x_is::IState> &v);
long long isPutN(Obj o, InvWhere where, const std::string &sid, long long n, std::vector<s2x_is::IState> &sts,
                 std::vector<std::string> &lg);
long long isRmN(Obj o, InvWhere where, const std::string &sid, long long n, const std::vector<s2x_is::IState> &takes,
                std::vector<s2x_is::Inst> &hv, std::vector<long long> &left, std::vector<std::string> &lg);
bool apIsFakeSid(const std::string &s);
double rotAngleDeg(const Rot3 &a, const Rot3 &b);
long long quantDeg10(double deg);
double apDetSuppressRad(const Ap &P);
bool apIsInspectActor(const Ap &P, Obj o, const std::string &name, Obj pw);
void apSilence(Ap &P, const std::string &id, Obj o, bool on);
V3 apParkPos(const V3 &orig, double parkOffset);
bool apNeedsRepark(const V3 &q, const V3 &orig, double parkThresh);
bool apRetireActor(Ap &P, const std::string &nm, Obj o, double parkOffset, V3 *outOrig = nullptr);
std::optional<std::string> lsCid(const std::string &id);
Obj lootWin();
bool dropTbl();
bool dFar(Obj o, V3 &q);
double dDist(const V3 &a, const V3 &b);
const DEnt *dEnt(const std::string &id);
void dropClear(const char *why);
std::string dropHostAdd(int owner, long long seq, const std::string &tok, const std::string &sid,
                        const std::string &mesh, long long n, double x, double y, double z, const std::string &st);
void dropScan(Obj pw, double now, bool force);
void dropPosTx(double now, bool fromFrame);
void dropPosRxDrain(double now);
void dropTick();
std::string dropOutR();
std::string dropOutM();
std::string dropOutU();
std::string dropOutS();
void qgReset(const char *why);
void qgClaim(const std::string &k, int pid);
void qgTick();
// Cross-translation-unit entry points shared by the focused item translation units.
template <class Fn> std::string outGuard(Fn fn)
{
    try
    {
        return fn();
    }
    catch (const std::exception &)
    {
        return "";
    }
}
void apAddHopPoint(std::vector<V3> &hops, const V3 &q);
void apAuthClear(Ap &P, const char *why, bool restoreParked);
void apBeforeSave();
void apHostAuthTick();
void apModeSwitch(Ap &P, int newMode);
void apTick();
void apUpdateInspectActor(Ap &P, Obj pw, const V3 &ppv, bool hasPp, double now);
bool artAuthClaim(const std::string &hostKey, const std::string &sid, int pid);
bool artTaken(int i, const std::string &who);
bool clByClient(const Cl &C, const std::string &hid);
bool clByOther(const std::string &hid);
Obj clGet(Cl &C, double now, uint64_t ad, const std::string &nm);
bool clIs(Obj pw);
void clOff(Cl &C);
void clTick();
void lootHotOut(Loot &L);
void lootTick();
std::optional<std::string> lsBody(const std::string &id);
bool lsHold(const std::string &k);
void lsOpen(const std::string &id, Obj pw);
void lsThrowAdjust(const std::string &sid, const std::string &itemSid, long long delta);
void lsThrowCancel(const std::string &sid);
void lsThrowDiff(const std::string &sid, const std::string &mine, const Lock &K, const Counts &after,
                 const Counts *afterWorn);
void lsThrowNote(const std::string &sid, const Counts &postEq, const Counts *preTook = nullptr);
void lsThrowSample(const std::string &sid);
void lsTick();
Rot3 nlerpRot(const Rot3 &a, const Rot3 &b, double t);
void notifyLootLocked(double now);
void ssTick();
bool sstashOn();
const std::vector<ContRow> &ensureContParsed();
Ls &lsScan();
Ap &apInit();
bool itemSendI(const std::string &kind, const std::string &a, const std::string &b, const std::string &c, bool hasC);
double numOr(const std::string &s, double d);
bool numPrefix(const std::string &f, double &v);
bool MC();
bool aliveOr(Obj o, bool def);
bool b164on();
bool contGenOn();
std::optional<std::string> contSidXYZ(double x, double y, double z);
std::string corpseKey(Obj o);
bool depOn();
bool exactXN(const std::string &ent, std::string &sid, long long &n);
Obj findPawnByName(const std::string &id);
std::string firstTok(const std::string &s);
bool genSid(const std::string &sid);
std::optional<std::string> humanName(const std::string &full);
Obj interacted(Obj pw);
Counts invSnapI(Obj pw, long long &m);
void isFix(const std::string &name, Obj o, InvWhere where, const std::vector<s2x_is::IState> &want,
           std::vector<std::string> &lg);
bool isHumanId(const std::string &s);
void isNet(const std::string &sid, std::vector<s2x_is::IState> &want, std::vector<s2x_is::IState> &gone);
bool isX(char c);
int keyCdelta(const std::string &k, std::string &sid, std::string &items);
bool keyCtake(const std::string &k, std::string &sid, std::string &items);
bool keyCtakeSid(const std::string &k, std::string &sid);
bool keyLsc(const std::string &k, std::string &sid, std::string &rest);
bool keyLsl(const std::string &k, std::string &sid, std::string &rest);
std::vector<s2x_is::IState> keyStates(const std::string &k);
std::string luaF(double v);
void mcArb(std::vector<McHold> &H, std::vector<std::pair<int, std::string>> claims, bool hostWins, const char *what);
std::vector<McHold> mcHoldIn(const std::string &s);
std::string mcHoldOut(const std::vector<McHold> &H);
std::optional<int> mcHolder(const std::vector<McHold> &H, const std::string &id);
bool mcHostOut();
std::string mcRelIn(const char *tag);
bool qtOk();
void rmC(const std::string &sid, const std::string &it, long long n);
bool sameHolds(const std::vector<McHold> &a, const std::vector<McHold> &b);
bool startsWith(const std::string &s, const char *p);
bool syncableSid(const std::string &s);
bool tIn(const std::string &k, int pid);
bool tabText(const char *name, std::string &out);
bool takenHas(const std::string &k);
void tkReset(const std::string &why);
std::string tkTag(const std::string &s, std::vector<std::string> &keys, uint64_t &epoch);
int tokPid(const std::string &t);
std::optional<double> tonum(const std::string &s);
std::string uidStr(const std::optional<long long> &u);
} // namespace detail
} // namespace s2m_items
