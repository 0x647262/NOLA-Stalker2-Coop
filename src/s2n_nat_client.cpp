// Client side: #NB decode, copy and corpse spawn/adoption/drive, the per-actor
// park/twin/grave churn handling, and the s2nat public API.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include "nola_seh.h"
#include "s2n_dead_logic.h"
#include "s2n_destroy_logic.h"
#include "s2n_probe_logic.h"
#include "s2n_nat_internal.h"
#include "s2n_rel_core.h"
#include "s2m_digest_logic.h"
#include "s2n_nat.h"
#include "s2n_wpn_logic.h"
#include "s2x_extern.h"
#include <random>

extern "C" bool s2n_nat_false_lock()
{
    return false;
}
#pragma comment(linker, "/alternatename:s2m_lock_in_vendor=s2n_nat_false_lock")
#pragma comment(linker, "/alternatename:s2m_lock_vend_trade_open=s2n_nat_false_lock")

extern "C" bool s2n_nat_false_corpse(uint64_t)
{
    return false;
}
extern "C" void s2n_nat_nop_corpse(uint64_t)
{
}
#pragma comment(linker, "/alternatename:s2m_items_corpse_busy=s2n_nat_false_corpse")
#pragma comment(linker, "/alternatename:s2m_items_corpse_remade=s2n_nat_nop_corpse")

namespace s2nat_impl
{
long g_killGun = 0, g_killFall = 0;
int g_noImpulseN = 0;
int g_talkMarkN = 0;
int g_zSyncN = 0, g_zKillN = 0, g_zClrN = 0;
thread_local int t_killBypass = 0;
thread_local uintptr_t t_killEnt = 0;
struct KillBypass
{
    uintptr_t prev;
    explicit KillBypass(uintptr_t e) : prev(t_killEnt)
    {
        ++t_killBypass;
        t_killEnt = e;
    }
    ~KillBypass()
    {
        --t_killBypass;
        t_killEnt = prev;
    }
};
auto kill_ent_seh(UObject *a) -> uintptr_t
{
    __try
    {
        return *reinterpret_cast<uintptr_t *>(reinterpret_cast<uint8_t *>(a) + 0x650);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
auto is_zombie_seh(UObject *a) -> bool
{
    if (!a)
        return false;
    __try
    {
        auto *ent = *reinterpret_cast<uint8_t **>(reinterpret_cast<uint8_t *>(a) + 0x650);
        if (reinterpret_cast<uintptr_t>(ent) < 0x10000)
            return false;
        return (ent[0x81] & 0x80u) != 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto set_zombie_seh(UObject *a, bool on) -> bool
{
    if (!a)
        return false;
    __try
    {
        auto *ent = *reinterpret_cast<uint8_t **>(reinterpret_cast<uint8_t *>(a) + 0x650);
        if (reinterpret_cast<uintptr_t>(ent) < 0x10000)
            return false;
        uint8_t prev = ent[0x81];
        uint8_t next = on ? (uint8_t)(prev | 0x80u) : (uint8_t)(prev & ~0x80u);
        if (next == prev)
            return false;
        ent[0x81] = next;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto kill_gun(UObject *a, bool forceZombie = false, bool allowFake = false, bool silentNoImpulse = false) -> bool
{
    if (!C.natdeathfx || !a)
        return false;
    float hp = c_float(a, STR("GetHP"), 0.f);
    Call c(a, STR("ReceiveDamageStruct"));
    uint8_t *d = c.at(STR("BriefDamageData"), 0);
    if (!d)
        return false;
    const bool zombie = !allowFake && (forceZombie || is_zombie_seh(a));
    *reinterpret_cast<float *>(d) = std::max(hp, 1.f) * 2.f + 50.f;
    *reinterpret_cast<uint32_t *>(d + 0x14) = 0xFFFFFFFEu;
    d[0x20] = 6;
    d[0x21] = (zombie || silentNoImpulse) ? 46 : 2;
    uintptr_t ke = kill_ent_seh(a);
    if (!ke)
        return false;
    KillBypass kb(ke);
    bool ok = c.run();
    if (ok && zombie)
    {
        ++g_zKillN;
        if (C.natlog && (g_zKillN <= 30 || g_zKillN % 50 == 0))
            logl("npc.zombie_kill act=stealth_kill src=46 actor=" + lf_q(w2u(a->GetName())) +
                 " alive_after=" + std::to_string(alive_of(a) ? 1 : 0) + " n=" + std::to_string(g_zKillN));
    }
    return ok;
}
auto kill_copy(WRef &r, UObject *a, int32_t uid, bool retry = false, bool forceZombie = false,
               bool silentNoImpulse = false, bool mutantHint = false) -> bool
{
    const bool zombie = forceZombie || is_zombie_seh(a);
    if (a && !silentNoImpulse)
    {
        double vx = 0, vy = 0, vz = 0;
        static FastFn ffVelKill;
        ffVelKill.call_vec(a, STR("GetVelocity"), vx, vy, vz);
        const double spd = std::hypot(vx, vy);
        if (s2nat::kill_needs_no_impulse(mutantHint, spd))
        {
            const bool damped = stop_death_velocity(a);
            silentNoImpulse = true;
            if (C.natlog && g_noImpulseN < 40)
            {
                ++g_noImpulseN;
                char nb[220];
                snprintf(nb, sizeof nb, "npc.kill_noimpulse uid=%d mut=%d speed_cm=%.0f damped=%d", (int)uid,
                         mutantHint ? 1 : 0, spd, damped ? 1 : 0);
                logl(nb);
            }
        }
    }
    bool shot = !retry && kill_gun(a, zombie, false, silentNoImpulse);
    char kb[160];
    if (shot)
    {
        ++g_killGun;
        snprintf(kb, sizeof kb, "npc.deathfx_kill uid=%u via=%s alive_after=%d hp_after=%.1f%s", (unsigned)uid,
                 (zombie || silentNoImpulse) ? "gun_stealthkill" : "gun", alive_of(a) ? 1 : 0,
                 c_float(a, STR("GetHP"), -1.f), ST().c_str());
        logl(kb);
        return true;
    }
    if (retry)
        ++g_killFall;
    if (set_zombie_seh(a, false))
    {
        ++g_zClrN;
        if (C.natlog && (g_zClrN <= 30 || g_zClrN % 50 == 0))
            logl("npc.zombie_clear uid=" + std::to_string(uid) + " n=" + std::to_string(g_zClrN));
    }
    cc_uid(r, STR("CustomConsoleManagerDC"), STR("XKillNpcByUID"), STR("NpcUID"), uid);
    snprintf(kb, sizeof kb, "npc.deathfx_kill uid=%u via=fallback alive_after=%d%s", (unsigned)uid, alive_of(a) ? 1 : 0,
             ST().c_str());
    logl(kb);
    return false;
}
auto set_relation(int32_t a, int32_t b, int rel) -> bool
{
    UObject *m = single(g_ai2, STR("CustomConsoleManagerAI2"));
    if (!m || !a || !b)
        return false;
    Call c(m, STR("XSetRelation"));
    c.i(STR("FirstUID"), a).i(STR("SecondUID"), b).i(STR("Relation"), rel);
    return c.run();
}
auto unkillable(int32_t uid, bool on) -> bool
{
    UObject *m = single(g_build, STR("CustomConsoleManagerBuild"));
    if (!m || !uid)
        return false;
    Call c(m, STR("XSetEntityUnkillableByUID"));
    c.i(STR("EntityUID"), uid).bl(STR("bGodModeState"), on);
    return c.run();
}
auto state_tag(int32_t uid, int64_t tag, bool on) -> bool
{
    UObject *m = single(g_op, STR("CustomConsoleManagerOP"));
    if (!m || !uid)
        return false;
    Call c(m, STR("XNpcSetStateTag"));
    c.i(STR("NpcUID"), uid).i(STR("StateTag"), tag).bl(STR("bEnabled"), on);
    return c.run();
}
auto look_at(int32_t uid, double x, double y, double z) -> bool
{
    UObject *m = single(g_vp, STR("CustomConsoleManagerVP"));
    if (!m || !uid)
        return false;
    Call c(m, STR("XNpcLookAt"));
    c.i(STR("NpcUID"), uid).fl(STR("X"), (float)x).fl(STR("Y"), (float)y).fl(STR("Z"), (float)z);
    return c.run();
}
auto spawn_sid(const std::wstring &sid, double x, double y, double z, double yaw) -> bool
{
    UObject *m = single(g_rk, STR("CustomConsoleManagerRK"));
    if (!m)
        return false;
    Call c(m, STR("XSpawnObjBySID"));
    c.str(STR("PrototypeSID"), sid)
        .i(STR("Rank"), 1)
        .bl(STR("bDestroyOnOffline"), false)
        .fl(STR("Px"), (float)x)
        .fl(STR("Py"), (float)y)
        .fl(STR("Pz"), (float)z)
        .fl(STR("Pitch"), 0.f)
        .fl(STR("Yaw"), (float)yaw)
        .fl(STR("Roll"), 0.f);
    return c.run();
}
auto teleport(UObject *a, double x, double y, double z, double yaw) -> bool
{
    Call c(a, STR("K2_TeleportTo"));
    c.vec(STR("DestLocation"), x, y, z).vec(STR("DestRotation"), 0, yaw, 0);
    return c.run() && c.rb();
}
struct WpnHide
{
    WRef act;
    WRef root;
    double sc[3] = {1, 1, 1};
    bool have = false;
};
std::unordered_map<uintptr_t, WpnHide> g_wpnHide;
int g_wpnHideN = 0, g_wpnShowN = 0, g_wpnHideLog = 0;
int g_wpnWinHide = 0, g_wpnWinShow = 0, g_wpnWinN = 0, g_wpnWinSweeps = 0;
double g_wpnWinUs = 0, g_wpnWinUsMax = 0;
auto prop_vec(UObject *o, const wchar_t *n, double &x, double &y, double &z) -> bool
{
    if (!o)
        return false;
    FProperty *p = class_prop(o, n).prop;
    if (!p || p->GetSize() != 24)
        return false;
    auto *q = reinterpret_cast<double *>(reinterpret_cast<uint8_t *>(o) + p->GetOffset_Internal());
    x = q[0];
    y = q[1];
    z = q[2];
    return true;
}
auto set_scale(UObject *c, double x, double y, double z) -> bool
{
    Call f(c, STR("SetRelativeScale3D"));
    f.vec(STR("NewScale3D"), x, y, z);
    return f.run();
}
auto wpn_restore(WpnHide &wh, UObject *w) -> bool
{
    bool mine = wh.root.get() == w && (wh.sc[0] != 0 || wh.sc[1] != 0 || wh.sc[2] != 0);
    return wh.have && mine ? set_scale(w, wh.sc[0], wh.sc[1], wh.sc[2]) : set_scale(w, 1, 1, 1);
}
auto wpn_zero(UObject *w) -> bool
{
    double x = 0, y = 0, z = 0;
    return prop_vec(w, STR("RelativeScale3D"), x, y, z) && x == 0 && y == 0 && z == 0;
}
auto wpn_unhide(UObject *a) -> void
{
    auto it = g_wpnHide.find(reinterpret_cast<uintptr_t>(a));
    if (it == g_wpnHide.end())
        return;
    if (UObject *w = it->second.root.get())
    {
        wpn_restore(it->second, w);
        ++g_wpnShowN;
        ++g_wpnWinShow;
    }
    g_wpnHide.erase(it);
}
auto wpn_hide_w(UObject *a, UObject *w) -> bool
{
    bool zero = wpn_zero(w);
    WpnHide &wh = g_wpnHide[reinterpret_cast<uintptr_t>(a)];
    if (wh.root.get() == w && zero)
        return false;
    if (wh.root.get() != w)
    {
        if (UObject *old = wh.root.get(); old && wh.have)
            set_scale(old, wh.sc[0], wh.sc[1], wh.sc[2]);
        wh.act.set(a);
        wh.have = prop_vec(w, STR("RelativeScale3D"), wh.sc[0], wh.sc[1], wh.sc[2]);
        wh.root.set(w);
    }
    bool ok = set_scale(w, 0, 0, 0);
    ++g_wpnHideN;
    ++g_wpnWinHide;
    if (g_wpnHideLog < 40)
    {
        ++g_wpnHideLog;
        logl("wpn.hide ok=" + std::to_string(ok ? 1 : 0) + " n=" + std::to_string(g_wpnHideN));
    }
    return ok;
}
auto wpn_show_w(UObject *a, UObject *w) -> bool
{
    auto it = g_wpnHide.find(reinterpret_cast<uintptr_t>(a));
    bool had = it != g_wpnHide.end();
    if (!had && !wpn_zero(w))
        return false;
    bool ok = false;
    if (had)
    {
        auto &wh = it->second;
        if (UObject *old = wh.root.get(); old && old != w && wh.have && wpn_zero(old))
            set_scale(old, wh.sc[0], wh.sc[1], wh.sc[2]);
        if (wpn_zero(w))
            ok = wpn_restore(wh, w);
        g_wpnHide.erase(it);
    }
    else
        ok = set_scale(w, 1, 1, 1);
    if (ok)
    {
        ++g_wpnShowN;
        ++g_wpnWinShow;
    }
    return ok;
}
auto wpn_hide(UObject *a) -> void
{
    if (UObject *w = c_obj(a, STR("GetWeaponInHandsMeshComponent")))
        wpn_hide_w(a, w);
}
auto wpn_sync(UObject *a, bool hidden) -> void
{
    if (!a)
        return;
    if (hidden && C.natwpnhid)
        wpn_hide(a);
    else
        wpn_unhide(a);
}
auto wpn_tick(double now, const std::unordered_set<UObject *> *fast = nullptr) -> void
{
    static double at = 0;
    if (!C.natwpnhid)
    {
        for (auto &kv : g_wpnHide)
            if (UObject *w = kv.second.root.get())
                wpn_restore(kv.second, w);
        g_wpnHide.clear();
        return;
    }
    if (now - at < 1.0)
        return;
    at = now;
    auto t0 = Clock::now();
    int n = 0;
    auto scan_one = [&](UObject *a) {
        if (!a || local_garbage(a))
            return;
        bool hid = prop_bool(a, STR("bHidden"), false);
        if (!hid && !g_wpnHide.count(reinterpret_cast<uintptr_t>(a)))
            return;
        UObject *w = c_obj(a, STR("GetWeaponInHandsMeshComponent"));
        if (!w)
            return;
        ++n;
        if (hid)
            wpn_hide_w(a, w);
        else
            wpn_show_w(a, w);
    };
    if (fast)
    {
        for (UObject *a : *fast)
            scan_one(a);
    }
    else
    {
        std::vector<UObject *> all;
        cls_all(all);
        for (UObject *a : all)
            scan_one(a);
    }
    for (auto it = g_wpnHide.begin(); it != g_wpnHide.end();)
    {
        WpnHide &wh = it->second;
        UObject *a = wh.act.get();
        UObject *w = wh.root.get();
        if (!a || !w)
        {
            it = g_wpnHide.erase(it);
            continue;
        }
        if (!prop_bool(a, STR("bHidden"), false))
        {
            wpn_restore(wh, w);
            ++g_wpnShowN;
            ++g_wpnWinShow;
            it = g_wpnHide.erase(it);
            continue;
        }
        ++it;
    }
    double us = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
    g_wpnWinUs += us;
    g_wpnWinUsMax = std::max(g_wpnWinUsMax, us);
    g_wpnWinN = n;
    ++g_wpnWinSweeps;
}
auto comps_of(UObject *a, const wchar_t *clsPath, std::vector<UObject *> &out) -> void
{
    if (!a || !clsPath || !*clsPath)
        return;
    static nola::WStrMap<WRef> clsCache;
    auto it = clsCache.find(std::wstring_view(clsPath));
    if (it == clsCache.end())
        it = clsCache.emplace(std::wstring(clsPath), WRef{}).first;
    auto &cr = it->second;
    UObject *cls = cr.get();
    if (!cls)
    {
        cls = UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr, clsPath);
        cr.set(cls);
    }
    if (!cls)
        return;
    if (!x0::class_is_a(x0::Ref::of(cls), L"ActorComponent"))
        return;
    Call c(a, STR("K2_GetComponentsByClass"));
    c.ob(STR("ComponentClass"), cls);
    if (c.run())
        c.rarr(out);
}
int g_akMuteN = 0, g_akUnmuteN = 0, g_paRestN = 0, g_silentCorpseN = 0, g_deadAudioN = 0;
// Stops the engine audio components of a dead mutant copy. Stop only: it can
// be played again, so a revived or re-adopted body is not left silent.
auto stop_dead_audio(UObject *a) -> int
{
    if (!a)
        return 0;
    std::vector<UObject *> l;
    comps_of(a, STR("/Script/Engine.AudioComponent"), l);
    int n = 0;
    for (UObject *ac : l)
    {
        if (!ac)
            continue;
        Call s(ac, STR("Stop"));
        s.run();
        ++n;
    }
    if (n > 0)
    {
        const int tot = ++g_deadAudioN;
        if (C.natlog && (tot <= 20 || tot % 100 == 0))
            logl("npc.dead_audio actor=" + lf_q(w2u(a->GetName())) + " comps=" + std::to_string(n) +
                 " n=" + std::to_string(tot));
    }
    return n;
}
auto mute_ak(UObject *a, bool on) -> int
{
    if (!a)
        return 0;
    std::vector<UObject *> l;
    comps_of(a, STR("/Script/AkAudio.AkComponent"), l);
    int n = 0;
    for (UObject *ak : l)
    {
        if (!ak)
            continue;
        if (on)
        {
            Call v(ak, STR("SetOutputBusVolume"));
            v.fl(STR("BusVolume"), 0.0f);
            v.run();
            Call s(ak, STR("Stop"));
            s.run();
            Call d(ak, STR("Deactivate"));
            d.run();
            Call ac(ak, STR("SetActive"));
            ac.bl(STR("bNewActive"), false).bl(STR("bReset"), false);
            ac.run();
            Call tk(ak, STR("SetComponentTickEnabled"));
            tk.bl(STR("bEnabled"), false);
            tk.run();
        }
        else
        {
            Call tk(ak, STR("SetComponentTickEnabled"));
            tk.bl(STR("bEnabled"), true);
            tk.run();
            Call ac(ak, STR("SetActive"));
            ac.bl(STR("bNewActive"), true).bl(STR("bReset"), false);
            ac.run();
            Call v(ak, STR("SetOutputBusVolume"));
            v.fl(STR("BusVolume"), 1.0f);
            v.run();
        }
        ++n;
    }
    if (n > 0)
    {
        int tot = on ? ++g_akMuteN : ++g_akUnmuteN;
        if (C.natlog && (tot <= 20 || tot % 100 == 0))
        {
            char b[220];
            snprintf(b, sizeof b, "npc.mute_ak actor=%s on=%d comps=%d n=%d", lf_q(w2u(a->GetName())).c_str(),
                     on ? 1 : 0, n, tot);
            logl(b);
        }
    }
    return n;
}
auto set_pause_anims(UObject *a, bool pause) -> void
{
    if (!a)
        return;
    UObject *m = prop_obj(a, STR("Mesh"));
    if (!m)
        return;
    if (prop_bool(m, STR("bPauseAnims"), false) == pause)
        return;
    if (prop_set_bool(m, STR("bPauseAnims"), pause))
    {
        ++g_paRestN;
        if (C.natlog && (g_paRestN <= 20 || g_paRestN % 100 == 0))
        {
            char b[220];
            snprintf(b, sizeof b, "npc.pause_anims actor=%s pause=%d n=%d", lf_q(w2u(a->GetName())).c_str(),
                     pause ? 1 : 0, g_paRestN);
            logl(b);
        }
    }
}
auto set_hidden(UObject *a, bool h, bool unmute) -> void
{
    c_set_bool(a, STR("SetActorHiddenInGame"), STR("bNewHidden"), h);
    c_set_bool(a, STR("SetActorEnableCollision"), STR("bNewActorEnableCollision"), !h);
    wpn_sync(a, h);
    if (h)
        mute_ak(a, true);
    else if (unmute && alive_of(a))
        mute_ak(a, false);
}
std::unordered_set<uintptr_t> g_clown;
std::unordered_map<const void *, bool> g_stockOwnedCache;
auto stock_owned(UObject *c) -> bool
{
    UClass *k = c ? c->GetClassPrivate() : nullptr;
    if (!k)
        return false;
    auto it = g_stockOwnedCache.find(k);
    if (it != g_stockOwnedCache.end())
        return it->second;
    bool r = s2inter::stockOwned([&](const char *want) {
        for (UStruct *s = k; s; s = s->GetSuperStruct())
            if (w2u(s->GetName()) == want)
                return true;
        return false;
    });
    g_stockOwnedCache[k] = r;
    return r;
}
auto interaction_toggle(UObject *a, bool on) -> int
{
    if (!a)
        return 0;
    std::vector<UObject *> l;
    comps_of(a, STR("/Script/Stalker2.InteractionComponent"), l);
    if (l.empty())
        if (UObject *n = prop_obj(a, STR("NPCComponent")))
            l.push_back(n);
    int n = 0;
    for (UObject *c : l)
        if (c && s2inter::flip(stock_owned(c), true, prop_bool(c, STR("bIsInteractionActive"), !on), on))
        {
            if (c_set_bool(c, STR("SetInteractionActive"), STR("bActive"), on))
                ++n;
        }
    return n;
}
auto interaction_off(UObject *a) -> int
{
    return interaction_toggle(a, false);
}
auto interaction_on(UObject *a) -> int
{
    return interaction_toggle(a, true);
}
auto has_active_interaction(UObject *a) -> bool
{
    if (!a)
        return false;
    std::vector<UObject *> l;
    comps_of(a, STR("/Script/Stalker2.DeadBody"), l);
    for (UObject *c : l)
        if (c && prop_bool(c, STR("bIsInteractionActive"), false))
            return true;
    return false;
}
// Ambient stalkers expose Talk/Trade only while their interaction component is
// active. That state lives only on the host actor, so the client has to be told.
auto interaction_live(UObject *a) -> bool
{
    if (!a)
        return false;
    std::vector<UObject *> l;
    comps_of(a, STR("/Script/Stalker2.InteractionComponent"), l);
    for (UObject *c : l)
        if (c && prop_bool(c, STR("bIsInteractionActive"), false))
            return true;
    return false;
}
auto shooter_off(UObject *a) -> int
{
    static WRef cls;
    UObject *sc = cls.get();
    if (!sc)
    {
        sc = UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr,
                                                         STR("/Script/Stalker2.ShootingWeaponComponent"));
        cls.set(sc);
    }
    if (!sc)
        return -1;
    std::vector<UObject *> hosts{a};
    if (UObject *w = c_obj(a, STR("GetWeaponInHandsMeshComponent")))
        if (UObject *ow = c_obj(w, STR("GetOwner")); ow && ow != a)
            hosts.push_back(ow);
    int n = 0;
    for (UObject *h : hosts)
    {
        Call c(h, STR("GetComponentByClass"));
        c.ob(STR("ComponentClass"), sc);
        if (!c.run())
            continue;
        if (UObject *comp = c.ro())
        {
            c_set_bool(comp, STR("SetComponentTickEnabled"), STR("bEnabled"), false);
            Call d(comp, STR("Deactivate"));
            d.run();
            ++n;
        }
    }
    return n;
}
auto ai_on(UObject *a) -> void
{
    if (UObject *t = prop_obj(a, STR("AITickComponent")))
    {
        c_set_bool(t, STR("SetComponentTickEnabled"), STR("bEnabled"), true);
        c_set_bool(t, STR("Activate"), STR("bReset"), true);
    }
    c_set_bool(a, STR("TogglePathFollowingComponent"), STR("bEnable"), true);
}
auto capsule_radius(UObject *a) -> double
{
    UObject *cap = prop_obj(a, STR("CapsuleComponent"));
    double r = cap ? c_float(cap, STR("GetScaledCapsuleRadius"), 38.f) : 38.0;
    return (r >= 15.0 && r <= 100.0) ? r : 38.0;
}
auto half_height(UObject *a) -> double
{
    UObject *cap = prop_obj(a, STR("CapsuleComponent"));
    double h = cap ? c_float(cap, STR("GetScaledCapsuleHalfHeight"), 88.f) : 88.0;
    return (h > 10 && h < 300) ? h : 88.0;
}
auto half_height_try(UObject *a, double &out) -> bool
{
    UObject *cap = prop_obj(a, STR("CapsuleComponent"));
    if (!cap)
        return false;
    double h = c_float(cap, STR("GetScaledCapsuleHalfHeight"), -1.f);
    if (h > 10.0 && h < 250.0)
    {
        out = h;
        return true;
    }
    return false;
}
// `wide` also traces the physics-body, vehicle and destructible channels: a hit there under the feet means the
// NPC stands on a prop the floor probe (static and dynamic world only) cannot see.
auto floor_trace_z(UObject *worldCtx, UObject *ignoreActor, double x, double y, double zg, double &outZ,
                   double below = 65.0, bool wide = false) -> bool
{
    if (!worldCtx)
        return false;
    x0::Ref ksl = x0::find_path(L"/Script/Engine.Default__KismetSystemLibrary");
    x0::Ref ctx = x0::Ref::of(worldCtx);
    if (!ksl.valid() || !ctx.valid())
        return false;
    void *skip[1] = {ignoreActor};
    struct Arr
    {
        void *d;
        int32_t n, m;
    } ign{ignoreActor ? skip : nullptr, ignoreActor ? 1 : 0, ignoreActor ? 1 : 0};
    // WorldStatic (ObjectTypeQuery1) and WorldDynamic (ObjectTypeQuery2) only:
    // a visibility trace also hits the pawn's own attached weapons, nearby
    // NPCs and railings, and those hits sit above the feet and lifted the
    // copy into the air. The array is the reflected
    // TArray<TEnumAsByte<EObjectTypeQuery>> (16 bytes: data, num, max).
    // ObjectTypeQuery1 (WorldStatic) is 0-indexed 0, ObjectTypeQuery2
    // (WorldDynamic) is 1; Pawn is 2 and must not be traced.
    uint8_t types[5] = {0, 1, 3, 4, 5};
    const int32_t nTypes = wide ? 5 : 2;
    struct ObjArr
    {
        void *d;
        int32_t n, m;
    } ots{types, nTypes, nTypes};
    x0::Call c(ksl, L"LineTraceSingleForObjects");
    c.o(L"WorldContextObject", ctx)
        .v(L"Start", x0::Vec3{x, y, zg + 25.0})
        .v(L"End", x0::Vec3{x, y, zg - below})
        .raw(L"ObjectTypes", &ots, static_cast<int>(sizeof ots))
        .b(L"bTraceComplex", false)
        .raw(L"ActorsToIgnore", &ign, static_cast<int>(sizeof ign))
        .i(L"DrawDebugType", 0)
        .b(L"bIgnoreSelf", true)
        .f(L"DrawTime", 0.0f);
    if (!c.run() || !c.rb())
        return false;
    x0::Vec3 ip;
    if (!c.rv(ip, L"OutHit.ImpactPoint"))
        return false;
    outZ = ip.z;
    return true;
}
uint32_t g_nextActorGen = 1;
CliSt K;
// A local_pawn_changed wipe discards the NPC rows while the bin decoder still holds the old pawn's state. The first
// valid pawn after it hands the caller a one-shot request (take_dirty_on_pawn) to mark the decoder dirty; a null pawn
// never does.
bool g_dirtyOnPawn = false;
bool g_markNpcDirty = false;

std::unordered_set<std::wstring> g_badSid;
bool g_copyOkLogged = false;
// Set once the dialog-enabled copy prototype fails to spawn: the content pak
// predates it, so every later ambient talker uses the plain copy instead.
bool g_talkSidBad = false;

auto dm_key(const Ent &e) -> ActorKey
{
    uint32_t u = (uint32_t)(e.h.uid ? e.h.uid : e.lastUid);
    return ActorKey{u, e.actorGen, K.maskGen};
}

auto dm_note(const Ent &e, const char *action, double now) -> void
{
    static int64_t at = 0;
    static int n = 0;
    int64_t t = (int64_t)now;
    if (t - at > 10)
    {
        at = t;
        n = 0;
    }
    if (n++ >= 20)
        return;
    char b[220];
    snprintf(b, sizeof b, "npc.deadmask act=%s mask_gen=%llu actor_gen=%u uid=%d last_uid=%d age_s=%.1f", action,
             (unsigned long long)K.maskGen, e.actorGen, e.h.uid, e.lastUid, now - (e.killAt > 0 ? e.killAt : now));
    logl(b);
}

enum
{
    T_PARSE,
    T_IDX,
    T_LOOP,
    T_LOOK,
    T_DRV,
    T_FACE,
    T_FORCE,
    T_CMB,
    T_MONT,
    T_STAT,
    T_N
};
struct SecT
{
    double sum = 0, max = 0;
};
SecT g_sec[T_N];
auto sec_add(int i, Clock::time_point &t) -> void
{
    auto n = Clock::now();
    double us = std::chrono::duration<double, std::micro>(n - t).count();
    g_sec[i].sum += us;
    if (us > g_sec[i].max)
        g_sec[i].max = us;
    t = n;
}
auto body_ai(Ent &e, UObject *a, double now) -> UObject *
{
    UObject *ai = e.aiB.get();
    if (ai && now - e.abAt < 1.0)
        return ai;
    ai = anim_of(obj_at(a, STR("Mesh")));
    e.aiB.set(ai);
    e.abAt = now;
    return ai;
}
auto weap_ai(Ent &e, UObject *a, double now) -> UObject *
{
    if (now - e.awAt < 0.5)
        return e.aiW.get();
    e.awAt = now;
    UObject *ai = anim_of(c_obj(a, STR("GetWeaponInHandsMeshComponent")));
    e.aiW.set(ai);
    return ai;
}
auto mont_stop_all(UObject *ai, const UObject *const *keep, int nk, float blend) -> int
{
    UObject *act[8];
    int na = mont_active(ai, act, 8), n = 0;
    for (int i = 0; i < na; ++i)
    {
        bool k = false;
        for (int j = 0; j < nk; ++j)
            if (act[i] == keep[j])
                k = true;
        if (!k && mont_stop(ai, act[i], blend))
            ++n;
    }
    return n;
}
auto mont_set_tick(Ent &e, UObject *ai, int hs, double now) -> int
{
    UObject *want[2] = {nullptr, nullptr};
    int wj[2] = {0, 0}, nw = 0;
    for (int j = 0; j < 3; j += 2)
    {
        Ent::CMon &cm = e.mon[j];
        if (cm.seq != hs || cm.path.empty())
            continue;
        std::wstring wp = u2w(unpack_path(cm.path));
        if (!asset_ready(wp))
        {
            int st = asset_state(wp);
            if (st == 1)
            {
                ++K.mAsyncWait;
                return 0;
            }
            if (st == 2)
            {
                if (K.mLoadLeft <= 0)
                {
                    ++K.mLoadDefer;
                    return 0;
                }
                --K.mLoadLeft;
                ++g_asSync;
            }
        }
        UObject *m = find_asset_once(wp);
        if (!m)
        {
            ++K.mMiss;
            continue;
        }
        if (C.natmroot)
            keep_loaded(m);
        want[nw] = m;
        wj[nw] = j;
        ++nw;
    }
    e.mDone[0] = hs;
    g_moStop += mont_stop_all(ai, want, nw, 0.25f);
    for (int w = 0; w < nw; ++w)
    {
        Ent::CMon &cm = e.mon[wj[w]];
        UObject *m = want[w];
        float rt = C.natmsec && cm.rate > 0 ? cm.rate / 1000.f : 1.f;
        double at = std::max(0.0, cm.pos + std::clamp(now - cm.recv, 0.0, 2.0) * rt);
        if (C.natmsec)
            at = msec_at(m, cm.pos, at, cm.nx);
        const bool isPlay = C.natmshort ? mont_playing(ai, m) : false;
        const bool isCur = mont_inst(ai, m) != nullptr;
        const s2n_vis::ClientMontDecision dec =
            s2n_vis::client_mont_action(C.natmshort != 0, cm.loopHold, isPlay, isCur, true, at);
        if (dec.op == s2n_vis::ClientMontOp::kSetPos && mont_setpos(ai, m, dec.pos))
        {
            ++g_mSync;
            if (wj[w])
                ++g_moSync;
            if (C.natmsec)
                mont_msec(ai, m, cm.rate, cm.nx);
            continue;
        }
        float len = mont_play(ai, m, dec.pos, false, rt);
        if (len > 0)
        {
            ++K.mPlay;
            if (wj[w])
                ++g_moPlay;
            if (C.natmsec)
                mont_msec(ai, m, 0, cm.nx);
        }
        else
            ++K.mFail;
    }
    if (nw == 2)
        ++g_moAll;
    return 1;
}
std::unordered_set<std::wstring> g_lookNeg;
auto look_ready(const std::string &look, int &loads) -> bool
{
    std::vector<Part> host;
    parse_look(look, host);
    bool ready = true;
    for (const Part &h : host)
    {
        if (wpn_key(h.key))
            continue;
        std::vector<const std::string *> ps;
        std::string wm, wc;
        wpn_split(h.mesh, wm, wc);
        if (!wm.empty())
            ps.push_back(&wm);
        if (!wc.empty())
            ps.push_back(&wc);
        for (const auto &mt : h.mats)
            if (!mt.empty())
                ps.push_back(&mt);
        for (const std::string *q : ps)
        {
            std::wstring w = u2w(unpack_path(*q));
            if (g_lookNeg.count(w) || asset_ready(w))
                continue;
            int st = asset_state(w);
            if (st == 0)
                continue;
            if (st == 1)
            {
                ready = false;
                continue;
            }
            if (loads <= 0)
                return false;
            --loads;
            ++K.lookLoads;
            ++g_asSync;
            if (!find_asset(w))
                g_lookNeg.insert(w);
        }
    }
    return ready;
}

auto release(Ent &e, const char *why, double now) -> void;
auto park_out(Ent &e, const char *why, double now) -> void;
auto twin_free(CliSt::Twin &t, UObject *a, const char *why) -> void;
auto unhide_local_uid(int32_t uid) -> void;
auto reset_identity(int32_t oldKey, Ent &e, int32_t oldUid, const std::string &oldName, uint32_t oldGen, double now)
    -> void
{
    if (e.st == PARK)
        park_out(e, "identity reset (actor generation changed)", now);
    else if (!e.h.nm.empty())
        release(e, "identity reset (actor generation changed)", now);
    e.vl.reset();

    auto ug = K.byUidGen.find(oldUid);
    const bool newerByUid = ug != K.byUidGen.end() && ug->second > oldGen;
    if (!newerByUid)
    {
        K.byUid.erase(oldUid);
        K.byUidGen.erase(oldUid);
        K.idxAt = -100;
    }

    for (auto it = K.deadMask.begin(); it != K.deadMask.end();)
        it = (it->first.uid == (uint32_t)oldUid && it->first.actorGen == oldGen) ? K.deadMask.erase(it) : std::next(it);
    if (K.pend.uid == oldUid && K.pend.actorGen == oldGen)
    {
        K.pending = false;
        K.pend = Pend{};
    }
    K.lostSeen.remove(oldUid);
    K.hu.erase(oldUid);
    K.hotDead.erase(oldUid);
    unhide_local_uid(oldUid);
    K.rel.erase_identity(oldUid, K.relGen, oldName);

    for (auto it = K.twin.begin(); it != K.twin.end();)
    {
        if (it->second.uid == oldUid && (it->second.actorGen == oldGen || it->second.actorGen == 0))
        {
            twin_free(it->second, it->second.r.get(), "identity reset");
            it = K.twin.erase(it);
        }
        else
            ++it;
    }
    std::vector<std::string> rq;
    for (auto &kv : K.rowQg)
        if (kv.second.first == oldUid && kv.second.second == oldGen)
            rq.push_back(kv.first);
    for (auto &kv : K.byQg)
    {
        auto ix = K.idx.find(kv.second);
        if (ix != K.idx.end() && ix->second.uid == oldUid && ix->second.actorGen == oldGen &&
            std::find(rq.begin(), rq.end(), kv.first) == rq.end())
            rq.push_back(kv.first);
    }
    if (!e.h.qg.empty() && std::find(rq.begin(), rq.end(), e.h.qg) == rq.end())
        rq.push_back(e.h.qg);
    for (auto &k : rq)
    {
        K.rowQg.erase(k);
        K.byQg.erase(k);
        K.hq.erase(k);
    }
    for (auto it = K.pkLogged.begin(); it != K.pkLogged.end();)
        it = ((*it >> 3) == (uint64_t)(uint32_t)oldUid) ? K.pkLogged.erase(it) : std::next(it);
    logl("npc.identity_reset old_key=" + std::to_string(oldKey) + " uid=" + std::to_string(oldUid) +
         " gen=" + std::to_string(oldGen) + " nm=" + oldName + (newerByUid ? " newer_by_uid=kept" : ""));
    e = Ent{};
}
auto ent_key(int32_t uid, const std::string &nm) -> int32_t
{
    if (uid != 0)
        return uid;
    return s2n_cli::syn_uid_from_name(nm);
}

auto stamp_age(int64_t ht, double now) -> double
{
    int64_t lw = wall_ms();
    double age = 0.0;
    long long locSt = 0, peerSt = 0;
    if (nola::time::local(lw, locSt) && nola::time::peer(ht, peerSt))
    {
        age = std::clamp((double)(locSt - peerSt) / 1000.0, 0.0, 3.0);
        K.sameClock = true;
        K.clockMode = 2;
    }
    else
    {
        double raw = (double)(lw - ht) / 1000.0;
        if (raw > -0.05 && raw < 3.0)
        {
            age = std::max(0.0, raw);
            K.sameClock = true;
            K.clockMode = 0;
        }
        else
        {
            age = K.clockFb.push_and_age(now, raw);
            K.sameClock = false;
            K.clockMode = 1;
        }
    }
    K.ageSum += age;
    ++K.ageN;
    K.ageMax = std::max(K.ageMax, age);
    ++K.ageH[std::min(100, (int)(age * 100))];
    return age;
}
auto client_bullet(const std::string &e, double recv) -> void;
auto cli_r() -> double
{
    return C.natrhost && K.hostR > 0 ? K.hostR : C.natr;
}
auto host_knows(int32_t uid) -> bool;
bool g_cpDirty = true;
bool g_nwDirty = true;
uint64_t g_cpBuiltAt = 0;
uint64_t g_nwBuiltAt = 0;
auto mark_cp_nw_dirty() -> void
{
    g_cpDirty = true;
    g_nwDirty = true;
}

// The host's corpse/keep manager can re-create the A-Life actor behind a
// uid every few seconds, so the same uid keeps arriving under a new actor name
// (uid=1631 near the Circus cycled nm 2147384852 -> 2147384240 every
// ~3 s). Remember that per uid: the history outlives the entry, because the
// lost path erases the entry between two listings.
constexpr double kReidWin = 60.0;   // re-identifications inside this window count as churn
constexpr double kReidHoldS = 20.0; // how long a churning spawned copy is held, not destroyed
constexpr double kReidKeep = 120.0; // drop the record once the uid has been quiet this long

auto reid_note(int32_t uid, const std::string &nm, double now) -> int
{
    if (uid == 0)
        return 0;
    auto &r = K.reid[uid];
    if (!r.nm.empty() && r.nm != nm)
    {
        r.n = (now - r.at <= kReidWin) ? r.n + 1 : 1;
        r.at = now;
    }
    r.nm = nm;
    r.seen = now;
    return r.n;
}

// A spawned copy whose uid the host keeps re-identifying is parked (hidden,
// frozen) instead of destroyed, so the next listing resumes it in place. Only
// our own generic copy qualifies: an adopted local actor has a real identity to
// protect, and corpses must stay put for looting (F3).
auto churn_park_ok(const Ent &e, double now) -> bool
{
    if (e.st != LIVE || e.how != CopyHow::kSpawned || e.h.uid == 0 || e.vend || !e.body.get() || e.h.phantom())
        return false;
    auto it = K.reid.find(e.h.uid);
    return it != K.reid.end() && it->second.n >= 2 && now - it->second.seen <= kReidKeep;
}

auto cli_lost(const HRec &h, double now) -> bool
{
    if (K.nnPartial)
    {
        if (h.uid != 0 && K.despawned.count(h.uid) > 0)
            return true;
        const double lastSeen = std::max(h.arr, h.presAt);
        return now - lastSeen > s2r::bin::tier_lost_timeout(h.tier, C.natlost, h.sleeping, h.settled);
    }
    return now - h.arr > C.natlost ||
           s2nmc::cli_gone(C.natrhost != 0, K.nnFull, h.gen, K.nnGen, K.lostSeen.has(K.nnGen, h.uid));
}
auto parse_nn(std::string_view s, double now) -> void
{
    if (s.empty() && K.nnPartial)
        return;
    if (!K.reid.empty() && now - K.reidPruneAt >= 30.0)
    {
        K.reidPruneAt = now;
        for (auto it = K.reid.begin(); it != K.reid.end();)
            it = now - it->second.seen > kReidKeep ? K.reid.erase(it) : std::next(it);
    }
    size_t i = 0;
    double recv = now;
    K.hasStamp = false;
    ++K.nnGen;
    K.nnFull = false;
    K.hpScale = 100;
    bool sawPartial = false;
    bool sawRow = false;
    std::unordered_set<int32_t> batchDesp;
    while (i < s.size())
    {
        size_t j = s.find(';', i);
        if (j == std::string_view::npos)
            j = s.size();
        std::string e(s.substr(i, j - i));
        i = j + 1;
        if (e == "p1")
        {
            sawPartial = true;
            K.nnPartial = true;
            continue;
        }
        if (!e.empty() && e[0] == 'd')
        {
            size_t q = 1;
            while (q < e.size())
            {
                size_t cm = e.find(',', q);
                if (cm == std::string::npos)
                    cm = e.size();
                int32_t u = (int32_t)std::strtol(e.substr(q, cm - q).c_str(), nullptr, 10);
                if (u != 0)
                {
                    K.despawned.insert(u);
                    batchDesp.insert(u);
                }
                q = cm + 1;
            }
            continue;
        }
        if (!e.empty() && (e[0] == 'k' || e[0] == 'z'))
        {
            const bool isPres = (e[0] == 'k');
            size_t q = 1;
            while (q < e.size())
            {
                size_t cm = e.find(',', q);
                if (cm == std::string::npos)
                    cm = e.size();
                std::string tok = e.substr(q, cm - q);
                size_t col = tok.find(':');
                int32_t u = (int32_t)std::strtol(tok.c_str(), nullptr, 10);
                if (u != 0)
                {
                    if (isPres && batchDesp.count(u) == 0)
                        K.despawned.erase(u);
                    auto it = K.E.find(u);
                    if (it != K.E.end())
                    {
                        if (isPres && batchDesp.count(u) == 0)
                            it->second.h.presAt = now;
                        if (col != std::string::npos && col + 1 < tok.size())
                        {
                            it->second.h.tier = (uint8_t)std::clamp(std::atoi(tok.c_str() + col + 1), 0, 3);
                            char suf = tok.back();
                            if (suf == 'c')
                            {
                                it->second.h.settled = true;
                                it->second.h.sleeping = false;
                            }
                            else if (suf == 's')
                            {
                                it->second.h.sleeping = true;
                                it->second.h.settled = false;
                            }
                            else if (!isPres)
                            {
                                it->second.h.sleeping = false;
                                it->second.h.settled = false;
                            }
                        }
                    }
                }
                q = cm + 1;
            }
            continue;
        }
        if (!e.empty() && e[0] == 't')
        {
            int64_t ht = _strtoi64(e.c_str() + 1, nullptr, 10);
            if (ht > 0)
            {
                recv = now - stamp_age(ht, now);
                K.hasStamp = true;
            }
            continue;
        }
        if (!e.empty() && e[0] == 'b')
        {
            client_bullet(e, recv);
            continue;
        }
        if (!e.empty() && e[0] == 'r')
        {
            double r = std::atof(e.c_str() + 1);
            if (r > 0)
            {
                K.hostR = r;
                K.nnFull = true;
            }
            continue;
        }
        if (int hs = s2nmc::hp_scale_tok(e))
        {
            K.hpScale = hs;
            continue;
        }
        if (!e.empty() && e[0] == 'l')
        {
            s2nmc::nu_each(e, 1, [&](int32_t u, const std::string &) {
                if (u != 0)
                    K.lostSeen.add(K.nnGen, u);
            });
            continue;
        }
        if (!e.empty() && e[0] == 'u')
        {
            K.nuAt = now;
            ++K.nuRx;
            s2nmc::nu_each(e, 1, [&](int32_t u, const std::string &g) {
                if (u != 0)
                    K.hu[u] = now;
                if (u != 0 && C.natqg && !g.empty())
                    K.hq[g] = now;
            });
            for (auto it = K.hu.begin(); it != K.hu.end();)
                it = now - it->second > 120 ? K.hu.erase(it) : std::next(it);
            for (auto it = K.hq.begin(); it != K.hq.end();)
                it = now - it->second > 120 ? K.hq.erase(it) : std::next(it);
            continue;
        }
        if (!e.empty() && e[0] == 'v')
        {
            int vu = 0, off = 0;
            if (sscanf_s(e.c_str() + 1, "%d,%n", &vu, &off) >= 1 && off > 0 &&
                e.size() >= static_cast<size_t>(off) + 1u + 0x140u)
            {
                auto it = K.E.find(vu);
                if (it != K.E.end())
                {
                    HRec &h = it->second.h;
                    auto hex_nib = [](char c) -> int {
                        if (c >= '0' && c <= '9')
                            return c - '0';
                        if (c >= 'a' && c <= 'f')
                            return c - 'a' + 10;
                        if (c >= 'A' && c <= 'F')
                            return c - 'A' + 10;
                        return -1;
                    };
                    const char *hx = e.c_str() + 1 + off;
                    bool ok = true;
                    for (int q = 0; q < 0xa0; ++q)
                    {
                        int hi = hex_nib(hx[q * 2]), lo = hex_nib(hx[q * 2 + 1]);
                        if (hi < 0 || lo < 0)
                        {
                            ok = false;
                            break;
                        }
                        h.cov[q] = (uint8_t)((hi << 4) | lo);
                    }
                    int pp = 0, pv = 0;
                    if (ok && sscanf_s(hx + 0x140, ",%d,%d", &pp, &pv) == 2)
                    {
                        h.covP = pp;
                        h.covV = pv;
                        h.covRecv = recv;
                    }
                }
            }
            continue;
        }
        if (!e.empty() && e[0] == 'n')
        {
            size_t cm = e.find(',');
            if (cm != std::string::npos && cm >= 2)
            {
                int32_t nu = (int32_t)std::strtol(e.substr(1, cm - 1).c_str(), nullptr, 10);
                if (nu != 0)
                {
                    auto it = K.E.find(nu);
                    if (it != K.E.end())
                        it->second.h.nsid = e.substr(cm + 1);
                }
            }
            continue;
        }
        if (!e.empty() && e[0] == 'w')
        {
            wpn_rx(e, now);
            continue;
        }
        if (!e.empty() && e[0] == 'j')
        {
            int ju = 0, jseq = 0, jpart = 0, jdir = 0, jv = 0;
            if (sscanf_s(e.c_str() + 1, "%d,%d,%d,%d,%d", &ju, &jseq, &jpart, &jdir, &jv) == 5 && ju != 0 && jseq > 0 &&
                jseq <= 65535 && jpart >= 0 && jpart <= 255)
            {
                auto it = K.E.find(ju);
                if (it != K.E.end())
                {
                    it->second.hitRx.seq = static_cast<uint16_t>(jseq);
                    it->second.hitRx.part = static_cast<uint8_t>(jpart);
                    it->second.hitRx.dir = static_cast<float>(jdir) / 100.0f;
                    it->second.hitRx.v = static_cast<float>(jv) / 100.0f;
                }
            }
            continue;
        }
        if (!e.empty() && e[0] == 'm')
        {
            int mu = 0, sq = 0, pm = 0, off = 0;
            char kc = 0;
            if (sscanf_s(e.c_str() + 1, "%d,%c,%d,%d,%n", &mu, &kc, 1, &sq, &pm, &off) >= 4 && off > 0)
            {
                auto it = K.E.find(mu);
                if (it != K.E.end() && (kc == 'b' || kc == 'w' || kc == 'o'))
                {
                    Ent::CMon &cm = it->second.mon[kc == 'w' ? 1 : kc == 'o' ? 2 : 0];
                    if (cm.seq != sq || C.natmre)
                    {
                        const char *pth = e.c_str() + 1 + off;
                        int rr = 0;
                        bool lh = false;
                        std::vector<int> xv;
                        while (*pth == 'r' || *pth == 'x' || (pth[0] == 'h' && pth[1] == '1' && pth[2] == ','))
                        {
                            const char *c = strchr(pth, ',');
                            if (!c)
                                break;
                            if (*pth == 'r')
                                rr = atoi(pth + 1);
                            else if (*pth == 'h')
                                lh = true;
                            else
                                for (const char *q = pth + 1; q < c;)
                                {
                                    xv.push_back(atoi(q));
                                    const char *d = static_cast<const char *>(memchr(q, '.', c - q));
                                    q = d ? d + 1 : c;
                                }
                            pth = c + 1;
                        }
                        if (cm.seq == sq)
                            ++g_mRefresh;
                        cm.seq = sq;
                        cm.path = pth;
                        cm.pos = pm / 1000.0;
                        cm.recv = recv;
                        cm.rate = rr;
                        cm.loopHold = lh;
                        cm.nx = std::move(xv);
                    }
                }
            }
            continue;
        }
        int uid, pid, x, y, zg, yaw, vx, vy, hp;
        unsigned fl, lk;
        int eq = -1, ls = 0, cb = 0, bs = 0, ws = 0, fx = 0, fy = 0, fz = 0;
        char nm[32] = {};
        char sd[64] = {};
        int nr =
            sscanf_s(e.c_str(), "%d,%d,%31[0-9],%d,%d,%d,%d,%d,%d,%u,%d,%x,%d,%d,%d,%d,%d,%d,%d,%d,%63[A-Za-z0-9_-]",
                     &uid, &pid, nm, (unsigned)sizeof nm, &x, &y, &zg, &yaw, &vx, &vy, &fl, &hp, &lk, &eq, &ls, &cb,
                     &bs, &ws, &fx, &fy, &fz, sd, (unsigned)sizeof sd);
        if (nr != 12 && nr != 20 && nr != 21)
            continue;
        if (!C.natmut && (fl & 1024))
            continue;
        int32_t key = ent_key(uid, nm);
        if (s2nat::phantom_row_skip(s2nat::phantom_row(fl, std::string()), (fl & 1) != 0, K.E.count(key) > 0))
            continue;
        Ent &E = K.E[key];
        const int reidN = reid_note(uid, nm, recv);
        if (uid != 0 && !E.h.nm.empty() && E.h.nm != nm)
        {
            // Our own spawned copy is a generic Nola_NpcCopy, so when the
            // host re-creates the actor behind the same uid in the same
            // neighbourhood we just re-bind it. Destroying and re-spawning it
            // here is the 3 s churn the playtest logged.
            const double jx = (double)x - E.h.x, jy = (double)y - E.h.y;
            if (reidN >= 1 && E.h.uid == uid && E.how == CopyHow::kSpawned && (E.st == LIVE || E.st == PARK) &&
                jx * jx + jy * jy <= C.natr * C.natr &&
                s2nat::pick_species_ok(E.h.mut(), E.h.sid, (fl & 1024) != 0,
                                       (nr == 21 && std::strcmp(sd, "-") != 0) ? std::string(sd) : std::string()))
            {
                ++K.reidSoft;
                if (C.natlog && K.reidSoft <= 60)
                    logl("npc.reid_soft uid=" + std::to_string(uid) + " old_nm=" + E.h.nm + " nm=" + nm +
                         " reid_n=" + std::to_string(reidN) + " park=" + std::to_string(E.st == PARK ? 1 : 0));
            }
            else
            {
                int32_t oldKey = key;
                int32_t oldUid = E.h.uid;
                std::string oldName = E.h.nm;
                uint32_t oldGen = E.actorGen;
                reset_identity(oldKey, E, oldUid, oldName, oldGen, recv);
            }
        }
        if (E.actorGen == 0)
            E.actorGen = g_nextActorGen++;
        E.h.uid = uid;
        E.h.pid = pid;
        E.h.nm = nm;
        E.h.x = x;
        E.h.y = y;
        E.h.zg = zg;
        E.h.yaw = yaw;
        E.h.vx = vx;
        E.h.vy = vy;
        E.h.fl = fl;
        E.h.hp = hp;
        E.h.hpS = K.hpScale;
        E.h.lk = lk;
        E.h.recv = recv;
        E.h.arr = now;
        E.h.presAt = now;
        E.h.sleeping = false;
        E.h.settled = false;
        E.h.gen = K.nnGen;
        sawRow = true;
        if (uid != 0)
            K.despawned.erase(uid);
        if (E.kn == 0 || recv > E.ks[E.kn - 1].t + 0.001)
        {
            if (E.kn >= 16)
            {
                std::memmove(E.ks, E.ks + 1, 15 * sizeof(Ent::KSmp));
                E.kn = 15;
            }
            E.ks[E.kn++] = {recv, (double)x, (double)y, (double)zg, (double)yaw, (double)vx, (double)vy};
        }
        E.h.sid = (nr == 21 && std::strcmp(sd, "-") != 0) ? std::string(sd) : std::string();
        E.h.qg = (nr == 21 && C.natqg) ? s2nmc::qg_field(e) : std::string();
        if (!E.h.qg.empty())
        {
            K.rowQg[E.h.qg] = {uid, E.actorGen};
            ++K.qgRowsRx;
        }
        E.h.ext = nr >= 20;
        if (E.h.ext)
        {
            E.h.eq = eq;
            E.h.ls = ls;
            E.h.cb = cb;
            E.h.bs = bs;
            E.h.ws = ws;
            E.h.fx = fx;
            E.h.fy = fy;
            E.h.fz = fz;
        }
    }
    if (!sawPartial && (K.nnFull || sawRow))
    {
        K.nnPartial = false;
        K.despawned.clear();
    }
    mark_cp_nw_dirty();
}
auto parse_nl(std::string_view s) -> void
{
    size_t i = 0;
    while (i < s.size())
    {
        size_t j = s.find(';', i);
        if (j == std::string_view::npos)
            j = s.size();
        std::string e(s.substr(i, j - i));
        i = j + 1;
        size_t q = e.find('=');
        if (q == std::string::npos)
            continue;
        int32_t uid = (int32_t)std::strtol(e.substr(0, q).c_str(), nullptr, 10);
        auto it = K.E.find(uid);
        if (it == K.E.end())
            continue;
        std::string l = e.substr(q + 1);
        uint32_t h = fnv(l);
        if (h != it->second.lookH)
        {
            it->second.look = std::move(l);
            it->second.lookH = h;
            it->second.dispName = look_name(it->second.look);
            if (UObject *b = it->second.body.get())
            {
                if (it->second.dispName.empty() ||
                    s2n_cli::fixed_row_keeps_look(C.natfixed != 0, it->second.h.fl, it->second.how, true))
                    K.nameByActor.erase(reinterpret_cast<uintptr_t>(b));
                else
                    K.nameByActor[reinterpret_cast<uintptr_t>(b)] = it->second.dispName;
            }
        }
    }
}

auto is_ours(UObject *o) -> bool
{
    return o && K.own.count(reinterpret_cast<uintptr_t>(o)) > 0;
}
auto is_pl(UObject *o) -> bool
{
    return o && K.plSet.count(o) > 0;
}

struct InE
{
    WRef r;
    int32_t uid = 0;
    double at = 0;
    bool asked = false;
};
std::unordered_map<uintptr_t, InE> g_in;
int g_inOn = 0, g_dsOn = 0;
uintptr_t g_inMe = 0, g_inPup = 0, g_inTgt = 0;
long g_inMaIn = 0, g_inMaHid = 0, g_inHoldOk = 0, g_inHoldFail = 0, g_inAdd = 0, g_inDrop = 0, g_inLogN = 0;
auto in_block(UObject *o) -> int
{
    if (!g_inOn || !o)
        return 0;
    uintptr_t a = reinterpret_cast<uintptr_t>(o);
    if (a == g_inMe || a == g_inPup)
        return 0;
    if (g_in.count(a))
        return 1;
    return prop_bool(o, STR("bHidden"), false) ? 2 : 0;
}
auto in_note(UObject *o, int why) -> void
{
    if (!C.natlog)
        return;
    ++g_inLogN;
    if (g_inLogN > 20 && g_inLogN % 100 != 0)
        return;
    std::string nm = "?", cl = "?";
    try
    {
        nm = w2u(o->GetName());
        if (UClass *c = o->GetClassPrivate())
            cl = w2u(c->GetName());
    }
    catch (...)
    {
    }
    char b[400];
    snprintf(b, sizeof b, "npc.clinert_cut why=%s actor=%s cls=%s n=%ld", why == 1 ? "inert" : "hidden",
             lf_q(nm).c_str(), lf_q(cl).c_str(), g_inLogN);
    logl(b);
}
auto client_bullet(const std::string &e, double recv) -> void
{
    ++g_bRx;
    int v[8 + 36];
    int k = 0;
    const char *p = e.c_str() + 1;
    while (*p && k < 8 + 36)
    {
        char *q = nullptr;
        long x = strtol(p, &q, 10);
        if (q == p)
            return;
        v[k++] = (int)x;
        p = q;
        if (*p == ',')
            ++p;
        else
            break;
    }
    if (k < 8 || v[7] < 1 || v[7] > 12 || k != 8 + 3 * v[7])
        return;
    auto it = K.E.find(v[0]);
    if (it == K.E.end())
    {
        ++g_bNoEnt;
        return;
    }
    Ent &E = it->second;
    int sq = v[1];
    bool newer = E.bSeq == 0 || sq > E.bSeq || E.bSeq - sq > 500000;
    if (!newer)
        return;
    if (E.bSeq != 0 && sq > E.bSeq + 1)
        g_bLost += sq - E.bSeq - 1;
    E.bSeq = sq;
    ++g_bNew;
    Ent::BShot b;
    b.t = recv - v[2] / 1000.0;
    b.seq = sq;
    b.f = v[6] / 100.f;
    b.sx = v[3];
    b.sy = v[4];
    b.sz = v[5];
    b.n = v[7];
    for (int i = 0; i < 3 * b.n; ++i)
        b.d[i] = v[8 + i] / 10000.0;
    if (E.bq.size() >= 32)
    {
        E.bq.erase(E.bq.begin());
        ++g_bStale;
    }
    E.bq.push_back(b);
}
int g_abRx = 0, g_abApply = 0, g_abSkip = 0, g_abFx = 0, g_abFxFail = 0, g_abDup = 0, g_abRxLog = 0, g_abGate = 0,
    g_abDmgSkip = 0, g_abRollMiss = 0;
s2n_abil::Seen g_abSeen;
auto player_fx(const std::string &sid) -> bool
{
    UObject *m = single(g_rk, STR("CustomConsoleManagerRK"));
    if (!m)
        return false;
    Call c(m, STR("XApplyEffectOnPlayer"));
    c.str(STR("EffectPrototypeSID"), u2w(sid));
    return c.run();
}
// Visibility-channel line from the caster to the player. Both ends are pulled out of the two bodies (a trace that
// starts inside a capsule hits it), and a close caster is visible without tracing. A trace that cannot run counts
// as visible: the cast then falls back to its range.
auto los_blocked(double cx, double cy, double cz, double px, double py, double pz) -> bool
{
    constexpr double kClearCm = 150.0, kShortCm = 350.0, kEndCm = 50.0;
    const double dx = px - cx, dy = py - cy, dz = pz - cz;
    const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < kShortCm)
        return false;
    const double ux = dx / len, uy = dy / len, uz = dz / len;
    bool hit = false;
    double iz = 0;
    return s2m_trace_line(cx + ux * kClearCm, cy + uy * kClearCm, cz + uz * kClearCm, px - ux * kEndCm,
                          py - uy * kEndCm, pz - uz * kEndCm, &hit, &iz) &&
           hit;
}
// A cast the host aimed at this player's stand-in: apply the effects every
// candidate ability of the montage shares, if the damage relay would let a hit
// land, the player is in range and, when the cast needs one, in sight of the caster.
auto ability_rx(const s2n_abil::Cast &c) -> void
{
    ++g_abRx;
    static std::mt19937 rng{std::random_device{}()};
    std::uniform_real_distribution<double> roll(0.0, 1.0);
    UObject *me = K.me.real ? K.me.r.get() : nullptr;
    s2n_abil::Ports ports;
    ports.applyOk = [] { return s2x_nd_apply_ok(); };
    ports.casterKnown = [](int32_t uid) { return K.E.count(uid) > 0; };
    ports.player = [me](double &x, double &y, double &z) { return me && loc_of(me, x, y, z); };
    ports.blocked = [](const s2n_abil::Cast &k, double mx, double my, double mz) {
        return los_blocked(k.x, k.y, k.z + 60.0, mx, my, mz + 60.0);
    };
    ports.applyFx = player_fx;
    ports.roll = [&] { return roll(rng); };
    const s2n_abil::Outcome o = s2n_abil::process(s2n_abil::table(), ports, c, s2nat::g_abilMask);
    const s2n_abil::Resolved &r = o.r;
    if (o.why == s2n_abil::Why::ok)
    {
        ++g_abApply;
        g_abFx += o.applied;
        g_abFxFail += o.failed;
        g_abRollMiss += o.missed;
    }
    else
    {
        ++g_abSkip;
        g_abGate += o.why == s2n_abil::Why::gate;
    }
    g_abDmgSkip += r.dmgSkipped > 0;
    if (g_abRxLog < 200 || g_abRx % 25 == 0)
    {
        ++g_abRxLog;
        char b[420];
        snprintf(b, sizeof b,
                 "npc.ability_rx uid=%d ab=%s act=%s why=%s cand=%zu fx=%d fail=%d miss=%d dmg_skip=%zu dist_cm=%.0f "
                 "max_cm=%.0f los=%d n=%d",
                 c.uid, r.ab.empty() ? "-" : r.ab.c_str(),
                 o.why != s2n_abil::Why::ok ? "skip" : (r.cand > 1 ? "apply_common" : "apply"),
                 s2n_abil::why_name(o.why), r.cand, o.applied, o.failed, o.missed, r.dmgSkipped, o.dist, r.dmaxCm,
                 o.occluded, g_abRx);
        logl(b);
    }
}
auto dmg_client(std::string_view s, double now) -> void
{
    if (now - g_dcPruneAt >= 1)
    {
        g_dcPruneAt = now;
        for (auto it = g_dcSeen.begin(); it != g_dcSeen.end();)
        {
            if (now - it->second > 5)
                it = g_dcSeen.erase(it);
            else
                ++it;
        }
    }
    UObject *me = K.me.real ? K.me.r.get() : nullptr;
    if (me)
    {
        uintptr_t ma = reinterpret_cast<uintptr_t>(me);
        if (ma != g_dcMe)
        {
            g_dcMe = ma;
            g_dcProtUntil = now + C.natdspawn;
        }
    }
    if (s.empty())
        return;
    if (g_dcBudget < 0)
    {
        g_dcBudget = C.natdcap;
        g_dcBudAt = now;
    }
    g_dcBudget = std::min(C.natdcap, g_dcBudget + C.natdcap * std::max(0.0, now - g_dcBudAt));
    g_dcBudAt = now;
    size_t i = 0;
    while (i < s.size())
    {
        size_t j = s.find(';', i);
        if (j == std::string_view::npos)
            j = s.size();
        std::string e(s.substr(i, j - i));
        i = j + 1;
        ++g_dcRx;
        double v[19];
        int k = 0;
        const char *p = e.c_str();
        while (*p && k < 19)
        {
            char *q = nullptr;
            double x = std::strtod(p, &q);
            if (q == p)
                break;
            v[k++] = x;
            p = q;
            if (*p == ',')
                ++p;
            else
                break;
        }
        if (k != 19 || !*p)
        {
            ++g_dcBad;
            continue;
        }
        std::string bone = p;
        int sq = (int)v[0];
        if (g_dcSeen.count(sq))
        {
            g_dcSeen[sq] = now;
            continue;
        }
        g_dcSeen[sq] = now;
        if (g_dcMax && sq > g_dcMax + 1 && sq - g_dcMax < 1000)
            g_dcLost += sq - g_dcMax - 1;
        if (sq > g_dcMax || g_dcMax - sq > 1000)
            g_dcMax = sq;
        ++g_dcNew;
        if (!g_ddBuild)
        {
            ++g_dcOff;
            continue;
        }
        if (!s2x_nd_apply_ok())
        {
            ++g_dcOff;
            continue;
        }
        if (!me)
        {
            ++g_dcNoEnt;
            continue;
        }
        float hp0 = c_float(me, STR("GetHP"), 0.f);
        if (!alive_of(me) || hp0 <= 0)
        {
            ++g_dcDead;
            continue;
        }
        if (now < g_dcProtUntil)
        {
            ++g_dcProt;
            continue;
        }
        DRaw a{};
        a.atk = (uint32_t)v[2];
        for (int f = 0; f < 5; ++f)
            a.f[f] = (float)v[3 + f];
        a.ty = (uint8_t)v[8];
        a.src = (uint8_t)v[9];
        a.b7a = (uint8_t)v[10];
        a.b7b = (uint8_t)v[11];
        a.bn = (uint32_t)v[12];
        for (int f = 0; f < 6; ++f)
            a.v[f] = v[13 + f];
        double losHdm = 0;
        int losDiag = 0;
        if (a.ty == 6 || md_bullet(a.src))
        {
            if (nd_los_blocked(me, a.atk, losHdm, losDiag))
            {
                ++g_dcLos;
                if (C.natlog)
                {
                    ++g_dcLosLogN;
                    if (g_dcLosLogN <= 30 || g_dcLosLogN % 50 == 0)
                    {
                        char b[240];
                        snprintf(b, sizeof b, "npc.dmg_los_blk seq=%d atk=0x%x dmg=%.1f host_dist_m=%.0f n=%d", sq,
                                 a.atk, a.f[0], losHdm, g_dcLosLogN);
                        logl(b);
                    }
                }
                continue;
            }
        }
        double want = a.f[0];
        double got = std::min({want, C.natdmax, std::max(0.0, g_dcBudget)});
        if (got < want)
        {
            ++g_dcCap;
            a.f[0] = (float)got;
        }
        if (want > 0 && got <= 0)
            continue;
        g_dcBudget -= got;
        FName fn(u2w(bone).c_str(), FNAME_Add);
        a.bi = bone == "None" ? 0u : fn.GetComparisonIndex().ToUnstableInt();
        int r = dd_apply_seh(reinterpret_cast<uint8_t *>(me), &a);
        if (r < 0)
        {
            ++g_dcExc;
            continue;
        }
        if (r == 0)
        {
            ++g_dcNoEnt;
            continue;
        }
        float hp1 = c_float(me, STR("GetHP"), hp0);
        ++g_dcOk;
        g_dcSum += got;
        g_dcHp += hp0 - hp1;
        s2x_nd_applied(got, hp0, hp1);
        int64_t wNow = wall_ms();
        long long locS = 0, peerS = 0;
        double age = (nola::time::local(wNow, locS) && nola::time::peer((long long)v[1], peerS))
                         ? (double)(locS - peerS)
                         : (double)(wNow - (int64_t)v[1]);
        g_dcAgeSum += age;
        g_dcAgeMax = std::max(g_dcAgeMax, age);
        if (C.natlog)
        {
            ++g_dcLogN;
            if (g_dcLogN <= 30 || g_dcLogN % 50 == 0)
            {
                char b[360];
                char ld[96] = {};
                if (losDiag > 0)
                    snprintf(ld, sizeof ld, " los_pass=%d atk=0x%x hdist_m=%.0f", losDiag, a.atk, losHdm);
                snprintf(
                    b, sizeof b,
                    "npc.dmg_cli seq=%d dmg=%.2f cap=%d armor=%.2f ap=%.2f bone=%s type=%u src=%u hp0=%.2f hp1=%.2f "
                    "age_ms=%.0f%s n=%d",
                    sq, got, got < want ? 1 : 0, a.f[1], a.f[2], lf_q(bone).c_str(), (unsigned)a.ty, (unsigned)a.src,
                    hp0, hp1, age, ld, g_dcLogN);
                logl(b);
            }
        }
    }
}
auto dmg_tick() -> void
{
    ULONGLONG t = GetTickCount64();
    if (t - g_ddLogAt < 10000)
        return;
    g_ddLogAt = t;
    LONG ddTgtN = InterlockedExchange(&g_ddTgtN, 0), ddKept = InterlockedExchange(&g_ddKept, 0);
    LONG ddNoAtk = InterlockedExchange(&g_ddNoAtk, 0), ddHost = InterlockedExchange(&g_ddHost, 0);
    LONG ddBleed = InterlockedExchange(&g_ddBleed, 0), ddRead = InterlockedExchange(&g_ddRead, 0);
    LONG ddPupN = InterlockedExchange(&g_ddPupN, 0), ddSentN = InterlockedExchange(&g_ddSentN, 0);
    double ddSum = 0;
    uint64_t ddOv = 0, ddIdle = 0;
    g_dd.take_stats(ddSum, ddOv, ddIdle);
    LONG cpSeen = InterlockedExchange(&g_cpSeen, 0), cpDrop = InterlockedExchange(&g_cpDrop, 0);
    LONG cpMaxN = InterlockedExchange(&g_cpMaxN, 0), cpFlinch = InterlockedExchange(&g_cpFlinch, 0);
    LONG cpHpSet = InterlockedExchange(&g_cpHpSet, 0), cpHpOk = InterlockedExchange(&g_cpHpOk, 0),
         cpHpFail = InterlockedExchange(&g_cpHpFail, 0);
    double cpHpErrMax = g_cpHpErrMax;
    g_cpHpErrMax = 0;
    LONG killGun = InterlockedExchange(&g_killGun, 0), killFall = InterlockedExchange(&g_killFall, 0),
         killByp = InterlockedExchange(&g_killBypassHit, 0);
    if (C.natlog)
    {
        if (ddTgtN || ddSentN || ddPupN || ddOv || ddIdle)
        {
            char b[440];
            snprintf(b, sizeof b,
                     "npc.dmg10 role=host on=%d state=%s tgt_hits=%ld kept=%ld dmg=%.1f sent=%ld no_atk=%ld "
                     "host_shot=%ld bleed=%ld read_fail=%ld pup_hits=%ld ov=%llu idle=%llu",
                     C.natdmg, g_ddState, ddTgtN, ddKept, ddSum, ddSentN, ddNoAtk, ddHost, ddBleed, ddRead, ddPupN,
                     static_cast<unsigned long long>(ddOv), static_cast<unsigned long long>(ddIdle));
            logl(b);
        }
        if (g_dcRx)
        {
            char b[400];
            snprintf(b, sizeof b,
                     "npc.dmg10 role=client on=%d state=%s rx=%d new=%d lost=%d ok=%d dmg=%.1f hp_lost=%.1f dead=%d "
                     "prot=%d cap=%d los=%d no_pawn=%d off=%d bad=%d exc=%d age_avg_ms=%.0f age_max_ms=%.0f",
                     C.natdmg, g_ddState, g_dcRx, g_dcNew, g_dcLost, g_dcOk, g_dcSum, g_dcHp, g_dcDead, g_dcProt,
                     g_dcCap, g_dcLos, g_dcNoEnt, g_dcOff, g_dcBad, g_dcExc, g_dcOk ? g_dcAgeSum / g_dcOk : 0.0,
                     g_dcAgeMax);
            logl(b);
        }
        if (cpSeen || cpMaxN || cpHpSet)
        {
            char b[360];
            snprintf(b, sizeof b,
                     "npc.cpdmg_stat10 on=%d live_max=%ld seen=%ld drop=%ld flinch=%ld ok=%ld cphp=%d hp_set=%ld "
                     "hp_ok=%ld hp_fail=%ld hp_err_max=%.1f",
                     g_cpOn, cpMaxN, cpSeen, cpDrop, cpFlinch, cpSeen - cpDrop - cpFlinch, g_cpHp, cpHpSet, cpHpOk,
                     cpHpFail, cpHpErrMax);
            logl(b);
        }
        if (killGun || killFall || killByp)
        {
            char b[160];
            snprintf(b, sizeof b, "npc.deathfx10 on=%d gun=%ld fallback=%ld bypass_dd=%ld", C.natdeathfx, killGun,
                     killFall, (long)killByp);
            logl(b);
        }
    }
    g_dcRx = g_dcNew = g_dcLost = g_dcOk = g_dcDead = g_dcProt = g_dcCap = g_dcLos = g_dcExc = g_dcNoEnt = g_dcOff =
        g_dcBad = 0;
    g_dcSum = g_dcHp = g_dcAgeSum = g_dcAgeMax = 0;
}
auto thr_unmark(Ent &e) -> void
{
    if (!e.thrKey)
        return;
    thr_mark(reinterpret_cast<uint8_t *>(e.thrKey), false);
    e.thrKey = 0;
}
auto cover_learn(Ent &e, UObject *a, uint8_t *S) -> void
{
    if (e.covLearned)
        return;
    CoverCb p = cover_probe(a, S);
    if (!p.cb || p.vtRva == kIdleNonCoverVtRva)
        return;
    e.covLearned = true;
    char b[160];
    snprintf(b, sizeof b, "npc.cover_probe cb=%p vt_rva=0x%llx backlink_ok=%d", (void *)p.cb,
             (unsigned long long)p.vtRva, p.back ? 1 : 0);
    logl(b);
}
auto stsrc_set(Ent &e, UObject *a, uint8_t *S, int st) -> void
{
    uint8_t *cb = cover_cb(a, S);
    if (!cb)
        return;
    __try
    {
        if (cb[0x9c1] != (uint8_t)st || cb[0x9c2] != 1)
        {
            cb[0x9c1] = (uint8_t)st;
            cb[0x9c2] = 1;
            ++g_ssW;
        }
        e.stSrc = true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
    }
}
auto cover_set(Ent &e, UObject *a, uint8_t *S) -> void
{
    uint8_t *cb = cover_cb(a, S);
    if (!cb)
        return;
    __try
    {
        static const uint8_t z16[16] = {};
        if (std::memcmp(cb + 0x870, e.h.cov, 0xa0) != 0 || std::memcmp(cb + 0x860, z16, 16) != 0 || cb[0x910] != 1)
        {
            std::memset(cb + 0x860, 0, 16);
            std::memcpy(cb + 0x870, e.h.cov, 0xa0);
            cb[0x910] = 1;
            ++g_covW;
        }
        if (e.covKey && e.covKey != reinterpret_cast<uintptr_t>(cb))
            cvt_key_off(e.covKey);
        e.covSrc = true;
        e.covKey = reinterpret_cast<uintptr_t>(cb);
        cvt_mark(e.covKey, cov_scp(e.h.covP, e.h.covV));
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
    }
}
auto cov_unmark(Ent &e) -> void
{
    cvt_key_off(e.covKey);
    e.covKey = 0;
    e.covSrc = false;
}
auto cover_mode(Ent &e, UObject *a, bool on) -> void
{
    UObject *cmc = a ? obj_at(a, STR("CharacterMovement")) : nullptr;
    if (!cmc)
    {
        if (!on)
            e.covMm0 = -1;
        return;
    }
    if (on)
    {
        auto *b = reinterpret_cast<uint8_t *>(cmc);
        int om = off_of(cmc, STR("MovementMode")), oc = off_of(cmc, STR("CustomMovementMode"));
        int mm = om >= 0 ? rd_u8_seh(b + om) : -1, cm = oc >= 0 ? rd_u8_seh(b + oc) : 0;
        if (mm < 0 || mm == 6)
        {
            e.covMm0 = 2;
            e.covCm0 = 0;
        }
        else
        {
            e.covMm0 = mm;
            e.covCm0 = cm < 0 ? 0 : cm;
        }
        Call c(cmc, STR("SetMovementMode"));
        c.i(STR("NewMovementMode"), 6).i(STR("NewCustomMode"), 4);
        c.run() ? ++g_covMode : ++g_covModeFail;
    }
    else
    {
        Call c(cmc, STR("SetMovementMode"));
        c.i(STR("NewMovementMode"), e.covMm0).i(STR("NewCustomMode"), e.covCm0);
        c.run() ? ++g_covMode : ++g_covModeFail;
        e.covMm0 = -1;
    }
}
auto cover_clear(Ent &e, UObject *a, uint8_t *S) -> void
{
    if (!e.covSrc)
        return;
    cov_unmark(e);
    uint8_t *cb = cover_cb(a, S);
    if (!cb)
        return;
    __try
    {
        cb[0x910] = 0;
        ++g_covClr;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
    }
}
auto cover_tick(Ent &e, UObject *a, double dxy, double absDz, double now) -> bool
{
    const bool fresh =
        C.natcover && e.h.ext &&
        (K.nnPartial ? (e.h.covRecv > 0 && (e.h.recv - e.h.covRecv) <= 0.35) : (e.h.covRecv == e.h.recv)) && !e.vend &&
        e.how != 3;
    const bool on = e.covGate.step(fresh, dxy, absDz, now, x0::fd("natcovr", 60.0));
    uint8_t *S = a ? ai_s_of(a) : nullptr;
    if (S)
        cover_learn(e, a, S);
    if (on && S)
    {
        cover_set(e, a, S);
        if (e.covSrc)
        {
            if (e.covMm0 < 0)
                cover_mode(e, a, true);
            return true;
        }
    }
    if (e.covSrc && S)
        cover_clear(e, a, S);
    if (e.covSrc || e.covKey)
        cov_unmark(e);
    if (e.covMm0 >= 0)
        cover_mode(e, a, false);
    return false;
}
auto stsrc_clear(Ent &e, UObject *a, uint8_t *S) -> void
{
    if (!e.stSrc)
        return;
    e.stSrc = false;
    uint8_t *cb = cover_cb(a, S);
    if (!cb)
        return;
    __try
    {
        cb[0x9c2] = 0;
        ++g_ssClr;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
    }
}

auto ds_refresh(const std::vector<UObject *> *rawPawns = nullptr) -> void;

s2ndestroy::LostIds g_destroyLost; // ids of copies lost with no actor
auto destroy_late(UObject *o, int32_t luid, double now) -> void;

auto rebuild_index(double now) -> void
{
    std::vector<UObject *> all, rawPawns;
    cls_all(all, g_dsOn ? &rawPawns : nullptr);
    ++K.idxN;
    K.idxList.clear();
    K.byUid.clear();
    K.byUidAll.clear();
    K.byUidGen.clear();
    K.byQg.clear();
    K.byNsid.clear();
    for (UObject *o : all)
    {
        if (!o)
            continue;
        const uintptr_t kp = reinterpret_cast<uintptr_t>(o);
        if (K.rel.has(kp) && K.rel.skip(kp, guid_of(o), K.relGen, now, alive_of(o)))
            continue;
        K.idxList.insert(o);
        auto &e = K.idx[o];
        if (!g_destroyLost.empty())
            destroy_late(o, e.uid, now);
        FName nm = o->GetNamePrivate();
        if (!(e.nm == nm) || e.seen == 0)
        {
            e.nm = nm;
            e.uid = guid_of(o);
            e.pid = pid_of(o);
            e.ci = cls_of(o);
            e.qgN = 0;
            e.qgAt = -100;
            e.qg.clear();
            e.nsid = proto_sid_of(o);
        }
        if (C.natqg && e.qg.empty() && e.qgN < 8 && now - e.qgAt >= 2.0)
        {
            e.qgAt = now;
            double qx = 0, qy = 0, qz = 0;
            bool hasLoc = loc_of(o, qx, qy, qz);
            if (C.natqgsafe && (!hasLoc || pooled(qx, qy)))
                ++g_qgSkip;
            else
            {
                ++e.qgN;
                bool thr = false;
                e.qg = qg_of(o, &thr);
                if (thr)
                {
                    ++g_qgThrow;
                    if (C.natqgsafe)
                        e.qgN = 8;
                    char qb[200];
                    snprintf(qb, sizeof qb, "%s vivo=%d pool=%d x=%.0f y=%.0f", w2u(o->GetName()).c_str(),
                             alive_of(o) ? 1 : 0, hasLoc && pooled(qx, qy) ? 1 : 0, qx, qy);
                    g_qgLast = qb;
                }
            }
        }
        e.seen = now;
        auto he = K.E.find(e.uid);
        e.actorGen = he != K.E.end() ? he->second.actorGen : 0;
        if (e.uid)
        {
            K.byUidAll[e.uid].push_back(o);
            // Native corpse and live actor can share the host UID. The UID
            // pick must return the live one, otherwise adoption keeps
            // choosing the stale corpse (the L1/natnpc "sem copia" path).
            auto bu = K.byUid.find(e.uid);
            if (bu == K.byUid.end() || (alive_of(o) && !alive_of(bu->second)))
            {
                K.byUid[e.uid] = o;
                K.byUidGen[e.uid] = e.actorGen;
            }
        }
        if (C.natqg && !e.qg.empty())
            K.byQg[e.qg] = o;
        if (!e.nsid.empty())
            K.byNsid[e.nsid].push_back(o);
    }
    K.rel.prune(now, 30.0);
    for (auto it = K.idx.begin(); it != K.idx.end();)
    {
        if (now - it->second.seen > 10)
            it = K.idx.erase(it);
        else
            ++it;
    }
    for (auto it = K.rowQg.begin(); it != K.rowQg.end();)
    {
        auto he = K.E.find(it->second.first);
        const bool keep = he != K.E.end() && he->second.actorGen == it->second.second && he->second.h.qg == it->first;
        it = keep ? std::next(it) : K.rowQg.erase(it);
    }
    if (g_dsOn)
        ds_refresh(&rawPawns);
}

auto rel_zero(Ent &e, UObject *me, UObject *pup, UObject *tgt) -> void
{
    if (e.relMe == me && e.relPup == pup && e.relTgt == tgt && e.relGen == K.plGen)
        return;
    std::vector<UObject *> os{me, pup, tgt};
    for (const auto &pr : K.pl)
        os.push_back(pr.second);
    for (UObject *o : os)
    {
        if (!o)
            continue;
        int32_t u = guid_of(o);
        if (u)
        {
            set_relation(e.luid, u, 0);
            set_relation(u, e.luid, 0);
        }
    }
    e.relMe = me;
    e.relPup = pup;
    e.relTgt = tgt;
    e.relGen = K.plGen;
}

// Diagnostic: the relation the local player's crosshair check reads for a copy
// (the engine's relation between the two entities, personal override and
// faction combined, and its relation level), logged when it or the zombie bit
// changes. Nothing is written.
struct RelProbe
{
    void *body = nullptr;
    double at = -100;
    int val = 0, lvl = -2, rc = -1, zomb = -1;
};
std::unordered_map<int32_t, RelProbe> g_relProbe;
int g_relProbeLog = 0;
auto rel_probe(const Ent &e, UObject *a, UObject *me, double now) -> void
{
    if (!C.natlog || !me || !a || e.luid == 0 || s2nprobe::exhausted(g_relProbeLog, 120))
        return;
    if (s2nprobe::map_full(g_relProbe.size(), 512))
        g_relProbe.clear();
    RelProbe &p = g_relProbe[e.h.uid];
    const bool same = p.body == static_cast<void *>(a);
    if (same && now - p.at < 1.0)
        return;
    p.at = now;
    int32_t v = 0;
    int lvl = -1;
    static UObject *meSeen = nullptr;
    static int32_t meGuid = 0;
    if (me != meSeen)
    {
        meSeen = me;
        meGuid = guid_of(me);
    }
    const int rc = s2rel::get(static_cast<uint32_t>(meGuid), static_cast<uint32_t>(e.luid), v, lvl);
    if (rc != 0)
    {
        v = 0;
        lvl = -1;
    }
    const int z = is_zombie_seh(a) ? 1 : 0;
    const char *why = !same ? "first" : (p.zomb != z ? "zombie" : "rel");
    if (same && p.lvl == lvl && p.val == v && p.zomb == z)
        return;
    p.body = a;
    p.val = v;
    p.lvl = lvl;
    p.rc = rc;
    p.zomb = z;
    if (g_relProbeLog >= 120)
        return;
    ++g_relProbeLog;
    char b[300];
    snprintf(b, sizeof b,
             "npc.rel_copy uid=%d nm=%s how=%s luid=%d rel=%d lvl=%d rc=%d zomb=%d host_zomb=%d host_threat=%d why=%s",
             e.h.uid, e.h.nm.c_str(), copy_how_name(e.how), e.luid, v, lvl, rc, z, (e.h.fl & kHostZombie) ? 1 : 0,
             (e.h.fl & s2n_cli::kHostFlThreat) ? 1 : 0, why);
    logl(b);
}

auto rm_off(Ent &e, UObject *a, double now, bool force) -> void;
auto rm_mode_set(Ent &e, UObject *a, double now, bool ignore) -> void;
auto rm_mode_talk(Ent &e, UObject *a, double now, bool talking) -> void;
int g_lsFar = 0, g_lsFarSkip = 0, g_lsBack = 0;
auto far_r(bool dead) -> double
{
    return s2nmc::far_keep_r(dead, cli_r(), C.natfardead);
}
auto me_dist(UObject *me, double x, double y) -> double
{
    double mx = 0, my = 0, mz = 0;
    return me && loc_of(me, mx, my, mz) ? std::hypot(x - mx, y - my) : -1.0;
}

auto is_vend_inline(UObject *a) -> bool
{
    if (!C.natvend || !a)
        return false;
    int ci = cls_of(a);
    if (ci < 0 || cls_mut(ci))
        return false;
    if (c_bool(a, STR("IsInThreat"), false))
        return false;
    if (K.vend.count(a) > 0)
        return true;
    double x = 0, y = 0, z = 0;
    if (!loc_of(a, x, y, z) || pooled(x, y))
        return false;
    const double vr2 = C.natvendr * C.natvendr;
    for (const VRow &v : vend_table())
    {
        double dx = x - v.x, dy = y - v.y;
        double h2 = dx * dx + dy * dy;
        if (h2 >= vr2)
            continue;
        double dz = z - v.z;
        if (std::fabs(dz) > 220.0)
            continue;
        double da = h2 + 4.0 * dz * dz;
        bool closer = false;
        for (UObject *o : K.idxList)
        {
            if (!o || o == a || !idx_actor_live(o) || local_garbage(o) || is_pl(o))
                continue;
            uintptr_t oa = reinterpret_cast<uintptr_t>(o);
            if (oa == g_inMe || oa == g_inPup || oa == g_inTgt)
                continue;
            int oci = cls_of(o);
            if (oci < 0 || cls_mut(oci))
                continue;
            if (!alive_of(o) || c_bool(o, STR("IsInThreat"), false))
                continue;
            double ox = 0, oy = 0, oz = 0;
            if (!loc_of(o, ox, oy, oz) || pooled(ox, oy))
                continue;
            double odx = ox - v.x, ody = oy - v.y;
            double oh2 = odx * odx + ody * ody;
            if (oh2 >= vr2)
                continue;
            double odz = oz - v.z;
            if (std::fabs(odz) > 220.0)
                continue;
            if (oh2 + 4.0 * odz * odz < da)
            {
                closer = true;
                break;
            }
        }
        if (!closer)
            return true;
    }
    return false;
}

// Copy-spawn timeouts per host NPC (back-off episode), the same timeouts counted per stat window without the log
// throttle, and the dead-copy latch that outlives the copy itself. All keyed by the entry key.
std::unordered_map<int32_t, s2n_cli::SpawnRetry> g_spawnRetry;
std::unordered_map<int32_t, int> g_spawnToWin;
std::unordered_map<int32_t, s2n_cli::DeadLatch> g_deadLatch;
int g_deadQuietN = 0;

auto take(Ent &e, UObject *a, int how, double now, UObject *me, UObject *pup, UObject *tgt) -> void
{
    if (!g_spawnRetry.empty())
        g_spawnRetry.erase(ent_key(e.h.uid, e.h.nm));
    e.body.set(a);
    e.copyActorGen = e.actorGen;
    K.own.insert(reinterpret_cast<uintptr_t>(a));
    e.dispName = look_name(e.look);
    // A fixed row (vendor, unique NPC) that keeps its native look also keeps its native, localised name.
    if (!e.dispName.empty() && !s2n_cli::fixed_row_keeps_look(C.natfixed != 0, e.h.fl, how, !e.look.empty()))
        K.nameByActor[reinterpret_cast<uintptr_t>(a)] = e.dispName;
    else
        K.nameByActor.erase(reinterpret_cast<uintptr_t>(a));
    e.luid = std::max(0, guid_of(a));
    if (e.h.uid)
        e.lastUid = e.h.uid;
    e.how = how;
    e.st = LIVE;
    e.takeAt = now;
    // A new body starts without the old one's snap back-off.
    e.teleFails = 0;
    e.teleAt = -100;
    e.deathAudio.reset();
    e.shown = false;
    e.lookDone = 0;
    e.mism = -1;
    e.reapply = 0;
    if (e.h.fl & 1 && K.deadMask.erase(dm_key(e)))
        dm_note(e, "clear", now);
    e.hh = half_height(a);
    e.hhAt = now;
    e.hhCrouch = false;
    e.hasFloor = false;
    e.floorAt = -100;
    e.hpMax = c_float(a, STR("GetMaxHP"), 0.f);
    e.ordAt = -100;
    e.ogait = 0;
    e.crouch = e.aim = false;
    e.killTry = 0;
    e.relMe = e.relPup = e.relTgt = nullptr;
    if (!(e.h.fl & 1))
        e.vl.reset();
    {
        const bool nearTable = (e.h.fl & s2n_cli::kHostFlVendor) == 0 && e.vl.relatch_ok() && is_vend_inline(a);
        e.vend = e.vl.latch(e.h.fl, nearTable);
        if (e.vend)
        {
            e.vl.anchor(e.h.x, e.h.y);
            // A vendor the local population code made inert is a vendor again.
            if (g_in.erase(reinterpret_cast<uintptr_t>(a)))
                ++g_inDrop;
        }
    }
    e.catchUp = false;
    e.lostDead = false;
    e.deadChkAt = -100;
    e.deadChkN = 0;
    e.latAt = -1;
    e.ordN = 0;
    if (e.farLost)
    {
        e.farLost = false;
        ++g_lsBack;
    }
    e.mDone[0] = e.mDone[1] = 0;
    e.reloadRetryAt[0] = e.reloadRetryAt[1] = -100;
    e.reloadRetrySeq[0] = e.reloadRetrySeq[1] = 0;
    e.reloadRetryN[0] = e.reloadRetryN[1] = 0;
    e.mbSyncRecv = -100;
    e.eqAt = e.eqChg = -100;
    e.wpnChgSince = -1;
    e.lsChkAt = e.tagChkAt = -100;
    e.wpnChk = now + 1.0;
    e.shAt = now;
    e.lsDone = -1;
    e.lsLost = false;
    e.ows = -1;
    e.cbPrev = e.h.cb;
    e.knockActive = false;
    e.knockAt = -100;
    e.kfTries = 0;
    e.kfRecTries = 0;
    e.zombFake = false;
    e.zombFakeDown = false;
    e.knockUpUntil = -100;
    e.eqWant = e.eqDead = -1;
    e.eqDeadAt = -100;
    e.eqSeen = -2;
    e.lg = LegSt{};
    e.mDefer[0] = e.mDefer[1] = 0;
    e.turnAt = e.turnTry = -100;
    e.yawHoldAt = -1;
    e.turnOk = false;
    e.lgait = 0;
    if (how == CopyHow::kAdoptHidden || how == CopyHow::kAdoptSoft || how == CopyHow::kAdoptFull)
        set_pause_anims(a, false);
    if ((how == CopyHow::kAdoptSoft || how == CopyHow::kAdoptFull) && (e.h.fl & 1))
        mute_ak(a, false);
    if (how == CopyHow::kSpawned && K.pend.isCopy && K.copyPid == 0)
    {
        if (int32_t p = pid_of(a); p > 0)
            K.copyPid = p;
    }
    if ((e.h.fl & 1) && !e.h.mut())
    {
        bool wantZ = (e.h.fl & kHostZombie) != 0;
        if (set_zombie_seh(a, wantZ))
        {
            ++g_zSyncN;
            if (C.natlog && (g_zSyncN <= 40 || g_zSyncN % 50 == 0))
                logl("npc.zombie_sync act=take uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " how=" +
                     copy_how_name(how) + " is_zombie=" + (wantZ ? "1" : "0") + " n=" + std::to_string(g_zSyncN));
        }
    }
    int sh = 0;
    bool uk = false;
    if (how == CopyHow::kAdoptSoft)
    {
        e.shown = true;
        if (!e.vend)
            ai_on(a);
    }
    else
    {
        if (how == CopyHow::kAdoptFull)
        {
            e.shown = true;
            e.brain0 = brain_st(a);
        }
        else
            set_hidden(a, true);
        if (!e.vend)
        {
            rel_zero(e, me, pup, tgt);
            sh = shooter_off(a);
            uk = unkillable(e.luid, true);
        }
        ai_on(a);
        if (how != CopyHow::kAdoptFull)
        {
            teleport(a, e.h.x, e.h.y, e.h.zg + e.hh + ((e.h.fl & 1) ? 0.0 : 50.0), e.h.yaw);
            e.kHasLast = false;
        }
    }
    if (e.shown && (e.h.fl & 1) && !e.vend)
        interaction_on(a);
    mark_cp_nw_dirty();
    e.sh0 = sh;
    e.uk0 = uk;
    e.mws0 = -1;
    e.rmAt = -100;
    e.pinHit = 0;
    e.rmPin = false;
    e.rmMode0 = -1;
    e.rmTalkRestored = false;
    e.pinWinN = 0;
    e.rmEscalate = false;
    e.rmEscStage = 0;
    e.rmEscAt = -100;
    if ((how == CopyHow::kAdoptHidden || how == CopyHow::kAdoptFull) && !e.vend)
    {
        if (UObject *bai = body_ai(e, a, now))
            mont_stop_all(bai, nullptr, 0, 0.1f);
        rm_mode_set(e, a, now, true);
    }
    rm_off(e, a, now, true);
    if (how == CopyHow::kAdoptFull)
        ++K.keptFull;
    ++K.takes;
    how == CopyHow::kSpawned ? ++K.spawns : ++K.adopt;
    bool qa = how != CopyHow::kSpawned && e.qgAd;
    if (qa)
    {
        ++K.qgAdopt;
        ++K.qgAdoptW;
    }
    char b[420];
    snprintf(b, sizeof b,
             "npc.take uid=%d nm=%s how=%s actor=%s luid=%d hh=%.0f shoot_off=%d unkill=%s vend=%d fixed_look=%d%s%s",
             e.h.uid, e.h.nm.c_str(), copy_how_name(how), lf_q(w2u(a->GetName())).c_str(), e.luid, e.hh, sh,
             how == CopyHow::kAdoptSoft || e.vend ? "untouched" : (uk ? "ok" : "fail"), e.vend ? 1 : 0,
             (e.h.fl & 256) ? 1 : 0, qa ? " qg=" : "", qa ? e.h.qg.c_str() : "");
    logl(b);
    // Ambient A-Life talkers are neither vendors nor quest guides. When the
    // host marks one talkable the copy comes from the dialog-enabled prototype,
    // so the client can open the same ambient conversation and trade dock.
    if (how == CopyHow::kSpawned && e.h.uid && !e.vend && e.h.qg.empty() && !e.h.mut() && K.ambientLog < 40)
    {
        const bool talk = (e.h.fl & kHostTalkable) != 0;
        ++K.ambientLog;
        logl("npc.ambient_puppet uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
             " sid=" + (e.h.sid.empty() ? std::string("-") : e.h.sid) + " vend=0 qg=0 talk=" + (talk ? "1" : "0") +
             " copy=" + (s2nat::talk_copy_wanted(talk, e.vend, false, false) && !g_talkSidBad ? "talk" : "plain"));
    }
    if (e.h.uid)
        nola::diag::note("L1|client|" + std::to_string(e.h.uid), "readopt", now, [&] {
            return "npc.l1_cli act=adopt uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                   " host_alive=" + ((e.h.fl & 1) ? "1" : "0") + " how=" + copy_how_name(how) +
                   " luid=" + std::to_string(e.luid) + " local_gen=" + std::to_string(K.relGen);
        });
}
int g_lsNull = 0, g_lsPool = 0, g_lsKill = 0, g_lsGive = 0, g_lsLog = 0, g_lsMax = 0;
int g_pdNear = 0, g_pdCls = 0, g_pdHp = 0, g_pdDead = 0, g_pdWorld = 0, g_pdTo = 0;
int g_eqNoFx = 0, g_eqNoFxLog = 0, g_eqOwnLog = 0, g_eqOwnFlag = -1, g_turnLog = 0;
int g_deadHoldLog = 0;
std::unordered_set<int32_t> g_eqStuck;
// Per-uid settle/cooldown for the two writers of the copy's main-hand slot.
std::unordered_map<int32_t, s2nwpn::EqGate> g_eqGate;
// Story and adopted actors keep their identity after the copy is released.
// The population layer hides everything it classifies as common, so without
// this hold a released quest actor (Hermann, the quest Pseudogiant) came back
// as an unlisted native pawn and was hidden in the middle of its scene.
struct StoryHold
{
    int32_t uid = 0;
    std::string qg;
    FName nm{};
};
std::unordered_map<uintptr_t, StoryHold> g_storyHold;
std::unordered_map<int32_t, std::string> g_storyQg;
auto story_hold_remember(Ent &e) -> void
{
    // 256 is the host's fixed-look flag (vendors and unique story looks);
    // those actors exist for their look and must survive a release unhidden.
    const bool quest = (e.h.fl & 256) != 0 || !e.h.qg.empty();
    if (!quest && e.how != CopyHow::kAdoptFull)
        return;
    UObject *a = e.body.get();
    if (!a || local_garbage(a))
        return;
    StoryHold &h = g_storyHold[reinterpret_cast<uintptr_t>(a)];
    h.uid = e.h.uid;
    h.qg = e.h.qg;
    h.nm = a->GetNamePrivate();
    if (e.h.uid && !e.h.qg.empty())
        g_storyQg[e.h.uid] = e.h.qg;
}
auto story_hold_clear() -> void
{
    g_storyHold.clear();
    g_storyQg.clear();
}
int g_leapSnapLog = 0;
int g_wpnStripLog = 0;
// What the copy looked like when it was killed, so the settled-body check can
// tell a ragdoll that was thrown from a copy that was never at the death spot,
// and a one-second trace of how the body moved after the kill.
struct DeadKill
{
    void *body = nullptr; // identity only, never dereferenced
    uint32_t gen = 0;
    double at = 0;
    bool havePos = false;
    double px = 0, py = 0, pz = 0; // copy position at the kill
    double hx = 0, hy = 0, hz = 0; // host corpse the copy was killed for
    double hostSpd = 0, copySpd = 0;
    double lat = 0;
    double lt = 0, lx = 0, ly = 0, lz = 0; // last trace sample
    double nextAt = 0, vmax = 0, vmaxAt = 0;
    int n = 0;
    int moved = 0; // 1 once the body was moved back, 2 once that was confirmed
    bool traced = false;
};
std::unordered_map<int32_t, DeadKill> g_deadKill;
double g_deadLat = -1.0; // smoothed order-to-motion latency, seconds
int g_deadTraceLog = 0, g_deadMoveLog = 0;
int g_kF = 0, g_kW = 0, g_kS = 0, g_kFail = 0, g_kTake = 0, g_kRel = 0, g_kMaxN = 0, g_kPush = 0;
int g_kPin = 0, g_kPinFail = 0, g_kNoAnim = 0, g_kEqNoAnim = 0, g_mEqHold = 0;
double g_kUs = 0, g_kUsMax = 0, g_kLast = -1;
bool g_kAny = false;
auto wr_v3_seh(uint8_t *p, double x, double y, double z) -> bool
{
    __try
    {
        auto *q = reinterpret_cast<double *>(p);
        q[0] = x;
        q[1] = y;
        q[2] = z;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
int g_mbRoot = 0, g_mbRootOff = 0;
// Drops the movement state of a body that is about to die. A mutant caught
// mid-lunge keeps ~900 cm/s in CharacterMovement and the death impulse turns
// that charge into a ragdoll launch, so the corpse lands metres away from the
// spot the host actor died on. Stop the controller and zero the cached
// velocities first, then kill without an impulse.
auto stop_death_velocity(UObject *a) -> bool
{
    if (!a)
        return false;
    bool ok = false;
    if (UObject *ctl = obj_at(a, STR("Controller")))
    {
        Call c(ctl, STR("StopMovement"));
        ok = c.run() || ok;
    }
    UObject *cmc = obj_at(a, STR("CharacterMovement"));
    if (!cmc)
        return ok;
    auto *b = reinterpret_cast<uint8_t *>(cmc);
    const int orv = off_of(cmc, STR("RequestedVelocity"));
    const int ov = off_of(cmc, STR("Velocity"));
    const int ob = off_of(cmc, STR("bHasRequestedVelocity"));
    if (orv >= 0)
        ok = wr_v3_seh(b + orv, 0.0, 0.0, 0.0) || ok;
    if (ov >= 0)
        ok = wr_v3_seh(b + ov, 0.0, 0.0, 0.0) || ok;
    if (ob >= 0)
    {
        const int v = rd_u8_seh(b + ob);
        if (v >= 0)
            ok = wr_u8_seh(b + ob, v & ~1) || ok;
    }
    return ok;
}
auto root_lock(Ent &e, UObject *a, bool on) -> void
{
    if (!on && e.rms0 < 0)
        return;
    int o = a ? off_of(a, STR("AnimRootMotionTranslationScale")) : -1;
    if (o < 0)
    {
        e.rms0 = -1;
        return;
    }
    auto *b = reinterpret_cast<uint8_t *>(a) + o;
    if (on)
    {
        if (e.rms0 < 0)
            e.rms0 = rd_f_seh(b);
        if (rd_f_seh(b) != 0.f && wr_f_seh(b, 0.f))
            ++g_mbRoot;
    }
    else
    {
        if (wr_f_seh(b, e.rms0))
            ++g_mbRootOff;
        e.rms0 = -1;
    }
}
int g_rmN = 0, g_rmHit = 0, g_rmLog = 0;
auto rm_off(Ent &e, UObject *a, double now, bool force) -> void
{
    if (!C.natrmoff || e.vend || e.how == CopyHow::kAdoptSoft || !a)
        return;
    if (!force && now - e.rmAt < 1.0)
        return;
    e.rmAt = now;
    e.rmPin = true;
    root_lock(e, a, true);
    if (UObject *mw = obj_at(a, STR("MotionWarpingComponent")))
    {
        Call r(mw, STR("RemoveAllWarpTargets"));
        r.run();
        Call d(mw, STR("DisableAllRootMotionModifiers"));
        d.run();
    }
    ++g_rmN;
}
auto rm_mode_set(Ent &e, UObject *a, double now, bool ignore) -> void
{
    if (!a)
    {
        if (!ignore)
        {
            e.rmMode0 = -1;
            e.rmTalkRestored = false;
        }
        return;
    }
    UObject *ai = body_ai(e, a, now);
    if (!ai)
    {
        if (!ignore)
        {
            e.rmMode0 = -1;
            e.rmTalkRestored = false;
        }
        return;
    }
    int orm = off_of(ai, STR("RootMotionMode"));
    if (orm < 0)
    {
        if (!ignore)
        {
            e.rmMode0 = -1;
            e.rmTalkRestored = false;
        }
        return;
    }
    auto *p = reinterpret_cast<uint8_t *>(ai) + orm;
    if (ignore)
    {
        int cur = rd_u8_seh(p);
        if (cur < 0)
            return;
        if (e.rmMode0 < 0)
            e.rmMode0 = cur;
        if (cur != static_cast<int>(ERootMotionMode::Ignore) &&
            wr_u8_seh(p, static_cast<uint8_t>(ERootMotionMode::Ignore)))
        {
            ++K.rmModeSet;
            static int s_rmSetLog = 0;
            if (C.natlog && s_rmSetLog < 40)
            {
                ++s_rmSetLog;
                char b[240];
                snprintf(b, sizeof b, "npc.rm_mode uid=%d nm=%s how=%s rm_from=%s rm_to=ignore", e.h.uid,
                         e.h.nm.c_str(), copy_how_name(e.how), root_motion_mode_name(cur));
                logl(b);
            }
        }
    }
    else if (e.rmMode0 >= 0)
    {
        int want = e.rmMode0;
        int cur = rd_u8_seh(p);
        if (cur != want && wr_u8_seh(p, (uint8_t)want))
        {
            ++K.rmModeRest;
            static int s_rmRestLog = 0;
            if (C.natlog && s_rmRestLog < 40)
            {
                ++s_rmRestLog;
                char b[240];
                snprintf(b, sizeof b, "npc.rm_mode act=restore uid=%d nm=%s how=%s rm_from=%s rm_to=%s", e.h.uid,
                         e.h.nm.c_str(), copy_how_name(e.how), root_motion_mode_name(cur), root_motion_mode_name(want));
                logl(b);
            }
        }
        e.rmMode0 = -1;
        e.rmTalkRestored = false;
    }
}
auto rm_mode_talk(Ent &e, UObject *a, double now, bool talking) -> void
{
    if (!a || e.vend || (e.how != CopyHow::kAdoptHidden && e.how != CopyHow::kAdoptFull))
        return;
    if (talking)
    {
        if (e.rmMode0 >= 0 && !e.rmTalkRestored)
        {
            UObject *ai = body_ai(e, a, now);
            int orm = ai ? off_of(ai, STR("RootMotionMode")) : -1;
            if (orm >= 0 && wr_u8_seh(reinterpret_cast<uint8_t *>(ai) + orm, (uint8_t)e.rmMode0))
            {
                e.rmTalkRestored = true;
                ++K.rmModeRest;
            }
        }
    }
    else if (e.rmTalkRestored || e.rmMode0 < 0)
    {
        e.rmTalkRestored = false;
        rm_mode_set(e, a, now, true);
    }
}
auto kin_release(Ent &e) -> void
{
    e.kHasLast = false;
    e.hasFloor = false;
    e.floorAt = -100;
    if (!e.kOn)
        return;
    e.kOn = false;
    e.kAt = -1;
    e.kmt = -1;
    e.kvx = e.kvy = e.kvz = 0;
    ++g_kRel;
    mark_cp_nw_dirty();
    UObject *a = e.body.get();
    if (!e.rmPin)
        root_lock(e, a, false);
    if (!a)
    {
        e.kmws0 = -1;
        return;
    }
    if (UObject *cmc = obj_at(a, STR("CharacterMovement")))
    {
        auto *b = reinterpret_cast<uint8_t *>(cmc);
        int o = off_of(cmc, STR("MaxWalkSpeed"));
        if (o >= 0 && e.kmws0 > 0)
            wr_f_seh(b + o, e.kmws0);
        int ob = off_of(cmc, STR("bHasRequestedVelocity"));
        if (ob >= 0)
        {
            int v = rd_u8_seh(b + ob);
            if (v >= 0)
                wr_u8_seh(b + ob, v & ~1);
        }
    }
    e.kmws0 = -1;
}
auto host_hid(const Ent &e) -> bool
{
    return C.npcvis && (e.h.fl & kHostHid) != 0;
}

// Host hide/removal sweep for world actors that are not our copy (the
// native NPC the client world still has, or the stale corpse left by the
// save). The host bit only reaches copies; this keeps the native actor in
// sync without destroying a corpse that still carries loot.
auto local_garbage(UObject *r) -> bool;
auto hide_local_uid(int32_t uid, UObject *me, UObject *pup, UObject *tgt) -> void
{
    if (!uid || !C.npcvis)
        return;
    if (K.hidLocal.count(uid))
        return;
    auto it = K.byUid.find(uid);
    UObject *r = it == K.byUid.end() ? nullptr : it->second;
    if (!r || r == me || r == pup || r == tgt || is_ours(r) || local_garbage(r) || is_pl(r))
    {
        ++K.hideSweepMiss;
        return;
    }
    WRef w;
    w.set(r);
    if (!w.get())
    {
        ++K.hideSweepMiss;
        return;
    }
    if (prop_bool(r, STR("bHidden"), false))
    {
        ++K.hideSweepMiss;
        return;
    }
    K.hidLocal[uid] = w;
    set_hidden(r, true);
    ++K.hideSweep;
    nola::diag::note("NAT|hide|" + std::to_string(uid), "local_hidden", now_s(), [&] {
        return "npc.hide_local act=hidden uid=" + std::to_string(uid) + " actor=" + lf_q(w2u(r->GetName()));
    });
}

// A live body for this host UID may coexist with one or more native
// corpses of the previous life. Hide the corpses (loot stays) so a single
// body is visible and adoption never alternates between dead and alive.
auto hide_stale_corpses(int32_t uid, UObject *keep, UObject *me, UObject *pup, UObject *tgt) -> int
{
    if (!uid)
        return 0;
    auto it = K.byUidAll.find(uid);
    if (it == K.byUidAll.end())
        return 0;
    int n = 0;
    for (UObject *o : it->second)
    {
        if (!o || o == keep || o == me || o == pup || o == tgt || is_ours(o) || !idx_actor_live(o) ||
            local_garbage(o) || is_pl(o))
            continue;
        if (alive_of(o) || prop_bool(o, STR("bHidden"), false))
            continue;
        set_hidden(o, true);
        ++n;
    }
    if (n)
        ++K.staleDead;
    return n;
}

auto unhide_local_uid(int32_t uid) -> void
{
    auto it = K.hidLocal.find(uid);
    if (it == K.hidLocal.end())
        return;
    UObject *r = it->second.get();
    K.hidLocal.erase(it);
    if (!r || is_ours(r) || !alive_of(r))
        return;
    set_hidden(r, false);
    ++K.unhideSweep;
    nola::diag::note("NAT|hide|" + std::to_string(uid), "local_shown", now_s(), [&] {
        return "npc.hide_local act=shown uid=" + std::to_string(uid) + " actor=" + lf_q(w2u(r->GetName()));
    });
}
auto vis_log(const Ent &e, const char *what) -> void
{
    ++g_visN;
    if (g_visN > 40 && g_visN % 50 != 0)
        return;
    char b[300];
    snprintf(b, sizeof b, "npc.vis_cli uid=%d nm=%s how=%s what=%s n=%d", e.h.uid, e.h.nm.c_str(), copy_how_name(e.how),
             lf_q(what).c_str(), g_visN);
    logl(b);
}
auto vend_seat(Ent &e, UObject *a, bool on) -> void
{
    if (!on && !e.vSeat)
        return;
    if (!a)
    {
        e.vSeat = false;
        return;
    }
    if (UObject *ai = anim_of(prop_obj(a, STR("Mesh"))))
    {
        if (const SeatFields *sf = seat_fields_of(ai))
            seat_write_seh(ai, sf, on);
    }
    e.vSeat = on;
}

auto vend_sit(Ent &e, UObject *a, bool on) -> void
{
    if (on == e.vSit)
        return;
    if (!a)
    {
        e.vSit = false;
        return;
    }
    if (on)
    {
        if (UObject *t = prop_obj(a, STR("AITickComponent")))
            c_set_bool(t, STR("SetComponentTickEnabled"), STR("bEnabled"), false);
        c_set_bool(a, STR("TogglePathFollowingComponent"), STR("bEnable"), false);
    }
    else
        ai_on(a);
    e.vSit = on;
}

auto vend_restore_all(Ent &e, UObject *a) -> void
{
    vend_seat(e, a, false);
    vend_sit(e, a, false);
    e.vHand.reset();
}
// An adopted vendor the host no longer flags as a vendor, and that is either in
// a threat state or has walked away from its post, is an ordinary NPC again:
// vendor mode ends for this life and the entry gets the setup a full adoption
// gets at take (relations, shooter, unkillable, AI), so orders, kinematics and
// the kill paths drive it from now on.
auto vend_tick(Ent &e, UObject *a, double now, UObject *me, UObject *pup, UObject *tgt) -> void
{
    if (!e.vend)
        return;
    const bool trading = e.vHand.talking || (me && K.talkTo == a) || s2m_lock_vend_trade_open() || s2m_lock_in_vendor();
    const int how0 = e.how;
    const double disp = e.vl.anchored ? std::hypot(e.h.x - e.vl.ax, e.h.y - e.vl.ay) : 0.0;
    if (!e.vl.step(e.vend, e.how, e.h.fl, e.h.x, e.h.y, trading, now))
        return;
    vend_restore_all(e, a);
    e.brain0 = brain_st(a);
    rel_zero(e, me, pup, tgt);
    e.sh0 = shooter_off(a);
    e.uk0 = unkillable(e.luid, true);
    ai_on(a);
    if (e.shown && (e.h.fl & 1))
        interaction_on(a);
    if (UObject *bai = body_ai(e, a, now))
        mont_stop_all(bai, nullptr, 0, 0.1f);
    rm_mode_set(e, a, now, true);
    rm_off(e, a, now, true);
    if (e.how == CopyHow::kAdoptFull && how0 != CopyHow::kAdoptFull)
        ++K.keptFull;
    e.kHasLast = false;
    e.ordAt = -100;
    e.snapSince = -1;
    ++K.vendPromoted;
    char b[260];
    snprintf(b, sizeof b, "npc.vend_promote uid=%d nm=%s from=%s to=%s why=%s disp_cm=%.0f host_fl=%u", e.h.uid,
             e.h.nm.c_str(), copy_how_name(how0), copy_how_name(e.how),
             (e.h.fl & s2n_cli::kHostFlThreat) ? "threat" : "moved", disp, e.h.fl);
    logl(b);
}

// Every model destroy goes through here. XDestroyModel tears the actor down
// inside the call and names the unit by a bare id with no generation (the same
// id has been seen on different host NPCs seconds apart), so a request only
// queues; destroy_drain() issues it on a later tick, after re-checking that the
// copy's own actor still resolves and still carries the id. A request with no
// actor is dropped: the game already dropped the unit, and an id-only destroy
// would hit whoever holds the slot now.
struct DestroyData
{
    WRef r;
    int32_t hostUid = 0;
    uint32_t gen = 0;
    double killAt = 0;
    const char *why = "";
};
s2ndestroy::Queue<DestroyData> g_destroyQ;
int g_destroyLog = 0, g_destroySkipLog = 0;
auto destroy_skip_log(const char *src, s2ndestroy::Skip why, int32_t luid, int32_t uid, uint32_t gen, double qAge)
    -> void
{
    ++g_destroySkipLog;
    if (!C.natlog || (g_destroySkipLog > 100 && g_destroySkipLog % 10 != 0))
        return;
    char b[260];
    snprintf(b, sizeof b, "npc.destroy_skip why=%s src=%s luid=%d uid=%d gen=%u q_age_s=%.2f n=%d",
             s2ndestroy::skip_name(why), src, luid, uid, gen, qAge, g_destroySkipLog);
    logl(b);
}
auto destroy_model(int32_t luid, UObject *a, const Ent *e, const char *why) -> void
{
    const double now = now_s();
    const bool haveActor = a && !local_garbage(a);
    DestroyData d;
    if (haveActor)
        d.r.set(a);
    d.hostUid = e ? e->h.uid : 0;
    d.gen = e ? e->actorGen : 0;
    d.killAt = e ? e->killAt : 0;
    d.why = why;
    const s2ndestroy::Skip s = g_destroyQ.push(luid, reinterpret_cast<uintptr_t>(a), d.gen, haveActor, d, now);
    if (s != s2ndestroy::Skip::None)
    {
        if (s == s2ndestroy::Skip::NoActor)
            g_destroyLost.note(luid, now);
        destroy_skip_log(why, s, luid, d.hostUid, d.gen, 0.0);
        return;
    }
    // Stop what the copy is still doing now; the destroy itself waits.
    if (alive_of(a))
        stop_death_velocity(a);
}

// An actor of the copy prototype that no copy owns and that carries the id of
// a copy lost without an actor is that copy's leftover unit: queue its destroy.
auto destroy_late(UObject *o, int32_t luid, double now) -> void
{
    if (g_destroyLost.empty() || !o || luid <= 0 || !g_destroyLost.has(luid))
        return;
    if (K.copyPid <= 0 || pid_of(o) != K.copyPid || is_ours(o) || local_garbage(o))
        return;
    if (!g_destroyLost.take(luid, now))
        return;
    set_hidden(o, true);
    interaction_off(o);
    mute_ak(o, true);
    if (C.natlog)
        logl("npc.destroy_late luid=" + std::to_string(luid) + " found=1");
    destroy_model(luid, o, nullptr, "late");
}

// Issues the queued destroys that are due: at most s2ndestroy::kPerTick per
// tick, never during a teleport settle, each only if the copy's actor still
// resolves and still carries the id.
auto destroy_drain(double now, double holdUntil) -> void
{
    if (g_destroyQ.pending() == 0 || now < holdUntil)
        return;
    g_destroyQ.drain(
        now,
        [&](const s2ndestroy::Item<DestroyData> &it) -> s2ndestroy::Skip {
            UObject *a = it.data.r.get();
            const bool ok = a && !local_garbage(a);
            const int32_t id = ok ? guid_of(a) : 0;
            const s2ndestroy::Skip s = s2ndestroy::resolve_verdict(ok, id, it.luid);
            if (s != s2ndestroy::Skip::None)
            {
                destroy_skip_log(it.data.why, s, it.luid, it.data.hostUid, it.data.gen, now - it.at);
                return s;
            }
            if (C.natlog && (g_destroyLog < 200 || g_destroyLog % 10 == 0))
            {
                const uintptr_t ad = reinterpret_cast<uintptr_t>(a);
                const double age = it.data.killAt > 0 ? now - it.data.killAt : -1.0;
                UClass *k = a->GetClassPrivate();
                UObject *mesh = prop_obj(a, STR("Mesh"));
                UObject *ai = mesh ? anim_of(mesh) : nullptr;
                UObject *mt = ai ? mont_cur(ai) : nullptr;
                const int rag = mesh ? (c_bool(mesh, STR("IsAnySimulatingPhysics"), false) ? 1 : 0) : -1;
                char b[520];
                snprintf(b, sizeof b,
                         "npc.destroy_model why=%s luid=%d uid=%d resolved=1 gen=%u cls=%s alive=%d hidden=%d "
                         "rag=%d mont=%s loot_bound=%d loot_busy=%d dead_age_s=%.1f q_age_s=%.2f pend=%zu n=%d",
                         it.data.why, it.luid, it.data.hostUid, it.data.gen, k ? lf_q(w2u(k->GetName())).c_str() : "-",
                         alive_of(a) ? 1 : 0, prop_bool(a, STR("bHidden"), false) ? 1 : 0, rag,
                         mt ? lf_q(w2u(mt->GetName())).c_str() : "-", g_clown.count(ad) ? 1 : 0,
                         s2m_items_corpse_busy(static_cast<uint64_t>(ad)) ? 1 : 0, age, now - it.at,
                         g_destroyQ.pending(), g_destroyLog);
                logl(b);
            }
            ++g_destroyLog;
            cc_uid(g_ai2, STR("CustomConsoleManagerAI2"), STR("XDestroyModel"), STR("UID"), it.luid);
            return s2ndestroy::Skip::None;
        },
        [&](const s2ndestroy::Item<DestroyData> &it, s2ndestroy::Skip s) {
            destroy_skip_log(it.data.why, s, it.luid, it.data.hostUid, it.data.gen, now - it.at);
        });
}

auto release(Ent &e, const char *why, double now) -> void
{
    story_hold_remember(e);
    if (e.h.uid)
        g_eqGate.erase(e.h.uid);
    kin_release(e);
    mark_cp_nw_dirty();
    UObject *a = e.body.get();
    look_budget_forget(a);
    vend_restore_all(e, a);
    e.heldPropN = 0;
    for (auto &hp : e.heldProps)
        hp = WRef{};
    e.hitRx = {};
    e.hitDoneHas = false;
    e.hitDoneSeq = 0;
    if (e.rmPin)
    {
        e.rmPin = false;
        root_lock(e, a, false);
    }
    rm_mode_set(e, a, now, false);
    e.rmAt = -100;
    e.pinHit = 0;
    e.pinWinN = 0;
    e.rmEscalate = false;
    e.rmEscStage = 0;
    e.rmEscAt = -100;
    if (a && e.frcThr)
    {
        if (uint8_t *S = ai_s_of(a))
        {
            thr_mark(S, false);
            stsrc_clear(e, a, S);
            wr_u8_seh(S + 0x1ad, 0);
        }
    }
    thr_unmark(e);
    e.frcThr = false;
    if (a && e.covSrc)
    {
        if (uint8_t *S = ai_s_of(a))
            cover_clear(e, a, S);
    }
    cov_unmark(e);
    if (a && e.covMm0 >= 0)
        cover_mode(e, a, false);
    e.covMm0 = -1;
    if (a && (e.st == DEAD || e.how == 1 || e.how == 2))
    {
        if (set_zombie_seh(a, false))
            ++g_zClrN;
    }
    if (a && e.how == 4)
    {
        if (e.st != DEAD)
        {
            unkillable(e.luid, false);
            shooter_on(a);
            ai_on(a);
            interaction_on(a);
            if (e.crouch)
                state_tag(e.luid, 1024, false);
            if (e.aim)
                state_tag(e.luid, 8192, false);
            e.crouch = e.aim = false;
            if (e.mws0 > 0)
                if (UObject *cmc = prop_obj(a, STR("CharacterMovement")))
                {
                    int o = off_of(cmc, STR("MaxWalkSpeed"));
                    if (o >= 0)
                        wr_f_seh(reinterpret_cast<uint8_t *>(cmc) + o, e.mws0);
                }
            if (UObject *bc = brain_of(a))
                if (!c_bool(bc, STR("IsRunning"), true))
                {
                    Call c(bc, STR("RestartLogic"));
                    c.run();
                }
        }
        K.own.erase(reinterpret_cast<uintptr_t>(a));
        ++K.keptRel;
    }
    else if (a && e.how == 3)
    {
        if (e.st != DEAD)
            interaction_on(a);
        K.own.erase(reinterpret_cast<uintptr_t>(a));
    }
    else if (a)
    {
        if (!e.vend)
            unkillable(e.luid, false);
        std::string wq = e.how == 2 && C.natqg ? qg_of(a) : std::string();
        if (!wq.empty())
        {
            ++K.qgKeep;
            logl("npc.qg_spare actor=" + lf_q(w2u(a->GetName())) + " luid=" + std::to_string(e.luid) + " qg=" + wq);
        }
        if (e.how == CopyHow::kSpawned && wq.empty())
        {
            set_hidden(a, true);
            interaction_off(a);
            mute_ak(a, true);
            if (!e.luid)
            {
                if (!local_garbage(a))
                    Call(a, STR("K2_DestroyActor")).run();
                K.own.erase(reinterpret_cast<uintptr_t>(a));
            }
            else
            {
                destroy_model(e.luid, a, &e, "release");
                Grave g;
                g.r.set(a);
                g.luid = e.luid;
                g.hostUid = e.h.uid;
                g.actorGen = e.actorGen;
                g.at = now;
                g.step = 0;
                g.spawned = true;
                K.graves.push_back(g);
            }
        }
        else
        {
            set_hidden(a, true);
            K.own.erase(reinterpret_cast<uintptr_t>(a));
        }
    }
    else if (e.body.raw)
        K.own.erase(reinterpret_cast<uintptr_t>(e.body.raw));
    if (a && C.natdeadpos && e.st == DEAD && (e.how == CopyHow::kAdoptSoft || e.how == CopyHow::kAdoptFull) &&
        !s2nmc::released_dead_visible(e.how, true))
        set_hidden(a, true);
    char b[240];
    snprintf(b, sizeof b, "npc.release uid=%d nm=%s how=%s why=%s disp=%s", e.h.uid, e.h.nm.c_str(),
             copy_how_name(e.how), lf_q(why).c_str(),
             e.how == CopyHow::kSpawned
                 ? "destroy_model"
                 : (e.how == CopyHow::kAdoptSoft
                        ? "stay_visible"
                        : (e.how == CopyHow::kAdoptFull ? "stay_visible_restore" : "hide_back")));
    if (e.st == LIVE || e.st == DEAD)
        logl(b);
    g_deadKill.erase(e.h.uid ? e.h.uid : e.lastUid);
    cov_unmark(e);
    bown_erase_actor(reinterpret_cast<uintptr_t>(a ? a : e.body.raw));
    K.nameByActor.erase(reinterpret_cast<uintptr_t>(a ? a : e.body.raw));
    e.body.reset();
    e.st = NONE;
    e.shown = false;
    e.deathAudio.reset();
    e.luid = 0;
    e.copyActorGen = 0;
    e.knockActive = false;
    e.knockAt = -100;
    e.kfTries = 0;
    e.kfRecTries = 0;
    e.zombFake = false;
    e.zombFakeDown = false;
    e.knockUpUntil = -100;
    e.eqWant = e.eqDead = -1;
    e.eqDeadAt = -100;
    e.wpnChgSince = -1;
    e.mbSyncRecv = -100;
    e.lsChkAt = e.tagChkAt = -100;
    e.lsLost = false;
}

// Natives hidden as dead corpses on behalf of a host record. Keyed by object
// index; WRef::get() rejects a recycled index, so a stale entry never matches.
auto nat_track_hidden_dead(UObject *o, int32_t uid, uint32_t actorGen) -> void
{
    NatHiddenDead &h = g_natHiddenDead[o->GetInternalIndex()];
    h.r.set(o);
    h.uid = uid;
    h.actorGen = actorGen;
}

auto nat_hidden_dead(UObject *o, int32_t uid, uint32_t actorGen) -> bool
{
    auto it = g_natHiddenDead.find(o->GetInternalIndex());
    return it != g_natHiddenDead.end() && it->second.r.get() == o && it->second.uid == uid &&
           it->second.actorGen == actorGen;
}

// Distance from the copy's position at the kill to the host corpse now, and
// the tolerance it is held to. False when this body has no kill record.
auto dead_spot(const Ent &e, double &distCm, double &tolCm, bool *okOut = nullptr) -> bool
{
    auto it = g_deadKill.find(e.h.uid ? e.h.uid : e.lastUid);
    if (it == g_deadKill.end())
        return false;
    const DeadKill &dk = it->second;
    if (!dk.havePos || dk.body != static_cast<void *>(e.body.raw) || dk.gen != e.actorGen)
        return false;
    const double spd = std::max(dk.hostSpd, dk.copySpd);
    distCm = std::hypot(dk.px - e.h.x, dk.py - e.h.y);
    tolCm = s2ndead::kill_spot_tol_cm(e.h.mut(), e.hh, spd, dk.lat);
    if (okOut)
        *okOut = s2ndead::kill_spot_ok(e.h.mut(), e.hh, spd, dk.lat, distCm, dk.pz - (e.h.zg + e.hh));
    return true;
}

// Moves a settled corpse back onto the host corpse with its pose kept: every
// physics body of the mesh and the actor are shifted by the same offset. The
// caller re-measures after the engine has synced and rebuilds the copy if the
// body is still away.
auto dead_move_back(Ent &e, UObject *a, double now) -> bool
{
    UObject *mesh = prop_obj(a, STR("Mesh"));
    double cx = 0, cy = 0, cz = 0;
    s2ndead::Measured kind = s2ndead::Measured::Pelvis;
    bool pose = pelvis_of(a, cx, cy, cz);
    if (!pose && head_of(a, cx, cy, cz))
    {
        pose = true;
        kind = s2ndead::Measured::Head;
    }
    if (!pose && loc_of(a, cx, cy, cz))
    {
        pose = true;
        kind = s2ndead::Measured::ActorOrigin;
    }
    double ax = 0, ay = 0, az = 0;
    if (!mesh || !pose || !loc_of(a, ax, ay, az))
        return false;
    const double dx = e.h.x - cx, dy = e.h.y - cy;
    const double dz = s2ndead::move_dz_cm(cz, s2ndead::lying_target_z(e.h.zg, e.hh, kind));
    double mx = 0, my = 0, mz = 0;
    bool bodies = false;
    {
        Call gc(mesh, STR("K2_GetComponentLocation"));
        if (gc.run() && gc.rv(mx, my, mz))
        {
            Call sp(mesh, STR("SetAllPhysicsPosition"));
            sp.vec(STR("NewPos"), mx + dx, my + dy, mz + dz);
            bodies = sp.run();
        }
    }
    Call sa(a, STR("K2_SetActorLocation"));
    sa.vec(STR("NewLocation"), ax + dx, ay + dy, az + dz).bl(STR("bSweep"), false).bl(STR("bTeleport"), true);
    const bool actor = sa.run();
    // Bodies that went to sleep where they were thrown stay in the air after a
    // position change unless they are woken.
    if (bodies)
    {
        Call wk(mesh, STR("WakeAllRigidBodies"));
        wk.run();
    }
    if (C.natlog && g_deadMoveLog < 40)
    {
        ++g_deadMoveLog;
        char mb[300];
        snprintf(mb, sizeof mb,
                 "npc.deadpos_move act=move_back uid=%d nm=%s how=%s dx_cm=%.0f dy_cm=%.0f dz_cm=%.0f bodies=%d "
                 "actor=%d%s",
                 e.h.uid, e.h.nm.c_str(), copy_how_name(e.how), dx, dy, dz, bodies ? 1 : 0, actor ? 1 : 0,
                 ST().c_str());
        logl(mb);
    }
    return bodies || actor;
}

// Decides what the settled-body check does with a corpse that needs
// correcting: move it back once when it died at the right place, otherwise
// rebuild it. Returns true when the body was moved.
auto dead_try_move(Ent &e, UObject *a, bool misplaced, bool upStill, double now) -> bool
{
    s2ndead::Verdict v;
    v.misplaced = misplaced;
    v.upStill = upStill;
    double spotCm = 0, spotTol = 0;
    v.haveSpot = dead_spot(e, spotCm, spotTol, &v.spotOk);
    auto it = g_deadKill.find(e.h.uid ? e.h.uid : e.lastUid);
    v.moved = it != g_deadKill.end() && it->second.moved != 0;
    if (s2ndead::settle_act(v) != s2ndead::Act::Move)
        return false;
    if (!dead_move_back(e, a, now))
        return false;
    it->second.moved = 1;
    e.hgtLog = 0;
    e.deadChkAt = now + 0.6;
    return true;
}

// The body was moved back and measured again: say whether it stayed.
auto dead_move_settled(Ent &e, double dch, bool misplaced) -> void
{
    auto it = g_deadKill.find(e.h.uid ? e.h.uid : e.lastUid);
    if (it == g_deadKill.end() || it->second.moved != 1)
        return;
    it->second.moved = misplaced ? 1 : 2;
    if (misplaced || !C.natlog || g_deadMoveLog >= 40)
        return;
    ++g_deadMoveLog;
    char mb[220];
    snprintf(mb, sizeof mb, "npc.deadpos_move_ok uid=%d nm=%s dist_cm=%.0f%s", e.h.uid, e.h.nm.c_str(), dch,
             ST().c_str());
    logl(mb);
}

// One-second trace of the copy after the kill: how fast it moved, so a ragdoll
// that is thrown shows its launch (speed, direction, when) in a single line.
auto dead_launch_trace(Ent &e, UObject *a, double now) -> void
{
    auto it = g_deadKill.find(e.h.uid ? e.h.uid : e.lastUid);
    if (it == g_deadKill.end())
        return;
    DeadKill &dk = it->second;
    if (dk.traced || !dk.havePos || dk.body != static_cast<void *>(a) || now < dk.nextAt)
        return;
    dk.nextAt = now + 0.1;
    double x = 0, y = 0, z = 0;
    if (!loc_of(a, x, y, z))
        return;
    if (dk.n == 0)
    {
        dk.lt = dk.at;
        dk.lx = dk.px;
        dk.ly = dk.py;
        dk.lz = dk.pz;
    }
    const double v = s2ndead::sample_speed_cm_s(
        std::sqrt((x - dk.lx) * (x - dk.lx) + (y - dk.ly) * (y - dk.ly) + (z - dk.lz) * (z - dk.lz)), now - dk.lt);
    if (v > dk.vmax)
    {
        dk.vmax = v;
        dk.vmaxAt = now - dk.at;
    }
    dk.lt = now;
    dk.lx = x;
    dk.ly = y;
    dk.lz = z;
    ++dk.n;
    if (now - dk.at < 1.0)
        return;
    dk.traced = true;
    if (!C.natlog || g_deadTraceLog >= 40)
        return;
    ++g_deadTraceLog;
    UObject *mesh = prop_obj(a, STR("Mesh"));
    const bool rag = mesh ? c_bool(mesh, STR("IsAnySimulatingPhysics"), false) : false;
    char tb[420];
    snprintf(tb, sizeof tb,
             "npc.dead_trace uid=%d nm=%s how=%s mut=%d host_v=%.0f copy_v=%.0f lat_s=%.2f spot_cm=%.0f moved_cm=%.0f "
             "dz_cm=%.0f vmax_cm_s=%.0f vmax_at_s=%.2f n=%d rag=%d alive=%d%s",
             e.h.uid, e.h.nm.c_str(), copy_how_name(e.how), e.h.mut() ? 1 : 0, dk.hostSpd, dk.copySpd, dk.lat,
             std::hypot(dk.px - dk.hx, dk.py - dk.hy), std::sqrt((x - dk.px) * (x - dk.px) + (y - dk.py) * (y - dk.py)),
             z - dk.pz, dk.vmax, dk.vmaxAt, dk.n, rag ? 1 : 0, alive_of(a) ? 1 : 0, ST().c_str());
    logl(tb);
}

auto dead_remake(Ent &e, UObject *a, double dch, double now) -> void
{
    if (e.body.raw && (e.copyActorGen == 0 || e.actorGen == 0 || e.copyActorGen != e.actorGen))
    {
        release(e, "deadpos_stale_gen", now);
        return;
    }
    int how = e.how;
    ++e.deadRm;
    ++K.deadRemade;
    if (e.h.uid || e.lastUid)
    {
        if (K.deadMask.erase(dm_key(e)))
            dm_note(e, "clear", now);
    }
    char b[420];
    double spotCm = -1.0, spotTol = -1.0;
    const bool spotKnown = dead_spot(e, spotCm, spotTol);
    snprintf(b, sizeof b,
             "npc.deadpos_remake act=remake uid=%d nm=%s how=%s dist_cm=%.0f tol_cm=%.0f n=%d host_alive=%d hp=%.1f "
             "corpse=%.0f,%.0f,%.0f copy_age_s=%.1f spot_cm=%.0f spot_tol_cm=%.0f%s",
             e.h.uid, e.h.nm.c_str(), copy_how_name(how), dch, s2ndead::base_tol_cm(e.h.mut(), e.hh), K.deadRemade,
             (e.h.fl & 1) ? 1 : 0, a ? c_float(a, STR("GetHP"), -1.f) : -1.f, e.h.x, e.h.y, e.h.zg, now - e.takeAt,
             spotKnown ? spotCm : -1.0, spotKnown ? spotTol : -1.0, ST().c_str());
    logl(b);
    char mb[240];
    snprintf(mb, sizeof mb,
             "npc.deadpos_ctx act=remake uid=%d last_uid=%d mask_gen=%llu dead_masks=%zu host_alive=%d "
             "corpse=%.0f,%.0f,%.0f copy_age_s=%.1f",
             e.h.uid, e.lastUid, (unsigned long long)K.maskGen, K.deadMask.size(), (e.h.fl & 1) ? 1 : 0, e.h.x, e.h.y,
             e.h.zg, now - e.takeAt);
    logl(mb);
    if (a)
    {
        nat_track_hidden_dead(a, e.h.uid, e.actorGen);
        // The loot list is bound to this corpse: release the binding so the
        // replacement is bound (and its inventory re-synced) when it exists.
        g_clown.erase(reinterpret_cast<uintptr_t>(a));
        s2m_items_corpse_remade(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(a)));
    }
    set_hidden(a, true);
    release(e, "deadpos_too_far", now);
    if (how != 2)
    {
        K.own.insert(reinterpret_cast<uintptr_t>(a));
        Grave g;
        g.r.set(a);
        g.luid = 0;
        g.hostUid = e.h.uid;
        g.actorGen = e.actorGen;
        g.at = now;
        g.step = 1;
        K.graves.push_back(g);
    }
    e.takeAt = 0;
    e.hgtLog = 0;
    e.failUntil = 0;
}

auto dead_out(Ent &e, UObject *a, double now) -> void
{
    int how = e.how;
    int32_t lu = e.luid;
    vis_log(e, "dead on the host but still alive here after 2 XKillNpcByUID: hidden and XDestroyModel");
    set_hidden(a, true);
    interaction_off(a);
    release(e, "host NPC dead, local body still alive (npcvis)", now);
    // release() already destroyed the model and queued its grave for a spawned copy.
    if (how == CopyHow::kSpawned || !lu)
        return;
    destroy_model(lu, a, &e, "dead_out");
    Grave g;
    g.r.set(a);
    g.luid = lu;
    g.hostUid = e.h.uid;
    g.actorGen = e.actorGen;
    g.at = now;
    g.step = 0;
    K.own.insert(reinterpret_cast<uintptr_t>(a));
    K.graves.push_back(g);
}

auto graves_tick(double now) -> void
{
    for (auto it = K.graves.begin(); it != K.graves.end();)
    {
        Grave &g = *it;
        UObject *a = g.r.get();
        double x = 0, y = 0, z = 0;
        bool gone = !a || (loc_of(a, x, y, z) && pooled(x, y));
        if (gone)
        {
            ++K.removed;
            if (g.r.raw)
                K.own.erase(reinterpret_cast<uintptr_t>(g.r.raw));
            it = K.graves.erase(it);
            continue;
        }
        if (g.step == 0 && now - g.at >= 3)
        {
            g.step = 1;
            if (set_zombie_seh(a, false))
                ++g_zClrN;
            // The kill is by id: only when the grave's own actor still carries it.
            if (alive_of(a) && g.luid != 0 && guid_of(a) == g.luid)
                cc_uid(g_dc, STR("CustomConsoleManagerDC"), STR("XKillNpcByUID"), STR("NpcUID"), g.luid);
            set_hidden(a, true);
            interaction_off(a);
        }
        if (g.step == 1 && now - g.at >= 10)
        {
            if (a && !local_garbage(a) && (g.spawned || (K.copyPid > 0 && pid_of(a) == K.copyPid)))
                Call(a, STR("K2_DestroyActor")).run();
            ++K.removed;
            K.own.erase(reinterpret_cast<uintptr_t>(g.r.raw));
            it = K.graves.erase(it);
            continue;
        }
        ++it;
    }
}

auto park_hold(UObject *a, int32_t luid, double &at, double now) -> void
{
    if (!a || !luid || now - at < std::max(0.5, C.natkeepc))
        return;
    double x, y, z;
    if (!loc_of(a, x, y, z) || pooled(x, y))
        return;
    at = now;
    int r = s2n_moveto_native((uint32_t)luid, x, y, z - half_height(a), 1, (float)C.natsucc, 24, 3, 1);
    r == 0 ? ++K.parkHold : ++K.parkHoldFail;
}
long g_dsCat[10] = {};
const char *const kDsCat[10] = {"no_attacker", "self",         "copy",          "inert",   "puppet",
                                "target",      "local_hidden", "local_visible", "no_pawn", "other"};
long g_dsLogN = 0;
double g_inLogAt = 0;
std::unordered_map<uint32_t, WRef> g_dsBy;
auto ds_pawns_from(const std::vector<UObject *> &all, std::unordered_map<uint32_t, UObject *> &by) -> void
{
    for (UObject *o : all)
    {
        if (!o || o->HasAnyFlags(RF_ClassDefaultObject) || local_garbage(o))
            continue;
        uint32_t id = 0xFFFFFFFFu;
        if (dd_ent_seh(o, &id) && id < 0x8000000u)
            by[id] = o;
    }
}
auto ds_pawns(std::unordered_map<uint32_t, UObject *> &by) -> void
{
    std::vector<UObject *> all;
    pawn_scan_cached(all);
    ds_pawns_from(all, by);
}
auto ds_cat_obj(uint32_t atk, UObject *o) -> int
{
    uintptr_t a = reinterpret_cast<uintptr_t>(o);
    bool ours = o && is_ours(o), inert = o && g_in.count(a) != 0, pup = o && a == g_inPup, tgt = o && a == g_inTgt;
    bool hid = o && !ours && !inert && !pup && !tgt && prop_bool(o, STR("bHidden"), false);
    return s2n_ds::classify(atk, pl_id(), o != nullptr, ours, inert, pup, tgt, hid);
}
auto ds_cat(uint32_t atk, const std::unordered_map<uint32_t, UObject *> &by, UObject *&o) -> int
{
    auto it = by.find(atk);
    o = it == by.end() ? nullptr : it->second;
    return ds_cat_obj(atk, o);
}
auto ds_refresh(const std::vector<UObject *> *rawPawns) -> void
{
    static double at = 0;
    double now = now_s();
    if (!g_dsOn || now - at < 1.0)
        return;
    at = now;
    std::unordered_map<uint32_t, UObject *> by;
    if (rawPawns)
        ds_pawns_from(*rawPawns, by);
    else
        ds_pawns(by);
    g_dsBy.clear();
    g_dsBy.reserve(by.size());
    std::vector<uint32_t> locals;
    locals.reserve(by.size());
    for (auto &kv : by)
    {
        WRef wr;
        wr.set(kv.second);
        g_dsBy[kv.first] = wr;
        UObject *o = nullptr;
        if (s2n_ds::is_local(ds_cat(kv.first, by, o)) && alive_of(o))
            locals.push_back(kv.first);
    }
    ds_local_note_batch(locals);
}
auto ds_tick() -> void
{
    ds_refresh();
    std::vector<SRaw> q;
    AcquireSRWLockExclusive(&g_dsLock);
    q.swap(g_dsQ);
    ReleaseSRWLockExclusive(&g_dsLock);
    if (q.empty())
        return;
    std::unordered_map<uint32_t, UObject *> by;
    bool scanned = false;
    auto lookup = [&](uint32_t atk) -> UObject * {
        if (atk >= 0x8000000u || atk == pl_id())
            return nullptr;
        auto it = g_dsBy.find(atk);
        if (it != g_dsBy.end())
        {
            if (UObject *o = it->second.get())
                return o;
        }
        if (!scanned)
        {
            ds_pawns(by);
            scanned = true;
        }
        auto bi = by.find(atk);
        return bi == by.end() ? nullptr : bi->second;
    };
    for (const SRaw &s : q)
    {
        UObject *o = lookup(s.atk);
        int c = ds_cat_obj(s.atk, o);
        ++g_dsCat[c];
        if (s2n_ds::is_local(c))
            ds_local_note(s.atk);
        if (!C.natlog)
            continue;
        ++g_dsLogN;
        if (g_dsLogN > 40 && g_dsLogN % 50 != 0)
            continue;
        std::string nm = "-", cl = "-";
        int alive = -1;
        if (o)
        {
            try
            {
                nm = w2u(o->GetName());
                if (UClass *k = o->GetClassPrivate())
                    cl = w2u(k->GetName());
                alive = alive_of(o) ? 1 : 0;
            }
            catch (...)
            {
            }
        }
        char b[420];
        snprintf(b, sizeof b, "npc.dmgsrc dmg=%.2f type=%u src=%u atk=0x%x cat=%s actor=%s cls=%s alive=%d n=%ld",
                 s.dmg, (unsigned)s.ty, (unsigned)s.src, s.atk, kDsCat[c], lf_q(nm).c_str(), lf_q(cl).c_str(), alive,
                 g_dsLogN);
        logl(b);
    }
}
auto in_tick() -> void
{
    double now = now_s();
    static double at = 0;
    if (now - at >= 0.25)
    {
        at = now;
        for (auto it = g_in.begin(); it != g_in.end();)
        {
            UObject *a = it->second.r.get();
            if (!g_inOn || !a || is_ours(a) || !alive_of(a) || is_vend_inline(a))
            {
                ++g_inDrop;
                it = g_in.erase(it);
                continue;
            }
            InE &e = it->second;
            if (!e.uid && !e.asked)
            {
                e.asked = true;
                e.uid = std::max(0, guid_of(a));
            }
            double x, y, z;
            if (e.uid && now - e.at >= std::max(0.5, C.natkeepc) && loc_of(a, x, y, z) && !pooled(x, y))
            {
                e.at = now;
                int r = s2n_moveto_native((uint32_t)e.uid, x, y, z - half_height(a), 1, (float)C.natsucc, 24, 3, 1);
                r == 0 ? ++g_inHoldOk : ++g_inHoldFail;
            }
            ++it;
        }
    }
    if (now - g_inLogAt < 10)
        return;
    g_inLogAt = now;
    long hits = 0;
    for (long v : g_dsCat)
        hits += v;
    LONG dsBleed = InterlockedExchange(&g_dsBleed, 0), dsFull = InterlockedExchange(&g_dsFull, 0);
    LONG dsDrop = InterlockedExchange(&g_dsDropped, 0);
    InterlockedExchange(&g_dsSeen, 0);
    if ((g_inOn || g_dsOn) && C.natlog && (hits || g_inMaIn || g_inMaHid || g_inAdd || g_inDrop || dsBleed))
    {
        std::string cs;
        for (int i = 0; i < 10; ++i)
            if (g_dsCat[i])
                cs += std::string(" ") + kDsCat[i] + "=" + std::to_string(g_dsCat[i]);
        char b[600];
        snprintf(b, sizeof b,
                 "npc.clinert10 on=%d dmgsrc=%d inert=%zu added=%ld dropped=%ld hold_ok=%ld hold_fail=%ld "
                 "cut_inert=%ld cut_hid=%ld pl_hits=%ld bleed=%ld q_full=%ld local_drop=%ld%s",
                 g_inOn, g_dsOn, g_in.size(), g_inAdd, g_inDrop, g_inHoldOk, g_inHoldFail, g_inMaIn, g_inMaHid, hits,
                 (long)dsBleed, (long)dsFull, (long)dsDrop, cs.c_str());
        logl(b);
    }
    g_inAdd = g_inDrop = g_inHoldOk = g_inHoldFail = g_inMaIn = g_inMaHid = 0;
    for (long &v : g_dsCat)
        v = 0;
}
auto is_vend_addr_api(uint64_t a) -> bool;
// An NPC is a vendor by identity (host flag, taken vendor entry, vendor table
// proximity, or a trade/vendor component), wherever it stands.
//
// The two component properties are looked up by reflection, which is the
// costly part and is asked for every hidden NPC on every maintenance pass.
// The answer belongs to the actor object, so it is cached per actor (the
// WRef rejects a recycled slot) and probed once.
s2n_cli::ProbeCache<WRef> g_vendComp;
auto vend_component(UObject *o) -> bool
{
    return g_vendComp.get(
        reinterpret_cast<uintptr_t>(o), [o](const WRef &r) { return r.get() == o; },
        [o] {
            WRef r;
            r.set(o);
            return r;
        },
        [o] { return prop_obj(o, STR("TradeComponent")) || prop_obj(o, STR("VendorComponent")); });
}
auto vend_identity(UObject *o, int32_t uid) -> bool
{
    const bool actor = is_vend_addr_api(reinterpret_cast<uintptr_t>(o));
    if (actor)
        return true;
    const bool table = is_vend_inline(o);
    const bool flagged = !table && s2nat::vend_uid(uid);
    const bool comp = !table && !flagged && vend_component(o);
    return s2n_cli::vend_by_identity(actor, table, flagged, comp);
}
auto inert_api(uintptr_t a, int32_t uid, int on) -> bool
{
    if (!a)
        return false;
    if (!on)
    {
        if (g_in.erase(a))
            ++g_inDrop;
        return true;
    }
    if (!g_inOn || !is_real_fast(reinterpret_cast<void *>(a)))
        return false;
    UObject *o = reinterpret_cast<UObject *>(a);
    if (is_ours(o) || a == g_inMe || a == g_inPup || vend_identity(o, uid))
        return false;
    auto it = g_in.find(a);
    if (it != g_in.end() && it->second.r.get() == o)
    {
        if (uid)
            it->second.uid = uid;
        return true;
    }
    InE e;
    e.r.set(o);
    if (!e.r.get())
        return false;
    e.uid = uid;
    g_in[a] = e;
    ++g_inAdd;
    return true;
}
auto host_knows(int32_t uid) -> bool
{
    if (uid == 0)
        return false;
    auto it = K.hu.find(uid);
    return it != K.hu.end() && now_s() - it->second <= std::max(1.0, C.natparkage);
}
auto host_knows_qg(const std::string &g) -> bool
{
    if (!C.natqg || g.empty())
        return false;
    auto it = K.hq.find(g);
    return it != K.hq.end() && now_s() - it->second <= std::max(1.0, C.natparkage);
}
auto qg_idx(UObject *a) -> std::string
{
    auto ix = a ? K.idx.find(a) : K.idx.end();
    return ix != K.idx.end() ? ix->second.qg : std::string();
}
auto host_link() -> int
{
    return now_s() - K.nuAt <= 5 ? 1 : 0;
}
auto park_ok(Ent &e) -> bool
{
    if (!C.natpark || e.st != LIVE || e.how == 3 || e.vend || e.h.phantom())
        return false;
    UObject *a = e.body.get();
    return a && alive_of(a) && host_knows(e.h.uid);
}
auto park_enter(Ent &e, double now) -> void
{
    kin_release(e);
    UObject *a = e.body.get();
    vend_restore_all(e, a);
    e.heldPropN = 0;
    for (auto &hp : e.heldProps)
        hp = WRef{};
    e.hitRx = {};
    e.hitDoneHas = false;
    e.hitDoneSeq = 0;
    if (a && e.frcThr)
    {
        if (uint8_t *S = ai_s_of(a))
        {
            thr_mark(S, false);
            stsrc_clear(e, a, S);
            wr_u8_seh(S + 0x1ad, 0);
        }
    }
    thr_unmark(e);
    e.frcThr = false;
    if (a && e.covSrc)
    {
        if (uint8_t *S = ai_s_of(a))
            cover_clear(e, a, S);
    }
    cov_unmark(e);
    if (a && e.covMm0 >= 0)
        cover_mode(e, a, false);
    e.covMm0 = -1;
    if (e.crouch)
        state_tag(e.luid, 1024, false);
    if (e.aim)
        state_tag(e.luid, 8192, false);
    e.crouch = e.aim = false;
    if (a)
    {
        set_hidden(a, true);
        e.holdAt = -100;
        park_hold(a, e.luid, e.holdAt, now);
    }
    e.st = PARK;
    e.parkAt = now;
    e.shown = false;
    e.lookOn = false;
    ++K.parkIn;
    logl("npc.park act=enter uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm);
}
auto park_out(Ent &e, const char *why, double now) -> void
{
    UObject *a = e.body.get();
    vend_restore_all(e, a);
    e.heldPropN = 0;
    for (auto &hp : e.heldProps)
        hp = WRef{};
    e.hitRx = {};
    e.hitDoneHas = false;
    e.hitDoneSeq = 0;
    if (a)
    {
        if (e.how == 4)
            set_hidden(a, false);
    }
    e.st = LIVE;
    ++K.parkOut;
    release(e, why, now);
}
auto park_back(Ent &e, UObject *a, double now, UObject *me, UObject *pup, UObject *tgt) -> void
{
    int ad = K.adopt, tk = K.takes, kf = K.keptFull, sp = K.spawns;
    if (e.how == 4)
    {
        teleport(a, e.h.x, e.h.y, e.h.zg + e.hh, e.h.yaw);
        e.kHasLast = false;
        set_hidden(a, false);
    }
    double pa = e.parkAt;
    take(e, a, e.how, now, me, pup, tgt);
    K.adopt = ad;
    K.takes = tk;
    K.keptFull = kf;
    K.spawns = sp;
    e.parkAt = -1;
    ++K.parkBack;
    char b[200];
    snprintf(b, sizeof b, "npc.park act=resume uid=%d nm=%s parked_s=%.1f", e.h.uid, e.h.nm.c_str(), now - pa);
    logl(b);
}
auto twin_free(CliSt::Twin &t, UObject *a, const char *why) -> void
{
    if (a)
    {
        shooter_on(a);
        unkillable(guid_of(a), false);
    }
    if (t.r.raw)
        K.own.erase(reinterpret_cast<uintptr_t>(t.r.raw));
    ++K.twinOut;
    logl("npc.twin act=release uid=" + std::to_string(t.uid) + " why=" + lf_q(why));
}
auto twin_tick(double now) -> void
{
    for (auto it = K.twin.begin(); it != K.twin.end();)
    {
        UObject *a = it->second.r.get();
        if (!a)
        {
            K.own.erase(it->first);
            ++K.twinOut;
            it = K.twin.erase(it);
            continue;
        }
        int ln = host_link();
        if (!C.natpark || (ln == 1 && !host_knows(it->second.uid) && !host_knows_qg(it->second.qg)))
        {
            twin_free(it->second, a, !C.natpark ? "natpark_off" : "host_dropped_uid");
            it = K.twin.erase(it);
            continue;
        }
        park_hold(a, it->second.uid, it->second.holdAt, now);
        ++it;
    }
}
auto twin_park(uintptr_t ad, int32_t uid, uint32_t actorGen) -> bool
{
    if (!ad || uid == 0)
        return false;
    if (K.twin.count(ad))
        return true;
    int ln = host_link();
    if (!C.natpark || !K.meAddr || K.own.count(ad))
        return false;
    UObject *a = nullptr;
    for (UObject *o : K.idxList)
        if (reinterpret_cast<uintptr_t>(o) == ad)
        {
            a = o;
            break;
        }
    if (!a || !idx_actor_live(a))
        return false;
    std::string qg = qg_idx(a);
    bool byQg = ln == 1 && !host_knows(uid) && host_knows_qg(qg);
    if (ln == 1 && !host_knows(uid) && !byQg)
        return false;
    if (local_garbage(a) || !alive_of(a) || guid_of(a) != uid)
        return false;
    if (byQg)
        ++K.qgTwin;
    CliSt::Twin t;
    t.r.set(a);
    t.uid = uid;
    t.actorGen = actorGen;
    t.at = now_s();
    t.qg = qg;
    K.own.insert(ad);
    int sh = shooter_off(a);
    bool uk = unkillable(uid, true);
    set_hidden(a, true);
    park_hold(a, uid, t.holdAt, t.at);
    K.twin[ad] = t;
    ++K.twinIn;
    logl("npc.twin act=park uid=" + std::to_string(uid) + " actor=" + lf_q(w2u(a->GetName())) +
         " shoot_off=" + std::to_string(sh) + " unkill=" + (uk ? "1" : "0"));
    return true;
}
auto twin_take(UObject *a) -> void
{
    auto it = K.twin.find(reinterpret_cast<uintptr_t>(a));
    if (it == K.twin.end())
        return;
    K.own.erase(it->first);
    K.twin.erase(it);
    ++K.twinBack;
}

auto release_all(const char *why, double now) -> void
{
    for (auto &[k, e] : K.E)
    {
        if (e.st == PARK)
            park_out(e, why, now);
        else if (e.st == LIVE || e.st == DEAD)
            release(e, why, now);
    }
    for (auto &[k, e] : K.E)
    {
        vend_restore_all(e, e.body.get());
        cov_unmark(e);
        thr_unmark(e);
    }
    thr_clear_all();
    bown_clear();
    K.E.clear();
    K.byNsid.clear();
    tk_probe_disarm("client");
    g_eqGate.clear();
    story_hold_clear();
    mark_cp_nw_dirty();
    K.rel.clear();
    if (!K.deadMask.empty())
        logl("npc.deadmask act=clear_all count=" + std::to_string(K.deadMask.size()) +
             " mask_gen=" + std::to_string(K.maskGen));
    K.deadMask.clear();
    ++K.maskGen;
    ++K.relGen;
    K.pending = false;
    K.pendOrphs.clear();
    K.pendOrphScanAt = -100;
    for (auto &[ad, t] : K.twin)
        twin_free(t, t.r.get(), why);
    K.twin.clear();
    for (auto &[uid, wr] : K.hidLocal)
    {
        if (UObject *r = wr.get(); r && !is_ours(r) && alive_of(r))
            set_hidden(r, false);
    }
    K.hidLocal.clear();
    K.noAdoptAddr.clear();
    K.noAdoptUid.clear();
    K.lastNN.clear();
    K.lastNL.clear();
    K.nnPartial = false;
    K.despawned.clear();
    K.clockFb.reset();
    g_spawnWait.reset();
}

auto hot_out() -> void
{
    if (!C.nathotkeep)
        return;
    double now = now_s();
    std::vector<s2nmc::HotDead> v;
    for (auto it = K.E.begin(); it != K.E.end();)
    {
        Ent &e = it->second;
        UObject *a = e.body.get();
        if (!s2nmc::hot_dead_hand(true, e.st == DEAD, e.how, a != nullptr))
        {
            ++it;
            continue;
        }
        s2nmc::HotDead h;
        h.uid = it->first;
        h.luid = e.luid;
        h.idx = e.body.idx;
        h.serial = e.body.serial;
        h.raw = reinterpret_cast<uint64_t>(e.body.raw);
        v.push_back(h);
        K.own.erase(reinterpret_cast<uintptr_t>(e.body.raw));
        vend_restore_all(e, a);
        cov_unmark(e);
        g_eqGate.erase(e.h.uid);
        it = K.E.erase(it);
    }
    x0::hot::logic::keep("NATDEAD", s2nmc::hot_dead_pack(v));
    int rest = (int)K.E.size() + (int)K.twin.size();
    if (rest)
        release_all("hot reload (nathotkeep)", now);
    else
        story_hold_clear();
    logl("npc.hot act=out dead_kept=" + std::to_string(v.size()) + " released=" + std::to_string(rest));
}

auto hot_in(double now) -> void
{
    if (K.hotTaken)
        return;
    K.hotTaken = true;
    if (!C.nathotkeep)
        return;
    auto v = s2nmc::hot_dead_unpack(x0::hot::logic::take("NATDEAD"));
    if (v.empty())
        return;
    for (const s2nmc::HotDead &h : v)
        K.hotDead[h.uid] = h;
    K.hotAt = now;
    logl("npc.hot act=in dead_recv=" + std::to_string(K.hotDead.size()));
}

auto hot_body(const s2nmc::HotDead &h) -> UObject *
{
    WRef r;
    r.raw = reinterpret_cast<UObject *>(h.raw);
    r.idx = h.idx;
    r.serial = h.serial;
    if (!r.raw || r.idx < 0 || r.idx >= FUObjectArray::GetNumElements())
        return nullptr;
    FUObjectItem *it = FUObjectArray::IndexToObject(r.idx);
    if (!it || it->GetUObject() != r.raw || (r.serial != 0 && it->GetSerialNumber() != r.serial))
        return nullptr;
    if (it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21))))
        return nullptr;
    if (!idx_actor_live(r.raw))
        return nullptr;
    if (h.luid && guid_of(r.raw) != h.luid)
        return nullptr;
    return r.raw;
}

auto cand_class_ok(const Ent &e, UObject *r) -> bool
{
    if (!r || !idx_actor_live(r) || local_garbage(r))
        return false;
    if (x0::fi("natclsbind", 1) != 1)
        return true;
    const int ci = cls_of(r);
    if (ci < 0)
        return false;
    return s2nat::pick_species_ok(e.h.mut(), e.h.sid, cls_mut(ci), w2u(cls_sid(ci)));
}

auto hot_adopt(Ent &e, const s2nmc::HotDead &h, double now) -> bool
{
    UObject *a = hot_body(h);
    if (!a || alive_of(a) || !cand_class_ok(e, a))
    {
        ++K.hotBad;
        return false;
    }
    e.body.set(a);
    e.copyActorGen = e.actorGen;
    if (!e.body.get())
    {
        ++K.hotBad;
        return false;
    }
    K.own.insert(reinterpret_cast<uintptr_t>(a));
    e.luid = h.luid ? h.luid : guid_of(a);
    e.how = 2;
    e.st = DEAD;
    e.takeAt = now;
    e.deathAudio.reset();
    e.killAt = now;
    e.intAt = now;
    e.killTry = 1;
    e.shown = true;
    e.lostDead = false;
    e.hgtLog = 1;
    e.hh = half_height(a);
    interaction_off(a);
    ++K.hotBack;
    ++K.takes;
    logl("npc.hot act=resume uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " actor=" + lf_q(w2u(a->GetName())) +
         " luid=" + std::to_string(e.luid));
    return true;
}

auto hot_drop(double now) -> void
{
    if (!s2nmc::hot_dead_due(K.hotAt >= 0, K.hotAt, now))
        return;
    K.hotAt = -1;
    for (auto &[uid, h] : K.hotDead)
    {
        UObject *a = hot_body(h);
        if (!a)
            continue;
        set_hidden(a, true);
        destroy_model(h.luid ? h.luid : guid_of(a), a, nullptr, "hot_expired");
        ++K.hotDrop;
        logl("npc.hot act=drop_expired uid=" + std::to_string(uid) + " luid=" + std::to_string(h.luid));
    }
    K.hotDead.clear();
}

auto dead_pose_log(Ent &e, UObject *a, bool *upStillOut = nullptr, double *pelvZOut = nullptr, double *dxyOut = nullptr,
                   double *dzOut = nullptr) -> double
{
    e.hgtLog = 1;
    double dch = -1;
    double px = 0, py = 0, pz = 0;
    const bool pelvOk = pelvis_of(a, px, py, pz);
    double hx = 0, hy = 0, hz = 0;
    const bool headOk = head_of(a, hx, hy, hz);
    double cx = px, cy = py, cz = pz;
    bool poseOk = pelvOk;
    if (!poseOk && headOk)
    {
        cx = hx;
        cy = hy;
        cz = hz;
        poseOk = true;
    }
    if (!poseOk && loc_of(a, cx, cy, cz))
        poseOk = true;
    if (poseOk)
    {
        dch = std::sqrt((cx - e.h.x) * (cx - e.h.x) + (cy - e.h.y) * (cy - e.h.y) +
                        (cz - (e.h.zg + e.hh)) * (cz - (e.h.zg + e.hh)));
        K.deadDistMax = std::max(K.deadDistMax, dch);
    }
    const double dz = (headOk && pelvOk) ? std::fabs(hz - pz) : -1.0;
    if (pelvZOut)
        *pelvZOut = pelvOk ? pz : -1.0;
    if (dxyOut)
        *dxyOut = poseOk ? std::sqrt((cx - e.h.x) * (cx - e.h.x) + (cy - e.h.y) * (cy - e.h.y)) : -1.0;
    if (dzOut)
        *dzOut = poseOk ? std::fabs(cz - (e.h.zg + e.hh)) : -1.0;
    UObject *mesh = prop_obj(a, STR("Mesh"));
    bool rag = mesh ? c_bool(mesh, STR("IsAnySimulatingPhysics"), false) : false;
    bool up = !rag && headOk && pelvOk && dz > 0.45 * e.hh;
    const float hp = c_float(a, STR("GetHP"), 1.f);
    const bool alive = alive_of(a);
    bool ragAfter = rag;
    if (up && !alive && hp <= 0.f && mesh)
    {
        ++K.deadRagKick;
        Call c(mesh, STR("SetAllBodiesSimulatePhysics"));
        c.bl(STR("bNewSimulate"), true);
        bool kickOk = c.run();
        ragAfter = c_bool(mesh, STR("IsAnySimulatingPhysics"), false);
        if (ragAfter)
            ++K.deadRagKickOk;
        char kb[260];
        snprintf(kb, sizeof kb,
                 "npc.dead_rag_kick uid=%d nm=%s luid=%d head_z=%.0f pelv_z=%.0f dz=%.0f ok=%d rag_after=%d", e.h.uid,
                 e.h.nm.c_str(), e.luid, hz, pz, dz, kickOk ? 1 : 0, ragAfter ? 1 : 0);
        logl(kb);
    }
    if (upStillOut)
        *upStillOut = (up && !ragAfter);
    if (!ragAfter)
        ++K.deadNoRag;
    (up && !ragAfter) ? ++K.deadUp : ++K.deadFlat;
    char b[460];
    snprintf(b, sizeof b,
             "npc.dead_pose uid=%d nm=%s luid=%d rag_from=%d rag_to=%d head_z=%.0f pelv_z=%.0f dz=%.0f hh=%.0f "
             "upright=%d hp=%.1f alive=%d dist_cm=%.0f tol_cm=%.0f",
             e.h.uid, e.h.nm.c_str(), e.luid, rag ? 1 : 0, ragAfter ? 1 : 0, headOk ? hz : -1.0, pelvOk ? pz : -1.0, dz,
             e.hh, (up && !ragAfter) ? 1 : 0, hp, alive ? 1 : 0, dch,
             (e.h.mut() ? std::max(300.0, 3.0 * e.hh) : 1.75 * e.hh));
    logl(b);
    return dch;
}

enum
{
    PK_NONE = 0,
    PK_ADOPT,
    PK_DEAD,
    PK_REFUSE,
    PK_WAIT
};

auto local_of(const Ent &e, bool &viaQg) -> UObject *
{
    return s2nmc::local_pick(
        e.h.uid, e.h.qg, C.natqg != 0, K.byUid, K.byQg,
        [](UObject *o) {
            auto ix = K.idx.find(o);
            return ix != K.idx.end() ? ix->second.uid : 0;
        },
        [](int32_t u) { return K.E.count(u) > 0; }, viaQg,
        [&](UObject *cand) {
            if (!idx_actor_live(cand) || local_garbage(cand))
                return false;
            if (x0::fi("natclsbind", 1) == 1)
            {
                const int ci = cls_of(cand);
                if (ci < 0 || !s2nat::pick_species_ok(e.h.mut(), e.h.sid, cls_mut(ci), w2u(cls_sid(ci))))
                    return false;
            }
            return true;
        });
}

auto local_garbage(UObject *r) -> bool
{
    int32_t idx = -1;
    if (!obj_index_seh(r, idx) || idx < 0 || idx >= FUObjectArray::GetNumElements())
        return true;
    FUObjectItem *it = FUObjectArray::IndexToObject(idx);
    if (!it || it->GetUObject() != r)
        return true;
    return s2nmc::pick_garbage(it->HasAnyFlags(static_cast<EInternalObjectFlags>(1 << 28)),
                               it->HasAnyFlags(static_cast<EInternalObjectFlags>(1 << 21)));
}

auto pick_real(Ent &e, UObject *me, UObject *pup, UObject *tgt, UObject *&a, float &mh) -> int
{
    a = nullptr;
    mh = 0;
    e.qgAd = false;
    if (!e.h.uid && e.h.qg.empty())
        return PK_NONE;
    bool vq = false;
    UObject *r = local_of(e, vq);
    if (!r || is_ours(r) || r == me || r == pup || r == tgt || is_pl(r))
        return PK_NONE;
    if ((e.h.uid && K.noAdoptUid.count(e.h.uid)) || K.noAdoptAddr.count(reinterpret_cast<uintptr_t>(r)))
        return PK_NONE;
    if (local_garbage(r))
    {
        ++K.garbRej;
        return PK_NONE;
    }
    {
        const int ci = cls_of(r);
        const std::string cand_sid = w2u(cls_sid(ci));
        if (!s2nat::pick_species_ok(e.h.mut(), e.h.sid, cls_mut(ci), cand_sid))
        {
            ++K.pkSpW;
            uint64_t k = (static_cast<uint64_t>(static_cast<uint32_t>(e.h.uid)) << 3) | 5u;
            if (K.pkLogged.insert(k).second)
            {
                char sb[320];
                snprintf(sb, sizeof sb,
                         "npc.pick_species uid=%d nm=%s mut=%d host_sid=%s cand_mut=%d cand_sid=%s actor=%s act=skip",
                         e.h.uid, e.h.nm.c_str(), e.h.mut() ? 1 : 0, lf_q(e.h.sid).c_str(), cls_mut(ci) ? 1 : 0,
                         lf_q(cand_sid).c_str(), lf_q(w2u(r->GetName())).c_str());
                logl(sb);
            }
            return PK_NONE;
        }
    }
    e.qgAd = vq;
    a = r;
    if (!alive_of(r))
        return PK_DEAD;
    mh = c_float(r, STR("GetMaxHP"), 0.f);
    if (!C.natadopt)
        return PK_REFUSE;
    bool hv = (e.h.fl & 512) != 0;
    if (!(mh > 0 && (mh < cls_cut(cls_of(r)) || (C.natadopt_kept && hv))))
        return PK_REFUSE;
    double x, y, z;
    if (!loc_of(r, x, y, z))
        return PK_WAIT;
    return PK_ADOPT;
}

auto pick_note(Ent &e, int p, UObject *a, float mh, const char *where) -> void
{
    if (p == PK_DEAD)
        ++K.pkDeadW;
    else if (p == PK_REFUSE)
        ++K.pkRefW;
    else if (p == PK_WAIT)
        ++K.pkWaitW;
    if (p != PK_DEAD && p != PK_REFUSE)
        return;
    uint64_t k = (static_cast<uint64_t>(static_cast<uint32_t>(e.h.uid)) << 3) | static_cast<uint64_t>(p);
    if (!K.pkLogged.insert(k).second)
        return;
    char b[360];
    snprintf(b, sizeof b, "npc.pick_skip uid=%d nm=%s why=%s where=%s actor=%s max_hp=%.0f cut=%.0f vend=%d", e.h.uid,
             e.h.nm.c_str(), p == PK_DEAD ? "local_dead_keep_loot" : "adopt_refused", lf_q(where).c_str(),
             a ? lf_q(w2u(a->GetName())).c_str() : "none", mh, a ? cls_cut(cls_of(a)) : 0.0, (e.h.fl & 512) ? 1 : 0);
    logl(b);
}

// Dead-corpse swap gate shared by try_body and swap_real: refuses a corpse hidden for this UID by us or by the native
// side, a corpse still queued for removal, or one away from the NPC's position.
auto dead_swap_gate(const Ent &e, UObject *a, bool &hiddenByUs, bool &nativeHidden, bool &corpsePosOk,
                    bool *locOkOut = nullptr) -> bool
{
    double ax = 0, ay = 0, az = 0;
    const bool locOk = loc_of(a, ax, ay, az);
    if (locOkOut)
        *locOkOut = locOk;
    const double dx = ax - e.h.x, dy = ay - e.h.y;
    hiddenByUs = nat_hidden_dead(a, e.h.uid, e.actorGen);
    nativeHidden = prop_bool(a, STR("bHidden"), false);
    corpsePosOk = locOk && s2nmc::dead_corpse_ok(true, (float)std::sqrt(dx * dx + dy * dy), (float)e.hh, e.h.mut());
    return s2nmc::allow_dead_swap(e.deadRm, hiddenByUs, nativeHidden, corpsePosOk);
}

// The swap gate refused this native corpse because it lies away from the host
// death spot, and the dead copy that replaces it now exists. Hide the native
// one and turn its interaction off so only one corpse offers "Search". Done
// only after the copy exists: hiding earlier would leave no corpse at all
// when the spawn fails. Skipped while the local loot UI has the native corpse
// open or takes on it are in flight; a binding the loot system merely holds is
// released first, so the replacement corpse is the one it binds to.
auto hide_refused_native(const Ent &e, UObject *o) -> void
{
    if (!o || local_garbage(o) || is_ours(o) || alive_of(o) || prop_bool(o, STR("bHidden"), false))
        return;
    const uintptr_t ad = reinterpret_cast<uintptr_t>(o);
    if ((K.talkTo && K.talkTo == o) || s2m_items_corpse_busy(static_cast<uint64_t>(ad)))
        return;
    // The loot system may already own this native; release the binding so the
    // dead copy that replaces it is the one the loot list binds to.
    if (g_clown.erase(ad) != 0)
        s2m_items_corpse_remade(static_cast<uint64_t>(ad));
    set_hidden(o, true);
    interaction_off(o);
    nat_track_hidden_dead(o, e.h.uid, e.actorGen);
    ++K.refusedHidden;
    logl("npc.dead_native_hide uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " actor=" + lf_q(w2u(o->GetName())) +
         " act=hide_far_corpse");
}

// A host NPC waiting out a spawn back-off is retried early once the host NPC or the client has moved far enough
// for the earlier timeouts to say nothing about the new situation.
auto spawn_retry_woken(const Ent &e, int32_t key, double now, UObject *me) -> bool
{
    auto it = g_spawnRetry.find(key);
    if (it == g_spawnRetry.end() || now - it->second.chkAt < 0.5)
        return false;
    s2n_cli::SpawnRetry &r = it->second;
    r.chkAt = now;
    double mx = 0, my = 0, mz = 0;
    const bool haveMe = me && loc_of(me, mx, my, mz);
    if (!s2n_cli::spawn_retry_moved(r, e.h.x, e.h.y, mx, my, haveMe))
        return false;
    if (C.natlog && r.parked)
        logl("npc.spawn_unpark uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " tries=" + std::to_string(r.tries));
    g_spawnRetry.erase(it);
    return true;
}

auto try_body(Ent &e, int32_t key, double now, int busy, UObject *me, UObject *pup, UObject *tgt) -> void
{
    if (now < e.failUntil)
    {
        if (g_spawnRetry.empty() || !spawn_retry_woken(e, key, now, me))
            return;
        e.failUntil = 0;
    }
    if (!s2nmc::dead_row_copy(C.natfd != 0, (e.h.fl & 1) != 0,
                              s2nmc::far_had_body(C.natfar != 0, e.takeAt > 0, e.farLost)))
        return;
    if (!(e.h.fl & 1) && e.fdLog == 0)
    {
        e.fdLog = 1;
        ++K.fdRows;
        logl("npc.fd_cli uid=" + std::to_string(e.h.uid) + " last_uid=" + std::to_string(e.lastUid) +
             " mask_gen=" + std::to_string(K.maskGen) + " dead_masks=" + std::to_string(K.deadMask.size()) +
             " host_alive=" + std::to_string((e.h.fl & 1) ? 1 : 0) + " corpse=" + std::to_string((long long)e.h.x) +
             "," + std::to_string((long long)e.h.y) + "," + std::to_string((long long)e.h.zg));
    }
    bool hv = (e.h.fl & 512) != 0;
    auto visible = [&](UObject *a) -> void {
        if (host_hid(e))
        {
            take(e, a, CopyHow::kAdoptHidden, now, me, pup, tgt);
            vis_log(e, "local_adopted_hidden");
            return;
        }
        // The host flags this NPC as a vendor: it stays native, whether or not
        // it stands at a vendor table.
        if (hv)
        {
            take(e, a, CopyHow::kAdoptSoft, now, me, pup, tgt);
            return;
        }
        bool vendHere = is_vend_inline(a);
        // A vendor promoted out of vendor mode in this life is an ordinary NPC
        // again, so the soft (undriven) adoption of natkept=1 is not for it.
        if (s2n_cli::kept_soft_adopt(C.natkept, hv, e.vl.relatch_ok()))
        {
            take(e, a, CopyHow::kAdoptSoft, now, me, pup, tgt);
            ++K.keptSoft;
            return;
        }
        if (!hv && C.natkept >= 1)
        {
            // An NPC promoted out of vendor mode in this life stays driven when it
            // is taken again near a vendor table.
            if (vendHere && e.vl.relatch_ok())
            {
                take(e, a, CopyHow::kAdoptSoft, now, me, pup, tgt);
                ++K.keptSoft;
                return;
            }
            UObject *ia = me ? c_obj(me, STR("GetInteractedActor")) : nullptr;
            if (ia == a)
            {
                ++K.keptTalk;
                return;
            }
            take(e, a, CopyHow::kAdoptFull, now, me, pup, tgt);
            return;
        }
        if (e.st != KEPT)
        {
            e.st = KEPT;
            e.keptChk = now;
        }
    };
    e.qgAd = false;
    UObject *refusedNative = nullptr;
    if (e.h.uid || !e.h.qg.empty())
    {
        bool vq = false;
        UObject *lr = local_of(e, vq);
        if (lr && K.twin.count(reinterpret_cast<uintptr_t>(lr)) && cand_class_ok(e, lr))
            twin_take(lr);
        UObject *a = nullptr;
        float mh = 0;
        int p = pick_real(e, me, pup, tgt, a, mh);
        if (p == PK_ADOPT)
        {
            hide_stale_corpses(e.h.uid, a, me, pup, tgt);
            if (!prop_bool(a, STR("bHidden"), true))
            {
                visible(a);
                return;
            }
            if (s2n_cli::hidden_native_how(hv, host_hid(e)) == CopyHow::kAdoptSoft)
            {
                // The host says this NPC is a vendor, but local population code
                // inerted and hid the native before the row arrived. Restore it
                // and adopt it as a vendor: hiding it would leave it unusable.
                if (g_in.erase(reinterpret_cast<uintptr_t>(a)))
                    ++g_inDrop;
                // Population code voice-muted the hidden native; it speaks again.
                set_hidden(a, false, true);
                interaction_on(a);
                ai_on(a);
                logl("npc.vend_unhide uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                     " actor=" + lf_q(w2u(a->GetName())));
                take(e, a, CopyHow::kAdoptSoft, now, me, pup, tgt);
                return;
            }
            take(e, a, 1, now, me, pup, tgt);
            return;
        }
        if (p == PK_DEAD && s2nmc::stale_dead_for_live_host((e.h.fl & 1) != 0, false))
        {
            // The host reports this UID alive while the client still has the
            // native corpse of the previous life. The corpse is stale for
            // this UID: keep it (its loot stays in the world) but hide it and
            // fall through to create/adopt the live copy. Before this, the
            // PK_DEAD branch returned and every tick chose "sem copia".
            if (a && !prop_bool(a, STR("bHidden"), false))
            {
                set_hidden(a, true);
                nat_track_hidden_dead(a, e.h.uid, e.actorGen);
                ++K.staleDead;
                nola::diag::note("NAT|dead|" + std::to_string(e.h.uid), "host_live_native_dead", now, [&] {
                    return "npc.stale_dead uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                           " actor=" + lf_q(w2u(a->GetName())) + " act=hide_corpse";
                });
                logl("npc.stale_dead uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                     " actor=" + lf_q(w2u(a->GetName())) + " act=hide_corpse");
            }
            e.failUntil = 0;
        }
        else if (p == PK_DEAD && !(e.h.fl & 1) && a)
        {
            bool hiddenByUs = false, nativeHidden = false, corpsePosOk = false, locOk = false;
            if (!dead_swap_gate(e, a, hiddenByUs, nativeHidden, corpsePosOk, &locOk))
            {
                const uint64_t refusedAd = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(a));
                if (s2nmc::refused_native_hide(locOk, corpsePosOk, hiddenByUs, nativeHidden, e.deadRm,
                                               (K.talkTo && K.talkTo == a) || s2m_items_corpse_busy(refusedAd)))
                    refusedNative = a;
                // Not adopted: the corpse stays with the native side and control falls through, so a clean dead copy
                // can spawn below. `a` is only carried on (refusedNative) to be hidden once that copy exists.
                nola::diag::note("NAT|dadopt|" + std::to_string(e.h.uid), "dead_adopt_blocked", now, [&] {
                    return "npc.dead_adopt_block uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                           " dead_rm=" + std::to_string(e.deadRm) + " hidden_by_us=" + (hiddenByUs ? "1" : "0") +
                           " native_hidden=" + (nativeHidden ? "1" : "0") + " corpse_ok=" + (corpsePosOk ? "1" : "0") +
                           " actor=" + lf_q(w2u(a->GetName()));
                });
            }
            else
            {
                hide_stale_corpses(e.h.uid, a, me, pup, tgt);
                const int adHow = host_hid(e) ? CopyHow::kAdoptHidden : CopyHow::kAdoptSoft;
                take(e, a, adHow, now, me, pup, tgt);
                if (adHow == CopyHow::kAdoptSoft && prop_bool(a, STR("bHidden"), true))
                    set_hidden(a, false, false);
                e.st = DEAD;
                e.killAt = now;
                e.intAt = now;
                e.hgtLog = 1;
                logl("npc.adopt_dead uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                     " actor=" + lf_q(w2u(a->GetName())));
                return;
            }
        }
        else if (p != PK_NONE)
        {
            pick_note(e, p, a, mh, "before_spawn");
            e.failUntil = now + (p == PK_WAIT ? 1 : 5);
            return;
        }
    }
    if (!(e.h.fl & 1) && !K.hotDead.empty())
    {
        auto hd = K.hotDead.find(key);
        if (hd != K.hotDead.end())
        {
            bool ok = hot_adopt(e, hd->second, now);
            K.hotDead.erase(hd);
            if (ok)
                return;
        }
    }
    if (C.natqg && !e.h.qg.empty())
    {
        if (e.qgSeen < 0)
            e.qgSeen = now;
        const double qgWait = (e.h.cb & 1) ? 0.5 : kQgWait;
        if (now - e.qgSeen < qgWait)
        {
            ++K.qgWait;
            e.failUntil = now + 0.5;
            return;
        }
    }
    if (C.natadopt && C.natadopt_kept && !(e.h.uid && K.noAdoptUid.count(e.h.uid)))
    {
        UObject *best = nullptr;
        double bd = C.natkeptr * C.natkeptr;
        auto scan_kept = [&](UObject *o, bool matchByNsid) {
            if (!o || !idx_actor_live(o) || local_garbage(o) || is_ours(o) || o == me || o == pup || o == tgt ||
                is_pl(o) || K.twin.count(reinterpret_cast<uintptr_t>(o)) ||
                K.noAdoptAddr.count(reinterpret_cast<uintptr_t>(o)))
                return;
            auto ix = K.idx.find(o);
            if (ix == K.idx.end() || ix->second.uid == e.h.uid || (ix->second.uid && K.E.count(ix->second.uid)))
                return;
            if (matchByNsid)
            {
                if (ix->second.nsid != e.h.nsid)
                    return;
            }
            else if (ix->second.pid != e.h.pid)
                return;
            if (C.natqg && !ix->second.qg.empty() && K.rowQg.count(ix->second.qg))
                return;
            double x, y, z;
            if (!loc_of(o, x, y, z) || pooled(x, y))
                return;
            double dz = (z - half_height(o)) - e.h.zg;
            double d = (x - e.h.x) * (x - e.h.x) + (y - e.h.y) * (y - e.h.y) + dz * dz;
            if (d > bd || prop_bool(o, STR("bHidden"), true) || !alive_of(o))
                return;
            best = o;
            bd = d;
        };
        const bool useNsid = x0::fi("natpidchk", 1) == 1 && !e.h.nsid.empty();
        if (useNsid)
        {
            auto nit = K.byNsid.find(e.h.nsid);
            if (nit != K.byNsid.end())
                for (UObject *o : nit->second)
                    scan_kept(o, true);
        }
        if (!best && e.h.pid > 0)
        {
            for (UObject *o : K.idxList)
                scan_kept(o, false);
        }
        if (best)
        {
            ++K.keptProto;
            logl("npc.adopt_kept uid=" + std::to_string(e.h.uid) + " actor=" + lf_q(w2u(best->GetName())) +
                 " pid=" + std::to_string(e.h.pid) + " dist_cm=" + std::to_string((int)std::sqrt(bd)));
            visible(best);
            return;
        }
    }
    const bool isVendRow = (e.h.fl & 512) != 0;
    const bool isFixedRow = (e.h.fl & 256) != 0;
    bool vendSpawnProto = false;
    bool vendFallbackCopy = false;
    if (C.natfixed && (isFixedRow || isVendRow))
    {
        if (e.fixedFirstAt < 0.0)
            e.fixedFirstAt = now;
        const bool sidHere = !e.h.nsid.empty() && K.byNsid.count(e.h.nsid) > 0;
        const std::wstring vProto = e.h.nsid.empty() ? std::wstring() : u2w(e.h.nsid);
        const bool copyOk = !C.natcopysid.empty() && !g_badSid.count(C.natcopysid);
        const auto act = s2n_cli::vend_spawn_policy(x0::fi("natvendnpc", 1) == 1, x0::fi("natfixcreate", 1) == 1,
                                                    isVendRow, isFixedRow, now - e.fixedFirstAt,
                                                    x0::fd("natfixwait", 30.0), sidHere, !e.h.nsid.empty(), e.vendTries,
                                                    !vProto.empty() && g_badSid.count(vProto) > 0, copyOk);
        if (act == s2n_cli::VendSpawnAction::kWait)
        {
            ++K.fixedWait;
            e.failUntil = now + 2;
            return;
        }
        if (act == s2n_cli::VendSpawnAction::kGiveUp)
        {
            e.failUntil = now + 30;
            ++K.spawnFail;
            return;
        }
        vendSpawnProto = isVendRow && act == s2n_cli::VendSpawnAction::kSpawnProto && !vProto.empty();
        vendFallbackCopy = (act == s2n_cli::VendSpawnAction::kSpawnFallbackCopy);
    }
    if (!(e.h.fl & 1) && e.h.uid)
    {
        auto dk = dm_key(e);
        auto dm = K.deadMask.find(dk);
        if (dm != K.deadMask.end())
        {
            if (now - dm->second <= C.natdead)
            {
                ++K.fdSkipDead;
                e.failUntil = now + 1;
                nola::diag::note("NAT|fd|" + std::to_string(e.h.uid), "dead_mask", now, [&] {
                    return "npc.fd_skip why=dead_mask uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                           " age_s=" + std::to_string((int)(now - dm->second));
                });
                return;
            }
            K.deadMask.erase(dm);
        }
    }
    if (e.gaveUp &&
        s2n_cli::giveup_expired(C.natgiveup > 0 ? C.natgiveup + s2nmc::tele_jitter(e.h.uid) : 0.0, e.gaveAt, now))
    {
        e.gaveUp = false;
        e.lostN = 0;
        e.gaveAt = -100;
        if (C.natlog)
            logl("npc.giveup_end uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm);
    }
    if (!C.natspawn || K.pending || busy || e.gaveUp)
        return;
    if (!(e.h.fl & 1) && now < K.tpSettleUntil)
    {
        e.failUntil = K.tpSettleUntil;
        return;
    }
    const double maxSpawnR = (e.h.fl & 1) ? std::max(far_r(false), 12000.0) : far_r(true);
    if (s2nmc::far_out(C.natfar != 0, me_dist(me, e.h.x, e.h.y), maxSpawnR))
    {
        ++g_lsFarSkip;
        e.failUntil = now + 2;
        return;
    }
    std::wstring sid = e.h.sid.empty() ? (e.h.mut() ? std::wstring() : C.natsid) : u2w(e.h.sid);
    if (sid.empty())
    {
        ++K.noSid;
        e.failUntil = now + 5;
        return;
    }
    std::wstring copySid = C.natcopysid;
    if (!g_talkSidBad &&
        s2nat::talk_copy_wanted((e.h.fl & kHostTalkable) != 0, (e.h.fl & 512) != 0, !e.h.qg.empty(), e.h.mut()) &&
        !C.nattalksid.empty())
        copySid = C.nattalksid;
    std::wstring ssid = (C.natcopy && !e.h.mut() && sid == C.natsid && !copySid.empty()) ? copySid : sid;
    if (vendSpawnProto)
    {
        ssid = u2w(e.h.nsid);
        ++e.vendTries;
    }
    else if (vendFallbackCopy && !copySid.empty())
    {
        ssid = copySid;
    }
    if (ssid != sid && !vendSpawnProto && g_badSid.count(ssid))
        ssid = sid;
    if (g_badSid.count(ssid))
    {
        if (vendSpawnProto && !copySid.empty() && !g_badSid.count(copySid))
        {
            ssid = copySid;
            vendSpawnProto = false;
        }
        else
        {
            e.failUntil = now + 30;
            ++K.spawnFail;
            return;
        }
    }
    K.pending = true;
    K.pend = Pend{};
    K.pend.key = key;
    K.pend.uid = e.h.uid;
    K.pend.actorGen = e.actorGen;
    K.pend.x = e.h.x;
    K.pend.y = e.h.y;
    K.pend.z = e.h.zg;
    K.pend.at = now;
    K.pend.ci = cls_by_sid(sid);
    K.pend.isVendNpc = vendSpawnProto;
    if (refusedNative)
        K.pend.refusedNative.set(refusedNative);
    K.pend.isCopy = !vendSpawnProto && (ssid == C.natcopysid || ssid == C.nattalksid) && !C.natcopysid.empty();
    K.pend.before = K.idxList;
    bool ok = spawn_sid(ssid, e.h.x, e.h.y, e.h.zg + ((e.h.fl & 1) ? 140.0 : (std::max(e.hh, 30.0) + 50.0)), e.h.yaw);
    if (ok && ssid != sid)
    {
        ++K.copySpawn;
        if (!g_copyOkLogged)
        {
            g_copyOkLogged = true;
            logl("npc.spawn_first ok=1 uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " sid=" + w2u(ssid) + ST());
        }
    }
    if (ok && e.h.uid)
    {
        auto bu = K.byUid.find(e.h.uid);
        if (bu != K.byUid.end() && bu->second && !local_garbage(bu->second))
        {
            UObject *tw = bu->second;
            const bool twAlive = alive_of(tw);
            const bool twHid = prop_bool(tw, STR("bHidden"), false);
            if (twHid && (((e.h.fl & 1) && !twAlive) || K.noAdoptAddr.count(reinterpret_cast<uintptr_t>(tw)) ||
                          K.noAdoptUid.count(e.h.uid)))
            {
                ++K.dupStaleHidSup;
            }
            else
            {
                ++K.dupSpawn;
                ++K.dupW;
                char db[260];
                snprintf(db, sizeof db, "npc.spawn_dup uid=%d nm=%s local=%s alive=%d ours=%d hidden=%d n=%d", e.h.uid,
                         e.h.nm.c_str(), lf_q(w2u(tw->GetName())).c_str(), twAlive ? 1 : 0, is_ours(tw) ? 1 : 0,
                         twHid ? 1 : 0, K.dupSpawn);
                logl(db);
            }
        }
    }
    e.st = PEND;
    if (!ok)
    {
        K.pending = false;
        e.st = NONE;
        ++K.spawnFail;
        ++K.errs;
        K.lastErr = "spawn_sid_failed_" + w2u(ssid);
        if (ssid != C.nattalksid)
            g_badSid.insert(ssid);
        if (ssid != sid && ssid == C.nattalksid)
        {
            // Older content pak without the dialog-enabled copy: keep the plain
            // copy for this and every later ambient talker.
            g_talkSidBad = true;
            e.failUntil = now + 0.5;
            logl(x0::LogLevel::Warn, "npc.spawn_fail ok=0 uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                                         " sid=" + w2u(ssid) + " mut=" + std::to_string(e.h.mut() ? 1 : 0) +
                                         " act=fallback_talkcopy_off next_sid=" + w2u(C.natcopysid) + ST());
        }
        else if (ssid != sid && ssid == C.natcopysid && C.natcopy)
        {
            C.natcopy = 0;
            e.failUntil = now + 0.5;
            logl(x0::LogLevel::Warn, "npc.spawn_fail ok=0 uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                                         " sid=" + w2u(ssid) + " mut=" + std::to_string(e.h.mut() ? 1 : 0) +
                                         " act=fallback_natcopy_off next_sid=" + w2u(sid) + ST());
        }
        else
        {
            e.failUntil = now + 30;
            logl(x0::LogLevel::Warn, "npc.spawn_fail ok=0 uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                                         " sid=" + w2u(ssid) + " mut=" + std::to_string(e.h.mut() ? 1 : 0) +
                                         " backoff_s=30" + ST());
        }
    }
}

auto pend_tick(double now, UObject *me, UObject *pup, UObject *tgt, const std::vector<UObject *> *fastCands = nullptr)
    -> void
{
    if (!K.pending)
        return;
    auto it = K.E.find(K.pend.key);
    if (it == K.E.end() || it->second.st != PEND)
    {
        K.pending = false;
        return;
    }
    Ent &e = it->second;
    UObject *best = nullptr;
    double bd = 800.0 * 800.0;
    bool last = now - K.pend.at > 1.5;
    int rj[6] = {};
    double nearD = 1e18;
    std::string nearWhy;
    auto rej = [&](int k, UObject *o, double d, const char *why) {
        ++rj[k];
        if (last && d < nearD)
        {
            nearD = d;
            nearWhy = w2u(o->GetName()) + " " + why;
        }
    };
    auto checkCand = [&](UObject *o) {
        if (!o || K.pend.before.count(o) || is_ours(o) || o == me || o == pup || o == tgt || is_pl(o))
            return;
        if (fastCands && (o->HasAnyFlags(RF_ClassDefaultObject) || local_garbage(o)))
            return;
        double x, y, z;
        if (!loc_of(o, x, y, z))
            return;
        double d = (x - K.pend.x) * (x - K.pend.x) + (y - K.pend.y) * (y - K.pend.y);
        if (d >= bd)
        {
            rej(0, o, d, "far");
            return;
        }
        int oc = cls_of(o);
        if (fastCands && oc < 0)
            return;
        if (K.pend.ci >= 0 && oc != K.pend.ci)
        {
            rej(1, o, d, "cls");
            return;
        }
        float mh = c_float(o, STR("GetMaxHP"), 0.f);
        if (!s2n_cli::vend_hp_accept(mh, static_cast<float>(cls_cut(oc)), K.pend.isVendNpc))
        {
            rej(2, o, d, "hp");
            return;
        }
        if (!alive_of(o))
        {
            rej(3, o, d, "dead");
            return;
        }
        {
            int32_t g = guid_of(o);
            if (g != 0 && (g == e.h.uid || K.E.count(g) || (C.natpark && host_knows(g))))
            {
                ++K.pendWorld;
                rej(4, o, d, "world");
                return;
            }
        }
        if (C.natqg)
        {
            std::string oq = qg_idx(o);
            if (oq.empty())
            {
                auto ix = K.idx.find(o);
                if (C.natqgsafe && ix != K.idx.end() && ix->second.qgN >= 8)
                    ++g_qgSkip;
                else
                    oq = qg_of(o);
            }
            if (!oq.empty() && (K.rowQg.count(oq) || host_knows_qg(oq)))
            {
                ++K.pendWorld;
                ++K.qgPendSkip;
                rej(4, o, d, "quest");
                return;
            }
        }
        best = o;
        bd = d;
    };
    if (fastCands)
    {
        for (UObject *o : *fastCands)
            checkCand(o);
    }
    else
    {
        for (UObject *o : K.idxList)
            if (idx_actor_live(o))
                checkCand(o);
    }
    if (best)
    {
        K.pending = false;
        const double latMs = (now - K.pend.at) * 1000.0;
        ++K.pendFastN;
        K.pendFastSum += latMs;
        K.pendFastMax = std::max(K.pendFastMax, latMs);
        if (C.natlog && C.natlostfix)
        {
            auto ix = K.idx.find(best);
            char b[260];
            snprintf(b, sizeof b, "npc.spawn_match uid=%d actor=%s pid=%d dist_cm=%.0f elapsed_s=%.2f lost_n=%d",
                     e.h.uid, lf_q(w2u(best->GetName())).c_str(), ix != K.idx.end() ? ix->second.pid : -1,
                     std::sqrt(bd), now - K.pend.at, e.lostN);
            logl(b);
        }
        take(e, best, CopyHow::kSpawned, now, me, pup, tgt);
        hide_refused_native(e, K.pend.refusedNative.get());
        K.pend.refusedNative.reset();
        return;
    }
    if (last)
    {
        K.pending = false;
        if (K.pend.isCopy)
        {
            if (K.pendOrphs.size() >= 16)
                K.pendOrphs.erase(K.pendOrphs.begin());
            K.pendOrphs.push_back({K.pend.x, K.pend.y, now + 3.0, std::move(K.pend.before)});
        }
        e.st = NONE;
        double mx = 0, my = 0, mz = 0;
        const bool haveMe = me && loc_of(me, mx, my, mz);
        const s2n_cli::SpawnFailStep step =
            s2n_cli::spawn_retry_fail(g_spawnRetry[K.pend.key], e.actorGen, K.pend.x, K.pend.y, mx, my, haveMe);
        e.failUntil = now + step.backoffS;
        ++g_spawnToWin[K.pend.key];
        if (C.natlog && step.park)
        {
            char pb[260];
            snprintf(pb, sizeof pb, "npc.spawn_park uid=%d nm=%s tries=%d backoff_s=%.0f x=%.0f y=%.0f z=%.0f", e.h.uid,
                     e.h.nm.c_str(), step.tries, step.backoffS, K.pend.x, K.pend.y, K.pend.z);
            logl(pb);
        }
        ++K.spawnFail;
        K.lastErr = "spawn_timeout";
        ++g_pdTo;
        g_pdNear += rj[0];
        g_pdCls += rj[1];
        g_pdHp += rj[2];
        g_pdDead += rj[3];
        g_pdWorld += rj[4];
        if (C.natlog && g_pdTo <= 3)
        {
            char b[420];
            snprintf(b, sizeof b,
                     "npc.spawn_timeout uid=%d nm=%s x=%.0f y=%.0f z=%.0f rej_far=%d rej_cls=%d rej_hp=%d rej_dead=%d "
                     "rej_world=%d nearest=%s near_cm=%.0f",
                     e.h.uid, e.h.nm.c_str(), K.pend.x, K.pend.y, K.pend.z, rj[0], rj[1], rj[2], rj[3], rj[4],
                     nearWhy.empty() ? "none" : lf_q(nearWhy).c_str(), nearD < 1e17 ? std::sqrt(nearD) : -1.0);
            logl(b);
        }
    }
}

auto pend_fast_scan(double now, UObject *me, UObject *pup, UObject *tgt) -> void
{
    if (!K.pending || now - K.pendScanAt < 0.03)
        return;
    K.pendScanAt = now;
    const wchar_t *clsName =
        (K.pend.ci >= 0 && K.pend.ci < (int)g_cls.size()) ? g_cls[K.pend.ci].cls.c_str() : STR("Pawn");
    std::vector<x0::Ref> refs = x0::all_of(clsName, 0.0);
    std::vector<UObject *> cands;
    cands.reserve(refs.size());
    int scanned = 0;
    int skipped = 0;
    for (const x0::Ref &r : refs)
    {
        UObject *o = r.get();
        if (!o || o->HasAnyFlags(RF_ClassDefaultObject) || local_garbage(o))
            continue;
        ++scanned;
        if (o != me && spawn_wait_filter_skip(o))
        {
            ++skipped;
            continue;
        }
        cands.push_back(o);
    }
    spawn_wait_note_scan(scanned, skipped, me);
    pend_tick(now, me, pup, tgt, &cands);
}

auto pend_orph_sweep(double now, UObject *me, UObject *pup, UObject *tgt) -> void
{
    for (auto it = K.pendOrphs.begin(); it != K.pendOrphs.end();)
        it = (now > it->until) ? K.pendOrphs.erase(it) : std::next(it);
    if (K.pendOrphs.empty() || K.pending || K.copyPid <= 0 || now - K.pendOrphScanAt < 0.05)
        return;
    K.pendOrphScanAt = now;
    std::vector<x0::Ref> refs = x0::all_of(C.natcls.c_str(), 0.0);
    for (const x0::Ref &r : refs)
    {
        UObject *o = r.get();
        if (!o || o->HasAnyFlags(RF_ClassDefaultObject) || local_garbage(o) || is_ours(o) || o == me || o == pup ||
            o == tgt || is_pl(o) || K.twin.count(reinterpret_cast<uintptr_t>(o)) != 0)
            continue;
        double x = 0, y = 0, z = 0;
        if (!loc_of(o, x, y, z) || pooled(x, y))
            continue;
        bool match = false;
        for (const auto &po : K.pendOrphs)
        {
            if (po.before.count(o))
                continue;
            const double dx = x - po.x, dy = y - po.y;
            if (dx * dx + dy * dy <= 2000.0 * 2000.0)
            {
                match = true;
                break;
            }
        }
        if (!g_destroyLost.empty())
            destroy_late(o, guid_of(o), now);
        if (!match || pid_of(o) != K.copyPid)
            continue;
        set_hidden(o, true);
        interaction_off(o);
        mute_ak(o, true);
        if (int32_t lu = guid_of(o); lu > 0)
        {
            destroy_model(lu, o, nullptr, "pend_orphan");
            // The model destroy is queued; the grave removes the actor if it
            // is still there once the destroy has had its turn.
            Grave g;
            g.r.set(o);
            g.luid = lu;
            g.at = now;
            g.step = 0;
            K.own.insert(reinterpret_cast<uintptr_t>(o));
            K.graves.push_back(g);
        }
        else
            Call(o, STR("K2_DestroyActor")).run();
        for (auto &po : K.pendOrphs)
            po.before.insert(o);
        if (C.natlog)
            logl("npc.pend_orph_destroy actor=" + lf_q(w2u(o->GetName())) + " pid=" + std::to_string(K.copyPid));
    }
}

auto look_take_slot() -> bool
{
    if (C.natlookpt <= 0)
        return false;
    if (K.lookLeft > 0)
    {
        --K.lookLeft;
        ++K.lookTickUsed;
        return true;
    }
    const int cap = std::max(C.natlookpt, 4);
    if (K.lookTickUsed < cap && K.lookTickUs < 2500.0 && K.lookTickGen < 1)
    {
        ++K.lookTickUsed;
        ++K.lookBudgetExtra;
        return true;
    }
    return false;
}

auto mut_look(Ent &e, UObject *a, double now) -> void
{
    if (e.look.empty())
        return;
    bool due = e.lookDone != e.lookH || now - e.lookChk >= ((e.reapply >= 3 && e.mism != 0) ? C.natlookbk : 10.0);
    if (!due)
        return;
    if (!look_take_slot())
    {
        ++K.lookDefer;
        return;
    }
    int m = -1;
    std::string why;
    if (e.lookDone != e.lookH || e.mism != 0)
    {
        apply_look(a, e.look, m, &why, true);
        if (e.lookDone == e.lookH)
            ++e.reapply;
        else
            e.reapply = 0;
        e.lookDone = e.lookH;
        ++K.looksApplied;
        ++K.mutLook;
        e.lookRechk = false;
    }
    else
    {
        std::vector<Part> host, cl;
        parse_look(e.look, host);
        parts_of(a, cl, true);
        m = look_diff(host, cl, &why, true, true);
        e.lookRechk = true;
    }
    e.mism = m;
    e.why = why;
    e.lookChk = now;
}

auto show_if_ready(Ent &e, UObject *a, double now) -> void
{
    if (host_hid(e))
    {
        if (!e.hHid)
        {
            e.hHid = true;
            vis_log(e, "hidden: the NPC is hidden on the host");
        }
        if (e.shown)
        {
            set_hidden(a, true);
            e.shown = false;
        }
        return;
    }
    if (e.hHid)
    {
        e.hHid = false;
        vis_log(e, "shown again: the host unhid the NPC");
    }
    if (s2n_cli::fixed_row_keeps_look(C.natfixed != 0, e.h.fl, e.how, !e.look.empty()) || e.h.mut())
    {
        if (!e.shown && (e.h.fl & 1))
        {
            set_hidden(a, false);
            e.shown = true;
        }
        if (e.h.mut() && C.natmutlook && C.natlook)
            mut_look(e, a, now);
        return;
    }
    bool lkDue =
        C.natlook && !e.look.empty() &&
        (e.lookDone != e.lookH ||
         now - e.lookChk >= ((e.reapply >= 3 && e.mism != 0) ? C.natlookbk : (now - e.takeAt < 30 ? 3.0 : 10.0)));
    if (lkDue && !look_take_slot())
    {
        lkDue = false;
        ++K.lookDefer;
    }
    if (lkDue)
    {
        int m = -1;
        bool soon = false;
        std::string why;
        bool wait = C.natlookld > 0 && (e.lookDone != e.lookH || e.mism != 0) && !look_ready(e.look, K.ldLeft);
        if (wait)
        {
            ++K.lookWait;
            soon = true;
        }
        else if (e.lookDone != e.lookH || e.mism != 0)
        {
            int genOk0 = g_genOk;
            int genRe0 = g_genRe;
            apply_look(a, e.look, m, &why);
            if (g_genRe != genRe0)
                ++K.lookTickGen;
            if (C.natgenmre && g_genOk != genOk0)
            {
                e.mDone[0] = e.mDone[1] = 0;
                ++g_genMre;
            }
            if (e.lookDone == e.lookH)
                ++e.reapply;
            else
                e.reapply = 0;
            e.lookDone = e.lookH;
            e.mism = m;
            e.why = why;
            ++K.looksApplied;
            e.lookRechk = false;
        }
        else
        {
            std::vector<Part> host, cl;
            face_retire(a);
            parse_look(e.look, host);
            parts_of(a, cl, true);
            for (const Part &p : cl)
                if (p.made && p.self && p.comp)
                    face_setup(p.comp, prop_obj(a, STR("Mesh")));
            std::string gs = gen_on() ? look_gen(e.look) : std::string();
            std::string gmw;
            bool natg = !gs.empty() && gen_of(a) != 0 && C.natgenmk && C.natlooksec;
            int gmiss = gs.empty() ? 0 : gen_keep(host, cl, &gmw);
            e.mism = look_diff(host, cl, &why, !gs.empty(), false, natg) + gmiss;
            e.why = why + (gmiss > 0 ? gmw : std::string());
            if (!gs.empty() && !gen_same(a, gs) && !look_gave_up(a, gs))
            {
                ++e.mism;
                e.why += " gerador";
            }
            e.lookRechk = true;
            soon = C.natwpnlook == 0 && e.mism != 0 && e.reapply < 3;
        }
        e.lookChk = soon ? -100 : now;
    }
    const bool inCombat = ((e.h.cb & 1) != 0) || ((e.h.fl & 16) != 0);
    const double showLim = inCombat ? std::min(C.natshow, 0.5) : C.natshow;
    if (!e.shown && (e.h.fl & 1) && (e.lookDone != 0 || !C.natlook || now - e.takeAt >= showLim))
    {
        if (e.lookDone == 0 && C.natlook)
        {
            ++K.noLook;
            if (inCombat)
                ++K.combatEarlyUnhide;
        }
        set_hidden(a, false);
        e.shown = true;
    }
}

auto combat_tick(Ent &e, UObject *a, double now, bool hc) -> void
{
    if (!C.natcb || !e.h.ext || e.vend)
        return;
    auto tq = Clock::now();
    const bool chgWpn = c_bool(a, STR("IsChangingWeapon"), false);
    if (chgWpn)
    {
        if (e.wpnChgSince < 0)
            e.wpnChgSince = now;
    }
    else
        e.wpnChgSince = -1;
    const bool wpnSwapBusy =
        chgWpn && e.eqDead != e.h.eq && (now - e.wpnChgSince < 2.5) && (e.eqChg < 0 || now - e.eqChg < 2.5);
    // Settle a pending native equip and run the staged equip once its item exists,
    // between the slot gate's polls.
    if (e.h.eq >= 1 && e.h.eq <= 3 && !wpnSwapBusy && wpn_confirm(a, e.luid, e.h.uid, e.how, now) > 0)
    {
        e.eqChg = now;
        e.wpnChk = now + 1.5;
        e.wpnAt = 0;
    }
    bool eqNew = C.nateqsync && e.h.eq != e.eqSeen;
    const auto eqGateIt = g_eqGate.find(e.h.uid);
    static const s2nwpn::EqGate kNoEqGate{};
    if (e.h.eq >= 0 && e.h.eq <= 3 &&
        s2nwpn::eq_poll_due(eqGateIt != g_eqGate.end() ? eqGateIt->second : kNoEqGate, e.h.eq, eqNew, now - e.eqAt))
    {
        if (eqNew && now - e.eqAt < 2.0)
        {
            ++g_eqNow;
            static int s_eqNowLog = 0;
            if (C.natlog && s_eqNowLog < 60)
            {
                ++s_eqNowLog;
                double lx = 0, ly = 0, lz = 0;
                loc_of(a, lx, ly, lz);
                char eb[160];
                snprintf(eb, sizeof eb, "npc.wpn_now uid=%d eq=%d x=%lld y=%lld z=%lld", e.h.uid, e.h.eq, (long long)lx,
                         (long long)ly, (long long)lz);
                logl(eb);
            }
        }
        if (eqNew && e.eqDead >= 0 && e.eqDead != e.h.eq)
        {
            e.eqDead = -1;
            e.eqDeadAt = -100;
        }
        e.eqAt = now;
        e.eqSeen = e.h.eq;
        int ceq = c_u8(a, STR("GetMainHandEquipType"), -1);
        AnimSt wcs;
        anim_state(body_ai(e, a, now), wcs);
        const bool hostHasW = ((e.h.cb >> 18) & 1) != 0 && (e.h.cb & 2) != 0;
        // Both writers of the copy's main-hand slot share one gate per uid, so a
        // host sample that alternates every few ticks cannot make them take
        // turns re-equipping the same NPC.
        const s2nwpn::EqPick pick = s2nwpn::eq_pick(g_eqGate[e.h.uid], e.h.eq, ceq, wcs.hasW > 0, hostHasW, now);
        const bool wantNow = pick.act && ceq >= 0;
        const bool wantFix = wantNow && C.nateqfix;
        // The gate answers with the slot the copy should hold; the raw host
        // sample may still be oscillating inside its settle window. Every
        // writer and the want/dead bookkeeping use the gated slot so neither
        // takes turns re-equipping the same NPC on alternating samples.
        const int eqAct = wantNow ? pick.eq : e.h.eq;
        if (ceq >= 0 && ceq == eqAct && !wantNow)
        {
            e.eqWant = -1;
            e.eqDead = -1;
            e.eqDeadAt = -100;
            g_eqStuck.erase(e.h.uid);
        }
        if (g_eqOwnFlag != C.nateqsync)
        {
            g_eqOwnFlag = C.nateqsync;
            g_eqOwnLog = 0;
        }
        bool chgNow = wantFix && wpnSwapBusy;
        bool noFx = wantFix && !chgNow && e.eqWant == eqAct;
        if (noFx && e.eqDead != eqAct)
        {
            e.eqDead = eqAct;
            e.eqDeadAt = now;
            ++g_eqNoFx;
            g_eqStuck.insert(e.h.uid);
            if (C.natlog && g_eqNoFxLog < 40)
            {
                ++g_eqNoFxLog;
                UObject *wm = c_obj(a, STR("GetWeaponInHandsMeshComponent"));
                UObject *wa = wm ? c_obj(wm, STR("GetSkeletalMeshAsset")) : nullptr;
                char b[360];
                snprintf(b, sizeof b,
                         "npc.wpn_nofx uid=%d nm=%s how=%s host_eq=%d copy_eq=%d changing=%d hidden=%d hand_mesh=%s",
                         e.h.uid, e.h.nm.c_str(), copy_how_name(e.how), e.h.eq, ceq, chgNow ? 1 : 0,
                         prop_bool(a, STR("bHidden"), false) ? 1 : 0, wa ? lf_q(w2u(wa->GetName())).c_str() : "-");
                logl(b);
            }
        }
        // A weapon SID change must reach the native equip even when the copy
        // already sits in the right slot; it is one call per host SID change and
        // wpn_apply has its own pacing, so it cannot feed the slot ping-pong.
        auto wci = g_wsCli.find(e.h.uid);
        const bool sidNew = wci != g_wsCli.end() && !wci->second.want.empty() && wci->second.tried != wci->second.want;
        const int applied = (wantNow || sidNew) && !wpnSwapBusy ? wpn_apply(a, e.luid, e.h.uid, eqAct, now) : 0;
        if (applied == s2nwpn::kApplyHeld)
        {
            // The empty-hand watch set this copy unarmed: nothing may re-equip it
            // until the hold lapses.
            e.eqChg = now;
        }
        else if (applied > 0)
        {
            if (C.nateqsync)
                e.eqWant = eqAct;
            e.eqChg = now;
            e.wpnChk = now + 1.5;
            e.wpnAt = 0;
            if (C.natlog && g_eqOwnLog < 80)
            {
                ++g_eqOwnLog;
                double lx = 0, ly = 0, lz = 0;
                loc_of(a, lx, ly, lz);
                char eb[220];
                snprintf(eb, sizeof eb,
                         "npc.wpn_swap uid=%d via=wpn_apply eq=%d copy_eq=%d nateqsync=%d x=%lld y=%lld z=%lld",
                         e.h.uid, e.h.eq, ceq, C.nateqsync, (long long)lx, (long long)ly, (long long)lz);
                logl(eb);
            }
        }
        else if (wantFix && !wpnSwapBusy && !(e.eqDead == eqAct && (now - e.eqDeadAt) < 5.0))
        {
            if (e.eqDead == eqAct)
                e.eqDeadAt = now;
            e.eqWant = eqAct;
            // L3: ChangeMainHandWeapon equips from the copy's own inventory, and a
            // spawned Nola_NpcCopy has no weapon item. Create it so the engine
            // path has something to draw (the native XsEquip path above only ever
            // claimed success).
            if (e.how == CopyHow::kSpawned)
                wpn_ensure_item(e.luid, e.h.uid, now);
            UObject *wm = obj_at(a, STR("Mesh"));
            bool noAnim = C.natwpnguard && (!wm || !obj_at(wm, STR("AnimScriptInstance")));
            if (noAnim)
                ++g_kEqNoAnim;
            Call c(a, STR("ChangeMainHandWeapon"));
            c.i(STR("MainHandEquipment"), eqAct)
                .fl(STR("HideWeaponTimeLimit"), 0.f)
                .bl(STR("bShouldSkipAnimation"), noAnim);
            ++t_wpnOurs;
            bool okc = c.run();
            --t_wpnOurs;
            InterlockedIncrement(&g_wpOurs);
            okc ? ++K.eqSet : ++K.eqFail;
            e.eqChg = now;
            e.wpnChk = now + 1.5;
            e.wpnAt = 0;
            if (C.natlog && g_eqOwnLog < 80)
            {
                ++g_eqOwnLog;
                double lx = 0, ly = 0, lz = 0;
                loc_of(a, lx, ly, lz);
                char eb[240];
                snprintf(
                    eb, sizeof eb,
                    "npc.wpn_swap uid=%d via=change_main_hand ok=%d eq=%d copy_eq=%d nateqsync=%d x=%lld y=%lld z=%lld",
                    e.h.uid, okc ? 1 : 0, e.h.eq, ceq, C.nateqsync, (long long)lx, (long long)ly, (long long)lz);
                logl(eb);
            }
        }
    }
    if ((e.wpnChk > 0 && now >= e.wpnChk) || now - e.shAt >= 5)
    {
        bool chk = e.wpnChk > 0 && now >= e.wpnChk;
        e.shAt = now;
        e.wpnChk = 0;
        if (c_obj(a, STR("GetWeaponInHandsMeshComponent")))
        {
            if (C.natwpnhid && !e.shown)
            {
                e.wpnAt = now;
                wpn_sync(a, prop_bool(a, STR("bHidden"), false));
            }
            int n = shooter_off(a);
            if (n > 0)
                K.shOff += n;
            if (chk)
            {
                if (C.natwpnlook)
                    e.lookDone = 0;
                else
                    e.lookChk = -100;
            }
        }
    }
    if (e.h.ls >= 1 && e.h.ls <= 12)
    {
        if (e.h.ls == e.lsDone && (e.lsLost || now - e.lsChkAt >= 0.75))
        {
            e.lsChkAt = now;
            AnimSt lcs;
            anim_state(body_ai(e, a, now), lcs);
            if (e.lsLost || (lcs.ls >= 0 && lcs.ls != e.h.ls))
            {
                e.lsDone = -1;
                e.lsLost = false;
            }
        }
        if (e.h.ls != e.lsDone)
        {
            UObject *m = single(g_vp, STR("CustomConsoleManagerVP"));
            bool ok = false;
            if (m)
            {
                Call c(m, STR("XNpcSetLookAtOwnerState"));
                c.i(STR("NpcUID"), e.luid).i(STR("LookAtOwnerState"), e.h.ls);
                ok = c.run();
            }
            ok ? ++K.lsSet : ++K.lsFail;
            e.lsDone = e.h.ls;
            e.lsChkAt = now;
            e.lsLost = false;
        }
    }
    if (C.natwound)
    {
        if ((e.h.cb & 16) && !(e.cbPrev & 16) && !C.natwoundfix)
        {
            cc_uid(g_vp, STR("CustomConsoleManagerVP"), STR("XWoundNpcByUID"), STR("NpcUID"), e.luid);
            ++K.wound;
        }
        if ((e.h.cb & 32) && !(e.cbPrev & 32))
        {
            kin_release(e);
            if (UObject *bai = body_ai(e, a, now))
                mont_stop_all(bai, nullptr, 0, 0.1f);
            cc_uid(g_vp, STR("CustomConsoleManagerVP"), STR("XKnockDownNpc"), STR("NpcUID"), e.luid);
            ++K.knock;
            e.knockActive = true;
            e.knockAt = now;
            e.kfTries = 1;
            e.mDone[0] = e.mDone[1] = 0;
        }
        else if (!(e.h.cb & 32) && (e.cbPrev & 32))
        {
            e.knockActive = false;
            e.kfTries = 0;
            e.knockUpUntil = now + 0.5;
        }

        if (C.natwoundfix)
        {
            bool hw = (e.h.cb & 16) != 0, hk = (e.h.cb & 32) != 0;
            bool rw = hw && !(e.cbPrev & 16), fw = !hw && (e.cbPrev & 16), rk = hk && !(e.cbPrev & 32),
                 fk = !hk && (e.cbPrev & 32);
            bool tick = now - e.wfAt >= 0.5;
            int cw = -1, ck = -1;
            float chp = 0.f, mh = 1.f;
            if (rw || fw || rk || fk || tick)
            {
                e.wfAt = now;
                cw = c_u8(a, STR("GetWoundedState_BP"), -1);
                ck = c_u8(a, STR("GetKnockedDownState"), -1);
                chp = c_float(a, STR("GetHP"), 0.f);
                mh = c_float(a, STR("GetMaxHP"), 1.f);
            }
            auto wlog = [&](const char *ev, const char *act) {
                char b[300];
                snprintf(
                    b, sizeof b,
                    "npc.wound act=%s uid=%d ev=%s host_cb=%d host_hp=%.0f copy_hp=%.0f copy_wound=%d copy_knock=%d",
                    act, e.h.uid, ev, e.h.cb & 48, s2nmc::hp_want(e.h.hp, e.h.hpS, mh), chp, cw, ck);
                logl(b);
            };
            auto fall = [&](const char *ev) {
                if (!alive_of(a))
                    return;
                Call f(a, STR("FallWounded"));
                f.i(STR("NewWoundedType"), 1);
                bool ok = f.run();
                ++K.wound;
                ++e.wfTries;
                wlog(ev, ok ? "fall_wounded_ok" : "fall_wounded_fail");
                e.wfSince = now;
            };
            if (rk)
                wlog("knock_up", "knock_down_npc");
            if (rw || fw)
                e.wfTries = 0;
            if (ck >= 0 && hk)
            {
                if (ck == 0)
                {
                    if (now - e.knockAt >= 1.5 && e.kfTries < 4 && alive_of(a))
                    {
                        ++e.kfTries;
                        e.knockAt = now;
                        e.knockActive = true;
                        kin_release(e);
                        if (UObject *bai = body_ai(e, a, now))
                            mont_stop_all(bai, nullptr, 0, 0.1f);
                        cc_uid(g_vp, STR("CustomConsoleManagerVP"), STR("XKnockDownNpc"), STR("NpcUID"), e.luid);
                        ++K.knock;
                        wlog("knock_retry", "knock_missing");
                    }
                    if ((e.h.fl & kHostZombie) != 0)
                        e.knockActive = true;
                }
                else
                    e.knockActive = true;
            }
            if (cw >= 0)
            {
                bool localW = !hw && cw > 0, missW = hw && cw == 0, localK = !hk && ck > 0;
                if (!localW && !missW)
                    e.wfTries = 0;
                if (e.wfTries >= 10)
                    localW = missW = false;
                if (fw)
                    wlog("wound_down", cw > 0 ? "wake_up" : "already_up");
                if (fk)
                    wlog("knock_down", ck > 0 ? "wait_native_end" : "already_up");
                if (localW || missW)
                {
                    if (e.wfSince < 0)
                        e.wfSince = now;
                }
                else
                    e.wfSince = -1;
                if (localK)
                {
                    if (e.kfSince < 0)
                        e.kfSince = now;
                }
                else
                {
                    e.kfSince = -1;
                    e.kfRecTries = 0;
                }
                if (rw)
                {
                    if (cw == 0)
                        fall("wound_up");
                    else
                        wlog("wound_up", "already_wounded");
                }
                else if (missW && now - e.wfSince >= 1.0)
                    fall("wound_missing");
                if (localW && cw > 0 && now - e.wfSince >= 1.0)
                {
                    Call f(a, STR("ForceSetHP"));
                    f.i(STR("HP"), (int32_t)std::min<double>(mh, std::max(s2nmc::hp_want(e.h.hp, e.h.hpS, mh), 36.0)));
                    bool o1 = f.run();
                    Call w(a, STR("WakeUpWounded"));
                    bool o2 = w.run();
                    ++e.wfTries;
                    wlog("wound_wake", o1 && o2 ? "wake_ok" : "wake_fail");
                    e.wfSince = now;
                }
                if (localK && now - e.kfSince >= 15.0)
                {
                    if (e.kfRecTries < 3)
                    {
                        ++e.kfRecTries;
                        e.knockActive = false;
                        e.knockUpUntil = now + 0.5;
                        e.mDone[0] = e.mDone[1] = 0;
                        if (UObject *bai = body_ai(e, a, now))
                        {
                            mont_stop_all(bai, nullptr, 0, 0.1f);
                            x0::prop_set<bool>(x0::Ref::of(bai), "HitData.bKnockedDown", false);
                        }
                        if (alive_of(a))
                        {
                            Call w(a, STR("WakeUpWounded"));
                            w.run();
                        }
                        wlog("knock_stuck", "force_recover");
                    }
                    else
                        wlog("knock_stuck", "recover_cap");
                    e.kfSince = now;
                }
            }
        }
    }
    K.hits += (((e.h.cb >> 8) & 255) - ((e.cbPrev >> 8) & 255) + 256) % 256;
    e.cbPrev = e.h.cb;
    sec_add(T_CMB, tq);
    UObject *insts[2] = {body_ai(e, a, now), weap_ai(e, a, now)};
    if (C.nathit && insts[0] && s2n_vis::hit_seq_accept(e.hitRx.seq, e.hitDoneHas, e.hitDoneSeq))
    {
        if (const HitDataLayout *hl = hit_layout_of(insts[0]))
            (void)hit_apply_seh(insts[0], hl, e.hitRx.part, e.hitRx.dir, e.hitRx.v);
    }
    for (int k = 0; k < 2; ++k)
    {
        if ((e.h.cb & 32) != 0)
        {
            e.mDone[0] = e.mDone[1] = 0;
            break;
        }
        UObject *ai = insts[k];
        if (!ai)
            continue;
        int hs = k ? e.h.ws : e.h.bs;
        if (k == 0 && hs != 0 && e.err > C.natmerr && (!C.natmgate || e.mon[0].seq != hs || root_mont(e.mon[0].path)))
        {
            if (wpnSwapBusy)
            {
                ++g_mEqHold;
                continue;
            }
            ++K.mGate;
            if (!C.natmgate || e.mGateSeq != hs)
            {
                if (C.natmovl)
                    K.mGateStop += mont_stop_all(ai, nullptr, 0, 0.2f);
                else if (UObject *cur = mont_cur(ai))
                {
                    if (mont_stop(ai, cur, 0.2f))
                        ++K.mGateStop;
                }
                e.mGateSeq = hs;
            }
            else
                ++K.mGateKeep;
            e.mDone[0] = 0;
            continue;
        }
        if (k == 0)
            e.mGateSeq = 0;
        if (hs != 0)
        {
            if (e.mDefer[k] && e.mDefer[k] != hs)
            {
                if (!hc)
                    ++g_mLostCalm;
                e.mDefer[k] = 0;
            }
            if (C.natmre && e.mon[k].seq != hs)
            {
                if (e.mdWait[k] < 0)
                    e.mdWait[k] = now;
                else if (now - e.mdWait[k] > 1.0 && e.mdWaitSeq[k] != hs)
                {
                    e.mdWaitSeq[k] = hs;
                    ++g_mxWait;
                    if (g_mxLog < 60)
                    {
                        ++g_mxLog;
                        char b[200];
                        snprintf(b, sizeof b, "npc.mont_wait uid=%d slot=%d hs=%d rx_seq=%d wait_s=%.1f", e.h.uid, k,
                                 hs, e.mon[k].seq, now - e.mdWait[k]);
                        logl(b);
                    }
                }
            }
            else
                e.mdWait[k] = -1;
            if (C.natmre && k == 0 && hs == e.mDone[0] && e.mon[0].seq == hs && !e.mon[0].path.empty() &&
                now - e.mdAt > 0.25)
            {
                e.mdAt = now;
                UObject *cur = mont_cur(ai);
                std::string hp = unpack_path(e.mon[0].path);
                if (C.natmovl && cur)
                {
                    if (UObject *b = resident(u2w(hp)))
                        if (b != cur && mont_inst(ai, b))
                            cur = b;
                }
                std::string cp = cur ? w2u(cur->GetPathName()) : std::string();
                UObject *hm = cur ? nullptr : resident(u2w(hp));
                float hl = hm ? c_float(hm, STR("GetPlayLength"), -1.f) : -1.f;
                float hr = e.mon[0].rate > 0 ? e.mon[0].rate / 1000.f : 1.f;
                bool live = cur || hl < 0 || (hl - e.mon[0].pos) / hr > now - e.mon[0].recv + 0.5;
                if (!live)
                    ++g_mxShort;
                if (cp != hp && e.mdEndSeq != hs && live)
                {
                    e.mdEndSeq = hs;
                    cur ? ++g_mxOther : ++g_mxEnd;
                    if (g_mxLog < 60)
                    {
                        ++g_mxLog;
                        char b[400];
                        snprintf(b, sizeof b,
                                 "npc.mont_end why=%s uid=%d hs=%d host=%s host_pos=%.2f rate=%d age_s=%.2f copy=%s",
                                 cur ? "other" : "ended", e.h.uid, hs, lf_q(hp.substr(hp.rfind('/') + 1)).c_str(),
                                 e.mon[0].pos, e.mon[0].rate, now - e.mon[0].recv,
                                 cp.empty() ? "-" : lf_q(cp.substr(cp.rfind('/') + 1)).c_str());
                        logl(b);
                    }
                }
            }
            if (hs != 0 && hs == e.mDone[k] && (e.h.cb & 4) != 0 && e.mon[k].seq == hs && !e.mon[k].path.empty())
            {
                const bool hostHasW = !(e.h.cb & (1 << 18)) || (e.h.cb & 2) != 0;
                const int ceq = wpnSwapBusy ? -1 : c_u8(a, STR("GetMainHandEquipType"), -1);
                if (hostHasW && !wpnSwapBusy && (e.h.eq <= 0 || ceq == e.h.eq) && !mont_cur(ai) &&
                    (k != 0 || !c_bool(a, STR("IsReloadAnimationActive"), false)) && now - e.reloadRetryAt[k] >= 0.4)
                {
                    if (e.reloadRetrySeq[k] != hs)
                    {
                        e.reloadRetrySeq[k] = hs;
                        e.reloadRetryN[k] = 0;
                    }
                    UObject *hm = resident(u2w(unpack_path(e.mon[k].path)));
                    float hl = hm ? c_float(hm, STR("GetPlayLength"), -1.f) : -1.f;
                    float hr = C.natmsec && e.mon[k].rate > 0 ? e.mon[k].rate / 1000.f : 1.f;
                    double atEst = e.mon[k].pos + std::clamp(now - e.mon[k].recv, 0.0, 2.0) * hr;
                    if (e.reloadRetryN[k] < 3 && (hl < 0 || atEst < hl - 0.15))
                    {
                        e.reloadRetryAt[k] = now;
                        ++e.reloadRetryN[k];
                        e.mDone[k] = 0;
                    }
                }
            }
            if (hs == e.mDone[k] || e.mon[k].seq != hs)
                continue;
            if (C.nateqsync && e.h.eq >= 0 && e.h.eq <= 3 && e.eqDead != e.h.eq)
            {
                int ceq = wpnSwapBusy ? -1 : c_u8(a, STR("GetMainHandEquipType"), -1);
                if (wpnSwapBusy || (ceq >= 0 && ceq != e.h.eq && now - e.eqChg < 2.5))
                {
                    if (e.mDefer[k] != hs)
                    {
                        e.mDefer[k] = hs;
                        ++g_mEqSkip;
                    }
                    continue;
                }
            }
            e.mDefer[k] = 0;
            if (e.mon[k].path.empty())
            {
                e.mDone[k] = hs;
                ++K.mDyn;
                continue;
            }
            std::wstring wp = u2w(unpack_path(e.mon[k].path));
            if (!asset_ready(wp))
            {
                int st = asset_state(wp);
                if (st == 1)
                {
                    ++K.mAsyncWait;
                    continue;
                }
                if (st == 2)
                {
                    if (K.mLoadLeft <= 0)
                    {
                        ++K.mLoadDefer;
                        continue;
                    }
                    --K.mLoadLeft;
                    ++g_asSync;
                }
            }
            if (k == 0 && wpnSwapBusy)
            {
                ++g_mEqHold;
                continue;
            }
            if (k == 0 && C.natmovl)
            {
                mont_set_tick(e, ai, hs, now);
                continue;
            }
            e.mDone[k] = hs;
            UObject *m = find_asset_once(wp);
            if (!m)
            {
                ++K.mMiss;
                continue;
            }
            if (C.natmroot)
                keep_loaded(m);
            float rt = C.natmsec && e.mon[k].rate > 0 ? e.mon[k].rate / 1000.f : 1.f;
            double at = std::max(0.0, e.mon[k].pos + std::clamp(now - e.mon[k].recv, 0.0, 2.0) * rt);
            if (C.natmsec)
                at = msec_at(m, e.mon[k].pos, at, e.mon[k].nx);
            const bool isPlay = C.natmshort ? mont_playing(ai, m) : false;
            const bool isCur = mont_cur(ai) == m;
            const bool canSync = (C.natcover || C.natmsec) != 0;
            const s2n_vis::ClientMontDecision dec =
                s2n_vis::client_mont_action(C.natmshort != 0, e.mon[k].loopHold, isPlay, isCur, canSync, at);
            if (dec.op == s2n_vis::ClientMontOp::kSetPos && mont_setpos(ai, m, dec.pos))
            {
                ++g_mSync;
                if (C.natmsec)
                    mont_msec(ai, m, e.mon[k].rate, e.mon[k].nx);
                continue;
            }
            float len = mont_play(ai, m, dec.pos, k == 0 || !C.natmkeep, rt);
            if (len > 0)
            {
                ++K.mPlay;
                if (C.natmsec)
                    mont_msec(ai, m, 0, e.mon[k].nx);
            }
            else
                ++K.mFail;
        }
        else if (C.natmstop && now - e.eqChg > 2.5)
        {
            if (e.mDefer[k])
            {
                if (!hc)
                    ++g_mLostCalm;
                e.mDefer[k] = 0;
            }
            if (UObject *cur = mont_cur(ai))
            {
                if (wpnSwapBusy)
                    ++g_mEqHold;
                else if (k == 0 && C.natmovl)
                    K.mStop += mont_stop_all(ai, nullptr, 0, 0.25f);
                else if (mont_stop(ai, cur, 0.25f))
                    ++K.mStop;
            }
        }
    }
    sec_add(T_MONT, tq);
    if (hc && now - e.statAt >= 0.5)
    {
        e.statAt = now;
        AnimSt cs;
        anim_state(insts[0], cs);
        ++K.cN;
        K.cIn += cs.inCombat > 0;
        K.cW += cs.hasW > 0;
        K.cLs += cs.ls == e.h.ls;
        K.cEq += c_u8(a, STR("GetMainHandEquipType"), -1) == e.h.eq;
        ++K.thrN;
        K.thrOn += c_bool(a, STR("IsInThreat"), false) ? 1 : 0;
        K.cInC += cs.inCombat > 0;
        if (UObject *atk = prop_obj(a, STR("AttackComponent")))
        {
            ++K.atkN;
            bool own = rd_u8_seh(reinterpret_cast<const uint8_t *>(atk) + 0xA8) == 1;
            K.atkShoot += own;
            if (own && C.natkinpin && e.how != CopyHow::kAdoptSoft && !e.vend)
            {
                double px, py, pz;
                if (loc_of(a, px, py, pz))
                {
                    int r = s2n_moveto_native_rot((uint32_t)e.luid, px, py, e.h.zg, 2, (float)std::max(60.0, C.natsucc),
                                                  24, 3 | 8, 2, e.h.yaw);
                    if (r == 0)
                    {
                        ++g_kPin;
                        e.ordAt = now;
                        e.ox = px;
                        e.oy = py;
                        e.ogait = 2;
                        e.ows = 2;
                    }
                    else
                        ++g_kPinFail;
                }
            }
        }
        if (insts[0])
        {
            auto *ab = reinterpret_cast<const uint8_t *>(insts[0]);
            int sd = off_of(insts[0], STR("StateData")), la = off_of(insts[0], STR("LookAtData"));
            if (sd >= 0)
                K.relaxN += rd_u8_seh(ab + sd + 0x36) > 0;
            if (la >= 0)
                K.cLook += rd_u8_seh(ab + la + 0x13C) > 0;
        }
    }
    sec_add(T_STAT, tq);
}

auto anim_force(Ent &e, UObject *a, double now, bool hc) -> void
{
    if (!C.natforce || !C.natcb || !e.h.ext || e.vend || e.how == CopyHow::kAdoptSoft || !(e.h.fl & 1))
        return;
    auto t0 = Clock::now();
    if (hc)
        e.frcUntil = now + 1.0;
    bool hb = ((e.h.cb >> 18) & 1) != 0;
    int inC = hb ? (e.h.cb & 1) : (hc ? 1 : 0);
    int cl = hb ? ((e.h.cb >> 16) & 1) : (hc ? 1 : 0);
    int rx = hb ? ((e.h.cb >> 17) & 1) : 0;
    if (C.natforce & 1)
        if (UObject *ai = body_ai(e, a, now))
        {
            auto *b = reinterpret_cast<uint8_t *>(ai);
            int sd = off_of(ai, STR("StateData")), la = off_of(ai, STR("LookAtData"));
            if (sd >= 0 && la >= 0)
            {
                if (e.frcAt >= 0)
                    (rd_u8_seh(b + sd + 0x09) == e.frcIn && rd_u8_seh(b + la + 0x13C) == e.frcCl &&
                     rd_u8_seh(b + sd + 0x36) == e.frcRx)
                        ? ++K.frcKept
                        : ++K.frcLost;
                if (e.h.ls >= 1 && e.h.ls <= 12 && e.lsDone == e.h.ls && rd_u8_seh(b + la + 0x132) != e.h.ls)
                    e.lsLost = true;
                wr_u8_seh(b + sd + 0x09, inC);
                wr_u8_seh(b + sd + 0x36, rx);
                if (inC)
                {
                    wr_u8_seh(b + sd + 0x37, 0);
                    wr_u8_seh(b + sd + 0x3A, 0);
                    wr_u8_seh(b + sd + 0x3B, 0);
                }
                wr_u8_seh(b + la + 0x13C, cl);
                if (e.h.ls >= 1 && e.h.ls <= 12)
                    wr_u8_seh(b + la + 0x132, e.h.ls);
                if (e.h.ls >= 1 && e.h.ls <= 12)
                    stance_set(ai, e.h.ls);
                e.frcIn = inC;
                e.frcCl = cl;
                e.frcRx = rx;
                e.frcAt = now;
                ++K.frcW;
            }
        }
    if (C.natforce & 2)
    {
        if (uint8_t *S = ai_s_of(a))
        {
            const uint8_t wantThr = (hc || inC != 0) ? 1 : 0;
            if (e.frcThr)
                (rd_u8_seh(S + 0x1ad) == 1 && rd_u8_seh(S + 0x1ac) == wantThr) ? ++K.thrKept : ++K.thrLost;
            wr_u8_seh(S + 0x1ac, wantThr);
            wr_u8_seh(S + 0x1ad, 1);
            e.frcThr = true;
            auto sk = reinterpret_cast<uintptr_t>(S);
            if (e.thrKey && e.thrKey != sk)
                thr_unmark(e);
            e.thrKey = sk;
            thr_mark(S, true, wantThr);
            if (C.natstsrc && e.h.ls >= 1 && e.h.ls <= 12)
                stsrc_set(e, a, S, e.h.ls);
            else
                stsrc_clear(e, a, S);
        }
        else
            ++K.thrNoS;
    }
    K.frcUs += std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
    ++K.frcN;
}

auto look_stop(Ent &e, UObject *a) -> void
{
    e.lookOn = false;
    UObject *ai = (g_lkFn && a) ? anim_of(prop_obj(a, STR("Mesh"))) : nullptr;
    int la = ai ? off_of(ai, STR("LookAtData")) : -1;
    if (la < 0)
    {
        ++K.lookStopFail;
        return;
    }
    int r = look_stop_raw(reinterpret_cast<uint8_t *>(a), reinterpret_cast<uint8_t *>(ai),
                          reinterpret_cast<uint8_t *>(ai) + la);
    if (r > 0)
        ++K.lookStop;
    else if (r == 0)
        ++K.lookNoop;
    else
        ++K.lookStopFail;
}
auto props_clear_held(Ent &e) -> void
{
    e.heldPropN = 0;
    for (auto &hp : e.heldProps)
        hp = WRef{};
}
auto props_frame(Ent &e) -> void
{
    if (!s2n_vis::props_frame_should_run(C.natprops != 0, e.heldPropN))
        return;
    static FastFn ffSetRelLoc;
    e.heldPropN = s2n_vis::compact_held_props(e.heldProps, e.heldPropN, [&](const WRef &wr) -> bool {
        UObject *sc = wr.get();
        if (!sc)
            return false;
        (void)ffSetRelLoc.call_set_rel_loc(sc, 0.0, 0.0, 0.0, false, true);
        return true;
    });
}
auto props_tick(Ent &e, UObject *a, double now) -> void
{
    if (!C.natprops)
    {
        if (e.heldPropN > 0)
            props_clear_held(e);
        return;
    }
    if (!e.h.ext || !(e.h.cb & kCbPropOk) || !s2n_vis::props_refresh_due(now, e.prAt))
        return;
    e.prAt = now;
    std::vector<UObject *> v;
    int n = props_of(a, v);
    if (n == 0)
    {
        props_clear_held(e);
        e.prSince = -1;
        return;
    }
    if (e.h.cb & kCbProp)
    {
        props_clear_held(e);
        uint8_t cnt = 0;
        for (UObject *x : v)
        {
            if (cnt >= s2n_vis::kMaxHeldProps)
                break;
            e.heldProps[cnt].set(x);
            if (e.heldProps[cnt].raw)
                ++cnt;
        }
        e.heldPropN = cnt;
        e.prSince = -1;
        return;
    }
    if (e.prSince < 0)
    {
        e.prSince = now;
        return;
    }
    if (now - e.prSince < 0.6)
        return;
    int r = 0;
    std::string nm;
    UObject *body = prop_obj(a, STR("Mesh"));
    UObject *root = prop_obj(a, STR("RootComponent"));
    for (UObject *x : v)
    {
        if (x == body || x == root)
        {
            --n;
            continue;
        }
        UObject *par = c_obj(x, STR("GetAttachParent"));
        if (nm.size() < 200)
        {
            if (!nm.empty())
                nm += ",";
            nm += w2u(x->GetName()) + "/" + w2u(x->GetClassPrivate()->GetName()) + "@" +
                  (par ? w2u(par->GetName()) : std::string("none"));
        }
        Call d(x, STR("K2_DestroyComponent"));
        d.ob(STR("Object"), x);
        if (d.run())
            ++r;
    }
    props_clear_held(e);
    g_prCut += r;
    g_prCutFail += n - r;
    ++g_prEv;
    e.prSince = -1;
    if (C.natlog && g_prLog < 80)
    {
        ++g_prLog;
        logl("npc.props_strip uid=" + std::to_string(e.h.uid) + " n=" + std::to_string(n) +
             " destroyed=" + std::to_string(r) + " names=" + lf_q(nm) + " ev=" + std::to_string(g_prEv) +
             " cut=" + std::to_string(g_prCut) + " fail=" + std::to_string(g_prCutFail) +
             " read_fail=" + std::to_string(g_prFail));
    }
}
int g_mbN = 0, g_mbPlay = 0, g_mbFail = 0, g_mbMiss = 0, g_mbDyn = 0, g_mbStop = 0, g_mbGate = 0, g_mbWait = 0,
    g_mbLog = 0;
int g_ivPub[2] = {}, g_ivNoComp = 0;
auto mut_tick(Ent &e, UObject *a, double now, bool kin) -> void
{
    root_lock(e, a, e.rmPin || s2nmab::root_lock(C.natmab, e.h.fl, kin && e.kOn));
    if (!C.natmab || !e.h.ext || e.vend)
        return;
    int iv = s2nmab::inv_of(e.h.fl, C.natmab);
    if (iv >= 0)
    {
        if (uint8_t *ic = inv_comp(a))
        {
            inv_set(reinterpret_cast<uintptr_t>(ic), iv);
            ++g_ivPub[iv];
            float hc = s2nmab::cur_of(e.h.fl, C.natcloak, C.natmab), cc = -1, ct = -1;
            if (hc >= 0 && g_iaFn && cloak_rd_seh(ic, cc, ct))
            {
                ++g_clRx;
                g_clMaxErr = std::max(g_clMaxErr, (int)std::lround(std::fabs(cc - hc) * 100));
                float v = s2nmab::cloak_snap(hc, iv, cc, ct, now - e.clAt, 1.0);
                if (v >= 0)
                {
                    int r = cloak_apply_seh(ic, v);
                    if (r < 0)
                        ++g_clExc;
                    else
                    {
                        if (std::fabs(cc - v) > 1e-3f)
                            ++g_clSnap;
                        else
                            ++g_clRe;
                        e.clAt = now;
                    }
                }
            }
        }
        else
            ++g_ivNoComp;
    }
    if (!s2nmab::mon_on(e.h.fl, C.natmab))
        return;
    UObject *ai = body_ai(e, a, now);
    if (!ai)
        return;
    ++g_mbN;
    s2nmab::MIn in;
    in.hs = e.h.bs;
    in.done = e.mDone[0];
    in.seq = e.mon[0].seq;
    in.path = !e.mon[0].path.empty();
    in.kin = kin && e.kOn;
    in.gate = C.natmgate != 0;
    in.root = in.hs != 0 && root_mont(e.mon[0].path);
    in.err = e.err;
    in.merr = C.natmerr;
    in.mstop = C.natmstop != 0;
    UObject *cur = in.hs == 0 && in.mstop ? mont_cur(ai) : nullptr;
    in.cur = cur != nullptr;
    s2nmab::Act act = s2nmab::mon_act(in);
    if (act == s2nmab::GATE)
    {
        ++g_mbGate;
        if (!C.natmgate || e.mGateSeq != in.hs)
        {
            if (UObject *c = mont_cur(ai))
                mont_stop(ai, c, 0.2f);
            e.mGateSeq = in.hs;
        }
        e.mDone[0] = 0;
        return;
    }
    e.mGateSeq = 0;
    if (act == s2nmab::DYN)
    {
        e.mDone[0] = in.hs;
        ++g_mbDyn;
        return;
    }
    if (act == s2nmab::STOP)
    {
        if (mont_stop(ai, cur, 0.25f))
            ++g_mbStop;
        return;
    }
    if (act != s2nmab::PLAY)
    {
        if (act == s2nmab::WAIT && C.natmsec && in.hs != 0 && in.hs == in.done && in.seq == in.hs && in.path &&
            e.mon[0].recv > e.mbSyncRecv)
        {
            e.mbSyncRecv = e.mon[0].recv;
            std::wstring wp = u2w(unpack_path(e.mon[0].path));
            if (UObject *m = resident(wp); m && mont_cur(ai) == m)
            {
                float rt = e.mon[0].rate > 0 ? e.mon[0].rate / 1000.f : 1.f;
                float cpos = mont_pos(ai, m);
                double loop_dur = 0.0;
                double at = msec_at(m, e.mon[0].pos, s2nmab::play_at(e.mon[0].pos, now - e.mon[0].recv, rt),
                                    e.mon[0].nx, &loop_dur, cpos);
                if (s2nmab::pos_drift(at, cpos, 0.15, loop_dur) && mont_setpos(ai, m, (float)at))
                {
                    ++g_mSync;
                    mont_msec(ai, m, e.mon[0].rate, e.mon[0].nx);
                }
            }
        }
        return;
    }
    std::wstring wp = u2w(unpack_path(e.mon[0].path));
    if (!asset_ready(wp))
    {
        int st = asset_state(wp);
        if (st == 1)
        {
            ++g_mbWait;
            return;
        }
        if (st == 2)
        {
            if (K.mLoadLeft <= 0)
            {
                ++g_mbWait;
                return;
            }
            --K.mLoadLeft;
            ++g_asSync;
        }
    }
    e.mDone[0] = in.hs;
    e.mbSyncRecv = e.mon[0].recv;
    UObject *m = find_asset_once(wp);
    if (!m)
    {
        ++g_mbMiss;
        return;
    }
    if (C.natmroot)
        keep_loaded(m);
    float rt = C.natmsec && e.mon[0].rate > 0 ? e.mon[0].rate / 1000.f : 1.f;
    double at = s2nmab::play_at(e.mon[0].pos, now - e.mon[0].recv, rt);
    if (C.natmsec)
        at = msec_at(m, e.mon[0].pos, at, e.mon[0].nx);
    const bool isPlay = C.natmshort ? mont_playing(ai, m) : false;
    const bool isCur = mont_cur(ai) == m;
    const s2n_vis::ClientMontDecision dec =
        s2n_vis::client_mont_action(C.natmshort != 0, e.mon[0].loopHold, isPlay, isCur, C.natmsec != 0, at);
    if (dec.op == s2n_vis::ClientMontOp::kSetPos && mont_setpos(ai, m, dec.pos))
    {
        ++g_mSync;
        if (C.natmsec)
            mont_msec(ai, m, e.mon[0].rate, e.mon[0].nx);
        return;
    }
    float len = mont_play(ai, m, dec.pos, true, rt);
    if (len > 0)
    {
        ++g_mbPlay;
        if (C.natmsec)
            mont_msec(ai, m, 0, e.mon[0].nx);
    }
    else
        ++g_mbFail;
    if (C.natlog && g_mbLog < 40)
    {
        ++g_mbLog;
        logl("npc.mut_mont ok=" + std::to_string(len > 0 ? 1 : 0) + " uid=" + std::to_string(e.h.uid) + " seq=" +
             std::to_string(in.hs) + " kin=" + std::to_string(in.kin ? 1 : 0) + " path=" + lf_q(e.mon[0].path));
    }
}
struct LocoDbg
{
    int xg = -1, xhs = -1, dirty = -1;
    float xsp = -1, mws = -1, run668 = -1, f1b0 = -1, f1b4 = -1, f19c = -1;
    double armv = -1;
};
auto loco_dbg_seh(uint8_t *a, LocoDbg &d) -> void
{
    __try
    {
        uint8_t *rec = *reinterpret_cast<uint8_t **>(a + 0x650);
        if (reinterpret_cast<uintptr_t>(rec) < 0x10000)
            return;
        d.f19c = *reinterpret_cast<float *>(rec + 0x19c);
        uint8_t *p658 = *reinterpret_cast<uint8_t **>(rec + 0x658);
        if (reinterpret_cast<uintptr_t>(p658) >= 0x10000)
        {
            d.f1b0 = *reinterpret_cast<float *>(p658 + 0x1b0);
            d.f1b4 = *reinterpret_cast<float *>(p658 + 0x1b4);
        }
        uint8_t *p668 = *reinterpret_cast<uint8_t **>(rec + 0x668);
        if (reinterpret_cast<uintptr_t>(p668) >= 0x10000)
        {
            d.dirty = p668[0x1e8];
            d.run668 = *reinterpret_cast<float *>(p668 + 0x1f0);
        }
        uint8_t *cmc = *reinterpret_cast<uint8_t **>(a + 0x338);
        if (reinterpret_cast<uintptr_t>(cmc) >= 0x10000)
        {
            d.mws = *reinterpret_cast<float *>(cmc + 0x268);
            d.armv = std::hypot(*reinterpret_cast<double *>(cmc + 0xf80), *reinterpret_cast<double *>(cmc + 0xf88));
        }
        uint8_t *x = nullptr;
        if (reinterpret_cast<uintptr_t>(p658) >= 0x10000 && *reinterpret_cast<int32_t *>(p658 + 0x5ac) != 0)
        {
            uint8_t *u2 = *reinterpret_cast<uint8_t **>(a + 0xad0);
            if (reinterpret_cast<uintptr_t>(u2) >= 0x10000)
                x = u2 + 0x450;
        }
        else
        {
            uint8_t *u = *reinterpret_cast<uint8_t **>(a + 0xac8);
            if (reinterpret_cast<uintptr_t>(u) >= 0x10000)
                x = u + 0x620;
        }
        if (!x)
            return;
        uint64_t t = *reinterpret_cast<uint64_t *>(x + 0xb8);
        d.xg = t ? 9 : 0;
        if (g_luTagOk)
            for (int c = 0; c < 2; ++c)
                for (int s = 0; s < 2; ++s)
                    for (int g = 1; g <= 4; ++g)
                        if (g_luTag[c][s][g] == t || g_luTagS[c][s][g] == t)
                            d.xg = g + c * 10;
        d.xsp = *reinterpret_cast<float *>(x + 0xc8);
        d.xhs = x[0xcc];
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
    }
}
struct GaitAgg
{
    int n = 0, ok = 0, raiz = 0, cmc0 = 0, rm2 = 0;
};
GaitAgg g_lgG[5];
LegH g_lgCli[4];
int g_lgMmN[4] = {}, g_lgMmFz[4] = {}, g_lgMmNone[4] = {}, g_lgLowMmFz = 0;
auto obj_chk_seh(uintptr_t p) -> UObject *
{
    if (p < 0x10000 || (p & 7) != 0)
        return nullptr;
    __try
    {
        int32_t i = *reinterpret_cast<const int32_t *>(p + 0xc);
        if (i < 0 || i >= FUObjectArray::GetNumElements())
            return nullptr;
        FUObjectItem *it = FUObjectArray::IndexToObject(i);
        if (!it || reinterpret_cast<uintptr_t>(it->GetUObject()) != p)
            return nullptr;
        if (it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21))))
            return nullptr;
        return reinterpret_cast<UObject *>(p);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return nullptr;
    }
}
int g_lgLow = 0, g_lgLowGait = 0, g_lgLowCmc = 0, g_lgLowMont = 0, g_lgLowMode = 0, g_lgMbN = 0, g_lgMbSame = 0,
    g_lgOkGait = 0;
std::vector<std::pair<double, std::string>> g_lgWorst;
auto legs_note(Ent &e, UObject *a, double now, double sp, double cv, double r, bool mut) -> void
{
    int k = mut ? 3 : (e.how == CopyHow::kSpawned ? 1 : (e.how == CopyHow::kAdoptFull ? 2 : 0));
    g_lgCli[k].add(r);
    bool mmFz = e.lg.mmRate >= 0 && e.lg.mmRate < 0.3;
    if (e.lg.mmRate < 0)
        ++g_lgMmNone[k];
    else
    {
        ++g_lgMmN[k];
        if (mmFz)
            ++g_lgMmFz[k];
    }
    if (r < 0.5 && mmFz)
        ++g_lgLowMmFz;
    int mb = c_u8(a, STR("GetMovementBehaviour"), -1);
    int hmb = (e.h.fl & (1u << 19)) ? (int)((e.h.fl >> 16) & 7) : -1;
    if (hmb >= 0 && mb >= 0)
    {
        ++g_lgMbN;
        if (hmb == mb)
            ++g_lgMbSame;
    }
    UObject *mo = mont_cur(body_ai(e, a, now));
    int mm = -1, ctk = -1, rqb = -1, vbo = -1, uro = -1, mtk = -1;
    double rqv = -1, acc = -1;
    if (UObject *cmc = obj_at(a, STR("CharacterMovement")))
    {
        auto *cb = reinterpret_cast<const uint8_t *>(cmc);
        int o = off_of(cmc, STR("MovementMode"));
        if (o >= 0)
            mm = rd_u8_seh(cb + o);
        ctk = c_bool(cmc, STR("IsComponentTickEnabled"), false) ? 1 : 0;
        int ob = off_of(cmc, STR("bHasRequestedVelocity")), orv = off_of(cmc, STR("RequestedVelocity")),
            oac = off_of(cmc, STR("Acceleration"));
        if (ob >= 0)
            rqb = rd_u8_seh(cb + ob);
        if (orv >= 0)
            rqv = std::hypot(rd_d_seh(cb + orv), rd_d_seh(cb + orv + 8));
        if (oac >= 0)
            acc = std::hypot(rd_d_seh(cb + oac), rd_d_seh(cb + oac + 8));
    }
    if (UObject *mesh = obj_at(a, STR("Mesh")))
    {
        auto *mb2 = reinterpret_cast<const uint8_t *>(mesh);
        int ov = off_of(mesh, STR("VisibilityBasedAnimTickOption"));
        if (ov >= 0)
            vbo = rd_u8_seh(mb2 + ov);
        uro = prop_bool(mesh, STR("bEnableUpdateRateOptimizations"), false) ? 1 : 0;
        mtk = c_bool(mesh, STR("IsComponentTickEnabled"), false) ? 1 : 0;
    }
    UObject *ai = body_ai(e, a, now);
    int rm = -1;
    if (ai)
    {
        int orm = off_of(ai, STR("RootMotionMode"));
        if (orm >= 0)
            rm = rd_u8_seh(reinterpret_cast<const uint8_t *>(ai) + orm);
    }
    int raiz = c_bool(a, STR("IsPlayingRootMotion"), false) ? 1 : 0;
    {
        GaitAgg &ga = g_lgG[std::clamp(hmb >= 0 ? hmb : e.lgait, 0, 4)];
        ++ga.n;
        if (r >= 0.5)
            ++ga.ok;
        if (raiz)
            ++ga.raiz;
        if (cv < 0.3 * sp)
            ++ga.cmc0;
        if (rm == static_cast<int>(ERootMotionMode::NoExtraction))
            ++ga.rm2;
    }
    if (r >= 0.5)
    {
        if (mb >= 2)
            ++g_lgOkGait;
    }
    else
    {
        ++g_lgLow;
        if (mb < 2)
            ++g_lgLowGait;
        if (cv < 0.5 * sp)
            ++g_lgLowCmc;
        if (mo)
            ++g_lgLowMont;
        if (mm != 1 && mm != 2)
            ++g_lgLowMode;
    }
    if (g_lgWorst.size() >= 3 && r >= g_lgWorst.back().first)
        return;
    char gs[120] = {};
    s2n_goal_snap((uint32_t)e.luid, gs, (int)sizeof gs);
    uint64_t f250 = 0, f258 = 0;
    int rel = st_flags(a, f250, f258);
    double px = 0, py = 0, pz = 0;
    loc_of(a, px, py, pz);
    LocoDbg d;
    loco_dbg_seh(reinterpret_cast<uint8_t *>(a), d);
    UObject *mmo = obj_chk_seh(e.lg.mmS);
    char b[1400];
    snprintf(b, sizeof b,
             "npc.legs_detail uid=%d nm=%s how=%s mut=%d ratio=%.2f host_v=%.0f cmc_v=%.0f copy_gait=%d host_gait=%d "
             "ord_gait=%d ord_age_s=%.2f ord_n=%d cmc_mode=%d mont=%s err_cm=%.0f %s st250=%llx st258=%llx rel=%d "
             "rm_play=%d cmc_tick=%d req_bits=%d req_v=%.0f acc=%.0f mesh_tick=%d vbato=%d uro=%d sel_gait=%d"
             " rm_mode=%s rm_v=%.0f max_walk=%.0f tag_x=%d x_has_v=%d x_v=%.0f run668=%.0f dirty668=%d r658_1b0=%.1f "
             "r658_1b4=%.1f rec19c=%.1f x=%.0f y=%.0f z=%.0f mm_n=%d mm_rate=%.2f mm_anim=%s",
             e.h.uid, e.h.nm.c_str(), copy_how_name(e.how), mut ? 1 : 0, r, sp, cv, mb, hmb, e.ogait, now - e.ordAt,
             e.ordN, mm, mo ? lf_q(w2u(mo->GetName())).c_str() : "-", e.err, gs, (unsigned long long)f250,
             (unsigned long long)f258, rel, raiz, ctk, rqb, rqv, acc, mtk, vbo, uro, e.lgait, root_motion_mode_name(rm),
             d.armv, d.mws, d.xg, d.xhs, d.xsp, d.run668, d.dirty, d.f1b0, d.f1b4, d.f19c, px, py, pz, e.lg.mmN,
             e.lg.mmRate, mmo ? lf_q(w2u(mmo->GetName())).c_str() : "-");
    g_lgWorst.emplace_back(r, b);
    std::sort(g_lgWorst.begin(), g_lgWorst.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
    if (g_lgWorst.size() > 3)
        g_lgWorst.pop_back();
}
int g_gtMut = 0, g_gtHost = 0, g_gtSame = 0, g_gtCls = 0, g_gtOld = 0, g_gtLock = 0, g_gtN[6] = {};
auto gait_pick(Ent &e, UObject *a, double now, double sp, double err, bool moving, bool soft, bool kin, bool mut) -> int
{
    s2ngait::Cfg gc;
    gc.natrun = C.natrun;
    gc.natsprint = C.natsprint;
    gc.natcatch = C.natcatch;
    gc.natcatch2 = C.natcatch2;
    gc.natok = C.natok;
    gc.natgadlo = C.natgadlo;
    gc.natgadhi = C.natgadhi;
    gc.natgadt = C.natgadt;
    gc.natgaitmax = C.natgaitmax;
    gc.natgad = C.natgad;
    gc.natgait = C.natgait;
    gc.natmbh = C.natmbh;
    s2ngait::In in;
    in.sp = sp;
    in.err = err;
    in.csp = e.csp;
    in.now = now;
    in.latAt = e.latAt;
    in.og = e.ogait;
    in.hg = (e.h.fl & (1u << 19)) ? (int)((e.h.fl >> 16) & 7) : -1;
    in.moving = moving;
    in.soft = soft;
    in.kin = kin;
    in.mut = mut;
    in.fl128 = (e.h.fl & 128) != 0;
    int ci = mut ? cls_of(a) : -1;
    if (ci >= 0 && ci < (int)g_cls.size())
        in.cs = g_cls[ci].spd;
    s2ngait::St st{e.gb, e.rs, e.gbAt, e.catchUp};
    s2ngait::Out o = s2ngait::pick(in, gc, st);
    e.gb = st.gb;
    e.rs = st.rs;
    e.gbAt = st.gbAt;
    e.catchUp = st.catchUp;
    K.gbUp += o.gbUp;
    K.gbDn += o.gbDn;
    if (mut && moving)
    {
        ++g_gtMut;
        ++g_gtN[std::clamp(o.gait, 0, 5)];
        int hg = s2ngait::host_gait(in.hg, std::clamp(C.natgaitmax, 2, 5));
        if (hg >= 0)
        {
            ++g_gtHost;
            if (hg == o.gait)
                ++g_gtSame;
        }
        if (o.src == s2ngait::CLASS)
            ++g_gtCls;
        if (o.legacy != o.base)
            ++g_gtOld;
        if (o.lock)
            ++g_gtLock;
    }
    if (!mut && moving)
    {
        ++g_lgHum;
        if (o.src == s2ngait::HOST)
        {
            ++g_lgHumHost;
            if (o.legacy != o.gait)
                ++g_lgHumDiff;
        }
    }
    return o.gait;
}

// Per-copy hover state (see s2n_cli::HoverTrack), keyed by the entry's address and stamped with its uid so a
// recycled entry starts over.
struct HoverSlot
{
    int uid = 0;
    s2n_cli::HoverTrack tr;
};
std::unordered_map<const Ent *, HoverSlot> g_hover;
auto hover_slot(const Ent &e) -> s2n_cli::HoverTrack &
{
    if (g_hover.size() > 512)
        g_hover.clear();
    HoverSlot &s = g_hover[&e];
    if (s.uid != e.h.uid)
    {
        s.uid = e.h.uid;
        s.tr.reset();
    }
    return s.tr;
}
auto hover_grounded(const Ent &e) -> bool
{
    auto it = g_hover.find(&e);
    return it != g_hover.end() && it->second.uid == e.h.uid && it->second.tr.grounded;
}

// Probes the floor under a kinematic copy at (x, y) and stores it for the target height. The narrow window takes
// the NavMesh standing floor. A floor further below is the standing floor only once it has proved to be a hover
// (s2n_cli::HoverTrack): the same depth under the host's feet reference over several probes while the host NPC
// stands, with nothing else solid under its feet.
auto probe_floor(Ent &e, UObject *world, UObject *a, double x, double y, double now) -> void
{
    double hitZ = 0;
    const bool hasHit = floor_trace_z(world, a, x, y, e.h.zg, hitZ);
    if (hasHit)
        K.flMaxDz = std::max(K.flMaxDz, std::fabs(hitZ - e.h.zg));
    s2n_cli::HoverTrack &tr = hover_slot(e);
    const bool wasGrounded = tr.grounded;
    if (hasHit && s2nat::floor_snap_ok(hitZ, e.h.zg))
    {
        ++K.flOk;
        e.floorZ = hitZ;
        e.hasFloor = true;
        tr.reset();
    }
    else
    {
        double deepZ = 0;
        bool grounded = false;
        // A hit above the feet is an obstacle, not a floor: only a miss or a hit below the window goes deeper.
        const bool goDeep = !hasHit || hitZ < e.h.zg - s2n_cli::kHoverMinDropCm;
        if (goDeep && floor_trace_z(world, a, x, y, e.h.zg, deepZ, s2n_cli::kHoverMaxDropCm))
        {
            double propZ = 0;
            const bool supported =
                floor_trace_z(world, a, x, y, e.h.zg, propZ, 50.0, true) && s2nat::floor_snap_ok(propZ, e.h.zg);
            const bool still = std::hypot(e.h.vx, e.h.vy) <= C.natstill;
            grounded = tr.feed(now, x, y, e.h.zg, deepZ, still, supported);
            if (grounded)
            {
                e.floorZ = deepZ;
                if (!wasGrounded && C.natlog)
                {
                    static int logged = 0;
                    if (logged < 80)
                    {
                        ++logged;
                        char b[260];
                        snprintf(b, sizeof b,
                                 "npc.hover_ground uid=%d nm=%s luid=%d mut=%d host_feet=%.0f floor=%.0f drop_cm=%.0f "
                                 "hh=%.0f kz=%.0f samples=%d",
                                 e.h.uid, e.h.nm.c_str(), e.luid, e.h.mut() ? 1 : 0, e.h.zg, deepZ, e.h.zg - deepZ,
                                 e.hh, e.kz, tr.n);
                        logl(b);
                    }
                }
            }
        }
        else
            tr.reset();
        if (!grounded && wasGrounded && C.natlog)
        {
            static int logged = 0;
            if (logged < 80)
            {
                ++logged;
                logl("npc.hover_release uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                     " luid=" + std::to_string(e.luid));
            }
        }
        e.hasFloor = grounded;
        if (grounded)
            ++K.flOk;
        else
            hasHit ? ++K.flRej : ++K.flMiss;
    }
    e.floorAt = now;
    e.floorX = x;
    e.floorY = y;
}

auto drive(Ent &e, UObject *a, double now, UObject *me, UObject *pup, UObject *tgt) -> void
{
    bool soft = e.how == CopyHow::kAdoptSoft;
    bool mut = e.h.mut();
    bool kin = C.natkin && s2n_cli::npc_driven(e.how, e.vend);
    if (!mut && (e.h.fl & 1))
    {
        bool wantZ = (e.h.fl & kHostZombie) != 0;
        if (set_zombie_seh(a, wantZ))
        {
            ++g_zSyncN;
            if (C.natlog && (g_zSyncN <= 40 || g_zSyncN % 50 == 0))
                logl("npc.zombie_sync uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " how=" +
                     copy_how_name(e.how) + " zombie=" + (wantZ ? "1" : "0") + " n=" + std::to_string(g_zSyncN));
        }
    }
    if (s2n_cli::npc_driven(e.how, e.vend))
    {
        rel_zero(e, me, pup, tgt);
        rel_probe(e, a, me, now);
    }
    double x, y, z;
    if (!loc_of(a, x, y, z))
        return;
    double ageRaw = std::max(0.0, now - e.h.recv);
    K.dAgeSum += ageRaw;
    ++K.dAgeN;
    K.dAgeMax = std::max(K.dAgeMax, ageRaw);
    ++K.dAgeH[std::min(100, (int)(ageRaw * 100))];
    double age = std::clamp(ageRaw, 0.0, C.natagemax);
    double hx = e.h.x + e.h.vx * age, hy = e.h.y + e.h.vy * age;
    double err = std::hypot(x - hx, y - hy);
    if (C.natagek != 1.0)
    {
        hx = e.h.x + e.h.vx * age * C.natagek;
        hy = e.h.y + e.h.vy * age * C.natagek;
    }
    double sp = std::hypot(e.h.vx, e.h.vy);
    bool moving = sp > C.natstill;
    // A revive plays its stand-up montage on the spot: no orders, nudges,
    // teleports or facing changes while the hold runs.
    const bool standUpHold = s2nat::npc_motion_hold(now, e.knockUpUntil);
    double cvx = 0, cvy = 0, cvz = 0;
    bool hasVel = false;
    auto ensure_vel = [&]() {
        if (hasVel)
            return;
        hasVel = true;
        static FastFn ffVel;
        ffVel.call_vec(a, STR("GetVelocity"), cvx, cvy, cvz);
    };
    if (kin && e.kOn && e.kmt >= 0)
        e.csp = e.kcsp;
    else
    {
        ensure_vel();
        e.csp = std::hypot(cvx, cvy);
    }
    K.errSum += err;
    ++K.errN;
    K.errMax = std::max(K.errMax, err);
    K.drift.note(e.h.uid, err);
    int bk = std::min(40, (int)(err / 25));
    if (moving)
    {
        ++K.hMov[bk];
        K.mvSum += err;
        ++K.mvN;
    }
    else
    {
        ++K.hStill[bk];
        K.stSum += err;
        ++K.stN;
    }
    if (moving && sp > 50)
    {
        K.ratSum += e.csp / sp;
        ++K.ratN;
        int rg = std::clamp(e.ogait, 2, 5);
        K.rgS[rg] += e.csp / sp;
        K.rgV[rg] += sp;
        ++K.rgN[rg];
    }
    if (e.latAt >= 0)
    {
        if (!moving)
            e.latAt = -1;
        else if (e.csp >= 0.5 * sp)
        {
            double l = now - e.latAt;
            g_deadLat = g_deadLat < 0.0 ? l : 0.8 * g_deadLat + 0.2 * l;
            K.latSum += l;
            ++K.latN;
            K.latMax = std::max(K.latMax, l);
            ++K.latH[std::min(30, (int)(l * 10))];
            e.latAt = -1;
        }
        else if (now - e.latAt > 3)
        {
            ++K.latCap;
            e.latAt = -1;
        }
    }
    if (e.vend)
    {
        double d2d = 1e9;
        double mx = 0, my = 0, mz = 0;
        if (me && loc_of(me, mx, my, mz))
            d2d = std::hypot(mx - x, my - y);
        const bool rawTalk = (me && K.talkTo == a) || s2m_lock_vend_trade_open() || s2m_lock_in_vendor();
        const bool vTalk = e.vHand.step(rawTalk, alive_of(a), me && alive_of(me), d2d, now);
        if (vTalk)
        {
            vend_seat(e, a, false);
            vend_sit(e, a, false);
            ++K.vendPause;
            return;
        }
        const bool wantSeat = (e.h.fl & kHostSeat) != 0;
        vend_sit(e, a, wantSeat);
        vend_seat(e, a, wantSeat);
        return;
    }
    bool talking = false;
    talking = me && K.talkTo == a;
    if (talking)
    {
        ++K.vendPause;
        return;
    }
    e.err = err;
    if (err <= C.natsnap)
        e.teleFails = 0;
    if (err > 150)
        rm_off(e, a, now, false);
    bool inCov = !mut && cover_tick(e, a, err, std::fabs(z - (e.h.zg + e.hh)), now);
    if (inCov)
        ++g_covHold;
    if (!kin && !standUpHold && err > C.natsnap)
    {
        if (e.snapSince < 0)
            e.snapSince = now;
        const double wait = s2nmc::tele_wait(e.teleFails);
        if ((!e.shown || err > 2.5 * C.natsnap || now - e.snapSince >= C.natsnapt) &&
            now - e.teleAt >= (wait > 0.0 ? wait + s2nmc::tele_jitter(e.h.uid) : 0.0))
        {
            teleport(a, hx, hy, e.h.zg + e.hh, e.h.yaw);
            e.teleAt = now;
            ++e.teleFails;
            e.kHasLast = false;
            ++K.tele;
            ++K.snapNow;
            e.ordAt = -100;
            e.snapSince = -1;
            return;
        }
        ++K.snapDefer;
    }
    else if (kin && !standUpHold && err > 500.0)
    {
        if (e.snapSince < 0)
            e.snapSince = now;
        if (now - e.snapSince >= 2.0)
        {
            if (UObject *bai = body_ai(e, a, now))
                mont_stop_all(bai, nullptr, 0, 0.1f);
            rm_off(e, a, now, true);
            teleport(a, hx, hy, e.h.zg + e.hh, e.h.yaw);
            e.kHasLast = false;
            ++K.tele;
            ++K.snapNow;
            e.ordAt = -100;
            e.snapSince = -1;
            return;
        }
    }
    else
        e.snapSince = -1;
    bool hc = C.natcb && e.h.ext && ((e.h.cb & 1) || (e.h.fl & 16));
    int wst = hc ? 2 : 1, mfl = hc ? (3 | 8) : 3;
    if (hc && C.natthr)
        mfl = 2 | 8;
    if (hc && C.natthr && now - e.aiAt >= 5)
    {
        ai_on(a);
        e.aiAt = now;
        ++K.aiOn;
    }
    int gmax = std::clamp(C.natgaitmax, 2, 5);
    int gait = gait_pick(e, a, now, sp, err, moving, soft, kin, mut);
    double tx = hx, ty = hy;
    if (moving)
    {
        tx += e.h.vx * C.natlead;
        ty += e.h.vy * C.natlead;
    }
    bool atRest = !moving && err < C.natok;
    double dT = now - e.ordAt;
    double ang = 0;
    if (e.ordAt >= 0)
    {
        double a0 = std::atan2(e.oy - y, e.ox - x), a1 = std::atan2(ty - y, tx - x);
        ang = std::fabs(std::remainder(a1 - a0, 2 * 3.14159265358979)) * 57.2957795;
    }
    double moved = std::hypot(tx - e.ox, ty - e.oy);
    bool farT = e.ordAt < 0 || gait != e.ogait || moved > 3 * C.natre ||
                (moved > C.natre && (ang > C.natang || dT >= C.natkeep || !moving));
    if (C.natcb && wst != e.ows && e.ows >= 0)
        farT = true;
    if (e.snapSince >= 0 && gait < std::min(gmax, 3))
    {
        gait = std::min(gmax, 3);
        farT = farT || gait != e.ogait;
    }
    bool keep = !farT && dT >= C.natkeep && err > C.natok;
    bool hold = atRest && dT >= C.natkeepc;
    bool kmv = C.natkinmv && kin && e.kOn && !hold;
    int kwhy = 0;
    if (kmv)
    {
        s2ngait::KoIn ki;
        ki.moving = moving;
        ki.has = e.ordAt >= 0;
        ki.hx = hx;
        ki.hy = hy;
        ki.vx = e.h.vx;
        ki.vy = e.h.vy;
        ki.cx = x;
        ki.cy = y;
        ki.ox = e.ox;
        ki.oy = e.oy;
        ki.gait = gait;
        ki.og = e.ogait;
        ki.lead = C.natkinlead;
        ki.re = C.natre;
        ki.ang = C.natang;
        ki.succ = C.natsucc;
        s2ngait::KoOut ko = s2ngait::kin_order(ki);
        kwhy = ko.why;
        bool kre = moving && dT >= C.natkeep && (ensure_vel(), std::hypot(cvx, cvy) < 0.3 * sp);
        farT = kwhy != s2ngait::KO_NONE || kre || (C.natcb && wst != e.ows && e.ows >= 0);
        keep = kre && kwhy == s2ngait::KO_NONE;
        tx = ko.tx;
        ty = ko.ty;
        if (!farT)
            ++g_koKeep;
    }
    if (C.natlog && err > 150 && now - e.desyncAt >= 10 && g_natDesyncLog < 240)
    {
        ensure_vel();
        e.desyncAt = now;
        ++g_natDesyncLog;
        bool legs = kin ? legs_seen(a) : false;
        char db[640];
        snprintf(db, sizeof db,
                 "npc.desync uid=%d luid=%d sid=%s mut=%d soft=%d kin=%d k_on=%d kmt=%.2f csp=%.1f hsp=%.1f "
                 "err_cm=%.0f age_s=%.2f ord=%.2f gait=%d kg=%d kmv=%d kwhy=%d hc=%d cov=%d moving=%d legs=%d "
                 "host=%.0f,%.0f copy=%.0f,%.0f hv=%.1f,%.1f cv=%.1f,%.1f",
                 e.h.uid, e.luid, e.h.nm.c_str(), mut ? 1 : 0, soft ? 1 : 0, kin ? 1 : 0, e.kOn ? 1 : 0, e.kmt, e.csp,
                 sp, err, age, e.ordAt, gait, e.ogait, kmv ? 1 : 0, kwhy, hc ? 1 : 0, inCov ? 1 : 0, moving ? 1 : 0,
                 legs ? 1 : 0, e.h.x, e.h.y, x, y, e.h.vx, e.h.vy, cvx, cvy);
        logl(db);
    }
    if (!inCov && !standUpHold && (!kin || C.natkinord) && (((!atRest || kmv) && (farT || keep)) || hold) &&
        dT >= 1.0 / std::max(0.1, C.natrate))
    {
        int r =
            (C.natcb && C.natrot)
                ? s2n_moveto_native_rot((uint32_t)e.luid, tx, ty, e.h.zg, gait, (float)C.natsucc, 24, mfl, wst, e.h.yaw)
                : s2n_moveto_native((uint32_t)e.luid, tx, ty, e.h.zg, gait, (float)C.natsucc, 24, 3, 1);
        if (r == 0)
        {
            if (hold)
                ++K.holds;
            e.ows = wst;
            ++K.orders;
            ++e.ordN;
            ++K.gaitN[std::clamp(gait, 0, 5)];
            if (keep)
                ++K.keepOrd;
            e.ordAt = now;
            e.ox = tx;
            e.oy = ty;
            e.ogait = gait;
            if (kmv)
                ++g_koWhy[std::clamp(kwhy, 0, 5)];
            if (moving && e.csp < 30 && e.latAt < 0)
                e.latAt = now;
        }
        else
        {
            ++K.ordFail;
            e.ordAt = now;
            K.lastErr = "s2n_moveto e=" + std::to_string(r);
        }
    }
    e.turnOk = C.natturn && kin && e.kOn && !moving && !hc && !mut && !inCov && !standUpHold && err < 150 &&
               now - e.ordAt >= 1.0 && now - e.turnTry >= 3.0;
    if (!C.natturn || !kin || !e.kOn || moving || hc || mut)
        e.turnAt = -100;
    else if (e.turnOk)
    {
        double dyaw = std::fabs(std::remainder(e.h.yaw - yaw_of(a), 360.0));
        if (dyaw > 30)
        {
            e.turnTry = now;
            if (s2n_moveto_native_rot((uint32_t)e.luid, x, y, e.h.zg, 2, (float)std::max(60.0, C.natsucc), 24, 3, 1,
                                      e.h.yaw) == 0)
            {
                e.turnAt = now;
                e.ordAt = now;
                e.ox = x;
                e.oy = y;
                ++g_turnOrd;
                if (C.natlog && g_turnLog < 80)
                {
                    ++g_turnLog;
                    char tb[240];
                    snprintf(tb, sizeof tb, "npc.turn uid=%d nm=%s dyaw=%.0f x=%.0f y=%.0f z=%.0f", e.h.uid,
                             e.h.nm.c_str(), dyaw, x, y, z);
                    logl(tb);
                }
            }
            else
            {
                ++g_turnFail;
                e.turnOk = false;
            }
        }
    }
    int newLgait = (!standUpHold && C.natgaitcp && kin && e.kOn && !inCov)
                       ? (moving || !atRest ? std::clamp(gait, 2, 4) : (now - e.turnAt < 1.8 ? 0 : 1))
                       : 0;
    if (newLgait != e.lgait)
    {
        e.lgait = newLgait;
        g_cpDirty = true;
    }
    e.lx = x;
    e.ly = y;
    e.lz = z;
    if (C.natlegs && kin && e.kOn && moving && sp > 50)
    {
        double lr = 0;
        if (legs_step(e.lg, a, now, lr, g_lgOff))
        {
            ensure_vel();
            legs_note(e, a, now, sp, std::hypot(cvx, cvy), lr, mut);
        }
    }
    else
        e.lg.t = -1;
    double nrate = moving ? C.natnudge : C.natnudges;
    // A lunge covers more ground per tick than the 450 cm/s correction can
    // follow; let the nudge track the ballistic arc while the mutant is
    // airborne instead of only catching up after it lands.
    nrate = s2nat::leap_rate_cap(mut, e.lg.mmN, sp, nrate);
    bool nOn = C.natcb ? (!soft && nrate > 0 && err < C.natsnap && (moving ? err > 20 : err > C.natok))
                       : (C.natnudge > 0 && moving && err > 20 && err < 150 && !soft);
    if (nOn && !kin && !inCov && !standUpHold)
    {
        double dt = std::clamp(now - e.nudgeAt, 0.0, 0.2);
        double step = std::min(nrate * dt, err * 0.5);
        if (C.natcb && moving)
        {
            // The copy's own measured speed understates a leaping mutant, so
            // the per-tick cap would still hold the nudge below the host arc.
            const double base = s2nat::leap_fast(mut, e.lg.mmN, sp) ? std::max(e.csp, sp) : e.csp;
            double cap = C.natnudgek * base * dt;
            if (cap < step)
            {
                step = cap;
                ++K.nudgeCap;
            }
        }
        if (step > 1)
        {
            double ux = (hx - x) / err, uy = (hy - y) / err;
            static FastFn ffSetLoc;
            if (ffSetLoc.call_set_loc(a, x + ux * step, y + uy * step, z, true, false))
            {
                ++K.nudges;
                if (!moving)
                    ++K.nudgeS;
            }
        }
    }
    e.nudgeAt = now;
    if (!moving)
        e.mwsW = -1;
    if (C.natcb && C.natspd && moving && !soft && !kin && !inCov && !standUpHold)
    {
        static FastProp fpCmc, fpMaxSpd;
        if (UObject *cmc = fpCmc.obj(a, STR("CharacterMovement")))
        {
            int o = fpMaxSpd.off(cmc, STR("MaxWalkSpeed"));
            double vcap = e.ogait <= 2 ? C.natspdw : (e.ogait == 3 ? C.natspdr : 0.0);
            if (vcap <= 0)
                vcap = C.natspdmax;
            vcap = s2nat::leap_rate_cap(mut, e.lg.mmN, sp, vcap);
            double v =
                std::clamp(sp * 1.05 + std::min(err, 300.0), 100.0, std::min(C.natspdmax, std::max(100.0, vcap)));
            if (o >= 0 && e.mws0 < 0)
                e.mws0 = rd_f_seh(reinterpret_cast<uint8_t *>(cmc) + o);
            if (o >= 0)
            {
                float prev = rd_f_seh(reinterpret_cast<uint8_t *>(cmc) + o);
                K.mwsPrev += prev;
                ++K.mwsN;
                if (e.mwsW > 0 && std::fabs(prev - e.mwsW) > 1)
                    ++K.mwsRw;
                if (wr_f_seh(reinterpret_cast<uint8_t *>(cmc) + o, (float)v))
                {
                    ++K.spdSet;
                    e.mwsW = (float)v;
                }
            }
        }
    }
    auto tfc = Clock::now();
    bool faceOk = C.natfacemv || e.csp < 60;
    if (C.natface && !soft && !faceOk)
        ++K.faceSkip;
    if (C.natface && !soft && faceOk && !kin && !inCov && !standUpHold)
    {
        double cy = yaw_of(a), d = std::fabs(std::remainder(e.h.yaw - cy, 360.0));
        K.faceSum += d;
        ++K.faceN;
        if (d > C.natfaceang)
        {
            double dd = std::remainder(e.h.yaw - cy, 360.0), stp = std::max(5.0, C.natfacer * 0.1);
            double ny = std::fabs(dd) <= stp ? e.h.yaw : cy + (dd > 0 ? stp : -stp);
            static FastFn ffSetRot;
            if (ffSetRot.call_set_rot(a, ny, false))
                ++K.faceFix;
        }
    }
    const bool hasWeaponReady = !(e.h.cb & (1 << 18)) || (e.h.cb & 2) != 0;
    const bool isRelaxed = (e.h.cb & (1 << 17)) != 0;
    bool cr = (e.h.fl & 2) != 0, am = ((e.h.fl & (4 | 8)) != 0) && hasWeaponReady && !isRelaxed;
    if (mut)
    {
        sec_add(T_FACE, tfc);
        sec_add(T_FORCE, tfc);
        mut_tick(e, a, now, kin);
        sec_add(T_MONT, tfc);
        return;
    }
    const bool tagRechk = now - e.tagChkAt >= 0.75;
    if (tagRechk)
        e.tagChkAt = now;
    if (cr != e.crouch || (tagRechk && c_bool(a, STR("IsCrouching"), cr) != cr))
    {
        state_tag(e.luid, 1024, cr);
        e.crouch = cr;
    }
    if (am != e.aim || (tagRechk && (((e.h.fl & 4) != 0 || !am) && c_bool(a, STR("IsAiming"), am) != am)))
    {
        state_tag(e.luid, 8192, am);
        e.aim = am;
    }
    UObject *foc = (e.h.fl & 32) ? pup : ((e.h.fl & 64) ? me : nullptr);
    if ((e.h.fl & 64) && (e.h.fl & (7u << 11)))
    {
        int fp = (int)((e.h.fl >> 11) & 7);
        foc = fp == K.myPid ? me : nullptr;
        if (!foc)
            for (const auto &pr : K.pl)
                if (pr.first == fp)
                {
                    foc = pr.second;
                    break;
                }
    }
    bool hostLook = !C.natlookst || !e.h.ext || !(e.h.cb & (1 << 20)) || (e.h.cb & (1 << 19));
    if (!hostLook)
    {
        ++K.lookSkip;
        if (e.lookOn)
            look_stop(e, a);
    }
    else if (foc && now - e.lookAtT >= (hc ? 0.2 : 0.5))
    {
        double fx, fy, fz;
        if (loc_of(foc, fx, fy, fz))
        {
            look_at(e.luid, fx, fy, fz + 60);
            e.lookOn = true;
        }
        e.lookAtT = now;
    }
    else if (!foc && (e.h.fx != 0 || e.h.fy != 0) && now - e.lookAtT >= (hc ? 0.2 : 0.5))
    {
        look_at(e.luid, e.h.fx, e.h.fy, e.h.fz + 40);
        e.lookOn = true;
        e.lookAtT = now;
    }
    sec_add(T_FACE, tfc);
    anim_force(e, a, now, hc);
    sec_add(T_FORCE, tfc);
    combat_tick(e, a, now, hc);
    props_tick(e, a, now);
    props_frame(e);
}

auto pl_resolve() -> void
{
    K.pl.clear();
    std::unordered_set<UObject *> ns;
    for (size_t i = 0; i < K.plA.size() && i < 8; ++i)
        if (UObject *o = K.plR[i].get(K.plA[i].second))
        {
            K.pl.push_back({K.plA[i].first, o});
            ns.insert(o);
        }
    if (ns != K.plSet)
    {
        K.plSet = std::move(ns);
        ++K.plGen;
    }
}

auto tk_is_burer_or_polter(const std::string &s) -> bool
{
    std::string l = s;
    for (char &ch : l)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return l.find("burer") != std::string::npos || l.find("poltergeist") != std::string::npos;
}
// Client side of the TK probe: same rows as the host, sourced from mutant-flagged K.E entries near the pawn.
auto tk_client_probe(UObject *me, double now) -> void
{
    if (!x0::log_enabled(x0::LogLevel::Debug) && !nola::diag::enabled())
        return;
    static double at = -100;
    if (now - at < 0.5)
        return;
    at = now;
    double mx = 0, my = 0, mz = 0;
    if (!me || !loc_of(me, mx, my, mz))
    {
        tk_probe_disarm("client");
        return;
    }
    for (auto &[uid, e] : K.E)
    {
        if (e.st != LIVE || !e.h.mut())
            continue;
        UObject *a = e.body.get();
        double x = 0, y = 0, z = 0;
        if (!a || !loc_of(a, x, y, z))
            continue;
        if (std::hypot(x - mx, y - my) > 6000.0 || std::fabs(z - mz) > 3000.0)
            continue;
        UClass *c = a->GetClassPrivate();
        std::string cls = c ? w2u(c->GetName()) : std::string();
        if (!tk_is_burer_or_polter(cls))
            continue;
        tk_probe_step("client", a, uid, cls, x, y, z, now);
        return;
    }
    tk_probe_disarm("client");
}

// A copy's prompt name. The game rewrites the prompt's NameText from the prototype's NameTextKey on every frame
// (empty for a copy, so it shows an error string), so the host's name is written again on each frame while the
// copy is the interaction target. Called every frame and from the client tick.
auto name_prompt(UObject *me, double now) -> void
{
    if (K.nameByActor.empty())
    {
        K.ivTgt = nullptr;
        K.ivName.clear();
        return;
    }
    UObject *itgt = c_obj(me, STR("GetInteractionTarget"));
    auto nit = itgt ? K.nameByActor.find(reinterpret_cast<uintptr_t>(itgt)) : K.nameByActor.end();
    if (nit == K.nameByActor.end() || nit->second.empty())
    {
        K.ivTgt = nullptr;
        K.ivName.clear();
        return;
    }
    // The widget list only changes when the HUD is rebuilt, and a rescan is a full object scan: rescan when every
    // cached instance is gone (at most once a second) and otherwise every 15 s.
    bool anyLive = false;
    for (const WRef &w : K.ivList)
        if (w.get())
        {
            anyLive = true;
            break;
        }
    if ((!anyLive && now - K.ivScanAt >= 1.0) || now - K.ivScanAt >= 15.0)
    {
        K.ivScanAt = now;
        K.ivList.clear();
        for (const x0::Ref &r : x0::all_of(L"InteractView"))
        {
            WRef w;
            w.set(r.get());
            if (w.raw)
                K.ivList.push_back(w);
        }
    }
    for (const WRef &w : K.ivList)
    {
        UObject *iv = w.get();
        if (!iv)
            continue;
        if (UObject *tb = prop_obj(iv, STR("NameText")))
            x0::text_set(x0::Ref::of(tb), nit->second);
    }
    K.ivTgt = itgt;
    K.ivName = nit->second;
    K.ivNameAt = now;
}

auto client_run(int mode, std::string_view nn, std::string_view nl, uint64_t meA, uint64_t pupA, uint64_t tgtA,
                int busy, int via) -> bool
{
    double now = now_s();
    root_epoch_sync();
    if (mode != 1)
    {
        g_dirtyOnPawn = false; // NPC layer off: nothing is left to recover
        if (!K.E.empty() || !K.twin.empty())
            release_all("natnpc=0", now);
        bown_clear();
        destroy_drain(now, 0.0);
        graves_tick(now);
        wpn_tick(now);
        return true;
    }
    auto inert = [&](const std::string &why) -> bool {
        if (now - K.inertAt >= 10)
        {
            K.inertAt = now;
            logl("npc.cli_inert why=" + lf_q(why) + " nn_b=" + std::to_string(nn.size()) +
                 " nl_b=" + std::to_string(nl.size()));
            if (!K.stLogged)
            {
                K.stLogged = true;
                logl("npc.cli_selftest ok=0 why=" + lf_q(why));
            }
        }
        return false;
    };
    if (!selftest())
        return inert("selftest_failed:" + g_stMsg);
    UObject *me = K.me.get(meA);
    auto meU = static_cast<uintptr_t>(meA);
    if (meU != K.meAddr || (me && (K.me.r.idx != K.meIdx || !(K.me.r.nm == K.meNm))))
    {
        if (K.meAddr)
        {
            release_all("local_pawn_changed", now);
            g_dirtyOnPawn = true;
        }
        K.meAddr = meU;
        if (me)
        {
            K.meIdx = K.me.r.idx;
            K.meNm = K.me.r.nm;
        }
        else
        {
            K.meIdx = -1;
            K.meNm = FName();
        }
        K.idx.clear();
        K.idxList.clear();
        K.byUid.clear();
        K.byUidAll.clear();
        K.byUidGen.clear();
        K.byQg.clear();
        K.rowQg.clear();
        K.hu.clear();
        K.hq.clear();
        K.hotDead.clear();
        K.pkLogged.clear();
        K.graves.clear();
        K.pendOrphs.clear();
        K.pendOrphScanAt = -100;
        K.copyPid = 0;
        K.own.clear();
        K.vend.clear();
        K.noAdoptAddr.clear();
        K.noAdoptUid.clear();
        bown_clear();
        g_asReq.clear();
        g_asGive.clear();
        g_assetNeg.clear();
        g_lookNeg.clear();
        g_madeEver.clear();
        g_eqStuck.clear();
        cp_uid_clear();
        g_dcSeen.clear();
        g_dcMax = 0;
        {
            AcquireSRWLockExclusive(&g_dsLock);
            g_dsLocal.v.clear();
            ReleaseSRWLockExclusive(&g_dsLock);
        }
        g_natHiddenDead.clear();
        g_wpnHide.clear();
        g_wsCli.clear();
        g_spawnRetry.clear();
        g_spawnToWin.clear();
        g_deadLatch.clear();
        g_wsArmAt.clear();
        g_in.clear();
        g_dsBy.clear();
        K.nameByActor.clear();
        K.hasLastMe = false;
        K.tpSettleUntil = -100;
        K.ivList.clear();
        K.ivTgt = nullptr;
        K.ivName.clear();
        K.idxAt = now - 0.65;
        clear_refl_caches();
    }
    if (me && g_dirtyOnPawn)
    {
        g_dirtyOnPawn = false;
        g_markNpcDirty = true;
    }
    if (!K.idxList.empty())
        wpn_tick(now, &K.idxList);
    else
        wpn_tick(now);
    UObject *pup = K.pup.get(pupA);
    UObject *tgt = K.tgt.get(tgtA);
    pl_resolve();
    if (!me)
    {
        char b[160];
        snprintf(b, sizeof b, "local_pawn_invalid:addr=%llu,real=%d", (unsigned long long)meU, K.me.real ? 1 : 0);
        return inert(b);
    }
    {
        double mx = 0, my = 0, mz = 0;
        if (loc_of(me, mx, my, mz) && !pooled(mx, my))
        {
            if (K.hasLastMe)
            {
                const double dx = mx - K.lastMeX;
                const double dy = my - K.lastMeY;
                if (dx * dx + dy * dy >= 3000.0 * 3000.0)
                {
                    K.tpSettleUntil = now + 1.5;
                    K.idxAt = std::min(K.idxAt, now);
                    char tb[160];
                    snprintf(tb, sizeof tb, "npc.tp_settle dist_cm=%.0f settle_s=1.5", std::hypot(dx, dy));
                    logl(tb);
                }
            }
            K.lastMeX = mx;
            K.lastMeY = my;
            K.hasLastMe = true;
        }
    }
    name_prompt(me, now);
    if (!K.stLogged)
    {
        K.stLogged = true;
        FUObjectItem *it = FUObjectArray::IndexToObject(me->GetInternalIndex());
        char b[300];
        snprintf(b, sizeof b, "npc.cli_selftest ok=1 pawn=%s idx=%d flags=0x%08x msg=%s nn_b=%zu nl_b=%zu",
                 lf_q(w2u(me->GetName())).c_str(), me->GetInternalIndex(),
                 it ? (unsigned)((it->HasAnyFlags(static_cast<EInternalObjectFlags>(1 << 29)) ? (1u << 29) : 0u) |
                                 (it->HasAnyFlags(static_cast<EInternalObjectFlags>(1 << 30)) ? (1u << 30) : 0u))
                    : 0u,
                 lf_q(g_stMsg).c_str(), nn.size(), nl.size());
        logl(b);
    }
    K.lookLeft = C.natlookpt;
    K.mLoadLeft = C.natmloadpt;
    K.ldLeft = C.natlookld;
    K.lookTickUs = 0;
    K.lookTickUsed = 0;
    K.lookTickGen = 0;
    g_asLeft = C.natasyncpt;
    if (g_asMe.get() != me)
        g_asMe.set(me);
    hot_in(now);
    hot_drop(now);
    if (via == 2)
        ++g_viaP;
    else if (via == 1)
        ++K.viaBr;
    else
        ++K.viaT;
    K.talkTo = c_obj(me, STR("GetInteractedActor"));
    auto tp = Clock::now();
    if (nn != K.lastNN)
    {
        K.lastNN.assign(nn);
        parse_nn(nn, now);
    }
    if (nl != K.lastNL)
    {
        K.lastNL.assign(nl);
        parse_nl(nl);
    }
    sec_add(T_PARSE, tp);
    pend_fast_scan(now, me, pup, tgt);
    pend_orph_sweep(now, me, pup, tgt);
    tk_client_probe(me, now);
    bool waits = K.pending;
    for (auto &[k, e] : K.E)
        if (e.st == NONE || e.st == PEND)
        {
            waits = true;
            break;
        }
    if (now - K.idxAt >= (waits ? 1.0 : std::max(1.0, C.natidxs)))
    {
        K.idxAt = now;
        rebuild_index(now);
        pend_tick(now, me, pup, tgt);
        if (now - K.deadScanAt >= 9.0)
        {
            K.deadScanAt = now;
            K.deadNear = 0;
            K.deadExtra = 0;
            double dr = far_r(true);
            for (UObject *o : K.idxList)
            {
                double x, y, z;
                if (!o || o == me || o == pup || o == tgt || !idx_actor_live(o) || is_pl(o) || !loc_of(o, x, y, z) ||
                    pooled(x, y) || alive_of(o) || prop_bool(o, STR("bHidden"), false))
                    continue;
                if (me_dist(me, x, y) > dr)
                    continue;
                ++K.deadNear;
                if (!is_ours(o))
                    ++K.deadExtra;
            }
        }
        if (C.natpark || C.natqg || C.natdupfix)
            for (auto &[k, e] : K.E)
            {
                if ((e.st != LIVE && e.st != DEAD) || e.how != CopyHow::kSpawned || (!e.h.uid && e.h.qg.empty()))
                    continue;
                UObject *rb = nullptr;
                float mh = 0;
                int p = pick_real(e, me, pup, tgt, rb, mh);
                if (!rb || rb == e.body.get())
                    continue;
                // The duplicate fixer must not bind a host record to a native
                // actor of another species either: a dead Burer was matched to
                // an unrelated dead human and released as "real_dead_appeared".
                {
                    const int ci = cls_of(rb);
                    if (!s2nat::pick_species_ok(e.h.mut(), e.h.sid, cls_mut(ci), w2u(cls_sid(ci))))
                        continue;
                }
                bool viaDup = !C.natpark && !e.qgAd;
                if (viaDup && !C.natdupfix)
                    continue;
                if (p == PK_DEAD && s2nmc::stale_dead_for_live_host((e.h.fl & 1) != 0, false))
                {
                    if (!nat_hidden_dead(rb, e.h.uid, e.actorGen))
                    {
                        nat_track_hidden_dead(rb, e.h.uid, e.actorGen);
                        set_hidden(rb, true);
                        logl("npc.dup_hide uid=" + std::to_string(e.h.uid) + " why=native_dead_while_host_live");
                    }
                    continue;
                }
                if (p != PK_ADOPT && p != PK_DEAD)
                {
                    if (viaDup && p == PK_REFUSE)
                    {
                        if (UObject *cb = e.body.get())
                        {
                            set_hidden(cb, true);
                            interaction_off(cb);
                        }
                        logl("npc.dup_release uid=" + std::to_string(e.h.uid) + " why=native_refused");
                        release(e, "native_refused_appeared", now);
                        e.failUntil = now + 5;
                        continue;
                    }
                    pick_note(e, p, rb, mh, "kept_spawned_copy");
                    continue;
                }
                if (p == PK_DEAD)
                {
                    bool hiddenByUs = false, nativeHidden = false, corpsePosOk = false;
                    if (!dead_swap_gate(e, rb, hiddenByUs, nativeHidden, corpsePosOk))
                    {
                        nola::diag::note("NAT|dswap|" + std::to_string(e.h.uid), "dead_swap_blocked", now, [&] {
                            return "npc.dead_swap_block uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                                   " dead_rm=" + std::to_string(e.deadRm) +
                                   " hidden_by_us=" + (hiddenByUs ? "1" : "0") +
                                   " native_hidden=" + (nativeHidden ? "1" : "0") +
                                   " corpse_ok=" + (corpsePosOk ? "1" : "0") + " actor=" + lf_q(w2u(rb->GetName()));
                        });
                        continue;
                    }
                }
                ++K.swapReal;
                ++K.swapW;
                logl("npc.swap_real uid=" + std::to_string(e.h.uid) + " state=" + (p == PK_DEAD ? "dead" : "live") +
                     " via=" + (e.qgAd ? "natqg" : (viaDup ? "natdupfix" : "natpark")) +
                     " actor=" + lf_q(w2u(rb->GetName())) + (e.qgAd ? (" qg=" + e.h.qg) : std::string()));
                if (viaDup || e.st == DEAD)
                    if (UObject *cb = e.body.get())
                    {
                        set_hidden(cb, true);
                        interaction_off(cb);
                        mute_ak(cb, true);
                    }
                if (p == PK_DEAD && K.deadMask.erase(dm_key(e)))
                    dm_note(e, "clear-swap", now);
                release(e, p == PK_DEAD ? "real_dead_appeared" : "real_live_appeared", now);
                e.failUntil = 0;
            }
        if (now - K.vendAt >= 5)
        {
            K.vendAt = now;
            double mx, my, mz;
            std::vector<VPos> lv;
            if (C.natvend && loc_of(me, mx, my, mz))
            {
                const double CR = cli_r();
                const double R2 = (CR + C.natvendr) * (CR + C.natvendr);
                bool any = false;
                for (const VRow &v : vend_table())
                    if ((v.x - mx) * (v.x - mx) + (v.y - my) * (v.y - my) <= R2)
                    {
                        any = true;
                        break;
                    }
                if (any)
                    for (UObject *o : K.idxList)
                    {
                        double x, y, z;
                        if (!o || o == me || o == pup || o == tgt || !idx_actor_live(o) || is_pl(o) ||
                            cls_mut(cls_of(o)) || c_bool(o, STR("IsInThreat"), false) || !loc_of(o, x, y, z) ||
                            pooled(x, y))
                            continue;
                        if ((x - mx) * (x - mx) + (y - my) * (y - my) > R2 || !alive_of(o))
                            continue;
                        lv.push_back({o, x, y, z});
                    }
                K.vendRows = any ? vend_pick(lv, {s2nmc::Pt{mx, my}}, CR, K.vend) : 0;
                if (!any)
                    K.vend.clear();
            }
            else
            {
                K.vend.clear();
                K.vendRows = 0;
            }
        }
        int nd = 0;
        for (auto &[k, e] : K.E)
            nd += e.lostDead;
        while (nd > std::max(0, C.natcorpsemax))
        {
            auto old = K.E.end();
            for (auto j = K.E.begin(); j != K.E.end(); ++j)
                if (j->second.lostDead && (old == K.E.end() || j->second.killAt < old->second.killAt))
                    old = j;
            if (old == K.E.end())
                break;
            release(old->second, "corpse_cap", now);
            K.E.erase(old);
            mark_cp_nw_dirty();
            --nd;
            ++K.corpseCap;
        }
    }
    sec_add(T_IDX, tp);
    destroy_drain(now, K.tpSettleUntil);
    graves_tick(now);
    if (now - K.twinAt >= 1)
    {
        K.twinAt = now;
        twin_tick(now);
    }
    std::vector<std::pair<double, int32_t>> spawnTry;
    for (auto it = K.E.begin(); it != K.E.end();)
    {
        Ent &e = it->second;
        if (host_hid(e))
            hide_local_uid(e.h.uid, me, pup, tgt);
        else if (K.hidLocal.count(e.h.uid))
            unhide_local_uid(e.h.uid);
        if (e.st == PARK)
        {
            UObject *a = e.body.get();
            double x, y, z;
            if (!a || !alive_of(a) || (loc_of(a, x, y, z) && pooled(x, y)))
            {
                vend_restore_all(e, a);
                if (e.body.raw)
                {
                    K.own.erase(reinterpret_cast<uintptr_t>(e.body.raw));
                    K.nameByActor.erase(reinterpret_cast<uintptr_t>(e.body.raw));
                }
                cov_unmark(e);
                e.body.reset();
                g_eqGate.erase(e.h.uid);
                ++K.parkOut;
                logl("npc.park_drop uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " why=missing_dead_or_pooled");
                it = K.E.erase(it);
                mark_cp_nw_dirty();
                continue;
            }
            if (!cli_lost(e.h, now))
            {
                e.churnHold = false;
                e.churnUntil = -100;
                park_back(e, a, now, me, pup, tgt);
                ++it;
                continue;
            }
            if (e.churnHold && now < e.churnUntil)
            {
                park_hold(a, e.luid, e.holdAt, now);
                ++it;
                continue;
            }
            if (!C.natpark || !host_knows(e.h.uid))
            {
                park_out(e, e.churnHold ? "churn_expired" : (C.natpark ? "host_dropped_uid" : "natpark=0"), now);
                g_eqGate.erase(e.h.uid);
                it = K.E.erase(it);
                mark_cp_nw_dirty();
                continue;
            }
            park_hold(a, e.luid, e.holdAt, now);
            ++it;
            continue;
        }
        const bool lostRaw = cli_lost(e.h, now);
        const bool lostNow = lostRaw || s2nat::phantom_gone(e.h.phantom(), (e.h.fl & 1) != 0, lostRaw);
        if (s2nat::lost_corpse_kept(e.h.phantom(), lostNow, e.st == DEAD, e.body.get() != nullptr))
        {
            if (!e.lostDead)
            {
                e.lostDead = true;
                logl("npc.corpse_keep uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " why=host_stopped_sending");
            }
        }
        else if (lostNow)
        {
            if (e.vend && e.st == LIVE)
            {
                UObject *va = e.body.get();
                double d2d = 1e9;
                double mx = 0, my = 0, mz = 0, vx = 0, vy = 0, vz = 0;
                if (me && va && loc_of(me, mx, my, mz) && loc_of(va, vx, vy, vz))
                    d2d = std::hypot(mx - vx, my - vy);
                const bool tradeOpen = s2m_lock_vend_trade_open() || s2m_lock_in_vendor();
                if (e.vHand.should_hold_lost(true, tradeOpen, va && alive_of(va), me && alive_of(me), d2d, now))
                {
                    ++it;
                    continue;
                }
            }
            const bool expDespawn = K.nnPartial && e.h.uid != 0 && K.despawned.count(e.h.uid) > 0;
            if (e.vend && e.st == LIVE)
            {
                const double lastSeenV = K.nnPartial ? std::max(e.h.arr, e.h.presAt) : e.h.arr;
                const double limV = K.nnPartial
                                        ? s2r::bin::tier_lost_timeout(e.h.tier, C.natlost, e.h.sleeping, e.h.settled)
                                        : C.natlost;
                const bool dropped = expDespawn || now - lastSeenV <= limV;
                if (s2n_cli::vend_lost_hold(true, dropped, now - lastSeenV, limV))
                {
                    ++it;
                    continue;
                }
            }
            const bool parkable = park_ok(e);
            const bool churn = !parkable && !expDespawn && churn_park_ok(e, now);
            if (parkable || churn)
            {
                park_enter(e, now);
                if (churn)
                {
                    e.churnHold = true;
                    e.churnUntil = now + kReidHoldS;
                    ++K.churnPark;
                    if (C.natlog && K.churnParkLog < 60)
                    {
                        ++K.churnParkLog;
                        auto rc = K.reid.find(e.h.uid);
                        logl("npc.churn_hold uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                             " reid_n=" + std::to_string(rc != K.reid.end() ? rc->second.n : 0) +
                             " hold_s=" + std::to_string((int)kReidHoldS));
                    }
                }
                ++it;
                continue;
            }
            if (e.st == LIVE || e.st == DEAD)
            {
                const double lastSeen = K.nnPartial ? std::max(e.h.arr, e.h.presAt) : e.h.arr;
                const double lim = K.nnPartial
                                       ? s2r::bin::tier_lost_timeout(e.h.tier, C.natlost, e.h.sleeping, e.h.settled)
                                       : C.natlost;
                release(e,
                        e.h.phantom() && (e.h.fl & 1) == 0
                            ? "phantom_gone"
                            : ((!expDespawn && now - lastSeen > lim) ? "host_timeout" : "outside_host_snapshot"),
                        now);
            }
            if (e.st == PEND)
            {
                if (K.pending && K.pend.uid == e.h.uid && K.pend.actorGen == e.actorGen && K.pend.isCopy)
                {
                    if (K.pendOrphs.size() >= 16)
                        K.pendOrphs.erase(K.pendOrphs.begin());
                    K.pendOrphs.push_back({K.pend.x, K.pend.y, now + 3.0, std::move(K.pend.before)});
                }
                K.pending = false;
            }
            unhide_local_uid(e.h.uid);
            if (e.h.uid != 0)
            {
                K.despawned.erase(e.h.uid);
                g_eqGate.erase(e.h.uid);
            }
            it = K.E.erase(it);
            mark_cp_nw_dirty();
            continue;
        }
        if (e.st == KEPT)
        {
            if (now - e.keptChk > 5)
            {
                e.st = NONE;
                if (!host_hid(e))
                    try_body(e, it->first, now, busy, me, pup, tgt);
            }
            ++it;
            continue;
        }
        if (e.st == LIVE && host_hid(e))
        {
            if (!e.hHid)
            {
                e.hHid = true;
                vis_log(e, "host_hidden_released");
            }
            if (UObject *a = e.body.get())
                set_hidden(a, true);
            release(e, "host_hidden_released", now);
            ++K.hidRel;
            nola::diag::note("NAT|hide|" + std::to_string(e.h.uid), "copy-released", now, [&] {
                return "npc.hide_release uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " why=host_hidden";
            });
            ++it;
            continue;
        }
        if (e.st == LIVE || e.st == DEAD)
        {
            UObject *a = e.body.get();
            double x, y, z;
            if (!a || (loc_of(a, x, y, z) && pooled(x, y)))
            {
                if (e.body.raw)
                {
                    K.own.erase(reinterpret_cast<uintptr_t>(e.body.raw));
                    K.nameByActor.erase(reinterpret_cast<uintptr_t>(e.body.raw));
                }
                if (C.natlostfix)
                {
                    bool nul = !a;
                    nul ? ++g_lsNull : ++g_lsPool;
                    kin_release(e);
                    bool kill = e.how == CopyHow::kSpawned && e.luid != 0;
                    double md = me_dist(me, e.lx, e.ly);
                    bool farL = s2nmc::far_out(C.natfar != 0, md, far_r(e.st == DEAD));
                    if (farL)
                    {
                        e.farLost = true;
                        ++g_lsFar;
                        if (e.st == DEAD && e.how == CopyHow::kSpawned && K.deadMask.erase(dm_key(e)))
                            dm_note(e, "clear-far", now);
                    }
                    if (kill && !farL)
                    {
                        ++e.lostN;
                        g_lsMax = std::max(g_lsMax, e.lostN);
                    }
                    if (kill)
                    {
                        destroy_model(e.luid, a, &e, "copy_lost");
                        ++g_lsKill;
                    }
                    bool give = kill && !farL && e.lostN >= C.natlostmax;
                    if (give)
                    {
                        e.gaveUp = true;
                        e.gaveAt = now;
                        ++g_lsGive;
                    }
                    if (C.natlog && (e.lostN <= C.natlostmax || g_lsLog < 40))
                    {
                        ++g_lsLog;
                        char b[560];
                        snprintf(b, sizeof b,
                                 "npc.copy_lost why=%s uid=%d nm=%s how=%s luid=%d destroy=%d lost_n=%d age_s=%.2f "
                                 "last=%.0f,%.0f,%.0f host=%.0f,%.0f,%.0f dz_cm=%.0f dist_cm=%.0f far=%d giveup=%d",
                                 nul ? "null_ptr" : "pooled", e.h.uid, e.h.nm.c_str(), copy_how_name(e.how), e.luid,
                                 kill ? 1 : 0, e.lostN, now - e.takeAt, e.lx, e.ly, e.lz, e.h.x, e.h.y, e.h.zg,
                                 e.lz - e.hh - e.h.zg, md, farL ? 1 : 0, give ? 1 : 0);
                        logl(b);
                    }
                    if (kill)
                        e.luid = 0;
                }
                if (e.rmPin)
                {
                    e.rmPin = false;
                    root_lock(e, a, false);
                }
                rm_mode_set(e, a, now, false);
                e.pinWinN = 0;
                e.rmEscalate = false;
                e.rmEscStage = 0;
                e.rmEscAt = -100;
                cov_unmark(e);
                thr_unmark(e);
                e.frcThr = false;
                if (e.covMm0 >= 0)
                    e.covMm0 = -1;
                e.body.reset();
                e.st = NONE;
                e.shown = false;
                ++K.errs;
                K.lastErr = "body_lost_or_pooled";
                ++it;
                continue;
            }
            if (!e.vend && a && e.vl.relatch_ok() && is_vend_inline(a))
            {
                e.vend = true;
                e.vl.anchor(e.h.x, e.h.y);
                rm_mode_set(e, a, now, false);
            }
            {
                auto ts = Clock::now();
                show_if_ready(e, a, now);
                K.lookTickUs += std::chrono::duration<double, std::micro>(Clock::now() - ts).count();
                sec_add(T_LOOK, ts);
            }
            if (e.st == LIVE && !(e.h.fl & 1))
            {
                kin_release(e);
                if (e.rmPin)
                {
                    e.rmPin = false;
                    root_lock(e, a, false);
                }
                rm_mode_set(e, a, now, false);
                e.rmAt = -100;
                e.pinHit = 0;
                e.pinWinN = 0;
                e.rmEscalate = false;
                e.rmEscStage = 0;
                e.rmEscAt = -100;
                if (a && (e.frcThr || e.stSrc || e.covSrc))
                {
                    if (uint8_t *S = ai_s_of(a))
                    {
                        if (e.frcThr)
                        {
                            thr_mark(S, false);
                            wr_u8_seh(S + 0x1ad, 0);
                        }
                        if (e.stSrc)
                            stsrc_clear(e, a, S);
                        if (e.covSrc)
                            cover_clear(e, a, S);
                    }
                }
                thr_unmark(e);
                e.frcThr = false;
                e.stSrc = false;
                cov_unmark(e);
                if (a && e.covMm0 >= 0)
                    cover_mode(e, a, false);
                e.covMm0 = -1;
                unkillable(e.luid, false);
                if (UObject *bai = body_ai(e, a, now))
                    mont_stop_all(bai, nullptr, 0, 0.f);
                e.knockActive = false;
                e.kfTries = 0;
                e.knockUpUntil = -100;
                // The copy of an NPC already seen dead was lost and made again: the new body dies unseen and
                // silent, so the death does not play a second time.
                bool deadAgain = false;
                if (a && !g_deadLatch.empty())
                {
                    auto dl = g_deadLatch.find(it->first);
                    deadAgain = dl != g_deadLatch.end() && dl->second.respawn_silent(e.actorGen, false) && alive_of(a);
                }
                if (deadAgain)
                {
                    set_hidden(a, true);
                    e.shown = false;
                }
                const bool silentCorpse = deadAgain || (now - e.takeAt < 0.5) || !e.shown;
                if (silentCorpse)
                {
                    mute_ak(a, true);
                    ++g_silentCorpseN;
                    if (C.natlog && (g_silentCorpseN <= 30 || g_silentCorpseN % 50 == 0))
                    {
                        char sb[260];
                        snprintf(sb, sizeof sb, "npc.silent_corpse uid=%d nm=%s age_s=%.2f shown=%d n=%d", e.h.uid,
                                 e.h.nm.c_str(), now - e.takeAt, e.shown ? 1 : 0, g_silentCorpseN);
                        logl(sb);
                    }
                }
                // A spawned copy carries the weapon item the client itself
                // created; the native death handler would drop it as a real
                // pickable rifle. Holster it before the kill so only the host's
                // authoritative drops and the synced corpse loot exist here.
                // Mutants have no main-hand weapon and a copy killed in the
                // same frame it spawned was never equipped, so both only make
                // the engine call fail.
                if (a && s2nat::strip_weapon_before_kill(e.how == CopyHow::kSpawned))
                {
                    auto wci = g_wsCli.find(e.h.uid);
                    s2nwpn::StripGate gate;
                    gate.spawned = true;
                    gate.mutant = e.h.mut();
                    gate.age = now - e.takeAt;
                    gate.equipped = wci != g_wsCli.end() &&
                                    (!wci->second.want.empty() || wci->second.body != nullptr || wci->second.made);
                    if (s2nwpn::strip_needed(gate))
                        wpn_strip_on_death(a, e.luid, e.h.uid, now);
                    else if (wci != g_wsCli.end())
                        g_wsCli.erase(e.h.uid);
                }
                // A mutant killed mid-lunge dies where the client copy still
                // was, metres behind the host. Move the body to the host death
                // coordinates first so the ragdoll settles there.
                if (a && e.h.mut())
                {
                    double ax = 0, ay = 0, az = 0;
                    if (loc_of(a, ax, ay, az))
                    {
                        const double err = std::hypot(ax - e.h.x, ay - e.h.y);
                        if (s2nat::leap_snap_needed(true, e.lg.mmN, std::hypot(e.h.vx, e.h.vy), err))
                        {
                            Call cs(a, STR("K2_SetActorLocationAndRotation"));
                            cs.vec(STR("NewLocation"), e.h.x, e.h.y, az)
                                .vec(STR("NewRotation"), 0, e.h.yaw, 0)
                                .bl(STR("bSweep"), false)
                                .bl(STR("bTeleport"), true);
                            if (cs.run())
                            {
                                e.kHasLast = false;
                                if (C.natlog && g_leapSnapLog < 40)
                                {
                                    ++g_leapSnapLog;
                                    char lb[220];
                                    snprintf(lb, sizeof lb, "npc.leap_snap uid=%d nm=%s err_cm=%.0f mm=%d v=%.0f",
                                             e.h.uid, e.h.nm.c_str(), err, e.lg.mmN, std::hypot(e.h.vx, e.h.vy));
                                    logl(lb);
                                }
                            }
                        }
                    }
                }
                // Where the copy stands at the kill, against the host corpse: the
                // settled-body check needs it to tell a thrown ragdoll from a copy
                // that was never at the death spot.
                if (a)
                {
                    DeadKill &dk = g_deadKill[e.h.uid ? e.h.uid : e.lastUid];
                    dk = DeadKill{};
                    dk.body = a;
                    dk.gen = e.actorGen;
                    dk.at = now;
                    dk.nextAt = now + 0.1;
                    dk.hx = e.h.x;
                    dk.hy = e.h.y;
                    dk.hz = e.h.zg + e.hh;
                    dk.hostSpd = std::hypot(e.h.vx, e.h.vy);
                    dk.lat = g_deadLat;
                    dk.havePos = loc_of(a, dk.px, dk.py, dk.pz);
                    // GetVelocity reads 0 on a copy the movement orders drive, so
                    // the speed the order tracker measured is used as well.
                    static FastFn ffVelSpot;
                    double vx = 0, vy = 0, vz = 0;
                    if (ffVelSpot.call_vec(a, STR("GetVelocity"), vx, vy, vz))
                        dk.copySpd = std::hypot(vx, vy);
                    dk.copySpd = std::max(dk.copySpd, e.csp);
                }
                bool byGun = false;
                if (!silentCorpse && (e.h.fl & kHostZombFake))
                {
                    if (e.h.fl & kHostZombie)
                        set_zombie_seh(a, true);
                    double ax = 0, ay = 0, az = 0;
                    if (loc_of(a, ax, ay, az))
                    {
                        const double dist = std::hypot(e.h.x - ax, e.h.y - ay);
                        const double ayaw = yaw_of(a);
                        if (dist > 20.0 || std::fabs(std::remainder(e.h.yaw - ayaw, 360.0)) > 15.0)
                        {
                            Call c(a, STR("K2_SetActorLocationAndRotation"));
                            c.vec(STR("NewLocation"), e.h.x, e.h.y, az)
                                .vec(STR("NewRotation"), 0, e.h.yaw, 0)
                                .bl(STR("bSweep"), false)
                                .bl(STR("bTeleport"), true);
                            c.run();
                            e.kHasLast = false;
                        }
                    }
                    byGun = kill_gun(a, false, true);
                    if (byGun)
                    {
                        ++g_killGun;
                        const bool aliveAfter = alive_of(a);
                        e.zombFake = true;
                        e.zombFakeDown = !aliveAfter;
                        char kb[160];
                        snprintf(kb, sizeof kb,
                                 "npc.deathfx_kill uid=%u via=gun_zomb_fake alive_after=%d hp_after=%.1f%s",
                                 (unsigned)e.luid, aliveAfter ? 1 : 0, c_float(a, STR("GetHP"), -1.f), ST().c_str());
                        logl(kb);
                    }
                    else
                    {
                        byGun = kill_copy(g_dc, a, e.luid, false, (e.h.fl & kHostZombie) != 0,
                                          silentCorpse || e.deadRm > 0, e.h.mut());
                        e.zombFake = false;
                        e.zombFakeDown = false;
                    }
                }
                else
                {
                    byGun = kill_copy(g_dc, a, e.luid, false, (e.h.fl & kHostZombie) != 0, silentCorpse || e.deadRm > 0,
                                      e.h.mut());
                    e.zombFake = false;
                    e.zombFakeDown = false;
                }
                if (!e.shown && !host_hid(e) && !alive_of(a))
                {
                    set_hidden(a, false, false);
                    e.shown = true;
                }
                if (deadAgain)
                {
                    stop_dead_audio(a);
                    ++g_deadQuietN;
                    if (C.natlog && (g_deadQuietN <= 30 || g_deadQuietN % 50 == 0))
                        logl("npc.dead_respawn_quiet uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                             " age_s=" + std::to_string((int)(now - e.takeAt)) + " n=" + std::to_string(g_deadQuietN));
                }
                if (!g_deadLatch.empty())
                {
                    auto dl = g_deadLatch.find(it->first);
                    if (dl != g_deadLatch.end())
                        dl->second.noteState = -1;
                }
                interaction_off(a);
                e.st = DEAD;
                e.killAt = now;
                e.intAt = now;
                ++K.kills;
                if (e.h.uid || e.lastUid)
                {
                    K.deadMask[dm_key(e)] = now;
                    dm_note(e, "set", now);
                }
                nola::diag::note("L1|client|" + std::to_string(e.h.uid), "dead", now, [&] {
                    return "npc.cli_kill act=kill_copy uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                           " luid=" + std::to_string(e.luid) +
                           " via=" + (byGun ? "receive_damage_struct" : "xkill_npc_by_uid") +
                           " hp=" + std::to_string(c_float(a, STR("GetHP"), -1.f)) +
                           " corpse=" + std::to_string((long long)e.h.x) + "," + std::to_string((long long)e.h.y) +
                           "," + std::to_string((long long)e.h.zg) + " age_s=" + std::to_string((int)(now - e.takeAt));
                });
                if (C.natlog)
                {
                    char b[260];
                    snprintf(b, sizeof b,
                             "npc.copy_kill act=kill_copy uid=%d nm=%s luid=%d via=%s hp=%.1f corpse=%.0f,%.0f,%.0f "
                             "age_s=%.1f%s",
                             e.h.uid, e.h.nm.c_str(), e.luid, byGun ? "receive_damage_struct" : "xkill_npc_by_uid",
                             c_float(a, STR("GetHP"), -1.f), e.h.x, e.h.y, e.h.zg, now - e.takeAt, ST().c_str());
                    logl(b);
                }
            }
            else if (e.st == LIVE)
            {
                rm_mode_talk(e, a, now, K.talkTo == a);
                if (e.rmEscalate)
                {
                    e.rmEscalate = false;
                    const bool canFallback = !e.vend && !(e.h.fl & (256 | 512)) && e.h.qg.empty() && K.talkTo != a &&
                                             (e.how == CopyHow::kAdoptHidden || e.how == CopyHow::kAdoptFull);
                    if (e.rmEscStage >= 1 && now - e.rmEscAt >= 0.5 && canFallback)
                    {
                        const int32_t luid0 = e.luid;
                        const int how0 = e.how;
                        const int hits0 = e.pinHit;
                        double ax = 0, ay = 0, az = 0;
                        const double dist0 = loc_of(a, ax, ay, az) ? std::hypot(ax - e.h.x, ay - e.h.y) : -1.0;
                        K.noAdoptAddr.insert(reinterpret_cast<uintptr_t>(a));
                        if (e.h.uid)
                            K.noAdoptUid.insert(e.h.uid);
                        release(e, "rm_esc_stage2_fallback", now);
                        set_hidden(a, true);
                        interaction_off(a);
                        inert_api(reinterpret_cast<uintptr_t>(a), luid0, 1);
                        e.failUntil = 0;
                        ++K.rmEscCopy;
                        char eb[300];
                        snprintf(
                            eb, sizeof eb,
                            "npc.rm_esc stage=2 act=no_adopt_copy uid=%d nm=%s how=%s luid=%d dist_cm=%.0f hits=%d",
                            e.h.uid, e.h.nm.c_str(), copy_how_name(how0), luid0, dist0, hits0);
                        logl(eb);
                        double d = me_dist(me, e.h.x, e.h.y);
                        spawnTry.push_back({d >= 0 ? d : 1e18, it->first});
                        ++it;
                        continue;
                    }
                    const double stage1Gap = canFallback ? 2.0 : (e.rmEscStage >= 3 ? 30.0 : 5.0);
                    if (!e.vend && K.talkTo != a && (e.how == CopyHow::kAdoptHidden || e.how == CopyHow::kAdoptFull) &&
                        (e.rmEscStage == 0 || now - e.rmEscAt >= stage1Gap))
                    {
                        if (UObject *bai = body_ai(e, a, now))
                            mont_stop_all(bai, nullptr, 0, 0.1f);
                        rm_mode_set(e, a, now, true);
                        int mr = e.luid ? s2n_moveto_native((uint32_t)e.luid, e.h.x, e.h.y, e.h.zg, 2, (float)C.natsucc,
                                                            24, 3, 1)
                                        : -1;
                        if (e.rmEscStage < 4)
                            ++e.rmEscStage;
                        e.rmEscAt = now;
                        e.pinWinN = 0;
                        ++K.rmEscKick;
                        if (e.rmEscStage <= 3)
                        {
                            char eb[260];
                            snprintf(eb, sizeof eb,
                                     "npc.rm_esc stage=1 kick=%d uid=%d nm=%s how=%s luid=%d moveto=%d hits=%d",
                                     e.rmEscStage, e.h.uid, e.h.nm.c_str(), copy_how_name(e.how), e.luid, mr, e.pinHit);
                            logl(eb);
                        }
                    }
                }
                vend_tick(e, a, now, me, pup, tgt);
                auto td = Clock::now();
                drive(e, a, now, me, pup, tgt);
                if (now - e.hhAt >= 1.0 || e.crouch != e.hhCrouch)
                {
                    const bool crouchFlip = e.crouch != e.hhCrouch;
                    double h = 0;
                    if (half_height_try(a, h))
                        e.hh = h;
                    e.hhAt = crouchFlip ? (now - 0.7) : now;
                    e.hhCrouch = e.crouch;
                }
                hp_mirror(e, a);
                sec_add(T_DRV, td);
            }
            else if (e.st == DEAD)
            {
                if (e.zombFake && a && !alive_of(a))
                    e.zombFakeDown = true;
                const bool hostAlive = (e.h.fl & 1) != 0;
                s2n_cli::DeadLatch &dlatch = g_deadLatch[it->first];
                if (hostAlive)
                    dlatch.revived();
                else if (!dlatch.confirmed && !e.zombFake && !(e.h.fl & kHostZombFake) && a && !alive_of(a))
                    dlatch.confirm(e.actorGen);
                if (!hostAlive && (e.h.uid || e.lastUid))
                {
                    bool had = K.deadMask.count(dm_key(e)) != 0;
                    K.deadMask[dm_key(e)] = now;
                    if (!had)
                        dm_note(e, "set", now);
                }
                if (hostAlive)
                {
                    if (K.deadMask.erase(dm_key(e)))
                        dm_note(e, "clear", now);
                    if (e.zombFake && a && alive_of(a))
                    {
                        e.st = LIVE;
                        e.deathAudio.reset();
                        e.zombFake = false;
                        e.zombFakeDown = false;
                        e.aliveAt = -1;
                        e.hgtLog = 0;
                        e.killTry = 0;
                        // The stand-up montage plays where the zombie fell. Holding
                        // the copy for its duration keeps the revive from being
                        // dragged or teleported across the floor mid-animation.
                        e.knockUpUntil = now + s2nat::kZombieStandUpHold;
                        double h = 0;
                        if (half_height_try(a, h))
                            e.hh = h;
                        e.ks[0] = {e.h.recv > 0 ? e.h.recv : now,
                                   (double)e.h.x,
                                   (double)e.h.y,
                                   (double)e.h.zg,
                                   (double)e.h.yaw,
                                   (double)e.h.vx,
                                   (double)e.h.vy};
                        e.kn = 1;
                        e.kHasLast = false;
                        e.kOn = false;
                        e.ordAt = -100;
                        e.turnAt = -100;
                        e.turnTry = -100;
                        e.yawHoldAt = -1;
                        e.turnOk = false;
                        e.snapSince = -1;
                        K.deadMask.erase(dm_key(e));
                        if (!e.vend && e.how != CopyHow::kAdoptSoft)
                            unkillable(e.luid, true);
                        if (!e.shown && !host_hid(e))
                        {
                            set_hidden(a, false, false);
                            e.shown = true;
                        }
                        if (!host_hid(e))
                        {
                            mute_ak(a, false);
                            if (!e.vend)
                                interaction_on(a);
                        }
                        double ax = 0, ay = 0, az = 0;
                        if (!C.natkin || (loc_of(a, ax, ay, az) &&
                                          s2nat::zombie_revive_snap(ax - e.h.x, ay - e.h.y, az - (e.h.zg + e.hh))))
                        {
                            Call c(a, STR("K2_SetActorLocationAndRotation"));
                            c.vec(STR("NewLocation"), e.h.x, e.h.y, e.h.zg + e.hh)
                                .vec(STR("NewRotation"), 0, e.h.yaw, 0)
                                .bl(STR("bSweep"), false)
                                .bl(STR("bTeleport"), true);
                            c.run();
                        }
                        logl("npc.zombie_revive_inplace uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm + " luid=" +
                             std::to_string(e.luid) + " dead_s=" + std::to_string((int)std::lround(now - e.killAt)) +
                             " hold_s=" + std::to_string((int)std::lround(s2nat::kZombieStandUpHold)) + ST());
                        ++it;
                        continue;
                    }
                    const double revHold =
                        (e.zombFake && a) ? 1.2 : ((e.h.fl & kHostZombie) ? kL1ZombieReviveHold : kL1ReviveHold);
                    if (e.aliveAt < 0)
                    {
                        e.aliveAt = now;
                        logl("npc.revive_wait uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                             " hold_s=" + std::to_string(revHold) + ST());
                    }
                    else if (now - e.aliveAt >= revHold)
                    {
                        const double held = now - e.aliveAt;
                        if (a)
                        {
                            const int32_t relUid = e.luid ? e.luid : e.h.uid;
                            K.rel.release(reinterpret_cast<uintptr_t>(a), relUid, K.relGen, now, e.h.nm,
                                          e.h.fl & 1024 ? 1 : 0);
                            set_hidden(a, true);
                        }
                        release(e, "l1_host_revived", now);
                        e.aliveAt = -1;
                        nola::diag::note("L1|client|" + std::to_string(e.h.uid), "revive", now, [&] {
                            return "npc.cli_revive act=release_dead uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                                   " held_s=" + std::to_string((int)held) + " gen=" + std::to_string(K.relGen) +
                                   " age_s=" + std::to_string((int)(now - e.h.recv));
                        });
                        logl("npc.revive_release uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                             " hold_s=" + std::to_string(revHold) + ST());
                        ++it;
                        continue;
                    }
                }
                else
                    e.aliveAt = -1;
                if (dlatch.note_due(e.actorGen, hostAlive))
                    nola::diag::note("L1|client|" + std::to_string(e.h.uid), hostAlive ? "alive" : "dead", now, [&] {
                        return "npc.cli_dead uid=" + std::to_string(e.h.uid) + " nm=" + e.h.nm +
                               " host_alive=" + (hostAlive ? "1" : "0") + " luid=" + std::to_string(e.luid) +
                               " kill_try=" + std::to_string(e.killTry) + " dead_rm=" + std::to_string(e.deadRm);
                    });
                if (!hostAlive)
                {
                    if (!e.shown && !host_hid(e) && (!alive_of(a) || now - e.killAt >= 0.45))
                    {
                        set_hidden(a, false, false);
                        e.shown = true;
                    }
                    if (e.zombFake)
                    {
                        if (!(e.h.fl & kHostZombFake))
                        {
                            mute_ak(a, true);
                            kill_copy(g_dc, a, e.luid, false, true, false, e.h.mut());
                            e.zombFake = false;
                            e.zombFakeDown = false;
                        }
                        else if (s2nmc::zomb_fake_early_kill(e.zombFakeDown, (e.h.fl & kHostZombFake) != 0,
                                                             now - e.killAt, alive_of(a)))
                        {
                            e.killTry = 1;
                            set_zombie_seh(a, false);
                            kill_copy(g_dc, a, e.luid, true, true, false, e.h.mut());
                            e.zombFake = false;
                            e.zombFakeDown = false;
                        }
                    }
                    if (a && !g_deadKill.empty())
                        dead_launch_trace(e, a, now);
                    if (now - e.intAt >= 1)
                    {
                        e.intAt = now;
                        if (!g_clown.count(reinterpret_cast<uintptr_t>(a)))
                            interaction_off(a);
                        if (e.deathAudio.due(now, e.h.mut(), e.st == DEAD, !alive_of(a)))
                            stop_dead_audio(a);
                    }
                    const bool skipFake = e.zombFake && (e.h.fl & kHostZombFake) != 0;
                    if (!skipFake && !e.hgtLog && now - e.killAt >= 3 && now >= e.deadChkAt)
                    {
                        bool upStill = false;
                        double pelvZ = -1, dxy = -1, dzf = -1;
                        double dch = dead_pose_log(e, a, &upStill, &pelvZ, &dxy, &dzf);
                        const bool trulyDead = !alive_of(a) && c_float(a, STR("GetHP"), 1.f) <= 0.f;
                        const double dtol = e.h.mut() ? std::max(300.0, 3.0 * e.hh) : 1.75 * e.hh;
                        // Hovering mutants (BP_AI_E_Poltergeist_C) collapse
                        // vertically on death, so an unmeasurable pelvis plus a
                        // bogus 3D distance triggered deadpos_remake and destroyed
                        // a loot-bound corpse (uid=3318: dist_cm=343 and
                        // the replacement still 376 > 300). A vertical-only offset
                        // is not corruption, and a corpse the local player is
                        // looting, or has takes in flight on, must never be
                        // remade. A corpse the loot system merely owns can be: the
                        // loot binding moves to the replacement.
                        const bool vertOnly = pelvZ < 0 && dxy >= 0 && dxy <= dtol;
                        const bool tooFar =
                            dch >= 0 && s2nmc::dead_corpse_far(true, (float)dch, (float)e.hh, e.h.mut(), (float)dzf);
                        const bool looted =
                            (K.talkTo && K.talkTo == a) ||
                            s2m_items_corpse_busy(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(a)));
                        const bool misplaced = tooFar && !vertOnly;
                        if (trulyDead && !looted)
                            dead_move_settled(e, dch, misplaced);
                        if (C.natdeadpos &&
                            s2nmc::dead_remake_due(true, trulyDead, e.deadRm, looted, tooFar, vertOnly, upStill))
                        {
                            // A body that died at the right spot and was thrown
                            // afterwards is put back once; anything else, or a
                            // body that stays away, is rebuilt.
                            if (!dead_try_move(e, a, misplaced, upStill, now))
                                dead_remake(e, a, dch, now);
                            ++it;
                            continue;
                        }
                        // A misplaced corpse held back only because the loot UI
                        // has it open is checked again shortly after.
                        if (looted && C.natdeadpos && trulyDead && e.deadRm == 0 && e.deadChkN < 20 &&
                            ((tooFar && !vertOnly) || upStill))
                        {
                            e.hgtLog = 0;
                            e.deadChkAt = now + 3.0;
                            ++e.deadChkN;
                        }
                        if (C.natlog && (vertOnly || looted) && g_deadHoldLog < 40)
                        {
                            ++g_deadHoldLog;
                            char hb[240];
                            snprintf(hb, sizeof hb,
                                     "npc.deadpos_hold uid=%d nm=%s why=%s dist_cm=%.0f dxy_cm=%.0f pelv_z=%.0f "
                                     "tol_cm=%.0f",
                                     e.h.uid, e.h.nm.c_str(), looted ? "loot_busy" : "vertical_only", dch, dxy, pelvZ,
                                     dtol);
                            logl(hb);
                        }
                    }
                    if (!skipFake && e.killTry == 0 && now - e.killAt >= 2 && alive_of(a))
                    {
                        e.killTry = 1;
                        unkillable(e.luid, false);
                        if (UObject *bai = body_ai(e, a, now))
                            mont_stop_all(bai, nullptr, 0, 0.f);
                        kill_copy(g_dc, a, e.luid, true, (e.h.fl & kHostZombie) != 0, e.deadRm > 0, e.h.mut());
                    }
                    else if (!skipFake && (C.npcvis || e.how == CopyHow::kSpawned) && e.killTry == 1 &&
                             now - e.killAt >= 6 && alive_of(a))
                    {
                        if (e.how == CopyHow::kSpawned)
                        {
                            const uint32_t luidBefore = e.luid;
                            const bool isCopyActor = K.copyPid <= 0 || pid_of(a) == K.copyPid;
                            set_hidden(a, true);
                            interaction_off(a);
                            mute_ak(a, true);
                            release(e, "host NPC dead, local Nola_NpcCopy still alive", now);
                            if (isCopyActor && luidBefore != 0 && !local_garbage(a))
                                Call(a, STR("K2_DestroyActor")).run();
                        }
                        else
                            dead_out(e, a, now);
                    }
                }
            }
        }
        else if (e.st == NONE && !host_hid(e))
        {
            double d = me_dist(me, e.h.x, e.h.y);
            spawnTry.push_back({d >= 0 ? d : 1e18, it->first});
        }
        ++it;
    }
    if (!spawnTry.empty())
    {
        std::sort(spawnTry.begin(), spawnTry.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
        for (const auto &st : spawnTry)
        {
            auto it = K.E.find(st.second);
            if (it != K.E.end() && it->second.st == NONE && !host_hid(it->second))
                try_body(it->second, it->first, now, busy, me, pup, tgt);
        }
    }
    C.natfloor = f_natfloor.i() != 0 ? 1 : 0;
    if (C.natfloor && me)
    {
        double meX = 0, meY = 0, meZ = 0;
        if (loc_of(me, meX, meY, meZ))
        {
            struct FloorCand
            {
                double floorAt;
                Ent *e;
                UObject *a;
            };
            std::vector<FloorCand> cands;
            for (auto &[k, e] : K.E)
            {
                if (std::fabs(e.kvz) >= 20.0)
                {
                    e.hasFloor = false;
                    continue;
                }
                if (!e.kOn || e.kAt < 0 || e.st != LIVE || !(e.h.fl & 1) || e.h.mut() || e.vend || e.knockActive ||
                    now < e.knockUpUntil || (e.h.cb & (16 | 32)) != 0)
                    continue;
                UObject *a = e.body.get();
                if (!a)
                    continue;
                if (std::hypot(e.kx - meX, e.ky - meY) > 6000.0)
                    continue;
                if ((now - e.floorAt >= 0.5) || (e.hasFloor && std::hypot(e.kx - e.floorX, e.ky - e.floorY) >= 5.0))
                    cands.push_back({e.floorAt, &e, a});
            }
            constexpr int kFloorBudget = 8;
            if ((int)cands.size() > kFloorBudget)
                std::nth_element(cands.begin(), cands.begin() + kFloorBudget, cands.end(),
                                 [](const FloorCand &lhs, const FloorCand &rhs) { return lhs.floorAt < rhs.floorAt; });
            const int nProbe = std::min<int>((int)cands.size(), kFloorBudget);
            for (int i = 0; i < nProbe; ++i)
            {
                probe_floor(*cands[i].e, me, cands[i].a, cands[i].e->kx, cands[i].e->ky, now);
            }
        }
    }
    sec_add(T_LOOP, tp);
    {
        double ms = (now_s() - now) * 1000;
        K.cliMs += ms;
        K.cliMax = std::max(K.cliMax, ms);
        ++K.cliN;
    }
    if (now - K.at >= 10)
    {
        if (C.natlog)
        {
            int live = 0, dead = 0, kept = 0, shown = 0, mismN = 0, mismS = 0;
            for (auto &[k, e] : K.E)
            {
                if (e.st == LIVE)
                    ++live;
                if (e.st == DEAD)
                    ++dead;
                if (e.st == KEPT)
                    ++kept;
                if (e.shown)
                    ++shown;
                if (e.mism >= 0)
                {
                    ++mismN;
                    mismS += e.mism;
                }
            }
            auto pct = [](const int *h, int n, double q) -> int {
                if (n <= 0)
                    return -1;
                int need = (int)std::ceil(q * n), acc = 0;
                for (int i = 0; i < 41; ++i)
                {
                    acc += h[i];
                    if (acc >= need)
                        return i * 25 + 25;
                }
                return 1025;
            };
            char hb[420];
            snprintf(hb, sizeof hb,
                     " mov_n=%d mov_avg_cm=%.0f mov_p50_cm=%d mov_p90_cm=%d still_n=%d still_avg_cm=%.0f "
                     "still_p90_cm=%d g2=%d g3=%d g4=%d keep=%d look_no_wpn=%d drift_top=%s",
                     K.mvN, K.mvN ? K.mvSum / K.mvN : -1.0, pct(K.hMov, K.mvN, 0.5), pct(K.hMov, K.mvN, 0.9), K.stN,
                     K.stN ? K.stSum / K.stN : -1.0, pct(K.hStill, K.stN, 0.9), K.gaitN[2], K.gaitN[3], K.gaitN[4],
                     K.keepOrd, g_lookNoSpecial, K.drift.fmt().c_str());
            char b[1100];
            std::string lastErrQ = K.lastErr.empty() ? std::string() : lf_q(K.lastErr);
            snprintf(b, sizeof b,
                     "npc.cli_stats host=%d copies=%d live=%d dead=%d shown=%d kept=%d adopt=%d spawns=%d natcopy=%d "
                     "copysid=%s copy_spawn=%d spawn_fail=%d orders=%d ord_fail=%d tele=%d err_avg_cm=%.0f "
                     "err_max_cm=%.0f look_ok=%d no_look=%d mism_sum=%d mism_n=%d look_set=%d look_fail=%d "
                     "asset_miss=%d kills=%d removed=%d errs=%d no_fn=%d pe_fail=%d reid_soft=%d churn_park=%d%s%s",
                     (int)K.E.size(), live + dead, live, dead, shown, kept, K.adopt, K.spawns, C.natcopy,
                     lf_q(w2u(C.natcopysid)).c_str(), K.copySpawn, K.spawnFail, K.orders, K.ordFail, K.tele,
                     K.errN ? K.errSum / K.errN : 0.0, K.errMax, K.looksApplied, K.noLook, mismS, mismN, g_lookSet,
                     g_lookFail, g_assetMiss, K.kills, K.removed, K.errs, g_noFn, g_peFail, K.reidSoft, K.churnPark,
                     lastErrQ.empty() ? "" : " last_err=", lastErrQ.c_str());
            static int s_peLast = 0;
            if (g_peFail != s_peLast)
            {
                s_peLast = g_peFail;
                logl("npc.pe_stats fail=" + std::to_string(g_peFail) + " qg_skip=" + std::to_string(g_qgSkip) +
                     " qg_exc=" + std::to_string(g_qgThrow) + " last_qg=" +
                     (g_qgLast.empty() ? std::string("-") : lf_q(g_qgLast)) + " who=" + lf_q(pe_last().substr(0, 900)));
            }
            if (g_propLookups || g_propMisses)
            {
                std::string who;
                for (auto &[k, v] : g_propMissWho)
                {
                    if (!who.empty())
                        who += ",";
                    who += k + ":" + std::to_string(v);
                }
                logl(std::string("npc.props_stats lookups=") + std::to_string(g_propLookups) +
                     " hit=" + std::to_string(g_propHits) + " miss=" + std::to_string(g_propMisses) +
                     " who=" + (who.empty() ? std::string("-") : lf_q(who)));
                g_propLookups = g_propHits = g_propMisses = 0;
                g_propMissWho.clear();
            }
            {
                int mutN = 0, mutD = 0, mutS = 0, humD = 0, conv = 0;
                std::string w1;
                // One npc.mut_snap line per mutant: several uid= blocks on a
                // single line repeat the same keys, so the line cannot be read
                // as key/value pairs. Four mutants per interval are enough to
                // tell whether a copy mirrors the host.
                std::vector<std::string> mutTel;
                for (auto &[k, e] : K.E)
                {
                    if (e.st != LIVE && e.st != DEAD)
                        continue;
                    bool chk = e.lookDone != 0 && now - e.takeAt >= 30;
                    if (e.mism > 0 && !chk)
                    {
                        ++conv;
                        continue;
                    }
                    if (e.h.mut())
                    {
                        ++mutN;
                        if (e.mism > 0)
                        {
                            ++mutD;
                            mutS += e.mism;
                        }
                    }
                    else if (e.mism > 0)
                        ++humD;
                    if (e.mism > 0 && w1.empty())
                        w1 = " first=" + lf_q("uid" + std::to_string(k) + e.why.substr(0, 220));
                    if (e.h.mut() && mutTel.size() < 4)
                    {
                        UObject *ca = e.body.get();
                        double cx = 0, cy = 0, cz = 0;
                        bool cl = ca && loc_of(ca, cx, cy, cz);
                        float chp = ca ? c_float(ca, STR("GetHP"), -1.f) : -1.f;
                        char ub[260];
                        snprintf(ub, sizeof ub,
                                 "npc.mut_snap uid=%d hpos=%.0f,%.0f cpos=%.0f,%.0f err_cm=%.0f vel=%.0f,%.0f gait=%d "
                                 "ord=%d hp=%d/%.0f hid=%d st=%d hits=%ld",
                                 e.h.uid, e.h.x, e.h.y, cl ? cx : -1.0, cl ? cy : -1.0,
                                 cl ? std::sqrt((cx - e.h.x) * (cx - e.h.x) + (cy - e.h.y) * (cy - e.h.y)) : -1.0,
                                 e.h.vx, e.h.vy, e.ogait, e.ordN, e.h.hp, chp, (e.h.fl & kHostHid) ? 1 : 0, e.st,
                                 cp_uid_hits(e.h.uid));
                        mutTel.emplace_back(ub);
                    }
                }
                char lk[760];
                snprintf(lk, sizeof lk,
                         "npc.look_stats natlooksec=%d sec_set=%d sec_dif=%d sec_fail=%d cpd_set=%d cpd_dif=%d "
                         "cpd_fail=%d gen_miss=%d natgenmk=%d gen_host=%d gen_made=%d gen_fail=%d gen_remk=%d "
                         "natmutlook=%d mut=%d mut_ok=%d mut_dif_n=%d mut_dif=%d hum_dif=%d conv=%d natmidsc=%d "
                         "mid_set=%d mid_dif=%d mid_fail=%d mid_host=%d",
                         C.natlooksec, g_secSet, g_secDif, g_secFail, g_cpdSet, g_cpdDif, g_cpdFail, g_genMiss,
                         C.natgenmk, g_genMk, g_genMkMade, g_genMkFail, g_genRemk, C.natmutlook, mutN, K.mutLook, mutD,
                         mutS, humD, conv, C.natmidsc, g_midSet, g_midDif, g_midFail, g_midHost);
                logl(std::string(lk) + w1);
                for (const std::string &mt : mutTel)
                    logl(mt);
            }
            {
                int dm = 0, dmB = 0, extra = 0, nearN = 0;
                double dr = far_r(true);
                for (auto &[k, e] : K.E)
                    if (e.st == DEAD)
                    {
                        ++dm;
                        if (e.body.get())
                            ++dmB;
                    }
                nearN = K.deadNear;
                extra = K.deadExtra;
                char db[680];
                snprintf(db, sizeof db,
                         "npc.dead_stats nathotkeep=%d natdeadkeep=%d dead=%d with_body=%d no_body=%d near=%d extra=%d "
                         "r_cm=%.0f hot_back=%d hot_drop=%d hot_bad=%d hot_pend=%d flat=%d up=%d no_rag=%d rag_ok=%d "
                         "rag_try=%d natdeadpos=%d remade=%d garb_rej=%d dist_max_cm=%d",
                         C.nathotkeep, C.natdeadkeep, dm, dmB, dm - dmB, nearN, extra, dr, K.hotBack, K.hotDrop,
                         K.hotBad, (int)K.hotDead.size(), K.deadFlat, K.deadUp, K.deadNoRag, K.deadRagKickOk,
                         K.deadRagKick, C.natdeadpos, K.deadRemade, K.garbRej, (int)std::lround(K.deadDistMax));
                logl(db);
            }
            if (C.natlegs)
            {
                char lb[1040];
                snprintf(
                    lb, sizeof lb,
                    " low=%d low_gait=%d low_cmc=%d low_mont=%d low_mode=%d ok_gait=%d mb_same=%d mb_n=%d natmbh=%d "
                    "hum_mov=%d hum_host=%d hum_diff=%d no_sock=%d legs_avg_us=%.1f legs_max_us=%.1f legs_n=%d"
                    " natlostfix=%d lost_null=%d lost_pool=%d lost_kill=%d lost_give=%d lost_max=%d natfar=%d "
                    "far_dead_cm=%.0f far_skip=%d far_lost=%d far_back=%d pend_to=%d pend_near=%d pend_cls=%d "
                    "pend_hp=%d pend_dead=%d pend_world=%d nateqfix=%d eq_nofx=%d eq_stuck=%d",
                    g_lgLow, g_lgLowGait, g_lgLowCmc, g_lgLowMont, g_lgLowMode, g_lgOkGait, g_lgMbSame, g_lgMbN,
                    C.natmbh, g_lgHum, g_lgHumHost, g_lgHumDiff, g_lgNoSock, g_lgUs / std::max(1, g_lgCalls), g_lgUsMax,
                    g_lgCalls, C.natlostfix, g_lsNull, g_lsPool, g_lsKill, g_lsGive, g_lsMax, C.natfar, C.natfardead,
                    g_lsFarSkip, g_lsFar, g_lsBack, g_pdTo, g_pdNear, g_pdCls, g_pdHp, g_pdDead, g_pdWorld, C.nateqfix,
                    g_eqNoFx, (int)g_eqStuck.size());
                char kb[560];
                snprintf(kb, sizeof kb,
                         " offscreen=%d natkinmv=%d kin_lead_s=%.1f ko_new=%d ko_gait=%d ko_turn=%d ko_near=%d "
                         "ko_stop=%d ko_keep=%d nateqsync=%d eq_now=%d m_eq_skip=%d m_lost_calm=%d natturn=%d "
                         "turn_ord=%d turn_fail=%d yaw_hold=%d",
                         g_lgOff, C.natkinmv, C.natkinlead, g_koWhy[1], g_koWhy[2], g_koWhy[3], g_koWhy[4], g_koWhy[5],
                         g_koKeep, C.nateqsync, g_eqNow, g_mEqSkip, g_mLostCalm, C.natturn, g_turnOrd, g_turnFail,
                         g_yawHold);
                char gb[260];
                snprintf(gb, sizeof gb,
                         " natgaitcp=%d gs_st=%s gs_cp=%ld gs_ov=%ld gs_idle=%ld gs_218=%ld gs_a8=%ld gs_13a=%ld "
                         "gs_228=%ld gs_path=%ld gs_mv=%ld",
                         C.natgaitcp, g_gsState, (long)g_gsCp, (long)g_gsOv, (long)g_gsIdle, (long)g_gsWhy[1],
                         (long)g_gsWhy[2], (long)g_gsWhy[3], (long)g_gsWhy[4], (long)g_gsWhy[5], (long)g_gsMv);
                char wb[600];
                snprintf(wb, sizeof wb,
                         " natwpnlocal=%d wp_st=%s wp_blk=%ld wp_blk_wrap=%ld wp_blk_impl=%ld wp_ours=%ld natloco=%d "
                         "lu_st=%s lu_call=%ld lu_cp=%ld lu_wr=%ld lu_keep=%ld lu_move=%ld lu_idle=%ld lu_fail=%ld "
                         "lu_bad=%ld natlocoprm=%d lu_prm=%d lu_prm_ok=%ld lu_prm_bad=%ld natlocofl=%d lu_strafe=%ld "
                         "lu_stock=%ld",
                         C.natwpnlocal, g_wpState, (long)(g_wpBlk + g_wpBlkImpl), (long)g_wpBlk, (long)g_wpBlkImpl,
                         (long)g_wpOurs, C.natloco, g_luState, (long)g_luCall, (long)g_luCp, (long)g_luWr,
                         (long)g_luKeep, (long)g_luMove, (long)g_luIdle, (long)g_luFail, (long)g_luBad, C.natlocoprm,
                         g_luPrm ? 1 : 0, (long)g_luPrmOk, (long)g_luPrmBad, C.natlocofl, (long)g_luStrafe,
                         (long)g_luStockMode);
                char mb2[640];
                snprintf(
                    mb2, sizeof mb2,
                    " walk_n=%d walk_ok=%d walk_rm=%d walk_cmc0=%d walk_rm2=%d run_n=%d run_ok=%d run_rm=%d "
                    "run_cmc0=%d run_rm2=%d sprint_n=%d sprint_ok=%d sprint_rm=%d sprint_cmc0=%d sprint_rm2=%d"
                    " mm_fz_adopt=%d/%d mm_fz_spawn=%d/%d mm_fz_full=%d/%d mm_fz_mut=%d/%d mm_none=%d low_mm_fz=%d/%d",
                    g_lgG[2].n, g_lgG[2].ok, g_lgG[2].raiz, g_lgG[2].cmc0, g_lgG[2].rm2, g_lgG[3].n, g_lgG[3].ok,
                    g_lgG[3].raiz, g_lgG[3].cmc0, g_lgG[3].rm2, g_lgG[4].n, g_lgG[4].ok, g_lgG[4].raiz, g_lgG[4].cmc0,
                    g_lgG[4].rm2, g_lgMmFz[0], g_lgMmN[0], g_lgMmFz[1], g_lgMmN[1], g_lgMmFz[2], g_lgMmN[2],
                    g_lgMmFz[3], g_lgMmN[3], g_lgMmNone[0] + g_lgMmNone[1] + g_lgMmNone[2] + g_lgMmNone[3], g_lgLowMmFz,
                    g_lgLow);
                char tb2[900];
                snprintf(tb2, sizeof tb2,
                         " lu_tagw=%ld lu_bits=%ld lu_spw=%ld lu_other=%ld nattraj=%d tb_st=%s tb_call=%ld tb_cp=%ld "
                         "tb_fill=%ld tb_stock=%ld tb_still=%ld tb_idle=%ld tb_grow=%ld tb_fail=%ld nattrajv=%d "
                         "tb_vel=%ld tb_vel_bad=%ld tb_vel_jump=%ld natlocosf=%d lu_sffix=%ld"
                         " nattrajown=%d tb_own_hum=%ld tb_own_mut=%ld tb_off45_hum=%ld tb_off45_mut=%ld "
                         "tb_back_hum=%ld tb_back_mut=%ld natcpvel=%d tb_cv=%ld tb_cv_mut=%ld tb_cv_bad=%ld",
                         (long)g_luTagW, (long)g_luBits, (long)g_luSpW, (long)g_luOther, C.nattraj, g_tbState,
                         (long)g_tbCall, (long)g_tbCp, (long)g_tbFill, (long)g_tbStock, (long)g_tbStill, (long)g_tbIdle,
                         (long)g_tbGrow, (long)g_tbFail, C.nattrajv, (long)g_tbVel, (long)g_tbVelBad, (long)g_tbVelJump,
                         C.natlocosf, (long)g_luSfFix, C.nattrajown, (long)g_tbOwn[0], (long)g_tbOwn[1],
                         (long)g_tbOwnOff[0], (long)g_tbOwnOff[1], (long)g_tbOwnBack[0], (long)g_tbOwnBack[1],
                         C.natcpvel, (long)g_tbCv, (long)g_tbCvMut, (long)g_tbCvBad);
                logl("npc.legs_stats natlegs=" + std::to_string(C.natlegs) + " " + g_lgCli[0].text("adopted") + " " +
                     g_lgCli[1].text("spawned") + " " + g_lgCli[2].text("full") + " " + g_lgCli[3].text("mutant") + lb +
                     kb + gb + wb + mb2 + tb2);
                for (auto &w : g_lgWorst)
                    logl(w.second);
            }
            auto pctN = [](const int *h, int nb, int n, double q, double w) -> double {
                if (n <= 0)
                    return -1;
                int need = (int)std::ceil(q * n), acc = 0;
                for (int i = 0; i < nb; ++i)
                {
                    acc += h[i];
                    if (acc >= need)
                        return (i + 1) * w;
                }
                return nb * w;
            };
            int fx = 0, rn = 0, vd = 0, soft = 0, kd = 0, kf = 0;
            for (auto &[k, e] : K.E)
            {
                if (e.h.fl & 256)
                    ++fx;
                else
                    ++rn;
                if (e.h.fl & 512)
                    ++vd;
                if ((e.st == LIVE || e.st == DEAD) && e.how == CopyHow::kAdoptSoft)
                    ++soft;
                if ((e.st == LIVE || e.st == DEAD) && e.how == CopyHow::kAdoptFull)
                    ++kf;
                kd += e.lostDead;
            }
            char b2[600];
            snprintf(b2, sizeof b2,
                     " age_avg_ms=%.0f age_p50_ms=%.0f age_p90_ms=%.0f age_max_ms=%.0f age_n=%d stamp=%s lat_n=%d "
                     "lat_avg_s=%.2f lat_p90_s=%.1f lat_max_s=%.2f lat_cap=%d vel_ratio=%.2f vel_n=%d ord_per_s=%.2f "
                     "nudges=%d"
                     " app_fixed=%d app_rand=%d fixed_wait=%d vend_host=%d vend_local=%d vend_rows=%d soft=%d "
                     "vend_pause=%d kept_corpse=%d corpse_cap=%d",
                     K.ageN ? K.ageSum / K.ageN * 1000 : -1.0, pctN(K.ageH, 101, K.ageN, 0.5, 10),
                     pctN(K.ageH, 101, K.ageN, 0.9, 10), K.ageMax * 1000, K.ageN,
                     !K.hasStamp ? "none"
                                 : (K.clockMode == 2 ? "sentinel" : (K.sameClock ? "same_clock" : "remote_clock")),
                     K.latN, K.latN ? K.latSum / K.latN : -1.0, pctN(K.latH, 31, K.latN, 0.9, 0.1), K.latMax, K.latCap,
                     K.ratN ? K.ratSum / K.ratN : -1.0, K.ratN, live > 0 ? K.orders / (10.0 * live) : 0.0, K.nudges, fx,
                     rn, K.fixedWait, vd, (int)K.vend.size(), K.vendRows, soft, K.vendPause, kd, K.corpseCap);
            char b3[700];
            snprintf(b3, sizeof b3,
                     " natcb=%d cb_n=%d cb_in=%d cb_w=%d cb_eq=%d cb_ls=%d eq_set=%d eq_fail=%d sh_off=%d ls_set=%d "
                     "ls_fail=%d wound=%d knock=%d hits=%d"
                     " m_play=%d m_fail=%d m_miss=%d m_dyn=%d m_stop=%d face_err_deg=%.0f face_n=%d face_fix=%d "
                     "spd_set=%d holds=%d nudge_still=%d",
                     C.natcb, K.cN, K.cIn, K.cW, K.cEq, K.cLs, K.eqSet, K.eqFail, K.shOff, K.lsSet, K.lsFail, K.wound,
                     K.knock, K.hits, K.mPlay, K.mFail, K.mMiss, K.mDyn, K.mStop, K.faceN ? K.faceSum / K.faceN : -1.0,
                     K.faceN, K.faceFix, K.spdSet, K.holds, K.nudgeS);
            char b4[200];
            snprintf(b4, sizeof b4, " natkept=%d kept_full=%d kept_new=%d kept_rel=%d kept_soft=%d kept_talk=%d",
                     C.natkept, kf, K.keptFull, K.keptRel, K.keptSoft, K.keptTalk);
            char b5[400];
            snprintf(b5, sizeof b5,
                     " natthr=%d thr_on=%d thr_n=%d c_look=%d relax=%d ai_on=%d look_made=%d look_face=%d "
                     "look_make_fail=%d m_gate=%d m_gate_stop=%d snap_defer=%d snap_now=%d nudge_cap=%d",
                     C.natthr, K.thrOn, K.thrN, K.cLook, K.relaxN, K.aiOn, g_lookMade, g_lookFaceMade, g_lookMakeFail,
                     K.mGate, K.mGateStop, K.snapDefer, K.snapNow, K.nudgeCap);
            char b6[460];
            snprintf(b6, sizeof b6,
                     " natforce=%d frc_w=%d frc_kept=%d frc_lost=%d c_inc=%d/%d thr_kept=%d thr_lost=%d thr_nos=%d "
                     "atk_shoot=%d/%d frc_avg_us=%.1f frc_n=%d cli_avg_ms=%.2f cli_max_ms=%.2f",
                     C.natforce, K.frcW, K.frcKept, K.frcLost, K.cInC, K.cN, K.thrKept, K.thrLost, K.thrNoS, K.atkShoot,
                     K.atkN, K.frcN ? K.frcUs / K.frcN : -1.0, K.frcN, K.cliN ? K.cliMs / K.cliN : -1.0, K.cliMax);
            double cn = K.cliN ? (double)K.cliN : 1.0;
            auto S = [&](int i) { return g_sec[i].sum / cn; };
            double inner =
                g_sec[T_FACE].sum + g_sec[T_FORCE].sum + g_sec[T_CMB].sum + g_sec[T_MONT].sum + g_sec[T_STAT].sum;
            auto rgr = [&](int g) { return K.rgN[g] ? K.rgS[g] / K.rgN[g] : -1.0; };
            auto rgv = [&](int g) { return K.rgN[g] ? K.rgV[g] / K.rgN[g] : -1.0; };
            char b7[1100];
            snprintf(b7, sizeof b7,
                     " us_parse=%.0f us_idx=%.0f idx_n=%d us_body=%.0f us_look=%.0f us_move=%.0f us_face=%.0f "
                     "us_frc=%.0f us_cmb=%.0f us_mont=%.0f us_stat=%.0f"
                     " max_us_parse=%.0f max_us_idx=%.0f max_us_loop=%.0f max_us_look=%.0f max_us_drv=%.0f "
                     "max_us_face=%.0f max_us_frc=%.0f max_us_cmb=%.0f max_us_mont=%.0f max_us_stat=%.0f"
                     " look_defer=%d look_wait=%d look_loads=%d mload_defer=%d asset_reload=%d asset_rooted=%d "
                     "mgate_keep=%d gb_up=%d gb_dn=%d"
                     " rg_r=%.2f/%.2f/%.2f rg_v=%.0f/%.0f/%.0f rg_n=%d/%d/%d mws_avg=%.0f mws_rw=%d/%d face_skip=%d",
                     S(T_PARSE), S(T_IDX), K.idxN, (g_sec[T_LOOP].sum - g_sec[T_LOOK].sum - g_sec[T_DRV].sum) / cn,
                     S(T_LOOK), (g_sec[T_DRV].sum - inner) / cn, S(T_FACE), S(T_FORCE), S(T_CMB), S(T_MONT), S(T_STAT),
                     g_sec[T_PARSE].max, g_sec[T_IDX].max, g_sec[T_LOOP].max, g_sec[T_LOOK].max, g_sec[T_DRV].max,
                     g_sec[T_FACE].max, g_sec[T_FORCE].max, g_sec[T_CMB].max, g_sec[T_MONT].max, g_sec[T_STAT].max,
                     K.lookDefer, K.lookWait, K.lookLoads, K.mLoadDefer, g_assetReload, g_assetRooted, K.mGateKeep,
                     K.gbUp, K.gbDn, rgr(2), rgr(3), rgr(4), rgv(2), rgv(3), rgv(4), K.rgN[2], K.rgN[3], K.rgN[4],
                     K.mwsN ? K.mwsPrev / K.mwsN : -1.0, K.mwsRw, K.mwsN, K.faceSkip);
            char b8[700];
            snprintf(b8, sizeof b8,
                     " natasync=%d as_req=%d as_done=%d as_avg_ms=%.0f as_max_ms=%.0f as_to=%d as_fail=%d as_sync=%d "
                     "as_pend=%d m_async_wait=%d"
                     " dage_avg_ms=%.0f dage_p50_ms=%.0f dage_p90_ms=%.0f dage_max_ms=%.0f dage_n=%d natagek=%.2f "
                     "via_br=%d via_t=%d natbr=%d face_miss=%d",
                     C.natasync, g_asN, g_asDone, g_asWaitN ? g_asWait / g_asWaitN * 1000 : -1.0, g_asWaitMax * 1000,
                     g_asTo, g_asFail, g_asSync, (int)g_asReq.size(), K.mAsyncWait,
                     K.dAgeN ? K.dAgeSum / K.dAgeN * 1000 : -1.0, pctN(K.dAgeH, 101, K.dAgeN, 0.5, 10),
                     pctN(K.dAgeH, 101, K.dAgeN, 0.9, 10), K.dAgeMax * 1000, K.dAgeN, C.natagek, K.viaBr, K.viaT,
                     C.natbr, g_lookFaceMiss);
            char b9[400];
            snprintf(b9, sizeof b9,
                     " natfind=%d f_fast=%d f_found=%d f_slow=%d f_slow_ms=%.0f f_slow_max_ms=%.1f natpoll=%d "
                     "poll_read=%d poll_calls=%d poll_skip=%d poll_bad=%d poll_ms=%.1f",
                     C.natfind, g_fFast, g_fFound, g_fSlow, g_fSlowMs, g_fSlowMax, C.natpoll, g_pollRead, g_viaP,
                     g_pollSkip, g_pollBad, g_pollMs);
            char b10[600];
            snprintf(b10, sizeof b10,
                     " natkin=%d k_fr=%d k_wr=%d k_fail=%d k_snap=%d k_take=%d k_rel=%d k_max=%d k_avg_us=%.0f "
                     "k_max_us=%.0f natkind_ms=%.0f natrmoff=%d rm_n=%d rm_hit=%d"
                     " natnavw=%d nw_st=%s nw_skip=%ld nw_pass=%ld nw_max=%ld",
                     C.natkin, g_kF, g_kW, g_kFail, g_kS, g_kTake, g_kRel, g_kMaxN, g_kF ? g_kUs / g_kF : -1.0,
                     g_kUsMax, C.natkind, C.natrmoff, g_rmN, g_rmHit, C.natnavw, g_nwState, (long)g_nwSkip,
                     (long)g_nwPass, (long)g_nwMaxN);
            char b11[280];
            snprintf(b11, sizeof b11,
                     " natkinord=%d natkinstop=%d natkinpin=%d k_pin=%d k_pin_fail=%d k_no_anim=%d natwpnguard=%d "
                     "eq_no_anim=%d m_eq_hold=%d",
                     C.natkinord, C.natkinstop, C.natkinpin, g_kPin, g_kPinFail, g_kNoAnim, C.natwpnguard, g_kEqNoAnim,
                     g_mEqHold);
            char b12[260];
            snprintf(b12, sizeof b12,
                     " montnull=%d mp_st=%s mp_null=%ld mp_tot=%ld mp_cp=%d mp_free=%d mp_ret=+%#llx mp_who=%s "
                     "natnoatk=%d ma_st=%s ma_cp=%d ma_skip=%d",
                     C.montnull, g_mpState, (long)g_mpNull, (long)g_mpNullTot, g_mpCopy, g_mpFree,
                     (unsigned long long)g_mpLastRet, g_mpLastWho.empty() ? "-" : lf_q(g_mpLastWho).c_str(), C.natnoatk,
                     g_maState, g_maCopy, g_maSkip);
            char b13[160];
            snprintf(b13, sizeof b13, " natstance=%d st_st=%s st_forced=%ld st_same=%ld st_entries=%d", C.natstance,
                     g_stState, (long)g_stForced, (long)g_stSame, stance_entries());
            char b15[1600];
            snprintf(b15, sizeof b15,
                     " natthrsrc=%d th_st=%s th_keep=%ld th_nat=%ld nathol=%d ho_st=%s ho_skip=%d natstsrc=%d ss_w=%d "
                     "ss_clr=%d"
                     " wp_set=%d wp_fail=%d wp_nocls=%d face_init=%d face_retire=%d face_sk=%d anim_lost=%d "
                     "natcover=%d cov_w=%d cov_clr=%d cov_mode=%d cov_mfail=%d cov_hold=%d cov_bad=%d cov_pose=%d "
                     "cv_st=%s m_sync=%d natmsec=%d ms_rate=%d ms_next=%d ms_mis=%d ms_fail=%d mx_wait=%d mx_end=%d "
                     "mx_short=%d mx_other=%d m_ref=%d ms_keep=%d ms_wrap=%d ms_clamp=%d"
                     " natgen=%d gen_st=%s gen_re=%d gen_ok=%d gen_fail=%d gen_hook=%d gen_drop=%d gen_max_ms=%.2f "
                     "natgenmre=%d gen_mre=%d natmloop=%d ms_loop=%d natmkeep=%d natmovl=%d mo_host=%d mo_play=%d "
                     "mo_sync=%d mo_stop=%d mo_all=%d",
                     C.natthrsrc, g_thState, (long)g_thKeep, (long)g_thNat, C.nathol, g_hoState, g_hoSkip, C.natstsrc,
                     g_ssW, g_ssClr, g_wpSet, g_wpFail, g_wpNoCls, g_faceInit, g_faceRetire, g_faceSkip, g_animLost,
                     C.natcover, g_covW, g_covClr, g_covMode, g_covModeFail, g_covHold, g_covBad,
                     g_cvHits ? (int)*g_cvHits : 0, g_cvState, g_mSync, C.natmsec, g_msRate, g_msNext, g_msMis,
                     g_msFail, g_mxWait, g_mxEnd, g_mxShort, g_mxOther, g_mRefresh, g_msKeep, g_msWrap, g_msClamp,
                     C.natgen, g_genState, g_genRe, g_genOk, g_genFail, g_genHook, g_genDrop, g_genMsMax, C.natgenmre,
                     g_genMre, C.natmloop, g_msLoop, C.natmkeep, C.natmovl, g_moHost, g_moPlay, g_moSync, g_moStop,
                     g_moAll);
            char b14[200];
            snprintf(b14, sizeof b14, " invnull=%d iv_st=%s iv_calls=%ld iv_guard=%ld iv_tot=%ld iv_ret=+%#llx",
                     C.invnull, g_ivState, (long)g_ivCalls, (long)g_ivGuard, (long)g_ivGuardTot,
                     (unsigned long long)g_ivLastRet);
            char b16[400];
            snprintf(
                b16, sizeof b16,
                " natbullet=%d bul_st=%s b_rx=%d b_new=%d b_lost=%d b_fire=%d b_proj=%ld b_pt=%ld b_imp=%ld b_blk=%ld"
                " b_noent=%d b_nocp=%d b_nocomp=%d b_stale=%d b_exc=%d b_age_avg_ms=%.0f b_age_max_ms=%.0f "
                "b_avg_us=%.1f b_max_us=%.1f",
                C.natbullet, g_bState, g_bRx, g_bNew, g_bLost, g_bFire, (long)g_bProj, (long)g_bPt, (long)g_bImp,
                (long)g_bBlk, g_bNoEnt, g_bNoCopy, g_bNoComp, g_bStale, g_bExc, g_bFire ? g_bAgeSum / g_bFire : -1.0,
                g_bAgeMax, g_bFr ? g_bUs / g_bFr : -1.0, g_bUsMax);
            int parked = 0;
            for (auto &[k, e] : K.E)
                parked += e.st == PARK;
            char b17[560];
            snprintf(b17, sizeof b17,
                     " natlookst=%d lk_st=%s lk_stop=%d lk_noop=%d lk_fail=%d lk_skip=%d natpark=%d parked=%d "
                     "park_in=%d park_back=%d park_out=%d twin=%d twin_in=%d twin_back=%d twin_out=%d park_hold=%d "
                     "park_hfail=%d dup_spawn=%d pend_world=%d swap_real=%d nathys=%.2f",
                     C.natlookst, g_lkState, K.lookStop, K.lookNoop, K.lookStopFail, K.lookSkip, C.natpark, parked,
                     K.parkIn, K.parkBack, K.parkOut, (int)K.twin.size(), K.twinIn, K.twinBack, K.twinOut, K.parkHold,
                     K.parkHoldFail, K.dupSpawn, K.pendWorld, K.swapReal, C.nathys);
            int mutN = 0;
            for (auto &[k, e] : K.E)
                mutN += (e.st == LIVE || e.st == DEAD) && e.h.mut();
            char b18[320];
            snprintf(b18, sizeof b18,
                     " natmut=%d cls=%d mut=%d no_sid=%d natadopt_kept=%d kept_proto=%d hu=%d nu_rx=%d link=%d "
                     "swap_w=%d dup_w=%d pk_dead_w=%d pk_ref_w=%d pk_wait_w=%d",
                     C.natmut, (int)g_cls.size(), mutN, K.noSid, C.natadopt_kept, K.keptProto, (int)K.hu.size(), K.nuRx,
                     host_link(), K.swapW, K.dupW, K.pkDeadW, K.pkRefW, K.pkWaitW);
            char b19[240];
            snprintf(b19, sizeof b19,
                     " natgait=%d gt_mut=%d gt_host=%d gt_same=%d gt_cls=%d gt_old=%d gt_lock=%d gt2=%d gt3=%d gt4=%d "
                     "gt5=%d",
                     C.natgait, g_gtMut, g_gtHost, g_gtSame, g_gtCls, g_gtOld, g_gtLock, g_gtN[2], g_gtN[3], g_gtN[4],
                     g_gtN[5]);
            char b20[360];
            snprintf(b20, sizeof b20,
                     " natmab=%d mb_n=%d mb_play=%d mb_fail=%d mb_miss=%d mb_dyn=%d mb_stop=%d mb_gate=%d mb_wait=%d "
                     "mb_root=%d mb_rootoff=%d"
                     " im_st=%s iv_vis=%d iv_inv=%d iv_nocomp=%d iv_tab=%d im_hit=%ld im_frc=%ld im_wr=%ld im_dead=%ld "
                     "im_exc=%ld",
                     C.natmab, g_mbN, g_mbPlay, g_mbFail, g_mbMiss, g_mbDyn, g_mbStop, g_mbGate, g_mbWait, g_mbRoot,
                     g_mbRootOff, g_imState, g_ivPub[0], g_ivPub[1], g_ivNoComp, inv_entries(), (long)g_imHit,
                     (long)g_imForced, (long)g_imWr, (long)g_imDead, (long)g_imExc);
            char b20c[200];
            snprintf(b20c, sizeof b20c, " natcloak=%d ia_st=%s cl_rx=%d cl_err_pct=%d cl_snap=%d cl_re=%d cl_exc=%d",
                     C.natcloak, g_iaState, g_clRx, g_clMaxErr, g_clSnap, g_clRe, g_clExc);
            char b21[260];
            snprintf(b21, sizeof b21,
                     " natqg=%d qg_rows=%d hq=%d qg_adopt=%d qg_adopt_w=%d qg_listed=%d qg_twin=%d qg_pskip=%d "
                     "qg_wait=%d qg_keep=%d qg_calls=%d qg_fail=%d",
                     C.natqg, K.qgRowsRx, (int)K.hq.size(), K.qgAdopt, K.qgAdoptW, K.qgListed, K.qgTwin, K.qgPendSkip,
                     K.qgWait, K.qgKeep, g_qgCalls, g_qgFail);
            char b22[200];
            snprintf(b22, sizeof b22, " wpn_hide=%d wpn_show=%d wpn_n=%d wpn_sweeps=%d wpn_avg_us=%.1f wpn_max_us=%.1f",
                     g_wpnWinHide, g_wpnWinShow, g_wpnWinN, g_wpnWinSweeps,
                     g_wpnWinSweeps ? g_wpnWinUs / g_wpnWinSweeps : 0.0, g_wpnWinUsMax);
            char b23[280];
            snprintf(b23, sizeof b23,
                     " rm_set=%d rm_rest=%d rm_kick=%d rm_copy=%d no_adopt=%zu cb_unhide=%d lk_extra=%d "
                     "pend_avg_ms=%.0f pend_max_ms=%.0f pend_n=%d dup_stale=%d",
                     K.rmModeSet, K.rmModeRest, K.rmEscKick, K.rmEscCopy, K.noAdoptUid.size(), K.combatEarlyUnhide,
                     K.lookBudgetExtra, K.pendFastN ? K.pendFastSum / K.pendFastN : -1.0, K.pendFastMax, K.pendFastN,
                     K.dupStaleHidSup);
            char b24[200];
            snprintf(b24, sizeof b24, " natfloor=%d fl_ok=%d fl_miss=%d fl_rej=%d fl_max_dz=%.0f pk_sp=%d", C.natfloor,
                     K.flOk, K.flMiss, K.flRej, K.flMaxDz, K.pkSpW);
            char b25[220];
            snprintf(b25, sizeof b25,
                     " nabil=%d ab_rx=%d ab_apply=%d ab_skip=%d ab_gate=%d ab_dup=%d ab_fx=%d ab_fxfail=%d "
                     "ab_miss=%d ab_dmg_skip=%d",
                     s2nat::g_abilMask, g_abRx, g_abApply, g_abSkip, g_abGate, g_abDup, g_abFx, g_abFxFail,
                     g_abRollMiss, g_abDmgSkip);
            logl(std::string(b) + hb + b2 + b3 + b4 + b5 + b6 + b7 + b8 + b9 + b10 + b11 + b12 + b13 + b15 + b14 + b16 +
                 b17 + b18 + b19 + b20 + b20c + b21 + b22 + b23 + b24 + b25);
            g_abRx = g_abApply = g_abSkip = g_abGate = g_abDup = g_abFx = g_abFxFail = 0;
            g_abRollMiss = g_abDmgSkip = 0;
            g_wpnWinHide = g_wpnWinShow = g_wpnWinSweeps = 0;
            g_wpnWinUs = g_wpnWinUsMax = 0;
            K.rmModeSet = K.rmModeRest = K.rmEscKick = K.rmEscCopy = 0;
            K.combatEarlyUnhide = K.lookBudgetExtra = K.pendFastN = K.dupStaleHidSup = 0;
            K.pendFastSum = K.pendFastMax = 0;
            K.flOk = K.flMiss = K.flRej = K.pkSpW = 0;
            K.flMaxDz = 0;
        }
        cp_uid_clear();
        for (auto dit = K.deadMask.begin(); dit != K.deadMask.end();)
            dit = (now - dit->second > C.natdead) ? K.deadMask.erase(dit) : std::next(dit);
        if (!C.natgenmk)
            g_madeEver.clear();
        for (auto &q : g_sec)
            q = SecT{};
        g_kF = g_kW = g_kFail = g_kS = 0;
        g_kUs = g_kUsMax = 0;
        g_kMaxN = 0;
        g_kTake = g_kRel = 0;
        g_kPin = g_kPinFail = g_kNoAnim = g_kEqNoAnim = g_mEqHold = 0;
        g_rmN = g_rmHit = 0;
        InterlockedExchange(&g_nwSkip, 0);
        InterlockedExchange(&g_nwPass, 0);
        InterlockedExchange(&g_nwMaxN, 0);
        g_gtMut = g_gtHost = g_gtSame = g_gtCls = g_gtOld = g_gtLock = 0;
        std::fill(std::begin(g_gtN), std::end(g_gtN), 0);
        g_mbN = g_mbPlay = g_mbFail = g_mbMiss = g_mbDyn = g_mbStop = g_mbGate = g_mbWait = g_mbRoot = g_mbRootOff = 0;
        g_ivPub[0] = g_ivPub[1] = g_ivNoComp = 0;
        g_clSnap = g_clRe = g_clExc = g_clRx = g_clMaxErr = 0;
        InterlockedExchange(&g_imHit, 0);
        InterlockedExchange(&g_imForced, 0);
        InterlockedExchange(&g_imWr, 0);
        InterlockedExchange(&g_imDead, 0);
        InterlockedExchange(&g_imExc, 0);
        InterlockedExchange(&g_stForced, 0);
        InterlockedExchange(&g_stSame, 0);
        InterlockedExchange(&g_thKeep, 0);
        InterlockedExchange(&g_thNat, 0);
        g_hoSkip = g_ssW = g_ssClr = 0;
        g_wpSet = g_wpFail = g_wpNoCls = 0;
        g_faceInit = g_faceRetire = g_faceSkip = g_animLost = 0;
        g_covW = g_covClr = g_covBad = 0;
        if (g_cvHits)
            InterlockedExchange(g_cvHits, 0);
        g_covMode = g_covModeFail = g_covHold = g_mSync = 0;
        g_msRate = g_msNext = g_msMis = g_msFail = 0;
        g_mxWait = g_mxEnd = g_mxOther = g_mxShort = g_mRefresh = g_msKeep = g_msWrap = g_msClamp = 0;
        g_genRe = g_genOk = g_genFail = g_genHook = g_genDrop = g_genMre = g_msLoop = 0;
        g_genMsMax = 0;
        InterlockedExchange(&g_ivCalls, 0);
        InterlockedExchange(&g_ivGuard, 0);
        g_bRx = g_bNew = g_bLost = g_bNoEnt = g_bFire = g_bNoCopy = g_bNoComp = g_bStale = g_bExc = g_bOffT = 0;
        InterlockedExchange(&g_bProj, 0);
        InterlockedExchange(&g_bImp, 0);
        InterlockedExchange(&g_bBlk, 0);
        InterlockedExchange(&g_bPt, 0);
        g_bAgeSum = g_bAgeMax = g_bUs = g_bUsMax = 0;
        g_bFr = 0;
        bown_prune();
        InterlockedExchange(&g_mpNull, 0);
        g_mpCopy = g_mpFree = g_maCopy = g_maSkip = 0;
        g_asN = g_asDone = g_asTo = g_asFail = g_asSync = g_asWaitN = 0;
        g_asWait = g_asWaitMax = 0;
        g_lookFaceMiss = 0;
        g_fFast = g_fFound = g_fSlow = 0;
        g_fSlowMs = g_fSlowMax = 0;
        g_viaP = g_pollSkip = g_pollRead = g_pollBad = 0;
        g_pollMs = 0;
        std::fill(std::begin(K.dAgeH), std::end(K.dAgeH), 0);
        K.dAgeN = K.mAsyncWait = K.viaBr = K.viaT = 0;
        K.dAgeSum = K.dAgeMax = 0;
        K.mutLook = 0;
        g_secSet = g_secDif = g_secFail = g_cpdSet = g_cpdDif = g_cpdFail = g_genMiss = g_genMk = g_genMkMade =
            g_genMkFail = g_genRemk = g_midSet = g_midDif = g_midFail = g_midHost = 0;
        K.lookWait = K.lookLoads = 0;
        K.gbUp = K.gbDn = K.faceSkip = K.lookDefer = K.mLoadDefer = K.mGateKeep = K.idxN = K.mwsN = K.mwsRw = 0;
        K.mwsPrev = 0;
        g_assetReload = 0;
        std::fill(std::begin(K.rgN), std::end(K.rgN), 0);
        std::fill(std::begin(K.rgS), std::end(K.rgS), 0.0);
        std::fill(std::begin(K.rgV), std::end(K.rgV), 0.0);
        K.frcW = K.frcKept = K.frcLost = K.thrKept = K.thrLost = K.thrNoS = K.frcN = K.atkShoot = K.atkN = K.cInC =
            K.cliN = 0;
        K.frcUs = K.cliMs = K.cliMax = 0;
        K.keptFull = K.keptSoft = K.keptTalk = K.keptRel = 0;
        K.keptProto = K.noSid = K.nuRx = 0;
        K.swapW = K.dupW = K.pkDeadW = K.pkRefW = K.pkWaitW = 0;
        K.qgAdoptW = 0;
        K.snapDefer = K.snapNow = K.mGate = K.mGateStop = K.aiOn = K.thrN = K.thrOn = K.relaxN = K.cLook = K.nudgeCap =
            0;
        g_lookMade = g_lookFaceMade = g_lookMakeFail = 0;
        K.cN = K.cIn = K.cW = K.cEq = K.cLs = K.eqSet = K.eqFail = K.shOff = K.lsSet = K.lsFail = K.wound = K.knock =
            K.hits = 0;
        K.mPlay = K.mFail = K.mMiss = K.mDyn = K.mStop = K.faceN = K.faceFix = K.spdSet = K.holds = K.nudgeS = 0;
        K.faceSum = 0;
        std::fill(std::begin(K.ageH), std::end(K.ageH), 0);
        std::fill(std::begin(K.latH), std::end(K.latH), 0);
        K.ageN = K.latN = K.latCap = K.ratN = K.nudges = K.vendPause = K.fixedWait = K.corpseCap = 0;
        K.ageSum = K.ageMax = K.latSum = K.latMax = K.ratSum = 0;
        for (auto &h : g_lgCli)
            h.clear();
        g_lgWorst.clear();
        for (auto &ga : g_lgG)
            ga = GaitAgg{};
        for (int i = 0; i < 4; ++i)
            g_lgMmN[i] = g_lgMmFz[i] = g_lgMmNone[i] = 0;
        g_lgLowMmFz = 0;
        g_lgLow = g_lgLowGait = g_lgLowCmc = g_lgLowMont = g_lgLowMode = g_lgMbN = g_lgMbSame = g_lgOkGait = 0;
        g_lgHum = g_lgHumHost = g_lgHumDiff = 0;
        g_lgNoSock = 0;
        g_lgUs = g_lgUsMax = 0;
        g_lgCalls = 0;
        g_lsNull = g_lsPool = g_lsKill = g_lsGive = g_lsFarSkip = 0;
        if (C.natlog && !g_spawnToWin.empty())
        {
            std::vector<std::pair<int32_t, int>> toRank(g_spawnToWin.begin(), g_spawnToWin.end());
            const size_t toKeep = std::min<size_t>(toRank.size(), 5);
            std::partial_sort(toRank.begin(), toRank.begin() + toKeep, toRank.end(),
                              [](const auto &ta, const auto &tb) {
                                  return ta.second != tb.second ? ta.second > tb.second : ta.first < tb.first;
                              });
            std::string toWho;
            for (size_t ti = 0; ti < toKeep; ++ti)
            {
                auto sr = g_spawnRetry.find(toRank[ti].first);
                if (!toWho.empty())
                    toWho += ",";
                toWho += std::to_string(toRank[ti].first) + ":" + std::to_string(toRank[ti].second) + ":" +
                         std::to_string(sr != g_spawnRetry.end() ? sr->second.tries : 0) +
                         (sr != g_spawnRetry.end() && sr->second.parked ? "p" : "");
            }
            logl("npc.spawn_to_uid uids=" + std::to_string(toRank.size()) + " top=" + toWho);
        }
        g_spawnToWin.clear();
        g_pdNear = g_pdCls = g_pdHp = g_pdDead = g_pdWorld = g_pdTo = 0;
        g_eqNoFx = 0;
        g_luCall = g_luCp = g_luWr = g_luFail = g_luBad = g_luIdle = g_luMove = g_luKeep = g_luPrmOk = g_luPrmBad =
            g_luStrafe = g_luStockMode = 0;
        g_gsCp = g_gsOv = g_gsIdle = g_gsMv = 0;
        for (auto &w : g_gsWhy)
            w = 0;
        std::fill(std::begin(g_koWhy), std::end(g_koWhy), 0);
        g_koKeep = g_lgOff = g_eqNow = g_mEqSkip = g_mLostCalm = g_turnOrd = g_turnFail = g_yawHold = 0;
        if (K.staleDead || K.hideSweep || K.hideSweepMiss || K.unhideSweep)
            logl("npc.hide_stats stale_dead=" + std::to_string(K.staleDead) + " hidden=" + std::to_string(K.hideSweep) +
                 " no_actor=" + std::to_string(K.hideSweepMiss) + " unhidden=" + std::to_string(K.unhideSweep));
        K.at = now;
        K.orders = K.tele = K.takes = K.adopt = K.spawns = K.copySpawn = K.spawnFail = K.kills = K.removed = K.errs =
            K.errN = K.ordFail = K.looksApplied = K.noLook = 0;
        K.staleDead = K.hideSweep = K.hideSweepMiss = K.unhideSweep = 0;
        K.errSum = K.errMax = 0;
        K.drift.reset();
        K.lastErr.clear();
        std::fill(std::begin(K.hMov), std::end(K.hMov), 0);
        std::fill(std::begin(K.hStill), std::end(K.hStill), 0);
        std::fill(std::begin(K.gaitN), std::end(K.gaitN), 0);
        K.mvSum = K.stSum = 0;
        K.mvN = K.stN = K.keepOrd = 0;
    }
    return true;
}

struct PollSt
{
    bool init = false;
    std::wstring path;
    FILETIME ft{};
    double lastRun = -100, argAt = -100;
    uint64_t meA = 0, pupA = 0, tgtA = 0;
    int busy = 0, mode = 0;
} g_poll;
bool g_feedOn = false, g_feedNew = false;
std::string g_feedText;
auto poll_path() -> void
{
    g_poll.init = true;
    g_poll.path = x0::bridge_file(L"in.json");
    logl("npc.poll_path path=" + lf_q(w2u(g_poll.path)));
}
auto poll_in() -> void
{
    double now = now_s();
    if (g_poll.mode != 1 || now - g_poll.argAt > 0.5)
        return;
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    auto t0 = Clock::now();
    std::string t;
    if (g_feedOn)
    {
        if (!g_feedNew)
            return;
        g_feedNew = false;
        t.swap(g_feedText);
        fa.ftLastWriteTime = g_poll.ft;
    }
    else
    {
        if (!g_poll.init)
            poll_path();
        if (!GetFileAttributesExW(g_poll.path.c_str(), GetFileExInfoStandard, &fa))
            return;
        if (CompareFileTime(&fa.ftLastWriteTime, &g_poll.ft) == 0)
            return;
        t0 = Clock::now();
        HANDLE h =
            CreateFileW(g_poll.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE)
        {
            ++g_pollBad;
            return;
        }
        DWORD sz = GetFileSize(h, nullptr), got = 0;
        if (sz != INVALID_FILE_SIZE && sz > 0 && sz < (16u << 20))
        {
            t.resize(sz);
            if (!ReadFile(h, t.data(), sz, &got, nullptr))
                got = 0;
            t.resize(got);
        }
        CloseHandle(h);
    }
    size_t endH = std::min(t.find("\"apps\""), t.find("\"npcs\""));
    size_t k = t.find("\"x1\"");
    if (k == std::string::npos || k > endH)
    {
        ++g_pollBad;
        return;
    }
    size_t q = t.find('"', t.find(':', k + 4));
    size_t q2 = q == std::string::npos ? q : t.find('"', q + 1);
    if (q2 == std::string::npos)
    {
        ++g_pollBad;
        return;
    }
    g_poll.ft = fa.ftLastWriteTime;
    ++g_pollRead;
    std::string_view x1(t.data() + q + 1, q2 - q - 1);
    auto part = [&](std::string_view tag) -> std::string_view {
        size_t i = x1.find(tag);
        if (i == std::string_view::npos)
            return {};
        i += tag.size();
        size_t j = x1.find('#', i);
        return x1.substr(i, j == std::string_view::npos ? std::string_view::npos : j - i);
    };
    g_pollMs += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (client_run(1, part("#NN:"), part("#NL:"), g_poll.meA, g_poll.pupA, g_poll.tgtA, g_poll.busy, 2))
        g_poll.lastRun = now;
    try
    {
        dmg_client(part("#ND:"), now_s());
    }
    catch (...)
    {
        ++g_dcExc;
    }
}
struct PushoutIn
{
    double meX, meY, meZ, meHh, meRad;
    double npcX, npcY, npcZ, npcHh, npcRad, npcYawDeg;
    double dt;
};
struct PushoutOut
{
    bool overlap = false;
    double dx = 0.0, dy = 0.0;
};
auto compute_player_pushout(const PushoutIn &in) -> PushoutOut
{
    PushoutOut out;
    if (std::fabs(in.meZ - in.npcZ) >= (in.meHh + in.npcHh))
        return out;
    const double minDist = std::clamp(in.meRad + in.npcRad, 48.0, 120.0);
    const double rx = in.meX - in.npcX;
    const double ry = in.meY - in.npcY;
    const double dist = std::hypot(rx, ry);
    if (dist >= minDist)
        return out;
    double ux = 1.0, uy = 0.0;
    if (dist >= 1e-3)
    {
        ux = rx / dist;
        uy = ry / dist;
    }
    else
    {
        constexpr double kDeg2Rad = 3.14159265358979323846 / 180.0;
        const double rad = in.npcYawDeg * kDeg2Rad;
        ux = std::cos(rad);
        uy = std::sin(rad);
    }
    const double pen = minDist - dist;
    const double maxStep = std::clamp(550.0 * in.dt, 2.0, 18.0);
    const double step = std::min(pen * 0.65, maxStep);
    if (step < 0.25)
        return out;
    out.overlap = true;
    out.dx = ux * step;
    out.dy = uy * step;
    return out;
}
auto kin_frame() -> void
{
    double now = now_s();
    double dt = g_kLast < 0 ? 0.016 : std::clamp(now - g_kLast, 0.0005, 0.1);
    g_kLast = now;
    bool run = C.natkin && g_poll.mode == 1 && now - g_poll.argAt <= 0.5;
    if (!run)
    {
        if (g_kAny)
        {
            for (auto &[k, e] : K.E)
                kin_release(e);
            g_kAny = false;
        }
        return;
    }
    auto t0 = Clock::now();
    int n = 0;
    static FastProp fpMesh, fpAnimInst, fpCmc, fpReqVel, fpHasReq, fpMaxSpd;
    static FastFn ffSetLocRot, ffSetLocMe;
    UObject *me = g_poll.meA ? K.me.get(g_poll.meA) : nullptr;
    double mx = 0, my = 0, mz = 0;
    const bool hasMe = me && alive_of(me) && loc_of(me, mx, my, mz);
    double meHh = 88.0, meRad = 38.0;
    bool meDimsLoaded = false;
    double pushX = 0.0, pushY = 0.0;
    for (auto &[k, e] : K.E)
    {
        UObject *a = e.st == LIVE ? e.body.get() : nullptr;
        const double kinMaxAge = K.nnPartial ? s2r::bin::tier_kin_timeout(e.h.tier) : 1.5;
        if (!a || !(e.h.fl & 1) || e.how == CopyHow::kAdoptSoft || e.vend || now - e.h.recv > kinMaxAge || e.kn <= 0 ||
            (e.h.cb & (16 | 32)) != 0 || e.knockActive || now < e.knockUpUntil)
        {
            kin_release(e);
            continue;
        }
        if (K.talkTo == a)
            continue;
        UObject *animI = nullptr;
        {
            UObject *mesh = fpMesh.obj(a, STR("Mesh"));
            animI = mesh ? fpAnimInst.obj(mesh, STR("AnimScriptInstance")) : nullptr;
            if (!animI)
            {
                ++g_kNoAnim;
                kin_release(e);
                continue;
            }
        }
        const bool mut = e.h.mut();
        s2n_cli::KinCfg kc;
        kc.mut = mut;
        kc.natkind = C.natkind;
        kc.natkinext = C.natkinext;
        kc.natkinsnap = C.natkinsnap;
        kc.natking = C.natking;
        if (mut)
        {
            const Ent::KSmp &last = e.ks[e.kn - 1];
            kc.hostSp = std::hypot(last.vx, last.vy);
            const int ci = cls_of(a);
            const double clsSprint = (ci >= 0 && ci < (int)g_cls.size()) ? g_cls[ci].spd.sprint : 0.0;
            kc.sprint = clsSprint > 0.0 ? clsSprint : C.natsprint;
        }
        const s2n_cli::KinLimits kl0 = s2n_cli::kin_limits(kc, 0.0);
        s2n_cli::KinTarget kt;
        if (!s2n_cli::kin_target(e.ks, e.kn, now - kl0.delayMs / 1000.0, mut, kl0.extMs, kt))
            continue;
        double tz = kt.z;
        const double tyaw = kt.yaw, tvx = kt.vx, tvy = kt.vy, tvz = kt.vz;
        e.kvx = tvx;
        e.kvy = tvy;
        e.kvz = tvz;
        // A copy known to hover is probed at the spot it stands on before its first write after a restart
        // (spawn, or the stand-up hold ending), or its height would rise toward the host's reference for the
        // half second until the periodic probe.
        const bool firstFrame = !e.kOn || e.kAt < 0;
        if (!e.kOn)
        {
            e.kOn = true;
            e.kAt = -1;
            e.kmt = -1;
            e.kHasLast = false;
            ++g_kTake;
            g_kAny = true;
            mark_cp_nw_dirty();
            if (C.natkinstop)
                if (UObject *ctl = obj_at(a, STR("Controller")))
                {
                    Call c(ctl, STR("StopMovement"));
                    c.run();
                }
        }
        bool hasActual = false;
        double ax = 0, ay = 0, az = 0;
        if (e.kAt < 0)
        {
            double x, y, z;
            if (!loc_of(a, x, y, z))
                continue;
            hasActual = true;
            ax = x;
            ay = y;
            az = z;
            e.kx = x;
            e.ky = y;
            e.kz = z;
            e.kyaw = yaw_of(a);
            e.kHasLast = false;
        }
        else if (C.natrmoff)
        {
            double px, py, pz;
            double pdist = 0;
            if (loc_of(a, px, py, pz))
            {
                hasActual = true;
                ax = px;
                ay = py;
                az = pz;
                pdist = std::hypot(px - e.kx, py - e.ky);
                if (pdist > C.natrmpin)
                {
                    ++g_rmHit;
                    ++e.pinHit;
                    rm_off(e, a, now, true);
                    if (pdist > 200.0)
                    {
                        int w = 0;
                        for (int i = 0; i < e.pinWinN; ++i)
                            if (now - e.pinWin[i] <= 5.0)
                                e.pinWin[w++] = e.pinWin[i];
                        if (w < 4)
                            e.pinWin[w++] = now;
                        else
                        {
                            e.pinWin[0] = e.pinWin[1];
                            e.pinWin[1] = e.pinWin[2];
                            e.pinWin[2] = e.pinWin[3];
                            e.pinWin[3] = now;
                            w = 4;
                        }
                        e.pinWinN = w;
                        if (e.pinWinN >= 3)
                            e.rmEscalate = true;
                    }
                    if (g_rmLog < 40 && (e.pinHit == 1 || e.pinHit % 120 == 0))
                    {
                        ++g_rmLog;
                        char pb[320];
                        snprintf(pb, sizeof pb,
                                 "npc.rm_snap uid=%d nm=%s how=%s wrote=%.0f,%.0f read=%.0f,%.0f dist_cm=%.0f hits=%d",
                                 e.h.uid, e.h.nm.c_str(), copy_how_name(e.how), e.kx, e.ky, px, py, pdist, e.pinHit);
                        logl(pb);
                    }
                }
            }
        }
        if (!mut && firstFrame && C.natfloor && me && std::fabs(tvz) < 20.0 && hover_grounded(e))
            probe_floor(e, me, a, e.kx, e.ky, now);
        if (!mut && C.natfloor && e.hasFloor && now - e.floorAt < 2.0 && std::fabs(tvz) < 20.0 &&
            std::hypot(e.kx - e.floorX, e.ky - e.floorY) <= 25.0 &&
            (s2nat::floor_snap_ok(e.floorZ, tz) || hover_grounded(e)))
            tz = e.floorZ;
        tz += e.hh;
        const double gainZ = mut ? 20.0 : 12.0;
        const double snapZ = mut ? 100.0 : 150.0;
        {
            const s2n_cli::KinXY st = s2n_cli::kin_step_xy(e.kx, e.ky, kt, dt, kc);
            e.kx = st.x;
            e.ky = st.y;
            if (st.snapped)
                ++g_kS;
        }
        if (mut)
            e.kz += tvz * dt;
        e.kz += (tz - e.kz) * (1 - std::exp(-dt * gainZ));
        if (std::fabs(tz - e.kz) > snapZ)
            e.kz = tz;
        bool yhold = false;
        double sp = std::hypot(tvx, tvy);
        bool ycalm =
            C.natturn && sp <= C.natstill && !e.h.mut() && !(C.natcb && e.h.ext && ((e.h.cb & 1) || (e.h.fl & 16)));
        bool ystart = (e.turnOk && std::fabs(std::remainder(e.h.yaw - e.kyaw, 360.0)) > 30) || now - e.turnAt < 1.8;
        if (ycalm && (ystart || (e.yawHoldAt >= 0 && e.turnOk && std::fabs(std::remainder(tyaw - e.kyaw, 360.0)) > 5)))
        {
            if (e.yawHoldAt < 0)
            {
                e.yawHoldAt = now;
                ++g_yawHold;
            }
            yhold = now - std::max(e.turnAt, e.yawHoldAt) < 1.8;
        }
        else
            e.yawHoldAt = -1;
        if (yhold)
            e.kyaw = yaw_of(a);
        else
            e.kyaw += std::remainder(tyaw - e.kyaw, 360.0) * (1 - std::exp(-dt * 12));
        e.kAt = now;
        {
            bool skipWrite = false;
            if (e.kHasLast && std::fabs(e.kx - e.kLastX) < 0.05 && std::fabs(e.ky - e.kLastY) < 0.05 &&
                std::fabs(e.kz - e.kLastZ) < 0.05 && std::fabs(std::remainder(e.kyaw - e.kLastYaw, 360.0)) < 0.05)
            {
                if (!hasActual)
                    hasActual = loc_of(a, ax, ay, az);
                if (hasActual && std::fabs(ax - e.kx) < 0.5 && std::fabs(ay - e.ky) < 0.5 && std::fabs(az - e.kz) < 0.5)
                    skipWrite = true;
            }
            if (!skipWrite)
            {
                if (ffSetLocRot.call_set_loc_rot(a, e.kx, e.ky, e.kz, e.kyaw, false, false))
                {
                    ++g_kW;
                    e.kHasLast = true;
                    e.kLastX = e.kx;
                    e.kLastY = e.ky;
                    e.kLastZ = e.kz;
                    e.kLastYaw = e.kyaw;
                }
                else
                    ++g_kFail;
            }
        }
        if (C.natkinreq && sp > 20)
            if (UObject *cmc = fpCmc.obj(a, STR("CharacterMovement")))
            {
                auto *b = reinterpret_cast<uint8_t *>(cmc);
                int orv = fpReqVel.off(cmc, STR("RequestedVelocity")),
                    ob = fpHasReq.off(cmc, STR("bHasRequestedVelocity")), om = fpMaxSpd.off(cmc, STR("MaxWalkSpeed"));
                if (orv >= 0 && ob >= 0)
                {
                    wr_v3_seh(b + orv, tvx, tvy, tvz);
                    int v = rd_u8_seh(b + ob);
                    if (v >= 0)
                        wr_u8_seh(b + ob, (v | 1) & ~2);
                    if (om >= 0 && C.natkinmws > 0)
                    {
                        if (e.kmws0 < 0)
                            e.kmws0 = rd_f_seh(b + om);
                        wr_f_seh(b + om, (float)std::max(120.0, sp * C.natkinmws));
                    }
                }
            }
        if (e.kmt < 0)
        {
            e.kmx = e.kx;
            e.kmy = e.ky;
            e.kmt = now;
        }
        else if (now - e.kmt >= 0.2)
        {
            e.kcsp = std::hypot(e.kx - e.kmx, e.ky - e.kmy) / (now - e.kmt);
            e.kmx = e.kx;
            e.kmy = e.ky;
            e.kmt = now;
        }
        if (hasMe && !mut && e.shown && std::fabs(mx - e.kx) < 160.0 && std::fabs(my - e.ky) < 160.0 &&
            std::fabs(mz - e.kz) < 220.0 && !prop_bool(a, STR("bHidden"), false) &&
            c_bool(a, STR("GetActorEnableCollision"), true))
        {
            if (!meDimsLoaded)
            {
                meDimsLoaded = true;
                meHh = half_height(me);
                meRad = capsule_radius(me);
            }
            PushoutOut po = compute_player_pushout(
                {mx, my, mz, meHh, meRad, e.kx, e.ky, e.kz, e.hh, capsule_radius(a), e.kyaw, dt});
            if (po.overlap)
            {
                pushX += po.dx;
                pushY += po.dy;
            }
        }
        ++n;
    }
    const double pushLen = std::hypot(pushX, pushY);
    if (hasMe && pushLen >= 0.25)
    {
        const double maxStep = std::clamp(550.0 * dt, 2.0, 18.0);
        if (pushLen > maxStep)
        {
            pushX *= (maxStep / pushLen);
            pushY *= (maxStep / pushLen);
        }
        if (ffSetLocMe.call_set_loc(me, mx + pushX, my + pushY, mz, true, false))
            ++g_kPush;
    }
    g_kMaxN = std::max(g_kMaxN, n);
    if (n > 0)
    {
        double us = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
        ++g_kF;
        g_kUs += us;
        g_kUsMax = std::max(g_kUsMax, us);
    }
}
auto cp_refresh() -> void
{
    if (!g_ddDet && !g_gsDet && !g_luDet && !g_tbDet && !g_wpDet && !g_sp2Det)
        return;
    if (g_luDet)
        lu_tags();
    const uint64_t tickNow = GetTickCount64();
    const uint64_t period = g_kAny ? 50ULL : 200ULL;
    if (g_cpDirty || tickNow - g_cpBuiltAt >= period)
    {
        g_cpDirty = false;
        uint32_t next = (g_cpCur.load(std::memory_order_relaxed) + 1u) & (kDetRing - 1u);
        CpSnap &dst = g_cpRing[next];
        const int cap = std::clamp(C.natcpcap, 64, kCpCap);
        int32_t n = 0;
        bool trunc = false;
        for (auto &[k, e] : K.E)
        {
            if (e.st != LIVE)
                continue;
            if (n >= cap)
            {
                trunc = true;
                break;
            }
            UObject *a = e.body.get();
            if (!a)
                continue;
            uint32_t id = 0;
            uintptr_t p = dd_ent_seh(a, &id);
            if (!p)
                continue;
            CpRow &r = dst.rows[n];
            r.e = p;
            r.id = id;
            r.u = e.h.uid;
            r.g = e.lgait;
            r.a = reinterpret_cast<uintptr_t>(a);
            r.hc = (C.natcb && e.h.ext && ((e.h.cb & 1) || (e.h.fl & 16))) ? 1 : 0;
            r.xh = r.xm = r.cmc = 0;
            if (e.kOn)
            {
                uintptr_t u = reinterpret_cast<uintptr_t>(rd_p_seh(reinterpret_cast<uint8_t *>(a) + 0xac8)),
                          u2 = reinterpret_cast<uintptr_t>(rd_p_seh(reinterpret_cast<uint8_t *>(a) + 0xad0));
                r.xh = u ? u + 0x620 : 0;
                r.xm = u2 ? u2 + 0x450 : 0;
                r.cmc = reinterpret_cast<uintptr_t>(rd_p_seh(reinterpret_cast<uint8_t *>(a) + 0x338));
                r.vx = (float)e.kvx;
                r.vy = (float)e.kvy;
                r.vz = (float)e.kvz;
                r.sp = (int32_t)std::lround(std::hypot(e.kvx, e.kvy));
            }
            else
            {
                r.vx = (float)e.h.vx;
                r.vy = (float)e.h.vy;
                r.vz = 0.f;
                r.sp = (int32_t)std::lround(std::hypot(e.h.vx, e.h.vy));
            }
            r.hpMax = e.hpMax > 0.f ? e.hpMax : 60.f;
            ++n;
        }
        if (trunc)
            g_profCpTrunc.fetch_add(1, std::memory_order_relaxed);
        std::sort(dst.rows, dst.rows + n, [](const CpRow &a, const CpRow &b) { return a.e < b.e; });
        int32_t tbN = 0;
        for (int32_t i = 0; i < n; ++i)
        {
            if (dst.rows[i].xh && tbN < kCpCap * 2)
                dst.tb[tbN++] = {dst.rows[i].xh, (uint16_t)i};
            if (dst.rows[i].xm && tbN < kCpCap * 2)
                dst.tb[tbN++] = {dst.rows[i].xm, (uint16_t)i};
        }
        std::sort(dst.tb, dst.tb + tbN, [](const CpPtrIdx &a, const CpPtrIdx &b) { return a.p < b.p; });
        dst.n = n;
        dst.tbN = tbN;
        dst.at = tickNow;
        g_cpBuiltAt = tickNow;
        g_cpCur.store(next, std::memory_order_release);
        if (n > g_cpMaxN)
            g_cpMaxN = n;
        if (nola::diag::enabled())
        {
            double now = now_s();
            if (now - g_profAt >= 10.0)
            {
                g_profAt = now;
                uint64_t cl = g_profCpLook.exchange(0, std::memory_order_relaxed);
                uint64_t ch = g_profCpHit.exchange(0, std::memory_order_relaxed);
                uint64_t nl = g_profNwLook.exchange(0, std::memory_order_relaxed);
                uint64_t nh = g_profNwHit.exchange(0, std::memory_order_relaxed);
                uint64_t tr = g_profCpTrunc.exchange(0, std::memory_order_relaxed);
                size_t dynN = g_cls.size() > g_clsBaseN ? g_cls.size() - g_clsBaseN : 0;
                nola::diag::note("PROF|natcp", std::to_string(n) + "/" + std::to_string(cap), now, [&] {
                    char b[256];
                    std::snprintf(b, sizeof b,
                                  "npc.cp_prof n=%d cap=%d max=%ld trunc=%llu cp_hit=%llu cp_look=%llu nw_hit=%llu "
                                  "nw_look=%llu dyn_cls=%zu",
                                  n, cap, (long)g_cpMaxN, (unsigned long long)tr, (unsigned long long)ch,
                                  (unsigned long long)cl, (unsigned long long)nh, (unsigned long long)nl, dynN);
                    return std::string(b);
                });
            }
        }
    }
    cp_log_flush();
}
auto nw_refresh() -> void
{
    if (!g_nwDet)
        return;
    const uint64_t tickNow = GetTickCount64();
    if (!g_nwDirty && tickNow - g_nwBuiltAt < 200)
        return;
    g_nwDirty = false;
    uint32_t next = (g_nwCur.load(std::memory_order_relaxed) + 1u) & (kDetRing - 1u);
    NwSnap &dst = g_nwRing[next];
    const int cap = std::clamp(C.natcpcap, 64, kCpCap);
    int32_t n = 0;
    for (auto &[k, e] : K.E)
    {
        if (n >= cap)
            break;
        if (e.st != LIVE || !e.kOn || e.vend || e.how == CopyHow::kAdoptSoft)
            continue;
        UObject *a = e.body.get();
        if (!a)
            continue;
        uintptr_t c = reinterpret_cast<uintptr_t>(rd_p_seh(reinterpret_cast<uint8_t *>(a) + 0x338));
        if (c)
            dst.cmc[n++] = c;
    }
    std::sort(dst.cmc, dst.cmc + n);
    dst.n = n;
    dst.at = tickNow;
    g_nwBuiltAt = tickNow;
    g_nwCur.store(next, std::memory_order_release);
    if (n > g_nwMaxN)
        g_nwMaxN = n;
}
static constexpr int kTcbN = 9;
static const char *kTcbNames[kTcbN] = {"ag", "cp", "dmg", "ds", "in", "bul", "kin", "nw", "poll"};
struct TcbStat
{
    int64_t n = 0, dn = 0, exc = 0;
    double ms = 0, mx = 0, dms = 0, dmx = 0;
    int over = 0, dover = 0;
};
TcbStat g_tcbStat[kTcbN]{};
double g_tcbLastMs = 0, g_tcbLastTopMs = 0;
int g_tcbLastTopIdx = -1;

auto tick_cb() -> void
{
    X0_ASSERT_GAME_THREAD();
    g_gtid = GetCurrentThreadId();
    auto f0 = Clock::now();
    double topMs = 0;
    int topIdx = -1;
    auto run = [&](int idx, auto &&fn) {
        auto c0 = Clock::now();
        fn();
        double ms = std::chrono::duration<double, std::milli>(Clock::now() - c0).count();
        auto &s = g_tcbStat[idx];
        ++s.n;
        ++s.dn;
        s.ms += ms;
        s.dms += ms;
        if (ms > s.mx)
            s.mx = ms;
        if (ms > s.dmx)
            s.dmx = ms;
        if (ms > 8.0)
        {
            ++s.over;
            ++s.dover;
        }
        if (ms > topMs)
        {
            topMs = ms;
            topIdx = idx;
        }
    };
    run(0, [] {
        try
        {
            ag_tick();
        }
        catch (...)
        {
            ++g_tcbStat[0].exc;
        }
    });
    run(1, [] {
        try
        {
            cp_refresh();
        }
        catch (...)
        {
            ++g_tcbStat[1].exc;
            cp_publish_empty();
        }
    });
    run(2, [] {
        try
        {
            dmg_tick();
        }
        catch (...)
        {
            ++g_tcbStat[2].exc;
        }
    });
    run(3, [] {
        try
        {
            ds_tick();
        }
        catch (...)
        {
            ++g_tcbStat[3].exc;
        }
    });
    run(4, [] {
        try
        {
            in_tick();
        }
        catch (...)
        {
            ++g_tcbStat[4].exc;
        }
    });
    run(5, [] {
        try
        {
            bullet_frame();
        }
        catch (...)
        {
            ++g_tcbStat[5].exc;
            ++g_bExc;
        }
    });
    run(6, [] {
        try
        {
            kin_frame();
        }
        catch (const std::exception &ex)
        {
            ++g_tcbStat[6].exc;
            ++K.errs;
            K.lastErr = std::string("natkin: ") + ex.what();
        }
        catch (...)
        {
            ++g_tcbStat[6].exc;
            ++K.errs;
            K.lastErr = "natkin";
        }
    });
    run(7, [] {
        try
        {
            nw_refresh();
        }
        catch (...)
        {
            ++g_tcbStat[7].exc;
            nw_publish_empty();
        }
    });
    if (C.natpoll)
        run(8, [] {
            try
            {
                poll_in();
            }
            catch (const std::exception &ex)
            {
                ++g_tcbStat[8].exc;
                ++K.errs;
                K.lastErr = std::string("natpoll: ") + ex.what();
            }
            catch (...)
            {
                ++g_tcbStat[8].exc;
                ++K.errs;
                K.lastErr = "natpoll";
            }
        });
    g_tcbLastMs = std::chrono::duration<double, std::milli>(Clock::now() - f0).count();
    g_tcbLastTopMs = topMs;
    g_tcbLastTopIdx = topIdx;
}
auto client_api(int mode, const std::string &nn, const std::string &nl, uint64_t meA, uint64_t pupA, uint64_t tgtA,
                int busy, int via) -> bool
{
    double now = now_s();
    g_poll.mode = mode;
    g_poll.meA = meA;
    g_poll.pupA = pupA;
    g_poll.tgtA = tgtA;
    g_poll.busy = busy;
    g_poll.argAt = now;
    {
        static double wAt = 0;
        if (mode == 1 && now - wAt >= 1.0)
        {
            wAt = now;
            for (auto &[k, e] : K.E)
                if (e.shown && e.st == LIVE)
                    if (UObject *a = e.body.get())
                        anim_watch(a, "copy");
        }
    }
    if (mode == 1 && C.natpoll && now - g_poll.lastRun < 0.35)
    {
        ++g_pollSkip;
        return true;
    }
    return client_run(mode, nn, nl, meA, pupA, tgtA, busy, via);
}

auto suffix_of(const std::string &s) -> std::string
{
    size_t u = s.rfind('_');
    return u == std::string::npos ? s : s.substr(u + 1);
}
auto shown_by_nm(const std::string &sx, bool deadOnly) -> Ent *
{
    if (sx.empty() || sx == "0")
        return nullptr;
    for (auto &[k, e] : K.E)
        if (e.h.nm == sx && e.shown && (e.st == LIVE || e.st == DEAD) && (!deadOnly || e.st == DEAD) && !e.h.phantom())
            return &e;
    return nullptr;
}

auto own_api(uint64_t a) -> bool
{
    return a != 0 && K.own.count(static_cast<uintptr_t>(a)) > 0;
}
auto own_non_vendor_spawn_api(uint64_t a) -> bool
{
    if (!a || K.own.count(static_cast<uintptr_t>(a)) == 0)
        return false;
    auto *p = reinterpret_cast<UObject *>(static_cast<uintptr_t>(a));
    for (const auto &[k, e] : K.E)
    {
        if (e.body.raw == p)
            return e.how == CopyHow::kSpawned && !e.vend;
    }
    return false;
}
auto is_vend_addr_api(uint64_t a) -> bool
{
    if (!a)
        return false;
    auto *p = reinterpret_cast<UObject *>(static_cast<uintptr_t>(a));
    if (K.vend.count(p) > 0 || H.vend.count(p) > 0)
        return true;
    auto hi = H.sel.find(p);
    if (hi != H.sel.end() && hi->second.vend)
        return true;
    for (const auto &[k, e] : K.E)
    {
        // body.get() rejects a recycled slot that now holds another actor.
        if (e.body.raw == p && e.body.get() == p && (e.vend || (e.h.fl & 512) != 0))
            return true;
    }
    return false;
}
auto vend_released_api(uint64_t a) -> bool
{
    if (!a)
        return false;
    auto *p = reinterpret_cast<UObject *>(static_cast<uintptr_t>(a));
    for (const auto &[k, e] : K.E)
    {
        if (e.body.raw == p && e.body.get() == p)
            return e.vl.released;
    }
    return false;
}
auto dead_api(const std::string &s) -> bool
{
    Ent *e = shown_by_nm(suffix_of(s), true);
    return e != nullptr && !swapped_src(e->body.raw);
}
auto actor_api(const std::string &s, UObject *&w, UObject *&m) -> UObject *
{
    Ent *e = shown_by_nm(suffix_of(s), false);
    UObject *a = e ? e->body.get() : nullptr;
    w = m = nullptr;
    if (!a)
        return nullptr;
    w = c_obj(a, STR("GetWeaponInHandsMeshComponent"));
    m = prop_obj(a, STR("Mesh"));
    return a;
}
auto listed_uid(int32_t uid) -> bool
{
    if (!uid)
        return false;
    double now = now_s();
    auto it = K.E.find(uid);
    if (it != K.E.end() && it->second.st != KEPT &&
        (!cli_lost(it->second.h, now) || it->second.st == LIVE || it->second.st == DEAD))
        return true;
    if (H.byUid.count(uid))
        return true;
    return false;
}
auto md_find_api(int32_t uid) -> UObject *
{
    if (!uid)
        return nullptr;
    auto hi = H.byUid.find(uid);
    if (hi != H.byUid.end())
    {
        auto si = H.sel.find(hi->second);
        if (si != H.sel.end())
        {
            UObject *o = si->second.r.get();
            if (o && guid_of(o) == uid)
                return o;
        }
    }
    std::vector<UObject *> all;
    cls_all(all);
    UObject *deadHit = nullptr;
    for (UObject *o : all)
        if (o && guid_of(o) == uid)
        {
            if (alive_of(o))
                return o;
            if (!deadHit)
                deadHit = o;
        }
    return deadHit;
}
auto listed_addr_api(uint64_t a) -> bool
{
    auto p = static_cast<uintptr_t>(a);
    bool r = false;
    if (p)
    {
        if (K.own.count(p))
            r = true;
        else
        {
            auto it = K.idx.find(reinterpret_cast<UObject *>(p));
            if (it != K.idx.end())
                r = listed_uid(it->second.uid);
            if (!r && C.natqg && it != K.idx.end() && !it->second.qg.empty())
            {
                auto q = K.rowQg.find(it->second.qg);
                if (q != K.rowQg.end() && listed_uid(q->second.first))
                {
                    r = true;
                    ++K.qgListed;
                }
            }
            if (!r)
            {
                auto hs = H.sel.find(reinterpret_cast<UObject *>(p));
                r = hs != H.sel.end() && hs->second.r.get() != nullptr;
            }
        }
    }
    return r;
}
auto corpse_api(const std::string &s, double &x, double &y, double &z) -> bool
{
    Ent *e = shown_by_nm(suffix_of(s), true);
    UObject *a = e ? e->body.get() : nullptr;
    if (!a || !loc_of(a, x, y, z))
        return false;
    if (UObject *m = prop_obj(a, STR("Mesh")))
    {
        Call c(m, STR("GetSocketLocation"));
        c.nm(STR("InSocketName"), STR("jnt_hips"));
        double px, py, pz;
        if (c.run() && c.rv(px, py, pz) && !(px == 0 && py == 0) && std::hypot(px - x, py - y) < 400)
        {
            x = px;
            y = py;
        }
    }
    return true;
}
} // namespace s2nat_impl

using namespace s2nat_impl;

namespace s2nat
{
std::string host(int mode, uint64_t me, double rx, double ry, double rz, uint64_t pup, uint64_t tgt)
{
    return host_api(mode, me, rx, ry, rz, pup, tgt);
}
std::string host_bin(int mode, uint64_t me, double rx, double ry, double rz, uint64_t pup, uint64_t tgt,
                     std::string &bin_out)
{
    return host_api_bin(mode, me, rx, ry, rz, pup, tgt, bin_out);
}
void host_views(uint64_t me, const std::vector<Player> &pl)
{
    host_mc_api(me, pl);
}
std::string host_views_bin(uint64_t me, const std::vector<Player> &pl, std::string &bin_out)
{
    return host_mc_api_bin(me, pl, bin_out);
}
std::string host_view(int view)
{
    return view >= 0 && view < s2nmc::kViews ? H.outV[view] : std::string();
}
std::string host_nd(int view)
{
    return dmg_host_str(view, wall_ms());
}
void client_nd(std::string_view s)
{
    dmg_client(s, now_s());
}
std::string host_ab(int view)
{
    if (s2nat::g_abilMask == 0 || view < 0 || view >= s2nmc::kViews)
        return {};
    return H.abOut[view].emit(now_s());
}
void client_ab(std::string_view s)
{
    if (s2nat::g_abilMask == 0 || s.empty())
        return;
    const double now = now_s();
    for (const s2n_abil::Cast &c : s2n_abil::parse(s))
    {
        if (!g_abSeen.fresh(c.seq, now))
        {
            ++g_abDup;
            continue;
        }
        ability_rx(c);
    }
}
void abilities(const std::vector<AbilRow> &rows)
{
    s2n_abil::Table &t = s2n_abil::table();
    t.clear();
    for (const AbilRow &r : rows)
        t.add(r.montage, r.ability, r.field, r.v);
    set_summon_templates(t.templates());
}
void bodies(int mypid, const std::vector<Body> &others)
{
    K.myPid = mypid;
    K.plA.clear();
    for (const Body &b : others)
        if (b.a)
            K.plA.push_back({b.pid, b.a});
}
void apply_config(const Config &cfg)
{
    C.natcb = cfg.natcb ? 1 : 0;
    C.natlookst = cfg.natlookst;
    C.natpark = cfg.natpark;
    C.nathys = cfg.nathys;
    C.natparkage = cfg.natparkage;
    C.natmut = cfg.natmut;
    C.natadopt_kept = cfg.natadopt_kept;
    C.offanim = cfg.offanim;
    C.offvb = cfg.offvb;
    g_wsOn = cfg.natwpnsid == 1 ? 1 : 0;
    g_wsArmOn = cfg.natwpnarm == 1 ? 1 : 0;
    g_cpOn = std::clamp(cfg.natcpdmg, 0, 2);
    g_cpHp = cfg.natcphp == 1 ? 1 : 0;
    C.natcover = cfg.natcover ? 1 : 0;
    if (!C.natcover)
        cvt_clear_all();
    C.natmsec = cfg.natmsec ? 1 : 0;
    C.natmre = cfg.natmre ? 1 : 0;
    C.natgenmre = cfg.natgenmre ? 1 : 0;
    C.natmloop = cfg.natmloop ? 1 : 0;
    C.natmsecq = cfg.natmsecq ? 1 : 0;
    C.natmkeep = cfg.natmkeep ? 1 : 0;
    C.natmovl = cfg.natmovl ? 1 : 0;
    C.natrmoff = cfg.natrmoff ? 1 : 0;
    C.natnavw = cfg.natnavw ? 1 : 0;
    C.natwpnhid = cfg.natwpnhid ? 1 : 0;
    C.natlooksec = cfg.natlooksec ? 1 : 0;
    C.natmutlook = cfg.natmutlook ? 1 : 0;
    C.natgenmk = cfg.natgenmk ? 1 : 0;
    C.natmidsc = cfg.natmidsc ? 1 : 0;
    C.natdmg = cfg.natdmg == 1 && g_ddBuild ? 1 : 0;
    C.natmc = cfg.natmc == 1 ? 1 : 0;
    C.natgait = std::clamp(cfg.natgait, 0, 2);
    C.natmab = std::clamp(cfg.natmab, 0, 3);
    C.natcloak = cfg.natcloak ? 1 : 0;
    C.natcopy = cfg.natcopy ? 1 : 0;
    C.natlegs = cfg.natlegs ? 1 : 0;
    C.natmbh = cfg.natmbh ? 1 : 0;
    C.natqgsafe = cfg.natqgsafe ? 1 : 0;
    C.natlostfix = cfg.natlostfix ? 1 : 0;
    C.natfixlook = cfg.natfixlook ? 1 : 0;
    C.natfdq = cfg.natfdq ? 1 : 0;
    C.natgiveup = cfg.natgiveup > 0 ? cfg.natgiveup : 0.0;
    C.nateqfix = cfg.nateqfix ? 1 : 0;
    C.natkinmv = cfg.natkinmv ? 1 : 0;
    C.nateqsync = cfg.nateqsync ? 1 : 0;
    C.natturn = cfg.natturn ? 1 : 0;
    C.natkin = cfg.natkin ? 1 : 0;
    C.natkinord = cfg.natkinord ? 1 : 0;
    C.natkinstop = cfg.natkinstop ? 1 : 0;
    C.natkinreq = cfg.natkinreq ? 1 : 0;
    C.natkinpin = cfg.natkinpin ? 1 : 0;
    C.natfloor = f_natfloor.i() != 0 ? 1 : 0;
    C.natgaitcp = cfg.natgaitcp ? 1 : 0;
    C.natloco = cfg.natloco ? 1 : 0;
    C.natlocoprm = cfg.natlocoprm ? 1 : 0;
    C.natlocofl = cfg.natlocofl ? 1 : 0;
    C.nattraj = cfg.nattraj ? 1 : 0;
    C.nattrajv = cfg.nattrajv ? 1 : 0;
    C.natlocosf = cfg.natlocosf ? 1 : 0;
    C.nattrajown = cfg.nattrajown ? 1 : 0;
    C.natcpvel = cfg.natcpvel ? 1 : 0;
    C.natprops = cfg.natprops ? 1 : 0;
    C.natmshort = cfg.natmshort ? 1 : 0;
    C.nathit = cfg.nathit ? 1 : 0;
    C.natdupfix = cfg.natdupfix ? 1 : 0;
    C.natwpnlocal = cfg.natwpnlocal ? 1 : 0;
    C.npcvis = cfg.npcvis ? 1 : 0;
    C.natqg = cfg.natqg ? 1 : 0;
    C.natfd = cfg.natfd ? 1 : 0;
    if (!C.natfd)
        H.fd.reset();
    C.natdeadall = cfg.natdeadall ? 1 : 0;
    C.nathotkeep = cfg.nathotkeep ? 1 : 0;
    C.natdeadkeep = cfg.natdeadkeep ? 1 : 0;
    C.natdeadpos = cfg.natdeadpos ? 1 : 0;
    s2nat::g_phantomOn = cfg.natphantom != 0;
    s2nat::g_abilMask = std::clamp(cfg.nabil, 0, 3);
    C.nateqhold = cfg.nateqhold ? 1 : 0;
    C.natmax = cfg.natwide ? (std::numeric_limits<int>::max)() : 8;
    C.natfar = cfg.natfar ? 1 : 0;
    C.natfardead = cfg.natfardead > 0 ? cfg.natfardead : 4500.0;
    C.natrhost = cfg.natrhost ? 1 : 0;
    C.natcpcap = std::clamp(cfg.natcpcap, 64, kCpCap);
    C.natdyncls = cfg.natdyncls ? 1 : 0;
    C.natlog = cfg.natlog ? 1 : 0;
    C.natkind = cfg.natkind;
    C.natdmax = cfg.natdmax;
    C.natdcap = cfg.natdcap;
    C.natwoundfix = cfg.natwoundfix ? 1 : 0;
    C.natdeathfx = cfg.natdeathfx ? 1 : 0;
    C.nattalk = f_nattalk.i() != 0 ? 1 : 0;
    mark_cp_nw_dirty();
}
void cfg_mc(int on)
{
    C.natmc = on == 1 ? 1 : 0;
}
int mc_on()
{
    return C.natmc;
}
bool client(int mode, const std::string &nn, const std::string &nl, uint64_t me, uint64_t pup, uint64_t tgt, int busy,
            int via)
{
    return client_api(mode, nn, nl, me, pup, tgt, busy, via);
}

bool take_dirty_on_pawn()
{
    bool due = g_markNpcDirty;
    g_markNpcDirty = false;
    return due;
}

bool own(uint64_t a)
{
    return own_api(a);
}
bool own_non_vendor_spawn(uint64_t a)
{
    return own_non_vendor_spawn_api(a);
}
void prompt_name_frame()
{
    if (K.nameByActor.empty())
        return;
    if (UObject *me = K.me.get(static_cast<uint64_t>(K.meAddr)))
        name_prompt(me, now_s());
}
bool vend_released(uint64_t a)
{
    return vend_released_api(a);
}
bool is_vend_addr(uint64_t a)
{
    return is_vend_addr_api(a);
}
bool bullet_on()
{
    return C.natbullet != 0 && g_bE87 != nullptr;
}
bool host_bullet_covered(uint64_t actorAddr)
{
    if (!bullet_on() || !actorAddr)
        return false;
    UObject *o = reinterpret_cast<UObject *>(static_cast<uintptr_t>(actorAddr));
    auto it = H.sel.find(o);
    return it != H.sel.end() && it->second.r.get() == o && !it->second.mut;
}
bool census_hk(int32_t uid)
{
    return host_knows(uid);
}
void census_nat(std::vector<CenNat> &out, int &hu, int &hk_live)
{
    double t = now_s();
    hu = (int)K.hu.size();
    hk_live = host_link();
    for (auto &[uid, e] : K.E)
    {
        CenNat c;
        c.uid = uid;
        c.kind = 1;
        c.st = e.st;
        c.shown = e.shown;
        c.luid = e.luid;
        c.hx = e.h.x;
        c.hy = e.h.y;
        c.hz = e.h.zg;
        c.hp = s2nmc::hp_pct(e.h.hp, e.h.hpS);
        c.age = t - e.h.recv;
        c.sid = e.h.sid;
        if (UObject *o = e.body.get())
            c.a = reinterpret_cast<uint64_t>(o);
        out.push_back(c);
    }
    for (auto &[a, tw] : K.twin)
    {
        CenNat c;
        c.a = a;
        c.uid = tw.uid;
        c.kind = 2;
        c.age = t - tw.at;
        out.push_back(c);
    }
    for (auto &[a, ie] : g_in)
    {
        CenNat c;
        c.a = a;
        c.uid = ie.uid;
        c.kind = 3;
        c.age = t - ie.at;
        out.push_back(c);
    }
    for (uintptr_t a : K.own)
    {
        CenNat c;
        c.a = a;
        c.kind = 4;
        out.push_back(c);
    }
    for (auto &[o, s] : H.sel)
    {
        CenNat c;
        c.a = reinterpret_cast<uint64_t>(o);
        c.uid = s.uid;
        c.kind = 5;
        c.sid = s.sid;
        out.push_back(c);
    }
    for (UObject *o : K.vend)
    {
        CenNat c;
        c.a = reinterpret_cast<uint64_t>(o);
        c.kind = 6;
        out.push_back(c);
    }
}
bool dead(const std::string &hid)
{
    return dead_api(hid);
}
uint64_t actor(const std::string &nm, uint64_t &weapon, uint64_t &mesh)
{
    UObject *w = nullptr;
    UObject *m = nullptr;
    UObject *a = actor_api(nm, w, m);
    weapon = reinterpret_cast<uint64_t>(w);
    mesh = reinterpret_cast<uint64_t>(m);
    return reinterpret_cast<uint64_t>(a);
}
bool listed(int32_t uid)
{
    return listed_uid(uid) || (uid != 0 && g_storyQg.count(uid) != 0);
}
bool vend_uid(int32_t uid)
{
    if (!uid)
        return false;
    auto it = K.E.find(uid);
    return it != K.E.end() && (it->second.h.fl & s2n_cli::kHostFlVendor) != 0;
}
bool listed_addr(uint64_t a)
{
    if (listed_addr_api(a))
        return true;
    if (!a)
        return false;
    UObject *o = reinterpret_cast<UObject *>(static_cast<uintptr_t>(a));
    if (local_garbage(o))
        return false;
    auto it = g_storyHold.find(static_cast<uintptr_t>(a));
    if (it == g_storyHold.end())
        return false;
    if (!(o->GetNamePrivate() == it->second.nm))
    {
        g_storyHold.erase(it);
        return false;
    }
    return true;
}
bool story_addr(uint64_t a)
{
    if (!a)
        return false;
    UObject *o = reinterpret_cast<UObject *>(static_cast<uintptr_t>(a));
    if (local_garbage(o))
        return false;
    auto it = g_storyHold.find(static_cast<uintptr_t>(a));
    if (it != g_storyHold.end() && o->GetNamePrivate() == it->second.nm)
        return true;
    auto ix = K.idx.find(o);
    if (ix == K.idx.end())
        return false;
    auto e = K.E.find(ix->second.uid);
    return e != K.E.end() && ((e->second.h.fl & 256) != 0 || !e->second.h.qg.empty());
}
std::string story_guid(uint64_t a)
{
    if (!a)
        return std::string();
    UObject *o = reinterpret_cast<UObject *>(static_cast<uintptr_t>(a));
    if (local_garbage(o))
        return std::string();
    auto ix = K.idx.find(o);
    if (ix != K.idx.end())
    {
        auto e = K.E.find(ix->second.uid);
        if (e != K.E.end() && !e->second.h.qg.empty())
            return e->second.h.qg;
    }
    auto it = g_storyHold.find(static_cast<uintptr_t>(a));
    if (it != g_storyHold.end() && o->GetNamePrivate() == it->second.nm && !it->second.qg.empty())
        return it->second.qg;
    return qg_of(o);
}
bool corpse(const std::string &hid, double &x, double &y, double &z)
{
    return corpse_api(hid, x, y, z);
}
int natbr()
{
    return C.natbr;
}
bool park_twin(uint64_t a, int32_t uid)
{
    auto ei = K.E.find(uid);
    const uint32_t gen = (ei != K.E.end()) ? ei->second.actorGen : 0u;
    return twin_park(static_cast<uintptr_t>(a), uid, gen);
}
void natcb(int on)
{
    C.natcb = on;
}
void ff_bodies(int on, const std::vector<FfBody> &b)
{
    uint32_t next = (g_ffCur.load(std::memory_order_relaxed) + 1u) & (kDetRing - 1u);
    FfSnap &dst = g_ffRing[next];
    int32_t n = 0;
    if (g_ddDet)
        for (const FfBody &x : b)
        {
            if (!x.a || n >= kFfN)
                continue;
            uint32_t id = 0xFFFFFFFFu;
            uintptr_t e = dd_ent_seh(reinterpret_cast<UObject *>(x.a), &id);
            if (!e)
                continue;
            FfRow &r = dst.rows[n];
            r.e = e;
            r.id = id;
            r.view = x.view;
            r.pid = x.pid;
            r.puppet = x.puppet ? 1 : 0;
            ++n;
        }
    dst.n = n;
    dst.at = GetTickCount64();
    dst.ffLive = on == 1 ? 1 : 0;
    dst.ffOn = n > 0 ? 1 : 0;
    g_ffCur.store(next, std::memory_order_release);
}
std::vector<FfHit> ff_take()
{
    std::vector<FRaw> q;
    AcquireSRWLockExclusive(&g_ffLock);
    q.swap(g_ffQ);
    ReleaseSRWLockExclusive(&g_ffLock);
    std::vector<FfHit> o;
    for (const FRaw &h : q)
    {
        FfHit x;
        x.view = h.view;
        x.pid = h.pid;
        x.puppet = h.puppet;
        for (int k = 0; k < 5; ++k)
            x.f[k] = h.r.f[k];
        x.ty = h.r.ty;
        x.src = h.r.src;
        x.b7a = h.r.b7a;
        x.b7b = h.r.b7b;
        x.bn = h.r.bn;
        for (int k = 0; k < 6; ++k)
            x.v[k] = h.r.v[k];
        x.bone = h.r.bi ? w2u(FName(h.r.bi, 0u).ToString()) : std::string("None");
        dd_bone_ok(x.bone);
        o.push_back(std::move(x));
    }
    return o;
}
int ff_apply(uint64_t actor, const FfHit &h)
{
    if (!actor || !g_ddBuild || !g_ddDet)
        return 0;
    DRaw a{};
    a.atk = kNoAtk;
    for (int k = 0; k < 5; ++k)
        a.f[k] = h.f[k];
    a.ty = h.ty;
    a.src = h.src;
    a.b7a = h.b7a;
    a.b7b = h.b7b;
    a.bn = h.bn;
    for (int k = 0; k < 6; ++k)
        a.v[k] = h.v[k];
    std::string bone = h.bone;
    dd_bone_ok(bone);
    FName fn(u2w(bone).c_str(), FNAME_Add);
    a.bi = bone == "None" ? 0u : fn.GetComparisonIndex().ToUnstableInt();
    if (a.bi == 0u)
        a.bn = 0u;
    int r = dd_apply_seh(reinterpret_cast<uint8_t *>(actor), &a);
    if (r > 0)
        InterlockedIncrement(&g_ffApOk);
    if (r < 0)
        InterlockedIncrement(&g_ffApExc);
    return r;
}
std::string ff_status(bool &any)
{
    any = g_ffSeen || g_ffKept || g_ffOther || g_ffBleed || g_ffRead || g_ffFull || g_ffApOk || g_ffApExc || g_ffOff;
    long ffN = (long)g_ffRing[g_ffCur.load(std::memory_order_acquire)].n;
    char b[360];
    snprintf(b, sizeof b,
             "hook=%s bodies=%ld hits=%ld mine=%ld other=%ld other_tgt=%ld other_pup=%ld bleed=%ld read_fail=%ld "
             "queue_full=%ld applied=%ld exc=%ld ff0_drop=%ld",
             g_ddState, ffN, (long)g_ffSeen, (long)g_ffKept, (long)g_ffOther, (long)g_ffOtherTgt, (long)g_ffOtherPup,
             (long)g_ffBleed, (long)g_ffRead, (long)g_ffFull, (long)g_ffApOk, (long)g_ffApExc, (long)g_ffOff);
    g_ffSeen = g_ffKept = g_ffOther = g_ffOtherTgt = g_ffOtherPup = g_ffBleed = g_ffRead = g_ffFull = g_ffApOk =
        g_ffApExc = g_ffOff = 0;
    return b;
}
void md_cfg(int on)
{
    g_mdOn = on == 1 && g_ddDet ? 1 : 0;
}
std::vector<MdHit> md_take()
{
    std::vector<MRaw> q;
    AcquireSRWLockExclusive(&g_mdLock);
    q.swap(g_mdQ);
    ReleaseSRWLockExclusive(&g_mdLock);
    std::vector<MdHit> o;
    for (const MRaw &h : q)
    {
        MdHit x;
        x.uid = h.uid;
        for (int k = 0; k < 5; ++k)
            x.f[k] = h.r.f[k];
        x.ty = h.r.ty;
        x.src = h.r.src;
        x.b7a = h.r.b7a;
        x.b7b = h.r.b7b;
        x.bn = h.r.bn;
        for (int k = 0; k < 6; ++k)
            x.v[k] = h.r.v[k];
        x.bone = h.r.bi ? w2u(FName(h.r.bi, 0u).ToString()) : std::string("None");
        dd_bone_ok(x.bone);
        o.push_back(std::move(x));
    }
    return o;
}
uint64_t md_find(int32_t uid)
{
    return reinterpret_cast<uint64_t>(md_find_api(uid));
}
bool replicated_to(int view, int32_t uid)
{
    if (uid == 0)
        return false;
    auto it = H.byUid.find(uid);
    if (it == H.byUid.end() || !it->second)
        return false;
    auto si = H.sel.find(it->second);
    if (si == H.sel.end() || !si->second.r.get())
        return false;
    if (H.mc)
    {
        if (view < 0 || view >= s2nmc::kViews)
            return false;
        return H.perPrev[view].count(reinterpret_cast<uintptr_t>(it->second)) > 0;
    }
    return true;
}
int md_apply(uint64_t actor, const MdHit &h, int64_t atk)
{
    if (!actor || !g_ddBuild || !g_ddDet)
        return 0;
    DRaw a{};
    for (int k = 0; k < 5; ++k)
        a.f[k] = h.f[k];
    a.ty = h.ty;
    a.src = h.src;
    a.b7a = h.b7a;
    a.b7b = h.b7b;
    a.bn = h.bn;
    for (int k = 0; k < 6; ++k)
        a.v[k] = h.v[k];
    std::string bone = h.bone;
    dd_bone_ok(bone);
    FName fn(u2w(bone).c_str(), FNAME_Add);
    a.bi = bone == "None" ? 0u : fn.GetComparisonIndex().ToUnstableInt();
    if (a.bi == 0u)
        a.bn = 0u;
    uint32_t who = atk < 0 || atk >= 0x8000000 ? kNoAtk : (uint32_t)atk;
    int r = dd_apply_seh(reinterpret_cast<uint8_t *>(actor), &a, who);
    if (r > 0)
        InterlockedIncrement(&g_mdApOk);
    if (r < 0)
        InterlockedIncrement(&g_mdApExc);
    if (r > 0)
    {
        UObject *act = reinterpret_cast<UObject *>(actor);
        if (is_rat_swarm_cls(act))
        {
            float h1 = c_float(act, STR("GetHP"), -1.f);
            float mh = c_float(act, STR("GetMaxHP"), 0.f);
            if (h1 > 0.f && mh > 0.f)
                swarm_sync_actor(act, h1, mh, true);
        }
    }
    return r;
}
std::string md_status(bool &any)
{
    any = g_mdSeen || g_mdKept || g_mdOther || g_mdBleed || g_mdBullet || g_mdRead || g_mdFull || g_mdApOk || g_mdApExc;
    std::string src;
    for (int i = 0; i < 48; ++i)
        if (g_mdBySrc[i])
        {
            src += " src" + std::to_string(i) + "=" + std::to_string((long)g_mdBySrc[i]);
            g_mdBySrc[i] = 0;
        }
    char b[420];
    snprintf(b, sizeof b,
             "hits=%ld sent=%ld bullets_skip=%ld bleed=%ld other_atk=%ld last_atk=0x%x last_src=%ld read_fail=%ld "
             "queue_full=%ld applied=%ld exc=%ld%s",
             (long)g_mdSeen, (long)g_mdKept, (long)g_mdBullet, (long)g_mdBleed, (long)g_mdOther, (unsigned)g_mdOtherAtk,
             (long)g_mdOtherSrc, (long)g_mdRead, (long)g_mdFull, (long)g_mdApOk, (long)g_mdApExc, src.c_str());
    g_mdSeen = g_mdKept = g_mdOther = g_mdBleed = g_mdBullet = g_mdRead = g_mdFull = g_mdApOk = g_mdApExc = 0;
    return b;
}
void cfg_dmg(int on)
{
    C.natdmg = on == 1 && g_ddBuild ? 1 : 0;
}
int nd_on()
{
    return C.natdmg;
}
int last_cause(double &age)
{
    int c = (int)InterlockedExchange(&g_lhCause, 0);
    age = c ? (double)(wall_ms() - (int64_t)g_lhAt) / 1000.0 : 1e9;
    return c;
}
void gc_keep(std::vector<uint64_t> &out)
{
    std::vector<std::pair<bool, uint64_t>> v;
    for (auto &[k, e] : K.E)
    {
        UObject *a = e.st == DEAD ? e.body.get() : nullptr;
        v.push_back({a != nullptr, reinterpret_cast<uint64_t>(a)});
    }
    s2nmc::dead_keep(C.natdeadkeep != 0, v, out);
}
int cfg_lookre()
{
    int n = 0;
    for (auto &[k, e] : K.E)
    {
        if (e.st != LIVE || e.look.empty())
            continue;
        e.lookDone = 0;
        e.lookChk = -100;
        ++n;
    }
    return n;
}
void cfg_inert(int on, int dsrc, uint64_t me, uint64_t pup, uint64_t tgt)
{
    g_inOn = on == 1 ? 1 : 0;
    g_dsOn = dsrc == 1 && g_ddDet ? 1 : 0;
    g_inMe = static_cast<uintptr_t>(me);
    g_inPup = static_cast<uintptr_t>(pup);
    g_inTgt = static_cast<uintptr_t>(tgt);
    if (!g_inOn)
        g_in.clear();
}
bool inert(uint64_t a, int32_t uid, int on)
{
    return inert_api(static_cast<uintptr_t>(a), uid, on);
}
void classes(const std::vector<ClsRow> &rows)
{
    std::vector<NCls> v;
    for (const ClsRow &r : rows)
        if (!r.cls.empty() &&
            (r.kind == "human" || r.kind == "human_phantom" || r.kind == "mutant" || r.kind == "mutant_phantom"))
            v.push_back({u2w(r.cls),
                         r.kind != "human" && r.kind != "human_phantom",
                         u2w(r.sid),
                         r.hpmax,
                         {r.walk, r.run, r.sprint},
                         r.invis > 0,
                         false,
                         r.kind == "mutant_phantom" || r.kind == "human_phantom"});
    if (v.empty())
        return;
    g_cls = std::move(v);
    g_clsBaseN = g_cls.size();
    g_clsOf.clear();
}
std::string lk_hold(const std::string &slot, const std::string &key, double age, double lease, double hmax)
{
    return lk_hold_api(slot, key, age, lease, hmax);
}
int lk_off(uint64_t a, int on, double lease)
{
    return lk_off_api(a, on, lease);
}
bool cl_swap(const std::string &hid, uint64_t loot, uint64_t src, int &mism)
{
    return cl_swap_api(hid, loot, src, mism);
}
int cl_swap_tick()
{
    return cl_swap_tick_api();
}
uint64_t body(const std::string &hid, int &st)
{
    const std::string sx = suffix_of(hid);
    Ent *e = shown_by_nm(sx, false);
    st = e ? (int)e->st : 0;
    if (e)
        return reinterpret_cast<uint64_t>(e->body.get());
    if (!sx.empty() && sx != "0")
    {
        for (const auto &[k, r] : K.E)
        {
            if (r.h.nm == sx)
            {
                if (s2nat::corpse_restoring(r.shown, r.deadRm, (r.h.fl & 1) != 0))
                    st = s2nat::kBodyRestoring;
                break;
            }
        }
    }
    return 0;
}
void cl_own(uint64_t a, int on)
{
    if (!a)
    {
        if (!on)
            g_clown.clear();
        return;
    }
    if (on)
        g_clown.insert(static_cast<uintptr_t>(a));
    else
        g_clown.erase(static_cast<uintptr_t>(a));
}
bool qi_npcadd(const std::string &sid)
{
    return qi_npcadd_api(sid);
}
bool qr_npc(const std::string &sid, std::string &guid)
{
    return qr_npc_api(sid, guid);
}
std::string b164_status()
{
    return b164_status_api();
}
void feed_mode(bool on)
{
    if (g_feedOn != on)
    {
        g_feedOn = on;
        g_feedNew = false;
        g_feedText.clear();
    }
}
bool poll_fresh()
{
    return C.natpoll && g_poll.mode == 1 && now_s() - g_poll.lastRun < 0.30;
}
void feed(std::string text, double now)
{
    if (!g_feedOn)
        return;
    g_feedText = std::move(text);
    g_feedNew = true;
    if (nola::diag::enabled())
        nola::diag::note("P1|nat|feed", "feed", now,
                         [&] { return "npc.feed bytes=" + std::to_string(g_feedText.size()); });
}
void feed(std::string text)
{
    feed(std::move(text), now_s());
}
double last_tick_ms(const char *&top_name, double &top_ms)
{
    top_name = (g_tcbLastTopIdx >= 0 && g_tcbLastTopIdx < kTcbN) ? kTcbNames[g_tcbLastTopIdx] : "-";
    top_ms = g_tcbLastTopMs;
    return g_tcbLastMs;
}
Perf perf_snapshot(bool reset_win)
{
    Perf p;
    p.last_ms = g_tcbLastMs;
    p.last_top = (g_tcbLastTopIdx >= 0 && g_tcbLastTopIdx < kTcbN) ? kTcbNames[g_tcbLastTopIdx] : "-";
    p.last_top_ms = g_tcbLastTopMs;
    p.steps.reserve(kTcbN);
    for (int i = 0; i < kTcbN; ++i)
    {
        auto &s = g_tcbStat[i];
        p.steps.push_back({kTcbNames[i], s.dn, s.n, s.dms, s.dmx, s.ms, s.mx, s.dover, s.over, s.exc});
        if (reset_win)
        {
            s.dn = 0;
            s.dms = 0;
            s.dmx = 0;
            s.dover = 0;
        }
    }
    p.pe_fail = g_peFail;
    p.no_fn = g_noFn;
    p.host_npcs = (int)K.E.size();
    for (auto &[k, e] : K.E)
    {
        if (e.st == LIVE)
            ++p.copies_live;
        else if (e.st == DEAD)
            ++p.copies_dead;
        else if (e.st == PARK)
            ++p.copies_parked;
    }
    return p;
}
} // namespace s2nat

// Population-layer bridge: the population module is linked into the same
// image and resolves these by name, with offline stubs for its own tests.
extern "C" bool s2n_nat_story_addr(uint64_t a)
{
    return s2nat::story_addr(a);
}
extern "C" bool s2n_nat_story_guid(uint64_t a, char *buf, int cap)
{
    if (!buf || cap < 1)
        return false;
    buf[0] = 0;
    std::string g = s2nat::story_guid(a);
    if (g.empty() || (int)g.size() >= cap)
        return false;
    std::memcpy(buf, g.c_str(), g.size() + 1);
    return true;
}

namespace s2n_nat
{
uint64_t client_digest_uids()
{
    uint64_t h = 0;
    for (const auto &kv : s2nat_impl::K.E)
        h = s2m::digest::set_add(h, static_cast<uint32_t>(kv.first));
    return h;
}
} // namespace s2n_nat
