#include "s2m_pop.h"
#include "s2m_hubs.h"
#include "s2x_extern.h"
#include "s2x_archetype.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

extern "C"
{
    void s2m_pop_unmute_noop(uint64_t)
    {
    }
    void s2m_pop_unpause_noop(uint64_t)
    {
    }
    void s2m_pop_unpause_anims(uint64_t p);
}
#pragma comment(linker, "/alternatename:s2m_pop_unmute_audio=s2m_pop_unmute_noop")
#pragma comment(linker, "/alternatename:s2m_pop_unpause_anims=s2m_pop_unpause_noop")

namespace s2m_pop
{

namespace
{

Env *g_env = nullptr;

struct VRow
{
    double x, y, z;
    std::string kind, obj;
};
struct VEnt
{
    size_t row;
    double d;
};

struct Cfg
{
    double alifeoff, aimask, alifekeephubs, alifekeepquest, alifetrader, alifekeepnat;
    double vendmir, vendr, vendone;
    double hidnpc, hidnpcd, hidnpcvia, hidnpchp, clinert, npcvis;
    double orphsweep, orphrm, orphsec, orphsave, orphmax, orphvia, bodysafe;
    double qfall, qfallr, qfallwin, qfalldz, qfallup, qdead, qmset;
};

Cfg g_cfg;

const long long AI_ALL = 4194303;
const double HUB_R = 12000;

struct Hn
{
    struct U
    {
        double t = 0;
        int k = 0;
        bool lg = false;
    };
    Id pa = 0;
    std::map<long long, U> u;
    int n = 0;
    std::unordered_set<Id> sk;
};

constexpr double kVendKeepTtlS = 1.0;

struct Alife
{
    bool off = false;
    bool hasPawn = false;
    Id pawn = 0;
    int fails = 0;
    int shown = 0; // NPCs unhidden by the one-time sweep, reported when the enable lands
    // An enable/disable command that did not fully land (the AI half or the A-Life half failed). Stays set until a
    // retry succeeds, whatever the role or co-op state does meanwhile.
    bool dirty = false;
    bool swept = false; // the one-time unhide of every NPC after leaving co-op has run
    double retryAt = -1e9;
    int dh = 0;
    long long hidden = 0;
    long long total = 0;
    long long kept = 0;
    struct HidRec
    {
        long long uid = 0;
        bool pool = false;
    };
    struct HnCache
    {
        long long uid = -1;
        int cat = 0;
        double mh = 0;
        std::string note;
    };
    std::unordered_set<Id> hid;
    std::unordered_set<Id> dnHid;
    std::unordered_map<Id, double> dnSeen;
    long long dnHidN = 0;
    long long dnUnhidN = 0;
    std::unordered_map<Id, HidRec> hm;
    std::unordered_map<Id, int> inr;
    std::unordered_map<Id, HnCache> hnCache;
    std::unordered_map<Id, bool> clsHuman;
    // Id -> (host-vendor flag seen, when): the flag lookup needs a reflected GetGUID per actor.
    struct VKeep
    {
        bool vend = false;
        double at = 0;
    };
    std::unordered_map<Id, VKeep> vkeep;
    std::set<long long> blockUids;
    bool blockDirty = false;
    bool fastActive = false;
    double hiddenMaintAt = -1e9;
    int vn = 0;
    int inN = 0;
    double loadGraceUntil = 0;
    Hn hn;
    bool tradeLoaded = false;
    std::vector<std::pair<double, double>> trade;
};

struct Orph
{
    struct Gone
    {
        double t;
        std::string key;
    };
    double at = 0;
    int n = 0;
    bool hasKey = false;
    std::string key;
    bool ready = false;
    std::unordered_map<Id, std::string> ra;
    std::unordered_map<Id, long long> ru;
    std::map<long long, std::string> guid;
    std::map<std::string, long long> pid;
    std::unordered_set<Id> np;
    int proof = 0;
    bool pidBad = false;
    std::unordered_map<Id, int> done;
    std::set<long long> back;
    std::map<long long, Gone> gone;
    bool tk = false;
    bool swept = false;
    int lastMode = 0;
    bool lastAllPup = false;
    double lastSweepAt = 0;
    bool hasLastLp = false;
    V3 lastLp{};
};

struct QF
{
    bool active = false;
    Id pa = 0;
    double px = 0, py = 0, pz = 0;
    double at = 0, untilT = 0;
    std::string why;
    std::unordered_map<Id, V3> base;
    std::unordered_map<Id, int> fix;
};

Alife A;
Orph O;
QF F;
int g_beat = 0;

std::vector<VRow> g_rows;
std::map<std::pair<long long, long long>, std::vector<size_t>> g_bucket;
bool g_rowsLoaded = false;
bool g_vsValid = false;
double g_vst = 0;
std::unordered_map<Id, VEnt> g_vs;
std::set<std::string> g_vl;
// vendSet re-entry (an env callback reaching isVendor/vendSet while the set is being built): the inner call gets the
// previous set instead of recursing. thread_local so another thread's build is never mistaken for a re-entry.
thread_local bool t_vsBuilding = false;
std::atomic<bool> g_vsReenterLogged{false};

std::string sf(const char *f, double a)
{
    char b[256];
    std::snprintf(b, sizeof b, f, a);
    return b;
}

std::string num(double v)
{
    char b[64];
    if (v == std::floor(v) && std::fabs(v) < 9e15)
        std::snprintf(b, sizeof b, "%lld", (long long)v);
    else
        std::snprintf(b, sizeof b, "%.14g", v);
    return b;
}

std::string lfQuote(const std::string &s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return s;
    std::string o;
    o.reserve(s.size() + 2);
    o.push_back('"');
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            o.push_back('\\');
            o.push_back((char)c);
        }
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else
            o.push_back((char)c);
    }
    o.push_back('"');
    return o;
}

const char *tf(bool b)
{
    return b ? "true" : "false";
}

double fl(const char *n, double d)
{
    return g_env->flag(n, d);
}

void loadCfg()
{
    Cfg &c = g_cfg;
    c.alifeoff = fl("alifeoff", 0);
    c.aimask = fl("aimask", 203647);
    c.alifekeephubs = fl("alifekeephubs", 1);
    c.alifekeepquest = fl("alifekeepquest", 1);
    c.alifetrader = fl("alifetrader", 12000);
    c.alifekeepnat = fl("alifekeepnat", 1);
    c.vendmir = fl("vendmir", 0);
    c.vendr = fl("vendr", 4000);
    c.vendone = fl("vendone", 1);
    c.hidnpc = fl("hidnpc", 1);
    c.hidnpcd = fl("hidnpcd", 0);
    c.hidnpcvia = fl("hidnpcvia", 1);
    c.hidnpchp = fl("hidnpchp", 4999);
    c.clinert = fl("clinert", 1);
    c.npcvis = fl("npcvis", 1);
    c.orphsweep = fl("orphsweep", 0);
    c.orphrm = fl("orphrm", 2);
    c.orphsec = fl("orphsec", 3);
    c.orphsave = fl("orphsave", 0);
    c.orphmax = fl("orphmax", 4);
    c.orphvia = fl("orphvia", 1);
    c.bodysafe = fl("bodysafe", 0);
    c.qfall = fl("qfall", 1);
    c.qfallr = fl("qfallr", 400);
    c.qfallwin = fl("qfallwin", 8);
    c.qfalldz = fl("qfalldz", 500);
    c.qfallup = fl("qfallup", 5);
    c.qdead = fl("qdead", 1);
    c.qmset = fl("qmset", 3);
}

std::vector<std::string> splitTab(const std::string &s)
{
    std::vector<std::string> r;
    size_t p = 0;
    for (;;)
    {
        size_t q = s.find('\t', p);
        if (q == std::string::npos)
        {
            r.push_back(s.substr(p));
            break;
        }
        r.push_back(s.substr(p, q - p));
        p = q + 1;
    }
    return r;
}

