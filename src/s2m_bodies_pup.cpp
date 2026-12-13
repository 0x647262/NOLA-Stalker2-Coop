#include "nola_seh.h"
#include "s2m_bodies_internal.h"
#include "s2n_equip_raw.h"
#include <algorithm>

extern "C" uint64_t s2m_bodies_spawn_actor_none(const wchar_t *, double, double, double, double, double, double)
{
    return 0;
}
extern "C" bool s2m_bodies_redress_none(uint64_t, const char *)
{
    return false;
}
extern "C" bool s2m_bodies_redress_ex_none(uint64_t, const char *, const char *, bool, char *, int, int *, const char *)
{
    return false;
}
extern "C" bool s2m_bodies_body_picks_none(uint64_t, char *, int)
{
    return false;
}
#pragma comment(linker, "/alternatename:s2x_spawn_actor=s2m_bodies_spawn_actor_none")
#pragma comment(linker, "/alternatename:s2n_nat_redress=s2m_bodies_redress_none")
#pragma comment(linker, "/alternatename:s2n_nat_redress_ex=s2m_bodies_redress_ex_none")
#pragma comment(linker, "/alternatename:s2n_nat_body_picks=s2m_bodies_body_picks_none")

namespace s2m_bodies
{
namespace detail
{

double FL_dyn(const char *k, double d)
{
    return x0::fd(k, d);
}
std::string FS(const char *k)
{
    x0::Val v = x0::flag(k);
    if (v.k == x0::Val::nil)
        return "nil";
    if (v.k == x0::Val::f)
        return num(v.fv);
    return v.str();
}
int g_cv = 0;
int g_shN[x0::kMaxClients] = {};
bool g_inv = false;
bool multi()
{
    return x0::max_clients() > 1;
}
std::string lf_quote(std::string_view s)
{
    bool need = s.empty();
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return std::string(s);
    std::string out;
    out.reserve(s.size() + 2);
    out += '"';
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            out += '\\';
            out += (char)c;
        }
        else if (c < 0x20)
            out += ' ';
        else
            out += (char)c;
    }
    out += '"';
    return out;
}
void LOG(x0::LogLevel lvl, const std::string &s)
{
    if (g_inv && multi() && s.find(" pid=") == std::string::npos)
        x0::log(lvl, s + " pid=" + std::to_string(x0::view_pid(g_cv)));
    else
        x0::log(lvl, s);
}
void LOG(const std::string &s)
{
    LOG(x0::LogLevel::Info, s);
}
void LOG_LVL(uint8_t lv, const std::string &s)
{
    LOG(static_cast<x0::LogLevel>(lv), s);
}

std::wstring W(std::string_view s)
{
    std::wstring o;
    size_t i = 0;
    while (i < s.size())
    {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = c;
        int n = 0;
        if (c >= 0xF0)
        {
            cp = c & 0x07;
            n = 3;
        }
        else if (c >= 0xE0)
        {
            cp = c & 0x0F;
            n = 2;
        }
        else if (c >= 0xC0)
        {
            cp = c & 0x1F;
            n = 1;
        }
        i++;
        for (int k = 0; k < n && i < s.size(); k++, i++)
            cp = (cp << 6) | ((unsigned char)s[i] & 0x3F);
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            o += (wchar_t)(0xD800 + (cp >> 10));
            o += (wchar_t)(0xDC00 + (cp & 0x3FF));
        }
        else
            o += (wchar_t)cp;
    }
    return o;
}
std::string N8(const std::wstring &s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); i++)
    {
        uint32_t cp = (uint16_t)s[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size())
        {
            cp = 0x10000 + ((cp - 0xD800) << 10) + ((uint16_t)s[i + 1] - 0xDC00);
            i++;
        }
        if (cp < 0x80)
            o += (char)cp;
        else if (cp < 0x800)
        {
            o += (char)(0xC0 | (cp >> 6));
            o += (char)(0x80 | (cp & 0x3F));
        }
        else if (cp < 0x10000)
        {
            o += (char)(0xE0 | (cp >> 12));
            o += (char)(0x80 | ((cp >> 6) & 0x3F));
            o += (char)(0x80 | (cp & 0x3F));
        }
        else
        {
            o += (char)(0xF0 | (cp >> 18));
            o += (char)(0x80 | ((cp >> 12) & 0x3F));
            o += (char)(0x80 | ((cp >> 6) & 0x3F));
            o += (char)(0x80 | (cp & 0x3F));
        }
    }
    return o;
}

bool has(const Ref &r)
{
    return r.raw != nullptr;
}
bool valid(const Ref &r)
{
    return r.valid();
}
std::string strip_full(const std::string &f)
{
    size_t k = f.find(' ');
    if (k == std::string::npos || k == 0)
        return f;
    return f.substr(k + 1);
}
std::string sfull(const Ref &r)
{
    return strip_full(x0::full_name(r));
}
std::string nm(const Ref &r)
{
    return valid(r) ? x0::obj_name(r) : std::string("nulo");
}
std::string leaf_dot(const std::string &s)
{
    return lg::leaf_of(s, '.');
}
std::string ostr(const std::optional<int64_t> &v)
{
    return v ? lg::inum(*v) : std::string("nil");
}
std::string ostrd(const std::optional<double> &v)
{
    return v ? num(*v) : std::string("nil");
}

bool loc(const Ref &r, Vec3 &v)
{
    static x0::FastCall fc;
    return valid(r) && fc.call_v(r, L"K2_GetActorLocation", v);
}
bool rot(const Ref &r, Rot &o)
{
    static x0::FastCall fc;
    return valid(r) && fc.call_r(r, L"K2_GetActorRotation", o);
}
bool hide_actor(const Ref &r, bool h)
{
    return valid(r) && Call(r, L"SetActorHiddenInGame").b(L"bNewHidden", h).run();
}
void wake_audio(const Ref &r)
{
    if (!valid(r))
        return;
    Ref mesh;
    if (x0::prop<Ref>(r, "Mesh", mesh) && valid(mesh))
        x0::prop_set<bool>(mesh, "bPauseAnims", false);
    Ref k = x0::find_path(L"/Script/AkAudio.AkComponent");
    if (!valid(k))
        return;
    Call c(r, L"K2_GetComponentsByClass");
    c.o(L"ComponentClass", k);
    if (!c.run())
        return;
    for (const Ref &ak : c.rarr())
    {
        if (!valid(ak))
            continue;
        Call(ak, L"SetComponentTickEnabled").b(L"bEnabled", true).run();
        Call(ak, L"SetActive").b(L"bNewActive", true).b(L"bReset", false).run();
        Call(ak, L"SetOutputBusVolume").f(L"BusVolume", 1.0f).run();
    }
}
bool set_loc(const Ref &r, const Vec3 &v)
{
    return valid(r) &&
           Call(r, L"K2_SetActorLocation").v(L"NewLocation", v).b(L"bSweep", false).b(L"bTeleport", true).run();
}
bool set_yaw(const Ref &r, double yaw)
{
    static x0::FastCall fc;
    return valid(r) && fc.call_set_rot(r, L"K2_SetActorRotation", Rot{0, yaw, 0}, false);
}
bool set_collision(const Ref &r, bool on)
{
    return valid(r) && Call(r, L"SetActorEnableCollision").b(L"bNewActorEnableCollision", on).run();
}
bool no_collision(const Ref &r)
{
    return set_collision(r, false);
}
bool destroy_actor(const Ref &r)
{
    return valid(r) && x0::call0(r, L"K2_DestroyActor");
}
bool fcall(const Ref &r, const wchar_t *fn, float &out)
{
    if (!valid(r))
        return false;
    Call c(r, fn);
    if (!c.run())
        return false;
    out = c.rf();
    return true;
}
bool bcall(const Ref &r, const wchar_t *fn, bool &out)
{
    if (!valid(r))
        return false;
    Call c(r, fn);
    if (!c.run())
        return false;
    out = c.rb();
    return true;
}
Ref ocall(const Ref &r, const wchar_t *fn)
{
    return valid(r) ? x0::call_o(r, fn) : Ref{};
}
Ref pref(const Ref &r, const char *p)
{
    Ref o;
    if (valid(r) && x0::prop<Ref>(r, p, o) && valid(o))
        return o;
    return Ref{};
}
Ref mediator()
{
    return x0::find_path(L"/Script/Stalker2.Default__CppMediator");
}
std::optional<int64_t> guid_of(const Ref &o)
{
    Ref med = mediator();
    if (!valid(med) || !valid(o))
        return std::nullopt;
    Call c(med, L"GetGUID");
    c.o(L"Actor", o);
    if (!c.run())
        return std::nullopt;
    return c.ri();
}
bool destroy_model(int64_t uid)
{
    Ref ai2 = x0::first_of(L"CustomConsoleManagerAI2");
    return valid(ai2) && Call(ai2, L"XDestroyModel").i(L"UID", uid).run();
}
std::vector<Ref> comps(const Ref &o, const wchar_t *cls)
{
    Ref c = x0::find_path(cls);
    if (!valid(c) || !valid(o))
        return {};
    if (!x0::class_is_a(c, L"ActorComponent"))
    {
        x0::log_everyf(x0::LogLevel::Warn, "bodies.comps_nc", 300.0, "bodies.comps_not_component cls=%ls", cls);
        return {};
    }
    Call k(o, L"K2_GetComponentsByClass");
    k.o(L"ComponentClass", c);
    if (!k.run())
        return {};
    return k.rarr();
}
void t0_fix(const Ref &c)
{
    Call(c, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", Vec3{0, 0, 0})
        .r(L"NewRotation", Rot{0, 0, 0})
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    Call(c, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{1, 1, 1}).run();
}
Ref add_comp(const Ref &actor, const wchar_t *cls, bool manual)
{
    Ref k = x0::find_path(cls);
    if (!valid(k) || !valid(actor))
        return Ref{};
    Call c(actor, L"AddComponentByClass");
    c.o(L"Class", k).b(L"bManualAttachment", manual).b(L"bDeferredFinish", false);
    if (!c.run())
        return Ref{};
    Ref r = c.ro();
    if (valid(r) && x0::is_a(r, L"SceneComponent"))
        t0_fix(r);
    return r;
}
bool attach(const Ref &c, const Ref &parent, const std::string &sock)
{
    std::wstring ws = W(sock);
    return Call(c, L"K2_AttachToComponent")
        .o(L"Parent", parent)
        .n(L"SocketName", ws.c_str())
        .i(L"LocationRule", 2)
        .i(L"RotationRule", 2)
        .i(L"ScaleRule", 2)
        .b(L"bWeldSimulatedBodies", false)
        .run();
}

nola::StrMap<Ref> g_seqs;
nola::StrSet g_paMiss;
Ref asset(std::string_view path)
{
    std::wstring w = W(path);
    Ref a = x0::find_path(w.c_str());
    if (valid(a))
        return a;
    uint64_t p = s2x_load_asset(w.c_str());
    if (p)
        a = Ref::addr(p);
    if (!valid(a))
        a = x0::find_path(w.c_str());
    return valid(a) ? a : Ref{};
}
Ref seq_asset(std::string_view key, std::string_view path)
{
    auto it = g_seqs.find(key);
    if (it != g_seqs.end() && valid(it->second))
        return it->second;
    Ref q = asset(path);
    if (it != g_seqs.end())
        it->second = q;
    else
        g_seqs.emplace(std::string(key), q);
    return q;
}
St &S()
{
    static St s;
    return s;
}
Pl &V()
{
    return S().pl[g_cv];
}
Pl &VW(int v)
{
    return S().pl[v >= 0 && v < x0::kMaxClients ? v : 0];
}
void publish_keep_uids()
{
    // valid(), not has(): has() is only `raw != nullptr`, which stays true for a destroyed pawn.
    lg::KeepBody bodies[2 * x0::kMaxClients];
    size_t nb = 0;
    const St &st = S();
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        const Pl &pl = st.pl[v];
        bodies[nb++] = {valid(pl.pup.pawn), pl.pup.uid};
        bodies[nb++] = {valid(pl.tgt.pawn), pl.tgt.uid};
    }
    uint32_t uids[cgcmc::kMaxKeepUids];
    const size_t n = lg::keep_uid_collect(bodies, nb, uids, cgcmc::kMaxKeepUids);
    cgcmc::set_keep_uids(uids, n);
}
std::string pup_key(int v)
{
    return v == 0 ? std::string("pup") : "pup" + std::to_string(v);
}
bool is_body(const Ref &o)
{
    if (!has(o))
        return false;
    for (const Pl &p : S().pl)
        if ((has(p.pup.pawn) && o.same(p.pup.pawn)) || (has(p.tgt.pawn) && o.same(p.tgt.pawn)))
            return true;
    return false;
}
int body_view(const Ref &o, bool &isTgt)
{
    isTgt = false;
    if (!has(o))
        return -1;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        const Pl &p = S().pl[v];
        if (has(p.pup.pawn) && o.same(p.pup.pawn))
            return v;
        if (has(p.tgt.pawn) && o.same(p.tgt.pawn))
        {
            isTgt = true;
            return v;
        }
    }
    return -1;
}
bool other_spawning()
{
    bool sp[x0::kMaxClients];
    for (int v = 0; v < x0::kMaxClients; ++v)
        sp[v] = S().pl[v].pup.spawnAt.has_value() || S().pl[v].tgt.spawnAt.has_value();
    return !lg::spawn_turn(g_cv, sp, x0::kMaxClients);
}

bool owns_avatar()
{
    return x0::fs("avatarmode") == "npcpuppet" && FL("corepuppet", 0) == 1;
}
bool pm_vel()
{
    double m = FL("pupmove", 0);
    return (m == 1 || m == 3) && FL("pupanimbp", 0) == 1 && FL("nsmooth", 0) != 1;
}
Ref local_pawn()
{
    return x0::first_of(L"BP_Stalker2Character_C");
}
bool local_pos(Vec3 &v)
{
    return loc(local_pawn(), v);
}

bool remote_snap(lg::RSnap &r)
{
    const x0::Snap &s = x0::remote(g_cv);
    if (!s.ok || !s.has_pos)
        return false;
    r.seq = s.seq;
    r.x = s.x;
    r.y = s.y;
    r.z = s.z;
    r.vx = s.vx;
    r.vy = s.vy;
    r.yaw = s.yaw;
    if (s.t >= 0)
        r.t = s.t;
    else
        r.t.reset();
    r.recv = s.recv;
    return true;
}
std::optional<std::string> rpart(const char *tag)
{
    std::string o;
    if (x0::rpart(tag, o, g_cv))
        return o;
    return std::nullopt;
}
std::optional<std::string> remote_life()
{
    return lg::remote_life(rpart("L"));
}
// Record the remote's MV state (and yaw) at the time it was seen, so the animation can follow the
// interpolated position's delay. Off unless avanimd and nsmooth are on.
bool mv_delayed()
{
    return FL("avanimd", 0) == 1 && FL("nsmooth", 0) == 1;
}
void mv_feed(const lg::RSnap &r, double now)
{
    Pl &s = V();
    if (!mv_delayed())
    {
        if (s.mv.n)
            s.mv.clear();
        return;
    }
    s.mv.push(lg::mv_rec(now, lg::mv_parse(rpart("MV").value_or("")), r.yaw));
}
// The MV state to animate from now. `yaw` (when given) is replaced by the remote yaw of the same
// delayed instant. Falls back to the live state when the ring is off, empty or stale.
lg::Mv mv_view(double now, std::optional<double> *yaw)
{
    Pl &s = V();
    if (mv_delayed() && s.mv.n && now - s.mv.back()->t <= 1.0)
    {
        double D = 0;
        auto it = S().ns.k.find(pup_key(g_cv));
        if (it != S().ns.k.end())
            D = lg::anim_playout_delay_s(C, it->second.k);
        if (const lg::MvRec *e = s.mv.at(now - D))
        {
            if (yaw && e->yaw)
                *yaw = e->yaw;
            return lg::mv_unrec(*e);
        }
    }
    return lg::mv_parse(rpart("MV").value_or(""));
}
bool remote_sleeping()
{
    return lg::remote_sleeping(rpart("SL"));
}
bool remote_down()
{
    auto st = remote_life();
    return st && *st != "a";
}
bool remote_cine()
{
    auto &fv = S().ext.remote_cine_v;
    if (fv && (g_cv > 0 || multi()))
        return fv(g_cv);
    if (g_cv > 0)
        return false;
    auto &f = S().ext.remote_cine;
    return f ? f() : false;
}
bool local_cine()
{
    auto &f = S().ext.local_cine;
    return f ? f() : false;
}
bool any_cine()
{
    return remote_cine() || local_cine();
}
bool loot_pending()
{
    auto &f = S().ext.loot_pending;
    return f ? f() : false;
}
bool loot_body(const Ref &o)
{
    auto &f = S().ext.loot_body;
    return f ? f(o) : false;
}

bool body_ok(const Body &B)
{
    return valid(B.pawn);
}
bool body_held(const Body &B)
{
    if (FL("bodysafe", 1) == 1)
        return body_ok(B);
    return valid(B.pawn);
}
bool gate_open()
{
    return !(FL("bodysafe", 1) == 1 && !S().wg.open);
}
void body_lost()
{
    auto &w = S().wg;
    if (FL("bodysafe", 1) == 1 && w.since)
    {
        w.since = std::max(*w.since, x0::now());
        w.open = false;
    }
}

bool in_world(double x, double y, double z)
{
    return FL("kzsafe", 0) != 1 || x0::in_world(x, y, z);
}
bool remote_in(const lg::RSnap &r, const char *what)
{
    Pl &s = V();
    if (FL("kzsafe", 0) != 1 || x0::in_world(r.x, r.y, r.z))
    {
        if (s.kzOut)
        {
            s.kzOut = false;
            LOG(fmt("body.kzsafe act=return z=%.0f rejects=%d", r.z, s.kzN));
            s.kzN = 0;
        }
        return true;
    }
    s.kzN++;
    if (!s.kzOut)
    {
        s.kzOut = true;
        LOG(fmt("body.kzsafe act=out_of_world what=%s pos=%s,%s,%s killz=%s", what, num(r.x).c_str(), num(r.y).c_str(),
                num(r.z).c_str(), FS("killz").c_str()));
    }
    return false;
}
bool pawn_out(const Ref &o)
{
    if (FL("kzsafe", 0) != 1 || !x0::is_host() || !valid(o))
        return false;
    Vec3 q;
    if (!loc(o, q))
        return false;
    return !x0::in_world(q.x, q.y, q.z);
}

