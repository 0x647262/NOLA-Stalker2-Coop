#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>
#include "s2m_lock.h"
#include "s2m_pop.h"

namespace
{
long long g_ms = 0;
bool g_host = true;
std::map<std::string, x0::Val> g_flags;
std::string g_peer;
bool g_peer_set = false;
std::map<std::wstring, std::string> g_fs;
std::wstring g_data;
std::string g_last_out;
int g_maxc = 1;
int g_nviews = 1;
int g_my = 1;
bool g_mcnet = false;
std::map<int, std::string> g_vlk;
std::string g_lo;
bool g_lo_set = false;
std::string g_ds;
bool g_ds_set = false;
std::map<int, std::string> g_vds;

std::vector<std::string> g_out;

void emit(const std::string &s)
{
    g_out.push_back(s);
    std::cout << s << "\n";
}

bool logged(const char *sub)
{
    for (const std::string &l : g_out)
        if (l.find(sub) != std::string::npos)
            return true;
    return false;
}
} // namespace

namespace x0
{
Val Val::I(int64_t v)
{
    Val r;
    r.k = i;
    r.iv = v;
    return r;
}
Val Val::F(double v)
{
    Val r;
    r.k = f;
    r.fv = v;
    return r;
}
Val Val::S(std::string v)
{
    Val r;
    r.k = s;
    r.sv = std::move(v);
    return r;
}
double Val::num() const
{
    if (k == i)
        return (double)iv;
    if (k == f)
        return fv;
    if (k == s)
        return std::atof(sv.c_str());
    return 0;
}
int64_t Val::integer() const
{
    return k == i ? iv : (int64_t)num();
}
std::string Val::str() const
{
    char b[64];
    if (k == i)
        return std::to_string(iv);
    if (k == f)
    {
        std::snprintf(b, sizeof b, "%.14g", fv);
        std::string t = b;
        if (t.find_first_of(".eEn") == std::string::npos)
            t += ".0";
        return t;
    }
    if (k == s)
        return sv;
    return "nil";
}
bool Val::operator==(const Val &o) const
{
    if (k == nil || o.k == nil)
        return k == o.k;
    if (k == s || o.k == s)
        return k == o.k && sv == o.sv;
    if (k == i && o.k == i)
        return iv == o.iv;
    return num() == o.num();
}

Val flag(std::string_view key)
{
    auto it = g_flags.find(std::string(key));
    return it == g_flags.end() ? Val{} : it->second;
}
int64_t fi(std::string_view key, int64_t def)
{
    Val v = flag(key);
    return v.k == Val::nil ? def : v.integer();
}
double fd(std::string_view key, double def)
{
    Val v = flag(key);
    return v.k == Val::nil ? def : v.num();
}
double now()
{
    return g_ms / 1000.0;
}
int64_t wall_ms()
{
    return 1700000000000LL + g_ms;
}
bool is_host()
{
    return g_host;
}
bool is_client()
{
    return !g_host;
}
const std::string &role()
{
    static std::string h = "host", c = "client";
    return g_host ? h : c;
}
bool port(Mod)
{
    return true;
}
LogLevel log_level()
{
    return LogLevel::Debug;
}
void set_log_level(LogLevel)
{
}
bool log_enabled(LogLevel)
{
    return true;
}
void log(std::string_view t)
{
    char b[32];
    std::snprintf(b, sizeof b, "L %lld ", g_ms);
    emit(std::string(b) + std::string(t));
}
void log(LogLevel, std::string_view t)
{
    log(t);
}
void logf(const char *fmt, ...)
{
    char b[2048];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    log(b);
}
void logf(LogLevel, const char *fmt, ...)
{
    char b[2048];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    log(b);
}
void log_every(std::string_view, double, std::string_view t)
{
    log(t);
}
void log_every(LogLevel, std::string_view, double, std::string_view t)
{
    log(t);
}
void log_everyf(LogLevel, std::string_view, double, const char *fmt, ...)
{
    char b[2048];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    log(b);
}
bool log_n(int &c, int m, std::string_view t)
{
    if (++c > m)
        return false;
    log(t);
    return true;
}
bool log_n(LogLevel, int &c, int m, std::string_view t)
{
    return log_n(c, m, t);
}
bool rpart(std::string_view tag, std::string &out)
{
    if (tag == "DS")
    {
        if (!g_ds_set)
            return false;
        out = g_ds;
        return true;
    }
    if (tag != "LK" || !g_peer_set)
        return false;
    out = g_peer;
    return true;
}
bool rpart(std::string_view tag, std::string &out, int view)
{
    if (view < 0 || view >= g_nviews)
        return false;
    if (view == 0)
    {
        if (tag == "LO")
        {
            if (!g_lo_set)
                return false;
            out = g_lo;
            return true;
        }
        return rpart(tag, out);
    }
    if (tag == "DS")
    {
        auto it = g_vds.find(view);
        if (it == g_vds.end())
            return false;
        out = it->second;
        return true;
    }
    auto it = g_vlk.find(view);
    if (tag != "LK" || it == g_vlk.end())
        return false;
    out = it->second;
    return true;
}
int views()
{
    return g_nviews;
}
int max_clients()
{
    return g_maxc;
}
bool hub()
{
    return g_mcnet && g_host;
}
const Roster &roster()
{
    static Roster r;
    r.on = g_mcnet;
    r.max = g_maxc;
    r.you = g_host ? 0 : g_my;
    return r;
}
int view_pid(int view)
{
    if (view < 0 || view >= g_nviews)
        return -1;
    return g_host ? view + 1 : (view == 0 ? 0 : -1);
}
int my_pid()
{
    return g_host ? 0 : g_my;
}
std::vector<std::string> split(std::string_view s, char sep, bool keep_empty)
{
    std::vector<std::string> r;
    std::string cur;
    for (char c : s)
    {
        if (c == sep)
        {
            if (keep_empty || !cur.empty())
                r.push_back(cur);
            cur.clear();
        }
        else
            cur += c;
    }
    if (keep_empty || !cur.empty())
        r.push_back(cur);
    return r;
}
std::wstring data_file(std::wstring_view name)
{
    return g_data + std::wstring(name);
}
std::wstring bridge_file(std::wstring_view name)
{
    return L"B:\\" + std::wstring(name);
}
bool read_text(const std::wstring &path, std::string &out)
{
    auto it = g_fs.find(path);
    if (it == g_fs.end())
        return false;
    out = it->second;
    return true;
}
bool write_text(const std::wstring &path, std::string_view text, bool)
{
    g_fs[path] = std::string(text);
    return true;
}
bool tsv_d1(const std::wstring &path, std::vector<TsvRow> &rows, std::string *err);
bool data_tsv(std::string_view name, std::vector<TsvRow> &rows, std::string *err)
{
    std::wstring w(name.begin(), name.end());
    return tsv_d1(g_data + w, rows, err);
}
bool tsv_d1(const std::wstring &path, std::vector<TsvRow> &rows, std::string *err)
{
    std::ifstream f(std::filesystem::path(path), std::ios::binary);
    if (!f)
    {
        if (err)
            *err = "open failed";
        return false;
    }
    std::string line;
    bool first = true;
    while (std::getline(f, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (first)
        {
            first = false;
            continue;
        }
        if (line.empty())
            continue;
        std::vector<std::string> c = split(line, '\t', true);
        if (c.size() < 3)
            continue;
        size_t nk = c.size() - 2;
        TsvRow r;
        for (size_t i = 0; i < nk; ++i)
        {
            if (c[i].empty())
                break;
            r.ktype += c[i][0];
            r.key.push_back(c[i].substr(1));
        }
        r.t = c[nk].empty() ? 's' : c[nk][0];
        std::string v = c[nk + 1], u;
        for (size_t i = 0; i < v.size(); ++i)
        {
            if (v[i] == '\\' && i + 1 < v.size())
            {
                char n = v[++i];
                u += n == 't' ? '\t' : n == 'n' ? '\n' : n == 'r' ? '\r' : n;
            }
            else
                u += v[i];
        }
        r.v = u;
        rows.push_back(std::move(r));
    }
    return true;
}
} // namespace x0

namespace
{
using s2m_lock::detail::CompSnap;
using s2m_lock::detail::NpcSnap;
using s2m_lock::detail::UseComp;
using s2m_lock::detail::UseSnap;
using x0::Ref;
using x0::Vec3;

Ref mk(int idx, uint64_t addr, int serial = 1, uint64_t name = 0)
{
    Ref r;
    r.idx = idx;
    r.serial = serial;
    r.name = name;
    r.raw = reinterpret_cast<void *>(static_cast<uintptr_t>(addr));
    return r;
}

struct FNpc
{
    std::string id;
    uint64_t addr = 0;
    double x = 0, y = 0, z = 0;
    bool alive = true, active = true, compok = true, own = false, local = false;
    long long guid = 0;
    int idx = 0;
    int serial = 1;
    uint64_t name = 0;
};

struct FUse
{
    std::string id, hex;
    double x = 0, y = 0, z = 0;
    std::vector<std::pair<std::string, bool>> comps;
    int idx = 0;
};

struct FakeWorld : s2m_lock::detail::World
{
    uint64_t paddr = 1000;
    Vec3 ppos;
    bool pawn_ok = true;
    bool view_on = false;
    bool scene_on = false;
    bool has_q = false;
    Vec3 q;
    int hint = 0;
    int vis = 0;
    std::map<std::string, FNpc> npcs;
    std::map<std::string, FUse> uses;
    std::map<std::string, std::string> ph;
    int beds_total = 0, beds_off = 0;
    int next_idx = 10;
    uint32_t dlg_npc_uid = 0;
    bool pick_busy = false;
    std::vector<std::string> phrases;
    std::vector<std::string> picked;
    int64_t scene_end_ms = 0;
    bool open_ok = true;
    int open_calls = 0;
    bool inter_vendor = false;
    std::unordered_set<uint64_t> vend;
    int vend_lookups = 0;
    int refuse_on = 0; // the next N attempts to switch an NPC back on fail
    bool refuse_off = false;