std::vector<std::string> lines(const std::string &s)
{
    std::vector<std::string> r;
    size_t p = 0;
    while (p <= s.size())
    {
        size_t q = s.find('\n', p);
        if (q == std::string::npos)
            q = s.size();
        std::string l = s.substr(p, q - p);
        if (!l.empty() && l.back() == '\r')
            l.pop_back();
        if (!l.empty())
            r.push_back(l);
        p = q + 1;
    }
    return r;
}

std::pair<long long, long long> cell(double x, double y)
{
    return {(long long)std::floor(x / 10000), (long long)std::floor(y / 10000)};
}

void buildBuckets()
{
    g_bucket.clear();
    for (size_t i = 0; i < g_rows.size(); ++i)
        g_bucket[cell(g_rows[i].x, g_rows[i].y)].push_back(i);
}

void ensureRows()
{
    if (g_rowsLoaded)
        return;
    g_rowsLoaded = true;
    std::string txt;
    bool ok = g_env->readFile("s2u_vendor.tsv", txt);
    if (ok)
        loadVendorRows(txt);
    g_env->log("pop.vend_load ok=" + std::string(ok ? "1" : "0") + " rows=" + std::to_string(g_rows.size()) +
               " file=s2u_vendor.tsv");
}

template <class Fn> void scanRows(const V3 &q, double r, Fn fn)
{
    if (r > 10000)
    {
        for (size_t i = 0; i < g_rows.size(); ++i)
            fn(i);
        return;
    }
    auto c = cell(q.x, q.y);
    for (long long i = -1; i <= 1; ++i)
        for (long long j = -1; j <= 1; ++j)
        {
            auto it = g_bucket.find({c.first + i, c.second + j});
            if (it == g_bucket.end())
                continue;
            for (size_t k : it->second)
                fn(k);
        }
}

bool vendorAt(const V3 &q, double rr, size_t &rowOut, double &dOut)
{
    ensureRows();
    double r = rr > 0 ? rr : g_cfg.vendr;
    double bd = r * r;
    bool found = false;
    size_t best = 0;
    scanRows(q, r, [&](size_t i) {
        const VRow &v = g_rows[i];
        double dx = q.x - v.x, dy = q.y - v.y, dz = q.z - v.z;
        double d = dx * dx + dy * dy + dz * dz;
        if (d < bd)
        {
            best = i;
            bd = d;
            found = true;
        }
    });
    if (!found)
        return false;
    rowOut = best;
    dOut = std::sqrt(bd);
    return true;
}

const std::unordered_map<Id, VEnt> &vendSet()
{
    if (t_vsBuilding)
    {
        if (!g_vsReenterLogged.exchange(true))
            g_env->log("pop.vend_reenter prev=" + std::to_string(g_vs.size()));
        return g_vs;
    }
    struct Building
    {
        Building()
        {
            t_vsBuilding = true;
        }
        ~Building()
        {
            t_vsBuilding = false;
        }
    } building;
    double now = g_env->now();
    if (g_vsValid && now >= g_vst && now - g_vst < 2)
    {
        bool allValid = true;
        for (const auto &kv : g_vs)
        {
            if (!g_env->valid(kv.first))
            {
                allValid = false;
                break;
            }
        }
        if (allValid)
            return g_vs;
        g_vsValid = false;
    }
    g_vst = now;
    ensureRows();
    double r = std::min(g_cfg.vendr, 1500.0);
    double r2 = r * r;
    std::unordered_set<Id> skip;
    Id lpId;
    V3 lpAt;
    if (g_env->localPawn(lpId, lpAt))
        skip.insert(lpId);
    for (int v = 0; v < g_env->bodyViews(); ++v)
    {
        Body pu = g_env->puppet(v), tg = g_env->target(v);
        if (pu.ok)
            skip.insert(pu.pawn);
        if (tg.ok)
            skip.insert(tg.pawn);
    }
    struct Edge
    {
        double d2;
        size_t row;
        Id pawn;
    };
    std::vector<Edge> edges;
    std::vector<Id> ps;
    g_env->pawns(PawnClass::Humans, ps);
    for (Id p : ps)
    {
        if (!g_env->valid(p) || skip.count(p) || !g_env->alive(p))
            continue;
        // Skip only non-vendor spawned host copies and base own-body pawns (never call ownBody(p) here,
        // which recurses via vendSkip -> vendOf -> vendSet, and never skip adopted native vendors).
        if (g_env->vendBodyBase(p) || g_env->natOwnNonVendorSpawn(p))
            continue;
        if (g_env->inThreat(p) || g_env->focusIsLocal(p))
            continue;
        V3 q;
        if (!g_env->loc(p, q))
            continue;
        const size_t before = edges.size();
        scanRows(q, r, [&](size_t i) {
            const VRow &v = g_rows[i];
            double dx = q.x - v.x, dy = q.y - v.y, dz = q.z - v.z;
            double h2 = dx * dx + dy * dy;
            if (h2 >= r2 || std::fabs(dz) > 220.0)
                return;
            double d2 = h2 + 4.0 * dz * dz;
            edges.push_back({d2, i, p});
        });
        // The released-copy lookup scans the copy list, so it only runs for a pawn that stands at a vendor row.
        if (edges.size() > before && g_env->natVendorReleased(p))
            edges.resize(before);
    }
    std::sort(edges.begin(), edges.end(), [](const Edge &a, const Edge &b) {
        if (a.d2 != b.d2)
            return a.d2 < b.d2;
        if (a.row != b.row)
            return a.row < b.row;
        return a.pawn < b.pawn;
    });
    g_vs.clear();
    std::unordered_set<size_t> usedRow;
    constexpr double kAltRoleR2 = 300.0 * 300.0;
    for (const Edge &e : edges)
    {
        if (usedRow.count(e.row) || g_vs.count(e.pawn))
            continue;
        usedRow.insert(e.row);
        g_vs[e.pawn] = {e.row, std::sqrt(e.d2)};
        // Suppress alternate same-role anchor slots at the same booth (e.g. faction-swapped bartenders/techs)
        // so an unrelated bystander cannot claim the duplicate anchor while preserving adjacent different-role vendors.
        const VRow &win = g_rows[e.row];
        scanRows({win.x, win.y, win.z}, 300.0, [&](size_t j) {
            if (j == e.row || usedRow.count(j))
                return;
            const VRow &alt = g_rows[j];
            if (alt.kind != win.kind)
                return;
            double dx = alt.x - win.x, dy = alt.y - win.y, dz = alt.z - win.z;
            if (dx * dx + dy * dy <= kAltRoleR2 && std::fabs(dz) <= 220.0)
                usedRow.insert(j);
        });
    }
    g_vsValid = true;
    return g_vs;
}

bool vendOf(Id p, const V3 &q, size_t &row, double &d)
{
    if (g_cfg.vendone == 1)
    {
        const auto &s = vendSet();
        auto it = s.find(p);
        if (it == s.end())
            return false;
        row = it->second.row;
        d = it->second.d;
        return true;
    }
    return vendorAt(q, 0, row, d);
}

void ensureTrade()
{
    if (A.tradeLoaded)
        return;
    A.tradeLoaded = true;
    std::string txt;
    if (!g_env->readFile("s2u_trade.tsv", txt))
    {
        g_env->log("pop.trade_load ok=0 why=file_missing file=s2u_trade.tsv");
        return;
    }
    for (const std::string &ln : lines(txt))
    {
        auto c = splitTab(ln);
        if (c.size() < 7)
            continue;
        char *e1;
        char *e2;
        double x = std::strtod(c[3].c_str(), &e1), y = std::strtod(c[4].c_str(), &e2);
        if (e1 == c[3].c_str() || e2 == c[4].c_str())
            continue;
        if (c[6].compare(0, 11, "BasicTrader") == 0)
            continue;
        A.trade.push_back({x, y});
    }
    g_env->log("pop.trade_load ok=1 spots=" + std::to_string(A.trade.size()) + " radius_cm=" + num(g_cfg.alifetrader) +
               " file=s2u_trade.tsv");
}

