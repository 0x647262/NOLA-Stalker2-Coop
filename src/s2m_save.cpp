#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "s2m_save.h"
#include "s2m_text.h"
#include "s2m_vault.h"
#include "s2m_worn.h"
#include "s2m_equip_parse.h"
#include "nola_diag.h"
#include "nola_fmt.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <unordered_set>

namespace s2m_save
{
namespace
{
struct Row
{
    int seq = 0;
    std::string guid;
    int tot = 0;
    std::string sig;
    std::string cid = "-";
    std::optional<std::string> wc;
    std::optional<double> clk;
    std::string wp = "-";
    std::string hguid = "-";
};
struct Sv
{
    struct PendingRec
    {
        uint64_t seq = 0;
        int n = 0;
        std::string wp = "-";
        std::string ap;
        std::string cid = "-";
        std::optional<std::string> wc;
        std::string pos;
        double at = 0;
    };
    bool made = false;
    std::vector<Row> rows;
    int seq = 0;
    bool dirty = false;
    std::optional<std::map<std::string, std::string>> base;
    std::vector<std::string> names;
    std::optional<double> tickAt;
    uint64_t scanSeq = 0;
    std::optional<PendingRec> recPend;
};
struct Snapshot
{
    Counts items;
    double money = 0;
    Id addr = 0;
    double at = 0;
    bool skip = false;
    std::optional<std::set<std::string>> qt;
    std::optional<std::string> sxId;
    bool fresh = false;
    std::optional<s2m_worn::Worn> worn;
    bool wornDone = false;
    std::vector<std::pair<int, std::string>> reEq;
};
struct SvPend
{
    double at = 0;
    Id addr = 0;
};
struct Sx
{
    double at = 0;
    std::string cid;
    int kh = 0;
    int tries = 0;
    std::string s = "snap";
    std::optional<std::string> id;
    bool inst = false;
    std::optional<double> t;
    double logAt = 0;
    std::optional<std::string> s0;
    bool fresh = false;
};
struct Res
{
    int give = 0, take = 0;
    long long money = 0;
};
struct Give
{
    std::string sid;
    int n = 0;
};
struct EqDiff
{
    std::string sid;
    int d = 0;
    bool mag = false;
};
struct Wp
{
    std::string id, cid;
    int hs = 0, kh = -1;
    double at = 0;
    bool asked = false;
};
struct Early
{
    int n = 0, kh = -1;
    std::string guid;
    double at = 0;
    bool his = false;
    bool rearmed = false;
    bool completed = false;
};
struct Wsp
{
    std::string key, file, guid, cid;
    int kh = -1, hs = -1;
    int seq = 0;
    double at = 0;
    bool run = false;
};
struct N7
{
    bool made = false;
    std::string stage = "idle";
    int hl = 0, hs = 0;
    std::map<std::string, double> rw;
    std::set<std::string> keep;
    std::optional<std::string> tag;
    bool pathInit = false;
    std::optional<std::string> path;
    std::optional<Id> addr;
    bool lostPawn = false;
    double lostPawnAt = -1e9;
    int hldReloadSeq = 0;
    bool hldReloadPend = false;
    std::optional<double> pend;
    // The vault load of the current pawn epoch was started early (pendEarly) / already ran (pendLoaded).
    bool pendEarly = false;
    bool pendLoaded = false;
    double pendProbeAt = -1e9; // last envelope probe of the early load (at most one per second)
    bool first = false;
    std::optional<SvPend> sv;
    std::optional<int> kh;
    bool sxLd = false;
    std::optional<std::string> sig;
    double pollAt = 0;
    std::optional<long long> g;
    std::optional<std::string> cid;
    std::optional<int> sess;
    bool shared = false;
    bool warned = false;
    std::optional<Snapshot> snap;
    bool qiReset = false;
    std::optional<double> heldAt;
    double t = 0;
    Res res;
    std::vector<Give> give;
    std::string next;
    int done = 0;
    std::optional<double> svPend;
    bool svGo = false;
    bool svDie = false;
    bool bootGo = false;
    bool dieGo = false;
    std::optional<std::string> goSeq;
    std::optional<int> hldSeen;
    std::optional<double> hldPendingAt;
    std::string hostinvPendWhy;
    std::optional<double> hostinvPendAt;
    int hostinvPendHl = 0;
    double hostinvLoadAt = -1e9;
    Id hostinvLoadPawn = 0;
    bool hostinvSawUnload = false;
    std::optional<Early> early;
    bool again = false;
    int hldN = 0, hldKh = -1;
    std::string hldGuid = "none";
    std::optional<Sx> sx;
    std::optional<Wp> wp;
    std::optional<Wsp> wsp;
    std::string wspLast;
    std::string wspSeenFile;
    double wspSeenAt = 0;
    bool wspWarned = false;
    double wspPollAt = -1e9;
    bool wspWake = false;
    std::string wspCheckedFile;
    double hsvAt = -1;
    int hsvN = 0;
    int hsvKhT = -1;
    int hsvKhA = -1;
    std::optional<std::string> hsvSigT;
    std::optional<std::string> hsvSigA;
    struct WpJob
    {
        uint64_t seq = 0;
        int hs = 0;
        int kh = 0;
        bool forLoad = false;
        bool hadWant = false;
        bool bumpHl = false;
        uint64_t gen = 0;
    };
    bool wpFreezing = false;
    uint64_t wpGen = 0;
    std::deque<WpJob> wpJobs;
    double cidPollAt = -1e9;
    bool tlInit = false;
    std::string tlCid;
    int tlKh = -1;
    bool tlBusy = false;
    // Readiness logs are held until the vault host load for this settle has unpacked the save, so they never
    // publish the quest_log.txt event count that was on disk before the load.
    bool readyLogPend = false;
    bool loadLogPend = false;
};
struct Join
{
    std::optional<Id> addr;
    std::optional<std::string> want;
    std::optional<int> sess;
    std::optional<double> waitT;
    std::optional<int> tries;
    double untilT = 0;
    bool oldLeashWarned = false;
};
struct Kit
{
    std::optional<Id> addr;
    double at = 0;
    bool done = false;
};
struct EqEntry
{
    std::string kind;
    std::optional<std::string> ammo;
    std::optional<int> max;
};
struct EqTables
{
    bool loaded = false;
    bool none = false;
    std::map<std::string, EqEntry> tab;
    std::vector<std::string> list;
};

Env *E = nullptr;
QState Q;
N7 N;
Sv V;
Join J;
Kit KT;
EqTables EQ;
std::unordered_set<std::string> liveEquipSids_;
std::vector<std::string> LOOT;
uint64_t pairSerial = 0;
uint64_t uiDeferSerial = 0;
double csSpawnAt = -1e9;
int errs = 0;
const char *CSFMT = "#S2CA 1";

using nola::fmt;
void L(const std::string &s)
{
    E->log(s);
}
void Ld(const std::string &s)
{
    E->log(nola::LogLevel::Debug, s);
}
void Lw(const std::string &s)
{
    E->log(nola::LogLevel::Warn, s);
}
using nola::lf_q;
enum class JoinHostStatus : uint8_t
{
    Unknown = 0,
    Idle,
    Refused,
    Packaged,
    Served,
    PackedWorld,
    WorldRefused,
};
JoinHostStatus parseJoinHostStatus(std::string_view s)
{
    if (s == "idle")
        return JoinHostStatus::Idle;
    if (s.rfind("refused:", 0) == 0)
        return JoinHostStatus::Refused;
    if (s.rfind("packaged ", 0) == 0)
        return JoinHostStatus::Packaged;
    if (s.rfind("served ", 0) == 0)
        return JoinHostStatus::Served;
    if (s.rfind("packed world ", 0) == 0)
        return JoinHostStatus::PackedWorld;
    if (s.rfind("world refused:", 0) == 0)
        return JoinHostStatus::WorldRefused;
    return JoinHostStatus::Unknown;
}
double fl(const char *k, double def = 0)
{
    return E->flag(k, def);
}
bool on(const char *k, double def = 0)
{
    return fl(k, def) == 1;
}
bool client()
{
    return !E->isHost();
}
double now()
{
    return E->now();
}
std::string tb(bool b)
{
    return b ? "true" : "false";
}
std::string ts(const std::optional<std::string> &s)
{
    return s ? *s : std::string("nil");
}
std::string ti(const std::optional<int> &v)
{
    return v ? std::to_string(*v) : std::string("nil");
}
std::string sub8(const std::string &s)
{
    return s.substr(0, 8);
}
bool isw(char c)
{
    return std::isalnum((unsigned char)c) != 0;
}
bool isd(char c)
{
    return c >= '0' && c <= '9';
}
bool isx(char c)
{
    return std::isxdigit((unsigned char)c) != 0;
}

std::string trimLine(std::string s)
{
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n'))
        s.pop_back();
    return s;
}
std::vector<std::string> lines(const std::string &d)
{
    std::vector<std::string> out;
    size_t p = 0;
    while (p < d.size())
    {
        size_t e = d.find('\n', p);
        std::string ln = d.substr(p, e == std::string::npos ? std::string::npos : e - p);
        if (!ln.empty() && ln.back() == '\r')
            ln.pop_back();
        out.push_back(ln);
        if (e == std::string::npos)
            break;
        p = e + 1;
    }
    return out;
}
std::string join(const std::vector<std::string> &v, const char *sep, size_t first = 0, size_t last = (size_t)-1)
{
    std::string o;
    for (size_t i = first; i < v.size() && i < last; ++i)
    {
        if (i > first)
            o += sep;
        o += v[i];
    }
    return o;
}

struct Cur
{
    const std::string &s;
    size_t p = 0;
    bool digits(std::string *out = nullptr, bool neg = false)
    {
        size_t b = p;
        if (neg && p < s.size() && s[p] == '-')
            ++p;
        size_t d0 = p;
        while (p < s.size() && isd(s[p]))
            ++p;
        if (p == d0)
        {
            p = b;
            return false;
        }
        if (out)
            *out = s.substr(b, p - b);
        return true;
    }
    bool word(std::string *out = nullptr)
    {
        size_t b = p;
        while (p < s.size() && isw(s[p]))
            ++p;
        if (p == b)
            return false;
        if (out)
            *out = s.substr(b, p - b);
        return true;
    }
    bool ch(char c)
    {
        if (p < s.size() && s[p] == c)
        {
            ++p;
            return true;
        }
        return false;
    }
};

std::optional<std::string> bCid(const std::string &b)
{
    Cur c{b};
    std::string w;
    if (c.digits() && c.ch(',') && c.digits() && c.ch(',') && c.word(&w))
        return w;
    return std::nullopt;
}
std::optional<long long> bHn(const std::string &b)
{
    Cur c{b};
    std::string w;
    if (c.digits() && c.ch(',') && c.digits(&w))
        return std::atoll(w.c_str());
    return std::nullopt;
}
std::optional<std::string> part(const char *tag)
{
    std::string v;
    if (E->part(tag, v))
        return v;
    return std::nullopt;
}

Id pawn()
{
    return E->localPawn();
}
bool valid(Id p)
{
    return p != 0;
}

struct Ev
{
    std::string kind;
    std::optional<std::string> a, b, c, sid;
};
Ev parseEv(const std::string &e)
{
    std::vector<std::string> f;
    size_t p = 0;
    while (p < e.size())
    {
        size_t q = e.find(',', p);
        if (q == std::string::npos)
            q = e.size();
        if (q > p)
            f.push_back(e.substr(p, q - p));
        p = q + 1;
    }
    auto at = [&](size_t i) -> std::optional<std::string> {
        return i < f.size() ? std::optional<std::string>(f[i]) : std::nullopt;
    };
    Ev v;
    v.kind = f.empty() ? std::string() : f[0];
    if (v.kind == "N" || v.kind == "W" || v.kind == "X" || v.kind == "R" || v.kind == "V" || v.kind == "H")
    {
        v.sid = at(1);
        return v;
    }
    v.a = at(1);
    v.b = at(2);
    v.c = at(3);
    v.sid = at(4);
    return v;
}
QuestResult apply(const Ev &v, bool live)
{
    if (v.kind.empty())
    {
        QuestResult r;
        r.ok = false;
        r.why = "empty event";
        return r;
    }
    return E->questApply(v.kind, v.a, v.b, v.c, v.sid, live);
}
std::string trv(const QuestResult &r)
{
    return r.r == 1 ? "true" : (r.r == 0 ? "false" : "nil");
}

bool svInfo(std::string &dir, std::string &stamp, std::string &plat, std::string &newest)
{
    if (!E->saveInfo(dir, stamp, plat, newest))
        return false;
    return !dir.empty();
}
bool svInfoNoNewest(std::string &dir, std::string &stamp, std::string &plat)
{
    if (!E->saveInfoNoNewest(dir, stamp, plat))
        return false;
    return !dir.empty();
}
std::optional<std::string> stampNow()
{
    std::string d, st, pl;
    if (!svInfoNoNewest(d, st, pl))
        return std::nullopt;
    return st;
}

std::pair<Counts, double> invSnap(Id pw)
{
    Counts t;
    for (auto &s : LOOT)
    {
        int n = 0;
        if (E->itemCount(pw, s, n) && n > 0)
            t[s] = n;
    }
    double m = 0;
    if (!E->money(pw, m))
        m = 0;
    return {t, m};
}
int sum(const Counts &c)
{
    int n = 0;
    for (auto &kv : c)
        n += kv.second;
    return n;
}

N7 &n7St()
{
    N.made = true;
    return N;
}

std::optional<std::string> n7Path()
{
    std::string d, st, pl;
    if (svInfoNoNewest(d, st, pl))
        return d + (pl.empty() ? std::string("STEAM") : pl) + "\\" + E->saveFolder() + "\\CampaignsSave.sav";
    return std::nullopt;
}
std::string n7Tag(const std::optional<std::string> &p)
{
    if (!p)
        return "0";
    std::string s = *p;
    for (auto &c : s)
    {
        c = (char)std::tolower((unsigned char)c);
        if (c == '/')
            c = '\\';
    }
    long long h = 5381;
    for (unsigned char c : s)
        h = (h * 33 + c) % 2147483647LL;
    return fmt("%llx", (unsigned long long)h);
}
std::optional<std::string> n7Sig()
{
    return stampNow();
}

bool qtOn()
{
    return (on("qitem") || fl("lead") == 1) && E->questTableOn();
}

void noteLiveEquipSid(const std::string &sid)
{
    if (sid != "-" && s2m_worn::sidOk(sid))
        liveEquipSids_.insert(sid);
}
void noteLiveWorn(const s2m_worn::Worn &w)
{
    for (const auto &kv : w)
        noteLiveEquipSid(kv.second);
}
void noteLiveWornStr(const std::string &ws)
{
    if (ws.empty() || ws == "-")
        return;
    noteLiveWorn(s2m_worn::parse(ws));
}
void sampleLiveWorn(Id pw)
{
    if (!valid(pw))
        return;
    std::string ws;
    if (E->worn(pw, ws))
        noteLiveWornStr(ws);
}

void cpTables()
{
    if (EQ.loaded)
        return;
    EQ.loaded = true;
    std::string d;
    if (E->readText("s2u_equip.tsv", d))
    {
        s2m_equip::parse(d, [&](s2m_equip::Row &&row) {
            EqEntry e;
            e.kind = std::move(row.kind);
            e.ammo = std::move(row.ammo);
            e.max = row.max;
            EQ.list.push_back(row.sid);
            EQ.tab[std::move(row.sid)] = std::move(e);
        });
    }
    L(fmt("save.equip_table items=%d", (int)EQ.list.size()));
}
const std::map<std::string, EqEntry> *n7EqTab()
{
    if (fl("n7eq") != 1)
        return nullptr;
    if (!EQ.loaded)
    {
        cpTables();
        if (EQ.list.empty())
        {
            EQ.none = true;
            Lw("save.equip_table ok=0 why=missing_or_empty");
        }
    }
    if (EQ.none)
        return nullptr;
    return &EQ.tab;
}
void n7EqLog(const std::vector<EqDiff> &eq, const char *why)
{
    std::vector<std::string> r;
    for (auto &x : eq)
        r.push_back(x.sid + (x.d > 0 ? "+" : "") + std::to_string(x.d) + (x.mag ? "(mag)" : ""));
    L(fmt("save.eq_diff why=%s items=%s", why, lf_q(join(r, ",")).c_str()));
}

using QT = std::function<bool(const std::string &)>;
QT globalQT()
{
    if (!qtOn())
        return {};
    return [](const std::string &s) { return E->isQuestItem(s); };
}
QT snapQT(const Snapshot &S)
{
    if (S.qt)
    {
        auto set = *S.qt;
        return [set](const std::string &s) { return set.count(s) > 0; };
    }
    return globalQT();
}

void n7Diff(const Counts &want, const Counts &cur, const QT &T, std::vector<Give> &give, std::vector<Give> &take,
            std::vector<EqDiff> &eq)
{
    auto get = [](const Counts &c, const std::string &s) {
        auto it = c.find(s);
        return it == c.end() ? 0 : it->second;
    };
    const auto *Et = n7EqTab();
    std::map<std::string, long long> mag;
    if (Et)
    {
        for (auto &s : LOOT)
        {
            auto it = Et->find(s);
            if (it != Et->end() && it->second.ammo && it->second.max && !(T && T(s)))
            {
                int d = get(want, s) - get(cur, s);
                if (d != 0)
                    mag[*it->second.ammo] += (long long)d * *it->second.max;
            }
        }
    }
    const bool eqOn = fl("n7eq") == 1;
    for (auto &s : LOOT)
    {
        if (T && T(s))
            continue;
        long long d = get(want, s) - get(cur, s);
        if (d != 0 && ((Et && Et->count(s)) || (eqOn && liveEquipSids_.count(s))))
        {
            eq.push_back({s, (int)d, false});
            continue;
        }
        long long m = mag.count(s) ? mag[s] : 0;
        if ((m > 0 && d > 0) || (m < 0 && d < 0))
        {
            long long k = d > 0 ? std::min(d, m) : std::max(d, m);
            d -= k;
            eq.push_back({s, (int)k, true});
        }
        if (d > 0)
            give.push_back({s, (int)d});
        else if (d < 0)
            take.push_back({s, (int)-d});
    }
}

Counts n7Mag(Id pw, const std::vector<Give> &take)
{
    Counts m;
    if (fl("n7mag", 1) != 1)
        return m;
    for (auto &x : take)
    {
        int n = 0;
        if (E->ammoLoaded(pw, x.sid, n) && n > 0)
            m[x.sid] = n;
    }
    return m;
}
void n7Cap(std::vector<Give> &take, const Counts &cur, const Counts &mag, std::vector<Give> &stuck)
{
    for (auto it = take.begin(); it != take.end();)
    {
        auto f = mag.find(it->sid);
        if (f == mag.end())
        {
            ++it;
            continue;
        }
        auto c = cur.find(it->sid);
        int loose = std::max(0, (c == cur.end() ? 0 : c->second) - f->second);
        if (it->n > loose)
        {
            stuck.push_back({it->sid, it->n - loose});
            it->n = loose;
        }
        if (it->n <= 0)
            it = take.erase(it);
        else
            ++it;
    }
}
std::string n7StuckTxt(const std::vector<Give> &stuck)
{
    std::vector<std::string> v;
    for (auto &x : stuck)
        v.push_back(x.sid + " " + std::to_string(x.n));
    return join(v, ", ");
}

Sv &svSt();
std::optional<std::string> svDir()
{
    auto p = n7Path();
    if (!p)
        return std::nullopt;
    size_t e = p->find_last_of("\\/");
    if (e == std::string::npos || e + 1 >= p->size())
        return std::nullopt;
    return p->substr(0, e) + "\\Data\\";
}
std::optional<std::string> svSig(const std::string &path)
{
    long long size = 0;
    std::string tail;
    if (!E->statTail(path, size, tail))
        return std::nullopt;
    long long h = 0;
    for (unsigned char c : tail)
        h = (h * 31 + c) % 2147483647LL;
    return std::to_string(size) + ":" + std::to_string(h);
}
void svLoad(Sv &v)
{
    std::string d;
    if (!E->readText("n7sv_pares.txt", d) || d.compare(0, 7, "#N7SV 1") != 0)
        return;
    for (auto &ln : lines(d))
    {
        if (ln.empty())
            continue;
        std::vector<std::string> t;
        std::string s = ln + "\t";
        size_t p = 0;
        while (true)
        {
            size_t q = s.find('\t', p);
            if (q == std::string::npos)
                break;
            t.push_back(s.substr(p, q - p));
            p = q + 1;
        }
        auto num = [](const std::string &x, long long &out) {
            if (x.empty())
                return false;
            char *e = nullptr;
            out = std::strtoll(x.c_str(), &e, 10);
            return e && *e == 0;
        };
        long long sq = 0, tot = 0;
        if (!t.empty() && t[0] == "R" && t.size() >= 6 && num(t[1], sq) && num(t[3], tot))
        {
            Row r;
            r.seq = (int)sq;
            r.guid = t[2];
            r.tot = (int)tot;
            r.sig = t[4];
            r.cid = t[5];
            if (t.size() > 6 && !t[6].empty() && t[6] != "-")
                r.wc = t[6];
            if (t.size() > 7 && !t[7].empty())
                r.wp = t[7];
            if (t.size() > 8 && !t[8].empty())
                r.hguid = t[8];
            v.rows.push_back(r);
            v.seq = std::max(v.seq, (int)sq);
        }
        else if (!t.empty() && t[0] == "B" && t.size() >= 3)
        {
            if (!v.base)
                v.base.emplace();
            (*v.base)[t[1]] = t[2];
        }
        else if (!t.empty() && t[0] == "D")
            v.dirty = t.size() > 1 && t[1] == "1";
    }
}
Sv &svSt()
{
    if (!V.made)
    {
        V = Sv{};
        V.made = true;
        svLoad(V);
    }
    return V;
}
void svSave(Sv &v)
{
    std::string o = "#N7SV 1";
    for (auto &r : v.rows)
    {
        o += "\n" + fmt("R\t%d\t%s\t%d\t%s\t%s\t%s", r.seq, r.guid.c_str(), r.tot, r.sig.c_str(),
                        r.cid.empty() ? "-" : r.cid.c_str(), r.wc ? r.wc->c_str() : "-");
        bool hasWp = !r.wp.empty() && r.wp != "-";
        bool hasHg = !r.hguid.empty() && r.hguid != "-";
        if (hasWp || hasHg)
        {
            o += "\t" + (hasWp ? r.wp : std::string("-"));
            if (hasHg)
                o += "\t" + r.hguid;
        }
    }
    if (v.base)
        for (auto &kv : *v.base)
            o += "\nB\t" + kv.first + "\t" + kv.second;
    o += std::string("\nD\t") + (v.dirty ? "1" : "0");
    E->writeBin("n7sv_pares.txt", o + "\n");
}
template <class P> int svDrop(Sv &v, P pred)
{
    std::vector<Row> keep;
    int n = 0;
    for (auto &r : v.rows)
    {
        if (pred(r))
            ++n;
        else
            keep.push_back(r);
    }
    v.rows = keep;
    return n;
}
std::vector<std::string> &svNames(Sv &v)
{
    std::string l = E->saveList();
    std::vector<std::string> t;
    size_t p = 0;
    while (p < l.size())
    {
        while (p < l.size() && !isx(l[p]))
            ++p;
        size_t b = p;
        while (p < l.size() && isx(l[p]))
            ++p;
        if (p - b == 32)
        {
            std::string g = l.substr(b, 32);
            for (auto &c : g)
                c = (char)std::toupper((unsigned char)c);
            t.push_back(g);
        }
    }
    v.names = t;
    return v.names;
}
std::map<std::string, std::string> svSigs(Sv &v)
{
    std::map<std::string, std::string> t;
    auto dir = svDir();
    if (!dir)
        return t;
    for (auto &g : svNames(v))
    {
        auto s = svSig(*dir + g + ".sav");
        t[g] = s ? *s : std::string("-");
    }
    return t;
}
std::string lastPos()
{
    Id pw = pawn();
    V3 l;
    if (valid(pw) && E->location(pw, l))
        return fmt(" pos=%.0f,%.0f,%.0f", l.x, l.y, l.z);
    return "";
}
std::string firstGuid32(const std::string &l)
{
    size_t p = 0;
    while (p < l.size())
    {
        while (p < l.size() && !isx(l[p]))
            ++p;
        size_t b = p;
        while (p < l.size() && isx(l[p]))
            ++p;
        if (p - b == 32)
        {
            std::string g = l.substr(b, 32);
            for (auto &c : g)
                c = (char)std::toupper((unsigned char)c);
            return g;
        }
    }
    return "";
}
std::string svNewestDisk()
{
    std::string d, st, pl, nw;
    if (!svInfo(d, st, pl, nw))
        return "";
    return firstGuid32(nw);
}
std::string wpLastHostGuid()
{
    std::string t;
    if (!E->readText("wp_in\\last.txt", t))
        return "";
    size_t p = t.find("guid=");
    if (p == std::string::npos)
        return "";
    return firstGuid32(t.substr(p + 5, 40));
}
std::string upperGuid(const std::string &s)
{
    std::string g = firstGuid32(s);
    return g;
}
void svFinishRec(Sv &v, const Sv::PendingRec &rp, const std::vector<std::string> &names,
                 std::map<std::string, std::string> cur, bool allowSyncRetry)
{
    v.names = names;
    std::map<std::string, std::string> base = v.base ? *v.base : std::map<std::string, std::string>{};
    std::vector<std::string> ch;
    for (auto &kv : cur)
    {
        auto it = base.find(kv.first);
        if (kv.second != "-" && (it == base.end() || kv.second != it->second))
            ch.push_back(kv.first);
    }
    if (ch.empty() && allowSyncRetry)
    {
        std::set<std::string> old;
        for (auto &kv : cur)
            old.insert(kv.first);
        svNames(v);
        cur = svSigs(v);
        for (auto &kv : cur)
            if (!old.count(kv.first) && kv.second != "-")
                ch.push_back(kv.first);
    }
    for (auto &g : ch)
        svDrop(v, [&](const Row &r) { return r.guid == g; });
    if (ch.size() == 1)
    {
        const std::string &g = ch[0];
        v.seq += 1;
        Row r;
        r.seq = v.seq;
        r.guid = g;
        r.tot = rp.n;
        r.sig = cur[g];
        r.cid = rp.cid;
        r.clk = rp.at;
        r.wc = rp.wc;
        r.wp = rp.wp.empty() ? "-" : rp.wp;
        std::string hg = wpLastHostGuid();
        if (!hg.empty())
            r.hguid = hg;
        v.rows.push_back(r);
        E->writeBin("n7ap_" + g + ".txt", rp.ap);
        v.dirty = false;
        N.wspWake = true;
        N.wspCheckedFile.clear();
        L(fmt("save.pair_rec ok=1 save=%s kh=%d seq=%d rows=%d%s", sub8(g).c_str(), rp.n, v.seq, (int)v.rows.size(),
              rp.pos.c_str()));
    }
    else
    {
        v.dirty = true;
        Lw(fmt("save.pair_rec ok=0 why=ambiguous changed=%d", (int)ch.size()));
    }
    v.base = std::move(cur);
    svSave(v);
}

void svApplyDrift(Sv &v, const std::vector<std::string> &names, const std::map<std::string, std::string> &cur)
{
    v.names = names;
    std::vector<std::string> ch;
    if (v.base)
        for (auto &kv : cur)
        {
            auto it = v.base->find(kv.first);
            if (it != v.base->end() && kv.second != it->second)
                ch.push_back(kv.first);
        }
    for (auto &g : ch)
        svDrop(v, [&](const Row &r) { return r.guid == g; });
    if (!ch.empty())
    {
        v.dirty = true;
        Lw(fmt("save.pair_drift changed=%d save=%s", (int)ch.size(), sub8(ch[0]).c_str()));
    }
    bool first = !v.base.has_value();
    v.base = cur;
    if (first || !ch.empty())
        svSave(v);
}

void svRec(int n, const std::string &wp = "-", const std::string *apText = nullptr)
{
    if (fl("n7sv") != 1 || !client())
        return;
    Sv &v = svSt();
    Sv::PendingRec rp;
    rp.n = n;
    rp.wp = wp.empty() ? "-" : wp;
    rp.cid = Q.apCid ? *Q.apCid : "-";
    rp.wc = Q.apW;
    rp.pos = lastPos();
    rp.at = now();
    if (apText)
        rp.ap = *apText;
    else if (!E->readText("client_applied.txt", rp.ap))
        rp.ap.clear();
    v.scanSeq = 0;
    uint64_t seq = 0;
    if (E->svScanStart(seq) && seq != 0)
    {
        rp.seq = seq;
        v.recPend = std::move(rp);
        return;
    }
    auto cur = svSigs(v);
    svFinishRec(v, rp, v.names, std::move(cur), true);
}

void n7FollowImpl();

bool svPollPendingRec()
{
    if (!V.recPend)
        return false;
    Sv &v = svSt();
    bool done = false;
    Env::SvScanResult res;
    if (!E->svScanPoll(v.recPend->seq, done, res))
    {
        v.recPend.reset();
    }
    else if (done)
    {
        Sv::PendingRec rp = std::move(*v.recPend);
        v.recPend.reset();
        if (res.ok)
            svFinishRec(v, rp, res.names, std::move(res.sigs), false);
    }
    return v.recPend.has_value();
}

void svTick()
{
    if (fl("n7sv") != 1 || !client() || fl("csave") != 1)
        return;
    Sv &v = svSt();
    double t = now();
    if (svPollPendingRec())
        return;
    if (N.svPend)
    {
        if (Q.csWait && t < *N.svPend + 15)
            return;
        N.svPend.reset();
        bool die = N.svDie;
        N.svDie = false;
        N.svGo = true;
        L("save.follow act=resume why=csave_done_or_15s");
        n7FollowImpl();
        N.svGo = false;
        if (N.stage == "idle" && N.early)
        {
            N.early.reset();
            N.dieGo = die;
            L("save.early act=defer why=follow_not_started");
        }
        return;
    }
    if (v.scanSeq != 0)
    {
        bool done = false;
        Env::SvScanResult res;
        if (!E->svScanPoll(v.scanSeq, done, res))
        {
            v.scanSeq = 0;
            v.tickAt = t + 10;
            return;
        }
        if (!done)
            return;
        v.scanSeq = 0;
        v.tickAt = t + 10;
        if (Q.csWait || N.stage != "idle" || (N.wsp && N.wsp->run))
            return;
        if (res.ok)
            svApplyDrift(v, res.names, res.sigs);
        return;
    }
    if (Q.csWait || N.stage != "idle" || (v.tickAt && t < *v.tickAt))
        return;
    if (N.wsp && N.wsp->run)
        return;
    uint64_t seq = 0;
    if (E->svScanStart(seq) && seq != 0)
    {
        v.scanSeq = seq;
        return;
    }
    v.tickAt = t + 10;
    auto cur = svSigs(v);
    svApplyDrift(v, v.names, cur);
}

const Row *newestRow(const Sv &v)
{
    const Row *nw = nullptr;
    for (auto &r : v.rows)
        if (!nw || r.seq > nw->seq)
            nw = &r;
    return nw;
}

std::optional<Row> svPair(const std::optional<int> &K, const std::optional<std::string> &cid,
                          const std::string &targetHguid = "")
{
    Sv &v = svSt();
    E->statTailInvalidate("");
    auto dir = svDir();
    if (!dir || !K || *K < 0)
    {
        Lw("save.pair ok=0 why=no_kh_or_dir");
        return std::nullopt;
    }
    int k = *K;
    std::string hg = upperGuid(targetHguid);
    const Row *nwp = newestRow(v);
    std::optional<Row> newest;
    if (nwp)
        newest = *nwp;
    std::optional<Row> pickHg, pickKh;
    for (auto &r : v.rows)
    {
        bool cidOk = r.cid == "-" || !cid || r.cid == *cid;
        bool wcOk = fl("cswc", 1) != 1 || (r.wc && (!cid || *r.wc == *cid));
        if (!cidOk || !wcOk || svSig(*dir + r.guid + ".sav") != std::optional<std::string>(r.sig))
            continue;
        if (!hg.empty() && r.hguid == hg)
        {
            if (!pickHg || r.seq > pickHg->seq)
                pickHg = r;
        }
        if (r.tot <= k)
        {
            if (!pickKh || r.tot > pickKh->tot || (r.tot == pickKh->tot && r.seq > pickKh->seq))
                pickKh = r;
        }
    }
    std::optional<Row> pick = pickHg ? pickHg : pickKh;
    int gone = svDrop(v, [&](const Row &r) { return r.tot > k && (hg.empty() || r.hguid != hg); });
    std::string targetGuid;
    int targetWas = -1;
    int targetSeq = 0;
    bool newestOk =
        !v.dirty && newest && svSig(*dir + newest->guid + ".sav") == std::optional<std::string>(newest->sig);
    if (newestOk)
    {
        targetGuid = newest->guid;
        targetWas = newest->tot;
        targetSeq = newest->seq;
    }
    else if (pick)
    {
        std::string diskNw = svNewestDisk();
        if (!diskNw.empty() && svSig(*dir + diskNw + ".sav").has_value())
        {
            targetGuid = diskNw;
            L(fmt("save.pair act=disk_fallback save=%s pick=%s", sub8(diskNw).c_str(), sub8(pick->guid).c_str()));
        }
    }
    if (targetGuid.empty())
    {
        Lw(fmt("save.pair ok=0 why=%s kh=%d", v.dirty ? "dirty" : "no_record", k));
        svSave(v);
        return std::nullopt;
    }
    if (!pick)
    {
        Lw(fmt("save.pair ok=0 why=no_older_save kh=%d newest_kh=%d", k, newest ? newest->tot : -1));
        svSave(v);
        return std::nullopt;
    }
    if (pick->guid == targetGuid)
    {
        v.dirty = false;
        L(fmt("save.pair ok=1 act=already_newest kh=%d save=%s pick_kh=%d hguid_match=%d", k, sub8(pick->guid).c_str(),
              pick->tot, pickHg ? 1 : 0));
        svSave(v);
        return pick;
    }
    std::string ap, data, old;
    bool okAp = E->readText("n7ap_" + pick->guid + ".txt", ap);
    bool okD = E->readAbs(*dir + pick->guid + ".sav", data, true);
    bool okO = E->readAbs(*dir + targetGuid + ".sav", old, true);
    if (!(okAp && okD && okO && !ap.empty()))
    {
        Lw("save.pair ok=0 why=unreadable pick=" + sub8(pick->guid));
        svSave(v);
        return std::nullopt;
    }
    E->writeBin("n7sv_backup.sav", old);
    E->writeBin("n7sv_backup.txt",
                fmt("%s.sav, %d host steps, overwritten on %s by save %s (%d steps)\n", targetGuid.c_str(), targetWas,
                    E->dateText().c_str(), pick->guid.c_str(), pick->tot));
    const std::string targetPath = *dir + targetGuid + ".sav";
    bool wroteTarget = E->writeAbs(targetPath, data);
    E->statTailInvalidate(targetPath);
    if (!wroteTarget || svSig(targetPath) != std::optional<std::string>(pick->sig))
    {
        nola::diag::note("D2|install|" + pick->guid, "install-verify-fail", E->now(), [&] {
            return "save.pair ok=0 why=verify_fail save=" + sub8(targetGuid) + " sig=" + sub8(pick->sig);
        });
        E->writeAbs(targetPath, old);
        E->statTailInvalidate(targetPath);
        Lw("save.pair ok=0 why=copy_verify_fail save=" + sub8(targetGuid));
        svSave(v);
        return std::nullopt;
    }
    E->writeBin("n7ap_" + targetGuid + ".txt", ap);
    E->writeBin("client_applied.txt", ap);
    bool updated = false;
    for (auto &r : v.rows)
        if ((targetSeq > 0 && r.seq == targetSeq && r.guid == targetGuid) || r.guid == targetGuid)
        {
            r.tot = pick->tot;
            r.sig = pick->sig;
            r.cid = pick->cid;
            r.clk = pick->clk;
            r.wc = pick->wc;
            r.wp = pick->wp;
            r.hguid = pick->hguid;
            updated = true;
        }
    if (!updated)
    {
        Row nr = *pick;
        nr.seq = ++v.seq;
        nr.guid = targetGuid;
        v.rows.push_back(std::move(nr));
    }
    if (!v.base)
        v.base.emplace();
    (*v.base)[targetGuid] = pick->sig;
    v.dirty = false;
    N.wspCheckedFile.clear();
    svSave(v);
    L(fmt("save.pair ok=1 act=copied kh=%d save=%s pick=%s pick_kh=%d seq=%d prev_kh=%d dropped=%d hguid_match=%d", k,
          sub8(targetGuid).c_str(), sub8(pick->guid).c_str(), pick->tot, pick->seq, targetWas, gone, pickHg ? 1 : 0));
    return pick;
}

bool svPre()
{
    if (fl("n7sv") != 1 || !client())
        return false;
    if (N.svGo)
        N.svGo = false;
    else if (Q.csWait)
    {
        if (!N.svPend)
        {
            N.svPend = now();
            L("save.follow act=wait_csave wait_s=15");
        }
        return true;
    }
    N.svPend.reset();
    E->wspCancel();
    if (N.wsp && N.wsp->run)
    {
        N.wspLast = N.wsp->key;
        N.wsp.reset();
    }
    auto b = part("B");
    std::string hg = N.early ? N.early->guid : std::string();
    if (hg.empty())
    {
        auto hp = part("HLD");
        if (hp)
        {
            Cur hc{*hp};
            std::string sn, skh, g;
            if (hc.digits(&sn) && hc.ch(',') && hc.digits(&skh, true) && hc.ch(',') && hc.word(&g))
                hg = g;
        }
    }
    auto r = svPair(N.kh, bCid(b ? *b : std::string()), hg);
    if (r)
        Q.n7SavedAt = r->clk ? *r->clk : -1e9;
    return false;
}

std::optional<Row> svFind(int k, const std::string &cid)
{
    Sv &v = svSt();
    auto dir = svDir();
    if (!dir || v.dirty)
        return std::nullopt;
    const Row *nw = newestRow(v);
    if (!nw || svSig(*dir + nw->guid + ".sav") != std::optional<std::string>(nw->sig))
        return std::nullopt;
    std::optional<Row> pick;
    for (auto &r : v.rows)
    {
        bool wcOk = fl("cswc", 1) != 1 || (r.wc && *r.wc == cid);
        if (r.tot <= k && r.cid == cid && wcOk && svSig(*dir + r.guid + ".sav") == std::optional<std::string>(r.sig) &&
            (!pick || r.tot > pick->tot || (r.tot == pick->tot && r.seq > pick->seq)))
            pick = r;
    }
    if (pick && pick->guid == nw->guid)
        return std::nullopt;
    return pick;
}

void beginRb(Id addr)
{
    RbWait w;
    w.at = now();
    w.addr = addr;
    w.n = -1;
    Q.rbWait = w;
    Q.rbQueue = std::vector<QEv>{};
}

void n7FollowImpl()
{
    if (svPre())
        return;
    Id pw = pawn();
    if (!valid(pw))
    {
        Lw("save.follow ok=0 why=no_pawn");
        return;
    }
    sampleLiveWorn(pw);
    auto inv = invSnap(pw);
    Counts items = inv.first;
    int nq = 0;
    QT T = globalQT();
    if (T)
        for (auto it = items.begin(); it != items.end();)
        {
            if (T(it->first))
            {
                it = items.erase(it);
                ++nq;
            }
            else
                ++it;
        }
    Snapshot S;
    S.items = items;
    S.money = inv.second;
    S.addr = pw;
    S.at = now();
    if (fl("n7keeploot", 0) != 1)
        S.skip = true;
    N.snap = S;
    N.keep.clear();
    double since = Q.n7SavedAt ? *Q.n7SavedAt : -1e9;
    for (auto &kv : N.rw)
        if (kv.second > since)
            N.keep.insert(kv.first);
    int ni = sum(items);
    Q.cuDone = false;
    if (fl("qnohold") == 1)
        Q.seen.clear();
    Q.csRb = true;
    Q.n7Pair = Pair{};
    beginRb(S.addr);
    std::string e;
    bool ok = E->loadLastSave(e);
    L(fmt("save.follow ok=%d items=%d money=%d q_skip=%d%s", ok ? 1 : 0, ni, (int)N.snap->money, nq,
          ok ? "" : (" err=" + lf_q(e)).c_str()));
    if (!ok)
    {
        E->rbDone("n7: XLoadLastSave failed");
        N.snap.reset();
        return;
    }
    N.stage = "load";
    N.qiReset = false;
}

void sxAbort(const std::string &why)
{
    E->screenClear("s2m_save_join");
    if (N.sx)
    {
        E->sxWant("");
        if (N.sx->id && !N.sx->inst)
            E->sxMark(*N.sx->id, "dropped");
    }
    else
        E->sxWant("");
    Lw("join.sx act=abort why=" + lf_q(why));
    N.sx.reset();
    N.stage = "idle";
}

std::set<std::string> tokSet(const std::string &s)
{
    std::set<std::string> r;
    size_t p = 0;
    auto ok = [](char c) { return isw(c) || c == '_' || c == '-' || c == '.'; };
    while (p < s.size())
    {
        while (p < s.size() && !ok(s[p]))
            ++p;
        size_t b = p;
        while (p < s.size() && ok(s[p]))
            ++p;
        if (p > b)
            r.insert(s.substr(b, p - b));
    }
    return r;
}
Counts itemPairs(const std::string &s)
{
    Counts t;
    auto ok = [](char c) { return isw(c) || c == '_' || c == '-' || c == '.'; };
    size_t p = 0;
    while (p < s.size())
    {
        size_t b = p;
        while (p < s.size() && ok(s[p]))
            ++p;
        if (p > b && p < s.size() && s[p] == '=')
        {
            std::string k = s.substr(b, p - b);
            size_t q = p + 1, d0 = q;
            while (q < s.size() && isd(s[q]))
                ++q;
            if (q > d0)
            {
                t[k] = std::atoi(s.substr(d0, q - d0).c_str());
                p = q;
                continue;
            }
        }
        if (p == b)
            ++p;
    }
    return t;
}

std::string wallId()
{
    return std::to_string((long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count());
}

bool sxFresh(const std::string &id)
{
    Id pw = pawn();
    if (!valid(pw))
    {
        Lw("join.sx ok=0 act=fresh why=no_pawn id=" + id);
        return false;
    }
    Snapshot S;
    S.addr = pw;
    S.at = now();
    S.fresh = true;
    N.snap = S;
    Q.cuDone = false;
    Q.n7Pair = Pair{};
    beginRb(S.addr);
    N.bootGo = true;
    std::string e;
    bool ok = E->loadLastSave(e);
    L(fmt("join.sx act=load_fresh ok=%d id=%s%s", ok ? 1 : 0, id.c_str(), ok ? "" : (" err=" + lf_q(e)).c_str()));
    if (!ok)
    {
        E->rbDone("sxjoin: XLoadLastSave failed");
        N.bootGo = false;
        N.snap.reset();
        return false;
    }
    N.stage = "load";
    N.qiReset = false;
    return true;
}

bool sxRestore(const std::string &id, bool load)
{
    Id pw = pawn();
    std::string sid, items, qs, hand, w;
    double money = 0;
    E->sxGet(sid, money, items, qs, hand, w);
    if (!valid(pw) || sid != id)
    {
        Lw("join.sx ok=0 act=restore why=bad_snap_or_pawn id=" + id);
        return false;
    }
    Snapshot S;
    S.items = itemPairs(items);
    S.qt = tokSet(qs);
    S.money = money;
    S.addr = pw;
    S.at = now();
    S.sxId = id;
    noteLiveEquipSid(hand);
    std::string ws;
    if (fl("sxworn", 1) == 1 && E->sxWorn(ws))
    {
        S.worn = s2m_worn::parse(ws);
        noteLiveWorn(*S.worn);
    }
    N.snap = S;
    if (!load)
    {
        N.stage = "settle";
        N.t = now() + fl("n7wait", 5);
        L("join.sx act=restore_now id=" + id);
        return true;
    }
    Q.cuDone = false;
    Q.n7Pair = Pair{};
    beginRb(S.addr);
    N.bootGo = true;
    std::string e;
    bool ok = E->loadLastSave(e);
    L(fmt("join.sx act=load_restore ok=%d id=%s%s", ok ? 1 : 0, id.c_str(), ok ? "" : (" err=" + lf_q(e)).c_str()));
    if (!ok)
    {
        E->rbDone("sxjoin: XLoadLastSave failed");
        N.bootGo = false;
        N.snap.reset();
        return false;
    }
    N.stage = "load";
    N.qiReset = false;
    return true;
}

bool isOther(const BootRec &R, const std::string &cid)
{
    return (R.cid && *R.cid != cid) || (!R.cid && R.n > 0) ||
           (fl("cswc", 1) == 1 && R.wc != std::optional<std::string>(cid));
}

bool sxBoot(const std::string &cid, int kh, const BootRec &R)
{
    if (fl("sxjoin") != 1 || !client())
        return false;
    bool other = isOther(R, cid);
    bool mism = other || R.n > kh || !R.cid;
    std::string id, items, qs, hand, w;
    double money = 0;
    std::string st = E->sxGet(id, money, items, qs, hand, w);
    if (st == "installed" && !mism)
    {
        if (w == cid || fl("sxscope", 1) != 1)
            return sxRestore(id, false);
        E->sxMark(id, "dropped");
        L("join.sx act=drop_snap why=other_campaign id=" + id +
          " snap_cid=" + (w.empty() ? std::string("unknown") : w) + " cid=" + cid);
        return false;
    }
    if (!mism)
        return false;
    if (N.shared && fl("n7shared") != 1)
    {
        L("join.sx ok=0 why=shared_dir");
        return false;
    }
    if (fl("n7sv") == 1 && fl("qrollback") == 1 && svFind(kh, cid))
        return false;
    Sx x;
    x.at = now();
    x.cid = cid;
    x.kh = kh;
    x.fresh = other && fl("sxscope", 1) == 1;
    N.sx = x;
    N.stage = "sx";
    L(fmt("join.sx act=start fresh=%d cli_cid=%s cli_n=%d cid=%s kh=%d wc=%s", x.fresh ? 1 : 0, ts(R.cid).c_str(), R.n,
          cid.c_str(), kh, ts(R.wc).c_str()));
    return true;
}

void sxTick()
{
    if (!N.sx)
    {
        N.stage = "idle";
        return;
    }
    Sx &X = *N.sx;
    double t = now();
    if (X.s == "snap")
    {
        Id pw = pawn();
        if (!valid(pw))
            return;
        if (X.fresh)
        {
            std::string oid, items, qs, hand, w;
            double money = 0;
            std::string st = E->sxGet(oid, money, items, qs, hand, w);
            if ((st == "taken" || st == "installed") && !oid.empty())
            {
                E->sxMark(oid, "dropped");
                L("join.sx act=drop_snap why=fresh_other_cid id=" + oid + " state=" + st +
                  " snap_cid=" + (w.empty() ? std::string("unknown") : w) + " cid=" + X.cid);
            }
            X.id = wallId();
            X.inst = false;
            L("join.sx act=want_fresh id=" + *X.id + " cid=" + X.cid);
            E->sxWant(*X.id);
            X.s = "want";
            X.t = t;
            return;
        }
        std::string sids = join(LOOT, ",");
        std::string id, hand, err;
        int n = 0;
        double money = 0;
        bool reused = false;
        if (!E->sxSnap(pw, sids, fl("sxscope", 1) == 1 ? X.cid : std::string(), id, n, money, hand, reused, err))
        {
            sxAbort("snap: " + err);
            return;
        }
        noteLiveEquipSid(hand);
        X.id = id;
        X.inst = reused;
        L(fmt("join.sx act=snap_ok id=%s reused=%d items=%d money=%d hand=%s", id.c_str(), reused ? 1 : 0, n,
              (int)money, hand.empty() ? "-" : hand.c_str()));
        E->sxWant(id);
        X.s = "want";
        X.t = t;
        return;
    }
    if (X.s == "want")
    {
        std::string d;
        std::string st = E->sxIn(*X.id, d);
        if (st == "ready")
        {
            L("join.sx act=pkg_ready detail=" + lf_q(d));
            E->screenClear("s2m_save_join");
            X.s = "save";
            X.t.reset();
            return;
        }
        double xt = X.t ? *X.t : t;
        E->screen("s2m_save_join",
                  nola_text::fmt(nola_text::T::save_following,
                                 {{"s", std::to_string((long long)std::llround(std::max(0.0, t - xt)))}}),
                  0);
        if (t >= X.logAt)
        {
            X.logAt = t + 10;
            L(fmt("join.sx act=wait state=%s elapsed_s=%.0f detail=%s", st.c_str(), t - xt, lf_q(d).c_str()));
        }
        double w = fl("sxwait", 180);
        if (t - xt > w)
        {
            sxAbort(fmt("host save timeout %ss", E->flagText("sxwait", "180").c_str()));
            return;
        }
        return;
    }
    if (X.s == "save")
    {
        auto stamp = stampNow();
        if (!X.t)
        {
            if (fl("sxinworld", 1) == 1 && !valid(pawn()))
            {
                sxAbort("left world before autosave");
                return;
            }
            X.tries += 1;
            if (X.tries > (int)fl("sxtries", 3))
            {
                sxAbort(fmt("autosave refused %s times", E->flagText("sxtries", "3").c_str()));
                return;
            }
            X.s0 = stamp;
            X.t = t;
            std::string e;
            bool ok = E->forcedAutoSave(e);
            L(fmt("join.sx act=autosave ok=%d try=%d%s", ok ? 1 : 0, X.tries, ok ? "" : (" err=" + lf_q(e)).c_str()));
            return;
        }
        if (stamp && stamp != X.s0)
        {
            X.s = "wait";
            X.t = t;
            return;
        }
        if (t - *X.t > fl("sxsave", 25))
            X.t.reset();
        return;
    }
    if (X.s == "wait")
    {
        if (t - *X.t >= 3)
            X.s = "install";
        return;
    }
    if (X.s == "install")
    {
        std::string g, cid, err;
        int kh = -1;
        if (!E->sxInstall(*X.id, g, kh, cid, err))
        {
            sxAbort("install: " + err);
            return;
        }
        X.inst = true;
        {
            Sv &v = svSt();
            auto dir = svDir();
            svDrop(v, [&](const Row &r) { return r.guid == g; });
            v.seq += 1;
            Row r;
            r.seq = v.seq;
            r.guid = g;
            r.tot = kh;
            std::optional<std::string> sg;
            if (dir)
            {
                E->statTailInvalidate(*dir + g + ".sav");
                sg = svSig(*dir + g + ".sav");
            }
            r.sig = sg ? *sg : "-";
            r.cid = cid.empty() ? "-" : cid;
            r.clk = t;
            if (!cid.empty())
                r.wc = cid;
            v.rows.push_back(r);
            v.base = svSigs(v);
            v.dirty = false;
            svSave(v);
        }
        bool fresh = X.fresh;
        if (!fresh)
            E->sxMark(*X.id, "installed");
        E->sxWant("");
        L(fmt("join.sx act=installed save=%s kh=%d cid=%s", sub8(g).c_str(), kh, cid.empty() ? "-" : cid.c_str()));
        std::string id = *X.id;
        N.sx.reset();
        if (!(fresh ? sxFresh(id) : sxRestore(id, true)))
        {
            N.stage = "idle";
            E->sxUndo(g);
        }
    }
}

void n7Stage()
{
    if (N.stage == "sx")
    {
        sxTick();
        return;
    }
    if (!N.snap)
    {
        N.stage = "idle";
        return;
    }
    Snapshot &S = *N.snap;
    Id pw = pawn();
    double t = now();
    if (N.stage == "load")
    {
        if (t - S.at > fl("qrbmax", 240) + 30)
        {
            Lw("save.restore ok=0 why=load_timeout");
            N.stage = "idle";
            N.snap.reset();
            N.bootGo = false;
            return;
        }
        if (valid(pw) && pw != S.addr && !N.qiReset)
        {
            N.qiReset = true;
            E->qiReset();
        }
        if (Q.rbWait || !valid(pw))
            return;
        if (pw == S.addr)
        {
            Lw("save.restore ok=0 why=pawn_unchanged");
            N.stage = "idle";
            N.snap.reset();
            N.bootGo = false;
            return;
        }
        if (S.fresh)
        {
            L("join.sx act=loaded_fresh");
            N.stage = "idle";
            N.snap.reset();
            N.qiReset = false;
            return;
        }
        if (S.skip)
        {
            L("save.restore act=skip why=keeploot_off");
            N.stage = "idle";
            N.snap.reset();
            N.qiReset = false;
            return;
        }
        N.qiReset = false;
        N.heldAt.reset();
        N.stage = "settle";
        N.t = t + fl("n7wait", 5);
        return;
    }
    if (!valid(pw))
        return;
    bool busy = E->itemsBusy();
    if (N.stage != "give")
    {
        int held = E->questsHeld();
        if (held > 0 && t - S.at < fl("qrbmax", 240) + 30)
        {
            if (!N.heldAt)
            {
                N.heldAt = t;
                L(fmt("save.restore act=wait_quests held=%d", held));
            }
            return;
        }
        if (N.heldAt)
        {
            L(fmt("save.restore act=quests_ready waited_s=%.1f held=%d", t - *N.heldAt, held));
            N.heldAt.reset();
        }
    }
    if (N.stage == "settle" || N.stage == "trim")
    {
        if (t < N.t || busy)
            return;
        if (N.stage == "settle" && S.worn && !S.wornDone)
        {
            S.wornDone = true;
            std::string cs, e;
            if (!E->worn(pw, cs))
            {
                Lw("join.worn ok=0 why=unreadable");
                N.t = t + 1;
                return;
            }
            auto curWorn = s2m_worn::parse(cs);
            noteLiveWorn(curWorn);
            noteLiveWorn(*S.worn);
            auto P = s2m_worn::plan(curWorn, *S.worn);
            std::vector<std::string> off;
            for (int s : P.off)
            {
                bool ok = E->unequip(pw, s, e);
                off.push_back(std::to_string(s) + (ok ? "" : "(fail:" + e + ")"));
            }
            for (auto &sid : P.kept)
            {
                auto it = S.items.find(sid);
                if (it != S.items.end() && --it->second <= 0)
                    S.items.erase(it);
            }
            S.reEq = P.on;
            L(fmt("join.worn act=unequip kept=%d reeq=%d off=%s cur=%s want=%s", (int)P.kept.size(), (int)P.on.size(),
                  lf_q(join(off, ",")).c_str(), lf_q(cs).c_str(), lf_q(s2m_worn::str(*S.worn)).c_str()));
            N.t = t + 1.5;
            return;
        }
        sampleLiveWorn(pw);
        auto inv = invSnap(pw);
        std::vector<Give> give, take;
        std::vector<EqDiff> eq;
        n7Diff(S.items, inv.first, snapQT(S), give, take, eq);
        if (!eq.empty() && N.stage == "settle")
            n7EqLog(eq, "not_restored");
        std::vector<Give> stuck;
        n7Cap(take, inv.first, n7Mag(pw, take), stuck);
        if (!stuck.empty())
            L("save.restore act=mag_keep items=" + lf_q(n7StuckTxt(stuck)));
        for (auto &x : take)
            E->itemRemove(x.sid, x.n);
        long long dm = 0;
        if (N.stage == "settle")
        {
            dm = (long long)std::floor(S.money - inv.second + 0.5);
            if (dm != 0)
                E->modifyMoney(pw, dm);
            N.res = Res{0, 0, dm};
        }
        std::vector<std::string> g, tk;
        for (auto &x : give)
        {
            g.push_back(x.sid + "+" + std::to_string(x.n));
            N.res.give += x.n;
        }
        for (auto &x : take)
        {
            tk.push_back(x.sid + "-" + std::to_string(x.n));
            N.res.take += x.n;
        }
        bool settle = N.stage == "settle";
        L(fmt("save.restore act=%s give=%s take=%s%s", settle ? "settle" : "trim", lf_q(join(g, ",")).c_str(),
              lf_q(join(tk, ",")).c_str(), settle ? fmt(" dm=%+lld", dm).c_str() : ""));
        N.give = give;
        N.next = settle ? "trim" : "verify";
        N.stage = "give";
        return;
    }
    if (N.stage == "give")
    {
        int per = (int)fl("n7per", 4);
        for (int i = 0; i < per && !N.give.empty(); ++i)
        {
            Give x = N.give.front();
            N.give.erase(N.give.begin());
            std::string e;
            if (!E->createItem(x.sid, x.n, e))
                Lw("save.restore ok=0 act=create_item sid=" + x.sid + " err=" + lf_q(e));
        }
        if (N.give.empty())
        {
            N.stage = N.next;
            N.t = t + (N.next == "trim" ? 1.5 : 3);
        }
        return;
    }
    if (N.stage == "verify")
    {
        if (t < N.t || busy)
            return;
        if (!S.reEq.empty())
        {
            std::vector<std::string> r;
            for (auto &[s, sid] : S.reEq)
            {
                std::string e;
                bool ok = E->equip(pw, sid, s, e);
                if (ok)
                {
                    auto it = S.items.find(sid);
                    if (it != S.items.end() && --it->second <= 0)
                        S.items.erase(it);
                }
                r.push_back(std::to_string(s) + "=" + sid + (ok ? "" : "(fail:" + e + ")"));
            }
            S.reEq.clear();
            std::string cs;
            if (E->worn(pw, cs))
                noteLiveWornStr(cs);
            L("join.worn act=equip res=" + lf_q(join(r, ",")) + " cur=" + lf_q(cs));
            N.t = t + 1.5;
            return;
        }
        sampleLiveWorn(pw);
        auto inv = invSnap(pw);
        std::vector<Give> give, take;
        std::vector<EqDiff> eq;
        n7Diff(S.items, inv.first, snapQT(S), give, take, eq);
        std::vector<Give> stuck;
        n7Cap(take, inv.first, n7Mag(pw, take), stuck);
        std::vector<std::string> bad;
        for (auto &x : give)
            bad.push_back(x.sid + ":-" + std::to_string(x.n));
        for (auto &x : take)
            bad.push_back(x.sid + ":+" + std::to_string(x.n));
        L(fmt("save.restore ok=1 give=%d take=%d money=%d want_money=%d diff=%d%s", N.res.give, N.res.take,
              (int)inv.second, (int)S.money, (int)bad.size(),
              bad.empty() ? "" : (" items=" + lf_q(join(bad, ",", 0, 6))).c_str()));
        if (!stuck.empty())
            L("save.restore act=mag_extra items=" + lf_q(n7StuckTxt(stuck)));
        if (!eq.empty())
            n7EqLog(eq, "excluded");
        std::optional<std::string> sxId = S.sxId;
        N.stage = "idle";
        N.snap.reset();
        N.done += 1;
        if (sxId)
            E->sxMark(*sxId, "applied");
        Pair p;
        p.kind = Pair::force;
        p.serial = ++pairSerial;
        Q.n7Pair = p;
    }
}

int csCount()
{
    int n = 0;
    for (auto &kv : Q.ap)
        n += kv.second;
    return n;
}

bool hostinvHasLocalSave()
{
    auto dir = svDir();
    if (!dir)
        return true;
    if (!svNewestDisk().empty())
        return true;
    return !firstGuid32(E->saveList()).empty();
}

bool hostinvExecLoad(const char *why, int hl, bool checkCooldown = true)
{
    Id cpw = pawn();
    if (E->lsholdBusy() || !valid(cpw))
    {
        L(fmt("save.host_load act=skip why=load_in_flight src=%s lshold=%d pawn=%d", why ? why : "host_load",
              E->lsholdBusy() ? 1 : 0, valid(cpw) ? 1 : 0));
        return false;
    }
    if (checkCooldown && now() - N.hostinvLoadAt < 25.0 && cpw == N.hostinvLoadPawn)
    {
        L(fmt("save.host_load act=skip why=load_cooldown src=%s age_s=%.1f", why ? why : "host_load",
              now() - N.hostinvLoadAt));
        return false;
    }
    const bool isEarly = why && std::strcmp(why, "host_load_early") == 0;
    N.stage = "idle";
    N.snap.reset();
    N.svPend.reset();
    N.svGo = false;
    N.svDie = false;
    if (!isEarly)
        N.early.reset();
    N.again = false;
    Q.rbWait.reset();
    Q.rbQueue.reset();
    std::string err;
    E->lsholdRearm();
    bool ldo = E->loadLastSave(err);
    if (ldo)
    {
        N.hostinvLoadAt = now();
        N.hostinvLoadPawn = cpw;
        N.hostinvSawUnload = false;
    }
    L(fmt("save.host_load act=lshold_rearm ok=%d why=%s hl=%d%s", ldo ? 1 : 0, why ? why : "-", hl,
          err.empty() ? "" : (" err=" + lf_q(err)).c_str()));
    return ldo;
}

bool hostinvFollow(const char *why, bool checkCooldown = true, int wantHl = -1)
{
    const int effHl = wantHl >= 0 ? wantHl : N.hl;
    Id cpw = pawn();
    if (E->lsholdBusy() || !valid(cpw))
    {
        L(fmt("save.host_load act=skip why=load_in_flight src=%s lshold=%d pawn=%d", why ? why : "host_load",
              E->lsholdBusy() ? 1 : 0, valid(cpw) ? 1 : 0));
        return false;
    }
    if (checkCooldown && now() - N.hostinvLoadAt < 25.0 && cpw == N.hostinvLoadPawn)
    {
        L(fmt("save.host_load act=skip why=load_cooldown src=%s age_s=%.1f", why ? why : "host_load",
              now() - N.hostinvLoadAt));
        return false;
    }
    if (!hostinvHasLocalSave())
    {
        if (!E->pawnAlive(pawn()))
        {
            L("save.host_load act=skip_pre_autosave why=pawn_dead");
            N.hostinvPendAt.reset();
            N.hostinvPendWhy.clear();
            return hostinvExecLoad(why, effHl, checkCooldown);
        }
        if (!N.hostinvPendAt)
        {
            N.hostinvPendWhy = why ? why : "host_load";
            N.hostinvPendAt = now();
            N.hostinvPendHl = effHl;
            std::string err;
            bool ok = true;
            if (!Q.csWait)
                ok = E->forcedAutoSave(err);
            L(fmt("save.host_load act=pre_autosave ok=%d why=%s%s", ok ? 1 : 0, N.hostinvPendWhy.c_str(),
                  err.empty() ? "" : (" err=" + lf_q(err)).c_str()));
        }
        else
        {
            N.hostinvPendWhy = why ? why : N.hostinvPendWhy;
            N.hostinvPendHl = effHl;
        }
        return false;
    }
    N.hostinvPendAt.reset();
    N.hostinvPendWhy.clear();
    return hostinvExecLoad(why, effHl, checkCooldown);
}

void hostinvPendPoll(double t)
{
    if (!N.hostinvPendAt)
        return;
    if (E->lsholdBusy() || !valid(pawn()))
        return;
    if (hostinvHasLocalSave())
    {
        std::string why = N.hostinvPendWhy;
        int phl = N.hostinvPendHl;
        if (hostinvExecLoad(why.c_str(), phl, false))
        {
            N.hostinvPendAt.reset();
            N.hostinvPendWhy.clear();
        }
        return;
    }
    double elapsed = t - *N.hostinvPendAt;
    if (elapsed >= 15.0)
    {
        std::string why = N.hostinvPendWhy;
        int phl = N.hostinvPendHl;
        Lw(fmt("save.host_load act=pre_autosave_timeout why=%s elapsed_s=%.1f", why.c_str(), elapsed));
        hostinvExecLoad(why.c_str(), phl, false);
        N.hostinvPendAt.reset();
        N.hostinvPendWhy.clear();
    }
}

void n7Boot(const std::string &cid, int kh)
{
    if (fl("csave") != 1)
        return;
    if (!Q.bootRec || Q.bootRec->done || kh < 0 || cid.empty() || N.stage != "idle" || Q.rbWait)
        return;
    BootRec &R = *Q.bootRec;
    Id pw = pawn();
    if (!(valid(pw) && pw == R.addr))
        return;
    R.done = true;
    if (N.bootGo)
    {
        N.bootGo = false;
        L(fmt("save.boot act=paired_loaded cli_n=%d kh=%d", R.n, kh));
        return;
    }
    if (fl("hostinvsave", 1) == 1)
    {
        if (R.n == 0 && !R.wc.has_value() && kh > 0 && client() && !E->lsholdBusy() &&
            (!N.shared || fl("n7shared") == 1))
        {
            L(fmt("save.boot act=hostinvsave_bootstrap cli_n=0 kh=%d", kh));
            hostinvFollow("boot_no_lshold");
            return;
        }
        L(fmt("save.boot act=hostinvsave cli_n=%d kh=%d", R.n, kh));
        return;
    }
    BootRec Rc = R;
    if (sxBoot(cid, kh, Rc))
        return;
    bool other = isOther(Rc, cid);
    if (!other && Rc.n <= kh)
    {
        L(fmt("save.boot act=matched cid=%s cli_n=%d kh=%d catchup=%d", cid.c_str(), Rc.n, kh, Rc.n < kh ? 1 : 0));
        if (fl("n7sv") == 1 && !N.shared && Q.n7Pair.kind == Pair::none)
        {
            Sv &v = svSt();
            auto dir = svDir();
            std::string diskNw = svNewestDisk();
            bool hasPaired = false;
            if (dir && !diskNw.empty())
                for (auto &r : v.rows)
                    if (r.guid == diskNw && r.tot == kh &&
                        svSig(*dir + r.guid + ".sav") == std::optional<std::string>(r.sig))
                    {
                        hasPaired = true;
                        break;
                    }
            if (!hasPaired || v.dirty)
            {
                Pair p;
                p.kind = Pair::table;
                p.serial = ++pairSerial;
                p.hs = N.hs;
                p.kh = kh;
                p.cid = cid;
                p.at = now();
                Q.n7Pair = p;
                const double soon = std::max(now() + 2.0, csSpawnAt + fl("cscalm", 15));
                if (Q.csNext > soon)
                    Q.csNext = soon;
                L(fmt("save.csave1 act=arm_initial save=%s kh=%d delay_s=%.0f",
                      diskNw.empty() ? "-" : sub8(diskNw).c_str(), kh, std::max(0.0, Q.csNext - now())));
            }
        }
        return;
    }
    const char *kind = other ? "other_campaign" : "ahead";
    if (N.shared && fl("n7shared") != 1)
    {
        L(fmt("save.boot act=skip why=shared_dir kind=%s cid=%s cli_cid=%s cli_n=%d kh=%d", kind, cid.c_str(),
              ts(Rc.cid).c_str(), Rc.n, kh));
        return;
    }
    std::optional<Row> pick;
    if (fl("n7sv") == 1 && fl("qrollback") == 1)
        pick = svFind(kh, cid);
    if (!pick)
    {
        L(fmt("save.boot act=skip why=no_paired_save kind=%s cid=%s cli_cid=%s cli_n=%d kh=%d n7sv=%d", kind,
              cid.c_str(), ts(Rc.cid).c_str(), Rc.n, kh, fl("n7sv") == 1 ? 1 : 0));
        return;
    }
    L(fmt("save.boot act=follow_paired kind=%s pick=%s pick_kh=%d cid=%s", kind, sub8(pick->guid).c_str(), pick->tot,
          cid.c_str()));
    N.bootGo = true;
    n7FollowImpl();
    if (N.snap && other)
        N.snap->skip = true;
    if (N.stage == "idle")
        N.bootGo = false;
}

bool parseB(const std::string &b, long long &g, std::string &cid, int &hl, int &hs, int &kh, std::string &tag)
{
    Cur c{b};
    std::string sg, shl, shs, skh;
    if (!(c.digits(&sg) && c.ch(',') && c.digits() && c.ch(',') && c.word(&cid) && c.ch(',') && c.digits(&shl) &&
          c.ch(',') && c.digits(&shs) && c.ch(',') && c.digits(&skh, true) && c.ch(',') && c.word(&tag)))
        return false;
    g = std::atoll(sg.c_str());
    hl = std::atoi(shl.c_str());
    hs = std::atoi(shs.c_str());
    kh = std::atoi(skh.c_str());
    return true;
}

void n7Early(double t, bool ok)
{
    auto hp = part("HLD");
    if (!hp)
        return;
    Cur c{*hp};
    std::string sn, skh, guid;
    if (!(c.digits(&sn) && c.ch(',') && c.digits(&skh, true) && c.ch(',') && c.word(&guid)))
        return;
    int n = std::atoi(sn.c_str());
    int kh = std::atoi(skh.c_str());
    if (!N.hldSeen || n < *N.hldSeen)
    {
        N.hldSeen = n;
        return;
    }
    if (n == *N.hldSeen)
    {
        if (N.early && t - N.early->at > fl("qrbmax", 240) + 30)
        {
            L(fmt("save.early act=timeout elapsed_s=%.0f", t - N.early->at));
            N.early.reset();
        }
        return;
    }
    N.hldSeen = n;
    std::string g8 = guid.substr(0, 8);
    if (fl("hostinvsave", 1) == 1)
    {
        if (fl("n7early") != 1)
        {
            N.hldPendingAt = t;
            L(fmt("save.early act=defer why=hostinvsave_n7early_off save=%s seq=%d kh=%d", g8.c_str(), n, kh));
            return;
        }
        if (!ok || fl("csave") != 1 || fl("qrollback") != 1)
        {
            L(fmt("save.early act=skip why=blocked seq=%d", n));
            return;
        }
        const bool loadRecent = N.hostinvLoadAt > -1e8 && (t - N.hostinvLoadAt) < 25.0;
        if ((N.early && N.early->his) || E->lsholdBusy() || N.hostinvPendAt.has_value() || loadRecent)
        {
            N.hldPendingAt = t;
            Early e;
            e.n = n;
            e.kh = kh;
            e.guid = guid;
            e.at = t;
            e.his = true;
            e.rearmed = true;
            N.early = e;
            L(fmt("save.early act=rearm why=hostinvsave_in_flight save=%s seq=%d kh=%d lshold=%d", g8.c_str(), n, kh,
                  E->lsholdBusy() ? 1 : 0));
            return;
        }
        if ((Q.bootRec && !Q.bootRec->done) || !valid(pawn()) || joinBusy())
        {
            N.hldPendingAt = t;
            L(fmt("save.early act=defer why=hostinvsave_boot save=%s seq=%d kh=%d", g8.c_str(), n, kh));
            return;
        }
        const bool started = hostinvFollow("host_load_early", false, N.hl);
        N.hldPendingAt = t;
        if (started || N.hostinvPendAt.has_value())
        {
            Early e;
            e.n = n;
            e.kh = kh;
            e.guid = guid;
            e.at = t;
            e.his = true;
            e.rearmed = !started;
            N.early = e;
            L(fmt("save.early act=follow why=hostinvsave save=%s seq=%d kh=%d pend=%d", g8.c_str(), n, kh,
                  N.hostinvPendAt.has_value() ? 1 : 0));
        }
        else
        {
            L(fmt("save.early act=defer why=hostinvsave_load_fail save=%s seq=%d kh=%d", g8.c_str(), n, kh));
        }
        return;
    }
    if (fl("n7early") != 1)
        return;
    bool always = fl("n7always") == 1;
    if (!N.dieGo && !always)
    {
        L(fmt("save.early act=skip why=wait_world seq=%d save=%s kh=%d", n, g8.c_str(), kh));
        return;
    }
    if (N.stage != "idle")
    {
        L(fmt("save.early act=skip why=busy seq=%d", n));
        return;
    }
    if (!ok || fl("csave") != 1 || fl("qrollback") != 1)
    {
        L(fmt("save.early act=skip why=blocked seq=%d", n));
        return;
    }
    bool die = N.dieGo;
    N.dieGo = false;
    if (kh >= 0)
        N.kh = kh;
    L(fmt("save.early act=follow why=%s save=%s seq=%d kh=%d", die ? "both_died" : "n7always", g8.c_str(), n, kh));
    Early e;
    e.n = n;
    e.kh = kh;
    e.guid = guid;
    e.at = t;
    N.early = e;
    n7FollowImpl();
    if (N.stage == "idle" && N.svPend)
        N.svDie = die;
    else if (N.stage == "idle" && !N.svPend)
    {
        N.early.reset();
        N.dieGo = die;
        L("save.early act=defer why=not_started");
    }
}

// A host load moves the timeline onto one save. The directory still holds every other .sav — including an
// autosave written after the loaded one — so its stamp must not be mistaken for a save created after the load.
// Re-baseline the poll stamp to the post-load directory state.
void n7BaselineAfterLoad()
{
    if (N.sv)
    {
        N.sv.reset();
        L("save.watch act=baseline why=host_load");
    }
    N.sig = n7Sig();
    N.pollAt = N.t + fl("n7poll", 2);
}

// vaultHostLoad() has unpacked the save's quest_log; N.kh still holds the count read before the load, which may
// belong to a save that was already on disk (an autosave from a later session).
void refreshHostKhAfterLoad()
{
    if (!N.kh)
        return;
    const int kh = E->hostLogSize();
    if (kh >= 0)
        *N.kh = kh;
}

// Emit the readiness log this settle held back while its host load was in flight, using the post-load count.
void publishSettleLogs()
{
    if (N.readyLogPend)
    {
        N.readyLogPend = false;
        L(fmt("save.host_ready kh=%d", N.kh ? *N.kh : -1));
    }
    if (N.loadLogPend)
    {
        N.loadLogPend = false;
        auto gen = E->hostGen();
        L(fmt("save.host_load hl=%d gen=%s kh=%d", N.hl, gen ? std::to_string(*gen).c_str() : "nil",
              N.kh ? *N.kh : -1));
    }
}

void wpFreezeFinish(int hs, int kh, bool forLoad, bool hadWant, bool bumpHl, uint64_t gen, bool ok,
                    const std::string &g, const std::string &e)
{
    int khShown = kh;
    if (ok)
    {
        if (gen == N.wpGen && !g.empty())
        {
            if (forLoad)
            {
                N.sxLd = false;
                E->vaultHostLoad(g);
                if (N.pend)
                    N.pendLoaded = true;
                // vaultHostLoad() unpacked the save's quest_log: the count read before it belongs to whatever
                // save was on disk before the load, not to this timeline.
                refreshHostKhAfterLoad();
                if (N.kh)
                    khShown = *N.kh;
                n7BaselineAfterLoad();
            }
            else
            {
                E->vaultHostSave(g);
            }
        }
        L(fmt("wpkg.freeze ok=1 hs=%d kh=%d save=%s loaded=%d", hs, forLoad ? khShown : kh, g.c_str(),
              hadWant ? 1 : 0));
        if (forLoad)
            publishSettleLogs();
    }
    else
    {
        // No load ran, so the readiness log keeps the settle kh; emit it before the freeze failure it preceded.
        if (forLoad)
            publishSettleLogs();
        Lw(fmt("wpkg.freeze ok=0 hs=%d kh=%d err=%s", hs, kh, lf_q(e).c_str()));
    }
    if (bumpHl && gen == N.wpGen)
    {
        N.hl += 1;
        auto hgen = E->hostGen();
        L(fmt("save.host_load hl=%d gen=%s kh=%d", N.hl, hgen ? std::to_string(*hgen).c_str() : "nil", khShown));
    }
}

void wpFreezePoll()
{
    while (!N.wpJobs.empty())
    {
        const N7::WpJob &j = N.wpJobs.front();
        bool done = false, ok = false;
        std::string g, e;
        if (!E->wpFreezePoll(j.seq, done, ok, g, e))
        {
            N7::WpJob stale = j;
            N.wpJobs.pop_front();
            N.wpFreezing = !N.wpJobs.empty();
            wpFreezeFinish(stale.hs, stale.kh, stale.forLoad, stale.hadWant, stale.bumpHl, stale.gen, false, {},
                           "worker result missing");
            continue;
        }
        if (!done)
            break;
        N7::WpJob fin = j;
        N.wpJobs.pop_front();
        N.wpFreezing = !N.wpJobs.empty();
        wpFreezeFinish(fin.hs, fin.kh, fin.forLoad, fin.hadWant, fin.bumpHl, fin.gen, ok, g, e);
    }
    N.wpFreezing = !N.wpJobs.empty();
}

void wpFreezeBegin(const std::string &wantGuid, bool forLoad, bool bumpHl = false)
{
    if (fl("wpkg", 1) != 1 || fl("sxjoin") != 1 || !N.kh)
    {
        if (forLoad)
            publishSettleLogs();
        return;
    }
    uint64_t seq = 0;
    std::string g, e;
    const int hs = N.hs;
    const int kh = *N.kh;
    const bool hadWant = !wantGuid.empty();
    const uint64_t gen = N.wpGen;
    if (!E->wpFreezeStart(hs, kh, wantGuid, seq, g, e))
    {
        wpFreezeFinish(hs, kh, forLoad, hadWant, bumpHl, gen, false, g, e);
        return;
    }
    if (seq == 0)
    {
        wpFreezeFinish(hs, kh, forLoad, hadWant, bumpHl, gen, true, g, e);
        return;
    }
    N.wpJobs.push_back(N7::WpJob{seq, hs, kh, forLoad, hadWant, bumpHl, gen});
    N.wpFreezing = true;
}

std::string wpAsk(int hs, int kh, const std::string &cid, bool ok, double t)
{
    if (fl("hostinvsave", 1) == 1)
        return "";
    if (fl("wpkg", 1) != 1 || fl("sxjoin") != 1)
        return "";
    if (!ok)
    {
        L(fmt("wpkg.ask ok=0 why=shared_dir hs=%d", hs));
        return "";
    }
    if (N.wp)
        L(fmt("wpkg.ask act=supersede hs=%d prev_hs=%d", hs, N.wp->hs));
    Wp w;
    w.id = "9" + wallId();
    w.hs = hs;
    w.kh = kh;
    w.cid = cid;
    w.at = t;
    N.wp = w;
    return w.id;
}

void wpTick(double t)
{
    if (!N.wp || N.sx || E->lsholdBusy())
        return;
    Wp &W = *N.wp;
    if (!W.asked)
    {
        if (!E->sxWant(W.id))
        {
            Lw(fmt("wpkg.ask ok=0 why=want_write_fail hs=%d", W.hs));
            N.wp.reset();
            return;
        }
        W.asked = true;
        W.at = t;
        L(fmt("wpkg.ask ok=1 hs=%d kh=%d cid=%s req=%s", W.hs, W.kh, W.cid.empty() ? "-" : W.cid.c_str(),
              W.id.c_str()));
        return;
    }
    std::string d;
    std::string st = E->sxIn(W.id, d);
    if (st == "ready")
    {
        int kh = -1, hs = -1;
        long long sz = 0;
        std::string cid, e;
        bool ok = E->wpTake(W.id, kh, hs, cid, sz, e);
        if (ok)
        {
            N.wspWake = true;
            N.wspCheckedFile.clear();
            L(fmt("wpkg.recv ok=1 hs=%d kh=%d cid=%s req=%s elapsed_s=%.1f bytes=%lld asked_hs=%d", hs, kh,
                  cid.empty() ? "-" : cid.c_str(), W.id.c_str(), t - W.at, sz, W.hs));
        }
        else
            Lw(fmt("wpkg.recv ok=0 hs=%d err=%s", W.hs, lf_q(e).c_str()));
        E->sxWant("");
        N.wp.reset();
        return;
    }
    if (t - W.at > fl("wpkgwait", 180))
    {
        Lw(fmt("wpkg.recv ok=0 why=timeout hs=%d elapsed_s=%.0f state=%s detail=%s", W.hs, t - W.at, st.c_str(),
               lf_q(d).c_str()));
        E->sxWant("");
        N.wp.reset();
    }
}

void wspRow(const Wsp &W)
{
    Sv &v = svSt();
    auto dir = svDir();
    if (!dir)
        return;
    E->statTailInvalidate(*dir + W.guid + ".sav");
    auto s = svSig(*dir + W.guid + ".sav");
    if (!s)
        return;
    std::string hg = wpLastHostGuid();
    for (auto &r : v.rows)
        if (r.guid == W.guid)
        {
            r.sig = *s;
            if (!hg.empty())
                r.hguid = hg;
        }
    if (v.base)
        (*v.base)[W.guid] = *s;
    svSave(v);
}

static std::string wpReq(const std::string &file)
{
    size_t a = file.rfind("__");
    size_t b = file.rfind(".pkg");
    if (a == std::string::npos || b == std::string::npos || b <= a + 2)
        return "?";
    return file.substr(a + 2, b - a - 2);
}

void wspTick(double t)
{
    if (fl("hostinvsave", 1) == 1)
        return;
    if (fl("wsplice", 1) != 1 || fl("wpkg", 1) != 1 || fl("n7sv") != 1 || fl("csave") != 1 || !client())
        return;
    if (N.wsp && N.wsp->run)
    {
        Wsp &W = *N.wsp;
        std::string d;
        std::string st = E->wspPoll(d);
        if (st == "run")
        {
            if (t - W.at > fl("wsplicewait", 120))
            {
                E->wspCancel();
                Lw(fmt("wsplice.run ok=0 why=timeout save=%s elapsed_s=%.0f", sub8(W.guid).c_str(), t - W.at));
                N.wspLast = W.key;
                N.wsp.reset();
                N.wspCheckedFile.clear();
            }
            return;
        }
        N.wspLast = W.key;
        if (st == "done")
        {
            wspRow(W);
            L(fmt("wsplice.run ok=1 save=%s seq=%d hs=%d kh=%d elapsed_s=%.1f detail=%s", sub8(W.guid).c_str(), W.seq,
                  W.hs, W.kh, t - W.at, lf_q(d).c_str()));
        }
        else
            Lw(fmt("wsplice.run ok=0 state=%s save=%s hs=%d detail=%s", st.c_str(), sub8(W.guid).c_str(), W.hs,
                   lf_q(d).c_str()));
        N.wsp.reset();
        N.wspCheckedFile.clear();
        return;
    }
    if (Q.csWait || N.stage != "idle" || N.sx)
        return;
    if (!N.wspWake && t < N.wspPollAt)
        return;
    N.wspWake = false;
    N.wspPollAt = t + 1.0;
    std::string file, cid;
    int kh = -1, hs = -1;
    if (!E->wpLast(file, cid, kh, hs))
    {
        N.wspCheckedFile.clear();
        return;
    }
    if (file == N.wspCheckedFile)
        return;
    Sv &v = svSt();
    const Row *pick = nullptr;
    const bool bound = fl("wspair", 1) == 1;
    const std::string req = wpReq(file);
    for (auto &r : v.rows)
        if (r.tot == kh && (r.cid == "-" || cid.empty() || r.cid == cid) && (!bound || r.wp == req) &&
            (!pick || r.seq > pick->seq))
            pick = &r;
    if (N.wspSeenFile != file)
    {
        N.wspSeenFile = file;
        N.wspSeenAt = t;
        N.wspWarned = false;
    }
    if (!pick)
    {
        if (!N.wspWarned && t - N.wspSeenAt > fl("wpkgwait", 180))
        {
            N.wspWarned = true;
            Lw(fmt("wsplice.wait ok=0 why=no_client_save hs=%d kh=%d bound=%d req=%s elapsed_s=%.0f", hs, kh,
                   bound ? 1 : 0, req.c_str(), t - N.wspSeenAt));
        }
        if (N.wspWarned)
            N.wspCheckedFile = file;
        return;
    }
    std::string key = file + "|" + pick->guid;
    if (key == N.wspLast)
    {
        N.wspCheckedFile = file;
        return;
    }
    auto dir = svDir();
    if (!dir)
        return;
    if (svSig(*dir + pick->guid + ".sav") != std::optional<std::string>(pick->sig))
        return;
    std::string e;
    if (!E->wspStart(*dir, pick->guid, file, fl("wspos", 1) == 1, fl("wstrip", 1) == 1, e))
    {
        N.wspLast = key;
        N.wspCheckedFile = file;
        Lw(fmt("wsplice.start ok=0 save=%s hs=%d err=%s", sub8(pick->guid).c_str(), hs, lf_q(e).c_str()));
        return;
    }
    Wsp w;
    w.key = key;
    w.file = file;
    w.guid = pick->guid;
    w.cid = cid;
    w.kh = kh;
    w.hs = hs;
    w.seq = pick->seq;
    w.at = t;
    w.run = true;
    N.wsp = w;
    L(fmt("wsplice.start ok=1 save=%s seq=%d hs=%d kh=%d file=%s", sub8(pick->guid).c_str(), pick->seq, hs, kh,
          lf_q(file).c_str()));
}

void n7Client()
{
    Id cpw = pawn();
    if (N.hostinvLoadAt > -1e8)
    {
        if (!valid(cpw))
            N.hostinvSawUnload = true;
        else if (N.hostinvSawUnload || (N.hostinvLoadPawn && cpw != N.hostinvLoadPawn))
        {
            N.hostinvLoadAt = -1e9;
            N.hostinvLoadPawn = 0;
            N.hostinvSawUnload = false;
            if (N.early && N.early->his && !N.early->rearmed)
            {
                N.early->completed = true;
                N.early->kh = -1;
            }
            if (!N.early || !N.early->rearmed)
                N.hldPendingAt.reset();
        }
    }
    auto bp = part("B");
    std::string b = bp ? *bp : std::string();
    long long g = 0;
    std::string cid, tag;
    int hl = 0, hs = 0, kh = 0;
    double t = now();
    if (N.hldPendingAt && t - *N.hldPendingAt >= 60.0 && !(N.early && N.early->his && E->lsholdBusy()))
        N.hldPendingAt.reset();
    if (!parseB(b, g, cid, hl, hs, kh, tag))
    {
        if (!b.empty() && !N.warned)
        {
            N.warned = true;
            Lw("save.n7 ok=0 why=missing_b_fields");
        }
        if (E->peerState() == peerNone)
        {
            N.hostinvPendAt.reset();
            N.hostinvPendWhy.clear();
            N.early.reset();
            N.hldPendingAt.reset();
        }
        hostinvPendPoll(t);
        if (N.stage != "idle")
            n7Stage();
        return;
    }
    int sess = E->peerSessions();
    if (N.sess != std::optional<int>(sess))
    {
        N.sess = sess;
        N.hldSeen.reset();
        N.hldPendingAt.reset();
        N.hostinvPendAt.reset();
        N.hostinvPendWhy.clear();
        N.hostinvLoadAt = -1e9;
        N.hostinvLoadPawn = 0;
        N.hostinvSawUnload = false;
        N.early.reset();
        N.again = false;
        N.g = g;
        N.hl = hl;
        N.hs = hs;
        if (kh >= 0)
            N.kh = kh;
        else
            N.kh.reset();
        N.cid = cid;
        N.shared = tag == n7Tag(n7Path());
        L(fmt("save.session sess=%d hl=%d hs=%d kh=%s gen=%lld shared=%d", sess, hl, hs, ti(N.kh).c_str(), g,
              N.shared ? 1 : 0));
        if (fl("n7reboot", 1) == 1 && Q.bootRec && Q.bootRec->done)
        {
            Id pw = pawn();
            if (valid(pw) && pw == Q.bootRec->addr)
            {
                Q.bootRec->done = false;
                Q.bootRec->n = csCount();
                L(fmt("save.boot act=rearm sess=%d cli_n=%d", sess, Q.bootRec->n));
            }
        }
        n7Boot(cid, kh);
        return;
    }
    if (N.cid != std::optional<std::string>(cid) && fl("qnohold") != 1)
    {
        if (N.cid)
            L(fmt("save.campaign act=changed from=%s to=%s gen=%lld", N.cid->c_str(), cid.c_str(), g));
        N.cid = cid;
        N.g = g;
    }
    if (kh >= 0)
        N.kh = kh;
    n7Boot(cid, kh);
    bool ok = !N.shared || fl("n7shared") == 1;
    if (hs > N.hs)
    {
        N.hs = hs;
        if (!E->lsholdBusy())
        {
            Pair p;
            p.kind = Pair::table;
            p.serial = ++pairSerial;
            p.hs = hs;
            p.kh = kh;
            p.cid = cid;
            p.at = t;
            Q.n7Pair = p;
            L(fmt("save.csave1 act=%s hs=%d kh=%d cid=%s", ok ? "arm" : "skip_shared", hs, kh,
                  cid.empty() ? "-" : cid.c_str()));
            Q.n7Pair.wp = wpAsk(hs, kh, cid, ok, t);
        }
    }
    wpTick(t);
    wspTick(t);
    n7Early(t, ok);
    hostinvPendPoll(t);
    if (N.again && N.stage == "idle" && hl <= N.hl)
    {
        N.again = false;
        L("save.follow act=retry why=early_mismatch");
        n7FollowImpl();
    }
    if (hl > N.hl && N.early)
    {
        N.hldPendingAt.reset();
        N.dieGo = false;
        Early e = *N.early;
        N.early.reset();
        N.hl = hl;
        N.g = g;
        if (e.his)
        {
            const bool loadRecent = N.hostinvLoadAt > -1e8 && (t - N.hostinvLoadAt) < 25.0;
            const bool inFlight = E->lsholdBusy() || N.hostinvPendAt.has_value() || loadRecent;
            const bool forceRearmed = e.rearmed && !inFlight;
            if (!forceRearmed && (kh == e.kh || e.completed))
                L(fmt("save.early act=matched hl=%d kh=%d elapsed_s=%.1f his=1 in_flight=%d", hl, kh, t - e.at,
                      inFlight ? 1 : 0));
            else if (!forceRearmed && e.kh >= 0 && kh > e.kh && fl("n7samepair", 1) == 1)
                L(fmt("save.early act=same_pair hl=%d kh=%d early_kh=%d delta=%d his=1 in_flight=%d", hl, kh, e.kh,
                      kh - e.kh, inFlight ? 1 : 0));
            else if (inFlight)
                L(fmt("save.early act=matched_in_flight hl=%d kh=%d early_kh=%d elapsed_s=%.1f", hl, kh, e.kh,
                      t - e.at));
            else if (ok && fl("csave") == 1 && fl("qrollback") == 1)
            {
                L(fmt("save.early act=retry_hostinv hl=%d kh=%d early_kh=%d%s", hl, kh, e.kh,
                      forceRearmed ? " why=rearmed" : ""));
                hostinvFollow("host_load_early_retry", false, hl);
            }
        }
        else if (kh == e.kh)
            L(fmt("save.early act=matched hl=%d kh=%d elapsed_s=%.1f", hl, kh, t - e.at));
        else if (e.kh >= 0 && kh > e.kh && fl("n7samepair", 1) == 1)
            L(fmt("save.early act=same_pair hl=%d kh=%d early_kh=%d delta=%d", hl, kh, e.kh, kh - e.kh));
        else if (N.stage != "idle")
        {
            N.again = true;
            L(fmt("save.early act=queue_retry hl=%d kh=%d early_kh=%d", hl, kh, e.kh));
        }
        else
        {
            L(fmt("save.early act=retry_now hl=%d kh=%d early_kh=%d", hl, kh, e.kh));
            n7FollowImpl();
        }
    }
    else if (hl > N.hl)
    {
        N.hldPendingAt.reset();
        bool die = N.dieGo;
        N.dieGo = false;
        bool his = fl("hostinvsave", 1) == 1;
        bool always = fl("n7always") == 1;
        bool cut = his || N.g != std::optional<long long>(g) || die;
        if (die)
            L(fmt("save.host_load act=follow why=both_died hl=%d", hl));
        else if (!cut && always)
            L(fmt("save.host_load act=follow why=n7always hl=%d gen=%lld", hl, g));
        if (his && cut && ok && fl("csave") == 1 && fl("qrollback") == 1)
        {
            if (E->lsholdBusy() || !valid(cpw))
            {
                if (die)
                    N.dieGo = true;
                return;
            }
            N.hl = hl;
            N.g = g;
            hostinvFollow(die ? "both_died" : "host_load", false, hl);
        }
        else
        {
            N.hl = hl;
            N.g = g;
            if (!cut && !always)
                L(fmt("save.host_load act=skip why=no_step_loss hl=%d gen=%lld", hl, g));
            else if (!his && N.stage != "idle")
                L(fmt("save.host_load act=skip why=busy hl=%d", hl));
            else if (!ok)
                L(fmt("save.host_load act=skip why=shared_dir hl=%d gen=%lld", hl, g));
            else if (fl("csave") != 1 || fl("qrollback") != 1)
                L(fmt("save.host_load act=skip why=flags_off hl=%d", hl));
            else
                n7FollowImpl();
        }
    }
    else if (hl < N.hl)
        N.hl = hl;
    if (N.stage != "idle")
        n7Stage();
}

std::string hostReadCid()
{
    std::string raw;
    if (!E || !E->readText("quest_log.id", raw))
        return {};
    size_t e = raw.find('\n');
    std::string s = e == std::string::npos ? raw : raw.substr(0, e);
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    if (s.empty() || s.size() > 64)
        return {};
    for (char c : s)
        if (!(std::isalnum((unsigned char)c) || c == '_' || c == '-'))
            return {};
    return s;
}

void syncHostTimeline()
{
    const std::string cid = N.cid.value_or("");
    const int kh = N.kh.value_or(-1);
    const bool busy = (N.pend.has_value() && !N.pendLoaded) || N.wpFreezing || N.hldReloadPend;
    if (!N.tlInit || cid != N.tlCid || kh != N.tlKh || busy != N.tlBusy)
    {
        N.tlInit = true;
        N.tlCid = cid;
        N.tlKh = kh;
        N.tlBusy = busy;
        s2m_vault::host_set_timeline(cid, kh, busy);
        if (E)
            E->linkTimeline(kh);
    }
}

void n7Host()
{
    struct TimelineSyncGuard
    {
        ~TimelineSyncGuard()
        {
            syncHostTimeline();
        }
    } tlGuard;
    double t = now();
    wpFreezePoll();
    std::string lbGuid;
    int curLb = E->loadBegins(lbGuid);
    if (N.addr && curLb > N.hldReloadSeq)
    {
        N.hldReloadSeq = curLb;
        N.hldReloadPend = true;
        N.sxLd = true;
        N.sv.reset();
        ++N.wpGen;
    }
    if (!N.cid || t >= N.cidPollAt)
    {
        N.cidPollAt = t + 2.0;
        std::string hc = hostReadCid();
        if (!hc.empty())
            N.cid = hc;
    }
    Id pw = pawn();
    if (valid(pw) && N.addr && pw == *N.addr && N.lostPawn && !N.hldReloadPend && (t - N.lostPawnAt) < 0.8)
    {
        N.lostPawn = false;
        N.lostPawnAt = -1e9;
    }
    const bool holdSx = !valid(pw) || N.sxLd || (N.pend && !N.pendLoaded) || N.wpFreezing || N.lostPawn ||
                        N.hldReloadPend || !E->lsHostUp();
    std::string hst = fl("sxjoin") == 1 ? E->sxHost(holdSx ? -1 : (N.kh ? *N.kh : -1)) : std::string();
    if (!valid(pw))
    {
        if (N.addr && !N.lostPawn)
        {
            N.lostPawn = true;
            N.lostPawnAt = t;
        }
        return;
    }
    if (!N.path)
        N.path = n7Path();
    if (!N.addr)
    {
        N.addr = pw;
        N.pend = t;
        N.pendEarly = false;
        N.pendLoaded = false;
        N.pendProbeAt = -1e9;
        N.first = true;
        N.lostPawn = false;
        N.lostPawnAt = -1e9;
        N.hldReloadSeq = curLb;
        N.hldReloadPend = false;
    }
    else if (pw != *N.addr || (N.lostPawn && (N.hldReloadPend || (t - N.lostPawnAt) >= 0.8)))
    {
        N.addr = pw;
        N.pend = t;
        N.pendEarly = false;
        N.pendLoaded = false;
        N.pendProbeAt = -1e9;
        N.first = false;
        N.lostPawn = false;
        N.lostPawnAt = -1e9;
        N.hldReloadSeq = curLb;
        N.hldReloadPend = false;
        N.sxLd = true;
        N.sv.reset();
        N.hsvKhT = -1;
        N.hsvSigT.reset();
        N.hsvAt = -1;
        ++N.wpGen;
    }
    else if (N.lostPawn)
    {
        N.lostPawn = false;
        N.lostPawnAt = -1e9;
    }
    // A reload whose save has a usable NolaMeta envelope does not have to wait for the quest rollback check to settle
    // before the transfer can start: the vault load replaces the quest log, ledgers and timeline from that envelope
    // (and resets the quest state, which drops the pending check), so the check has nothing left to cut and the
    // package carries the same content at any later time. Saves without an envelope take the settled path below.
    if (N.pend && !N.first && !N.pendEarly && !N.pendLoaded && !N.wpFreezing && N.kh && t - N.pendProbeAt >= 1.0 &&
        !E->lsholdBusy() && fl("hostinvsave", 1) == 1 && fl("csave") == 1 && fl("qrollback") == 1 &&
        fl("wpkg", 1) == 1 && fl("sxjoin") == 1)
    {
        N.pendProbeAt = t;
        std::string loadedGuid;
        E->loadBegins(loadedGuid);
        if (loadedGuid.size() == 32 && loadedGuid != "none" && E->vaultHostMetaReady(loadedGuid))
        {
            N.pendEarly = true;
            L(fmt("save.host_load act=early save=%s elapsed_s=%.1f", loadedGuid.substr(0, 8).c_str(), t - *N.pend));
            wpFreezeBegin(loadedGuid, true, false);
        }
    }
    if (N.pend && t >= *N.pend + 11 && !Q.rbCheckPending && qlSettled() &&
        !(N.pendEarly && !N.pendLoaded && N.wpFreezing))
    {
        const bool earlyLoaded = N.pendLoaded;
        N.pend.reset();
        N.pendEarly = false;
        N.pendLoaded = false;
        // After an early load N.kh is the loaded timeline's count: keep it, and keep the transfer open.
        if (!earlyLoaded)
            N.kh = E->hostLogSize();
        if (std::string hc = hostReadCid(); !hc.empty())
            N.cid = hc;
        if (!earlyLoaded)
            N.sxLd = true;
        N.sig = n7Sig();
        const bool wasFirst = N.first;
        const bool deferHl = !wasFirst && fl("hostinvsave", 1) == 1 && fl("wpkg", 1) == 1 && fl("sxjoin") == 1;
        const bool loadWillRun = fl("hostinvsave", 1) == 1;
        if (wasFirst)
            N.first = false;
        else if (!deferHl)
            N.hl += 1;
        if (loadWillRun)
        {
            // The load below unpacks the save's own quest_log; hold the readiness log until then.
            N.readyLogPend = wasFirst;
            N.loadLogPend = !wasFirst && !deferHl;
        }
        else if (wasFirst)
        {
            L(fmt("save.host_ready kh=%d", *N.kh));
        }
        else if (!deferHl)
        {
            auto gen = E->hostGen();
            L(fmt("save.host_load hl=%d gen=%s kh=%d", N.hl, gen ? std::to_string(*gen).c_str() : "nil", *N.kh));
        }
        if (loadWillRun && earlyLoaded)
        {
            // The vault load already ran for this pawn. Finish what wpFreezeFinish does for a deferred bump.
            if (deferHl)
            {
                N.hl += 1;
                auto hgen = E->hostGen();
                L(fmt("save.host_load hl=%d gen=%s kh=%d", N.hl, hgen ? std::to_string(*hgen).c_str() : "nil",
                      N.kh ? *N.kh : -1));
            }
            publishSettleLogs();
        }
        else if (loadWillRun)
        {
            std::string loadedGuid;
            E->loadBegins(loadedGuid);
            std::string want = (loadedGuid.size() == 32 && loadedGuid != "none")
                                   ? loadedGuid
                                   : ((N.hldGuid.size() == 32 && N.hldGuid != "none") ? N.hldGuid : std::string());
            if (fl("wpkg", 1) == 1 && fl("sxjoin") == 1)
                wpFreezeBegin(want, true, deferHl);
            else
            {
                N.sxLd = false;
                E->vaultHostLoad(want);
                refreshHostKhAfterLoad();
                n7BaselineAfterLoad();
                publishSettleLogs();
            }
        }
        return;
    }
    if (N.sxLd && !N.wpFreezing && !N.pend && !N.sv && !N.lostPawn && !N.hldReloadPend && E->lsHostUp() &&
        parseJoinHostStatus(hst) == JoinHostStatus::Refused && fl("sxhsave", 1) == 1 &&
        (N.hsvAt < 0 || t >= N.hsvAt + fl("sxhsavegap", 20)))
    {
        N.hsvAt = t;
        N.hsvN += 1;
        if (E->cineFrozen() || E->downed() || E->emNoSave())
        {
            N.hsvKhT = -1;
            N.hsvSigT.reset();
            L(fmt("join.host_autosave ok=0 why=blocked try=%d retry_s=%.0f", N.hsvN, fl("sxhsavegap", 20)));
        }
        else
        {
            N.hsvKhT = E->hostLogSize();
            N.hsvSigT = n7Sig();
            std::string e;
            bool ok = E->joinAutoSave(e);
            N.hsvKhA = E->hostLogSize();
            N.hsvSigA = n7Sig();
            L(fmt("join.host_autosave ok=%d try=%d%s", ok ? 1 : 0, N.hsvN,
                  e.empty() ? "" : (" detail=" + lf_q(e)).c_str()));
            L(fmt("join.host_autosave act=probe try=%d t=%.1f kh_trig=%d kh_after=%d sig_before=%s sig_after=%s",
                  N.hsvN, t, N.hsvKhT, N.hsvKhA, ts(N.hsvSigT).c_str(), ts(N.hsvSigA).c_str()));
        }
    }
    if (t >= N.pollAt)
    {
        N.pollAt = t + fl("n7poll", 2);
        auto s = n7Sig();
        if (!N.sig)
            N.sig = s;
        else if (s != N.sig)
        {
            N.sig = s;
            N.sv = SvPend{t, pw};
        }
    }
    if (N.sv && t >= N.sv->at + fl("n7conf", 5))
    {
        SvPend sv = *N.sv;
        N.sv.reset();
        if (sv.addr == pw && !N.pend)
        {
            N.hs += 1;
            N.kh = E->hostLogSize();
            if (std::string hc = hostReadCid(); !hc.empty())
                N.cid = hc;
            N.sxLd = false;
            L(fmt("save.host_save hs=%d kh=%d", N.hs, *N.kh));
            if (N.hsvKhT >= 0)
            {
                auto sigD = n7Sig();
                L(fmt("join.host_autosave act=detected try=%d hs=%d elapsed_s=%.1f kh_trig=%d kh_after=%d kh_det=%d "
                      "sig_before=%s sig_after=%s sig_det=%s",
                      N.hsvN, N.hs, t - N.hsvAt, N.hsvKhT, N.hsvKhA, *N.kh, ts(N.hsvSigT).c_str(),
                      ts(N.hsvSigA).c_str(), ts(sigD).c_str()));
                N.hsvKhT = -1;
            }
            wpFreezeBegin("", false);
        }
    }
}

bool cs1Due(bool frozen, double t)
{
    const Pair T = Q.n7Pair;
    if (T.kind != Pair::table || frozen || Q.rbWait || E->vaultRestorePending() || t < Q.csNext)
        return false;
    if (fl("cswc", 1) == 1 && !T.cid.empty() && Q.apW != std::optional<std::string>(T.cid))
    {
        Q.n7Pair = Pair{};
        L(fmt("save.csave1 ok=0 why=other_campaign hs=%d wc=%s cid=%s", T.hs, Q.apW ? Q.apW->c_str() : "unknown",
              T.cid.c_str()));
        return false;
    }
    if (N.made && N.stage != "idle")
        return false;
    if (N.made && N.shared && fl("n7shared") != 1)
    {
        Q.n7Pair = Pair{};
        if (!Q.cs1Warn)
        {
            Q.cs1Warn = true;
            Lw("save.csave1 ok=0 why=shared_dir");
        }
        return false;
    }
    if (E->uiBusy())
    {
        if (uiDeferSerial != T.serial)
        {
            uiDeferSerial = T.serial;
            L(fmt("save.csave1 act=defer why=ui_busy hs=%d serial=%llu", T.hs, (unsigned long long)T.serial));
        }
        return false;
    }
    return true;
}

int cs1Rec(int n, std::string &wp)
{
    if (!Q.csWait || Q.csWait->tag.kind != Pair::table)
        return n;
    const Pair T = Q.csWait->tag;
    wp = T.wp.empty() ? "-" : T.wp;
    if (Q.n7Pair.kind == Pair::table && Q.n7Pair.serial == T.serial)
        Q.n7Pair = Pair{};
    L(fmt("save.csave1 ok=1 hs=%d kh=%d cid=%s cli_n=%d next_hs=%d", T.hs, T.kh, T.cid.empty() ? "-" : T.cid.c_str(), n,
          Q.n7Pair.kind == Pair::table ? Q.n7Pair.hs : 0));
    return T.kh;
}

void record(const std::string &why)
{
    if (!Q.apCid)
    {
        auto b = part("B");
        Q.apCid = bCid(b ? *b : std::string());
    }
    std::string o = std::string(CSFMT) + (Q.apCid ? " " + *Q.apCid : std::string()) + "\n";
    if (Q.apW)
        o += "W\t" + *Q.apW + "\n";
    int n = 0;
    if (Q.csSnap)
        for (auto &kv : *Q.csSnap)
        {
            o += std::to_string(kv.second) + "\t" + kv.first + "\n";
            n += kv.second;
        }
    if (E->writeText("client_applied.txt", o))
    {
        L(fmt("save.csave ok=1 why=%s events=%d", lf_q(why).c_str(), n));
        Q.csBase = n;
        Q.n7SavedAt = now();
        std::string wp = "-";
        int k = cs1Rec(n, wp);
        svRec(k, wp, &o);
    }
    Q.csSnap.reset();
    Q.csWait.reset();
    Q.csRefused.reset();
}
} // namespace

void bind(Env *env)
{
    E = env;
}
Env *env()
{
    return E;
}
QState &qs()
{
    return Q;
}
void reset()
{
    Q = QState{};
    N = N7{};
    V = Sv{};
    J = Join{};
    KT = Kit{};
    EQ = EqTables{};
    liveEquipSids_.clear();
    pairSerial = 0;
    uiDeferSerial = 0;
    csSpawnAt = -1e9;
}
void roleChanged()
{
    if (E)
    {
        if (Q.csWait && Q.csWait->emHeld)
        {
            Q.csWait->emHeld = false;
            E->emSaveEnd("role changed");
        }
        E->leashDrop("join_park", "role changed");
        if (N.wsp && N.wsp->run)
            E->wspCancel();
        s2m_vault::host_set_timeline("", -1, false);
        E->linkTimeline(-1);
    }
    const uint64_t nextWpGen = N.wpGen + 1;
    Q = QState{};
    N = N7{};
    N.wpGen = nextWpGen;
    V = Sv{};
    J = Join{};
    KT = Kit{};
    liveEquipSids_.clear();
    pairSerial = 0;
    uiDeferSerial = 0;
    csSpawnAt = -1e9;
}
void host_session_end()
{
    N.addr.reset();
    N.cid.reset();
    N.kh.reset();
    N.pend.reset();
    N.pendEarly = false;
    N.pendLoaded = false;
    N.pendProbeAt = -1e9;
    N.sxLd = false;
    N.wpJobs.clear();
    N.wpFreezing = false;
    N.lostPawn = false;
    N.lostPawnAt = -1e9;
    N.hldReloadPend = false;
    N.sv.reset();
    N.sig.reset();
    N.hsvAt = -1;
    N.hsvN = 0;
    N.hsvKhT = -1;
    N.hsvKhA = -1;
    N.hsvSigT.reset();
    N.hsvSigA.reset();
    N.tlInit = false;
    N.tlCid.clear();
    N.tlKh = -1;
    N.tlBusy = false;
    ++N.wpGen;
    if (E)
    {
        s2m_vault::host_set_timeline("", -1, false);
        E->linkTimeline(-1);
        E->sxHost(-1);
    }
}
void setLootSids(std::vector<std::string> sids)
{
    LOOT = std::move(sids);
}
const std::vector<std::string> &lootSids()
{
    return LOOT;
}

Counts &applied()
{
    Id pw = pawn();
    if (valid(pw) && Q.apAddr != std::optional<Id>(pw))
    {
        if (Q.apAddr && !Q.ap.empty())
            L("save.applied act=reset why=new_pawn");
        Q.apAddr = pw;
        Q.ap.clear();
        Q.evApplied.clear();
        if (Q.csWait && Q.csWait->emHeld)
        {
            Q.csWait->emHeld = false;
            E->emSaveEnd("pawn changed");
        }
        Q.csDirty = false;
        Q.csSnap.reset();
        Q.csWait.reset();
        Q.csQueue.reset();
        Q.csAhead.reset();
        Q.csRefused.reset();
        Q.apFresh = false;
        Q.apCid.reset();
        Q.apW.reset();
        Q.csLoads += 1;
        Q.cuDone = false;
        Q.cuStale = part("S");
        Q.cuStaleAt = now();
        if (fl("csave") == 1 && client())
        {
            int n = 0;
            std::string d;
            if (E->readText("client_applied.txt", d))
            {
                auto ls = lines(d);
                if (!d.empty() && d.back() == '\n' && !ls.empty() && ls.back().empty())
                    ls.pop_back();
                std::string head = ls.empty() ? std::string() : ls[0];
                std::string pre = std::string(CSFMT) + " ";
                if (head.size() > pre.size() && head.compare(0, pre.size(), pre) == 0)
                {
                    std::string w = head.substr(pre.size());
                    bool allw = !w.empty();
                    for (char c : w)
                        if (!isw(c))
                            allw = false;
                    if (allw)
                        Q.apCid = w;
                }
                if (head != CSFMT && !Q.apCid)
                    Lw("save.applied ok=0 why=missing_stamp");
                else
                    for (size_t i = 1; i < ls.size(); ++i)
                    {
                        const std::string &ln = ls[i];
                        size_t p = 0;
                        while (p < ln.size() && isd(ln[p]))
                            ++p;
                        if (p > 0 && p + 1 < ln.size() && ln[p] == '\t')
                        {
                            int c = std::atoi(ln.substr(0, p).c_str());
                            Q.ap[ln.substr(p + 1)] = c;
                            n += c;
                        }
                        else if (!Q.apW && ln.size() > 2 && ln[0] == 'W' && ln[1] == '\t')
                        {
                            std::string w = ln.substr(2);
                            bool allw = !w.empty();
                            for (char c : w)
                                if (!isw(c))
                                    allw = false;
                            if (allw)
                                Q.apW = w;
                        }
                    }
            }
            BootRec r;
            r.cid = Q.apCid;
            r.n = n;
            r.addr = pw;
            r.wc = Q.apW;
            Q.bootRec = r;
            Q.apFresh = n > 0;
            L(fmt("save.applied act=loaded events=%d", n));
        }
    }
    return Q.ap;
}

bool qlSettled()
{
    if (!E->isHost())
        return true;
    if (Q.rbCheckPending || (fl("qrollback") == 1 && !Q.rbAddrKnown))
        return false;
    if (Q.qlOk)
        return true;
    if (!Q.qlT0)
        Q.qlT0 = now();
    if (now() - *Q.qlT0 >= fl("qlsettle", 60))
    {
        Q.qlOk = true;
        Lw(fmt("save.ql_settled act=timeout wait_s=%d", (int)fl("qlsettle", 60)));
    }
    return Q.qlOk;
}

void joinTick()
{
    if (!client())
        return;
    bool up = E->peerState() == peerUp && !E->peerLiveFalse();
    bool frozen = E->cineFrozen();
    const char *why = !up ? "parceiro ausente" : (frozen ? "congelado na cinematica do host" : nullptr);
    if (fl("leashown") == 1)
    {
        if (why)
            E->leashSet("join_park", 1e9, -1, why, true);
        else
            E->leashDrop("join_park", "parceiro de volta / descongelado");
    }
    else if (why && !J.oldLeashWarned)
    {
        J.oldLeashWarned = true;
        Lw("join.leash ok=0 why=leashown_off");
    }
    if (fl("joinport") != 1)
    {
        J.want.reset();
        return;
    }
    Id pw = pawn();
    if (!valid(pw))
        return;
    if (J.addr != std::optional<Id>(pw))
    {
        if (J.addr)
            J.want = "save_loaded";
        J.addr = pw;
    }
    if (E->peerState() != peerUp || E->peerLiveFalse())
        return;
    int sess = E->peerSessions();
    if (J.sess != std::optional<int>(sess))
    {
        J.sess = sess;
        J.want = "host_sess_" + std::to_string(sess);
    }
    V3 r, lp;
    if (!E->remotePos(r) || !E->localPos(lp))
        return;
    double d = std::sqrt((r.x - lp.x) * (r.x - lp.x) + (r.y - lp.y) * (r.y - lp.y)) / 100;
    double t = now();
    double joinm = fl("joinm", 10);
    if (J.waitT)
    {
        if (d <= joinm + 5)
        {
            L(fmt("join.tp ok=1 dist_m=%.0f", d));
            J.want.reset();
            J.waitT.reset();
            J.tries.reset();
        }
        else if (t > *J.waitT)
        {
            J.waitT.reset();
            J.tries = (J.tries ? *J.tries : 0) + 1;
            if (*J.tries >= 3)
            {
                J.want.reset();
                J.tries.reset();
                Lw("join.tp ok=0 why=max_tries tries=3");
            }
        }
        return;
    }
    if (!J.want)
        return;
    if (E->cineJoinBusy())
        return;
    if (d <= joinm)
    {
        L(fmt("join.tp act=skip why=%s dist_m=%.0f", lf_q(*J.want).c_str(), d));
        J.want.reset();
        J.tries.reset();
        return;
    }
    if (fl("leashown") == 1)
    {
        if (!E->leashPull("join", joinm, 1, *J.want))
            return;
    }
    else
    {
        if (!J.oldLeashWarned)
        {
            J.oldLeashWarned = true;
            Lw("join.leash ok=0 why=leashown_off");
        }
        return;
    }
    J.untilT = t + 1;
    J.waitT = t + 60;
    L(fmt("join.tp act=pull why=%s dist_m=%.0f leash_m=%s", lf_q(*J.want).c_str(), d,
          E->flagText("joinm", "10").c_str()));
}

void kitTick()
{
    if (fl("kit") != 1 || !client() || !E->coop())
        return;
    Id pw = pawn();
    if (!valid(pw))
    {
        KT.addr.reset();
        return;
    }
    double t = now();
    if (KT.addr != std::optional<Id>(pw))
    {
        KT.addr = pw;
        KT.at = t;
        KT.done = false;
        return;
    }
    if (KT.done || t - KT.at < fl("kitdelay", 12))
        return;
    std::string cid;
    if (Q.apCid)
        cid = *Q.apCid;
    else
    {
        if (t - KT.at < fl("kitwait", 90))
            return;
        cid = "-";
    }
    if (fl("sxscope", 1) == 1 && N.made && N.stage != "idle")
        return;
    if (fl("sxscope", 1) == 1 && cid != "-" && fl("cswc", 1) == 1 && Q.apW != std::optional<std::string>(cid))
        return;
    std::string mk;
    bool hasMark = false;
    if (E->readText("kit_done.txt", mk))
    {
        auto ls = lines(mk);
        if (!ls.empty() && !(mk.empty()))
        {
            mk = ls[0];
            hasMark = true;
        }
    }
    if (hasMark && (mk == cid || cid == "-"))
    {
        KT.done = true;
        return;
    }
    KT.done = true;
    std::string d;
    if (!E->readText("s2u_kit.tsv", d))
    {
        Lw("save.kit ok=0 why=missing_table");
        return;
    }
    std::vector<std::pair<std::string, int>> rows;
    for (auto &ln : lines(d))
    {
        size_t i = 0;
        while (i < ln.size() && std::isspace((unsigned char)ln[i]))
            ++i;
        size_t j = i;
        while (j < ln.size() && (isw(ln[j]) || ln[j] == '_'))
            ++j;
        if (j == i)
            continue;
        size_t k = j;
        while (k < ln.size() && std::isspace((unsigned char)ln[k]))
            ++k;
        if (k == j)
            continue;
        size_t m = k;
        while (m < ln.size() && isd(ln[m]))
            ++m;
        if (m == k)
            continue;
        rows.push_back({ln.substr(i, j - i), std::atoi(ln.substr(k, m - k).c_str())});
    }
    std::vector<std::string> given;
    int had = 0;
    for (auto &r : rows)
    {
        int have = 0;
        if (!E->itemCount(pw, r.first, have))
            have = 0;
        if (have >= r.second)
            ++had;
        else
        {
            std::string e;
            if (E->createItem(r.first, r.second - have, e))
                given.push_back(r.first + "x" + std::to_string(r.second - have));
            else
                Lw("save.kit ok=0 sid=" + r.first + " err=" + lf_q(e));
        }
    }
    E->writeText("kit_done.txt", cid + "\n");
    L(fmt("save.kit ok=1 cid=%s given=%d had=%d items=%s", cid.c_str(), (int)given.size(), had,
          lf_q(join(given, ",")).c_str()));
}

// Parses "<seq>[@<ep>:<idx>],<event>"; untagged entries (older hosts, boot-time Q.pend) yield ep = idx = 0.
static bool split_j(const std::string &ev, long long &seq, uint64_t &ep, uint64_t &idx, std::string &rest)
{
    size_t comma = ev.find(',');
    if (comma == std::string::npos || comma == 0 || comma + 1 >= ev.size())
        return false;
    rest = ev.substr(comma + 1);
    const std::string head = ev.substr(0, comma);
    const auto digits = [](const std::string &s) {
        return !s.empty() && std::all_of(s.begin(), s.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
    };
    ep = idx = 0;
    size_t at = head.find('@');
    const std::string s = at == std::string::npos ? head : head.substr(0, at);
    if (!digits(s))
        return false;
    seq = std::atoll(s.c_str());
    if (at == std::string::npos)
        return true;
    const std::string t = head.substr(at + 1);
    size_t colon = t.find(':');
    if (colon == std::string::npos)
        return false;
    const std::string e = t.substr(0, colon), i = t.substr(colon + 1);
    if (!digits(e) || !digits(i))
        return false;
    ep = std::strtoull(e.c_str(), nullptr, 10);
    idx = std::strtoull(i.c_str(), nullptr, 10);
    return true;
}

// Syncs the applied counts to the current pawn, then applies the dedupe for one delivered event (see ev_covered).
static bool covered_now(const std::string &ev, uint64_t ep, uint64_t seq)
{
    applied();
    return ev_covered(Q, ev, ep, seq);
}

void questIn()
{
    if (fl("qsync") != 1 || !(client() || fl("qtest") == 1))
        return;
    double t = now();
    if (t - Q.seenPruneAt >= 1)
    {
        Q.seenPruneAt = t;
        for (auto it = Q.seen.begin(); it != Q.seen.end();)
        {
            if (t - it->second > 5)
                it = Q.seen.erase(it);
            else
                ++it;
        }
    }
    auto jp = part("J");
    std::string j = jp ? *jp : std::string();
    size_t p = 0;
    while (p < j.size())
    {
        size_t e = j.find('|', p);
        if (e == std::string::npos)
            e = j.size();
        std::string ev = j.substr(p, e - p);
        p = e + 1;
        if (ev.empty())
            continue;
        long long seq = 0;
        uint64_t ep = 0, idx = 0;
        std::string rest;
        if (!split_j(ev, seq, ep, idx, rest))
            continue;
        Ev v = parseEv(rest);
        auto it = Q.seen.find(seq);
        bool seenBefore = it != Q.seen.end();
        Q.seen[seq] = t;
        if (!seenBefore)
            Q.rx += 1;
        if (seenBefore)
            continue;
        if (Q.rbWait)
        {
            if (!Q.rbQueue)
                Q.rbQueue.emplace();
            Q.rbQueue->push_back({rest, ep, idx});
            size_t n = Q.rbQueue->size();
            if (n == 1 || n % 25 == 0)
                Ld(fmt("save.quest act=hold why=rb_wait seq=%lld q=%d held_s=%.0f ev=%s", seq, (int)n, t - Q.rbWait->at,
                       lf_q(rest).c_str()));
        }
        else if (Q.csWait)
        {
            if (!Q.csQueue)
                Q.csQueue.emplace();
            Q.csQueue->push_back({rest, ep, idx});
            size_t n = Q.csQueue->size();
            if (n == 1 || n % 25 == 0)
                Ld(fmt("save.quest act=hold why=cs_wait seq=%lld q=%d ev=%s", seq, (int)n, lf_q(rest).c_str()));
        }
        else if (covered_now(rest, ep, idx))
        {
            Q.csDirty = true;
            Ld(fmt("save.quest act=skip why=covered seq=%lld ev=%s", seq, lf_q(rest).c_str()));
        }
        else
        {
            QuestResult r = apply(v, true);
            if (r.ok && (r.r == 1 || r.r == -1))
            {
                ev_mark(Q, rest, ep, idx);
                Q.csDirty = true;
                Q.csAt = now();
            }
            if (r.ok && r.r == 1)
                Q.applied += 1;
            else
                Q.skipped += 1;
            std::string tail = r.ok ? (r.hasWhy ? " why=" + lf_q(r.why) : std::string()) : (" err=" + lf_q(r.why));
            Ld(fmt("save.quest ok=%d seq=%lld kind=%s res=%s a=%s b=%s c=%s sid=%s%s", r.ok ? 1 : 0, seq,
                   v.kind.c_str(), r.ok ? trv(r).c_str() : "err", ts(v.a).c_str(), ts(v.b).c_str(), ts(v.c).c_str(),
                   ts(v.sid).c_str(), tail.c_str()));
        }
    }
}

void csTick()
{
    if (fl("csave") != 1 || !client())
        return;
    if (!E->coop() && !Q.csWait)
        return;
    double t = now();
    Id pw = pawn();
    if (!valid(pw))
        return;
    bool frozen = E->cineFrozen() || E->downed() || E->emNoSave();
    applied();
    if (Q.csAddr != std::optional<Id>(pw))
    {
        Q.csAddr = pw;
        csSpawnAt = t;
        Q.csNext = t + 20;
        Q.csPeerWas.clear();
        Q.csLeave = false;
        if (!frozen)
        {
            int mm = -1;
            if (E->movementMode(pw, mm) && mm == 0 && E->setMovementMode(pw, 1))
                L("save.csave act=restore_move");
        }
    }
    if (fl("qgap") == 1 && fl("qonce") == 1 && t >= Q.gapChk)
    {
        Q.gapChk = t + 5;
        auto b = part("B");
        auto hn = bHn(b ? *b : std::string());
        int have = (Q.csQueue ? (int)Q.csQueue->size() : 0) + (Q.rbQueue ? (int)Q.rbQueue->size() : 0) + sum(applied());
        if (hn && *hn > have && !part("S") && !Q.rbWait)
        {
            Q.gapN += 1;
            if (Q.gapN >= 2 && t >= Q.gapAt)
            {
                Q.gapAt = t + 60;
                Q.gapN = 0;
                Q.csLoads += 1;
                Q.cuDone = false;
                Ld(fmt("save.quest act=gap_catchup host_n=%d have=%d loads=%d", (int)*hn, have, Q.csLoads));
            }
        }
        else
            Q.gapN = 0;
    }
    if (!Q.csWait && Q.csQueue)
    {
        applied();
        int okN = 0;
        for (auto &qe : *Q.csQueue)
        {
            if (ev_covered(Q, qe.ev, qe.ep, qe.seq))
            {
                Ld("save.quest act=skip why=covered ev=" + lf_q(qe.ev));
            }
            else
            {
                // These events were only held while the client autosave ran,
                // so they are live events and must replay like any other
                // in-flight event: live=false drops live-only nodes such as
                // SequenceStart and TeleportCharacter.
                QuestResult r = apply(parseEv(qe.ev), true);
                if (r.ok && (r.r == 1 || r.r == -1))
                    ev_mark(Q, qe.ev, qe.ep, qe.seq);
                if (r.ok && r.r == 1)
                {
                    ++okN;
                    Q.applied += 1;
                }
                else
                    Q.skipped += 1;
                std::string tail = r.ok ? (r.hasWhy ? " why=" + lf_q(r.why) : std::string()) : (" err=" + lf_q(r.why));
                Ld(fmt("save.quest act=drain ok=%d res=%s ev=%s%s", r.ok ? 1 : 0, r.ok ? trv(r).c_str() : "err",
                       lf_q(qe.ev).c_str(), tail.c_str()));
            }
        }
        L(fmt("save.csave act=drain queued=%zu applied=%d", Q.csQueue->size(), okN));
        Q.csQueue.reset();
        Q.csDirty = true;
        Q.csAt = t;
    }
    if (Q.csWait)
    {
        CsWait &W = *Q.csWait;
        if (t >= W.at + fl("csdelay", 0))
        {
            auto s1 = stampNow();
            if (!W.sig && !s1)
            {
                if (W.emHeld)
                {
                    W.emHeld = false;
                    E->emSaveEnd("save blind");
                }
                if (!Q.csBlind)
                {
                    Q.csBlind = true;
                    Lw("save.csave act=blind why=no_stamp");
                }
                record("unverified");
            }
            else if (s1 != W.sig)
            {
                if (!W.okAt)
                {
                    W.okAt = t;
                    if (W.emHeld)
                    {
                        W.emHeld = false;
                        E->emSaveEnd("save file changed");
                    }
                }
                if (t >= *W.okAt + (Q.lvOn ? fl("clqconf", 2) : fl("csconfirm", 5)))
                    record(Q.lvOn ? "leave_changed" : "file_changed");
            }
            else if (t >= W.at + fl("cswait", 10))
            {
                if (W.emHeld)
                {
                    W.emHeld = false;
                    E->emSaveEnd("save refused/timeout");
                }
                Q.csRefused = (Q.csRefused ? *Q.csRefused : 0) + 1;
                int rf = *Q.csRefused;
                if (rf <= 3 || rf % 10 == 0)
                    Lw(fmt("save.csave ok=0 why=refused try=%d retry_s=%d calm_s=%d", rf, (int)fl("csretry", 20),
                           (int)fl("cscalm", 15)));
                Q.csWait.reset();
                Q.csSnap.reset();
                Q.csDirty = true;
                Q.csNext = t + fl("csretry", 20);
            }
        }
        return;
    }
    int st = E->peerState();
    std::string sts = st == peerUp ? "up" : (st == peerSilent ? "silent" : "");
    bool leaving = sts == "silent" && Q.csPeerWas == "up";
    Q.csPeerWas = sts;
    if (leaving)
        Q.csLeave = true;
    bool go = cs1Due(frozen, t);
    if (go)
    {
        auto s0 = stampNow();
        std::string e;
        E->emSaveBegin(Q.csLeave ? "csave leave" : "csave");
        bool ok = E->forcedAutoSave(e);
        if (!ok)
            E->emSaveEnd("csave forcedAutoSave failed");
        if (!Q.csRefused)
            L(fmt("save.csave act=autosave ok=%d leave=%d%s", ok ? 1 : 0, Q.csLeave ? 1 : 0,
                  ok ? "" : (" err=" + lf_q(e)).c_str()));
        Q.csNext = t;
        if (ok)
        {
            Q.csDirty = false;
            Q.csLeave = false;
            CsWait w;
            w.at = t;
            w.sig = s0;
            w.tag = Q.n7Pair;
            w.emHeld = true;
            Q.csWait = w;
            Q.csSnap = applied();
        }
    }
}

int leaveAsk(std::string &why)
{
    if (!E || fl("clqsave", 1) != 1)
    {
        why = "clqsave=0";
        return 0;
    }
    if (fl("csave") != 1 || fl("n7") != 1 || !client())
    {
        why = "not a co-op client (csave/n7 off or host)";
        return 0;
    }
    double t = now();
    if (Q.lvOn)
    {
        why = "leave save already running";
        return 1;
    }
    Id pw = pawn();
    if (!valid(pw))
    {
        why = "no pawn";
        return 0;
    }
    if (!E->pawnAlive(pw))
    {
        why = "pawn dead: no save";
        return 0;
    }
    if (!N.cid)
    {
        why = "no host campaign seen in this game";
        return 0;
    }
    applied();
    if (fl("cswc", 1) == 1 && Q.apW != N.cid)
    {
        why = fmt("the loaded world is campaign %s and the host is on %s: no save (it would be a false pair)",
                  Q.apW ? Q.apW->c_str() : "unknown", N.cid->c_str());
        return 0;
    }
    if (N.shared && fl("n7shared") != 1)
    {
        why = "client and host write the same save folder (D13): no save";
        return 0;
    }
    if (!E->leaveStoreOk())
    {
        why = "the save store switch is not finished: no save";
        return 0;
    }
    if (Q.csWait)
    {
        Q.lvOn = true;
        Q.lvAt = t;
        why = "a client save is already being written: wait for it";
        return 1;
    }
    if (E->cineFrozen() || E->downed() || E->emNoSave())
    {
        why = "cinematic, downed or no-save zone: no save";
        return 0;
    }
    auto s0 = stampNow();
    std::string e;
    E->emSaveBegin("leaveAsk");
    if (!E->forcedAutoSave(e))
    {
        E->emSaveEnd("leaveAsk forcedAutoSave failed");
        why = "XTriggerForcedAutoSave failed: " + e;
        return 0;
    }
    CsWait w;
    w.at = t;
    w.sig = s0;
    w.emHeld = true;
    Q.csWait = w;
    Q.csSnap = applied();
    Q.csDirty = false;
    Q.csNext = t;
    Q.lvOn = true;
    Q.lvAt = t;
    why = fmt("client save started (campaign %s, %d host steps applied)", N.cid->c_str(), sum(*Q.csSnap));
    return 1;
}

bool leaveWait()
{
    if (!Q.lvOn)
        return false;
    svPollPendingRec();
    double t = now();
    if (!Q.csWait && !V.recPend)
    {
        Q.lvOn = false;
        L(fmt("save.leave act=done ok=%d elapsed_s=%.1f", Q.csRefused ? 0 : 1, t - Q.lvAt));
        return false;
    }
    if (t >= Q.lvAt + fl("clqwait", 12))
    {
        if (Q.csWait && Q.csWait->emHeld)
        {
            Q.csWait->emHeld = false;
            E->emSaveEnd("leaveWait timeout");
        }
        Q.lvOn = false;
        Lw(fmt("save.leave ok=0 why=timeout elapsed_s=%.0f", t - Q.lvAt));
        return false;
    }
    return true;
}

void n7Tick()
{
    if (fl("n7") != 1 || fl("qsync") != 1)
        return;
    n7St();
    if (E->isHost())
    {
        n7Host();
        return;
    }
    svTick();
    n7Client();
}

std::string csOut()
{
    if (fl("csave") != 1 || !client())
        return "";
    return "#N:" + std::to_string(Q.csLoads);
}

std::string n7HL()
{
    if (fl("n7") != 1 || fl("n7early") != 1 || !E->isHost())
        return "";
    n7St();
    std::string guid;
    int n = E->loadBegins(guid);
    if (n != N.hldN)
    {
        N.hldN = n;
        N.hldKh = N.kh ? *N.kh : -1;
        N.hldGuid = guid.empty() ? std::string("none") : guid;
        N.sxLd = true;
        if (fl("sxjoin") == 1)
            E->sxHost(-1);
        L(fmt("save.hld act=notify seq=%d save=%s kh=%d", n, N.hldGuid.substr(0, 8).c_str(), N.hldKh));
    }
    return fmt("%d,%d,%s", N.hldN, N.hldKh, N.hldGuid.c_str());
}

std::string n7B()
{
    if (fl("n7") != 1 || !E->isHost())
        return "";
    n7St();
    if (!N.tag)
        N.tag = n7Tag(n7Path());
    return fmt(",%d,%d,%d,%s", N.hl, N.hs, N.kh ? *N.kh : -1, N.tag->c_str());
}

bool n7Rw(const std::string &q)
{
    if (fl("n7") != 1)
        return false;
    n7St();
    if (N.keep.count(q))
    {
        N.keep.erase(q);
        L("save.reward act=skip why=already_kept quest=" + q);
        return true;
    }
    N.rw[q] = now();
    return false;
}

void n7Follow()
{
    n7St();
    if (fl("hostinvsave", 1) == 1)
    {
        if ((N.hldPendingAt && now() - *N.hldPendingAt < 60.0) || (N.early && N.early->his))
        {
            L("save.follow act=defer why=hostinvsave_hld_pending");
            return;
        }
        N.hldPendingAt.reset();
        hostinvFollow("qdiv");
        return;
    }
    n7FollowImpl();
}

bool n7Idle()
{
    return !N.made || N.stage == "idle";
}

bool joinBusy()
{
    return E && client() && fl("joinport") == 1 && (J.want || J.waitT);
}

bool joinPending()
{
    if (!E || !client() || fl("joinport") != 1 || E->peerState() != peerUp || E->peerLiveFalse())
        return false;
    Id pw = pawn();
    if (!valid(pw))
        return false;
    return (J.addr && *J.addr != pw) || J.want || J.waitT;
}

void n7DieFollow()
{
    if (fl("n7") != 1 || !client())
        return;
    n7St();
    if (!N.dieGo)
        L("save.die act=arm");
    N.dieGo = true;
}

void n7Go(const std::string &v)
{
    if (fl("n7go", 1) != 1 || fl("n7") != 1 || !client())
        return;
    size_t c = v.find(',');
    if (c == std::string::npos || c == 0)
        return;
    std::string seq = v.substr(0, c);
    for (char ch : seq)
        if (ch < '0' || ch > '9')
            return;
    std::string rest = v.substr(c + 1);
    size_t c2 = rest.find(',');
    std::string kind = c2 == std::string::npos ? rest : rest.substr(0, c2);
    std::string who = c2 == std::string::npos ? std::string() : rest.substr(c2 + 1);
    if (kind != "alldown" && kind != "bleed")
        return;
    n7St();
    if (N.goSeq && *N.goSeq == seq)
        return;
    N.goSeq = seq;
    L("save.go seq=" + seq + " kind=" + kind + " pid=" + (who.empty() ? std::string("-") : who));
    n7DieFollow();
}

void vaultArchiveSave()
{
    if (!E || !client() || fl("csave") != 1)
        return;
    if (Q.csWait)
        return;
    const double t = now();
    const double gap = fl("clientarchgap", 90);
    if (gap > 0 && Q.n7SavedAt.has_value() && (t - *Q.n7SavedAt) < gap)
        return;
    Pair p;
    p.kind = Pair::table;
    p.serial = ++pairSerial;
    p.hs = N.hs;
    p.kh = N.kh ? *N.kh : csCount();
    p.cid = N.cid ? *N.cid : std::string();
    p.at = now();
    Q.n7Pair = p;
    const double soon = std::max(now() + 1.0, csSpawnAt + fl("cscalm", 15));
    if (Q.csNext > soon)
        Q.csNext = soon;
}

void tick100()
{
    tick100_join();
    tick100_mid();
    tick100_kit();
}

void tick100_join()
{
    joinTick();
}

void tick100_mid()
{
    questIn();
    csTick();
    n7Tick();
}

void tick100_kit()
{
    kitTick();
}

std::string status()
{
    return fmt("save: n7 %s hl=%d hs=%d kh=%s pairs=%d csLoads=%d csWait=%s rbWait=%s pair=%d", N.stage.c_str(), N.hl,
               N.hs, ti(N.kh).c_str(), (int)V.rows.size(), Q.csLoads, tb(Q.csWait.has_value()).c_str(),
               tb(Q.rbWait.has_value()).c_str(), (int)Q.n7Pair.kind);
}
} // namespace s2m_save
