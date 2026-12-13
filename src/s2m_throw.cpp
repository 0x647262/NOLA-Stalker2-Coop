#include "s2m_throw_logic.h"
#include "s2m_bodies.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_hot_reg.h"
#include "nola_diag.h"
#include "nola_math.h"
#include "nola_utf.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include <windows.h>
#undef near
#undef far

#ifndef S2M_CONSOLE_PURE
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectArray.hpp>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace s2m_throw
{
namespace
{
using x0::Call;
using x0::Ref;
using x0::Vec3;
constexpr x0::Mod MOD = x0::Mod::bodies;
x0::Flag F_thr("thr", int64_t(1));
x0::Flag F_thrnear("thrnear", 400.0);
x0::Flag F_thrnpc("thrnpc", 5000.0);
x0::Flag F_thrown("thrown", int64_t(1));
x0::Flag F_thrhot("thrhot", 3.0);
x0::Flag F_thrvel("thrvel", int64_t(1));
x0::Flag F_thrlife("thrlife", 8.0);
x0::Flag F_thridle("thridle", 0.5);
x0::Flag F_thrkeep("thrkeep", 6.0);
x0::Flag F_thrfresh("thrfresh", 1.0);
x0::Flag F_threset("threset", 3.0);
x0::Flag F_pupmove("pupmove", 0.0);
x0::Flag F_pupanim("pupanim", int64_t(0));
x0::Flag F_pathr("pathr", int64_t(1));
const char *const kSfx = "/Game/_STALKER2/Audio/WwiseAudio/Events/Weapons/Grenades/Default_Grenade/Grenade_Explosion/"
                         "SFX_Grenade_Explosion.SFX_Grenade_Explosion";
const char *const kNs = "/Game/_Stalker_2/VFX/Explosions/Niagara/NS_GrenadeRGD5_Explo.NS_GrenadeRGD5_Explo";
const char *const kBoltThrow =
    "/Game/_STALKER2/Audio/WwiseAudio/Events/Equipment/bolt/SFX_Bolt_Throwing.SFX_Bolt_Throwing";
const char *const kBoltHit =
    "/Game/_STALKER2/Audio/WwiseAudio/Events/Equipment/bolt/SFX_Bolt_Collision.SFX_Bolt_Collision";

bool valid(const Ref &r)
{
    return r.valid();
}
std::wstring wide(const std::string &s)
{
    return nola::utf::u2w(s);
}
bool loc(const Ref &a, Vec3 &v)
{
    return valid(a) && x0::call_v(a, L"K2_GetActorLocation", v);
}
Ref pref(const Ref &r, const char *p)
{
    Ref o;
    if (valid(r) && x0::prop<Ref>(r, p, o) && valid(o))
        return o;
    return Ref{};
}
Ref asset(const std::string &path)
{
    if (path.empty())
        return Ref{};
    std::wstring w = wide(path);
    Ref a;
    x0::PathState st = x0::find_path_state(w.c_str(), a);
    if (st == x0::PathState::Ready)
        return a;
    if (st == x0::PathState::InFlight)
        return Ref{};
    uint64_t p = s2x_load_asset(w.c_str());
    if (p)
        a = Ref::addr(p);
    return x0::asset_ready(a) ? a : Ref{};
}
Ref local_pawn()
{
    return x0::first_of(L"BP_Stalker2Character_C");
}

// Keep the throwing static meshes resident across idle gaps so the remote copy never has to
// reload them mid-flight (see L1: SM_bolt unloads during idle, the first throw's resolve comes
// back empty). Every pinned object is unrooted by pins_clear() from x0::hot::on_shutdown, so a
// DLL hot reload never leaves a root-set leak behind.
constexpr size_t kMaxPins = 8;
std::vector<Ref> g_pins;

void pins_clear()
{
    if (x0::on_game_thread())
    {
#ifndef S2M_CONSOLE_PURE
        for (const Ref &r : g_pins)
        {
            if (!x0::asset_ready(r))
                continue; // already destroyed (level unload): nothing left to unroot
            RC::Unreal::UObject *o = r.get();
            if (!o)
                continue;
            RC::Unreal::FUObjectItem *it = RC::Unreal::FUObjectArray::IndexToObject(o->GetInternalIndex());
            if (it && it->GetUObject() == o && it->IsRootSet())
                it->UnsetRootSet();
        }
#endif
    }
    g_pins.clear();
}

void pin(const Ref &a)
{
#ifndef S2M_CONSOLE_PURE
    if (!valid(a) || !x0::asset_ready(a) || g_pins.size() >= kMaxPins)
        return;
    const uint64_t addr = a.address();
    for (const Ref &r : g_pins)
        if (r.address() == addr)
            return;
    RC::Unreal::UObject *o = a.get();
    if (!o)
        return;
    RC::Unreal::FUObjectItem *it = RC::Unreal::FUObjectArray::IndexToObject(o->GetInternalIndex());
    if (!it || it->GetUObject() != o || it->IsRootSet())
        return; // engine-owned root-set asset or already pinned
    it->SetRootSet();
    g_pins.push_back(a);
#else
    (void)a;
#endif
}

struct Own
{
    Ref a;
    lg::Ent e;
    Vec3 prev;
    std::string ns;
    double prevAt = 0, t0 = 0, stillAt = 0, endAt = -1;
    bool ready = false;
};

struct RxCache
{
    std::string raw;
    std::vector<lg::Ent> ents;
    int sess = -1;
    uint64_t lastSeq = ~0ULL;
};
struct St
{
    std::set<uint64_t> seen;
    bool primed = false;
    bool holdThr = false;
    double eqAt = -1e9;
    uint64_t lastLp = 0;
    std::vector<Own> own;
    int seq = 0;
    double scanAt = 0, hotUntil = 0;
    size_t coldIdx = 0;
    int coldPasses = 0;
    std::map<int, lg::RxView> rx;
    std::map<int, RxCache> rxc;
    std::map<int, std::map<int, Ref>> actors;
    std::map<int, std::map<int, lg::MeshWait>> pend;
    int sent = 0, spawned = 0, flown = 0, fx = 0, noMesh = 0, err = 0, scans = 0, foreign = 0;
    int waited = 0, missed = 0;
    int npcTx = 0, npcSpawn = 0, npcFx = 0, npcSkip = 0;
    int npcLogged = 0, npcRxLogged = 0, npcSkipLogged = 0;
    double npcScanAt = 0;
    int npcCls = 0;
    double scanMs = 0, scanMax = 0, logAt = 0;
    double diagAt = -1e9;
    unsigned long long rxHits = 0, rxParses = 0, rxSess = 0;
    size_t rxMaxEnts = 0, rxMaxB = 0;
};
St g;

std::string lf_quote(const std::string &s)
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

void err(const char *where, const char *what)
{
    if (++g.err <= 10)
        x0::log(x0::LogLevel::Warn, lg::fmt_line("throw.err act=%s err=%s", where, lf_quote(what ? what : "").c_str()));
}

std::string mesh_of(const Ref &a, char k)
{
    Ref c = pref(a, k == 'b' ? "BoltComponent" : "StaticMeshComponent");
    if (!valid(c))
        c = x0::call_o(a, L"K2_GetRootComponent");
    Ref sm = pref(c, "StaticMesh");
    if (valid(sm))
        return lg::asset_path(x0::full_name(sm));
    Ref cls = x0::find_path(L"/Script/Engine.StaticMeshComponent");
    if (valid(cls) && valid(a))
    {
        Call gc(a, L"K2_GetComponentsByClass");
        gc.o(L"ComponentClass", cls);
        if (gc.run())
        {
            for (const Ref &sc : gc.rarr())
            {
                Ref s = pref(sc, "StaticMesh");
                if (valid(s))
                    return lg::asset_path(x0::full_name(s));
            }
        }
    }
    return std::string();
}

std::string ns_of(const Ref &a)
{
    Ref ns = pref(pref(a, "ExplosionComponent"), "ExplosionParticles");
    return valid(ns) ? lg::asset_path(x0::full_name(ns)) : std::string();
}

int owner_match(const Ref &r, const Ref &pawn)
{
    Ref pc = x0::call_o(pawn, L"GetController");
    bool any = false;
    for (const wchar_t *fn : {L"GetInstigator", L"GetOwner"})
    {
        Ref o = x0::call_o(r, fn);
        if (!valid(o))
            continue;
        any = true;
        if (o.address() == pawn.address() || (valid(pc) && o.address() == pc.address()))
            return 1;
    }
    return any ? 0 : -1;
}

bool get_vel(const Ref &a, char k, Vec3 &vel)
{
    if (x0::call_v(a, L"GetVelocity", vel) && std::fabs(vel.x) + std::fabs(vel.y) + std::fabs(vel.z) >= 1.0)
        return true;
    Ref c = pref(a, k == 'b' ? "BoltComponent" : "StaticMeshComponent");
    if (valid(c) && x0::call_v(c, L"GetPhysicsLinearVelocity", vel) &&
        std::fabs(vel.x) + std::fabs(vel.y) + std::fabs(vel.z) >= 1.0)
        return true;
    Ref rc = x0::call_o(a, L"K2_GetRootComponent");
    if (valid(rc) && !rc.same(c) && x0::call_v(rc, L"GetPhysicsLinearVelocity", vel) &&
        std::fabs(vel.x) + std::fabs(vel.y) + std::fabs(vel.z) >= 1.0)
        return true;
    return false;
}

bool npc_on()
{
    return x0::is_host() && F_thrnpc.d() > 0;
}

// Positions of every connected joiner, for the NPC range gate. Empty outside a hosted session.
std::vector<lg::Pos> joiner_pos()
{
    std::vector<lg::Pos> out;
    x0::each_view([&](int, const x0::Snap &sn, const x0::Peer &p) {
        if (sn.ok && sn.has_pos && p.state == x0::Peer::up)
            out.push_back({sn.x, sn.y, sn.z});
    });
    return out;
}

// A grenade still in an NPC's hand is the item, not a projectile: it is attached to its carrier until the throw.
bool held(const Ref &r)
{
    return valid(x0::call_o(r, L"GetAttachParentActor"));
}

// Turns newly seen projectiles into tracked entries: the local player's own throws (near the local pawn) and, on a
// host, grenades nobody local owns (NPC throws) within range of a joiner.
bool absorb(const std::vector<std::pair<Ref, char>> &found, const Ref &pawn, double now)
{
    Vec3 pp;
    const bool hasP = loc(pawn, pp);
    const bool npcOn = npc_on();
    std::vector<lg::Pos> js;
    bool jsLoaded = false;
    bool spawned = false;
    for (auto &[r, k] : found)
    {
        if (!g.seen.insert(r.address()).second)
            continue;
        if (!g.primed || !hasP)
            continue;
        Vec3 v;
        if (!loc(r, v))
            continue;
        double nearR = F_thrnear.d();
        if (k == 'b' && nearR < 800)
            nearR = 800;
        const bool nearLocal = lg::mine(pp.x, pp.y, pp.z, v.x, v.y, v.z, nearR);
        const bool npcCand = npcOn && k == 'g';
        double dist = -1;
        bool inJoiner = false;
        if (npcCand)
        {
            if (!jsLoaded)
            {
                js = joiner_pos();
                jsLoaded = true;
            }
            inJoiner = lg::npc_gate(js, v.x, v.y, v.z, F_thrnpc.d(), &dist);
        }
        if (!nearLocal && !inJoiner)
        {
            if (npcCand)
                g.seen.erase(r.address()); // may fly into a joiner's range later
            continue;
        }
        const int om = owner_match(r, pawn);
        const lg::Src src = lg::classify(k, om, F_thrown.i() == 1, lg::own_ok(om, now, m01::last_th_at(), F_thrhot.d()),
                                         nearLocal, npcOn, inJoiner);
        if (src == lg::Src::npc && held(r))
        {
            g.seen.erase(r.address()); // not thrown yet: look again next scan
            continue;
        }
        if (src == lg::Src::skip)
        {
            if (npcCand && !inJoiner)
            {
                g.seen.erase(r.address());
                continue;
            }
            if (nearLocal && ++g.foreign <= 20)
                x0::log(lg::fmt_line("throw.skip why=foreign kind=%s owner=%d x=%.0f y=%.0f z=%.0f",
                                     k == 'b' ? "bolt" : "grenade", om, v.x, v.y, v.z));
            continue;
        }
        const bool npc = src == lg::Src::npc;
        Own o;
        o.a = r;
        g.seq = g.seq % 9999 + 1;
        o.e.seq = g.seq;
        o.e.k = npc ? 'n' : k;
        o.e.st = 'f';
        o.e.x = v.x, o.e.y = v.y, o.e.z = v.z;
        Vec3 vel;
        if (get_vel(r, k, vel))
            o.e.vx = vel.x, o.e.vy = vel.y, o.e.vz = vel.z;
        o.e.path = mesh_of(r, k);
        if (k == 'b' && !o.e.path.empty())
            pin(asset(o.e.path)); // warm: keep SM_bolt resident so a later remote copy never reloads it
        o.ready = lg::tx_ready(o.e, F_thrvel.i() == 1);
        o.prev = v;
        o.prevAt = now;
        o.t0 = now;
        o.stillAt = now;
        g.own.push_back(o);
        spawned = true;
        if (npc)
        {
            g.npcTx++;
            if (++g.npcLogged <= 40)
                x0::log(lg::fmt_line("throw.npc_tx seq=%d kind=%s owner=%s dist_cm=%.0f", o.e.seq, lg::kind_name('n'),
                                     om == 0 ? "npc" : "none", dist));
            continue;
        }
        g.sent++;
        m01::note_throw();
        if (g.sent <= 40)
            x0::log(lg::fmt_line(
                "throw.local_start seq=%d kind=%s owner=%d x=%.0f y=%.0f z=%.0f vx=%.0f vy=%.0f vz=%.0f mesh=%s",
                o.e.seq, k == 'b' ? "bolt" : "grenade", om, v.x, v.y, v.z, o.e.vx, o.e.vy, o.e.vz,
                lf_quote(o.e.path).c_str()));
    }
    return spawned;
}

bool scan(const Ref &pawn, double now, bool hot)
{
    const double t0 = x0::now();
    static constexpr const wchar_t *kCls[4] = {L"Bolt", L"BP_Bolt_C", L"Grenade", L"BP_Grenade_C"};
    std::vector<std::pair<Ref, char>> found;
    const bool catchUp = hot && !g.primed;
    if (hot)
    {
        for (auto &r : x0::all_of_any(kCls, 4, 0.03))
        {
            char k = (x0::is_a(r, L"Bolt") || x0::is_a(r, L"BP_Bolt_C")) ? 'b' : 'g';
            found.push_back({r, k});
        }
    }
    else
    {
        const size_t idx = g.coldIdx % 4;
        g.coldIdx = (g.coldIdx + 1) % 4;
        const char k = idx < 2 ? 'b' : 'g';
        // A hosted session's NPC sweep already covers the grenade classes; do not sweep them twice.
        const bool npcCovers = idx >= 2 && g.primed && npc_on() && !joiner_pos().empty();
        if (lg::cold_pass_needed(idx, npcCovers))
            for (auto &r : x0::all_of(kCls[idx], 0.10))
                found.push_back({r, k});
        if (g.coldPasses < 4)
            ++g.coldPasses;
    }
    const double ms = (x0::now() - t0) * 1000.0;
    g.scans++;
    g.scanMs += ms;
    if (ms > g.scanMax)
        g.scanMax = ms;
    const bool spawned = absorb(found, pawn, now);
    if (catchUp || g.coldPasses >= 4)
    {
        g.coldPasses = 4;
        g.primed = true;
    }
    if (g.seen.size() > 4000)
        std::erase_if(g.seen, [](uint64_t addr) { return !valid(Ref::addr(addr)); });
    return spawned;
}

void track(double now)
{
    for (auto &o : g.own)
    {
        if (o.e.st != 'f')
            continue;
        Vec3 v;
        if (!loc(o.a, v))
        {
            o.e.st = lg::is_grenade(o.e.k) ? 'x' : 'r';
            o.e.vx = o.e.vy = o.e.vz = 0;
            o.endAt = now;
            x0::log(lg::fmt_line("throw.local_end seq=%d state=%s age_s=%.1f x=%.0f y=%.0f z=%.0f", o.e.seq,
                                 o.e.st == 'x' ? "exploded" : "gone", now - o.t0, o.e.x, o.e.y, o.e.z));
            continue;
        }
        double dt = now - o.prevAt;
        Vec3 vel{};
        bool hv = get_vel(o.a, o.e.k, vel);
        double mv = std::sqrt((v.x - o.prev.x) * (v.x - o.prev.x) + (v.y - o.prev.y) * (v.y - o.prev.y) +
                              (v.z - o.prev.z) * (v.z - o.prev.z));
        bool holdPrev = false;
        if (!hv)
        {
            if (dt < 0.03)
            {
                holdPrev = true;
            }
            else if (mv > 2.0)
            {
                double spd = mv / dt;
                if (!o.ready && spd > 4500.0)
                {
                    // Reject first hand-to-camera release snap frame; re-seed baseline for clean flight sample.
                    o.prev = v;
                    o.prevAt = now;
                    holdPrev = true;
                }
                else
                {
                    double maxSpd = o.e.k == 'b' ? 4000.0 : 3500.0;
                    double scale = spd > maxSpd ? (maxSpd / spd) : 1.0;
                    vel = Vec3{(v.x - o.prev.x) / dt * scale, (v.y - o.prev.y) / dt * scale,
                               (v.z - o.prev.z) / dt * scale};
                    hv = true;
                }
            }
        }
        o.e.x = v.x, o.e.y = v.y, o.e.z = v.z;
        o.e.vx = vel.x, o.e.vy = vel.y, o.e.vz = vel.z;
        if (!holdPrev)
        {
            o.prev = v;
            o.prevAt = now;
        }
        if (!o.ready && lg::tx_ready(o.e, F_thrvel.i() == 1))
        {
            o.ready = true;
            x0::io_urgent("th");
            x0::log(lg::fmt_line("throw.local_ready seq=%d age_s=%.2f x=%.0f y=%.0f z=%.0f vx=%.0f vy=%.0f vz=%.0f",
                                 o.e.seq, now - o.t0, v.x, v.y, v.z, vel.x, vel.y, vel.z));
        }
        if (lg::is_grenade(o.e.k) && o.ns.empty())
            o.ns = ns_of(o.a);
        if (mv > 3)
            o.stillAt = now;
        bool rest = o.e.k == 'b' && now - o.stillAt > 1.0;
        if (rest || now - o.t0 > F_thrlife.d())
        {
            o.e.st = 'r';
            o.e.vx = o.e.vy = o.e.vz = 0;
            o.endAt = now;
            x0::log(lg::fmt_line("throw.local_rest seq=%d age_s=%.1f x=%.0f y=%.0f z=%.0f", o.e.seq, now - o.t0, o.e.x,
                                 o.e.y, o.e.z));
        }
    }
    std::vector<Own> keep;
    for (auto &o : g.own)
        if (o.endAt < 0 || now - o.endAt < 2.5)
            keep.push_back(o);
    g.own.swap(keep);
}

// A hosted session also looks for grenades nobody local owns, independent of the local player's own throw cadence
// (an NPC throws whenever it likes). One class sweep per tick, alternating between the two grenade class names, so the
// extra cost is one FindAllOf per kNpcScanInt; the cold rotation's own grenade passes are skipped while this runs.
bool scan_npc(const Ref &pawn, double now)
{
    if (!g.primed || !npc_on() || joiner_pos().empty())
        return false;
    static constexpr const wchar_t *kGren[2] = {L"Grenade", L"BP_Grenade_C"};
    const double t0 = x0::now();
    std::vector<std::pair<Ref, char>> found;
    g.npcCls ^= 1;
    for (auto &r : x0::all_of(kGren[g.npcCls], lg::kNpcScanInt * 0.8))
        found.push_back({r, 'g'});
    const double ms = (x0::now() - t0) * 1000.0;
    g.scans++;
    g.scanMs += ms;
    if (ms > g.scanMax)
        g.scanMax = ms;
    return absorb(found, pawn, now);
}

// Only the player's own entries keep the fast local scan running; an NPC entry is tracked per frame but needs no
// bolt/grenade sweep.
bool own_player_active()
{
    for (const Own &o : g.own)
        if (!lg::is_npc(o.e.k))
            return true;
    return false;
}

void tick_tx()
{
    if (F_thr.i() != 1)
        return;
    double now = x0::now();
    const double thrHot = F_thrhot.d();
    g.hotUntil = std::max(g.hotUntil, m01::last_th_at() + thrHot);
    const bool idle = g.primed && now >= g.hotUntil && !own_player_active();
    static Ref s_lp;
    if (!valid(s_lp) || !idle || now - g.eqAt >= 0.25)
    {
        if (!valid(s_lp) && now - g.eqAt < 0.25 && g.own.empty())
            return;
        g.eqAt = now;
        s_lp = local_pawn();
        bool ht = false;
        if (valid(s_lp))
        {
            if (s_lp.address() != g.lastLp)
            {
                g.lastLp = s_lp.address();
                g.primed = false;
                g.coldIdx = 0;
                g.coldPasses = 0;
            }
            Call et(s_lp, L"GetMainHandEquipType");
            int64_t t = et.run() ? et.ri() : -1;
            ht = (t == 5 || t == 6);
        }
        else
            g.lastLp = 0;
        g.holdThr = ht;
    }
    if (!valid(s_lp))
    {
        g.primed = false;
        g.holdThr = false;
        g.coldIdx = 0;
        g.coldPasses = 0;
        if (!g.own.empty())
        {
            try
            {
                track(now);
            }
            catch (const std::exception &ex)
            {
                err("track", ex.what());
            }
        }
        return;
    }
    const bool throwInput = (g.holdThr && (x0::key_down(VK_LBUTTON) || x0::key_down(VK_RBUTTON))) || x0::key_down('G');
    if (throwInput)
        g.hotUntil = std::max(g.hotUntil, now + thrHot);
    const bool hot = now < g.hotUntil || own_player_active() || throwInput;
    bool ranScan = false;
    if (hot && g.scanAt > now + 0.03)
        g.scanAt = now;
    if (!g.primed || now >= g.scanAt)
    {
        double idleInt = F_thridle.d();
        const bool fastTrig = F_pupmove.d() > 0 && F_pupanim.i() == 1 && F_pathr.i() == 1;
        if (fastTrig && idleInt < 3.5)
            idleInt = 3.5;
        if (!g.primed && !hot && idleInt > 0.1)
            idleInt = 0.1;
        g.scanAt = now + (hot ? 0.03 : idleInt);
        ranScan = hot; // the hot sweep already covers the grenade classes
        try
        {
            if (scan(s_lp, now, hot))
                x0::io_urgent("th");
        }
        catch (const std::exception &ex)
        {
            err("scan", ex.what());
        }
    }
    if (ranScan)
        g.npcScanAt = now + lg::kNpcScanInt;
    else if (now >= g.npcScanAt)
    {
        g.npcScanAt = now + lg::kNpcScanInt;
        try
        {
            if (scan_npc(s_lp, now))
                x0::io_urgent("th");
        }
        catch (const std::exception &ex)
        {
            err("scan_npc", ex.what());
        }
    }
    try
    {
        track(now);
    }
    catch (const std::exception &ex)
    {
        err("track", ex.what());
    }
}

std::string out_th()
{
    if (F_thr.i() != 1 || g.own.empty())
        return "";
    std::vector<lg::Ent> v;
    const double now = x0::now();
    for (auto &o : g.own)
    {
        if (!o.ready && o.e.st == 'f')
            continue;
        lg::Ent e = o.e;
        if (e.st != 'f' && o.endAt >= 0)
            e.age = std::max(0.0, now - o.endAt);
        if (lg::is_grenade(e.k) && e.st == 'x')
        {
            e.path = o.ns;
        }
        v.push_back(e);
    }
    return lg::tag_str(lg::wire_pick(v));
}

void kill(Ref &a)
{
    if (valid(a))
        x0::call0(a, L"K2_DestroyActor");
    a.reset();
}

void boom(const Ref &a, const lg::Ent &e)
{
    Ref ctx = valid(a) ? a : local_pawn();
    Vec3 L{e.x, e.y, e.z};
    x0::Rot R{};
    Ref ns = asset(e.path.find("NS_") != std::string::npos ? e.path : std::string(kNs));
    Ref nf = x0::find_path(L"/Script/Niagara.Default__NiagaraFunctionLibrary");
    const bool fxReady = valid(ctx) && valid(nf) && x0::asset_ready(ns) && x0::is_a(ns, L"NiagaraSystem");
    if (fxReady)
    {
        Call s(nf, L"SpawnSystemAtLocation");
        s.o(L"WorldContextObject", ctx).o(L"SystemTemplate", ns).v(L"Location", L).r(L"Rotation", R);
        s.v(L"Scale", Vec3{1, 1, 1})
            .b(L"bAutoDestroy", true)
            .b(L"bAutoActivate", true)
            .i(L"PoolingMethod", 0)
            .b(L"bPreCullCheck", true);
        s.run();
    }
    Ref ev = asset(kSfx);
    Ref ak = x0::find_path(L"/Script/AkAudio.Default__AkGameplayStatics");
    if (valid(ctx) && valid(ev) && valid(ak))
        Call(ak, L"PostEventAtLocation")
            .o(L"AkEvent", ev)
            .v(L"Location", L)
            .r(L"Orientation", R)
            .o(L"WorldContextObject", ctx)
            .run();
    g.fx++;
    x0::log(lg::fmt_line("throw.remote_boom seq=%d fx=%d sfx=%d x=%.0f y=%.0f z=%.0f", e.seq, fxReady ? 1 : 0,
                         valid(ev) ? 1 : 0, e.x, e.y, e.z));
}

void bolt_sfx(const char *path, const Vec3 &L, const Ref &a)
{
    Ref ctx = valid(a) ? a : local_pawn();
    if (!valid(ctx))
        return;
    Ref ev = asset(path);
    Ref ak = x0::find_path(L"/Script/AkAudio.Default__AkGameplayStatics");
    if (valid(ev) && valid(ak))
        Call(ak, L"PostEventAtLocation")
            .o(L"AkEvent", ev)
            .v(L"Location", L)
            .r(L"Orientation", x0::Rot{})
            .o(L"WorldContextObject", ctx)
            .run();
}

Ref spawn_copy(const lg::Ent &e, const Ref &mesh)
{
    if (!valid(mesh))
        return Ref{};
    pin(mesh);
    uint64_t p = s2x_spawn_actor(wide(lg::rx_actor_class(e.k)).c_str(), e.x, e.y, e.z, 0, 0, 0);
    Ref a = p ? Ref::addr(p) : Ref{};
    if (!valid(a))
        return Ref{};
    Ref c = pref(a, "StaticMeshComponent");
    bool setOk = false;
    if (valid(c))
    {
        Call(c, L"SetMobility").i(L"NewMobility", 2).run();
        Call(c, L"SetCollisionEnabled").i(L"NewType", 0).run();
        Call sm(c, L"SetStaticMesh");
        sm.o(L"NewMesh", mesh);
        setOk = sm.run() && sm.rb();
        Call(c, L"SetVisibility").b(L"bNewVisibility", true).b(L"bPropagateToChildren", true).run();
    }
    Call(a, L"SetActorHiddenInGame").b(L"bNewHidden", false).run();
    if (!setOk)
        x0::log(x0::LogLevel::Warn,
                lg::fmt_line("throw.spawn_copy ok=0 why=set_static_mesh_failed seq=%d comp=%d path=%s", e.seq,
                             valid(c) ? 1 : 0, lf_quote(e.path).c_str()));
    g.spawned++;
    return a;
}

void place(const Ref &a, const lg::RxCopy &c, double now)
{
    if (!valid(a))
        return;
    double x, y, z;
    double dt = now - c.rxAt;
    lg::fly(c.e, dt, 0.3, x, y, z);
    Call(a, L"K2_SetActorLocation").v(L"NewLocation", Vec3{x, y, z}).b(L"bSweep", false).b(L"bTeleport", true).run();
    if (c.e.st == 'f' && c.e.k == 'b')
    {
        double yaw = nola::math::rad_to_deg(std::atan2(c.e.vy, c.e.vx));
        double spin = std::fmod(std::max(0.0, now) * 720.0, 360.0);
        Call(a, L"K2_SetActorRotation")
            .r(L"NewRotation", x0::Rot{spin, yaw, spin * 0.5})
            .b(L"bTeleportPhysics", false)
            .run();
    }
}

enum class NpcRx
{
    spawn,
    fx,
    skip
};
// Receiver-side trace of a host-relayed NPC grenade: the cosmetic copy, the explosion FX, or why neither happened.
void npc_rx(NpcRx a, int view, const lg::Ent &e, const char *why = "")
{
    if (!lg::is_npc(e.k))
        return;
    int &logged = a == NpcRx::skip ? g.npcSkipLogged : g.npcRxLogged;
    (a == NpcRx::spawn ? g.npcSpawn : a == NpcRx::fx ? g.npcFx : g.npcSkip)++;
    if (++logged > 40)
        return;
    if (a == NpcRx::skip)
        x0::log(lg::fmt_line("throw.npc_rx act=skip why=%s seq=%d view=%d x=%.0f y=%.0f z=%.0f", why, e.seq, view, e.x,
                             e.y, e.z));
    else
        x0::log(lg::fmt_line("throw.npc_rx act=%s seq=%d view=%d x=%.0f y=%.0f z=%.0f",
                             a == NpcRx::spawn ? "spawn" : "fx", e.seq, view, e.x, e.y, e.z));
}

void fly_log(int view, const lg::Ent &e, double retryMs)
{
    if (retryMs > 0)
        x0::log(lg::fmt_line(
            "throw.remote_fly ok=1 seq=%d view=%d kind=%s x=%.0f y=%.0f z=%.0f vx=%.0f vy=%.0f vz=%.0f "
            "mesh=%s retry_ms=%.0f",
            e.seq, view, lg::kind_name(e.k), e.x, e.y, e.z, e.vx, e.vy, e.vz, lf_quote(e.path).c_str(), retryMs));
    else
        x0::log(lg::fmt_line(
            "throw.remote_fly ok=1 seq=%d view=%d kind=%s x=%.0f y=%.0f z=%.0f vx=%.0f vy=%.0f vz=%.0f mesh=%s", e.seq,
            view, lg::kind_name(e.k), e.x, e.y, e.z, e.vx, e.vy, e.vz, lf_quote(e.path).c_str()));
}

// The mesh asset can be absent on the first resolve after an idle gap (unloaded/GC'd) and only
// come back once the package streams in. Instead of dropping the throw, remember it and retry
// for a couple of seconds; the normal per-frame place() keeps it on the flight path once spawned.
void retry_spawns(int view, lg::RxView &V, std::map<int, Ref> &act, double now)
{
    auto pit = g.pend.find(view);
    if (pit == g.pend.end())
        return;
    auto &P = pit->second;
    for (auto it = P.begin(); it != P.end();)
    {
        const int s = it->first;
        auto cit = V.cm.find(s);
        auto ait = act.find(s);
        if (cit == V.cm.end() || (ait != act.end() && valid(ait->second)))
        {
            it = P.erase(it);
            continue;
        }
        const lg::RxCopy &c = cit->second;
        const lg::Ent &e = c.e;
        // A landed throw still gets its resting copy once the mesh arrives; an exploded one has nothing left to show.
        if (c.endAt >= 0 && e.st != 'r')
        {
            g.noMesh++;
            if (++g.missed <= 20)
                x0::log(x0::LogLevel::Warn,
                        lg::fmt_line("throw.remote_missed seq=%d view=%d kind=%s why=ended_before_mesh age_ms=%.0f",
                                     e.seq, view, lg::kind_name(e.k), it->second.age_ms(now)));
            npc_rx(NpcRx::skip, view, e, "ended_before_mesh");
            it = P.erase(it);
            continue;
        }
        if (!it->second.due(now))
        {
            ++it;
            continue;
        }
        Ref mesh = asset(e.path);
        Ref a = spawn_copy(e, mesh);
        if (valid(a))
        {
            act[s] = a;
            g.flown++;
            if (e.k == 'b' && e.st == 'f')
                bolt_sfx(kBoltThrow, Vec3{e.x, e.y, e.z}, a);
            fly_log(view, e, it->second.age_ms(now));
            npc_rx(NpcRx::spawn, view, e);
            it = P.erase(it);
            continue;
        }
        if (valid(mesh))
        {
            // The mesh is resident, so retrying cannot help: the actor spawn itself failed.
            if (++g.missed <= 20)
                x0::log(x0::LogLevel::Warn, lg::fmt_line("throw.remote_missed seq=%d view=%d kind=%s why=spawn_failed",
                                                         e.seq, view, lg::kind_name(e.k)));
            npc_rx(NpcRx::skip, view, e, "spawn_failed");
            it = P.erase(it);
            continue;
        }
        if (it->second.expired(now))
        {
            g.noMesh++;
            if (++g.missed <= 20)
                x0::log(x0::LogLevel::Warn,
                        lg::fmt_line("throw.remote_missed seq=%d view=%d kind=%s why=mesh_timeout tries=%d mesh=%s",
                                     e.seq, view, lg::kind_name(e.k), it->second.tries, lf_quote(e.path).c_str()));
            npc_rx(NpcRx::skip, view, e, "mesh_timeout");
            it = P.erase(it);
            continue;
        }
        it->second.next(now);
        ++it;
    }
    if (P.empty())
        g.pend.erase(pit);
}

void rx_view(int view, const std::vector<lg::Ent> &parsed, double now)
{
    auto &V = g.rx[view];
    auto &act = g.actors[view];
    // An NPC ending nobody saw the flight of (and too old for the fresh window) plays nothing; say so.
    std::vector<lg::Ent> unseenEnd;
    for (const lg::Ent &e : parsed)
        if (lg::is_npc(e.k) && e.st != 'f' && !V.cm.count(e.seq) && !V.done.count(e.seq))
            unseenEnd.push_back(e);
    lg::RxOut o = lg::rx_step(V, parsed, now, F_thrkeep.d(), F_threset.d(), F_thrfresh.d());
    for (const lg::Ent &e : unseenEnd)
        if (std::find(o.boom.begin(), o.boom.end(), e.seq) == o.boom.end() &&
            std::find(o.land.begin(), o.land.end(), e.seq) == o.land.end())
            npc_rx(NpcRx::skip, view, e, "late_end");
    for (int s : o.spawn)
    {
        const lg::Ent &e = V.cm[s].e;
        Ref mesh = asset(e.path);
        Ref a = spawn_copy(e, mesh);
        if (valid(a))
        {
            act[s] = a;
            g.flown++;
            if (e.k == 'b' && e.st == 'f')
                bolt_sfx(kBoltThrow, Vec3{e.x, e.y, e.z}, a);
            fly_log(view, e, 0);
            npc_rx(NpcRx::spawn, view, e);
            continue;
        }
        if (valid(mesh))
        {
            if (++g.missed <= 20)
                x0::log(x0::LogLevel::Warn,
                        lg::fmt_line("throw.remote_fly ok=0 seq=%d view=%d kind=%s why=spawn_failed", e.seq, view,
                                     lg::kind_name(e.k)));
            npc_rx(NpcRx::skip, view, e, "spawn_failed");
            continue;
        }
        if (!lg::path_ok(e.path) || e.path.empty())
        {
            g.noMesh++;
            x0::log(x0::LogLevel::Warn, lg::fmt_line("throw.remote_fly ok=0 seq=%d view=%d kind=%s why=path_unset",
                                                     e.seq, view, lg::kind_name(e.k)));
            npc_rx(NpcRx::skip, view, e, "path_unset");
            continue;
        }
        if (g.pend[view][s].arm(now) && ++g.waited <= 20)
            x0::log(lg::fmt_line("throw.remote_wait seq=%d view=%d kind=%s why=mesh_not_ready mesh=%s", e.seq, view,
                                 lg::kind_name(e.k), lf_quote(e.path).c_str()));
    }
    for (int s : o.boom)
    {
        Ref &a = act[s];
        place(a, V.cm[s], now);
        boom(a, V.cm[s].e);
        npc_rx(NpcRx::fx, view, V.cm[s].e);
        kill(a);
    }
    for (int s : o.land)
    {
        const lg::RxCopy &c = V.cm[s];
        place(act[s], c, now);
        if (c.e.k == 'b')
            bolt_sfx(kBoltHit, Vec3{c.e.x, c.e.y, c.e.z}, act[s]);
        x0::log(lg::fmt_line("throw.remote_land seq=%d view=%d kind=%s x=%.0f y=%.0f z=%.0f", s, view,
                             lg::kind_name(c.e.k), c.e.x, c.e.y, c.e.z));
    }
    for (int s : o.despawn)
    {
        auto it = act.find(s);
        if (it != act.end())
        {
            kill(it->second);
            act.erase(it);
        }
    }
    retry_spawns(view, V, act, now);
    for (auto &[s, c] : V.cm)
        if (c.endAt < 0)
            place(act[s], c, now);
}

void clear_view(int v)
{
    g.pend.erase(v);
    auto ait = g.actors.find(v);
    if (ait != g.actors.end())
    {
        for (auto &[s, a] : ait->second)
            kill(a);
        g.actors.erase(ait);
    }
    g.rx.erase(v);
}

void clear_all()
{
    for (auto &[v, act] : g.actors)
        for (auto &[s, a] : act)
            kill(a);
    g.actors.clear();
    g.rx.clear();
    g.rxc.clear();
    g.pend.clear();
}

void tick_rx()
{
    if (F_thr.i() != 1)
    {
        if (!g.actors.empty() || !g.rx.empty() || !g.rxc.empty() || !g.pend.empty())
            clear_all();
        return;
    }
    double now = x0::now();
    int nv = std::clamp(x0::views(), 1, (int)x0::kMaxClients);
    for (auto it = g.actors.begin(); it != g.actors.end();)
    {
        if (it->first >= nv)
        {
            for (auto &[s, a] : it->second)
                kill(a);
            it = g.actors.erase(it);
        }
        else
            ++it;
    }
    for (auto it = g.rx.begin(); it != g.rx.end();)
    {
        if (it->first >= nv)
            it = g.rx.erase(it);
        else
            ++it;
    }
    for (auto it = g.rxc.begin(); it != g.rxc.end();)
    {
        if (it->first >= nv)
            it = g.rxc.erase(it);
        else
            ++it;
    }
    for (auto it = g.pend.begin(); it != g.pend.end();)
    {
        if (it->first >= nv)
            it = g.pend.erase(it);
        else
            ++it;
    }
    for (int v = 0; v < nv; ++v)
    {
        RxCache &C = g.rxc[v];
        const int sess = x0::peer(v).sessions;
        const uint64_t rseq = x0::remote(v).seq;
        if (C.sess != sess)
        {
            const int prevSess = C.sess;
            C.sess = sess;
            C.lastSeq = ~0ULL;
            C.raw.clear();
            C.ents.clear();
            clear_view(v);
            if (prevSess >= 0)
                ++g.rxSess;
        }
        if (rseq == C.lastSeq && C.ents.empty())
        {
            auto vit = g.rx.find(v);
            const bool idleView =
                (vit == g.rx.end()) || (vit->second.cm.empty() && vit->second.done.empty() && vit->second.maxSeq == 0);
            if (idleView)
            {
                ++g.rxHits;
                continue;
            }
        }
        if (rseq != C.lastSeq)
        {
            C.lastSeq = rseq;
            std::string part;
            bool got = x0::rpart("TH", part, v);
            if (!got)
                part.clear();
            if (part != C.raw)
            {
                C.raw = std::move(part);
                C.ents = lg::parse(C.raw);
                ++g.rxParses;
                if (C.ents.size() > g.rxMaxEnts)
                    g.rxMaxEnts = C.ents.size();
                if (C.raw.size() > g.rxMaxB)
                    g.rxMaxB = C.raw.size();
            }
            else
                ++g.rxHits;
        }
        else
            ++g.rxHits;
        if (C.ents.empty())
        {
            auto vit = g.rx.find(v);
            const bool idleView =
                (vit == g.rx.end()) || (vit->second.cm.empty() && vit->second.done.empty() && vit->second.maxSeq == 0);
            if (idleView)
                continue;
        }
        try
        {
            rx_view(v, C.ents, now);
        }
        catch (const std::exception &ex)
        {
            err("rx", ex.what());
        }
    }
    if (nola::diag::enabled() && now - g.diagAt >= 60.0 && (g.rxParses || g.rxSess || g.rxHits))
    {
        g.diagAt = now;
        x0::log(
            x0::LogLevel::Debug,
            lg::fmt_line("throw.diag act=rx_stat views=%d hits=%llu parses=%llu sess=%llu max_entries=%zu max_b=%zu",
                         nv, g.rxHits, g.rxParses, g.rxSess, g.rxMaxEnts, g.rxMaxB));
        g.rxHits = g.rxParses = g.rxSess = 0;
        g.rxMaxEnts = g.rxMaxB = 0;
    }
    if (now - g.logAt >= 10)
    {
        if (g.sent + g.flown + g.err + g.npcTx + g.npcSpawn + g.npcFx + g.npcSkip > 0)
            x0::log(lg::fmt_line("throw.stat10 sent=%d flown=%d spawned=%d fx=%d no_mesh=%d err=%d scans=%d "
                                 "waited=%d missed=%d npc_tx=%d npc_spawn=%d npc_fx=%d npc_skip=%d scan_avg_ms=%.2f "
                                 "scan_max_ms=%.2f",
                                 g.sent, g.flown, g.spawned, g.fx, g.noMesh, g.err, g.scans, g.waited, g.missed,
                                 g.npcTx, g.npcSpawn, g.npcFx, g.npcSkip, g.scans ? g.scanMs / g.scans : 0.0,
                                 g.scanMax));
        g.sent = g.flown = g.spawned = g.fx = g.noMesh = g.err = g.scans = 0;
        g.waited = g.missed = 0;
        g.npcTx = g.npcSpawn = g.npcFx = g.npcSkip = 0;
        g.scanMs = g.scanMax = 0;
        g.logAt = now;
    }
}

void shutdown()
{
    pins_clear();
    g.pend.clear();
    g.waited = g.missed = 0;
}
} // namespace

} // namespace s2m_throw

namespace
{
void throw_init()
{
    constexpr x0::Mod M = x0::Mod::bodies;
    x0::own_tag(M, "TH", [] { return s2m_throw::out_th(); });
    x0::every(M, "throwTx", x0::Rate::frame, [] { s2m_throw::tick_tx(); });
    x0::every(M, "throwRx", x0::Rate::frame, [] { s2m_throw::tick_rx(); });
    x0::hot::on_shutdown([] { s2m_throw::shutdown(); });
}
::x0::ModReg g_throw_reg(::x0::Mod::bodies, "throw", &throw_init);
} // namespace