enum HnC
{
    HN_LISTED,
    HN_NOHP,
    HN_BOSS,
    HN_STORY,
    HN_HOSTUID,
    HN_NOUID,
    HN_COMMON
};

struct HnRow
{
    const char *tag;
    bool kill;
    bool tell;
    const char *why;
};

const HnRow HN_ROWS[] = {
    {"natnpc_listed", false, false, "host_listed"}, {"no_hp", false, false, "maxhp_unreadable"},
    {"boss", false, false, "maxhp_above_cap"},      {"story", false, true, "story_npc"},
    {"natnpc_uid", false, true, "host_uid_listed"}, {"no_uid", false, true, "no_uid"},
    {"common", true, false, "common_npc"},
};

int hnCat(Id o, long long &uid, double &mh, std::string &note)
{
    uid = 0;
    mh = 0;
    note.clear();
    if (!g_env->guid(o, uid) || uid < 0)
        uid = 0;
    if (g_env->natListed(o))
        return HN_LISTED;
    if (!g_env->maxHp(o, mh))
        return HN_NOHP;
    if (mh >= g_cfg.hidnpchp)
        return HN_BOSS;
    // Quest-tagged actors are story whether or not they are human: the quest
    // Pseudogiant and other quest mutants must never be treated as common.
    if (g_env->natStory(o))
    {
        note = "quest_guid";
        return HN_STORY;
    }
    if (g_env->storyNpc(o, note))
        return HN_STORY;
    if (uid != 0 && g_env->natListedUid(uid))
        return HN_HOSTUID;
    if (uid == 0)
        return HN_NOUID;
    return HN_COMMON;
}

int hnCatCached(Id o, long long &uid, double &mh, std::string &note)
{
    uid = 0;
    if (!g_env->guid(o, uid) || uid < 0)
        uid = 0;
    auto it = A.hnCache.find(o);
    if (it != A.hnCache.end() && it->second.uid == uid)
    {
        if (it->second.cat == HN_COMMON &&
            ((uid != 0 && g_env->natListedUid(uid)) || g_env->natListed(o) || g_env->natStory(o)))
        {
            it->second.cat = HN_HOSTUID;
            it->second.note.clear();
        }
        mh = it->second.mh;
        note = it->second.note;
        return it->second.cat;
    }
    int c = hnCat(o, uid, mh, note);
    A.hnCache[o] = {uid, c, mh, note};
    return c;
}

bool isHumanCached(Id o)
{
    auto it = A.clsHuman.find(o);
    if (it != A.clsHuman.end())
        return it->second;
    bool h = nola::archetype::is_human_class(g_env->className(o));
    A.clsHuman[o] = h;
    return h;
}

void pushBlockUids()
{
    if (!A.blockDirty)
        return;
    A.blockDirty = false;
    std::vector<long long> out(A.blockUids.begin(), A.blockUids.end());
    g_env->syncBlockUids(out);
}

void clearBlockUids()
{
    if (A.blockUids.empty() && !A.blockDirty)
        return;
    A.blockUids.clear();
    A.blockDirty = true;
    pushBlockUids();
}

void inertSet(Id o, bool on)
{
    auto it = A.inr.find(o);
    if (!on)
    {
        if (it != A.inr.end())
        {
            g_env->inert(o, 0, false);
            A.inr.erase(it);
        }
        return;
    }
    if (it != A.inr.end())
    {
        g_env->inert(o, 0, true);
        return;
    }
    long long uid;
    double mh;
    std::string note;
    int c = hnCatCached(o, uid, mh, note);
    if (!g_env->inert(o, uid, true))
        return;
    A.inr[o] = c;
    A.inN++;
    char b[512];
    std::snprintf(b, sizeof b, "pop.inert cat=%s uid=%lld actor=%s cls=%s%s%s n=%d", HN_ROWS[c].tag, uid,
                  lfQuote(g_env->shortName(o)).c_str(), lfQuote(g_env->className(o)).c_str(),
                  note.empty() ? "" : " choice=", note.empty() ? "" : lfQuote(note).c_str(), A.inN);
    g_env->log(b);
}

void inertClear()
{
    for (auto &kv : A.inr)
        g_env->inert(kv.first, 0, false);
    A.inr.clear();
}

void hnSafe(Id o, const V3 &lpAt)
{
    if (g_cfg.hidnpc != 1 || !A.hid.count(o))
        return;
    Hn &H = A.hn;
    if (H.pa != A.pawn)
    {
        H = Hn();
        H.pa = A.pawn;
    }
    long long uid;
    double mh;
    std::string g;
    int c = hnCatCached(o, uid, mh, g);
    const HnRow &R = HN_ROWS[c];
    if (!R.kill && !R.tell)
        return;
    bool thr = g_env->inThreat(o), foc = false;
    if (!thr)
        foc = g_env->focusIsLocal(o);
    V3 q;
    if (!g_env->loc(o, q))
        return;
    double d =
        std::sqrt((q.x - lpAt.x) * (q.x - lpAt.x) + (q.y - lpAt.y) * (q.y - lpAt.y) + (q.z - lpAt.z) * (q.z - lpAt.z));
    if (!(thr || foc || (g_cfg.hidnpcd > 0 && d <= g_cfg.hidnpcd)))
        return;
    std::string name = g_env->shortName(o);
    const char *keep = A.inr.count(o) ? "hidden_inert" : "hidden_only";
    if (!R.kill)
    {
        if (!H.sk.count(o))
        {
            H.sk.insert(o);
            char b[512];
            std::snprintf(b, sizeof b, "pop.hidnpc act=skip cat=%s why=%s uid=%lld actor=%s keep=%s%s%s", R.tag, R.why,
                          uid, lfQuote(name).c_str(), keep,
                          g.empty() ? "" : " choice=", g.empty() ? "" : lfQuote(g).c_str());
            g_env->log(b);
        }
        return;
    }
    if (nola::archetype::is_human_class(g_env->className(o)) && g_env->natPark(o, uid))
        return;
    double now = g_env->now();
    auto it = H.u.find(uid);
    bool has = it != H.u.end();
    if (has && now - it->second.t < 5)
        return;
    if (has && it->second.k >= 2)
    {
        if (!it->second.lg)
        {
            it->second.lg = true;
            char b[320];
            std::snprintf(b, sizeof b, "pop.hidnpc act=giveup uid=%lld tries=2 actor=%s keep=%s", uid,
                          lfQuote(name).c_str(), keep);
            g_env->log(b);
        }
        return;
    }
    int k = has ? it->second.k + 1 : 1;
    int via = g_cfg.hidnpcvia == 2 ? 2 : 1;
    if (k == 2)
        via = 3 - via;
    bool ok = via == 2 ? g_env->destroyModel(uid) : g_env->killByUid(uid);
    Hn::U &U = H.u[uid];
    U.t = now;
    U.k = k;
    H.n++;
    char b[512];
    std::snprintf(b, sizeof b, "pop.hidnpc ok=%d act=kill cmd=%s uid=%lld why=%s dist_cm=%.0f maxhp=%.0f actor=%s n=%d",
                  ok ? 1 : 0, via == 2 ? "XDestroyModel" : "XKillNpcByUID", uid,
                  thr ? "threat" : (foc ? "focus" : "near"), d, mh, lfQuote(name).c_str(), H.n);
    g_env->log(b);
}

bool atPool(Id o, bool &pool)
{
    V3 q;
    if (!g_env->loc(o, q))
        return false;
    pool = std::fabs(q.x) < 100 && std::fabs(q.y) < 100;
    return true;
}

void hidMark(Id o)
{
    Alife::HidRec r;
    long long uid = 0;
    if (g_env->guid(o, uid) && uid > 0)
        r.uid = uid;
    atPool(o, r.pool);
    A.hm[o] = r;
}

void hidDrop(Id o)
{
    A.hid.erase(o);
    A.hm.erase(o);
}

