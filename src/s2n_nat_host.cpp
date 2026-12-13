// Host side: NPC selection and scanning, #NB snapshot production, and the host
// AI/corpse/talkable/damage state kept for each selected actor.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include "nola_seh.h"
#include "s2n_nat_internal.h"
#include "s2n_probe_logic.h"
#include "s2n_rel_core.h"
#include "s2n_client_logic.h"
#include "s2m_digest_logic.h"
#include "s2n_nat.h"

namespace s2nat_impl
{
// Read-only Burer/Poltergeist telekinesis probe state. Zero cost unless H.sel tracks a mutant
// within 60 m; the cache holds resting heights for nearby physics actors while armed.
namespace
{
struct TkEnt
{
    bool hasOrig = false;
    double ox = 0, oy = 0, oz = 0;
    bool logged = false;
};
struct TkState
{
    double at = -100;
    int n = 0;
    int armed = 0;
    bool armDumped = false;
    std::unordered_map<UObject *, TkEnt> cache;
};
TkState g_tkHost, g_tkClient;
auto tk_state(const char *role) -> TkState &
{
    return std::strcmp(role, "client") == 0 ? g_tkClient : g_tkHost;
}
} // namespace
auto tk_reset() -> void
{
    g_tkHost = TkState{};
    g_tkClient = TkState{};
}
struct MmRd
{
    int n = -1;
    uintptr_t s = 0;
    float t = 0;
};
auto mm_rd_seh(const uint8_t *node, MmRd &r) -> void
{
    __try
    {
        r.n = *reinterpret_cast<const int *>(node + 0x68);
        const uint8_t *p = *reinterpret_cast<const uint8_t *const *>(node + 0x60);
        if (r.n > 0 && p)
        {
            r.s = *reinterpret_cast<const uintptr_t *>(p + 0x70);
            r.t = *reinterpret_cast<const float *>(p + 0x44);
        }
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        r.n = -1;
    }
}
int g_hMbH[7] = {};
int g_lgNoSock = 0, g_lgHum = 0, g_lgHumHost = 0, g_lgHumDiff = 0;
double g_lgUs = 0, g_lgUsMax = 0;
int g_lgCalls = 0;
LegH g_lgHost, g_lgHostM;
int g_koWhy[6] = {}, g_koKeep = 0, g_lgOff = 0, g_lgOffH = 0;
int g_eqNow = 0, g_mEqSkip = 0, g_mLostCalm = 0, g_turnOrd = 0, g_turnFail = 0, g_yawHold = 0;
auto st_flags(UObject *a, uint64_t &f250, uint64_t &f258) -> int
{
    if (!a)
        return -1;
    __try
    {
        auto *b = reinterpret_cast<uint8_t *>(a);
        int rel = (b[0x5d] & 0x20) ? 1 : 0;
        uint8_t *p = *reinterpret_cast<uint8_t **>(b + s2n::off::kObjData);
        if (reinterpret_cast<uintptr_t>(p) >= s2n::off::kMinValidPtr)
        {
            f250 = *reinterpret_cast<uint64_t *>(p + 0x250);
            f258 = *reinterpret_cast<uint64_t *>(p + 0x258);
        }
        return rel;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
auto pelvis_name() -> FName
{
    static FName s_hips(STR("jnt_hips"), FNAME_Add);
    return s_hips;
}
auto pelvis_of(UObject *a, double &x, double &y, double &z, int8_t *hasCache) -> bool
{
    if (hasCache && *hasCache == 0)
        return false;
    UObject *m = a ? obj_at(a, STR("Mesh")) : nullptr;
    if (!m && a)
        m = prop_obj(a, STR("Mesh"));
    if (!m)
        return false;
    FName hips = pelvis_name();
    if (!hasCache || *hasCache < 0)
    {
        Call d(m, STR("DoesSocketExist"));
        d.nm(STR("InSocketName"), hips);
        bool ex = d.run() && d.rb();
        if (hasCache)
            *hasCache = ex ? 1 : 0;
        if (!ex)
            return false;
    }
    Call c(m, STR("GetSocketLocation"));
    c.nm(STR("InSocketName"), hips);
    return c.run() && c.rv(x, y, z) && !(x == 0 && y == 0);
}
// World height of the mesh root, which on a standing character sits on its feet.
auto mesh_root_z(UObject *a, double &z) -> bool
{
    UObject *m = a ? obj_at(a, STR("Mesh")) : nullptr;
    if (!m && a)
        m = prop_obj(a, STR("Mesh"));
    if (!m)
        return false;
    Call c(m, STR("K2_GetComponentLocation"));
    double x = 0, y = 0;
    return c.run() && c.rv(x, y, z) && !(x == 0 && y == 0);
}
std::unordered_map<int, s2n_cli::FeetTrack> g_feet;
// Correction (<= 0) added to a host row's feet reference, see s2n_cli::FeetTrack.
auto feet_dz(int uid) -> double
{
    auto it = g_feet.find(uid);
    return it == g_feet.end() ? 0.0 : it->second.applied;
}
auto head_name() -> FName
{
    static FName s_head(STR("jnt_head"), FNAME_Add);
    return s_head;
}
auto head_of(UObject *a, double &x, double &y, double &z) -> bool
{
    UObject *m = a ? obj_at(a, STR("Mesh")) : nullptr;
    if (!m && a)
        m = prop_obj(a, STR("Mesh"));
    if (!m)
        return false;
    FName hd = head_name();
    Call d(m, STR("DoesSocketExist"));
    d.nm(STR("InSocketName"), hd);
    if (!d.run() || !d.rb())
        return false;
    Call c(m, STR("GetSocketLocation"));
    c.nm(STR("InSocketName"), hd);
    return c.run() && c.rv(x, y, z) && !(x == 0 && y == 0);
}
auto legs_seen(UObject *a) -> bool
{
    Call c(a, STR("WasRecentlyRendered"));
    c.fl(STR("Tolerance"), 0.2f);
    return c.run() && c.rb();
}
auto legs_rel(UObject *mesh, const wchar_t *sock, double ax, double ay, double cy, double sy, double &rx, double &ry)
    -> bool
{
    Call c(mesh, STR("GetSocketLocation"));
    c.nm(STR("InSocketName"), sock);
    double x, y, z;
    if (!c.run() || !c.rv(x, y, z))
        return false;
    double dx = x - ax, dy = y - ay;
    rx = dx * cy + dy * sy;
    ry = -dx * sy + dy * cy;
    return true;
}
const wchar_t *const kLegSk[2][2] = {{STR("jnt_l_foot"), STR("jnt_r_foot")},
                                     {STR("jnt_L_F_leg_05"), STR("jnt_R_F_leg_05")}};
auto legs_step(LegSt &L, UObject *a, double now, double &ratio, int &off) -> bool
{
    if (L.t >= 0 && now - L.t < 0.1)
        return false;
    if (L.ot >= 0 && now - L.ot < 0.1)
        return false;
    auto t0 = Clock::now();
    if (C.natkinmv && !legs_seen(a))
    {
        ++off;
        L.t = -1;
        L.ot = now;
        return false;
    }
    L.ot = -1;
    UObject *mesh = prop_obj(a, STR("Mesh"));
    double x = 0, y = 0, z = 0, fx[2] = {}, fy[2] = {};
    bool ok = mesh && loc_of(a, x, y, z);
    if (ok && L.sk < 0)
    {
        L.sk = 9;
        for (int i = 0; i < 2 && L.sk == 9; ++i)
        {
            Call c(mesh, STR("DoesSocketExist"));
            c.nm(STR("InSocketName"), kLegSk[i][0]);
            if (c.run() && c.rb())
                L.sk = i;
        }
    }
    if (ok && L.sk > 1)
    {
        ok = false;
        ++g_lgNoSock;
    }
    else if (ok)
    {
        double yr = yaw_of(a) * 0.017453292519943295, cy = std::cos(yr), sy = std::sin(yr);
        ok = legs_rel(mesh, kLegSk[L.sk][0], x, y, cy, sy, fx[0], fy[0]) &&
             legs_rel(mesh, kLegSk[L.sk][1], x, y, cy, sy, fx[1], fy[1]);
        if (!ok)
            ++g_lgNoSock;
    }
    MmRd m;
    if (ok)
        if (UObject *ai = prop_obj(mesh, STR("AnimScriptInstance")))
        {
            int o = off_of(ai, STR("AnimGraphNode_MotionMatching"));
            if (o >= 0)
                mm_rd_seh(reinterpret_cast<const uint8_t *>(ai) + o, m);
        }
    double us = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
    g_lgUs += us;
    g_lgUsMax = std::max(g_lgUsMax, us);
    ++g_lgCalls;
    if (!ok)
    {
        L.t = -1;
        return false;
    }
    if (L.t >= 0 && now - L.t < 0.5)
    {
        L.body += std::hypot(x - L.bx, y - L.by);
        L.foot += 0.5 * (std::hypot(fx[0] - L.fx[0], fy[0] - L.fy[0]) + std::hypot(fx[1] - L.fx[1], fy[1] - L.fy[1]));
        if (m.n > 0 && L.mmN > 0)
            L.mmAdv += m.s != L.mmS ? now - L.t : (m.t >= L.mmT ? m.t - L.mmT : (double)m.t);
    }
    else
    {
        L.w0 = now;
        L.body = L.foot = 0;
        L.mmAdv = 0;
    }
    L.t = now;
    L.bx = x;
    L.by = y;
    L.mmN = m.n;
    L.mmS = m.s;
    L.mmT = m.t;
    for (int k = 0; k < 2; ++k)
    {
        L.fx[k] = fx[k];
        L.fy[k] = fy[k];
    }
    if (now - L.w0 < 1.0)
        return false;
    bool full = L.body >= 50;
    ratio = full ? L.foot / L.body : -1;
    L.mmRate = m.n > 0 ? L.mmAdv / (now - L.w0) : -1;
    L.w0 = now;
    L.body = L.foot = 0;
    L.mmAdv = 0;
    return full;
}
HostSt H;

auto host_r() -> double
{
    float r = 0, k = 0;
    if (!C.natrhost)
    {
        H.rSrc = 0;
        H.nr = C.natr;
    }
    else if (!cgcmc::online_radius(r, k))
    {
        H.rSrc = 2;
        H.nr = s2nmc::radius_pick(false, 0, 0, C.natr, H.lastGoodR);
    }
    else
    {
        H.rSrc = 1;
        H.rR = r;
        H.rK = k;
        H.nr = s2nmc::radius_pick(true, r, k, C.natr, H.lastGoodR);
    }
    if (H.rSrc != H.rSrcLog || std::fabs(H.nr - H.rLog) > 1)
    {
        H.rSrcLog = H.rSrc;
        H.rLog = H.nr;
        char b[240];
        if (H.rSrc == 1)
            snprintf(b, sizeof b,
                     "npc.host_radius src=alife rad_cm=%.0f alife_cm=%.0f factor=%.3f centers=host_and_clients", H.nr,
                     H.rR, H.rK);
        else
            snprintf(b, sizeof b, "npc.host_radius src=%s rad_cm=%.0f centers=clients",
                     H.rSrc == 0 ? "natr_flag_off" : "natr_alife_read_fail", H.nr);
        logl(b);
    }
    return H.nr;
}
auto host_centre(UObject *me, s2nmc::Pt &p) -> bool
{
    double z = 0;
    return C.natrhost && me && loc_of(me, p.x, p.y, z);
}
auto host_qg(UObject *o, int32_t uid, double now) -> std::string
{
    if (!C.natqg || !o)
        return std::string();
    auto &c = H.qgc[o];
    if (c.at <= 0 || c.uid != uid)
    {
        c.uid = uid;
        c.qg = qg_of(o);
    }
    c.at = now;
    if (now - H.qgcAt >= 30)
    {
        H.qgcAt = now;
        for (auto it = H.qgc.begin(); it != H.qgc.end();)
            it = now - it->second.at > 30 ? H.qgc.erase(it) : std::next(it);
    }
    return c.qg;
}
struct HPl
{
    int view = 0;
    int pid = 0;
    double x = 0, y = 0;
    UObject *pup = nullptr;
    UObject *tgt = nullptr;
};
int g_lsNone = 0;

auto host_offa(HSel &s, UObject *o, bool on) -> void
{
    if (!o)
        return;
    auto *b = reinterpret_cast<uint8_t *>(o);
    int g = off_of(o, STR("GuaranteedRelevancyUpdateTime"));
    UObject *m = s.ovMesh.get();
    if (!m)
    {
        m = prop_obj(o, STR("Mesh"));
        s.ovMesh.set(m);
    }
    int v = m ? off_of(m, STR("VisibilityBasedAnimTickOption")) : -1;
    auto *mb = reinterpret_cast<uint8_t *>(m);
    if (on && g >= 0)
    {
        float cur = rd_f_seh(b + g);
        if (s.og0 < 0)
        {
            s.og0 = cur;
            ++H.offOn;
        }
        if (cur != 0)
            wr_f_seh(b + g, 0.f);
    }
    if (on && C.offvb && v >= 0)
    {
        int cur = rd_u8_seh(mb + v);
        if (cur >= 0 && s.ov0 < 0)
            s.ov0 = cur;
        if (cur > 0)
            wr_u8_seh(mb + v, 0);
    }
    if ((!on || !C.offvb) && s.ov0 >= 0)
    {
        if (v >= 0)
            wr_u8_seh(mb + v, s.ov0);
        s.ov0 = -1;
    }
    if (!on && s.og0 >= 0)
    {
        if (g >= 0)
            wr_f_seh(b + g, s.og0);
        s.og0 = -1;
        ++H.offBack;
    }
}

auto host_name_no(UObject *a) -> std::string
{
    std::string n = w2u(a->GetName());
    size_t u = n.rfind('_');
    if (u == std::string::npos || u + 1 >= n.size())
        return "0";
    std::string t = n.substr(u + 1);
    return std::all_of(t.begin(), t.end(), [](char ch) { return ch >= '0' && ch <= '9'; }) ? t : "0";
}

auto host_phantom_mark(HSel &s, const std::string &why) -> void
{
    if (s.phantom || !s2nat::g_phantomOn)
        return;
    s.phantom = true;
    ++H.phantomN;
    if (H.phantomN <= 40 || H.phantomN % 50 == 0)
        logl("npc.phantom uid=" + std::to_string(s.uid) + " nm=" + s.nm + " sid=" + s.sid + " why=" + why +
             " n=" + std::to_string(H.phantomN));
}

// Called once when a row first appears: classes and prototypes that are
// phantoms by definition (any class, human or mutant: Faust's clones share
// Faust's class), then the clones a nearby summon cast has just made. Only that
// second step, the summon-cast window, is limited to mutants.
auto host_phantom_first(HSel &s, UObject *o, double now) -> void
{
    if (const char *why = s2nat::phantom_first_why(cls_phantom(s.ci), s.nsid))
        host_phantom_mark(s, why);
    if (s.phantom || !s.mut || H.summons.empty())
        return;
    H.summons.erase(std::remove_if(H.summons.begin(), H.summons.end(),
                                   [&](const HostSt::SummonEv &ev) { return now - ev.at > s2nat::kSummonWindowS; }),
                    H.summons.end());
    double x = 0, y = 0, z = 0;
    if (H.summons.empty() || !loc_of(o, x, y, z))
        return;
    for (const HostSt::SummonEv &ev : H.summons)
        if (s2nat::summon_clone_match(now - ev.at, std::hypot(x - ev.x, y - ev.y), ev.ci == s.ci, ev.caster == o))
        {
            host_phantom_mark(s, "summon caster=" + std::to_string(ev.casterUid));
            return;
        }
}

auto host_keep(UObject *o, int ci, bool alive, double d2, double now, std::unordered_map<UObject *, HSel> &next) -> bool
{
    auto it = H.sel.find(o);
    HSel s;
    if (it != H.sel.end() && it->second.r.get() == o)
        s = std::move(it->second);
    else
    {
        s.r.set(o);
        s.uid = guid_of(o);
        s.pid = pid_of(o);
        s.nm = host_name_no(o);
        s.hh = half_height(o);
        s.hhAt = now;
        s.hhCrouch = false;
        s.ci = ci;
        s.mut = cls_mut(ci);
        s.sid = w2u(cls_sid(ci));
        s.nsid = proto_sid_of(o);
        s.nsidAt = now;
        host_phantom_first(s, o, now);
        ws_host_reenter(s.uid);
    }
    if (!s.phantom && s.nsid.empty() && s.nsidTries < 8 && now - s.nsidAt >= 0.5)
    {
        // The prototype of a freshly summoned actor may not be written yet at
        // first sight; look again a few times before giving up.
        s.nsidAt = now;
        ++s.nsidTries;
        s.nsid = proto_sid_of(o);
        if (s2nat::summon_proto_sid(s.nsid))
            host_phantom_mark(s, "proto");
    }
    if (!alive && !s.dead)
    {
        s.dead = true;
        s.deadAt = now;
        nola::diag::note("L1|host|" + std::to_string(s.uid), "dead", now, [&] {
            return "npc.l1_host act=dead_latch uid=" + std::to_string(s.uid) + " nm=" + s.nm +
                   " alive=0 natfar=" + std::to_string(C.natfar != 0);
        });
    }
    else if (alive && s.dead)
    {
        s.dead = false;
        s.deadAt = 0;
        s.zombFake = false;
        logl("npc.host_revive uid=" + std::to_string(s.uid) + " nm=" + s.nm + " act=dead_latch_cleared");
        nola::diag::note("L1|host|" + std::to_string(s.uid), "alive_cleared", now, [&] {
            return "npc.l1_host act=dead_latch_cleared uid=" + std::to_string(s.uid) + " nm=" + s.nm;
        });
    }
    if (s2nmc::host_row_drop(C.natfar != 0, s.dead, now - s.deadAt, C.natdead))
        return false;
    s.d2 = d2;
    s.vend = H.vend.count(o) > 0;
    s.qg = host_qg(o, s.uid, now);
    host_offa(s, o, C.offanim && alive && !s.dead && !s.mut);
    next.emplace(o, std::move(s));
    return true;
}

// One UID may be carried by a native corpse and by a live actor (or by a
// freshly spawned copy). Split dead->alive UID reuse onto a deterministic
// negative synthetic UID (64->31-bit FNV1a) BEFORE deduplicating so old corpses
// remain lootable without colliding with live actors or look_cache. Same-state
// collisions still deduplicate to the nearest row.
auto dedupe_host_uid(std::unordered_map<UObject *, HSel> &sel, std::vector<UObject *> &ord) -> int
{
    std::unordered_set<int32_t> liveUids;
    for (UObject *o : ord)
    {
        auto it = sel.find(o);
        if (it != sel.end() && it->second.uid > 0 && !it->second.dead && alive_of(o))
            liveUids.insert(it->second.uid);
    }
    for (UObject *o : ord)
    {
        auto it = sel.find(o);
        if (it == sel.end() || it->second.uid <= 0)
            continue;
        const bool isLive = !it->second.dead && alive_of(o);
        if (!isLive && liveUids.count(it->second.uid) > 0)
            it->second.uid = s2n_cli::syn_uid_from_name(it->second.nm);
    }
    std::vector<s2nmc::HostRowKey> rows;
    rows.reserve(ord.size());
    for (UObject *o : ord)
    {
        auto it = sel.find(o);
        rows.push_back({it == sel.end() ? 0 : it->second.uid, it != sel.end() && !it->second.dead && alive_of(o),
                        it == sel.end() ? 1e300 : it->second.d2});
    }
    std::vector<size_t> keep = s2nmc::unique_host_rows(rows);
    if (keep.size() == ord.size())
        return 0;
    std::unordered_set<UObject *> kept;
    kept.reserve(keep.size());
    for (size_t i : keep)
        kept.insert(ord[i]);
    int dropped = 0;
    for (UObject *o : ord)
    {
        if (kept.count(o))
            continue;
        auto it = sel.find(o);
        if (it != sel.end())
        {
            host_offa(it->second, it->second.r.get(), false);
            sel.erase(it);
        }
        ++dropped;
    }
    std::vector<UObject *> n;
    n.reserve(kept.size());
    for (UObject *o : ord)
        if (kept.count(o))
            n.push_back(o);
    ord = std::move(n);
    static int s_dupLog = 0;
    if (dropped && s_dupLog < 40)
    {
        ++s_dupLog;
        logl("npc.host_dedupe dropped=" + std::to_string(dropped));
    }
    return dropped;
}

auto fd_begin(double now, UObject *me) -> void
{
    double x = 0, y = 0, z = 0;
    bool hm = me && loc_of(me, x, y, z);
    double m2 = hm && H.fdHas ? (x - H.fdX) * (x - H.fdX) + (y - H.fdY) * (y - H.fdY) : 1e18;
    H.fd.all = C.natdeadall != 0;
    H.fd.questOk = C.natfdq != 0;
    H.fd.begin(now, m2);
    H.fdHas = hm;
    H.fdX = x;
    H.fdY = y;
}

auto fd_dead_ok(UObject *o, double now, bool inR = true) -> bool
{
    if (!C.natfd)
        return false;
    auto k = reinterpret_cast<uintptr_t>(o);
    bool quest = false;
    if (!H.fd.alive.count(k))
    {
        int32_t u = guid_of(o);
        quest = !host_qg(o, u, now).empty();
    }
    if (!H.fd.dead_ok(k, now, quest, inR))
        return false;
    logl("npc.fd_host uid=" + std::to_string(guid_of(o)) + " actor=" + lf_q(w2u(o->GetName())) +
         " alive_seen=" + std::to_string(H.fd.nAlive) + " new_dead=" + std::to_string(H.fd.nNew));
    return true;
}

auto host_rebuild(double rx, double ry, double now, UObject *me, UObject *pup, UObject *tgt) -> void
{
    std::vector<UObject *> all;
    cls_all(all);
    H.nall = (int)all.size();
    fd_begin(now, me);
    struct Cand
    {
        UObject *o;
        double d2;
        bool alive;
        double rk;
        int ci;
        bool fd;
        bool inCli;
    };
    std::vector<Cand> cs;
    const double NR = host_r();
    s2nmc::Pt hc;
    const bool hcOn = host_centre(me, hc);
    std::vector<s2nmc::Pt> vc{s2nmc::Pt{rx, ry}};
    if (hcOn)
        vc.push_back(hc);
    const double R2 = NR * NR;
    const double hy = std::max(1.0, C.nathys), Rh = NR * hy, Rh2 = Rh * Rh;
    const double VR2 = (Rh + C.natvendr) * (Rh + C.natvendr);
    const double P2 = C.natparkr * C.natparkr;
    const double cliR = nat_cli_r();
    const double cliR2 = cliR > 0.0 ? cliR * cliR : 1e300;
    double mx = 0, my = 0, mz = 0;
    bool hm = C.natpark && me && loc_of(me, mx, my, mz);
    struct Near
    {
        UObject *o;
        double d2;
        bool alive;
        double dc;
    };
    std::vector<Near> nearL;
    std::vector<VPos> liveNear;
    H.nu.clear();
    H.nNu = 0;
    H.nuDue = C.natpark != 0;
    for (UObject *o : all)
    {
        if (!o || o == me || o == pup || o == tgt)
            continue;
        double x, y, z;
        if (!loc_of(o, x, y, z) || pooled(x, y))
            continue;
        double dc = (x - rx) * (x - rx) + (y - ry) * (y - ry);
        double d2 = s2nmc::near2(vc, x, y);
        bool inV = d2 <= VR2;
        bool inP = false;
        if (C.natpark)
        {
            double dh = hm ? (x - mx) * (x - mx) + (y - my) * (y - my) : 1e18;
            inP = (dc <= cliR2) && (std::min(dc, dh) <= P2);
        }
        if (!inV && !inP)
        {
            H.fd.seen(reinterpret_cast<uintptr_t>(o), false, now);
            continue;
        }
        bool alN = alive_of(o);
        H.fd.seen(reinterpret_cast<uintptr_t>(o), alN && d2 <= Rh2, now);
        if (inP && alN)
        {
            int32_t u = guid_of(o);
            if (u > 0)
            {
                std::string g = host_qg(o, u, now);
                if (!g.empty())
                    ++H.nQgNu;
                s2nmc::nu_add(H.nu, u, g);
                ++H.nNu;
            }
        }
        if (!inV)
            continue;
        if (C.natvend && alN)
            liveNear.push_back({o, x, y, z});
        if (d2 <= (H.sel.count(o) ? Rh2 : R2))
            nearL.push_back({o, d2, alN, dc});
    }
    H.vendRows = C.natvend ? vend_pick(liveNear, vc, NR, H.vend) : 0;
    if (!C.natvend)
        H.vend.clear();
    for (const Near &nr : nearL)
    {
        UObject *o = nr.o;
        double d2 = nr.d2;
        bool isV = H.vend.count(o) > 0;
        int ci = cls_of(o);
        float mh = c_float(o, STR("GetMaxHP"), 0.f);
        if (mh <= 0 || (mh >= cls_cut(ci) && !isV))
            continue;
        bool al = nr.alive;
        auto it = H.sel.find(o);
        bool listed = it != H.sel.end() && it->second.r.get();
        bool fdr = C.natfd && listed && it->second.fd;
        if (!al && !listed)
        {
            if (!fd_dead_ok(o, now))
                continue;
            fdr = true;
        }
        cs.push_back({o, d2, al, it != H.sel.end() ? d2 / (hy * hy) : d2, ci, fdr, nr.dc <= cliR2});
    }
    H.fd.end(now);
    std::sort(cs.begin(), cs.end(), [](const Cand &a, const Cand &b) { return a.rk < b.rk; });
    std::unordered_map<UObject *, HSel> next;
    std::vector<UObject *> ord;
    std::unordered_set<UObject *> cliSet;
    int cliCapped = 0, hostCapped = 0;
    for (const auto &c : cs)
    {
        if (!c.inCli)
            continue;
        if (!c.fd && cliCapped >= C.natmax)
            continue;
        if (!host_keep(c.o, c.ci, c.alive, c.d2, now, next))
            continue;
        ord.push_back(c.o);
        cliSet.insert(c.o);
        if (c.fd)
            next[c.o].fd = true;
        else
            ++cliCapped;
    }
    if (hcOn)
    {
        for (const auto &c : cs)
        {
            if (c.inCli)
                continue;
            if (!c.fd && hostCapped >= C.natmax)
                continue;
            if (!host_keep(c.o, c.ci, c.alive, c.d2, now, next))
                continue;
            ord.push_back(c.o);
            if (c.fd)
                next[c.o].fd = true;
            else
                ++hostCapped;
        }
    }
    for (auto &[o, s] : H.sel)
        if (!next.count(o))
        {
            H.fd.left(reinterpret_cast<uintptr_t>(o),
                      s2nmc::host_row_drop(C.natfar != 0, s.dead, now - s.deadAt, C.natdead));
            host_offa(s, s.r.get(), false);
        }
    dedupe_host_uid(next, ord);
    H.sel = std::move(next);
    H.order = std::move(ord);
    H.ordV[0].clear();
    for (UObject *o : H.order)
        if (cliSet.count(o))
            H.ordV[0].push_back(o);
    H.byUid.clear();
    H.byUid.reserve(H.sel.size());
    H.nMut = 0;
    for (auto &[o, s] : H.sel)
    {
        if (s.uid)
            H.byUid[s.uid] = o;
        H.nMut += s.mut;
    }
}

auto host_rebuild_mc(const std::vector<HPl> &pl, double now, UObject *me) -> void
{
    std::vector<UObject *> all;
    cls_all(all);
    H.nall = (int)all.size();
    fd_begin(now, me);
    std::unordered_set<UObject *> ex{me};
    for (const HPl &p : pl)
    {
        ex.insert(p.pup);
        ex.insert(p.tgt);
    }
    ex.erase(nullptr);
    std::vector<s2nmc::Pt> cs;
    for (const HPl &p : pl)
        cs.push_back({p.x, p.y});
    const double NR = host_r();
    s2nmc::Pt hc;
    const bool hcOn = host_centre(me, hc);
    std::vector<s2nmc::Pt> csA = cs;
    if (hcOn)
        csA.push_back(hc);
    const double hy = std::max(1.0, C.nathys), Rh = NR * hy, Rh2 = Rh * Rh, VR2 = (Rh + C.natvendr) * (Rh + C.natvendr);
    const double P2 = C.natparkr * C.natparkr, R2 = NR * NR;
    const double cliR = nat_cli_r();
    const double cliR2 = cliR > 0.0 ? cliR * cliR : 1e300;
    double mx = 0, my = 0, mz = 0;
    bool hm = C.natpark && me && loc_of(me, mx, my, mz);
    struct Near
    {
        UObject *o;
        double x, y;
        bool alive;
    };
    std::vector<Near> nearL;
    std::vector<VPos> liveNear;
    H.nu.clear();
    H.nNu = 0;
    H.nuDue = false;
    for (int v = 0; v < s2nmc::kViews; ++v)
    {
        H.nuV[v].clear();
        H.nuDueV[v] = false;
    }
    for (UObject *o : all)
    {
        if (!o || ex.count(o))
            continue;
        double x, y, z;
        if (!loc_of(o, x, y, z) || pooled(x, y))
            continue;
        double d2 = s2nmc::near2(csA, x, y);
        bool parkTest = C.natpark != 0;
        if (d2 > VR2 && !parkTest)
        {
            H.fd.seen(reinterpret_cast<uintptr_t>(o), false, now);
            continue;
        }
        bool al = alive_of(o);
        H.fd.seen(reinterpret_cast<uintptr_t>(o), al && d2 <= Rh2, now);
        if (parkTest && al)
        {
            double dh = hm ? (x - mx) * (x - mx) + (y - my) * (y - my) : 1e18;
            int32_t u = 0;
            std::string g;
            bool any = false;
            for (const HPl &p : pl)
            {
                double dc = (x - p.x) * (x - p.x) + (y - p.y) * (y - p.y);
                if (dc > cliR2 || std::min(dc, dh) > P2)
                    continue;
                if (!any)
                {
                    u = guid_of(o);
                    any = true;
                    if (u > 0)
                        g = host_qg(o, u, now);
                }
                if (u <= 0)
                    break;
                s2nmc::nu_add(H.nuV[p.view], u, g);
            }
            if (any && u > 0)
            {
                ++H.nNu;
                if (!g.empty())
                    ++H.nQgNu;
            }
        }
        if (d2 > VR2)
            continue;
        if (C.natvend && al)
            liveNear.push_back({o, x, y, z});
        if (d2 <= Rh2)
            nearL.push_back({o, x, y, al});
    }
    H.vendRows = C.natvend ? vend_pick(liveNear, csA, NR, H.vend) : 0;
    if (!C.natvend)
        H.vend.clear();
    std::vector<s2nmc::Item> items;
    std::unordered_map<uintptr_t, std::pair<int, bool>> meta;
    std::unordered_set<uintptr_t> fdk;
    for (const Near &nr : nearL)
    {
        UObject *o = nr.o;
        bool isV = H.vend.count(o) > 0;
        int ci = cls_of(o);
        float mh = c_float(o, STR("GetMaxHP"), 0.f);
        if (mh <= 0 || (mh >= cls_cut(ci) && !isV))
            continue;
        bool al = nr.alive;
        auto it = H.sel.find(o);
        bool listed = it != H.sel.end() && it->second.r.get();
        bool fdr = C.natfd && listed && it->second.fd;
        if (!al && !listed)
        {
            if (!fd_dead_ok(o, now, s2nmc::near2(csA, nr.x, nr.y) <= R2))
                continue;
            fdr = true;
        }
        if (fdr)
            fdk.insert(reinterpret_cast<uintptr_t>(o));
        items.push_back({reinterpret_cast<uintptr_t>(o), nr.x, nr.y});
        meta[reinterpret_cast<uintptr_t>(o)] = {ci, al};
    }
    H.fd.end(now);
    std::vector<std::unordered_set<uintptr_t>> prev;
    for (const HPl &p : pl)
        prev.push_back(H.perPrev[p.view]);
    auto drop = [&](uintptr_t k) {
        auto it = H.sel.find(reinterpret_cast<UObject *>(k));
        return it != H.sel.end() && it->second.r.get() == reinterpret_cast<UObject *>(k) &&
               s2nmc::host_row_drop(C.natfar != 0, it->second.dead, now - it->second.deadAt, C.natdead);
    };
    s2nmc::Pick pk = s2nmc::pick(cs, items, NR, C.nathys, C.natmax, prev, drop, &fdk, hcOn ? &hc : nullptr, cliR);
    std::unordered_map<UObject *, HSel> next;
    std::vector<UObject *> ord;
    for (size_t i = 0; i < pk.all.size(); ++i)
    {
        UObject *o = reinterpret_cast<UObject *>(pk.all[i]);
        const auto &m = meta[pk.all[i]];
        if (!host_keep(o, m.first, m.second, pk.d2[i], now, next))
            continue;
        if (fdk.count(pk.all[i]))
            next[o].fd = true;
        int at = pk.own[i];
        next[o].own = at >= 0 && at < (int)pl.size() ? pl[(size_t)at].view : -1;
        ord.push_back(o);
    }
    for (auto &[o, s] : H.sel)
        if (!next.count(o))
        {
            H.fd.left(reinterpret_cast<uintptr_t>(o),
                      s2nmc::host_row_drop(C.natfar != 0, s.dead, now - s.deadAt, C.natdead));
            host_offa(s, s.r.get(), false);
        }
    dedupe_host_uid(next, ord);
    H.sel = std::move(next);
    H.order = std::move(ord);
    H.byUid.clear();
    H.byUid.reserve(H.sel.size());
    for (int v = 0; v < s2nmc::kViews; ++v)
    {
        H.ordV[v].clear();
        H.perPrev[v].clear();
    }
    for (size_t c = 0; c < pl.size(); ++c)
    {
        int v = pl[c].view;
        for (uintptr_t k : pk.per[c])
        {
            auto it = H.sel.find(reinterpret_cast<UObject *>(k));
            if (it == H.sel.end())
                continue;
            H.ordV[v].push_back(reinterpret_cast<UObject *>(k));
            H.perPrev[v].insert(k);
            if (!prev[c].count(k))
            {
                it->second.lookSentV[v] = 0;
                ws_host_reenter(it->second.uid);
            }
        }
        H.nuDueV[v] = C.natpark != 0;
    }
    H.nUnion = (int)H.order.size();
    H.nMut = 0;
    for (auto &[o, s] : H.sel)
    {
        if (s.uid)
            H.byUid[s.uid] = o;
        H.nMut += s.mut;
    }
}

int g_moHost = 0, g_moPlay = 0, g_moSync = 0, g_moStop = 0, g_moAll = 0, g_mSync = 0;
auto host_mon_nx(UObject *ai, UObject *m, float &rate, std::string &nx) -> void
{
    int32_t v[32];
    int n = 0;
    if (uint8_t *in = mont_inst(ai, m))
        n = mont_nx_raw(in, rate, v, 32);
    for (int i = 0; i < n; ++i)
    {
        if (i)
            nx += '.';
        nx += std::to_string(v[i]);
    }
}
auto host_mon(HSel::HMon &hm, UObject *ai, double now, bool ovl = false) -> int
{
    UObject *m = mont_cur(ai);
    UObject *om = nullptr;
    if (ovl && C.natmovl && m)
    {
        UObject *act[8];
        int na = mont_active(ai, act, 8);
        for (int i = 0; i < na; ++i)
            if (act[i] != m)
            {
                om = act[i];
                break;
            }
    }
    if (!m)
    {
        hm.m = nullptr;
        hm.om = nullptr;
        hm.opath.clear();
        hm.loopHold = false;
        return 0;
    }
    float pos = mont_pos(ai, m), opos = om ? mont_pos(ai, om) : 0.f;
    float rate = 1.f, orate = 1.f;
    std::string nx, onx;
    bool sec = false;
    if (C.natmsec)
    {
        host_mon_nx(ai, m, rate, nx);
        sec = m == hm.m && (std::fabs(rate - hm.rate) > 0.01f || nx != hm.nx);
        if (om)
        {
            host_mon_nx(ai, om, orate, onx);
            if (om == hm.om && (std::fabs(orate - hm.orate) > 0.01f || onx != hm.onx))
                sec = true;
        }
    }
    if (om != hm.om || (om && opos + 0.05f < hm.opos))
        sec = true;
    const float seqLen = C.natmshort ? mont_seq_len(m) : -1.f;
    const s2n_vis::ShortMontStep step =
        s2n_vis::host_mont_step(C.natmshort != 0, m == hm.m, hm.pos, pos, sec, seqLen, hm.loopHold, now, hm.at);
    hm.loopHold = step.loopHold;
    if (step.bumpSeq)
    {
        if (++hm.seq > 999999)
            hm.seq = 1;
        std::string p = w2u(m->GetPathName());
        hm.path = p.rfind("/Game/", 0) == 0 ? pack_path(p) : std::string();
        hm.at = now;
        ++H.monts;
        if (hm.path.empty())
            ++H.montDyn;
        hm.opath.clear();
        if (om)
        {
            std::string q = w2u(om->GetPathName());
            if (q.rfind("/Game/", 0) == 0)
            {
                hm.opath = pack_path(q);
                ++g_moHost;
            }
        }
    }
    hm.m = m;
    hm.pos = pos;
    hm.om = om;
    hm.opos = opos;
    if (C.natmsec)
    {
        hm.rate = rate;
        hm.nx = nx;
        hm.orate = orate;
        hm.onx = onx;
    }
    return hm.seq;
}

const char *g_bState = "not_installed";
uint8_t *g_bE87 = nullptr;
uint8_t *g_bTime = nullptr;
int g_bhShots = 0, g_bhSel = 0, g_bhOff = 0, g_bhRead = 0, g_bhSent = 0;
int g_bRx = 0, g_bNew = 0, g_bLost = 0, g_bNoEnt = 0, g_bFire = 0, g_bNoCopy = 0, g_bNoComp = 0, g_bStale = 0,
    g_bExc = 0, g_bOffT = 0;
volatile LONG g_bProj = 0, g_bImp = 0, g_bBlk = 0, g_bPt = 0;
double g_bAgeSum = 0, g_bAgeMax = 0, g_bUs = 0, g_bUsMax = 0;
int g_bFr = 0;
auto host_bullets(HSel &s, int64_t wnow, std::string &bb) -> void;
int g_hMb[7] = {};
auto weak_get_seh(const uint8_t *w) -> UObject *;
auto inv_comp(UObject *a) -> uint8_t *
{
    int o = a ? off_of(a, STR("InvisibilityComponent")) : -1;
    return o >= 0 ? reinterpret_cast<uint8_t *>(weak_get_seh(reinterpret_cast<const uint8_t *>(a) + o)) : nullptr;
}
int g_hmMon = 0, g_hmSent = 0, g_hmDyn = 0, g_hmInv[3] = {}, g_hmLog = 0, g_hmCur = 0, g_hmRe = 0, g_abLog = 0,
    g_eqHeldLog = 0;
int g_abTx = 0, g_abTxLog = 0, g_abTxRate = 0, g_abTxSkip = 0, g_abTxDmgSkip = 0;
// The remote player whose stand-in the caster is aimed at (its AI focus).
auto host_focus_peer(UObject *o, UObject *me, const std::vector<HPl> *pl, UObject *pup, UObject *tgt, int &view,
                     int &pid) -> bool
{
    UObject *f = focus_of(o);
    if (!f || f == me)
        return false;
    if (!pl)
    {
        view = 0;
        pid = -1;
        return f == pup || f == tgt;
    }
    for (const HPl &p : *pl)
        if (f == p.pup || f == p.tgt)
        {
            view = p.view;
            pid = p.pid;
            return true;
        }
    return false;
}
// A montage start that maps to an ability with a cast-time effect, aimed at a
// remote player's stand-in: queue one "NA" cast for that peer. The joiner
// applies the effects from the same table.
auto host_ability_tx(HSel &s, UObject *o, double now, UObject *me, const std::vector<HPl> *pl, UObject *pup,
                     UObject *tgt) -> void
{
    const std::string &path = s.mon[0].path;
    const int mask = s2nat::g_abilMask;
    if (mask == 0 || path.empty())
        return;
    const s2n_abil::Resolved r = s2n_abil::resolve(s2n_abil::table(), path, mask);
    // Only a cast aimed at a joiner is counted or sent.
    if (r.why != s2n_abil::Why::ok && r.why != s2n_abil::Why::damage_only)
    {
        if (r.why != s2n_abil::Why::no_montage)
            ++g_abTxSkip;
        return;
    }
    int view = 0, pid = -1;
    double x = 0, y = 0, z = 0;
    const bool aimed = host_focus_peer(o, me, pl, pup, tgt, view, pid);
    if (aimed && r.dmgSkipped > 0)
        ++g_abTxDmgSkip;
    if (s2n_abil::host_gate(mask != 0, r, aimed) != s2n_abil::Why::ok || view < 0 || view >= s2nmc::kViews ||
        !loc_of(o, x, y, z))
        return;
    if (!H.abRate.allow(s.uid, path, now, r.gapS))
    {
        ++g_abTxRate;
        return;
    }
    if (!H.abOut[view].push(now, s.uid, path, x, y, z))
        return;
    ++g_abTx;
    if (g_abTxLog < 200 || g_abTx % 25 == 0)
    {
        ++g_abTxLog;
        char b[360];
        snprintf(
            b, sizeof b,
            "npc.ability_tx uid=%d nm=%s ab=%s cand=%zu fx=%zu dmg_skip=%zu gap_s=%.0f tgt=peer view=%d pid=%d n=%d",
            s.uid, s.nm.c_str(), r.ab.c_str(), r.cand, r.fx.size(), r.dmgSkipped, r.gapS, view, pid, g_abTx);
        logl(b);
    }
}
// One line per mutant montage start: what it is, who it is aimed at (the AI's
// focused enemy), and how far that is. Rate limited per mutant and in total.
auto host_ability_log(HSel &s, UObject *o, double now, UObject *me, const std::vector<HPl> *pl, UObject *pup,
                      UObject *tgt) -> void
{
    s.abNew = false;
    const char *kind = s2nat::ability_kind(s.mon[0].path);
    if (!C.natlog || (g_abLog >= 400 && g_abLog % 25 != 0) || now - s.abLogAt < s2nat::kAbilityLogGapS ||
        !std::strcmp(kind, "idle"))
        return;
    s.abLogAt = now;
    ++g_abLog;
    const char *who = "none";
    int pid = -1;
    double d = -1;
    if (UObject *f = focus_of(o))
    {
        who = "other";
        if (f == me)
        {
            who = "host";
            pid = 0;
        }
        else if (!pl)
        {
            if (f == pup || f == tgt)
                who = "puppet";
        }
        else
            for (const HPl &p : *pl)
                if (f == p.pup || f == p.tgt)
                {
                    who = "puppet";
                    pid = p.pid;
                    break;
                }
        double ax = 0, ay = 0, az = 0, fx = 0, fy = 0, fz = 0;
        if (loc_of(o, ax, ay, az) && loc_of(f, fx, fy, fz))
            d = std::hypot(fx - ax, fy - ay);
    }
    char b[420];
    snprintf(b, sizeof b, "npc.ability uid=%d nm=%s sid=%s kind=%s seq=%d target=%s pid=%d dist_cm=%.0f path=%s n=%d",
             s.uid, s.nm.c_str(), s.sid.c_str(), kind, s.mon[0].seq, who, pid, d, lf_q(s.mon[0].path).c_str(), g_abLog);
    logl(b);
}
auto host_mab(HSel &s, UObject *o, double now, uint32_t &fl, int &bs, std::string &mm, std::string &mre,
              bool emit_ascii = true) -> void
{
    int inv = -1;
    s.abMont = false;
    if (C.natmab & 2)
    {
        bool has =
            s.ci >= 0 && s.ci < (int)g_cls.size() ? g_cls[s.ci].invis : off_of(o, STR("InvisibilityComponent")) >= 0;
        if (has)
        {
            uint8_t *ic = inv_comp(o);
            float t = ic ? rd_f_seh(ic + 0xac) : -1.f;
            if (ic && s2nmab::inv_valid(t))
                inv = s2nmab::inv_state(t);
            ++g_hmInv[inv + 1];
            if (inv >= 0)
            {
                uint32_t cb = s2nmab::cur_bits(C.natcloak, rd_f_seh(ic + 0xa8));
                fl |= cb;
                if (cb)
                    ++g_hmCur;
            }
        }
    }
    fl |= s2nmab::host_bits(C.natmab, true, true, inv);
    if (!(C.natmab & 1))
        return;
    HSel::HMon &hm = s.mon[0];
    int sq0 = hm.seq;
    const void *mont0 = hm.m;
    UObject *mMesh = obj_at(o, STR("Mesh"));
    if (!mMesh)
        mMesh = prop_obj(o, STR("Mesh"));
    bs = host_mon(hm, anim_fast(mMesh), now);
    s.abMont = bs != 0 && s2n_abil::montage_started(mont0, hm.m);
    // A clone playing the summon montage itself opens no window: only a real caster makes clones.
    if (bs != 0 && bs != sq0 && !s.phantom && s2nat::summon_montage(hm.path))
    {
        double sx = 0, sy = 0, sz = 0;
        if (loc_of(o, sx, sy, sz))
        {
            if (H.summons.size() >= 16)
                H.summons.erase(H.summons.begin());
            H.summons.push_back({now, sx, sy, s.ci, o, s.uid});
            if (C.natlog && g_hmLog < 40)
                logl("npc.summon_cast uid=" + std::to_string(s.uid) + " nm=" + s.nm + " sid=" + s.sid +
                     " path=" + lf_q(hm.path));
        }
    }
    if (bs != 0 && bs != sq0)
    {
        s.abNew = true;
        ++g_hmMon;
        if (hm.path.empty())
            ++g_hmDyn;
        if (C.natlog && g_hmLog < 40)
        {
            ++g_hmLog;
            logl("npc.mab_host uid=" + std::to_string(s.uid) + " sid=" + s.sid + " seq=" + std::to_string(bs) +
                 " path=" + (hm.path.empty() ? std::string("dynamic_unsent") : lf_q(hm.path)));
        }
    }
    if (bs == 0 || hm.path.empty())
        return;
    bool fresh = now - hm.at <= C.natmwin;
    if (!fresh && !C.natmre)
        return;
    if (!emit_ascii)
        return;
    std::string &dst = fresh ? mm : mre;
    char mb[48];
    snprintf(mb, sizeof mb, "m%d,b,%d,%d,", s.uid, hm.seq, (int)std::lround(hm.pos * 1000));
    if (!dst.empty())
        dst += ";";
    dst += mb;
    if (C.natmsec)
    {
        char rb[16];
        snprintf(rb, sizeof rb, "r%d,", (int)std::lround(hm.rate * 1000));
        dst += rb;
        if (!hm.nx.empty())
        {
            dst += 'x';
            dst += hm.nx;
            dst += ',';
        }
    }
    dst += hm.path;
    if (fresh)
        ++g_hmSent;
    else
        ++g_hmRe;
}
int g_cpOn = 0, g_cpHp = 0;
int g_prHostLog = 0, g_prLog = 0, g_prFail = 0, g_prCut = 0, g_prCutFail = 0, g_prEv = 0;
auto props_of(UObject *a, std::vector<UObject *> &out) -> int
{
    out.clear();
    if (!a)
        return 0;
    UObject *mesh = prop_obj(a, STR("Mesh"));
    if (!mesh)
        mesh = obj_at(a, STR("Mesh"));
    if (!mesh)
        mesh = prop_obj(a, STR("RootComponent"));
    if (!mesh)
        return 0;
    std::vector<UObject *> raw;
    Call c(mesh, STR("GetChildrenComponents"));
    c.bl(STR("bIncludeAllDescendants"), false);
    if (!c.run())
    {
        ++g_prFail;
        return 0;
    }
    c.rarr(raw, STR("Children"));
    for (UObject *x : raw)
    {
        if (!x || x == a || x == mesh)
            continue;
        if (std::find(out.begin(), out.end(), x) != out.end())
            continue;
        Call ks(x, STR("GetAttachSocketName"));
        if (!ks.run())
            continue;
        const std::string sock = w2u(ks.rname().ToString());
        if (s2n_vis::is_item_socket(sock))
            out.push_back(x);
    }
    return (int)out.size();
}
int g_visHostN = 0, g_visN = 0;
struct BinSampleTarget
{
    s2r::bin::NpcSnapshot *snap = nullptr;
    uint8_t view_mask = 0xFFu;
    int64_t wnow = 0;
    bool want_look = false;
    std::vector<s2r::bin::MontageRec> *mre_out = nullptr;
};
auto parse_nx_i8(const std::string &nx_str) -> std::vector<int8_t>
{
    std::vector<int8_t> out;
    size_t q = 0;
    while (q < nx_str.size() && out.size() < 32)
    {
        size_t dt = nx_str.find('.', q);
        if (dt == std::string::npos)
            dt = nx_str.size();
        int v = std::atoi(nx_str.substr(q, dt - q).c_str());
        out.push_back(static_cast<int8_t>(std::clamp(v, -128, 127)));
        q = dt + 1;
    }
    return out;
}
auto push_mon_bin(int32_t uid, uint8_t kind, const HSel::HMon &hm, bool fresh, bool has_rate,
                  std::vector<s2r::bin::MontageRec> &dst) -> void
{
    s2r::bin::MontageRec mr;
    mr.uid = uid;
    mr.kind = kind;
    mr.seq = hm.seq;
    mr.pos_ms = static_cast<int32_t>(std::lround(hm.pos * 1000.0f));
    mr.has_rate = has_rate;
    mr.rate_milli = has_rate ? s2r::bin::clamp_i16(static_cast<int32_t>(std::lround(hm.rate * 1000.0f))) : 0;
    mr.is_retransmit = !fresh;
    mr.loop_hold = hm.loopHold;
    mr.path = hm.path;
    if (has_rate && !hm.nx.empty())
        mr.nx = parse_nx_i8(hm.nx);
    dst.push_back(std::move(mr));
    if (kind == 0 && !hm.opath.empty())
    {
        s2r::bin::MontageRec omr;
        omr.uid = uid;
        omr.kind = 2;
        omr.seq = hm.seq;
        omr.pos_ms = static_cast<int32_t>(std::lround(hm.opos * 1000.0f));
        omr.has_rate = has_rate;
        omr.rate_milli = has_rate ? s2r::bin::clamp_i16(static_cast<int32_t>(std::lround(hm.orate * 1000.0f))) : 0;
        omr.is_retransmit = !fresh;
        omr.path = hm.opath;
        if (has_rate && !hm.onx.empty())
            omr.nx = parse_nx_i8(hm.onx);
        dst.push_back(std::move(omr));
    }
}
// Diagnostic: the relation between the host player and a host NPC as the
// crosshair check reads it, logged when it or the zombie bit changes. Nothing
// is written.
struct HostRelProbe
{
    double at = -100;
    int val = 0, lvl = -2, zomb = -1;
};
std::unordered_map<int32_t, HostRelProbe> g_hostRel;
int g_hostRelLog = 0;
auto host_rel_probe(int32_t uid, const std::string &nm, UObject *o, UObject *me, bool zombie, bool threat, double now)
    -> void
{
    if (!C.natlog || !me || !o || uid == 0 || s2nprobe::exhausted(g_hostRelLog, 120))
        return;
    if (s2nprobe::map_full(g_hostRel.size(), 512))
        g_hostRel.clear();
    HostRelProbe &p = g_hostRel[uid];
    if (now - p.at < 2.0)
        return;
    p.at = now;
    static UObject *meSeen = nullptr;
    static int32_t meGuid = 0;
    if (me != meSeen)
    {
        meSeen = me;
        meGuid = guid_of(me);
    }
    int32_t v = 0;
    int lvl = -1;
    const int rc = s2rel::get(static_cast<uint32_t>(meGuid), static_cast<uint32_t>(uid), v, lvl);
    if (rc != 0)
    {
        v = 0;
        lvl = -1;
    }
    const int z = zombie ? 1 : 0;
    if (p.lvl == lvl && p.val == v && p.zomb == z)
        return;
    const bool first = p.lvl == -2;
    p.val = v;
    p.lvl = lvl;
    p.zomb = z;
    if (g_hostRelLog >= 120)
        return;
    ++g_hostRelLog;
    char b[260];
    snprintf(b, sizeof b, "npc.rel_host uid=%d nm=%s rel=%d lvl=%d rc=%d zomb=%d threat=%d why=%s", uid, nm.c_str(), v,
             lvl, rc, z, threat ? 1 : 0, first ? "first" : "change");
    logl(b);
}
auto host_sample_npc(HSel &s, double now, UObject *me, const std::vector<HPl> *pl, UObject *pup, UObject *tgt,
                     s2nmc::Chunk *ascii_out, BinSampleTarget *bin_out) -> void
{
    std::string dummy_mm, dummy_mre;
    std::string &mm = ascii_out ? ascii_out->mm : dummy_mm;
    std::string &mre = ascii_out ? ascii_out->mre : dummy_mre;
    if (ascii_out)
    {
        ascii_out->uid = s.uid;
        ascii_out->fixed = s.fixed && !C.natfixlook;
        ascii_out->look = &s.look;
    }
    {
        UObject *o = s.r.get();
        if (!o)
            return;
        double x, y, z;
        if (!loc_of(o, x, y, z))
        {
            if (ascii_out)
                ascii_out->noData = true;
            if (bin_out && bin_out->snap && s.uid != 0)
                bin_out->snap->lost_uids.push_back(s.uid);
            return;
        }
        if (pooled(x, y))
            return;
        double yaw = yaw_of(o);
        double vx = 0, vy = 0, vz = 0;
        static FastFn ffVel;
        ffVel.call_vec(o, STR("GetVelocity"), vx, vy, vz);
        if (s.pt >= 0 && now - s.pt >= 0.03 && now - s.pt <= 1.0 && vx * vx + vy * vy < 25)
        {
            vx = (x - s.px) / (now - s.pt);
            vy = (y - s.py) / (now - s.pt);
        }
        s.px = x;
        s.py = y;
        s.pt = now;
        const bool aliveNow = alive_of(o);
        if (!aliveNow && !s.dead)
        {
            s.dead = true;
            s.deadAt = now;
            nola::diag::note("L1|host|" + std::to_string(s.uid), "dead", now, [&] {
                return "npc.l1_host act=dead_latch where=host_chunk uid=" + std::to_string(s.uid) + " nm=" + s.nm +
                       " alive=0";
            });
        }
        else if (aliveNow && s.dead)
        {
            s.dead = false;
            s.deadAt = 0;
            s.zombFake = false;
            logl("npc.host_revive uid=" + std::to_string(s.uid) + " nm=" + s.nm +
                 " where=host_chunk act=dead_latch_cleared");
            nola::diag::note("L1|host|" + std::to_string(s.uid), "alive_cleared", now, [&] {
                return "npc.l1_host act=dead_latch_cleared where=host_chunk uid=" + std::to_string(s.uid) +
                       " nm=" + s.nm;
            });
        }
        const bool al = aliveNow;
        uint32_t fl = 0;
        static FastProp fpHidden;
        bool hd = fpHidden.bl(o, STR("bHidden"), false);
        if (hd)
            fl |= kHostHid;
        if (hd != s.hid)
        {
            s.hid = hd;
            ++g_visHostN;
            if (C.natlog && (g_visHostN <= 40 || g_visHostN % 50 == 0))
                logl("npc.vis_host uid=" + std::to_string(s.uid) + " nm=" + s.nm + " hidden=" + (hd ? "1" : "0") +
                     " n=" + std::to_string(g_visHostN));
        }
        UObject *foc = nullptr;
        static FastFn ffMovBeh, ffCrouch, ffAim, ffShoot, ffThreat;
        if (al && s.mut)
        {
            fl |= 1;
            if (std::sqrt(vx * vx + vy * vy) > C.natrun)
                fl |= 128;
            if (C.natgait)
            {
                int mb = ffMovBeh.call_u8(o, STR("GetMovementBehaviour"), -1);
                ++g_hMb[std::clamp(mb + 1, 0, 6)];
                if (mb >= 0 && mb <= 5)
                    fl |= (1u << 19) | ((uint32_t)mb << 16);
            }
        }
        else if (al)
        {
            fl |= 1;
            if (ffCrouch.call_bool(o, STR("IsCrouching"), false))
                fl |= 2;
            if (ffAim.call_bool(o, STR("IsAiming"), false))
                fl |= 4;
            if (ffShoot.call_bool(o, STR("IsShooting"), false))
                fl |= 8;
            if (ffThreat.call_bool(o, STR("IsInThreat"), false))
                fl |= 16;
            foc = focus_of(o);
            if (UObject *f = foc)
            {
                if (f == me)
                    fl |= 32;
                else if (!pl)
                {
                    if (f == pup || f == tgt)
                        fl |= 64;
                }
                else
                    for (const HPl &p : *pl)
                        if (f == p.pup || f == p.tgt)
                        {
                            fl |= 64u | ((uint32_t)(p.pid & 7) << 11);
                            break;
                        }
            }
            if (std::sqrt(vx * vx + vy * vy) > C.natrun)
                fl |= 128;
            if (C.natmbh)
            {
                int mb = ffMovBeh.call_u8(o, STR("GetMovementBehaviour"), -1);
                if (vx * vx + vy * vy > 2500)
                    ++g_hMbH[std::clamp(mb + 1, 0, 6)];
                if (mb >= 0 && mb <= 5)
                    fl |= (1u << 19) | ((uint32_t)mb << 16);
            }
        }
        else
        {
            vx = vy = 0;
        }
        if (C.natlegs && al && vx * vx + vy * vy > 2500)
        {
            double lr = 0;
            if (legs_step(s.lg, o, now, lr, g_lgOffH))
            {
                g_lgHost.add(lr);
                if (s.lg.sk == 1)
                    g_lgHostM.add(lr);
            }
        }
        else
            s.lg.t = -1;
        static FastFn ffHp, ffMaxHp;
        float hp = ffHp.call_float(o, STR("GetHP"), 0.f);
        if (s.maxHp <= 0.f || now - s.maxHpAt >= 3.0)
        {
            s.maxHp = ffMaxHp.call_float(o, STR("GetMaxHP"), 1.f);
            s.maxHpAt = now;
        }
        float mh = s.maxHp > 0.f ? s.maxHp : 1.f;
        int hpp = s2nmc::hp_wire(hp, mh, g_cpHp == 1);
        bool zFakeNow = false;
        if (s.phantom)
            fl |= s2nat::kHostPhantom;
        if (s.mut)
        {
            fl |= 1024;
            ++H.nMutSent;
        }
        else if (is_zombie_seh(o))
        {
            fl |= kHostZombie;
            if (!al && s.deadAt > 0 && (now - s.deadAt) < 6.5 && !has_active_interaction(o))
            {
                fl |= kHostZombFake;
                zFakeNow = true;
            }
        }
        if (al && !s.mut)
            host_rel_probe(s.uid, s.nm, o, me, (fl & kHostZombie) != 0, (fl & 16) != 0, now);
        if (zFakeNow && !s.zombFake)
        {
            char zb[220];
            snprintf(zb, sizeof zb, "npc.host_zomb_fake uid=%d nm=%s dead_age=%.2f", s.uid, s.nm.c_str(),
                     now - s.deadAt);
            logl(zb);
        }
        s.zombFake = zFakeNow;
        bool wchg = false;
        UObject *wpnComp = nullptr;
        if (!s.mut)
        {
            static FastFn ffWpnComp, ffSkelAsset;
            static FastProp fpAnimCls;
            wpnComp = ffWpnComp.call_obj(o, STR("GetWeaponInHandsMeshComponent"));
            UObject *wm = wpnComp ? ffSkelAsset.call_obj(wpnComp, STR("GetSkeletalMeshAsset")) : nullptr;
            UObject *wc = wpnComp ? fpAnimCls.obj(wpnComp, STR("AnimClass")) : nullptr;
            if (wm != s.wMesh || wc != s.wCls)
            {
                if (!s.look.empty())
                {
                    wchg = true;
                    ++g_wpReread;
                }
                s.wMesh = wm;
                s.wCls = wc;
            }
        }
        bool mutLook =
            s.mut && C.natmutlook && C.natlook &&
            !(s.ci >= 0 && s.ci < (int)g_cls.size() ? g_cls[s.ci].invis : off_of(o, STR("InvisibilityComponent")) >= 0);
        if (s.mut && !mutLook && !s.look.empty())
        {
            s.look.clear();
            s.lk = 0;
        }
        if ((!s.mut || mutLook) && (wchg || now - s.lookAt >= 10 || s.look.empty()) &&
            (s.look.empty() || wchg || H.lookRereadLeft > 0))
        {
            bool firstLook = s.look.empty();
            if (!firstLook && !wchg)
                --H.lookRereadLeft;
            std::vector<Part> ps;
            parts_of(o, ps);
            std::string l = look_str(ps);
            if (s.mut)
                ++g_mutLookH;
            std::string g = s.mut ? std::string() : gen_str(o);
            if (!g.empty())
            {
                l += (l.empty() ? "" : "|") + std::string("MeshGen:0@") + g + "@@1";
                ++g_genSent;
            }
            std::string dn = s.mut ? std::string() : npc_disp_name(o);
            if (!dn.empty())
                l += (l.empty() ? "" : "|") + std::string("Name:0@") + s2nmc::encode_nl_name(dn) + "@@1";
            uint32_t h = fnv(l);
            if (h != s.lk)
            {
                s.look = l;
                s.lk = h;
                s.lookSent = 0;
                std::fill(std::begin(s.lookSentV), std::end(s.lookSentV), 0);
            }
            s.lookAt = firstLook ? (now - (double)((uint32_t)s.uid % 10u)) : now;
        }
        s.fixed = C.natfixed && (s.vend || s.look.find("^_uni/") != std::string::npos);
        if (s.vend)
        {
            fl |= 512;
            ++H.nVend;
        }
        if (s.fixed)
        {
            fl |= 256;
            ++H.nFixed;
        }
        else
            ++H.nRand;
        // Ambient stalkers stay talkable on the host until they are drawn into
        // a fight. The component probe allocates, so it runs at most every 2 s
        // and only for candidates that already look idle and friendly. A non-mutant
        // alive row sets flag 16 from the same IsInThreat read above, so reuse it.
        const bool talkThreat = al && !s.mut && (fl & 16) != 0;
        const bool talkIdle = s2nat::host_talkable(al, s.mut, s.vend, !s.qg.empty(), talkThreat, (fl & 8) != 0,
                                                   (fl & (32 | 64)) != 0, true);
        if (!C.nattalk || !talkIdle)
            s.talkable = false;
        else if (now - s.talkAt >= 2.0)
        {
            s.talkAt = now;
            const bool wasTalkable = s.talkable;
            s.talkable = interaction_live(o);
            if (s.talkable && !wasTalkable && C.natlog && g_talkMarkN < 40)
            {
                ++g_talkMarkN;
                logl("npc.talkable uid=" + std::to_string(s.uid) + " nm=" + s.nm + " n=" + std::to_string(g_talkMarkN));
            }
        }
        if (s.talkable)
            fl |= kHostTalkable;
        int eq = -1, ls = 0, cb = 0, bs = 0, ws = 0, fx = 0, fy = 0, fz = 0;
        if (C.natmab && al && s.mut)
        {
            host_mab(s, o, now, fl, bs, mm, mre, ascii_out != nullptr);
            if (s.abMont)
                host_ability_tx(s, o, now, me, pl, pup, tgt);
            if (s.abNew)
                host_ability_log(s, o, now, me, pl, pup, tgt);
            if (bin_out && bin_out->snap && bs != 0 && !s.mon[0].path.empty())
            {
                bool fresh = now - s.mon[0].at <= C.natmwin;
                if (fresh)
                    push_mon_bin(s.uid, 0, s.mon[0], true, C.natmsec != 0, bin_out->snap->montages);
                else if (C.natmre && bin_out->mre_out)
                    push_mon_bin(s.uid, 0, s.mon[0], false, C.natmsec != 0, *bin_out->mre_out);
            }
        }
        if (C.natcb && al && !s.mut)
        {
            static FastFn ffEqType, ffReload, ffChgWpn, ffWound, ffKnock;
            static FastProp fpMesh, fpStateData, fpLookAtData;
            const int eqRaw = ffEqType.call_u8(o, STR("GetMainHandEquipType"), -1);
            UObject *mesh = fpMesh.obj(o, STR("Mesh"));
            if (!mesh)
                mesh = prop_obj(o, STR("Mesh"));
            UObject *ai = anim_fast(mesh);
            AnimSt as;
            anim_state(ai, as);
            bool eqHeld = false;
            eq = C.nateqhold ? s2nwpn::host_eq_publish(s.eqf, eqRaw, now, &eqHeld) : eqRaw;
            if (eqHeld && C.natlog && ++s.eqHeldN <= 3 && g_eqHeldLog < 40)
            {
                ++g_eqHeldLog;
                logl("npc.eq_pulse uid=" + std::to_string(s.uid) + " nm=" + s.nm + " raw=0 pub=" + std::to_string(eq) +
                     " has_w=" + std::to_string(as.hasW) + " in_combat=" + std::to_string(as.inCombat));
            }
            ls = as.ls < 0 ? 0 : as.ls;
            if (as.inCombat > 0)
                cb |= 1;
            if (as.hasW > 0)
                cb |= 2;
            if (ai)
            {
                if (const SeatFields *sf = seat_fields_of(ai); sf && seat_read_seh(ai, sf) > 0)
                    fl |= kHostSeat;
                auto *ab = reinterpret_cast<const uint8_t *>(ai);
                int sd = fpStateData.off(ai, STR("StateData")), la = fpLookAtData.off(ai, STR("LookAtData"));
                if (la >= 0 && rd_u8_seh(ab + la + 0x13C) > 0)
                    cb |= 1 << 16;
                if (sd >= 0 && rd_u8_seh(ab + sd + 0x36) > 0)
                    cb |= 1 << 17;
                cb |= 1 << 18;
                if (la >= 0)
                {
                    int lset = rd_u8_seh(ab + la + 0xa8), lty = rd_u8_seh(ab + la + 0x40);
                    if (lset >= 0 && lty >= 0)
                    {
                        cb |= 1 << 20;
                        if (lset > 0 && lty != 3)
                            cb |= 1 << 19;
                    }
                }
            }
            if (ffReload.call_bool(o, STR("IsReloadAnimationActive"), false))
                cb |= 4;
            if (ffChgWpn.call_bool(o, STR("IsChangingWeapon"), false))
                cb |= 8;
            if (ffWound.call_u8(o, STR("GetWoundedState_BP"), 0) > 0)
                cb |= 16;
            if (ffKnock.call_u8(o, STR("GetKnockedDownState"), 0) > 0)
                cb |= 32;
            if (as.hitPart >= 0)
            {
                if (s.hitPart >= 0 && (as.hitPart != s.hitPart || std::fabs(as.hitDir - s.hitDir) > 0.5f ||
                                       std::fabs(as.hitV - s.hitV) > 0.5f))
                {
                    ++s.hitN;
                    ++H.hits;
                    if (C.nathit && s.uid != 0)
                    {
                        uint16_t hseq = static_cast<uint16_t>(s.hitN & 0xFFFFu);
                        if (hseq == 0u)
                            hseq = 1u;
                        const s2r::bin::HitReactRec hr{
                            s.uid, hseq, static_cast<uint8_t>(std::clamp(as.hitPart, 0, 255)),
                            s2r::bin::clamp_i16(static_cast<int32_t>(std::lround(as.hitDir * 100.0f))),
                            s2r::bin::clamp_i16(static_cast<int32_t>(std::lround(as.hitV * 100.0f)))};
                        if (ascii_out)
                        {
                            s2r::bin::append_hit_csv(hr, mm);
                        }
                        else if (bin_out && bin_out->snap)
                        {
                            bin_out->snap->hits.push_back(hr);
                        }
                    }
                }
                s.hitPart = as.hitPart;
                s.hitDir = as.hitDir;
                s.hitV = as.hitV;
            }
            cb |= (s.hitN & 255) << 8;
            if (cb & 1)
                ++H.combat;
            const void *monPrev = s.mon[0].m;
            bs = host_mon(s.mon[0], ai, now, true);
            if (bs != 0 && s2n_abil::montage_started(monPrev, s.mon[0].m))
                host_ability_tx(s, o, now, me, pl, pup, tgt);
            ws = host_mon(s.mon[1], anim_fast(wpnComp), now);
            if (foc && foc != me && (pl || (foc != pup && foc != tgt)))
            {
                double qx, qy, qz;
                if (loc_of(foc, qx, qy, qz))
                {
                    fx = (int)std::lround(qx);
                    fy = (int)std::lround(qy);
                    fz = (int)std::lround(qz);
                }
            }
            if (uint8_t *S = ai_s_of(o))
            {
                if (ascii_out)
                {
                    char vb[420];
                    if (cov_hex(S, s.uid, vb, sizeof vb) > 0)
                    {
                        if (!mm.empty())
                            mm += ";";
                        mm += vb;
                        ++g_covSent;
                    }
                }
                else if (bin_out && bin_out->snap)
                {
                    s2r::bin::CoverRec cr;
                    cr.uid = s.uid;
                    if (cov_raw_seh(S, cr.raw.data(), cr.pp, cr.pv))
                    {
                        bin_out->snap->covers.push_back(cr);
                        ++g_covSent;
                    }
                }
            }
            if (ascii_out)
            {
                wpn_host(o, s.uid, now, mm);
            }
            else if (bin_out && bin_out->snap)
            {
                std::string wmm;
                wpn_host(o, s.uid, now, wmm);
                if (!wmm.empty())
                {
                    size_t cm = wmm.find(',');
                    if (cm != std::string::npos)
                    {
                        s2r::bin::WeaponRec wr;
                        wr.uid = s.uid;
                        std::string sv = wmm.substr(cm + 1);
                        if (sv != "-")
                            wr.sid = std::move(sv);
                        bin_out->snap->weapons.push_back(std::move(wr));
                    }
                }
            }
            for (int k = 0; k < 2; ++k)
            {
                const HSel::HMon &hm = s.mon[k];
                if ((k ? ws : bs) == 0 || hm.path.empty())
                    continue;
                bool fresh = now - hm.at <= C.natmwin;
                if (!fresh && !C.natmre)
                    continue;
                if (ascii_out)
                {
                    std::string &dst = fresh ? mm : mre;
                    char mb[48];
                    snprintf(mb, sizeof mb, "m%d,%c,%d,%d,", s.uid, k ? 'w' : 'b', hm.seq,
                             (int)std::lround(hm.pos * 1000));
                    if (!dst.empty())
                        dst += ";";
                    dst += mb;
                    if (C.natmsec)
                    {
                        char rb[16];
                        snprintf(rb, sizeof rb, "r%d,", (int)std::lround(hm.rate * 1000));
                        dst += rb;
                        if (!hm.nx.empty())
                        {
                            dst += 'x';
                            dst += hm.nx;
                            dst += ',';
                        }
                    }
                    if (hm.loopHold)
                        dst += "h1,";
                    dst += hm.path;
                    if (k == 0 && !hm.opath.empty())
                    {
                        snprintf(mb, sizeof mb, ";m%d,o,%d,%d,", s.uid, hm.seq, (int)std::lround(hm.opos * 1000));
                        dst += mb;
                        if (C.natmsec)
                        {
                            char rb[16];
                            snprintf(rb, sizeof rb, "r%d,", (int)std::lround(hm.orate * 1000));
                            dst += rb;
                            if (!hm.onx.empty())
                            {
                                dst += 'x';
                                dst += hm.onx;
                                dst += ',';
                            }
                        }
                        dst += hm.opath;
                    }
                }
                else if (bin_out && bin_out->snap)
                {
                    if (fresh)
                        push_mon_bin(s.uid, k ? 1 : 0, hm, true, C.natmsec != 0, bin_out->snap->montages);
                    else if (bin_out->mre_out)
                        push_mon_bin(s.uid, k ? 1 : 0, hm, false, C.natmsec != 0, *bin_out->mre_out);
                }
            }
        }
        if (C.natprops && !s.mut)
        {
            if (now - s.prAt >= 0.25)
            {
                std::vector<UObject *> pv;
                int pn = props_of(o, pv);
                if (pn != s.prN && C.natlog && g_prHostLog < 80)
                {
                    ++g_prHostLog;
                    logl("npc.props_host uid=" + std::to_string(s.uid) + " nm=" + s.nm +
                         " from=" + std::to_string(s.prN) + " to=" + std::to_string(pn));
                }
                s.prN = pn;
                s.prAt = now;
            }
            cb |= kCbPropOk | (s.prN > 0 ? kCbProp : 0);
        }
        if (al || !s.shots.empty())
        {
            if (ascii_out)
                host_bullets(s, wall_ms(), ascii_out->bb);
            else if (bin_out && bin_out->snap)
            {
                const int64_t wnow = bin_out->wnow > 0 ? bin_out->wnow : wall_ms();
                const int64_t keep = (int64_t)(C.natbwin * 1000);
                while (!s.shots.empty() && wnow - s.shots.front().ms > keep)
                    s.shots.erase(s.shots.begin());
                if (!C.natbullet)
                    s.shots.clear();
                else
                    for (const HSel::HShot &sh : s.shots)
                    {
                        s2r::bin::BulletRec br;
                        br.uid = s.uid;
                        br.seq = sh.seq;
                        br.age_ms = static_cast<uint16_t>(std::clamp<int64_t>(wnow - sh.ms, 0, 65535));
                        br.sx = sh.sx;
                        br.sy = sh.sy;
                        br.sz = sh.sz;
                        br.f = s2r::bin::clamp_i16(sh.f);
                        br.n = static_cast<uint8_t>(std::clamp(sh.n, 1, 12));
                        for (int q = 0; q < 3 * br.n; ++q)
                            br.d[(size_t)q] = sh.d[q];
                        bin_out->snap->bullets.push_back(br);
                        ++g_bhSent;
                    }
            }
        }
        if (C.natdeadpos && !al)
        {
            double qx = 0, qy = 0, qz = 0;
            bool pk = pelvis_of(o, qx, qy, qz, &s.hasPelvis);
            s2nmc::Pt rp = s2nmc::dead_row_pos(true, s2nmc::Pt{x, y}, s2nmc::Pt{qx, qy}, pk);
            if (pk)
            {
                x = rp.x;
                y = rp.y;
                z = qz;
            }
        }
        double dvx = 0, dvy = 0;
        if (!al)
        {
            if (s.deadPrevAt >= 0.0 && now > s.deadPrevAt + 0.005)
            {
                double dtD = now - s.deadPrevAt;
                double ddx = (x - s.deadPrevX) / dtD;
                double ddy = (y - s.deadPrevY) / dtD;
                double ddz = (z - s.deadPrevZ) / dtD;
                s.deadSpd = std::sqrt(ddx * ddx + ddy * ddy + ddz * ddz);
                if (s.deadSpd >= 2.0)
                {
                    dvx = ddx;
                    dvy = ddy;
                }
            }
            else
            {
                s.deadSpd = 0.0;
            }
            s.deadPrevAt = now;
            s.deadPrevX = x;
            s.deadPrevY = y;
            s.deadPrevZ = z;
        }
        else
        {
            s.deadPrevAt = -1.0;
            s.deadSpd = 0.0;
        }
        const bool crouchNow = al && ((fl & 2) != 0);
        if (al && (now - s.hhAt >= 1.0 || crouchNow != s.hhCrouch))
        {
            const bool crouchFlip = crouchNow != s.hhCrouch;
            double h = 0;
            if (half_height_try(o, h))
                s.hh = h;
            s.hhAt = crouchFlip ? (now - 0.7) : now;
            s.hhCrouch = crouchNow;
            if (!s.mut)
            {
                if (g_feet.size() > 512)
                    g_feet.clear();
                s2n_cli::FeetTrack &ft = g_feet[s.uid];
                const double before = ft.applied;
                double mz = 0;
                const double capFeet = z - s.hh;
                const double after = ft.feed(mesh_root_z(o, mz) ? mz - capFeet : 0.0);
                if ((before == 0.0) != (after == 0.0) && C.natlog)
                {
                    char fb[260];
                    snprintf(fb, sizeof fb,
                             "npc.host_feet uid=%d nm=%s act=%s mesh_dz=%.0f capsule_feet=%.0f z=%.0f hh=%.0f", s.uid,
                             s.nm.c_str(), after != 0.0 ? "set" : "clear", after != 0.0 ? after : before, capFeet, z,
                             s.hh);
                    logl(fb);
                }
            }
        }
        // A dead row carries the pelvis height, not the actor's, so only a living row takes the correction.
        const double feetAdj = al ? feet_dz(s.uid) : 0.0;
        if (ascii_out)
        {
            char b[320];
            snprintf(b, sizeof b, "%d,%d,%s,%d,%d,%d,%d,%d,%d,%u,%d,%08x,%d,%d,%d,%d,%d,%d,%d,%d,%s", s.uid, s.pid,
                     s.nm.c_str(), (int)std::lround(x), (int)std::lround(y), (int)std::lround(z - s.hh + feetAdj),
                     (int)std::lround(yaw), (int)std::lround(vx), (int)std::lround(vy), fl, hpp, s.lk, eq, ls, cb, bs,
                     ws, fx, fy, fz, s.sid.empty() ? "-" : s.sid.c_str());
            ascii_out->rec = b;
            if (C.natqg && !s.qg.empty())
            {
                ascii_out->rec = s2nmc::with_qg(ascii_out->rec, s.qg);
                ++H.nQgRows;
            }
            ascii_out->fixed = s.fixed && !C.natfixlook;
            ascii_out->ok = true;
        }
        if (bin_out && bin_out->snap)
        {
            s2r::bin::NpcState st;
            st.uid = s.uid;
            st.pid = s.pid;
            st.nm = s.nm;
            st.x = static_cast<int32_t>(std::lround(x));
            st.y = static_cast<int32_t>(std::lround(y));
            st.zg = static_cast<int32_t>(std::lround(z - s.hh + feetAdj));
            st.yaw_q = s2r::bin::quantize_yaw(yaw);
            st.vx = s2r::bin::clamp_i16(static_cast<int32_t>(std::lround(al ? vx : dvx)));
            st.vy = s2r::bin::clamp_i16(static_cast<int32_t>(std::lround(al ? vy : dvy)));
            st.vz = 0;
            st.fl = fl;
            st.hp = static_cast<uint16_t>(std::clamp(hpp, 0, 65535));
            st.lk = s.lk;
            st.ext = true;
            st.eq = static_cast<int8_t>(std::clamp(eq, -128, 127));
            st.ls = static_cast<uint8_t>(std::clamp(ls, 0, 255));
            st.cb = static_cast<uint32_t>(cb);
            st.bs = bs;
            st.ws = ws;
            st.fx = fx;
            st.fy = fy;
            st.fz = fz;
            st.sid = s.sid;
            st.nsid = s.nsid;
            st.view_mask = bin_out->view_mask;
            if (C.natqg && !s.qg.empty() && s2r::bin::hex_to_bytes(s.qg, st.qg.data(), 16))
            {
                st.has_qg = true;
                ++H.nQgRows;
            }
            bin_out->snap->npcs.push_back(std::move(st));
            if ((!s.fixed || C.natfixlook) && !s.look.empty() && (s.lookSent < C.natlookn || bin_out->want_look))
            {
                bin_out->snap->looks.push_back({s.uid, s.look, 0});
                if (s.lookSent < C.natlookn)
                    ++s.lookSent;
                ++H.looks;
            }
            ++H.sent;
        }
    }
}
auto host_chunk(HSel &s, double now, UObject *me, const std::vector<HPl> *pl, UObject *pup, UObject *tgt,
                s2nmc::Chunk &c) -> void
{
    host_sample_npc(s, now, me, pl, pup, tgt, &c, nullptr);
}

auto host_lookcfg() -> s2nmc::LookCfg
{
    return {C.natlookn, C.natlookmax, C.natlookp};
}
auto host_hdr() -> std::string
{
    std::string h = C.natrhost && H.nr > 0 ? "r" + std::to_string(std::lround(H.nr)) : std::string();
    if (g_cpHp == 1)
        h += (h.empty() ? "" : ";") + std::string("h4");
    return h;
}

auto host_snapshot(double now, UObject *me, UObject *pup, UObject *tgt) -> std::string
{
    H.nFixed = H.nRand = H.nVend = 0;
    H.lookRereadLeft = 6;
    std::vector<s2nmc::Chunk> ch(H.ordV[0].size());
    std::vector<const s2nmc::Chunk *> ord;
    std::vector<int *> ls;
    for (size_t i = 0; i < H.ordV[0].size(); ++i)
    {
        auto it = H.sel.find(H.ordV[0][i]);
        if (it != H.sel.end())
            host_chunk(it->second, now, me, nullptr, pup, tgt, ch[i]);
        ord.push_back(&ch[i]);
        ls.push_back(it != H.sel.end() ? &it->second.lookSent : &g_lsNone);
    }
    std::string nd;
    std::string nu;
    if (H.nuDue)
    {
        H.nuDue = false;
        nu = "u" + H.nu;
        ++H.nuSent;
    }
    s2nmc::ViewSt vs{H.rr, H.lookRR, H.mrr};
    s2nmc::Out st;
    std::string out =
        s2nmc::assemble(std::to_string(wall_ms()), ord, ls, vs, host_lookcfg(), now, nu, nd, st, host_hdr());
    H.rr = vs.rr;
    H.lookRR = vs.lookRR;
    H.mrr = vs.mrr;
    H.sent += st.n;
    H.looks += st.looks;
    H.mBytes += st.mBytes;
    H.mRe += st.mRe;
    return out;
}

auto host_snapshot_mc(double now, UObject *me, const std::vector<HPl> &pl) -> void
{
    H.nFixed = H.nRand = H.nVend = 0;
    H.lookRereadLeft = 6;
    std::unordered_map<UObject *, size_t> at;
    std::vector<s2nmc::Chunk> ch(H.order.size());
    for (size_t i = 0; i < H.order.size(); ++i)
    {
        at[H.order[i]] = i;
        auto it = H.sel.find(H.order[i]);
        if (it != H.sel.end())
            host_chunk(it->second, now, me, &pl, nullptr, nullptr, ch[i]);
    }
    std::string tms = std::to_string(wall_ms());
    for (int v = 0; v < s2nmc::kViews; ++v)
        H.outV[v].clear();
    for (const HPl &p : pl)
    {
        int v = p.view;
        std::vector<const s2nmc::Chunk *> ord;
        std::vector<int *> ls;
        for (UObject *k : H.ordV[v])
        {
            auto a = at.find(k);
            auto it = H.sel.find(k);
            if (a == at.end() || it == H.sel.end())
                continue;
            ord.push_back(&ch[a->second]);
            ls.push_back(&it->second.lookSentV[v]);
        }
        std::string nu;
        if (H.nuDueV[v])
        {
            H.nuDueV[v] = false;
            nu = "u" + H.nuV[v];
            ++H.nuSent;
        }
        s2nmc::Out st;
        H.outV[v] = s2nmc::assemble(tms, ord, ls, H.vs[v], host_lookcfg(), now, nu, std::string(), st, host_hdr());
        H.sent += st.n;
        H.looks += st.looks;
        H.mBytes += st.mBytes;
        H.mRe += st.mRe;
        H.mcN[v] += st.n;
        H.mcBytes[v] += H.outV[v].size();
        H.mcMax[v] = std::max(H.mcMax[v], H.outV[v].size());
    }
}

auto append_nu_to_bin(const std::string &nu_str, uint8_t view_mask, std::unordered_map<int32_t, size_t> &idx_by_uid,
                      s2r::bin::NpcSnapshot &snap) -> void
{
    if (nu_str.empty())
        return;
    s2nmc::nu_each(nu_str, 0, [&](int32_t u, const std::string &g) {
        if (u == 0)
            return;
        auto it = idx_by_uid.find(u);
        if (it != idx_by_uid.end())
        {
            snap.nu[it->second].view_mask |= view_mask;
            return;
        }
        s2r::bin::NuRec nr;
        nr.uid = u;
        nr.view_mask = view_mask;
        if (!g.empty() && s2r::bin::hex_to_bytes(g, nr.qg.data(), 16))
            nr.has_qg = true;
        idx_by_uid[u] = snap.nu.size();
        snap.nu.push_back(nr);
    });
}

auto host_snapshot_bin(double now, UObject *me, UObject *pup, UObject *tgt, std::string &bin_out) -> std::string
{
    H.nFixed = H.nRand = H.nVend = 0;
    H.lookRereadLeft = 6;
    s2r::bin::NpcSnapshot snap;
    snap.host_ms = wall_ms();
    snap.has_radius = C.natrhost && H.nr > 0;
    snap.host_r = H.nr;
    snap.hp_scale = g_cpHp == 1 ? 10000 : 100;
    snap.join_wake_epoch = H.joinWakeEpoch;
    snap.npcs.reserve(H.ordV[0].size());

    size_t rr_idx = SIZE_MAX;
    if (!H.ordV[0].empty() && now - H.lookRR >= C.natlookp)
    {
        H.lookRR = now;
        H.rr = (H.rr + 1) % H.ordV[0].size();
        rr_idx = H.rr;
    }

    std::vector<s2r::bin::MontageRec> mre_cands;
    for (size_t i = 0; i < H.ordV[0].size(); ++i)
    {
        auto it = H.sel.find(H.ordV[0][i]);
        if (it == H.sel.end())
            continue;
        BinSampleTarget bt;
        bt.snap = &snap;
        bt.view_mask = 0xFFu;
        bt.wnow = snap.host_ms;
        bt.want_look = (i == rr_idx);
        bt.mre_out = &mre_cands;
        host_sample_npc(it->second, now, me, nullptr, pup, tgt, nullptr, &bt);
    }
    if (!mre_cands.empty())
    {
        H.mrr = (H.mrr + 1) % mre_cands.size();
        snap.montages.push_back(std::move(mre_cands[H.mrr]));
        ++H.mRe;
    }
    if (H.nuDue)
    {
        H.nuDue = false;
        std::unordered_map<int32_t, size_t> nu_idx;
        append_nu_to_bin(H.nu, 0xFFu, nu_idx, snap);
        ++H.nuSent;
    }
    bin_out = s2r::bin::serialize_snapshot(snap);
    return std::string();
}

auto host_snapshot_mc_bin(double now, UObject *me, const std::vector<HPl> &pl, std::string &bin_out) -> std::string
{
    H.nFixed = H.nRand = H.nVend = 0;
    H.lookRereadLeft = 6;
    std::unordered_map<UObject *, uint8_t> vmask;
    vmask.reserve(H.order.size());
    for (const HPl &p : pl)
    {
        if (p.view < 0 || p.view >= s2nmc::kViews)
            continue;
        const uint8_t bit = static_cast<uint8_t>(1u << p.view);
        for (UObject *k : H.ordV[p.view])
            vmask[k] |= bit;
    }

    s2r::bin::NpcSnapshot snap;
    snap.host_ms = wall_ms();
    snap.has_radius = C.natrhost && H.nr > 0;
    snap.host_r = H.nr;
    snap.hp_scale = g_cpHp == 1 ? 10000 : 100;
    snap.join_wake_epoch = H.joinWakeEpoch;
    snap.npcs.reserve(H.order.size());

    size_t rr_idx = SIZE_MAX;
    if (!H.order.empty() && now - H.lookRR >= C.natlookp)
    {
        H.lookRR = now;
        for (size_t step = 0; step < H.order.size(); ++step)
        {
            H.rr = (H.rr + 1) % H.order.size();
            auto vit = vmask.find(H.order[H.rr]);
            if (vit != vmask.end() && vit->second != 0u)
            {
                rr_idx = H.rr;
                break;
            }
        }
    }

    std::vector<s2r::bin::MontageRec> mre_cands;
    for (size_t i = 0; i < H.order.size(); ++i)
    {
        UObject *k = H.order[i];
        auto it = H.sel.find(k);
        if (it == H.sel.end())
            continue;
        auto vit = vmask.find(k);
        uint8_t vm = vit == vmask.end() ? 0u : vit->second;
        if (vm == 0u)
            continue;
        BinSampleTarget bt;
        bt.snap = &snap;
        bt.view_mask = vm;
        bt.wnow = snap.host_ms;
        bt.want_look = (i == rr_idx);
        bt.mre_out = &mre_cands;
        host_sample_npc(it->second, now, me, &pl, nullptr, nullptr, nullptr, &bt);
    }
    if (!mre_cands.empty())
    {
        H.mrr = (H.mrr + 1) % mre_cands.size();
        snap.montages.push_back(std::move(mre_cands[H.mrr]));
        ++H.mRe;
    }
    std::unordered_map<int32_t, size_t> nu_idx;
    for (const HPl &p : pl)
    {
        int v = p.view;
        if (v >= 0 && v < s2nmc::kViews && H.nuDueV[v])
        {
            H.nuDueV[v] = false;
            append_nu_to_bin(H.nuV[v], static_cast<uint8_t>(1u << v), nu_idx, snap);
            ++H.nuSent;
        }
    }
    bin_out = s2r::bin::serialize_snapshot(snap);
    return std::string();
}

int g_st = 0;
std::string g_stMsg;
auto selftest_body(std::string &msg) -> bool
{
    UObject *m =
        UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr, STR("/Script/Stalker2.Default__CppMediator"));
    if (!m)
    {
        msg = "mediator_not_found";
        return false;
    }
    int32_t i = m->GetInternalIndex();
    FUObjectItem *it = FUObjectArray::IndexToObject(i);
    if (!it || it->GetUObject() != m)
    {
        msg = "object_slot_mismatch";
        return false;
    }
    int32_t ser = it->GetSerialNumber();
    WRef r;
    r.set(m);
    if (r.get() != m)
    {
        msg = "wref_roundtrip_failed";
        return false;
    }
    if (mediator() != m)
    {
        msg = "mediator_mismatch";
        return false;
    }
    if (!fn_of(m, STR("GetGUID")))
    {
        msg = "getguid_ufunction_missing";
        return false;
    }
    msg = "ok(idx=" + std::to_string(i) + ",serial=" + std::to_string(ser) + ")";
    return true;
}
auto selftest_seh(std::string *msg) -> int
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        return selftest_body(*msg) ? 1 : -1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return -2;
    }
}
auto selftest() -> bool
{
    if (g_st != 0)
        return g_st == 1;
    int r = selftest_seh(&g_stMsg);
    if (r == -2)
        g_stMsg = "seh_exception";
    g_st = r == 1 ? 1 : -1;
    logl(g_st == 1 ? x0::LogLevel::Info : x0::LogLevel::Error,
         std::string("npc.selftest ok=") + (g_st == 1 ? "1" : "0") + " msg=" + lf_q(g_stMsg));
    return g_st == 1;
}
auto host_mode(bool mc) -> void
{
    if (H.mc == mc)
        return;
    H.mc = mc;
    H.listAt = -100;
    for (int v = 0; v < s2nmc::kViews; ++v)
    {
        H.ordV[v].clear();
        H.perPrev[v].clear();
        H.outV[v].clear();
        H.vs[v] = s2nmc::ViewSt{};
    }
}
auto host_clear_sel() -> void
{
    ag_update(nullptr);
    dmg_reset_all();
    if (!H.sel.empty())
    {
        for (auto &[o, s] : H.sel)
            host_offa(s, s.r.get(), false);
        H.sel.clear();
    }
    H.order.clear();
    H.byUid.clear();
    for (int v = 0; v < s2nmc::kViews; ++v)
    {
        H.ordV[v].clear();
        H.perPrev[v].clear();
        H.outV[v].clear();
        H.nuV[v].clear();
        H.nuDueV[v] = false;
        H.vs[v] = s2nmc::ViewSt{};
        H.viewPid[v] = -1;
        H.abOut[v].clear();
    }
    H.abRate.clear();
    H.nu.clear();
    H.nuDue = false;
    H.fd.reset();
    H.fdHas = false;
    H.listAt = -100;
    ++H.joinWakeEpoch;
    tk_reset();
}
auto host_view_reset(int v) -> void
{
    if (v < 0 || v >= s2nmc::kViews)
        return;
    dmg_reset_view(v);
    H.abOut[v].clear();
    H.perPrev[v].clear();
    H.vs[v] = s2nmc::ViewSt{};
    for (auto &[o, s] : H.sel)
    {
        s.lookSentV[v] = 0;
        if (v == 0)
            s.lookSent = 0;
        ws_host_reenter(s.uid);
    }
    H.listAt = -100;
    ++H.joinWakeEpoch;
}
auto host_world_reset(UObject *me, uintptr_t meU) -> void
{
    if (meU == H.meAddr && (!me || (H.me.r.idx == H.meIdx && H.me.r.nm == H.meNm)))
        return;
    if (H.meAddr)
        host_clear_sel();
    H.meAddr = meU;
    if (me)
    {
        H.meIdx = H.me.r.idx;
        H.meNm = H.me.r.nm;
    }
    else
    {
        H.meIdx = -1;
        H.meNm = FName();
    }
    H.qgc.clear();
    H.vend.clear();
    g_spawnWait.reset();
    g_wsHost.clear();
    H.listAt = -100;
    tk_reset();
    clear_refl_caches();
}
auto host_stats(double now, double t0, size_t bytes) -> void;
namespace
{
auto tk_ci_has(const std::string &s, const char *needle) -> bool
{
    const size_t n = std::strlen(needle);
    if (n == 0 || s.size() < n)
        return false;
    for (size_t i = 0; i + n <= s.size(); ++i)
    {
        size_t j = 0;
        for (; j < n; ++j)
        {
            char a = s[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z')
                a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z')
                b = static_cast<char>(b - 'A' + 'a');
            if (a != b)
                break;
        }
        if (j == n)
            return true;
    }
    return false;
}
auto tk_class(UObject *o) -> std::string
{
    if (!o)
        return std::string();
    UClass *c = o->GetClassPrivate();
    return c ? w2u(c->GetName()) : std::string();
}
auto tk_name(UObject *o) -> std::string
{
    return o ? w2u(o->GetName()) : std::string("none");
}
auto tk_within(UObject *a, double mx, double my, double mz, double r) -> bool
{
    double x = 0, y = 0, z = 0;
    if (!loc_of(a, x, y, z))
        return false;
    return std::hypot(x - mx, y - my) <= r && std::fabs(z - mz) <= 3000.0;
}
} // namespace

// Burer/Poltergeist telekinesis leaves no actor class or component name in the existing #NB stream,
// so a full sync cannot be written without guessing the hierarchy. This probe only observes: while a
// tracked mutant is within 60 m it snapshots the resting position of nearby physics actors and logs the
// first lift/velocity/shield event per actor. It never writes an actor, never sends wire data.
// Host and client both log through tk_probe_step so their rows share one format.
auto tk_probe(UObject *me, double now) -> void
{
    if (!x0::log_enabled(x0::LogLevel::Debug) && !nola::diag::enabled())
        return;
    static double at = -100;
    if (now - at < 0.5)
        return;
    at = now;
    UObject *mut = nullptr;
    int mutUid = 0;
    std::string mcls;
    double mx = 0, my = 0, mz = 0;
    for (auto &kv : H.sel)
    {
        HSel &s = kv.second;
        UObject *o = s.r.get();
        if (!o || s.dead || !s.mut)
            continue;
        std::string c = tk_class(o);
        if (!(tk_ci_has(c, "burer") || tk_ci_has(c, "poltergeist")))
            continue;
        double x = 0, y = 0, z = 0;
        if (!loc_of(o, x, y, z))
            continue;
        double hx = 0, hy = 0, hz = 0;
        if (!me || !loc_of(me, hx, hy, hz))
            break;
        if (std::hypot(x - hx, y - hy) > 6000.0 || std::fabs(z - hz) > 3000.0)
            continue;
        mut = o;
        mutUid = s.uid;
        mcls = std::move(c);
        mx = x;
        my = y;
        mz = z;
        break;
    }
    if (!mut)
    {
        tk_probe_disarm("host");
        return;
    }
    tk_probe_step("host", mut, mutUid, mcls, mx, my, mz, now);
}

auto tk_probe_step(const char *role, UObject *mut, int mutUid, const std::string &mcls, double mx, double my, double mz,
                   double now) -> void
{
    static bool reg = false;
    if (!reg)
    {
        reg = true;
        x0::hot::on_shutdown([] { tk_reset(); });
    }
    TkState &st = tk_state(role);
    st.armed = 1;
    if (now - st.at < 0.5)
        return;
    st.at = now;
    if (st.n >= 25)
        return;
    const std::string mutName = tk_name(mut);
    auto emit = [&](UObject *a, const TkEnt &e, double x, double y, double z, double spd, UObject *mesh, int pc,
                    int sim, const char *tail) {
        if (st.n >= 25)
            return;
        ++st.n;
        UObject *smObj = mesh ? prop_obj(mesh, STR("StaticMesh")) : nullptr;
        const std::string sm = smObj ? w2u(smObj->GetPathName()) : std::string("-");
        char b[1024];
        snprintf(b, sizeof b,
                 "nat.tk_probe role=%s mut=%s mut_uid=%d cls=%s name=%s sm=%s phys_comp=%d sim=%d orig=%.0f,%.0f,%.0f "
                 "cur=%.0f,%.0f,%.0f dz_cm=%.0f spd=%.0f%s",
                 lf_q(role).c_str(), lf_q(mcls).c_str(), mutUid, lf_q(tk_class(a)).c_str(), lf_q(tk_name(a)).c_str(),
                 lf_q(sm).c_str(), pc, sim, e.ox, e.oy, e.oz, x, y, z, z - e.oz, spd, tail);
        logl(x0::LogLevel::Debug, std::string(b));
        nola::diag::note("NAT|tk_probe|" + std::string(role) + "|" + mutName, "probe", now,
                         [&] { return std::string(b); });
    };
    auto seen = [](TkEnt &e, double x, double y, double z) {
        if (e.hasOrig)
            return;
        e.hasOrig = true;
        e.ox = x;
        e.oy = y;
        e.oz = z;
    };
    auto candidate = [&](UObject *a) {
        if (!a || st.n >= 25 || !tk_within(a, mx, my, mz, 3500.0))
            return;
        auto &e = st.cache[a];
        if (e.logged)
            return;
        double x = 0, y = 0, z = 0;
        if (!loc_of(a, x, y, z))
            return;
        seen(e, x, y, z);
        UObject *mesh = prop_obj(a, STR("Mesh"));
        if (!mesh)
            mesh = obj_at(a, STR("Mesh"));
        double vx = 0, vy = 0, vz = 0;
        double spd = 0;
        if (mesh)
        {
            Call v(mesh, STR("GetPhysicsLinearVelocity"));
            if (v.run() && v.rv(vx, vy, vz))
                spd = std::sqrt(vx * vx + vy * vy + vz * vz);
        }
        const double dz = z - e.oz;
        if (dz < 25.0 && spd < 80.0)
            return;
        std::vector<UObject *> ps;
        props_of(a, ps);
        int pc = 0;
        for (UObject *p : ps)
            if (tk_ci_has(tk_class(p), "PhysicsInteractionComponent"))
                ++pc;
        bool sim = false;
        if (mesh)
        {
            Call sp(mesh, STR("IsSimulatingPhysics"));
            sp.nm(STR("BoneName"), FName());
            sim = sp.run() && sp.rb();
        }
        e.logged = true;
        emit(a, e, x, y, z, spd, mesh, pc, sim ? 1 : 0, "");
    };

    if (std::strcmp(role, "client") == 0 && !st.armDumped)
    {
        // Client props are puppet copies with local AI suppressed, so the moving-prop rows above never fire here.
        // One resting snapshot per arm gives the nearest props a client-side coordinate to match against the host.
        st.armDumped = true;
        struct Rest
        {
            double d;
            UObject *a;
            double x, y, z;
        };
        std::vector<Rest> rest;
        std::unordered_set<UObject *> dup;
        auto addRest = [&](UObject *a) {
            if (!a || !tk_within(a, mx, my, mz, 3500.0) || !dup.insert(a).second)
                return;
            double x = 0, y = 0, z = 0;
            if (loc_of(a, x, y, z))
                rest.push_back({std::hypot(x - mx, y - my), a, x, y, z});
        };
        for (const wchar_t *cls : {L"DestructibleObject", L"ItemContainer", L"BP_StaticItemContainer_C"})
            for (const x0::Ref &r : x0::all_of(cls, 0.5))
                addRest(r.get());
        for (const x0::Ref &r : x0::all_of(L"PhysicsInteractionComponent", 0.5))
            addRest(c_obj(r.get(), STR("GetOwner")));
        const size_t k = std::min<size_t>(8, rest.size());
        std::partial_sort(rest.begin(), rest.begin() + k, rest.end(),
                          [](const Rest &l, const Rest &r) { return l.d < r.d; });
        for (size_t i = 0; i < k && st.n < 25; ++i)
        {
            const Rest &p = rest[i];
            UObject *mesh = prop_obj(p.a, STR("Mesh"));
            if (!mesh)
                mesh = obj_at(p.a, STR("Mesh"));
            std::vector<UObject *> ps;
            props_of(p.a, ps);
            int pc = 0;
            for (UObject *q : ps)
                if (tk_ci_has(tk_class(q), "PhysicsInteractionComponent"))
                    ++pc;
            bool sim = false;
            if (mesh)
            {
                Call sp(mesh, STR("IsSimulatingPhysics"));
                sp.nm(STR("BoneName"), FName());
                sim = sp.run() && sp.rb();
            }
            TkEnt e;
            e.hasOrig = true;
            e.ox = p.x;
            e.oy = p.y;
            e.oz = p.z;
            emit(p.a, e, p.x, p.y, p.z, 0.0, mesh, pc, sim ? 1 : 0, " act=rest");
        }
    }

    for (const wchar_t *cls : {L"DestructibleObject", L"ItemContainer", L"BP_StaticItemContainer_C"})
        for (const x0::Ref &r : x0::all_of(cls, 0.5))
            if (st.n < 25)
                candidate(r.get());
    for (const x0::Ref &r : x0::all_of(L"PhysicsInteractionComponent", 0.5))
        if (st.n < 25)
            candidate(c_obj(r.get(), STR("GetOwner")));
    for (const x0::Ref &r : x0::all_of(L"TelekineticShield", 0.5))
    {
        if (st.n >= 25)
            break;
        UObject *sh = r.get();
        if (!sh || !tk_within(sh, mx, my, mz, 6000.0))
            continue;
        auto &e = st.cache[sh];
        if (e.logged)
            continue;
        double x = 0, y = 0, z = 0;
        if (!loc_of(sh, x, y, z))
            continue;
        seen(e, x, y, z);
        e.logged = true;
        emit(sh, e, x, y, z, 0.0, sh, 0, 0, "");
    }
    if (st.cache.size() > 192)
    {
        std::unordered_map<UObject *, TkEnt> keep;
        for (auto &kv : st.cache)
            if (kv.second.logged)
                keep.emplace(kv.first, kv.second);
        st.cache.swap(keep);
    }
}

auto tk_probe_disarm(const char *role) -> void
{
    TkState &st = tk_state(role);
    if (!st.armed)
        return;
    st.armed = 0;
    st.armDumped = false;
    st.n = 0;
    st.cache.clear();
    logl(x0::LogLevel::Debug, "nat.tk_probe role=" + lf_q(role) + " act=disarm");
}

auto host_api(int mode, uint64_t meA, double rx, double ry, double rz, uint64_t pupA, uint64_t tgtA) -> std::string
{
    X0_ASSERT_GAME_THREAD();
    (void)rz;
    if (mode != 1)
    {
        host_clear_sel();
        return std::string();
    }
    host_mode(false);
    if (!selftest())
        return std::string();
    double t0 = now_s(), now = t0;
    UObject *me = H.me.get(meA);
    auto meU = static_cast<uintptr_t>(meA);
    host_world_reset(me, meU);
    UObject *pup = H.pup.get(pupA);
    UObject *tgt = H.tgt.get(tgtA);
    ag_update(tgt);
    dmg_update(tgt, pup);
    std::string out;
    if (rx != 0 || ry != 0)
    {
        if (now - H.listAt >= nat_list_gap_s())
        {
            H.listAt = now;
            host_rebuild(rx, ry, now, me, pup, tgt);
            anim_watch(pup, "puppet");
        }
        out = host_snapshot(now, me, pup, tgt);
    }
    tk_probe(me, now);
    host_stats(now, t0, out.size());
    return out;
}
auto host_mc_api(uint64_t meA, const std::vector<s2nat::Player> &in) -> void
{
    host_mode(true);
    for (int v = 0; v < s2nmc::kViews; ++v)
        H.outV[v].clear();
    if (!selftest())
        return;
    double t0 = now_s(), now = t0;
    UObject *me = H.me.get(meA);
    auto meU = static_cast<uintptr_t>(meA);
    host_world_reset(me, meU);
    std::vector<HPl> pl;
    std::vector<UObject *> tg;
    UObject *pups[s2nmc::kViews]{};
    UObject *tgts[s2nmc::kViews]{};
    bool seen[s2nmc::kViews] = {};
    for (const s2nat::Player &p : in)
    {
        if (p.view < 0 || p.view >= s2nmc::kViews || seen[p.view])
            continue;
        seen[p.view] = true;
        if (H.viewPid[p.view] != p.pid)
        {
            if (H.viewPid[p.view] >= 0)
                host_view_reset(p.view);
            H.viewPid[p.view] = p.pid;
        }
        HPl h;
        h.view = p.view;
        h.pid = p.pid;
        h.x = p.x;
        h.y = p.y;
        h.pup = H.plPup[p.view].get(p.pup);
        h.tgt = H.plTgt[p.view].get(p.tgt);
        pups[p.view] = h.pup;
        tgts[p.view] = h.tgt;
        if (h.tgt)
            tg.push_back(h.tgt);
        if (p.x != 0 || p.y != 0)
            pl.push_back(h);
    }
    for (int v = 0; v < s2nmc::kViews; ++v)
        if (!seen[v] && H.viewPid[v] >= 0)
        {
            H.viewPid[v] = -1;
            host_view_reset(v);
        }
    size_t bytes = 0;
    H.nPl = (int)pl.size();
    H.nPlMax = std::max(H.nPlMax, H.nPl);
    if (!pl.empty())
    {
        ag_update(tg.data(), (int)tg.size());
        dmg_update_views(tgts, pups);
        if (now - H.listAt >= nat_list_gap_s())
        {
            H.listAt = now;
            host_rebuild_mc(pl, now, me);
            anim_watch(pups[0], "puppet");
        }
        host_snapshot_mc(now, me, pl);
        for (int v = 0; v < s2nmc::kViews; ++v)
            bytes += H.outV[v].size();
        ++H.mcSnaps;
    }
    else
    {
        host_clear_sel();
    }
    tk_probe(me, now);
    host_stats(now, t0, bytes);
}
auto host_api_bin(int mode, uint64_t meA, double rx, double ry, double rz, uint64_t pupA, uint64_t tgtA,
                  std::string &bin_out) -> std::string
{
    X0_ASSERT_GAME_THREAD();
    (void)rz;
    bin_out.clear();
    if (mode != 1)
    {
        host_clear_sel();
        return std::string();
    }
    host_mode(false);
    if (!selftest())
        return std::string();
    double t0 = now_s(), now = t0;
    UObject *me = H.me.get(meA);
    auto meU = static_cast<uintptr_t>(meA);
    host_world_reset(me, meU);
    UObject *pup = H.pup.get(pupA);
    UObject *tgt = H.tgt.get(tgtA);
    ag_update(tgt);
    dmg_update(tgt, pup);
    std::string out;
    if (rx != 0 || ry != 0)
    {
        if (now - H.listAt >= nat_list_gap_s())
        {
            H.listAt = now;
            host_rebuild(rx, ry, now, me, pup, tgt);
            anim_watch(pup, "puppet");
        }
        out = host_snapshot_bin(now, me, pup, tgt, bin_out);
    }
    tk_probe(me, now);
    host_stats(now, t0, out.size() + bin_out.size());
    return out;
}
auto host_mc_api_bin(uint64_t meA, const std::vector<s2nat::Player> &in, std::string &bin_out) -> std::string
{
    bin_out.clear();
    host_mode(true);
    for (int v = 0; v < s2nmc::kViews; ++v)
        H.outV[v].clear();
    if (!selftest())
        return std::string();
    double t0 = now_s(), now = t0;
    UObject *me = H.me.get(meA);
    auto meU = static_cast<uintptr_t>(meA);
    host_world_reset(me, meU);
    std::vector<HPl> pl;
    std::vector<UObject *> tg;
    UObject *pups[s2nmc::kViews]{};
    UObject *tgts[s2nmc::kViews]{};
    bool seen[s2nmc::kViews] = {};
    for (const s2nat::Player &p : in)
    {
        if (p.view < 0 || p.view >= s2nmc::kViews || seen[p.view])
            continue;
        seen[p.view] = true;
        if (H.viewPid[p.view] != p.pid)
        {
            if (H.viewPid[p.view] >= 0)
                host_view_reset(p.view);
            H.viewPid[p.view] = p.pid;
        }
        HPl h;
        h.view = p.view;
        h.pid = p.pid;
        h.x = p.x;
        h.y = p.y;
        h.pup = H.plPup[p.view].get(p.pup);
        h.tgt = H.plTgt[p.view].get(p.tgt);
        pups[p.view] = h.pup;
        tgts[p.view] = h.tgt;
        if (h.tgt)
            tg.push_back(h.tgt);
        if (p.x != 0 || p.y != 0)
            pl.push_back(h);
    }
    for (int v = 0; v < s2nmc::kViews; ++v)
        if (!seen[v] && H.viewPid[v] >= 0)
        {
            H.viewPid[v] = -1;
            host_view_reset(v);
        }
    std::string nd;
    H.nPl = (int)pl.size();
    H.nPlMax = std::max(H.nPlMax, H.nPl);
    if (!pl.empty())
    {
        ag_update(tg.data(), (int)tg.size());
        dmg_update_views(tgts, pups);
        if (now - H.listAt >= nat_list_gap_s())
        {
            H.listAt = now;
            host_rebuild_mc(pl, now, me);
            anim_watch(pups[0], "puppet");
        }
        nd = host_snapshot_mc_bin(now, me, pl, bin_out);
        ++H.mcSnaps;
    }
    else
    {
        host_clear_sel();
    }
    tk_probe(me, now);
    host_stats(now, t0, nd.size() + bin_out.size());
    return nd;
}
auto host_stats(double now, double t0, size_t bytes) -> void
{
    double ms = (now_s() - t0) * 1000;
    H.snaps++;
    H.bytes += bytes;
    H.ms += ms;
    H.msmax = std::max(H.msmax, ms);
    if (now - H.at >= 10)
    {
        if (C.natlog)
        {
            int nDead = 0;
            double oldest = 0;
            for (auto &kv : H.sel)
                if (kv.second.dead)
                {
                    ++nDead;
                    oldest = std::max(oldest, now - kv.second.deadAt);
                }
            char b[640];
            snprintf(b, sizeof b,
                     "npc.host10 all=%d listed=%d sent_avg=%.1f looks=%d avg_b=%.0f snaps=%d avg_ms=%.2f max_ms=%.2f "
                     "no_fn=%d pe_fail=%d fixed=%d rand=%d vend=%d vend_rows=%d natvend=%d"
                     " natcb=%d combat=%d monts=%d mont_dyn=%d hits=%d m_avg_b=%.0f natmre=%d mre=%d",
                     H.nall, (int)H.order.size(), H.sent / (double)std::max(1, H.snaps), H.looks,
                     H.bytes / (double)std::max(1, H.snaps), H.snaps, H.ms / std::max(1, H.snaps), H.msmax, g_noFn,
                     g_peFail, H.nFixed, H.nRand, H.nVend, H.vendRows, C.natvend, C.natcb, H.combat, H.monts, H.montDyn,
                     H.hits, H.mBytes / (double)std::max(1, H.snaps), C.natmre, H.mRe);
            char bb6[200];
            snprintf(bb6, sizeof bb6, " natbullet=%d b_state=%s b_shots=%d b_sel=%d b_sent=%d b_read=%d b_off=%d",
                     C.natbullet, lf_q(g_bState).c_str(), g_bhShots, g_bhSel, g_bhSent, g_bhRead, g_bhOff);
            char bm[220];
            snprintf(bm, sizeof bm,
                     " natmut=%d cls=%d mut_list=%d mut_sent=%d offanim=%d offvb=%d off_on=%d off_back=%d natpark=%d "
                     "park_uids=%d park_lists=%d",
                     C.natmut, (int)g_cls.size(), H.nMut, H.nMutSent, C.offanim, C.offvb, H.offOn, H.offBack, C.natpark,
                     H.nNu, H.nuSent);
            char bg[200];
            snprintf(bg, sizeof bg, " natgait=%d mut_mb=%d,%d,%d,%d,%d,%d,%d", C.natgait, g_hMb[0], g_hMb[1], g_hMb[2],
                     g_hMb[3], g_hMb[4], g_hMb[5], g_hMb[6]);
            char ba[240];
            snprintf(ba, sizeof ba,
                     " natmab=%d mut_mon=%d mut_dyn=%d m_sent=%d m_re=%d inv=%d,%d,%d natcloak=%d cloak_cur=%d",
                     C.natmab, g_hmMon, g_hmDyn, g_hmSent, g_hmRe, g_hmInv[0], g_hmInv[1], g_hmInv[2], C.natcloak,
                     g_hmCur);
            char bq[160];
            snprintf(bq, sizeof bq, " natqg=%d qg_rows=%d qg_nu=%d qg_calls=%d qg_fail=%d", C.natqg, H.nQgRows, H.nQgNu,
                     g_qgCalls, g_qgFail);
            char bab[120];
            snprintf(bab, sizeof bab, " nabil=%d ab_tx=%d ab_rate=%d ab_skip=%d ab_dmg_skip=%d", s2nat::g_abilMask,
                     g_abTx, g_abTxRate, g_abTxSkip, g_abTxDmgSkip);
            logl(std::string(b) + " cov_sent=" + std::to_string(g_covSent) + " gen_sent=" + std::to_string(g_genSent) +
                 " wp_reread=" + std::to_string(g_wpReread) + bb6 + bm + bg + ba + bq + bab + " natrhost=" +
                 std::to_string(C.natrhost) + " rad_cm=" + std::to_string(std::lround(H.nr)) + " rad_src=" +
                 (H.rSrc == 1   ? "alife"
                  : H.rSrc == 2 ? "natr_fail"
                                : "natr") +
                 " natlooksec=" + std::to_string(C.natlooksec) + " natmutlook=" + std::to_string(C.natmutlook) +
                 " mut_looks=" + std::to_string(g_mutLookH) + " natfar=" + std::to_string(C.natfar) +
                 " dead_listed=" + std::to_string(nDead) + " dead_oldest_s=" + std::to_string(std::lround(oldest)) +
                 " natdeadall=" + std::to_string(C.natdeadall) + " dead_old=" + std::to_string(H.fd.nAll));
            g_mutLookH = 0;
            if (g_propLookups || g_propMisses)
            {
                std::string who;
                for (auto &[k, v] : g_propMissWho)
                {
                    if (!who.empty())
                        who += ",";
                    who += k + ":" + std::to_string(v);
                }
                logl(std::string("npc.props10 role=host lookups=") + std::to_string(g_propLookups) +
                     " hit=" + std::to_string(g_propHits) + " miss=" + std::to_string(g_propMisses) +
                     " who=" + (who.empty() ? std::string("none") : lf_q(who)));
                g_propLookups = g_propHits = g_propMisses = 0;
                g_propMissWho.clear();
            }
            if (C.natlegs)
            {
                char bl[260];
                snprintf(bl, sizeof bl,
                         " natmbh=%d hum_mb=%d,%d,%d,%d,%d,%d,%d no_sock=%d avg_us=%.1f max_us=%.1f calls=%d", C.natmbh,
                         g_hMbH[0], g_hMbH[1], g_hMbH[2], g_hMbH[3], g_hMbH[4], g_hMbH[5], g_hMbH[6], g_lgNoSock,
                         g_lgUs / std::max(1, g_lgCalls), g_lgUsMax, g_lgCalls);
                logl("npc.legs10 role=host on=" + std::to_string(C.natlegs) + " " + g_lgHost.text("host") + " " +
                     g_lgHostM.text("host_mut") + bl + " offscreen=" + std::to_string(g_lgOffH));
            }
            if (H.mc)
            {
                std::string m = "npc.mc10 role=host on=" + std::to_string(C.natmc) +
                                " players=" + std::to_string(H.nPl) + " max=" + std::to_string(H.nPlMax) +
                                " union=" + std::to_string(H.nUnion) + " aggro_tgts=" + std::to_string(g_agN) +
                                " snaps=" + std::to_string(H.mcSnaps);
                for (int v = 0; v < s2nmc::kViews; ++v)
                {
                    char vb[160];
                    snprintf(vb, sizeof vb, " v%d_list=%d v%d_sent_avg=%.1f v%d_avg_b=%.0f v%d_max_b=%zu", v,
                             (int)H.ordV[v].size(), v, H.mcN[v] / (double)std::max(1, H.mcSnaps), v,
                             H.mcBytes[v] / (double)std::max(1, H.mcSnaps), v, H.mcMax[v]);
                    m += vb;
                }
                logl(m);
            }
        }
        H.at = now;
        H.snaps = H.sent = H.looks = 0;
        H.bytes = 0;
        H.ms = H.msmax = 0;
        H.nMutSent = H.offOn = H.offBack = H.nuSent = 0;
        H.nQgRows = H.nQgNu = 0;
        std::fill(std::begin(g_hMb), std::end(g_hMb), 0);
        std::fill(std::begin(g_hMbH), std::end(g_hMbH), 0);
        g_lgHost.clear();
        g_lgHostM.clear();
        g_lgOffH = 0;
        g_lgNoSock = 0;
        g_lgUs = g_lgUsMax = 0;
        g_lgCalls = 0;
        g_hmMon = g_hmSent = g_hmDyn = g_hmCur = g_hmRe = 0;
        g_abTx = g_abTxRate = g_abTxSkip = g_abTxDmgSkip = 0;
        std::fill(std::begin(g_hmInv), std::end(g_hmInv), 0);
        H.combat = H.monts = H.montDyn = H.hits = H.mRe = 0;
        H.mBytes = 0;
        g_bhShots = g_bhSel = g_bhSent = g_bhRead = g_bhOff = 0;
        g_wpReread = 0;
        g_covSent = 0;
        g_genSent = 0;
        H.mcSnaps = 0;
        H.nPlMax = 0;
        for (int v = 0; v < s2nmc::kViews; ++v)
        {
            H.mcN[v] = 0;
            H.mcBytes[v] = 0;
            H.mcMax[v] = 0;
        }
    }
}
auto host_bullets(HSel &s, int64_t wnow, std::string &bb) -> void
{
    int64_t keep = (int64_t)(C.natbwin * 1000);
    while (!s.shots.empty() && wnow - s.shots.front().ms > keep)
        s.shots.erase(s.shots.begin());
    if (!C.natbullet)
    {
        s.shots.clear();
        return;
    }
    for (const HSel::HShot &sh : s.shots)
    {
        char t[64];
        snprintf(t, sizeof t, "b%d,%d,%lld,%d,%d,%d,%d,%d", s.uid, sh.seq, (long long)(wnow - sh.ms), sh.sx, sh.sy,
                 sh.sz, sh.f, sh.n);
        std::string e = t;
        for (int i = 0; i < 3 * sh.n; ++i)
        {
            e += ",";
            e += std::to_string(sh.d[i]);
        }
        if (!bb.empty())
            bb += ";";
        bb += e;
        ++g_bhSent;
    }
}
auto dmg_host_str(int v, int64_t wnow) -> std::string
{
    if (!g_ddDet || v < 0 || v >= s2nmc::kViews)
        return {};
    std::vector<std::string> logs;
    uint32_t sentN = 0;
    const int64_t keep = static_cast<int64_t>(C.natdwin * 1000.0);
    std::string out = s2n_nd::emit_host_nd(
        g_dd, v, wnow, GetTickCount64(), keep, C.natdmg != 0, [](int vv) { return s2x_nd_send_ok_view(vv); },
        [](uint32_t bi) { return w2u(FName(bi, 0u).ToString()); },
        [&](const s2n_nd::DHitPod &h, const std::string &bone) {
            const DRaw &r = h.r;
            s2x_nd_sent(r.f[0]);
            s2m_damage_nd_hit(v, r.atk, r.f[0], bone.c_str());
            if (C.natlog)
            {
                const int logN = ++g_ddLogN;
                if (logN <= 30 || logN % 50 == 0)
                {
                    char b[320];
                    snprintf(b, sizeof b,
                             "npc.dmg_host view=%d seq=%d dmg=%.2f armor=%.2f ap=%.2f bleed=%.2f bleed_ch=%.2f bone=%s "
                             "type=%u src=%u atk=0x%x n=%d",
                             v, h.seq, r.f[0], r.f[1], r.f[2], r.f[3], r.f[4], lf_q(bone).c_str(), (unsigned)r.ty,
                             (unsigned)r.src, r.atk, logN);
                    logs.emplace_back(b);
                }
            }
        },
        &sentN);
    if (sentN > 0)
        InterlockedExchangeAdd(&g_ddSentN, static_cast<LONG>(sentN));
    if (!logs.empty())
    {
        if (nola::diag::enabled())
            nola::diag::note("SYNC|dmg|nd", "host_send", now_s(), [&] {
                return std::string("npc.dmg_sync role=host view=") + std::to_string(v) +
                       " queued=" + std::to_string(logs.size()) + " len_b=" + std::to_string(out.size()) +
                       nola::time::st(wnow);
            });
    }
    for (auto &l : logs)
        logl(l);
    return out;
}
} // namespace s2nat_impl

using namespace s2nat_impl;

extern "C" void s2n_nat_host_view_reset(int view)
{
    host_view_reset(view);
}

namespace s2n_nat
{
uint64_t host_digest_uids()
{
    uint64_t h = 0;
    for (const auto &kv : s2nat_impl::H.byUid)
        h = s2m::digest::set_add(h, static_cast<uint32_t>(kv.first));
    return h;
}
} // namespace s2n_nat