void far_hide(Far &F)
{
    if (valid(F.actor))
        hide_actor(F.actor, true);
    F.hidden = true;
    F.handoff = false;
}
// Throw the far body away so the next far entry rebuilds it from a fresh capture.
void far_drop(Far &F)
{
    if (valid(F.actor))
        destroy_actor(F.actor);
    F.actor.reset();
    F.main.reset();
    F.state.reset();
    F.hidden.reset();
    F.buildIdx = 0;
    F.rate = 1.0;
    F.retryAt = 0;
    F.handoff = false;
}
// `fromFar`: the far body was tracking the remote, so its velocity estimate is still current and
// the respawned puppet starts moving at the remote's speed instead of from rest; the far body's
// own smoothed position survives while it is still handing over.
void pup_smoother_reset(Pl &s, int v, bool fromFar)
{
    Body &P = s.pup;
    P.pos = lg::PupPos{};
    P.pmW.reset();
    P.lastT.reset();
    P.yaw.reset();
    if (!(fromFar && s.far.handoff))
        s.far.fp.has = false;
    if (!fromFar)
        s.rvel = lg::RVel{};
    s.mv.clear();
    s.sm = lg::SmStat{};
    s.nb = lg::NB{};
    S().ns.k.erase(pup_key(v));
}
bool lock_npc_flashlight(uint64_t pawnAddr)
{
    if (!pawnAddr)
        return false;
    __try
    {
        uint8_t *objData = *reinterpret_cast<uint8_t *const *>(pawnAddr + s2n::off::kObjData);
        if (!objData)
            return false;
        objData[s2n::off::kObjForceFlashOff] |= s2n::off::kObjForceFlashBit;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
bool read_fl_lights_on(uint64_t fcAddr, bool &outOn)
{
    if (!fcAddr)
        return false;
    __try
    {
        outOn = (*reinterpret_cast<const uint8_t *>(fcAddr + s2n::off::kFlLightsOn)) != 0;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
void aim_flash(const Body &P, int view)
{
    const x0::Snap &snap = x0::remote(view);
    Rot r{snap.has_pt ? snap.pt : 0.0, P.yawF.value_or(P.yaw.value_or(0.0)), 0.0};
    auto set_rot = [&](const Ref &c) {
        if (valid(c))
            Call(c, L"K2_SetWorldRotation").r(L"NewRotation", r).b(L"bSweep", false).b(L"bTeleport", true).run();
    };
    set_rot(P.flSpot);
    set_rot(P.flExtra);
    set_rot(P.flBeam);
}
void pup_flash_reset(Body &B)
{
    B.flComp.reset();
    B.flSpot.reset();
    B.flExtra.reset();
    B.flBeam.reset();
    B.flMesh.reset();
    B.flFor.reset();
    B.flOn = false;
    B.flLocked = false;
    B.flFallback = false;
    B.flHadComp = false;
    B.flEmRetryAt = 0;
    B.flRedressAt = 0;
    B.flBindAt = 0;
    B.flFirstAt = 0;
    B.flStateLogAt = 0;
    B.flRebindLogAt = 0;
    B.flEmLogAt = 0;
}
void pup_flash_clear(Body &B)
{
    if (valid(B.pawn) && (valid(B.flComp) || valid(pref(B.pawn, "FlashlightComponent"))))
    {
        if (B.flOn)
            S().hl.off++;
        x0::call0(B.pawn, L"ForceTurnOffFlashlight");
    }
    pup_flash_reset(B);
}
void kz_hold()
{
    Pl &s = V();
    Body &P = s.pup;
    if (has(P.pawn) && !P.hidden && valid(P.pawn))
    {
        P.hidden = true;
        hide_actor(P.pawn, true);
    }
    if (P.flOn || has(P.flComp) || has(P.flFor) || P.flLocked)
        pup_flash_clear(P);
    if (has(s.far.actor) && !s.far.hidden.value_or(false))
        far_hide(s.far);
}

bool human_class(const Ref &ai)
{
    return valid(ai) && x0::is_a(ai, L"AnimInstanceHuman");
}
bool human_anim(const Ref &pawn)
{
    Ref mesh = pref(pawn, "Mesh");
    if (!valid(mesh))
        return false;
    Call m(mesh, L"GetAnimationMode");
    if (!m.run() || m.ri() != 0)
        return false;
    Ref ai = ocall(mesh, L"GetAnimInstance");
    return human_class(ai);
}
Ref pm_ai(const Body &P)
{
    Ref mesh = pref(P.pawn, "Mesh");
    Ref ai = ocall(mesh, L"GetAnimInstance");
    return valid(ai) ? ai : Ref{};
}

void destroy_comp_item(const Ref &c)
{
    if (x0::is_a(c, L"NiagaraComponent"))
        x0::call0(c, L"Deactivate");
    Call(c, L"K2_DestroyComponent").o(L"Object", c).run();
}

void comp_no_coll(const Ref &c)
{
    if (!valid(c))
        return;
    if (x0::is_a(c, L"PrimitiveComponent"))
    {
        Call(c, L"SetCollisionEnabled").i(L"NewType", 0).run();
        Call(c, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
    }
    destroy_comp_item(c);
}

void pup_pda_clear(Body &B)
{
    B.pda = lg::LhRx{};
    if (B.acSt && lg::pd_is(*B.acSt))
    {
        B.acSt.reset();
        B.acTok.reset();
        B.acUntil = 0;
        B.acRel = nullptr;
    }
    if (has(B.pdaComp))
    {
        comp_no_coll(B.pdaComp);
        B.pdaComp.reset();
    }
}

void pup_inj_clear(Body &B)
{
    if (has(B.injComp))
    {
        comp_no_coll(B.injComp);
        B.injComp.reset();
    }
    B.injMon.reset();
}

void pup_rev_stop(Body &B, bool stopMontage = true)
{
    if (stopMontage && B.revAnim && valid(B.pawn) && valid(B.revMon))
    {
        Ref ai = pm_ai(B);
        if (valid(ai))
            Call(ai, L"Montage_Stop").f(L"InBlendOutTime", 0.2f).o(L"Montage", B.revMon).run();
    }
    B.revAnim = false;
    B.revUntil = 0.0;
    B.revMon.reset();
    pup_inj_clear(B);
}

void pup_mute_bark(Body &B, bool mute)
{
    if (!valid(B.pawn))
    {
        B.wdBarkMuted = false;
        return;
    }
    if (!mute && !B.wdBarkMuted)
        return;
    std::vector<Ref> spks = comps(B.pawn, L"/Script/Stalker2.AkVoiceoverSpeakerComponent");
    // VoiceoverSpeechComponent is a UObject, not a UActorComponent: K2_GetComponentsByClass AVs on it.
    for (const Ref &vc : x0::all_of(L"VoiceoverSpeechComponent", 1.5))
    {
        Ref spk = pref(vc, "AkVoiceoverSpeakerComponent");
        if (valid(spk) && ocall(spk, L"GetOwner").same(B.pawn))
            spks.push_back(spk);
    }
    for (const Ref &spk : spks)
    {
        if (!valid(spk))
            continue;
        if (mute)
            x0::call0(spk, L"Stop");
        Call(spk, L"SetOutputBusVolume").f(L"BusVolume", mute ? 0.0f : 1.0f).run();
    }
    B.wdBarkMuted = mute;
}

bool read_whc_hold_seh(const uint8_t *p, float &out)
{
    __try
    {
        float v = *reinterpret_cast<const float *>(p + 0x250);
        if (!(v >= 0.05f && v <= 30.0f))
            return false;
        out = v;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool write_whc_hold_seh(uint8_t *p, float val)
{
    __try
    {
        float cur = *reinterpret_cast<const float *>(p + 0x250);
        if (!(cur >= 0.05f && cur <= 30.0f))
            return false;
        *reinterpret_cast<float *>(p + 0x250) = val;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

void whc_apply_hold(Body &P, const Ref &whc)
{
    if (!valid(whc))
        return;
    float base = 0.0f;
    bool got = x0::prop<float>(whc, "InteractionProgressFillTimeInSeconds", base);
    if (!got && x0::is_a(whc, L"HoldComponent") && whc.get())
        got = read_whc_hold_seh(reinterpret_cast<const uint8_t *>(whc.get()), base);
    if (P.wdBaseHoldSecs <= 0.0 && got && base >= 0.05f && base <= 30.0f)
        P.wdBaseHoldSecs = (double)base;
    const double ov = FL("revholdsecs", 0.0);
    const float want =
        ov > 0.0 ? std::clamp((float)ov, 0.2f, 15.0f) : (float)(P.wdBaseHoldSecs > 0.0 ? P.wdBaseHoldSecs : 1.0);
    if (!x0::prop_set<float>(whc, "InteractionProgressFillTimeInSeconds", want) && x0::is_a(whc, L"HoldComponent") &&
        whc.get())
        write_whc_hold_seh(reinterpret_cast<uint8_t *>(whc.get()), want);
}

void pup_wounded_iso(Body &P, bool on)
{
    if (!on)
    {
        P.wdPromptReady = false;
        if (valid(P.whc))
            Call(P.whc, L"SetInteractionActive").b(L"bActive", false).run();
        if (valid(P.pawn))
        {
            for (const char *cn : {"CapsuleComponent", "Mesh"})
            {
                Ref pc = pref(P.pawn, cn);
                if (valid(pc))
                {
                    Call(pc, L"SetCollisionEnabled").i(L"NewType", 0).run();
                    Call(pc, L"SetCollisionResponseToAllChannels").i(L"NewResponse", 0).run();
                }
            }
            no_collision(P.pawn);
        }
        P.whc.reset();
        return;
    }
    if (!valid(P.pawn))
        return;
    Ref whc = pref(P.pawn, "WoundedHoldComponent");
    if (!valid(whc))
        return;
    P.whc = whc;
    for (const Ref &ic : comps(P.pawn, L"/Script/Stalker2.InteractionComponent"))
    {
        if (valid(ic) && !ic.same(whc))
            Call(ic, L"SetInteractionActive").b(L"bActive", false).run();
    }
    for (const Ref &pc : comps(P.pawn, L"/Script/Engine.PrimitiveComponent"))
    {
        if (!valid(pc))
            continue;
        Call(pc, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
        Call(pc, L"SetCollisionResponseToAllChannels").i(L"NewResponse", 0).run();
    }
    for (const char *cn : {"CapsuleComponent", "Mesh"})
    {
        Ref pc = pref(P.pawn, cn);
        if (valid(pc))
        {
            Call(pc, L"SetCollisionEnabled").i(L"NewType", 1).run();
            Call(pc, L"SetCollisionResponseToChannel").i(L"Channel", 15).i(L"NewResponse", 2).run();
        }
    }
    set_collision(P.pawn, true);
    whc_apply_hold(P, whc);
    Call(whc, L"SetInteractionActive").b(L"bActive", true).run();
    P.wdPromptReady = true;
}

bool whc_transform_locked(const Body &P, double now)
{
    if (!(P.wd || P.wdHealed) || !valid(P.pawn))
        return false;
    if (now < P.wdHealUntil)
        return true;
    if (valid(P.whc))
    {
        Ref cur = pref(P.whc, "CurrentInteractingActor");
        if (valid(cur))
            return true;
    }
    return false;
}

void destroy_wcomps(Body &B)
{
    for (auto it = B.wcomps.rbegin(); it != B.wcomps.rend(); ++it)
        if (valid(*it) && (!valid(B.pawn) || ocall(*it, L"GetOwner").same(B.pawn)))
            destroy_comp_item(*it);
    for (auto it = B.oldW.rbegin(); it != B.oldW.rend(); ++it)
        if (valid(*it) && valid(B.pawn) && ocall(*it, L"GetOwner").same(B.pawn))
            destroy_comp_item(*it);
    B.wcomps.clear();
    B.wsComp.reset();
    B.oldW.clear();
    B.wHidList.clear();
    B.wHidSeen = 0;
    B.wHid = false;
}

// The third-person weapon, its attachments and a held detector hang off the puppet's mesh sockets, so
// a downed peer keeps a floating gun beside the body for the whole fall/wake cycle. Only the components
// this pass actually turned invisible are listed for restore, so props the builder already hid (ammo
// shells, unloaded attachments) keep their own state.
void pup_wpn_vis(Body &P, double now)
{
    lg::WdWpn st = lg::wd_wpn_step(P.wd, P.wdOut, now, P.wdHealUntil, P.wHid, FL("paeqt", 0.8));
    // Both SetHiddenInGame and SetVisibility have to be cleared on restore: the ladder path hides
    // through SetHiddenInGame, while the builder hides loaded ammo statics through SetVisibility.
    auto hide_comp = [&](const Ref &c) {
        if (!valid(c))
            return false;
        bool vis = true;
        if (!bcall(c, L"IsVisible", vis) || !vis)
            return false;
        Call(c, L"SetHiddenInGame").b(L"NewHidden", true).b(L"bPropagateToChildren", true).run();
        if (!Call(c, L"SetVisibility").b(L"bNewVisibility", false).b(L"bPropagateToChildren", true).run())
            return false;
        P.wHidList.push_back(c);
        return true;
    };
    if (st.hide)
    {
        const bool enter = !P.wHid;
        if (P.hidden)
        {
            // The whole puppet is hidden (away, cutscene, overlap), so its props are not on screen
            // either: nothing to record yet, and the next visible frame rescans and hides them.
            P.wHid = true;
            P.wHidSeen = 0;
            return;
        }
        std::vector<uint64_t> addrs;
        addrs.reserve(P.wcomps.size() + 1);
        for (const Ref &c : P.wcomps)
            if (valid(c))
                addrs.push_back(c.address());
        if (valid(P.wsComp) && std::find(addrs.begin(), addrs.end(), P.wsComp.address()) == addrs.end())
            addrs.push_back(P.wsComp.address());
        const uint64_t sig = lg::wpn_addr_sig(addrs);
        // A rebuild installs fresh meshes; the component count alone is not proof that the ones in
        // hand are the components already hidden, so re-scan whenever the address signature moves.
        if (!enter && P.wHidSeen == sig)
            return;
        int n = 0;
        for (const Ref &c : P.wcomps)
            if (hide_comp(c))
                ++n;
        if (valid(P.wsComp))
        {
            bool inList = false;
            for (const Ref &c : P.wcomps)
                inList = inList || (valid(c) && c.same(P.wsComp));
            if (!inList && hide_comp(P.wsComp))
                ++n;
        }
        P.wHidSeen = sig;
        P.wHid = true;
        if (enter || n)
        {
            P.wHidN++;
            LOG(fmt("body.puppet_wpn_hide act=hide parts=%d down=%d wake=%d heal_s=%.1f n=%d", n, P.wd ? 1 : 0,
                    P.wdOut ? 1 : 0, std::max(0.0, P.wdHealUntil - now), P.wHidN));
        }
        return;
    }
    if (!P.wHid)
        return;
    for (const Ref &c : P.wHidList)
        if (valid(c))
        {
            Call(c, L"SetHiddenInGame").b(L"NewHidden", false).b(L"bPropagateToChildren", true).run();
            Call(c, L"SetVisibility").b(L"bNewVisibility", true).b(L"bPropagateToChildren", true).run();
        }
    const int n = (int)P.wHidList.size();
    P.wHidList.clear();
    P.wHidSeen = 0;
    P.wHid = false;
    const std::string fam = P.wstr ? lg::pa_famc(C, *P.wstr) : std::string();
    std::optional<std::string> eq;
    if (st.equip)
        eq = lg::wd_wpn_equip(C, fam);
    if (eq)
    {
        P.eqSt = *eq;
        P.eqUntil = st.until;
    }
    LOG(fmt("body.puppet_wpn_show act=show parts=%d fam=%s equip=%s stand=%d", n, fam.empty() ? "nil" : fam.c_str(),
            eq ? eq->c_str() : "none", st.equip ? 1 : 0));
}

void drop_body(Body &B)
{
    pup_flash_reset(B);
    pup_pda_clear(B);
    pup_rev_stop(B, false);
    pup_wounded_iso(B, false);
    pup_mute_bark(B, false);
    B.pawn.reset();
    B.path.reset();
    B.setup = false;
    B.ref.reset();
    B.state.reset();
    B.pos = lg::PupPos{};
    if (FL("pupwfree", 1) == 1)
        B.oldW.insert(B.oldW.end(), B.wcomps.begin(), B.wcomps.end());
    B.rlAmmo = false;
    B.wcomps.clear();
    B.wsComp.reset();
    B.wstr.reset();
    B.pendFam.clear();
    B.wskel.clear();
    B.wrlPath.clear();
    B.wrlSlot.clear();
    B.wrlMon.reset();
    B.wrlUntil = 0;
    B.det.reset();
    B.art.reset();
    B.eqStr.reset();
    B.armorGen.clear();
    B.armorKey.clear();
    B.armorPicks.clear();
    B.armorList.clear();
    B.eqLatch = lg::EqLatch{};
    B.parts = lg::PartWatch{};
    B.armorTryAt = 0;
    B.armorFails = 0;
    B.spawnAt.reset();
    B.hasBefore = false;
    B.before.clear();
    B.pendSeen.clear();
    B.asks = 0;
    B.rounds.reset();
    B.gaveUp = false;
    B.retryAt = 0;
    B.adoptOnly = false;
    B.findAt = 0;
    B.askedAt.reset();
    B.hasSx = false;
    B.force = false;
    B.uid.reset();
    B.hidden = false;
    B.closeHide = false;
    B.tgtNoColl = false;
    B.tgtCapFor.reset();
    B.tgtMeshFor.reset();
    B.tgtPoseFor.reset();
    B.tgtPoseMesh.reset();
    B.tgtHh0 = 0;
    B.tgtMeshZ = 0;
    B.tgtCrAt = 0;
    B.tgtCrDz = 0;
    B.tgtHitAt = 0;
    B.tgtPoseAt = 0;
    B.tgtHitParts = 0;
    B.tgtPoseN = 0;
    B.tgtPoseOk = false;
    B.tgtMon.reset();
    B.tgtMonAI = 0;
    B.tgtPosePosAt = 0;
    B.tgtBoneAt = 0;
    B.tgtHbFor.clear();
    B.wHid = false;
    B.wHidSeen = 0;
    B.wHidN = 0;
    B.wHidList.clear();
    B.tgtCrouch.reset();
    B.abpFor.reset();
    B.naFor.reset();
    B.uroFor.reset();
    B.uroMesh.reset();
    B.nullMeshAt.reset();
    B.pm = Pm{};
    B.wdFor.reset();
    B.wd = false;
    B.wdOut = false;
    B.wdGod = false;
    B.wdPromptReady = false;
    B.wdHealed = false;
    B.wdBaseHoldSecs = 0.0;
    B.wdHealUntil = 0.0;
    B.whc.reset();
    B.sleepAnim = false;
    B.sleepFail = false;
    B.sleepMon.reset();
    B.lnFor.reset();
    B.vzMesh.reset();
    B.kidMesh = 0;
    B.vzOn = false;
    B.vzCur = 0;
    B.yawF.reset();
    B.yawSent.reset();
    B.yawFor.reset();
    publish_keep_uids();
}

int quests_pending_seh(const uint8_t *p)
{
    __try
    {
        if (!*reinterpret_cast<void *const *>(p + 0x580))
            return 0;
        return *reinterpret_cast<const int32_t *>(p + 0x588) - *reinterpret_cast<const int32_t *>(p + 0x5b4);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
int quests_pending()
{
    x0::Ref m = x0::first_of(L"ScenarioManager");
    auto *p = reinterpret_cast<const uint8_t *>(m.get());
    if (!p)
        return -1;
    return quests_pending_seh(p);
}

__declspec(noinline) bool body_proto_sid_seh(uintptr_t pawn, char *out, int cap)
{
    if (out && cap > 0)
        out[0] = 0;
    if (pawn < s2n::off::kMinValidPtr || !out || cap <= 1)
        return false;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (base < s2n::off::kMinValidPtr)
        return false;
    __try
    {
        const uintptr_t core = s2n::equip_raw::pawn_core_unchecked(pawn);
        if (!core)
            return false;
        const int32_t handle = *reinterpret_cast<const volatile int32_t *>(core + s2n::off::kObjProtoSid);
        return s2n::equip_raw::sid_read_ascii_unchecked(base + s2n::off::kGlobStrTab, handle, out, cap, true) > 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        out[0] = 0;
        return false;
    }
}

bool body_gate()
{
    St &s = S();
    if (FL("bodysafe", 1) != 1)
        return true;
    Gate &G = s.wg;
    double now = x0::now();
    std::optional<std::string> key;
    Ref pw = local_pawn();
    if (valid(pw))
    {
        if (!pw.same(G.lastPw))
        {
            G.lastPw = pw;
            G.lastKey = lg::inum((int64_t)pw.address()) + "|" + x0::full_name(pw);
        }
        key = G.lastKey;
    }
    else
    {
        G.lastPw.reset();
        G.lastKey.clear();
    }
    auto drop = [&](const std::string &why, bool destroy = false) {
        bool had = false;
        std::vector<uint64_t> destroyedAddrs;
        for (Pl &p : s.pl)
        {
            Body &P = p.pup;
            Body &T = p.tgt;
            Far &F = p.far;
            had = had || has(P.pawn) || has(T.pawn) || P.spawnAt || T.spawnAt || has(F.actor);
            if (destroy)
            {
                if (valid(T.pawn))
                    destroyedAddrs.push_back(T.pawn.address());
                if (valid(P.pawn))
                    destroyedAddrs.push_back(P.pawn.address());
                if (valid(F.actor))
                    destroyedAddrs.push_back(F.actor.address());
                body_remove(T, "target");
                body_remove(P, "puppet");
                if (valid(F.actor))
                    destroy_actor(F.actor);
            }
            drop_body(P);
            drop_body(T);
            P.lastSpawn.reset();
            T.lastSpawn.reset();
            F.actor.reset();
            F.main.reset();
            F.buildIdx = 0;
            F.on = false;
            F.hidden.reset();
        }
        if (destroy)
            G.tp.on_teleport(now, FL("bodywait", 5), destroyedAddrs);
        else
            G.tp.clear();
        LOG(fmt("body.gate_drop why=%s destroy=%d had=%d", lf_quote(why).c_str(), destroy ? 1 : 0, had ? 1 : 0));
    };
    if (key != G.key)
    {
        if (G.key)
            drop(key ? "pawn_changed" : "pawn_gone");
        G.key = key;
        if (key)
            G.since = now;
        else
            G.since.reset();
        G.lp.reset();
        lg::hold_arm(G.hold, key.has_value() && FL("qhold", 1) == 1, now);
    }
    double tp = FL("tpdrop", 5000);
    if (key && tp > 0 && m01::tplg::tpdrop_allowed(x0::is_host(), s2m_travel_cine_on(), s2m_travel_remote_cine()))
    {
        Vec3 q;
        if (loc(pw, q))
        {
            if (G.lp)
            {
                double dx = q.x - G.lp->first, dy = q.y - G.lp->second;
                if (dx * dx + dy * dy > tp * tp)
                {
                    drop(fmt("teleport_%.0fm", std::sqrt(dx * dx + dy * dy) / 100), true);
                    G.since = now;
                }
            }
            G.lp = std::make_pair(q.x, q.y);
        }
    }
    bool goneBusy = false;
    const bool wantGone = G.tp.goneUntil.has_value();
    const bool wantLate = G.tp.should_scan_late(now);
    if (wantGone || wantLate)
    {
        const auto humans = x0::all_of(L"BP_AI_Human_C", 0.5);
        if (wantGone)
        {
            std::unordered_set<uint64_t> stillValid;
            for (const Ref &o : humans)
                if (valid(o))
                    stillValid.insert(o.address());
            goneBusy = G.tp.gone_busy(now, stillValid);
        }
        if (wantLate)
        {
            for (const Ref &o : humans)
            {
                if (!G.tp.can_kill_late())
                    break;
                if (!valid(o))
                    continue;
                const uint64_t addr = o.address();
                const bool ownBody = is_body(o);
                const bool natOwn = s2n_nat_is_own(addr);
                const bool story = s2m_story_npc(addr, nullptr, 0);
                if (ownBody || natOwn || story)
                    continue;
                char sidBuf[128] = {};
                const bool sidOk = body_proto_sid_seh(static_cast<uintptr_t>(addr), sidBuf, sizeof sidBuf);
                double mh = 0.0;
                const bool hpOk = !sidOk && max_hp(o, mh);
                if (!m01::tplg::tpkill_match(ownBody, natOwn, story, sidOk, sidBuf, hpOk, mh))
                    continue;
                const bool dok = destroy_actor(o);
                G.tp.note_late_kill();
                LOG(fmt("body.tpkill_late ok=%d killed=%d sid=%s hp=%.0f name=%s", dok ? 1 : 0, G.tp.lateKilled,
                        sidOk ? lf_quote(sidBuf).c_str() : "-", mh, lf_quote(x0::obj_name(o)).c_str()));
            }
        }
    }
    bool stable = key.has_value() && !goneBusy && now - G.since.value_or(now) >= FL("bodywait", 5);
    if (G.hold.held)
    {
        std::string m = lg::hold_step(G.hold, FL("qhold", 1) == 1, stable, stable ? quests_pending() : 0, now,
                                      FL("qholdmax", 300), FL("qholdstall", 8));
        if (!m.empty())
            LOG(m);
    }
    bool open = stable && !G.hold.held;
    if (open && !G.open)
        LOG(fmt("body.gate_open wait_s=%d", (int)FL("bodywait", 5)));
    G.open = open;
    return open;
}

int pup_num(const Ref &o)
{
    std::string n = x0::obj_name(o);
    size_t k = n.size();
    while (k > 0 && n[k - 1] >= '0' && n[k - 1] <= '9')
        k--;
    if (k == n.size())
        return 0;
    return std::atoi(n.c_str() + k);
}
bool max_hp(const Ref &o, double &mh)
{
    float f = 0;
    if (!fcall(o, L"GetMaxHP", f))
        return false;
    mh = f;
    return true;
}
// Adopts a body pawn near the local player, or, while a spawn is pending, near the point it was asked
// for: the player may have run on by the time the pawn is realised. `rej` counts why candidates fell out.
Ref pup_find(Body &P, const Vec3 &lp, double lo, double hi, lg::FindRej *rej)
{
    Ref best;
    bool bNew = false;
    int bNum = 0;
    double r = FL("pupadoptr", 5000);
    const bool anchored = P.spawnAt && P.hasSx;
    for (const Ref &o : x0::all_of(L"Pawn"))
    {
        if (!valid(o) || o.same(P.pawn) || is_body(o))
            continue;
        std::string full = x0::full_name(o);
        if (full.find("BP_AI_Human_C") == std::string::npos)
            continue;
        if (rej)
            rej->cand++;
        double mh;
        if (!max_hp(o, mh) || mh < lo || mh > hi)
        {
            if (rej)
                rej->hp++;
            continue;
        }
        bool alive = false;
        if (!bcall(o, L"IsAlive", alive) || !alive)
        {
            if (rej)
                rej->alive++;
            continue;
        }
        if (P.bad.count(strip_full(full)))
        {
            if (rej)
                rej->bad++;
            continue;
        }
        if (!valid(pref(o, "Mesh")))
        {
            if (rej)
                rej->mesh++;
            continue;
        }
        Vec3 q;
        if (!loc(o, q))
        {
            if (rej)
                rej->mesh++;
            continue;
        }
        if (!lg::adopt_in_range(q.x, q.y, lp.x, lp.y, r, anchored, P.sx, P.sy, lg::kAdoptAnchorR))
        {
            if (rej)
                rej->dist++;
            continue;
        }
        bool isNew = !(P.hasBefore && P.before.count(full));
        int n = pup_num(o);
        if (!has(best) || (isNew && !bNew) || (isNew == bNew && n < bNum))
        {
            best = o;
            bNew = isNew;
            bNum = n;
        }
    }
    return best;
}

void pup_spawn(Body &P, const lg::RSnap &r, const Vec3 &lp, double now, const char *sid, double lo, double hi,
               const char *tag)
{
    bool isPup = std::string(tag) == "puppet";
    bool adopt = isPup && FL("pupadopt", 1) == 1;
    if (P.spawnAt)
    {
        if (now < *P.spawnAt)
            return;
        Ref best;
        bool bdSet = false;
        double bd = 0;
        lg::FindRej rej;
        if (adopt)
        {
            best = pup_find(P, lp, lo, hi, &rej);
            bdSet = true;
            bd = 0;
        }
        // Once per ask: where the player and the spawn point are and why candidates were refused, at
        // the first poll, at 5 s and at timeout.
        const double askAge = now - P.askedAt.value_or(now);
        const int diagPhase = P.spawnDiag == 0 ? 1 : (P.spawnDiag == 1 && askAge >= 5.0 ? 2 : 0);
        auto spawn_diag = [&](const char *phase) {
            if (!adopt)
                return;
            LOG(fmt("body.spawn_poll kind=%s phase=%s found=%d age_s=%.1f lp=%.0f,%.0f spawn=%.0f,%.0f "
                    "lp_to_spawn_cm=%.0f %s",
                    tag, phase, has(best) ? 1 : 0, askAge, lp.x, lp.y, P.sx, P.sy,
                    std::sqrt((lp.x - P.sx) * (lp.x - P.sx) + (lp.y - P.sy) * (lp.y - P.sy)), rej.str().c_str()));
        };
        if (diagPhase)
        {
            P.spawnDiag = diagPhase;
            spawn_diag(diagPhase == 1 ? "first" : "5s");
        }
        if (!bdSet)
        {
            for (const Ref &o : x0::all_of(L"Pawn"))
            {
                if (!valid(o) || is_body(o))
                    continue;
                std::string full = x0::full_name(o);
                if (P.before.count(full) || full.find("BP_AI_Human_C") == std::string::npos)
                    continue;
                double mh;
                if (!max_hp(o, mh) || mh < lo || mh > hi)
                    continue;
                Vec3 q;
                if (!loc(o, q))
                    continue;
                double d = (q.x - P.sx) * (q.x - P.sx) + (q.y - P.sy) * (q.y - P.sy);
                if (d < 800.0 * 800.0 && (!bdSet || d < bd))
                {
                    best = o;
                    bd = d;
                    bdSet = true;
                }
            }
        }
        if (!has(best) || !valid(best))
        {
            if (P.adoptOnly)
            {
                P.adoptOnly = false;
                P.spawnAt.reset();
                P.hasBefore = false;
                P.before.clear();
                return;
            }
            double win = adopt ? FL("pupwin", 60) : 20;
            if (now - P.askedAt.value_or(now) < win)
            {
                P.spawnAt = lg::next_spawn_poll(P.askedAt.value_or(now), now);
                return;
            }
            spawn_diag("timeout");
            P.spawnAt.reset();
            P.hasBefore = false;
            P.before.clear();
            P.retryAt = now + 10;
            LOG(fmt("body.spawn_timeout kind=%s wait_s=%s asks=%lld", tag,
                    (adopt ? FS("pupwin") : std::string("20")).c_str(), (long long)P.asks));
            return;
        }
        bool adoptOnly = P.adoptOnly;
        std::optional<double> askedAt = P.askedAt;
        P.adoptOnly = false;
        P.spawnAt.reset();
        P.hasBefore = false;
        P.before.clear();
        P.asks = 0;
        P.gaveUp = false;
        P.rounds.reset();
        std::string full = x0::full_name(best);
        P.path = strip_full(full);
        P.pawn = best;
        P.state.reset();
        P.hidden = false;
        P.pos = lg::PupPos{};
        P.yaw.reset();
        P.wstr.reset();
        P.pendFam.clear();
        P.det.reset();
        P.art.reset();
        P.eqStr.reset();
        P.armorGen.clear();
        P.armorKey.clear();
        P.armorPicks.clear();
        P.armorList.clear();
        P.eqLatch = lg::EqLatch{};
        P.armorTryAt = 0;
        P.armorFails = 0;
        P.parts = lg::PartWatch{};
        if (isPup)
            lg::parts_arm(P.parts, now, true);
        P.tgtCrouch.reset();
        int freed = 0;
        if (FL("pupwfree", 1) == 1)
            P.oldW.insert(P.oldW.end(), P.wcomps.begin(), P.wcomps.end());
        P.rlAmmo = false;
        for (auto it = P.oldW.rbegin(); it != P.oldW.rend(); ++it)
            if (valid(*it) && ocall(*it, L"GetOwner").same(best))
            {
                destroy_comp_item(*it);
                freed++;
            }
        if (freed)
            LOG(fmt("body.puppet_old_weapons freed=%d", freed));
        P.oldW.clear();
        P.wcomps.clear();
        P.wsComp.reset();
        P.wskel.clear();
        P.wrlSlot.clear();
        P.wrlMon.reset();
        P.wrlUntil = 0;
        pup_pda_clear(P);
        pup_rev_stop(P, false);
        pup_wounded_iso(P, false);
        pup_mute_bark(P, false);
        P.wdHealed = false;
        P.wdHealUntil = 0.0;
        P.wdBaseHoldSecs = 0.0;
        P.ref.reset();
        P.uid = guid_of(best);
        P.uroFor.reset();
        P.uroMesh.reset();
        P.nullMeshAt.reset();
        P.tgtCapFor.reset();
        P.tgtMeshFor.reset();
        P.tgtPoseFor.reset();
        P.tgtPoseMesh.reset();
        P.tgtHh0 = 0;
        P.tgtMeshZ = 0;
        P.tgtCrAt = 0;
        P.tgtCrDz = 0;
        P.tgtHitAt = 0;
        P.tgtPoseAt = 0;
        P.tgtHitParts = 0;
        P.tgtPoseN = 0;
        P.tgtPoseOk = false;
        P.tgtMon.reset();
        P.tgtMonAI = 0;
        P.tgtPosePosAt = 0;
        P.tgtBoneAt = 0;
        P.tgtHbFor.clear();
        P.wHid = false;
        P.wHidSeen = 0;
        P.wHidN = 0;
        P.wHidList.clear();
        P.sleepAnim = false;
        P.sleepFail = false;
        P.sleepMon.reset();
        publish_keep_uids();
        P.pendSeen.clear();
        if (!isPup)
            hide_actor(best, true);
        if (isPup)
        {
            set_loc(best, Vec3{r.x, r.y, r.z});
            bool okH = hide_actor(best, false);
            P.hidden = !okH;
            wake_audio(best);
            bool okC = no_collision(best);
            LOG(fmt("body.puppet_nocoll ok=%d", okC ? 1 : 0));
        }
        double mh = 0;
        std::string mhs = max_hp(best, mh) ? num(mh) : std::string("nil");
        std::string extra;
        if (adopt)
            extra = fmt(" src=%s dt_s=%.1f", adoptOnly ? "existing" : "spawn", now - askedAt.value_or(now));
        bool col = false;
        std::string cols = bcall(best, L"GetActorEnableCollision", col) ? (col ? "1" : "0") : "nil";
        LOG(fmt("body.adopted kind=%s actor=%s uid=%s maxhp=%s coll=%s%s", tag, leaf_dot(full).c_str(),
                ostr(P.uid).c_str(), mhs.c_str(), cols.c_str(), extra.c_str()));
        return;
    }
    int ses = x0::peer(g_cv).sessions;
    if (FL("pupretry", 1) == 1 && (!P.ses || *P.ses != ses))
    {
        if (P.ses && (P.asks > 0 || P.rounds || P.gaveUp))
            LOG(fmt("body.spawn_reset kind=%s why=new_session", tag));
        P.ses = ses;
        P.asks = 0;
        P.rounds.reset();
        P.gaveUp = false;
        P.retryAt = 0;
        P.lastSpawn.reset();
    }
    if (other_spawning())
        return;
    if (adopt && now >= P.findAt)
    {
        P.findAt = now + 1;
        if (has(pup_find(P, lp, lo, hi)))
        {
            P.hasBefore = true;
            P.before.clear();
            P.hasSx = true;
            P.sx = lp.x;
            P.sy = lp.y;
            P.hpLo = lo;
            P.hpHi = hi;
            P.askedAt = now;
            P.spawnDiag = 0;
            P.spawnAt = now;
            P.adoptOnly = true;
            return;
        }
    }
    if (now < P.retryAt)
        return;
    if (FL("pupretry", 1) == 1 && P.asks >= 4)
    {
        P.rounds = P.rounds.value_or(0) + 1;
        double w = FL("pupback", 60) * (*P.rounds > 1 ? 2 : 1);
        P.asks = 0;
        P.gaveUp = false;
        P.retryAt = now + w;
        LOG(fmt("body.spawn_backoff kind=%s asks=4 wait_s=%d round=%d", tag, (int)w, *P.rounds));
        return;
    }
    if (P.asks >= 4)
    {
        if (!P.gaveUp)
        {
            P.gaveUp = true;
            LOG(fmt("body.spawn_giveup kind=%s asks=4", tag));
        }
        return;
    }
    double md = FL("maxdist", 15000);
    if (!P.force && md > 0 && (r.x - lp.x) * (r.x - lp.x) + (r.y - lp.y) * (r.y - lp.y) > md * md)
        return;
    if (loot_pending())
        return;
    if (FL("bodysafe", 1) == 1 && now - P.lastSpawn.value_or(-1e9) < FL("spawngap", 10))
        return;
    const lg::XY sp = lg::spawn_point(r.x, r.y, r.z, lp.x, lp.y, lp.z, 3000.0);
    const double sx = sp.x, sy = sp.y, sz = sp.z;
    P.hasBefore = true;
    P.before.clear();
    for (const Ref &o : x0::all_of(L"Pawn"))
        if (valid(o))
            P.before.insert(x0::full_name(o));
    P.hasSx = true;
    P.sx = sx;
    P.sy = sy;
    P.hpLo = lo;
    P.hpHi = hi;
    P.lastSpawn = now;
    P.adoptOnly = false;
    Ref rk = x0::first_of(L"CustomConsoleManagerRK");
    bool ok = valid(rk) && Call(rk, L"XSpawnObjBySID")
                               .s(L"PrototypeSID", W(sid))
                               .i(L"Rank", 1)
                               .b(L"bDestroyOnOffline", false)
                               .f(L"Px", (float)sx)
                               .f(L"Py", (float)sy)
                               .f(L"Pz", (float)(sz + 50))
                               .f(L"Pitch", 0.f)
                               .f(L"Yaw", 0.f)
                               .f(L"Roll", 0.f)
                               .run();
    LOG(fmt("body.spawn_req ok=%d kind=%s sid=%s", ok ? 1 : 0, tag, sid));
    P.askedAt = now;
    P.spawnDiag = 0;
    P.spawnAt = lg::next_spawn_poll(now, now);
    P.asks++;
    P.gaveUp = false;
}

int cur_far_pid()
{
    int pid = x0::view_pid(g_cv);
    return pid >= 0 ? pid : 0;
}
bool far_capture(int pid, const Ref &pawn)
{
    St &s = S();
    std::vector<LookE> list;
    for (const Ref &c : comps(pawn, L"/Script/Engine.SkeletalMeshComponent"))
    {
        if (!valid(c))
            continue;
        Ref a = ocall(c, L"GetSkeletalMeshAsset");
        if (!valid(a))
            continue;
        LookE e;
        for (int i = 0; i <= 15; i++)
        {
            Call g(c, L"GetMaterial");
            g.i(L"ElementIndex", i);
            if (!g.run())
                break;
            Ref m = g.ro();
            if (!valid(m))
                break;
            e.mats.push_back(sfull(m));
        }
        e.path = sfull(a);
        e.main = x0::obj_name(c) == "CharacterMesh0";
        bool vis = true;
        e.vis = !bcall(c, L"IsVisible", vis) || vis;
        list.push_back(e);
    }
    if (list.empty())
        return false;
    const int total = (int)list.size();
    lg::far_trim(list);
    if (list.empty())
    {
        LOG(fmt("body.farbody_capture ok=0 why=no_visible pid=%d meshes=%d", pid, total));
        return false;
    }
    LOG(fmt("body.farbody_capture pid=%d meshes=%d seen=%d", pid, (int)list.size(), total));
    s.farLookByPid.put(pid, std::move(list));
    return true;
}
bool far_build_step(Far &F, int pid)
{
    St &s = S();
    auto *fl = s.farLookByPid.find(pid);
    if (!fl)
        return false;
    size_t cap = std::min<size_t>(fl->size(), lg::kFarMeshMax);
    if (!valid(F.actor) || F.buildIdx >= cap)
        return false;
    LookE &e = (*fl)[F.buildIdx++];
    if (!valid(e.sk))
        e.sk = asset(e.path);
    if (valid(e.sk))
    {
        Ref c = add_comp(F.actor, L"/Script/Engine.SkeletalMeshComponent", false);
        if (valid(c))
        {
            Call(c, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", e.sk).b(L"bReinitPose", true).run();
            if (e.matRefs.size() != e.mats.size())
                e.matRefs.resize(e.mats.size());
            for (size_t mi = 0; mi < e.mats.size(); mi++)
            {
                if (!valid(e.matRefs[mi]))
                    e.matRefs[mi] = asset(e.mats[mi]);
                if (valid(e.matRefs[mi]))
                    Call(c, L"SetMaterial").i(L"ElementIndex", (int64_t)mi).o(L"Material", e.matRefs[mi]).run();
            }
            Call(c, L"SetCollisionEnabled").i(L"NewType", 0).run();
            x0::prop_set<uint8_t>(c, "VisibilityBasedAnimTickOption", (uint8_t)0);
            if (!has(F.main))
                F.main = c;
            else
                Call(c, L"SetLeaderPoseComponent")
                    .o(L"NewLeaderBoneComponent", F.main)
                    .b(L"bForceUpdate", true)
                    .b(L"bInFollowerShouldTickPose", true)
                    .run();
        }
    }
    if (F.buildIdx >= cap)
    {
        if (!has(F.main))
        {
            destroy_actor(F.actor);
            F.actor.reset();
            F.buildIdx = 0;
            return false;
        }
        LOG(fmt("body.farbody_create pid=%d meshes=%d", pid, (int)cap));
    }
    return true;
}
bool far_build(Far &F, int pid, const Vec3 &pos)
{
    St &s = S();
    auto *fl = s.farLookByPid.find(pid);
    if (!fl || fl->empty())
        return false;
    uint64_t p = s2x_spawn_actor(L"/Script/Engine.Actor", pos.x, pos.y, pos.z, 0, 0, 0);
    Ref a = p ? Ref::addr(p) : Ref{};
    if (!valid(a))
        return false;
    F.actor = a;
    F.main.reset();
    F.state.reset();
    F.fp.has = false;
    F.buildIdx = 0;
    far_build_step(F, pid);
    return valid(F.actor);
}
// Move the far body to the remote's smoothed position and keep its loop clip at the remote's pace.
void far_move(Far &F, const lg::RSnap &r, double now)
{
    Pl &s = V();
    auto v = lg::r_vel(C, s.rvel, r, now);
    lg::FarOut o = lg::far_step(C, F.fp, now, r.recv, r.x, r.y, r.z, r.yaw, v.first, v.second);
    if (!set_loc(F.actor, Vec3{o.x, o.y, o.z}))
        return;
    set_yaw(F.actor, o.yaw - 90);
    std::string st = lg::speed_state(o.speed);
    if (!F.state || *F.state != st)
    {
        Ref q = seq_asset(st, lg::pup_anim(st));
        if (valid(q) && valid(F.main) &&
            Call(F.main, L"PlayAnimation").o(L"NewAnimToPlay", q).b(L"bLooping", true).run())
        {
            F.state = st;
            F.rate = -1.0;
        }
    }
    const double rate = lg::far_rate(C, st, o.speed);
    if (F.state && valid(F.main) && std::fabs(rate - F.rate) > 0.05 &&
        Call(F.main, L"SetPlayRate").f(L"Rate", (float)rate).run())
        F.rate = rate;
}
void far_defer_puppet(Body &P)
{
    if (!P.hidden)
    {
        P.hidden = true;
        hide_actor(P.pawn, true);
    }
}
void far_tick(Far &F, const lg::RSnap &r, [[maybe_unused]] const Vec3 &lp, double now, bool jgHold = false)
{
    St &g = S();
    Pl &s = V();
    Body &P = s.pup;
    const int pid = cur_far_pid();
    if (body_ok(P))
    {
        if (!g.farLookByPid.peek(pid))
        {
            // Nothing to copy yet: keep the near puppet (hidden) and retry on a backoff rather than
            // destroy the only body this remote has.
            switch (lg::far_cap_next(F.capFails, now, F.capRetryAt))
            {
            case lg::FarCap::capture:
                if (far_capture(pid, P.pawn))
                {
                    F.capFails = 0;
                    break;
                }
                F.capFails++;
                F.capRetryAt = now + lg::far_cap_backoff(F.capFails);
                LOG(fmt("body.farbody_capture_retry fails=%d wait_s=%.1f", F.capFails,
                        lg::far_cap_backoff(F.capFails)));
                if (F.capFails < lg::kFarCapMaxFails)
                {
                    far_defer_puppet(P);
                    return;
                }
                LOG("body.farbody_capture_giveup");
                break;
            case lg::FarCap::wait:
                far_defer_puppet(P);
                return;
            case lg::FarCap::giveup:
                break;
            }
        }
        pup_flash_clear(P);
        pup_pda_clear(P);
        pup_rev_stop(P);
        pup_wounded_iso(P, false);
        pup_mute_bark(P, false);
        if (!P.hidden)
        {
            P.hidden = true;
            hide_actor(P.pawn, true);
        }
        tgt_pose_clear(s.tgt, "far_destroy_pup");
        destroy_wcomps(P);
        bool dok = false;
        if (P.uid && *P.uid > 0)
            dok = destroy_model(*P.uid);
        if (!dok)
            dok = destroy_actor(P.pawn);
        if (P.path)
            P.bad.insert(*P.path);
        LOG(fmt("body.farbody_destroy_pup ok=%d target_kept=%d", dok ? 1 : 0, x0::is_host() ? 1 : 0));
    }
    else
    {
        pup_pda_clear(P);
        pup_rev_stop(P, false);
        pup_wounded_iso(P, false);
        destroy_wcomps(P);
    }
    drop_body(P);
    P.oldW.clear();
    if (!x0::is_host() && has(s.tgt.pawn))
    {
        body_remove(s.tgt, "target");
        drop_body(s.tgt);
    }
    auto *fl = g.farLookByPid.find(pid);
    if (!fl || fl->empty())
        return;
    double age = now - r.recv;
    auto life = remote_life();
    bool away = age > 5 || FL("avatar", 1) != 1 || (life && *life == "d") || any_cine() || jgHold;
    if (!valid(F.actor))
    {
        F.actor.reset();
        F.main.reset();
        F.buildIdx = 0;
        if (away || now < F.retryAt)
            return;
        F.retryAt = now + 5;
        if (!far_build(F, pid, Vec3{r.x, r.y, r.z - 90}))
            return;
    }
    else if (!away && F.buildIdx < std::min<size_t>(fl->size(), lg::kFarMeshMax))
    {
        if (!far_build_step(F, pid) && !valid(F.actor))
            return;
    }
    if (away != F.hidden.value_or(false))
    {
        F.hidden = away;
        hide_actor(F.actor, away);
    }
    if (away)
        return;
    far_move(F, r, now);
}
// After far mode ends the far body stays up, moving, until the respawned near puppet is placed (or
// a bounded wait runs out), so the remote never vanishes for the spawn gap.
void far_handoff_tick(Far &F, const lg::RSnap &r, double now, bool jgHold)
{
    Body &P = V().pup;
    auto life = remote_life();
    const bool away = now - r.recv > 5 || FL("avatar", 1) != 1 || (life && *life == "d") || any_cine() || jgHold;
    const bool ready = body_ok(P) && P.pos.has && !P.hidden;
    const double since = F.handoffAt;
    const lg::FarHand h = lg::far_handoff_step(valid(F.actor), ready, away, now, since, FL("farhand", 3),
                                               P.spawnAt.has_value(), FL("pupwin", 60));
    if (h == lg::FarHand::keep)
    {
        far_move(F, r, now);
        return;
    }
    LOG(fmt("body.farbody_handoff why=%s dt_s=%.2f",
            h == lg::FarHand::done ? "puppet_ready"
            : away                 ? "away"
                                   : "timeout",
            now - since));
    far_hide(F);
}

Ns &ns_st()
{
    Ns &N = S().ns;
    if (!N.made)
    {
        N.made = true;
        N.s = lg::ns_s0(x0::now());
    }
    return N;
}
void ns_stop(GM &g)
{
    if (valid(g.pmc))
        x0::prop_set<Vec3>(g.pmc, "Velocity", Vec3{0, 0, 0});
    g.k.stopped = true;
}
GM *ns_mover(Ns &N, const Ref &a, const std::string &key, bool &made_new)
{
    made_new = false;
    uint64_t addr = valid(a) ? a.address() : 0;
    auto it = N.k.find(key);
    if (it != N.k.end() && it->second.addr == addr && valid(it->second.pmc))
    {
        it->second.a = a;
        return &it->second;
    }
    Ref cls = x0::find_path(L"/Script/Engine.ProjectileMovementComponent");
    if (!valid(cls))
    {
        N.s.fail++;
        return nullptr;
    }
    Ref pmc;
    bool made = false;
    {
        Call g(a, L"GetComponentByClass");
        g.o(L"ComponentClass", cls);
        if (g.run())
            pmc = g.ro();
    }
    if (!valid(pmc))
    {
        pmc = add_comp(a, L"/Script/Engine.ProjectileMovementComponent", false);
        made = true;
    }
    if (!valid(pmc))
    {
        N.s.fail++;
        return nullptr;
    }
    std::vector<std::string> bad;
    if (!x0::prop_set<float>(pmc, "ProjectileGravityScale", 0.f))
        bad.push_back("ProjectileGravityScale");
    if (!x0::prop_set<bool>(pmc, "bSweepCollision", false))
        bad.push_back("bSweepCollision");
    if (!x0::prop_set<bool>(pmc, "bShouldBounce", false))
        bad.push_back("bShouldBounce");
    if (!x0::prop_set<bool>(pmc, "bRotationFollowsVelocity", false))
        bad.push_back("bRotationFollowsVelocity");
    if (!x0::prop_set<bool>(pmc, "bInitialVelocityInLocalSpace", false))
        bad.push_back("bInitialVelocityInLocalSpace");
    if (!x0::prop_set<float>(pmc, "MaxSpeed", 0.f))
        bad.push_back("MaxSpeed");
    if (!x0::prop_set<bool>(pmc, "bSimulationEnabled", true))
        bad.push_back("bSimulationEnabled");
    x0::prop_set<Vec3>(pmc, "Velocity", Vec3{0, 0, 0});
    bool act = true;
    if (bcall(pmc, L"IsActive", act) && !act)
        Call(pmc, L"Activate").b(L"bReset", true).run();
    Ref u;
    bool upd = false;
    if (!(x0::prop<Ref>(pmc, "UpdatedComponent", u) && valid(u)))
    {
        Ref root = ocall(a, L"K2_GetRootComponent");
        Call(pmc, L"SetUpdatedComponent").o(L"NewUpdatedComponent", root).run();
        u = Ref{};
        x0::prop<Ref>(pmc, "UpdatedComponent", u);
    }
    upd = valid(u);
    GM g;
    g.addr = addr;
    g.a = a;
    g.pmc = pmc;
    g.k.st = x0::now();
    N.k[key] = g;
    if (made)
        N.s.mk++;
    N.logMk++;
    if (N.logMk <= 10 || N.logMk % 100 == 0)
    {
        std::string cn = valid(a) ? x0::obj_name(a) : std::string("?");
        std::string b;
        if (!bad.empty())
        {
            b = " fails=";
            for (size_t i = 0; i < bad.size(); i++)
                b += (i ? "," : "") + bad[i];
        }
        LOG(fmt("body.nsmooth_mover act=%s key=%s actor=%s updated=%d yaw_hz=10%s", made ? "create" : "reuse",
                key.c_str(), cn.c_str(), upd ? 1 : 0, b.c_str()));
    }
    made_new = true;
    return &N.k[key];
}
bool ns_drive(Ns &N, GM &g, const Ref &a, double now)
{
    if (!g.k.has)
        return false;
    Vec3 A;
    if (!loc(a, A))
        return false;
    std::optional<double> cur;
    if (g.k.yaw)
    {
        Rot R;
        if (rot(a, R))
            cur = R.yaw;
    }
    lg::DriveOut o = lg::ns_drive(C, V().nb, N.s, g.k, A.x, A.y, A.z, cur, now);
    if (!o.ok)
        return false;
    if (o.snap)
        set_loc(a, Vec3{o.sx, o.sy, o.sz});
    if (!x0::prop_set<Vec3>(g.pmc, "Velocity", Vec3{o.vx, o.vy, o.vz}))
        return false;
    if (o.rot)
        set_yaw(a, o.yaw);
    return true;
}

double pf_z(Body &P, const lg::RSnap &r)
{
    std::optional<double> own;
    Ref cap = pref(P.pawn, "CapsuleComponent");
    float h = 0;
    static x0::FastCall fcHalfH;
    if (valid(cap) && fcHalfH.call_f(cap, L"GetScaledCapsuleHalfHeight", h))
        own = h;
    return lg::pf_z(C, r.z, rpart("FH"), own, P.pfH, V().pf);
}
std::optional<double> pa_yaw(Body &P, const lg::RSnap &r, double speed, double now)
{
    double mv = FL("pupmove", 0);
    if (FL("pupanim", 0) != 1 || FL("pupanimbp", 0) != 1 || (mv != 2 && mv != 3))
    {
        P.yh = lg::YawHold{};
        return std::nullopt;
    }
    if (P.paFace == "look" && r.yaw)
        return lg::yaw_hold(C, P.yh, speed < 30 && lg::pa_still(P.paSt), r.yaw, P.yaw, now);
    P.yh = lg::YawHold{};
    return std::nullopt;
}

bool ns_pup(Body &P, const lg::RSnap *rp, double now)
{
    Pl &s = V();
    P.nsYaw = false;
    if (FL("nsmooth", 0) != 1)
        return false;
    if (!(rp && valid(P.pawn)))
        return false;
    const lg::RSnap &r = *rp;
    Ns &N = ns_st();
    bool made = false;
    GM *g = ns_mover(N, P.pawn, pup_key(g_cv), made);
    if (!g)
        return false;
    auto v = lg::r_vel(C, s.rvel, r, now);
    if (made || !g->k.rt || *g->k.rt != r.recv)
    {
        g->k.rt = r.recv;
        N.s.smp++;
        lg::ns_sample(C, g->k, r.x + FL("avoffx", 0), r.y, pf_z(P, r), std::nullopt, r.t, r.recv, v.first, v.second,
                      0.0, false);
    }
    g->k.yaw.reset();
    g->k.av = true;
    P.hbAt = now;
    bool ok;
    if (FL("avframe", 0) == 1 && g->k.at && now - *g->k.at <= 0.1 && !g->k.stopped)
        ok = true;
    else
        ok = ns_drive(N, *g, P.pawn, now);
    if (ok)
        N.s.pup++;
    P.nsYaw = false;
    return ok;
}

void lad_hide(Body &P, bool on)
{
    std::vector<uint64_t> now;
    if (on)
        for (const Ref &c : P.wcomps)
            if (valid(c))
                now.push_back(c.address());
    if (!lg::wpn_addrs_changed(now, P.ladHid))
        return;
    for (const Ref &c : P.wcomps)
    {
        if (!valid(c))
            continue;
        bool was = std::find(P.ladHid.begin(), P.ladHid.end(), c.address()) != P.ladHid.end();
        bool want = std::find(now.begin(), now.end(), c.address()) != now.end();
        if (was != want)
            Call(c, L"SetHiddenInGame").b(L"NewHidden", want).b(L"bPropagateToChildren", true).run();
    }
    if (on != !P.ladHid.empty())
        LOG(fmt("body.ladder_wpn hidden=%d count=%d", on ? 1 : 0, (int)(on ? now.size() : P.ladHid.size())));
    P.ladHid = now;
}
void pup_pda_prop(Body &P, bool show)
{
    if (!show || !valid(P.pawn))
    {
        if (has(P.pdaComp))
        {
            comp_no_coll(P.pdaComp);
            P.pdaComp.reset();
        }
        return;
    }
    if (valid(P.pdaComp))
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    Ref pa = asset("/Game/_STALKER2/SkeletalMeshes/item/pda/tp/SK_pda_tp.SK_pda_tp");
    if (!valid(mesh) || !valid(pa))
        return;
    Ref pc = add_comp(P.pawn, L"/Script/Engine.SkeletalMeshComponent", true);
    if (!valid(pc))
        return;
    Call(pc, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", pa).b(L"bReinitPose", true).run();
    Call(pc, L"SetCollisionEnabled").i(L"NewType", 0).run();
    Call(pc, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
    attach(pc, mesh, "jnt_item");
    P.pdaComp = pc;
}
RevTarget pup_rev_closest(const Body &P, const Vec3 &pp, double maxDistCm)
{
    RevTarget out;
    double bestD2 = maxDistCm * maxDistCm;
    auto consider = [&](int view, const Ref &pawn) {
        Vec3 tp{};
        if (!loc(pawn, tp))
            return;
        double d2 = (tp.x - pp.x) * (tp.x - pp.x) + (tp.y - pp.y) * (tp.y - pp.y);
        if (d2 > 1.0 && (!out.found ? d2 <= bestD2 : d2 < bestD2))
        {
            bestD2 = d2;
            out.view = view;
            out.pos = tp;
            out.found = true;
        }
    };
    if (s2m::damage::local_downed())
    {
        Ref lp = local_pawn();
        if (valid(lp))
            consider(-1, lp);
    }
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        const Body &D = S().pl[v].pup;
        if (&D == &P || !D.wd || D.wdHealed || !valid(D.pawn))
            continue;
        consider(v, D.pawn);
    }
    return out;
}
void pup_rev_face(Body &P)
{
    if (!valid(P.pawn))
        return;
    Vec3 pp{};
    if (!loc(P.pawn, pp))
        return;
    RevTarget tgt = pup_rev_closest(P, pp, 400.0);
    if (tgt.found)
        set_yaw(P.pawn, lg::datan2(tgt.pos.y - pp.y, tgt.pos.x - pp.x));
}
void pup_rev_start(Body &P, Pm &Q, const Ref &ai, double now)
{
    pm_clip_stop(Q, ai);
    P.lh = lg::LhRx{};
    pup_pda_clear(P);
    P.acSt.reset();
    P.acTok.reset();
    P.acUntil = 0;
    P.acRel = nullptr;
    P.ovAcSt.reset();
    P.ovAcTok.reset();
    P.ovAcUntil = 0;
    P.ch = lg::CustHoldRx{};
    pa_overlay(Q, ai, {});
    pup_rev_stop(P, true);
    P.revAnim = true;
    P.revUntil = now + 6.3;
    lad_hide(P, true);
    pup_rev_face(P);
    Vec3 pp{};
    if (loc(P.pawn, pp))
    {
        RevTarget tgt = pup_rev_closest(P, pp, 300.0);
        if (tgt.found && tgt.view >= 0)
        {
            Body &D = S().pl[tgt.view].pup;
            D.wdHealed = true;
            D.wdHealUntil = now + 6.3;
            pup_wounded_iso(D, false);
            pup_mute_bark(D, true);
            Call(D.pawn, L"WakeUpWounded").b(L"bHeal", true).run();
        }
    }
    static constexpr std::string_view kRevMon =
        "/Game/_STALKER2/Animations/Characters/AnimSequences/ar/common/knock/MG_tp_bh_ca_wounded_give_heal."
        "MG_tp_bh_ca_wounded_give_heal";
    Ref mon = seq_asset(kRevMon);
    bool mok = false;
    if (valid(mon) && valid(ai))
    {
        Call play(ai, L"Montage_Play");
        play.o(L"MontageToPlay", mon)
            .f(L"InPlayRate", 1.0f)
            .i(L"ReturnValueType", 0)
            .f(L"InTimeToStartMontageAt", 0.0f)
            .b(L"bStopAllMontages", true);
        mok = play.run() && play.rf() > 0.0f;
        if (mok)
            P.revMon = mon;
    }
    bool iok = false;
    Ref mesh = pref(P.pawn, "Mesh");
    Ref injMesh = asset("/Game/_STALKER2/SkeletalMeshes/item/injector/fp/SK_injector.SK_injector");
    static constexpr std::string_view kInjMon =
        "/Game/_STALKER2/Animations/item/Injector/tp/AnimSequences/MG_injector_tp_bh_ca_wounded_give_heal."
        "MG_injector_tp_bh_ca_wounded_give_heal";
    if (valid(mesh) && valid(injMesh))
    {
        Ref ic = add_comp(P.pawn, L"/Script/Engine.SkeletalMeshComponent", true);
        if (valid(ic))
        {
            Call(ic, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", injMesh).b(L"bReinitPose", true).run();
            Call(ic, L"SetCollisionEnabled").i(L"NewType", 0).run();
            Call(ic, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
            attach(ic, mesh, "jnt_r_hand");
            P.injComp = ic;
            Ref imon = seq_asset(kInjMon);
            if (valid(imon))
            {
                Ref iai = ocall(ic, L"GetAnimInstance");
                if (valid(iai))
                {
                    Call ip(iai, L"Montage_Play");
                    ip.o(L"MontageToPlay", imon)
                        .f(L"InPlayRate", 1.0f)
                        .i(L"ReturnValueType", 0)
                        .f(L"InTimeToStartMontageAt", 0.0f)
                        .b(L"bStopAllMontages", true);
                    iok = ip.run() && ip.rf() > 0.0f;
                }
                if (!iok)
                    iok = Call(ic, L"PlayAnimation").o(L"NewAnimToPlay", imon).b(L"bLooping", false).run();
                if (iok)
                    P.injMon = imon;
            }
        }
    }
    LOG(fmt("body.puppet_rev_anim ok=%d inj=%d", mok ? 1 : 0, iok ? 1 : 0));
}
void pup_rev_tick(Body &P, double now)
{
    if (!P.revAnim)
        return;
    if (!valid(P.pawn) || P.hidden || P.wd || P.sleepAnim || now >= P.revUntil)
    {
        pup_rev_stop(P, true);
        lad_hide(P, P.pda.ph != 0);
        return;
    }
    pup_rev_face(P);
    if (valid(P.revMon) && now - (P.revUntil - 6.3) > 0.25)
    {
        Ref ai = pm_ai(P);
        Call isP(ai, L"Montage_IsPlaying");
        isP.o(L"Montage", P.revMon);
        if (valid(ai) && isP.run() && !isP.rb())
        {
            pup_rev_stop(P, false);
            lad_hide(P, P.pda.ph != 0);
        }
    }
}

void pup_move(Body &P, double vx, double vy, double speed, double now, const lg::RSnap &r)
{
    St &s = S();
    double mv = FL("pupmove", 0);
    bool vel = pm_vel(), clips = (mv == 2 || mv == 3);
    pup_anim(P);
    if (P.broken || !valid(P.pawn))
        return;
    Pm &Q = P.pm;
    if (!Q.on || !Q.pawn.same(P.pawn))
    {
        Q = Pm{};
        Q.on = true;
        Q.pawn = P.pawn;
        Ref ai0 = pm_ai(P);
        uint8_t b = 0;
        if (valid(ai0) && x0::prop<uint8_t>(ai0, "RootMotionMode", b))
            Q.rm0 = b;
        Ref cm0 = pref(P.pawn, "CharacterMovement");
        if (valid(cm0) && x0::prop<uint8_t>(cm0, "MovementMode", b))
            Q.mm0 = b;
        std::string n0 = x0::obj_name(P.pawn);
        if (n0.empty())
            n0 = "?";
        LOG(fmt("body.pupmove act=init actor=%s mode=%d vel=%d clips=%d rm_mode=%s mm=%s uid=%s", n0.c_str(), (int)mv,
                vel ? 1 : 0, clips ? 1 : 0, ostr(Q.rm0).c_str(), ostr(Q.mm0).c_str(), ostr(P.uid).c_str()));
    }
    Ref ai = pm_ai(P);
    if (valid(ai) && FL("pupmvrm", 1) == 1)
    {
        uint8_t rm = 0;
        bool got = x0::prop<uint8_t>(ai, "RootMotionMode", rm);
        if (!got || rm != 1)
        {
            bool ok = x0::prop_set<uint8_t>(ai, "RootMotionMode", (uint8_t)1);
            Q.rm++;
            if (Q.rm <= 3 || Q.rm % 50 == 0)
                LOG(fmt("body.pupmove_rm ok=%d from=%s to=1 count=%lld", ok ? 1 : 0, got ? lg::inum(rm).c_str() : "nil",
                        (long long)Q.rm));
        }
    }
    if (vel && !s.pmVelLog)
    {
        s.pmVelLog = true;
        LOG(fmt("body.pupmove_vel mode=%d fallback=mover", (int)mv));
    }
    const bool locked = whc_transform_locked(P, now);
    if (locked)
    {
        auto it = S().ns.k.find(pup_key(g_cv));
        if (it != S().ns.k.end() && valid(it->second.pmc))
            ns_stop(it->second);
        P.pmW.reset();
    }
    else
    {
        bool nsOn = ns_pup(P, &r, now);
        if (nsOn)
            P.pmW.reset();
        else
        {
            set_loc(P.pawn, Vec3{P.pos.x, P.pos.y, P.pos.z});
            P.pmW = P.pos;
        }
        if (!P.nsYaw && P.yaw && !yaw_frame(P, now) && !P.revAnim)
            set_yaw(P.pawn, *P.yaw);
    }
    pa_lean(P, now);
    if (P.revAnim)
    {
        pup_rev_tick(P, now);
        lad_hide(P, P.revAnim || (P.pda.ph != 0));
    }
    if (clips && valid(ai) && !P.wd && !P.sleepAnim && !P.revAnim)
    {
        if (FL("pupanim", 0) == 1)
            pa_clips(P, Q, ai, speed, vx, vy, r);
    }
    else if (Q.clip && !P.sleepAnim && !P.revAnim)
        pm_clip_stop(Q, ai);
}

bool pup_recycle(const char *why)
{
    Body &P = V().pup;
    if (!has(P.pawn))
        return false;
    pup_flash_clear(P);
    pup_pda_clear(P);
    pup_rev_stop(P);
    pup_wounded_iso(P, false);
    pup_mute_bark(P, false);
    std::string how = "already_invalid", name = "unknown";
    bool ok = true;
    double now = x0::now();
    tgt_pose_clear(V().tgt, "pup_recycle");
    if (valid(P.pawn) && (!P.path || sfull(P.pawn) == *P.path))
    {
        name = x0::obj_name(P.pawn);
        hide_actor(P.pawn, true);
        ok = false;
        if (P.uid && *P.uid > 0)
        {
            how = "destroy_model";
            ok = destroy_model(*P.uid);
        }
        if (!ok)
        {
            how = "destroy_actor";
            ok = destroy_actor(P.pawn);
        }
    }
    else if (!valid(P.pawn) && P.uid && *P.uid > 0 && valid(local_pawn()))
    {
        how = "destroy_model_offline";
        ok = destroy_model(*P.uid);
    }
    if (P.path)
        P.bad.insert(*P.path);
    LOG(fmt("body.pup_recycle ok=%d why=%s actor=%s how=%s", ok ? 1 : 0, lf_quote(why).c_str(), name.c_str(),
            how.c_str()));
    P.pawn.reset();
    P.path.reset();
    P.state.reset();
    P.hidden = false;
    P.closeHide = false;
    P.tgtNoColl = false;
    P.abpFor.reset();
    P.naFor.reset();
    P.uroFor.reset();
    P.uroMesh.reset();
    P.nullMeshAt.reset();
    P.uid.reset();
    P.wrlSlot.clear();
    P.wrlMon.reset();
    P.wd = false;
    P.wdOut = false;
    P.wdGod = false;
    P.wdPromptReady = false;
    P.wdHealed = false;
    P.wdBaseHoldSecs = 0.0;
    P.wdHealUntil = 0.0;
    P.whc.reset();
    P.sleepAnim = false;
    P.sleepFail = false;
    P.sleepMon.reset();
    P.pm = Pm{};
    P.pmW.reset();
    P.pos = lg::PupPos{};
    V().mv.clear();
    P.retryAt = now + 2;
    publish_keep_uids();
    return ok;
}
bool pfx_tick(Body &P, double speed, double now)
{
    if (!(P.pmW && valid(P.pawn)))
        return false;
    Vec3 A;
    if (!loc(P.pawn, A))
        return false;
    double f = std::sqrt((A.x - P.pmW->x) * (A.x - P.pmW->x) + (A.y - P.pmW->y) * (A.y - P.pmW->y));
    Pl &s = V();
    if (lg::pfx_tick(C, s.pfxH, s.pfxR, P.path, P.uid, f, A.x, A.y, A.z, speed, now) == lg::Pfx::recycle)
    {
        pup_recycle("pupfix");
        return true;
    }
    return false;
}

std::string lead_at(const std::string &part)
{
    auto in = [](char ch) { return ch == '/' || ch == '.' || ch == '@'; };
    size_t i = 0;
    while (i < part.size())
    {
        if (in(part[i]))
        {
            i++;
            continue;
        }
        size_t e = i;
        while (e < part.size() && !in(part[e]))
            e++;
        if (e < part.size() && part[e] == '@')
            return part.substr(i, e - i + 1);
        i = e;
    }
    return "?";
}

Vec3 rl_loc()
{
    bool t = FL("pwtrig", 1) == 1;
    return Vec3{FL("pwrlx", 7.15) + (t ? FL("pwtx", 2.5) : 0), FL("pwrly", 2.4) + (t ? FL("pwty", -1.3) : 0),
                FL("pwrlz", -1.8) + (t ? FL("pwtz", -0.6) : 0)};
}
Rot rl_rot()
{
    return Rot{FL("pwrlp", 2.4), FL("pwrlw", -0.9), FL("pwrlr", -168.2)};
}
void rl_set(Body &P, bool force)
{
    if (P.wcomps.empty() || !valid(P.wcomps[0]))
        return;
    const Ref &wc = P.wcomps[0];
    Vec3 l = rl_loc();
    Rot r = rl_rot();
    std::string key = fmt("%.2f,%.2f,%.2f,%.2f,%.2f,%.2f", l.x, l.y, l.z, r.pitch, r.yaw, r.roll);
    bool newBase = key != P.rlBaseKey;
    if (P.rlCan)
    {
        ro::Tf off{};
        Call g(wc, L"GetSocketTransform");
        g.n(L"InSocketName", L"jnt_offset").i(L"TransformSpace", 2);
        if (g.ok() && g.run() && g.rraw(&off, sizeof off))
        {
            ro::Loc gp;
            ro::r2q(r.pitch, r.yaw, r.roll, gp.q);
            gp.t[0] = l.x;
            gp.t[1] = l.y;
            gp.t[2] = l.z;
            ro::Loc c = ro::grip_cancel(gp, off);
            l = Vec3{c.t[0], c.t[1], c.t[2]};
            ro::q2r(c.q, r.pitch, r.yaw, r.roll);
        }
    }
    auto nd = [](double a, double b) { return std::fabs(a - b) < 0.01; };
    if (!force && !newBase && nd(l.x, P.rlLast.x) && nd(l.y, P.rlLast.y) && nd(l.z, P.rlLast.z) &&
        nd(r.pitch, P.rlLastR.pitch) && nd(r.yaw, P.rlLastR.yaw) && nd(r.roll, P.rlLastR.roll))
        return;
    Call(wc, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", l)
        .r(L"NewRotation", r)
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    P.rlLast = l;
    P.rlLastR = r;
    if (newBase)
    {
        P.rlBaseKey = key;
        LOG(fmt("body.pistol_off rel=%s cancel=%d", key.c_str(), P.rlCan ? 1 : 0));
    }
}
void rl_hand(Body &P)
{
    const Ref &wc = P.wcomps[0];
    if (!P.wsComp.same(wc))
    {
        P.wsComp = wc;
        P.wsHand = false;
    }
    std::string fam = P.wstr ? lg::pa_famc(C, *P.wstr) : (!P.pendFam.empty() ? P.pendFam : std::string("bh"));
    bool live = x0::now() < P.wrlUntil;
    bool stk = lg::w_rl_stock(C, live, fam);
    bool ar = !stk && lg::w_rl_ar(C, fam, live);
    bool want = !stk && (ar || (P.rlWant && fam == "pt" && FL("pwrlhand", 1) >= 1) ||
                         (lg::w_det_hand(C, P.det.has_value(), fam) && !P.roPt));
    if (want && P.wsHand && P.rlKeep && !ar)
        P.wsHand = false;
    if (want == P.wsHand && ar != P.rlKeep && want)
        P.wsHand = false;
    if (ar && want == P.wsHand)
        return;
    if (ar)
    {
        Ref mesh = pref(P.pawn, "Mesh");
        if (!valid(mesh))
            return;
        bool fresh = P.rlKT0 != P.wrlT0;
        std::wstring rw = L"jnt_r_weapon";
        bool ok = Call(wc, L"K2_AttachToComponent")
                      .o(L"Parent", mesh)
                      .n(L"SocketName", rw.c_str())
                      .i(L"LocationRule", fresh ? 1 : 2)
                      .i(L"RotationRule", fresh ? 1 : 2)
                      .i(L"ScaleRule", 1)
                      .b(L"bWeldSimulatedBodies", false)
                      .run();
        if (fresh)
        {
            Vec3 l{};
            Rot r{};
            if (x0::prop<Vec3>(wc, "RelativeLocation", l) && x0::prop<Rot>(wc, "RelativeRotation", r))
            {
                P.rlKL = l;
                P.rlKR = r;
                P.rlKT0 = P.wrlT0;
            }
        }
        else
            Call(wc, L"K2_SetRelativeLocationAndRotation")
                .v(L"NewLocation", P.rlKL)
                .r(L"NewRotation", P.rlKR)
                .b(L"bSweep", false)
                .b(L"bTeleport", true)
                .run();
        P.wsHand = true;
        P.rlKeep = true;
        LOG(fmt("body.rifle_hand ok=%d fresh=%d sock=jnt_r_weapon rel=%.1f,%.1f,%.1f rot=%.1f,%.1f,%.1f", ok ? 1 : 0,
                fresh ? 1 : 0, P.rlKL.x, P.rlKL.y, P.rlKL.z, P.rlKR.pitch, P.rlKR.yaw, P.rlKR.roll));
        return;
    }
    P.rlKeep = false;
    bool can = lg::w_rl_cancel(C, fam, want);
    if (can != P.rlCan)
    {
        P.rlCan = can;
        P.rlBaseKey.clear();
    }
    if (want && P.wsHand)
        rl_set(P, false);
    if (want == P.wsHand)
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    bool ok = attach(wc, mesh, want ? std::string("jnt_r_weapon") : P.wsock);
    if (want)
        rl_set(P, true);
    P.wsHand = want;
    Vec3 l = rl_loc();
    LOG(fmt("body.pistol_hand ok=%d sock=%s rel=%.1f,%.1f,%.1f", ok ? 1 : 0, want ? "jnt_r_weapon" : P.wsock.c_str(),
            l.x, l.y, l.z));
}

void pw_snap(Body &P)
{
    if (P.wcomps.empty() || !valid(P.wcomps[0]))
        return;
    P.wsnap = (P.wsnap == 0.001) ? 0 : 0.001;
    if (P.wsHand)
    {
        Vec3 l = P.rlKeep ? P.rlKL : rl_loc();
        l.x += P.wsnap;
        Call(P.wcomps[0], L"K2_SetRelativeLocationAndRotation")
            .v(L"NewLocation", l)
            .r(L"NewRotation", P.rlKeep ? P.rlKR : rl_rot())
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
    }
    else
        Call(P.wcomps[0], L"K2_SetRelativeLocation")
            .v(L"NewLocation", Vec3{P.wsnap, 0, 0})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
}

void tick_frame()
{
    X0_ASSERT_GAME_THREAD();
    bool snap = FL("pwsnap", 0) == 2;
    bool own = owns_avatar();
    double now = x0::now();
    int nv = multi() ? x0::kMaxClients : 1;
    static int lastDiagKey = -1;
    const int diagKey = (own ? 1 : 0) | ((snap ? 1 : 0) << 1) | (nv << 2);
    if (diagKey != lastDiagKey && nola::diag::enabled())
    {
        lastDiagKey = diagKey;
        nola::diag::note("P1|bodies|avatar", own ? "on" : "off", now, [&] {
            return fmt("body.avatar_mode mode=%s views=%d snap=%d", own ? "on" : "off", nv, snap ? 1 : 0);
        });
    }
    if (!own)
        return;
    for (int v = 0; v < nv; ++v)
    {
        CvScope cv(v);
        if (V().gone)
            continue;
        Body &P = V().pup;
        if (!snap && !(P.rlCan && P.wsHand && now < P.wrlUntil + FL("pwrlcant", 0.3)))
            continue;
        if (!body_ok(P))
            continue;
        if (snap)
            pw_snap(P);
        else
            rl_set(P, false);
    }
}

int mesh_kids_gate(uint64_t m, bool clear)
{
    __try
    {
        volatile uint8_t *g = reinterpret_cast<volatile uint8_t *>(m + 0xA3B);
        const uint8_t hi = *reinterpret_cast<volatile uint8_t *>(m + 0xA3A);
        if (hi & 0x80)
            return 2;
        if (!(*g & 1))
            return 0;
        if (clear)
            *g = (uint8_t)(*g & 0xFE);
        return 1;
    }
    __except (NOLA_SEH_FILTER("mesh_kids_gate"))
    {
        return -1;
    }
}

void pup_kids(Body &P)
{
    if (FL("pupkids", 1) != 1 || !valid(P.pawn))
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh) || !x0::is_a(mesh, L"SkeletalMeshComponent"))
        return;
    int r = mesh_kids_gate(mesh.address(), true);
    if (P.kidMesh != mesh.address())
    {
        P.kidMesh = mesh.address();
        LOG(fmt("body.pupkids mesh=0x%llx gate_was=%d", (unsigned long long)mesh.address(), r));
    }
}

void bolt_place(Body &P)
{
    if (!P.wBolt || P.wcomps.empty() || !valid(P.wcomps[0]))
        return;
    Vec3 l{FL("pabx", 0), FL("paby", 0), FL("pabz", 0)};
    Rot r{FL("pabp", 0), FL("pabw", 0), FL("pabr", 0)};
    double s = FL("pabs", 1);
    const char *src = "pab";
    if (FL("pabarm", 1) == 1)
    {
        ro::Loc it;
        bool got = false;
        auto ci = g_roCap.find("bo");
        Ref pmesh = pref(P.pawn, "Mesh");
        auto si = valid(pmesh) ? g_roSk.find(pmesh.address()) : g_roSk.end();
        if (ci != g_roCap.end() && si != g_roSk.end() && !si->second.bad)
        {
            auto f = ci->second.find(si->second.k.idx("jnt_item"));
            if (f != ci->second.end())
            {
                it = f->second;
                got = true;
                src = "capture";
            }
        }
        if (!got)
            if (const ro::Row *rw = ro::row("bo", "jnt_item"))
            {
                for (int q = 0; q < 4; q++)
                    it.q[q] = rw->q[q];
                for (int q = 0; q < 3; q++)
                    it.t[q] = rw->t[q];
                got = true;
                src = "table";
            }
        if (got)
        {
            l = Vec3{it.t[0], it.t[1], it.t[2]};
            ro::q2r(it.q, r.pitch, r.yaw, r.roll);
        }
    }
    std::string key =
        fmt("%s:%d:%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f", src, g_roCapGen, l.x, l.y, l.z, r.pitch, r.yaw, r.roll, s);
    if (key == P.bKey)
        return;
    const Ref &wc = P.wcomps[0];
    Call(wc, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", l)
        .r(L"NewRotation", r)
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    Call(wc, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{s, s, s}).run();
    P.bKey = key;
    LOG(fmt("body.bolt_place sock=%s rel=%s", P.wsock.c_str(), key.c_str()));
}
void knife_place(Body &P)
{
    if (!P.wKnife || P.wcomps.empty() || !valid(P.wcomps[0]))
        return;
    Vec3 l{FL("pakx", 8.8), FL("paky", 0.7), FL("pakz", -5.04)};
    Rot r{FL("pakp", 10.77), FL("pakw", 23.71), FL("pakr", -152.91)};
    std::string key = fmt("k:%.2f,%.2f,%.2f,%.2f,%.2f,%.2f", l.x, l.y, l.z, r.pitch, r.yaw, r.roll);
    if (key == P.bKey)
        return;
    Call(P.wcomps[0], L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", l)
        .r(L"NewRotation", r)
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    P.bKey = key;
    LOG(fmt("body.knife_place sock=%s rel=%s", P.wsock.c_str(), key.c_str()));
}
bool rd_sock(const Ref &c, const char *s, Vec3 &v)
{
    std::wstring w = W(s);
    Call d(c, L"GetSocketLocation");
    d.n(L"InSocketName", w.c_str());
    return d.run() && d.rv(v);
}
double rd_dist(const Vec3 &a, const Vec3 &b)
{
    double x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}
bool kick_rd(const Ref &pawn, Vec3 &ha, Vec3 &hh, Vec3 &f)
{
    Ref mesh = pref(pawn, "Mesh");
    Vec3 a, h, d;
    if (!(valid(mesh) && loc(pawn, a) && rd_sock(mesh, "jnt_r_hand", h) && rd_sock(mesh, "jnt_head", d)))
        return false;
    Call rc(mesh, L"GetSocketRotation");
    std::wstring w = W("jnt_r_hand");
    rc.n(L"InSocketName", w.c_str());
    Rot r;
    if (!(rc.run() && rc.rr(r)))
        return false;
    double p = nola::math::deg_to_rad(r.pitch), y = nola::math::deg_to_rad(r.yaw);
    ha = Vec3{h.x - a.x, h.y - a.y, h.z - a.z};
    hh = Vec3{h.x - d.x, h.y - d.y, h.z - d.z};
    f = Vec3{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
    return true;
}
void kick_step(KickD &K, const Ref &pawn, bool start, const char *who, const std::string &tag, double win)
{
    double now = x0::now();
    if (!start && K.until <= 0)
        return;
    Vec3 ha, hh, f;
    bool ok = valid(pawn) && kick_rd(pawn, ha, hh, f);
    if (K.until > 0 && (start || now > K.until))
    {
        LOG(fmt("body.kickdiag who=%s shot=%d tag=%s pashoot=%d ha_max_cm=%.2f hh_max_cm=%.2f ang_max=%.2f peak_s=%.3f "
                "samples=%d",
                who, K.n, tag.c_str(), (int)FL("pashoot", 1), K.mHA, K.mHH, K.mAng, K.tPk, K.s));
        K.until = 0;
    }
    if (start && ok)
    {
        K.n++;
        K.bHA = ha;
        K.bHH = hh;
        K.bF = f;
        K.mHA = K.mHH = K.mAng = K.tPk = 0;
        K.s = 0;
        K.t0 = now;
        K.until = now + win;
        return;
    }
    if (!ok || K.until <= 0)
        return;
    K.s++;
    double dha = rd_dist(ha, K.bHA), dhh = rd_dist(hh, K.bHH);
    double c = std::clamp(f.x * K.bF.x + f.y * K.bF.y + f.z * K.bF.z, -1.0, 1.0),
           ang = nola::math::rad_to_deg(std::acos(c));
    if (dhh > K.mHH)
        K.tPk = now - K.t0;
    K.mHA = std::max(K.mHA, dha);
    K.mHH = std::max(K.mHH, dhh);
    K.mAng = std::max(K.mAng, ang);
}
Ref g_kN;
double g_kNAt = 0, g_kNPos = -1;
bool g_kNSh = false;
KickD g_kND;
std::string g_kNTag;
void npc_diag()
{
    if (FL("pashdiagn", 0) != 1)
        return;
    double now = x0::now();
    if (now - g_kNAt > 2 || !valid(g_kN))
    {
        g_kNAt = now;
        Ref lp = local_pawn();
        Vec3 me;
        Ref best;
        double bd = FL("pashdiagnr", 40) * 100;
        if (loc(lp, me))
            for (const Ref &o : x0::all_of(L"BP_AI_Human_C"))
            {
                Vec3 q;
                if (!valid(o) || is_body(o) || loot_body(o) || !loc(o, q))
                    continue;
                double dd = rd_dist(q, me);
                if (dd < bd)
                {
                    bd = dd;
                    best = o;
                }
            }
        if (valid(best) && !best.same(g_kN))
            LOG(fmt("body.kickdiag_ref npc=%s dist_cm=%.0f", x0::obj_name(best).c_str(), bd));
        if (valid(best))
            x0::prop_set<float>(best, "CustomTimeDilation", (float)FL("pashdiagnd", 1));
        if (!best.same(g_kN))
        {
            g_kNSh = false;
            g_kNPos = -1;
            g_kND = KickD{};
        }
        g_kN = best;
    }
    if (!valid(g_kN))
        return;
    Ref ai = ocall(pref(g_kN, "Mesh"), L"GetAnimInstance");
    bool start = false;
    if (valid(ai))
    {
        Call mc(ai, L"GetCurrentActiveMontage");
        Ref m = mc.run() ? mc.ro() : Ref{};
        std::string mn = valid(m) ? x0::obj_name(m) : std::string();
        bool sh = mn.find("shoot") != std::string::npos;
        double pos = -1;
        if (sh)
        {
            Call pc(ai, L"Montage_GetPosition");
            pc.o(L"Montage", m);
            if (pc.run())
                pos = pc.rf();
            if (!g_kNSh || pos + 1e-3 < g_kNPos)
            {
                start = true;
                g_kNTag = mn;
            }
        }
        g_kNSh = sh;
        g_kNPos = pos;
    }
    kick_step(g_kND, g_kN, start, "npc", g_kNTag, FL("pashdiagt", 0.45) / std::max(0.05, FL("pashdiagnd", 1)));
}
void sh_diag(Body &P, bool start)
{
    if (FL("pashdiag", 0) != 1)
        return;
    npc_diag();
    kick_step(P.shd, P.pawn, start, "puppet", P.wskel, FL("pashdiagt", 0.45));
}
void rl_diag(Body &P)
{
    double now = x0::now();
    if (FL("pwrldiag", 0) != 1 || P.wcomps.empty() || !valid(P.wcomps[0]) || now > P.wrlUntil + 0.3 || now < P.rdAt)
        return;
    P.rdAt = now + FL("pwrldiagdt", 0.12);
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    const Ref &wc = P.wcomps[0];
    Vec3 br, bl, gr, gl, bw, go;
    bool ok = rd_sock(mesh, "jnt_r_hand", br) && rd_sock(mesh, "jnt_l_hand", bl) && rd_sock(wc, "jnt_r_hand", gr) &&
              rd_sock(wc, "jnt_l_hand", gl);
    rd_sock(mesh, "jnt_weapon", bw);
    rd_sock(wc, "jnt_offset", go);
    std::string mg;
    std::vector<Ref> all(P.wcomps.begin() + 1, P.wcomps.end());
    for (size_t i = 0; i < all.size() && mg.size() < 900; i++)
    {
        const Ref &sc = all[i];
        if (!valid(sc))
            continue;
        Call ks(sc, L"GetAttachSocketName");
        std::string sn = ks.run() ? ks.rn() : std::string();
        if (sn.find("magaz") == std::string::npos && sn.find("clip") == std::string::npos &&
            sn.find("belt") == std::string::npos && sn.find("shell") == std::string::npos &&
            sn.find("bullet") == std::string::npos)
            continue;
        Vec3 cl{}, sl{};
        Call g(sc, L"K2_GetComponentLocation");
        if (!(g.run() && g.rv(cl)) || !rd_sock(wc, sn.c_str(), sl))
            continue;
        bool vis = false;
        bcall(sc, L"IsVisible", vis);
        mg += fmt(" %s_follow=%.1f %s_handl=%.1f %s_vis=%d", sn.c_str(), rd_dist(cl, sl), sn.c_str(), rd_dist(cl, bl),
                  sn.c_str(), vis ? 1 : 0);
    }
    int gate = x0::is_a(wc, L"SkeletalMeshComponent") ? mesh_kids_gate(wc.address(), false) : -2;
    LOG(fmt("body.rrdiag ok=%d dt_s=%.2f n=%d dr_cm=%.1f dl_cm=%.1f hands_cm=%.1f wpn_cm=%.1f off_cm=%.1f gate=%d%s",
            ok ? 1 : 0, now - P.wrlT0, P.rdN++, rd_dist(br, gr), rd_dist(bl, gl), rd_dist(br, bl), rd_dist(bw, go),
            rd_dist(go, br), gate, mg.c_str()));
}
bool rl_ammo_part(const std::string &path)
{
    return path.find("bullet") != std::string::npos && path.find("shell") == std::string::npos;
}
void rl_ammo(Body &P)
{
    double now = x0::now();
    bool live = now < P.wrlUntil && !P.wcomps.empty() && valid(P.wcomps[0]);
    std::string fam = P.wstr ? lg::pa_famc(C, *P.wstr) : (!P.pendFam.empty() ? P.pendFam : std::string("bh"));
    bool rifle = live && !fam.empty() && fam != "pt";
    bool wantAmmo = rifle && FL("pwrlammo", 0) == 1 && FL("pupammo", 1) == 1;
    if (wantAmmo != P.rlAmmo)
    {
        int n = 0;
        for (size_t i = 1; i < P.wcomps.size(); i++)
        {
            const Ref &sc = P.wcomps[i];
            if (!valid(sc))
                continue;
            Ref sm = pref(sc, "StaticMesh");
            if (!valid(sm) || !rl_ammo_part(sfull(sm)))
                continue;
            Call(sc, L"SetVisibility").b(L"bNewVisibility", wantAmmo).b(L"bPropagateToChildren", false).run();
            n++;
        }
        P.rlAmmo = wantAmmo;
        if (n)
            LOG(fmt("body.reload_ammo vis=%d parts=%d", wantAmmo ? 1 : 0, n));
    }
}
void pup_weapon(Body &P)
{
    pup_kids(P);
    if (!P.wcomps.empty() && valid(P.wcomps[0]))
        rl_hand(P);
    rl_ammo(P);
    rl_diag(P);
    bolt_place(P);
    knife_place(P);
    if (FL("pwsnap", 0) == 1)
        pw_snap(P);
    std::string x1;
    x0::rpart("@W", x1, g_cv);
    size_t h = x1.find('#');
    if (h != std::string::npos)
        x1 = x1.substr(0, h);
    std::string wHash, wFam;
    if (lg::w2_parse(x1, wHash, wFam))
    {
        P.pendFam = wFam;
        std::string t;
        x1 = x0::look_get(wHash, t) ? t : std::string();
        if (!x1.empty())
            P.pendFam.clear();
    }
    else if (x1.compare(0, 3, "W1~") == 0)
    {
        P.pendFam.clear();
    }
    if (FL("pupweapon", 1) != 1)
    {
        x1 = "W1~~";
        P.pendFam.clear();
    }
    if (x1.empty() || (P.wstr && x1 == *P.wstr))
        return;
    double wnow = x0::now();
    bool wlive = wnow < P.wrlUntil;
    if (P.wstr && lg::wrl_hold(C, *P.wstr, x1, wlive))
        return;
    if (wlive && !(P.wstr && lg::w_same_part(*P.wstr, x1)))
        P.wrlUntil = 0;
    if (P.wstr)
    {
        if (auto e = lg::pa_equip_swap(C, *P.wstr, x1))
        {
            P.eqSt = e;
            P.eqUntil = x0::now() + FL("paeqt", 0.8);
            LOG(fmt("body.wpn_swap from=%s to=%s state=%s", lg::pa_famc(C, *P.wstr).c_str(), lg::pa_famc(C, x1).c_str(),
                    P.eqSt->c_str()));
        }
    }
    P.wstr = x1;
    for (auto it = P.wcomps.rbegin(); it != P.wcomps.rend(); ++it)
        if (valid(*it))
            destroy_comp_item(*it);
    P.wcomps.clear();
    P.wsComp.reset();
    P.wHidSeen = 0;
    P.rlAmmo = false;
    std::string art;
    bool hasArt = lg::w_art(x1, art) && FL("paart", 1) == 1;
    if (hasArt)
        P.art = art;
    else
        P.art.reset();
    std::string det;
    bool hasDet = lg::w_det(x1, det) && FL("padet", 1) == 1;
    if (hasDet && !hasArt)
        P.det = det;
    else
        P.det.reset();
    pup_gun(P, x1);
    if (wnow < P.wrlUntil)
        wrl_play(P, wnow - P.wrlT0);
    if (hasArt)
        pup_art(P, art);
    else if (hasDet)
        pup_det(P, det);
    // A weapon rebuilt while the peer is downed must not flash beside the fallen body.
    pup_wpn_vis(P, wnow);
}

void pup_art(Body &P, const std::string &spec)
{
    lg::ArtVis vis = lg::art_decode(spec);
    if (vis.meshes.empty() && vis.vfx.empty())
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    std::string sock = FS("paartsock");
    if (sock.empty() || sock == "nil")
        sock = "jnt_item";
    bool hasSock = false;
    {
        std::wstring ws = W(sock);
        Call d(mesh, L"DoesSocketExist");
        d.n(L"InSocketName", ws.c_str());
        if (d.run())
            hasSock = d.rb();
    }
    Ref root = add_comp(P.pawn, L"/Script/Engine.SceneComponent", true);
    if (!valid(root))
    {
        LOG("body.puppet_art ok=0 why=add_comp_failed");
        return;
    }
    attach(root, mesh, sock);
    Call(root, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", Vec3{FL("paartx", 0), FL("paarty", 0), FL("paartz", 0)})
        .r(L"NewRotation", Rot{FL("paartp", 0), FL("paartw", 0), FL("paartr", 0)})
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    P.wcomps.push_back(root);
    int nMesh = 0, nVfx = 0;
    for (const lg::ArtMesh &m : vis.meshes)
    {
        Ref ma = asset(m.path);
        if (!valid(ma))
            continue;
        Ref sc = add_comp(
            P.pawn, m.skel ? L"/Script/Engine.PoseableMeshComponent" : L"/Script/Engine.StaticMeshComponent", true);
        if (!valid(sc))
            continue;
        if (m.skel)
            Call(sc, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", ma).b(L"bReinitPose", true).run();
        else
            Call(sc, L"SetStaticMesh").o(L"NewMesh", ma).run();
        Call(sc, L"SetCollisionEnabled").i(L"NewType", 0).run();
        Call(sc, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
        for (size_t i = 0; i < m.mats.size(); ++i)
        {
            if (m.mats[i].empty())
                continue;
            Ref mat = asset(m.mats[i]);
            if (valid(mat))
                Call(sc, L"SetMaterial").i(L"ElementIndex", (int64_t)i).o(L"Material", mat).run();
        }
        attach(sc, root, "None");
        Call(sc, L"K2_SetRelativeLocationAndRotation")
            .v(L"NewLocation", Vec3{m.tx, m.ty, m.tz})
            .r(L"NewRotation", Rot{m.rp, m.ry, m.rr})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
        Call(sc, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{m.sx, m.sy, m.sz}).run();
        P.wcomps.push_back(sc);
        nMesh++;
    }
    if (!vis.vfx.empty())
    {
        Ref nfl = x0::find_path(L"/Script/Niagara.Default__NiagaraFunctionLibrary");
        if (valid(nfl))
        {
            for (const lg::ArtVfx &v : vis.vfx)
            {
                Ref sys = asset(v.path);
                if (!valid(sys))
                    continue;
                Call sp(nfl, L"SpawnSystemAttached");
                sp.o(L"SystemTemplate", sys)
                    .o(L"AttachToComponent", root)
                    .n(L"AttachPointName", L"None")
                    .v(L"Location", Vec3{v.tx, v.ty, v.tz})
                    .r(L"Rotation", Rot{v.rp, v.ry, v.rr})
                    .i(L"LocationType", 0)
                    .b(L"bAutoDestroy", false)
                    .b(L"bAutoActivate", true)
                    .i(L"PoolingMethod", 0)
                    .b(L"bPreCullCheck", true);
                Ref nc = sp.run() ? sp.ro() : Ref{};
                if (valid(nc))
                {
                    Call(nc, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{v.sx, v.sy, v.sz}).run();
                    P.wcomps.push_back(nc);
                    nVfx++;
                }
            }
        }
    }
    LOG(fmt("body.puppet_art ok=1 meshes=%d vfx=%d sock=%s sock_exists=%d", nMesh, nVfx, lf_quote(sock).c_str(),
            hasSock ? 1 : 0));
}

void pup_det(Body &P, const std::string &det)
{
    std::string path = det.empty() ? std::string(lg::kDetDef) : det;
    Ref da = asset(path);
    if (!valid(da))
    {
        LOG("body.puppet_det ok=0 why=no_mesh path=" + lf_quote(path));
        return;
    }
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    std::string sock = FS("padetsock");
    if (sock.empty() || sock == "nil")
        sock = "jnt_item";
    bool hasSock = false;
    {
        std::wstring ws = W(sock);
        Call d(mesh, L"DoesSocketExist");
        d.n(L"InSocketName", ws.c_str());
        if (d.run())
            hasSock = d.rb();
    }
    Ref dc = add_comp(P.pawn, L"/Script/Engine.PoseableMeshComponent", true);
    if (!valid(dc))
    {
        LOG("body.puppet_det ok=0 why=add_comp_failed");
        return;
    }
    Call(dc, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", da).b(L"bReinitPose", true).run();
    attach(dc, mesh, sock);
    Call(dc, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", Vec3{FL("padetx", 0), FL("padety", 0), FL("padetz", 0)})
        .r(L"NewRotation", Rot{FL("padetp", 0), FL("padetw", 0), FL("padetr", 0)})
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    P.wcomps.push_back(dc);
    LOG(fmt("body.puppet_det ok=1 mesh=%s model=%s sock=%s sock_exists=%d", leaf_dot(path).c_str(),
            lg::det_model(path).c_str(), sock.c_str(), hasSock ? 1 : 0));
}

void pup_gun(Body &P, const std::string &x1)
{
    std::string part, statics;
    P.wBolt = false;
    P.wKnife = false;
    if (!lg::w1_split(x1, part, statics) || part.empty())
    {
        LOG("body.puppet_wpn mesh=none");
        return;
    }
    lg::WPart wp = lg::w_part(part);
    if (!wp.ok)
        return;
    Ref wa = asset(wp.pth);
    if (!valid(wa))
    {
        LOG("body.puppet_wpn ok=0 why=no_mesh path=" + lf_quote(wp.pth));
        return;
    }
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    std::string sock = lg::w_sock(C, wp.pth, wp.psock);
    bool hasSock = false;
    {
        std::wstring ws = W(sock);
        Call d(mesh, L"DoesSocketExist");
        d.n(L"InSocketName", ws.c_str());
        if (d.run())
            hasSock = d.rb();
    }
    std::wstring wcls = W(lg::w_cls(C));
    Ref wc = add_comp(P.pawn, wcls.c_str(), true);
    if (!valid(wc))
    {
        LOG("body.puppet_wpn ok=0 why=add_comp_failed");
        return;
    }
    Call(wc, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", wa).b(L"bReinitPose", true).run();
    Ref wsk = ocall(wa, L"GetSkeleton");
    P.wskel = valid(wsk) ? x0::obj_name(wsk) : std::string();
    if (x0::is_a(wc, L"SkeletalMeshComponent"))
    {
        Call(wc, L"SetCollisionEnabled").i(L"NewType", 0).run();
        x0::prop_set<uint8_t>(wc, "VisibilityBasedAnimTickOption", (uint8_t)0);
        x0::prop_set<bool>(wc, "bPauseAnims", false);
        if (!(x0::now() < P.wrlUntil))
        {
            const char *posePath = lg::w_pose_clip(P.wskel);
            Ref sq = posePath ? seq_asset(posePath) : Ref{};
            if (valid(sq) && Call(wc, L"PlayAnimation").o(L"NewAnimToPlay", sq).b(L"bLooping", false).run())
            {
                Call(wc, L"SetPosition").f(L"InPos", 0.0f).b(L"bFireNotifies", false).run();
                Call(wc, L"SetPlayRate").f(L"Rate", 0.0f).run();
            }
        }
    }
    attach(wc, mesh, sock);
    P.wBolt = lg::w_bolt(C, wp.pth);
    P.wKnife = lg::w_knife(C, wp.pth);
    P.bKey.clear();
    P.wcomps.push_back(wc);
    P.wsock = sock;
    bolt_place(P);
    knife_place(P);
    P.wsComp = wc;
    P.wsHand = false;
    std::map<std::string, Ref> byName;
    byName[wp.pname] = wc;
    int ns = 0;
    std::vector<std::string> pend = lg::split_nonempty(statics, '|');
    for (int round = 0; round < 5; round++)
    {
        std::vector<std::string> rest;
        for (const std::string &ent : pend)
        {
            lg::WStatic sd = lg::w_static(ent);
            if (sd.ok && byName.count(sd.par))
            {
                Ref sa = asset(sd.path);
                if (!valid(sa))
                    continue;
                if (sd.v.size() < 9)
                    continue;
                bool allv = true;
                for (int i = 0; i < 9; i++)
                    if (!sd.v[i])
                        allv = false;
                if (!allv)
                    continue;
                Ref sc = add_comp(P.pawn, L"/Script/Engine.StaticMeshComponent", true);
                if (!valid(sc))
                    continue;
                Call(sc, L"SetStaticMesh").o(L"NewMesh", sa).run();
                Call(sc, L"SetCollisionEnabled").i(L"NewType", 0).run();
                attach(sc, byName[sd.par], sd.sock);
                auto &v = sd.v;
                Call(sc, L"K2_SetRelativeLocationAndRotation")
                    .v(L"NewLocation", Vec3{*v[0], *v[1], *v[2]})
                    .r(L"NewRotation", Rot{*v[3], *v[4], *v[5]})
                    .b(L"bSweep", false)
                    .b(L"bTeleport", true)
                    .run();
                Call(sc, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{*v[6], *v[7], *v[8]}).run();
                if (FL("pupammo", 1) == 1 &&
                    (sd.path.find("bullet") != std::string::npos || sd.path.find("shell") != std::string::npos))
                    Call(sc, L"SetVisibility").b(L"bNewVisibility", false).b(L"bPropagateToChildren", false).run();
                byName[sd.nm] = sc;
                ns++;
                P.wcomps.push_back(sc);
            }
            else if (sd.ok)
                rest.push_back(ent);
        }
        pend = rest;
        if (pend.empty())
            break;
    }
    LOG(fmt("body.puppet_wpn ok=1 mesh=%s sock=%s sock_exists=%d statics=%d orphans=%d cls=%s skel=%s reload=%d",
            leaf_dot(wp.pth).c_str(), sock.c_str(), hasSock ? 1 : 0, ns, (int)pend.size(),
            lg::leaf_of(lg::w_cls(C), '.').c_str(), P.wskel.c_str(), lg::wrl_ent(P.wskel) != nullptr ? 1 : 0));
    rl_hand(P);
}

int wd_state(const Ref &pawn)
{
    Call c(pawn, L"GetWoundedState_BP");
    return c.run() ? (int)c.ri() : -1;
}
bool pup_god(Body &P, bool on)
{
    if (!P.uid)
    {
        P.uid = guid_of(P.pawn);
        if (P.uid)
            publish_keep_uids();
    }
    Ref b = x0::first_of(L"CustomConsoleManagerBuild");
    bool ok = P.uid && valid(b) &&
              Call(b, L"XSetEntityUnkillableByUID").i(L"EntityUID", *P.uid).b(L"bGodModeState", on).run();
    if (ok)
        P.wdGod = on;
    return ok;
}
float pup_hp(const Ref &pawn)
{
    float f = -1;
    fcall(pawn, L"GetHP", f);
    return f;
}
void pup_down(Body &P, bool down, const char *why, double now)
{
    if (!P.wdFor.same(P.pawn))
    {
        P.wdFor = P.pawn;
        P.wd = P.wdOut = P.wdGod = P.wdPromptReady = P.wdHealed = false;
        P.wdBadSince = 0;
        P.wdBaseHoldSecs = 0.0;
        P.wdHealUntil = 0.0;
        P.whc.reset();
        pup_mute_bark(P, false);
        P.wdTry = 0;
        P.wdNext = P.wdLogAt = 0;
        if (valid(P.pawn) && !down)
        {
            int st = wd_state(P.pawn);
            if (st > 0 && st != 3)
            {
                P.wdOut = true;
                P.wdAt = 0;
                double mh = 0;
                bool hpOk = max_hp(P.pawn, mh) && Call(P.pawn, L"ForceSetHP").i(L"HP", (int64_t)mh).run();
                LOG(fmt("body.puppet_wake_adopted ok=%d state=%d hp=%.0f", hpOk ? 1 : 0, st, mh));
            }
        }
    }
    if (!valid(P.pawn))
        return;
    bool want = down && FL("downanim", 1) == 1;
    if (want && !P.wd)
    {
        if (now < P.wdNext)
            return;
        if (wd_state(P.pawn) == 3)
        {
            P.wdNext = now + 0.35; // wake-up still running: FallWounded would be ignored
            return;
        }
        int ty = (int)FL("downanimtype", 2);
        bool god = pup_god(P, true);
        bool ok = Call(P.pawn, L"FallWounded").i(L"NewWoundedType", ty).run();
        const int stAfter = ok ? wd_state(P.pawn) : -1;
        if (ok && stAfter != 1 && stAfter != 2)
        {
            if (now >= P.wdLogAt)
            {
                P.wdLogAt = now + 2.0;
                LOG(fmt("body.puppet_fall ok=0 why=state_ignored type=%d state=%d hp=%.0f uid=%s", ty, stAfter,
                        pup_hp(P.pawn), ostr(P.uid).c_str()));
            }
            if (god)
                pup_god(P, false);
            P.wdNext = now + 0.5;
            return;
        }
        if (!ok)
        {
            if (god)
                pup_god(P, false);
            P.wdNext = now + 0.5;
            if (now >= P.wdLogAt)
            {
                P.wdLogAt = now + 2.0;
                LOG(fmt("body.puppet_fall ok=0 type=%d state=%d hp=%.0f uid=%s", ty, wd_state(P.pawn), pup_hp(P.pawn),
                        ostr(P.uid).c_str()));
            }
            return;
        }
        P.wdNext = 0;
        P.wd = true;
        P.wdBadSince = 0;
        P.wdOut = false;
        P.wdHealed = false;
        P.wdHealUntil = 0.0;
        if (P.pm.clip)
            pm_clip_stop(P.pm, pm_ai(P));
        if (FL("reviveitem", 1) == 1 && FL("revnative", 1) == 1)
            pup_wounded_iso(P, true);
        LOG(fmt("body.puppet_fall ok=1 type=%d state=%d hp=%.0f god=%d uid=%s prompt=%d", ty, wd_state(P.pawn),
                pup_hp(P.pawn), god ? 1 : 0, ostr(P.uid).c_str(), P.wdPromptReady ? 1 : 0));
        lg::wd_arm(P.ww, now);
        P.wwAt = now + 0.5;
        return;
    }
    if (want && P.wd)
    {
        if (!P.wdHealed)
        {
            const int st = wd_state(P.pawn);
            if (lg::wd_stuck(P.wdBadSince, st, now))
            {
                P.wd = false;
                pup_wounded_iso(P, false);
                if (P.wdGod)
                    pup_god(P, false);
                P.wdNext = now + 0.5;
                LOG(fmt("body.puppet_down_recover state=%d hp=%.0f uid=%s", st, pup_hp(P.pawn), ostr(P.uid).c_str()));
                return;
            }
        }
        const bool wantIso = !P.wdHealed && FL("reviveitem", 1) == 1 && FL("revnative", 1) == 1;
        if (wantIso && !P.wdPromptReady)
            pup_wounded_iso(P, true);
        else if (!wantIso && P.wdPromptReady)
            pup_wounded_iso(P, false);
        else if (P.wdPromptReady && valid(P.whc))
            whc_apply_hold(P, P.whc);
        if (FL("downwatch", 1) == 1 && now >= P.wwAt)
        {
            P.wwAt = now + 0.5;
            std::string m = lg::wd_watch(P.ww, wd_state(P.pawn), pup_hp(P.pawn), now, 35);
            if (!m.empty())
                LOG(m);
        }
        return;
    }
    if (!want && P.wd)
    {
        P.wd = false;
        P.wdOut = true;
        P.wdTry = 0;
        P.wdAt = 0;
        P.wdNext = P.wdLogAt = 0;
        pup_wounded_iso(P, false);
        double mh = 0;
        bool hpOk = max_hp(P.pawn, mh) && Call(P.pawn, L"ForceSetHP").i(L"HP", (int64_t)mh).run();
        bool god = P.wdGod ? pup_god(P, false) : true;
        LOG(fmt("body.puppet_down_end why=%s hp=%.0f hp_ok=%d god_off_ok=%d heal=%d", lf_quote(why).c_str(), mh,
                hpOk ? 1 : 0, god ? 1 : 0, P.wdHealed ? 1 : 0));
    }
    if (!P.wdOut)
    {
        if (P.wdHealed && now >= P.wdHealUntil)
        {
            P.wdHealed = false;
            pup_mute_bark(P, false);
        }
        return;
    }
    if (now < P.wdAt)
        return;
    int st = wd_state(P.pawn);
    if (st == 0 || st == 3 || st < 0 || P.wdTry >= 10 || (P.wdHealed && st == 2 && now >= P.wdHealUntil))
    {
        P.wdOut = false;
        if (now >= P.wdHealUntil)
        {
            P.wdHealed = false;
            pup_mute_bark(P, false);
        }
        LOG(fmt("body.puppet_wake_done state=%d tries=%d", st, P.wdTry));
        return;
    }
    if (P.wdHealed && st != 1)
    {
        P.wdAt = now + 0.25;
        return;
    }
    bool ok = Call(P.pawn, L"WakeUpWounded").b(L"bHeal", P.wdHealed).run();
    P.wdTry++;
    P.wdAt = now + 0.5;
    LOG(fmt("body.puppet_wake_try ok=%d prev_state=%d try=%d heal=%d", ok ? 1 : 0, st, P.wdTry, P.wdHealed ? 1 : 0));
}

void pup_sleep(Body &P, bool want, double speed = 0.0)
{
    if (speed > kSleepMaxSpeed)
        want = false;
    if (!want)
    {
        P.sleepFail = false;
        if (!P.sleepAnim)
            return;
        if (valid(P.pawn))
        {
            Ref ai = pm_ai(P);
            if (valid(ai) && valid(P.sleepMon))
                Call(ai, L"Montage_Stop").f(L"InBlendOutTime", 0.25f).o(L"Montage", P.sleepMon).run();
        }
        P.pm.clip.reset();
        P.pm.mon.reset();
        P.pm.clipAI = 0;
        P.sleepAnim = false;
        P.sleepMon.reset();
        LOG("body.puppet_sleep act=stop");
        return;
    }
    if (!valid(P.pawn))
        return;
    Ref ai = pm_ai(P);
    if (!valid(ai))
        return;
    if (P.sleepAnim && valid(P.sleepMon))
    {
        Call isP(ai, L"Montage_IsPlaying");
        isP.o(L"Montage", P.sleepMon);
        if (isP.run() && isP.rb())
            return;
    }
    static constexpr std::string_view kSleepMon =
        "/Game/_STALKER2/Animations/Characters/AnimSequences/bh/contextual/lie_bed/MG_tp_bs.MG_tp_bs";
    Ref mon = valid(P.sleepMon) ? P.sleepMon : seq_asset(kSleepMon);
    bool ok = false;
    if (valid(mon))
    {
        Call play(ai, L"Montage_Play");
        play.o(L"MontageToPlay", mon)
            .f(L"InPlayRate", 1.0f)
            .i(L"ReturnValueType", 0)
            .f(L"InTimeToStartMontageAt", 0.0f)
            .b(L"bStopAllMontages", true);
        ok = play.run() && play.rf() > 0.0f;
        if (ok)
        {
            Call(ai, L"Montage_JumpToSection").n(L"SectionName", L"idle_a").o(L"Montage", mon).run();
            P.sleepMon = mon;
            P.pm.clip.reset();
            P.pm.mon.reset();
            P.pm.clipAI = 0;
        }
    }
    if (ok)
    {
        if (!P.sleepAnim)
            LOG("body.puppet_sleep act=start ok=1");
        P.sleepAnim = true;
        P.sleepFail = false;
    }
    else if (!P.sleepFail)
    {
        LOG("body.puppet_sleep act=start ok=0");
        P.sleepFail = true;
    }
}

std::optional<double> vz_trace(double x, double y, double z0, double z1)
{
    Ref ksl = x0::find_path(L"/Script/Engine.Default__KismetSystemLibrary");
    Ref w = x0::world();
    if (!valid(ksl) || !valid(w))
        return std::nullopt;
    std::vector<void *> skip;
    Ref lp = local_pawn();
    if (valid(lp))
        skip.push_back(lp.get());
    for (const Pl &p : S().pl)
    {
        if (valid(p.tgt.pawn))
            skip.push_back(p.tgt.pawn.get());
        if (valid(p.pup.pawn))
            skip.push_back(p.pup.pawn.get());
    }
    struct Arr
    {
        void *d;
        int32_t n, m;
    } ign{skip.empty() ? nullptr : skip.data(), static_cast<int32_t>(skip.size()), static_cast<int32_t>(skip.size())};
    Call c(ksl, L"LineTraceSingle");
    c.o(L"WorldContextObject", w)
        .v(L"Start", Vec3{x, y, z0})
        .v(L"End", Vec3{x, y, z1})
        .i(L"TraceChannel", 0)
        .b(L"bTraceComplex", false)
        .raw(L"ActorsToIgnore", &ign, static_cast<int>(sizeof ign))
        .i(L"DrawDebugType", 0)
        .b(L"bIgnoreSelf", true)
        .f(L"DrawTime", 0.0f);
    if (!c.run() || !c.rb())
        return std::nullopt;
    Vec3 ip;
    if (!c.rv(ip, L"OutHit.ImpactPoint"))
        return std::nullopt;
    return ip.z;
}

void vz_set(Body &P, double nc)
{
    if (nc != P.vzCur && valid(P.vzMesh))
        Call(P.vzMesh, L"K2_SetRelativeLocation")
            .v(L"NewLocation", Vec3{P.vzBase.x, P.vzBase.y, P.vzBase.z + nc})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
    P.vzCur = nc;
}

void vz_begin(Body &P, double now)
{
    Ref mesh = pref(P.pawn, "Mesh");
    Vec3 A;
    Rot R;
    if (!valid(mesh) || !loc(P.pawn, A) || !rot(P.pawn, R))
        return;
    if (!P.vzMesh.same(mesh) || P.vzCur == 0)
    {
        Vec3 b;
        if (!x0::prop<Vec3>(mesh, "RelativeLocation", b))
            return;
        P.vzMesh = mesh;
        P.vzBase = b;
        P.vzCur = 0;
    }
    Ref cap = pref(P.pawn, "CapsuleComponent");
    float h = 0;
    P.vzHh = (valid(cap) && fcall(cap, L"GetScaledCapsuleHalfHeight", h) && h > 10) ? (double)h : P.pfH.value_or(90);
    double feet = A.z - P.vzHh, up = FL("pavtzup", 150), yr = nola::math::deg_to_rad(R.yaw);
    P.vzOx = A.x;
    P.vzOy = A.y;
    P.vzDx = std::cos(yr);
    P.vzDy = std::sin(yr);
    std::vector<std::pair<double, std::optional<double>>> pts;
    double scan = FL("pavtzscan", 250);
    for (double d = 0; d <= scan; d += 10)
        pts.push_back({d, vz_trace(A.x + P.vzDx * d, A.y + P.vzDy * d, feet + up, feet - 10)});
    P.vzS = lg::vz_scan(pts, feet, up, FL("pavtzmin", 25));
    P.vzOn = true;
    P.vzAt = now;
    P.vzMax = 0;
    if (++P.vzLog <= 50)
    {
        if (P.vzS.ok)
            LOG(fmt("body.vaultz_start hit=1 d0_cm=%.0f d1_cm=%.0f yaw=%.0f top_cm=%.0f", P.vzS.d0, P.vzS.d1, R.yaw,
                    P.vzS.top - feet));
        else
            LOG(fmt("body.vaultz_start hit=0 scan_cm=%.0f yaw=%.0f", scan, R.yaw));
    }
}

void vault_lift(Body &P, double now)
{
    if (FL("pavtz", 1) != 1)
    {
        if (P.vzCur != 0)
            vz_set(P, 0);
        P.vzOn = false;
        return;
    }
    bool vt = P.acSt && *P.acSt == "acvt";
    if (vt && P.acTok && P.acTok != P.vzTok)
    {
        P.vzTok = P.acTok;
        vz_begin(P, now);
    }
    if (vt)
        P.vzUntil = std::max(P.vzUntil, P.acUntil + FL("pavtzt", 0.4));
}

void vz_frame()
{
    double now = x0::now();
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        Body &P = S().pl[v].pup;
        if (!P.vzOn && P.vzCur == 0)
            continue;
        CvScope cv(v);
        if (!valid(P.pawn) || !valid(P.vzMesh) || !P.vzMesh.same(pref(P.pawn, "Mesh")))
        {
            P.vzOn = false;
            P.vzCur = 0;
            P.vzMesh = Ref{};
            continue;
        }
        bool on = P.vzOn && now < P.vzUntil && FL("pavtz", 1) == 1;
        double want = 0;
        Vec3 A;
        if (on && loc(P.pawn, A))
        {
            double s = (A.x - P.vzOx) * P.vzDx + (A.y - P.vzOy) * P.vzDy;
            want = lg::vz_lift(P.vzS, s, A.z - P.vzHh, FL("pavtzr", 40), FL("pavtzramp", 60), FL("pavtzm", 5));
        }
        double dt = P.vzAt > 0 ? now - P.vzAt : 0;
        P.vzAt = now;
        vz_set(P, lg::vz_step(P.vzCur, want, dt, FL("pavtzrate", 800)));
        P.vzMax = std::max(P.vzMax, P.vzCur);
        if (!on && P.vzOn)
        {
            P.vzOn = false;
            if (P.vzLog <= 50)
                LOG(fmt("body.vaultz_end max_lift_cm=%.0f", P.vzMax));
        }
    }
}

const std::unordered_map<std::string, std::string> &armor_gen_map()
{
    static bool init = false;
    static std::unordered_map<std::string, std::string> map;
    if (!init)
    {
        init = true;
        std::string txt;
        if (x0::table("pup_armor_gen.tsv", txt))
        {
            for (std::string ln : x0::split(txt, '\n', false))
            {
                if (!ln.empty() && ln.back() == '\r')
                    ln.pop_back();
                auto c = x0::split(ln, '\t', true);
                if (c.size() >= 2 && !c[0].empty() && !c[1].empty())
                    map[c[0]] = c[1];
            }
        }
    }
    return map;
}
const std::unordered_set<std::string> &armor_sids()
{
    static bool init = false;
    static std::unordered_set<std::string> set;
    if (!init)
    {
        init = true;
        std::string txt;
        if (x0::table("s2u_equip.tsv", txt))
        {
            s2m_equip::parse(txt, [&](s2m_equip::Row &&r) {
                if (r.kind == "armor")
                    set.insert(std::move(r.sid));
            });
        }
        for (const auto &[k, _] : armor_gen_map())
            set.insert(k);
    }
    return set;
}
bool is_armor_sid(const std::string &sid)
{
    return s2m_armor::is_armor_sid(sid, armor_sids());
}
bool read_local_worn(uint64_t pa, s2m_worn::Worn &out)
{
    out.clear();
    std::string ws;
    if (s2n_join_api_worn(pa, &ws))
    {
        out = s2m_worn::parse(ws);
        return true;
    }
    // Fallback: s2n_join_api_worn aborts the entire map if any non-armor slot fails tok_ok;
    // read slots individually via s2x_isn so slot 5/6 changes never get stuck.
    if (!s2x_isn::ready())
        return false;
    uint32_t eqIds[17] = {};
    if (!s2x_isn::eq_uids(static_cast<uintptr_t>(pa), eqIds))
        return false;
    for (int s = 1; s <= 16; ++s)
    {
        uint32_t uid = eqIds[s];
        if (uid == 0 || uid >= 0xfffffff0u)
            continue;
        s2x_is::IState st;
        if (!s2x_isn::capture(uid, st) || !s2m_worn::sidOk(st.sid))
            continue;
        out[s] = st.sid;
    }
    return true;
}
void refresh_self_scan()
{
    St &s = S();
    bool busy = s2m_lshold_busy() || s2m_save_join_busy() || s2m_travel_tpf_busy();
    if (s.wasGateBusy && !busy)
    {
        s.self.at = 0;
        s.self.wname.clear();
        s.eqNextAt = 0;
    }
    s.wasGateBusy = busy;
}

// "sk_ful_x:v,sk_fac_y:h": the skeletal parts of a pawn with an asset, shown or hidden. Diagnostic only.
std::string pawn_parts_str(const Ref &pawn)
{
    std::string list;
    int n = 0;
    for (const Ref &c : comps(pawn, L"/Script/Engine.SkeletalMeshComponent"))
    {
        if (!valid(c))
            continue;
        Ref a = ocall(c, L"GetSkeletalMeshAsset");
        if (!valid(a))
            continue;
        bool vis = true;
        bool shown = !bcall(c, L"IsVisible", vis) || vis;
        bool ons = false;
        if (x0::prop<bool>(c, "bOwnerNoSee", ons) && ons)
            shown = false;
        if (++n > 16)
            break;
        if (!list.empty())
            list += ',';
        list += lg::det_lower(leaf_dot(sfull(a)));
        list += shown ? ":v" : ":h";
    }
    return list.empty() ? std::string("-") : list;
}

std::string eq_str()
{
    if (FL("puparmor", 0) != 1)
        return "";
    refresh_self_scan();
    St &s = S();
    Ref pawn = local_pawn();
    if (!valid(pawn))
    {
        s.eqCached.clear();
        s.eqPicks = lg::EqPicks{};
        s.eqLastPawn = 0;
        s.eqNextAt = 0;
        return "";
    }
    double now = x0::now();
    uint64_t pa = pawn.address();
    if (pa != s.eqLastPawn)
    {
        s.eqLastPawn = pa;
        s.eqPicks = lg::EqPicks{};
        s.eqNextAt = 0;
        s.self.at = 0;
    }
    if (now < s.eqNextAt)
        return s.eqCached;
    s.eqNextAt = now + 0.5;
    s2m_worn::Worn parsed;
    if (!read_local_worn(pa, parsed))
        return s.eqCached;
    s2m_worn::Worn filt = s2m_armor::filter_worn_armor(parsed, armor_sids());
    std::string out = s2m_worn::str(filt);
    if (out.empty())
        out = "-";
    // The generator picks this body holds are read and logged (`list=`) whether or not they are sent;
    // with `puplist` on they ride the EQ value for a few seconds after a change and then every so often
    // (the receiver keeps them), so the other side can dress the puppet like this body. Bare ("-")
    // bodies keep the plain value older peers expect.
    const bool listOn = FL("puplist", 0) == 1;
    std::string wire = out;
    if (out != "-")
    {
        char pk[lg::kEqPicksChars + 1] = {};
        std::string sample;
        if (s2n_nat_body_picks(pa, pk, static_cast<int>(sizeof pk)))
            sample = lg::eq_picks_clean(pk);
        lg::eq_picks_step(s.eqPicks, out, sample);
        if (listOn && !s.eqPicks.ready)
            return s.eqCached;
        if (listOn && lg::eq_picks_window(s.eqPicks, now))
            wire = lg::eq_join(out, s.eqPicks.stable);
    }
    else
        s.eqPicks = lg::EqPicks{};
    s.eqCached = wire;
    const std::string logKey = lg::eq_join(out, s.eqPicks.stable) + (listOn ? "|1" : "|0");
    if (out == "-" || s.eqPicks.ready)
        if (logKey != s.eqLogged)
        {
            s.eqLogged = logKey;
            LOG(fmt("body.armor_local eq=%s list=%s sent=%d parts=%s", lf_quote(out).c_str(),
                    s.eqPicks.stable.empty() ? "-" : lf_quote(s.eqPicks.stable).c_str(), listOn ? 1 : 0,
                    lf_quote(pawn_parts_str(pawn)).c_str()));
        }
    return s.eqCached;
}
void pup_armor(Body &P)
{
    if (FL("puparmor", 0) != 1 || !valid(P.pawn))
        return;
    std::string eqs;
    x0::rpart("EQ", eqs, g_cv);
    if (eqs.empty())
        return;
    if (P.eqStr && *P.eqStr == eqs)
        return;
    double now = x0::now();
    if (now < P.armorTryAt)
        return;
    const auto &gmap = armor_gen_map();
    const lg::Dress dress = lg::armor_dress(lg::eq_latch(P.eqLatch, eqs), gmap, FL("puplist", 0) == 1);
    const s2m_armor::ResolvedArmor &res = dress.armor;
    if (!res.mapped)
    {
        P.eqStr = eqs;
        LOG(fmt("body.armor_unmapped eq=%s table=%zu", lf_quote(eqs).c_str(), gmap.size()));
        return;
    }
    const std::string wantKey = dress.key();
    if (!s2m_armor::should_redress(P.armorKey, wantKey))
    {
        P.eqStr = eqs;
        return;
    }
    int mBefore = (int)comps(P.pawn, L"/Script/Engine.SkeletalMeshComponent").size();
    char picksBuf[512] = {};
    int noop = 0;
    bool ok = s2n_nat_redress_ex(P.pawn.address(), res.suitGen.c_str(), res.helmetMesh.c_str(), true, picksBuf,
                                 static_cast<int>(sizeof picksBuf), &noop, dress.picks.c_str());
    if (ok)
    {
        P.eqStr = eqs;
        P.armorGen = res.suitGen;
        P.armorKey = wantKey;
        P.armorPicks = picksBuf;
        P.armorList = dress.picks;
        lg::parts_arm(P.parts, now, false);
        P.armorFails = 0;
        P.state.reset();
        P.uroFor.reset();
        P.uroMesh.reset();
        P.flRedressAt = now;
        S().farLookByPid.erase(cur_far_pid());
        far_drop(V().far);
        int mAfter = (int)comps(P.pawn, L"/Script/Engine.SkeletalMeshComponent").size();
        LOG(fmt("body.armor_redress ok=1 noop=%d eq=%s gen=%s helmet=%s picks=%s list=%s meshes_before=%d "
                "meshes_after=%d",
                noop, lf_quote(eqs).c_str(), lf_quote(res.suitGen).c_str(),
                res.helmetMesh.empty() ? "-" : lf_quote(res.helmetMesh).c_str(),
                picksBuf[0] ? lf_quote(picksBuf).c_str() : "-",
                dress.picks.empty() ? "-" : lf_quote(dress.picks).c_str(), mBefore, mAfter));
    }
    else
    {
        P.armorFails++;
        P.armorTryAt = now + (P.armorFails < 5 ? 0.5 : 5.0);
        if (P.armorFails <= 3 || P.armorFails % 10 == 0)
            LOG(fmt("body.armor_redress ok=0 eq=%s gen=%s helmet=%s try=%d", lf_quote(eqs).c_str(),
                    lf_quote(res.suitGen).c_str(), res.helmetMesh.empty() ? "-" : lf_quote(res.helmetMesh).c_str(),
                    P.armorFails));
    }
}

// Audits the puppet's body parts (body, face/mask, gloves, ...) after adoption and after every
// armor redress: a part that has an asset but does not render is shown again, and a pick with no
// rendering part at all re-dresses the puppet through pup_armor (bounded). Prop components the
// builder added (weapon, detector, artifact, PDA, flashlight) and shadow proxies are not parts.
void pup_parts(Body &P)
{
    if (FL("pupparts", 1) != 1 || !valid(P.pawn) || P.hidden)
        return;
    const double now = x0::now();
    if (!lg::parts_due(P.parts, now))
        return;
    auto is_prop = [&](const Ref &c) {
        if (c.same(P.wsComp) || c.same(P.pdaComp) || c.same(P.flMesh))
            return true;
        for (const Ref &w : P.wcomps)
            if (c.same(w))
                return true;
        std::string n = x0::obj_name(c);
        for (char &ch : n)
            ch = (char)std::tolower((unsigned char)ch);
        return n.find("shadow") != std::string::npos;
    };
    std::vector<lg::PartSt> st;
    std::vector<Ref> refs;
    for (const Ref &c : comps(P.pawn, L"/Script/Engine.SkeletalMeshComponent"))
    {
        if (!valid(c) || is_prop(c))
            continue;
        lg::PartSt s;
        Ref a = ocall(c, L"GetSkeletalMeshAsset");
        s.asset = valid(a);
        if (s.asset)
            s.leaf = lg::det_lower(leaf_dot(sfull(a)));
        bool vis = true;
        s.shown = !bcall(c, L"IsVisible", vis) || vis;
        bool ons = false;
        if (x0::prop<bool>(c, "bOwnerNoSee", ons) && ons)
            s.shown = false;
        st.push_back(std::move(s));
        refs.push_back(c);
    }
    const lg::PartPlan plan = lg::parts_plan(lg::parts_picks(P.armorList.empty() ? P.armorPicks : P.armorList), st);
    const lg::PartAct act = lg::parts_step(P.parts, now, plan);
    int n = 0;
    if (act == lg::PartAct::reshow)
    {
        for (size_t i : plan.reshow)
        {
            Call(refs[i], L"SetHiddenInGame").b(L"NewHidden", false).b(L"bPropagateToChildren", false).run();
            Call(refs[i], L"SetVisibility").b(L"bNewVisibility", true).b(L"bPropagateToChildren", false).run();
            bool ons = false;
            if (x0::prop<bool>(refs[i], "bOwnerNoSee", ons) && ons)
                x0::prop_set<bool>(refs[i], "bOwnerNoSee", false);
            ++n;
        }
    }
    else if (act == lg::PartAct::redress)
    {
        P.armorKey.clear();
        P.eqStr.reset();
        P.armorTryAt = 0;
    }
    const bool first = P.parts.chk == 1;
    if (first || (act != lg::PartAct::ok && (P.parts.chk <= 6 || P.parts.chk % 12 == 0)))
    {
        std::string list;
        for (size_t i = 0; i < st.size() && i < 12; ++i)
        {
            if (i)
                list += ',';
            list += st[i].asset ? st[i].leaf : std::string("none");
            list += st[i].asset ? (st[i].shown ? ":v" : ":h") : ":n";
        }
        LOG(fmt("body.puppet_parts chk=%d act=%s src=%s picks=%d shown=%d hidden=%d bare=%d lack=%d reshow=%d "
                "redress=%d list=%s",
                P.parts.chk, lg::part_act_name(act), P.armorList.empty() ? "gen" : "list", plan.picks, plan.shown,
                plan.hidden, plan.bare, plan.lack, n, P.parts.redress, lf_quote(list).c_str()));
    }
}

void pup_flash(Body &P, const Far &F)
{
    if (!valid(P.pawn))
    {
        P.flOn = false;
        return;
    }
    double now = x0::now();
    lg::Mv mv = mv_view(now);
    bool want = !P.hidden && !F.on && lg::mv_flash(mv);

    // Per-pawn init / pawn swap detection
    if (!P.flFor.same(P.pawn))
    {
        pup_flash_reset(P);
        P.flFor = P.pawn;
        P.flFirstAt = now;
    }
    if (!P.flLocked)
    {
        if (lock_npc_flashlight(P.pawn.address()))
            P.flLocked = true;
        else
            S().hl.lockFail++;
    }

    // Cache keyed on FlashlightComponent Ref (survives puparmor redress async recreate)
    Ref fc = pref(P.pawn, "FlashlightComponent");
    bool fcChanged = !fc.same(P.flComp);
    bool hadSpot = valid(P.flSpot);
    bool hadMesh = valid(P.flMesh);
    bool needSub = valid(fc) &&
                   ((want && !hadSpot) ||
                    (((P.flBindAt > 0 && now - P.flBindAt < 2.0) || (P.flRedressAt > 0 && now - P.flRedressAt < 2.0)) &&
                     (!hadSpot || !valid(P.flExtra) || !valid(P.flBeam) || !hadMesh)));
    bool didRebind = false;
    if (fcChanged)
    {
        P.flComp = fc;
        if (valid(fc))
        {
            P.flBindAt = now;
            P.flEmRetryAt = 0;
            if (P.flHadComp)
            {
                didRebind = true;
                S().hl.rebind++;
                if (lock_npc_flashlight(P.pawn.address()))
                    P.flLocked = true;
                else
                {
                    P.flLocked = false;
                    S().hl.lockFail++;
                }
            }
            P.flHadComp = true;
        }
        else
        {
            P.flSpot.reset();
            P.flExtra.reset();
            P.flBeam.reset();
            P.flMesh.reset();
        }
    }
    bool meshNewlyResolved = false;
    if (valid(fc) && (fcChanged || needSub))
    {
        if (fcChanged || !valid(P.flSpot))
            P.flSpot = pref(fc, "SpotLightComponent");
        if (fcChanged || !valid(P.flExtra))
            P.flExtra = pref(fc, "ExtraSpotLightComponent");
        if (fcChanged || !valid(P.flBeam))
            P.flBeam = pref(fc, "FakeLightBeamComponent");
        if (fcChanged || !valid(P.flMesh))
            P.flMesh = pref(fc, "MainMeshComponent");
        meshNewlyResolved = !hadMesh && valid(P.flMesh);
        if (P.flFallback)
            P.flFallback = false;
        if (didRebind || (!hadSpot && valid(P.flSpot)))
            P.flEmRetryAt = 0;
    }
    if (didRebind && now >= P.flRebindLogAt)
    {
        P.flRebindLogAt = now + 2.0;
        LOG(fmt("body.headlamp_rebind pid=%d fc=%d spot=%d extra=%d beam=%d mesh=%d lock=%d", x0::view_pid(g_cv),
                valid(P.flComp) ? 1 : 0, valid(P.flSpot) ? 1 : 0, valid(P.flExtra) ? 1 : 0, valid(P.flBeam) ? 1 : 0,
                valid(P.flMesh) ? 1 : 0, P.flLocked ? 1 : 0));
    }

    // Graceful null handling when a mesh has no native FlashlightComponent
    if (!valid(P.flComp))
    {
        P.flOn = false;
        bool inGrace = (P.flFirstAt > 0 && now - P.flFirstAt < 2.0) || (P.flRedressAt > 0 && now - P.flRedressAt < 2.0);
        if (want && !inGrace && !P.flFallback)
        {
            P.flFallback = true;
            LOG(fmt("body.headlamp_missing pid=%d lock=%d", x0::view_pid(g_cv), P.flLocked ? 1 : 0));
        }
        return;
    }

    // Native edge-triggered toggle + post-Emission stuck-dark recovery
    bool curOn = P.flOn;
    bcall(P.pawn, L"IsEnabledFlashlight", curOn);
    if (want != curOn)
    {
        bool ok = x0::call0(P.pawn, want ? L"ForceTurnOnFlashlight" : L"ForceTurnOffFlashlight");
        if (ok)
        {
            P.flOn = want;
            P.flEmRetryAt = want ? (now + 1.5) : 0.0;
            if (want)
                S().hl.on++;
            else
                S().hl.off++;
            if (now >= P.flStateLogAt)
            {
                P.flStateLogAt = now + ((S().hl.on + S().hl.off > 20) ? 2.0 : 0.25);
                LOG(fmt("body.headlamp_set pid=%d on=%d fc=%d spot=%d extra=%d beam=%d mesh=%d lock=%d",
                        x0::view_pid(g_cv), want ? 1 : 0, valid(P.flComp) ? 1 : 0, valid(P.flSpot) ? 1 : 0,
                        valid(P.flExtra) ? 1 : 0, valid(P.flBeam) ? 1 : 0, valid(P.flMesh) ? 1 : 0,
                        P.flLocked ? 1 : 0));
            }
        }
    }
    else
    {
        P.flOn = curOn;
        if (!want && ((fcChanged && valid(fc)) || meshNewlyResolved))
        {
            // Binary-verified ForceTurnOffFlashlight (0x1406a1c8e) unconditionally hides
            // fc+0x108 (MainMeshComponent) silently when fc+0xc8 == 0 (skips audio click).
            x0::call0(P.pawn, L"ForceTurnOffFlashlight");
        }
        else if (want && curOn)
        {
            bool lightsOn = true;
            bool readOk = read_fl_lights_on(P.flComp.address(), lightsOn);
            if (!readOk && valid(P.flSpot))
            {
                bool vis = true;
                if (bcall(P.flSpot, L"IsVisible", vis))
                    lightsOn = vis;
            }
            if (!lightsOn && now >= P.flEmRetryAt)
            {
                P.flEmRetryAt = now + 1.5;
                x0::call0(P.pawn, L"ForceTurnOnFlashlight");
                S().hl.emRetry++;
                if (now >= P.flEmLogAt)
                {
                    P.flEmLogAt = now + 5.0;
                    LOG(fmt("body.headlamp_retry pid=%d fc=%d spot=%d extra=%d beam=%d lock=%d", x0::view_pid(g_cv),
                            valid(P.flComp) ? 1 : 0, valid(P.flSpot) ? 1 : 0, valid(P.flExtra) ? 1 : 0,
                            valid(P.flBeam) ? 1 : 0, P.flLocked ? 1 : 0));
                }
            }
        }
    }

    if (want && P.flOn)
        aim_flash(P, g_cv);
}

void pup_tick()
{
    Pl &s = V();
    Body &P = s.pup;
    lg::RSnap r;
    bool hr = remote_snap(r);
    Vec3 lp;
    bool hl = local_pos(lp);
    if (hr && FL("kzsafe", 0) == 1 && !remote_in(r, "puppet"))
    {
        kz_hold();
        return;
    }
    if (!(hr && hl))
    {
        if (s.far.handoff)
            far_hide(s.far);
        return;
    }
    double now = x0::now();
    Far &F = s.far;
    auto pup_diag = [&](const char *cause) {
        if (!nola::diag::enabled())
            return;
        if (now - s.pupLogAt < 1.0 && cause == s.pupLogCause)
            return;
        s.pupLogAt = now;
        s.pupLogCause = cause;
        auto locs = [&](const Ref &a) -> std::string {
            Vec3 q;
            return a && loc(a, q) ? fmt("%.0f,%.0f,%.0f", q.x, q.y, q.z) : std::string("nil");
        };
        nola::diag::note("PUP|pos|" + std::to_string(g_cv), cause, now, [&] {
            return "body.pup_pos view=" + std::to_string(g_cv) + " why=" + cause +
                   " role=" + (x0::is_host() ? "host" : "client") + " remote=" + fmt("%.0f,%.0f,%.0f", r.x, r.y, r.z) +
                   " age_s=" + fmt("%.2f", now - r.recv) + " pup=" + locs(P.pawn) + " tgt=" + locs(s.tgt.pawn) +
                   " far=" + locs(s.far.actor) + " far_on=" + (F.on ? "1" : "0") + " src=snap" +
                   nola::time::st(x0::wall_ms());
        });
    };
    auto jg = rpart("JG");
    bool jgCap = false;
    bool jgHold = lg::jg_hold(s.jg, jg && *jg == "1", x0::peer(g_cv).sessions, now, 15.0, &jgCap);
    if (jgCap)
        LOG(fmt("body.jg_timeout view=%d wait_s=15", g_cv));
    if (FL("farbody", 0) == 1)
    {
        double d2 = (r.x - lp.x) * (r.x - lp.x) + (r.y - lp.y) * (r.y - lp.y);
        if (FL("kzsafe", 0) == 1)
            d2 += (r.z - lp.z) * (r.z - lp.z);
        double pf = lg::clamp_pupfar(FL("pupfar", 11500));
        if (!F.on && d2 > pf * pf)
        {
            F.on = true;
            F.handoff = false;
            LOG(fmt("body.farbody_mode on=1 dist_cm=%.0f", std::sqrt(d2)));
        }
        else if (F.on && d2 < (pf - 1000) * (pf - 1000))
        {
            F.on = false;
            F.capFails = 0;
            F.capRetryAt = 0;
            F.handoff = FL("farhand", 3) > 0 && valid(F.actor) && !F.hidden.value_or(false);
            F.handoffAt = now;
            if (!F.handoff)
                far_hide(F);
            pup_smoother_reset(s, g_cv, true);
            P.force = false;
            LOG(fmt("body.farbody_mode on=0 dist_cm=%.0f handoff=%d", std::sqrt(d2), F.handoff ? 1 : 0));
        }
    }
    else if (F.on)
    {
        F.on = false;
        F.capFails = 0;
        F.capRetryAt = 0;
        far_hide(F);
        pup_smoother_reset(s, g_cv);
    }
    if (F.on)
    {
        pup_flash(P, F);
        pup_diag("far");
        far_tick(F, r, lp, now, jgHold);
        return;
    }
    if (F.handoff)
        far_handoff_tick(F, r, now, jgHold);
    bool meshOk = true;
    if (FL("bodysafe", 1) == 1 && has(P.pawn) && (FL("kzsafe", 0) != 1 || valid(P.pawn)))
    {
        meshOk = valid(pref(P.pawn, "Mesh"));
        if (P.broken)
            meshOk = false;
    }
    if (!meshOk)
    {
        LOG("body.puppet_drop why=null_mesh");
        pup_recycle("null_mesh");
        P.broken = false;
        if (!valid(local_pawn()))
            body_lost();
    }
    if (!body_ok(P))
    {
        if (has(P.pawn))
        {
            LOG("body.puppet_drop why=invalid_pawn");
            pup_recycle("invalid_pawn");
            if (!valid(local_pawn()))
                body_lost();
        }
        if (!jgHold && FL("avatar", 1) == 1 && now - r.recv < 5)
            pup_spawn(P, r, lp, now, "Nola_RemotePlayer", 90000, 1e9, "puppet");
        if (!body_ok(P))
            return;
    }
    if (!P.uid || *P.uid <= 0)
    {
        auto u = guid_of(P.pawn);
        if (u && *u > 0)
        {
            P.uid = u;
            publish_keep_uids();
        }
    }
    pup_uro(P);
    cm_off(P, now);
    double age = now - r.recv;
    auto life = remote_life();
    if (P.wd && life && *life == "d")
    {
        if (P.wdDeadAt < 0)
            P.wdDeadAt = now;
        if (now - P.wdDeadAt < 0.6)
            *life = "w";
    }
    else
        P.wdDeadAt = -1;
    const bool dn = life && *life == "w";
    const double dxy = std::hypot(lp.x - r.x, lp.y - r.y);
    const double dz = std::fabs(lp.z - r.z);
    if (dn)
        P.closeHide = false;
    else if (!P.closeHide && dxy < 25.0 && dz < 120.0)
        P.closeHide = true;
    else if (P.closeHide && (dxy > 40.0 || dz > 140.0))
        P.closeHide = false;
    const bool cine = any_cine();
    bool away = age > 5 || FL("avatar", 1) != 1 || (life && *life == "d") || cine || P.closeHide || jgHold;
    {
        bool actualHid = P.hidden;
        bool hasHid = x0::prop<bool>(P.pawn, "bHidden", actualHid);
        if (away != P.hidden || (hasHid && actualHid != away))
        {
            bool ok = hide_actor(P.pawn, away);
            if (ok)
                P.hidden = away;
            LOG(std::string("body.puppet_hide ok=") + tf(ok) + " hidden=" + tf(away));
        }
    }
    if (!away)
    {
        Ref m = pref(P.pawn, "Mesh");
        if (valid(m))
        {
            bool hig = false;
            if (x0::prop<bool>(m, "bHiddenInGame", hig) && hig)
                Call(m, L"SetHiddenInGame").b(L"NewHidden", false).b(L"bPropagateToChildren", true).run();
            bool vis = true;
            if (bcall(m, L"IsVisible", vis) && !vis)
                Call(m, L"SetVisibility").b(L"bNewVisibility", true).b(L"bPropagateToChildren", true).run();
            bool ons = false;
            if (x0::prop<bool>(m, "bOwnerNoSee", ons) && ons)
                x0::prop_set<bool>(m, "bOwnerNoSee", false);
            bool pa = false;
            if (x0::prop<bool>(m, "bPauseAnims", pa) && pa)
                x0::prop_set<bool>(m, "bPauseAnims", false);
            bool hasAsset = valid(ocall(m, L"GetSkeletalMeshAsset"));
            switch (lg::null_mesh_step(P.nullMeshAt, hasAsset, now, 2.0))
            {
            case lg::NullMeshAct::redress:
                P.eqStr.reset();
                P.armorKey.clear();
                break;
            case lg::NullMeshAct::recycle:
                LOG("body.puppet_drop why=null_mesh_asset");
                pup_recycle("null_mesh");
                if (!valid(local_pawn()))
                    body_lost();
                return;
            case lg::NullMeshAct::ok:
                break;
            }
        }
    }
    else
        P.nullMeshAt.reset();
    {
        const char *why = FL("downanim", 1) != 1   ? "downanim_off"
                          : (life && *life == "d") ? "dead"
                          : age > 5                ? "stale_remote"
                          : cine                   ? "cinematic"
                          : P.closeHide            ? "overlap"
                          : jgHold                 ? "join_gate"
                          : FL("avatar", 1) != 1   ? "avatar_off"
                                                   : "revived";
        pup_down(P, dn && !away, why, now);
        pup_wpn_vis(P, now);
    }
    pup_diag(away ? ((life && *life == "d") ? "dead"
                     : cine                 ? "cine"
                     : P.closeHide          ? "overlap"
                     : jgHold               ? "jg"
                                            : "away")
                  : "puppet");
    if (away)
    {
        pup_sleep(P, false);
        pup_pda_clear(P);
        pup_rev_stop(P);
        return;
    }
    ab_tick(P);
    auto v = lg::r_vel(C, s.rvel, r, now);
    const double rSpeed = now - r.recv > 0.6 ? 0.0 : std::sqrt(v.first * v.first + v.second * v.second);
    pup_sleep(P, remote_sleeping() && !dn, rSpeed);
    vault_lift(P, now);
}

void pup_fast()
{
    Pl &s = V();
    Body &P = s.pup;
    if (s.far.on || !body_ok(P) || P.hidden || FL("avatar", 1) != 1 || any_cine())
        return;
    lg::RSnap r;
    if (!remote_snap(r))
        return;
    double now = x0::now();
    if (now - r.recv > 5.0 || (FL("kzsafe", 0) == 1 && !remote_in(r, "puppet")))
        return;
    auto life = remote_life();
    if (life && *life == "d")
        return;
    auto v = lg::r_vel(C, s.rvel, r, now);
    const double rSpeed = now - r.recv > 0.6 ? 0.0 : std::sqrt(v.first * v.first + v.second * v.second);
    lg::PupStepIn in;
    in.now = now;
    in.recv = r.recv;
    in.rx = r.x;
    in.ry = r.y;
    in.ryaw = r.yaw;
    in.vx = v.first;
    in.vy = v.second;
    in.tz = pf_z(P, r);
    in.pa_yaw = pa_yaw(P, r, rSpeed, now);
    lg::PupStepOut o = lg::pup_step(C, P.pos, P.yaw, P.lastT, in);
    const bool locked = whc_transform_locked(P, now);
    if (o.jump)
    {
        s.jumpUntil = now + 1.5;
        LOG(fmt("body.puppet_jump dist_cm=%.0f pause_s=1.5", o.jump_m * 100.0));
        auto it = S().ns.k.find(pup_key(g_cv));
        if (it != S().ns.k.end())
            lg::ns_jump_reset(it->second.k);
        s.mv.clear();
        if (!locked)
            set_loc(P.pawn, Vec3{P.pos.x, P.pos.y, P.pos.z});
    }
    mv_feed(r, now);
    lg::sm_stat(C, s.sm, r.recv, now, o.step);
    if (FL("pupfix", 0) == 1 && pfx_tick(P, o.speed, now))
        return;
    if (FL("pupmove", 0) > 0 && FL("pupanimbp", 0) == 1)
    {
        pup_move(P, o.vx, o.vy, o.speed, now, r);
        vault_lift(P, now);
    }
    else
    {
        if (P.pm.on)
            pm_off(P);
        pup_pda_clear(P);
        pup_rev_stop(P);
        if (locked)
        {
            auto it = S().ns.k.find(pup_key(g_cv));
            if (it != S().ns.k.end() && valid(it->second.pmc))
                ns_stop(it->second);
            P.pmW.reset();
        }
        else
        {
            bool nsOn = ns_pup(P, &r, now);
            if (!nsOn && !set_loc(P.pawn, Vec3{P.pos.x, P.pos.y, P.pos.z}))
                return;
            if (!P.nsYaw && P.yaw && !yaw_frame(P, now) && !P.revAnim)
                set_yaw(P.pawn, *P.yaw);
            pup_anim(P);
            if (!nsOn)
                P.pmW = P.pos;
            else
                P.pmW.reset();
        }
    }
    pup_weapon(P);
}

void dup_hide(const Ref &o, const char *kind, const std::string &obj = std::string(), double maxhp = -1)
{
    St &s = S();
    bool h = true;
    if (!x0::prop<bool>(o, "bHidden", h))
        h = true;
    if (h)
        return;
    bool ok = hide_actor(o, true);
    s.dgN++;
    if (s.dgN <= 20 || s.dgN % 50 == 0)
    {
        std::string msg =
            std::string("body.dup_hide ok=") + tf(ok) + " kind=" + kind + " handoff=" + (V().far.handoff ? "1" : "0");
        if (!obj.empty())
            msg += " obj=" + lf_quote(obj);
        if (maxhp >= 0)
            msg += " maxhp=" + num(maxhp);
        msg += " n=" + lg::inum(s.dgN);
        LOG(msg);
    }
}
void dup_guard()
{
    St &s = S();
    if (FL("bodysafe", 1) == 1 && !s.wg.open)
        return;
    int nv = multi() ? x0::kMaxClients : 1;
    bool anySpawnWin = false;
    const bool pupRetry = FL("pupretry", 1) == 1;
    for (int v = 0; v < nv; ++v)
    {
        Pl &p = s.pl[v];
        if (p.tgt.spawnAt && p.tgt.hasBefore && p.tgt.hasSx)
            anySpawnWin = true;
        if (!pupRetry && p.pup.spawnAt && p.pup.hasBefore && p.pup.hasSx)
            anySpawnWin = true;
    }
    std::vector<Ref> pawns;
    if (anySpawnWin)
        pawns = x0::all_of(L"Pawn");
    for (int v = 0; v < nv; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        Body &T = p.tgt;
        Body &P = p.pup;
        Far &F = p.far;
        if (body_held(T))
            dup_hide(T.pawn, "hidden_target", x0::obj_name(T.pawn));
        for (Body *Q : {&T, &P})
        {
            if (!(Q->spawnAt && Q->hasBefore && Q->hasSx && !(pupRetry && Q == &P)))
                continue;
            for (const Ref &o : pawns)
            {
                if (!valid(o) || is_body(o))
                    continue;
                Vec3 q;
                if (!loc(o, q))
                    continue;
                if ((q.x - Q->sx) * (q.x - Q->sx) + (q.y - Q->sy) * (q.y - Q->sy) >= 800.0 * 800.0)
                    continue;
                std::string full = x0::full_name(o);
                if (Q->before.count(full) || full.find("BP_AI_Human_C") == std::string::npos || loot_body(o))
                    continue;
                double mh;
                if (!max_hp(o, mh) || mh < Q->hpLo || mh > Q->hpHi)
                    continue;
                dup_hide(o, "pre_adopt", x0::obj_name(o));
            }
        }
        bool farOn = F.on;
        if (farOn && body_held(P))
            dup_hide(P.pawn, "far_puppet");
        if (lg::dup_hides_farbody(farOn, F.handoff, valid(F.actor)))
            dup_hide(F.actor, "near_farbody");
    }
    double now = x0::now();
    const uint64_t ep = x0::local_world_epoch();
    if (s.dgEpoch != ep)
    {
        s.dgEpoch = ep;
        s.dgSweepAt = now + 0.15;
        s.dgHpCache.clear();
        return;
    }
    if (now < s.dgSweepAt)
        return;
    s.dgSweepAt = now + 2;
    std::vector<lg::RSnap> rs;
    bool allHeld = true;
    for (int v = 0; v < nv; ++v)
    {
        CvScope cv(v);
        lg::RSnap r;
        if (V().gone || !remote_snap(r))
            continue;
        rs.push_back(r);
        if (!body_held(V().pup))
            allHeld = false;
    }
    if (rs.empty())
        return;
    const uint64_t cgen = x0::cache_gen();
    if (s.dgHpGen != cgen || s.dgHpCache.size() > 1024)
    {
        s.dgHpGen = cgen;
        s.dgHpCache.clear();
    }
    for (const Ref &o : x0::all_of(L"BP_AI_Human_C"))
    {
        if (!valid(o))
            continue;
        if (loot_body(o))
        {
            auto &f = s.ext.loot_reshow;
            if (f)
                f(o);
            continue;
        }
        if (is_body(o))
            continue;
        if (pupRetry)
        {
            bool fresh = false;
            for (const Pl &p : s.pl)
                if (p.pup.spawnAt && p.pup.hasBefore && !p.pup.before.count(x0::full_name(o)))
                    fresh = true;
            if (fresh)
                continue;
        }
        const uint64_t addr = o.address();
        auto hit = s.dgHpCache.find(addr);
        double mh = 0;
        if (hit != s.dgHpCache.end() && hit->second.idx == o.idx && hit->second.serial == o.serial)
        {
            mh = hit->second.mh;
        }
        else
        {
            if (!max_hp(o, mh))
                continue;
            if (mh != 100000 && mh != 5000)
                s.dgHpCache[addr] = St::DgHpEnt{o.idx, o.serial, mh};
        }
        if (mh == 100000 || mh == 5000)
        {
            Vec3 q;
            if (!loc(o, q))
                continue;
            bool near = false;
            for (const lg::RSnap &r : rs)
                if ((q.x - r.x) * (q.x - r.x) + (q.y - r.y) * (q.y - r.y) < 300.0 * 300.0)
                    near = true;
            if (near)
                dup_hide(o, "extra_body", x0::obj_name(o), mh);
            else if (FL("pupadopt", 1) == 1 && mh == 100000 && allHeld)
                dup_hide(o, "orphan_puppet", x0::obj_name(o));
            if (FL("pupadopt", 1) == 1 && mh == 100000)
            {
                uint64_t a = o.address();
                if (!s.nocol.count(a))
                {
                    s.nocol.insert(a);
                    no_collision(o);
                }
            }
        }
    }
}

void ns_tick()
{
    St &s = S();
    double t0 = x0::now(), now = t0;
    for (Pl &p : s.pl)
    {
        if (!p.hasCmo)
            continue;
        const Ref &cur = p.pup.pawn;
        if (!(valid(cur) && cur.address() == p.cmo.addr))
        {
            if (now - p.cmo.at < 0.25 && valid(p.cmo.a))
            {
                Ref cm = pref(p.cmo.a, "CharacterMovement");
                if (valid(cm))
                    Call(cm, L"SetComponentTickEnabled").b(L"bEnabled", true).run();
            }
            p.hasCmo = false;
        }
    }
    Ns &N0 = s.ns;
    if (FL("nsmooth", 0) != 1)
    {
        if (N0.made && N0.live)
        {
            for (Pl &p : s.pl)
                p.pup.nsYaw = false;
            for (auto &kv : N0.k)
                if (valid(kv.second.a) && kv.second.a.address() == kv.second.addr)
                    ns_stop(kv.second);
            N0.k.clear();
            N0.live = false;
            LOG("body.nsmooth_off");
        }
        return;
    }
    Ns &N = ns_st();
    N.live = true;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        Body &P = s.pl[v].pup;
        std::string key = pup_key(v);
        auto it = N.k.find(key);
        if (it != N.k.end())
        {
            GM &K = it->second;
            const Ref &cur = P.pawn;
            if (!(valid(cur) && cur.address() == K.addr))
            {
                if (now - K.k.at.value_or(0) < 0.25 && !K.k.stopped && valid(K.a))
                    ns_stop(K);
                N.k.erase(it);
            }
            else if (now - K.k.at.value_or(0) > 0.15 && !K.k.stopped)
                ns_stop(K);
        }
        auto ip = N.k.find(key);
        if (!(ip != N.k.end() && now - ip->second.k.at.value_or(0) <= 0.15))
            P.nsYaw = false;
    }
    lg::NsS &Sx = N.s;
    Sx.n++;
    double ms = (x0::now() - t0) * 1000;
    Sx.ms += ms;
    if (ms > Sx.msmax)
        Sx.msmax = ms;
    if (now - Sx.at >= 10)
    {
        if (FL("nslog", 0) == 1 && Sx.dr > 0)
        {
            LOG(fmt("body.nsmooth_stat10 pup_cmds=%d cmds=%d samples=%d smp20=%d period_ms=%.1f jit_ms=%.1f "
                    "ffv_avg=%.0f err_avg_cm=%.1f err_max_cm=%.0f snaps=%d created=%d fails=%d yaw=%s uro=false "
                    "cmoff_back=%d tick_avg_ms=%.2f tick_max_ms=%.2f",
                    Sx.pup, Sx.dr, Sx.smp, Sx.smp20, Sx.t_sum / std::max(1, Sx.ip_n) * 1000,
                    Sx.jit_sum / std::max(1, Sx.ip_n) * 1000, Sx.ffv_sum / std::max(1, Sx.ip_n),
                    Sx.es / std::max(1, Sx.en), Sx.emax, Sx.sn, Sx.mk, Sx.fail, FL("nsyaw", 0) == 1 ? "frame" : "10hz",
                    s.cmoBack, Sx.ms / std::max(1, Sx.n), Sx.msmax));
        }
        N.s = lg::ns_s0(now);
    }
}

void pup_frame()
{
    if (FL("avframe", 0) != 1 || FL("nsmooth", 0) != 1)
        return;
    St &s = S();
    Ns &N = ns_st();
    double now = x0::now();
    double yf = FL("avyawf", 20);
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        Body &P = s.pl[v].pup;
        if (!valid(P.pawn) || P.hidden || now - P.hbAt > 0.25)
        {
            P.yawF.reset();
            P.yawSent.reset();
            continue;
        }
        CvScope cv(v);
        const bool locked = whc_transform_locked(P, now);
        auto it = N.k.find(pup_key(v));
        if (it != N.k.end())
        {
            GM &g = it->second;
            if (g.addr == P.pawn.address())
            {
                if (locked)
                {
                    if (valid(g.pmc))
                        ns_stop(g);
                }
                else
                {
                    if (!s.pl[v].gone && !s.pl[v].far.on)
                    {
                        lg::RSnap r;
                        if (remote_snap(r) && !(FL("kzsafe", 0) == 1 && !remote_in(r, "puppet")))
                        {
                            if (!g.k.rt || *g.k.rt != r.recv)
                            {
                                auto rv = lg::r_vel(C, s.pl[v].rvel, r, now);
                                g.k.rt = r.recv;
                                N.s.smp++;
                                N.s.smp20++;
                                lg::ns_sample(C, g.k, r.x + FL("avoffx", 0), r.y, pf_z(P, r), std::nullopt, r.t, r.recv,
                                              rv.first, rv.second, 0.0, false);
                            }
                        }
                    }
                    if (g.k.has && !g.k.stopped && g.k.at && now - *g.k.at <= 0.15)
                        ns_drive(N, g, P.pawn, now);
                }
            }
        }
        if (!locked && !P.revAnim && yaw_frame(P, now) && P.yaw && !P.nsYaw)
        {
            if (!P.yawFor.same(P.pawn) || !P.yawF)
            {
                P.yawFor = P.pawn;
                P.yawF = *P.yaw;
                P.yawSent.reset();
            }
            else
            {
                double dt = std::min(std::max(now - P.yawFT, 0.001), 0.1);
                P.yawF = *P.yawF + lg::ang_diff(*P.yaw, *P.yawF) * (1 - std::exp(-dt * yf));
            }
            P.yawFT = now;
            if (!P.yawSent || std::fabs(lg::ang_diff(*P.yawF, *P.yawSent)) >= 0.05)
            {
                set_yaw(P.pawn, *P.yawF);
                P.yawSent = *P.yawF;
            }
        }
        else
        {
            P.yawF.reset();
            P.yawSent.reset();
        }
        if (P.flOn && !s.pl[v].far.on)
            aim_flash(P, v);
    }
}

bool body_remove(Body &B, const char *what)
{
    if (!has(B.pawn))
        return false;
    pup_flash_clear(B);
    pup_pda_clear(B);
    pup_rev_stop(B, false);
    pup_wounded_iso(B, false);
    pup_mute_bark(B, false);
    std::string how = "already_invalid", name = "?";
    bool ok = true;
    if (valid(B.pawn))
    {
        name = x0::obj_name(B.pawn);
        hide_actor(B.pawn, true);
        ok = false;
        if (B.uid && *B.uid > 0)
        {
            how = "destroy_model";
            ok = destroy_model(*B.uid);
        }
        if (!ok)
        {
            how = "destroy_actor";
            ok = destroy_actor(B.pawn);
        }
    }
    else if (B.uid && *B.uid > 0 && valid(local_pawn()))
    {
        how = "destroy_model_offline";
        ok = destroy_model(*B.uid);
    }
    std::string msg =
        std::string("body.remove ok=") + tf(ok) + " role=" + what + " obj=" + lf_quote(name) + " how=" + how;
    if (B.uid && *B.uid > 0)
        msg += " uid=" + lg::inum(*B.uid);
    LOG(msg);
    return true;
}
void view_gone(const char *why)
{
    Pl &p = V();
    bool had = has(p.pup.pawn) || has(p.tgt.pawn) || has(p.far.actor) || p.pup.spawnAt || p.tgt.spawnAt;
    if (had)
        LOG(std::string("body.view_gone why=") + lf_quote(why));
    body_remove(p.tgt, "target");
    body_remove(p.pup, "puppet");
    if (valid(p.far.actor))
        destroy_actor(p.far.actor);
    p = Pl{};
    p.gone = true;
    // The reset dropped both pawns; without a republish their uids stay pinned in the cgcmc keep list.
    publish_keep_uids();
}
bool view_check()
{
    Pl &p = V();
    const x0::Snap &sn = x0::remote(g_cv);
    const x0::Peer &pe = x0::peer(g_cv);
    const char *why = multi() ? lg::view_why(multi(), g_cv, x0::views(), sn.ok, pe.left, pe.bye)
                              : ((!sn.ok || pe.left) ? (pe.bye ? "bye" : "left") : nullptr);
    if (!why)
    {
        if (p.gone)
        {
            p.gone = false;
            LOG("body.view_back");
        }
        return false;
    }
    if (!p.gone)
        view_gone(why);
    return true;
}
void tick50()
{
    ensure_anim_ov();
    refresh_self_scan();
    bool gateOk = body_gate();
    if (!gateOk || !owns_avatar())
    {
        wounded_prompt_name_restore();
        return;
    }
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        if (p.gone)
            continue;
        if (FL("coretarget", 0) == 1)
            tgt_fast();
        pup_fast();
    }
    wounded_prompt_name_tick(x0::now());
}

void tick100()
{
    bool gateOk = body_gate();
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        if (view_check())
            continue;
        if (owns_avatar() && FL("coretarget", 0) == 1 && gateOk)
            tgt_tick();
        if (owns_avatar())
        {
            if (gateOk)
                pup_tick();
        }
        else if (gateOk && p.pup.state && body_held(p.pup))
        {
            p.pup.state.reset();
            LOG("body.puppet_mode on=0 why=no_set_anim_mode");
        }
    }
    ns_tick();
}

void tick250()
{
    dup_guard();
    if (!body_gate() || !owns_avatar())
        return;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        if (!p.gone)
            pup_flash(p.pup, p.far);
    }
}

void tick500()
{
    if (!body_gate() || !owns_avatar())
        return;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        if (!p.gone && !p.far.on && !p.pup.hidden)
        {
            pup_armor(p.pup);
            pup_parts(p.pup);
        }
    }
}

void no_interact()
{
    St &s = S();
    if (FL("tgtnoint", 0) != 1)
        return;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        for (Body *B : {&p.tgt, &p.pup})
        {
            if (!valid(B->pawn))
                continue;
            Ref c = pref(B->pawn, "NPCComponent");
            bool act = false;
            if (!valid(c) || !x0::prop<bool>(c, "bIsInteractionActive", act) || !act)
                continue;
            if (!Call(c, L"SetInteractionActive").b(L"bActive", false).run())
                continue;
            s.niN++;
            bool now = false;
            std::string ns = x0::prop<bool>(c, "bIsInteractionActive", now) ? tf(now) : "nil";
            if (s.niN <= 5 || s.niN % 100 == 0)
                LOG(fmt("body.noint role=%s active=%s n=%d", B == &p.tgt ? "target" : "puppet", ns.c_str(), s.niN));
        }
    }
}

std::string emission_str()
{
    Ref med = mediator();
    bool on = false;
    if (bcall(med, L"IsEmissionActive", on))
        return tf(on);
    return "?";
}
bool raw_i64_seh(const uint8_t *p, size_t off, int64_t &out)
{
    __try
    {
        out = *reinterpret_cast<const int64_t *>(p + off);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
bool raw_i64(const Ref &o, size_t off, int64_t &out)
{
    if (!x0::is_a(o, L"Agent"))
        return false;
    x0::UObject *p = o.get();
    if (!p)
        return false;
    return raw_i64_seh(reinterpret_cast<const uint8_t *>(p), off, out);
}
std::string cap_str(const char *key, int def)
{
    x0::Val v = x0::flag(key);
    if (v.k == x0::Val::nil)
        return lg::inum(def);
    return FS(key);
}

void pup_ctl()
{
    Pl &s = V();
    double na = FL("pupnoai", 0);
    if (na == 0 || !owns_avatar())
        return;
    Body &P = s.pup;
    if (na >= 1 && body_ok(P) && gate_open() && !s.far.on && !P.naFor.same(P.pawn))
    {
        P.naFor = P.pawn;
        Ref c = ocall(P.pawn, L"GetController");
        std::vector<std::string> r;
        auto st = [&](const char *k, bool ok, const char *err) {
            r.push_back(std::string(k) + "=" + (ok ? "ok" : err));
        };
        if (valid(c))
        {
            Ref b = pref(c, "BrainComponent");
            if (!valid(b))
                st("brain", false, "no_brain");
            else
                st("brain", Call(b, L"StopLogic").s(L"Reason", L"nola").run(), "call_failed");
            st("tickctl", Call(c, L"SetActorTickEnabled").b(L"bEnabled", false).run(), "call_failed");
        }
        st("path", Call(P.pawn, L"TogglePathFollowingComponent").b(L"bEnable", false).run(), "call_failed");
        std::string j;
        for (size_t i = 0; i < r.size(); i++)
            j += (i ? " " : "") + r[i];
        LOG("body.pupnoai obj=" + lf_quote(nm(P.pawn)) + " ctl=" + lf_quote(nm(c)) + " " + j);
    }
}

void pup_ai()
{
    Pl &s = V();
    double md = FL("pupai", 1);
    if (md == 0 || !owns_avatar())
        return;
    Body &P = s.pup;
    Pai &Wp = s.pai;
    double now = x0::now();
    if (!body_ok(P) || !gate_open() || s.far.on)
    {
        Wp.hasBody = false;
        Wp.t0.reset();
        Wp.on.reset();
        return;
    }
    if (!Wp.hasBody || !Wp.body.same(P.pawn))
    {
        Wp.body = P.pawn;
        Wp.hasBody = true;
        Wp.t0.reset();
        Wp.on.reset();
    }
    bool thr = false;
    bcall(P.pawn, L"IsInThreat", thr);
    std::string name = valid(P.pawn) ? x0::obj_name(P.pawn) : std::string("?");
    if (thr != Wp.on.value_or(false))
    {
        Wp.on = thr;
        Wp.n++;
        if (now - Wp.logAt.value_or(-1e9) >= 5 || Wp.n <= 20)
        {
            Wp.logAt = now;
            LOG(fmt("body.pupai_threat threat=%s obj=%s n=%d", tf(thr), lf_quote(name).c_str(), Wp.n));
        }
    }
    if (!thr)
    {
        Wp.t0.reset();
        return;
    }
    if (!Wp.t0)
        Wp.t0 = now;
    if (md != 1 || now - *Wp.t0 < FL("pupais", 90))
        return;
    std::vector<double> q;
    for (double at : Wp.kill)
        if (now - at < 600)
            q.push_back(at);
    Wp.kill = q;
    double cap = FL("pupaimax", 2);
    if ((double)q.size() >= cap)
    {
        if (!Wp.capAt || now - *Wp.capAt > 600)
        {
            Wp.capAt = now;
            LOG(fmt("body.pupai_cap obj=%s dur_s=%.0f n=%d win_s=600", lf_quote(name).c_str(), now - *Wp.t0,
                    (int)q.size()));
        }
        return;
    }
    Wp.kill.push_back(now);
    std::string full = sfull(P.pawn);
    pup_flash_clear(P);
    pup_pda_clear(P);
    pup_rev_stop(P, false);
    pup_wounded_iso(P, false);
    pup_mute_bark(P, false);
    tgt_pose_clear(V().tgt, "pupai_recycle");
    hide_actor(P.pawn, true);
    std::string how = "destroy_actor";
    bool ok = false;
    if (P.uid && *P.uid > 0)
    {
        how = "destroy_model";
        ok = destroy_model(*P.uid);
    }
    if (!ok)
    {
        how = "destroy_actor";
        ok = destroy_actor(P.pawn);
    }
    if (!full.empty())
        P.bad.insert(full);
    LOG(fmt("body.pupai_recycle ok=%s obj=%s dur_s=%.0f how=%s n=%d cap=%d win_s=600", tf(ok), lf_quote(name).c_str(),
            now - *Wp.t0, how.c_str(), (int)Wp.kill.size(), (int)cap));
    P.pawn.reset();
    P.path.reset();
    P.state.reset();
    P.hidden = false;
    P.closeHide = false;
    P.tgtNoColl = false;
    P.abpFor.reset();
    P.naFor.reset();
    P.uroFor.reset();
    P.uroMesh.reset();
    P.nullMeshAt.reset();
    P.uid.reset();
    P.wrlSlot.clear();
    P.wrlMon.reset();
    P.wd = false;
    P.wdOut = false;
    P.wdGod = false;
    P.wdPromptReady = false;
    P.wdHealed = false;
    P.wdBaseHoldSecs = 0.0;
    P.wdHealUntil = 0.0;
    P.whc.reset();
    P.sleepAnim = false;
    P.sleepFail = false;
    P.sleepMon.reset();
    P.retryAt = now + 2;
    publish_keep_uids();
    if (!valid(local_pawn()))
        body_lost();
    Wp.hasBody = false;
    Wp.t0.reset();
    Wp.on.reset();
}

void off_tick()
{
    St &s = S();
    Offt &O = s.offt;
    x0::Val fv = x0::flag("offtick");
    double k = fv.k == x0::Val::nil ? 0 : (fv.k == x0::Val::s ? lg::tonum(fv.sv).value_or(0) : fv.num());
    if (k <= 0 && !O.saved)
        return;
    Ref KS = x0::find_path(L"/Script/Engine.Default__KismetSystemLibrary");
    Ref pw = local_pawn();
    if (!(valid(KS) && valid(pw)))
        return;
    auto get = [&](const char *n, double &v) -> bool {
        Call c(KS, L"GetConsoleVariableFloatValue");
        c.s(L"VariableName", W(n));
        if (!c.run())
            return false;
        v = c.rf();
        return true;
    };
    auto put = [&](const char *n, const std::string &v) -> bool {
        return Call(KS, L"ExecuteConsoleCommand")
            .o(L"WorldContextObject", pw)
            .s(L"Command", W(std::string(n) + " " + v))
            .run();
    };
    auto gs = [&](const char *n) -> std::string {
        double v;
        return get(n, v) ? num(v) : std::string("nil");
    };
    if (k > 0)
    {
        int want = lg::offt_want(k);
        const uint64_t ep = x0::local_world_epoch();
        const double now = x0::now();
        if (O.saved && O.doneEpoch == ep && O.doneWant == want)
        {
            if (O.rechecked || now < O.recheckAt)
                return;
        }
        if (!O.saved)
        {
            O.saved = true;
            O.sv.clear();
            for (const auto &cv : lg::kOfftCv)
            {
                double v = 0;
                bool got = get(cv.name, v);
                if (!got || v == want)
                    O.sv[cv.name] = CvSaved{cv.def, true};
                else
                    O.sv[cv.name] = CvSaved{v, false};
            }
            auto fmtv = [](const CvSaved &c) { return c.isint ? lg::inum((int64_t)c.v) : num(c.v); };
            LOG(fmt("body.offtick_save mid=%s far=%s rate=%s want=%d", fmtv(O.sv[lg::kOfftCv[0].name]).c_str(),
                    fmtv(O.sv[lg::kOfftCv[1].name]).c_str(), lf_quote(FS("offtick")).c_str(), want));
        }
        bool allOk = true;
        for (const auto &cv : lg::kOfftCv)
        {
            double cur = 0;
            bool hc = get(cv.name, cur);
            if (hc && cur == want)
                continue;
            put(cv.name, lg::inum(want));
            double nw = 0;
            bool hn = get(cv.name, nw);
            if (!(hn && nw == want))
                allOk = false;
            if (O.set >= (int)(sizeof lg::kOfftCv / sizeof lg::kOfftCv[0]))
                O.again++;
            O.set++;
            if (O.set <= 20 || O.set % 100 == 0)
                LOG(fmt("body.offtick_set ok=%s cvar=%s from=%s to=%s want=%d reapply=%d",
                        (hn && nw == want) ? "true" : "false", cv.name, hc ? num(cur).c_str() : "nil",
                        hn ? num(nw).c_str() : "nil", want, O.again));
        }
        if (allOk)
        {
            if (O.doneEpoch == ep && O.doneWant == want)
                O.rechecked = true;
            else
            {
                O.doneEpoch = ep;
                O.doneWant = want;
                O.recheckAt = now + 5.0;
                O.rechecked = false;
            }
        }
        else
        {
            O.doneEpoch = 0;
            O.doneWant = -1;
        }
    }
    else
    {
        for (const auto &cv : lg::kOfftCv)
        {
            auto it = O.sv.find(cv.name);
            if (it == O.sv.end())
                continue;
            std::string v = it->second.isint ? lg::inum((int64_t)it->second.v) : num(it->second.v);
            put(cv.name, v);
            LOG(fmt("body.offtick_restore cvar=%s want=%s cur=%s", cv.name, v.c_str(), gs(cv.name).c_str()));
        }
        O.saved = false;
        O.sv.clear();
        O.set = 0;
        O.doneEpoch = 0;
        O.doneWant = -1;
        O.recheckAt = -1;
        O.rechecked = false;
    }
}

void tick1000()
{
    no_interact();
    abp_guard();
    int nv = multi() ? x0::kMaxClients : 1;
    for (int v = 0; v < nv; ++v)
    {
        CvScope cv(v);
        if (V().gone)
            continue;
        pup_ctl();
        pup_ai();
    }
    off_tick();
    publish_keep_uids();
    {
        HlStat &h = S().hl;
        double now = x0::now();
        if (h.at == 0)
            h.at = now;
        if (now - h.at >= 10.0)
        {
            if (h.on || h.off || h.rebind || h.emRetry || h.lockFail)
            {
                LOG(fmt("body.headlamp_stat10 on=%d off=%d rebind=%d em_retry=%d lock_fail=%d", h.on, h.off, h.rebind,
                        h.emRetry, h.lockFail));
                h.on = h.off = h.rebind = h.emRetry = h.lockFail = 0;
            }
            h.at = now;
        }
        s2m_audio::db_log_10s(now);
    }
}

std::string g_detPath;
bool g_detOn = false;
double g_detAt = 0;
std::string det_find(const Ref &pawn)
{
    bool on = false;
    if (FL("padet", 1) != 1 || !bcall(pawn, L"IsDetectorInHands", on))
        on = false;
    double now = x0::now();
    if (on && (!g_detOn || now >= g_detAt))
    {
        std::string found;
        for (const Ref &sc : comps(pawn, L"/Script/Engine.SkeletalMeshComponent"))
        {
            if (!valid(sc))
                continue;
            Ref a = ocall(sc, L"GetSkeletalMeshAsset");
            if (!valid(a))
                continue;
            std::string p = sfull(a);
            if (lg::det_path(p))
            {
                found = p;
                break;
            }
        }
        if (found != g_detPath || !g_detOn)
            LOG("body.local_det on=1 mesh=" + (found.empty() ? std::string("default") : lf_quote(found)));
        g_detPath = found;
        g_detAt = now + 2;
    }
    if (!on && g_detOn)
        LOG("body.local_det on=0");
    g_detOn = on;
    s2m_audio::db_note_local_det(on);
    return lg::det_tag(on, g_detPath);
}

std::string g_artSpec;
bool g_artOn = false;
double g_artAt = 0;
bool art_find(const Ref &pawn)
{
    static x0::FastCall fcInsp;
    bool on = false;
    if (FL("paart", 1) != 1 || !fcInsp.call_b(pawn, L"IsInspectingArtifact", on))
        on = false;
    s2m_audio::db_note_local_art_inspect(on);
    double now = x0::now();
    if (on && (!g_artOn || (g_artSpec.empty() && now >= g_artAt)))
    {
        Ref act;
        Call ga(pawn, L"GetAttachedActors");
        ga.b(L"bResetArray", true);
        if (ga.run())
        {
            for (const Ref &a : ga.rarr(L"OutActors"))
            {
                if (valid(a) && x0::is_a(a, L"Artifact"))
                {
                    act = a;
                    break;
                }
            }
        }
        if (!valid(act))
        {
            Vec3 pp{};
            bool hasPp = loc(pawn, pp);
            double bestD2 = 1e30;
            for (const Ref &a : x0::all_of(L"Artifact", 0.0))
            {
                if (!valid(a))
                    continue;
                Ref par = ocall(a, L"GetAttachParentActor");
                Ref own = ocall(a, L"GetOwner");
                if (par.same(pawn) || own.same(pawn))
                {
                    act = a;
                    break;
                }
                if (!hasPp)
                    continue;
                bool hid = false;
                if (x0::prop<bool>(a, "bHidden", hid) && hid)
                    continue;
                Vec3 ap{};
                if (!loc(a, ap))
                    continue;
                double dz = ap.z - pp.z;
                if (dz < -20.0 || dz > 160.0)
                    continue;
                double d2 = (ap.x - pp.x) * (ap.x - pp.x) + (ap.y - pp.y) * (ap.y - pp.y);
                if (d2 <= 180.0 * 180.0 && d2 < bestD2)
                {
                    bestD2 = d2;
                    act = a;
                }
            }
        }
        if (valid(act))
        {
            lg::ArtVis vis;
            auto read_xf = [](const Ref &c, Vec3 &l, Rot &r, Vec3 &s) {
                return x0::prop<Vec3>(c, "RelativeLocation", l) && x0::prop<Rot>(c, "RelativeRotation", r) &&
                       x0::prop<Vec3>(c, "RelativeScale3D", s);
            };
            auto read_mats = [](const Ref &c, std::vector<std::string> &mats) {
                Call nm(c, L"GetNumMaterials");
                if (!nm.run())
                    return;
                int n = std::min((int)nm.ri(), 8);
                mats.reserve((size_t)n);
                for (int i = 0; i < n; ++i)
                {
                    Call gm(c, L"GetMaterial");
                    gm.i(L"ElementIndex", i);
                    Ref m = gm.run() ? gm.ro() : Ref{};
                    mats.push_back(valid(m) ? sfull(m) : std::string());
                }
            };
            for (const Ref &sc : comps(act, L"/Script/Engine.StaticMeshComponent"))
            {
                bool visOk = false;
                if (!valid(sc) || !bcall(sc, L"IsVisible", visOk) || !visOk)
                    continue;
                Ref sm = pref(sc, "StaticMesh");
                if (!valid(sm))
                    continue;
                std::string mp = sfull(sm);
                if (mp.find("SM_cha_bpa_01") != std::string::npos)
                    continue;
                Vec3 l{}, s{1, 1, 1};
                Rot r{};
                if (!read_xf(sc, l, r, s))
                    continue;
                lg::ArtMesh am;
                am.skel = false;
                am.path = std::move(mp);
                read_mats(sc, am.mats);
                am.tx = l.x;
                am.ty = l.y;
                am.tz = l.z;
                am.rp = r.pitch;
                am.ry = r.yaw;
                am.rr = r.roll;
                am.sx = s.x;
                am.sy = s.y;
                am.sz = s.z;
                vis.meshes.push_back(std::move(am));
                if (vis.meshes.size() >= 8)
                    break;
            }
            if (vis.meshes.size() < 8)
            {
                for (const Ref &sc : comps(act, L"/Script/Engine.SkeletalMeshComponent"))
                {
                    bool visOk = false;
                    if (!valid(sc) || !bcall(sc, L"IsVisible", visOk) || !visOk)
                        continue;
                    Ref sm = ocall(sc, L"GetSkeletalMeshAsset");
                    if (!valid(sm))
                        continue;
                    Vec3 l{}, s{1, 1, 1};
                    Rot r{};
                    if (!read_xf(sc, l, r, s))
                        continue;
                    lg::ArtMesh am;
                    am.skel = true;
                    am.path = sfull(sm);
                    read_mats(sc, am.mats);
                    am.tx = l.x;
                    am.ty = l.y;
                    am.tz = l.z;
                    am.rp = r.pitch;
                    am.ry = r.yaw;
                    am.rr = r.roll;
                    am.sx = s.x;
                    am.sy = s.y;
                    am.sz = s.z;
                    vis.meshes.push_back(std::move(am));
                    if (vis.meshes.size() >= 8)
                        break;
                }
            }
            for (const Ref &nc : comps(act, L"/Script/Niagara.NiagaraComponent"))
            {
                bool actv = false;
                if (!valid(nc) || !bcall(nc, L"IsActive", actv) || !actv)
                    continue;
                std::string ncn = x0::obj_name(nc);
                if (ncn.find("Strafe") != std::string::npos || ncn.find("Fake") != std::string::npos)
                    continue;
                Ref sys = ocall(nc, L"GetAsset");
                if (!valid(sys))
                    continue;
                Vec3 l{}, s{1, 1, 1};
                Rot r{};
                if (!read_xf(nc, l, r, s))
                    continue;
                lg::ArtVfx av;
                av.path = sfull(sys);
                av.tx = l.x;
                av.ty = l.y;
                av.tz = l.z;
                av.rp = r.pitch;
                av.ry = r.yaw;
                av.rr = r.roll;
                av.sx = s.x;
                av.sy = s.y;
                av.sz = s.z;
                vis.vfx.push_back(std::move(av));
                if (vis.vfx.size() >= 6)
                    break;
            }
            g_artSpec = lg::art_encode(vis);
            LOG(fmt("body.local_art on=1 actor=%s meshes=%d vfx=%d", lf_quote(x0::obj_name(act)).c_str(),
                    (int)vis.meshes.size(), (int)vis.vfx.size()));
        }
        g_artAt = now + 0.2;
    }
    if (!on && g_artOn)
    {
        g_artSpec.clear();
        g_artAt = 0;
        LOG("body.local_art on=0");
    }
    else if (!on)
    {
        g_artSpec.clear();
    }
    g_artOn = on;
    return on;
}

bool hr_rd(const void *p, void *out, size_t n)
{
    return rd_seh(p, out, n);
}
int g_hrF = -1;
bool hr_safe(uint64_t pawn)
{
    uint64_t rec = 0;
    uint16_t f = 0;
    bool ok = pawn && hr_rd(reinterpret_cast<void *>(pawn + s2n::off::kObjData), &rec, 8) && rec &&
              hr_rd(reinterpret_cast<void *>(rec + s2n::off::kObjHolsterFlags), &f, 2);
    g_hrF = ok ? f : -1;
    return ok && lg::hr_safe_flags(f);
}
bool g_hRelax = false;
std::string weapon_str()
{
    St &s = S();
    if (FL("pupweapon", 1) != 1)
        return "";
    refresh_self_scan();
    Ref pawn = local_pawn();
    if (!valid(pawn))
    {
        s.self.lastPawn = 0;
        s.self.has = false;
        s.self.wname.clear();
        s.self.str.clear();
        s.self.at = 0;
        s.self.eqType = -2;
        s.eqNextAt = 0;
        g_artOn = false;
        g_artSpec.clear();
        g_artAt = 0;
        s2m_audio::db_note_local_art_inspect(false);
        return "";
    }
    uint64_t pa = pawn.address();
    if (pa != s.self.lastPawn)
    {
        s.self.lastPawn = pa;
        s.self.has = false;
        s.self.wname.clear();
        s.self.str.clear();
        s.self.at = 0;
        s.self.eqType = -2;
        s.eqNextAt = 0;
    }
    std::string dt = det_find(pawn);
    if (art_find(pawn))
    {
        g_hRelax = false;
        return "W2~bh~" + x0::look_put("W1~~~A" + g_artSpec);
    }
    if (FL("pathold", 1) == 1)
    {
        Call et(pawn, L"GetMainHandEquipType");
        int64_t t = et.run() ? et.ri() : -1;
        if (t != s.self.eqType)
        {
            s.self.eqType = t;
            LOG("body.local_eqtype eqtype=" + lg::inum(t));
        }
        if (lg::pa_throwable(t) && !(t == 6 && FL("pabolt", 1) == 1))
        {
            g_hRelax = false;
            return "W1~~";
        }
    }
    Ref w = ocall(pawn, L"GetWeaponInHandsMeshComponent");
    if (valid(w) && !dt.empty())
    {
        Ref wa0 = ocall(w, L"GetSkeletalMeshAsset");
        if (valid(wa0) && lg::det_path(sfull(wa0)))
            w = Ref{};
    }
    if (!valid(w))
    {
        bool rx = false;
        if (dt.empty() && FL("pahrelax", 1) == 1 && s.self.has)
        {
            Call et(pawn, L"GetMainHandEquipType");
            bool blk = false;
            const bool eqEmpty = et.run() && et.ri() == 0;
            const bool blocked = bcall(pawn, L"ShouldBlockEquipMainHandActions", blk) && blk;
            const bool safe = FL("pahrsafe", 1) == 1 && hr_safe(pawn.address());
            rx = lg::peer_relax(eqEmpty, blocked, safe, s.self.has);
        }
        if (rx != g_hRelax)
            LOG(std::string("body.local_holster relax=") + tf(rx) + " flags=" + lg::inum(g_hrF));
        g_hRelax = rx;
        if (rx)
            return "W2~" + lg::pa_famc(C, s.self.str) + "~" + x0::look_put(s.self.str);
        return dt.empty() ? std::string("W1~~") : "W2~bh~" + x0::look_put("W1~~" + dt);
    }
    g_hRelax = false;
    std::string wname = x0::obj_name(w);
    SelfLook &c = s.self;
    double now = x0::now();
    const bool wChanged = !(c.has && c.wname == wname);
    if (wChanged || (c.emptyStatics && now >= c.at) || (FL("pwrescan", 0) == 1 && now >= c.at))
    {
        if (wChanged)
        {
            c.changedAt = now;
            c.emptyRescans = 0;
        }
        std::string part, meshPath;
        std::vector<std::string> statics;
        Ref wa = ocall(w, L"GetSkeletalMeshAsset");
        if (valid(wa))
        {
            Call k(w, L"GetAttachSocketName");
            std::string sock;
            if (k.run())
                sock = k.rn();
            meshPath = sfull(wa);
            part = meshPath + "@@" + wname + "@" + sock;
        }
        std::set<std::string> known{wname};
        std::vector<Ref> list = comps(pawn, L"/Script/Engine.StaticMeshComponent");
        for (int pass = 0; pass < 4; pass++)
        {
            for (const Ref &sc : list)
            {
                bool vis = false;
                if (!valid(sc) || !bcall(sc, L"IsVisible", vis) || !vis)
                    continue;
                std::string scn = x0::obj_name(sc);
                if (known.count(scn))
                    continue;
                Ref par = ocall(sc, L"GetAttachParent");
                if (!valid(par))
                    continue;
                std::string pn = x0::obj_name(par);
                if (!known.count(pn))
                    continue;
                Ref sm = pref(sc, "StaticMesh");
                if (!valid(sm))
                    continue;
                std::string smPath = sfull(sm);
                if (FL("pupammo", 1) == 1 &&
                    (smPath.find("bullet") != std::string::npos || smPath.find("shell") != std::string::npos))
                    continue;
                Vec3 l, k;
                Rot rr;
                if (!x0::prop<Vec3>(sc, "RelativeLocation", l) || !x0::prop<Rot>(sc, "RelativeRotation", rr) ||
                    !x0::prop<Vec3>(sc, "RelativeScale3D", k))
                    continue;
                known.insert(scn);
                Call ks(sc, L"GetAttachSocketName");
                std::string ssock;
                if (ks.run())
                    ssock = ks.rn();
                if (statics.size() < 32)
                    statics.push_back(fmt("%s>%s>%s>%s>%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f", scn.c_str(),
                                          pn.c_str(), ssock.c_str(), smPath.c_str(), l.x, l.y, l.z, rr.pitch, rr.yaw,
                                          rr.roll, k.x, k.y, k.z));
            }
        }
        std::sort(statics.begin(), statics.end());
        std::string old = c.has ? c.str : std::string();
        bool hadOld = c.has;
        std::string j;
        for (size_t i = 0; i < statics.size(); i++)
            j += (i ? "|" : "") + statics[i];
        if (!statics.empty())
        {
            c.emptyStatics = false;
            c.emptyRescans = 0;
            if (!meshPath.empty())
            {
                if (c.lastStatics.size() >= 64 && !c.lastStatics.count(meshPath))
                    c.lastStatics.clear();
                c.lastStatics[meshPath] = {wname, j};
            }
        }
        else
        {
            c.emptyStatics = !part.empty();
            if (!wChanged)
                c.emptyRescans++;
            if (c.emptyRescans >= 2 && !meshPath.empty())
                c.lastStatics.erase(meshPath);
            if (!meshPath.empty() && (now - c.changedAt <= 1.5))
            {
                auto it = c.lastStatics.find(meshPath);
                if (it != c.lastStatics.end() && !it->second.statics.empty())
                {
                    j = it->second.statics;
                    if (!it->second.wname.empty() && it->second.wname != wname)
                    {
                        std::string needle = ">" + it->second.wname + ">";
                        std::string repl = ">" + wname + ">";
                        size_t pos = 0;
                        while ((pos = j.find(needle, pos)) != std::string::npos)
                        {
                            j.replace(pos, needle.size(), repl);
                            pos += repl.size();
                        }
                    }
                }
            }
        }
        c.has = true;
        c.wname = wname;
        c.meshPath = meshPath;
        c.str = "W1~" + part + "~" + j;
        if (c.emptyStatics)
            c.at = now + (c.emptyRescans == 0 ? 0.5 : (c.emptyRescans == 1 ? 1.0 : FL("pwscan", 3)));
        else
            c.at = now + FL("pwscan", 3);
        if (!(hadOld && old == c.str))
            LOG("body.local_wpn part=" + lf_quote(lead_at(part)) + " statics=" + lg::inum((int64_t)statics.size()) +
                " bytes_b=" + lg::inum((int64_t)c.str.size()));
    }
    std::string ws = c.str + dt;
    return "W2~" + lg::pa_famc(C, ws) + "~" + x0::look_put(ws);
}
} // namespace detail
} // namespace s2m_bodies
using namespace s2m_bodies::detail;

namespace m01
{
x0::Ref puppet()
{
    return S().pl[0].pup.pawn;
}
x0::Ref target()
{
    return S().pl[0].tgt.pawn;
}
x0::Ref far_body()
{
    return S().pl[0].far.actor;
}
x0::Ref puppet(int view)
{
    return VW(view).pup.pawn;
}
x0::Ref puppet_weapon(int view)
{
    const auto &w = VW(view).pup.wcomps;
    return !w.empty() && w[0].valid() ? w[0] : x0::Ref{};
}
x0::Ref target(int view)
{
    return VW(view).tgt.pawn;
}
// Flinch the view's puppet for a hit on its target body that came from `from` (world position of the attacker).
static void flinch_in_scope(const Vec3 &from, double amount, const std::string &bone)
{
    Pl &s = V();
    lg::RSnap r;
    Vec3 tp;
    Rot tr;
    if (!remote_snap(r) || !body_ok(s.pup) || !body_ok(s.tgt) || !loc(s.tgt.pawn, tp) || !rot(s.tgt.pawn, tr))
        return;
    double bearing = nola::math::rad_to_deg(std::atan2(from.y - tp.y, from.x - tp.x));
    double rel = lg::ang_diff(bearing, tr.yaw);
    hit_tgt(s.pup, s.tgt, r, amount, x0::now(), rel, lg::hit_zone(bone, rel));
}
void flinch_from(int view, const x0::Vec3 &from, double amount, const std::string &bone)
{
    CvScope cv(view);
    flinch_in_scope(from, amount, bone);
}
void ff_flinch(int view, double amount, const std::string &bone)
{
    if (FL("pahitff", 1) != 1)
        return;
    CvScope cv(view);
    Vec3 lp;
    if (!local_pos(lp))
        return;
    flinch_in_scope(lp, amount, bone);
}
void note_throw()
{
    if (lg::ac_force(C, g_acTx, "th", x0::now(), FL("pathgap", 2.5)))
    {
        g_acN++;
        LOG(fmt("body.local_throw act=th%d n=%d", g_acTx.seq, g_acN));
    }
}
double last_th_at()
{
    return lg::ac_th_at(C, g_acTx, x0::now());
}
void note_partner_shot(int view)
{
    if (view >= 0 && view < x0::kMaxClients)
        g_shN[view]++;
}
bool wounded_prompt_ready(int view)
{
    const Body &P = VW(view).pup;
    return FL("revnative", 1) == 1 && P.wd && P.wdPromptReady && valid(P.pawn) && valid(P.whc);
}
x0::Ref wounded_hold_comp(int view)
{
    const Body &P = VW(view).pup;
    return (P.wd && valid(P.whc)) ? P.whc : x0::Ref{};
}
void note_wounded_heal(int view)
{
    CvScope cv(view);
    Body &P = V().pup;
    const double now = x0::now();
    P.wdHealed = true;
    P.wdHealUntil = now + 6.3;
    pup_wounded_iso(P, false);
    pup_mute_bark(P, true);
    LOG(fmt("body.puppet_heal_native view=%d", view));
}
bool remote_detector(int view, std::string &detSid)
{
    detSid.clear();
    if (!view_live(view) || x0::peer(view).state != x0::Peer::up)
        return false;
    const Pl &pl = VW(view);
    std::optional<std::string> det = pl.pup.det;
    if (!det && (!valid(pl.pup.pawn) || pl.far.on) && FL("padet", 1) == 1)
    {
        std::string x1;
        if (x0::rpart("@W", x1, view))
        {
            size_t h = x1.find('#');
            if (h != std::string::npos)
                x1.resize(h);
            std::string wHash, wFam;
            if (lg::w2_parse(x1, wHash, wFam))
            {
                std::string t;
                x1 = x0::look_get(wHash, t) ? t : std::string();
            }
            std::string d, art;
            if (!x1.empty() && !(FL("paart", 1) == 1 && lg::w_art(x1, art)) && lg::w_det(x1, d))
                det = d;
        }
    }
    if (!det)
        return false;
    std::string m = lg::det_model(det->empty() ? std::string(lg::kDetDef) : *det);
    if (m == "bear")
        detSid = "Bear";
    else if (m == "veles")
        detSid = "Veles";
    else if (m == "gilka")
        detSid = "Gilka";
    else
        detSid = "Echo";
    return true;
}
x0::Ref far_body(int view)
{
    return VW(view).far.actor;
}
int view_of_body(const x0::Ref &r)
{
    bool t = false;
    return body_view(r, t);
}
void bodies(std::vector<x0::Ref> &out)
{
    for (const Pl &p : S().pl)
    {
        if (has(p.tgt.pawn))
            out.push_back(p.tgt.pawn);
        if (has(p.pup.pawn))
            out.push_back(p.pup.pawn);
    }
}
bool view_live(int view)
{
    return view >= 0 && view < x0::kMaxClients && (view == 0 || (multi() && view < x0::views())) && !S().pl[view].gone;
}
bool is_m1_body(const x0::Ref &r)
{
    return is_body(r);
}
bool pend_body(const x0::Ref &r)
{
    if (!valid(r))
        return false;
    std::string full;
    bool named = false;
    for (Pl &p : S().pl)
        for (Body *Q : {&p.tgt, &p.pup})
        {
            if (!(Q->spawnAt && Q->hasBefore && Q->hasSx))
                continue;
            if (!named)
            {
                named = true;
                full = x0::full_name(r);
                if (full.find("BP_AI_Human_C") == std::string::npos)
                    return false;
            }
            bool isPup = Q == &p.pup;
            double mh;
            Vec3 q;
            if (!max_hp(r, mh) || !loc(r, q))
                continue;
            if (!lg::pend_hit(!isPup, Q->before.count(full) > 0, mh, Q->hpLo, Q->hpHi, q.x - Q->sx, q.y - Q->sy,
                              isPup ? FL("pupadoptr", 5000) : 800))
                continue;
            if (Q->pendSeen != full)
            {
                Q->pendSeen = full;
                LOG(std::string("body.pend_seen role=") + (isPup ? "puppet" : "target") +
                    " obj=" + lf_quote(leaf_dot(full)) + " maxhp=" + num(mh));
            }
            return true;
        }
    return false;
}
static bool own_body_impl(const x0::Ref &r, std::initializer_list<x0::Mod> skip)
{
    // A registered check (pop's vend check, ...) can call back into is_own_body. Only a module whose
    // check is already on the stack is skipped, so a cycle ends while the other modules' checks still
    // run on the legitimate nested path.
    thread_local uint32_t active = 0;
    static std::atomic<int> reenters{0};
    bool reentered = false;
    const bool own = lg::own_body_run(
        active, reentered, [&] { return is_m1_body(r) || pawn_out(r) || pend_body(r); }, S().own, skip, r);
    if (reentered)
    {
        const int n = reenters.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n == 1 || n % 1024 == 0)
            LOG(fmt("body.own_reenter n=%d skip=cycle", n));
    }
    return own;
}
bool is_own_body(const x0::Ref &r)
{
    return own_body_impl(r, {});
}
bool is_own_body_except(const x0::Ref &r, std::initializer_list<x0::Mod> skip)
{
    return own_body_impl(r, skip);
}
bool body_gate()
{
    return lg::gate_pass(FL("bodysafe", 1), S().wg.open);
}
bool far_on()
{
    return S().pl[0].far.on;
}
bool far_on(int view)
{
    return VW(view).far.on;
}
bool world_held()
{
    return FL("bodysafe", 1) == 1 && FL("qhold", 1) == 1 && S().wg.hold.held;
}
int quests_held()
{
    return quests_pending();
}
bool sm_tick_off(const uint8_t *p)
{
    __try
    {
        return p[0x83] == 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
bool quest_graph_held()
{
    x0::Ref m = x0::first_of(L"ScenarioManager");
    auto *p = reinterpret_cast<const uint8_t *>(m.get());
    if (!p)
        return false;
    return sm_tick_off(p);
}
bool spawn_pending()
{
    for (const Pl &p : S().pl)
        if (p.pup.spawnAt.has_value() || p.tgt.spawnAt.has_value())
            return true;
    return false;
}
bool adopt_pending()
{
    for (const Pl &p : S().pl)
        if (p.pup.hasBefore || p.tgt.hasBefore)
            return true;
    return false;
}
// The stored uid outlives the pawn; only a body with a valid pawn reports one (lg::live_uid).
std::optional<int64_t> puppet_uid()
{
    const Body &B = S().pl[0].pup;
    return lg::live_uid(B.uid, valid(B.pawn));
}
std::optional<int64_t> target_uid()
{
    const Body &B = S().pl[0].tgt;
    return lg::live_uid(B.uid, valid(B.pawn));
}
std::optional<int64_t> puppet_uid(int view)
{
    const Body &B = VW(view).pup;
    return lg::live_uid(B.uid, valid(B.pawn));
}
std::optional<int64_t> target_uid(int view)
{
    const Body &B = VW(view).tgt;
    return lg::live_uid(B.uid, valid(B.pawn));
}
std::string puppet_state()
{
    return S().pl[0].pup.state ? *S().pl[0].pup.state : std::string("nil");
}
bool target_parked()
{
    return S().pl[0].tgt.parkOn.has_value();
}
bool target_parked(int view)
{
    return VW(view).tgt.parkOn.has_value();
}
void target_note(const char *why, double hp)
{
    CvScope cv(0);
    g_inv = false;
    tg_note(why, hp);
}
void target_park(const char *why)
{
    CvScope cv(0);
    g_inv = false;
    tg_park(why);
}
void target_back()
{
    CvScope cv(0);
    g_inv = false;
    tg_back();
}
void target_note(int view, const char *why, double hp)
{
    CvScope cv(view);
    tg_note(why, hp);
}
void target_park(int view, const char *why)
{
    CvScope cv(view);
    tg_park(why);
}
void target_back(int view)
{
    CvScope cv(view);
    tg_back();
}
Dmg &dmg()
{
    return S().pl[0].dmg;
}
Dmg &dmg(int view)
{
    return VW(view).dmg;
}
void note_local_shot(const x0::Vec3 &o, const x0::Vec3 &d)
{
    S().shot = lg::Shot{x0::now(), o.x, o.y, o.z, d.x, d.y, d.z};
}
void note_anom_quiet(double x, double y, double r, double until_t)
{
    S().quiet = lg::Quiet{x, y, r, until_t};
}
double jump_until()
{
    return S().pl[0].jumpUntil.value_or(0);
}
double jump_until(int view)
{
    return VW(view).jumpUntil.value_or(0);
}
void add_own_check(x0::Mod m, OwnCheck f)
{
    S().own.emplace_back(m, std::move(f));
}
Ext &ext()
{
    return S().ext;
}
} // namespace m01

X0_MODULE(bodies)
{
    x0::hot::on_shutdown([] {
        g_finShuttingDown.store(true, std::memory_order_release);
        s2m_audio::db_note_local_art_inspect(false);
        s2m_audio::db_note_local_det(false);
        g_acTx = lg::AcTx{};
        g_holdMo.reset();
        g_holdAi.reset();
        g_holdDone.reset();
        g_holdDoneAt = -1e9;
        g_unmappedSeen.clear();
        g_lastRvAt = -1.0;
        g_fallSince = -1.0;
        g_wdViews.clear();
        g_wdViewsAt = -1e9;
        lg::ov_clear();
        g_ovInit = false;
        if (!x0::on_game_thread())
            return;
        wounded_prompt_name_restore();
        for (auto &[pid, ent] : S().farLookByPid.byPid)
        {
            for (LookE &le : ent.value)
            {
                le.sk.reset();
                le.matRefs.clear();
            }
        }
        S().farLookByPid.clear();
        S().wg.tp.clear();
        for (Pl &pl : S().pl)
        {
            pup_pda_clear(pl.pup);
            pup_rev_stop(pl.pup, false);
            pup_wounded_iso(pl.pup, false);
            pup_mute_bark(pl.pup, false);
            destroy_wcomps(pl.pup);
            body_remove(pl.tgt, "target");
            body_remove(pl.pup, "puppet");
            if (valid(pl.far.actor))
                destroy_actor(pl.far.actor);
            drop_body(pl.pup);
            drop_body(pl.tgt);
            pl.far = Far{};
        }
        g_artOn = false;
        g_artSpec.clear();
        g_artAt = 0;
        g_detOn = false;
        g_detPath.clear();
        g_detAt = 0;
        S().self = SelfLook{};
    });
    auto &I = x0::iface();
    I.puppet = [] { return m01::puppet(); };
    I.target = [] { return m01::target(); };
    I.is_own_body = [](const x0::Ref &r) { return m01::is_own_body(r); };
    I.body_gate = [] { return m01::body_gate(); };
    x0::own_tag(MOD, "@W", [] { return weapon_str(); });
    x0::own_tag(MOD, "MV", [] { return mv_str(); });
    x0::own_tag(MOD, "FH", [] { return fh_str(); });
    x0::own_tag(MOD, "AB", [] { return ab_str(); });
    x0::own_tag(MOD, "EQ", [] { return eq_str(); });
    x0::own_tag(MOD, "DB", [] { return s2m_audio::out_db(); });
    x0::own_tag(MOD, "NV", [] { return s2m_audio::out_mv(); });
    x0::every(MOD, "bodies50", x0::Rate::t50, [] { tick50(); });
    x0::every(MOD, "bodies100", x0::Rate::t100, [] { tick100(); });
    x0::every(MOD, "bodies250", x0::Rate::t250, [] { tick250(); });
    x0::every(MOD, "bodies500", x0::Rate::t500, [] { tick500(); });
    x0::every(MOD, "bodies1000", x0::Rate::t1000, [] { tick1000(); });
    x0::on_flag(MOD, "offtick", [](const std::string &, const x0::Val &, const x0::Val &) {
        Offt &O = S().offt;
        O.doneEpoch = 0;
        O.doneWant = -1;
        O.recheckAt = -1;
        O.rechecked = false;
    });
    x0::every(MOD, "bodiesFrame", x0::Rate::frame, [] {
        tick_frame();
        pup_frame();
        vz_frame();
        wounded_prompt_name_frame();
        s2m_audio::db_frame();
    });
    x0::bodies_v().puppet = [](int v) { return m01::puppet(v); };
    x0::bodies_v().target = [](int v) { return m01::target(v); };
    x0::status(MOD, [] {
        St &s = S();
        Pl &p = s.pl[0];
        std::string o = fmt("bodies: puppet=%s estado=%s target=%s dano_total=%.1f far=%s farlook=%zu gate=%s",
                            tf(valid(p.pup.pawn)), m01::puppet_state().c_str(), tf(valid(p.tgt.pawn)), p.dmg.total,
                            tf(p.far.on), s.farLookByPid.size(), tf(s.wg.open));
        uint64_t rm = g_roLkMiss.load(std::memory_order_relaxed), lm = g_lnLkMiss.load(std::memory_order_relaxed),
                 am = g_abLkMiss.load(std::memory_order_relaxed);
        if (rm || lm || am)
            o += fmt(" lkmiss=%llu/%llu/%llu", (unsigned long long)rm, (unsigned long long)lm, (unsigned long long)am);
        if (multi())
        {
            for (int v = 0; v < x0::views(); ++v)
            {
                Pl &q = s.pl[v];
                o += fmt(" | pid %d: puppet=%s target=%s dano=%.1f%s", x0::view_pid(v), tf(valid(q.pup.pawn)),
                         tf(valid(q.tgt.pawn)), q.dmg.total, q.gone ? " fora" : "");
            }
        }
        return o;
    });
}