void visCheck(Id o)
{
    auto it = A.hm.find(o);
    if (it == A.hm.end())
    {
        hidMark(o);
        return;
    }
    Alife::HidRec &r = it->second;
    long long uid = 0;
    bool hu = g_env->guid(o, uid) && uid > 0;
    bool pool = r.pool;
    bool hl = atPool(o, pool);
    const char *why = nullptr;
    if (hu && r.uid != 0 && uid != r.uid)
        why = "new_uid";
    else if (hl && r.pool && !pool)
        why = "left_pool";
    else if (hl && !pool && !g_env->hiddenFlag(o))
        why = "unhidden";
    long long was = r.uid;
    if (hu)
        r.uid = uid;
    if (hl)
        r.pool = pool;
    if (!why)
        return;
    g_env->setHidden(o, true);
    g_env->setCollision(o, false);
    if (A.inr.count(o))
        inertSet(o, false);
    A.vn++;
    if (A.vn > 20 && A.vn % 50 != 0)
        return;
    char b[512];
    std::snprintf(b, sizeof b, "pop.npcvis why=%s uid=%lld prev_uid=%lld actor=%s cls=%s n=%d", why, hu ? uid : 0, was,
                  lfQuote(g_env->shortName(o)).c_str(), lfQuote(g_env->className(o)).c_str(), A.vn);
    g_env->log(b);
}

void dnUnhideOne(Id o)
{
    if (!A.dnHid.erase(o))
        return;
    if (g_env->valid(o))
    {
        g_env->setHidden(o, false);
        g_env->setCollision(o, true);
    }
    ++A.dnUnhidN;
}

void dnUnhideAll()
{
    if (A.dnHid.empty())
        return;
    for (Id o : A.dnHid)
    {
        if (g_env->valid(o))
        {
            g_env->setHidden(o, false);
            g_env->setCollision(o, true);
        }
        ++A.dnUnhidN;
    }
    A.dnHid.clear();
}

