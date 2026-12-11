#include "s2m_items.h"
#if defined(S2X_DEVCMD)
#include "s2m_census_logic.h"
#endif
#include "s2m_worn.h"
#include "s2m_equip_parse.h"
#include "s2x_extern.h"
#include "s2x_hot_logic.h"
#include "nola_diag.h"
#include "nola_parse.h"
#include "nola_time.h"
#include "s2m_items_a4_logic.h"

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
#include <set>
#include <unordered_map>
#include <unordered_set>

extern "C"
{
    void s2m_vault_cloud_mirror_file(const char *rel);
    void s2m_vault_cloud_ensure_restored();
    void s2m_items_no_cloud_mirror(const char *)
    {
    }
    void s2m_items_no_cloud_restore()
    {
    }
}
#if defined(_MSC_VER)
#pragma comment(linker, "/alternatename:s2m_vault_cloud_mirror_file=s2m_items_no_cloud_mirror")
#pragma comment(linker, "/alternatename:s2m_vault_cloud_ensure_restored=s2m_items_no_cloud_restore")
#endif

namespace s2m_items
{
namespace
{
Env *g_env = nullptr;

std::string sf(const char *fmt, ...)
{
    char b[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0)
        return std::string();
    if (n < (int)sizeof b)
        return std::string(b, (size_t)n);
    std::string r((size_t)n + 1, '\0');
    va_start(ap, fmt);
    vsnprintf(&r[0], r.size(), fmt, ap);
    va_end(ap);
    r.resize((size_t)n);
    return r;
}

bool isW(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool isD(char c)
{
    return c >= '0' && c <= '9';
}
bool isX(char c)
{
    return isD(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
bool isSp(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}
bool allOf(const std::string &s, bool (*f)(char))
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!f(c))
            return false;
    return true;
}
bool numChars(const std::string &s)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!(isD(c) || c == '-' || c == '.'))
            return false;
    return true;
}
bool intChars(const std::string &s)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!(isD(c) || c == '-'))
            return false;
    return true;
}
std::optional<double> tonum(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && isSp(s[a]))
        ++a;
    while (b > a && isSp(s[b - 1]))
        --b;
    if (a == b)
        return std::nullopt;
    std::string t = s.substr(a, b - a);
    const char *p = t.c_str();
    char *e = nullptr;
    bool neg = false;
    const char *q = p;
    if (*q == '-' || *q == '+')
    {
        neg = *q == '-';
        ++q;
    }
    if (q[0] == '0' && (q[1] == 'x' || q[1] == 'X'))
    {
        unsigned long long v = strtoull(q + 2, &e, 16);
        if (e == q + 2 || *e)
            return std::nullopt;
        return neg ? -(double)v : (double)v;
    }
    double v = strtod(p, &e);
    if (e == p || *e)
        return std::nullopt;
    return v;
}
std::vector<std::string> splitAll(const std::string &s, char sep)
{
    std::vector<std::string> r;
    size_t i = 0;
    while (true)
    {
        size_t j = s.find(sep, i);
        if (j == std::string::npos)
        {
            r.push_back(s.substr(i));
            break;
        }
        r.push_back(s.substr(i, j - i));
        i = j + 1;
    }
    return r;
}
std::vector<std::string> splitNE(const std::string &s, char sep)
{
    std::vector<std::string> r;
    for (auto &p : splitAll(s, sep))
        if (!p.empty())
            r.push_back(p);
    return r;
}
std::vector<std::string> lines(const std::string &text)
{
    std::vector<std::string> r;
    if (text.empty())
        return r;
    size_t i = 0;
    while (i < text.size())
    {
        size_t j = text.find('\n', i);
        std::string l = text.substr(i, j == std::string::npos ? std::string::npos : j - i);
        if (!l.empty() && l.back() == '\r')
            l.pop_back();
        r.push_back(l);
        if (j == std::string::npos)
            break;
        i = j + 1;
    }
    return r;
}
bool startsWith(const std::string &s, const char *p)
{
    size_t n = strlen(p);
    return s.size() >= n && s.compare(0, n, p) == 0;
}
bool has(const std::string &s, const char *p)
{
    return s.find(p) != std::string::npos;
}
std::string firstTok(const std::string &s)
{
    size_t i = 0;
    while (i < s.size() && !isSp(s[i]))
        ++i;
    return s.substr(0, i);
}
std::string bstr(bool b)
{
    return b ? "true" : "false";
}
std::string luaF(double v)
{
    if (std::floor(v) == v && std::fabs(v) < 1e15)
        return sf("%.1f", v);
    return sf("%.14g", v);
}
std::string lld(long long v)
{
    return sf("%lld", v);
}
std::string uidStr(const std::optional<long long> &u)
{
    return u ? lld(*u) : std::string("nil");
}
double sq(double v)
{
    return v * v;
}
template <class M> int cnt(const M &m)
{
    return (int)m.size();
}

Env &E()
{
    return *g_env;
}
double F(const char *k, double d)
{
    return E().fnum(k, d);
}
long long FI(const char *k, double d)
{
    return (long long)std::floor(E().fnum(k, d));
}
bool FON(const char *k)
{
    return E().fnum(k, 0) == 1;
}
bool HOST()
{
    return E().host();
}
const char *ROLE()
{
    return HOST() ? "host" : "client";
}
inline const char *mineFile()
{
    return HOST() ? "taken_mine.txt" : "client_taken_mine.txt";
}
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
void LOG(const std::string &s)
{
    E().log(s);
}
void LOGD(const std::string &s)
{
    E().log(nola::LogLevel::Debug, s);
}
void LOGW(const std::string &s)
{
    E().log(nola::LogLevel::Warn, s);
}
void LOGE(const std::string &s)
{
    E().log(nola::LogLevel::Error, s);
}
double NOW()
{
    return E().now();
}
std::string ST()
{
    return nola::time::st((long long)std::llround(E().wallSecs() * 1000.0));
}
bool VAL(Obj o)
{
    return o != 0 && E().valid(o);
}
bool PART(const char *tag, std::string &out)
{
    out.clear();
    return E().part(tag, out);
}
bool b164on()
{
    return F("b164off", 0) == 0;
}
bool MC()
{
    return E().fnum("mcitems", 1) == 1 && E().mc();
}
bool PARTV(const char *tag, std::string &out, int v)
{
    out.clear();
    return E().partV(tag, out, v);
}
std::string vTok(int v)
{
    return sf("%d.%d", E().viewPid(v), E().viewSessions(v));
}
int tokPid(const std::string &t)
{
    size_t i = 0;
    while (i < t.size() && t[i] >= '0' && t[i] <= '9')
        ++i;
    if (i == 0 || (i < t.size() && t[i] != '.'))
        return -1;
    return std::atoi(t.substr(0, i).c_str());
}

struct Taken
{
    bool loaded = false;
    std::set<std::string> set;
    std::vector<std::string> list;
    uint64_t gen = 0;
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
struct Ls
{
    std::map<std::string, std::string> canon, mine, cb;
    std::set<std::string> done, rc, emp;
    size_t ix = 0;
    std::map<std::string, bool> nog;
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
struct ClW
{
    double x = 0, y = 0, z = 0;
    std::string str;
    long long ver = 0;
    bool block = false;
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
    std::string sid, mesh, st;
    long long n = 1;
    V3 p, last;
    double born = 0, nextT = 0, spawnT = 0;
    double bindAt = -1e9, posSendAt = -1e9, suppressMoveUntil = -1e9, moveSince = 0, moveBorn = 0, moveSendT = -1e9;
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
    double rbAt = 0;
    double rbGs = 0;
    bool rbGsOk = false;
    double lastFrameAt = -1e9;
    double prevFrameAt = -1e9;
    std::vector<DClaim> cl;
    std::map<std::string, double> rseen, useen, fail;
    std::map<Obj, double> done;
    std::map<std::string, AuthParked> parked;
    std::unordered_set<Obj> parkedObjs;
    long long seq = 0, cseq = 0, nReg = 0, nSpawn = 0, nTake = 0, nLose = 0, nFix = 0;
    int err = 0;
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
    int clOutErr = 0;
    int lootErr = 0, gErr = 0, c22err = 0, b6err = 0;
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
State *g_st = nullptr;
State &S()
{
    if (!g_st)
        g_st = new State();
    return *g_st;
}

const std::vector<std::string> &sids()
{
    State &st = S();
    if (!st.sidsLoaded)
    {
        st.sidsLoaded = true;
        std::string text;
        if (E().dataText("loot_sids.tsv", text))
        {
            std::vector<std::pair<long long, std::string>> rows;
            for (auto &l : lines(text))
            {
                auto f = splitAll(l, '\t');
                if (f.size() < 3 || f[0].size() < 2 || f[0][0] != 'i')
                    continue;
                auto n = tonum(f[0].substr(1));
                if (!n)
                    continue;
                rows.push_back({(long long)*n, f.back()});
            }
            std::sort(rows.begin(), rows.end());
            for (auto &r : rows)
                st.sids.push_back(r.second);
        }
        if (st.sids.empty())
            LOGW("items.sids_load ok=0 why=missing_or_empty file=loot_sids.tsv");
    }
    return st.sids;
}

void qtLoad()
{
    State &st = S();
    if (st.qtLoaded)
        return;
    st.qtLoaded = true;
    std::string text;
    if (!E().dataText("s2u_qitems.tsv", text))
        return;
    for (auto &l : lines(text))
    {
        auto f = splitAll(l, '\t');
        if (f.size() < 5 || f[0] != "sS" || f[1].size() < 2 || f[1][0] != 's')
            continue;
        auto v = tonum(f[4]);
        st.qS[f[1].substr(1)] = v ? (long long)*v : 1;
    }
    for (auto &kv : st.qS)
        st.qList.push_back(kv.first);
    std::string sh;
    if (E().dataText("s2u_qshare.tsv", sh))
        for (auto &l : lines(sh))
        {
            auto f = splitAll(l, '\t');
            std::string s = f.empty() ? std::string() : pure::stripWs(f[0]);
            if (s.empty() || s == "sid" || st.qS.count(s) || !st.qSh.insert(s).second)
                continue;
            st.qList.push_back(s);
        }
    if (!st.qS.count("Gun_SkifGun_HG"))
    {
        st.qS["Gun_SkifGun_HG"] = 1;
        st.qList.push_back("Gun_SkifGun_HG");
    }
}
bool qs(const std::string &sid)
{
    qtLoad();
    return S().qS.count(sid) != 0 || S().qSh.count(sid) != 0 || E().isLiveQuest(sid);
}
bool qtOk()
{
    qtLoad();
    return !S().qS.empty();
}
bool qsh(const std::string &sid)
{
    qtLoad();
    return S().qS.count(sid) != 0 || S().qSh.count(sid) != 0;
}

bool isSid(const std::string &s)
{
    State &st = S();
    if (st.sidS.empty())
        for (auto &x : sids())
            st.sidS.insert(x);
    return st.sidS.count(s) != 0;
}
bool isOn();
std::vector<s2x_is::Inst> isRead(Obj o, InvWhere where, bool &ok, bool state = true);
bool isBuiltinNonLoot(const std::string &s)
{
    if (s.empty())
        return true;
    static const std::set<std::string> kDeny = {
        "Bolt", "PDA", "Flashlight", "Knife", "EmptyHand", "Empty", "None", "Default", "Gun_SkifGun_HG", "EchoE01",
    };
    if (kDeny.count(s) != 0)
        return true;
    return startsWith(s, "Template") || startsWith(s, "Test_") || startsWith(s, "Debug_");
}
bool syncableSid(const std::string &s)
{
    if (qs(s) || isBuiltinNonLoot(s))
        return false;
    if (isSid(s))
        return true;
    if (isOn() && s2x_is::sidOk(s))
    {
        if (S().modSidLogged.insert(s).second)
            LOG("items.non_vanilla_sid sid=" + lf_q(s));
        return true;
    }
    return false;
}

Counts countAll(Obj o, bool all = true)
{
    Counts t;
    if (!VAL(o))
        return t;
    if (!E().invReadable(o))
    {
        ++S().invGuard;
        return t;
    }
    Counts raw;
    if (E().natItems(o, inv_where_id(InvWhere::Pawn), all, raw))
    {
        for (auto &kv : raw)
            if (kv.second > 0 && syncableSid(kv.first))
                t[kv.first] = kv.second;
        return t;
    }
    for (auto &s : sids())
    {
        if (!syncableSid(s))
            continue;
        long long n = 0;
        if (E().count(o, s, n) && n > 0)
            t[s] = n;
    }
    return t;
}
void clCount(Obj o, bool quest, Counts &t, Counts &q);

bool wornCounts(Obj pw, Counts &out)
{
    out.clear();
    if (!VAL(pw))
        return false;
    std::string s;
    if (!E().wornExtra(pw, s))
        return false;
    for (auto &kv : s2m_worn::parse(s))
        if (syncableSid(kv.second))
            out[kv.second] += 1;
    return true;
}
} // namespace

namespace pure
{
std::vector<XItem> xItems(const std::string &s)
{
    std::vector<XItem> r;
    size_t i = 0, N = s.size();
    while (i < N)
    {
        if (!isW(s[i]))
        {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < N && isW(s[j]))
            ++j;
        size_t p = i;
        while (p < j)
        {
            size_t k = std::string::npos;
            for (size_t q = j; q-- > p + 1;)
                if (s[q] == 'x' && q + 1 < j && isD(s[q + 1]))
                {
                    k = q;
                    break;
                }
            if (k == std::string::npos)
                break;
            size_t d = k + 1;
            while (d < j && isD(s[d]))
                ++d;
            XItem it;
            it.sid = s.substr(p, k - p);
            it.n = std::strtoll(s.substr(k + 1, d - k - 1).c_str(), nullptr, 10);
            r.push_back(it);
            p = d;
        }
        i = j;
    }
    return r;
}
std::vector<SignItem> signItems(const std::string &s)
{
    std::vector<SignItem> r;
    size_t i = 0, N = s.size();
    while (i < N)
    {
        if ((s[i] == '+' || s[i] == '-') && i + 1 < N && isW(s[i + 1]))
        {
            size_t a = i + 1, j = a;
            while (j < N && isW(s[j]))
                ++j;
            size_t k = std::string::npos;
            for (size_t q = j; q-- > a + 1;)
                if (s[q] == 'x' && q + 1 < j && isD(s[q + 1]))
                {
                    k = q;
                    break;
                }
            if (k != std::string::npos)
            {
                size_t d = k + 1;
                while (d < j && isD(s[d]))
                    ++d;
                SignItem it;
                it.sign = s[i];
                it.sid = s.substr(a, k - a);
                it.n = std::strtoll(s.substr(k + 1, d - k - 1).c_str(), nullptr, 10);
                r.push_back(it);
                i = d;
                continue;
            }
        }
        ++i;
    }
    return r;
}
std::vector<XItem> starItems(const std::string &s)
{
    std::vector<XItem> r;
    size_t i = 0, N = s.size();
    while (i < N)
    {
        if (!isW(s[i]))
        {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < N && isW(s[j]))
            ++j;
        if (j < N && s[j] == '*' && j + 1 < N && isD(s[j + 1]))
        {
            size_t d = j + 1;
            while (d < N && isD(s[d]))
                ++d;
            XItem it;
            it.sid = s.substr(i, j - i);
            it.n = std::strtoll(s.substr(j + 1, d - j - 1).c_str(), nullptr, 10);
            r.push_back(it);
            i = d;
            continue;
        }
        i = j;
    }
    return r;
}
std::string fmt0(double v)
{
    return sf("%.0f", v);
}
std::string numStr(double v)
{
    if (std::floor(v) == v && std::fabs(v) < 9.2e18)
        return sf("%lld", (long long)v);
    return sf("%.14g", v);
}
std::string lockId(const std::string &c, double x, double y, double z)
{
    return sf("%s@%.0f,%.0f,%.0f", c.c_str(), x / 10, y / 10, z / 10);
}
std::string invDelta(const Counts &a, const Counts &b)
{
    std::vector<std::string> r;
    for (auto &kv : b)
    {
        auto it = a.find(kv.first);
        long long d = kv.second - (it == a.end() ? 0 : it->second);
        if (d > 0)
            r.push_back(kv.first + "x" + lld(d));
    }
    std::sort(r.begin(), r.end());
    std::string s;
    for (size_t i = 0; i < r.size(); ++i)
        s += (i ? "," : "") + r[i];
    return s;
}
std::string lsEnc(const Counts &t)
{
    std::vector<std::string> r;
    for (auto &kv : t)
        if (kv.second > 0)
            r.push_back(kv.first + "x" + lld(kv.second));
    std::sort(r.begin(), r.end());
    if (r.empty())
        return "-";
    std::string s;
    for (size_t i = 0; i < r.size(); ++i)
        s += (i ? "," : "") + r[i];
    return s;
}
Counts lsDec(const std::string &s)
{
    Counts t;
    for (auto &it : xItems(s))
        t[it.sid] += it.n;
    return t;
}
std::string clEnc(const Counts &t)
{
    std::vector<std::string> r;
    for (auto &kv : t)
        if (kv.second > 0)
            r.push_back(kv.first + "*" + lld(kv.second));
    std::sort(r.begin(), r.end());
    if (r.empty())
        return "-";
    std::string s;
    for (size_t i = 0; i < r.size(); ++i)
        s += (i ? "." : "") + r[i];
    return s;
}
Counts clDec(const std::string &s)
{
    Counts t;
    for (auto &it : starItems(s))
        t[it.sid] += it.n;
    return t;
}
Counts clAdd(const Counts &a, const Counts &b)
{
    Counts t = a;
    for (auto &kv : b)
        t[kv.first] += kv.second;
    return t;
}
void ssOps(Counts &led, const std::string &ops)
{
    for (auto &it : signItems(ops))
    {
        auto f = led.find(it.sid);
        long long v = (f == led.end() ? 0 : f->second) + (it.sign == '+' ? it.n : -it.n);
        if (v > 0)
            led[it.sid] = v;
        else
            led.erase(it.sid);
    }
}
std::string ssText(const Counts &led)
{
    std::vector<std::string> t;
    for (auto &kv : led)
        t.push_back(kv.first + "x" + lld(kv.second));
    std::sort(t.begin(), t.end());
    std::string s;
    for (size_t i = 0; i < t.size(); ++i)
        s += (i ? "," : "") + t[i];
    return s;
}
std::vector<std::string> ylChunks(std::string txt)
{
    std::vector<std::string> chunks;
    while (txt.size() > 1000)
    {
        std::string head = txt.substr(0, 1000);
        size_t c = head.rfind(',');
        if (c == std::string::npos)
        {
            chunks.push_back(txt.substr(0, 1000));
            txt = txt.substr(1000);
        }
        else
        {
            chunks.push_back(txt.substr(0, c));
            txt = c + 1 < txt.size() ? txt.substr(c + 1) : std::string();
        }
    }
    chunks.push_back(txt);
    return chunks;
}
std::vector<std::string> nodeBits(const std::string &prefix, const std::string &sid, long long n)
{
    std::vector<std::string> r;
    while (n > 0)
    {
        long long part = std::min<long long>(n, 1023);
        n -= part;
        for (int k = 9; k >= 0; --k)
            if (part >= (1LL << k))
            {
                part -= (1LL << k);
                r.push_back(prefix + sid + "_" + lld(1LL << k));
            }
    }
    return r;
}
bool keyParts(const std::string &k, std::string &p, long long &x, long long &y, long long &z)
{
    size_t c2 = k.rfind(',');
    if (c2 == std::string::npos)
        return false;
    size_t c1 = k.rfind(',', c2 == 0 ? 0 : c2 - 1);
    if (c1 == std::string::npos || c1 == c2)
        return false;
    std::string zs = k.substr(c2 + 1), ys = k.substr(c1 + 1, c2 - c1 - 1);
    size_t xe = c1, xs = c1;
    while (xs > 0 && isD(k[xs - 1]))
        --xs;
    if (xs == xe)
        return false;
    if (xs > 0 && k[xs - 1] == '-')
        --xs;
    auto okInt = [](const std::string &s) {
        size_t i = 0;
        if (i < s.size() && s[i] == '-')
            ++i;
        if (i >= s.size())
            return false;
        for (; i < s.size(); ++i)
            if (!isD(s[i]))
                return false;
        return true;
    };
    if (!okInt(zs) || !okInt(ys))
        return false;
    p = k.substr(0, xs);
    x = std::strtoll(k.substr(xs, xe - xs).c_str(), nullptr, 10);
    y = std::strtoll(ys.c_str(), nullptr, 10);
    z = std::strtoll(zs.c_str(), nullptr, 10);
    return true;
}
bool keyClose(const std::string &a, const std::string &b, bool keyfix, long long t)
{
    if (a == b)
        return true;
    if (!keyfix)
        return false;
    std::string pa, pb;
    long long ax, ay, az, bx, by, bz;
    if (!keyParts(a, pa, ax, ay, az) || !keyParts(b, pb, bx, by, bz) || pa != pb)
        return false;
    return std::llabs(ax - bx) <= t && std::llabs(ay - by) <= t && std::llabs(az - bz) <= t;
}
std::optional<std::string> keyGet(const std::set<std::string> &map, const std::string &k, bool keyfix, long long t)
{
    if (map.count(k))
        return k;
    if (!keyfix)
        return std::nullopt;
    std::string p;
    long long x, y, z;
    if (!keyParts(k, p, x, y, z))
        return std::nullopt;
    auto alts = [&](long long n) {
        std::vector<std::string> r;
        for (long long d = -t; d <= t; ++d)
        {
            long long m = n + d;
            r.push_back(lld(m));
            if (m == 0)
                r.push_back("-0");
        }
        return r;
    };
    for (auto &a : alts(x))
        for (auto &b : alts(y))
            for (auto &c : alts(z))
            {
                std::string k2 = p + a + "," + b + "," + c;
                if (map.count(k2))
                    return k2;
            }
    return std::nullopt;
}
bool tokOk(const std::string &v)
{
    if (v.empty())
        return false;
    for (char c : v)
        if (!(isW(c) || c == '-' || c == '.'))
            return false;
    return true;
}
bool idCoords(const std::string &id, double &x, double &y, double &z)
{
    size_t at = id.rfind('@');
    if (at == std::string::npos)
        return false;
    auto f = splitAll(id.substr(at + 1), ',');
    if (f.size() != 3 || !numChars(f[0]) || !numChars(f[1]) || !numChars(f[2]))
        return false;
    auto a = tonum(f[0]), b = tonum(f[1]), c = tonum(f[2]);
    if (!a || !b || !c)
        return false;
    x = *a;
    y = *b;
    z = *c;
    return true;
}
std::string stripWs(const std::string &s)
{
    std::string r;
    for (char c : s)
        if (!isSp(c))
            r += c;
    return r;
}
std::string stripGuid(const std::string &op)
{
    std::string r;
    size_t i = 0;
    while (i < op.size())
    {
        size_t a = i;
        if (op[i] == '.' && i + 1 < op.size() && op[i + 1] == '@')
            a = i + 1;
        if (op[a] == '@' && a + 1 < op.size() && isX(op[a + 1]))
        {
            size_t j = a + 1;
            while (j < op.size() && isX(op[j]))
                ++j;
            i = j;
            continue;
        }
        r += op[i];
        ++i;
    }
    return r;
}
Counts clHold(const Counts &want, const std::map<std::string, EqRow> &eq, bool clammo1)
{
    Counts held;
    if (!clammo1)
        return held;
    std::vector<std::string> ws;
    for (auto &kv : want)
    {
        auto e = eq.find(kv.first);
        if (e != eq.end() && e->second.ammo && e->second.max.value_or(0) > 0 && kv.second > 0)
            ws.push_back(kv.first);
    }
    std::sort(ws.begin(), ws.end(), [&](const std::string &a, const std::string &b) {
        double ma = *eq.at(a).max, mb = *eq.at(b).max;
        if (ma != mb)
            return ma < mb;
        return a < b;
    });
    std::map<std::string, double> bud;
    for (auto &sid : ws)
    {
        const EqRow &e = eq.at(sid);
        if (!bud.count(*e.ammo))
        {
            auto w = want.find(*e.ammo);
            bud[*e.ammo] = w == want.end() ? 0 : (double)w->second;
        }
        long long k = std::min<long long>(want.at(sid), (long long)std::floor(bud[*e.ammo] / *e.max));
        bud[*e.ammo] -= k * *e.max;
        if (k < want.at(sid))
            held[sid] = want.at(sid) - k;
    }
    return held;
}
std::pair<Counts, Counts> clRest(Counts &gv, const Counts &want, const Counts &t, const Counts &q,
                                 const std::set<std::string> *Q)
{
    Counts now = clAdd(t, q), t2, q2;
    for (auto &kv : clAdd(want, now))
    {
        const std::string &sid = kv.first;
        auto g = [](const Counts &c, const std::string &k) {
            auto i = c.find(k);
            return i == c.end() ? 0LL : i->second;
        };
        long long n = std::max<long long>(0, g(want, sid) + g(now, sid) - g(gv, sid));
        if (n > 0)
        {
            if ((Q && Q->count(sid)) || q.count(sid))
                q2[sid] = n;
            else
                t2[sid] = n;
        }
    }
    gv = now;
    return {t2, q2};
}
long long qgGive(long long n, long long tot, long long have)
{
    return std::max<long long>(0, std::min(n, tot - have));
}
std::string qgKey(const char *kind, const std::string &src, const std::string &sid, long long n, long long tot,
                  const std::string &who)
{
    return std::string(kind) + "@" + src + ";" + sid + ";" + std::to_string(n) + ";" + std::to_string(tot) + ";" + who;
}
bool qgParse(const std::string &k, std::string &kind, std::string &src, std::string &sid, long long &n, long long &tot,
             std::string &who)
{
    if (k.size() < 4 || k[2] != '@' || (k.compare(0, 2, "qg") != 0 && k.compare(0, 2, "qc") != 0))
        return false;
    std::vector<std::string> f;
    size_t a = 3;
    while (true)
    {
        size_t b = k.find(';', a);
        f.push_back(k.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos)
            break;
        a = b + 1;
    }
    if (f.size() != 5 || f[0].empty() || !tokOk(f[1]) || f[2].empty() || f[3].empty() || f[4].empty())
        return false;
    for (char c : f[0] + f[4])
        if (c == '|' || c == '#' || c == ' ' || c == '\t')
            return false;
    for (int i = 2; i < 4; ++i)
        for (char c : f[(size_t)i])
            if (c < '0' || c > '9')
                return false;
    if (f[2].size() > 9 || f[3].size() > 9)
        return false;
    int64_t nv = 0, totv = 0;
    if (!nola::parse_i64(f[2], nv) || !nola::parse_i64(f[3], totv))
        return false;
    kind = k.substr(0, 2);
    src = f[0];
    sid = f[1];
    n = nv;
    tot = totv;
    who = f[4];
    return n > 0;
}
double hopSeconds(double len)
{
    if (!(len > 0.0))
        return 0.0;
    return std::clamp(len / 1400.0, 0.18, 0.55);
}
double hopAdvance(double t, double len, double dt)
{
    const double dur = hopSeconds(len);
    if (dur <= 0.0)
        return 1.0;
    if (!(dt > 0.0))
        return std::clamp(t, 0.0, 1.0);
    return std::min(1.0, std::clamp(t, 0.0, 1.0) + std::clamp(dt, 0.0, 0.1) / dur);
}
V3 hopAt(const V3 &from, const V3 &to, double t)
{
    const double p = std::clamp(t, 0.0, 1.0);
    const double e = p * p * (3.0 - 2.0 * p);
    const double len = std::sqrt(sq(to.x - from.x) + sq(to.y - from.y) + sq(to.z - from.z));
    const double lift = std::min(160.0, len * 0.12) * std::sin(3.14159265358979323846 * p);
    return V3{from.x + (to.x - from.x) * e, from.y + (to.y - from.y) * e, from.z + (to.z - from.z) * e + lift};
}
ArtMove artMoveOf(const std::string &sid, double dist)
{
    const bool bolt = sid == "AArtifactWeirdBolt";
    // A native hop or teleport stays a jump even on the bolt; anything shorter is the carried
    // artifact sliding along with the anomaly and must not wake the wire 60 times a second.
    const bool big = dist > (bolt ? 300.0 : 15.0);
    return ArtMove{big, bolt && !big && dist > 1.0};
}
double artMoveLogGap(const ArtMove &m)
{
    return m.carry ? 5.0 : 1.0;
}
double artMoveUrgentGap(const ArtMove &m)
{
    return (m.jump || !m.carry) ? 0.1 : 0.2;
}
} // namespace pure

using namespace pure;

namespace
{
double numOr(const std::string &s, double d)
{
    auto v = tonum(s);
    return v ? *v : d;
}
bool exactXN(const std::string &ent, std::string &sid, long long &n)
{
    if (!allOf(ent, isW))
        return false;
    for (size_t k = ent.size(); k-- > 1;)
    {
        if (ent[k] != 'x')
            continue;
        std::string d = ent.substr(k + 1);
        if (!allOf(d, isD))
            continue;
        sid = ent.substr(0, k);
        n = std::strtoll(d.c_str(), nullptr, 10);
        return true;
    }
    return false;
}
size_t humanAt(const std::string &s, size_t from, size_t &end)
{
    static const std::string p = "BP_AI_Human_C_";
    size_t i = from;
    while ((i = s.find(p, i)) != std::string::npos)
    {
        size_t j = i + p.size();
        size_t k = j;
        while (k < s.size() && isD(s[k]))
            ++k;
        if (k > j)
        {
            end = k;
            return i;
        }
        ++i;
    }
    return std::string::npos;
}
std::optional<std::string> humanName(const std::string &full)
{
    size_t e = 0, a = humanAt(full, 0, e);
    if (a == std::string::npos)
        return std::nullopt;
    return full.substr(a, e - a);
}
bool isHumanId(const std::string &s)
{
    size_t e = 0, a = humanAt(s, 0, e);
    return a == 0 && e == s.size();
}
bool hexRun(const std::string &k, size_t at, size_t &end)
{
    size_t j = at;
    while (j < k.size() && isX(k[j]))
        ++j;
    end = j;
    return j > at;
}
bool keyLsc(const std::string &k, std::string &sid, std::string &rest)
{
    if (!startsWith(k, "lsc@"))
        return false;
    size_t e;
    if (!hexRun(k, 4, e) || e >= k.size() || k[e] != ';')
        return false;
    sid = k.substr(4, e - 4);
    rest = k.substr(e + 1);
    return true;
}
bool keyLsl(const std::string &k, std::string &sid, std::string &rest)
{
    if (!startsWith(k, "lsl@"))
        return false;
    size_t e;
    if (!hexRun(k, 4, e) || k.compare(e, 3, ";c;") != 0)
        return false;
    sid = k.substr(4, e - 4);
    rest = k.substr(e + 3);
    return true;
}
bool keyCtake(const std::string &k, std::string &sid, std::string &items)
{
    if (!startsWith(k, "ctake@"))
        return false;
    size_t e;
    if (!hexRun(k, 6, e) || e >= k.size() || k[e] != ';')
        return false;
    size_t f = k.find(';', e + 1);
    if (f == std::string::npos || f == e + 1)
        return false;
    sid = k.substr(6, e - 6);
    size_t g = k.find(';', f + 1);
    items = k.substr(f + 1, g == std::string::npos ? std::string::npos : g - f - 1);
    return true;
}
bool keyCput(const std::string &k, std::string &sid, std::string &items)
{
    if (!startsWith(k, "cput@"))
        return false;
    size_t e;
    if (!hexRun(k, 5, e) || e >= k.size() || k[e] != ';')
        return false;
    size_t f = k.find(';', e + 1);
    if (f == std::string::npos || f == e + 1)
        return false;
    sid = k.substr(5, e - 5);
    size_t g = k.find(';', f + 1);
    items = k.substr(f + 1, g == std::string::npos ? std::string::npos : g - f - 1);
    return true;
}
std::vector<s2x_is::IState> keyStates(const std::string &k)
{
    std::vector<s2x_is::IState> r;
    if (!startsWith(k, "cput@") && !startsWith(k, "ctake@"))
        return r;
    size_t a = k.find(';');
    size_t b = a == std::string::npos ? a : k.find(';', a + 1);
    size_t c = b == std::string::npos ? b : k.find(';', b + 1);
    if (c == std::string::npos || k.compare(c + 1, 3, "is=") != 0)
        return r;
    if (!s2x_is::decList(k.substr(c + 4), r))
        r.clear();
    return r;
}
int keyCdelta(const std::string &k, std::string &sid, std::string &items)
{
    if (keyCtake(k, sid, items))
        return -1;
    if (keyCput(k, sid, items))
        return 1;
    return 0;
}
bool keyCtakeSid(const std::string &k, std::string &sid)
{
    if (!startsWith(k, "ctake@"))
        return false;
    size_t e;
    if (!hexRun(k, 6, e) || e >= k.size() || k[e] != ';')
        return false;
    sid = k.substr(6, e - 6);
    return true;
}
bool numPrefix(const std::string &f, double &v)
{
    size_t i = 0;
    while (i < f.size() && (isD(f[i]) || f[i] == '-' || f[i] == '.'))
        ++i;
    if (i == 0)
        return false;
    auto n = tonum(f.substr(0, i));
    if (!n)
        return false;
    v = *n;
    return true;
}
bool fullNum(const std::string &f, double &v)
{
    if (!numChars(f))
        return false;
    auto n = tonum(f);
    if (!n)
        return false;
    v = *n;
    return true;
}
bool fullInt(const std::string &f, double &v)
{
    if (!intChars(f))
        return false;
    auto n = tonum(f);
    if (!n)
        return false;
    v = *n;
    return true;
}
bool wq(const std::string &s)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!(isW(c) || c == '?'))
            return false;
    return true;
}
bool clList(const std::string &s)
{
    for (char c : s)
        if (!(isW(c) || c == '*' || c == '.' || c == '-'))
            return false;
    return true;
}
std::string join(const std::vector<std::string> &v, const char *sep)
{
    std::string s;
    for (size_t i = 0; i < v.size(); ++i)
    {
        if (i)
            s += sep;
        s += v[i];
    }
    return s;
}
long long g0(const Counts &c, const std::string &k)
{
    auto i = c.find(k);
    return i == c.end() ? 0 : i->second;
}
Obj interacted(Obj pw)
{
    if (!VAL(pw))
        return 0;
    Obj a = E().interacted(pw);
    return VAL(a) ? a : 0;
}
bool aliveOr(Obj o, bool def)
{
    bool a = def;
    if (!VAL(o) || !E().alive(o, a))
        return def;
    return a;
}
Counts invSnapI(Obj pw, long long &m)
{
    Counts t = countAll(pw);
    m = 0;
    long long mm = 0;
    if (VAL(pw) && E().money(pw, mm))
        m = mm;
    return t;
}

void takenLoad()
{
    Taken &T = S().tk;
    T.loaded = true;
    T.set.clear();
    T.list.clear();
    ++T.gen;
    S().pt.base.clear();
    S().pt.ix = 0;
    S().pt.retry.clear();
    if (!HOST())
        return;
    s2m_vault_cloud_ensure_restored();
    std::string text;
    if (E().readText("taken.txt", text))
        for (auto &l : lines(text))
        {
            std::string k = stripWs(l);
            if (!k.empty() && !T.set.count(k))
            {
                T.set.insert(k);
                T.list.push_back(k);
            }
        }
    ++T.gen;
    S().pt.base = T.set;
    LOG("items.taken_load ok=1 file=taken.txt keys=" + std::to_string(T.list.size()));
}
std::set<std::string> &mineSet()
{
    Taken &T = S().tk;
    if (T.mineLoaded)
        return T.mine;
    T.mineLoaded = true;
    std::string text;
    if (E().readText(mineFile(), text))
    {
        for (auto &l : lines(text))
        {
            std::string k = stripWs(l);
            if (!k.empty())
                T.mine.insert(k);
        }
    }
    else if (HOST())
    {
        std::string g, out;
        int n = 0;
        if (E().readText("taken.txt", g))
            for (auto &l : lines(g))
            {
                std::string k = stripWs(l);
                if (k.empty())
                    continue;
                T.mine.insert(k);
                ++n;
                out += k + "\n";
            }
        E().writeText(mineFile(), out);
        LOG(sf("items.taken_migrate ok=1 file=%s from=taken.txt keys=%d", mineFile(), n));
    }
    return T.mine;
}
void takenMineAdd(const std::string &key)
{
    auto &M2 = mineSet();
    if (M2.count(key))
        return;
    M2.insert(key);
    E().appendText(mineFile(), key + "\n");
}
bool takenAdd(const std::string &key)
{
    Taken &T = S().tk;
    if (!T.loaded)
        takenLoad();
    if (key.empty() || T.set.count(key))
        return false;
    T.set.insert(key);
    T.list.push_back(key);
    ++T.gen;
    if (HOST())
    {
        E().appendText("taken.txt", key + "\n");
        s2m_vault_cloud_mirror_file("taken.txt");
        if (T.loaded)
        {
            Loot &L = S().loot;
            const double expAt = NOW() + 2.5;
            bool dup = false;
            for (auto &u : L.xUrgent)
            {
                if (u.first == key)
                {
                    u.second = expAt;
                    dup = true;
                    break;
                }
            }
            if (!dup)
            {
                if (L.xUrgent.size() >= 32)
                    L.xUrgent.pop_front();
                L.xUrgent.emplace_back(key, expAt);
            }
            L.xWinAt = -1e9;
        }
    }
    LOGD("items.taken_add key=" + lf_q(key) + " total=" + std::to_string(T.list.size()));
    return true;
}
bool takenHas(const std::string &k)
{
    return S().tk.loaded && S().tk.set.count(k) != 0;
}
bool dropHas(Obj o);
bool dropSeen(Obj o);
std::string dKey(Obj o);
bool dropClaimPending(double x, double y, double z, const std::string &mesh, Obj actor, const std::string &dkey,
                      double now);
void dropClear(const char *why);
void qgReset(const char *why);
void gClear();
void tkReset(const std::string &why)
{
    State &st = S();
    size_t n = st.tk.list.size();
    st.tk.set.clear();
    st.tk.list.clear();
    ++st.tk.gen;
    st.tk.loaded = true;
    st.tk.mine.clear();
    st.tk.mineLoaded = true;
    if (HOST())
        takenLoad();
    else
        E().writeText(mineFile(), "");
    st.ss = Ss{};
    if (!HOST())
        E().writeText("ss_box.txt", "");
    st.loot.xi = 0;
    st.loot.xWinAt = -1e9;
    st.loot.xFastUntil = -1e9;
    st.loot.tkLogAt = -1e9;
    st.loot.tkLogBatch = 0;
    st.loot.xCached.clear();
    st.loot.xUrgent.clear();
    st.loot.given.clear();
    st.loot.qkeep.clear();
    qgReset(why.c_str());
    st.qg.mine.clear();
    st.qg.loaded = true;
    st.qg.fresh = false;
    E().writeText(qgMineFile(), "");
    st.tList.clear();
    st.tOut.reset();
    gClear();
    dropClear(why.c_str());
    {
        auto gt = E().gameSecs();
        nola::diag::note("A5|tkreset", why, NOW(), [&] {
            return "items.taken_reset_diag why=" + lf_q(why) + " dropped=" + std::to_string(n) +
                   " canon=" + std::to_string(st.ls.canon.size()) + " mine=" + std::to_string(st.ls.mine.size()) +
                   " gt_s=" + (gt ? std::to_string((long long)*gt) : std::string("nil"));
        });
    }
    st.pt.applied.clear();
    st.pt.base.clear();
    st.pt.init = false;
    st.pt.ix = 0;
    st.pt.retry.clear();
    Ls &L = st.ls;
    L.canon.clear();
    L.mine.clear();
    L.cb.clear();
    L.done.clear();
    L.rc.clear();
    L.emp.clear();
    L.nog.clear();
    L.ix = 0;
    L.crd.reset();
    st.ap.taken.clear();
    st.ap.myCount.clear();
    st.ap.myPend.clear();
    LOG(sf("items.taken_reset why=%s dropped=%d", lf_q(why).c_str(), (int)n));
}
std::string tkTag(const std::string &s, std::vector<std::string> &keys)
{
    keys = splitNE(s, '|');
    std::string tag;
    if (!keys.empty() && keys[0].size() > 1 && keys[0][0] == '=')
    {
        tag = keys[0].substr(1);
        keys.erase(keys.begin());
    }
    return tag;
}
std::string corpseKey(Obj o)
{
    V3 q;
    E().loc(o, q);
    return sf("corpse@%.0f,%.0f", q.x / 100, q.y / 100);
}
Obj findPawnByName(const std::string &id)
{
    for (Obj o : E().all("Pawn"))
        if (VAL(o) && E().full(o).find(id) != std::string::npos)
            return o;
    return 0;
}

void qgClaim(const std::string &k, int pid);
bool tIn(const std::string &k, int pid)
{
    if (k.compare(0, 3, "qc@") == 0)
    {
        qgClaim(k, pid);
        return false;
    }
    return !takenHas(k) && takenAdd(k);
}
bool lsNoG(Obj o);

void lootHotIn(Loot &L)
{
    if (L.hotIn)
        return;
    L.hotIn = true;
    auto k = x0::hot::logic::unpack(x0::hot::logic::take("LOOT"));
    if (!k.ok)
        return;
    double t = NOW();
    L.seq = std::max(L.seq, k.seq);
    for (auto &s : k.keys)
    {
        std::string v = s.substr(1);
        if (s[0] == 'd')
            L.done[numOr(v, 0)] = t;
        else if (s[0] == 'a')
            L.applied[numOr(v, 0)] = t;
        else if (s[0] == 'g')
            L.given.insert(v);
        else if (s[0] == 'k')
            L.qkeep.insert(v);
    }
    LOG(sf("items.hot_keep ok=1 seq=%lld keys=%d", L.seq, (int)k.keys.size()));
}

void lootHotOut(Loot &L)
{
    std::vector<std::string> keys;
    keys.reserve(L.done.size() + L.applied.size() + L.given.size() + L.qkeep.size());
    for (auto &kv : L.done)
        keys.push_back("d" + lld((long long)kv.first));
    for (auto &kv : L.applied)
        keys.push_back("a" + lld((long long)kv.first));
    for (auto &g : L.given)
        keys.push_back("g" + g);
    for (auto &q : L.qkeep)
        keys.push_back("k" + q);
    std::string p = x0::hot::logic::pack(L.seq, keys);
    if (!x0::hot::logic::keep("LOOT", p))
        LOGW(sf("items.hot_keep ok=0 why=env_limit_trunc len_b=%d", (int)p.size()));
}

void lootTickRun();

void lootTick()
{
    lootHotIn(S().loot);
    lootTickRun();
}

void lootTickRun()
{
    if (!FON("loot"))
        return;
    State &st = S();
    Loot &L = st.loot;
    L.init = true;
    double now = NOW();
    if (!st.tk.loaded)
        takenLoad();
    Obj lp = E().pawn();
    if (!VAL(lp))
        return;
    if (HOST())
    {
        if (F("cloot", 0) == 1)
            L.corpses.clear();
        else if (now - L.lastScan >= 1)
        {
            L.lastScan = now;
            V3 lpos;
            E().loc(lp, lpos);
            std::vector<std::string> r;
            for (Obj o : E().all("Pawn"))
            {
                if (!VAL(o))
                    continue;
                if (r.size() < 4 && o != lp && !E().isOwnBody(o) && !aliveOr(o, true))
                {
                    auto nm = humanName(E().full(o));
                    if (nm && L.given.count(*nm))
                        nola::diag::note("A3|corpse|" + *nm, "excluded-delivered", now,
                                         [&] { return "loot.exclude why=already_delivered corpse=" + lf_q(*nm); });
                    if (nm && !takenHas(corpseKey(o)) && !lsNoG(o))
                    {
                        V3 q;
                        E().loc(o, q);
                        if (sq(q.x - lpos.x) + sq(q.y - lpos.y) < sq(3000))
                            r.push_back(sf("%s@%.0f,%.0f,%.0f", nm->c_str(), q.x, q.y, q.z));
                    }
                }
            }
            L.corpses = join(r, "|");
        }
        std::string tk;
        int tkAdded = 0;
        if (MC())
        {
            for (int v = 0; v < E().views(); ++v)
                if (PARTV("T", tk, v) && !tk.empty() && FON("taken"))
                    for (auto &k : splitNE(tk, '|'))
                        if (tIn(k, E().viewPid(v)))
                            ++tkAdded;
        }
        else if (PART("T", tk) && !tk.empty() && FON("taken"))
            for (auto &k : splitNE(tk, '|'))
                if (tIn(k, -1))
                    ++tkAdded;
        if (tkAdded > 0)
            LOG(sf("items.taken_sync count=%d total=%zu", tkAdded, st.tk.list.size()));
        std::string q;
        if (PART("Q", q))
        {
            size_t sc = q.find(';');
            std::string ss = sc == std::string::npos ? "" : q.substr(0, sc);
            std::string id = sc == std::string::npos ? "" : q.substr(sc + 1);
            if (allOf(ss, isD) && isHumanId(id))
            {
                double seq = numOr(ss, 0);
                if (!L.done.count(seq))
                {
                    L.done[seq] = now;
                    long long sqn = (long long)seq;
                    Obj o = findPawnByName(id);
                    if (!o)
                        LOGW("loot.req ok=0 why=pawn_not_found corpse=" + id + " seq=" + lld(sqn));
                    else if (aliveOr(o, false))
                        LOGW("loot.req ok=0 why=still_alive corpse=" + id + " seq=" + lld(sqn));
                    else if (L.given.count(id) || takenHas(corpseKey(o)))
                        LOGW("loot.req ok=0 why=already_delivered corpse=" + id + " seq=" + lld(sqn));
                    else
                    {
                        double t0 = NOW();
                        std::vector<std::string> items;
                        Counts c, qItems;
                        bool wantQi = FI("qitem", 0) != 1 && FI("qimirror", 0) == 1;
                        if (wantQi)
                            clCount(o, true, c, qItems);
                        else
                            c = countAll(o, false);
                        for (auto &kv : c)
                            if (kv.second > 0)
                                items.push_back(kv.first + "x" + lld(kv.second));
                        L.given.insert(id);
                        bool hasQi = false;
                        if (FI("qitem", 0) == 1)
                            hasQi = E().qiCorpse(o, id);
                        else if (wantQi)
                            hasQi = !qItems.empty();
                        if (hasQi)
                            L.qkeep.insert(id);
                        else
                            takenAdd(corpseKey(o));
                        L.replyQ.push_back(LootReply{sqn, id, join(items, "|"), std::nullopt});
                        LOG(sf("loot.req ok=1 corpse=%s seq=%lld items=%d dt_ms=%.1f list=%s", id.c_str(), sqn,
                               (int)items.size(), (NOW() - t0) * 1000.0, lf_q(join(items, " ")).c_str()));
                        nola::diag::note("A3|reply|" + id, "reply", NOW(), [&] {
                            return "loot.reply act=counts_only corpse=" + id + " seq=" + lld(sqn) +
                                   " items=" + std::to_string(items.size()) +
                                   " resend_s=" + std::to_string((long long)F("resend", 6));
                        });
                    }
                }
            }
        }
        if (!L.given.empty())
        {
            Obj ia = interacted(E().controller());
            if (ia)
            {
                auto nm = humanName(E().full(ia));
                if (nm && L.given.count(*nm) && !L.qkeep.count(*nm))
                {
                    bool vis = false;
                    Obj w = E().first("InventoryNew");
                    if (w)
                        E().visible(w, vis);
                    if (vis)
                    {
                        bool ok = E().closeLoot(E().controller());
                        NOLA_CEN_EV("lootclose", "body_given", *nm);
                        LOG(sf("loot.close ok=%d why=body_given corpse=%s", ok ? 1 : 0, nm->c_str()));
                        nola::diag::note("A3|host|" + *nm, ok ? "loot-close-ok" : "loot-close-failed", now, [&] {
                            return std::string("loot.close_diag ok=") + (ok ? "1" : "0") +
                                   " why=body_given corpse=" + *nm;
                        });
                    }
                }
            }
        }
    }
    else
    {
        std::optional<std::pair<std::string, double>> near;
        V3 lpos;
        E().loc(lp, lpos);
        std::string cs;
        bool hasC = PART("C", cs);
        for (auto &ent : splitNE(cs, '|'))
        {
            size_t at = ent.find('@');
            if (at == std::string::npos)
                continue;
            std::string id = ent.substr(0, at);
            auto f = splitAll(ent.substr(at + 1), ',');
            double x, y, z;
            if (!isHumanId(id) || f.size() != 3 || !fullNum(f[0], x) || !fullNum(f[1], y) || !fullNum(f[2], z))
                continue;
            double d = std::sqrt(sq(x - lpos.x) + sq(y - lpos.y));
            if (d < F("lootr", 700) && (!near || d < near->second))
                near = std::make_pair(id, d);
        }
        std::string xs;
        PART("X", xs);
        std::vector<std::string> xk;
        std::string xc = tkTag(xs, xk);
        if (!xc.empty())
        {
            if (st.tk.cid && *st.tk.cid != xc)
                tkReset("host_campaign_changed:" + *st.tk.cid + "->" + xc);
            st.tk.cid = xc;
        }
        int tkAdded = 0;
        for (auto &k : xk)
            if (!takenHas(k) && takenAdd(k))
                ++tkAdded;
        if (tkAdded > 0)
            L.tkLogBatch += tkAdded;
        if (L.tkLogBatch > 0 && now - L.tkLogAt >= 1.0)
        {
            LOG(sf("items.taken_sync count=%d total=%zu", L.tkLogBatch, st.tk.list.size()));
            L.tkLogAt = now;
            L.tkLogBatch = 0;
        }
        bool down = E().keyDownG();
        auto latch = E().keyLatch();
        bool latched = latch && (now - *latch) < 1.0 && (!L.latchUsed || *L.latchUsed != *latch);
        if (latched)
            L.latchUsed = latch;
        double lr = F("lootreq", 0);
        bool want = latched || (down && !L.keyDown) || (lr != 0 && lr != L.reqSeen);
        L.keyDown = down;
        L.reqSeen = lr;
        if (want)
        {
            if (near)
            {
                L.seq += 1;
                L.req = LootReq{L.seq, near->first, now + 3};
                LOG(sf("loot.req_send seq=%lld corpse=%s dist_cm=%.0f", L.seq, near->first.c_str(), near->second));
                nola::diag::note("A3|req|" + near->first, "request", now, [&] {
                    return sf("loot.req_diag seq=%lld corpse=%s dist_cm=%.1f", L.seq, near->first.c_str(),
                              near->second);
                });
            }
            else
                LOG(sf("loot.req_none why=out_of_range rad_cm=%.0f host_list=%s", F("lootr", 700),
                       lf_q(hasC ? cs : std::string("nil")).c_str()));
        }
        std::string r;
        if (PART("R", r))
        {
            size_t a = r.find(';');
            size_t b = a == std::string::npos ? std::string::npos : r.find(';', a + 1);
            if (b != std::string::npos)
            {
                std::string ss = r.substr(0, a), id = r.substr(a + 1, b - a - 1), items = r.substr(b + 1);
                if (allOf(ss, isD) && isHumanId(id))
                {
                    double seq = numOr(ss, 0);
                    if (!L.applied.count(seq))
                    {
                        L.applied[seq] = now;
                        std::vector<std::string> got;
                        for (auto &ent : splitNE(items, '|'))
                        {
                            std::string sid;
                            long long n;
                            if (!exactXN(ent, sid, n))
                                continue;
                            long long b4 = 0, af = 0;
                            if (E().invReadable(lp))
                                E().count(lp, sid, b4);
                            else
                                ++S().invGuard;
                            bool ok = E().createItem(sid, 0, n);
                            if (E().invReadable(lp))
                                E().count(lp, sid, af);
                            else
                                ++S().invGuard;
                            got.push_back(sf("%s+%lld(%lld->%lld,ok=%d)", sid.c_str(), n, b4, af, ok ? 1 : 0));
                        }
                        LOG("loot.got seq=" + lld((long long)seq) + " corpse=" + id + " items=" + lf_q(join(got, ";")));
                        nola::diag::note("A3|got|" + id, "applied", now, [&] {
                            return "loot.got_diag seq=" + lld((long long)seq) + " corpse=" + id +
                                   " mode=pristine items=" + lf_q(join(got, ";"));
                        });
                    }
                }
            }
        }
    }
}

std::string lootOutI()
{
    State &st = S();
    Loot &L = st.loot;
    if (!L.init || !FON("loot"))
        return "";
    double now = NOW();
    std::string s;
    if (HOST())
    {
        auto &TL = st.tk.list;
        std::string cid = E().campaign();
        if (cid.empty() && TL.empty() && L.xUrgent.empty())
        {
            L.xCached.clear();
            L.xUrgent.clear();
            L.xWinAt = -1e9;
        }
        else
        {
            const bool fast = (now < L.xFastUntil);
            constexpr double kXPulse = 0.25;
            const double xPeriod = fast ? 0.10 : 0.45;
            const long long xMaxKeys = fast ? 24 : 12;
            const size_t xMaxBytes = fast ? 600 : 400;
            const double elapsed = now - L.xWinAt;
            if (L.xWinAt < -1e8 || elapsed < 0 || elapsed >= xPeriod - 1e-6)
            {
                std::vector<std::string> part;
                size_t bytes = 3; // "#X:"
                if (!cid.empty())
                {
                    std::string cp = "=" + cid;
                    bytes += cp.size();
                    part.push_back(std::move(cp));
                }
                std::set<std::string> included;
                long long emitted = 0;
                for (auto it = L.xUrgent.begin(); it != L.xUrgent.end();)
                {
                    if (now >= it->second)
                        it = L.xUrgent.erase(it);
                    else
                        ++it;
                }
                std::vector<std::pair<std::string, double>> requeue;
                while (!L.xUrgent.empty())
                {
                    const auto &u = L.xUrgent.front();
                    if (included.count(u.first))
                    {
                        requeue.push_back(std::move(L.xUrgent.front()));
                        L.xUrgent.pop_front();
                        continue;
                    }
                    size_t add = (part.empty() ? 0 : 1) + u.first.size();
                    if (emitted > 0 && bytes + add > xMaxBytes)
                        break;
                    bytes += add;
                    part.push_back(u.first);
                    included.insert(u.first);
                    ++emitted;
                    requeue.push_back(std::move(L.xUrgent.front()));
                    L.xUrgent.pop_front();
                }
                for (auto &u : requeue)
                    L.xUrgent.push_back(std::move(u));
                if (!TL.empty() && emitted < xMaxKeys)
                {
                    long long n = (long long)TL.size();
                    if (L.xi < 0 || L.xi >= n)
                        L.xi = 0;
                    long long stepped = 0;
                    for (long long i = 0; i < n && emitted < xMaxKeys; ++i)
                    {
                        const std::string &ent = TL[(size_t)((L.xi + i) % n)];
                        if (included.count(ent))
                        {
                            ++stepped;
                            continue;
                        }
                        size_t add = (part.empty() ? 0 : 1) + ent.size();
                        if (emitted > 0 && bytes + add > xMaxBytes)
                            break;
                        bytes += add;
                        part.push_back(ent);
                        included.insert(ent);
                        ++emitted;
                        ++stepped;
                    }
                    L.xi = (L.xi + stepped) % n;
                }
                L.xCached = part.empty() ? std::string() : ("#X:" + join(part, "|"));
                L.xWinAt = now;
                L.xAt = now;
                ++L.xBatches;
                if (L.xCached.size() > L.xPeakBytes)
                    L.xPeakBytes = L.xCached.size();
            }
            if (now - L.xWinAt < kXPulse)
            {
                if (!L.xCached.empty())
                    s += L.xCached;
            }
            else
            {
                ++L.xSuppressed;
            }
        }
        if (!L.corpses.empty())
            s += "#C:" + L.corpses;
        auto &Q = L.replyQ;
        if (!Q.empty())
        {
            LootReply *h = &Q.front();
            if (!h->at)
                h->at = now;
            if (now >= *h->at + F("resend", 6))
            {
                std::string eid = h->id;
                long long eseq = h->seq;
                nola::diag::note("A3|ack|" + eid, "expired", now, [&] {
                    return "loot.ack_expire why=no_ack seq=" + lld(eseq) + " corpse=" + eid +
                           " resend_s=" + std::to_string((long long)F("resend", 6));
                });
                Q.pop_front();
                h = Q.empty() ? nullptr : &Q.front();
                if (h)
                    h->at = now;
            }
            if (h)
                s += sf("#R:%lld;%s;%s", h->seq, h->id.c_str(), h->str.c_str());
        }
    }
    else
    {
        if (L.req && now < L.req->untilT)
            s += sf("#Q:%lld;%s", L.req->seq, L.req->id.c_str());
        if (st.tOut)
        {
            st.tList.push_back(TOut{st.tOut->id, now + F("resend", 6)});
            st.tOut.reset();
        }
        if (!st.tList.empty())
        {
            std::vector<TOut> keep;
            std::vector<std::string> ids;
            for (auto &e : st.tList)
                if (now < e.untilT)
                {
                    keep.push_back(e);
                    ids.push_back(e.id);
                }
            st.tList = keep;
            if (!ids.empty())
                s += "#T:" + join(ids, "|");
        }
    }
    return s;
}

bool gHide(Obj o)
{
    if (!E().setHidden(o, true))
        return false;
    E().setCollision(o, false);
    E().setInteraction(o, false);
    bool hidden = false;
    return E().hidden(o, hidden) && hidden;
}
std::string meshOf(Obj o)
{
    auto m = E().meshName(o, "MeshComponent");
    return m ? *m : std::string("?");
}
std::string gPos(double x, double y, double z)
{
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
        return {};
    return sf("%.0f,%.0f,%.0f", x, y, z);
}
constexpr double G_RADIUS = 15;
constexpr double G_MARGIN = 3;
double gDist(const V3 &a, const V3 &b)
{
    return std::sqrt(sq(a.x - b.x) + sq(a.y - b.y) + sq(a.z - b.z));
}
std::string gKey(double x, double y, double z, const std::string &cls, const std::string &mesh)
{
    std::string p = gPos(x, y, z);
    return p.empty() ? p : p + ";" + cls + ";" + mesh;
}
std::string gLocal(Obj o)
{
    return std::to_string(E().addr(o)) + "|" + E().full(o);
}
struct GMatch
{
    Obj o = 0;
    std::string local;
    V3 pos;
    double d = 0;
    bool ambiguous = false;
};
struct GSweepActor
{
    Obj o = 0;
    std::string local;
    V3 pos;
    bool hid = false;
};
struct GSweepIndex
{
    std::unordered_map<std::string, std::unordered_map<std::string, std::vector<GSweepActor>>> byClsMesh;
    std::unordered_map<std::string, std::unordered_map<std::string, std::unordered_map<std::string, Ground::Copy>>>
        goneByClsMesh;

    void syncGoneAdd(const Ground::Copy &c)
    {
        goneByClsMesh[c.cls][c.mesh][c.local] = c;
    }
    void syncGoneErase(const std::string &cls, const std::string &mesh, const std::string &local)
    {
        auto ci = goneByClsMesh.find(cls);
        if (ci == goneByClsMesh.end())
            return;
        auto mi = ci->second.find(mesh);
        if (mi == ci->second.end())
            return;
        mi->second.erase(local);
    }
    void markHidden(const std::string &cls, const std::string &mesh, const std::string &local)
    {
        auto ci = byClsMesh.find(cls);
        if (ci == byClsMesh.end())
            return;
        auto mi = ci->second.find(mesh);
        if (mi == ci->second.end())
            return;
        for (auto &a : mi->second)
            if (a.local == local)
                a.hid = true;
    }
};
void gRemember(const std::string &key, const std::string &cls, const std::string &mesh, const GMatch &m,
               GSweepIndex *idx = nullptr)
{
    if (key.empty() || m.local.empty() || m.ambiguous)
        return;
    Ground &G = S().ground;
    Ground::Copy copy{m.local, cls, mesh, m.pos};
    auto old = G.used.find(key);
    if (m.o && old != G.used.end() && old->second.local != m.local)
    {
        std::string previous = old->second.local;
        std::string prevCls = old->second.cls;
        std::string prevMesh = old->second.mesh;
        for (auto &kv : G.used)
            if (kv.second.local == previous)
                kv.second = copy;
        G.gone.erase(previous);
        G.usedLocal.erase(previous);
        if (idx)
            idx->syncGoneErase(prevCls, prevMesh, previous);
    }
    G.used[key] = copy;
    G.usedLocal.insert(m.local);
    G.gone[m.local] = copy;
    if (idx)
        idx->syncGoneAdd(copy);
}
GMatch gPickBest(const std::vector<GMatch> &copies, const V3 &at, const std::string &key)
{
    Ground &G = S().ground;
    GMatch best;
    double first = G_RADIUS + G_MARGIN + 1;
    for (auto m : copies)
    {
        m.d = gDist(m.pos, at);
        if (!(m.d <= G_RADIUS + G_MARGIN))
            continue;
        if (m.d < first - 1e-6 || (std::fabs(m.d - first) <= 1e-6 && m.o == 0 && best.o != 0))
        {
            first = m.d;
            best = m;
        }
    }
    if (first > G_RADIUS)
        return {};
    double second = G_RADIUS + G_MARGIN + 1;
    bool unblocked = false;
    for (const auto &m : copies)
    {
        if (m.local == best.local)
            continue;
        double d = gDist(m.pos, at);
        if (!(d <= G_RADIUS + G_MARGIN))
            continue;
        if (best.o != 0 && m.o == 0 && d > first + 1e-6 && G.usedLocal.count(m.local))
        {
            if (d - first <= G_MARGIN)
                unblocked = true;
            continue;
        }
        if (d < second)
            second = d;
    }
    if (!best.local.empty() && second - first <= G_MARGIN)
    {
        GMatch unsure;
        unsure.ambiguous = true;
        return unsure;
    }
    if (unblocked)
    {
        ++G.unblockN;
        double now = NOW();
        if (now - G.unblockAt >= 10.0)
        {
            G.unblockAt = now;
            LOG(sf("items.ground_unblock key=%s dist_cm=%.1f total=%lld", lf_q(key).c_str(), first, G.unblockN));
        }
    }
    return best;
}
GMatch gPickScatter50(const std::vector<GMatch> &cand50, const V3 &at)
{
    if (cand50.size() != 1)
        return {};
    GMatch m = cand50[0];
    m.d = gDist(m.pos, at);
    return m.d <= 50.0 ? m : GMatch{};
}
GMatch gFindSweep(double x, double y, double z, const std::string &cls, const std::string &mesh, GSweepIndex &idx)
{
    std::string key = gKey(x, y, z, cls, mesh);
    if (key.empty())
        return {};
    Ground &G = S().ground;
    const V3 at{x, y, z};
    auto bound = G.used.find(key);
    const std::vector<GSweepActor> *actors = nullptr;
    auto ci = idx.byClsMesh.find(cls);
    if (ci != idx.byClsMesh.end())
    {
        auto mi = ci->second.find(mesh);
        if (mi != ci->second.end())
            actors = &mi->second;
    }
    if (bound != G.used.end() && (!actors || actors->empty()))
        return GMatch{0, bound->second.local, bound->second.pos};
    std::vector<GMatch> copies;
    std::vector<GMatch> cand50;
    std::set<std::string> present;
    const bool allow50 = (cls == "BP_StaticItemContainer_C");
    if (actors)
    {
        for (const auto &a : *actors)
        {
            bool hid = a.hid;
            V3 q = a.pos;
            auto u = G.gone.find(a.local);
            if (u != G.gone.end())
            {
                if (std::fabs(q.x) + std::fabs(q.y) < 1000)
                    hid = true;
                q = u->second.pos;
            }
            const double dist = gDist(q, at);
            if (allow50 && dist <= 50.0 && !hid && a.o != 0 && !G.usedLocal.count(a.local))
                cand50.push_back(GMatch{a.o, a.local, q});
            if (!(dist <= G_RADIUS + G_MARGIN))
                continue;
            const bool alreadyDone = hid && G.usedLocal.count(a.local) != 0;
            if (hid)
            {
                Ground::Copy gc{a.local, cls, mesh, q};
                G.gone[a.local] = gc;
                idx.syncGoneAdd(gc);
            }
            copies.push_back(GMatch{alreadyDone ? 0 : a.o, a.local, q});
            present.insert(a.local);
        }
    }
    if (bound != G.used.end())
    {
        const auto &c = bound->second;
        GMatch done{0, c.local, c.pos};
        for (auto m : copies)
            if (m.local == c.local)
            {
                m.d = gDist(m.pos, at);
                return m;
            }
        GMatch replacement;
        int nearby = 0;
        for (const auto &m : copies)
        {
            if (gDist(m.pos, c.pos) <= G_MARGIN)
                ++nearby;
            if (m.o && gPos(m.pos.x, m.pos.y, m.pos.z) == gPos(c.pos.x, c.pos.y, c.pos.z))
                replacement = m;
        }
        if (replacement.o && nearby == 1)
        {
            replacement.d = gDist(replacement.pos, at);
            if (replacement.d <= G_RADIUS)
                return replacement;
        }
        if (allow50 && copies.empty())
        {
            GMatch s50 = gPickScatter50(cand50, at);
            if (s50.o)
                return s50;
        }
        return done;
    }
    auto gci = idx.goneByClsMesh.find(cls);
    if (gci != idx.goneByClsMesh.end())
    {
        auto gmi = gci->second.find(mesh);
        if (gmi != gci->second.end())
        {
            for (const auto &kv : gmi->second)
            {
                if (!present.count(kv.first) && gDist(kv.second.pos, at) <= G_RADIUS + G_MARGIN)
                    copies.push_back(GMatch{0, kv.first, kv.second.pos});
            }
        }
    }
    GMatch best = gPickBest(copies, at, key);
    if (best.local.empty() && !best.ambiguous && allow50 && copies.empty())
        return gPickScatter50(cand50, at);
    return best;
}
GMatch gFind(double x, double y, double z, const std::string &cls, const std::string &mesh,
             const std::vector<Obj> *pre = nullptr)
{
    std::string key = gKey(x, y, z, cls, mesh);
    if (key.empty())
        return {};
    Ground &G = S().ground;
    const V3 at{x, y, z};
    std::vector<GMatch> copies;
    std::vector<GMatch> cand50;
    std::set<std::string> present;
    const bool allow50 = (cls == "BP_StaticItemContainer_C");
    std::vector<Obj> owned;
    const std::vector<Obj> *list = pre;
    if (!list)
    {
        owned = E().all(cls.c_str());
        list = &owned;
    }
    for (Obj o : *list)
    {
        if (!VAL(o) || dropHas(o) || meshOf(o) != mesh)
            continue;
        bool hid = false;
        V3 q;
        if (!E().hidden(o, hid) || !E().loc(o, q) || gPos(q.x, q.y, q.z).empty())
            continue;
        std::string local = gLocal(o);
        auto u = G.gone.find(local);
        if (u != G.gone.end())
        {
            if (std::fabs(q.x) + std::fabs(q.y) < 1000)
                hid = true;
            q = u->second.pos;
        }
        const double dist = gDist(q, at);
        if (allow50 && dist <= 50.0 && !hid && !G.usedLocal.count(local))
            cand50.push_back(GMatch{o, local, q});
        if (!(dist <= G_RADIUS + G_MARGIN))
            continue;
        const bool alreadyDone = hid && G.usedLocal.count(local) != 0;
        if (hid)
            G.gone[local] = Ground::Copy{local, cls, mesh, q};
        copies.push_back(GMatch{alreadyDone ? 0 : o, local, q});
        present.insert(local);
    }
    auto bound = G.used.find(key);
    if (bound != G.used.end())
    {
        const auto &c = bound->second;
        GMatch done{0, c.local, c.pos};
        for (auto m : copies)
            if (m.local == c.local)
            {
                m.d = gDist(m.pos, at);
                return m;
            }
        GMatch replacement;
        int nearby = 0;
        for (const auto &m : copies)
        {
            if (gDist(m.pos, c.pos) <= G_MARGIN)
                ++nearby;
            if (m.o && gPos(m.pos.x, m.pos.y, m.pos.z) == gPos(c.pos.x, c.pos.y, c.pos.z))
                replacement = m;
        }
        if (replacement.o && nearby == 1)
        {
            replacement.d = gDist(replacement.pos, at);
            if (replacement.d <= G_RADIUS)
                return replacement;
        }
        if (allow50 && copies.empty())
        {
            GMatch s50 = gPickScatter50(cand50, at);
            if (s50.o)
                return s50;
        }
        return done;
    }
    for (const auto &kv : G.gone)
    {
        if (kv.second.cls == cls && kv.second.mesh == mesh && !present.count(kv.first) &&
            gDist(kv.second.pos, at) <= G_RADIUS + G_MARGIN)
            copies.push_back(GMatch{0, kv.first, kv.second.pos});
    }
    GMatch best = gPickBest(copies, at, key);
    if (best.local.empty() && !best.ambiguous && allow50 && copies.empty())
        return gPickScatter50(cand50, at);
    return best;
}
void gClear()
{
    Ground &G = S().ground;
    G.cand.clear();
    G.out.clear();
    G.takes.clear();
    G.seen.clear();
    G.pend.clear();
    G.used.clear();
    G.usedLocal.clear();
    G.gone.clear();
    G.wk.clear();
    G.sweepAt = 0;
    G.sweepTkGen = UINT64_MAX;
    G.sweepKeys.clear();
    G.dupAt = -1e9;
    G.dupN = 0;
    G.unblockAt = -1e9;
    G.unblockN = 0;
    S().mc.gown.clear();
}
bool gParse(const std::string &s, std::string xyz[3], std::string &cls, std::string &mesh)
{
    auto f = splitAll(s, ';');
    if (f.size() != 3)
        return false;
    auto c = splitAll(f[0], ',');
    if (c.size() != 3)
        return false;
    double v;
    for (int i = 0; i < 3; ++i)
    {
        if (!fullInt(c[i], v))
            return false;
        xyz[i] = c[i];
    }
    if (!allOf(f[1], isW) || !wq(f[2]))
        return false;
    cls = f[1];
    mesh = f[2];
    return true;
}

bool sameHolds(const std::vector<McHold> &a, const std::vector<McHold> &b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].pid != b[i].pid || a[i].key != b[i].key)
            return false;
    return true;
}

void notifyLootLocked(double now)
{
    Lock &K = S().lock;
    if (now >= K.toastAt && now - K.toastAt < 3.0)
        return;
    K.toastAt = now;
    E().screen("lock_loot", "", 3.0);
}

bool aimConeHit(const V3 &origin, const V3 &dir, const V3 &pos)
{
    const double dx = pos.x - origin.x;
    const double dy = pos.y - origin.y;
    const double dz = pos.z - origin.z;
    const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1.0 || len > 450.0)
        return false;
    const double dot3 = (dx * dir.x + dy * dir.y + dz * dir.z) / len;
    const double xy = std::hypot(dx, dy);
    const double dirXy = std::hypot(dir.x, dir.y);
    const double dot2 = (xy > 1.0 && dirXy > 0.1) ? (dx * dir.x + dy * dir.y) / (xy * dirXy) : dot3;
    return dot3 >= 0.82 || (dot2 >= 0.90 && std::fabs(dz) <= 220.0);
}

void mcArb(std::vector<McHold> &H, std::vector<std::pair<int, std::string>> claims, bool hostWins, const char *what)
{
    double now = NOW();
    bool keyfix = FON("keyfix");
    long long tol = FI("keytol", 1);
    std::stable_sort(claims.begin(), claims.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<McHold> keep;
    for (auto &h : H)
    {
        bool still = false;
        for (auto &c : claims)
            if (c.first == h.pid && keyClose(c.second, h.key, keyfix, tol))
            {
                still = true;
                break;
            }
        if (still)
            keep.push_back(h);
        else
            LOG(sf("items.mc_rel kind=%s pid=%d key=%s held_s=%.1f", what, h.pid, lf_q(h.key).c_str(), now - h.since));
    }
    H = keep;
    for (auto &c : claims)
    {
        bool has = false;
        for (auto &h : H)
            if (h.pid == c.first)
            {
                has = true;
                break;
            }
        if (has)
            continue;
        McHold *other = nullptr;
        for (auto &h : H)
            if (keyClose(c.second, h.key, keyfix, tol))
            {
                other = &h;
                break;
            }
        if (other)
        {
            if (!(hostWins && c.first == 0))
                continue;
            LOG(sf("items.mc_steal kind=%s why=lockfirst_off from_pid=%d to_pid=0 key=%s", what, other->pid,
                   lf_q(c.second).c_str()));
            other->pid = 0;
            other->key = c.second;
            other->since = now;
            continue;
        }
        H.push_back(McHold{c.first, c.second, now});
        LOG(sf("items.mc_grant kind=%s pid=%d key=%s", what, c.first, lf_q(c.second).c_str()));
    }
}
std::string mcHoldOut(const std::vector<McHold> &H)
{
    std::vector<std::string> t;
    for (auto &h : H)
        t.push_back(sf("%d:%s", h.pid, h.key.c_str()));
    return join(t, "|");
}
std::vector<McHold> mcHoldIn(const std::string &s)
{
    std::vector<McHold> r;
    for (auto &e : splitNE(s, '|'))
    {
        size_t c = e.find(':');
        if (c == std::string::npos || c == 0 || c + 1 >= e.size() || !allOf(e.substr(0, c), isD))
            continue;
        r.push_back(McHold{std::atoi(e.substr(0, c).c_str()), e.substr(c + 1), 0});
    }
    return r;
}
std::optional<int> mcHolder(const std::vector<McHold> &H, const std::string &id)
{
    bool keyfix = FON("keyfix");
    long long tol = FI("keytol", 1);
    for (auto &h : H)
        if (keyClose(h.key, id, keyfix, tol))
            return h.pid;
    return std::nullopt;
}
std::vector<McHold> mcHolds(const char *tag, std::vector<McHold> &hostSide)
{
    if (HOST())
        return hostSide;
    std::string s;
    PART(tag, s);
    return mcHoldIn(s);
}
std::string mcRelIn(const char *tag)
{
    Mc &M = S().mc;
    double now = NOW();
    std::string raw;
    PART(tag, raw);
    auto &seen = M.hqSeen[tag];
    for (auto it = seen.begin(); it != seen.end();)
        if (now - it->second > 30)
            it = seen.erase(it);
        else
            ++it;
    auto &q = M.hq[tag];
    for (auto &e : splitNE(raw, '|'))
    {
        bool was = seen.count(e) != 0;
        seen[e] = now;
        if (!was && q.size() < 500)
            q.push_back(e);
    }
    bool held = FON("bodysafe") && FI("mchold", 1) == 1 && !E().worldOpen();
    if (held)
    {
        if (!q.empty() && !M.hqHeld)
        {
            M.hqHeld = true;
            LOG(sf("items.mc_hold why=world_not_open tag=%s", tag));
        }
        return {};
    }
    if (q.empty())
        return {};
    if (M.hqHeld)
    {
        M.hqHeld = false;
        long long n = 0;
        for (auto &kv : M.hq)
            n += (long long)kv.second.size();
        M.hqParked += n;
        LOG(sf("items.mc_flush act=world_open events=%lld", n));
    }
    std::string out = join(q, "|");
    q.clear();
    return out;
}
bool mcGOwnTake(int pid, double x, double y, double z, const std::string &cls, const std::string &mesh,
                const std::string &ent)
{
    if (gPos(x, y, z).empty())
        return false;
    Mc &M = S().mc;
    double now = NOW();
    M.gown.erase(std::remove_if(M.gown.begin(), M.gown.end(), [&](const McGOwn &o) { return now - o.t > 60; }),
                 M.gown.end());
    GMatch current = gFind(x, y, z, cls, mesh);
    if (current.ambiguous)
    {
        LOGW("items.ground_ambig ok=0 why=nearby_copies key=" + lf_q(ent));
        return false;
    }
    McGOwn *owner = nullptr;
    double first = G_RADIUS + G_MARGIN + 1, second = first;
    for (auto &o : M.gown)
    {
        if (o.cls != cls || o.mesh != mesh)
            continue;
        auto bound = S().ground.used.find(gKey(o.x, o.y, o.z, cls, mesh));
        const std::string &prior = bound == S().ground.used.end() ? o.local : bound->second.local;
        double d = gDist(V3{x, y, z}, V3{o.x, o.y, o.z});
        if (!current.local.empty() && !prior.empty())
        {
            if (current.local != prior)
                continue;
            d = 0;
        }
        if (!(d <= G_RADIUS + G_MARGIN))
            continue;
        if (d < first)
        {
            second = first;
            first = d;
            owner = &o;
        }
        else if (d < second)
            second = d;
    }
    if (owner && first <= G_RADIUS)
    {
        if (second - first <= G_MARGIN)
        {
            LOGW("items.ground_ambig ok=0 why=nearby_owners key=" + lf_q(ent));
            return false;
        }
        if (owner->pid == pid)
            return true;
        M.gdup += 1;
        LOGW(sf("items.ground_dup ok=0 pid=%d winner_pid=%d age_s=%.1f key=%s", pid, owner->pid, now - owner->t,
                lf_q(ent).c_str()));
        return false;
    }
    M.gown.push_back(McGOwn{pid, x, y, z, now, cls, mesh, current.local});
    return true;
}
void groundTick()
{
    if (!FON("ground"))
        return;
    State &st = S();
    Ground &G = st.ground;
    st.groundOn = true;
    double now = NOW();
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    std::string wk = E().worldKey();
    if (wk.empty())
        return;
    if (!G.wk.empty() && G.wk != wk)
        gClear();
    G.wk = wk;
    if (!HOST())
    {
        std::string gt;
        if (PART("GT", gt))
            for (auto &ent : splitNE(gt, '|'))
            {
                std::string tok = "gt|" + ent;
                if (ent.empty())
                {
                    nola::diag::note("A4|gt|take", "empty", now,
                                     [] { return std::string("items.ground_gt_skip why=empty"); });
                    continue;
                }
                if (G.seen.count(tok))
                {
                    ++G.dupN;
                    if (now - G.dupAt >= 10.0)
                    {
                        G.dupAt = now;
                        const long long n = G.dupN;
                        G.dupN = 0;
                        nola::diag::note("A4|gt|take", "dup", now,
                                         [&] { return "items.ground_gt_skip why=dup n=" + std::to_string(n) + ST(); });
                    }
                    continue;
                }
                G.seen[tok] = now;
                size_t sc = ent.find(';');
                if (sc == std::string::npos || !allOf(ent.substr(0, sc), isD))
                {
                    nola::diag::note("A4|gt|take", "bad-id", now,
                                     [] { return std::string("items.ground_gt_skip why=bad_id"); });
                    continue;
                }
                std::string body = ent.substr(sc + 1), xyz[3], cls, mesh;
                if (!gParse(body, xyz, cls, mesh))
                {
                    nola::diag::note("A4|gt|take", "bad-body", now,
                                     [] { return std::string("items.ground_gt_skip why=bad_body"); });
                    continue;
                }
                if (FON("taken"))
                    takenAdd("item@" + body);
            }
    }
    Obj a = interacted(pw);
    if (a)
    {
        std::string cls = firstTok(E().full(a));
        if (!cls.empty() && has(cls, "ItemContainer"))
        {
            std::string nm = E().name(a);
            V3 q;
            if (E().loc(a, q) && std::fabs(q.x) + std::fabs(q.y) > 1000)
            {
                GCand &c = G.cand[nm];
                c.o = a;
                c.cls = cls;
                c.local = gLocal(a);
                c.dkey = dKey(a);
                c.x = q.x;
                c.y = q.y;
                c.z = q.z;
                c.t = now;
                if (!c.mesh)
                    c.mesh = meshOf(a);
            }
        }
    }
    for (auto it = G.cand.begin(); it != G.cand.end();)
    {
        GCand &c = it->second;
        bool gone = false;
        V3 q;
        if (!VAL(c.o))
            gone = true;
        else if (E().loc(c.o, q) && std::fabs(q.x) + std::fabs(q.y) < 1000)
            gone = true;
        if (gone)
        {
            GCand cc = c;
            it = G.cand.erase(it);
            if (dropSeen(cc.o))
                continue;
            if (cc.cls == "BP_StaticItemContainer_C" &&
                dropClaimPending(cc.x, cc.y, cc.z, cc.mesh.value_or(""), cc.o, cc.dkey, now))
                continue;
            G.seq += 1;
            std::string mesh = cc.mesh.value_or("?");
            gRemember(gKey(cc.x, cc.y, cc.z, cc.cls, mesh), cc.cls, mesh, GMatch{0, cc.local, V3{cc.x, cc.y, cc.z}});
            std::string e = sf("%lld;%.0f,%.0f,%.0f;%s;%s", G.seq, cc.x, cc.y, cc.z, cc.cls.c_str(), mesh.c_str());
            G.out.insert(G.out.begin(), GOut{e, now + 4});
            while (G.out.size() > 8)
                G.out.pop_back();
            for (auto it = G.takes.begin(); it != G.takes.end();)
                it = it->e == e ? G.takes.erase(it) : std::next(it);
            G.takes.insert(G.takes.begin(), GTake{e, now + 10});
            while (G.takes.size() > 8)
                G.takes.pop_back();
            LOG("items.ground_take act=local key=" + lf_q(e) + ST());
            S().qg.g.emplace_back(sf("g%.0f,%.0f,%.0f", cc.x / 100, cc.y / 100, cc.z / 100), now);
            while (S().qg.g.size() > 8)
                S().qg.g.erase(S().qg.g.begin());
            if (MC() && HOST())
                mcGOwnTake(0, cc.x, cc.y, cc.z, cc.cls, mesh, e);
            if (FON("taken") && HOST())
                takenAdd(sf("item@%.0f,%.0f,%.0f;%s;%s", cc.x, cc.y, cc.z, cc.cls.c_str(), mesh.c_str()));
        }
        else if (now - c.t > 3)
            it = G.cand.erase(it);
        else
            ++it;
    }
    struct GIn
    {
        std::string ent, seen, tok;
        int pid = -1;
    };
    std::vector<GIn> gins;
    std::string gs;
    if (MC() && HOST())
    {
        for (int v = 0; v < E().views(); ++v)
        {
            if (!PARTV("G", gs, v))
                continue;
            std::string tok = vTok(v);
            for (auto &ent : splitNE(gs, '|'))
                gins.push_back(GIn{ent, tok + "|" + ent, tok, E().viewPid(v)});
        }
    }
    else
    {
        if (MC())
            gs = mcRelIn("G");
        else
            PART("G", gs);
        for (auto &ent : splitNE(gs, '|'))
            gins.push_back(GIn{ent, ent, std::string(), -1});
        if (MC())
        {
            std::string gr = mcRelIn("GR");
            int me = E().myPid();
            for (auto &ent : splitNE(gr, '|'))
            {
                size_t sc = ent.find(';');
                if (sc == std::string::npos)
                    continue;
                int pid = tokPid(ent.substr(0, sc));
                if (pid < 0 || pid == me)
                    continue;
                gins.push_back(GIn{ent.substr(sc + 1), ent, ent.substr(0, sc), pid});
            }
        }
    }
    for (auto &gi : gins)
    {
        const std::string &ent = gi.ent;
        if (G.seen.count(gi.seen))
            continue;
        G.seen[gi.seen] = now;
        size_t sc = ent.find(';');
        if (sc == std::string::npos || !allOf(ent.substr(0, sc), isD))
            continue;
        std::string xyz[3], cls, mesh;
        if (!gParse(ent.substr(sc + 1), xyz, cls, mesh))
            continue;
        if (MC() && HOST())
        {
            if (!mcGOwnTake(gi.pid, numOr(xyz[0], 0), numOr(xyz[1], 0), numOr(xyz[2], 0), cls, mesh, ent))
                continue;
            S().mc.gr.push_back(McRel{now, gi.tok + ";" + ent});
        }
        else if (gi.pid > 0)
        {
            S().mc.grIn += 1;
            LOG(sf("items.ground_take act=relay pid=%d key=%s", gi.pid, lf_q(ent).c_str()));
        }
        GPend p;
        p.x = numOr(xyz[0], 0);
        p.y = numOr(xyz[1], 0);
        p.z = numOr(xyz[2], 0);
        p.cls = cls;
        p.mesh = mesh;
        p.untilT = now + 60;
        p.e = ent;
        p.nextT = 0;
        G.pend.push_back(p);
        if (FON("taken") && HOST())
            takenAdd("item@" + xyz[0] + "," + xyz[1] + "," + xyz[2] + ";" + cls + ";" + mesh);
    }
    for (auto it = G.seen.begin(); it != G.seen.end();)
        if (now - it->second > 60)
            it = G.seen.erase(it);
        else
            ++it;
    V3 ppPend{};
    const bool hasPpPend = VAL(pw) && E().loc(pw, ppPend);
    for (size_t i = G.pend.size(); i-- > 0;)
    {
        GPend &p = G.pend[i];
        if (now < p.nextT)
            continue;
        p.nextT = now + 2;
        GMatch m = gFind(p.x, p.y, p.z, p.cls, p.mesh);
        if (!m.local.empty())
        {
            if (m.o && !gHide(m.o))
                continue;
            gRemember(gKey(p.x, p.y, p.z, p.cls, p.mesh), p.cls, p.mesh, m);
            std::string e = p.e;
            G.pend.erase(G.pend.begin() + (long)i);
            if (m.o)
                LOG(sf("items.ground_got ok=1 actor=%s dist_cm=%.0f key=%s", E().name(m.o).c_str(), m.d,
                       lf_q(e).c_str()));
        }
        else if (now > p.untilT)
        {
            std::string e = p.e;
            G.pend.erase(G.pend.begin() + (long)i);
            const double farDist = hasPpPend ? std::hypot(p.x - ppPend.x, p.y - ppPend.y) : 0.0;
            if (FON("taken") && hasPpPend && farDist > 15000.0)
                LOG(sf("items.ground_got act=far_deferred dist_cm=%.0f key=%s", farDist, lf_q(e).c_str()));
            else
                LOGW("items.ground_got ok=0 why=timeout wait_s=60 key=" + lf_q(e));
        }
    }
    if (FON("taken") && st.tk.loaded && now >= G.sweepAt)
    {
        G.sweepAt = now + 1.5;
        if (G.sweepTkGen != st.tk.gen)
        {
            G.sweepTkGen = st.tk.gen;
            G.sweepKeys.clear();
            for (const auto &k : st.tk.list)
            {
                if (!startsWith(k, "item@"))
                    continue;
                std::string body = k.substr(5);
                std::string xyz[3], cls, mesh;
                if (!gParse(body, xyz, cls, mesh))
                    continue;
                Ground::SweepKey sk;
                sk.raw = k;
                sk.body = std::move(body);
                sk.x = numOr(xyz[0], 0);
                sk.y = numOr(xyz[1], 0);
                sk.z = numOr(xyz[2], 0);
                sk.cls = std::move(cls);
                sk.mesh = std::move(mesh);
                G.sweepKeys.push_back(std::move(sk));
            }
        }
        if (!G.sweepKeys.empty())
        {
            V3 pp{};
            const bool hasPp = E().loc(pw, pp);
            const double sweepR = F("gsweepr", 25000.0);
            const double sweepR2 = sweepR > 0.0 ? sweepR * sweepR : 0.0;
            const double actorR2 = sweepR > 0.0 ? sq(sweepR + 50.0) : 0.0;
            std::vector<const Ground::SweepKey *> activeKeys;
            std::unordered_map<std::string, std::unordered_set<std::string>> wantedMeshes;
            activeKeys.reserve(G.sweepKeys.size());
            for (const auto &sk : G.sweepKeys)
            {
                if (hasPp && sweepR2 > 0.0)
                {
                    double dx = sk.x - pp.x, dy = sk.y - pp.y;
                    if (dx * dx + dy * dy > sweepR2)
                        continue;
                }
                wantedMeshes[sk.cls].insert(sk.mesh);
                activeKeys.push_back(&sk);
            }
            if (!activeKeys.empty())
            {
                GSweepIndex idx;
                for (const auto &cw : wantedMeshes)
                {
                    const std::string &cls = cw.first;
                    const auto &meshes = cw.second;
                    auto &byMesh = idx.byClsMesh[cls];
                    for (Obj o : E().all(cls.c_str()))
                    {
                        if (!VAL(o) || dropHas(o))
                            continue;
                        bool hid = false;
                        if (!E().hidden(o, hid))
                            continue;
                        V3 q;
                        if (!E().loc(o, q) || gPos(q.x, q.y, q.z).empty())
                            continue;
                        if (hasPp && actorR2 > 0.0)
                        {
                            double dx = q.x - pp.x, dy = q.y - pp.y;
                            if (dx * dx + dy * dy > actorR2)
                                continue;
                        }
                        std::string m = meshOf(o);
                        if (!meshes.count(m))
                            continue;
                        byMesh[m].push_back(GSweepActor{o, gLocal(o), q, hid});
                    }
                }
                for (const auto &kv : G.gone)
                {
                    auto wi = wantedMeshes.find(kv.second.cls);
                    if (wi != wantedMeshes.end() && wi->second.count(kv.second.mesh))
                        idx.syncGoneAdd(kv.second);
                }
                for (const Ground::SweepKey *skp : activeKeys)
                {
                    const Ground::SweepKey &sk = *skp;
                    GMatch m = gFindSweep(sk.x, sk.y, sk.z, sk.cls, sk.mesh, idx);
                    if (!m.local.empty())
                    {
                        if (m.o)
                        {
                            if (!gHide(m.o))
                                continue;
                            idx.markHidden(sk.cls, sk.mesh, m.local);
                        }
                        if (m.o || G.used.find(sk.body) == G.used.end())
                            gRemember(sk.body, sk.cls, sk.mesh, m, &idx);
                        if (m.o)
                            LOG(sf("items.ground_sweep actor=%s dist_cm=%.0f key=%s", E().name(m.o).c_str(), m.d,
                                   lf_q(sk.raw).c_str()));
                    }
                }
            }
        }
    }
}
std::string groundOutI()
{
    State &st = S();
    if (!st.groundOn || !FON("ground"))
        return "";
    double now = NOW();
    std::vector<std::string> r;
    for (auto &o : st.ground.out)
        if (now < o.untilT)
            r.push_back(o.e);
    return r.empty() ? std::string() : "#G:" + join(r, "|");
}
std::string groundTakesI()
{
    State &st = S();
    if (!HOST() || !st.groundOn || !FON("ground"))
        return "";
    double now = NOW();
    std::vector<std::string> r;
    std::set<std::string> seenKey;
    for (auto &o : st.ground.takes)
    {
        if (now >= o.untilT)
            continue;
        const size_t sc = o.e.find(';');
        const std::string key = sc == std::string::npos ? o.e : o.e.substr(0, sc);
        if (!seenKey.insert(key).second)
            continue;
        r.push_back(o.e);
    }
    while (!st.ground.takes.empty() && now >= st.ground.takes.back().untilT)
        st.ground.takes.pop_back();
    return r.empty() ? std::string() : "#GT:" + join(r, "|");
}
void mcGoffClear(const char *why)
{
    Mc &M = S().mc;
    for (auto &f : M.goff)
    {
        if (VAL(f.o))
            E().setInteraction(f.o, true);
        LOG(sf("items.ground_rel why=%s key=%s", lf_q(why).c_str(), lf_q(f.key).c_str()));
    }
    M.goff.clear();
    M.ghRaw.clear();
}
bool busyOn();
bool busyIs(Obj a, const std::string &cls, const std::string &id);
bool cownOn()
{
    return FON("cown") && busyOn();
}
void mcGroundTick()
{
    if (!FON("ground") || FI("mcgclaim", 1) != 1)
    {
        if (!S().mc.goff.empty())
            mcGoffClear("mcgclaim=0");
        return;
    }
    State &st = S();
    Mc &M = st.mc;
    Ground &G = st.ground;
    double now = NOW();
    const GCand *best = nullptr;
    bool cown = cownOn();
    for (auto &kv : G.cand)
    {
        bool hid = false;
        if (!VAL(kv.second.o) || (E().hidden(kv.second.o, hid) && hid))
            continue;
        if (cown && busyIs(kv.second.o, kv.second.cls, lockId(kv.second.cls, kv.second.x, kv.second.y, kv.second.z)))
            continue;
        if (now - kv.second.t < 1.0 && (!best || kv.second.t > best->t))
            best = &kv.second;
    }
    const std::optional<std::string> prevGc = M.gc;
    if (best)
        M.gc = lockId(best->cls, best->x, best->y, best->z);
    else
        M.gc.reset();
    if (M.gc && M.kclaim && *M.gc == *M.kclaim)
        M.gc.reset();
    bool claimChanged = (M.gc != prevGc);
    std::vector<McHold> H;
    if (HOST())
    {
        std::vector<std::pair<int, std::string>> claims;
        if (M.gc)
            claims.push_back({0, *M.gc});
        for (int v = 0; v < E().views(); ++v)
        {
            std::string s;
            if (PARTV("GC", s, v) && !s.empty())
                claims.push_back({E().viewPid(v), s});
        }
        const std::vector<McHold> prevGh = M.gh;
        mcArb(M.gh, claims, false, "ground");
        if (!sameHolds(prevGh, M.gh))
            claimChanged = true;
        H = M.gh;
    }
    else
    {
        std::string s;
        PART("GH", s);
        H = mcHoldIn(s);
    }
    if (claimChanged)
        E().ioUrgent("item_claim");
    int me = E().myPid();
    std::string raw;
    for (auto &h : H)
        if (h.pid != me)
            raw += h.key + "|";
    if (raw == M.ghRaw && now - M.ghAt < 2)
        return;
    M.ghRaw = raw;
    M.ghAt = now;
    for (auto it = M.goff.begin(); it != M.goff.end();)
    {
        bool still = false;
        for (auto &h : H)
            if (h.pid != me && h.key == it->key)
                still = true;
        if (still)
        {
            ++it;
            continue;
        }
        if (VAL(it->o))
            E().setInteraction(it->o, true);
        LOG("items.ground_rel why=free key=" + lf_q(it->key));
        it = M.goff.erase(it);
    }
    for (auto &h : H)
    {
        if (h.pid == me)
            continue;
        bool have = false;
        for (auto &f : M.goff)
            if (f.key == h.key)
                have = true;
        if (have)
            continue;
        size_t at = h.key.find('@');
        if (at == std::string::npos || at == 0)
            continue;
        std::string cls = h.key.substr(0, at);
        if (!allOf(cls, isW))
            continue;
        for (Obj o : E().all(cls.c_str()))
        {
            if (!VAL(o))
                continue;
            V3 q;
            if (!E().loc(o, q) || lockId(cls, q.x, q.y, q.z) != h.key)
                continue;
            if (cown && busyIs(o, cls, h.key))
            {
                LOG(sf("items.ground_cown act=skip why=owned_by_cbusy pid=%d key=%s", h.pid, lf_q(h.key).c_str()));
                break;
            }
            int n = E().setInteraction(o, false);
            M.goff.push_back(McOff{o, h.key});
            LOG(sf("items.ground_hold pid=%d actor=%s comps=%d key=%s", h.pid, E().name(o).c_str(), n,
                   lf_q(h.key).c_str()));
            break;
        }
    }
}

bool tabText(const char *name, std::string &out)
{
    if (E().readText(name, out))
        return true;
    if (!FON("contall") || !E().dataText(name, out))
        return false;
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    return true;
}
const std::vector<ContRow> &ensureContParsed()
{
    It &I = S().it;
    if (I.contLoaded)
        return I.cont;
    I.contLoaded = true;
    std::string text;
    if (tabText("s2u_cont.tsv", text))
        for (auto &l : lines(text))
        {
            auto f = splitAll(l, '\t');
            if (f.size() < 6 || !allOf(f[0], isX))
                continue;
            ContRow r;
            if (!fullNum(f[3], r.x) || !fullNum(f[4], r.y) || !numPrefix(f[5], r.z))
                continue;
            r.sid = f[0];
            r.kind = f[1];
            r.cls = f[2];
            I.cont.push_back(r);
        }
    return I.cont;
}
const std::vector<ContRow> &itCont()
{
    It &I = S().it;
    const auto &cont = ensureContParsed();
    if (!I.contLogged)
    {
        I.contLogged = true;
        LOG("items.itake_load ok=1 file=s2u_cont.tsv conts=" + std::to_string(cont.size()));
    }
    return cont;
}
std::optional<std::string> contSidXYZ(double x, double y, double z)
{
    std::optional<std::string> best;
    const ContRow *row = nullptr;
    double bd = sq(F("icontr", 300));
    double bestD = bd;
    for (auto &c : itCont())
    {
        double d = sq(c.x - x) + sq(c.y - y) + sq(c.z - z);
        if (d <= bd)
        {
            best = c.sid;
            bd = d;
            row = &c;
            bestD = d;
        }
    }
    if (row && nola::diag::enabled())
        nola::diag::note("M6|cont|" + *best, row->kind + "/" + row->cls, NOW(), [&] {
            return sf("items.itake_bind sid=%s kind=%s cls=%s dist_cm=%.1f pos=%.0f,%.0f,%.0f", best->c_str(),
                      row->kind.c_str(), row->cls.c_str(), std::sqrt(bestD), x, y, z);
        });
    return best;
}
std::optional<std::string> contSidOfId(const std::string &id)
{
    double a, b, c;
    if (!idCoords(id, a, b, c))
        return std::nullopt;
    return contSidXYZ(a * 10, b * 10, c * 10);
}
bool artTaken(int i, const std::string &who);
bool artAuthClaim(const std::string &hostKey, const std::string &sid, int pid);
bool itQueue(const std::string &kind, const std::string &a, const std::string &b, const std::string &c, bool hasC,
             int pid = -1)
{
    It &I = S().it;
    if (kind == "P")
    {
        for (auto &s : nodeBits("S2U_P_", a, (long long)std::floor(numOr(b, 0))))
            I.run.push_back(s);
        return true;
    }
    if (kind == "C")
    {
        long long n = hasC ? (long long)std::floor(numOr(c, 0)) : 0;
        if (n < 1)
            return false;
        long long mx = FI("icmax", 1000);
        if (n > mx)
        {
            LOGW(sf("items.itake_cap sid=%s want=%lld cap=%lld", b.c_str(), n, mx));
            n = mx;
        }
        for (long long k = 0; k < n; ++k)
            I.run.push_back("S2U_C_" + a + "_" + b + "_1");
        return true;
    }
    if (kind == "A")
    {
        auto i = tonum(a);
        if (!i)
            return false;
        return artTaken((int)*i, "client");
    }
    if (kind == "AA")
    {
        if (!HOST() || pid < 0 || !hasC)
            return false;
        return artAuthClaim(a, b, pid);
    }
    return false;
}
bool itemRemoveI(const std::string &kind, const std::string &a, const std::string &b, const std::string &c, bool hasC)
{
    bool ok = itQueue(kind, a, b, c, hasC);
    LOGD(sf("items.itake_local ok=%d kind=%s a=%s b=%s c=%s queued=%d", ok ? 1 : 0, kind.c_str(), lf_q(a).c_str(),
            lf_q(b).c_str(), hasC ? lf_q(c).c_str() : "nil", (int)S().it.run.size()));
    return ok;
}
void rmC(const std::string &sid, const std::string &it, long long n)
{
    if (!isSid(it))
    {
        LOG(sf("items.itake_defer why=modded_sid sid=%s n=%lld cont=%s", it.c_str(), n, sid.c_str()));
        return;
    }
    itemRemoveI("C", sid, it, lld(n), true);
}
void rmP(const std::string &sid, long long n)
{
    if (n <= 0)
        return;
    if (isOn())
    {
        Obj pw = E().pawn();
        if (VAL(pw))
        {
            bool ok = false;
            auto hv = isRead(pw, InvWhere::Pawn, ok, false);
            if (ok)
            {
                long long rem = n;
                for (const auto &inst : hv)
                {
                    if (rem <= 0)
                        break;
                    if (inst.st.sid != sid || inst.n <= 0)
                        continue;
                    long long take = std::min(rem, inst.n), done = 0;
                    if (E().natRmI(pw, inv_where_id(InvWhere::Pawn), inst.uid, take, done) && done > 0)
                        rem -= done;
                }
                if (rem < n)
                    LOG(sf("items.itake_rmp where=%s sid=%s rm=%lld left=%lld", inv_where_name(InvWhere::Pawn),
                           sid.c_str(), n - rem, rem));
                if (rem <= 0)
                    return;
                n = rem;
            }
        }
    }
    if (!isSid(sid))
        return;
    itemRemoveI("P", sid, lld(n), "", false);
}
bool isOn()
{
    return FON("istate");
}
void invUiScan(double now, bool force = false)
{
    InvUi &U = S().invUi;
    const uint64_t kg = E().invKeyGen();
    const bool keyHit = (kg != U.keyGen);
    bool anyInvalid = false;
    for (Obj w : U.ws)
    {
        if (!VAL(w))
        {
            anyInvalid = true;
            break;
        }
    }
    const bool stale = (now - U.scanAt >= 1.5);
    if (force || stale || anyInvalid || keyHit)
    {
        U.ws = E().invWidgets();
        U.scanAt = now;
        U.keyGen = kg;
    }
}
int invWidgetState()
{
    InvUi &U = S().invUi;
    invUiScan(NOW(), false);
    bool anyValid = false, anyReadable = false;
    Obj visW = 0;
    for (Obj w : U.ws)
    {
        if (!VAL(w))
            continue;
        anyValid = true;
        bool v = false;
        if (E().visible(w, v))
        {
            anyReadable = true;
            if (v)
            {
                visW = w;
                break;
            }
        }
    }
    int st = visW ? 2 : (!anyValid ? 0 : (anyReadable ? 1 : 3));
    U.state = st;
    U.open = (st == 2);
    U.visWidget = visW;
    if (visW)
        S().lock.widget = visW;
    else if (!VAL(S().lock.widget) && !U.ws.empty() && VAL(U.ws.front()))
        S().lock.widget = U.ws.front();
    return st;
}
void invUiTick()
{
    InvUi &U = S().invUi;
    double now = NOW();
    Obj pw = E().pawn();
    Obj ia = VAL(pw) ? interacted(pw) : 0;
    bool iaHit = (ia != 0 && ia != U.lastIa);
    U.lastIa = ia;
    if (iaHit && (U.ws.empty() || now - U.scanAt >= 0.2))
        invUiScan(now, true);
    int st = invWidgetState();
    if (st != 2 || !VAL(pw))
    {
        U.stashWidget = 0;
        U.stashCtr = 0;
        return;
    }
    bool iaIsStash = false;
    bool iaKnownNonStash = false;
    if (VAL(ia))
    {
        std::string c = firstTok(E().full(ia));
        if (has(c, "PlayerStash"))
            iaIsStash = true;
        else if (!c.empty())
            iaKnownNonStash = true;
    }
    if (U.stashWidget != 0)
    {
        if (iaKnownNonStash || !VAL(U.stashWidget))
        {
            U.stashWidget = 0;
            U.stashCtr = 0;
        }
        else
        {
            bool vis = (U.stashWidget == U.visWidget);
            if (!vis)
            {
                bool v = false;
                vis = E().visible(U.stashWidget, v) && v;
            }
            if (!vis)
            {
                U.stashWidget = 0;
                U.stashCtr = 0;
            }
            else
            {
                uintptr_t ctr = E().widgetCtr(U.stashWidget);
                if (ctr)
                    U.stashCtr = ctr;
            }
        }
    }
    if (U.stashWidget == 0 && iaIsStash)
    {
        Obj bestW = U.visWidget;
        uintptr_t bestCtr = 0;
        for (Obj w : U.ws)
        {
            if (!VAL(w))
                continue;
            bool v = (w == U.visWidget);
            if (!v)
            {
                bool b = false;
                v = E().visible(w, b) && b;
            }
            if (!v)
                continue;
            uintptr_t c = E().widgetCtr(w);
            if (c)
            {
                bestW = w;
                bestCtr = c;
                break;
            }
        }
        U.stashWidget = bestW;
        U.stashCtr = bestCtr;
    }
}
std::vector<s2x_is::Inst> isRead(Obj o, InvWhere where, bool &ok, bool state)
{
    std::vector<s2x_is::Inst> v;
    ok = VAL(o) && E().natInst(o, inv_where_id(where), state, v);
    if (!ok)
        v.clear();
    return v;
}
std::vector<s2x_is::IState> isTake(const std::vector<s2x_is::IState> &pool, const std::string &items,
                                   const std::vector<s2x_is::IState> &prefer)
{
    std::vector<s2x_is::IState> r;
    for (auto &it : xItems(items))
    {
        auto c = s2x_is::ofSid(pool, it.sid);
        auto f = s2x_is::common(c, s2x_is::ofSid(prefer, it.sid));
        auto rest = s2x_is::minus(c, f);
        f.insert(f.end(), rest.begin(), rest.end());
        for (long long k = 0; k < it.n && k < (long long)f.size(); ++k)
            r.push_back(f[(size_t)k]);
    }
    return r;
}
std::string isSeg(const std::vector<s2x_is::IState> &v)
{
    std::string e = s2x_is::encList(v);
    return e.empty() ? std::string() : ";is=" + e;
}
std::string isShow(const std::vector<s2x_is::IState> &v)
{
    std::vector<std::string> r;
    for (auto &s : v)
        r.push_back("{" + s2x_is::show(s) + "}");
    return join(r, " ");
}
void isNet(const std::string &sid, std::vector<s2x_is::IState> &want, std::vector<s2x_is::IState> &gone)
{
    want.clear();
    gone.clear();
    State &st = S();
    if (!st.tk.loaded)
        return;
    for (auto &k : st.tk.list)
    {
        std::string s2, items;
        int sg = keyCdelta(k, s2, items);
        if (sg == 0 || s2 != sid)
            continue;
        for (auto &s : keyStates(k))
        {
            if (sg > 0)
            {
                want.push_back(s);
                continue;
            }
            bool hit = false;
            for (size_t i = 0; i < want.size() && !hit; ++i)
                if (s2x_is::same(want[i], s))
                {
                    want.erase(want.begin() + (long)i);
                    hit = true;
                }
            if (!hit)
                gone.push_back(s);
        }
    }
}
long long isPutN(Obj o, InvWhere where, const std::string &sid, long long n, std::vector<s2x_is::IState> &sts,
                 std::vector<std::string> &lg)
{
    long long k = 0;
    for (size_t i = 0; i < sts.size() && k < n;)
    {
        if (sts[i].sid != sid)
        {
            ++i;
            continue;
        }
        uint32_t uid = 0;
        bool r = E().natPutI(o, inv_where_id(where), sts[i], 1, uid);
        lg.push_back("+{" + s2x_is::show(sts[i]) + "}" + (r ? "" : "(err)"));
        sts.erase(sts.begin() + (long)i);
        if (r)
            ++k;
    }
    return k;
}
long long isRmN(Obj o, InvWhere where, const std::string &sid, long long n, const std::vector<s2x_is::IState> &takes,
                std::vector<s2x_is::Inst> &hv, std::vector<long long> &left, std::vector<std::string> &lg)
{
    long long k = 0;
    for (auto &t : takes)
    {
        if (k >= n)
            break;
        if (t.sid != sid)
            continue;
        int i = s2x_is::pickRm(t, hv, left);
        if (i < 0)
            break;
        long long dn = 0;
        bool r = E().natRmI(o, inv_where_id(where), hv[(size_t)i].uid, 1, dn);
        lg.push_back("-{" + s2x_is::show(hv[(size_t)i].st) + "}" + (r ? "" : "(err)"));
        if (r)
            k += dn;
    }
    while (k < n)
    {
        int i = s2x_is::pickSpare(sid, hv, left);
        if (i < 0)
            break;
        long long m = std::min<long long>(n - k - 1, left[(size_t)i]);
        left[(size_t)i] -= m;
        long long dn = 0;
        bool r = E().natRmI(o, inv_where_id(where), hv[(size_t)i].uid, 1 + m, dn);
        lg.push_back("-{" + s2x_is::show(hv[(size_t)i].st) + "}x" + lld(1 + m) + (r ? "" : "(err)"));
        if (!r || dn <= 0)
            break;
        k += dn;
    }
    return k;
}
void isFix(const std::string &name, Obj o, InvWhere where, const std::vector<s2x_is::IState> &want,
           std::vector<std::string> &lg)
{
    if (want.empty())
        return;
    bool ok = false;
    auto hv = isRead(o, where, ok);
    if (!ok)
        return;
    s2x_is::Plan p = s2x_is::plan(want, hv);
    for (auto &a : p.apply)
    {
        bool r = E().natApplyI(hv[(size_t)a.first].uid, a.second);
        lg.push_back("={" + s2x_is::show(hv[(size_t)a.first].st) + "}->{" + s2x_is::show(a.second) + "}" +
                     (r ? "" : "(err)"));
    }
    for (auto &c : p.create)
        lg.push_back("?{" + s2x_is::show(c) + "}");
    if (!p.create.empty())
        LOG(sf("items.istate_miss where=%s cont=%s missing=%d", inv_where_name(where), name.c_str(),
               (int)p.create.size()));
}
bool apIsFakeSid(const std::string &s)
{
    return s.size() >= 5 && s.compare(s.size() - 5, 5, "_Fake") == 0;
}
bool apIsWeirdSid(const std::string &s)
{
    return s.rfind("AArtifactWeird", 0) == 0;
}
struct Quat4
{
    double x = 0, y = 0, z = 0, w = 1;
};
Quat4 rotQuat(const Rot3 &r)
{
    constexpr double h = 3.14159265358979323846 / 360.0;
    double sp = std::sin(r.pitch * h), cp = std::cos(r.pitch * h);
    double sy = std::sin(r.yaw * h), cy = std::cos(r.yaw * h);
    double sr = std::sin(r.roll * h), cr = std::cos(r.roll * h);
    return Quat4{cr * sp * sy - sr * cp * cy, -cr * sp * cy - sr * cp * sy, cr * cp * sy - sr * sp * cy,
                 cr * cp * cy + sr * sp * sy};
}
Rot3 quatRot(const Quat4 &q)
{
    constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
    double st = q.z * q.x - q.w * q.y;
    double yawY = 2.0 * (q.w * q.z + q.x * q.y);
    double yawX = 1.0 - 2.0 * (q.y * q.y + q.z * q.z);
    Rot3 out;
    out.yaw = std::atan2(yawY, yawX) * kRadToDeg;
    if (st < -0.4999995)
    {
        out.pitch = -90.0;
        out.roll = std::remainder(-out.yaw - 2.0 * std::atan2(q.x, q.w) * kRadToDeg, 360.0);
    }
    else if (st > 0.4999995)
    {
        out.pitch = 90.0;
        out.roll = std::remainder(out.yaw - 2.0 * std::atan2(q.x, q.w) * kRadToDeg, 360.0);
    }
    else
    {
        double s2 = 2.0 * st;
        if (s2 < -1.0)
            s2 = -1.0;
        if (s2 > 1.0)
            s2 = 1.0;
        out.pitch = std::asin(s2) * kRadToDeg;
        out.roll = std::atan2(-2.0 * (q.w * q.x + q.y * q.z), 1.0 - 2.0 * (q.x * q.x + q.y * q.y)) * kRadToDeg;
    }
    return out;
}
Rot3 nlerpRot(const Rot3 &a, const Rot3 &b, double t)
{
    Quat4 qa = rotQuat(a);
    Quat4 qb = rotQuat(b);
    double dot = qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w;
    if (dot < 0.0)
    {
        qb.x = -qb.x;
        qb.y = -qb.y;
        qb.z = -qb.z;
        qb.w = -qb.w;
    }
    Quat4 r{qa.x + (qb.x - qa.x) * t, qa.y + (qb.y - qa.y) * t, qa.z + (qb.z - qa.z) * t, qa.w + (qb.w - qa.w) * t};
    double n = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    if (n > 1e-12)
    {
        r.x /= n;
        r.y /= n;
        r.z /= n;
        r.w /= n;
    }
    return quatRot(r);
}
double rotAngleDeg(const Rot3 &a, const Rot3 &b)
{
    Quat4 qa = rotQuat(a);
    Quat4 qb = rotQuat(b);
    double dot = std::fabs(qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w);
    if (dot > 1.0)
        dot = 1.0;
    return 2.0 * std::acos(dot) * (180.0 / 3.14159265358979323846);
}
long long quantDeg10(double deg)
{
    if (!std::isfinite(deg))
        return 0;
    return std::llround(std::remainder(deg, 360.0) * 10.0);
}
double apDetSuppressRad(const Ap &P);
bool apIsInspectActor(const Ap &P, Obj o, const std::string &name, Obj pw);
void apSilence(Ap &P, const std::string &id, Obj o, bool on);
V3 apParkPos(const V3 &orig, double parkOffset);
bool apNeedsRepark(const V3 &q, const V3 &orig, double parkThresh);
bool apRetireActor(Ap &P, const std::string &nm, Obj o, double parkOffset, V3 *outOrig = nullptr);
#include "s2m_items_drop.inc"
bool itemSendI(const std::string &kind, const std::string &a, const std::string &b, const std::string &c, bool hasC)
{
    It &I = S().it;
    if (!FON("itake"))
        return false;
    bool okC = hasC && tokOk(c);
    if (!(tokOk(a) && tokOk(b) &&
          (kind == "P" || ((kind == "C" || kind == "T" || kind == "A" || kind == "AA") && okC))))
    {
        LOGW("items.itake_send ok=0 why=invalid_args");
        return false;
    }
    I.seq += 1;
    std::string s = lld(I.seq) + "," + kind + "," + a + "," + b + (kind != "P" ? ("," + c) : std::string());
    I.list.push_back(ItOutE{NOW(), s});
    LOG("items.itake_send ok=1 ev=" + lf_q(s));
    return true;
}
std::string itOutI()
{
    It &I = S().it;
    double now = NOW();
    std::vector<ItOutE> keep;
    std::vector<std::string> parts;
    for (auto &e : I.list)
        if (now - e.t < F("resend", 6))
        {
            keep.push_back(e);
            parts.push_back(e.s);
        }
    I.list = keep;
    if (!parts.empty())
    {
        I.sent += 1;
        return "#U:" + join(parts, "|");
    }
    return "";
}
void itIn()
{
    if (!FON("itake"))
        return;
    It &I = S().it;
    double now = NOW();
    if (E().peerLoopback() && !FON("itest"))
        return;
    if (now - I.pruneAt.value_or(-10) >= 1)
    {
        I.pruneAt = now;
        for (auto it = I.seen.begin(); it != I.seen.end();)
            if (now - it->second > 5)
                it = I.seen.erase(it);
            else
                ++it;
    }
    if (MC())
    {
        Mc &M = S().mc;
        if (now - M.uPrune.value_or(-10) >= 1)
        {
            M.uPrune = now;
            for (auto it = M.useen.begin(); it != M.useen.end();)
                if (now - it->second > 5)
                    it = M.useen.erase(it);
                else
                    ++it;
        }
        auto apply = [&](const std::string &key, const std::vector<std::string> &f, size_t o, int pid,
                         const std::string &ev) {
            bool was = M.useen.count(key) != 0;
            M.useen[key] = now;
            if (was)
                return false;
            auto at = [&](size_t i) { return o + i < f.size() ? f[o + i] : std::string(); };
            bool ok = f.size() >= o + 2 && itQueue(at(1), at(2), at(3), at(4), f.size() >= o + 5, pid);
            if (ok)
                I.applied += 1;
            M.uIn += 1;
            LOG(sf("items.itake_recv ok=%d pid=%d seq=%s ev=%s queued=%d", ok ? 1 : 0, pid, at(0).c_str(),
                   lf_q(ev).c_str(), (int)I.run.size()));
            return true;
        };
        if (HOST())
        {
            for (int v = 0; v < E().views(); ++v)
            {
                std::string us;
                if (!PARTV("U", us, v))
                    continue;
                std::string tok = vTok(v);
                int pid = E().viewPid(v);
                for (auto &ev : splitNE(us, '|'))
                {
                    auto f = splitNE(ev, ',');
                    if (f.empty() || !tonum(f[0]))
                        continue;
                    if (apply(tok + ":" + f[0], f, 0, pid, ev) && !(f.size() >= 2 && (f[1] == "A" || f[1] == "AA")))
                        M.ur.push_back(McRel{now, tok + "," + ev});
                }
            }
            return;
        }
        std::string ur = mcRelIn("UR");
        int me = E().myPid();
        for (auto &ev : splitNE(ur, '|'))
        {
            auto f = splitNE(ev, ',');
            if (f.size() < 2 || !tonum(f[1]))
                continue;
            int pid = tokPid(f[0]);
            if (pid < 0 || pid == me)
                continue;
            apply(f[0] + ":" + f[1], f, 1, pid, ev);
        }
    }
    std::string us;
    if (MC())
        us = mcRelIn("U");
    else
        PART("U", us);
    int singlePid = HOST() && !MC() ? E().viewPid(0) : -1;
    for (auto &ev : splitNE(us, '|'))
    {
        auto f = splitNE(ev, ',');
        auto seq = f.empty() ? std::nullopt : tonum(f[0]);
        if (seq && !I.seen.count(*seq))
        {
            I.seen[*seq] = now;
            auto at = [&](size_t i) { return i < f.size() ? f[i] : std::string(); };
            bool ok = f.size() >= 2 && itQueue(at(1), at(2), at(3), at(4), f.size() >= 5, singlePid);
            if (ok)
                I.applied += 1;
            LOG(sf("items.itake_recv ok=%d seq=%lld ev=%s queued=%d", ok ? 1 : 0, (long long)*seq, lf_q(ev).c_str(),
                   (int)I.run.size()));
        }
        else if (seq)
            I.seen[*seq] = now;
    }
}
void itRun()
{
    It &I = S().it;
    if (I.run.empty())
        return;
    if (!VAL(E().first("CustomConsoleManagerAA")))
        return;
    std::set<std::string> used;
    long long n = 0, mx = FI("inodes", 4);
    while (!I.run.empty() && n < mx)
    {
        std::string sid = I.run.front();
        if (used.count(sid) && !FON("isame"))
            break;
        I.run.pop_front();
        used.insert(sid);
        ++n;
        std::string err;
        if (!E().startNode(sid, err))
            LOGE("items.itake_node ok=0 sid=" + lf_q(sid) + " err=" + lf_q(err));
    }
    if (I.run.empty())
        LOG("items.itake_idle queued=0");
}

std::optional<std::string> partialSid(const std::string &id)
{
    if (!FON("ptake") || id.empty())
        return std::nullopt;
    return contSidOfId(id);
}
bool genSid(const std::string &sid)
{
    return sid.size() == 16 && allOf(sid, isX);
}
bool contGenOn()
{
    return FON("contall") && FON("ptake") && FON("lootshare") && FON("lscont");
}
bool depOn()
{
    return FON("cdeposit") && FON("ptake") && FON("lootshare") && FON("lscont") && FON("taken");
}
std::optional<std::string> contKeyI(const std::string &id)
{
    if (id.empty() || startsWith(id, "BP_StaticItemContainer_C@") || has(id, "Artifact"))
        return std::nullopt;
    if (auto t = partialSid(id))
        return t;
    if (!contGenOn() || has(id, "PlayerStash") || startsWith(id, "BP_AI_Human_C"))
        return std::nullopt;
    double x, y, z;
    if (!idCoords(id, x, y, z))
        return std::nullopt;
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : id)
    {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return sf("%016llX", (unsigned long long)h);
}
bool lsHold(const std::string &k);
void ptakeTick()
{
    if (!FON("ptake"))
        return;
    State &st = S();
    Pt &P = st.pt;
    double now = NOW();
    if (now < P.checkAt)
        return;
    if (!st.tk.loaded)
    {
        P.checkAt = now + 1;
        return;
    }
    if (!P.init)
    {
        P.init = true;
        P.ix = 0;
        P.retry.clear();
        if (HOST())
        {
            for (const auto &k : st.tk.list)
                if (startsWith(k, "ctake@"))
                    P.applied.insert(k);
            P.ix = st.tk.list.size();
        }
    }
    if (P.ix > st.tk.list.size())
    {
        P.ix = 0;
        P.retry.clear();
    }
    constexpr int kBudget = 8;
    int used = 0;
    bool backlog = false;
    size_t rKeep = 0;
    for (size_t i = 0; i < P.retry.size(); ++i)
    {
        const std::string &k = P.retry[i];
        if (P.applied.count(k))
            continue;
        if (lsHold(k))
        {
            if (rKeep != i)
                P.retry[rKeep] = std::move(P.retry[i]);
            ++rKeep;
            continue;
        }
        std::string sid, items;
        if (keyCtake(k, sid, items))
        {
            auto parsed = xItems(items);
            const int cost = (int)parsed.size();
            if (used >= kBudget || (used > 0 && used + cost > kBudget))
            {
                backlog = true;
                for (size_t j = i; j < P.retry.size(); ++j)
                {
                    if (rKeep != j)
                        P.retry[rKeep] = std::move(P.retry[j]);
                    ++rKeep;
                }
                break;
            }
            P.applied.insert(k);
            for (const auto &it : parsed)
            {
                rmC(sid, it.sid, it.n);
                ++used;
            }
            LOG("items.ptake_apply key=" + lf_q(k));
        }
        else
        {
            P.applied.insert(k);
        }
    }
    P.retry.resize(rKeep);
    while (!backlog && P.ix < st.tk.list.size())
    {
        const std::string &k = st.tk.list[P.ix];
        if (!startsWith(k, "ctake@") || P.applied.count(k))
        {
            ++P.ix;
            continue;
        }
        if (lsHold(k))
        {
            P.retry.push_back(k);
            ++P.ix;
            continue;
        }
        std::string sid, items;
        if (keyCtake(k, sid, items))
        {
            auto parsed = xItems(items);
            const int cost = (int)parsed.size();
            if (used >= kBudget || (used > 0 && used + cost > kBudget))
            {
                backlog = true;
                break;
            }
            P.applied.insert(k);
            ++P.ix;
            for (const auto &it : parsed)
            {
                rmC(sid, it.sid, it.n);
                ++used;
            }
            LOG("items.ptake_apply key=" + lf_q(k));
        }
        else
        {
            P.applied.insert(k);
            ++P.ix;
        }
    }
    P.checkAt = backlog ? now : (now + 1);
}

const std::map<std::string, LsRow> &lsRows()
{
    Ls &S_ = S().ls;
    if (S_.rowsLoaded)
        return S_.rows;
    S_.rowsLoaded = true;
    int n = 0;
    for (const auto &c : ensureContParsed())
    {
        if (c.kind != "DeadBody")
            continue;
        S_.rows[c.sid] = LsRow{c.x, c.y, c.z};
        ++n;
    }
    LOG("loot.ls_load ok=1 file=s2u_cont.tsv bodies=" + std::to_string(n));
    return S_.rows;
}
std::optional<std::string> lsBody(const std::string &id)
{
    if (!startsWith(id, "BP_AI_Human_C@"))
        return std::nullopt;
    auto sid = contSidOfId(id);
    if (sid && lsRows().count(*sid))
        return sid;
    return std::nullopt;
}
Counts lsCount(Obj o)
{
    return countAll(o, false);
}
Ls &lsScan()
{
    State &st = S();
    Ls &L = st.ls;
    if (!st.tk.loaded)
        return L;
    if (L.ix > st.tk.list.size())
        L.ix = 0;
    int loaded = 0;
    while (L.ix < st.tk.list.size())
    {
        L.ix += 1;
        std::string k = st.tk.list[L.ix - 1];
        std::string sid, lst;
        if (keyLsc(k, sid, lst))
        {
            if (!L.canon.count(sid))
            {
                L.canon[sid] = lst;
                ++loaded;
                auto m = L.mine.find(sid);
                if (m != L.mine.end() && m->second == lst)
                    L.done.insert(sid);
                else
                {
                    L.done.erase(sid);
                    if (m != L.mine.end())
                        LOGD("loot.ls_canon act=diff_from_mine sid=" + sid + " list=" + lf_q(lst));
                }
                LOGD(sf("loot.ls_canon act=%s sid=%s list=%s", L.done.count(sid) ? "already_match" : "will_sync",
                        sid.c_str(), lf_q(lst).c_str()));
            }
        }
        else if (HOST())
        {
            std::string s2, l2;
            if (keyLsl(k, s2, l2))
            {
                if (!L.canon.count(s2))
                {
                    LOG("loot.ls_client_first ok=1 sid=" + s2);
                    takenAdd("lsc@" + s2 + ";" + l2);
                }
                else
                    LOG("loot.ls_client_first ok=0 why=already_has_canon sid=" + s2);
            }
        }
    }
    if (loaded > 0)
        LOG(sf("loot.ls_loaded count=%d total=%zu", loaded, L.canon.size()));
    return L;
}
Counts lsTarget(const std::string &sid, std::vector<std::string> &keys)
{
    State &st = S();
    auto c = st.ls.canon.find(sid);
    Counts t = lsDec(c == st.ls.canon.end() ? std::string() : c->second);
    if (!st.tk.loaded)
        return t;
    bool dep = depOn();
    for (auto &k : st.tk.list)
    {
        std::string s2, items;
        int sg = keyCdelta(k, s2, items);
        if (sg == 0 || s2 != sid || (sg > 0 && !dep))
            continue;
        keys.push_back(k);
        for (auto &it : xItems(items))
            t[it.sid] = g0(t, it.sid) + sg * it.n;
    }
    return t;
}
bool lsFix(const std::string &sid, Obj o)
{
    State &st = S();
    Ls &L = st.ls;
    if (!VAL(o))
        return false;
    if (!st.it.run.empty())
        return false;
    Counts cur = lsCount(o);
    std::vector<std::string> keys;
    Counts tgt = lsTarget(sid, keys);
    std::optional<long long> uid = E().guid(o);
    Obj rk = E().first("CustomConsoleManagerRK");
    std::vector<std::string> add, rm;
    std::set<std::string> all;
    for (auto &kv : tgt)
        all.insert(kv.first);
    for (auto &kv : cur)
        all.insert(kv.first);
    for (auto &it : all)
    {
        long long d = std::max<long long>(0, g0(tgt, it)) - g0(cur, it);
        if (qs(it))
        {
        }
        else if (d > 0)
        {
            if (uid && *uid != 0 && VAL(rk))
            {
                bool ok = E().createItem(it, *uid, d);
                add.push_back(it + "x" + lld(d) + (ok ? "" : "(err)"));
            }
            else
                add.push_back(it + "x" + lld(d) + "(no_uid)");
        }
        else if (d < 0)
        {
            rmC(sid, it, -d);
            rm.push_back(it + "x" + lld(-d));
        }
    }
    for (auto &k : keys)
        st.pt.applied.insert(k);
    L.done.insert(sid);
    std::sort(add.begin(), add.end());
    std::sort(rm.begin(), rm.end());
    LOG(sf("loot.ls_sync sid=%s uid=%s takes=%d add=%s rm=%s", sid.c_str(), uidStr(uid).c_str(), (int)keys.size(),
           lf_q(join(add, " ")).c_str(), lf_q(join(rm, " ")).c_str()));
    return true;
}
const std::map<std::string, CkRow> &lsCrows();
bool lsHold(const std::string &k)
{
    if (!FON("lootshare"))
        return false;
    std::string sid;
    if (!keyCtakeSid(k, sid))
        return false;
    Ls &L = S().ls;
    if (depOn() && !lsRows().count(sid))
        return true;
    if (FON("lscont") && lsCrows().count(sid))
        return !L.cb.count(sid);
    if (contGenOn() && genSid(sid))
        return true;
    return L.canon.count(sid) && !L.done.count(sid);
}
bool lsSame(const std::string &sid, Obj o)
{
    Counts cur = lsCount(o);
    std::vector<std::string> keys;
    Counts tgt = lsTarget(sid, keys);
    std::set<std::string> all;
    for (auto &kv : tgt)
        all.insert(kv.first);
    for (auto &kv : cur)
        all.insert(kv.first);
    for (auto &it : all)
        if (!qs(it) && std::max<long long>(0, g0(tgt, it)) != g0(cur, it))
            return false;
    return true;
}
void lsCopen(const std::string &id, Obj pw);
void lsOpen(const std::string &id, Obj pw)
{
    if (!FON("lootshare"))
        return;
    auto sid = lsBody(id);
    if (!sid)
    {
        lsCopen(id, pw);
        return;
    }
    Ls &L = lsScan();
    Obj o = interacted(pw);
    bool dep = depOn();
    if (L.canon.count(*sid) || L.mine.count(*sid))
    {
        if (dep)
        {
            if (!L.crd)
                L.crd = LsRead{*sid, id, NOW() + F("lsctake", 0.3), true};
            return;
        }
        if (!L.canon.count(*sid))
            return;
        if (L.done.count(*sid) && (!o || lsSame(*sid, o)))
            return;
        if (L.done.count(*sid))
        {
            if (L.rc.count(*sid))
                return;
            L.rc.insert(*sid);
        }
        if (!L.crd)
            L.crd = LsRead{*sid, id, NOW() + F("lsctake", 0.3), true};
        return;
    }
    if (!o)
        return;
    std::string Ls_ = lsEnc(lsCount(o));
    L.mine[*sid] = Ls_;
    L.done.insert(*sid);
    if (HOST())
        takenAdd("lsc@" + *sid + ";" + Ls_);
    else
        S().tList.push_back(TOut{"lsl@" + *sid + ";c;" + Ls_, NOW() + F("resend", 6)});
    LOG(sf("loot.ls_open sid=%s role=%s list=%s", sid->c_str(), ROLE(), lf_q(Ls_).c_str()));
    if (dep && !L.crd)
        L.crd = LsRead{*sid, id, NOW() + F("lsctake", 0.3), true};
}
bool lsNoG(Obj o)
{
    if (F("cloot", 0) == 1)
        return true;
    if (!FON("lsnog"))
        return false;
    V3 q;
    E().loc(o, q);
    Ls &L = S().ls;
    std::string key = sf("%.0f,%.0f,%.0f", q.x / 100, q.y / 100, q.z / 100);
    auto f = L.nog.find(key);
    if (f == L.nog.end())
    {
        auto sid = contSidXYZ(q.x, q.y, q.z);
        bool v = sid && lsRows().count(*sid);
        L.nog[key] = v;
        if (v)
            LOG("loot.ls_nog sid=" + *sid + " act=skip_g_list");
        return v;
    }
    return f->second;
}
void lsCread();
void lsCsync();
bool lsWorldReset(Ls &L, const char *why)
{
    const uint64_t e = E().localEpoch();
    if (!e)
        return false;
    if (!L.worldEpoch)
    {
        L.worldEpoch = e;
        return false;
    }
    if (e == L.worldEpoch)
        return false;
    const uint64_t old = L.worldEpoch;
    L.worldEpoch = e;
    L.canon.clear();
    L.mine.clear();
    L.cb.clear();
    L.done.clear();
    L.rc.clear();
    L.emp.clear();
    L.nog.clear();
    L.ix = 0;
    L.crd.reset();
    L.at = 0;
    L.err = 0;
    if (nola::diag::enabled())
        nola::diag::note("A5|epoch", "reset", NOW(), [&] {
            return "loot.ls_epoch why=" + lf_q(why) + " from=" + std::to_string(old) + " to=" + std::to_string(e) +
                   " rows=" + std::to_string(L.rows.size());
        });
    return true;
}

void lsTick()
{
    if (!FON("lootshare"))
        return;
    State &st = S();
    Ls &L = st.ls;
    lsWorldReset(L, "lsTick");
    double now = NOW();
    if (L.crd)
    {
        try
        {
            lsCread();
        }
        catch (const std::exception &e)
        {
            L.crd.reset();
            LOGE("loot.ls_err ok=0 act=lscont err=" + lf_q(e.what()));
        }
    }
    if (now < L.at)
        return;
    L.at = now + F("lsper", 1);
    try
    {
        lsScan();
        if (FON("lscont") && !depOn())
            lsCsync();
        Obj pw = E().pawn();
        if (!VAL(pw))
            return;
        const auto &R = lsRows();
        V3 q;
        E().loc(pw, q);
        std::optional<std::string> bsid;
        if (st.lock.mine)
            bsid = lsBody(*st.lock.mine);
        std::vector<std::string> want;
        double r2 = sq(F("lsr", 3000));
        for (auto &kv : L.canon)
        {
            auto r = R.find(kv.first);
            if (!L.done.count(kv.first) && r != R.end() && (!bsid || kv.first != *bsid) &&
                sq(r->second.x - q.x) + sq(r->second.y - q.y) <= r2)
                want.push_back(kv.first);
        }
        if (want.empty() || !st.it.run.empty())
            return;
        double rc = sq(F("icontr", 300));
        for (Obj o : E().all("BP_AI_Human_C"))
        {
            if (want.empty())
                break;
            if (!VAL(o) || aliveOr(o, true))
                continue;
            V3 p;
            if (!E().loc(o, p))
                continue;
            for (size_t i = 0; i < want.size(); ++i)
            {
                const LsRow &r = R.at(want[i]);
                if (sq(r.x - p.x) + sq(r.y - p.y) + sq(r.z - p.z) <= rc)
                {
                    std::string sid = want[i];
                    want.erase(want.begin() + (long)i);
                    lsFix(sid, o);
                    break;
                }
            }
        }
    }
    catch (const std::exception &e)
    {
        L.err += 1;
        if (L.err <= 5)
            LOGE("loot.ls_err ok=0 act=tick err=" + lf_q(e.what()));
    }
}
const std::map<std::string, CkRow> &lsCrows()
{
    static const std::map<std::string, CkRow> empty;
    Ls &L = S().ls;
    if (L.ckLoaded)
        return L.ck;
    double rt = F("crowsretry", 30);
    if (rt > 0 && NOW() < L.ckAt)
        return empty;
    std::map<std::string, CkRow> R;
    int n = 0;
    std::string text;
    if (tabText("s2u_contk.tsv", text))
        for (auto &l : lines(text))
        {
            auto f = splitAll(l, '\t');
            if (f.size() < 6 || !allOf(f[0], isX))
                continue;
            CkRow r;
            if (!fullNum(f[1], r.x) || !fullNum(f[2], r.y) || !fullNum(f[3], r.z))
                continue;
            std::string its = firstTok(f[5]);
            if (its.empty())
                continue;
            for (auto &it : splitNE(its, ','))
                r.set.insert(it);
            R[f[0]] = r;
            ++n;
        }
    L.ck = R;
    if (rt <= 0)
        L.ckLoaded = true;
    else if (n > 0)
        L.ckLoaded = true;
    else
        L.ckAt = NOW() + rt;
    if (n > 0)
        LOG("loot.ls_cont_load ok=1 file=s2u_contk.tsv conts=" + std::to_string(n));
    else
        LOGW("loot.ls_cont_load ok=0 why=missing_or_empty file=s2u_contk.tsv retry_s=" + numStr(rt));
    return L.ck;
}
std::optional<std::string> lsCid(const std::string &id)
{
    if (startsWith(id, "BP_AI_Human_C") || has(id, "PlayerStash"))
        return std::nullopt;
    double a, b, c;
    if (!idCoords(id, a, b, c))
        return std::nullopt;
    double x = a * 10, y = b * 10, z = c * 10;
    std::optional<std::string> best;
    double bd = sq(F("lscr", 150));
    for (auto &kv : lsCrows())
    {
        double d = sq(kv.second.x - x) + sq(kv.second.y - y) + sq(kv.second.z - z);
        if (d <= bd)
        {
            best = kv.first;
            bd = d;
        }
    }
    if (!best)
        if (auto k = contKey(id); k && (genSid(*k) || (depOn() && !lsRows().count(*k))))
            return k;
    return best;
}
void lsCopen(const std::string &id, Obj)
{
    if (!FON("lscont"))
        return;
    auto sid = lsCid(id);
    if (!sid)
        return;
    State &st = S();
    Ls &L = st.ls;
    if (L.crd || (!depOn() && L.cb.count(*sid) && !genSid(*sid)))
        return;
    if (!st.lock.psid || *st.lock.psid != *sid)
    {
        LOG("loot.ls_cont_noptake sid=" + *sid + " psid=" + (st.lock.psid ? *st.lock.psid : std::string("nil")));
        return;
    }
    L.crd = LsRead{*sid, id, NOW() + F("lsctake", 0.3), false};
}
Counts lsLoot(const Counts &c)
{
    Counts r;
    for (auto &kv : c)
        if (kv.second > 0 && syncableSid(kv.first))
            r[kv.first] = kv.second;
    return r;
}
void lsDelta(const std::string &sid, Counts &took, Counts &lost)
{
    took.clear();
    lost.clear();
    State &st = S();
    Lock &K = st.lock;
    if (!K.psid || *K.psid != sid || !K.psnap || K.psnapInf)
        return;
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    long long m = 0;
    Counts before = *K.psnap;
    Counts now = invSnapI(pw, m);
    Counts afterWorn;
    if (K.hasWorn && wornCounts(pw, afterWorn))
    {
        for (auto &kv : K.wornSnap)
            before[kv.first] += kv.second;
        for (auto &kv : afterWorn)
            now[kv.first] += kv.second;
    }
    for (auto &kv : now)
    {
        long long d = kv.second - g0(before, kv.first);
        if (d > 0)
            took[kv.first] = d;
    }
    for (auto &kv : before)
    {
        long long d = kv.second - g0(now, kv.first);
        if (d > 0)
            lost[kv.first] = d;
    }
}
Obj lootWin()
{
    InvUi &U = S().invUi;
    if (VAL(U.visWidget))
        return U.visWidget;
    Obj w = S().lock.widget;
    if (VAL(w))
        return w;
    invWidgetState();
    return VAL(U.visWidget) ? U.visWidget : S().lock.widget;
}
bool lsEqWin(const char *what, const std::string &name, Obj w, const Counts &cur, Counts t,
             const std::vector<std::string> &keys)
{
    {
        Ls &Lx = S().ls;
        if (lsWorldReset(Lx, "lsEqWin"))
            return false;
        auto gt = E().gameSecs();
        std::string cause = "canon=" + std::to_string(Lx.canon.size()) + " mine=" + std::to_string(Lx.mine.size()) +
                            " done=" + std::to_string(Lx.done.size()) + " loaded=" + std::to_string(S().tk.loaded) +
                            " gs=" + (gt ? std::to_string((long long)*gt) : std::string("nil"));
        if (nola::diag::enabled())
            nola::diag::note("A5|ls|" + name + "|" + what, cause, NOW(), [&] {
                return std::string("loot.ls_stat kind=") + what + " sid=" + name +
                       " canon=" + std::to_string(Lx.canon.size()) + " mine=" + std::to_string(Lx.mine.size()) +
                       " done=" + std::to_string(Lx.done.size()) +
                       " gt_s=" + (gt ? std::to_string((long long)*gt) : std::string("nil")) +
                       " tk_loaded=" + std::to_string(S().tk.loaded ? 1 : 0) +
                       " cid=" + (S().tk.cid ? *S().tk.cid : std::string("nil"));
            });
    }
    Counts took, lost;
    lsDelta(name, took, lost);
    for (auto &kv : took)
        t[kv.first] = g0(t, kv.first) - kv.second;
    bool dep = depOn();
    Lock &K = S().lock;
    if (dep)
    {
        K.ceq.clear();
        K.cpre.clear();
        for (auto &kv : lost)
        {
            if (!syncableSid(kv.first))
                continue;
            long long tt = std::max<long long>(0, g0(t, kv.first));
            long long a = std::min<long long>(kv.second, std::max<long long>(0, g0(cur, kv.first) - tt));
            if (a <= 0)
                continue;
            t[kv.first] = tt + a;
            K.cpre[kv.first] = a;
        }
    }
    std::set<std::string> all;
    for (auto &kv : t)
        all.insert(kv.first);
    for (auto &kv : cur)
        all.insert(kv.first);
    std::vector<std::string> add, rm, ilg;
    bool ok = true;
    bool iso = dep && isOn();
    std::vector<s2x_is::IState> iwant, igone;
    std::vector<s2x_is::Inst> hv;
    s2x_is::Plan ip;
    bool hok = false;
    if (iso)
    {
        isNet(name, iwant, igone);
        if (!iwant.empty() || !igone.empty())
            hv = isRead(w, InvWhere::Container, hok);
        if (hok)
            ip = s2x_is::plan(iwant, hv);
    }
    for (auto &it : all)
    {
        if (!syncableSid(it))
            continue;
        long long d = std::max<long long>(0, g0(t, it)) - g0(cur, it);
        if (d == 0)
            continue;
        long long done = 0, k = 0;
        if (hok && d > 0)
            k = isPutN(w, InvWhere::Container, it, d, ip.create, ilg);
        if (hok && d < 0)
            k = -isRmN(w, InvWhere::Container, it, -d, igone, hv, ip.left, ilg);
        bool r = true;
        if (d - k != 0)
            r = E().natPut(w, it, d - k, done);
        done += k;
        if (!r)
            ok = false;
        else if (dep)
            K.ceq[it] += d > 0 ? std::llabs(done) : -std::llabs(done);
        (d > 0 ? add : rm).push_back(it + "x" + lld(d > 0 ? d : -d) + (r ? "" : "(err)"));
    }
    if (hok)
        isFix(name, w, InvWhere::Container, iwant, ilg);
    if (!ilg.empty())
    {
        LOG(sf("items.istate_win where=%s sid=%s ops=%s", inv_where_name(InvWhere::Container), name.c_str(),
               lf_q(join(ilg, " ")).c_str()));
        if (add.empty() && rm.empty())
            E().natRefresh(w);
    }
    if (dep && !K.cpre.empty())
    {
        std::vector<std::string> pre;
        for (auto &kv : K.cpre)
            pre.push_back(kv.first + "x" + lld(kv.second));
        LOG(sf("items.cdeposit_keep sid=%s items=%s", name.c_str(), lf_q(join(pre, " ")).c_str()));
    }
    if (!add.empty() || !rm.empty())
        E().natRefresh(w);
    for (auto &k : keys)
        S().pt.applied.insert(k);
    std::sort(add.begin(), add.end());
    std::sort(rm.begin(), rm.end());
    LOG(sf("loot.ls_win kind=%s where=%s sid=%s takes=%d add=%s rm=%s", what, inv_where_name(InvWhere::Container),
           name.c_str(), (int)keys.size(), lf_q(join(add, " ")).c_str(), lf_q(join(rm, " ")).c_str()));
    return ok;
}
Counts lsCtgt(const std::string &sid, const std::string &list, std::vector<std::string> &keys)
{
    State &st = S();
    Counts t = lsDec(list);
    if (!st.tk.loaded)
        return t;
    bool dep = depOn();
    for (auto &k : st.tk.list)
    {
        std::string s2, items;
        int sg = keyCdelta(k, s2, items);
        if (sg == 0 || s2 != sid || (sg > 0 && !dep))
            continue;
        keys.push_back(k);
        for (auto &it : xItems(items))
            t[it.sid] = g0(t, it.sid) + sg * it.n;
    }
    return t;
}
bool lsFix(const std::string &sid, Obj o);
void lsGenNew(const std::string &sid, Obj w, const Counts &cur)
{
    State &st = S();
    Counts want;
    std::vector<std::string> keys;
    std::vector<s2x_is::IState> its;
    if (st.tk.loaded)
        for (auto &k : st.tk.list)
        {
            std::string s2, items;
            if (!keyCtake(k, s2, items) || s2 != sid || st.pt.applied.count(k))
                continue;
            keys.push_back(k);
            for (auto &it : xItems(items))
                want[it.sid] += it.n;
            for (auto &s : keyStates(k))
                its.push_back(s);
        }
    std::vector<std::string> rm, ilg;
    bool hok = false;
    std::vector<s2x_is::Inst> hv;
    std::vector<long long> left;
    if (isOn() && !its.empty())
    {
        hv = isRead(w, InvWhere::Container, hok);
        for (auto &h : hv)
            left.push_back(h.n);
    }
    for (auto &kv : want)
    {
        if (!syncableSid(kv.first))
            continue;
        long long n = std::min<long long>(kv.second, g0(cur, kv.first));
        if (n <= 0)
            continue;
        long long done = 0, k = 0;
        if (hok)
            k = isRmN(w, InvWhere::Container, kv.first, n, its, hv, left, ilg);
        bool r = true;
        if (n - k > 0)
            r = E().natPut(w, kv.first, -(n - k), done);
        rm.push_back(kv.first + "x" + lld(n) + (r ? "" : "(err)"));
    }
    if (!ilg.empty())
        LOG(sf("items.istate_rm where=%s sid=%s ops=%s", inv_where_name(InvWhere::Container), sid.c_str(),
               lf_q(join(ilg, " ")).c_str()));
    if (!rm.empty())
        E().natRefresh(w);
    for (auto &k : keys)
        st.pt.applied.insert(k);
    std::sort(rm.begin(), rm.end());
    LOG(sf("loot.ls_cont_reopen where=%s sid=%s takes=%d rm=%s", inv_where_name(InvWhere::Container), sid.c_str(),
           (int)keys.size(), lf_q(join(rm, " ")).c_str()));
}
bool lsPend(const std::string &sid)
{
    std::string a = "S2U_C_" + sid + "_", b = "S2U_K_" + sid + "_";
    for (auto &n : S().it.run)
        if (startsWith(n, a.c_str()) || startsWith(n, b.c_str()))
            return true;
    return false;
}
void lsMark(const std::string &sid, const Counts &cur)
{
    State &st = S();
    Lock &K = st.lock;
    if (!K.psid || *K.psid != sid)
        return;
    K.cfirst = cur;
    Counts c = cur;
    for (auto &kv : K.ceq)
        c[kv.first] = g0(c, kv.first) + kv.second;
    K.clast = c;
    K.cix = st.tk.loaded ? st.tk.list.size() : 0;
    Obj pw = E().pawn();
    Counts p;
    if (VAL(pw) && E().natItems(pw, inv_where_id(InvWhere::Pawn), true, p))
    {
        K.plast = p;
        K.hasPlastWorn = wornCounts(pw, K.plastWorn);
    }
    else
    {
        K.plast.reset();
        K.plastWorn.clear();
        K.hasPlastWorn = false;
    }
}
void lsCreadDep(const LsRead &R, Obj w, const Counts &cur)
{
    State &st = S();
    Ls &L = st.ls;
    if (!L.canon.count(R.sid) && !L.mine.count(R.sid))
    {
        Counts loot = lsLoot(cur);
        Counts full = loot;
        Counts took, lost;
        lsDelta(R.sid, took, lost);
        for (auto &kv : took)
            if (syncableSid(kv.first))
                full[kv.first] += kv.second;
        for (auto &kv : lost)
        {
            long long a = std::min<long long>(kv.second, g0(loot, kv.first));
            if (a > 0)
                full[kv.first] -= a;
        }
        int mk = 0;
        if (st.tk.loaded)
            for (auto &k : st.tk.list)
            {
                std::string s2, items;
                int sg = keyCdelta(k, s2, items);
                if (sg == 0 || s2 != R.sid || (!st.pt.applied.count(k) && !st.pt.base.count(k)))
                    continue;
                ++mk;
                for (auto &it : xItems(items))
                    if (syncableSid(it.sid))
                        full[it.sid] = g0(full, it.sid) - sg * it.n;
            }
        std::string Lst = lsEnc(full);
        if (Lst == "-")
        {
            L.emp.insert(R.sid);
            LOG("loot.ls_cont_empty sid=" + R.sid + " cdeposit=1");
        }
        else
        {
            L.mine[R.sid] = Lst;
            if (HOST())
            {
                takenAdd("lsc@" + R.sid + ";" + Lst);
                lsScan();
            }
            else
                st.tList.push_back(TOut{"lsl@" + R.sid + ";c;" + Lst, NOW() + F("resend", 6)});
            LOG(sf("loot.ls_cont_open sid=%s role=%s cdeposit_back=%d list=%s", R.sid.c_str(), ROLE(), mk,
                   lf_q(Lst).c_str()));
        }
    }
    auto c = L.canon.find(R.sid);
    auto m = L.mine.find(R.sid);
    bool has = c != L.canon.end() || m != L.mine.end();
    std::string tl = c != L.canon.end() ? c->second : m != L.mine.end() ? m->second : std::string("-");
    std::vector<std::string> keys;
    Counts t = lsCtgt(R.sid, tl, keys);
    const uint64_t ep0 = L.worldEpoch;
    lsEqWin("lscont", R.sid, w, cur, t, keys);
    if (L.worldEpoch != ep0)
        return;
    if (has)
        L.cb[R.sid] = tl;
    lsMark(R.sid, cur);
}
void lsCread()
{
    State &st = S();
    Ls &L = st.ls;
    if (!L.crd)
        return;
    LsRead R = *L.crd;
    Lock &K = st.lock;
    if (!K.mine || *K.mine != R.id || !VAL(E().pawn()))
    {
        L.crd.reset();
        LOGW("loot.ls_cont_closed ok=0 why=closed_before_read sid=" + R.sid);
        return;
    }
    if (NOW() < R.ta)
        return;
    bool dep = depOn();
    if (dep && lsPend(R.sid))
    {
        L.crd->ta = NOW() + F("lsctake", 0.3);
        return;
    }
    L.crd.reset();
    Obj w = lootWin();
    Counts cur;
    bool nat = VAL(w) && E().natItems(w, inv_where_id(InvWhere::Container), false, cur);
    if (R.body)
    {
        std::vector<std::string> keys;
        Counts tgt;
        if (dep)
        {
            auto c = L.canon.find(R.sid);
            auto m = L.mine.find(R.sid);
            tgt = lsCtgt(R.sid,
                         c != L.canon.end()  ? c->second
                         : m != L.mine.end() ? m->second
                                             : std::string("-"),
                         keys);
        }
        else
            tgt = lsTarget(R.sid, keys);
        if (nat)
        {
            const uint64_t ep0 = L.worldEpoch;
            lsEqWin("lootshare", R.sid, w, cur, tgt, keys);
            if (L.worldEpoch != ep0)
                return;
            if (dep)
                lsMark(R.sid, cur);
        }
        else
        {
            bool r = lsFix(R.sid, interacted(E().pawn()));
            LOGW(sf("loot.ls_nonat ok=%d kind=body sid=%s act=node_fallback", r ? 1 : 0, R.sid.c_str()));
        }
        L.done.insert(R.sid);
        return;
    }
    if (!nat)
    {
        LOGW("loot.ls_nonat ok=0 kind=container sid=" + R.sid + " act=keep_local");
        return;
    }
    lsScan();
    if (dep)
    {
        lsCreadDep(R, w, cur);
        return;
    }
    if (L.cb.count(R.sid))
    {
        auto c = L.canon.find(R.sid);
        if (c != L.canon.end() && c->second != L.cb[R.sid])
        {
            std::string cs = c->second;
            std::vector<std::string> keys;
            Counts t = lsCtgt(R.sid, cs, keys);
            const uint64_t ep0 = L.worldEpoch;
            lsEqWin("lscont", R.sid, w, cur, t, keys);
            if (L.worldEpoch != ep0)
                return;
            L.cb[R.sid] = cs;
        }
        else
            lsGenNew(R.sid, w, cur);
        return;
    }
    if (!L.canon.count(R.sid) && !L.mine.count(R.sid))
    {
        Counts full = lsLoot(cur);
        Counts took, lost;
        lsDelta(R.sid, took, lost);
        for (auto &kv : took)
            if (syncableSid(kv.first))
                full[kv.first] += kv.second;
        std::string Lst = lsEnc(full);
        if (Lst == "-")
        {
            LOG("loot.ls_cont_empty sid=" + R.sid + " cdeposit=0");
            return;
        }
        L.mine[R.sid] = Lst;
        if (HOST())
        {
            takenAdd("lsc@" + R.sid + ";" + Lst);
            lsScan();
        }
        else
            st.tList.push_back(TOut{"lsl@" + R.sid + ";c;" + Lst, NOW() + F("resend", 6)});
        LOG(sf("loot.ls_cont_open sid=%s role=%s list=%s", R.sid.c_str(), ROLE(), lf_q(Lst).c_str()));
    }
    auto c = L.canon.find(R.sid);
    std::string tl = c != L.canon.end() ? c->second : L.mine[R.sid];
    std::vector<std::string> keys;
    Counts t = lsCtgt(R.sid, tl, keys);
    const uint64_t ep0 = L.worldEpoch;
    lsEqWin("lscont", R.sid, w, cur, t, keys);
    if (L.worldEpoch != ep0)
        return;
    L.cb[R.sid] = tl;
}
bool lsCfill(const std::string &sid, const std::string &newL, const std::optional<std::string> &oldL)
{
    State &st = S();
    Ls &L = st.ls;
    const auto &rows = lsCrows();
    auto row = rows.find(sid);
    if (row == rows.end())
        return false;
    Counts t = lsDec(newL);
    std::vector<std::string> keys;
    if (oldL)
    {
        for (auto &kv : lsDec(*oldL))
            t[kv.first] = g0(t, kv.first) - kv.second;
    }
    else if (st.tk.loaded)
    {
        for (auto &k : st.tk.list)
        {
            std::string s2, items;
            if (keyCtake(k, s2, items) && s2 == sid)
            {
                keys.push_back(k);
                for (auto &it : xItems(items))
                    t[it.sid] = g0(t, it.sid) - it.n;
            }
        }
    }
    std::vector<std::string> add, rm;
    for (auto &kv : t)
    {
        const std::string &it = kv.first;
        long long d = kv.second;
        if (qs(it))
        {
        }
        else if (d > 0)
        {
            if (row->second.set.count(it))
            {
                long long k = std::min<long long>(d, FI("icmax", 1000));
                for (long long j = 0; j < k; ++j)
                    st.it.run.push_back("S2U_K_" + sid + "_" + it + "_1");
                add.push_back(it + "x" + lld(d));
            }
            else
                add.push_back(it + "x" + lld(d) + "(no_k_node)");
        }
        else if (d < 0 && oldL)
        {
            rmC(sid, it, -d);
            rm.push_back(it + "x" + lld(-d));
        }
    }
    for (auto &k : keys)
        st.pt.applied.insert(k);
    L.cb[sid] = newL;
    std::sort(add.begin(), add.end());
    std::sort(rm.begin(), rm.end());
    LOG(sf("loot.ls_cont_fill act=%s sid=%s takes=%d add=%s rm=%s", oldL ? "fix_to_host" : "fill_canon", sid.c_str(),
           (int)keys.size(), lf_q(join(add, " ")).c_str(), lf_q(join(rm, " ")).c_str()));
    return true;
}
void lsCsync()
{
    Ls &L = S().ls;
    auto cb = L.cb;
    for (auto &kv : cb)
    {
        auto c = L.canon.find(kv.first);
        if (c != L.canon.end() && c->second != kv.second)
            lsCfill(kv.first, c->second, kv.second);
    }
}

bool clIs(Obj pw);
std::string invDeltaK(const Lock &K, const Counts &after, const Counts *afterWorn = nullptr)
{
    if (K.psnapInf)
        return "";
    if (K.hasWorn && afterWorn)
    {
        Counts before = *K.psnap;
        Counts cur = after;
        for (auto &kv : K.wornSnap)
            before[kv.first] += kv.second;
        for (auto &kv : *afterWorn)
            cur[kv.first] += kv.second;
        return invDelta(before, cur);
    }
    return invDelta(*K.psnap, after);
}
bool busyOn()
{
    return FON("cbusy") && FON("locks");
}
int busyKindProbe(Obj a, const std::string &cls, bool logCls)
{
    Mc &M = S().mc;
    auto f = M.kcls.find(cls);
    if (f != M.kcls.end())
        return f->second;
    int k = 0;
    if (!E().comps(a, "/Script/Stalker2.ItemContainerInteractionComponent").empty() ||
        !E().comps(a, "/Script/Stalker2.ItemContainerHoldComponent").empty())
        k = 1;
    else if (!E().comps(a, "/Script/Stalker2.DeadBody").empty())
        k = 2;
    if (logCls)
    {
        if (M.kcls.size() > 512)
            M.kcls.clear();
        M.kcls[cls] = k;
        LOG(sf("items.cbusy_cls cls=%s kind=%s", cls.c_str(), k == 1 ? "container" : k == 2 ? "body" : "other"));
    }
    return k;
}
int busyKind(Obj a, const std::string &cls)
{
    return busyKindProbe(a, cls, true);
}
bool busyIs(Obj a, const std::string &cls, const std::string &id)
{
    if (!VAL(a) || cls.empty() || !allOf(cls, isW) || has(cls, "PlayerStash") || E().isOwnBody(a))
        return false;
    int k = busyKind(a, cls);
    if (k == 1)
        return true;
    if (k != 2)
        return false;
    bool al = true;
    if (!E().alive(a, al) || al)
        return false;
    return !(F("cloot", 0) == 1 && b164on() && !lsBody(id));
}
void busyClaimTick()
{
    Mc &M = S().mc;
    const std::optional<std::string> prev = M.kclaim;
    M.kclaim.reset();
    if (!busyOn())
    {
        if (prev.has_value())
            E().ioUrgent("item_claim");
        return;
    }
    Obj pw = E().pawn();
    if (!VAL(pw))
    {
        if (prev.has_value())
            E().ioUrgent("item_claim");
        return;
    }
    if (S().lock.mine)
    {
        M.kclaim = S().lock.mine;
        if (M.kclaim != prev)
            E().ioUrgent("item_claim");
        return;
    }
    // interacted() alone points at whatever the player looks at. Only a player
    // who actually has the loot window open holds a container busy.
    Obj w = lootWin();
    bool vis = false;
    if (!VAL(w) || !E().visible(w, vis) || !vis)
    {
        if (prev.has_value())
            E().ioUrgent("item_claim");
        return;
    }
    Obj a = interacted(pw);
    V3 q;
    if (!a || !E().loc(a, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
    {
        if (prev.has_value())
            E().ioUrgent("item_claim");
        return;
    }
    std::string cls = firstTok(E().full(a));
    std::string id = lockId(cls, q.x, q.y, q.z);
    if (busyIs(a, cls, id))
        M.kclaim = id;
    if (M.kclaim != prev)
        E().ioUrgent("item_claim");
}
void busyRestore(McOff &f, const char *why)
{
    if (f.n > 0 && VAL(f.o))
        E().setInteraction(f.o, true);
    LOG(sf("items.cbusy_free why=%s comps=%d key=%s", lf_q(why).c_str(), VAL(f.o) ? f.n : 0, lf_q(f.key).c_str()));
}
void busyClear(const char *why)
{
    Mc &M = S().mc;
    for (auto &f : M.koff)
        busyRestore(f, why);
    M.koff.clear();
    M.kbRaw.clear();
    M.kexp.clear();
}
void busyApplyTick()
{
    Mc &M = S().mc;
    if (!busyOn())
    {
        if (!M.koff.empty() || !M.kexp.empty())
            busyClear("cbusy=0");
        return;
    }
    std::vector<McHold> H;
    if (MC())
        H = mcHolds("KH", M.kh);
    else
    {
        std::string r;
        if (PART("K", r) && !r.empty())
            H.push_back(McHold{-1, r, 0});
    }
    int me = MC() ? E().myPid() : -2;
    double now = NOW();
    bool keyfix = FON("keyfix");
    long long tol = FI("keytol", 1);
    for (auto it = M.koff.begin(); it != M.koff.end();)
    {
        if (!VAL(it->o))
        {
            LOG("items.cbusy_gone why=actor_invalid key=" + lf_q(it->key));
            it = M.koff.erase(it);
            continue;
        }
        bool still = false;
        for (auto &h : H)
            if (h.pid != me && keyClose(h.key, it->key, keyfix, tol))
                still = true;
        if (still)
        {
            ++it;
            continue;
        }
        busyRestore(*it, "host_released");
        it = M.koff.erase(it);
    }
    std::string raw;
    for (auto &h : H)
        if (h.pid != me)
            raw += sf("%d:", h.pid) + h.key + "|";
    if (raw == M.kbRaw && now - M.kbAt < 2)
        return;
    M.kbRaw = raw;
    M.kbAt = now;
    for (auto &h : H)
    {
        if (h.pid == me)
            continue;
        bool have = false;
        for (auto &f : M.koff)
            if (keyClose(f.key, h.key, keyfix, tol))
                have = true;
        if (have)
            continue;
        size_t at = h.key.find('@');
        if (at == std::string::npos || at == 0)
            continue;
        std::string cls = h.key.substr(0, at);
        if (!allOf(cls, isW))
            continue;
        for (Obj o : E().all(cls.c_str()))
        {
            if (!VAL(o))
                continue;
            V3 q;
            if (!E().loc(o, q))
                continue;
            std::string id = lockId(cls, q.x, q.y, q.z);
            if (!keyClose(id, h.key, keyfix, tol) || !busyIs(o, cls, id))
                continue;
            int n = E().setInteraction(o, false);
            M.koff.push_back(McOff{o, h.key, n, h.pid});
            LOG(sf("items.cbusy_hold pid=%d actor=%s comps=%d key=%s", h.pid, E().name(o).c_str(), n,
                   lf_q(h.key).c_str()));
            break;
        }
    }
}
void mcKTick()
{
    if (!FON("locks") || !HOST())
        return;
    Mc &M = S().mc;
    bool busy = busyOn();
    std::vector<std::pair<int, std::string>> claims;
    std::optional<std::string> own = busy ? M.kclaim : S().lock.mine;
    if (own)
        claims.push_back({0, *own});
    std::string k;
    for (int v = 0; v < E().views(); ++v)
        if (PARTV("K", k, v) && !k.empty())
            claims.push_back({E().viewPid(v), k});
    if (busy)
    {
        for (auto it = M.kexp.begin(); it != M.kexp.end();)
        {
            bool live = false;
            for (auto &c : claims)
                if (sf("%d|", c.first) + c.second == *it)
                    live = true;
            if (live)
                ++it;
            else
                it = M.kexp.erase(it);
        }
        claims.erase(std::remove_if(claims.begin(), claims.end(),
                                    [&](const auto &c) { return M.kexp.count(sf("%d|", c.first) + c.second) != 0; }),
                     claims.end());
    }
    const std::vector<McHold> prevKh = M.kh;
    mcArb(M.kh, claims, !FON("lockfirst") && !busy, "container");
    if (!busy)
    {
        if (!sameHolds(prevKh, M.kh))
            E().ioUrgent("item_claim");
        return;
    }
    double now = NOW(), mx = F("cbusymax", 600);
    for (auto it = M.kh.begin(); it != M.kh.end();)
    {
        if (now - it->since <= mx)
        {
            ++it;
            continue;
        }
        for (auto &c : claims)
            if (c.first == it->pid && keyClose(c.second, it->key, FON("keyfix"), FI("keytol", 1)))
                M.kexp.insert(sf("%d|", c.first) + c.second);
        LOGW(sf("items.cbusy_expire why=over_cbusymax pid=%d held_s=%.0f key=%s", it->pid, now - it->since,
                lf_q(it->key).c_str()));
        it = M.kh.erase(it);
    }
    if (!sameHolds(prevKh, M.kh))
        E().ioUrgent("item_claim");
}
void depReset(Lock &K)
{
    K.cfirst.reset();
    K.clast.reset();
    K.plast.reset();
    K.plastWorn.clear();
    K.hasPlastWorn = false;
    K.ceq.clear();
    K.cpre.clear();
    K.cix = 0;
    K.pinst.reset();
    K.winst.clear();
}
void lockDropSnapshot(Lock &K, Obj pw, const char *why)
{
    if (VAL(K.widget))
    {
        Obj c = VAL(pw) ? pw : E().controller();
        if (VAL(c))
            E().closeLoot(c);
    }
    K.widget = 0;
    S().invUi.stashWidget = 0;
    S().invUi.stashCtr = 0;
    K.mine.reset();
    K.denied.reset();
    K.psid.reset();
    K.psnap.reset();
    K.wornSnap.clear();
    K.hasWorn = false;
    K.psnapInf = false;
    K.snapAddr = 0;
    depReset(K);
    if (nola::diag::enabled())
        nola::diag::note("A2|lock|drop", "drop", NOW(), [&] { return "items.lock_drop why=" + lf_q(why); });
}
void depSample()
{
    State &st = S();
    Lock &K = st.lock;
    if (!depOn() || !K.psid || !K.cfirst)
        return;
    Obj w = lootWin();
    if (!VAL(w))
        return;
    if (st.tk.loaded && K.cix < st.tk.list.size())
    {
        std::vector<std::string> ch;
        bool any = false;
        for (size_t i = K.cix; i < st.tk.list.size(); ++i)
        {
            std::string k = st.tk.list[i];
            std::string s2, items;
            int sg = keyCdelta(k, s2, items);
            if (sg == 0 || s2 != *K.psid || st.pt.applied.count(k))
                continue;
            st.pt.applied.insert(k);
            std::vector<s2x_is::IState> its = isOn() ? keyStates(k) : std::vector<s2x_is::IState>();
            std::vector<std::string> ilg;
            for (auto &it : xItems(items))
            {
                if (!syncableSid(it.sid))
                    continue;
                long long done = 0, kk = 0;
                if (!s2x_is::ofSid(its, it.sid).empty())
                {
                    if (sg > 0)
                        kk = isPutN(w, InvWhere::Container, it.sid, it.n, its, ilg);
                    else
                    {
                        bool hok = false;
                        auto hv = isRead(w, InvWhere::Container, hok);
                        std::vector<long long> left;
                        for (auto &h : hv)
                            left.push_back(h.n);
                        if (hok)
                            kk = isRmN(w, InvWhere::Container, it.sid, it.n, its, hv, left, ilg);
                    }
                }
                bool r = true;
                if (it.n - kk > 0)
                    r = E().natPut(w, it.sid, sg * (it.n - kk), done);
                done = done + sg * kk;
                if (!ilg.empty())
                {
                    LOG(sf("items.istate_key where=%s sid=%s key=%s ops=%s", inv_where_name(InvWhere::Container),
                           K.psid->c_str(), lf_q(k.substr(0, 24)).c_str(), lf_q(join(ilg, " ")).c_str()));
                    ilg.clear();
                }
                if (r && done != 0)
                {
                    K.ceq[it.sid] += sg > 0 ? std::llabs(done) : -std::llabs(done);
                    any = true;
                }
                ch.push_back((sg > 0 ? "+" : "-") + it.sid + "x" + lld(it.n) + (r ? "" : "(err)"));
            }
        }
        K.cix = st.tk.list.size();
        if (any)
            E().natRefresh(w);
        if (!ch.empty())
            LOG(sf("items.cdeposit_apply where=%s sid=%s ops=%s", inv_where_name(InvWhere::Container), K.psid->c_str(),
                   lf_q(join(ch, " ")).c_str()));
    }
    Counts c;
    if (E().natItems(w, inv_where_id(InvWhere::Container), false, c))
        K.clast = c;
    Obj pw = E().pawn();
    Counts p;
    if (VAL(pw) && E().natItems(pw, inv_where_id(InvWhere::Pawn), true, p))
    {
        K.plast = p;
        K.hasPlastWorn = wornCounts(pw, K.plastWorn);
    }
    if (isOn() && K.pinst)
    {
        bool ok = false;
        auto v = isRead(w, InvWhere::Container, ok);
        if (ok)
            K.winst = v;
    }
}
std::string depItems(const Lock &K, const Counts &after, const Counts *afterWorn = nullptr)
{
    if (K.psnapInf || !K.psnap || !K.cfirst)
        return "";
    Counts before = *K.psnap;
    Counts cur = after;
    Counts localWorn;
    Obj pw = E().pawn();
    const Counts *aw = afterWorn;
    if (!aw && VAL(pw) && wornCounts(pw, localWorn))
        aw = &localWorn;
    if (K.hasWorn && aw)
    {
        for (auto &kv : K.wornSnap)
            before[kv.first] += kv.second;
        for (auto &kv : *aw)
            cur[kv.first] += kv.second;
    }
    Counts pc;
    bool hasPc = false;
    if (K.plast && VAL(pw))
        hasPc = E().natItems(pw, inv_where_id(InvWhere::Pawn), true, pc);
    Counts plast = K.plast ? *K.plast : Counts();
    if (hasPc && K.hasPlastWorn && aw)
    {
        for (auto &kv : K.plastWorn)
            plast[kv.first] += kv.second;
        for (auto &kv : *aw)
            pc[kv.first] += kv.second;
    }
    std::vector<std::string> r;
    for (auto &kv : before)
    {
        const std::string &it = kv.first;
        long long lost = kv.second - g0(cur, it);
        if (lost <= 0 || !syncableSid(it))
            continue;
        long long base = g0(*K.cfirst, it) + g0(K.ceq, it) - g0(K.cpre, it);
        long long wd = K.clast ? std::max<long long>(0, g0(*K.clast, it) - base) : 0;
        long long pt = hasPc ? std::max<long long>(0, g0(plast, it) - g0(pc, it)) : 0;
        long long d = std::min<long long>(lost, wd + pt);
        if (d > 0)
            r.push_back(it + "x" + lld(d));
    }
    std::sort(r.begin(), r.end());
    return join(r, ",");
}
void lockTick()
{
    if (!FON("locks"))
        return;
    State &st = S();
    Lock &K = st.lock;
    st.lockOn = true;
    Obj pw = E().pawn();
    if (!VAL(pw))
    {
        if (K.mine || K.psid)
            lockDropSnapshot(K, pw, "pawn_vanished");
        return;
    }
    bool open = S().invUi.open;
    if (!open && VAL(K.widget))
    {
        bool v = false;
        if (E().visible(K.widget, v))
            open = v;
    }
    std::optional<std::string> id;
    Obj a = 0;
    if (open)
    {
        a = interacted(pw);
        V3 q;
        if (a && E().loc(a, q))
        {
            std::string c = firstTok(E().full(a));
            bool aliveAi = false;
            if (has(c, "BP_AI_") && E().alive(a, aliveAi) && aliveAi)
                id.reset();
            else if (has(c, "DoorView"))
                id.reset();
            else if (FON("sharedstash") && has(c, "PlayerStash"))
                id.reset();
            else
            {
                std::string cand = lockId(c.empty() ? std::string("?") : c, q.x, q.y, q.z);
                if (!startsWith(c, "BP_AI_") && busyKindProbe(a, c, false) == 0 &&
                    (startsWith(c, "BP_StaticItemContainer_C") || has(c, "Artifact") || !partialSid(cand)))
                    id.reset();
                else
                    id = std::move(cand);
            }
        }
    }
    if (id && clIs(pw))
        return;
    if (id && F("cloot", 0) == 1 && b164on() && !lsBody(*id))
    {
        bool al = true;
        Obj ia = interacted(pw);
        if (ia && E().alive(ia, al) && !al)
            return;
    }
    std::string remote;
    bool keyfix = FON("keyfix");
    long long tol = FI("keytol", 1);
    bool held = false;
    if (MC())
    {
        Mc &M = st.mc;
        std::vector<McHold> H;
        if (HOST())
            H = M.kh;
        else
        {
            PART("KH", remote);
            H = mcHoldIn(remote);
        }
        auto who = id ? mcHolder(H, *id) : std::nullopt;
        held = (who && *who != E().myPid()) || (FON("locktest") && id);
    }
    else
    {
        PART("K", remote);
        held = (!remote.empty() && id && keyClose(remote, *id, keyfix, tol)) || (FON("locktest") && id);
    }
    bool tkn = FON("taken") && id && st.tk.loaded && keyGet(st.tk.set, *id, keyfix, tol) &&
               !(FON("takenown") && mineSet().count(*id)) && !contKey(*id) && !has(*id, "PlayerStash") &&
               !((FI("qitem", 0) == 1 || FI("qimirror", 0) == 1) && E().qiHostKeep(*id, pw));
    if (tkn && *id != K.mine.value_or("\x01") && !K.denied)
    {
        K.denied = id;
        bool ok = E().closeLoot(pw);
        NOLA_CEN_EV("lootclose", "taken_deny", *id);
        LOG(sf("items.taken_deny ok=%d why=already_taken key=%s", ok ? 1 : 0, lf_q(*id).c_str()));
    }
    else if (id && (!K.mine || *id != *K.mine) && !K.denied)
    {
        if (held && (FON("locktest") || !HOST() || FON("lockfirst")))
        {
            K.denied = id;
            K.denies += 1;
            bool ok = E().closeLoot(pw);
            NOLA_CEN_EV("lootclose", "lock_deny", *id);
            LOGW(sf("items.lock_deny ok=%d why=held_by_peer key=%s", ok ? 1 : 0, lf_q(*id).c_str()));
            notifyLootLocked(NOW());
        }
        else
        {
            K.mine = id;
            K.grants += 1;
            E().ioUrgent("item_claim");
            LOG("items.lock_req key=" + lf_q(*id));
            LOG(sf("items.lock_grant conflict=%d key=%s", held ? 1 : 0, lf_q(*id).c_str()));
            K.psid = contKey(*id);
            K.psnap.reset();
            K.wornSnap.clear();
            K.hasWorn = false;
            K.psnapInf = false;
            K.snapAddr = 0;
            depReset(K);
            if (K.psid)
            {
                long long m;
                K.psnap = invSnapI(pw, m);
                K.hasWorn = wornCounts(pw, K.wornSnap);
                K.snapAddr = E().addr(pw);
                nola::diag::note("A2|lock|" + *K.psid, "snapshot", NOW(), [&] {
                    return "items.lock_snap sid=" + *K.psid + " pawn=" + std::to_string(K.snapAddr) +
                           " sids=" + std::to_string(K.psnap->size());
                });
                if (isOn())
                {
                    bool ok = false;
                    auto v = isRead(pw, InvWhere::Pawn, ok);
                    if (ok)
                        K.pinst = v;
                }
                LOG("items.ptake_open sid=" + *K.psid);
            }
            try
            {
                lsOpen(*id, pw);
            }
            catch (const std::exception &)
            {
            }
        }
    }
    else if (K.mine && id && *id == *K.mine && held && !HOST() && !FON("locktest"))
    {
        E().closeLoot(pw);
        NOLA_CEN_EV("lootclose", "lock_conflict", *K.mine);
        if (MC())
        {
            LOGW("items.lock_deny ok=0 why=mc_conflict key=" + lf_q(*K.mine));
            K.denied = K.mine;
            K.denies += 1;
        }
        else
            LOGW("items.lock_deny ok=0 why=host_wins_conflict key=" + lf_q(*K.mine));
        notifyLootLocked(NOW());
        K.mine.reset();
        E().ioUrgent("item_claim");
        K.psid.reset();
        K.psnap.reset();
        K.wornSnap.clear();
        K.hasWorn = false;
        K.psnapInf = false;
        K.snapAddr = 0;
        depReset(K);
    }
    if (open && id && K.mine && *id == *K.mine)
        depSample();
    if (!open)
    {
        if (K.mine)
        {
            std::string mine = *K.mine;
            LOG("items.lock_rel key=" + lf_q(mine));
            E().ioUrgent("item_claim");
            const uint64_t curAddr = E().addr(pw);
            const bool hasSnap = K.psid && K.psnap;
            const bool unbound = hasSnap && !K.snapAddr;
            const bool mismatch = unbound || (hasSnap && K.snapAddr && K.snapAddr != curAddr);
            nola::diag::note("A2|lock|" + mine, mismatch ? "pawn-mismatch" : "release-same-pawn", NOW(), [&] {
                return std::string("items.lock_rel_diag ok=") + (mismatch ? "0" : "1") +
                       (mismatch ? (unbound ? " why=unbound_snapshot" : " why=pawn_mismatch") : "") +
                       " key=" + lf_q(mine) + " snap_pawn=" + std::to_string(K.snapAddr) +
                       " cur_pawn=" + std::to_string(curAddr);
            });
            if (mismatch)
                lockDropSnapshot(K, pw, unbound ? "unbound_snapshot" : "pawn_mismatch");
            else if (K.psid && K.psnap)
            {
                long long m;
                Counts after = invSnapI(pw, m);
                Counts afterWorn;
                const bool hasAfterWorn = wornCounts(pw, afterWorn);
                std::string items = invDeltaK(K, after, hasAfterWorn ? &afterWorn : nullptr);
                std::vector<s2x_is::IState> igain, ilost;
                if (isOn() && K.pinst)
                {
                    bool ok = false;
                    auto pn = isRead(pw, InvWhere::Pawn, ok);
                    if (ok)
                    {
                        auto a = s2x_is::expand(*K.pinst, true), b = s2x_is::expand(pn, true);
                        igain = s2x_is::minus(b, a);
                        ilost = s2x_is::minus(a, b);
                    }
                }
                if (!items.empty())
                {
                    std::vector<s2x_is::IState> ts = isTake(igain, items, {});
                    std::string key =
                        sf("ctake@%s;%c%d;%s", K.psid->c_str(), ROLE()[0], E().random(1, 999999), items.c_str()) +
                        isSeg(ts);
                    if (!ts.empty())
                        LOG("items.istate_take sid=" + *K.psid + " state=" + lf_q(isShow(ts)));
                    st.pt.applied.insert(key);
                    if (FON("taken"))
                    {
                        if (HOST())
                            takenAdd(key);
                        else
                        {
                            st.tOut = TOut{key, NOW() + 3};
                            takenAdd(key);
                        }
                    }
                    LOG("items.ptake_take sid=" + *K.psid + " items=" + lf_q(items));
                }
                else
                    LOG("items.ptake_noop sid=" + *K.psid);
                std::string put = depOn() ? depItems(K, after, hasAfterWorn ? &afterWorn : nullptr) : std::string();
                if (!put.empty())
                {
                    Ls &L = st.ls;
                    if (L.emp.count(*K.psid) && !L.canon.count(*K.psid) && !L.mine.count(*K.psid))
                    {
                        L.mine[*K.psid] = "-";
                        if (HOST())
                        {
                            takenAdd("lsc@" + *K.psid + ";-");
                            lsScan();
                        }
                        else
                            st.tList.push_back(TOut{"lsl@" + *K.psid + ";c;-", NOW() + F("resend", 6)});
                        LOG("items.cdeposit_empty sid=" + *K.psid);
                    }
                    std::vector<s2x_is::IState> ps = isTake(ilost, put, s2x_is::expand(K.winst, true));
                    std::string key =
                        sf("cput@%s;%c%d;%s", K.psid->c_str(), ROLE()[0], E().random(1, 999999), put.c_str()) +
                        isSeg(ps);
                    if (!ps.empty())
                        LOG("items.istate_put sid=" + *K.psid + " state=" + lf_q(isShow(ps)));
                    st.pt.applied.insert(key);
                    if (HOST())
                        takenAdd(key);
                    else
                    {
                        st.tList.push_back(TOut{key, NOW() + F("resend", 6)});
                        takenAdd(key);
                    }
                    LOG("items.cdeposit_put sid=" + *K.psid + " items=" + lf_q(put));
                }
                K.psid.reset();
                K.psnap.reset();
                K.wornSnap.clear();
                K.hasWorn = false;
                K.psnapInf = false;
                K.snapAddr = 0;
                depReset(K);
            }
            else if (FON("taken") && !has(mine, "PlayerStash"))
            {
                if (FON("takenown"))
                    takenMineAdd(mine);
                if (HOST())
                    takenAdd(mine);
                else
                {
                    st.tOut = TOut{mine, NOW() + 3};
                    takenAdd(mine);
                }
            }
            K.mine.reset();
        }
        K.denied.reset();
    }
}

const Counts &boxLoad()
{
    Ss &Sx = S().ss;
    if (Sx.boxLoaded)
        return Sx.box;
    Sx.boxLoaded = true;
    std::string text;
    if (E().readText("ss_box.txt", text))
        for (auto &l : lines(text))
        {
            auto f = splitAll(l, '\t');
            if (f.size() != 2 || !allOf(f[0], isW) || !allOf(f[1], isD))
                continue;
            Sx.box[f[0]] = (long long)numOr(f[1], 0);
        }
    return Sx.box;
}
void boxSave()
{
    if (!FON("ssbox") || HOST())
        return;
    const Counts &bx = S().ss.box;
    std::string out;
    for (auto &kv : bx)
        out += kv.first + "\t" + lld(kv.second) + "\n";
    E().writeText("ss_box.txt", out);
}
void boxAdd(const std::string &sid, long long n, bool flush = true)
{
    if (!FON("ssbox") || HOST())
        return;
    boxLoad();
    Counts &bx = S().ss.box;
    long long v = g0(bx, sid) + n;
    if (v > 0)
        bx[sid] = v;
    else
        bx.erase(sid);
    if (flush)
        boxSave();
}
void ssRewrite()
{
    std::string out;
    for (auto &h : S().ss.hist)
        out += sf("%.1f\t%s\n", h.t, h.op.c_str());
    E().writeText("stash_ledger.txt", out);
}
Ss &ssInit()
{
    Ss &Sx = S().ss;
    if (Sx.init)
        return Sx;
    Sx.init = true;
    if (HOST())
    {
        std::string text;
        if (E().readText("stash_ledger.txt", text))
            for (auto &l : lines(text))
            {
                size_t tb = l.find('\t');
                if (tb == std::string::npos || tb == 0 || tb + 1 >= l.size())
                    continue;
                std::string ts = l.substr(0, tb);
                bool ok = true;
                for (char c : ts)
                    if (!(isD(c) || c == '.'))
                        ok = false;
                auto t = tonum(ts);
                if (!ok || !t)
                    continue;
                std::string op = l.substr(tb + 1);
                Sx.hist.push_back(SsHist{*t, op});
                ssOps(Sx.led, op);
            }
        LOG("stash.load ok=1 file=stash_ledger.txt ops=" + std::to_string(Sx.hist.size()));
    }
    return Sx;
}
void ssRecord(Ss &Sx, const std::string &op)
{
    if (!HOST())
        return;
    double gt = E().gameSecs().value_or(0);
    Sx.hist.push_back(SsHist{gt, op});
    E().appendText("stash_ledger.txt", sf("%.1f\t%s\n", gt, op.c_str()));
    Sx.yl.reset();
}
void ssQueue(const std::string &prefix, const std::string &sid, long long n)
{
    for (auto &s : nodeBits(prefix, sid, n))
        S().it.run.push_back(s);
}
bool sstashOn()
{
    return FON("sstash") && !FON("sharedstash");
}
void ssNoteSuppressed()
{
    if (FON("sstash") && FON("sharedstash") && !S().ss.suppressedLog)
    {
        S().ss.suppressedLog = true;
        LOG("stash.suppress why=sharedstash_enabled");
    }
}
std::string stashNoteI(const std::string &ops)
{
    if (FON("sharedstash"))
    {
        ssNoteSuppressed();
        return "";
    }
    Ss &Sx = ssInit();
    ssOps(Sx.led, ops);
    ssRecord(Sx, ops);
    Sx.seq += 1;
    Sx.out.push_back(ItOutE{NOW(), lld(Sx.seq) + "," + ops});
    LOG("stash.note ops=" + lf_q(ops));
    return ssText(Sx.led);
}
std::string ssOutI()
{
    if (!sstashOn())
    {
        ssNoteSuppressed();
        return "";
    }
    Ss &Sx = ssInit();
    double now = NOW();
    std::vector<ItOutE> keep;
    std::vector<std::string> parts;
    for (auto &e : Sx.out)
        if (now - e.t < 2)
        {
            keep.push_back(e);
            parts.push_back(e.s);
        }
    Sx.out = keep;
    std::string r = parts.empty() ? std::string() : "#Y:" + join(parts, "|");
    if (HOST() && E().lookOn())
    {
        if (!Sx.yl)
        {
            SsYl y;
            y.chunks = ylChunks(ssText(Sx.led));
            for (size_t i = 0; i < y.chunks.size(); ++i)
                y.hashes.push_back(E().lookPut("YL" + std::to_string(i + 1) + "~" + y.chunks[i]));
            Sx.yl = y;
        }
        SsYl &Y = *Sx.yl;
        Y.rr = Y.rr % Y.chunks.size() + 1;
        E().lookPut("YL" + std::to_string(Y.rr) + "~" + Y.chunks[Y.rr - 1]);
        r += "#YL:" + std::to_string(Y.chunks.size()) + "," + join(Y.hashes, ".");
    }
    return r;
}
long long ylIndex(const std::string &t)
{
    if (!startsWith(t, "YL"))
        return 0;
    size_t i = 2;
    while (i < t.size() && isD(t[i]))
        ++i;
    return std::strtoll(t.substr(2, i - 2).c_str(), nullptr, 10);
}
std::string ylBody(const std::string &t)
{
    if (!startsWith(t, "YL"))
        return t;
    size_t i = 2;
    while (i < t.size() && isD(t[i]))
        ++i;
    if (i == 2 || i >= t.size() || t[i] != '~')
        return t;
    return t.substr(i + 1);
}
void ssTick()
{
    if (!sstashOn())
    {
        ssNoteSuppressed();
        S().ss.open.reset();
        S().ss.out.clear();
        S().mc.yr.clear();
        return;
    }
    State &st = S();
    Ss &Sx = ssInit();
    double now = NOW();
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    uint64_t addr = E().addr(pw);
    if (!Sx.addr || *Sx.addr != addr)
    {
        Sx.addr = addr;
        Sx.addrAt = now;
        Sx.addrN += 1;
        Sx.open.reset();
    }
    if (HOST() && !Sx.hist.empty() && now >= Sx.rbAt)
    {
        Sx.rbAt = now + 5;
        auto gt = E().gameSecs();
        double last = Sx.hist.back().t;
        bool newPawn = Sx.addrN > 1 && (!Sx.rbAddr || *Sx.rbAddr != addr) && now - Sx.addrAt >= 12;
        if (gt && (last > *gt + 60 || (newPawn && last > *gt + 1)))
        {
            std::vector<SsHist> keep;
            Sx.led.clear();
            for (auto &h : Sx.hist)
                if (h.t <= *gt)
                {
                    keep.push_back(h);
                    ssOps(Sx.led, h.op);
                }
            LOGW(sf("stash.rollback why=older_host_save dropped=%d", (int)(Sx.hist.size() - keep.size())));
            Sx.hist = keep;
            ssRewrite();
            Sx.yl.reset();
        }
        if (now - Sx.addrAt >= 12)
            Sx.rbAddr = addr;
    }
    const std::optional<std::string> &mine = st.lock.mine;
    bool isBox = mine && has(*mine, "PlayerStash");
    if (isBox && !Sx.open)
    {
        long long m;
        SsOpen o;
        o.id = *mine;
        o.snap = invSnapI(pw, m);
        o.hasWorn = wornCounts(pw, o.wornSnap);
        Obj ia = interacted(pw);
        std::string g;
        if (ia && E().guidHex(ia, g))
            o.guid = g;
        Sx.open = o;
        LOG("stash.open key=" + lf_q(o.id));
        long long nsnap = 0;
        for (auto &kv : o.snap)
            nsnap += kv.second;
        nola::diag::note("A1|stashbox|" + o.id, "open", now, [&] {
            return "stash.open_diag key=" + lf_q(o.id) + " sids=" + std::to_string(o.snap.size()) +
                   " items=" + std::to_string(nsnap);
        });
    }
    else if (Sx.open && (!mine || *mine != Sx.open->id))
    {
        long long m;
        Counts before = Sx.open->snap;
        Counts after = invSnapI(pw, m);
        Counts afterWorn;
        if (Sx.open->hasWorn && wornCounts(pw, afterWorn))
        {
            for (auto &kv : Sx.open->wornSnap)
                before[kv.first] += kv.second;
            for (auto &kv : afterWorn)
                after[kv.first] += kv.second;
        }
        std::vector<std::string> ops;
        long long ghost = 0;
        bool boxDirty = false;
        std::set<std::string> keys;
        for (auto &kv : before)
            keys.insert(kv.first);
        for (auto &kv : after)
            keys.insert(kv.first);
        for (auto &sid : keys)
        {
            if (!syncableSid(sid) || qsh(sid))
                continue;
            long long d = g0(after, sid) - g0(before, sid);
            if (d != 0 && FON("ssbox"))
            {
                boxAdd(sid, -d, false);
                boxDirty = true;
            }
            if (d != 0)
                nola::diag::note("A1|stash|" + sid, d > 0 ? "removed" : "added", now, [&] {
                    return std::string("stash.book act=") + (d > 0 ? "remove" : "add") + " sid=" + sid +
                           " n=" + lld(d > 0 ? d : -d) + " key=" + lf_q(Sx.open->id);
                });
            if (d > 0)
            {
                long long have = g0(Sx.led, sid);
                if (d > have)
                {
                    if (!HOST() || FON("ssstrict"))
                    {
                        rmP(sid, d - have);
                        ghost += d - have;
                    }
                    d = have;
                }
                if (d > 0)
                    ops.push_back("-" + sid + "x" + lld(d));
            }
            else if (d < 0)
                ops.push_back("+" + sid + "x" + lld(-d));
        }
        if (boxDirty)
            boxSave();
        SsOpen opened = *Sx.open;
        Sx.open.reset();
        if (!ops.empty())
        {
            std::string op = join(ops, ".");
            ssOps(Sx.led, op);
            ssRecord(Sx, op);
            Sx.seq += 1;
            Sx.out.push_back(
                ItOutE{now, lld(Sx.seq) + "," + op + (opened.guid ? (".@" + *opened.guid) : std::string())});
        }
        LOG(sf("stash.close ops=%s ghost_rm=%lld", ops.empty() ? "none" : lf_q(join(ops, " ")).c_str(), ghost));
    }
    if (now - Sx.pruneAt.value_or(-10) >= 1)
    {
        Sx.pruneAt = now;
        for (auto it = Sx.seen.begin(); it != Sx.seen.end();)
            if (now - it->second > 5)
                it = Sx.seen.erase(it);
            else
                ++it;
    }
    bool echo = E().peerLoopback();
    struct YIn
    {
        std::string ev, tok;
        int pid = -1;
    };
    std::vector<YIn> yins;
    bool mc = MC();
    Mc &M = st.mc;
    if (mc && now - M.yPrune.value_or(-10) >= 1)
    {
        M.yPrune = now;
        for (auto it = M.yseen.begin(); it != M.yseen.end();)
            if (now - it->second > 5)
                it = M.yseen.erase(it);
            else
                ++it;
    }
    std::string ys;
    if (mc && HOST())
    {
        for (int v = 0; !echo && v < E().views(); ++v)
        {
            if (!PARTV("Y", ys, v))
                continue;
            std::string tok = vTok(v);
            for (auto &ev : splitNE(ys, '|'))
                yins.push_back(YIn{ev, tok, E().viewPid(v)});
        }
    }
    else
    {
        if (!echo)
        {
            if (mc)
                ys = mcRelIn("Y");
            else
                PART("Y", ys);
        }
        for (auto &ev : splitNE(ys, '|'))
            yins.push_back(YIn{ev, std::string(), -1});
        if (mc && !echo)
        {
            std::string yr = mcRelIn("YR");
            int me = E().myPid();
            for (auto &ev : splitNE(yr, '|'))
            {
                size_t c0 = ev.find(',');
                if (c0 == std::string::npos)
                    continue;
                int pid = tokPid(ev.substr(0, c0));
                if (pid < 0 || pid == me)
                    continue;
                yins.push_back(YIn{ev.substr(c0 + 1), ev.substr(0, c0), pid});
            }
        }
    }
    for (auto &yi : yins)
    {
        const std::string &ev = yi.ev;
        size_t cm = ev.find(',');
        if (cm == std::string::npos || cm == 0 || cm + 1 >= ev.size() || !allOf(ev.substr(0, cm), isD))
            continue;
        double seq = numOr(ev.substr(0, cm), 0);
        std::string op = ev.substr(cm + 1);
        if (!yi.tok.empty())
        {
            std::string key = yi.tok + ":" + ev.substr(0, cm);
            bool was = M.yseen.count(key) != 0;
            M.yseen[key] = now;
            if (was)
                continue;
            M.yIn += 1;
            if (HOST())
                M.yr.push_back(McRel{now, yi.tok + "," + ev});
            LOG(sf("stash.peer_op pid=%d seq=%s", yi.pid, ev.substr(0, cm).c_str()));
        }
        else
        {
            bool was = Sx.seen.count(seq) != 0;
            Sx.seen[seq] = now;
            if (was)
                continue;
        }
        ssOps(Sx.led, op);
        ssRecord(Sx, stripGuid(op));
        bool boxDirty = false;
        for (auto &it : signItems(op))
        {
            if (it.sign == '+')
            {
                ssQueue("S2U_SA_", it.sid, it.n);
                if (FON("ssbox"))
                {
                    boxAdd(it.sid, it.n, false);
                    boxDirty = true;
                }
            }
        }
        if (boxDirty)
            boxSave();
        LOG(sf("stash.apply_op op=%s", lf_q(op).c_str()));
    }
    if (!HOST() && E().lookOn())
    {
        std::string sg;
        if (PART("YL", sg) && !Sx.open)
        {
            if (!Sx.ylSeen || sg != *Sx.ylSeen)
            {
                std::vector<std::string> parts;
                int miss = 0;
                size_t cm = sg.find(',');
                std::string hs;
                if (cm != std::string::npos && cm > 0 && allOf(sg.substr(0, cm), isD) && cm + 1 < sg.size())
                    hs = sg.substr(cm + 1);
                for (auto &h : splitNE(hs, '.'))
                {
                    std::string t;
                    if (E().lookGet(h, t))
                        parts.push_back(t);
                    else
                        ++miss;
                }
                if (miss == 0 && !parts.empty())
                {
                    std::stable_sort(parts.begin(), parts.end(), [](const std::string &a, const std::string &b) {
                        return ylIndex(a) < ylIndex(b);
                    });
                    Counts led;
                    for (auto &t : parts)
                        for (auto &it : xItems(ylBody(t)))
                            led[it.sid] = it.n;
                    Sx.led = led;
                    Sx.ylSeen = sg;
                    Sx.ylOk = true;
                }
            }
            if (Sx.ylOk && (!Sx.fillAddr || *Sx.fillAddr != addr) && now - Sx.addrAt >= F("ssdelay", 10))
            {
                Sx.fillAddr = addr;
                long long n = 0, kinds = 0;
                bool useBx = FON("ssbox") && FON("csave");
                Counts bx;
                if (useBx)
                    bx = boxLoad();
                Counts led = Sx.led;
                bool boxDirty = false;
                for (auto &kv : led)
                {
                    long long d = useBx ? kv.second - g0(bx, kv.first) : kv.second;
                    if (d > 0)
                    {
                        ssQueue("S2U_SA_", kv.first, d);
                        n += d;
                        kinds += 1;
                        if (useBx)
                        {
                            boxAdd(kv.first, d, false);
                            boxDirty = true;
                        }
                    }
                }
                if (boxDirty)
                    boxSave();
                LOG(sf("stash.fill items=%lld kinds=%lld", n, kinds));
            }
        }
    }
}

const char *ART_QUIET[] = {"/Script/AkAudio.AkComponent", "/Script/Niagara.NiagaraComponent",
                           "/Script/Stalker2.PhysicsInteractionComponent",
                           "/Script/Stalker2.ArtifactInteractableComponent"};
static bool isSpawnerSid(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}
Ap &apInit()
{
    Ap &P = S().ap;
    if (P.init)
        return P;
    P.init = true;
    std::string text;
    if (E().readText("s2u_artspawn.tsv", text))
        for (auto &l : lines(text))
        {
            auto f = splitAll(l, '\t');
            if (f.size() < 5 || f[0].empty() || f[0] == "sid" || !allOf(f[0], isSpawnerSid))
                continue;
            ApPlace p;
            if (!fullNum(f[2], p.x) || !fullNum(f[3], p.y) || !numPrefix(f[4], p.z))
                continue;
            p.sid = f[0];
            p.proto = f[1];
            p.single = f[1].rfind("Weird", 0) == 0;
            P.places.push_back(p);
        }
    std::map<std::string, double> detWork;
    std::string detText;
    if (E().dataText("s2u_detector.tsv", detText) || E().readText("s2u_detector.tsv", detText))
    {
        detText.erase(std::remove(detText.begin(), detText.end(), '\r'), detText.end());
        for (auto &l : lines(detText))
        {
            auto f = splitAll(l, '\t');
            if (f.size() < 3 || f[0].empty() || f[0] == "sid")
                continue;
            std::string w = f[2];
            while (!w.empty() && (w.back() == 'f' || w.back() == 'F'))
                w.pop_back();
            double wr = 0.0;
            if (fullNum(w, wr) && std::isfinite(wr) && wr > 0.0)
                detWork[f[0]] = wr;
            if (f.size() >= 4 && !f[3].empty())
            {
                std::string sr = f[3];
                while (!sr.empty() && (sr.back() == 'f' || sr.back() == 'F'))
                    sr.pop_back();
                double srv = 0.0;
                if (fullNum(sr, srv) && std::isfinite(srv) && srv > 0.0)
                    P.detShowRad[f[0]] = srv;
            }
        }
    }
    // Mod paks that ship ItemPrototypes detector `{bpatch}` blocks win over the embedded table, so
    // every reveal / flee / suppress / re-hide distance follows the radii the game actually loads.
    std::vector<DetCfgOverride> detOvs;
    E().detectorCfgOverrides(detOvs);
    int ovShow = 0, ovWork = 0;
    for (const auto &o : detOvs)
    {
        if (o.sid.empty())
            continue;
        if (o.hasShow && std::isfinite(o.showRad) && o.showRad > 0.0)
        {
            P.detShowRad[o.sid] = o.showRad;
            ++ovShow;
        }
        if (o.hasWork && std::isfinite(o.workRad) && o.workRad > 0.0)
        {
            detWork[o.sid] = o.workRad;
            ++ovWork;
        }
    }
    double maxDet = 0.0;
    for (const auto &kv : detWork)
        maxDet = std::max(maxDet, kv.second);
    P.maxDetWork = maxDet > 0.0 ? maxDet : 10000.0;
    if (ovShow || ovWork)
        LOG(sf("items.det_cfg_override count=%d show=%d work=%d maxwork=%.0f", (int)detOvs.size(), ovShow, ovWork,
               P.maxDetWork));
    if (HOST())
    {
        s2m_vault_cloud_ensure_restored();
        std::string t2;
        if (E().readText("art_taken.txt", t2))
            for (auto &l : lines(t2))
            {
                auto f = splitAll(l, '\t');
                double u;
                if (f.size() < 2 || !allOf(f[0], isD) || !numPrefix(f[1], u))
                    continue;
                int place = (int)numOr(f[0], 0);
                int cnt = 1;
                int myC = 0;
                if (f.size() >= 3 && allOf(f[2], isD))
                    cnt = std::max(1, (int)numOr(f[2], 1));
                if (f.size() >= 4 && allOf(f[3], isD))
                    myC = std::max(0, (int)numOr(f[3], 0));
                P.taken[place] = ApTake{u, cnt, myC};
                if (myC > 0)
                    P.myCount[place] = myC;
            }
    }
    LOG("items.art_load ok=1 file=s2u_artspawn.tsv places=" + std::to_string(P.places.size()));
    return P;
}
double apDetSuppressRad(const Ap &P)
{
    double mult = F("artdetmult", 1.25);
    if (!std::isfinite(mult) || mult <= 0.0)
        mult = 1.25;
    double det = (std::isfinite(P.maxDetWork) && P.maxDetWork > 0.0) ? P.maxDetWork : 10000.0;
    return det * mult;
}
double apDetShowRad(const Ap &P, const std::string &sid)
{
    if (!sid.empty())
    {
        auto it = P.detShowRad.find(sid);
        if (it != P.detShowRad.end() && it->second > 0.0)
            return it->second;
    }
    return 250.0;
}
bool apDropPendingArtifact(Obj o, const V3 &q)
{
    if (dropSeen(o))
        return true;
    const std::string dk = dKey(o);
    for (const auto &L : S().drop.loc)
    {
        if (L.wait && !L.o && !L.before.count(dk) && sq(q.x - L.p.x) + sq(q.y - L.p.y) <= sq(250.0))
            return true;
    }
    return false;
}
V3 apParkPos(const V3 &orig, double parkOffset)
{
    return V3{orig.x + parkOffset, orig.y + parkOffset, orig.z + parkOffset};
}
bool apNeedsRepark(const V3 &q, const V3 &orig, double parkThresh)
{
    return q.z < orig.z + parkThresh || q.x < orig.x + parkThresh || q.y < orig.y + parkThresh;
}
bool apRetireActor(Ap &P, const std::string &nm, Obj o, double parkOffset, V3 *outOrig)
{
    if (!VAL(o))
        return false;
    gHide(o);
    E().setArtifactPhysics(o, false);
    apSilence(P, nm, o, true);
    V3 q;
    if (E().loc(o, q) && std::fabs(q.x) + std::fabs(q.y) >= 1000)
    {
        if (outOrig)
            *outOrig = q;
        E().setLoc(o, apParkPos(q, parkOffset));
    }
    return E().destroyActor(o);
}
void apUnparkActor(Ap &P, const std::string &id, Obj o, const V3 &orig)
{
    V3 q;
    if (E().loc(o, q) && dDist(q, orig) > 1.0)
        E().setLoc(o, orig);
    apSilence(P, id, o, false);
    E().setHidden(o, false);
    E().setCollision(o, true);
    E().setArtifactPhysics(o, true);
}
void apUpdateInspectActor(Ap &P, Obj pw, const V3 &ppv, bool hasPp, double now)
{
    const uint64_t ep = E().localEpoch();
    const std::string wk = E().worldKey();
    if ((ep && P.inspEpoch && ep != P.inspEpoch) || (!P.inspWk.empty() && !wk.empty() && wk != P.inspWk))
    {
        P.inspOn = false;
        P.inspStartAt = -1e9;
        P.inspActorName.clear();
        P.firstSeenAt.clear();
    }
    if (ep)
        P.inspEpoch = ep;
    if (!wk.empty())
        P.inspWk = wk;

    if (!VAL(pw))
    {
        P.inspOn = false;
        P.inspActorName.clear();
        return;
    }

    const std::vector<Obj> arts = E().all("Artifact");
    std::set<std::string> present;
    struct Cand
    {
        Obj o;
        std::string nm;
        V3 q;
        double seenAt;
    };
    std::vector<Cand> cands;
    cands.reserve(arts.size());
    const Drop &D = S().drop;
    for (Obj o : arts)
    {
        if (!VAL(o))
            continue;
        std::string nm = E().name(o);
        if (nm.empty())
            continue;
        present.insert(nm);
        if (!P.firstSeenAt.count(nm))
            P.firstSeenAt[nm] = now;
        if (P.authMirrorObjs.count(o) || P.retiredMirrors.count(nm) || D.parked.count(nm) || D.parkedObjs.count(o))
            continue;
        V3 q;
        if (!E().loc(o, q))
            continue;
        if (auto pit = P.authParked.find(nm); pit != P.authParked.end())
            q = pit->second.origPos;
        else if (auto oit = P.origPos.find(nm); oit != P.origPos.end())
            q = oit->second;
        cands.push_back(Cand{o, nm, q, P.firstSeenAt[nm]});
    }
    for (auto it = P.firstSeenAt.begin(); it != P.firstSeenAt.end();)
        if (!present.count(it->first))
            it = P.firstSeenAt.erase(it);
        else
            ++it;

    const bool on = E().pawnInspectingArtifact(pw);
    if (!on)
    {
        P.inspOn = false;
        P.inspActorName.clear();
        return;
    }
    if (!P.inspOn)
    {
        P.inspOn = true;
        P.inspStartAt = now;
        P.inspActorName.clear();
    }
    if (!P.inspActorName.empty() && present.count(P.inspActorName))
        return;
    P.inspActorName.clear();

    for (const Cand &c : cands)
    {
        if (E().actorAttachedToPawn(c.o, pw))
        {
            P.inspActorName = c.nm;
            return;
        }
    }
    if (!hasPp)
        return;
    bool bestAttached = false;
    double bestD2 = 1e18;
    std::string bestNm;
    for (const Cand &c : cands)
    {
        bool inDrop = false;
        for (const auto &L : D.loc)
        {
            if (L.o == c.o)
            {
                inDrop = true;
                break;
            }
            if (L.wait && !L.o && dDist(c.q, L.p) <= 120.0)
            {
                inDrop = true;
                break;
            }
        }
        if (inDrop || D.done.count(c.o))
            continue;
        bool attached = E().actorAttachedToPawn(c.o, pw);
        if (!attached && c.seenAt < P.inspStartAt - 0.35)
            continue;
        double d2 = sq(c.q.x - ppv.x) + sq(c.q.y - ppv.y);
        double dz = c.q.z - ppv.z;
        if (!attached && (d2 > sq(180.0) || dz < -20.0 || dz > 160.0))
            continue;
        if ((attached && !bestAttached) || (attached == bestAttached && d2 < bestD2))
        {
            bestAttached = attached;
            bestD2 = d2;
            bestNm = c.nm;
        }
    }
    P.inspActorName = bestNm;
}
bool apIsInspectActor(const Ap &P, Obj o, const std::string &name, Obj pw)
{
    if (VAL(pw) && E().actorAttachedToPawn(o, pw))
        return true;
    return P.inspOn && !P.inspActorName.empty() && name == P.inspActorName;
}
void apAddHopPoint(std::vector<V3> &hops, const V3 &q)
{
    if (hops.size() >= 16)
        return;
    for (const V3 &hp : hops)
    {
        if (std::sqrt(sq(q.x - hp.x) + sq(q.y - hp.y) + sq(q.z - hp.z)) <= 100.0)
            return;
    }
    hops.push_back(q);
}
void apApplyMirrorStealth(Ap &P, AuthMirror &M, Obj pw, const V3 &ppv, bool hasPp, bool initialBind, double now)
{
    if (!M.o || !VAL(M.o))
        return;
    // Chase hysteresis: every detected move (>10 cm) opens a 2 s grace window so a hop that lands
    // just outside the detector radius does not blink the mirror invisible between hops.
    if (M.revealed && hasPp)
    {
        if (!M.hasHopAnchor || dDist(M.pos, M.hopAnchor) > 10.0)
        {
            M.hopAnchor = M.pos;
            M.hasHopAnchor = true;
            M.hopGraceUntil = now + 2.0;
        }
    }
    else if (!M.hasHopAnchor)
    {
        M.hopAnchor = M.pos;
        M.hasHopAnchor = true;
    }

    bool detInRange = false;
    bool detHeld = false;
    double keepRad = 0.0;
    const bool hopLerping = M.hasVisPos && dDist(M.visPos, M.pos) > 5.0;
    if (!M.hostRev && hasPp)
    {
        std::string detSid;
        if (E().detectorInHands(pw, detSid))
        {
            detHeld = true;
            const double showRad = apDetShowRad(P, detSid);
            keepRad = showRad * 1.35 + 450.0;
            const double detRad = showRad * 1.25;
            if (dDist(ppv, M.pos) <= detRad || (hopLerping && dDist(ppv, M.visPos) <= detRad))
                detInRange = true;
        }
    }
    M.clientDetRevealed = detInRange;
    // Keep the mirror visible while its hop arc is still lerping away from the client.
    const bool hopping = M.revealed && hopLerping;
    bool nextRev = M.weird || M.hostRev || M.clientDetRevealed || hopping;
    if (!nextRev && M.revealed && !M.weird && !M.hostRev && detHeld)
    {
        // Still inside the detector's chase window, or inside the post-hop grace window.
        const double d = std::min(dDist(ppv, M.pos), M.hasVisPos ? dDist(ppv, M.visPos) : 1e18);
        if (d <= keepRad || now < M.hopGraceUntil)
            nextRev = true;
    }
    // The ~2 s 1P pickup/inspect animation takes the artifact into the local pawn's
    // hands while the host's remote detector goes false (the detector is holstered) and its
    // #AR goes rev=0. Hiding the mirror then empties the hand mid-animation. Keep it
    // revealed while it is the local inspect/attached actor.
    bool held = false;
    if (!nextRev && (initialBind || M.revealed))
    {
        const std::string hnm = E().name(M.o);
        held = apIsInspectActor(P, M.o, hnm, pw) || (P.inspOn && hasPp && dDist(ppv, M.pos) <= 250.0);
    }
    nextRev = nextRev || held;
    const bool changed = (M.revealed != nextRev);
    const bool transitioned = (!M.revealed && nextRev);
    M.revealed = nextRev;
    // `[F] Take` and local physics stay off while the host is still fleeing: enabling them lets the
    // client start a pickup (or run a native hop) exactly as the host fires `items.art_flee`.
    const bool takeable = M.hostRev || M.weird;
    if (!initialBind && !changed && takeable == M.takeableOn)
        return;
    M.takeableOn = takeable;
    std::string nm = E().name(M.o);
    E().setHidden(M.o, false);
    apSilence(P, nm, M.o, false);
    if (M.revealed)
    {
        E().setCollision(M.o, true);
        E().setArtVisible(M.o, true);
        E().setInteraction(M.o, takeable);
        // The bolt never runs native artifact physics locally.
        E().setArtifactPhysics(M.o, takeable && M.sid != "AArtifactWeirdBolt");
        if (transitioned)
            LOG(sf("items.art_auth_reveal hostKey=%s sid=%s by=%s", M.hostKey.c_str(), M.sid.c_str(),
                   M.hostRev ? "host" : "detector"));
    }
    else
    {
        E().setCollision(M.o, false);
        E().setArtVisible(M.o, false);
        E().setInteraction(M.o, false);
        E().setArtifactPhysics(M.o, false);
    }
}
void apFlushNearbyDrop(Obj pw, double now, const V3 &ppv, bool hasPp, bool &flushed, Obj o, const V3 &q)
{
    if (flushed || !hasPp || !VAL(pw) || !FON("idrop"))
        return;
    const Drop &D = S().drop;
    if (!D.armed || dropHas(o) || D.known.count(o))
        return;
    bool h = false;
    if (E().hidden(o, h) && h)
        return;
    const double r = F("idropr", 500);
    if (sq(q.x - ppv.x) + sq(q.y - ppv.y) + sq(q.z - ppv.z) > sq(r))
        return;
    flushed = true;
    dropScan(pw, now, true);
}
double apClock()
{
    auto g = E().gameSecs();
    return g ? *g : E().wallSecs();
}
void apSave(Ap &P)
{
    std::string out;
    for (auto &kv : P.taken)
        out += sf("%d\t%.0f\t%d\t%d\n", kv.first, kv.second.until, kv.second.count, kv.second.myCount);
    E().writeText("art_taken.txt", out);
    if (HOST())
        s2m_vault_cloud_mirror_file("art_taken.txt");
}
std::optional<int> apPlace(Ap &P, double x, double y)
{
    std::optional<int> best;
    double bd = sq(F("artrad", 3500));
    for (size_t i = 0; i < P.places.size(); ++i)
    {
        double d = sq(P.places[i].x - x) + sq(P.places[i].y - y);
        if (d <= bd)
        {
            best = (int)i + 1;
            bd = d;
        }
    }
    return best;
}
bool artTaken(int i, const std::string &who)
{
    if (F("artsync", 0) != 2 || !HOST())
        return false;
    Ap &P = apInit();
    if (i < 1 || i > (int)P.places.size())
        return false;
    const ApPlace &pl = P.places[(size_t)(i - 1)];
    ApTake &tk = P.taken[i];
    tk.until = pl.single ? 1e15 : (apClock() + F("artcool", 5400));
    tk.count += 1;
    if (who == "host")
    {
        P.myCount[i] += 1;
        tk.myCount = P.myCount[i];
    }
    apSave(P);
    if (pl.proto == "WeirdKettleArtifactSpawner")
        E().disableMistTeleport();
    LOG(sf("items.art_empty place=%d sid=%s who=%s n=%d cool_s=%lld", i, pl.sid.substr(0, 8).c_str(), who.c_str(),
           tk.count, FI("artcool", 5400)));
    return true;
}
std::string apOut()
{
    Ap &P = apInit();
    if (!HOST())
        return "";
    std::vector<std::string> t;
    for (auto &kv : P.taken)
    {
        if (kv.second.count > 1)
            t.push_back(std::to_string(kv.first) + ":" + std::to_string(kv.second.count));
        else
            t.push_back(std::to_string(kv.first));
    }
    return "#AL:" + join(t, ".");
}
void apSilence(Ap &P, const std::string &id, Obj o, bool on)
{
    if (!FON("artmute"))
        return;
    int n = 0;
    if (on)
    {
        std::map<std::string, std::vector<bool>> was;
        for (const char *cp : ART_QUIET)
        {
            auto &w = was[cp];
            for (Obj c : E().comps(o, cp))
            {
                bool act = true;
                bool a2;
                if (E().compActive(c, a2))
                    act = a2;
                w.push_back(act);
                if (E().compQuiet(c, has(cp, "AkComponent")))
                    ++n;
            }
        }
        P.was[id] = was;
        E().setActorTick(o, false);
    }
    else
    {
        E().setActorTick(o, true);
        std::map<std::string, std::vector<bool>> was;
        auto f = P.was.find(id);
        if (f != P.was.end())
        {
            was = f->second;
            P.was.erase(f);
        }
        for (const char *cp : ART_QUIET)
        {
            auto list = E().comps(o, cp);
            auto wc = was.find(cp);
            for (size_t i = 0; i < list.size(); ++i)
            {
                bool act = (wc == was.end() && !has(cp, "ArtifactInteractable")) ||
                           (wc != was.end() && i < wc->second.size() && wc->second[i]);
                if (E().compWake(list[i], act))
                    ++n;
            }
        }
    }
    LOG(sf("items.art_mute act=%s id=%s comps=%d", on ? "mute" : "wake", lf_q(id).c_str(), n));
}
void apTick()
{
    Ap &P = apInit();
    double now = NOW();
    if (now < P.at)
        return;
    P.at = now + 1;
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    bool host = HOST();
    if (host)
    {
        double gs = apClock();
        bool ch = false;
        double cool = F("artcool", 5400);
        for (auto it = P.taken.begin(); it != P.taken.end();)
        {
            const bool single =
                it->first >= 1 && it->first <= (int)P.places.size() && P.places[(size_t)(it->first - 1)].single;
            if (!single && (gs >= it->second.until || it->second.until - gs > cool + 60))
            {
                int i = it->first;
                it = P.taken.erase(it);
                P.myCount.erase(i);
                ch = true;
                LOG("items.art_reopen place=" + std::to_string(i));
            }
            else
                ++it;
        }
        if (ch)
            apSave(P);
    }
    else
    {
        std::string sg;
        if (PART("AL", sg))
        {
            std::map<int, ApTake> t;
            for (auto &tok : splitNE(sg, '.'))
            {
                size_t col = tok.find(':');
                std::string pStr = col == std::string::npos ? tok : tok.substr(0, col);
                if (pStr.empty() || !allOf(pStr, isD))
                    continue;
                int place = (int)std::strtoll(pStr.c_str(), nullptr, 10);
                int cnt = 1;
                if (col != std::string::npos)
                {
                    std::string cStr = tok.substr(col + 1);
                    if (!cStr.empty() && allOf(cStr, isD))
                        cnt = std::max(1, (int)std::strtoll(cStr.c_str(), nullptr, 10));
                }
                t[place] = ApTake{1.0, cnt, 0};
            }
            for (const auto &kv : P.taken)
            {
                if (!t.count(kv.first))
                {
                    P.myCount.erase(kv.first);
                    P.myPend.erase(kv.first);
                }
            }
            P.taken = std::move(t);
            for (auto it = P.myPend.begin(); it != P.myPend.end();)
            {
                auto tit = P.taken.find(it->first);
                if ((tit != P.taken.end() && tit->second.count >= it->second.first) || now >= it->second.second)
                    it = P.myPend.erase(it);
                else
                    ++it;
            }
        }
    }
    std::set<std::string> live;
    V3 ppv;
    bool hasPp = E().loc(pw, ppv);
    uint64_t paddr = E().addr(pw);
    if (hasPp)
    {
        if (!P.paddr || paddr != *P.paddr || (P.pp && sq(ppv.x - P.pp->x) + sq(ppv.y - P.pp->y) > sq(5000)))
            P.quiet = now + F("artquiet", 20);
        P.pp = ppv;
        P.paddr = paddr;
    }
    auto recordPickup = [&](const std::string &id, ApTrack &T, const char *how) {
        T.done = true;
        if (now < P.quiet)
        {
            LOG(sf("items.art_skip why=quiet_window place=%d how=%s", *T.place, how));
            return;
        }
        if (T.pd.value_or(1e9) > F("artreach", 600))
        {
            LOG(sf("items.art_skip why=out_of_reach place=%d how=%s dist_cm=%.0f", *T.place, how, T.pd.value_or(0)));
            return;
        }
        if (P.hid.count(id))
            return;
        int pl = *T.place;
        if (host)
            artTaken(pl, "host");
        else
        {
            P.myCount[pl] += 1;
            auto tit = P.taken.find(pl);
            int curTot = tit != P.taken.end() ? tit->second.count : 0;
            auto pit = P.myPend.find(pl);
            int expTot = std::max(curTot, pit != P.myPend.end() ? pit->second.first : 0) + 1;
            P.myPend[pl] = {expTot, now + 5.0};
            itemSendI("A", std::to_string(pl), "x", "1", true);
        }
        LOG(sf("items.art_take place=%d how=%s mine=%d", pl, how, P.myCount[pl]));
    };
    struct LiveArt
    {
        std::string id;
        Obj o;
    };
    const double detSuppressRad = apDetSuppressRad(P);
    const double parkOffset = std::max(50000.0, detSuppressRad);
    const double parkThresh = parkOffset * 0.5;
    std::map<int, std::vector<LiveArt>> byPlace;
    std::vector<LiveArt> noPlace;
    bool flushedDrop = false;
    for (Obj o : E().all("Artifact"))
    {
        if (!VAL(o))
            continue;
        std::string id = E().name(o);
        if (P.retiredMirrors.count(id) || S().drop.parked.count(id))
            continue;
        if (apIsInspectActor(P, o, id, pw))
        {
            if (P.hid.count(id))
            {
                P.hid.erase(id);
                auto oit = P.origPos.find(id);
                if (oit != P.origPos.end())
                {
                    V3 orig = oit->second;
                    P.origPos.erase(oit);
                    apUnparkActor(P, id, o, orig);
                }
                else
                {
                    apSilence(P, id, o, false);
                    E().setHidden(o, false);
                    E().setCollision(o, true);
                    E().setArtifactPhysics(o, true);
                }
                P.track.erase(id);
            }
            continue;
        }
        V3 q;
        if (!E().loc(o, q))
            continue;
        apFlushNearbyDrop(pw, now, ppv, hasPp, flushedDrop, o, q);
        if (dropHas(o) || dropSeen(o))
            continue;
        bool h = false;
        if (!P.hid.count(id) && E().hidden(o, h) && h)
            continue;
        if (apDropPendingArtifact(o, q))
            continue;
        live.insert(id);
        auto Tf = P.track.find(id);
        if (std::fabs(q.x) + std::fabs(q.y) < 1000)
        {
            if (Tf != P.track.end() && Tf->second.place && !Tf->second.done)
                recordPickup(id, Tf->second, "vanished");
            continue;
        }
        ApTrack &T = P.track[id];
        if (!P.hid.count(id) || !T.place)
            T.place = apPlace(P, q.x, q.y);
        if (hasPp)
            T.pd = std::sqrt(sq(q.x - ppv.x) + sq(q.y - ppv.y) + sq(q.z - ppv.z));
        else
            T.pd.reset();
        if (T.place)
            byPlace[*T.place].push_back(LiveArt{id, o});
        else
            noPlace.push_back(LiveArt{id, o});
    }
    auto restoreZ = [&](const std::string &id, Obj o) {
        auto oit = P.origPos.find(id);
        if (oit != P.origPos.end())
        {
            V3 orig = oit->second;
            P.origPos.erase(oit);
            apUnparkActor(P, id, o, orig);
        }
        else
        {
            apSilence(P, id, o, false);
            E().setHidden(o, false);
            E().setCollision(o, true);
        }
    };
    for (auto it = P.track.begin(); it != P.track.end();)
    {
        if (!live.count(it->first))
        {
            if (it->second.place && !it->second.done && !P.hid.count(it->first))
                recordPickup(it->first, it->second, "left_world");
            P.hid.erase(it->first);
            P.was.erase(it->first);
            P.origPos.erase(it->first);
            it = P.track.erase(it);
        }
        else
            ++it;
    }
    for (const auto &a : noPlace)
    {
        if (P.hid.count(a.id))
        {
            P.hid.erase(a.id);
            restoreZ(a.id, a.o);
        }
    }
    const bool perPlayer = FI("artperplayer", 0) == 1;
    for (auto &kv : byPlace)
    {
        int place = kv.first;
        auto &list = kv.second;
        std::sort(list.begin(), list.end(), [](const LiveArt &a, const LiveArt &b) { return a.id < b.id; });
        auto tit = P.taken.find(place);
        int totalTaken = tit != P.taken.end() ? tit->second.count : 0;
        if (!host)
        {
            auto pit = P.myPend.find(place);
            if (pit != P.myPend.end() && now < pit->second.second)
                totalTaken = std::max(totalTaken, pit->second.first);
        }
        auto mit = P.myCount.find(place);
        int mine = mit != P.myCount.end() ? mit->second : 0;
        int hideTarget = perPlayer ? (mine >= 1 ? (int)list.size() : 0) : std::max(0, totalTaken - mine);
        if (hideTarget > (int)list.size())
            hideTarget = (int)list.size();

        int curHid = 0;
        for (const auto &a : list)
            if (P.hid.count(a.id))
                ++curHid;

        if (curHid < hideTarget)
        {
            for (const auto &a : list)
            {
                if (curHid >= hideTarget)
                    break;
                if (P.hid.count(a.id))
                    continue;
                P.hid[a.id] = a.o;
                gHide(a.o);
                E().setArtifactPhysics(a.o, false);
                apSilence(P, a.id, a.o, true);
                {
                    V3 q;
                    if (E().loc(a.o, q))
                    {
                        V3 orig = q;
                        auto oit = P.origPos.find(a.id);
                        if (oit != P.origPos.end())
                        {
                            orig = oit->second;
                        }
                        else
                        {
                            if (place >= 1 && place <= (int)P.places.size())
                            {
                                double placeZ = P.places[(size_t)(place - 1)].z;
                                if (std::isfinite(placeZ) && q.z > placeZ + parkThresh)
                                    orig.z = placeZ;
                            }
                            P.origPos[a.id] = orig;
                        }
                        if (apNeedsRepark(q, orig, parkThresh) && !E().setLoc(a.o, apParkPos(orig, parkOffset)))
                            P.origPos.erase(a.id);
                    }
                }
                ++curHid;
            }
        }
        else if (curHid > hideTarget)
        {
            for (size_t i = list.size(); i-- > 0 && curHid > hideTarget;)
            {
                const auto &a = list[i];
                if (!P.hid.count(a.id))
                    continue;
                P.hid.erase(a.id);
                restoreZ(a.id, a.o);
                --curHid;
            }
        }
        for (const auto &a : list)
        {
            if (!P.hid.count(a.id))
                continue;
            auto oit = P.origPos.find(a.id);
            if (oit == P.origPos.end())
                continue;
            V3 q;
            if (E().loc(a.o, q) && apNeedsRepark(q, oit->second, parkThresh))
            {
                E().setArtifactPhysics(a.o, false);
                E().setLoc(a.o, apParkPos(oit->second, parkOffset));
            }
        }
    }
}

void apAuthClear(Ap &P, const char *why, bool restoreParked)
{
    if (restoreParked)
    {
        for (const auto &kv : P.authParked)
        {
            Obj o = kv.second.o;
            if (!VAL(o))
                continue;
            apUnparkActor(P, kv.first, o, kv.second.origPos);
        }
        P.authParked.clear();
    }
    const double parkOffset = std::max(50000.0, apDetSuppressRad(P));
    for (const auto &kv : P.authMirrors)
    {
        Obj mo = kv.second.o;
        if (mo && VAL(mo))
        {
            std::string nm = E().name(mo);
            apRetireActor(P, nm, mo, parkOffset);
            P.retiredMirrors.insert(nm);
        }
    }
    if (!P.authMirrors.empty() || !P.authLive.empty() || !P.authParked.empty())
        LOG(sf("items.art_auth_clear why=%s mirrors=%d live=%d parked=%d", lf_q(why).c_str(), (int)P.authMirrors.size(),
               (int)P.authLive.size(), (int)P.authParked.size()));
    P.authMirrors.clear();
    P.authMirrorObjs.clear();
    P.authClaimedKeys.clear();
    P.authRevSeen.clear();
    P.authLive.clear();
    P.authByActor.clear();
    P.authClaimedActors.clear();
    P.authWinners.clear();
    P.authRevokes.clear();
    P.authSkippedActors.clear();
    if (why && std::strcmp(why, "epoch_or_world_changed") == 0)
        P.retiredMirrors.clear();
}

void apModeSwitch(Ap &P, int newMode)
{
    if (P.lastMode == newMode)
        return;
    int oldMode = P.lastMode;
    if (oldMode == 2)
    {
        for (const auto &kv : P.hid)
        {
            Obj o = kv.second;
            if (!VAL(o))
                continue;
            auto oit = P.origPos.find(kv.first);
            if (oit != P.origPos.end())
                apUnparkActor(P, kv.first, o, oit->second);
            else
            {
                apSilence(P, kv.first, o, false);
                E().setHidden(o, false);
                E().setCollision(o, true);
            }
        }
        P.hid.clear();
        P.origPos.clear();
        P.track.clear();
        P.myPend.clear();
    }
    else if (oldMode == 3)
    {
        apAuthClear(P, "mode_switch", true);
    }
    P.lastMode = newMode;
    LOG(sf("items.art_mode from=%d to=%d", oldMode, newMode));
}

std::string apAuthTokForPid(int pid)
{
    for (int v = 0; v < E().views(); ++v)
        if (E().viewPid(v) == pid)
            return vTok(v);
    return std::to_string(pid);
}

bool artAuthClaim(const std::string &hostKey, const std::string &sid, int pid)
{
    if (F("artsync", 0) != 3 || !HOST())
        return false;
    if (!allOf(hostKey, isD) || !s2x_is::sidOk(sid))
        return false;
    Ap &P = apInit();
    double now = NOW();
    auto lit = P.authLive.find(hostKey);
    if (lit != P.authLive.end())
    {
        AuthArt a = lit->second;
        P.authLive.erase(lit);
        P.authByActor.erase(a.actorName);
        P.authWinners[hostKey] = AuthWinner{pid, a.sid, now};
        P.authClaimedActors.insert(a.actorName);
        if (VAL(a.o))
        {
            const double parkOffset = std::max(50000.0, apDetSuppressRad(P));
            V3 orig = a.pos;
            const bool destroyed = apRetireActor(P, a.actorName, a.o, parkOffset, &orig);
            if (!destroyed)
                P.authParked[a.actorName] = AuthParked{a.o, orig};
        }
        if (a.sid == "AArtifactWeirdKettle")
            E().disableMistTeleport();
        LOG(sf("items.art_auth_win hostKey=%s pid=%d sid=%s", hostKey.c_str(), pid, a.sid.c_str()));
        return true;
    }
    auto wit = P.authWinners.find(hostKey);
    if (wit != P.authWinners.end() && wit->second.pid == pid)
        return true;
    long long rseq = ++P.authRevSeq;
    std::string tok = apAuthTokForPid(pid);
    P.authRevokes.push_back(AuthRevoke{rseq, pid, tok, hostKey, sid, now});
    LOG(sf("items.art_auth_lose hostKey=%s pid=%d tok=%s sid=%s rev=%lld", hostKey.c_str(), pid, tok.c_str(),
           sid.c_str(), rseq));
    return true;
}

std::string apAuthOutAR()
{
    Ap &P = apInit();
    if (!HOST() || F("artsync", 0) != 3)
        return "";
    std::vector<std::string> items;
    for (const auto &kv : P.authLive)
    {
        const AuthArt &a = kv.second;
        if (a.revealed)
            items.push_back(sf("%s;%s;%.0f;%.0f;%.0f", a.hostKey.c_str(), a.sid.c_str(), a.pos.x, a.pos.y, a.pos.z));
        else
            items.push_back(sf("%s;%s;%.0f;%.0f;%.0f;0", a.hostKey.c_str(), a.sid.c_str(), a.pos.x, a.pos.y, a.pos.z));
    }
    return "#AR:" + join(items, "|");
}

std::string apAuthOutAL()
{
    Ap &P = apInit();
    if (!HOST() || F("artsync", 0) != 3)
        return "";
    double now = NOW();
    double win = F("resend", 6);
    std::vector<AuthRevoke> keep;
    std::vector<std::string> items;
    for (const auto &r : P.authRevokes)
    {
        if (now - r.t >= win)
            continue;
        keep.push_back(r);
        items.push_back(sf("%lld;%d;%s;%s;%s", r.seq, r.pid, r.tok.c_str(), r.hostKey.c_str(), r.sid.c_str()));
    }
    P.authRevokes = std::move(keep);
    return items.empty() ? std::string() : "#AL:" + join(items, "|");
}

double apMinPlayerDist(const V3 &ppv, bool hasPp, const V3 &q, double now)
{
    double d = hasPp ? dDist(ppv, q) : 1e9;
    for (int v = 0; v < E().views(); ++v)
    {
        double rx = 0, ry = 0, rz = 0, recv = -1;
        if (E().remoteV3(v, rx, ry, rz, recv) && recv >= 0 && now - recv <= 5.0)
            d = std::min(d, dDist(V3{rx, ry, rz}, q));
    }
    return d;
}

void apHostAuthTick()
{
    Ap &P = apInit();
    dropTbl();
    const uint64_t ep = E().localEpoch();
    const std::string wk = E().worldKey();
    if ((ep && P.authEpoch && ep != P.authEpoch) || (!P.authWk.empty() && !wk.empty() && wk != P.authWk))
        apAuthClear(P, "epoch_or_world_changed", true);
    if (ep)
        P.authEpoch = ep;
    if (!wk.empty())
        P.authWk = wk;

    double now = NOW();
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    V3 ppv;
    bool hasPp = E().loc(pw, ppv);
    const double detSuppressRad = std::max(10000.0, apDetSuppressRad(P));
    const double parkOffset = std::max(50000.0, detSuppressRad);
    const double parkThresh = parkOffset * 0.5;
    if (HOST())
    {
        double win = F("resend", 6);
        for (size_t i = P.authRevokes.size(); i-- > 0;)
            if (now - P.authRevokes[i].t >= win)
                P.authRevokes.erase(P.authRevokes.begin() + (long)i);
        for (auto it = P.authWinners.begin(); it != P.authWinners.end();)
            if (now - it->second.t > 60.0)
                it = P.authWinners.erase(it);
            else
                ++it;

        auto pickNonFake = [&](const std::vector<std::string> &sids) -> std::string {
            std::string pick;
            for (const auto &s : sids)
            {
                if (qs(s))
                    continue;
                if (pick.empty() || (apIsFakeSid(pick) && !apIsFakeSid(s)))
                    pick = s;
            }
            return pick;
        };
        auto resolveArtSid = [&](Obj o, const std::string &cls) -> std::string {
            if (isOn())
            {
                bool gok = false;
                auto ginst = isRead(o, InvWhere::Ground, gok, false);
                if (gok && !ginst.empty())
                {
                    std::string pick;
                    for (const auto &gi : ginst)
                    {
                        if (gi.st.sid.empty() || qs(gi.st.sid) || !s2x_is::sidOk(gi.st.sid))
                            continue;
                        if (pick.empty() || (apIsFakeSid(pick) && !apIsFakeSid(gi.st.sid)))
                            pick = gi.st.sid;
                    }
                    if (!pick.empty())
                        return pick;
                }
            }
            const Drop &D = S().drop;
            if (!cls.empty())
            {
                auto bp = D.bp2s.find(cls);
                if (bp != D.bp2s.end())
                {
                    std::string pick = pickNonFake(bp->second);
                    if (!pick.empty())
                        return pick;
                }
            }
            std::string m = meshOf(o);
            auto mit = D.m2s.find(m);
            if (mit != D.m2s.end())
            {
                std::string pick = pickNonFake(mit->second);
                if (!pick.empty())
                    return pick;
            }
            return {};
        };

        std::set<std::string> liveActors;
        std::set<std::string> allArtNames;
        bool flushedDrop = false;
        for (Obj o : E().all("Artifact"))
        {
            if (!VAL(o))
                continue;
            std::string name = E().name(o);
            allArtNames.insert(name);
            if (P.retiredMirrors.count(name) || S().drop.parked.count(name))
                continue;
            if (apIsInspectActor(P, o, name, pw))
            {
                if (auto bit = P.authByActor.find(name); bit != P.authByActor.end())
                {
                    P.authLive.erase(bit->second);
                    P.authByActor.erase(bit);
                }
                continue;
            }
            if (P.authClaimedActors.count(name))
            {
                if (!P.authParked.count(name))
                {
                    V3 q;
                    if (E().loc(o, q) && std::fabs(q.x) + std::fabs(q.y) >= 1000)
                    {
                        V3 orig = q;
                        if (!apRetireActor(P, name, o, parkOffset, &orig))
                            P.authParked[name] = AuthParked{o, orig};
                    }
                }
                continue;
            }
            if (P.authParked.count(name))
                continue;
            bool h = false;
            if (E().hidden(o, h) && h && F("artauthhid", 1) != 1)
                continue;
            V3 q;
            if (!E().loc(o, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
                continue;
            apFlushNearbyDrop(pw, now, ppv, hasPp, flushedDrop, o, q);
            if (dropHas(o) || dropSeen(o))
                continue;
            if (apDropPendingArtifact(o, q))
                continue;
            bool rev = !h;
            bool ar = false;
            if (E().artRevealed(o, ar))
                rev = ar;
            liveActors.insert(name);
            auto bit = P.authByActor.find(name);
            if (bit != P.authByActor.end())
            {
                auto ait = P.authLive.find(bit->second);
                if (ait != P.authLive.end())
                {
                    AuthArt &A = ait->second;
                    A.o = o;
                    // steady-state false->true wake-up from afar is a stale detect: keep hidden unless a player is near
                    if (A.weird)
                        rev = true;
                    else if (A.remoteDetRev)
                        rev = true;
                    else if (A.hidByUs)
                        rev = false; // we re-hid it: stay hidden until a detector comes back
                    else if (!A.revealed && rev && apMinPlayerDist(ppv, hasPp, q, now) > 1200.0)
                        rev = false;
                    // Remember a host-detector reveal so the unified re-hide also covers
                    // artifacts the host's own native detector popped out.
                    if (!A.revealed && rev && hasPp)
                    {
                        std::string hd;
                        if (E().detectorInHands(pw, hd) && dDist(ppv, q) <= apDetShowRad(P, hd))
                            A.detByHost = true;
                    }
                    A.revealed = rev;
                    A.t = now;
                    apAddHopPoint(A.hopPoints, q);
                    const double natMove = dDist(q, A.pos);
                    // A large native discontinuity is the engine's own hop; NOLA flee hops wait
                    // for it to settle instead of stacking on top of it.
                    if (natMove > 300.0)
                        A.natHopAt = now;
                    const pure::ArtMove mv = pure::artMoveOf(A.sid, natMove);
                    if (dDist(q, A.moveLogPos) > 15.0 && now - A.moveLogAt >= pure::artMoveLogGap(mv))
                    {
                        LOG(sf("items.art_auth_move hostKey=%s sid=%s from=%.0f,%.0f,%.0f to=%.0f,%.0f,%.0f",
                               A.hostKey.c_str(), A.sid.c_str(), A.moveLogPos.x, A.moveLogPos.y, A.moveLogPos.z, q.x,
                               q.y, q.z));
                        A.moveLogPos = q;
                        A.moveLogAt = now;
                    }
                    A.pos = q;
                    continue;
                }
            }
            std::string cls = E().cls(o);
            std::string sid = resolveArtSid(o, cls);
            if (sid.empty())
            {
                if (P.authSkippedActors.insert(name).second)
                    LOG(sf("items.art_auth_skip why=no_sid actor=%s cls=%s", lf_q(name).c_str(), lf_q(cls).c_str()));
                continue;
            }
            bool detReq = true;
            const bool weird = apIsWeirdSid(sid) || (E().artDetectorRequired(o, detReq) && !detReq);
            double minPlayerDist = apMinPlayerDist(ppv, hasPp, q, now);
            if (weird)
                rev = true;
            else if (rev && minPlayerDist > 600.0)
                rev = false;
            std::vector<V3> hops{q};
            for (Obj ao : E().all("Anomaly"))
            {
                V3 aq;
                if (VAL(ao) && E().loc(ao, aq) && dDist(aq, q) > 200.0 && dDist(aq, q) <= 1500.0)
                    apAddHopPoint(hops, aq);
            }
            for (const ApPlace &pl : P.places)
            {
                V3 pq{pl.x, pl.y, pl.z};
                if (dDist(pq, q) > 200.0 && dDist(pq, q) <= 1500.0)
                    apAddHopPoint(hops, pq);
            }
            std::string hk = std::to_string(++P.authSeq);
            uint32_t fhash = 2166136261u;
            for (unsigned char c : name)
            {
                fhash ^= c;
                fhash *= 16777619u;
            }
            for (unsigned char c : sid)
            {
                fhash ^= c;
                fhash *= 16777619u;
            }
            AuthArt A;
            A.hostKey = hk;
            A.actorName = name;
            A.o = o;
            A.sid = sid;
            A.cls = cls;
            A.pos = q;
            A.moveLogPos = q;
            A.t = now;
            A.revealed = rev;
            A.hopPoints = std::move(hops);
            A.fleeAt = -1e9;
            A.weird = weird;
            A.fleeLeft = weird ? 0 : (2 + (int)(fhash % 7u));
            P.authLive[hk] = std::move(A);
            P.authByActor[name] = hk;
            LOG(sf("items.art_auth_reg hostKey=%s sid=%s rev=%d pos=%.0f,%.0f,%.0f", hk.c_str(), sid.c_str(),
                   rev ? 1 : 0, q.x, q.y, q.z));
        }
        for (auto it = P.authParked.begin(); it != P.authParked.end();)
        {
            if (!allArtNames.count(it->first) || !VAL(it->second.o))
            {
                P.was.erase(it->first);
                it = P.authParked.erase(it);
                continue;
            }
            V3 q;
            if (E().loc(it->second.o, q) && apNeedsRepark(q, it->second.origPos, parkThresh))
            {
                E().setArtifactPhysics(it->second.o, false);
                E().setLoc(it->second.o, apParkPos(it->second.origPos, parkOffset));
            }
            ++it;
        }
        for (auto it = P.authByActor.begin(); it != P.authByActor.end();)
        {
            if (!liveActors.count(it->first))
            {
                std::string hk = it->second;
                auto lit = P.authLive.find(hk);
                if (lit != P.authLive.end())
                {
                    if (lit->second.sid == "AArtifactWeirdKettle")
                    {
                        long long kcnt = 0;
                        const bool hasK =
                            E().invReadable(pw) && E().count(pw, "AArtifactWeirdKettle", kcnt) && kcnt > 0;
                        const bool nearK = hasPp && dDist(ppv, lit->second.pos) <= F("artreach", 600);
                        if (hasK || nearK)
                            E().disableMistTeleport();
                    }
                    P.authWinners[hk] = AuthWinner{0, lit->second.sid, now};
                    P.authLive.erase(lit);
                }
                it = P.authByActor.erase(it);
            }
            else
                ++it;
        }
        // Client flee + remote_detector reveal + out-of-range re-hide parity on Host.
        for (auto &kv : P.authLive)
        {
            AuthArt &a = kv.second;
            if (!VAL(a.o))
                continue;
            if (a.revealed)
            {
                // Unified re-hide for both detector reveals. It used to run only for
                // client detector reveals (remoteDetRev), so a host-detector reveal stayed
                // visible forever once both players left the field (the native AArtifact never
                // re-hides by itself). Only artifacts a detector actually popped out are
                // re-hidden; a natively visible artifact is left alone.
                if (!a.weird && !a.hidByUs && (a.remoteDetRev || a.detByHost))
                {
                    bool keepVis = false;
                    std::string hDetSid;
                    if (hasPp && E().detectorInHands(pw, hDetSid) &&
                        dDist(ppv, a.pos) <= apDetShowRad(P, hDetSid) * 1.35)
                        keepVis = true;
                    for (int v = 0; !keepVis && v < E().views(); ++v)
                    {
                        double rx = 0, ry = 0, rz = 0, recv = -1;
                        if (!E().remoteV3(v, rx, ry, rz, recv) || recv < 0 || now - recv > 5.0)
                            continue;
                        std::string detSid;
                        if (E().remoteDetector(v, detSid) &&
                            dDist(V3{rx, ry, rz}, a.pos) <= apDetShowRad(P, detSid) * 1.35)
                            keepVis = true;
                    }
                    if (!keepVis)
                    {
                        E().setArtVisible(a.o, false);
                        E().setInteraction(a.o, false);
                        E().setArtifactPhysics(a.o, false);
                        a.revealed = false;
                        a.remoteDetRev = false;
                        a.detByHost = false;
                        a.hidByUs = true;
                        E().ioUrgent("ar");
                        LOG(sf("items.art_auth_hide hostKey=%s sid=%s why=out_of_range", a.hostKey.c_str(),
                               a.sid.c_str()));
                    }
                }
                continue;
            }
            auto revealArt = [&](int v) {
                a.revealed = true;
                a.remoteDetRev = true;
                a.detByHost = (v < 0);
                a.hidByUs = false;
                a.revAt = now;
                E().setArtVisible(a.o, true);
                E().setInteraction(a.o, true);
                E().setArtifactPhysics(a.o, true);
                E().ioUrgent("ar");
                LOG(sf("items.art_auth_reveal hostKey=%s sid=%s by=remote_detector view=%d", a.hostKey.c_str(),
                       a.sid.c_str(), v));
            };
            // A re-hidden artifact must come back for the host's own detector too.
            // Throttled: the native state can lag our reveal by a few ticks.
            if (a.hidByUs && hasPp && now - a.revAt >= 1.0)
            {
                std::string hDetSid;
                if (E().detectorInHands(pw, hDetSid) && dDist(ppv, a.pos) <= apDetShowRad(P, hDetSid))
                {
                    revealArt(-1);
                    continue;
                }
            }
            for (int v = 0; v < E().views(); ++v)
            {
                double rx = 0, ry = 0, rz = 0, recv = -1;
                if (!E().remoteV3(v, rx, ry, rz, recv) || recv < 0 || now - recv > 5.0)
                    continue;
                V3 cpos{rx, ry, rz};
                std::string detSid;
                const bool hasDet = E().remoteDetector(v, detSid);
                if (!hasDet)
                    continue;
                const double dist = dDist(cpos, a.pos);
                const double showRad = apDetShowRad(P, detSid);
                // The client reveals at showRad*1.25, so fleeing at the old 450 cm
                // floor teleported the artifact away before it was ever visible. This loop
                // only runs when !a.revealed, so gate flee strictly on dist <= showRad.
                // A native hop that just moved the artifact must settle first: fleeing on top of
                // it stacked two jumps and the client mirror snapped between them.
                if (!a.weird && a.fleeLeft > 0 && dist <= showRad && now - a.natHopAt >= 1.5)
                {
                    if (now - a.fleeAt >= 1.5)
                    {
                        V3 farthest = a.pos;
                        if (a.hopPoints.size() >= 2)
                        {
                            double bestClientDist = -1.0;
                            for (const V3 &hp : a.hopPoints)
                            {
                                double dc = dDist(hp, cpos);
                                if (dc > bestClientDist)
                                {
                                    bestClientDist = dc;
                                    farthest = hp;
                                }
                            }
                        }
                        else
                        {
                            const double dx = a.pos.x - cpos.x;
                            const double dy = a.pos.y - cpos.y;
                            const double len = std::hypot(dx, dy);
                            const double ux = len > 1.0 ? dx / len : 1.0;
                            const double uy = len > 1.0 ? dy / len : 0.0;
                            farthest = V3{a.pos.x + ux * 500.0, a.pos.y + uy * 500.0, a.pos.z};
                            apAddHopPoint(a.hopPoints, farthest);
                        }
                        if (dDist(farthest, a.pos) > 200.0)
                        {
                            // A 380 cm hop fits the client mirror's smooth-arc budget, so the
                            // client sees it arc away instead of snapping out of view.
                            V3 tgt = farthest;
                            const double hopDist = dDist(tgt, a.pos);
                            if (hopDist > 380.0)
                            {
                                const double k = 380.0 / hopDist;
                                tgt = V3{a.pos.x + (tgt.x - a.pos.x) * k, a.pos.y + (tgt.y - a.pos.y) * k,
                                         a.pos.z + (tgt.z - a.pos.z) * k};
                            }
                            E().setLoc(a.o, tgt);
                            a.pos = tgt;
                            a.fleeAt = now;
                            a.fleeLeft -= 1;
                            E().ioUrgent("ar");
                            LOG(sf("items.art_flee hostKey=%s sid=%s view=%d left=%d to=%.0f,%.0f,%.0f",
                                   a.hostKey.c_str(), a.sid.c_str(), v, a.fleeLeft, tgt.x, tgt.y, tgt.z));
                            break;
                        }
                        if (dist <= showRad)
                        {
                            revealArt(v);
                            break;
                        }
                    }
                }
                else if (dist <= showRad && (a.weird || a.fleeLeft <= 0))
                {
                    revealArt(v);
                    break;
                }
            }
        }
        return;
    }

    // Client path
    if (E().peerSilent())
    {
        apAuthClear(P, "peer_silent", true);
        return;
    }

    // 1. Targeted loser revokes from #AL:
    {
        std::string al;
        if (PART("AL", al) && !al.empty())
        {
            int me = E().myPid();
            for (const auto &ent : splitNE(al, '|'))
            {
                auto f = splitAll(ent, ';');
                double rseq = 0, rpid = -1;
                if (f.size() != 5 || !fullInt(f[0], rseq) || !fullInt(f[1], rpid))
                    continue;
                if ((int)rpid != me || f[3].empty() || !s2x_is::sidOk(f[4]))
                    continue;
                std::string rkey = std::to_string((long long)rseq) + ":" + f[3];
                if (P.authRevSeen.count(rkey))
                    continue;
                long long rm = 0;
                bool ok = E().removeItem(pw, f[4], 1, rm);
                if (ok)
                    P.authRevSeen[rkey] = now;
                LOG(sf("items.art_auth_revoke hostKey=%s sid=%s ok=%d rm=%lld", f[3].c_str(), f[4].c_str(), ok ? 1 : 0,
                       rm));
            }
        }
        for (auto it = P.authRevSeen.begin(); it != P.authRevSeen.end();)
            if (now - it->second > 60.0)
                it = P.authRevSeen.erase(it);
            else
                ++it;
    }

    // 2. Detect mirror pickups before applying #AR:
    for (auto it = P.authMirrors.begin(); it != P.authMirrors.end();)
    {
        AuthMirror &M = it->second;
        if (!M.o)
        {
            if (M.sid == "AArtifactWeirdBolt" && M.localObj)
            {
                V3 q;
                bool gone = !VAL(M.localObj) || (E().loc(M.localObj, q) && std::fabs(q.x) + std::fabs(q.y) < 1000);
                if (!gone)
                {
                    M.lastLocalPos = q;
                    M.hasLastLocalPos = true;
                    ++it;
                    continue;
                }
                M.localObj = 0;
                if (hasPp && M.hasLastLocalPos && dDist(ppv, M.lastLocalPos) <= F("artreach", 600))
                {
                    itemSendI("AA", M.hostKey, "AArtifactWeirdBolt", "1", true);
                    P.authClaimedKeys[M.hostKey] = now;
                    LOG(sf("items.art_auth_claim hostKey=%s sid=%s", M.hostKey.c_str(), M.sid.c_str()));
                    it = P.authMirrors.erase(it);
                    continue;
                }
            }
            ++it;
            continue;
        }
        V3 q;
        bool gone = !VAL(M.o) || (E().loc(M.o, q) && std::fabs(q.x) + std::fabs(q.y) < 1000);
        if (!gone)
        {
            ++it;
            continue;
        }
        P.authMirrorObjs.erase(M.o);
        M.o = 0;
        M.wait = false;
        if (hasPp && dDist(ppv, M.pos) <= F("artreach", 600))
        {
            itemSendI("AA", M.hostKey, M.sid, "1", true);
            P.authClaimedKeys[M.hostKey] = now;
            if (M.sid == "AArtifactWeirdKettle")
                E().disableMistTeleport();
            LOG(sf("items.art_auth_claim hostKey=%s sid=%s", M.hostKey.c_str(), M.sid.c_str()));
            it = P.authMirrors.erase(it);
            continue;
        }
        ++it;
    }
    for (auto it = P.authClaimedKeys.begin(); it != P.authClaimedKeys.end();)
        if (now - it->second > 30.0)
            it = P.authClaimedKeys.erase(it);
        else
            ++it;

    // 3. Reconcile #AR: snapshot from Host
    auto tryBindMirror = [&](AuthMirror &M) -> bool {
        const Drop &D = S().drop;
        auto bpIt = D.s2bp.find(M.sid);
        Obj found = 0;
        double bd = 0;
        bool foundBp = false;
        V3 bq{};
        for (Obj o : E().all("Artifact"))
        {
            if (!VAL(o) || dropHas(o) || dropSeen(o) || P.authMirrorObjs.count(o))
                continue;
            std::string nm = E().name(o);
            if (P.authParked.count(nm) || P.retiredMirrors.count(nm))
                continue;
            if (M.before.count(dKey(o)))
                continue;
            bool h = false;
            if (E().hidden(o, h) && h)
                continue;
            V3 q;
            if (!dFar(o, q))
                continue;
            double d = std::sqrt(sq(q.x - M.spawnPos.x) + sq(q.y - M.spawnPos.y));
            if (d > 250.0)
                continue;
            bool bpMatch = (bpIt != D.s2bp.end() && !bpIt->second.empty() && E().cls(o) == bpIt->second);
            if (found)
            {
                if (foundBp && !bpMatch)
                    continue;
                if (foundBp == bpMatch && d >= bd)
                    continue;
            }
            found = o;
            bd = d;
            foundBp = bpMatch;
            bq = q;
        }
        if (!found)
            return false;
        M.o = found;
        M.wait = false;
        M.before.clear();
        M.pos = bq;
        M.visPos = bq;
        M.hasVisPos = true;
        M.arcFrom = bq;
        M.arcTo = bq;
        M.arcLen = 0.0;
        M.arcT = 1.0;
        M.hopAnchor = bq;
        M.hasHopAnchor = true;
        M.clientDetRevealed = false;
        M.weird = M.weird || apIsWeirdSid(M.sid);
        M.revealed = M.weird || M.hostRev;
        P.authMirrorObjs.insert(found);
        apApplyMirrorStealth(P, M, pw, ppv, hasPp, true, now);
        LOG(sf("items.art_auth_bind hostKey=%s sid=%s actor=%s rev=%d dist_cm=%.0f", M.hostKey.c_str(), M.sid.c_str(),
               E().name(found).c_str(), M.revealed ? 1 : 0, bd));
        return true;
    };

    const bool frameActive = (P.lastFrameAt >= 0.0 && now - P.lastFrameAt < 0.5);
    std::string ar;
    if (PART("AR", ar))
    {
        struct SnapE
        {
            std::string sid;
            V3 pos;
            bool rev = true;
        };
        std::map<std::string, SnapE> snap;
        for (const auto &ent : splitNE(ar, '|'))
        {
            auto f = splitAll(ent, ';');
            double x = 0, y = 0, z = 0;
            if ((f.size() != 5 && f.size() != 6) || !allOf(f[0], isD) || !s2x_is::sidOk(f[1]) || !fullNum(f[2], x) ||
                !fullNum(f[3], y) || !fullNum(f[4], z))
                continue;
            bool rev = true;
            if (f.size() == 6)
            {
                if (f[5] == "0")
                    rev = false;
                else if (f[5] == "1")
                    rev = true;
                else
                    continue;
            }
            snap[f[0]] = SnapE{f[1], V3{x, y, z}, rev};
        }
        for (auto it = P.authMirrors.begin(); it != P.authMirrors.end();)
        {
            if (snap.count(it->first))
            {
                ++it;
                continue;
            }
            if (it->second.sid == "AArtifactWeirdKettle")
            {
                long long kcnt = 0;
                bool nearK = E().invReadable(pw) && E().count(pw, "AArtifactWeirdKettle", kcnt) && kcnt > 0;
                if (!nearK && hasPp && dDist(ppv, it->second.pos) <= 1200.0)
                    nearK = true;
                for (int v = 0; !nearK && v < E().views(); ++v)
                {
                    double rx = 0, ry = 0, rz = 0, recv = -1;
                    if (E().remoteV3(v, rx, ry, rz, recv) && recv >= 0 && now - recv <= 5.0 &&
                        dDist(V3{rx, ry, rz}, it->second.pos) <= 1200.0)
                        nearK = true;
                }
                if (nearK)
                    E().disableMistTeleport();
            }
            Obj mo = it->second.o;
            if (mo)
            {
                P.authMirrorObjs.erase(mo);
                if (VAL(mo))
                {
                    std::string nm = E().name(mo);
                    apRetireActor(P, nm, mo, parkOffset);
                    P.retiredMirrors.insert(nm);
                }
            }
            else if (it->second.sid == "AArtifactWeirdBolt" && it->second.localObj && VAL(it->second.localObj))
            {
                std::string nm = E().name(it->second.localObj);
                apRetireActor(P, nm, it->second.localObj, parkOffset);
                P.retiredMirrors.insert(nm);
            }
            it = P.authMirrors.erase(it);
        }
        for (const auto &kv : snap)
        {
            const std::string &hk = kv.first;
            const SnapE &se = kv.second;
            if (P.authClaimedKeys.count(hk))
                continue;
            auto mit = P.authMirrors.find(hk);
            if (mit == P.authMirrors.end())
            {
                AuthMirror m;
                m.hostKey = hk;
                m.sid = se.sid;
                m.pos = se.pos;
                m.spawnPos = se.pos;
                m.visPos = se.pos;
                m.hasVisPos = true;
                m.weird = apIsWeirdSid(se.sid);
                m.hostRev = se.rev || m.weird;
                m.revealed = m.hostRev;
                P.authMirrors[hk] = m;
            }
            else
            {
                AuthMirror &M = mit->second;
                M.weird = M.weird || apIsWeirdSid(M.sid);
                M.hostRev = se.rev || M.weird;
                if (M.o && VAL(M.o))
                {
                    if (frameActive)
                    {
                        M.pos = se.pos;
                        if (M.revealed && dDist(M.visPos, M.pos) <= 1.0)
                        {
                            V3 curQ;
                            if (E().loc(M.o, curQ) && dDist(curQ, M.pos) > 15.0)
                                E().setLoc(M.o, M.pos);
                        }
                    }
                    else if (dDist(se.pos, M.pos) > 15.0)
                    {
                        M.pos = se.pos;
                        M.visPos = se.pos;
                        M.hasVisPos = true;
                        E().setLoc(M.o, M.pos);
                    }
                    else
                    {
                        V3 curQ;
                        if (E().loc(M.o, curQ) && dDist(curQ, M.pos) > 15.0)
                            E().setLoc(M.o, M.pos);
                    }
                }
                else
                {
                    M.pos = se.pos;
                    M.visPos = se.pos;
                }
            }
        }
        const double spawnR = std::max(15000.0, detSuppressRad);
        for (auto &kv : P.authMirrors)
        {
            AuthMirror &M = kv.second;
            if (M.o || M.sid == "AArtifactWeirdBolt")
                continue;
            if (!M.wait)
            {
                if (!E().worldOpen() || !hasPp || dDist(M.pos, ppv) > spawnR)
                    continue;
                M.before.clear();
                for (Obj o : E().all("Artifact"))
                    if (VAL(o))
                        M.before.insert(dKey(o));
                if (E().spawnItem(M.sid, M.pos.x, M.pos.y, M.pos.z))
                {
                    M.spawnPos = M.pos;
                    M.wait = true;
                    M.spawnT = now;
                    tryBindMirror(M);
                }
            }
            else
            {
                if (!tryBindMirror(M) && now - M.spawnT > 5.0)
                    M.wait = false;
            }
        }
    }
    for (auto &kv : P.authMirrors)
    {
        AuthMirror &M = kv.second;
        if (!M.o || !VAL(M.o))
            continue;
        apApplyMirrorStealth(P, M, pw, ppv, hasPp, false, now);
        if (!M.revealed)
        {
            E().setArtVisible(M.o, false);
            E().setInteraction(M.o, false);
        }
    }

    // 4. Suppress non-mirror local native artifacts within detSuppressRad on Client
    std::set<std::string> liveNatives;
    bool flushedDrop = false;
    auto apIsWeirdBoltActor = [&](Obj ao) -> bool {
        std::string c = E().cls(ao);
        if (c == "BP_AArtifactBolt_C")
            return true;
        auto sbit = S().drop.s2bp.find("AArtifactWeirdBolt");
        return sbit != S().drop.s2bp.end() && !sbit->second.empty() && c == sbit->second;
    };
    for (Obj o : E().all("Artifact"))
    {
        if (!VAL(o))
            continue;
        if (P.authMirrorObjs.count(o))
            continue;
        std::string nm = E().name(o);
        if (P.retiredMirrors.count(nm) || S().drop.parked.count(nm))
            continue;
        if (apIsInspectActor(P, o, nm, pw))
        {
            if (auto pit = P.authParked.find(nm); pit != P.authParked.end())
            {
                V3 orig = pit->second.origPos;
                P.authParked.erase(pit);
                apUnparkActor(P, nm, o, orig);
            }
            continue;
        }
        V3 q;
        if (!E().loc(o, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
            continue;
        apFlushNearbyDrop(pw, now, ppv, hasPp, flushedDrop, o, q);
        if (dropHas(o) || dropSeen(o))
            continue;
        if (apDropPendingArtifact(o, q))
            continue;
        const std::string dk = dKey(o);
        bool mirPending = false;
        for (const auto &kv : P.authMirrors)
        {
            const AuthMirror &M = kv.second;
            if (M.wait && !M.o && !M.before.count(dk) && sq(q.x - M.spawnPos.x) + sq(q.y - M.spawnPos.y) <= sq(250.0))
            {
                mirPending = true;
                break;
            }
        }
        if (mirPending)
            continue;
        liveNatives.insert(nm);
        auto pit = P.authParked.find(nm);
        const V3 checkPos = (pit != P.authParked.end()) ? pit->second.origPos : q;
        const bool isWeirdBolt = apIsWeirdBoltActor(o);
        if (isWeirdBolt)
        {
            for (auto &mkv : P.authMirrors)
            {
                if (mkv.second.sid == "AArtifactWeirdBolt")
                {
                    mkv.second.localObj = o;
                    mkv.second.lastLocalPos = checkPos;
                    mkv.second.hasLastLocalPos = true;
                }
            }
        }
        bool inRad = !isWeirdBolt && hasPp && (sq(checkPos.x - ppv.x) + sq(checkPos.y - ppv.y) <= sq(detSuppressRad));
        if (inRad)
        {
            if (pit == P.authParked.end())
            {
                P.authParked[nm] = AuthParked{o, q};
                gHide(o);
                E().setArtifactPhysics(o, false);
                apSilence(P, nm, o, true);
                if (!E().setLoc(o, apParkPos(q, parkOffset)))
                    P.authParked.erase(nm);
            }
            else
            {
                pit->second.o = o;
                if (apNeedsRepark(q, pit->second.origPos, parkThresh))
                {
                    E().setArtifactPhysics(o, false);
                    E().setLoc(o, apParkPos(pit->second.origPos, parkOffset));
                }
            }
        }
        else if (pit != P.authParked.end())
        {
            V3 orig = pit->second.origPos;
            P.authParked.erase(pit);
            apUnparkActor(P, nm, o, orig);
        }
    }
    for (auto it = P.authParked.begin(); it != P.authParked.end();)
    {
        if (!liveNatives.count(it->first))
        {
            P.was.erase(it->first);
            it = P.authParked.erase(it);
        }
        else
            ++it;
    }
}

void apBeforeSave()
{
    if (!g_env || !g_st)
        return;
    Ap &P = g_st->ap;
    if (P.origPos.empty() && P.authParked.empty())
        return;
    int restored = 0;
    for (const auto &kv : P.origPos)
    {
        auto hit = P.hid.find(kv.first);
        if (hit == P.hid.end())
            continue;
        Obj o = hit->second;
        if (!VAL(o))
            continue;
        V3 q;
        if (E().loc(o, q) && dDist(q, kv.second) > 1.0)
        {
            if (E().setLoc(o, kv.second))
                ++restored;
        }
    }
    for (const auto &kv : P.authParked)
    {
        Obj o = kv.second.o;
        if (!VAL(o))
            continue;
        V3 q;
        if (E().loc(o, q) && dDist(q, kv.second.origPos) > 1.0)
        {
            if (E().setLoc(o, kv.second.origPos))
                ++restored;
        }
    }
    if (restored > 0)
        LOG(sf("items.art_before_save restored=%d", restored));
}

const std::map<std::string, EqRow> &eqTab()
{
    State &st = S();
    if (st.eqLoaded)
        return st.eq;
    st.eqLoaded = true;
    int nList = 0;
    std::string text;
    if (E().readText("s2u_equip.tsv", text))
        s2m_equip::parse(text, [&](s2m_equip::Row &&row) {
            EqRow r;
            r.kind = std::move(row.kind);
            r.ammo = std::move(row.ammo);
            if (row.max)
                r.max = static_cast<double>(*row.max);
            st.eq[std::move(row.sid)] = std::move(r);
            ++nList;
        });
    LOG(sf("items.equip_load ok=%d file=s2u_equip.tsv items=%d", st.eq.empty() ? 0 : 1, nList));
    if (st.eq.empty())
        LOGW("loot.cl_noequip ok=0 why=missing_or_empty file=s2u_equip.tsv");
    return st.eq;
}
Counts clHoldI(const Counts &want)
{
    if (FI("clammo", 0) != 1)
        return Counts();
    return clHold(want, eqTab(), true);
}
bool clVis(const std::string &str)
{
    if (str == "-")
        return false;
    if (FI("clammo", 0) != 1)
        return true;
    Counts want = clDec(str);
    Counts held = clHoldI(want);
    for (auto &kv : want)
        if (kv.second > g0(held, kv.first))
            return true;
    return false;
}

uint64_t fnv64(const std::string &s)
{
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s)
    {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h ? h : 1;
}
Obj clGet(Cl &C, double now, uint64_t ad, const std::string &nm);
void clPushDeadMarks(Cl &C)
{
    if (HOST())
        return;
    std::vector<DeadMark> marks;
    if (!C.silent)
    {
        const double now = NOW();
        for (const auto &kv : C.R)
        {
            const ClR &R = kv.second;
            if (!R.gone && R.str != "-" && clVis(R.str))
            {
                double mx = R.x, my = R.y, mz = R.z;
                int32_t luid = 0;
                auto bi = C.B.find(kv.first);
                if (bi != C.B.end() && bi->second.st == "live" && bi->second.ad)
                {
                    Obj o = clGet(C, now, bi->second.ad, bi->second.nm);
                    if (VAL(o))
                    {
                        V3 q;
                        if (E().loc(o, q) && std::fabs(q.x) + std::fabs(q.y) >= 100.0)
                        {
                            mx = q.x;
                            my = q.y;
                            mz = q.z;
                        }
                        if (auto g = E().guid(o); g && *g > 0 && *g <= 0x7fffffffLL)
                            luid = static_cast<int32_t>(*g);
                    }
                    if (luid == 0 && bi->second.uid && *bi->second.uid > 0 && *bi->second.uid <= 0x7fffffffLL)
                        luid = static_cast<int32_t>(*bi->second.uid);
                }
                if (luid == 0 && R.uid > 0 && R.uid <= 0x7fffffffLL)
                    luid = static_cast<int32_t>(R.uid);
                marks.push_back(DeadMark{fnv64(kv.first), mx, my, mz, luid});
            }
        }
    }
    E().setDeadMarkers(marks);
}
double clRange()
{
    double r = F("clr", 4000);
    return r == 2500.0 ? 4000.0 : r;
}

Cl &clSt()
{
    State &st = S();
    std::string wk = E().worldKey();
    if (st.cl && st.cl->wk != wk)
    {
        if (st.cl->B.size() + st.cl->K.size() > 0)
            LOG(sf("loot.cl_world_clear why=world_changed bodies=%d host_bodies=%d", (int)st.cl->B.size(),
                   (int)st.cl->K.size()));
        if (!st.cl->gcLast.empty() && st.cl->gcLast != "0")
            E().gcFeed(0, {});
        E().setDeadMarkers({});
        st.cl.reset();
    }
    if (!st.cl)
    {
        st.cl.emplace();
        Cl &C = *st.cl;
        C.wk = wk;
        C.nonce = lld((long long)std::floor(NOW() * 1000) % 1000000);
        C.s = ClStat();
        C.s.at = NOW();
    }
    return *st.cl;
}
void clCount(Obj o, bool quest, Counts &t, Counts &q)
{
    t.clear();
    q.clear();
    if (!VAL(o))
        return;
    if (!E().invReadable(o))
    {
        ++S().invGuard;
        return;
    }
    bool useQ = quest && qtOk();
    Counts raw;
    if (E().natItems(o, inv_where_id(InvWhere::Pawn), false, raw))
    {
        for (auto &kv : raw)
        {
            if (kv.second <= 0)
                continue;
            if (useQ && qs(kv.first))
                q[kv.first] = kv.second;
            else if (syncableSid(kv.first))
                t[kv.first] = kv.second;
            else if (useQ && qsh(kv.first))
                q[kv.first] = kv.second;
        }
        return;
    }
    for (auto &s : sids())
    {
        long long n = 0;
        if (E().count(o, s, n) && n > 0)
        {
            if (useQ && qs(s))
                q[s] = n;
            else
                t[s] = n;
        }
    }
    if (useQ)
        for (auto &s : S().qList)
        {
            if (t.count(s) || q.count(s))
                continue;
            long long n = 0;
            if (E().count(o, s, n) && n > 0)
                q[s] = n;
        }
}
const std::unordered_map<uint64_t, Obj> &clMap(Cl &C, double now)
{
    if (C.mapOk && C.mapAt == now)
        return C.map;
    C.map.clear();
    for (Obj o : E().all("Pawn"))
        if (VAL(o))
            C.map[E().addr(o)] = o;
    C.mapOk = true;
    C.mapAt = now;
    return C.map;
}
Obj clGet(Cl &C, double now, uint64_t ad, const std::string &nm)
{
    const auto &m = clMap(C, now);
    auto f = m.find(ad);
    if (f == m.end() || !VAL(f->second))
        return 0;
    return E().name(f->second) == nm ? f->second : 0;
}
void clInert(Obj o)
{
    E().setHidden(o, true);
    E().setCollision(o, false);
    E().setInteraction(o, false);
}
bool clOwn(Obj o)
{
    State &st = S();
    if (!st.cl || st.cl->own.empty())
        return false;
    if (!VAL(o))
        return false;
    auto f = st.cl->own.find(E().addr(o));
    return f != st.cl->own.end() && f->second == E().name(o);
}
bool clIs(Obj pw)
{
    if (F("cloot", 0) != 1 || !S().cl)
        return false;
    Obj a = interacted(pw);
    if (!a)
        return false;
    if (clOwn(a))
        return true;
    uint64_t ad = E().addr(a);
    for (auto &kv : S().cl->B)
        if (kv.second.nat && kv.second.ad == ad)
            return true;
    return false;
}
bool clMeshHide(const std::string &hid)
{
    if (F("clvis", 0) != 0)
        return false;
    if (!has(hid, "BP_AI_Human_"))
        return true;
    if (HOST())
        return true;
    if (E().natOn() && E().natDead(hid))
        return true;
    return F("clmir", 1) != 1;
}
void clClose(Obj lp, Cl &C, const std::string &hid, const char *why)
{
    if (!E().closeLoot(lp))
        E().closeLoot(E().controller());
    NOLA_CEN_EV("lootclose", why, hid);
    C.s.deny += 1;
    double now = NOW();
    if (now - C.denyLog > 2)
    {
        C.denyLog = now;
        LOGW("loot.cl_close why=" + lf_q(why) + " hid=" + hid);
    }
}
std::optional<uint64_t> clOpenAddr(Obj lp)
{
    if (invWidgetState() != 2)
        return std::nullopt;
    Obj a = interacted(lp);
    if (!a)
        return std::nullopt;
    return E().addr(a);
}
void clZFree(Cl &C, std::map<std::string, ClZ>::iterator it, double now)
{
    Obj o = clGet(C, now, it->second.ad, it->second.nm);
    if (o)
    {
        clInert(o);
        if (it->second.uid)
            E().destroyModel(*it->second.uid);
    }
    C.Z.erase(it);
}
void clZTick(Cl &C, double now)
{
    if (C.Z.empty())
        return;
    for (auto it = C.Z.begin(); it != C.Z.end();)
    {
        Obj o = clGet(C, now, it->second.ad, it->second.nm);
        if (!o)
        {
            it = C.Z.erase(it);
            continue;
        }
        bool vis = false;
        if (E().meshVisible(o, vis) && !vis)
            E().setMeshVisible(o, true);
        E().setInteraction(o, false);
        ++it;
    }
    long long cap = std::max(1LL, (long long)F("clkeepmax", 12));
    while ((long long)C.Z.size() > cap)
    {
        auto old = C.Z.begin();
        for (auto it = C.Z.begin(); it != C.Z.end(); ++it)
            if (it->second.at < old->second.at)
                old = it;
        clZFree(C, old, now);
    }
}
bool clKeep(Cl &C, const std::string &hid, ClB &B, Obj o, double now)
{
    if (HOST() || !B.uid || !o || F("clkeep", 1) != 1)
        return false;
    auto z = C.Z.find(hid);
    if (z != C.Z.end())
        clZFree(C, z, now);
    ClZ Z;
    Z.ad = B.ad;
    Z.nm = B.nm;
    Z.uid = B.uid;
    Z.at = now;
    C.Z[hid] = Z;
    E().setHidden(o, false);
    E().setCollision(o, false);
    E().setInteraction(o, false);
    E().setMeshVisible(o, true);
    return true;
}
void clDrop(Cl &C, const std::string &hid, double now, const char *why)
{
    auto f = C.B.find(hid);
    if (f == C.B.end())
        return;
    ClB &B = f->second;
    Obj o = clGet(C, now, B.ad, B.nm);
    if (B.nat)
    {
        if (o)
            E().setInteraction(o, false);
        E().natClOwn(B.ad, false);
        C.B.erase(f);
        C.s.drop += 1;
        if (FON("cllog"))
            LOG("loot.cl_drop why=" + lf_q(why) + " mode=native hid=" + hid);
        return;
    }
    if (o && std::string(why) == "empty" && clKeep(C, hid, B, o, now))
    {
        C.B.erase(f);
        C.s.drop += 1;
        if (FON("cllog"))
            LOG("loot.cl_drop why=empty mode=keep_inert hid=" + hid);
        return;
    }
    if (o)
    {
        clInert(o);
        if (B.uid)
            E().destroyModel(*B.uid);
    }
    C.B.erase(f);
    C.s.drop += 1;
    if (FON("cllog"))
        LOG("loot.cl_drop why=" + lf_q(why) + " mode=proxy hid=" + hid);
}
std::string addrKey(uint64_t ad, const std::string &nm, const char *sep)
{
    return sf("%llu", (unsigned long long)ad) + sep + nm;
}
bool clNatOn()
{
    return F("clnat", 1) == 1;
}
bool clGcOn()
{
    return F("clhostgc", 1) == 1;
}
Obj clAt(Cl &C, double now, uint64_t ad)
{
    if (!ad)
        return 0;
    const auto &m = clMap(C, now);
    auto f = m.find(ad);
    return f == m.end() || !VAL(f->second) ? 0 : f->second;
}
void clMark(Cl &C, const std::string &hid, Obj o, double now)
{
    if (!clGcOn() || !o)
        return;
    uint64_t ad = E().addr(o);
    auto f = C.M.find(hid);
    if (f != C.M.end() && f->second.ad == ad)
        return;
    ClM m;
    m.ad = ad;
    m.nm = E().name(o);
    m.at = now;
    C.M[hid] = m;
    long long cap = std::max(1LL, (long long)F("clgcmax", 32));
    while ((long long)C.M.size() > cap)
    {
        auto old = C.M.begin();
        for (auto it = C.M.begin(); it != C.M.end(); ++it)
            if (it->second.at < old->second.at)
                old = it;
        C.M.erase(old);
    }
}
Obj clNative(Cl &C, const std::string &hid, double now, bool &wait)
{
    wait = false;
    if (E().natOn())
    {
        int st = 0;
        Obj o = clAt(C, now, E().natBody(hid, st));
        if (o && st == 3 && !aliveOr(o, true))
            return o;
        if (o)
            wait = true;
    }
    if (C.tw)
    {
        auto f = C.tw->find(hid);
        if (f != C.tw->end())
        {
            Obj o = clAt(C, now, f->second);
            if (o && !aliveOr(o, true))
                return o;
        }
    }
    if (FON("clcopy") && !C.cp.count(hid))
        wait = true;
    auto R = C.R.find(hid);
    if (R == C.R.end() || now - R->second.first > F("clnatwait", 5))
        wait = false;
    return 0;
}
std::pair<long long, long long> clNatApply(Obj o, ClB &B, const std::string &str, bool all, bool &bad)
{
    Counts t, q;
    clCount(o, true, t, q);
    Counts have = clAdd(t, q), want = clDec(str);
    std::set<std::string> am;
    if (!all)
    {
        const auto &eq = eqTab();
        for (auto &kv : want)
        {
            auto e = eq.find(kv.first);
            if (e != eq.end() && e->second.ammo && e->second.max.value_or(0) > 0 && g0(have, kv.first) < kv.second)
                am.insert(*e->second.ammo);
        }
    }
    long long rm = 0, add = 0;
    for (auto &kv : have)
    {
        long long w = g0(want, kv.first);
        if (kv.second <= w)
            continue;
        long long r = 0;
        if (E().removeItem(o, kv.first, kv.second - w, r))
            rm += r;
        else
            bad = true;
    }
    if (bad)
        return {rm, add};
    for (auto &kv : want)
    {
        long long h = g0(have, kv.first);
        if (kv.second > h && !am.count(kv.first))
        {
            E().createItem(kv.first, *B.uid, kv.second - h);
            add += kv.second - h;
        }
    }
    return {rm, add};
}
bool clAdopt(Cl &C, const std::string &hid, const ClW &W, Obj o, double now)
{
    auto u = E().guid(o);
    if (!u)
        return false;
    ClB B;
    B.ad = E().addr(o);
    B.nm = E().name(o);
    B.uid = u;
    B.nat = true;
    B.st = "n1";
    B.wstr = W.str;
    B.ver = W.ver;
    B.at = now;
    E().setInteraction(o, false);
    E().natClOwn(B.ad, true);
    bool bad = false;
    auto r = clNatApply(o, B, W.str, false, bad);
    if (bad)
    {
        E().natClOwn(B.ad, false);
        C.natNo.insert(hid);
        LOGW("loot.cl_nat_bind ok=0 why=native_remove_unavail hid=" + hid + " actor=" + B.nm);
        return false;
    }
    C.B[hid] = B;
    C.tries.erase(hid);
    clMark(C, hid, o, now);
    C.s.nat += 1;
    C.s.rmv += r.first;
    if (FON("cllog"))
        LOG(sf("loot.cl_nat_bind ok=1 hid=%s uid=%s actor=%s rm=%lld add=%lld list=%s", hid.c_str(),
               uidStr(B.uid).c_str(), B.nm.c_str(), r.first, r.second, lf_q(W.str).c_str()));
    return true;
}
// When a corpse remake gap forced loot.cl onto a mode=proxy human stand-in, the
// entry stayed on that proxy forever even after the replacement native corpse appeared, so
// the real corpse was never lootable on the client. Poll for the native corpse and rebind.
bool clRebindNative(Cl &C, const std::string &hid, const ClW &W, double now)
{
    auto bf = C.B.find(hid);
    if (bf == C.B.end())
        return false;
    ClB &B = bf->second;
    if (B.nat || B.st != "live")
        return false;
    if (now - B.natAt < F("clnatpoll", 2.0))
        return false;
    B.natAt = now;
    // Never tear down the proxy corpse while the local player currently has its loot UI open.
    Obj lp = E().pawn();
    if (auto openAd = lp ? clOpenAddr(lp) : std::nullopt; openAd && *openAd == B.ad)
        return false;
    bool wait = false;
    Obj o = clNative(C, hid, now, wait);
    if (!o)
        return false;
    const uint64_t pAd = B.ad;
    const std::string pNm = B.nm;
    const std::optional<long long> pUid = B.uid;
    if (!clAdopt(C, hid, W, o, now))
        return false;
    // Only release the proxy after the native bind succeeded: a failed bind keeps it.
    Obj po = clGet(C, now, pAd, pNm);
    if (po)
        clInert(po);
    if (pUid)
        E().destroyModel(*pUid);
    if (FON("cllog"))
        LOG(sf("loot.cl_nat_rebind hid=%s proxy=%s actor=%s", hid.c_str(), po ? pNm.c_str() : "gone",
               C.B[hid].nm.c_str()));
    return true;
}
void clNatStep(Cl &C, const std::string &hid, ClB &B, double now)
{
    Obj o = clGet(C, now, B.ad, B.nm);
    if (!o)
    {
        E().natClOwn(B.ad, false);
        C.B.erase(hid);
        return;
    }
    E().setInteraction(o, false);
    if (now - B.at < 0.5)
        return;
    if (B.st == "n1")
    {
        bool bad = false;
        auto r = clNatApply(o, B, B.wstr, true, bad);
        C.s.rmv += r.first;
        B.st = "n2";
        B.at = now;
        return;
    }
    Counts t, q;
    clCount(o, true, t, q);
    B.gv = clAdd(t, q);
    B.hasGv = true;
    B.hstr = clEnc(B.gv);
    B.st = "live";
    C.s.live += 1;
    if (FON("cllog"))
        LOG(sf("loot.cl_ready mode=native hid=%s actor=%s partial=%d list=%s want=%s", hid.c_str(), B.nm.c_str(),
               B.hstr != B.wstr ? 1 : 0, lf_q(B.hstr).c_str(), lf_q(B.wstr).c_str()));
}
void clGone(Cl &C, const std::string &hid, double now)
{
    if (C.xdone.count(hid))
        return;
    C.xdone[hid] = now;
    std::set<uint64_t> done;
    int n = 0;
    auto kill = [&](Obj o) {
        if (!o)
            return;
        uint64_t ad = E().addr(o);
        if (done.count(ad))
            return;
        done.insert(ad);
        clInert(o);
        E().natClOwn(ad, false);
        auto u = E().guid(o);
        if (u)
            E().destroyModel(*u);
        ++n;
    };
    auto bf = C.B.find(hid);
    if (bf != C.B.end())
    {
        Obj o = clGet(C, now, bf->second.ad, bf->second.nm);
        if (bf->second.nat)
        {
            kill(o);
            C.B.erase(bf);
        }
        else
        {
            if (o)
            {
                done.insert(E().addr(o));
                ++n;
            }
            clDrop(C, hid, now, "host_removed");
        }
    }
    auto z = C.Z.find(hid);
    if (z != C.Z.end())
    {
        Obj o = clGet(C, now, z->second.ad, z->second.nm);
        if (o && !done.count(E().addr(o)))
        {
            done.insert(E().addr(o));
            ++n;
        }
        clZFree(C, z, now);
    }
    auto m = C.M.find(hid);
    if (m != C.M.end())
    {
        kill(clGet(C, now, m->second.ad, m->second.nm));
        C.M.erase(m);
    }
    if (E().natOn())
    {
        int st = 0;
        Obj o = clAt(C, now, E().natBody(hid, st));
        if (o && st == 3)
            kill(o);
    }
    if (C.tw)
    {
        auto f = C.tw->find(hid);
        if (f != C.tw->end())
        {
            Obj o = clAt(C, now, f->second);
            if (o && !aliveOr(o, true))
                kill(o);
            C.tw->erase(f);
        }
    }
    C.R.erase(hid);
    C.fail[hid] = now + 1e9;
    C.s.gone += 1;
    LOG(sf("loot.cl_gone hid=%s removed=%d", hid.c_str(), n));
}
void clGcFeed(Cl &C, double now)
{
    if (HOST() || !clGcOn())
    {
        if (C.gcLast != "0")
        {
            if (!C.gcLast.empty())
                E().gcFeed(0, {});
            C.gcLast = "0";
        }
        return;
    }
    for (auto &kv : C.R)
    {
        if (kv.second.gone)
            continue;
        bool wait = false;
        Obj o = clNative(C, kv.first, now, wait);
        if (o)
            clMark(C, kv.first, o, now);
    }
    for (auto &kv : C.B)
        if (kv.second.st == "live")
        {
            Obj o = clGet(C, now, kv.second.ad, kv.second.nm);
            if (o)
                clMark(C, kv.first, o, now);
        }
    std::vector<uint64_t> keep;
    for (auto it = C.M.begin(); it != C.M.end();)
    {
        if (!clGet(C, now, it->second.ad, it->second.nm))
        {
            it = C.M.erase(it);
            continue;
        }
        keep.push_back(it->second.ad);
        ++it;
    }
    if (E().natOn())
        E().natGcKeep(keep);
    std::sort(keep.begin(), keep.end());
    std::string k = "2";
    for (uint64_t a : keep)
        k += sf(",%llx", (unsigned long long)a);
    if (k == C.gcLast)
        return;
    C.gcLast = k;
    E().gcFeed(2, keep);
}
void clSpawn(Cl &C, const std::string &hid, ClW W, double now)
{
    V3 nc;
    if (E().natOn() && E().natCorpse(hid, nc))
    {
        W.x = nc.x;
        W.y = nc.y;
        W.z = nc.z;
    }
    auto zk = C.Z.find(hid);
    if (zk != C.Z.end())
        clZFree(C, zk, now);
    std::set<std::string> before;
    for (Obj o : E().all("BP_AI_Human_C"))
        if (VAL(o))
            before.insert(addrKey(E().addr(o), E().name(o), "|"));
    C.gap = now + 1.5;
    C.s.spawn += 1;
    std::string clsid = E().fstr("clsid", "Nola_LootBody");
    std::string err;
    bool spawned = E().spawnObj(clsid, W.x, W.y, W.z + 50, err);
    if (!spawned && clsid == "Nola_LootBody" && E().spawnObj("Nola_RemoteTarget", W.x, W.y, W.z + 50, err))
    {
        // schema-1 pak: the dedicated Nola_LootBody ObjPrototype does not exist yet.
        LOGW("loot.cl_spawn act=fallback from=Nola_LootBody to=Nola_RemoteTarget hid=" + hid);
        clsid = "Nola_RemoteTarget";
        spawned = true;
    }
    if (!spawned)
    {
        C.fail[hid] = now + 10;
        C.s.fail += 1;
        LOGE("loot.cl_spawn ok=0 sid=" + lf_q(clsid) + " hid=" + hid + " err=" + lf_q(err));
        return;
    }
    ClPend p;
    p.hid = hid;
    p.st = "ask";
    p.at = now;
    p.x = W.x;
    p.y = W.y;
    p.z = W.z;
    p.str = W.str;
    p.ver = W.ver;
    p.before = before;
    C.pend = p;
}
void clFillLog(Cl &C, const std::string &hid, ClB &B, ClPend &P)
{
    Counts want = clDec(P.str), over;
    for (auto &kv : B.gv)
        if (kv.second > g0(want, kv.first))
            over[kv.first] = kv.second - g0(want, kv.first);
    if (B.held.empty() && over.empty())
        return;
    C.s.hold += 1;
    if (FON("cllog"))
        LOG(sf("loot.cl_held hid=%s held=%s over=%s", hid.c_str(), lf_q(clEnc(B.held)).c_str(),
               lf_q(clEnc(over)).c_str()));
}
void clFill1(Cl &C, ClPend &P, ClB &B, double now)
{
    (void)C;
    Counts want = clDec(P.str);
    Counts held = clHoldI(want);
    const auto &eq = eqTab();
    std::set<std::string> am;
    for (auto &kv : want)
    {
        auto e = eq.find(kv.first);
        if (e != eq.end() && e->second.ammo && e->second.max.value_or(0) > 0 && kv.second > g0(held, kv.first))
            am.insert(*e->second.ammo);
    }
    for (auto &kv : want)
    {
        long long k = kv.second - g0(held, kv.first);
        if (k > 0 && !am.count(kv.first))
            E().createItem(kv.first, *B.uid, k);
    }
    P.want = want;
    P.am = am;
    B.held = held;
    P.st = am.empty() ? "fill" : "fill1";
    P.at = now;
}
void clFill2(Cl &C, ClPend &P, ClB &B, Obj o, double now)
{
    (void)C;
    if (now - P.at < 0.5)
        return;
    Counts t, q;
    clCount(o, HOST() || b164on(), t, q);
    Counts have = clAdd(t, q);
    for (auto &sid : P.am)
    {
        long long d = g0(P.want, sid) - g0(have, sid);
        if (d > 0)
            E().createItem(sid, *B.uid, d);
    }
    P.st = "fill";
    P.at = now;
}
void clStep(Cl &C, Obj lp, double now)
{
    (void)lp;
    ClPend &P = *C.pend;
    std::string hid = P.hid;
    if (P.st == "ask")
    {
        if (now - P.at > 6)
        {
            ClPend Pc = P;
            C.pend.reset();
            int nt = ++C.tries[hid];
            C.fail[hid] = nt >= 3 ? now + 1e9 : now + 10;
            C.s.fail += 1;
            LOGW(sf("loot.cl_spawn_timeout ok=0 hid=%s wait_s=6 tries=%d giveup=%d clsid=%s", hid.c_str(), nt,
                    nt >= 3 ? 1 : 0, lf_q(E().fstr("clsid", "Nola_LootBody")).c_str()));
            if (F("cllate", 1) == 1)
            {
                if (!C.late)
                    C.late.emplace();
                C.late->push_back(ClLate{hid, Pc.before, Pc.x, Pc.y, now + 60});
                if (C.late->size() > 4)
                    C.late->erase(C.late->begin());
            }
            return;
        }
        if (now < P.nx)
            return;
        P.nx = now + 0.5;
        Obj best = 0;
        std::optional<double> bd;
        Obj tp = E().targetPawn(), pp = E().puppetPawn();
        for (Obj o : E().all("BP_AI_Human_C"))
        {
            if (!VAL(o) || o == tp || o == pp)
                continue;
            if (P.before.count(addrKey(E().addr(o), E().name(o), "|")))
                continue;
            double mh = 0;
            if (!E().maxHp(o, mh) || mh < 4000 || mh > 6000)
                continue;
            V3 q;
            if (!E().loc(o, q))
                continue;
            double d = sq(q.x - P.x) + sq(q.y - P.y);
            if (d < sq(800) && (!bd || d < *bd))
            {
                best = o;
                bd = d;
            }
        }
        if (!best)
            return;
        ClB B;
        B.ad = E().addr(best);
        B.nm = E().name(best);
        B.st = "kill";
        B.wstr = P.str;
        B.ver = P.ver;
        B.uid = E().guid(best);
        C.own[B.ad] = B.nm;
        E().setHidden(best, true);
        E().setCollision(best, false);
        E().setInteraction(best, false);
        B.mh = clMeshHide(hid) || (b164on() && C.tw && C.tw->count(hid));
        if (B.mh)
            E().setMeshVisible(best, false);
        E().setLoc(best, V3{P.x, P.y, P.z});
        bool noUid = !B.uid;
        C.B[hid] = B;
        C.tries.erase(hid);
        if (noUid)
        {
            clDrop(C, hid, now, "no_uid");
            C.pend.reset();
            C.fail[hid] = now + 30;
            C.s.fail += 1;
            return;
        }
        E().killUid(*C.B[hid].uid);
        P.st = "kill";
        P.at = now;
        P.kills = 1;
        return;
    }
    auto bf = C.B.find(hid);
    Obj o = bf != C.B.end() ? clGet(C, now, bf->second.ad, bf->second.nm) : 0;
    if (!o)
    {
        C.pend.reset();
        if (bf != C.B.end())
        {
            if (!bf->second.nat && bf->second.uid)
                E().destroyModel(*bf->second.uid);
            C.own.erase(bf->second.ad);
            C.B.erase(bf);
        }
        C.fail[hid] = now + 10;
        C.s.fail += 1;
        LOGW("loot.cl_vanished ok=0 hid=" + hid);
        return;
    }
    ClB &B = bf->second;
    if (P.st == "kill")
    {
        bool alive = aliveOr(o, true);
        if (!alive)
        {
            E().setHidden(o, false);
            E().setCollision(o, true);
            if (FI("clammo", 0) >= 1)
            {
                clFill1(C, P, B, now);
                return;
            }
            for (auto &kv : clDec(P.str))
                E().createItem(kv.first, *B.uid, kv.second);
            P.st = "fill";
            P.at = now;
        }
        else if (now - P.at > 5)
        {
            clDrop(C, hid, now, "kill_timeout");
            C.pend.reset();
            C.fail[hid] = now + 30;
            C.s.fail += 1;
        }
        else if (now - P.at > 1.5 && P.kills == 1)
        {
            P.kills = 2;
            E().setUnkillable(*B.uid, false);
            E().killUid(*B.uid);
        }
    }
    else if (P.st == "fill1")
        clFill2(C, P, B, o, now);
    else if (P.st == "fill")
    {
        if (now - P.at < 0.5)
            return;
        Counts t, q;
        clCount(o, HOST() || b164on(), t, q);
        ClPend Pc = P;
        B.hstr = clEnc(clAdd(t, q));
        B.wstr = Pc.str;
        B.st = "live";
        C.pend.reset();
        B.gv = clAdd(t, q);
        B.hasGv = true;
        if (FI("clammo", 0) >= 1)
            clFillLog(C, hid, B, Pc);
        C.s.live += 1;
        if (!HOST() && b164on() && E().natOn() && has(hid, "BP_AI_Human_"))
        {
            uint64_t tw = 0;
            if (C.tw)
            {
                auto f = C.tw->find(hid);
                if (f != C.tw->end())
                    tw = f->second;
            }
            if (E().clSwap(hid, B.ad, tw))
            {
                B.sw = true;
                B.mh = false;
            }
        }
        if (FON("cllog"))
            LOG(sf("loot.cl_ready mode=proxy hid=%s uid=%s actor=%s partial=%d list=%s want=%s", hid.c_str(),
                   uidStr(B.uid).c_str(), B.nm.c_str(), B.hstr != Pc.str ? 1 : 0, lf_q(B.hstr).c_str(),
                   lf_q(Pc.str).c_str()));
    }
}
void clRecount(Cl &C, const std::string &hid, double now, const char *why)
{
    auto f = C.K.find(hid);
    if (f == C.K.end())
        return;
    ClE &E_ = f->second;
    Obj o = clGet(C, now, E_.ad, hid);
    if (!o)
        return;
    E_.rc = now;
    C.s.rc += 1;
    Counts t, q;
    clCount(o, true, t, q);
    std::string s = clEnc(t);
    if (s != E_.str || clEnc(q) != clEnc(E_.q))
    {
        E_.canon = t;
        E_.q = q;
        E_.str = s;
        E_.ver += 1;
        if (FON("cllog"))
            LOG(sf("loot.cl_recount why=%s hid=%s ver=%lld list=%s", lf_q(why).c_str(), hid.c_str(), E_.ver,
                   lf_q(s).c_str()));
    }
}
bool clTakeNat(Cl &C, const std::string &hid, ClE &E_, const std::string &list)
{
    double now = NOW();
    Obj o = clGet(C, now, E_.ad, hid);
    if (!o)
        return false;
    Counts t, q;
    clCount(o, true, t, q);
    Counts have = clAdd(t, q), want = clDec(list);
    long long rm = 0, add = 0;
    bool bad = false;
    for (auto &kv : have)
    {
        long long w = g0(want, kv.first);
        if (kv.second <= w)
            continue;
        long long r = 0;
        if (E().removeItem(o, kv.first, kv.second - w, r))
            rm += r;
        else
            bad = true;
    }
    if (bad)
    {
        LOGW("loot.cl_take_nat ok=0 why=native_remove_unavail hid=" + hid);
        return false;
    }
    auto u = E().guid(o);
    for (auto &kv : want)
    {
        long long h = g0(have, kv.first);
        if (kv.second > h && u)
        {
            E().createItem(kv.first, *u, kv.second - h);
            add += kv.second - h;
        }
    }
    clCount(o, true, t, q);
    E_.canon = t;
    E_.q = q;
    E_.str = clEnc(t);
    E_.ver += 1;
    E_.rc = now;
    C.s.tin += 1;
    C.s.hrm += rm;
    if (FON("cllog"))
        LOG(sf("loot.cl_take_nat ok=1 hid=%s rm=%lld add=%lld ver=%lld list=%s", hid.c_str(), rm, add, E_.ver,
               lf_q(clEnc(clAdd(t, q))).c_str()));
    return true;
}
void clTake(Cl &C, const std::string &hid, long long ver, const std::string &list)
{
    auto f = C.K.find(hid);
    if (f == C.K.end() || ver != f->second.ver)
    {
        C.s.trej += 1;
        LOGW(sf("loot.cl_take ok=0 why=%s hid=%s ver=%lld host_ver=%s", f == C.K.end() ? "no_body" : "ver_mismatch",
                hid.c_str(), ver, f != C.K.end() ? lld(f->second.ver).c_str() : "none"));
        return;
    }
    ClE &E_ = f->second;
    if (clNatOn() && !E_.sw && clTakeNat(C, hid, E_, list))
        return;
    E_.canon = clDec(list);
    E_.str = clEnc(E_.canon);
    E_.ver += 1;
    if (b164on())
    {
        E_.q.clear();
        for (auto it = E_.canon.begin(); it != E_.canon.end();)
        {
            if (qs(it->first))
            {
                E_.q[it->first] = it->second;
                it = E_.canon.erase(it);
            }
            else
                ++it;
        }
        E_.str = clEnc(E_.canon);
    }
    C.s.tin += 1;
    if (!E_.sw)
    {
        E_.sw = true;
        LOG("loot.cl_swap hid=" + hid + " act=proxy_fallback");
    }
    if (FON("cllog"))
        LOG(sf("loot.cl_take ok=1 hid=%s ver=%lld list=%s", hid.c_str(), E_.ver, lf_q(E_.str).c_str()));
}
void clClosed(Cl &C, double now, const std::string &hid, const std::string &kind)
{
    if (kind == "c")
    {
        clRecount(C, hid, now, "window_closed");
        return;
    }
    auto bf = C.B.find(hid);
    if (bf == C.B.end())
        return;
    ClB &B = bf->second;
    Obj o = clGet(C, now, B.ad, B.nm);
    if (!o)
        return;
    bool host = HOST();
    Counts t, q;
    clCount(o, host || b164on(), t, q);
    std::string s = clEnc(clAdd(t, q));
    if (s == B.hstr)
        return;
    B.hstr = s;
    if (host)
    {
        auto ef = C.K.find(hid);
        if (ef != C.K.end() && FI("clammo", 0) >= 1 && B.hasGv)
        {
            std::set<std::string> Q;
            for (auto &kv : ef->second.q)
                Q.insert(kv.first);
            auto r = clRest(B.gv, clAdd(ef->second.canon, ef->second.q), t, q, &Q);
            t = r.first;
            q = r.second;
            s = clEnc(clAdd(t, q));
        }
        if (ef != C.K.end())
        {
            ClE &E_ = ef->second;
            E_.canon = t;
            E_.q = q;
            E_.str = clEnc(t);
            E_.ver += 1;
            B.wstr = s;
            B.ver = E_.ver;
        }
        if (FON("cllog"))
            LOG(sf("loot.cl_host_take hid=%s ver=%s list=%s", hid.c_str(),
                   ef != C.K.end() ? lld(ef->second.ver).c_str() : "?", lf_q(s).c_str()));
    }
    else
    {
        if (FI("clammo", 0) >= 1 && B.hasGv)
        {
            auto r = clRest(B.gv, clDec(B.wstr), t, q, nullptr);
            s = clEnc(clAdd(r.first, r.second));
            B.wstr = s;
        }
        C.seq += 1;
        ClTk tk{C.nonce + "." + lld(C.seq), hid, s, B.ver, now};
        C.T.push_back(tk);
        B.ver += 1;
        C.s.take += 1;
        if (FON("cllog"))
            LOG(sf("loot.cl_client_take hid=%s id=%s ver=%lld list=%s", hid.c_str(), tk.id.c_str(), tk.ver,
                   lf_q(s).c_str()));
    }
}
bool clByClient(const Cl &C, const std::string &hid)
{
    if (!MC())
        return C.co && *C.co == hid;
    auto w = mcHolder(S().mc.co, hid);
    return w && *w != 0;
}
bool clByOther(const std::string &hid)
{
    if (!MC())
        return false;
    auto &m = S().mc.clh;
    auto f = m.find(hid);
    return f != m.end() && f->second != E().myPid();
}
void clLight(Cl &C, Obj lp, double now)
{
    bool host = HOST();
    bool mc = MC();
    if (host && mc)
    {
        std::vector<std::pair<int, std::string>> claims;
        if (C.open)
            claims.push_back({0, *C.open});
        for (int v = 0; v < E().views(); ++v)
        {
            int pid = E().viewPid(v);
            std::string co;
            PARTV("CO", co, v);
            if (b164on() && E().natOn())
            {
                double rx, ry, rr;
                bool hasR = E().remoteV(v, rx, ry, rr);
                co = E().lkHold(sf("rco%d", pid), co, hasR ? now - rr : 1e9, F("cllease", 3), F("clholdmax", 120));
            }
            if (!co.empty())
                claims.push_back({pid, co});
        }
        const std::vector<McHold> prevCo = S().mc.co;
        mcArb(S().mc.co, claims, false, "corpse");
        if (!sameHolds(prevCo, S().mc.co))
            E().ioUrgent("item_claim");
        C.co.reset();
    }
    else if (host)
    {
        std::string co;
        if (PART("CO", co))
            C.co = co;
        else
            C.co.reset();
        if (b164on() && E().natOn())
        {
            double rx, ry, rr;
            bool hasR = E().remote(rx, ry, rr);
            std::string h =
                E().lkHold("rco", C.co.value_or(""), hasR ? now - rr : 1e9, F("cllease", 3), F("clholdmax", 120));
            if (!h.empty())
                C.co = h;
            else
                C.co.reset();
        }
    }
    if (host)
    {
        std::vector<std::string> raws;
        std::string raw;
        if (mc)
        {
            for (int v = 0; v < E().views(); ++v)
                if (PARTV("CLT", raw, v) && !raw.empty())
                    raws.push_back(raw);
        }
        else if (PART("CLT", raw) && !raw.empty())
            raws.push_back(raw);
        for (auto &rw : raws)
            for (auto &ent : splitNE(rw, ';'))
            {
                auto f = splitAll(ent, ',');
                if (f.size() != 4)
                    continue;
                bool okId = !f[0].empty();
                for (char c : f[0])
                    if (!(isD(c) || c == '.'))
                        okId = false;
                if (!okId || !allOf(f[1], isW) || !allOf(f[2], isD) || !clList(f[3]))
                    continue;
                if (C.done.count(f[0]))
                    continue;
                C.done[f[0]] = now;
                clTake(C, f[1], (long long)numOr(f[2], 0), f[3]);
            }
    }
    else
    {
        std::string raw;
        if (mc)
        {
            std::map<std::string, int> &clh = S().mc.clh;
            clh.clear();
            if (PART("CLH", raw))
                for (auto &h : mcHoldIn(raw))
                    clh[h.key] = h.pid;
        }
        bool present = PART("CL", raw);
        C.silent = !present;
        if (present && (!C.raw || raw != *C.raw))
        {
            C.raw = raw;
            std::set<std::string> seen;
            for (auto &ent : splitNE(raw, ';'))
            {
                auto f = splitAll(ent, ',');
                if (f.size() != 8)
                    continue;
                double x, y, z;
                bool uidOk = !f[4].empty();
                {
                    size_t i = (f[4].size() && f[4][0] == '-') ? 1 : 0;
                    if (i >= f[4].size())
                        uidOk = false;
                    for (; i < f[4].size(); ++i)
                        if (!isD(f[4][i]))
                            uidOk = false;
                }
                if (!allOf(f[0], isW) || !fullNum(f[1], x) || !fullNum(f[2], y) || !fullNum(f[3], z) || !uidOk ||
                    !allOf(f[5], isD) || (f[6] != "0" && f[6] != "1") || !clList(f[7]))
                    continue;
                bool fresh = !C.R.count(f[0]);
                ClR &R = C.R[f[0]];
                if (fresh)
                    R.first = now;
                R.x = x;
                R.y = y;
                R.z = z;
                R.uid = (long long)numOr(f[4], 0);
                R.ver = (long long)numOr(f[5], 0);
                R.o = f[6] == "1";
                R.str = f[7].empty() ? std::string("-") : f[7];
                R.gone.reset();
                seen.insert(f[0]);
            }
            for (auto &kv : C.R)
                if (!kv.second.gone && !seen.count(kv.first))
                    kv.second.gone = now;
        }
        std::string xr;
        if (clGcOn() && PART("CLX", xr) && !xr.empty())
            for (auto &h : splitNE(xr, ';'))
                if (allOf(h, isW))
                    clGone(C, h, now);
        for (auto it = C.xdone.begin(); it != C.xdone.end();)
            if (now - it->second > 120)
                it = C.xdone.erase(it);
            else
                ++it;
        double cg = F("clgone", 4);
        for (auto it = C.R.begin(); it != C.R.end();)
            if (it->second.gone && now - *it->second.gone > cg)
                it = C.R.erase(it);
            else
                ++it;
        std::vector<ClTk> keep;
        for (auto &tk : C.T)
        {
            auto R = C.R.find(tk.hid);
            if (R != C.R.end() && R->second.ver > tk.ver)
            {
            }
            else if (R == C.R.end() || now - tk.at > 20)
                LOGW("loot.cl_take_timeout ok=0 why=no_host_ack id=" + tk.id + " hid=" + tk.hid);
            else
                keep.push_back(tk);
        }
        C.T = keep;
        clPushDeadMarks(C);
    }
    auto ad = clOpenAddr(lp);
    std::optional<std::string> hid, kind;
    if (ad)
    {
        for (auto &kv : C.B)
            if (kv.second.ad == *ad && kv.second.st == "live")
            {
                hid = kv.first;
                kind = std::string("b");
            }
        if (!hid && host)
            for (auto &kv : C.K)
                if (kv.second.ad == *ad)
                {
                    hid = kv.first;
                    kind = std::string("c");
                }
    }
    const std::optional<std::string> prevOpen = C.open;
    if (C.open && (!hid || *C.open != *hid))
    {
        auto bf = C.B.find(*C.open);
        if (bf != C.B.end())
            bf->second.open = false;
        C.cnt = ClCnt{*C.open, C.openK.value_or(""), now + 0.3};
        C.open.reset();
        C.openK.reset();
    }
    if (hid && (!C.open || *C.open != *hid))
    {
        bool other = (host && clByClient(C, *hid));
        if (!host)
        {
            auto R = C.R.find(*hid);
            other = (R != C.R.end() && R->second.o) || clByOther(*hid);
        }
        if (other)
        {
            clClose(lp, C, *hid, "peer_open");
            notifyLootLocked(now);
        }
        else
        {
            C.open = hid;
            C.openK = kind;
            if (*kind == "b")
                C.B[*hid].open = true;
        }
    }
    else if (hid && !host && C.R.count(*hid) && (C.R[*hid].o || clByOther(*hid)))
    {
        clClose(lp, C, *hid, C.R[*hid].o ? "host_wins_open" : "other_peer_open");
        notifyLootLocked(now);
        auto bf = C.B.find(*hid);
        if (bf != C.B.end())
            bf->second.open = false;
        C.cnt = ClCnt{*hid, kind.value_or(""), now + 0.3};
        C.open.reset();
        C.openK.reset();
    }
    if (C.open != prevOpen)
        E().ioUrgent("item_claim");
    if (C.cnt && now >= C.cnt->at)
    {
        ClCnt c = *C.cnt;
        C.cnt.reset();
        clClosed(C, now, c.hid, c.kind);
    }
    if (C.pend)
        clStep(C, lp, now);
}
bool clNatEmpty(Cl &C, const std::string &hk, Obj o, const std::string &hid)
{
    Counts c;
    bool ok = E().natItems(o, inv_where_id(InvWhere::Pawn), false, c);
    if (ok && c.empty())
        return true;
    if (C.left.size() > 512)
        C.left.erase(C.left.begin());
    if (C.left.insert(hk).second)
        LOG(sf("loot.cl_not_empty where=%s nat=%d hid=%s rem=%s", inv_where_name(InvWhere::Pawn), ok ? 1 : 0,
               hid.c_str(), ok ? lf_q(clEnc(c)).c_str() : "unreadable"));
    return false;
}
void clHostScan(Cl &C, Obj lp, double now)
{
    double rx = 0, ry = 0, rr = -1e9;
    bool hasR = E().remote(rx, ry, rr);
    bool rok = hasR && (now - rr) < 15;
    std::vector<std::pair<double, double>> rps;
    bool mc = MC();
    if (mc)
    {
        for (int v = 0; v < E().views(); ++v)
        {
            double vx, vy, vr;
            if (E().remoteV(v, vx, vy, vr) && now - vr < 15)
                rps.push_back({vx, vy});
        }
        rok = !rps.empty();
    }
    double send = F("clsend", 4000), send2 = sq(send);
    std::set<std::string> seen, dseen;
    int nNew = 0;
    bool gc = clGcOn();
    if (clNatOn() && b164on() && E().natOn())
        E().lkOff(0, 0, F("cllease", 3));
    for (Obj o : E().all("Pawn"))
    {
        if (!VAL(o) || o == lp)
            continue;
        bool alive = aliveOr(o, true);
        if (alive || E().isOwnBody(o))
            continue;
        std::string full = E().full(o);
        if (has(full, "Stalker2Character"))
            continue;
        V3 q;
        if (!E().loc(o, q))
        {
            dseen.insert(E().name(o));
            continue;
        }
        if (std::fabs(q.x) < 100 && std::fabs(q.y) < 100)
            continue;
        std::string hid = E().name(o);
        dseen.insert(hid);
        uint64_t ad = E().addr(o);
        auto f = C.K.find(hid);
        if (f != C.K.end() && f->second.ad != ad)
        {
            C.K.erase(f);
            f = C.K.end();
        }
        double d2 = rok ? sq(q.x - rx) + sq(q.y - ry) : 1e18;
        if (mc)
        {
            d2 = 1e18;
            for (auto &p : rps)
                d2 = std::min(d2, sq(q.x - p.first) + sq(q.y - p.second));
        }
        if (f == C.K.end())
        {
            if (d2 > send2 || nNew >= 2)
                continue;
            std::string lk = addrKey(ad, hid, ":");
            auto lb = C.lsb.find(lk);
            if (lb == C.lsb.end())
                lb = C.lsb
                         .emplace(
                             lk,
                             has(full, "BP_AI_Human_C") &&
                                 lsBody(sf("BP_AI_Human_C@%.0f,%.0f,%.0f", q.x / 10, q.y / 10, q.z / 10)).has_value())
                         .first;
            if (lb->second)
                continue;
            ClE e;
            e.ad = ad;
            e.uid = E().npcUid(ad, hid).value_or(0);
            e.ver = 1;
            clCount(o, true, e.canon, e.q);
            e.str = clEnc(e.canon);
            e.rc = now;
            f = C.K.emplace(hid, e).first;
            nNew += 1;
            C.s.rc += 1;
            if (FON("cllog") && e.str != "-")
                LOG(sf("loot.cl_list hid=%s uid=%lld list=%s", hid.c_str(), e.uid, lf_q(e.str).c_str()));
        }
        ClE &E_ = f->second;
        E_.x = q.x;
        E_.y = q.y;
        E_.z = q.z;
        E_.d2 = d2;
        E_.hasD2 = true;
        seen.insert(hid);
        if (gc)
            C.L[hid] = ad;
        std::string hk = addrKey(ad, hid, ":");
        bool nonEmpty = clEnc(clAdd(E_.canon, E_.q)) != "-";
        if (nonEmpty)
            C.had.insert(hk);
        bool emptied = !nonEmpty && F("clnoint", 1) == 1 && C.had.count(hk) > 0 && clNatEmpty(C, hk, o, hid);
        if (C.had.size() > 512)
            C.had.erase(C.had.begin());
        if (E_.sw || clByClient(C, hid))
        {
            E().setInteraction(o, false);
            E_.off = true;
            if (b164on() && E().natOn())
                E().lkOff(ad, 1, F("cllease", 3));
        }
        else if (emptied)
        {
            E().setInteraction(o, false);
            E_.off = true;
        }
        else if (E_.off)
        {
            E().setInteraction(o, true);
            E_.off = false;
        }
    }
    for (auto it = C.K.begin(); it != C.K.end();)
    {
        if (!seen.count(it->first) || (!it->second.sw && it->second.d2 > sq(2 * send)))
            it = C.K.erase(it);
        else
            ++it;
    }
    if (gc)
    {
        for (auto it = C.L.begin(); it != C.L.end();)
        {
            if (dseen.count(it->first))
            {
                ++it;
                continue;
            }
            Obj o = clGet(C, now, it->second, it->first);
            if (!o || !aliveOr(o, false))
            {
                C.X[it->first] = now;
                if (FON("cllog"))
                    LOG("loot.cl_host_gone act=emit_clx hid=" + it->first);
            }
            it = C.L.erase(it);
        }
        while (C.L.size() > 256)
            C.L.erase(C.L.begin());
        for (auto it = C.X.begin(); it != C.X.end();)
            if (now - it->second > 20)
                it = C.X.erase(it);
            else
                ++it;
    }
    std::optional<std::string> best;
    double bt = 0;
    double clrc = F("clrc", 5);
    for (auto &kv : C.K)
    {
        const ClE &e = kv.second;
        if (!e.sw && e.d2 <= send2 && (!C.open || *C.open != kv.first) && now - e.rc >= clrc && (!best || e.rc < bt))
        {
            best = kv.first;
            bt = e.rc;
        }
    }
    if (!clNatOn() && b164on() && E().natOn())
        E().lkOff(0, 0, F("cllease", 3));
    if (best)
        clRecount(C, *best, now, "periodic");
}
std::map<std::string, ClW> clWant(Cl &C)
{
    std::map<std::string, ClW> w;
    if (HOST())
    {
        for (auto &kv : C.K)
            if (kv.second.sw)
                w[kv.first] = ClW{kv.second.x,   kv.second.y,
                                  kv.second.z,   clEnc(clAdd(kv.second.canon, kv.second.q)),
                                  kv.second.ver, clByClient(C, kv.first)};
    }
    else
    {
        std::set<std::string> tk;
        for (auto &t : C.T)
            tk.insert(t.hid);
        for (auto &kv : C.R)
        {
            const ClR &R = kv.second;
            w[kv.first] = ClW{
                R.x,   R.y,   R.z,
                R.str, R.ver, R.o || C.silent || R.gone.has_value() || tk.count(kv.first) != 0 || clByOther(kv.first)};
        }
    }
    return w;
}
void clBodies(Cl &C, Obj lp, double now)
{
    auto w = clWant(C);
    V3 me;
    E().loc(lp, me);
    auto d2 = [&](const ClW &W) { return sq(W.x - me.x) + sq(W.y - me.y); };
    std::vector<std::string> keys;
    for (auto &kv : C.B)
        keys.push_back(kv.first);
    for (auto &hid : keys)
    {
        auto bf = C.B.find(hid);
        if (bf != C.B.end() && bf->second.nat && bf->second.st != "live")
        {
            clNatStep(C, hid, bf->second, now);
            continue;
        }
        if (bf == C.B.end() || bf->second.st != "live")
            continue;
        ClB &B = bf->second;
        auto wf = w.find(hid);
        const ClW *W = wf == w.end() ? nullptr : &wf->second;
        const char *why = nullptr;
        if (!W)
            why = "off_list";
        else if (W->str == "-" || !clVis(W->str))
            why = "empty";
        else if (d2(*W) > sq(clRange() + 1500))
            why = "far";
        else if (W->str != B.wstr && W->str != B.hstr && !W->block)
            why = "list_changed";
        if (why && B.nat && (!C.open || *C.open != hid) &&
            (std::string(why) == "empty" || std::string(why) == "list_changed"))
        {
            Obj o = clGet(C, now, B.ad, B.nm);
            if (!o)
            {
                E().natClOwn(B.ad, false);
                C.B.erase(hid);
                continue;
            }
            E().setInteraction(o, false);
            if (std::string(why) == "empty")
            {
                if (W->str == "-" && B.hstr != "-")
                {
                    bool bad = false;
                    auto r = clNatApply(o, B, "-", true, bad);
                    C.s.rmv += r.first;
                    Counts t, q;
                    clCount(o, true, t, q);
                    B.hstr = clEnc(clAdd(t, q));
                    B.wstr = "-";
                    B.ver = std::max(B.ver, W->ver);
                    if (FON("cllog"))
                        LOG("loot.cl_nat_empty hid=" + hid);
                }
                continue;
            }
            bool bad = false;
            B.wstr = W->str;
            B.ver = W->ver;
            B.st = "n1";
            B.at = now;
            auto r = clNatApply(o, B, W->str, false, bad);
            C.s.rmv += r.first;
            if (FON("cllog"))
                LOG(sf("loot.cl_nat_sync hid=%s rm=%lld add=%lld list=%s", hid.c_str(), r.first, r.second,
                       lf_q(W->str).c_str()));
            continue;
        }
        if (why && (!C.open || *C.open != hid))
            clDrop(C, hid, now, why);
        else
        {
            if (W && W->str == B.hstr)
            {
                B.wstr = W->str;
                B.ver = std::max(B.ver, W->ver);
            }
            Obj o = clGet(C, now, B.ad, B.nm);
            if (!o)
                C.B.erase(hid);
            else
            {
                bool on = W && !W->block && W->str != "-" && (W->str == B.wstr || W->str == B.hstr);
                if (B.nat && on && B.st == "live")
                    E().setInteractionDeadBody(o, true);
                else
                    E().setInteraction(o, on);
                if (!HOST() && on && B.nat && !B.hstr.empty() && (!C.open || *C.open != hid) &&
                    (!C.cnt || C.cnt->hid != hid) && d2(*W) <= sq(F("clpollr", 600)) &&
                    now - B.rcAt >= F("clpolls", 1.0) && E().invReadable(o))
                {
                    B.rcAt = now;
                    Counts ct, cq;
                    clCount(o, true, ct, cq);
                    std::string cur = clEnc(clAdd(ct, cq));
                    if (cur != B.hstr)
                    {
                        if (FON("cllog"))
                            LOG(sf("loot.cl_passive_take hid=%s from=%s to=%s", hid.c_str(), lf_q(B.hstr).c_str(),
                                   lf_q(cur).c_str()));
                        clClosed(C, now, hid, "b");
                    }
                }
                if (!B.nat)
                {
                    bool hide = clMeshHide(hid);
                    bool vis = false;
                    bool vok = E().meshVisible(o, vis);
                    B.mh = hide;
                    if (vok && vis == hide)
                        E().setMeshVisible(o, !hide);
                }
            }
        }
    }
    bool gate = (!FON("bodysafe") || E().worldOpen()) && !E().bodySpawning();
    if (!gate)
        return;
    int nb = 0;
    for (auto &kv : C.B)
        if (!kv.second.nat)
            ++nb;
    bool canSpawn = !C.pend && now >= C.gap && (double)nb < F("clmax", 6);
    bool nat = !HOST() && clNatOn();
    if (!canSpawn && !nat)
        return;
    if (nat)
    {
        // Hand a proxy-mode corpse back to the replacement native corpse once it
        // exists. Capped like new adopts so a full scene cannot burst.
        int rebinds = 0;
        for (auto &kv : C.B)
        {
            if (rebinds >= 2)
                break;
            ClB &B = kv.second;
            if (B.nat || B.st != "live" || !B.uid || C.natNo.count(kv.first))
                continue;
            auto wf = w.find(kv.first);
            if (wf == w.end() || wf->second.block || wf->second.str == "-" || !clVis(wf->second.str))
                continue;
            if (clRebindNative(C, kv.first, wf->second, now))
                ++rebinds;
        }
    }
    std::vector<std::pair<double, std::string>> cand;
    double clr2 = sq(clRange());
    for (auto &kv : w)
    {
        const ClW &W = kv.second;
        auto fl = C.fail.find(kv.first);
        if (!C.B.count(kv.first) && W.str != "-" && !W.block && clVis(W.str) &&
            now >= (fl == C.fail.end() ? 0 : fl->second))
        {
            double d = d2(W);
            if (d < clr2)
                cand.push_back({d, kv.first});
        }
    }
    std::stable_sort(cand.begin(), cand.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    int adopted = 0;
    for (auto &c : cand)
    {
        const std::string &hid = c.second;
        if (nat && !C.natNo.count(hid))
        {
            if (adopted >= 2)
                continue;
            bool wait = false;
            Obj o = clNative(C, hid, now, wait);
            if (o && clAdopt(C, hid, w[hid], o, now))
            {
                ++adopted;
                continue;
            }
            if (wait)
                continue;
        }
        if (canSpawn)
        {
            clSpawn(C, hid, w[hid], now);
            return;
        }
    }
}
void clCopy(Cl &C, Obj lp, double now)
{
    std::vector<std::string> todo, tw0;
    for (auto &kv : C.R)
    {
        const ClR &R = kv.second;
        if (R.uid > 0 && !C.cp.count(kv.first) && !R.gone && todo.size() < 2)
            todo.push_back(kv.first);
        if (R.uid == 0 && !C.cp.count(kv.first) && !R.gone && tw0.size() < 2 && b164on())
            tw0.push_back(kv.first);
    }
    if (todo.empty() && tw0.empty())
        return;
    int calls = 0;
    std::vector<Obj> live, dead;
    bool nat = clNatOn();
    for (Obj o : E().all("Pawn"))
    {
        if (!VAL(o) || o == lp || E().isOwnBody(o))
            continue;
        bool al;
        if (!E().alive(o, al))
            continue;
        if (!al)
        {
            if ((!tw0.empty() || (nat && !todo.empty())) && !has(E().full(o), "Stalker2Character"))
                dead.push_back(o);
            continue;
        }
        live.push_back(o);
    }
    if (!C.tw)
        C.tw.emplace();
    for (auto &hid : tw0)
    {
        ClR &R = C.R[hid];
        Obj hit = 0;
        for (Obj o : dead)
        {
            if (hit)
                break;
            V3 q;
            if (E().loc(o, q) && sq(q.x - R.x) + sq(q.y - R.y) <= sq(150) && std::fabs(q.z - R.z) <= 250)
                hit = o;
        }
        R.twTry += 1;
        if (hit)
        {
            (*C.tw)[hid] = E().addr(hit);
            E().setInteraction(hit, false);
            C.cp[hid] = "twin";
            C.s.copy += 1;
            LOG("loot.cl_twin hid=" + hid + " actor=" + E().name(hit));
        }
        else if (R.twTry >= 3)
            C.cp[hid] = "none";
    }
    for (auto &hid : todo)
    {
        ClR &R = C.R[hid];
        Obj hit = 0;
        if (nat)
        {
            for (Obj o : dead)
            {
                if (hit)
                    break;
                V3 q;
                if (!E().loc(o, q) || sq(q.x - R.x) + sq(q.y - R.y) > sq(5000))
                    continue;
                uint64_t ad = E().addr(o);
                std::optional<long long> u = E().npcUid(ad, E().name(o));
                if ((!u || *u == 0) && calls < 12)
                {
                    calls += 1;
                    auto g = E().guid(o);
                    if (g)
                        u = g;
                }
                if (u && *u == R.uid)
                    hit = o;
            }
            if (hit)
            {
                (*C.tw)[hid] = E().addr(hit);
                E().setInteraction(hit, false);
                C.cp[hid] = "twin";
                C.s.copy += 1;
                LOG(sf("loot.cl_local_bind hid=%s uid=%lld actor=%s", hid.c_str(), R.uid, E().name(hit).c_str()));
                continue;
            }
        }
        for (Obj o : live)
        {
            if (hit)
                break;
            V3 q;
            if (!E().loc(o, q))
                continue;
            if (sq(q.x - R.x) + sq(q.y - R.y) > sq(5000))
                continue;
            uint64_t ad = E().addr(o);
            std::optional<long long> u = E().npcUid(ad, E().name(o));
            if ((!u || *u == 0) && calls < 12)
            {
                calls += 1;
                auto g = E().guid(o);
                if (g)
                    u = g;
            }
            if (u && *u == R.uid)
                hit = o;
        }
        R.cpTry += 1;
        if (hit)
        {
            bool story = E().storyNpc(hit);
            if (!story)
                E().killUid(R.uid);
            int nst = 0;
            uint64_t nb = nat && E().natOn() ? E().natBody(hid, nst) : 0;
            if (story || !b164on() || (nb && nb != E().addr(hit)))
                clInert(hit);
            else
            {
                (*C.tw)[hid] = E().addr(hit);
                E().setInteraction(hit, false);
            }
            C.cp[hid] = story ? "story" : "killed";
            C.s.copy += 1;
            LOG(sf("loot.cl_local_inert hid=%s uid=%lld story=%d", hid.c_str(), R.uid, story ? 1 : 0));
        }
        else if (R.cpTry >= 3)
            C.cp[hid] = "none";
    }
}
bool clGuard(Cl &C, uint64_t ad)
{
    for (auto &kv : C.B)
        if (kv.second.nat && kv.second.ad == ad)
            return true;
    for (auto &kv : C.M)
        if (kv.second.ad == ad && !C.own.count(ad))
            return true;
    if (C.tw)
        for (auto &kv : *C.tw)
            if (kv.second == ad)
                return true;
    return false;
}
void clSweep(Cl &C)
{
    long long n = 0;
    long long k = 0;
    Obj tp = E().targetPawn();
    for (Obj o : E().all("BP_AI_Human_C"))
    {
        if (!VAL(o) || o == tp)
            continue;
        bool al;
        if (!E().alive(o, al) || al)
            continue;
        double mh = 0;
        if (!E().maxHp(o, mh) || std::fabs(mh - 5000) > 0.5)
            continue;
        uint64_t ad = E().addr(o);
        std::string nm = E().name(o);
        auto f = C.own.find(ad);
        if (f != C.own.end() && f->second == nm)
            continue;
        if (clGuard(C, ad))
            continue;
        clInert(o);
        C.own[ad] = nm;
        ++n;
        if (F("clsweepdel", 1) == 1)
        {
            auto u = E().guid(o);
            if (u && E().destroyModel(*u))
                ++k;
        }
    }
    C.s.inert += n;
    if (n > 0 && F("clsweepdel", 1) == 1)
        LOG(sf("loot.cl_sweep inert=%lld destroyed=%lld", n, k));
    else if (n > 0)
        LOG(sf("loot.cl_sweep inert=%lld destroyed=0", n));
}
void clLate(Cl &C, double now)
{
    auto &L = *C.late;
    for (size_t i = L.size(); i-- > 0;)
        if (now > L[i].to)
            L.erase(L.begin() + (long)i);
    if (L.empty())
    {
        C.late.reset();
        return;
    }
    if (E().bodySpawning())
        return;
    long long n = 0;
    Obj tp = E().targetPawn(), pp = E().puppetPawn();
    for (Obj o : E().all("BP_AI_Human_C"))
    {
        if (!VAL(o) || o == tp || o == pp)
            continue;
        uint64_t ad = E().addr(o);
        std::string nm = E().name(o);
        auto f = C.own.find(ad);
        if (f != C.own.end() && f->second == nm)
            continue;
        if (clGuard(C, ad))
            continue;
        double mh = 0;
        if (!E().maxHp(o, mh) || mh < 4000 || mh > 6000)
            continue;
        std::string k = addrKey(ad, nm, "|");
        V3 q;
        if (!E().loc(o, q))
            continue;
        for (auto &e : L)
        {
            if (!e.before.count(k) && sq(q.x - e.x) + sq(q.y - e.y) < sq(800))
            {
                clInert(o);
                C.own[ad] = nm;
                ++n;
                auto u = E().guid(o);
                if (u)
                    E().destroyModel(*u);
                LOG(sf("loot.cl_late_inert hid=%s actor=%s maxhp=%s", e.hid.c_str(), nm.c_str(), luaF(mh).c_str()));
                break;
            }
        }
    }
    C.s.inert += n;
}
void clHeavy(Cl &C, Obj lp, double now)
{
    if (HOST())
        clHostScan(C, lp, now);
    else if (FON("clcopy"))
        clCopy(C, lp, now);
    clBodies(C, lp, now);
    clZTick(C, now);
    clGcFeed(C, now);
    if (!HOST() && b164on() && E().natOn())
        E().clSwapTick();
    for (auto it = C.done.begin(); it != C.done.end();)
        if (now - it->second > 120)
            it = C.done.erase(it);
        else
            ++it;
    if (C.late && !C.pend)
        clLate(C, now);
    if (!C.pend && (!FON("bodysafe") || E().worldOpen()) && C.swN < 2)
    {
        if (!C.swAt)
            C.swAt = now + 5;
        if (now >= *C.swAt)
        {
            clSweep(C);
            C.swN += 1;
            C.swAt = now + 30;
        }
    }
}
void clOff(Cl &C)
{
    double now = NOW();
    std::vector<std::string> keys;
    for (auto &kv : C.B)
        keys.push_back(kv.first);
    for (auto &h : keys)
        clDrop(C, h, now, "cloot_off");
    while (!C.Z.empty())
        clZFree(C, C.Z.begin(), now);
    for (auto &kv : C.K)
        if (kv.second.off)
        {
            Obj o = clGet(C, now, kv.second.ad, kv.first);
            if (o)
                E().setInteraction(o, true);
        }
    if (!C.gcLast.empty() && C.gcLast != "0")
        E().gcFeed(0, {});
    E().setDeadMarkers({});
    C.map.clear();
    C.mapOk = false;
    S().cl.reset();
    LOG("loot.cl_off act=dropped");
}
void clStats(Cl &C, double now)
{
    ClStat &s = C.s;
    if (FON("cllog") &&
        (s.spawn + s.drop + s.take + s.tin + s.trej + s.deny + s.copy + s.inert + s.fail > 0 || !C.B.empty()))
        LOG(sf("loot.cl_stat10 role=%s entries=%d bodies=%d spawn=%lld live=%lld drop=%lld fail=%lld take=%lld "
               "tin=%lld trej=%lld rc=%lld deny=%lld copy=%lld inert=%lld dur_ms=%.1f",
               ROLE(), (int)(HOST() ? C.K.size() : C.R.size()), (int)C.B.size(), s.spawn, s.live, s.drop, s.fail,
               s.take, s.tin, s.trej, s.rc, s.deny, s.copy, s.inert, s.ms) +
            (s.nat + s.rmv + s.gone + s.hrm > 0 || !C.M.empty() || !C.X.empty()
                 ? sf(" nat=%lld rm=%lld hrm=%lld gone=%lld kept=%d clx=%d gc=%s", s.nat, s.rmv, s.hrm, s.gone,
                      (int)C.M.size(), (int)C.X.size(), lf_q(E().gcStat()).c_str())
                 : std::string()));
    C.s = ClStat();
    C.s.at = now;
}
void clTick()
{
    State &st = S();
    if (F("cloot", 0) != 1)
    {
        if (st.cl)
        {
            try
            {
                clOff(*st.cl);
            }
            catch (const std::exception &)
            {
            }
            st.cl.reset();
        }
        return;
    }
    Obj lp = E().pawn();
    if (!VAL(lp))
        return;
    Cl &C = clSt();
    double now = NOW();
    if (now < C.lt)
        return;
    C.lt = now + 0.2;
    bool ok = true;
    std::string err;
    try
    {
        clLight(C, lp, now);
    }
    catch (const std::exception &e)
    {
        ok = false;
        err = e.what();
    }
    if (ok && now >= C.ht)
    {
        C.ht = now + 1;
        try
        {
            clHeavy(C, lp, now);
        }
        catch (const std::exception &e)
        {
            ok = false;
            err = e.what();
        }
    }
    C.map.clear();
    C.mapOk = false;
    if (!ok)
    {
        C.err += 1;
        if (C.err <= 5)
            LOGE("loot.cl_err ok=0 act=tick err=" + lf_q(err));
    }
    C.s.ms += (NOW() - now) * 1000;
    if (now - C.s.at >= 10)
        clStats(C, now);
}
std::string clOutI()
{
    State &st = S();
    if (F("cloot", 0) != 1 || !st.cl)
        return "";
    Cl &C = *st.cl;
    double send2 = sq(F("clsend", 4000));
    if (HOST())
    {
        std::vector<std::pair<std::string, const ClE *>> l;
        for (auto &kv : C.K)
            if (kv.second.hasD2 && kv.second.d2 <= send2)
                l.push_back({kv.first, &kv.second});
        std::stable_sort(l.begin(), l.end(), [](const auto &a, const auto &b) { return a.second->d2 < b.second->d2; });
        bool hk = !b164on() || !E().natOn() ||
                  !E().lkHold("lopen", C.open.value_or(""), 0, F("cllease", 3), F("clholdmax", 120)).empty();
        std::vector<std::string> t;
        for (size_t i = 0; i < std::min<size_t>(l.size(), 12); ++i)
        {
            const std::string &hid = l[i].first;
            const ClE &e = *l[i].second;
            int o = (C.open && *C.open == hid && hk) ? 1 : 0;
            std::string list = b164on() ? clEnc(clAdd(e.canon, e.q)) : e.str;
            t.push_back(
                sf("%s,%.0f,%.0f,%.0f,%lld,%lld,%d,%s", hid.c_str(), e.x, e.y, e.z, e.uid, e.ver, o, list.c_str()));
        }
        std::string x;
        if (clGcOn() && !C.X.empty())
        {
            std::vector<std::string> xs;
            for (auto &kv : C.X)
                xs.push_back(kv.first);
            x = "#CLX:" + join(xs, ";");
        }
        return "#CL:" + join(t, ";") + x;
    }
    std::string s;
    if (C.open && C.openK && *C.openK == "b")
        s = "#CO:" + *C.open;
    if (!C.T.empty())
    {
        std::vector<std::string> t;
        for (auto &tk : C.T)
            t.push_back(sf("%s,%s,%lld,%s", tk.id.c_str(), tk.hid.c_str(), tk.ver, tk.str.c_str()));
        s += "#CLT:" + join(t, ";");
    }
    return s;
}

struct T100Sec
{
    double sum = 0;
    double max = 0;
    uint64_t n = 0;
};
std::unordered_map<std::string, T100Sec> g_t100;
double g_t100At = 0;

void t100_record(const char *name, double us)
{
    T100Sec &s = g_t100[name];
    s.sum += us;
    s.max = std::max(s.max, us);
    ++s.n;
}

void t100_flush(double now)
{
    if (g_t100.empty())
        return;
    std::vector<std::string> parts;
    for (auto &kv : g_t100)
    {
        const T100Sec &s = kv.second;
        if (!s.n)
            continue;
        parts.push_back(sf("%s:%.3f/%.3f/%llu", kv.first.c_str(), (s.sum / (double)s.n) / 1000.0, s.max / 1000.0,
                           (unsigned long long)s.n));
    }
    std::sort(parts.begin(), parts.end());
    std::string d = "items.perf60 window_s=60 steps_ms=" + lf_q(join(parts, ","));
    nola::diag::note("perf|items|t100", "window", now, [d] { return d; });
    g_t100.clear();
    g_t100At = now;
}

template <class Fn> void guarded(const char *name, int &errs, Fn fn)
{
    if (!nola::diag::enabled())
    {
        try
        {
            fn();
        }
        catch (const std::exception &e)
        {
            errs += 1;
            if (errs <= 5)
                LOGE(sf("items.tick_err ok=0 step=%s err=%s", name, lf_q(e.what()).c_str()));
        }
        return;
    }

    auto t0 = std::chrono::steady_clock::now();
    try
    {
        fn();
    }
    catch (const std::exception &e)
    {
        errs += 1;
        if (errs <= 5)
            LOGE(sf("items.tick_err ok=0 step=%s err=%s", name, lf_q(e.what()).c_str()));
    }
    auto us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    t100_record(name, us);
    double now = NOW();
    if (!g_t100At)
        g_t100At = now;
    if (now - g_t100At >= 60)
        t100_flush(now);
}
std::string cuKey;

bool qlHead(const std::string &t, long long &num, size_t &at)
{
    if (t.size() < 3 || t.compare(0, 2, "QL") != 0)
        return false;
    size_t i = 2;
    while (i < t.size() && t[i] >= '0' && t[i] <= '9')
        ++i;
    if (i == 2 || i >= t.size() || t[i] != '~')
        return false;
    int64_t v = 0;
    if (!nola::parse_i64(std::string_view(t).substr(2, i - 2), v))
        return false;
    num = v;
    at = i + 1;
    return true;
}
long long qlNum(const std::string &t)
{
    long long v = 0;
    size_t at = 0;
    if (!qlHead(t, v, at))
        throw std::runtime_error("attempt to compare nil with number");
    return v;
}
std::string qlBody(const std::string &t)
{
    long long v = 0;
    size_t at = 0;
    return qlHead(t, v, at) ? t.substr(at) : t;
}
bool digitsAt(const std::string &s, size_t &j)
{
    size_t s0 = j;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9')
        ++j;
    return j > s0;
}

void catchupInI()
{
    if (F("qsync", 0) != 1 || !(!HOST() || F("qtest", 0) == 1) || !E().lookOn())
        return;
    s2m_save::QState *Qp = E().cuQ();
    if (!Qp)
        return;
    s2m_save::QState &Q = *Qp;
    std::string sg;
    if (!PART("S", sg))
        return;
    if (Q.cuStale && sg == *Q.cuStale && NOW() < Q.cuStaleAt + 3)
        return;
    size_t j0 = 0;
    if (!digitsAt(sg, j0) || j0 >= sg.size() || sg[j0] != ',' || j0 + 1 >= sg.size())
        return;
    std::string n = sg.substr(0, j0), hs = sg.substr(j0 + 1);
    long long cutRows = 0;
    {
        size_t lc = hs.rfind(',');
        if (lc != std::string::npos)
        {
            size_t jc = lc + 1;
            int64_t v = 0;
            if (digitsAt(hs, jc) && jc == hs.size() && jc > lc + 1 &&
                nola::parse_i64(std::string_view(hs).substr(lc + 1), v))
                cutRows = v;
            hs.resize(lc);
        }
    }
    std::string pid = E().peerId();
    std::string key = (pid.empty() ? std::string("?") : pid) + "/" + n;
    if (Q.cuDone && cuKey == key)
        return;
    if (Q.rbWait && !E().cuRbReady())
        return;
    if (Q.csWait)
        return;
    std::vector<std::string> texts;
    int missing = 0;
    for (auto &hsh : splitNE(hs, '.'))
    {
        std::string t;
        if (E().lookGet(hsh, t))
            texts.push_back(t);
        else
            missing += 1;
    }
    if (missing > 0)
        return;
    if (texts.size() > 1)
        for (auto &t : texts)
            (void)qlNum(t);
    std::stable_sort(texts.begin(), texts.end(),
                     [](const std::string &x, const std::string &y) { return qlNum(x) < qlNum(y); });
    int okN = 0, skip = 0, had = 0;
    std::map<std::string, int> *app = E().cuApplied();
    if (!app)
        return;
    std::map<std::string, int> &ap = *app;
    std::map<std::string, int> seen;
    bool rolled = false, stale = false;
    if (F("csave", 0) == 1)
    {
        long long have = 0, nlog = 0;
        for (auto &kv : ap)
            have += kv.second;
        for (auto &t : texts)
            nlog += (long long)splitNE(qlBody(t), ';').size();
        std::string B;
        std::optional<std::string> cid;
        std::optional<long long> bn;
        if (PART("B", B))
        {
            size_t j = 0;
            if (digitsAt(B, j) && j < B.size() && B[j] == ',')
            {
                size_t s1 = ++j;
                if (digitsAt(B, j))
                {
                    int64_t v = 0;
                    if (nola::parse_i64(std::string_view(B).substr(s1, j - s1), v))
                        bn = v;
                    if (j < B.size() && B[j] == ',')
                    {
                        size_t s2 = ++j;
                        while (j < B.size() && (std::isalnum((unsigned char)B[j]) != 0))
                            ++j;
                        if (j > s2)
                            cid = B.substr(s2, j - s2);
                    }
                }
            }
        }
        if (bn && nlog < *bn)
        {
            stale = true;
            LOG(sf("items.catchup_old log_ev=%lld host_ev=%lld", nlog, *bn));
        }
        else if (cid && Q.apCid && *cid != *Q.apCid && have > 0)
        {
            LOGW(sf("items.csave_reset why=campaign_mismatch from_cid=%s to_cid=%s", Q.apCid->c_str(), cid->c_str()));
            ap.clear();
            Q.csAhead.reset();
        }
        else if (have > nlog + cutRows && (Q.csRb || (cid && Q.apCid && *cid == *Q.apCid)))
            rolled = true;
        else if (have > nlog + cutRows)
        {
            LOGW(sf("items.csave_reset why=other_campaign have=%lld host_ev=%lld", have, nlog));
            ap.clear();
            Q.csAhead.reset();
        }
        if (cid)
            Q.apCid = cid;
    }
    for (auto &t : texts)
    {
        for (auto &e : splitNE(qlBody(t), ';'))
        {
            int sc = ++seen[e];
            auto f = ap.find(e);
            int have = f == ap.end() ? 0 : f->second;
            if (F("qonce", 0) == 1 && sc <= have)
                had += 1;
            else
            {
                int r = E().cuApply(e);
                if (r == 1)
                    okN += 1;
                else
                    skip += 1;
                ap[e] = std::max(have, sc);
                Q.csDirty = true;
                Q.csAt = NOW();
            }
        }
    }
    if (rolled)
    {
        int na = 0;
        for (auto it = ap.begin(); it != ap.end();)
        {
            auto sv = seen.find(it->first);
            int sn = sv == seen.end() ? 0 : sv->second;
            int d = it->second - sn;
            if (d > 0)
            {
                if (!Q.csAhead)
                    Q.csAhead.emplace();
                (*Q.csAhead)[it->first] = d;
                na += d;
                if (sv == seen.end())
                {
                    it = ap.erase(it);
                    continue;
                }
                it->second = sn;
            }
            ++it;
        }
        Q.csDirty = true;
        LOGW("items.csave_ahead why=host_rolled_back ahead=" + std::to_string(na));
    }
    if (!stale)
    {
        Q.csRb = false;
        Q.apFresh = false;
    }
    Q.cuDone = true;
    cuKey = key;
    Q.rx += okN + skip + had;
    LOG(sf("items.catchup_apply applied=%d skip=%d had=%d host_ev=%s", okN, skip, had, n.c_str()));
    if (Q.rbWait)
        E().cuRbDone("catchup_replayed");
}
#include "s2m_items_qg.inc"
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
} // namespace

void bind(Env *env)
{
    g_env = env;
}
Env *env()
{
    return g_env;
}
void reset()
{
    delete g_st;
    g_st = nullptr;
    g_t100.clear();
    g_t100At = 0;
}
void *swapState(void *st)
{
    State *o = g_st;
    g_st = static_cast<State *>(st);
    return o;
}

void roleChanged()
{
    if (!g_env || !g_st)
        return;
    State &st = S();
    Taken &T = st.tk;
    T.loaded = false;
    T.set.clear();
    T.list.clear();
    ++T.gen;
    T.mineLoaded = false;
    T.mine.clear();
    T.cid.reset();
    st.loot = Loot{};
    st.tList.clear();
    st.tOut.reset();
    st.ls.canon.clear();
    st.ls.mine.clear();
    st.ls.cb.clear();
    st.ls.done.clear();
    st.ls.rc.clear();
    st.ls.emp.clear();
    st.ls.nog.clear();
    st.ls.ix = 0;
    st.ls.crd.reset();
    st.ls.worldEpoch = 0;
    st.mc = Mc{};
    st.lock = Lock{};
    st.it.list.clear();
    st.it.seen.clear();
    st.it.pruneAt.reset();
    st.it.run.clear();
    gClear();
    dropClear("role_changed");
    if (st.cl)
        clOff(*st.cl);
    E().setDeadMarkers({});
    st.qg.loaded = false;
    st.qg.mine.clear();
    st.qg.pAddr.reset();
    qgReset("role_changed");
    LOG(sf("items.taken_role act=reload role=%s", ROLE()));
    if (F("rolereset", 1) != 1)
        return;
    struct RoleState
    {
        const char *name;
        void (*reset)(State &);
    };
    static const RoleState kRoleState[] = {
        {"stash", [](State &s) { s.ss = Ss{}; }},
        {"art2",
         [](State &s) {
             if (s.ap.init)
                 apModeSwitch(s.ap, 0);
             s.ap = Ap{};
         }},
        {"ptake", [](State &s) { s.pt = Pt{}; }},
    };
    std::string names;
    for (const RoleState &r : kRoleState)
    {
        r.reset(S());
        names += std::string(names.empty() ? "" : ",") + r.name;
    }
    LOG(sf("items.role_reload act=reset role=%s subs=%s", ROLE(), names.c_str()));
}

void campaignRotated()
{
    if (!g_env || !HOST())
        return;
    {
        auto gt = E().gameSecs();
        nola::diag::note("A6|campaign", "rotated", NOW(), [&] {
            return "stash.campaign_clear act=rotated ops=" + std::to_string(S().ss.hist.size()) +
                   " gt_s=" + (gt ? std::to_string((long long)*gt) : std::string("nil"));
        });
    }
    tkReset("host_new_campaign");
}

void onPeer()
{
    if (!g_env)
        return;
    State &st = S();
    bool silent = E().peerSilent();
    if (silent && !st.peerWasSilent)
        st.lock.denied.reset();
    bool becameSilent = silent && !st.peerWasSilent;
    st.peerWasSilent = silent;
    int n = E().peerSessions();
    if (st.peerSessions < 0)
        st.peerSessions = n;
    else if (n != st.peerSessions)
    {
        st.peerSessions = n;
        if (HOST() && n > 0)
        {
            st.loot.xFastUntil = NOW() + 5.0;
            st.loot.xWinAt = -1e9;
        }
        st.it.seen.clear();
        st.it.pruneAt.reset();
        st.ss.seen.clear();
        st.ss.pruneAt.reset();
        st.lock.denied.reset();
        Drop &D = st.drop;
        D.cl.clear();
        D.rseen.clear();
        D.useen.clear();
        D.fail.clear();
        D.frameIdrRaw.clear();
        D.frameIdmRaw.clear();
        if (!HOST())
        {
            D.snap = false;
            D.ents.clear();
            D.takes.clear();
            D.snapEpoch.clear();
            D.snapSeen = -1;
            D.lastBody.clear();
            D.lastRaw.clear();
        }
        if (st.ap.init)
            apAuthClear(st.ap, "peer_changed", !HOST());
    }
    if (!HOST() && becameSilent)
    {
        // A stale host registry must not keep hiding or respawning local items.
        // A fresh #IDS re-enables reconciliation.
        st.drop.snap = false;
        st.drop.lastRaw.clear();
        st.drop.cl.clear();
        E().setDeadMarkers({});
        if (st.ap.init)
            apAuthClear(st.ap, "peer_silent", true);
    }
}

void tick100()
{
    if (!g_env)
        return;
    State &st = S();
    onPeer();
    guarded("inspectActor", st.b6err, [&] {
        Obj pw = E().pawn();
        V3 ppv;
        bool hasPp = VAL(pw) && E().loc(pw, ppv);
        apUpdateInspectActor(st.ap, pw, ppv, hasPp, NOW());
    });
    guarded("invUiTick", st.b6err, [] { invUiTick(); });
    if (E().cuOn())
        guarded("catchupIn", st.b6err, [] { catchupInI(); });
    guarded("itIn", st.b6err, [] { itIn(); });
    guarded("ssTick", st.b6err, [] { ssTick(); });
    guarded("dropTick", st.drop.err, [] { dropTick(); });
    guarded("artTick", st.b6err, [&] {
        int mode = (int)F("artsync", 0);
        if (mode != 2 && mode != 3 && !st.ap.init)
            return;
        Ap &P = apInit();
        if (mode != P.lastMode)
            apModeSwitch(P, mode);
        if (mode == 2)
            apTick();
        else if (mode == 3)
            apHostAuthTick();
    });
    guarded("itRun", st.b6err, [] { itRun(); });
    int dummy = 99;
    bool mc = MC();
    guarded("busyClaimTick", st.b6err, [] { busyClaimTick(); });
    if (mc && HOST())
        guarded("mcKTick", st.b6err, [] { mcKTick(); });
    guarded("lockTick", dummy, [] { lockTick(); });
    guarded("busyApplyTick", st.b6err, [] { busyApplyTick(); });
    guarded("lootTick", st.lootErr, [] { lootTick(); });
    guarded("groundTick", st.gErr, [] { groundTick(); });
    if (mc)
        guarded("mcGroundTick", st.gErr, [] { mcGroundTick(); });
    else if (!st.mc.goff.empty() || !st.mc.kh.empty() || !st.mc.gh.empty() || !st.mc.co.empty())
    {
        mcGoffClear("no_mc_hub");
        st.mc.kh.clear();
        st.mc.gh.clear();
        st.mc.co.clear();
        st.mc.clh.clear();
        st.mc.gc.reset();
    }
    guarded("ptakeTick", st.c22err, [] { ptakeTick(); });
    guarded("lsTick", st.b6err, [] { lsTick(); });
    guarded("clTick", st.b6err, [] { clTick(); });
    guarded("qgTick", st.qg.err, [] { qgTick(); });
}

void onInteractKey()
{
    if (!g_env)
        return;
    const Mc &M = S().mc;
    const bool hasMcOff = !M.koff.empty() || !M.goff.empty();
    const bool hasCl = F("cloot", 0) == 1 && S().cl.has_value();
    if (!hasMcOff && !hasCl)
        return;
    if (invOpen() || stashOpen())
        return;
    V3 origin, dir;
    if (!E().cameraRay(origin, dir))
        return;
    Obj pw = E().pawn();
    V3 pp{};
    const bool hasPp = VAL(pw) && E().loc(pw, pp);
    const double now = NOW();
    auto hitPos = [&](const V3 &pos) -> bool {
        if (hasPp && dDist(pp, pos) > 450.0)
            return false;
        if (!aimConeHit(origin, dir, pos))
            return false;
        notifyLootLocked(now);
        return true;
    };
    auto scan = [&](const std::vector<McOff> &list) -> bool {
        for (const McOff &f : list)
        {
            if (!VAL(f.o))
                continue;
            V3 pos;
            if (!E().loc(f.o, pos))
                continue;
            if (hitPos(pos))
                return true;
        }
        return false;
    };
    if (scan(M.koff) || scan(M.goff))
        return;
    if (!hasCl)
        return;
    Cl &C = *S().cl;
    if (HOST())
    {
        for (const auto &kv : C.K)
        {
            if (!clByClient(C, kv.first))
                continue;
            V3 pos{kv.second.x, kv.second.y, kv.second.z};
            Obj o = kv.second.ad ? clGet(C, now, kv.second.ad, kv.first) : 0;
            if (VAL(o))
                E().loc(o, pos);
            if (hitPos(pos))
                return;
        }
        return;
    }
    for (const auto &kv : C.R)
    {
        if (kv.second.gone.has_value())
            continue;
        if (!kv.second.o && !clByOther(kv.first))
            continue;
        V3 pos{kv.second.x, kv.second.y, kv.second.z};
        auto bi = C.B.find(kv.first);
        if (bi != C.B.end() && bi->second.st == "live" && bi->second.ad)
        {
            Obj o = clGet(C, now, bi->second.ad, bi->second.nm);
            if (VAL(o))
                E().loc(o, pos);
        }
        if (hitPos(pos))
            return;
    }
    for (const auto &kv : C.B)
    {
        if (kv.second.st != "live" || !kv.second.ad)
            continue;
        if (C.R.count(kv.first) || !clByOther(kv.first))
            continue;
        Obj o = clGet(C, now, kv.second.ad, kv.second.nm);
        V3 pos{};
        if (VAL(o) && E().loc(o, pos) && hitPos(pos))
            return;
    }
}

void frameTick()
{
    if (!g_env)
        return;
    const bool doArt = (F("artsync", 0) == 3);
    const bool doDrop = FON("idrop") && F("idroppos", 1) == 1;
    if (!doArt && !doDrop)
        return;
    double now = NOW();
    if (doDrop)
    {
        Drop &D = S().drop;
        double ddt = (D.prevFrameAt >= 0.0) ? std::max(0.001, std::min(0.1, now - D.prevFrameAt)) : 0.016;
        D.lastFrameAt = now;
        D.prevFrameAt = now;
        dropPosRxDrain(now);
        int me = E().myPid();
        if (HOST() || D.snap)
            dropPosTx(now, true);
        for (auto &L : D.loc)
        {
            if (L.id.empty() || !L.o || !VAL(L.o))
                continue;
            const DEnt *e = dEnt(L.id);
            if (!e || e->movePid == me || now >= L.suppressMoveUntil)
            {
                if (L.physPaused && now - L.recvAt >= 0.4)
                {
                    E().setPhysSim(L.o, true);
                    L.physPaused = false;
                    L.suppressMoveUntil = std::max(L.suppressMoveUntil, now + 0.5);
                    L.rebaseAfterSuppress = true;
                }
                continue;
            }
            if (!L.hasVisPos)
            {
                if (!E().loc(L.o, L.visPos))
                    L.visPos = L.p;
                L.prevVisPos = L.visPos;
                L.hasVisPos = true;
            }
            if (L.hasRot && !L.hasVisRot)
            {
                if (!E().rot(L.o, L.visRot))
                    L.visRot = L.rot;
                L.prevVisRot = L.visRot;
                L.hasVisRot = true;
            }
            double d = dDist(L.visPos, L.p);
            const double span = std::max(0.04, std::min(0.25, L.recvAt - L.prevRecvAt));
            const double t = (now - L.recvAt) / span;
            if (d > 400.0)
            {
                L.visPos = L.p;
                L.prevVisPos = L.p;
                E().setLoc(L.o, L.visPos);
                if (L.hasRot)
                {
                    L.visRot = L.rot;
                    L.prevVisRot = L.rot;
                    L.hasVisRot = true;
                    E().setRot(L.o, L.visRot);
                }
            }
            else if (t < 1.0)
            {
                // constant-velocity snapshot interpolation: prevVisPos -> p over the observed packet interval
                L.visPos.x = L.prevVisPos.x + (L.p.x - L.prevVisPos.x) * t;
                L.visPos.y = L.prevVisPos.y + (L.p.y - L.prevVisPos.y) * t;
                L.visPos.z = L.prevVisPos.z + (L.p.z - L.prevVisPos.z) * t;
                E().setLoc(L.o, L.visPos);
                if (L.physPaused && L.hasRot && L.hasVisRot)
                {
                    L.visRot = nlerpRot(L.prevVisRot, L.rot, t);
                    E().setRot(L.o, L.visRot);
                }
            }
            else
            {
                if (d > 0.5)
                {
                    double alpha = 1.0 - std::exp(-15.0 * ddt);
                    L.visPos.x += (L.p.x - L.visPos.x) * alpha;
                    L.visPos.y += (L.p.y - L.visPos.y) * alpha;
                    L.visPos.z += (L.p.z - L.visPos.z) * alpha;
                    E().setLoc(L.o, L.visPos);
                }
                if (L.physPaused && L.hasRot && L.hasVisRot && rotAngleDeg(L.visRot, L.rot) > 0.5)
                {
                    double alpha = 1.0 - std::exp(-15.0 * ddt);
                    L.visRot = nlerpRot(L.visRot, L.rot, alpha);
                    E().setRot(L.o, L.visRot);
                }
            }
            const double rotDiff = (L.hasRot && L.hasVisRot) ? rotAngleDeg(L.visRot, L.rot) : 0.0;
            if (L.physPaused && d <= 0.5 && rotDiff <= 1.0 && now - L.recvAt >= 0.4)
            {
                if (L.hasRot)
                {
                    L.visRot = L.rot;
                    E().setRot(L.o, L.rot);
                }
                E().setPhysSim(L.o, true);
                L.physPaused = false;
                L.suppressMoveUntil = std::max(L.suppressMoveUntil, now + 0.5);
                L.rebaseAfterSuppress = true;
            }
        }
    }
    if (!doArt)
        return;
    Ap &P = S().ap;
    if (!P.init)
        return;
    double dt = (P.prevFrameAt >= 0.0) ? std::max(0.001, std::min(0.1, now - P.prevFrameAt)) : 0.016;
    P.lastFrameAt = now;
    P.prevFrameAt = now;
    if (HOST())
    {
        if (P.authLive.empty())
            return;
        const double fastDist = F("artfastdist", 5000.0);
        V3 hpos;
        bool hasHost = false;
        {
            Obj pw = E().pawn();
            if (VAL(pw))
                hasHost = E().loc(pw, hpos);
        }
        std::vector<V3> cpos;
        const int nv = E().views();
        for (int v = 0; v < nv; ++v)
        {
            double rx = 0, ry = 0, rz = 0, recv = -1;
            if (E().remoteV3(v, rx, ry, rz, recv) && recv >= 0 && now - recv <= 5.0)
                cpos.push_back(V3{rx, ry, rz});
        }
        auto nearAny = [&](const V3 &p) {
            if (hasHost && dDist(hpos, p) <= fastDist)
                return true;
            for (const V3 &cp : cpos)
                if (dDist(cp, p) <= fastDist)
                    return true;
            return false;
        };
        bool anyMoved = false;
        bool anyJump = false;
        bool anyCarry = false;
        for (auto &kv : P.authLive)
        {
            AuthArt &a = kv.second;
            if (!VAL(a.o) || !nearAny(a.pos))
                continue;
            V3 q;
            if (!E().loc(a.o, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
                continue;
            double d = dDist(q, a.pos);
            if (d > 2.0)
            {
                // Frame rate inside the fast radius gets to a native hop before the 10 Hz auth
                // tick, and `a.pos = q` below leaves that tick reading d == 0. Stamp the settle
                // time here too, or a chasing player keeps natHopAt stale and NOLA flee hops
                // stack on the engine's own jump. NOLA's own hop is safe: it writes a.pos right
                // after setLoc, so this loop sees d == 0 on it.
                if (d > 300.0)
                    a.natHopAt = now;
                const pure::ArtMove mv = pure::artMoveOf(a.sid, d);
                if (dDist(q, a.moveLogPos) > 15.0 && now - a.moveLogAt >= pure::artMoveLogGap(mv))
                {
                    LOG(sf("items.art_auth_move hostKey=%s sid=%s from=%.0f,%.0f,%.0f to=%.0f,%.0f,%.0f",
                           a.hostKey.c_str(), a.sid.c_str(), a.moveLogPos.x, a.moveLogPos.y, a.moveLogPos.z, q.x, q.y,
                           q.z));
                    a.moveLogPos = q;
                    a.moveLogAt = now;
                }
                a.pos = q;
                a.t = now;
                apAddHopPoint(a.hopPoints, q);
                anyMoved = true;
                anyJump = anyJump || mv.jump;
                anyCarry = anyCarry || mv.carry;
            }
        }
        // A carried `AArtifactWeirdBolt` inside a moving anomaly updates every frame; keep it at a
        // 5 Hz wake-up while a real hop still fires on the 10 Hz cadence.
        const double urgentGap = anyCarry && !anyJump ? 0.2 : 0.1;
        if ((anyJump || anyMoved) && now - P.arUrgentAt >= urgentGap)
        {
            P.arUrgentAt = now;
            E().ioUrgent("ar");
        }
        return;
    }

    for (auto &kv : P.authMirrors)
    {
        AuthMirror &M = kv.second;
        if (!M.o || !VAL(M.o))
            continue;
        if (!M.hasVisPos)
        {
            if (!E().loc(M.o, M.visPos))
                M.visPos = M.pos;
            M.hasVisPos = true;
            M.arcFrom = M.visPos;
            M.arcTo = M.pos;
            M.arcLen = dDist(M.arcFrom, M.arcTo);
            M.arcT = M.arcLen > 0.5 ? 0.0 : 1.0;
            continue;
        }
        // A new host target (>1 cm) restarts the arc; a slow drift restarts too, so a mirror
        // following a continuously moving artifact never freezes.
        if (dDist(M.pos, M.arcTo) > 1.0 || (M.arcT >= 1.0 && dDist(M.visPos, M.pos) > 0.5))
        {
            M.arcFrom = M.visPos;
            M.arcTo = M.pos;
            M.arcLen = dDist(M.arcFrom, M.arcTo);
            M.arcT = 0.0;
        }
        if (M.arcLen <= 0.5 || M.arcT >= 1.0)
            continue;
        if (M.arcLen > 1200.0)
        {
            // Past the smooth-arc budget the mirror takes the host position directly.
            M.arcT = 1.0;
            M.visPos = M.arcTo;
            E().setLoc(M.o, M.visPos);
            continue;
        }
        M.arcT = pure::hopAdvance(M.arcT, M.arcLen, dt);
        M.visPos = pure::hopAt(M.arcFrom, M.arcTo, M.arcT);
        E().setLoc(M.o, M.visPos);
    }
}

void catchupIn()
{
    if (!g_env || !E().cuOn())
        return;
    guarded("catchupIn", S().b6err, [] { catchupInI(); });
}

std::string outK()
{
    if (!g_env)
        return "#K:";
    if (busyOn() && MC())
        return "#K:" + S().mc.kclaim.value_or("");
    return "#K:" + S().lock.mine.value_or("");
}
std::string outLoot()
{
    return g_env ? outGuard([] { return lootOutI(); }) : "";
}
std::string outGround()
{
    return g_env ? outGuard([] { return groundOutI(); }) : "";
}
std::string outGroundT()
{
    return g_env ? outGuard([] { return groundTakesI(); }) : "";
}
std::string outU()
{
    return g_env ? outGuard([] { return itOutI(); }) : "";
}
std::string outStash()
{
    return g_env ? outGuard([] { return ssOutI(); }) : "";
}
std::string outArt()
{
    if (!g_env)
        return "";
    int mode = (int)F("artsync", 0);
    if (mode == 2)
        return outGuard([] { return apOut(); });
    if (mode == 3)
        return outGuard([] { return apAuthOutAL(); });
    return "";
}
std::string outArtAR()
{
    if (!g_env || !HOST() || F("artsync", 0) != 3)
        return "";
    return outGuard([] { return apAuthOutAR(); });
}
std::string outCl()
{
    if (!g_env)
        return "";
    try
    {
        return clOutI();
    }
    catch (const std::exception &e)
    {
        State &st = S();
        st.clOutErr += 1;
        if (st.clOutErr <= 5)
            LOGE("loot.cl_err ok=0 act=out_x1 err=" + lf_q(e.what()));
        return "";
    }
}
namespace
{
std::string relOut(const char *tag, std::vector<McRel> &L, double win)
{
    double now = NOW();
    L.erase(std::remove_if(L.begin(), L.end(), [&](const McRel &r) { return now - r.t >= win; }), L.end());
    if (L.empty())
        return "";
    std::vector<std::string> t;
    for (auto &r : L)
        t.push_back(r.s);
    return std::string("#") + tag + ":" + join(t, "|");
}
bool mcHostOut()
{
    return g_env && HOST() && MC();
}
} // namespace
std::string outKH()
{
    if (!mcHostOut() || !FON("locks") || S().mc.kh.empty())
        return "";
    return "#KH:" + mcHoldOut(S().mc.kh);
}
std::string outGH()
{
    if (!mcHostOut() || !FON("ground") || FI("mcgclaim", 1) != 1 || S().mc.gh.empty())
        return "";
    return "#GH:" + mcHoldOut(S().mc.gh);
}
std::string outGC()
{
    if (!g_env || HOST() || !MC() || !FON("ground") || FI("mcgclaim", 1) != 1 || !S().mc.gc)
        return "";
    return "#GC:" + *S().mc.gc;
}
std::string outIDR()
{
    return g_env ? outGuard([] { return dropOutR(); }) : "";
}
std::string outIDM()
{
    return g_env ? outGuard([] { return dropOutM(); }) : "";
}
std::string outIDS()
{
    return g_env ? outGuard([] { return dropOutS(); }) : "";
}
std::string outIDU()
{
    return g_env ? outGuard([] { return dropOutU(); }) : "";
}
std::string outGR()
{
    return mcHostOut() && FON("ground") ? relOut("GR", S().mc.gr, 4) : "";
}
std::string outUR()
{
    return mcHostOut() && FON("itake") ? relOut("UR", S().mc.ur, F("resend", 6)) : "";
}
std::string outYR()
{
    return mcHostOut() && sstashOn() ? relOut("YR", S().mc.yr, 2) : "";
}
std::string outCLH()
{
    if (!mcHostOut() || F("cloot", 0) != 1 || S().mc.co.empty())
        return "";
    return "#CLH:" + mcHoldOut(S().mc.co);
}

const std::vector<std::string> &lootSids()
{
    static const std::vector<std::string> none;
    return g_env ? sids() : none;
}
bool isQuestItem(const std::string &sid)
{
    return g_env && qs(sid);
}
bool qshareOn()
{
    return g_env && FON("qshare") && qtOk();
}
Counts invSnap(Obj pawn, long long *money)
{
    long long m = 0;
    Counts t = invSnapI(pawn, m);
    if (money)
        *money = m;
    return t;
}
bool natPawnCounts(Counts &out)
{
    out.clear();
    if (!g_env)
        return false;
    Obj pw = E().pawn();
    if (!VAL(pw) || !E().invReadable(pw))
        return false;
    return E().natItems(pw, inv_where_id(InvWhere::Pawn), true, out);
}
bool itemRemove(const std::string &kind, const std::string &a, const std::string &b, const std::string &c)
{
    return itemRemoveI(kind, a, b, c, !c.empty());
}
// Refresh the item UI right after a consume (revive medkit) so the hotbar
// and the inventory screen show the new count without waiting for the
// player to open the inventory.
std::string refreshUI()
{
    if (!g_env)
        return "sem-env";
    Obj w = E().first("InventoryNew");
    if (!VAL(w))
        return "InventoryNew ausente";
    bool vis = false;
    E().visible(w, vis);
    bool ok = E().natRefresh(w);
    return std::string("InventoryNew ") + (ok ? "ok" : "falhou") + " vis=" + (vis ? "1" : "0");
}
bool itemSend(const std::string &kind, const std::string &a, const std::string &b, const std::string &c)
{
    return itemSendI(kind, a, b, c, !c.empty());
}
std::optional<std::string> contSidId(const std::string &id)
{
    return contSidOfId(id);
}
std::optional<std::string> contSidPos(double x, double y, double z)
{
    return contSidXYZ(x, y, z);
}
std::optional<std::string> contKey(const std::string &id)
{
    return g_env ? contKeyI(id) : std::nullopt;
}
bool artPlaceTaken(int place, const std::string &who)
{
    return artTaken(place, who);
}
std::string stashNote(const std::string &ops)
{
    return stashNoteI(ops);
}
bool runBusy()
{
    return g_env && !S().it.run.empty();
}
std::optional<std::string> lockMine()
{
    return g_env ? S().lock.mine : std::nullopt;
}
bool invOpen()
{
    return g_env && S().invUi.open;
}
bool stashOpen()
{
    return g_env && (S().ss.open.has_value() || S().invUi.stashWidget != 0);
}
bool openStash(uintptr_t *outCtr, uint64_t *outWidget)
{
    if (outCtr)
        *outCtr = 0;
    if (outWidget)
        *outWidget = 0;
    if (!g_env)
        return false;
    InvUi &U = S().invUi;
    if (!U.open || !VAL(U.stashWidget))
        return false;
    bool vis = false;
    if (!E().visible(U.stashWidget, vis) || !vis)
    {
        U.stashWidget = 0;
        U.stashCtr = 0;
        return false;
    }
    uintptr_t ctr = E().widgetCtr(U.stashWidget);
    if (!ctr)
        return false;
    U.stashCtr = ctr;
    if (outCtr)
        *outCtr = ctr;
    if (outWidget)
        *outWidget = E().addr(U.stashWidget);
    return true;
}
bool lootPending()
{
    return g_env && S().cl && S().cl->pend.has_value();
}
bool isLootBody(Obj o)
{
    return g_env && clOwn(o);
}
bool lootBodySeen(Obj o)
{
    if (!g_env || !clOwn(o))
        return false;
    lootReshow(o);
    return true;
}
void lootReshow(Obj o)
{
    if (!g_env)
        return;
    bool h = false;
    if (E().hidden(o, h) && h)
    {
        bool covered = false;
        if (F("natnpc", 0) == 1)
        {
            uint64_t ad = E().addr(o);
            bool mine = false;
            if (S().cl)
                for (auto &kv : S().cl->B)
                    if (kv.second.ad == ad)
                        mine = true;
            covered = !mine;
        }
        if (!covered)
        {
            E().setHidden(o, false);
            LOG("items.avatar_show why=loot_body_hidden actor=" + E().name(o));
        }
    }
}
std::string idropNow(const std::string &sid, long long n)
{
    if (!g_env)
        return "idropnow: no env";
    Obj pw = E().pawn();
    V3 pp;
    if (!VAL(pw) || !E().loc(pw, pp))
        return "idropnow: no pawn";
    std::vector<s2x_is::Inst> v;
    if (!E().natInst(pw, inv_where_id(InvWhere::Pawn), false, v))
        return "idropnow: inventory unreadable";
    long long left = n, done = 0;
    for (auto &in : v)
    {
        if (left <= 0)
            break;
        if (in.st.sid != sid || in.n <= 0)
            continue;
        long long take = std::min(left, in.n);
        if (!E().uiDrop(in.uid, take))
            break;
        done += take;
        left -= take;
    }
    LOG(sf("drop.dev_drop sid=%s n=%lld want=%lld", sid.c_str(), done, n));
    return sf("idropnow: dropped %lld of %lld %s", done, n, sid.c_str());
}
std::string status()
{
    if (!g_env)
        return "items: sem env";
    State &st = S();
    std::string s = sf("items role=%s taken=%d mine=%d run=%d itSent=%lld itApplied=%lld lock=%s denies=%lld "
                       "grants=%lld ledger=%d canon=%d cb=%d art2=%d invGuard=%lld qitem_eff=%lld clammo_eff=%lld",
                       ROLE(), (int)st.tk.list.size(), (int)st.tk.mine.size(), (int)st.it.run.size(), st.it.sent,
                       st.it.applied, st.lock.mine.value_or("-").c_str(), st.lock.denies, st.lock.grants,
                       (int)st.ss.led.size(), (int)st.ls.canon.size(), (int)st.ls.cb.size(), (int)st.ap.taken.size(),
                       st.invGuard, FI("qitem", 0), FI("clammo", 0));
    s += " tkcid=" + (HOST() ? E().campaign() : st.tk.cid.value_or("-"));
    if (st.cl)
        s += sf(" cl: K=%d R=%d B=%d T=%d pend=%s", (int)st.cl->K.size(), (int)st.cl->R.size(), (int)st.cl->B.size(),
                (int)st.cl->T.size(), st.cl->pend ? st.cl->pend->hid.c_str() : "-");
    if (FON("idrop"))
    {
        const Drop &D = st.drop;
        s += sf(" idrop: reg=%d loc=%d claims=%d pre=%d registered=%lld spawned=%lld took=%lld lost=%lld fixed=%lld",
                (int)D.ents.size(), (int)D.loc.size(), (int)D.cl.size(), (int)D.pre.size(), D.nReg, D.nSpawn, D.nTake,
                D.nLose, D.nFix);
    }
    if (MC())
    {
        const Mc &M = st.mc;
        s += sf(" mc: pid=%d views=%d kh=%d gh=%d co=%d clh=%d goff=%d gdup=%lld uIn=%lld yIn=%lld grIn=%lld ur=%d "
                "yr=%d gr=%d",
                E().myPid(), E().views(), (int)M.kh.size(), (int)M.gh.size(), (int)M.co.size(), (int)M.clh.size(),
                (int)M.goff.size(), M.gdup, M.uIn, M.yIn, M.grIn, (int)M.ur.size(), (int)M.yr.size(), (int)M.gr.size());
        if (M.hqHeld || M.hqParked)
        {
            long long n = 0;
            for (auto &kv : M.hq)
                n += (long long)kv.second.size();
            s += sf(" h1held=%d h1wait=%lld h1done=%lld", M.hqHeld ? 1 : 0, n, M.hqParked);
        }
    }
    return s;
}
std::string statusExtra()
{
    if (!g_env)
        return "";
    const Loot &L = S().loot;
    return sf(" xBatch=%lld xSupp=%lld xPeak=%zu", L.xBatches, L.xSuppressed, L.xPeakBytes);
}
#if defined(S2X_DEVCMD)
void census(std::vector<cen::Row> &out)
{
    if (!g_env)
        return;
    State &st = S();
    std::map<std::string, std::pair<int, std::string>> per;
    for (auto &k : st.tk.list)
    {
        cen::Row r("taken", k);
        size_t at = k.find('@');
        r.s("kind", at == std::string::npos ? std::string("plain") : k.substr(0, at));
        std::string sid, items;
        if (keyCtake(k, sid, items))
        {
            r.s("cont", sid).s("items", items);
            auto &p = per[sid];
            p.first += 1;
            p.second += (p.second.empty() ? "" : ",") + items;
        }
        out.push_back(std::move(r));
    }
    for (auto &k : st.tk.mine)
        out.push_back(std::move(cen::Row("taken_mine", k)));
    for (auto &[sid, p] : per)
    {
        auto parts = cen::split(p.second, ',');
        std::sort(parts.begin(), parts.end());
        std::string j;
        for (auto &x : parts)
            j += (j.empty() ? "" : ",") + x;
        out.push_back(std::move(cen::Row("ctake", sid).n("n", p.first).s("items", j)));
    }
    for (auto &[k, v] : st.qg.led)
    {
        std::string j;
        for (auto &x : v)
            j += (j.empty() ? "" : ",") + x;
        out.push_back(std::move(cen::Row("qg", k).n("n", (double)v.size()).s("v", j)));
    }
    for (auto &[k, n] : st.ss.led)
        out.push_back(std::move(cen::Row("stash", k).n("n", (double)n)));
    Obj w = lootWin();
    bool vis = false;
    if (VAL(w) && E().visible(w, vis) && vis)
    {
        Counts c;
        bool nat = E().natItems(w, inv_where_id(InvWhere::Container), true, c);
        Obj pc = E().controller();
        Obj ia = VAL(pc) ? E().interacted(pc) : 0;
        std::string key = "-", cls = "-";
        V3 q;
        if (VAL(ia))
        {
            cls = E().cls(ia);
            if (E().loc(ia, q))
                key = cen::pos_key(cls, q.x, q.y, q.z);
        }
        std::string items;
        for (auto &[sid, n] : c)
            items += (items.empty() ? "" : ",") + sid + "x" + std::to_string(n);
        cen::Row r("window", key);
        r.s("cls", cls).b("nat", nat).n("n", (double)c.size()).s("items", items);
        if (st.lock.mine)
            r.s("lock", *st.lock.mine);
        out.push_back(std::move(r));
    }
}
#endif
void beforeSave()
{
    apBeforeSave();
}
void hotFlush()
{
    if (!g_env)
        return;
    if (S().loot.hotIn)
        lootHotOut(S().loot);
}
} // namespace s2m_items

extern "C" void s2m_items_before_save()
{
    s2m_items::beforeSave();
}
extern "C" void s2m_items_hot_flush()
{
    s2m_items::hotFlush();
}
