// Internal declarations shared by s2m_quest_host.cpp and s2m_quest_client.cpp.
// Each definition lives in exactly one owning .cpp; the other .cpp sees only these declarations.
#pragma once

#include "s2m_quest.h"
#include "nola_fmt.h"
#include "s2m_quest_pickup.h"
#include "s2m_dlgview.h"
#include "s2m_evstream.h"
#include "s2m_text.h"
#include "s2x_fr.h"
#include "s2x_extern.h"
#include "s2x_hot_logic.h"
#include "nola_diag.h"
#include "nola_strmap.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <set>
#include <unordered_map>

#undef near
#undef far

namespace s2m_quest
{
namespace detail
{

// Shared private types and state.
enum TrigRc : int
{
    kTrigUnset = -100,
    kTrigNoGuid = -11,
    kTrigNoNative = -10,
    kTrigOffThread = -9,
    kTrigSehExc = -8,
    kTrigNotEntered = -7,
    kTrigNotLoaded = -6,
    kTrigNoMgr = -5,
    kTrigWrongUnit = -4,
    kTrigNoUnit = -3,
    kTrigBadBuild = -2,
    kTrigBadGuid = -1,
    kTrigAlready = 0,
    kTrigOk = 1,
    kTrigChanged = 2,
    kTrigStillIn = 3,
};

constexpr const char *trig_rc_name(int rc)
{
    switch (rc)
    {
    case kTrigUnset:
        return "unset";
    case kTrigNoGuid:
        return "no_guid";
    case kTrigNoNative:
        return "no_native";
    case kTrigOffThread:
        return "off_thread";
    case kTrigSehExc:
        return "seh_exc";
    case kTrigNotEntered:
        return "not_entered";
    case kTrigNotLoaded:
        return "not_loaded";
    case kTrigNoMgr:
        return "no_mgr";
    case kTrigWrongUnit:
        return "wrong_unit";
    case kTrigNoUnit:
        return "no_unit";
    case kTrigBadBuild:
        return "bad_build";
    case kTrigBadGuid:
        return "bad_guid";
    case kTrigAlready:
        return "already";
    case kTrigOk:
        return "ok";
    case kTrigChanged:
        return "trig_changed";
    case kTrigStillIn:
        return "still_in";
    default:
        return "unknown";
    }
}

struct QiTab
{
    std::map<std::string, int> S;
    nola::StrMap<int> S_idx;
    std::set<std::string> norm;
    std::map<std::string, double> skip;
    struct Pos
    {
        double x = 0, y = 0, z = 0;
        std::string guid, type, sids;
    };
    std::vector<Pos> pos;
    std::vector<std::string> list;
    void set_S(const std::string &k, int v)
    {
        S[k] = v;
        S_idx[k] = v;
    }
};

struct D1Row
{
    std::vector<std::string> key;
    char t = 's';
    std::string v;
};

struct Sent
{
    double at = 0;
    int n = 0;
};
struct QiOut
{
    std::string e;
    std::optional<double> untilT;
};
struct NAt
{
    int n = 0;
    double at = 0;
};
struct Qi
{
    std::vector<QiOut> out;
    std::map<std::string, Sent> sent;
    std::map<std::string, double> seen;
    long long seq = 0;
    size_t i = 0;
    double at = 0;
    bool based = false;
    int bn = 0;
    std::map<std::string, NAt> pend;
    std::map<std::string, double> hold;
    std::map<std::string, NAt> re;
    std::map<std::string, int> agr;
    std::optional<Id> pAddr;
    std::optional<double> ldWait;
    int ldN = 0;
    std::map<std::string, bool> keep;
    bool hotIn = false;
    uint64_t authVer = 0;
    std::map<std::string, int> authInv;
    std::string authOut;
    int authSess = -1;
};

struct TrigRow
{
    std::string sid, q;
    double x = 0, y = 0, z = 0, yaw = 0, sx = 100, sy = 100, sz = 100;
    double bound = 0;
    std::string shape = "Box";
    std::string guid;
    bool cond = false;
    bool dist = false;
};
struct DistIn
{
    std::set<int> views;
    int rc = kTrigUnset;
    double last = -1e9;
};
struct TrigOut
{
    std::string sid;
    double at = 0;
    long long seq = 0;
    int n = -1;
    bool leave = false;
};
struct CondIn
{
    std::set<int> views;
    std::string guid;
    int rc = kTrigUnset;
};
struct TrigRt
{
    std::string sid, q, who, how;
    double t0 = 0;
    size_t n0 = 0;
    int h0 = -1;
};
struct TrigPend
{
    std::string sid, seq, guid, qid, who;
    int view = -1, tr = kTrigNoGuid, tries = 0;
    int sess = -1;
    int n0 = -1;
    size_t qn0 = 0;
    double next = 0;
    // First queued at, and whether it waits for the host to stream the trigger volume.
    double t0 = 0;
    bool held = false;
    // Where the guest was when it reported the trigger.
    V3 at;
    bool hasAt = false;
};
// A guest's pickup event held until the host's inventory has the item, so the host's own pickup listener fires first.
struct TrigPickup
{
    std::string seq, item;
    int count = 0, view = 0, pid = -1, session = -1, rearm = -1;
    double first = 0, ready = -1;
};
struct Trig
{
    std::vector<TrigRt> rt;
    std::map<std::string, TrigPickup> pickups;
    Id pickupPawn = 0;
    std::vector<TrigPend> pend;
    bool rowsLoaded = false;
    bool indexBuilt = false;
    std::vector<TrigRow> rows;
    nola::StrMap<size_t> bySid;
    std::vector<size_t> normRows, condRows;
    std::vector<uint8_t> insideIdx;
    std::set<std::string> condPres;
    std::vector<TrigOut> out;
    std::map<std::string, double> sent, seen, qseen, fired, selfLog, hfire;
    std::map<std::string, CondIn> condIn;
    double condAt = -100;
    std::map<std::string, DistIn> distIn;
    double distAt = -100;
    long long qn = 0;
    bool joinWait = false;
    double nearAt = -100, nearCondAt = -100, tickAt = 0;
    V3 nearCondPos{};
    int sessV[4] = {-1, -1, -1, -1};
    uint64_t worldEpoch = 0;
    std::string qnRaw[4], qncRaw[4];
    double qnCacheLogAt = -1e9;
    unsigned long long qnHits = 0, qnMisses = 0;
    size_t qnMaxB = 0;
    double dupAt = -1e9, dupLogAt = -1e9;
    long long dupN = 0;
    std::vector<size_t> near, nearCond;
};

struct QdPend
{
    double first = 0, stepT = 0;
    size_t n0 = 0;
    std::string q;
    std::optional<std::string> why;
    std::set<int> views;
};
struct QdHist
{
    double at = 0;
    size_t n = 0;
};
struct QdRoll
{
    std::string sid;
    long long rn = 0;
    double at = 0;
    bool said = false;
    bool held = false;
};
struct Qd
{
    std::map<std::string, QdPend> pend;
    std::map<std::string, double> done, rep;
    std::vector<QdHist> hist;
    std::set<std::string> hpend;
    long long rn = 0;
    std::string rsid = "-";
    long long rnDone = 0;
    int nrep = 0, nroll = 0, nlast = 0;
    double logAt = 0;
    std::string out;
    double outAt = -1e9, buildAt = -1e9;
    std::optional<double> histAt;
    bool peer = false;
    std::optional<std::string> peerJ, myJ;
    bool qmapSet = false;
    std::map<std::string, std::string> qmap;
    std::optional<long long> hrep;
    std::optional<int> hsess;
    std::optional<QdRoll> roll;
    double rollAt = -1e9;
    bool hold = false;
    std::optional<long long> hnLast;
    std::optional<int> rxLast;
    std::array<long long, 4> vrn{};
    std::array<std::string, 4> vrsid{"-", "-", "-", "-"};
    std::array<std::string, 4> vout;
    std::map<std::string, std::set<int>> wonV;
    std::array<long long, 4> ack{};
    Id pawnAt = 0;
    Id hostPawn = 0;
    double hostPawnAt = -1e9;
    int ndrop = 0;
};

struct LogE
{
    double t = 0;
    std::string e;
    bool live = false;
};
struct ListE
{
    double t = 0;
    std::string s;
    uint64_t logSeq = 0; // host log index of this event once logged; 0 = not indexed (boot-time Q.pend)
};
struct Cu
{
    size_t n = 0;
    std::vector<std::string> chunks, hashes;
    size_t rr = 0;
    std::string txKey;
    double txPulseAt = -1e9;
};
struct CuV
{
    std::optional<int> session;
    std::optional<double> until;
    std::optional<size_t> n;
    std::optional<std::string> loads;
    std::optional<Cu> cu;
};
struct Qs
{
    long long seq = 0;
    std::vector<ListE> list;
    int got = 0, sent = 0;
    bool logLoaded = false;
    std::vector<LogE> log;
    std::optional<std::vector<std::string>> pend;
    std::optional<Id> dedAddr;
    std::optional<double> dedUntil;
    int dedN = 0;
    std::optional<double> ngAt;
    std::optional<double> rbLast;
    int rbHits = 0;
    std::map<std::string, std::pair<double, int>> hzBurst;
    std::optional<Cu> cu;
    std::optional<int> cuSession;
    std::optional<double> cuUntil;
    std::optional<size_t> cuN;
    std::optional<std::string> cuLoads;
    std::array<CuV, 4> cuv;
    std::string cu0;
    std::optional<std::string> cid;
    std::optional<long long> gen;
    std::optional<std::string> campTag;
    std::optional<std::string> campSlot;
    std::optional<Id> rbAddr;
    std::optional<double> rbCheckAt;
    std::optional<long long> rbSeen;
    int cuEmit = 0, cuSkip = 0;
};

struct QpOwn
{
    int n = 0;
    double at = 0;
};
struct Qp
{
    std::map<std::string, QpOwn> loc;
    std::string lastSid;
    double lastAt = -1e9;
    double pruneAt = 0;
    int skip = 0;
};

struct Qdh
{
    int n = 0;
    std::optional<std::string> st;
    std::map<std::string, int> held;
    double t0 = 0;
    Id hv = 0;
    std::optional<Id> addr;
    bool needUp = false;
    std::optional<double> used;
    std::optional<double> callAt, chkEnd, relAt;
    double capT = 0;
    std::string via;
    int drops = 0, calls = 0, fb = 0, err = 0;
};
struct QdrTab
{
    std::vector<std::string> list;
};

struct RwSnap
{
    double t = 0;
    std::map<std::string, int> items;
    double money = 0;
};
struct RwPend
{
    std::string q;
    double at = 0;
};
struct RwOut
{
    std::string e;
    double untilT = 0;
};
struct RwLed
{
    long long seq = 0;
    size_t logN = 0;
    std::string q;
    long long dm = 0;
    std::string items;
};
struct RwCredit
{
    double at = 0;
    int n = 0;
};
struct Rw
{
    long long seq = 0;
    std::vector<RwSnap> snaps;
    std::vector<RwPend> pend;
    std::vector<RwOut> out;
    std::map<std::string, double> seen;
    std::map<std::string, std::vector<RwCredit>> rxCredit;
    double snapAt = 0;
    bool hotIn = false;
    bool ledLoaded = false;
    std::vector<RwLed> ledger;
    bool seenLoaded = false;
    double noCidSince = -1; // a reward offer waits for the host's #B campaign id, from this time (-1 = not waiting)
    // Applied marks this session keyed "c0" only because the campaign id had not arrived; re-keyed when it does.
    std::set<std::string> c0Fallback;
    // Rewards this client applied, keyed campaign:seq:quest, each with the host quest-log size when it was
    // applied (-1 when unknown). Persisted in rw_seen.txt so a rejoin does not apply a replayed reward twice.
    std::map<std::string, long long> seenDisk;
    // Rows written before the campaign id replaced the host kh in the key: "seq:quest" of each reward applied.
    std::set<std::string> seenLegacy;
    uint64_t seenGen = 0;
    int peerSess[4] = {-1, -1, -1, -1};
    double replayUntil = -1e9;
};

struct QcRow
{
    std::string q;
    std::vector<std::string> nodes;
    bool add = false;
    std::map<std::string, std::pair<std::string, int>> item;
};
struct QcEp
{
    std::string sid;
    int v = 0;
    double tp = 0, first = 0, last = -1e9;
    int rounds = 0, ok = 0, iheld = 0;
    bool flush = false, added = false;
    std::set<std::string> iw;
    std::string err;
};
struct Qc
{
    int loaded = 0;
    std::map<std::string, QcRow> tab;
    std::map<uint32_t, std::string> byH;
    std::map<std::string, double> own;
    Id pawnAt = 0;
    double loadAt = -1e9, goneAt = -1;
    std::array<std::map<std::string, double>, 4> peer;
    std::map<std::string, double> done, mir, s2c;
    std::set<std::string> hostOnly, divMuted;
    std::optional<QcEp> cur;
    std::string busy;
    int nok = 0, nmiss = 0, ndefer = 0, nadd = 0, nitem = 0;
    std::string out;
    double outAt = -1e9, buildAt = -1e9;
};

struct QbNode
{
    char kind = 'I';
    std::string q;
    std::vector<std::string> pins;
};
struct QbRec
{
    std::string key, node;
    long long seq = 0;
    int pin = -1;
    bool fin = true;
    double tp = 0;
};
struct QbHeld
{
    std::string node, pin;
    bool fin = true;
    double at = 0;
    int n = 0, defer = 0;
};
struct QbSpam
{
    std::string pin;
    int fin = 0;
    double lastAt = -1e9;
    int streak = 0;
    double winAt = -1e9;
    int winCnt = 0;
};
struct Qb
{
    int loaded = 0;
    std::map<std::string, QbNode> tab;
    std::map<uint32_t, std::string> byH;
    std::map<std::string, std::string> ans;
    std::map<uint32_t, std::string> ansH;
    std::map<std::string, std::string> lcN, lcA;
    long long epoch = 0, seq = 0;
    std::vector<QbRec> mine, picks;
    std::map<std::string, QbRec> peer, peerA;
    std::set<std::string> used, done;
    std::map<std::string, std::pair<double, int>> tries;
    std::map<std::string, QbHeld> held;
    std::map<std::string, double> refAt;
    std::map<std::string, QbSpam> spam;
    double noteAt = -1e9;
    double deferLogAt = -1e9;
    std::string forcing, mirror, busy;
    std::string lastRaw;
    int lastSess = -1;
    Id pawnAt = 0;
    Id hostPawnAt = 0;
    double loadAt = -1e9;
    int nrec = 0, nsub = 0, nok = 0, nhold = 0, nforce = 0, nrel = 0, nref = 0, nmir = 0, nerr = 0, ndefer = 0,
        ndup = 0;
    int ncoal = 0, ntxPulse = 0, nrxLatch = 0;
    std::string rxBuf;
    bool hasRx = false;
    long long txEpoch = -1, txSeq = -1;
    size_t txMine = 0, txPicks = 0;
    int txPeerKey = -1;
    double txPulseAt = -1e9;
    std::string txOut;
    int txEmit = 0, txSkip = 0;
    double ffAt = -1e9;
    int ffCount = 0, ffTotal = 0;
    std::string ffScene;
};

struct HaNode
{
    bool on = false;
    int n = 0;
    size_t lastIdx = 0;
};
struct Ha
{
    std::map<std::string, HaNode> st;
    size_t folded = 0;
    double sigT = 0;
    std::string sigE;
    std::string out;
    size_t ver = 1, outVer = 0;
    int dropped = 0, cut = 0, nstart = 0, nend = 0, nre = 0, nerr = 0;
    std::map<std::string, int> started;
    std::map<std::string, double> ended;
    std::map<uint32_t, std::string> byHash;
    std::string lastRaw;
    Id pawnAt = 0;
    bool pend = false;
};

struct ActiveSafeZone
{
    std::string sid;
    std::string questPrefix;
    bool isCutscene = false;
    double spawnAt = 0;
    double nonCineSince = -1.0;
    int retries = 0;
    const char *pendingWhy = nullptr;
};

struct EvDiag
{
    const char *waitWhy = "";
    double waitSince = -1e9;
    double waitLogAt = -1e9;
    bool needAckLog = false;
    uint64_t lastAckEp = 0;
    uint64_t applyEp = 0;
    uint64_t applied = 0;
    uint64_t skipped = 0;
    uint64_t covered = 0;
    uint64_t failed = 0;
    uint64_t firstSeq = 0;
    uint64_t lastSeq = 0;
    double applyT0 = -1e9;
    bool foreignValid[4] = {};
    uint64_t foreignCliEp[4] = {};
    uint64_t foreignHostEp[4] = {};
};

struct State
{
    s2m_quest_pickup::Table qpick; // quest pickups only the host collects (s2u_qpick.tsv), loaded on first use
    int qpickLoaded = 0;
    Qi qi;
    Ha ha;
    std::optional<Trig> trig;
    std::optional<Qd> qd;
    Qs qs;
    std::optional<Qp> qp;
    std::optional<Qdh> qdh;
    int qdrLoaded = 0;
    QdrTab qdrt;
    std::optional<double> qdrKeyAt;
    std::optional<Rw> rw;
    std::optional<Qc> qc;
    std::optional<Qb> qb;
    std::optional<std::set<std::string>> qskip;
    s2m_evstream::Host evHost;
    s2m_evstream::Client evCli;
    bool evSynced = false;
    bool evHotIn = false;   // the #EV cursor kept across a DLL reload has been taken
    bool evHotHead = false; // a reloaded DLL with no kept cursor resumes at the host's save point on the first #EV
    EvDiag evDiag;
    std::vector<ActiveSafeZone> activeSafeZones;
    bool szCineOn = false;
    int qrN = 0, cuVN = 0, cuIRN = 0;
    long long beat = 0;
    int b6err = 0, c22err = 0;
};

struct EvRow
{
    std::string q, type;
    bool rep = false;
};

using nola::lf_q;

// One definition each in s2m_quest_host.cpp / s2m_quest_client.cpp.
extern Env *E;
extern Hooks g_hooks;
extern SceneBridge g_sb;
extern void (*g_io_urgent)(const char *);
extern void (*g_allow_radio)(const char *);
extern int g_qitLoaded;
extern QiTab g_qit;
extern State S;
extern std::optional<double> g_qlogBase;
extern std::optional<std::string> g_qdropKey;
extern int g_evLoaded;
extern std::map<std::string, EvRow> g_ev;
extern bool g_cuApply;
extern double g_qskipAt;
extern bool g_qskipErr;

// Cross-translation-unit helpers.
Applied questApplyEv(const std::string &e, bool live);
Applied questApplyI(const std::string &kind, const std::optional<std::string> &a, const std::optional<std::string> &b,
                    const std::optional<std::string> &c, const std::optional<std::string> &sid, bool live);
Qb &qbSt();
QiTab *qiTab();
Trig &trigSt();
bool aaCall(const char *fn, const std::string &sid, std::string &e);
bool all_digits(std::string_view s);
bool copyKind(const std::string &k);
bool haEchoEnd(const std::string &sid, double t);
bool has_part(const char *tag, std::string &out);
bool has_partv(int v, const char *tag, std::string &out);
bool host();
bool isCutsceneSid(std::string_view sid);
bool isHubAutoDoorNodeSid(std::string_view sid);
bool isSafeZoneSpawnSid(std::string_view sid);
bool is_radio_dialog_sid(const std::string &sid);
bool on(const char *k, double d);
bool qbBusy(Qb &B);
bool qbCanMirror(const Qb &B, const std::string &phrase);
bool qbTab(Qb &B);
bool qcPeerUp(int v);
bool qcTab(Qc &C);
bool qpSkipI(const std::optional<std::string> &sid);
bool qskip(const std::optional<std::string> &sid);
bool starts(std::string_view s, std::string_view p);
const EvRow *evRow(const std::string &sid);
const QbRec *qbFind(Qb &B, const std::string &node, bool fin);
const char *qbKind(char k);
double evReWindow(std::string_view sid);
double fl(const char *k, double d);
double now();
int haRelayN(const std::string &sid);
int nv();
int qbForce(Qb &B, const std::string &node, const std::string &pin, bool fin, std::string &err);
s2m_save::QState &SQ();
std::map<std::string, EvRow> *evTab();
using nola::fmt;
std::string asciiLower(std::string_view s);
std::string join(const std::vector<std::string> &v, const char *sep);
std::string part(const char *tag);
std::string qbHeldKey(const std::string &node, const std::string &pin, bool fin);
std::string qbLc(const std::string &s);
std::string qbPinS(const QbNode &N, int k);
std::string qbShow(const std::string &p);
std::string qbSig(const std::string &s);
std::string qcOut();
std::string safeZoneQuestPrefix(std::string_view sid);
std::string vwho(int v);
std::vector<std::string> gm(std::string_view s, char sep);
std::vector<std::string> lines(std::string_view s);
std::vector<std::string> split_keep(std::string_view s, char sep);
std::vector<std::string> words(std::string_view s);
uint32_t haFnv(const std::string &s);
uint32_t qcHash(std::string_view s);
void evCmd(const std::vector<std::string> &w);
void haTick();
void log(const std::string &s);
void log(nola::LogLevel lvl, const std::string &s);
void qbTick();
void qcDiv(std::vector<std::string> &div, double t);
void qcReach(const std::string &sid);
void qcTick();
void qdClient(Qd &D, double t);
void qdRoll(Qd &D, double t);
void qskipWarm();
void safeZoneTick();

} // namespace detail
} // namespace s2m_quest