void alifeTick()
{
    g_vsValid = false;
    bool want = g_cfg.alifeoff == 1 && g_env->coop();
    const bool clGate = want && !g_env->isHost() && fl("alifeclgate", 1) == 1;
    Id lp = 0;
    V3 lpAt;
    bool lpOk = g_env->localPawn(lp, lpAt);
    if (lpOk)
    {
        if (A.hasPawn && lp != A.pawn)
        {
            dnUnhideAll();
            A.dnSeen.clear();
            A.dnHidN = 0;
            A.dnUnhidN = 0;
            if (A.off)
            {
                A.off = false;
                A.hid.clear();
                A.hm.clear();
                A.hnCache.clear();
                A.clsHuman.clear();
                A.vkeep.clear();
                clearBlockUids();
                inertClear();
                g_env->log("pop.alife act=reapply why=new_local_pawn");
            }
            double gw = fl("alifeloadgrace", 4.0);
            if (gw > 0)
                A.loadGraceUntil = g_env->now() + gw;
        }
        A.pawn = lp;
        A.hasPawn = true;
    }
    if (!clGate && !A.blockUids.empty())
        clearBlockUids();
    if ((want != A.off || A.dirty) && (lpOk || !want) && g_env->now() >= A.retryAt)
    {
        bool ok1 = g_env->aiFeatures(want, want ? (long long)g_cfg.aimask : AI_ALL);
        bool ok2 = g_env->aLife(want);
        const bool ok = ok1 && ok2;
        if (ok)
        {
            A.off = want;
            A.dirty = false;
            A.fails = 0;
            if (want)
                A.swept = false;
        }
        else
        {
            A.fails++;
            A.dirty = true;
            A.retryAt = g_env->now() + 1.0;
            if (A.fails <= 3 || A.fails % 30 == 0)
            {
                char b[200];
                std::snprintf(b, sizeof b, "pop.alife ok=0 why=cmd_failed ai_ok=%d alife_ok=%d tries=%d", ok1 ? 1 : 0,
                              ok2 ? 1 : 0, A.fails);
                g_env->log(nola::LogLevel::Warn, b);
            }
        }
        if (!want && !A.swept)
        {
            A.swept = true;
            std::vector<Id> ps;
            g_env->pawns(PawnClass::All, ps);
            for (Id o : ps)
            {
                if (o == lp || !g_env->valid(o) || ownBody(o))
                    continue;
                g_env->setHidden(o, false);
                g_env->setCollision(o, true);
                A.shown++;
            }
            A.hid.clear();
            A.hm.clear();
            A.hnCache.clear();
            A.clsHuman.clear();
            A.vkeep.clear();
            dnUnhideAll();
            A.dnSeen.clear();
            clearBlockUids();
            inertClear();
        }
        if (ok)
        {
            char b[256];
            std::snprintf(b, sizeof b, "pop.alife act=%s ok=1 ai_ok=1 alife_ok=1 mask=%s%s",
                          want ? "disable" : "enable", num(g_cfg.aimask).c_str(),
                          want ? "" : (" shown=" + std::to_string(A.shown)).c_str());
            g_env->log(b);
            A.shown = 0;
        }
    }
    if (!want || !lpOk)
    {
        if (!clGate && !A.blockUids.empty())
            clearBlockUids();
        return;
    }
    if (g_cfg.clinert != 1 && !A.inr.empty())
        inertClear();

    const double now = g_env->now();
    const bool doHiddenMaint = (now - A.hiddenMaintAt >= 1.0);
    if (doHiddenMaint)
        A.hiddenMaintAt = now;

    const bool inLoadGrace = A.loadGraceUntil > 0 && now < A.loadGraceUntil;
    const bool deadOwnOn = fl("alifedeadown", 1) == 1;
    const bool deadTwinOn = fl("alifedeadtwin", 1) == 1;
    const double deadR = fl("alifedeadr", 5000.0);
    const double deadR2 = deadR > 0 ? deadR * deadR : 0.0;
    const double deadAge = fl("alifedeadage", 15.0);
    const bool hostLinked = g_env->hostLink() == 1;
    const bool deadGate = !g_env->isHost() && hostLinked && !inLoadGrace && (deadOwnOn || deadTwinOn);
    const Id interacted = g_env->interactedActor();
    if (!g_env->isHost() && (!hostLinked || (!deadOwnOn && !deadTwinOn)))
    {
        dnUnhideAll();
        if (!hostLinked)
            A.dnSeen.clear();
    }

    if (clGate && !A.blockUids.empty())
    {
        for (auto it = A.blockUids.begin(); it != A.blockUids.end();)
        {
            if (g_env->natListedUid(*it))
            {
                it = A.blockUids.erase(it);
                A.blockDirty = true;
            }
            else
                ++it;
        }
    }

    long long nw = 0, total = 0;
    std::vector<std::string> names;
    std::vector<Id> ps;
    g_env->pawns(PawnClass::All, ps);
    std::unordered_set<Id> seen;
    for (Id o : ps)
    {
        if (!g_env->valid(o))
            continue;
        seen.insert(o);
        if (o == lp)
            continue;
        bool alive = g_env->alive(o);
        if (A.hid.count(o) && (ownBody(o) || g_env->natOwn(o) || g_env->natListed(o)))
        {
            hidDrop(o);
            inertSet(o, false);
            if (ownBody(o) || !g_env->hiddenFlag(o))
                g_env->setCollision(o, true);
            if (alive && !g_env->hiddenFlag(o))
                s2m_pop_unmute_audio(o);
            else if (ownBody(o))
                s2m_pop_unpause_anims(o);
        }
        if (doHiddenMaint && A.hid.count(o) && !alive)
        {
            if (!g_env->hiddenFlag(o))
            {
                g_env->setHidden(o, true);
                g_env->setCollision(o, false);
                A.dh++;
                if (A.dh <= 10)
                    g_env->log("pop.alife act=rehide_dead actor=" + lfQuote(g_env->shortName(o)) +
                               " n=" + std::to_string(A.dh));
            }
        }
        if (!alive && A.inr.count(o))
            inertSet(o, false);
        if (!alive)
        {
            const bool claimed = ownBody(o) || g_env->natOwn(o) || g_env->natListed(o);
            std::string storyGuid;
            const bool exempt = claimed || g_env->natStory(o) ||
                                (g_cfg.alifekeepquest == 1 && g_env->storyNpc(o, storyGuid)) ||
                                (interacted != 0 && o == interacted);
            if (exempt || !deadGate)
            {
                if (A.dnHid.count(o))
                    dnUnhideOne(o);
                if (exempt)
                    A.dnSeen.erase(o);
                continue;
            }
            bool hideDead = false;
            long long duid = 0;
            if (deadTwinOn && g_env->guid(o, duid) && duid > 0 && g_env->natListedUid(duid))
            {
                hideDead = true;
            }
            else if (deadOwnOn)
            {
                V3 dq;
                if (g_env->loc(o, dq))
                {
                    const double dx = dq.x - lpAt.x;
                    const double dy = dq.y - lpAt.y;
                    if (deadR2 <= 0.0 || dx * dx + dy * dy <= deadR2)
                    {
                        auto di = A.dnSeen.find(o);
                        if (di == A.dnSeen.end())
                            A.dnSeen.emplace(o, now);
                        else if (now - di->second >= deadAge)
                            hideDead = true;
                    }
                    else
                    {
                        A.dnSeen.erase(o);
                    }
                }
            }
            if (hideDead)
            {
                if (A.dnHid.insert(o).second)
                {
                    g_env->setHidden(o, true);
                    g_env->setCollision(o, false);
                    ++A.dnHidN;
                }
                else if (doHiddenMaint && !g_env->hiddenFlag(o))
                {
                    g_env->setHidden(o, true);
                    g_env->setCollision(o, false);
                }
            }
            else if (A.dnHid.count(o))
            {
                dnUnhideOne(o);
            }
            continue;
        }
        if (A.dnHid.count(o))
            dnUnhideOne(o);
        A.dnSeen.erase(o);
        if (ownBody(o) || g_env->natOwn(o) || g_env->natListed(o))
            continue;
        total++;
        bool keep = false;
        if (g_cfg.alifekeephubs == 1 || g_cfg.alifekeepquest == 1 || g_cfg.vendmir > 0)
        {
            V3 q;
            if (!g_env->loc(o, q))
                continue;
            size_t row;
            double d;
            bool zones = g_cfg.alifekeepnat != 1;
            keep = isHumanCached(o) && ((zones && g_cfg.alifekeephubs == 1 && nearHub(q.x, q.y)) ||
                                        (zones && g_cfg.alifekeepquest == 1 && nearTrade(q.x, q.y)) ||
                                        (g_cfg.vendmir > 0 && vendOf(o, q, row, d)));
        }
        // A quest-tagged actor stays where the scene put it even when it is
        // far from a hub: hiding it made Hermann invisible mid-cutscene and
        // dropped the quest Pseudogiant out of its encounter.
        if (!keep && g_env->natStory(o))
        {
            keep = true;
            A.kept++;
        }
        // A vendor the host flags is kept wherever it stands: one vendor per table
        // row lets a second NPC near the same counter (a bartender a few metres
        // from the anchor) lose the row and be hidden and inerted.
        // Client only (the host never holds a vendor row), and re-asked once a second per actor: the answer needs
        // a reflected GetGUID.
        if (!keep && !g_env->isHost() && isHumanCached(o))
        {
            auto vk = A.vkeep.find(o);
            if (vk == A.vkeep.end() || now - vk->second.at >= kVendKeepTtlS || now < vk->second.at)
            {
                long long vu = 0;
                const bool vend = g_env->guid(o, vu) && vu > 0 && g_env->natVendorUid(vu);
                vk = A.vkeep.insert_or_assign(o, Alife::VKeep{vend, now}).first;
            }
            if (vk->second.vend)
            {
                keep = true;
                A.kept++;
            }
        }
        if (keep && A.hid.count(o))
        {
            hidDrop(o);
            inertSet(o, false);
            g_env->setHidden(o, false);
            g_env->setCollision(o, true);
        }
        if (!keep && !A.hid.count(o) && !inLoadGrace)
        {
            A.hid.insert(o);
            nw++;
            g_env->setHidden(o, true);
            g_env->setCollision(o, false);
            hidMark(o);
            if (names.size() < 4)
                names.push_back(g_env->className(o));
            if (clGate)
            {
                long long uid = 0;
                double mh = 0;
                std::string note;
                if (hnCatCached(o, uid, mh, note) == HN_COMMON && uid > 0 && A.blockUids.insert(uid).second)
                    A.blockDirty = true;
            }
        }
        else if (doHiddenMaint && !keep && A.hid.count(o) && g_cfg.npcvis == 1)
            visCheck(o);
        if (A.hid.count(o) && g_cfg.clinert == 1)
        {
            if (doHiddenMaint || !A.inr.count(o))
                inertSet(o, true);
        }
        if (doHiddenMaint && A.hid.count(o))
            hnSafe(o, lpAt);
    }
    for (auto it = A.hid.begin(); it != A.hid.end();)
    {
        if (!seen.count(*it))
        {
            inertSet(*it, false);
            A.hm.erase(*it);
            A.hnCache.erase(*it);
            A.clsHuman.erase(*it);
            it = A.hid.erase(it);
        }
        else
            ++it;
    }
    for (auto it = A.vkeep.begin(); it != A.vkeep.end();)
        it = !seen.count(it->first) ? A.vkeep.erase(it) : std::next(it);
    for (auto it = A.dnHid.begin(); it != A.dnHid.end();)
        it = !seen.count(*it) ? A.dnHid.erase(it) : std::next(it);
    for (auto it = A.dnSeen.begin(); it != A.dnSeen.end();)
        it = !seen.count(it->first) ? A.dnSeen.erase(it) : std::next(it);
    for (auto it = A.hnCache.begin(); it != A.hnCache.end();)
    {
        if (!seen.count(it->first))
        {
            A.clsHuman.erase(it->first);
            it = A.hnCache.erase(it);
        }
        else
            ++it;
    }
    if (clGate)
        pushBlockUids();
    A.total = total;
    if (nw > 0)
    {
        A.hidden += nw;
        std::string nm;
        for (size_t i = 0; i < names.size(); ++i)
            nm += (i ? "," : "") + names[i];
        char b[512];
        std::snprintf(b, sizeof b, "pop.alife act=hide hidden=%lld alive_local=%lld total_hidden=%lld classes=%s", nw,
                      total, A.hidden, lfQuote(nm).c_str());
        g_env->log(b);
    }
}

std::string orphGone(long long g, bool hasG, Id ho, const std::string &hname, double hd, double now)
{
    if (!hasG || g <= 0)
        return " alife_act=hide_only alife_why=no_guid";
    for (int v = 0; v < g_env->bodyViews(); ++v)
    {
        Body bodies[2] = {g_env->target(v), g_env->puppet(v)};
        for (const Body &B : bodies)
            if (B.hasUid && B.uid == g && B.ok)
                return " alife_act=hide_only alife_why=adopted_body uid=" + std::to_string(g);
    }
    if (O.back.count(g))
        return " alife_act=hide_only alife_why=prev_returned uid=" + std::to_string(g);
    auto it = O.gone.find(g);
    if (it != O.gone.end() && (it->second.key == O.key || now - it->second.t < 60))
    {
        O.back.insert(g);
        char b[400];
        std::snprintf(b, sizeof b, "pop.orphan act=returned uid=%lld age_s=%.0f actor=%s", g, now - it->second.t,
                      lfQuote(hname).c_str());
        g_env->log(b);
        return " alife_act=hide_only alife_why=returned uid=" + std::to_string(g);
    }
    O.gone[g] = {now, O.key};
    bool v2 = g_cfg.orphvia == 2;
    std::string via = v2 ? "kill_despawn" : "destroy_model";
    bool ok = true;
    std::string err;
    if (!v2)
        ok = g_env->destroyModel(g);
    else
    {
        Id lp;
        V3 lpAt;
        if (!g_env->localPawn(lp, lpAt) || hd < 0)
        {
            ok = false;
            err = "no_local_pawn";
        }
        else
        {
            double R = hd * 100 + 300;
            std::vector<Id> hs;
            g_env->pawns(PawnClass::Humans, hs);
            for (Id o : hs)
            {
                if (o == ho || !g_env->valid(o) || g_env->alive(o))
                    continue;
                V3 q;
                if (!g_env->loc(o, q))
                    continue;
                if (std::fabs(q.x) < 100 && std::fabs(q.y) < 100)
                    continue;
                if ((q.x - lpAt.x) * (q.x - lpAt.x) + (q.y - lpAt.y) * (q.y - lpAt.y) <= (R + 500) * (R + 500))
                {
                    ok = false;
                    err = "nearby_corpse_" + std::to_string((long long)std::floor(R + 500)) + "cm";
                    break;
                }
            }
            if (ok)
                ok = g_env->killByUid(g) && g_env->despawnDeadAtRadius(R);
        }
    }
    if (!ok)
        O.back.insert(g);
    return " alife_act=remove alife_ok=" + std::string(ok ? "1" : "0") + " alife_via=" + via +
           " uid=" + std::to_string(g) + (ok || err.empty() ? "" : " alife_err=" + lfQuote(err));
}

