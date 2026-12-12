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
#include "s2m_items_ground_logic.h"
#include "s2m_quest_pickup.h"
#include "s2m_digest_logic.h"

#include "s2m_items_internal.h"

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
using namespace detail;
using namespace pure;

namespace detail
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
std::vector<s2x_is::Inst> isRead(Obj o, InvWhere where, bool &ok, bool state);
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

Counts countAll(Obj o, bool all)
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

uint64_t wallEpochSeed()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count());
}
void hostEpochBump(Taken &T)
{
    T.epoch = T.epoch > 0 ? T.epoch + 1 : wallEpochSeed();
}

void takenLoad()
{
    Taken &T = S().tk;
    const bool reload = T.loaded;
    T.loaded = true;
    T.set.clear();
    T.list.clear();
    T.born.clear();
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
    if (reload)
    {
        hostEpochBump(T);
        Loot &L = S().loot;
        L.xUrgent.clear();
        L.xWinAt = -1e9;
        L.xFastUntil = NOW() + 5.0;
    }
    else if (T.epoch == 0)
        T.epoch = wallEpochSeed();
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
// The epoch the ledger is in: the host's own, or the one the host last announced to this client.
static uint64_t takenEpoch()
{
    const Taken &T = S().tk;
    return HOST() ? T.epoch : T.peerEpoch;
}
bool takenFresh(const std::string &key)
{
    const Taken &T = S().tk;
    const uint64_t e = takenEpoch();
    auto f = T.born.find(key);
    return e != 0 && f != T.born.end() && f->second == e;
}
bool takenAdd(const std::string &key, bool live)
{
    Taken &T = S().tk;
    if (!T.loaded)
        takenLoad();
    if (key.empty())
        return false;
    if (live && takenEpoch() != 0)
        T.born[key] = takenEpoch();
    if (T.set.count(key))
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
    st.tk.born.clear();
    ++st.tk.gen;
    st.tk.loaded = true;
    st.tk.peerEpoch = 0;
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
    L.hold.clear();
    L.tookBySid.clear();
    L.ix = 0;
    L.crd.reset();
    st.ap.taken.clear();
    st.ap.myCount.clear();
    st.ap.myPend.clear();
    LOG(sf("items.taken_reset why=%s dropped=%d", lf_q(why).c_str(), (int)n));
}
std::string tkTag(const std::string &s, std::vector<std::string> &keys, uint64_t &epoch)
{
    keys = splitNE(s, '|');
    epoch = 0;
    std::string tag;
    if (!keys.empty() && keys[0].size() > 1 && keys[0][0] == '=')
    {
        tag = keys[0].substr(1);
        keys.erase(keys.begin());
        if (!keys.empty() && keys[0].size() > 2 && keys[0].compare(0, 2, "g=") == 0 && allOf(keys[0].substr(2), isD))
        {
            epoch = std::strtoull(keys[0].c_str() + 2, nullptr, 10);
            keys.erase(keys.begin());
        }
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
bool gHide(Obj o)
{
    if (F("gndstill", 1) == 1)
        E().setPhysSim(o, false);
    if (!E().setHidden(o, true))
        return false;
    E().setCollision(o, false);
    E().setInteraction(o, false);
    bool hidden = false;
    return E().hidden(o, hidden) && hidden;
}
std::string meshOf(Obj o)
{
    for (const char *prop : {"MeshComponent", "StaticMesh", "SkeletalMesh"})
    {
        auto m = E().meshName(o, prop);
        if (m && !m->empty() && *m != "?")
            return *m;
    }
    return "?";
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
    std::string otherMesh; // set when the actor carries another mesh than the taken key
    std::string spot;      // set when the actor was bound through the key's loot spawn point
};
// Spawn point not resolved yet for this actor.
constexpr int kSpUnknown = -2;
struct GSweepActor
{
    Obj o = 0;
    std::string local;
    V3 pos;
    bool hid = false;
    std::string mesh;
    int sp = kSpUnknown;
};
bool gXmeshOn()
{
    return F("gndxmesh", 1) == 1;
}
// Static loot spawn points of the game data: a taken key and the item the other peer rolled at that
// spawn point resolve to the same row, so they bind whatever the mesh or the settle offset.
const s2m_items::ground::SpTable *gSpots()
{
    if (F("gndsp", 1) != 1)
        return nullptr;
    Ground &G = S().ground;
    if (!G.spotsLoaded)
    {
        G.spotsLoaded = true;
        std::string text;
        if (tabText("s2u_lootsp.tsv", text))
            G.spots.parse(text);
        if (G.spots.size() > 0)
            LOG("items.spot_load ok=1 file=s2u_lootsp.tsv rows=" + std::to_string(G.spots.size()));
        else
            LOGW("items.spot_load ok=0 why=missing_or_empty file=s2u_lootsp.tsv");
    }
    return G.spots.size() > 0 ? &G.spots : nullptr;
}
// Quest pickups only the host collects (s2u_qpick.tsv).
const s2m_quest_pickup::Table &qpickTable()
{
    Ground &G = S().ground;
    if (!G.qpickLoaded)
    {
        G.qpickLoaded = true;
        std::string text;
        if (tabText("s2u_qpick.tsv", text))
        {
            const int rows = s2m_quest_pickup::parse(text, G.qpick);
            LOG("items.qpick_load ok=1 file=s2u_qpick.tsv rows=" + std::to_string(rows));
        }
        else
            LOGW("items.qpick_load ok=0 why=missing file=s2u_qpick.tsv");
    }
    return G.qpick;
}
bool questNativeInv(const std::string &sid)
{
    return F("qhostpick", 1) == 1 && s2m_quest_pickup::native_inv(qpickTable(), sid);
}
bool questHostGround(double x, double y, double z, const std::string &cls, const std::string &mesh)
{
    return F("qhostpick", 1) == 1 && s2m_quest_pickup::host_ground(qpickTable(), x, y, z, cls, mesh);
}
// First time a taken key found no same-mesh actor, so the grace window of the
// cross-mesh match runs from the key and not from every sweep pass.
std::unordered_map<std::string, double> &gXmeshFirst()
{
    static std::unordered_map<std::string, double> first;
    return first;
}
struct GSweepIndex
{
    std::unordered_map<std::string, std::unordered_map<std::string, std::vector<GSweepActor>>> byClsMesh;
    // Actors whose mesh no taken key asks for: candidates for the cross-mesh match.
    std::unordered_map<std::string, std::vector<GSweepActor>> otherByCls;
    // Static item actors grouped by the spawn point they resolve to (each bucket sorted by local id), so a
    // key only looks at the actors of its own spawn point.
    std::unordered_map<int, std::vector<GSweepActor>> spotBySp;
    std::unordered_map<std::string, int> spOfLocal;
    // The spawn point table of this sweep, looked up once (null when the table is off or empty).
    const s2m_items::ground::SpTable *spots = nullptr;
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
        auto li = spOfLocal.find(local);
        if (li != spOfLocal.end())
        {
            auto si = spotBySp.find(li->second);
            if (si != spotBySp.end())
                for (auto &a : si->second)
                    if (a.local == local)
                        a.hid = true;
        }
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
        // Equal distances keep the live copy over an already-retired one and otherwise break ties by
        // local id, so a stacked pair always resolves to the same actor no matter the listing order.
        const bool tied = std::fabs(m.d - first) <= 1e-6;
        if (m.d < first - 1e-6 ||
            (tied && ((m.o != 0 && best.o == 0) || ((m.o != 0) == (best.o != 0) && m.local < best.local))))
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
        // Stacked loot (two identical actors a few centimetres apart, e.g. medkits dropped on the same
        // spot) is otherwise unresolvable, and refusing the take leaves both copies pickable forever
        // because a single taken key can never retire either actor. When the key itself landed on the
        // closest visible live copy within this margin, pick it deterministically; gRemember marks it
        // used so the next taken key resolves the remaining stacked copy. Wider near-ties, and a
        // nearest copy the game already hid, stay ambiguous.
        bool bestHid = false;
        if (best.o != 0)
            E().hidden(best.o, bestHid);
        if (best.o == 0 || bestHid || !(first <= G_MARGIN))
        {
            GMatch unsure;
            unsure.ambiguous = true;
            return unsure;
        }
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
// The one visible, unbound actor of another mesh at the key's coordinate, if any.
GMatch gPickOtherMesh(const std::vector<GSweepActor> &actors, double x, double y, double z)
{
    Ground &G = S().ground;
    std::vector<s2m_items::ground::XCand> cands;
    cands.reserve(actors.size());
    for (const auto &a : actors)
    {
        auto u = G.gone.find(a.local);
        const V3 &q = u != G.gone.end() ? u->second.pos : a.pos;
        cands.push_back({q.x, q.y, q.z, a.hid || a.o == 0 || u != G.gone.end(), G.usedLocal.count(a.local) != 0});
    }
    const int i = s2m_items::ground::xmesh_pick(cands, x, y, z);
    if (i < 0)
        return {};
    GMatch m{actors[(size_t)i].o, actors[(size_t)i].local, actors[(size_t)i].pos};
    m.d = gDist(m.pos, V3{x, y, z});
    m.otherMesh = actors[(size_t)i].mesh;
    return m;
}
// An unambiguous copy of the key's own mesh within the match radius wins over the spawn point match,
// unless it sits at another spawn point than the key: then it is that spawn point's roll, and the
// key's own spawn point decides. An already retired copy always wins (the item is gone here).
bool gExactFirst(const GMatch &best, const s2m_items::ground::SpTable *spots, int keySp)
{
    if (best.local.empty() || best.ambiguous)
        return false;
    if (best.o == 0 || !spots || keySp < 0)
        return true;
    const int bsp = spots->resolve(best.pos.x, best.pos.y, best.pos.z);
    return bsp < 0 || bsp == keySp;
}
// The item at the key's loot spawn point, wherever it settled and whatever it rolled, or nothing when
// the key sits at no spawn point or the spawn point shows no visible unbound item. `actors` must be
// sorted by local id so ties resolve the same way on every pass.
GMatch gPickSpot(const std::vector<GSweepActor> &actors, const s2m_items::ground::SpTable &spots, int keySp, double x,
                 double y, double z, const std::string &mesh, GFindDiag *diag = nullptr)
{
    Ground &G = S().ground;
    std::vector<s2m_items::ground::SpCand> cands;
    cands.reserve(actors.size());
    for (const auto &a : actors)
    {
        auto u = G.gone.find(a.local);
        const V3 &q = u != G.gone.end() ? u->second.pos : a.pos;
        s2m_items::ground::SpCand c;
        c.x = q.x;
        c.y = q.y;
        c.z = q.z;
        c.hidden = a.hid || a.o == 0 || u != G.gone.end();
        c.sp = c.hidden ? -1 : (a.sp != kSpUnknown ? a.sp : spots.resolve(q.x, q.y, q.z));
        c.bound = G.usedLocal.count(a.local) != 0;
        c.sameMesh = a.mesh == mesh;
        cands.push_back(c);
    }
    if (diag)
    {
        diag->spot = spots.row(keySp).sid;
        for (const auto &c : cands)
            if (c.sp == keySp && !c.hidden && !c.bound)
                ++diag->nSpotCands;
    }
    const int i = s2m_items::ground::sp_pick(cands, keySp, x, y, z);
    if (i < 0)
        return {};
    const GSweepActor &a = actors[(size_t)i];
    GMatch m{a.o, a.local, a.pos};
    m.d = gDist(m.pos, V3{x, y, z});
    m.spot = spots.row(keySp).sid;
    if (a.mesh != mesh)
        m.otherMesh = a.mesh;
    return m;
}
// `fresh`: the key was taken in the current epoch (see takenFresh), so a crate drop at its spawn point is
// the drop that take was about.
GMatch gFindSweep(double x, double y, double z, const std::string &cls, const std::string &mesh, GSweepIndex &idx,
                  bool fresh)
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
    const auto *spots = allow50 ? idx.spots : nullptr;
    const int ksp = spots ? spots->resolve(x, y, z) : -1;
    if (gExactFirst(best, spots, ksp))
        return best;
    // Keys of an earlier epoch skip destructible drop rows: a crate broken again after a reload drops new items
    // that no earlier take is about. A key taken in this epoch binds them.
    if (ksp >= 0 && (spots->row(ksp).kind != 'D' || fresh))
    {
        auto si = idx.spotBySp.find(ksp);
        if (si != idx.spotBySp.end())
        {
            GMatch s = gPickSpot(si->second, *spots, ksp, x, y, z, mesh);
            if (!s.local.empty())
                return s;
        }
    }
    if (best.local.empty() && !best.ambiguous && allow50 && copies.empty())
    {
        GMatch s50 = gPickScatter50(cand50, at);
        if (!s50.local.empty())
            return s50;
        if (!gXmeshOn())
            return s50;
        auto oi = idx.otherByCls.find(cls);
        if (oi == idx.otherByCls.end())
            return s50;
        const double now = NOW();
        auto &first = gXmeshFirst();
        const double since = first.emplace(key, now).first->second;
        if (!s2m_items::ground::xmesh_due(now - since))
            return s50;
        return gPickOtherMesh(oi->second, x, y, z);
    }
    return best;
}
GMatch gFind(double x, double y, double z, const std::string &cls, const std::string &mesh,
             const std::vector<Obj> *pre = nullptr, GFindDiag *diag = nullptr, bool xmesh = false)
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
    std::vector<GSweepActor> other;
    const s2m_items::ground::SpTable *spots = allow50 ? gSpots() : nullptr;
    const int ksp = spots ? spots->resolve(x, y, z) : -1;
    std::vector<GSweepActor> spotActors; // every visible-or-not actor within reach of the key's spawn point
    const double spotReach = 2 * s2m_items::ground::kSpRadius + 1.0;
    std::vector<Obj> owned;
    const std::vector<Obj> *list = pre;
    if (!list)
    {
        owned = E().all(cls.c_str());
        list = &owned;
    }
    if (diag)
        diag->nCls = (int)list->size();
    auto rej = [&](bool meshRej, double d, const std::string &m) {
        if (!diag)
            return;
        if (meshRej)
            ++diag->nMeshRej;
        else
            ++diag->nDistRej;
        if (d >= 0 && (diag->bestDist < 0 || d < diag->bestDist))
        {
            diag->bestDist = d;
            diag->bestRej = meshRej ? "mesh" : "dist";
            diag->bestMesh = m;
        }
    };
    for (Obj o : *list)
    {
        if (!VAL(o) || dropHas(o))
            continue;
        const std::string om = meshOf(o);
        if (om != mesh)
        {
            if (diag)
            {
                V3 mq;
                rej(true, E().loc(o, mq) ? gDist(mq, at) : -1.0, om);
            }
            if ((xmesh && allow50) || ksp >= 0)
            {
                bool xh = false;
                V3 xq;
                if (E().hidden(o, xh) && E().loc(o, xq) && !gPos(xq.x, xq.y, xq.z).empty())
                {
                    if (xmesh && allow50)
                        other.push_back(GSweepActor{o, gLocal(o), xq, xh, om});
                    if (ksp >= 0 && std::hypot(xq.x - x, xq.y - y) <= spotReach)
                        spotActors.push_back(GSweepActor{o, gLocal(o), xq, xh, om});
                }
            }
            continue;
        }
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
        if (ksp >= 0 && std::hypot(q.x - x, q.y - y) <= spotReach)
            spotActors.push_back(GSweepActor{o, local, q, hid, mesh});
        if (allow50 && dist <= 50.0 && !hid && !G.usedLocal.count(local))
            cand50.push_back(GMatch{o, local, q});
        if (!(dist <= G_RADIUS + G_MARGIN))
        {
            rej(false, dist, mesh);
            continue;
        }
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
    if (diag)
        diag->nAmbig = best.ambiguous ? 1 : 0;
    if (gExactFirst(best, spots, ksp))
        return best;
    if (ksp >= 0)
    {
        std::sort(spotActors.begin(), spotActors.end(),
                  [](const GSweepActor &l, const GSweepActor &r) { return l.local < r.local; });
        GMatch s = gPickSpot(spotActors, *spots, ksp, x, y, z, mesh, diag);
        if (!s.local.empty())
            return s;
    }
    if (best.local.empty() && !best.ambiguous && allow50 && copies.empty())
    {
        GMatch s50 = gPickScatter50(cand50, at);
        if (!s50.local.empty() || other.empty())
            return s50;
        return gPickOtherMesh(other, x, y, z);
    }
    return best;
}
void gClear()
{
    gXmeshFirst().clear();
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
                    takenAdd("item@" + body, true);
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
            for (auto tk = G.takes.begin(); tk != G.takes.end();)
                tk = tk->e == e ? G.takes.erase(tk) : std::next(tk);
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
                takenAdd(sf("item@%.0f,%.0f,%.0f;%s;%s", cc.x, cc.y, cc.z, cc.cls.c_str(), mesh.c_str()), true);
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
        const std::string tkey = "item@" + xyz[0] + "," + xyz[1] + "," + xyz[2] + ";" + cls + ";" + mesh;
        // A scripted quest pickup stays with the host's own pickup: nothing is owned, relayed, hidden or saved.
        if (HOST() && questHostGround(numOr(xyz[0], 0), numOr(xyz[1], 0), numOr(xyz[2], 0), cls, mesh))
        {
            LOG("items.ground_take ok=0 why=host_quest_pickup key=" + lf_q(ent));
            continue;
        }
        if (MC() && HOST() && !mcGOwnTake(gi.pid, numOr(xyz[0], 0), numOr(xyz[1], 0), numOr(xyz[2], 0), cls, mesh, ent))
            continue;
        if (FON("taken") && HOST())
        {
            if (!S().tk.loaded)
                takenLoad();
            if (takenHas(tkey))
            {
                LOGW(sf("items.ground_take ok=0 why=already_taken pid=%d key=%s", gi.pid, lf_q(tkey).c_str()));
                continue;
            }
        }
        if (MC() && HOST())
            S().mc.gr.push_back(McRel{now, gi.tok + ";" + ent});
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
            takenAdd(tkey, true);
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
        // Another mesh is only accepted once the same-mesh item has had time to stream in.
        const bool xmesh = gXmeshOn() && s2m_items::ground::xmesh_due(now - (p.untilT - 60));
        GMatch m = gFind(p.x, p.y, p.z, p.cls, p.mesh, nullptr, nullptr, xmesh);
        if (!m.local.empty())
        {
            if (m.o && !gHide(m.o))
                continue;
            gRemember(gKey(p.x, p.y, p.z, p.cls, p.mesh), p.cls, p.mesh, m);
            std::string e = p.e;
            G.pend.erase(G.pend.begin() + (long)i);
            if (m.o && !m.spot.empty())
                LOG(sf("items.ground_got ok=1 actor=%s dist_cm=%.0f spot=%s actor_mesh=%s key=%s",
                       E().name(m.o).c_str(), m.d, m.spot.c_str(),
                       lf_q(m.otherMesh.empty() ? p.mesh : m.otherMesh).c_str(), lf_q(e).c_str()));
            else if (m.o && !m.otherMesh.empty())
                LOG(sf("items.ground_got ok=1 actor=%s dist_cm=%.0f xmesh=1 actor_mesh=%s key=%s",
                       E().name(m.o).c_str(), m.d, lf_q(m.otherMesh).c_str(), lf_q(e).c_str()));
            else if (m.o)
                LOG(sf("items.ground_got ok=1 actor=%s dist_cm=%.0f key=%s", E().name(m.o).c_str(), m.d,
                       lf_q(e).c_str()));
        }
        else if (now > p.untilT)
        {
            const GPend t = p;
            G.pend.erase(G.pend.begin() + (long)i);
            const std::string e = t.e;
            const double farDist = hasPpPend ? std::hypot(t.x - ppPend.x, t.y - ppPend.y) : 0.0;
            if (FON("taken") && hasPpPend && farDist > 15000.0)
                LOG(sf("items.ground_got act=far_deferred dist_cm=%.0f key=%s", farDist, lf_q(e).c_str()));
            else
            {
                GFindDiag diag;
                gFind(t.x, t.y, t.z, t.cls, t.mesh, nullptr, &diag);
                LOGW(sf("items.ground_got ok=0 why=timeout wait_s=60 key=%s n_cls=%d mesh_rej=%d dist_rej=%d "
                        "best_d=%.0f best_mesh=%s best_rej=%s spot=%s spot_cands=%d",
                        lf_q(e).c_str(), diag.nCls, diag.nMeshRej, diag.nDistRej, diag.bestDist,
                        lf_q(diag.bestMesh.empty() ? "-" : diag.bestMesh).c_str(),
                        lf_q(diag.bestRej.empty() ? "-" : diag.bestRej).c_str(),
                        diag.spot.empty() ? "-" : diag.spot.c_str(), diag.nSpotCands));
            }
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
                // An older guest pickup may have left a key for a quest pickup the host collects itself.
                if (HOST() && questHostGround(sk.x, sk.y, sk.z, cls, mesh))
                    continue;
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
            const bool xmeshSweep = gXmeshOn();
            const s2m_items::ground::SpTable *spots = gSpots();
            const bool spotSweep = spots != nullptr;
            if (!activeKeys.empty())
            {
                GSweepIndex idx;
                idx.spots = spots;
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
                        const bool statics = cls == "BP_StaticItemContainer_C";
                        const bool wanted = meshes.count(m) != 0;
                        if (!wanted && !(statics && (xmeshSweep || spotSweep)))
                            continue;
                        GSweepActor actor{o, gLocal(o), q, hid, m};
                        if (statics && spotSweep && !hid)
                        {
                            actor.sp = spots->resolve(q.x, q.y, q.z);
                            if (actor.sp >= 0)
                            {
                                idx.spotBySp[actor.sp].push_back(actor);
                                idx.spOfLocal[actor.local] = actor.sp;
                            }
                        }
                        if (wanted)
                            byMesh[m].push_back(actor);
                        else if (xmeshSweep)
                            idx.otherByCls[cls].push_back(actor);
                    }
                }
                for (auto &kv : idx.spotBySp)
                    std::sort(kv.second.begin(), kv.second.end(),
                              [](const GSweepActor &l, const GSweepActor &r) { return l.local < r.local; });
                for (const auto &kv : G.gone)
                {
                    auto wi = wantedMeshes.find(kv.second.cls);
                    if (wi != wantedMeshes.end() && wi->second.count(kv.second.mesh))
                        idx.syncGoneAdd(kv.second);
                }
                for (const Ground::SweepKey *skp : activeKeys)
                {
                    const Ground::SweepKey &sk = *skp;
                    GMatch m = gFindSweep(sk.x, sk.y, sk.z, sk.cls, sk.mesh, idx, takenFresh(sk.raw));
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
                            LOG(sf("items.ground_sweep actor=%s dist_cm=%.0f%s%s key=%s", E().name(m.o).c_str(), m.d,
                                   m.spot.empty() ? "" : " spot=", m.spot.c_str(), lf_q(sk.raw).c_str()));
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
        if (!E().peerLoading(0) && PART("K", r) && !r.empty())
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
    if (!FON("locks") || !MC() || !HOST())
        return;
    Mc &M = S().mc;
    bool busy = busyOn();
    std::vector<std::pair<int, std::string>> claims;
    std::optional<std::string> own = busy ? M.kclaim : S().lock.mine;
    if (own)
        claims.push_back({0, *own});
    std::string k;
    std::vector<int> loading;
    for (int v = 0; v < E().views(); ++v)
    {
        // Explicit loading signal: the peer's container claims are released at once. A silent
        // peer (short hitch) keeps them through netlockkeep instead.
        if (E().peerLoading(v))
        {
            loading.push_back(E().viewPid(v));
            continue;
        }
        if (PARTV("K", k, v) && !k.empty())
            claims.push_back({E().viewPid(v), k});
    }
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
    for (int pid : loading)
        for (auto it = M.kh.begin(); it != M.kh.end();)
        {
            if (it->pid != pid)
            {
                ++it;
                continue;
            }
            LOG(sf("items.cont_release why=peer_loading pid=%d held_s=%.1f key=%s", pid, NOW() - it->since,
                   lf_q(it->key).c_str()));
            it = M.kh.erase(it);
        }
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
    if (K.psid)
        lsThrowCancel(*K.psid);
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
                    long long adj = sg > 0 ? std::llabs(done) : -std::llabs(done);
                    K.ceq[it.sid] += adj;
                    lsThrowAdjust(*K.psid, it.sid, adj);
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
        if (!E().peerLoading(0))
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
        if (K.psid)
            lsThrowCancel(*K.psid);
        K.psid.reset();
        K.psnap.reset();
        K.wornSnap.clear();
        K.hasWorn = false;
        K.psnapInf = false;
        K.snapAddr = 0;
        depReset(K);
    }
    if (open && id && K.mine && *id == *K.mine)
    {
        depSample();
        if (K.psid && !has(*K.mine, "PlayerStash"))
            lsThrowSample(*K.psid);
    }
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
                        auto oa = s2x_is::expand(*K.pinst, true), b = s2x_is::expand(pn, true);
                        igain = s2x_is::minus(b, oa);
                        ilost = s2x_is::minus(oa, b);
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
                lsThrowDiff(*K.psid, mine, K, after, hasAfterWorn ? &afterWorn : nullptr);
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
    if (s2m_save::ev_held(Q))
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
} // namespace detail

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
} // namespace pure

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
    T.peerEpoch = 0;
    if (HOST())
        hostEpochBump(T);
    T.mineLoaded = false;
    T.mine.clear();
    T.cid.reset();
    st.loot = Loot{};
    if (HOST())
        st.loot.xFastUntil = NOW() + 5.0;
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

// A joiner that finishes loading opens the host's fast pull window, so its first world pulls land at once.
void joinWatchTick()
{
    if (!HOST())
        return;
    Loot &L = S().loot;
    uint8_t loading = 0;
    const int nv = std::min(E().views(), 8);
    for (int v = 0; v < nv; ++v)
        if (E().peerLoading(v))
            loading |= static_cast<uint8_t>(1u << v);
    if (L.prevLoadingMask & ~loading)
    {
        L.xFastUntil = NOW() + 5.0;
        L.xWinAt = -1e9;
    }
    L.prevLoadingMask = loading;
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
    bool mc = MC();
    guarded("busyClaimTick", st.b6err, [] { busyClaimTick(); });
    if (mc && HOST())
        guarded("mcKTick", st.b6err, [] { mcKTick(); });
    guarded("joinWatch", st.b6err, [] { joinWatchTick(); });
    guarded("lockTick", st.lockErr, [] { lockTick(); });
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
bool isQuestItem(const std::string &sid)
{
    return g_env && qs(sid);
}
bool hostQuestGround(Obj actor)
{
    if (!g_env || !VAL(actor))
        return false;
    const std::string cls = firstTok(E().full(actor));
    V3 p;
    return cls == "BP_StaticItemContainer_C" && E().loc(actor, p) && questHostGround(p.x, p.y, p.z, cls, meshOf(actor));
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
    bool anyValid = false;
    bool anyVis = false;
    bool anyOk = false;
    for (Obj w : E().invWidgets())
    {
        if (!VAL(w))
            continue;
        anyValid = true;
        bool v = false;
        if (E().visible(w, v) && v)
            anyVis = true;
        if (E().natRefresh(w))
            anyOk = true;
    }
    if (!anyValid)
        return "InventoryNew ausente";
    return std::string("InventoryNew ") + (anyOk ? "ok" : "falhou") + " vis=" + (anyVis ? "1" : "0");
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

extern "C" void s2m_items_before_save()
{
    s2m_items::beforeSave();
}
extern "C" void s2m_items_hot_flush()
{
    s2m_items::hotFlush();
}

uint64_t digest_taken()
{
    uint64_t h = 0;
    for (const std::string &k : S().tk.set)
        h = s2m::digest::set_add(h, s2m::digest::fnv64_str(k));
    return h;
}
uint64_t digest_drops()
{
    uint64_t h = 0;
    for (const auto &d : S().drop.ents)
    {
        uint64_t e = s2m::digest::fnv64_str(d.id);
        e = s2m::digest::fnv64_str(d.sid, e);
        e = s2m::digest::fnv64_i64(d.n, e);
        h = s2m::digest::set_add(h, e);
    }
    return h;
}
} // namespace s2m_items