    bool interacted_vendor() override
    {
        return inter_vendor;
    }
    void vendor_addrs(std::unordered_set<uint64_t> &out) override
    {
        ++vend_lookups;
        out = vend;
    }

    uint32_t dialog_npc_uid(const Ref &) override
    {
        return dlg_npc_uid;
    }
    bool qb_pick_busy() override
    {
        return pick_busy;
    }
    bool qb_has_phrase(std::string_view sid) override
    {
        return std::find(phrases.begin(), phrases.end(), std::string(sid)) != phrases.end();
    }
    bool qb_pick_phrase(std::string_view sid) override
    {
        if (!qb_has_phrase(sid))
            return false;
        picked.push_back(std::string(sid));
        return true;
    }
    int64_t solo_scene_end_ms() override
    {
        return scene_end_ms;
    }

    Ref view_ref()
    {
        return mk(1, 0x1000);
    }

    bool local_pawn(uint64_t &a, Vec3 &p) override
    {
        if (!pawn_ok)
            return false;
        a = paddr;
        p = ppos;
        return true;
    }
    Ref dialog_view() override
    {
        return view_on ? view_ref() : Ref{};
    }
    Ref vend_view() override
    {
        return view_on ? view_ref() : Ref{};
    }
    bool interacted_actor(Vec3 *pos) override
    {
        if (!has_q)
            return false;
        if (pos)
            *pos = q;
        return true;
    }
    int answers_vis(const Ref &) override
    {
        return vis;
    }
    bool set_answers_vis(const Ref &, int v) override
    {
        emit("A vis " + std::to_string(v));
        vis = v;
        return true;
    }
    bool close_dialog(const Ref &) override
    {
        emit("A close");
        return true;
    }
    bool open_trade(const Ref &, bool up) override
    {
        emit(std::string("A open ") + (up ? "Upgrade" : "Trade"));
        ++open_calls;
        return open_ok;
    }
    int trade_hint_vis(const Ref &) override
    {
        return hint;
    }
    std::vector<NpcSnap> humans() override
    {
        std::vector<NpcSnap> out;
        for (auto &kv : npcs)
        {
            FNpc &n = kv.second;
            NpcSnap s;
            s.ref = mk(n.idx, n.addr, n.serial, n.name);
            s.comp = mk(n.idx + 5000, n.addr + 1);
            s.addr = n.addr;
            s.alive = n.alive;
            s.is_local = n.local;
            s.own = n.own;
            s.comp_ok = n.compok;
            s.active = n.active;
            s.pos = Vec3{n.x, n.y, n.z};
            out.push_back(s);
        }
        return out;
    }
    FNpc *by_comp(const Ref &c)
    {
        for (auto &kv : npcs)
            if (kv.second.addr + 1 == c.address())
                return &kv.second;
        return nullptr;
    }
    FNpc *by_ref(const Ref &r)
    {
        for (auto &kv : npcs)
            if (kv.second.addr == r.address())
                return &kv.second;
        return nullptr;
    }
    bool set_active(const Ref &comp, bool on) override
    {
        if (FNpc *n = by_comp(comp))
        {
            if (on ? refuse_on > 0 : refuse_off)
            {
                if (on)
                    --refuse_on;
                return false;
            }
            emit("A npc " + n->id + " active " + (on ? "1" : "0"));
            n->active = on;
            return true;
        }
        for (auto &kv : uses)
            for (auto &c : kv.second.comps)
                if (comp.address() == 0x900000 + (uint64_t)kv.second.idx * 100 + (&c - &kv.second.comps[0]))
                {
                    emit("A use " + kv.second.id + " " + c.first + " active " + (on ? "1" : "0"));
                    c.second = on;
                    return true;
                }
        return false;
    }
    std::string npc_guid(const Ref &r) override
    {
        FNpc *n = by_ref(r);
        if (!n || n->guid == 0)
            return {};
        return std::to_string(n->guid);
    }
    bool npc_pos(const Ref &r, Vec3 &p) override
    {
        FNpc *n = by_ref(r);
        if (!n)
            return false;
        p = Vec3{n->x, n->y, n->z};
        return true;
    }
    std::string npc_name(const Ref &r) override
    {
        FNpc *n = by_ref(r);
        return n ? "Npc_" + n->id : std::string();
    }
    Ref placeholder_actor(const std::string &hex) override
    {
        auto it = ph.find(hex);
        if (it == ph.end())
            return {};
        auto n = npcs.find(it->second);
        if (n == npcs.end())
            return {};
        return mk(n->second.idx, n->second.addr);
    }
    std::vector<UseSnap> usables(const Vec3 &c, double r2,
                                 const std::function<bool(const std::string &)> &want) override
    {
        std::vector<UseSnap> out;
        for (auto &kv : uses)
        {
            FUse &u = kv.second;
            double dx = u.x - c.x, dy = u.y - c.y;
            if (dx * dx + dy * dy > r2)
                continue;
            if (!want(u.hex))
                continue;
            UseSnap s;
            s.obj = mk(u.idx, 0x800000 + u.idx);
            s.hex = u.hex;
            char b[96];
            std::snprintf(b, sizeof b, "%.0f,%.0f,%.0f", u.x / 10, u.y / 10, u.z / 10);
            s.key = b;
            std::vector<std::pair<std::string, bool>> cs = u.comps;
            for (size_t i = 0; i < u.comps.size(); ++i)
            {
                CompSnap k;
                k.name = u.comps[i].first;
                k.ref = mk(7000 + (int)i, 0x900000 + (uint64_t)u.idx * 100 + i);
                k.active = u.comps[i].second;
                s.comps.push_back(k);
            }
            std::sort(s.comps.begin(), s.comps.end(),
                      [](const CompSnap &a, const CompSnap &b2) { return a.name < b2.name; });
            out.push_back(s);
        }
        return out;
    }
    bool use_hex(const Ref &o, std::string &hex) override
    {
        for (auto &kv : uses)
            if (0x800000 + (uint64_t)kv.second.idx == o.address())
            {
                hex = kv.second.hex;
                return true;
            }
        return false;
    }
    std::vector<UseComp> inactive_use_comps() override
    {
        std::vector<UseComp> out;
        for (auto &kv : uses)
            for (size_t i = 0; i < kv.second.comps.size(); ++i)
                if (!kv.second.comps[i].second)
                    out.push_back(
                        UseComp{mk(7000 + (int)i, 0x900000 + (uint64_t)kv.second.idx * 100 + i), kv.second.hex});
        return out;
    }
    bool beds(int &t, int &o) override
    {
        t = beds_total;
        o = beds_off;
        return true;
    }
    bool scene_take() override
    {
        return scene_on;
    }
};

std::vector<std::string> words(const std::string &l)
{
    std::vector<std::string> w;
    std::istringstream is(l);
    std::string t;
    while (is >> t)
        w.push_back(t);
    return w;
}

x0::Val parse_val(const std::string &s)
{
    if (s == "nil")
        return x0::Val{};
    char *e = nullptr;
    long long iv = std::strtoll(s.c_str(), &e, 10);
    if (e && *e == '\0')
        return x0::Val::I(iv);
    double d = std::strtod(s.c_str(), &e);
    if (e && *e == '\0')
        return x0::Val::F(d);
    return x0::Val::S(s);
}

bool g_beds_blocked = false;
} // namespace

namespace
{
struct PopEnv : s2m_pop::Env
{
    double now() override
    {
        return x0::now();
    }
    double flag(const char *name, double def) override
    {
        return x0::fd(name, def);
    }
    bool isHost() override
    {
        return x0::is_host();
    }
    void log(const std::string &line) override
    {
        x0::log(line);
    }
    bool readFile(const char *name, std::string &out) override
    {
        std::filesystem::path p = g_data;
        p += name;
        std::ifstream f(p, std::ios::binary);
        if (!f)
            return false;
        std::stringstream ss;
        ss << f.rdbuf();
        out = ss.str();
        return true;
    }
    bool localPawn(s2m_pop::Id &, s2m_pop::V3 &) override
    {
        return false;
    }
    void pawns(s2m_pop::PawnClass, std::vector<s2m_pop::Id> &) override
    {
    }
    bool valid(s2m_pop::Id) override
    {
        return false;
    }
    bool alive(s2m_pop::Id) override
    {
        return false;
    }
    bool loc(s2m_pop::Id, s2m_pop::V3 &) override
    {
        return false;
    }
    bool hiddenFlag(s2m_pop::Id) override
    {
        return false;
    }
    bool maxHp(s2m_pop::Id, double &) override
    {
        return false;
    }
    std::string className(s2m_pop::Id) override
    {
        return {};
    }
    std::string shortName(s2m_pop::Id) override
    {
        return {};
    }
    std::string meshName(s2m_pop::Id, const char *) override
    {
        return {};
    }
    bool ownBodyBase(s2m_pop::Id) override
    {
        return false;
    }
    bool natOwn(s2m_pop::Id) override
    {
        return false;
    }
    bool natListed(s2m_pop::Id) override
    {
        return false;
    }
    bool natListedUid(long long) override
    {
        return false;
    }
    bool storyNpc(s2m_pop::Id, std::string &) override
    {
        return false;
    }
    bool setHidden(s2m_pop::Id, bool) override
    {
        return false;
    }
    bool setCollision(s2m_pop::Id, bool) override
    {
        return false;
    }
    bool setInteractionOff(s2m_pop::Id) override
    {
        return false;
    }
    bool destroyActor(s2m_pop::Id) override
    {
        return false;
    }
    bool aiFeatures(bool, long long) override
    {
        return false;
    }
    bool aLife(bool) override
    {
        return false;
    }
    bool inThreat(s2m_pop::Id) override
    {
        return false;
    }
    bool focusIsLocal(s2m_pop::Id) override
    {
        return false;
    }
    bool guid(s2m_pop::Id, long long &) override
    {
        return false;
    }
    bool protoId(s2m_pop::Id, long long &) override
    {
        return false;
    }
    bool killByUid(long long) override
    {
        return false;
    }
    bool destroyModel(long long) override
    {
        return false;
    }
    bool despawnDeadAtRadius(double) override
    {
        return false;
    }
    s2m_pop::Body target() override
    {
        return {};
    }
    s2m_pop::Body puppet() override
    {
        return {};
    }
    bool worldKey(std::string &) override
    {
        return false;
    }
    bool worldOpen() override
    {
        return false;
    }
    bool clPending() override
    {
        return false;
    }
    bool inventoryOpen() override
    {
        return false;
    }
    void containers(std::vector<s2m_pop::Cont> &) override
    {
    }
    bool trace(double, double, double, double, double, double, bool &, double &) override
    {
        return false;
    }
    bool simPhysicsOff(s2m_pop::Id) override
    {
        return false;
    }
    bool setLoc(s2m_pop::Id, double, double, double) override
    {
        return false;
    }
};
} // namespace

namespace s2m_lock::detail
{
bool ld_blk_aim_hit(Engine &eng, const x0::Vec3 &origin, const x0::Vec3 &dir, const x0::Vec3 *pawn_pos, double now);
}

int run_self_tests()
{
    int fails = 0;
    auto chk = [&](bool ok, const char *name) {
        if (ok)
            std::cout << "PASS " << name << "\n";
        else
        {
            std::cout << "FAIL " << name << "\n";
            ++fails;
        }
    };
    PopEnv popEnv;
    s2m_pop::init(&popEnv);

    // 1. host_scene uses HitTestInvisible (3) and restores original vis on next dialog.
    {
        g_host = false;
        g_ms = 0;
        g_peer_set = false;
        g_lo_set = false;
        g_mcnet = false;
        g_flags.clear();
        g_flags["lead"] = x0::Val::I(1);
        g_flags["qscene"] = x0::Val::I(1);

        FakeWorld w;
        w.vis = 0;
        w.view_on = true;
        w.scene_on = true;
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);

        g_ms += 100;
        eng.ld_tick();
        chk(eng.in_scene() && w.vis == 3, "host_scene_sets_hit_test_invisible_3");

        g_ms += 100;
        eng.ld_tick();
        chk(w.vis == 3, "host_scene_keeps_3_on_repeat_tick");

        w.scene_on = false;
        g_ms += 100;
        eng.ld_tick();
        w.view_on = false;
        g_ms += 100;
        eng.ld_tick();

        w.view_on = true;
        w.has_q = true;
        w.q = Vec3{100, 100, 0};
        g_ms += 100;
        eng.ld_tick();
        chk(w.vis == 0, "host_scene_restores_original_vis_0");
    }