void orphSweep()
{
    int mode = (int)g_cfg.orphsweep;
    if (mode != 1 && mode != 2)
        return;
    int nbv = std::max(g_env->bodyViews(), 1);
    std::vector<Body> Ts((size_t)nbv), Ps((size_t)nbv);
    for (int v = 0; v < nbv; ++v)
    {
        Ts[(size_t)v] = g_env->target(v);
        Ps[(size_t)v] = g_env->puppet(v);
    }
    const Body &T = Ts[0];
    std::string wkey;
    bool hasW = g_env->worldKey(wkey);
    if (!O.ready || hasW != O.hasKey || (hasW && wkey != O.key))
    {
        O.hasKey = hasW;
        O.key = wkey;
        O.ready = true;
        O.ra.clear();
        O.ru.clear();
        O.guid.clear();
        O.pid.clear();
        O.np.clear();
        O.proof = 0;
        O.pidBad = false;
        O.done.clear();
        O.back.clear();
        O.swept = false;
        O.lastMode = 0;
        O.lastAllPup = false;
        O.lastSweepAt = 0;
        O.hasLastLp = false;
        O.lastLp = {0, 0, 0};
    }
    double now = g_env->now();
    std::unordered_set<Id> keep;
    bool regChanged = false;
    struct KB
    {
        const Body *b;
        const char *kind;
    };
    std::vector<KB> kbs;
    for (int v = 0; v < nbv; ++v)
    {
        kbs.push_back({&Ts[(size_t)v], "target"});
        kbs.push_back({&Ps[(size_t)v], "puppet"});
    }
    for (auto &kb : kbs)
    {
        const Body &b = *kb.b;
        if (!b.ok || !g_env->valid(b.pawn))
            continue;
        keep.insert(b.pawn);
        if (O.ra.count(b.pawn))
            continue;
        regChanged = true;
        O.ra[b.pawn] = kb.kind;
        if (b.hasUid)
        {
            O.ru[b.pawn] = b.uid;
            O.guid[b.uid] = kb.kind;
        }
        long long id = 0;
        bool hasId = g_env->protoId(b.pawn, id) && id > 0;
        if (hasId)
            O.pid[kb.kind] = id;
        g_env->log(
            std::string("pop.orphan act=register kind=") + kb.kind + " actor=" + lfQuote(g_env->shortName(b.pawn)) +
            " uid=" + (b.hasUid ? std::to_string(b.uid) : "nil") + " proto=" + (hasId ? std::to_string(id) : "nil"));
    }
    bool tOk = T.ok && g_env->valid(T.pawn);
    bool tkLost = O.tk && !tOk;
    if (tkLost || regChanged)
        O.swept = false;
    if (tkLost)
        O.at = 0;
    O.tk = tOk;
    if (now < O.at)
        return;
    if (g_cfg.bodysafe == 1 && !g_env->worldOpen())
        return;
    bool pend = g_env->clPending();
    for (int v = 0; v < nbv; ++v)
        pend = pend || Ts[(size_t)v].spawnPending || Ps[(size_t)v].spawnPending;
    if (pend)
        return;
    bool allPup = true;
    for (int v = 0; v < nbv; ++v)
        if (g_env->bodyViewLive(v) && !(Ps[(size_t)v].ok && g_env->valid(Ps[(size_t)v].pawn)))
            allPup = false;
    Id lpId;
    V3 lpAt;
    bool hasLp = g_env->localPawn(lpId, lpAt);
    const bool moved = hasLp && (!O.hasLastLp || ((lpAt.x - O.lastLp.x) * (lpAt.x - O.lastLp.x) +
                                                  (lpAt.y - O.lastLp.y) * (lpAt.y - O.lastLp.y)) > 1500.0 * 1500.0);
    if (O.swept && !tkLost && !regChanged && mode == O.lastMode && allPup == O.lastAllPup && !moved &&
        now - O.lastSweepAt < 15.0)
        return;
    O.swept = true;
    O.lastMode = mode;
    O.lastAllPup = allPup;
    O.lastSweepAt = now;
    O.hasLastLp = hasLp;
    if (hasLp)
        O.lastLp = lpAt;
    O.at = now + std::max(g_cfg.orphsec, 1.0);
    bool pidOk = !O.pidBad && O.proof >= 3;
    struct Hit
    {
        Id o;
        std::string name, kind, why;
        bool alive;
        double mh, d;
        long long g;
        bool hasG;
    };
    std::vector<Hit> hits;
    int samples = 0;
    std::vector<Id> hs;
    g_env->pawns(PawnClass::Humans, hs);
    for (Id o : hs)
    {
        if (!g_env->valid(o))
            continue;
        if (keep.count(o))
            continue;
        auto dn = O.done.find(o);
        if (dn != O.done.end() && dn->second == mode)
            continue;
        if (g_env->natOwn(o))
            continue;
        double mh;
        if (!g_env->maxHp(o, mh))
            continue;
        const char *kind = nullptr;
        if (mh >= 4000 && mh <= (g_cfg.orphsave == 1 ? 6500 : 6000))
            kind = "target";
        else if (mh >= 90000)
            kind = "puppet";
        bool alive = g_env->alive(o);
        if (kind && (long long)hits.size() >= std::max<long long>((long long)g_cfg.orphmax, 1))
            continue;
        std::string name = g_env->shortName(o);
        if (!kind)
        {
            if (alive && !pidOk && !O.pidBad && (O.pid.count("target") || O.pid.count("puppet")) && samples < 3 &&
                !O.np.count(o))
            {
                samples++;
                O.np.insert(o);
                long long id;
                if (g_env->protoId(o, id) && id > 0)
                {
                    bool ours = (O.pid.count("target") && id == O.pid["target"]) ||
                                (O.pid.count("puppet") && id == O.pid["puppet"]);
                    if (ours)
                    {
                        O.pidBad = true;
                        g_env->log("pop.orphan act=proto_off proto=" + std::to_string(id) + " actor=" + lfQuote(name) +
                                   " maxhp=" + num(mh));
                    }
                    else
                    {
                        O.proof++;
                        if (O.proof == 3)
                            g_env->log("pop.orphan act=proto_on target_proto=" +
                                       (O.pid.count("target") ? std::to_string(O.pid["target"]) : std::string("nil")) +
                                       " puppet_proto=" +
                                       (O.pid.count("puppet") ? std::to_string(O.pid["puppet"]) : std::string("nil")));
                    }
                }
            }
            continue;
        }
        V3 q;
        if (!g_env->loc(o, q))
            continue;
        if (std::fabs(q.x) < 100 && std::fabs(q.y) < 100)
            continue;
        std::string kd = kind, why;
        long long hitG = 0;
        bool hasHitG = false;
        auto ra = O.ra.find(o);
        if (ra != O.ra.end() && ra->second == kd)
            why = "prev_adopted";
        else if (alive)
        {
            long long g = 0;
            bool hasG = g_env->guid(o, g);
            auto gi = O.guid.find(g);
            if (hasG && gi != O.guid.end() && gi->second == kd)
            {
                why = "guid_" + std::to_string(g);
                hitG = g;
                hasHitG = true;
            }
            else if (pidOk)
            {
                long long id;
                if (g_env->protoId(o, id) && id > 0 && O.pid.count(kd) && id == O.pid[kd])
                    why = "proto_" + std::to_string(id);
            }
            if (why.empty() && g_cfg.orphsave == 1 && hasG)
            {
                const Body *Bp = nullptr;
                for (int v = 0; v < nbv && !Bp; ++v)
                {
                    const Body &c = kd == "target" ? Ts[(size_t)v] : Ps[(size_t)v];
                    if (c.ok && g_env->valid(c.pawn))
                        Bp = &c;
                }
                if (Bp)
                {
                    const Body &B = *Bp;
                    std::string m1 = g_env->meshName(o, "Mesh"), m2 = g_env->meshName(B.pawn, "Mesh");
                    if (!m1.empty() && (m1 == m2 || kd == "puppet"))
                    {
                        why = "save_leftover";
                        hitG = g;
                        hasHitG = true;
                        O.guid[g] = kd;
                    }
                }
            }
        }
        if (why.empty())
            continue;
        if (kd == "puppet" && !allPup)
            continue;
        double d = hasLp ? std::sqrt((q.x - lpAt.x) * (q.x - lpAt.x) + (q.y - lpAt.y) * (q.y - lpAt.y)) / 100 : -1;
        Hit h{o, name, kd, why, alive, mh, d, hitG, hasHitG};
        auto ru = O.ru.find(o);
        if (ru != O.ru.end())
        {
            h.g = ru->second;
            h.hasG = true;
        }
        hits.push_back(h);
    }
    for (Hit &h : hits)
    {
        O.done[h.o] = mode;
        O.n++;
        std::string act;
        if (mode == 2)
        {
            act = "dry_run=1 plan=hide_nocoll_nointer";
            if (g_cfg.orphrm == 2)
                act += "_destroy";
            else if (g_cfg.orphrm == 3)
                act += "_alife uid=" + (h.hasG ? std::to_string(h.g) : std::string("nil"));
        }
        else
        {
            bool okH = g_env->setHidden(h.o, true);
            bool okC = g_env->setCollision(h.o, false);
            bool okI = g_env->setInteractionOff(h.o);
            act = "hidden=" + std::string(okH ? "1" : "0") + " nocoll=" + (okC ? "1" : "0") +
                  " nointer=" + (okI ? "1" : "0");
            if (g_cfg.orphrm == 2)
                act += std::string(" destroyed=") + (g_env->destroyActor(h.o) ? "1" : "0");
            if (g_cfg.orphrm == 3)
                act += orphGone(h.g, h.hasG, h.o, h.name, h.d, now);
        }
        if (O.n <= 30 || O.n % 50 == 0)
        {
            char b[700];
            std::snprintf(b, sizeof b,
                          "pop.orphan act=sweep kind=%s why=%s alive=%d maxhp=%.0f dist_cm=%.0f actor=%s %s total=%d",
                          h.kind.c_str(), lfQuote(h.why).c_str(), h.alive ? 1 : 0, h.mh, h.d >= 0 ? h.d * 100 : -1.0,
                          lfQuote(h.name).c_str(), act.c_str(), O.n);
            g_env->log(b);
        }
    }
}

