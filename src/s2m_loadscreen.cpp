#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "nola_seh.h"
#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <polyhook2/Detour/x64Detour.hpp>
#include "s2x_hot.h"

#include "s2x.h"
#include "s2m_bodies.h"
#include "s2m_loadscreen_logic.h"
#include "s2m_text.h"
#include "s2r_net.h"
#include "s2r_steam.h"
#include "s2r_x0.h"
#include "s2m_damage.h"
#include "s2m_vault.h"
#include "s2x_extern.h"

bool s2m_travel_tpf_busy();

namespace
{
uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

const uintptr_t kVf154 = 0x3679f5c;
const uintptr_t kPress = 0x3551ba6;
const uintptr_t kFlow = 0xff7408;
const uint8_t kVf154Sig[] = {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0xe8, 0x9f, 0xd4, 0x97, 0xfd, 0x48, 0x89,
                             0xc1, 0xe8, 0xab, 0x00, 0x00, 0x00, 0x84, 0xc0, 0x0f, 0x84, 0x88, 0x00, 0x00, 0x00};
const uint8_t kPressSig[] = {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0xe8, 0x55, 0x58, 0xaa, 0xfd, 0x48,
                             0x89, 0xc1, 0xb2, 0x01, 0xe8, 0xcd, 0x06, 0x00, 0x00, 0x48, 0x8b, 0x8e, 0x00, 0x03,
                             0x00, 0x00, 0x48, 0x8b, 0x01, 0xb2, 0x01, 0xff, 0x90, 0xd8, 0x02, 0x00};
const uint8_t kFlowSig[] = {0x48, 0x8b, 0x05, 0x21, 0xf1, 0x0f, 0x0a, 0x48, 0x8b, 0x88, 0xd8, 0x01, 0x00, 0x00, 0xe9};

using WidgetFn = void (*)(int64_t);
using FlowFn = int64_t (*)();

x0::Flag F_lsskip("lsskip");
x0::Flag F_lsgate("lsgate");
x0::Flag F_lshostskip("lshostskip");
x0::Flag F_lsrad("lsrad");
uint64_t g_tramp = 0, g_pressTramp = 0;
PLH::x64Detour *g_det = nullptr;
PLH::x64Detour *g_pressDet = nullptr;
bool g_tried = false;
bool g_pressTried = false;
bool g_pass = false;
int g_n = 0;

struct Hold
{
    bool on = false;
    int64_t w = 0;
    x0::Ref wr, tb;
    x0::TextKeep keep;
    bool kept = false;
    double t0 = 0, hostAt = 0, logAt = 0, goneAt = -1, rxAt = 0;
    uint64_t rx = 0;
    lsx::Hw host = lsx::Hw::none;
    bool hostSeenWorld = false;
    lsx::Up up;
    lsx::Hold last = lsx::Hold::off;
    std::string shown;
    int keys = 0;
    bool joinSeen = false;
    lsx::DoseGuard dose;
    double radLogAt = 0;
};

Hold g_h;
lsx::HostW g_hw;
x0::Ref g_hostLsWr;
std::string g_hwOut;
std::string g_last = "none";

int64_t flow_seh()
{
    __try
    {
        return reinterpret_cast<FlowFn>(exe() + kFlow)();
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}

bool press_seh(int64_t w)
{
    __try
    {
        reinterpret_cast<WidgetFn>(g_pressTramp ? (void *)g_pressTramp : (void *)(exe() + kPress))(w);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool press(int64_t w)
{
    g_pass = true;
    bool ok = press_seh(w);
    g_pass = false;
    return ok;
}

bool waits_now(int64_t gf)
{
    uint8_t b[2] = {};
    return gf && rd_seh(reinterpret_cast<const void *>(gf + 0x31), b, 2) && lsx::waits(b[0], b[1]);
}

lsx::Why decide_now(bool wait)
{
    const x0::Peer &p = x0::peer();
    return lsx::decide(F_lsskip.i(), x0::is_client(), p.state == x0::Peer::up, p.state == x0::Peer::silent, p.left,
                       wait, x0::is_host() && F_lshostskip.i() == 1 && x0::coop());
}

bool relay_rx(uint64_t &rx)
{
    s2r::Stats st;
    if (!s2r::x0_stats(st))
        return false;
    rx = st.tot_recv + st.roster_rx + st.peer_rx;
    return true;
}

lsx::Hw host_world(uint32_t *epoch)
{
    s2r::Roster r;
    if (!s2r::x0_roster(r))
        return lsx::Hw::none;
    return lsx::hw_parse(r.world, epoch);
}

std::string fmt_tx(nola_text::T id, double secs)
{
    return nola_text::fmt(id, {{"s", std::to_string((long long)std::llround(secs))}});
}

void show(const std::string &txt)
{
    if (!g_h.tb.valid() || txt == g_h.shown)
        return;
    if (!g_h.kept)
        g_h.kept = x0::text_keep(g_h.tb, g_h.keep);
    x0::text_set(g_h.tb, txt);
    x0::Call(g_h.tb, L"SetVisibility").i(L"InVisibility", 3).run();
    g_h.shown = txt;
}

void restore()
{
    if (g_h.kept && g_h.tb.valid())
        x0::text_put(g_h.tb, g_h.keep);
}

void release(const char *why)
{
    if (!g_h.on)
        return;
    Hold h = g_h;
    restore();
    g_h = Hold{};
    if (!h.wr.valid())
    {
        g_last = std::string("dropped: ") + why;
        x0::logf(x0::LogLevel::Warn, "loadscreen.release ok=0 why=%s seq=%d held_s=%.1f", why, g_n, x0::now() - h.t0);
        return;
    }
    bool ok = press(h.w);
    g_last = why;
    x0::logf("loadscreen.release ok=%d why=%s seq=%d held_s=%.1f keys=%d rva=0x3551ba6 wall_ms=%lld", ok ? 1 : 0, why,
             g_n, x0::now() - h.t0, h.keys, (long long)x0::wall_ms());
}

void main_menu()
{
    x0::Ref ps = x0::first_of(L"PresentationSubsystem");
    bool ok = ps && x0::call0(ps, L"GoToMainMenu");
    x0::logf("loadscreen.main_menu ok=%d why=host_gone", ok ? 1 : 0);
}

bool pawn_now()
{
    return x0::first_of(L"BP_Stalker2Character_C").valid();
}

bool arm_now()
{
    return lsx::arm(F_lsgate.i(), x0::is_client(), s2r::x0_active(), pawn_now());
}

void arm(int64_t w)
{
    g_h = Hold{};
    g_h.on = true;
    g_h.w = w;
    g_h.wr = x0::Ref::addr((uint64_t)w);
    uint64_t pab = 0;
    if (w && rd_seh(reinterpret_cast<const void *>(w + 0x300), &pab, 8) && pab)
        g_h.tb = x0::Ref::addr(pab);
    g_h.t0 = x0::now();
    g_h.rxAt = g_h.t0;
    relay_rx(g_h.rx);
    g_h.host = host_world(nullptr);
    g_h.hostSeenWorld = g_h.host != lsx::Hw::none;
    g_h.hostAt = g_h.t0;
}

nola_text::T text_of(lsx::Hold h)
{
    switch (h)
    {
    case lsx::Hold::host:
        return nola_text::T::ls_wait_host;
    case lsx::Hold::enter:
        return nola_text::T::ls_wait_enter;
    case lsx::Hold::sync:
        return nola_text::T::ls_wait_sync;
    case lsx::Hold::join:
        return nola_text::T::ls_wait_join;
    default:
        return nola_text::T::ls_wait_peer;
    }
}

void lsrad_step(double t, bool hydrating)
{
    const bool radOn = F_lsrad.i() == 1;
    bool hasRad = false;
    float curRad = 0.0f;
    x0::Ref pw;
    if (radOn && g_h.on)
    {
        pw = x0::first_of(L"BP_Stalker2Character_C");
        if (pw.valid())
        {
            x0::Call gc(pw, L"GetRadiation");
            if (gc.run())
            {
                curRad = gc.rf();
                hasRad = true;
            }
        }
    }
    const lsx::DoseOut out = lsx::dose_step(g_h.dose, t, radOn, g_h.on, hydrating, hasRad, curRad);
    if (out.ceilingHit && t >= g_h.radLogAt)
    {
        g_h.radLogAt = t + 5.0;
        x0::logf(x0::LogLevel::Warn, "loadscreen.rad_ceiling seq=%d held_s=%.1f", g_n, t - g_h.t0);
    }
    if (out.clamp && pw.valid())
    {
        const bool ok = x0::Call(pw, L"ForceSetRadiation").f(L"Radiation", out.target).run();
        if (g_h.dose.clamps <= 3 || t >= g_h.radLogAt)
        {
            g_h.radLogAt = t + 5.0;
            x0::logf("loadscreen.rad_clamp ok=%d seq=%d from=%.2f to=%.2f clamps=%d", ok ? 1 : 0, g_n,
                     static_cast<double>(curRad), static_cast<double>(out.target), g_h.dose.clamps);
        }
    }
}

void client_tick()
{
    if (!g_h.on)
        return;
    double t = x0::now();
    if (!g_h.wr.valid())
    {
        release("widget_gone");
        return;
    }
    uint64_t rx = 0;
    if (relay_rx(rx) && rx != g_h.rx)
    {
        g_h.rx = rx;
        g_h.rxAt = t;
    }
    uint32_t ep = 0;
    lsx::Hw hw = host_world(&ep);
    if (hw != lsx::Hw::none)
        g_h.hostSeenWorld = true;
    if (hw != g_h.host)
    {
        x0::logf("loadscreen.host_world seq=%d from=%s to=%s epoch=%u held_s=%.1f", g_n, lsx::hw_name(g_h.host),
                 lsx::hw_name(hw), ep, t - g_h.t0);
        g_h.host = hw;
        g_h.hostAt = t;
    }
    const x0::Peer &p = x0::peer();
    bool up = p.state == x0::Peer::up;
    lsx::up_step(g_h.up, t, up && lsx::host_ok(hw), x0::remote().seq);
    lsx::In in;
    in.flag = F_lsgate.i();
    in.client = x0::is_client();
    in.relay = s2r::x0_active();
    in.host = hw;
    in.up = up;
    in.peerLeft = p.left || (g_h.hostSeenWorld && hw == lsx::Hw::none && !up);
    in.t = t;
    in.t0 = g_h.t0;
    in.hostAt = g_h.hostAt;
    in.upAt = g_h.up.at;
    in.rxAt = g_h.rxAt;
    in.frames = g_h.up.frames;
    std::string s;
    in.partB = x0::rpart("B", s);
    in.natnpc = x0::fi("natnpc", 0) == 1;
    in.partNN = in.natnpc && x0::rpart("NN", s);
    bool jb = s2m_save_join_busy(), tb = s2m_travel_tpf_busy(), vb = s2m_vault::client_hydration_busy();
    in.joinBusy = jb || tb || vb;
    in.wait = x0::fd("lsholdwait", 120);
    in.tpcap = x0::fd("lstpcap", 20);
    in.sync = x0::fd("lssync", 10);
    in.silent = x0::fd("lssilent", 20);
    lsx::Hold r = lsx::gate(in);
    if (r == lsx::Hold::join)
        g_h.joinSeen = true;
    if (r != g_h.last)
    {
        x0::logf("loadscreen.gate seq=%d from=%s to=%s host=%s peer=%s frames=%d b=%d nn=%d join=%d tpf=%d vh=%d "
                 "held_s=%.1f",
                 g_n, lsx::hold_name(g_h.last), lsx::hold_name(r), lsx::hw_name(hw), up ? "up" : "absent",
                 g_h.up.frames, in.partB ? 1 : 0, in.partNN ? 1 : 0, jb ? 1 : 0, tb ? 1 : 0, vb ? 1 : 0, t - g_h.t0);
        g_h.last = r;
    }
    if (r == lsx::Hold::go)
    {
        release(g_h.joinSeen && in.joinBusy ? "synced_tpcap" : "synced");
        return;
    }
    if (r == lsx::Hold::off)
    {
        release("gate_off");
        return;
    }
    lsrad_step(t, vb);
    if (r == lsx::Hold::gone)
    {
        if (g_h.goneAt < 0)
        {
            g_h.goneAt = t;
            show(nola_text::tx(nola_text::T::ls_gone));
            x0::logf(x0::LogLevel::Warn,
                     "loadscreen.host_gone seq=%d silent_s=%.0f host=%s host_age_s=%.0f act=main_menu_3s", g_n,
                     t - g_h.rxAt, lsx::hw_name(hw), t - g_h.hostAt);
        }
        else if (t - g_h.goneAt >= 3)
        {
            release("host_gone");
            main_menu();
        }
        return;
    }
    g_h.goneAt = -1;
    show(fmt_tx(text_of(r), t - g_h.t0));
    if (t >= g_h.logAt)
    {
        g_h.logAt = t + 10;
        x0::logf("loadscreen.hold seq=%d state=%s held_s=%.0f", g_n, lsx::hold_name(r), t - g_h.t0);
    }
}

void host_tick()
{
    if (!x0::is_host() || !s2r::x0_active())
    {
        if (!x0::is_host() || (g_hostLsWr.valid() && !x0::call_b(g_hostLsWr, L"IsInViewport", true)))
            g_hostLsWr.reset();
        g_hwOut.clear();
        g_hw.pawn = 0;
        g_hw.st = lsx::Hw::loading;
        g_hw.pressWas = false;
        s2r::steam_set_ready(false);
        return;
    }
    x0::Ref pw = x0::first_of(L"BP_Stalker2Character_C");
    x0::Ref sm = x0::first_of(L"ScenarioManager");
    int tick = -1;
    uint8_t b = 0;
    if (sm.valid() && rd_seh(reinterpret_cast<const uint8_t *>(sm.get()) + 0x83, &b, 1))
        tick = b;
    int pend = m01::quests_held();
    bool pressHeld = g_hostLsWr.valid();
    if (pressHeld && !x0::call_b(g_hostLsWr, L"IsInViewport", true))
    {
        x0::logf("loadscreen.host_press_clear why=not_in_viewport widget=0x%llx",
                 (unsigned long long)g_hostLsWr.address());
        g_hostLsWr.reset();
        pressHeld = false;
    }
    else if (!pressHeld)
        g_hostLsWr.reset();
    lsx::Hw was = g_hw.st;
    if (lsx::host_step(g_hw, x0::now(), pw.valid() ? pw.address() : 0, s2m_load_begins(nullptr), tick, pend, 10, 30, 30,
                       x0::fd("lshostcap", 90), pressHeld))
        x0::logf("loadscreen.host_state from=%s to=%s epoch=%u sm_tick=%d pend=%d press=%d", lsx::hw_name(was),
                 lsx::hw_name(g_hw.st), g_hw.epoch, tick, pend, pressHeld ? 1 : 0);
    std::string o = lsx::hw_str(g_hw);
    s2r::x0_world(o);
    g_hwOut = o;
    s2r::steam_set_ready(lsx::host_up_state(g_hw.st, g_hostLsWr.valid(), pw.valid()));
}

void press_detour(int64_t w)
{
    if (!x0::is_client())
    {
        if (g_hostLsWr.valid() && g_hostLsWr.address() == (uint64_t)w)
        {
            x0::logf("loadscreen.host_press_clear widget=0x%llx", (unsigned long long)w);
            g_hostLsWr.reset();
        }
        reinterpret_cast<WidgetFn>(g_pressTramp)(w);
        return;
    }
    if (g_pass || !g_h.on)
    {
        reinterpret_cast<WidgetFn>(g_pressTramp)(w);
        return;
    }
    if (++g_h.keys <= 3)
        x0::logf("loadscreen.key_eat seq=%d state=%s keys=%d", g_n, lsx::hold_name(g_h.last), g_h.keys);
}

void vf154_detour(int64_t w)
{
    bool wait = waits_now(flow_seh());
    lsx::Why y = decide_now(wait);
    uint64_t pab = 0;
    bool hasPab = w && rd_seh(reinterpret_cast<const void *>(w + 0x300), &pab, 8) && pab != 0;
    bool gate = g_pressDet && hasPab && x0::Ref::addr((uint64_t)w).valid() && arm_now();
    if (gate)
    {
        if (g_h.on)
        {
            restore();
            x0::logf("loadscreen.rearm seq=%d why=overlap_load", g_n);
        }
        ++g_n;
        arm(w);
    }
    reinterpret_cast<WidgetFn>(g_tramp)(w);
    if (gate)
    {
        x0::logf("loadscreen.gate_start seq=%d host=%s peer=%s wall_ms=%lld", g_n, lsx::hw_name(g_h.host),
                 x0::peer().state == x0::Peer::up ? "up" : "absent", (long long)x0::wall_ms());
        show(fmt_tx(nola_text::T::ls_wait_peer, 0));
        client_tick();
        return;
    }
    if (!x0::is_client() && F_lsgate.on() && wait && hasPab && g_pressDet && y != lsx::Why::skip)
        g_hostLsWr = x0::Ref::addr((uint64_t)w);
    if (y == lsx::Why::nowait || y == lsx::Why::off)
        return;
    ++g_n;
    if (y != lsx::Why::skip)
    {
        x0::logf("loadscreen.keep seq=%d why=%s", g_n, lsx::why_name(y));
        return;
    }
    if (!hasPab)
    {
        x0::logf("loadscreen.keep seq=%d why=no_pab", g_n);
        return;
    }
    bool ok = press(w);
    x0::logf("loadscreen.skip ok=%d seq=%d role=%s rva=0x3551ba6 wall_ms=%lld", ok ? 1 : 0, g_n,
             x0::is_client() ? "client" : "host", (long long)x0::wall_ms());
}

bool hook(PLH::x64Detour *&d, uintptr_t at, void *fn, uint64_t &tramp)
{
    d = new x0::hot::Detour((uint64_t)(exe() + at), (uint64_t)fn, &tramp);
    if (d->hook())
        return true;
    delete d;
    d = nullptr;
    tramp = 0;
    return false;
}

void install()
{
    const bool wantPress = (x0::is_client() && F_lsgate.on()) || x0::is_host();
    if (wantPress && g_det && !g_pressDet && !g_pressTried)
    {
        g_pressTried = true;
        if (eq_seh(exe() + kPress, kPressSig, sizeof kPressSig) &&
            hook(g_pressDet, kPress, (void *)&press_detour, g_pressTramp))
            x0::log("loadscreen.install ok=1 act=press_late rva=0x3551ba6");
        else
            x0::log(x0::LogLevel::Warn, "loadscreen.install ok=0 act=press_late why=hook_fail rva=0x3551ba6");
    }
    if (g_det || g_tried)
        return;
    if (x0::is_client() ? (!F_lsskip.on() && !F_lsgate.on())
                        : !(x0::is_host() && (F_lsgate.on() || (F_lsskip.on() && F_lshostskip.on()))))
        return;
    g_tried = true;
    uint8_t *b = exe();
    if (!eq_seh(b + kVf154, kVf154Sig, sizeof kVf154Sig) || !eq_seh(b + kPress, kPressSig, sizeof kPressSig) ||
        !eq_seh(b + kFlow, kFlowSig, sizeof kFlowSig))
    {
        x0::log(x0::LogLevel::Warn, "loadscreen.install ok=0 why=sig_mismatch rva=0x3679f5c");
        return;
    }
    if (wantPress)
        g_pressTried = true;
    if (wantPress && !hook(g_pressDet, kPress, (void *)&press_detour, g_pressTramp))
        x0::log(x0::LogLevel::Warn, "loadscreen.install ok=0 act=press why=hook_fail rva=0x3551ba6");
    if (!hook(g_det, kVf154, (void *)&vf154_detour, g_tramp))
    {
        x0::log(x0::LogLevel::Warn, "loadscreen.install ok=0 act=vf154 why=hook_fail rva=0x3679f5c");
        return;
    }
    x0::logf("loadscreen.install ok=1 role=%s gate=%d rva=0x3679f5c press_rva=0x3551ba6",
             x0::is_client() ? "client" : "host", g_pressDet ? 1 : 0);
}

void ls_init()
{
    x0::hot::on_shutdown([] { g_hostLsWr.reset(); });
    x0::on_role(x0::Mod::session, [](const std::string &, const std::string &) { lsx::dose_reset(g_h.dose); });
    x0::every(x0::Mod::session, "loadscreen1000", x0::Rate::t1000, [] { install(); });
    x0::every(x0::Mod::session, "loadscreen100", x0::Rate::t100, [] {
        if (x0::is_client())
            client_tick();
        else
            host_tick();
    });
    x0::own_tag(x0::Mod::session, "JG", []() -> std::string {
        return lsx::jg_active(x0::is_client(), g_h.on, s2m_save_join_busy(), s2m_travel_tpf_busy()) ? "1" : "";
    });
    x0::status(x0::Mod::session, [] {
        return std::string("lsgate: ") + (g_pressDet ? "hooked" : "off") + " loads=" + std::to_string(g_n) +
               " holding=" + (g_h.on ? lsx::hold_name(g_h.last) : "no") + " last=" + g_last +
               " hostworld=" + (g_hwOut.empty() ? "-" : g_hwOut);
    });
}

::x0::ModReg g_ls_reg(::x0::Mod::session, "loadscreen", &ls_init);
} // namespace

extern "C" bool s2m_ls_before_load()
{
    g_hostLsWr.reset();
    if (!g_h.on)
        return false;
    release("new_save_load");
    return true;
}

extern "C" bool s2m_ls_host_up()
{
    return lsx::host_up_state(g_hw.st, g_hostLsWr.valid(), x0::first_of(L"BP_Stalker2Character_C").valid());
}

extern "C" void s2m_loadscreen_reanchor_dose()
{
    lsx::dose_reanchor(g_h.dose);
}