    // 2. host_scene preserves non-zero original visibility (4 = SelfHitTestInvisible) on restore.
    {
        g_host = false;
        g_ms = 0;
        g_peer_set = false;
        g_flags.clear();
        g_flags["lead"] = x0::Val::I(1);
        g_flags["qscene"] = x0::Val::I(1);

        FakeWorld w;
        w.vis = 4;
        w.view_on = true;
        w.scene_on = true;
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);

        g_ms += 100;
        eng.ld_tick();
        chk(w.vis == 3, "host_scene_from_4_sets_3");

        w.scene_on = false;
        g_ms += 100;
        eng.ld_tick();
        w.view_on = false;
        g_ms += 100;
        eng.ld_tick();

        w.view_on = true;
        w.has_q = true;
        w.q = Vec3{100, 100, 0};
        g_ms += 100;
        eng.ld_tick();
        chk(w.vis == 4, "host_scene_restores_original_vis_4");
    }

    // 3. peer_leads still uses Collapsed (1) and restores cleanly when peer releases.
    {
        g_host = false;
        g_ms = 0;
        g_peer_set = true;
        g_peer = "h,5,1700000010,dlg,100,100,0";
        g_flags.clear();
        g_flags["lead"] = x0::Val::I(1);
        g_flags["qscene"] = x0::Val::I(1);

        FakeWorld w;
        w.vis = 0;
        w.view_on = true;
        w.scene_on = false;
        w.has_q = true;
        w.q = Vec3{100, 100, 0};
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);

        g_ms += 100;
        eng.ld_tick();
        chk(w.vis == 1, "peer_leads_sets_collapsed_1");

        g_peer_set = false;
        g_ms += 100;
        eng.ld_tick();
        chk(w.vis == 0, "peer_leads_restores_original_vis_0");
    }

    // 4. Default ldsave=1 repairs inactive NPCComponent from s2_blk_ledger.txt on load (+8s pass).
    {
        g_host = true;
        g_ms = 0;
        g_peer_set = false;
        g_flags.clear();
        g_fs.clear();
        g_fs[x0::bridge_file(L"s2_blk_ledger.txt")] = "N\t9001\t1700000000\n";

        FakeWorld w;
        w.paddr = 2000;
        w.pawn_ok = true;
        FNpc npc;
        npc.id = "n1";
        npc.addr = 0x50000;
        npc.alive = true;
        npc.active = false;
        npc.compok = true;
        npc.own = false;
        npc.guid = 9001;
        npc.idx = 11;
        w.npcs["n1"] = npc;

        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);

        eng.lg_tick();
        g_ms += 8100;
        eng.lg_tick();
        chk(w.npcs["n1"].active, "ldsave_default_1_repairs_ledger_npc");
        std::string ledAfter;
        x0::read_text(x0::bridge_file(L"s2_blk_ledger.txt"), ledAfter);
        chk(ledAfter.find("9001") == std::string::npos, "ldsave_default_1_clears_repaired_ledger_entry");

        // R12: reload_ledger clears cached led_loaded/led_n/led_u so rolled-back disk ledger is re-read
        g_fs[x0::bridge_file(L"s2_blk_ledger.txt")] = "N\t9002\t1700000000\n";
        s2m_lock::reload_ledger();
        w.npcs["n1"].guid = 9002;
        w.npcs["n1"].active = false;
        eng.lg_tick();
        g_ms += 8100;
        eng.lg_tick();
        chk(w.npcs["n1"].active, "reload_ledger_re_reads_rolled_back_ledger");
    }
    // Track 10E: ld_blk raw-'F' aim-cone check + 3.0s debounce
    {
        g_host = false;
        g_peer_set = true;
        g_peer = "h,5,1000,dlg,1000,2000,0";
        g_ms = 50000;
        g_flags["lead"] = x0::Val::I(1);
        g_flags["ldblk"] = x0::Val::I(1);
        g_flags["ldblkr"] = x0::Val::I(3000);
        FakeWorld w;
        w.paddr = 2000;
        w.pawn_ok = true;
        w.ppos = {1000, 2000, 100};
        FNpc npc;
        npc.id = "n1";
        npc.addr = 0x50000;
        npc.alive = true;
        npc.active = true;
        npc.compok = true;
        npc.own = false;
        npc.x = 1180;
        npc.y = 2000;
        npc.z = 100;
        w.npcs["n1"] = npc;
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);
        eng.ld_blk_tick();
        chk(!w.npcs["n1"].active, "10E_ld_blk_disables_npc_interaction");

        x0::Vec3 orig{1000, 2000, 160};
        x0::Vec3 away{-1, 0, 0};
        x0::Vec3 toward{1, 0, 0};
        chk(!s2m_lock::detail::ld_blk_aim_hit(eng, orig, away, &w.ppos, 50.0), "10E_ld_blk_aim_away_no_toast");
        chk(s2m_lock::detail::ld_blk_aim_hit(eng, orig, toward, &w.ppos, 50.0), "10E_ld_blk_aim_hit_toasts");
        chk(!s2m_lock::detail::ld_blk_aim_hit(eng, orig, toward, &w.ppos, 51.5), "10E_ld_blk_debounced_within_3s");
        chk(s2m_lock::detail::ld_blk_aim_hit(eng, orig, toward, &w.ppos, 53.1), "10E_ld_blk_fires_again_after_3s");
    }

    // 6. Dialogue answer sync (#DS): leader emits, follower replays (including modded phrase SID),
    // respects qb_pick_busy serialization, handles ds_npc==0 fail-soft, and drains/exits cleanly on leader drop.
    {
        g_flags.clear();
        g_flags["lead"] = x0::Val::I(1);
        g_flags["dsync"] = x0::Val::I(1);
        g_flags["dsend"] = x0::Val::F(3.5);
        g_flags["dstail"] = x0::Val::F(2.0);
        g_ds_set = false;
        g_ds.clear();
        g_vds.clear();
        g_peer_set = false;
        g_lo_set = false;
        g_mcnet = false;

        // Leader side emits #DS when dialog is active and dlg_answer is called.
        g_host = true;
        g_ms = 10000;
        FakeWorld wl;
        wl.view_on = true;
        wl.has_q = true;
        wl.q = Vec3{100, 100, 0};
        wl.dlg_npc_uid = 4242;
        s2m_lock::detail::Engine leader(wl);
        s2m_lock::detail::bind(&leader);
        leader.ld_tick();
        leader.dlg_answer("ModCustom_Phrase_Choice_1");
        std::string dsWire = leader.ds_out();
        chk(dsWire.find("#DS:") == 0 && dsWire.find("ModCustom_Phrase_Choice_1") != std::string::npos,
            "ds_leader_emits_modded_phrase");

        // Follower side receives leader lock + #DS, waits while pick_busy, then replays once clear,
        // and does not duplicate on repeated ticks with the same #DS payload.
        g_host = false;
        std::string lkWire = leader.ld_out();
        if (lkWire.rfind("#LK:", 0) == 0)
            lkWire = lkWire.substr(4);
        std::string dsBody = dsWire.rfind("#DS:", 0) == 0 ? dsWire.substr(4) : dsWire;
        g_peer_set = true;
        g_peer = lkWire;
        g_ds_set = true;
        g_ds = dsBody;

        FakeWorld wf;
        wf.vis = 0;
        wf.view_on = true;
        wf.has_q = true;
        wf.q = Vec3{100, 100, 0};
        wf.dlg_npc_uid = 0; // fail-soft when FolderWidgets UID unavailable
        wf.pick_busy = true;
        wf.phrases = {"ModCustom_Phrase_Choice_1"};
        s2m_lock::detail::Engine follower(wf);
        s2m_lock::detail::bind(&follower);

        g_ms += 100;
        follower.ld_tick();
        chk(wf.picked.empty(), "ds_follower_waits_while_qb_pick_busy");

        wf.pick_busy = false;
        g_ms += 100;
        follower.ld_tick();
        chk(wf.picked.size() == 1 && wf.picked[0] == "ModCustom_Phrase_Choice_1",
            "ds_follower_replays_when_clear_and_npc_uid_failsoft");

        g_ms += 100;
        follower.ld_tick();
        chk(wf.picked.size() == 1, "ds_follower_dedups_same_key");

        // Leader drops while follower is in held mode with pending phrase: grace window keeps held until
        // drained or dsend timeout, then exits cleanly even when ds_sh is false.
        g_host = true;
        leader.dlg_answer("ModCustom_Phrase_Choice_2");
        dsWire = leader.ds_out();
        g_host = false;
        dsBody = dsWire.rfind("#DS:", 0) == 0 ? dsWire.substr(4) : dsWire;
        g_ds = dsBody;
        g_peer_set = false; // leader disconnected / released lock
        g_ms += 100;
        follower.ld_tick();
        chk(wf.vis == 1, "ds_follower_holds_during_dsend_grace_on_leader_drop");
        g_ms += 3600;
        follower.ld_tick();
        chk(wf.vis == 0, "ds_follower_restores_cleanly_after_dsend_timeout");
        g_ds_set = false;
    }

    // 7. ldown=1 suppresses acquiring a fresh dialog lock within ldownms of solo_scene_end_ms().
    {
        g_flags.clear();
        g_flags["lead"] = x0::Val::I(1);
        g_flags["ldown"] = x0::Val::I(1);
        g_flags["ldownms"] = x0::Val::I(3000);
        g_host = false;
        g_peer_set = false;
        g_ds_set = false;
        g_lo_set = false;
        g_mcnet = false;
        g_ms = 20000;

        FakeWorld w;
        w.view_on = true;
        w.has_q = true;
        w.q = Vec3{200, 200, 0};
        w.scene_end_ms = x0::wall_ms() - 500;
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);

        eng.ld_tick();
        chk(!eng.mine(), "ldown_suppresses_lock_within_cooldown");

        g_ms += 3100;
        eng.ld_tick();
        chk(eng.mine(), "ldown_allows_lock_after_cooldown");
    }

    // open_trade failing (lookup/invalid view) must restore the dialog answers the same tick, never raise
    // vt.on (save/travel gates read vend_trade_open), and not retry while the same view stays open.
    {
        g_host = false;
        g_ms = 1000;
        g_peer_set = false;
        g_lo_set = false;
        g_mcnet = false;
        g_flags.clear();
        g_flags["vendtrade"] = x0::Val::I(1);
        s2m_pop::loadVendorRows("k1\tk2\tk3\tt\tv\n"
                                "srows\ti1\ti1\ti\t100\n"
                                "srows\ti1\ti2\ti\t100\n"
                                "srows\ti1\ti3\ti\t0\n"
                                "srows\ti1\ti4\ts\ttrader\n"
                                "srows\ti1\ti5\ts\tTraderAlpha\n");

        FakeWorld w;
        w.vis = 0;
        w.view_on = true;
        w.has_q = true;
        w.q = Vec3{150, 100, 0};
        w.open_ok = false;
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);

        eng.vend_trade_tick();
        chk(w.open_calls == 1, "vend_open_failed_attempted_once");
        chk(w.vis == 0, "vend_open_failed_restores_answers_same_tick");
        chk(!eng.vend_trade_open(), "vend_open_failed_leaves_vt_on_false");

        for (int i = 0; i < 20; ++i)
        {
            g_ms += 300;
            eng.vend_trade_tick();
        }
        chk(w.open_calls == 1 && w.vis == 0 && !eng.vend_trade_open(), "vend_open_failed_no_retry_while_view_open");

        w.view_on = false;
        g_ms += 300;
        eng.vend_trade_tick();
        w.view_on = true;
        w.open_ok = true;
        g_ms += 300;
        eng.vend_trade_tick();
        chk(w.open_calls == 2 && w.vis == 1 && eng.vend_trade_open(),
            "vend_open_retries_after_view_closes_and_succeeds");
    }

    // A medic's dialogue offers a free heal next to trade: the client keeps the answers instead of forcing the trade
    // window, while other vendor kinds still open it. `vendsvc` picks the kinds that keep their dialogue.
    {
        g_host = false;
        g_ms = 1000;
        g_peer_set = false;
        g_lo_set = false;
        g_mcnet = false;
        g_flags.clear();
        g_flags["vendtrade"] = x0::Val::I(1);
        s2m_pop::loadVendorRows("k1\tk2\tk3\tt\tv\n"
                                "srows\ti1\ti1\ti\t100\n"
                                "srows\ti1\ti2\ti\t100\n"
                                "srows\ti1\ti3\ti\t0\n"
                                "srows\ti1\ti4\ts\tmedic\n"
                                "srows\ti1\ti5\ts\tMedicAlpha\n");

        FakeWorld w;
        w.vis = 0;
        w.view_on = true;
        w.has_q = true;
        w.q = Vec3{150, 100, 0};
        w.open_ok = true;
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);

        for (int i = 0; i < 6; ++i)
        {
            g_ms += 300;
            eng.vend_trade_tick();
        }
        chk(w.open_calls == 0 && w.vis == 0 && !eng.vend_trade_open(), "vend_medic_keeps_dialog_answers");

        w.view_on = false;
        g_ms += 300;
        eng.vend_trade_tick();
        g_flags["vendsvc"] = x0::Val::S("");
        w.view_on = true;
        g_ms += 300;
        eng.vend_trade_tick();
        chk(w.open_calls == 1 && eng.vend_trade_open(), "vend_service_list_empty_forces_trade_for_medic");

        w.view_on = false;
        w.has_q = false;
        for (int i = 0; i < 12; ++i)
        {
            g_ms += 300;
            eng.vend_trade_tick();
        }
        w.has_q = true;
        s2m_pop::loadVendorRows("k1\tk2\tk3\tt\tv\n"
                                "srows\ti1\ti1\ti\t100\n"
                                "srows\ti1\ti2\ti\t100\n"
                                "srows\ti1\ti3\ti\t0\n"
                                "srows\ti1\ti4\ts\ttrader\n"
                                "srows\ti1\ti5\ts\tTraderAlpha\n");
        g_flags.erase("vendsvc");
        w.view_on = true;
        g_ms += 300;
        eng.vend_trade_tick();
        chk(w.open_calls == 2, "vend_default_service_list_still_forces_trade_for_traders");
    }

    const char *kNoRows = "k1\tk2\tk3\tt\tv\n";
    auto medic_rows = [] {
        s2m_pop::loadVendorRows("k1\tk2\tk3\tt\tv\n"
                                "srows\ti1\ti1\ti\t100\n"
                                "srows\ti1\ti2\ti\t100\n"
                                "srows\ti1\ti3\ti\t0\n"
                                "srows\ti1\ti4\ts\tmedic\n"
                                "srows\ti1\ti5\ts\tMedicAlpha\n");
    };

    // A service kind (the medic's answers) belongs to the NPC standing at the table row. Another vendor a few
    // metres away is matched to the row by nearness alone and still gets its trade window.
    {
        g_host = false;
        g_ms = 1000;
        g_peer_set = false;
        g_flags.clear();
        g_flags["vendtrade"] = x0::Val::I(1);
        medic_rows();
        FakeWorld w;
        w.view_on = true;
        w.has_q = true;
        w.q = Vec3{1100, 100, 0}; // 10 m from the medic row
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);
        for (int i = 0; i < 3; ++i)
        {
            g_ms += 300;
            eng.vend_trade_tick();
        }
        chk(w.open_calls == 1 && eng.vend_trade_open(), "vend_service_row_far_from_the_npc_does_not_keep_answers");
    }

    // A trade the player opens by hand from the medic's dialogue (the answers were kept) counts as a vendor trade
    // for the save and travel gates until the dialogue is back or the NPC is gone.
    {
        g_host = false;
        g_ms = 1000;
        g_peer_set = false;
        g_flags.clear();
        g_flags["vendtrade"] = x0::Val::I(1);
        medic_rows();
        FakeWorld w;
        w.view_on = true;
        w.has_q = true;
        w.q = Vec3{150, 100, 0};
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);
        for (int i = 0; i < 3; ++i)
        {
            g_ms += 300;
            eng.vend_trade_tick();
        }
        chk(w.open_calls == 0 && !eng.vend_trade_open(), "vend_manual_trade_dialogue_alone_is_not_a_trade");
        w.view_on = false; // the player picked Trade: the trade window replaced the dialogue
        g_ms += 300;
        eng.vend_trade_tick();
        chk(!eng.vend_trade_open(), "vend_manual_trade_needs_the_view_gone_for_a_moment");
        g_ms += 300;
        eng.vend_trade_tick();
        g_ms += 300;
        eng.vend_trade_tick();
        chk(eng.vend_trade_open(), "vend_manual_trade_open_sets_vt_state");
        w.view_on = true; // trade closed, back at the dialogue
        g_ms += 300;
        eng.vend_trade_tick();
        chk(!eng.vend_trade_open() && w.open_calls == 0, "vend_manual_trade_closed_when_the_dialogue_returns");
        w.view_on = false;
        for (int i = 0; i < 4; ++i)
        {
            g_ms += 300;
            eng.vend_trade_tick();
        }
        chk(eng.vend_trade_open(), "vend_manual_trade_can_open_again");
        w.has_q = false; // dialogue over, nothing interacted with any more
        g_ms += 300;
        eng.vend_trade_tick();
        chk(!eng.vend_trade_open(), "vend_manual_trade_ends_when_the_npc_is_gone");

        FakeWorld w2;
        w2.view_on = true;
        w2.has_q = true;
        w2.q = Vec3{150, 100, 0};
        s2m_lock::detail::Engine eng2(w2);
        s2m_lock::detail::bind(&eng2);
        for (int i = 0; i < 3; ++i)
        {
            g_ms += 300;
            eng2.vend_trade_tick();
        }
        w2.view_on = false;
        w2.has_q = false; // the dialogue simply ended
        for (int i = 0; i < 6; ++i)
        {
            g_ms += 300;
            eng2.vend_trade_tick();
        }
        chk(!eng2.vend_trade_open(), "vend_service_dialogue_that_just_ends_is_not_a_trade");
    }

    // A hold that starts before the interacted actor resolves as a vendor flips to the vendor flow, by identity
    // only: a story NPC next to a trader is not flipped, and a dialogue the peer's answers are mirrored into is not.
    {
        g_host = false;
        g_ms = 60000;
        g_flags.clear();
        g_flags["lead"] = x0::Val::I(1);
        g_flags["dsync"] = x0::Val::I(1);
        g_ds_set = false;
        g_lo_set = false;
        g_mcnet = false;
        g_peer_set = true;
        g_peer = "h,5,1000,dlg,1000,2000,0";
        medic_rows(); // a vendor table 0.5 m from the NPC: nearness must not decide anything here
        g_out.clear();
        FakeWorld w;
        w.view_on = true;
        w.vis = 0;
        w.has_q = true;
        w.q = Vec3{150, 100, 0};
        s2m_lock::detail::Engine eng(w);
        s2m_lock::detail::bind(&eng);
        eng.ld_tick();
        chk(w.vis == 1 && !eng.in_vendor(), "late_vendor_hold_starts_with_answers_hidden");
        for (int i = 0; i < 4; ++i)
        {
            g_ms += 600;
            eng.ld_tick();
        }
        chk(w.vis == 1 && !eng.in_vendor(), "late_vendor_story_npc_near_a_vendor_table_is_not_flipped");
        w.inter_vendor = true;
        g_ms += 100;
        eng.ld_tick();
        chk(w.vis == 1 && !eng.in_vendor(), "late_vendor_check_is_throttled");
        g_ms += 600;
        eng.ld_tick();
        chk(w.vis == 0 && eng.in_vendor() && logged("mode=vend why=late_vendor"),
            "late_vendor_flips_hold_to_vendor_and_restores_answers");
        g_ms += 600;
        eng.ld_tick();
        chk(w.vis == 0 && eng.in_vendor(), "late_vendor_stays_in_the_vendor_flow");

        // The peer's dialogue is mirrored here (#DS seen): never flip, the answers stay the leader's.
        g_ms += 100000;
        g_host = true;
        FakeWorld wl;
        wl.view_on = true;
        wl.has_q = true;
        wl.q = Vec3{100, 100, 0};
        wl.dlg_npc_uid = 4242;
        g_peer_set = false;
        s2m_lock::detail::Engine leader(wl);
        s2m_lock::detail::bind(&leader);
        leader.ld_tick();
        leader.dlg_answer("Some_Phrase");
        std::string dsWire = leader.ds_out();
        std::string lkWire = leader.ld_out();
        g_host = false;
        g_peer_set = true;
        g_peer = lkWire.rfind("#LK:", 0) == 0 ? lkWire.substr(4) : lkWire;
        g_ds_set = true;
        g_ds = dsWire.rfind("#DS:", 0) == 0 ? dsWire.substr(4) : dsWire;
        FakeWorld wf;
        wf.view_on = true;
        wf.vis = 0;
        wf.has_q = true;
        wf.q = Vec3{100, 100, 0};
        wf.inter_vendor = true;
        wf.phrases = {"Some_Phrase"};
        s2m_lock::detail::Engine follower(wf);
        s2m_lock::detail::bind(&follower);
        for (int i = 0; i < 4; ++i)
        {
            g_ms += 600;
            follower.ld_tick();
        }
        chk(wf.vis == 1 && !follower.in_vendor(), "late_vendor_never_flips_a_dialogue_mirrored_from_the_leader");
        g_ds_set = false;
        g_peer_set = false;
    }

    // A mercenary the nat layer promoted out of vendor mode (the vendor table still pairs it) is an ordinary NPC:
    // a dialogue with it never flips to the vendor flow, while the same actor still flips before the promotion.
    {
        struct MercEnv : PopEnv
        {
            bool released = false;
            bool pawns_listed = true;
            void pawns(s2m_pop::PawnClass, std::vector<s2m_pop::Id> &out) override
            {
                if (pawns_listed)
                    out.push_back(7);
            }
            bool valid(s2m_pop::Id p) override
            {
                return p == 7;
            }
            bool alive(s2m_pop::Id p) override
            {
                return p == 7;
            }
            bool loc(s2m_pop::Id p, s2m_pop::V3 &at) override
            {
                at = {150, 100, 0};
                return p == 7;
            }
            bool natVendorReleased(s2m_pop::Id) override
            {
                return released;
            }
        };
        struct MercWorld : FakeWorld
        {
            bool interacted_vendor() override
            {
                return s2m_pop::isVendor(7);
            }
        };
        auto run = [&](bool released) {
            g_host = false;
            g_ms += 100000;
            g_flags.clear();
            g_flags["lead"] = x0::Val::I(1);
            g_flags["dsync"] = x0::Val::I(1);
            g_flags["vendone"] = x0::Val::I(1);
            g_ds_set = false;
            g_lo_set = false;
            g_mcnet = false;
            g_peer_set = true;
            g_peer = "h,5,1000,dlg,1000,2000,0";
            MercEnv env;
            env.released = released;
            s2m_pop::init(&env);
            medic_rows();
            g_out.clear();
            MercWorld w;
            w.view_on = true;
            w.vis = 0;
            w.has_q = true;
            w.q = Vec3{150, 100, 0};
            s2m_lock::detail::Engine eng(w);
            s2m_lock::detail::bind(&eng);
            for (int i = 0; i < 6; ++i)
            {
                g_ms += 600;
                eng.ld_tick();
            }
            const bool flipped = eng.in_vendor() && logged("mode=vend why=late_vendor");
            const int vis = w.vis;
            s2m_pop::init(&popEnv);
            return std::pair<bool, int>(flipped, vis);
        };
        const auto before = run(false);
        chk(before.first && before.second == 0, "late_vendor_a_merc_on_its_table_row_flips_before_the_promotion");
        const auto after = run(true);
        chk(!after.first && after.second == 1, "late_vendor_a_promoted_merc_never_opens_in_vendor_mode");
        g_peer_set = false;
    }

    // Blocking NPC interaction while a peer talks: a restore the engine refuses is retried, never forgotten; a
    // refused block is never recorded; vendors (by identity, one lookup per pass) are never left blocked.
    {
        g_host = false;
        g_ms = 200000;
        g_flags.clear();
        g_flags["lead"] = x0::Val::I(1);
        g_flags["ldblk"] = x0::Val::I(1);
        g_flags["ldblkr"] = x0::Val::I(3000);
        s2m_pop::loadVendorRows(kNoRows);
        g_peer_set = true;
        g_peer = "h,5,1000,dlg,1000,2000,0";
        auto mk_npc = [](const char *id, uint64_t addr, double x) {
            FNpc n;
            n.id = id;
            n.addr = addr;
            n.x = x;
            n.y = 2000;
            n.z = 100;
            n.idx = (int)(addr & 0xff);
            return n;
        };
        x0::Vec3 orig{1000, 2000, 160};
        x0::Vec3 toward{1, 0, 0};
        {
            FakeWorld w;
            w.paddr = 2000;
            w.ppos = {1000, 2000, 100};
            w.npcs["n1"] = mk_npc("n1", 0x50000, 1180);
            s2m_lock::detail::Engine eng(w);
            s2m_lock::detail::bind(&eng);
            eng.ld_blk_tick();
            chk(!w.npcs["n1"].active, "blk_restore_setup_blocks_the_npc");
            g_peer_set = false;
            w.refuse_on = 2;
            g_ms += 1000;
            eng.ld_blk_tick();
            chk(!w.npcs["n1"].active && logged("lock.blk_free why=peer_released restored=0 gone=0 failed=1 pending=1"),
                "blk_free_failed_restore_goes_to_pending");
            g_ms += 1000;
            eng.ld_blk_tick();
            chk(!w.npcs["n1"].active, "blk_pending_second_refusal_keeps_retrying");
            g_ms += 1000;
            eng.ld_blk_tick();
            chk(w.npcs["n1"].active && logged("lock.blk_retry restored=1 expired=0 pending=0"),
                "blk_pending_restore_lands_after_retries");
            g_ms += 1000;
            const size_t outs = g_out.size();
            eng.ld_blk_tick();
            chk(g_out.size() == outs, "blk_pending_is_quiet_once_restored");
        }
        {
            // A restore that never works expires, and the pending entry never feeds the aim toast.
            g_peer_set = true;
            FakeWorld w;
            w.paddr = 2000;
            w.ppos = {1000, 2000, 100};
            w.npcs["n1"] = mk_npc("n1", 0x50000, 1180);
            s2m_lock::detail::Engine eng(w);
            s2m_lock::detail::bind(&eng);
            eng.ld_blk_tick();
            g_peer_set = false;
            w.refuse_on = 100000;
            for (int i = 0; i < 59; ++i)
            {
                g_ms += 1000;
                eng.ld_blk_tick();
            }
            chk(!logged("expired=1"), "blk_pending_lives_for_its_ttl");
            chk(!s2m_lock::detail::ld_blk_aim_hit(eng, orig, toward, &w.ppos, 10.0),
                "blk_pending_never_raises_the_aim_toast");
            g_ms += 3000;
            eng.ld_blk_tick();
            chk(logged("lock.blk_retry restored=0 expired=1 pending=0"), "blk_pending_expires_after_its_ttl");
            w.refuse_on = 0;
            g_ms += 1000;
            eng.ld_blk_tick();
            chk(!w.npcs["n1"].active, "blk_expired_entry_is_no_longer_retried");
        }
        {
            // A pending restore only applies to the object that was blocked: another actor that reuses the
            // address (switched off by someone else) is left alone.
            g_peer_set = true;
            FakeWorld w;
            w.paddr = 2000;
            w.ppos = {1000, 2000, 100};
            w.npcs["n1"] = mk_npc("n1", 0x50000, 1180);
            s2m_lock::detail::Engine eng(w);
            s2m_lock::detail::bind(&eng);
            eng.ld_blk_tick();
            g_peer_set = false;
            w.refuse_on = 1;
            g_ms += 1000;
            eng.ld_blk_tick();
            chk(logged("pending=1"), "blk_reuse_setup_pending");
            FNpc other = mk_npc("n2", 0x50000, 1180);
            other.idx = 0x77;
            other.active = false;
            w.npcs.erase("n1");
            w.npcs["n2"] = other;
            w.refuse_on = 0;
            g_ms += 1000;
            eng.ld_blk_tick();
            g_ms += 1000;
            eng.ld_blk_tick();
            chk(!w.npcs["n2"].active, "blk_pending_skips_another_actor_at_the_same_address");
        }
        {
            // The weak serial is allocated lazily: a serial of 0 on either side still names the same actor, while a
            // different serial or name is another one.
            struct Case
            {
                const char *what;
                int serial0, serial1;
                uint64_t name0, name1;
                bool restored;
            };
            const Case cases[] = {
                {"blk_pending_serial_allocated_later_still_restores", 0, 1, 7, 7, true},
                {"blk_pending_serial_dropped_later_still_restores", 1, 0, 7, 7, true},
                {"blk_pending_same_serial_restores", 3, 3, 7, 7, true},
                {"blk_pending_other_serial_is_another_actor", 1, 2, 7, 7, false},
                {"blk_pending_other_name_is_another_actor", 0, 0, 7, 8, false},
            };
            for (const Case &c : cases)
            {
                g_peer_set = true;
                FakeWorld w;
                w.paddr = 2000;
                w.ppos = {1000, 2000, 100};
                w.npcs["n1"] = mk_npc("n1", 0x50000, 1180);
                w.npcs["n1"].serial = c.serial0;
                w.npcs["n1"].name = c.name0;
                s2m_lock::detail::Engine eng(w);
                s2m_lock::detail::bind(&eng);
                eng.ld_blk_tick();
                g_peer_set = false;
                w.refuse_on = 1;
                g_ms += 1000;
                eng.ld_blk_tick();
                chk(logged("pending=1"), (std::string(c.what) + "_setup").c_str());
                w.npcs["n1"].serial = c.serial1;
                w.npcs["n1"].name = c.name1;
                w.refuse_on = 0;
                for (int i = 0; i < 2; ++i)
                {
                    g_ms += 1000;
                    eng.ld_blk_tick();
                }
                chk(w.npcs["n1"].active == c.restored, c.what);
            }
        }
        {
            // The pending cap holds.
            g_peer_set = true;
            FakeWorld w;
            w.paddr = 2000;
            w.ppos = {1000, 2000, 100};
            for (int i = 0; i < 80; ++i)
            {
                std::string id = "n" + std::to_string(i);
                w.npcs[id] = mk_npc(id.c_str(), 0x60000 + (uint64_t)i * 16, 1100 + i);
            }
            s2m_lock::detail::Engine eng(w);
            s2m_lock::detail::bind(&eng);
            eng.ld_blk_tick();
            g_peer_set = false;
            w.refuse_on = 100000;
            g_out.clear();
            eng.ld_blk_tick();
            chk(logged("pending=64"), "blk_pending_is_capped");
        }
        {
            // A refused block is not recorded as blocked.
            g_peer_set = true;
            FakeWorld w;
            w.paddr = 2000;
            w.ppos = {1000, 2000, 100};
            w.npcs["n1"] = mk_npc("n1", 0x50000, 1180);
            w.refuse_off = true;
            s2m_lock::detail::Engine eng(w);
            s2m_lock::detail::bind(&eng);
            g_out.clear();
            eng.ld_blk_tick();
            chk(w.npcs["n1"].active && !logged("lock.blk_apply") &&
                    !s2m_lock::detail::ld_blk_aim_hit(eng, orig, toward, &w.ppos, 10.0),
                "blk_refused_block_is_not_recorded");
        }
        {
            // A vendor already blocked is unblocked, a vendor is never blocked, and one pass asks once.
            g_peer_set = true;
            FakeWorld w;
            w.paddr = 2000;
            w.ppos = {1000, 2000, 100};
            w.npcs["a"] = mk_npc("a", 0x70000, 1150);
            w.npcs["b"] = mk_npc("b", 0x71000, 1200);
            w.npcs["c"] = mk_npc("c", 0x72000, 1250);
            s2m_lock::detail::Engine eng(w);
            s2m_lock::detail::bind(&eng);
            eng.ld_blk_tick();
            chk(!w.npcs["a"].active && !w.npcs["b"].active && !w.npcs["c"].active, "blk_vend_setup_blocks_all");
            w.vend.insert(0x71000);
            w.npcs["b"].active = false;
            w.vend_lookups = 0;
            g_out.clear();
            g_ms += 1000;
            eng.ld_blk_tick();
            chk(w.npcs["b"].active && !w.npcs["a"].active && !w.npcs["c"].active && logged("lock.blk_vend restored=1"),
                "blk_vendor_already_blocked_is_unblocked");
            chk(w.vend_lookups == 1, "blk_vendor_set_is_resolved_once_per_pass");
            g_ms += 1000;
            eng.ld_blk_tick();
            chk(w.npcs["b"].active, "blk_vendor_is_never_blocked_again");
        }
        g_peer_set = false;
    }
    return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && (std::string(argv[1]) == "--self" || std::string(argv[1]) == "self"))
        return run_self_tests();
    if (argc < 3)
    {
        std::cerr << "usage: test_lock <data dir> <scenario> | test_lock --self\n";
        return 2;
    }
    std::string dd = argv[1];
    if (!dd.empty() && dd.back() != '\\' && dd.back() != '/')
        dd += "\\";
    g_data = std::wstring(dd.begin(), dd.end());
    PopEnv popEnv;
    s2m_pop::init(&popEnv);
    FakeWorld world;
    s2m_lock::detail::Engine eng(world);
    s2m_lock::detail::bind(&eng);
    s2m_lock::set_beds_blocked_probe([] { return g_beds_blocked; });
    std::ifstream sc(argv[2]);
    std::string line;
    s2m_lock::MqEpisode ep;
    auto step100 = [&](int n) {
        eng.vend_trade_tick();
        eng.ld_tick();
        if (n % 10 == 0)
        {
            eng.ch_use_tick();
            eng.ld_blk_tick();
            eng.lg_tick();
        }
        std::string o = eng.ld_out();
        if (o != g_last_out)
        {
            g_last_out = o;
            emit("O " + std::to_string(g_ms) + " " + (o.empty() ? "-" : o));
        }
    };
    int tickn = 0;
    while (std::getline(sc, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        auto w = words(line);
        const std::string &c = w[0];
        emit("> " + line);
        if (c == "role")
            g_host = w[1] == "host";
        else if (c == "flag")
            g_flags[w[1]] = parse_val(w[2]);
        else if (c == "time")
            g_ms = std::atoll(w[1].c_str());
        else if (c == "run")
        {
            long long end = g_ms + std::atoll(w[1].c_str());
            while (g_ms < end)
            {
                g_ms += 100;
                ++tickn;
                step100(tickn);
            }
        }
        else if (c == "peer")
        {
            if (w[1] == "-")
                g_peer_set = false;
            else
            {
                g_peer_set = true;
                g_peer = w[1];
            }
        }
        else if (c == "pawn")
        {
            world.paddr = std::strtoull(w[1].c_str(), nullptr, 10);
            world.ppos = Vec3{std::atof(w[2].c_str()), std::atof(w[3].c_str()), std::atof(w[4].c_str())};
            world.pawn_ok = true;
        }
        else if (c == "nopawn")
            world.pawn_ok = false;
        else if (c == "view")
            world.view_on = w[1] == "on";
        else if (c == "scene")
            world.scene_on = w[1] == "on" || w[1] == "1";
        else if (c == "interact")
        {
            if (w[1] == "none")
                world.has_q = false;
            else
            {
                world.has_q = true;
                world.q = Vec3{std::atof(w[1].c_str()), std::atof(w[2].c_str()), std::atof(w[3].c_str())};
            }
        }
        else if (c == "hint")
            world.hint = std::atoi(w[1].c_str());
        else if (c == "vis")
            world.vis = std::atoi(w[1].c_str());
        else if (c == "npc")
        {
            FNpc n;
            n.id = w[1];
            n.addr = std::strtoull(w[2].c_str(), nullptr, 10);
            n.x = std::atof(w[3].c_str());
            n.y = std::atof(w[4].c_str());
            n.z = std::atof(w[5].c_str());
            n.alive = w[6] == "1";
            n.active = w[7] == "1";
            n.compok = w[8] == "1";
            n.own = w[9] == "1";
            n.local = w[10] == "1";
            n.idx = world.next_idx++;
            world.npcs[n.id] = n;
        }
        else if (c == "npcset")
        {
            FNpc &n = world.npcs[w[1]];
            bool v = w[3] == "1";
            if (w[2] == "alive")
                n.alive = v;
            else if (w[2] == "active")
                n.active = v;
        }
        else if (c == "guid")
            world.npcs[w[1]].guid = std::atoll(w[2].c_str());
        else if (c == "ph")
            world.ph[w[1]] = w[2];
        else if (c == "usable")
        {
            FUse u;
            u.id = w[1];
            u.hex = w[2];
            u.x = std::atof(w[3].c_str());
            u.y = std::atof(w[4].c_str());
            u.z = std::atof(w[5].c_str());
            for (auto &p : x0::split(w[6], ',', false))
            {
                auto kv = x0::split(p, ':', true);
                u.comps.push_back({kv[0], kv[1] == "1"});
            }
            u.idx = world.next_idx++;
            world.uses[u.id] = u;
        }
        else if (c == "beds")
        {
            world.beds_total = std::atoi(w[1].c_str());
            world.beds_off = std::atoi(w[2].c_str());
        }
        else if (c == "bedprobe")
            g_beds_blocked = w[1] == "1";
        else if (c == "ledger")
        {
            std::string cur;
            x0::read_text(x0::bridge_file(L"s2_blk_ledger.txt"), cur);
            cur += w[1] + "\t" + w[2] + "\t" + w[3] + "\n";
            x0::write_text(x0::bridge_file(L"s2_blk_ledger.txt"), cur, true);
        }
        else if (c == "shot")
        {
            auto n = world.npcs[w[1]];
            emit(std::string("R shot ") + (eng.shot_deny(mk(n.idx, n.addr)) ? "1" : "0"));
        }
        else if (c == "trig")
            emit(std::string("R trig ") + (eng.trig_deny(w[1], w[2]) ? "1" : "0"));
        else if (c == "trigenter")
            eng.trig_entered(w[1], std::atof(w[2].c_str()), std::atof(w[3].c_str()), std::atof(w[4].c_str()));
        else if (c == "usedeny")
        {
            FUse &u = world.uses[w[1]];
            emit(std::string("R use ") + (eng.use_deny(mk(u.idx, 0x800000 + u.idx), w[2]) ? "1" : "0"));
        }
        else if (c == "ismain")
            emit(std::string("R ismain ") + (s2m_lock::is_main(w.size() > 1 ? w[1] : std::string()) ? "1" : "0"));
        else if (c == "mqseen")
            s2m_lock::mq_seen(w[1]);
        else if (c == "mqflag")
            emit("R mqflag " + std::to_string(s2m_lock::mq_flag(w[1] == "1", w[2] == "1", w[3] == "1", ep)));
        else if (c == "mqok")
            emit(std::string("R mqok ") + (s2m_lock::mq_ok(w[1] == "1") ? "1" : "0"));
        else if (c == "mqsid")
            emit(std::string("R mqsid ") + (s2m_lock::mq_sid(w[1]) ? "1" : "0"));
        else if (c == "mc")
        {
            g_maxc = std::atoi(w[1].c_str());
            g_nviews = std::atoi(w[2].c_str());
            g_my = std::atoi(w[3].c_str());
            g_mcnet = true;
        }
        else if (c == "vpeer")
        {
            int v = std::atoi(w[1].c_str());
            if (w[2] == "-")
                g_vlk.erase(v);
            else
                g_vlk[v] = w[2];
        }
        else if (c == "lo")
        {
            g_lo_set = w[1] != "-";
            g_lo = g_lo_set ? w[1] : std::string();
        }
        else if (c == "out")
            emit("O " + eng.ld_out() + eng.lo_out());
        else if (c == "ownerpid")
            emit("R ownerpid " + std::to_string(eng.owner_pid()));
        else if (c == "state")
        {
            bool sm = eng.mine();
            bool sp = eng.peer();
            std::string so = eng.owner();
            emit(std::string("S mine=") + (sm ? "1" : "0") + " peer=" + (sp ? "1" : "0") + " owner=" + so);
        }
        else if (c == "leaddlg")
        {
            bool a = eng.mine_dlg();
            bool b = eng.dlg_open();
            emit(std::string("R leaddlg ") + (a ? "1" : "0") + (b ? "1" : "0"));
        }
        else if (c == "ledgerdump")
        {
            std::string t;
            x0::read_text(x0::bridge_file(L"s2_blk_ledger.txt"), t);
            emit("F " + std::to_string(t.size()));
            std::istringstream is(t);
            std::string l2;
            while (std::getline(is, l2))
                emit("F| " + l2);
        }
        else
            emit("? unknown command " + c);
    }
    return 0;
}