void qfScan(double px, double py, double pz, std::vector<Cont> &out)
{
    std::vector<Cont> all;
    g_env->containers(all);
    double r2 = g_cfg.qfallr * g_cfg.qfallr;
    for (const Cont &c : all)
        if ((c.x - px) * (c.x - px) + (c.y - py) * (c.y - py) <= r2 && c.z <= pz + 300 && c.z >= pz - 30000)
            out.push_back(c);
}

void qfFix(const Cont &c)
{
    int k = F.fix[c.id] + 1;
    if (k > 3)
        return;
    F.fix[c.id] = k;
    bool frz = g_env->simPhysicsOff(c.id);
    double feet = F.pz - 90;
    bool hit = false;
    double iz = 0;
    bool ran = g_env->trace(c.x, c.y, F.pz + 50, c.x, c.y, F.pz - 1000, hit, iz);
    double tz;
    std::string how;
    if (ran && hit && iz >= feet - 300 && iz <= feet + 150)
    {
        tz = iz + g_cfg.qfallup;
        how = "trace_floor";
    }
    else
    {
        tz = feet + g_cfg.qfallup;
        how = !ran ? "feet_trace_fail" : (hit ? "feet_trace_oob" : "feet_no_floor");
    }
    bool ok = g_env->setLoc(c.id, c.x, c.y, tz);
    F.base[c.id] = {c.x, c.y, tz};
    std::string m = g_env->meshName(c.id, "MeshComponent");
    if (m.empty())
        m = "?";
    char b[600];
    std::snprintf(b, sizeof b, "pop.qfall ok=%d phys_off=%d why=%s how=%s drop_cm=%.0f z_cm=%.0f mesh=%s n=%d",
                  ok ? 1 : 0, frz ? 1 : 0, lfQuote(F.why).c_str(), how.c_str(), F.pz - c.z, tz, lfQuote(m).c_str(), k);
    g_env->log(b);
}

void qfTick()
{
    if (g_cfg.qfall != 1)
    {
        F = QF();
        return;
    }
    Id lp;
    V3 at;
    if (!g_env->localPawn(lp, at))
    {
        F = QF();
        return;
    }
    if (g_env->inventoryOpen())
        qfArm("inventory");
    if (!F.active)
        return;
    double now = g_env->now();
    if (now > F.untilT || F.pa != lp)
    {
        F = QF();
        return;
    }
    std::vector<Cont> cs;
    qfScan(F.px, F.py, F.pz, cs);
    for (const Cont &c : cs)
    {
        auto b = F.base.find(c.id);
        bool isNew = b == F.base.end() || (b->second.x - c.x) * (b->second.x - c.x) +
                                                  (b->second.y - c.y) * (b->second.y - c.y) +
                                                  (b->second.z - c.z) * (b->second.z - c.z) >
                                              100.0 * 100.0;
        if (isNew && c.z < F.pz - g_cfg.qfalldz)
            qfFix(c);
    }
}

} // namespace

size_t loadVendorRows(const std::string &tsv)
{
    g_rows.clear();
    g_rowsLoaded = true;
    std::map<long long, std::vector<std::string>> cols;
    for (const std::string &ln : lines(tsv))
    {
        auto c = splitTab(ln);
        if (c.size() < 5 || c[0] != "srows")
            continue;
        if (c[1].size() < 2 || c[2].size() < 2)
            continue;
        long long i = std::atoll(c[1].c_str() + 1), j = std::atoll(c[2].c_str() + 1);
        if (i < 1 || j < 1 || j > 5)
            continue;
        auto &r = cols[i];
        if (r.size() < 5)
            r.resize(5);
        r[j - 1] = c[4];
    }
    for (auto &kv : cols)
    {
        const auto &r = kv.second;
        g_rows.push_back({std::atof(r[0].c_str()), std::atof(r[1].c_str()), std::atof(r[2].c_str()), r[3], r[4]});
    }
    buildBuckets();
    g_vsValid = false;
    g_vs.clear(); // VEnt::row indexes g_rows; a re-entrant vendSet() must not hand out the old table's rows
    return g_rows.size();
}

size_t vendorRowCount()
{
    return g_rows.size();
}

bool vendorNear(double x, double y, double z, double r, VendHit &out)
{
    if (!g_env || r <= 0)
        return false;
    V3 q;
    q.x = x;
    q.y = y;
    q.z = z;
    size_t row = 0;
    double d = 0;
    if (!vendorAt(q, r, row, d))
        return false;
    out.kind = g_rows[row].kind;
    out.obj = g_rows[row].obj;
    out.dist = d;
    return true;
}

bool nearHub(double x, double y)
{
    for (const auto &h : s2m::hubs::kHubs)
    {
        double dx = x - h.x, dy = y - h.y;
        if (dx * dx + dy * dy < HUB_R * HUB_R)
            return true;
    }
    return false;
}

bool nearTrade(double x, double y)
{
    ensureTrade();
    double r2 = g_cfg.alifetrader * g_cfg.alifetrader;
    for (auto &p : A.trade)
    {
        double dx = x - p.first, dy = y - p.second;
        if (dx * dx + dy * dy < r2)
            return true;
    }
    return false;
}

bool isHiddenLocal(Id p)
{
    return A.hid.count(p) != 0;
}

bool isVendor(Id p, double *distCm)
{
    if (!g_env)
        return false;
    V3 q;
    if (!g_env->loc(p, q))
        return false;
    size_t row;
    double d;
    const bool tabled = vendOf(p, q, row, d);
    // The released-copy lookup scans the copy list, so it only runs once the pawn would count as a vendor.
    if ((!tabled && !g_env->isDynamicVendor(p)) || g_env->natVendorReleased(p))
        return false;
    if (distCm)
        *distCm = tabled ? d : 0.0;
    return true;
}

void vendorIds(std::vector<Id> &out)
{
    if (!g_env)
        return;
    for (const auto &kv : vendSet())
        out.push_back(kv.first);
}

bool vendSkip(Id p)
{
    V3 q;
    if (!g_env->loc(p, q))
        return false;
    size_t row = 0;
    double d = 0;
    bool v = vendOf(p, q, row, d);
    bool skip = false;
    std::string kv;
    if (v)
    {
        skip = true;
        char b[256];
        std::snprintf(b, sizeof b, "why=vendor kind=%s obj=%s dist_cm=%.0f", lfQuote(g_rows[row].kind).c_str(),
                      lfQuote(g_rows[row].obj).c_str(), d);
        kv = b;
    }
    else if (g_env->isDynamicVendor(p))
    {
        skip = true;
        kv = "why=dynamic_vendor";
    }
    else if (g_cfg.vendmir == 2 && (nearHub(q.x, q.y) || nearTrade(q.x, q.y)))
    {
        skip = true;
        kv = "why=hub_or_trade vendmir=2";
    }
    if (skip)
    {
        char k[64];
        std::snprintf(k, sizeof k, "%.0f,%.0f", q.x / 500, q.y / 500);
        if (!g_vl.count(k))
        {
            g_vl.insert(k);
            char b[512];
            std::snprintf(b, sizeof b, "pop.vend_skip %s x=%.0f y=%.0f z=%.0f", kv.c_str(), q.x, q.y, q.z);
            g_env->log(b);
        }
    }
    return skip;
}

bool ownBody(Id p)
{
    if (g_env->ownBodyBase(p))
        return true;
    return g_cfg.vendmir > 0 && g_env->isHost() && vendSkip(p);
}

QRes qgDead(QGuard &G, const QSense &s, bool rebase)
{
    QRes r;
    if (g_cfg.qdead != 1)
    {
        G = QGuard();
        return r;
    }
    double now = g_env->now();
    // A pawn that reads dead while a god hold keeps it unkillable is blinking, not dying: give it 0.2 s from the
    // first such sample. A new pawn starts with a fresh allowance.
    if (s.pawn != G.godPawn)
    {
        G.godPawn = s.pawn;
        G.godN = 0;
    }
    const bool raw = !s.alive || (s.hasHp && s.hp <= 0);
    if (!raw || !s.godHeld)
        G.godN = 0;
    else if (G.godN++ == 0)
        G.godAt = now;
    const bool held = raw && s.godHeld && (G.godN < 2 || now - G.godAt <= 0.2);
    const bool dead = (raw && !held) || s.ndDead;
    bool down = s.lifeDown;
    if (held && !dead && !down)
    {
        r.skip = true;
        return r;
    }
    if (dead || down)
    {
        if (!G.active || G.pawn != s.pawn)
        {
            const int godN = G.godN;
            const double godAt = G.godAt;
            const Id godPawn = G.godPawn;
            G = QGuard();
            G.godN = godN;
            G.godAt = godAt;
            G.godPawn = godPawn;
            G.active = true;
            G.pawn = s.pawn;
            G.at = now;
            g_env->log(std::string("pop.qdead act=hold why=") + (dead ? "dead" : "downed"));
        }
        if (dead)
            G.dead = true;
        G.hasOk = false;
        r.skip = true;
        r.dropPending = true;
        return r;
    }
    if (!G.active)
        return r;
    std::string why;
    if (G.pawn != s.pawn)
        why = "new_pawn";
    else
    {
        if (!G.hasOk)
        {
            G.hasOk = true;
            G.ok = now;
        }
        if (now - G.ok < g_cfg.qmset)
        {
            r.skip = true;
            return r;
        }
        why = G.dead ? "same_pawn_after_death" : "stood_up";
    }
    QGuard old = G;
    G = QGuard();
    if (rebase && (old.dead || old.pawn != s.pawn))
        r.rebase = true;
    char b[400];
    std::snprintf(b, sizeof b, "pop.qdead act=resume why=%s rebase=%d dur_s=%.0f", why.c_str(), r.rebase ? 1 : 0,
                  now - old.at);
    g_env->log(b);
    return r;
}

void qfArm(const char *why)
{
    if (g_cfg.qfall != 1)
        return;
    Id lp;
    V3 q;
    if (!g_env->localPawn(lp, q))
        return;
    double now = g_env->now();
    if (F.active && F.pa == lp && now <= F.untilT)
    {
        F.untilT = std::max(F.untilT, now + g_cfg.qfallwin);
        return;
    }
    F = QF();
    F.active = true;
    F.pa = lp;
    F.px = q.x;
    F.py = q.y;
    F.pz = q.z;
    F.at = now;
    F.untilT = now + g_cfg.qfallwin;
    F.why = why;
    std::vector<Cont> cs;
    qfScan(q.x, q.y, q.z, cs);
    for (const Cont &c : cs)
        F.base[c.id] = {c.x, c.y, c.z};
}

void init(Env *env)
{
    g_env = env;
    A = Alife();
    O = Orph();
    F = QF();
    g_beat = 0;
    g_vsValid = false;
    g_vs.clear();
    g_vsReenterLogged = false;
    g_vl.clear();
    g_rowsLoaded = false;
    g_rows.clear();
    g_bucket.clear();
    loadCfg();
}

void shutdown()
{
    if (g_env)
        clearBlockUids();
    g_env = nullptr;
}

void tick1000()
{
    if (!g_env)
        return;
    loadCfg();
    g_beat++;
    auto run_guard = [&](const char *name, int &cnt, auto &&fn) {
        try
        {
            fn();
        }
        catch (...)
        {
            const int n = ++cnt;
            if (n <= 5 || n % 50 == 0)
                g_env->log(nola::LogLevel::Error,
                           std::string("pop.err act=") + name + " err=exception n=" + std::to_string(n));
        }
    };
    static int eOrph = 0, eAlife = 0, eQf = 0;
    run_guard("orphSweep", eOrph, [] { orphSweep(); });
    if (!A.fastActive && g_beat % 2 == 0)
        run_guard("alifeTick", eAlife, [] { alifeTick(); });
    run_guard("qfTick", eQf, [] { qfTick(); });
}

void tickAlifeFast()
{
    if (!g_env)
        return;
    A.fastActive = true;
    loadCfg();
    // Leaving co-op (or switching the feature off) still has the re-enable to deliver and retry.
    if (!A.off && !A.dirty && (g_cfg.alifeoff != 1 || !g_env->coop()))
        return;
    static int eAlifeFast = 0;
    try
    {
        alifeTick();
    }
    catch (...)
    {
        const int n = ++eAlifeFast;
        if (n <= 5 || n % 50 == 0)
            g_env->log(nola::LogLevel::Error,
                       std::string("pop.err act=alifeFast err=exception n=") + std::to_string(n));
    }
}

} // namespace s2m_pop
