#include "s2m_bodies_logic.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

namespace lg = m01::lg;

static int g_fails = 0;
static void check(bool ok, const char *what)
{
    if (!ok)
    {
        ++g_fails;
        std::printf("FAIL %s\n", what);
    }
    else
        std::printf("ok   %s\n", what);
}

static double g_paart = 1;
static std::string g_paartmode = "dalin";
static double fl_def(const char *k, double d)
{
    if (std::strcmp(k, "paart") == 0)
        return g_paart;
    return d;
}
static std::string fs_def(const char *k)
{
    if (std::strcmp(k, "paartmode") == 0)
        return g_paartmode;
    return "nil";
}
static void log_noop(const std::string &)
{
}

int main()
{
    const lg::Ctx C{&fl_def, &fs_def, &log_noop};

    // 1. K.fr zero-dead-frame ns_path() when n == 1
    {
        lg::Mover K;
        lg::NB nb;
        lg::ns_sample(C, K, 100.0, 200.0, 50.0, 0.0, 10.0, 10.05, 300.0, -400.0, 0.0, false);
        auto p = lg::ns_path(C, nb, K, 10.10);
        check(p.has_value(), "ns_path n==1 fresh returns point");
        check(p && std::fabs(p->vx - 300.0) < 1e-6 && std::fabs(p->vy - (-400.0)) < 1e-6 && p->vz == 0.0,
              "ns_path n==1 K.fr emits (K.vx, K.vy, 0)");

        // Clamped to nsvmax (1500)
        lg::Mover Kc;
        lg::NB nbc;
        lg::ns_sample(C, Kc, 100.0, 200.0, 50.0, 0.0, 10.0, 10.05, 3000.0, 0.0, 0.0, false);
        auto pc = lg::ns_path(C, nbc, Kc, 10.10);
        check(pc && std::fabs(pc->vx - 1500.0) < 1e-6 && std::fabs(pc->vy) < 1e-6,
              "ns_path n==1 K.fr clamps velocity to nsvmax");

        // Expired (> 0.6s) -> 0
        auto p_late = lg::ns_path(C, nb, K, 10.70);
        check(p_late && p_late->vx == 0.0 && p_late->vy == 0.0 && p_late->vz == 0.0,
              "ns_path n==1 K.fr emits 0 after 0.6s");

        // K.fr == false -> unchanged (0, 0, 0)
        lg::Mover K0;
        lg::NB nb0;
        lg::ns_sample(C, K0, 100.0, 200.0, 50.0, 0.0, 10.0, 10.05, std::nullopt, std::nullopt, std::nullopt, false);
        auto p0 = lg::ns_path(C, nb0, K0, 10.10);
        check(p0 && p0->vx == 0.0 && p0->vy == 0.0 && p0->vz == 0.0, "ns_path n==1 K.fr==false unchanged (0,0,0)");
    }

    // 2. o.jump -> ns_jump_reset
    {
        lg::Mover K;
        K.off = 0.05;
        K.T = 0.1;
        K.dx = 12.0;
        K.dy = -8.0;
        K.nbvx = 200.0;
        K.nbvy = -100.0;
        K.svx = 50.0;
        K.svy = 60.0;
        K.svz = 10.0;
        K.h.push_back({10.0, 1.0, 2.0, 3.0});
        K.h.push_back({10.1, 13.0, -6.0, 3.0});
        lg::ns_jump_reset(K);
        check(K.h.empty() && !K.T && !K.dx && !K.dy && !K.nbvx && !K.nbvy,
              "ns_jump_reset clears history & stale directional state");
        check(K.svx == 0.0 && K.svy == 0.0 && K.svz == 0.0, "ns_jump_reset zeros svx/svy/svz");
        check(K.off.has_value() && *K.off == 0.05, "ns_jump_reset preserves clock offset");
    }

    // 3. far_step
    {
        lg::FarPos fp;
        lg::FarOut o1 = lg::far_step(C, fp, 10.0, 10.0, 1000.0, 2000.0, 300.0, 45.0, 200.0, 0.0);
        check(fp.has && std::fabs(o1.x - 1040.0) < 1e-6 && std::fabs(o1.z - 210.0) < 1e-6,
              "far_step initializes at extrapolated remote pos - 90z");
        lg::FarOut o2 = lg::far_step(C, fp, 10.1, 10.0, 1020.0, 2000.0, 300.0, 50.0, 200.0, 0.0);
        check(o2.x > o1.x && o2.speed > 0.0, "far_step advances toward extrapolated remote pos");
    }

    // 4. #JG guard (15.0s per session/view safety cap)
    {
        lg::JgGate g;
        bool cap = false;
        check(lg::jg_hold(g, true, 1, 100.0, 15.0, &cap) && !cap, "#JG holds on start");
        check(lg::jg_hold(g, true, 1, 114.9, 15.0, &cap) && !cap, "#JG holds below 15s cap");
        check(!lg::jg_hold(g, true, 1, 115.0, 15.0, &cap) && cap, "#JG releases at 15s cap and logs once");
        check(!lg::jg_hold(g, true, 1, 116.0, 15.0, &cap) && !cap, "#JG stays released after cap without re-logging");
        // Clearing #JG resets gate
        check(!lg::jg_hold(g, false, 1, 117.0, 15.0, &cap) && !cap, "#JG cleared");
        check(lg::jg_hold(g, true, 1, 118.0, 15.0, &cap) && !cap, "#JG re-arms cleanly after clearing");
        // Session change resets cap
        check(!lg::jg_hold(g, true, 1, 134.0, 15.0, &cap) && cap, "#JG caps again at +15s");
        check(lg::jg_hold(g, true, 2, 135.0, 15.0, &cap) && !cap, "#JG resets cap on new session");
    }

    // 5. pupfar clamp
    {
        check(lg::clamp_pupfar(12500.0) == 11500.0, "pupfar clamps > 11500 to 11500");
        check(lg::clamp_pupfar(11500.0) == 11500.0, "pupfar preserves 11500");
        check(lg::clamp_pupfar(9500.0) == 9500.0, "pupfar preserves 9500");
        check(lg::clamp_pupfar(5000.0) == 5000.0, "pupfar preserves 5000");
        check(lg::clamp_pupfar(500.0) == 1500.0, "pupfar clamps < 1500 to 1500");
        check(lg::clamp_pupfar(std::numeric_limits<double>::quiet_NaN()) == 11500.0, "pupfar NaN falls back to 11500");
    }

    // 6. null_mesh asset grace logic
    {
        std::optional<double> nullAt;
        check(lg::null_mesh_step(nullAt, false, 10.0, 2.0) == lg::NullMeshAct::redress,
              "null_mesh triggers armor redress on first missing asset");
        check(nullAt && *nullAt == 10.0, "null_mesh records start timestamp");
        check(lg::null_mesh_step(nullAt, false, 11.9, 2.0) == lg::NullMeshAct::ok, "null_mesh waits during 2.0s grace");
        check(lg::null_mesh_step(nullAt, false, 12.0, 2.0) == lg::NullMeshAct::recycle,
              "null_mesh recycles at >= 2.0s without asset");
        check(lg::null_mesh_step(nullAt, true, 12.1, 2.0) == lg::NullMeshAct::ok && !nullAt.has_value(),
              "null_mesh clears timer once asset is valid");
    }

    // 7. Progressive pup_spawn poll schedule
    {
        double a = 100.0;
        check(std::fabs(lg::next_spawn_poll(a, 100.0) - 100.3) < 1e-6, "poll 1 at +0.3s");
        check(std::fabs(lg::next_spawn_poll(a, 100.3) - 100.6) < 1e-6, "poll 2 at +0.6s");
        check(std::fabs(lg::next_spawn_poll(a, 100.6) - 101.0) < 1e-6, "poll 3 at +1.0s");
        check(std::fabs(lg::next_spawn_poll(a, 101.0) - 101.5) < 1e-6, "poll 4 at +1.5s");
        check(std::fabs(lg::next_spawn_poll(a, 101.5) - 102.5) < 1e-6, "poll 5 at +1.0s thereafter");
        check(std::fabs(lg::next_spawn_poll(a, 102.5) - 103.5) < 1e-6, "poll 6 at +1.0s thereafter");
    }

    // 8. w2_parse (#7)
    {
        std::string h, f;
        check(lg::w2_parse("W2~86cf0ee8", h, f) && h == "86cf0ee8" && f.empty(),
              "w2_parse legacy W2~<hash> leaves fam empty");
        check(lg::w2_parse("W2~ar~86cf0ee8", h, f) && h == "86cf0ee8" && f == "ar", "w2_parse W2~ar~<hash> parses ar");
        check(lg::w2_parse("W2~pt~deadbeef", h, f) && h == "deadbeef" && f == "pt", "w2_parse W2~pt~<hash> parses pt");
        check(lg::w2_parse("W2~bh~cafe1234", h, f) && h == "cafe1234" && f == "bh", "w2_parse W2~bh~<hash> parses bh");
        check(lg::w2_parse("W2~sg~86cf0ee8", h, f) && h == "86cf0ee8" && f.empty(), "w2_parse rejects sg fam to empty");
        check(lg::w2_parse("W2~sr~86cf0ee8", h, f) && h == "86cf0ee8" && f.empty(), "w2_parse rejects sr fam to empty");
        check(!lg::w2_parse("W2~", h, f) && h.empty() && f.empty(), "w2_parse rejects empty hash");
        check(!lg::w2_parse("W2~ar~", h, f) && h.empty() && f.empty(), "w2_parse rejects empty hash after fam");
        check(!lg::w2_parse("W1~foo~bar", h, f) && h.empty() && f.empty(), "w2_parse rejects W1");
    }

    // 9. w_ext_tag / w_art / w_det (#16)
    {
        const std::string gun = "W1~/Game/SK_pm.SK_pm@@Wpn@Grip~st>Wpn>s>/Game/a.a>1,2,3,4,5,6,1,1,1";
        std::string s1 = gun + "~D/Game/det~A" + "M>/Game/art.art>>0,0,0,0,0,0,1,1,1";
        std::string a, d;
        check(lg::w_art(s1, a) && a == "M>/Game/art.art>>0,0,0,0,0,0,1,1,1", "w_art extracts ~A after ~D");
        check(lg::w_det(s1, d) && d == "/Game/det" && s1 == gun, "w_det extracts ~D leaving gun intact");

        std::string s2 = gun + "~A" + "M>/Game/art.art>>0,0,0,0,0,0,1,1,1~D/Game/det";
        check(lg::w_det(s2, d) && d == "/Game/det", "w_det extracts ~D before ~A");
        check(lg::w_art(s2, a) && a == "M>/Game/art.art>>0,0,0,0,0,0,1,1,1" && s2 == gun,
              "w_art extracts remaining ~A leaving gun intact");

        std::string s3 = "W1~~~A";
        check(lg::w_art(s3, a) && a.empty() && s3 == "W1~~", "w_art handles empty ~A on bare hands");
        std::string s4 = "W1~part~>Dfoo>1,2,3";
        check(!lg::w_ext_tag(s4, 'D', d) && s4 == "W1~part~>Dfoo>1,2,3", "w_ext_tag ignores D inside statics payload");
    }

    // 10. ArtVis codec (#16)
    {
        lg::ArtVis in;
        lg::ArtMesh m1;
        m1.skel = false;
        m1.path = "/Game/SM_Drops.SM_Drops";
        m1.mats = {"/Game/MI_Drops.MI_Drops", "", "/Game/MI_Glow.MI_Glow"};
        m1.tx = 1.25;
        m1.ty = -2.5;
        m1.tz = 3.75;
        m1.rp = 10.0;
        m1.ry = -20.0;
        m1.rr = 30.0;
        m1.sx = 1.1;
        m1.sy = 1.2;
        m1.sz = 1.3;
        lg::ArtMesh m2;
        m2.skel = true;
        m2.path = "/Game/SK_Artifact.SK_Artifact";
        lg::ArtVfx v1;
        v1.path = "/Game/NS_Drops.NS_Drops";
        v1.tz = 5.0;
        in.meshes.push_back(m1);
        in.meshes.push_back(m2);
        in.vfx.push_back(v1);

        std::string enc = lg::art_encode(in);
        check(enc.find('"') == std::string::npos && enc.find('\\') == std::string::npos &&
                  enc.find('~') == std::string::npos && enc.find('#') == std::string::npos,
              "ArtVis encode contains none of \", \\, ~, #");
        lg::ArtVis out = lg::art_decode(enc);
        check(out.meshes.size() == 2 && out.vfx.size() == 1, "ArtVis round-trip counts");
        check(!out.meshes[0].skel && out.meshes[0].path == m1.path && out.meshes[0].mats.size() == 3 &&
                  out.meshes[0].mats[0] == "/Game/MI_Drops.MI_Drops" && out.meshes[0].mats[1].empty() &&
                  out.meshes[0].mats[2] == "/Game/MI_Glow.MI_Glow" && std::fabs(out.meshes[0].tx - 1.25) < 0.02 &&
                  std::fabs(out.meshes[0].sx - 1.1) < 0.01,
              "ArtVis round-trip static mesh + mats + transform");
        check(out.meshes[1].skel && out.meshes[1].path == m2.path && out.meshes[1].mats.empty(),
              "ArtVis round-trip skeletal mesh");
        check(out.vfx[0].path == v1.path && std::fabs(out.vfx[0].tz - 5.0) < 0.02, "ArtVis round-trip vfx");

        check(lg::art_decode("M>/Game/a\"b>>0,0,0,0,0,0,1,1,1").meshes.empty(), "ArtVis rejects quote");
        check(lg::art_decode("M>/Game/a\\b>>0,0,0,0,0,0,1,1,1").meshes.empty(), "ArtVis rejects backslash");
        check(lg::art_decode("M>/Game/a~b>>0,0,0,0,0,0,1,1,1").meshes.empty(), "ArtVis rejects tilde");
        check(lg::art_decode("M>/Game/a#b>>0,0,0,0,0,0,1,1,1").meshes.empty(), "ArtVis rejects hash");

        lg::ArtVis bad;
        lg::ArtMesh bm;
        bm.path = "/Game/bad\"~#\\";
        bad.meshes.push_back(bm);
        check(lg::art_encode(bad).empty(), "ArtVis encode drops forbidden characters");
    }

    // 11. pa_art & pa_ov (#16)
    {
        const std::optional<std::string> art("M>/Game/a>>0,0,0,0,0,0,1,1,1");
        const lg::PaEnt *e = lg::pa_art(C, "idle", art);
        check(e && std::string(e->st) == "artidle" &&
                  std::string(e->rel).find("AS_tp_bh_ca_dalin_bolt_idle") != std::string::npos,
              "pa_art idle uses dalin_bolt_idle");
        check(lg::pa_art(C, "aidle", art) == e && lg::pa_art(C, "turnl", art) == e && lg::pa_art(C, "turnr", art) == e,
              "pa_art covers aidle/turnl/turnr");
        check(!lg::pa_art(C, "walk", art) && !lg::pa_art(C, "idle", std::nullopt),
              "pa_art walk or nullopt returns nullptr");
        g_paartmode = "echo";
        const lg::PaEnt *ee = lg::pa_art(C, "idle", art);
        check(ee && std::string(ee->st) == "dtidle" && std::string(ee->fam) == "echo",
              "pa_art paartmode=echo selects echo detector clip");
        g_paartmode = "dalin";
        g_paart = 0;
        check(!lg::pa_art(C, "idle", art), "pa_art paart=0 disabled");
        g_paart = 1;
        check(lg::pa_ov(C, "walk", "pt", std::optional<std::string>("/Game/det"), false, false, true).empty(),
              "pa_ov returns empty during artifact inspect");
    }

    // 12. Continuous-time mover sample filter, 60 Hz g>0.004, 128-slot history & 2 s p90 jitter ring, cap_over.
    {
        // 60 Hz (dt=0.0167 s): g=0.0167 must update K.T below the old 0.05 default.
        {
            lg::Mover K;
            double t = 10.0;
            for (int i = 0; i < 60; ++i)
            {
                lg::ns_hist(K, i * 10.0, 0.0, 0.0, t, t + 0.05, true);
                t += 1.0 / 60.0;
            }
            check(K.T.has_value() && *K.T < 0.025, "mover 60 Hz: g=0.0167 accepted and K.T converges below 25 ms");
            check(K.h.size() >= 50 && K.h.size() <= 128,
                  "mover 60 Hz: history ring retains >12 points over 1 s window");
        }
        // History ring caps at 128 entries and prunes points older than 1.0 s (min 12 pts).
        {
            lg::Mover K;
            double t = 100.0;
            for (int i = 0; i < 200; ++i)
            {
                lg::ns_hist(K, i * 5.0, 0.0, 0.0, t, t + 0.01, true);
                t += 0.005; // 200 Hz -> 200 pts span 1.0 s -> capped at 128.
            }
            check(K.h.size() == 128, "mover history ring: caps at 128 entries without heap vector growth");
            // Advance 2.0 s at 10 Hz -> older >1.0 s entries pruned while keeping >= 12 pts.
            for (int i = 0; i < 20; ++i)
            {
                t += 0.1;
                lg::ns_hist(K, (200 + i) * 5.0, 0.0, 0.0, t, t + 0.01, true);
            }
            check(K.h.size() >= 12 && K.h.size() <= 20, "mover history ring: prunes samples older than 1.0 s (min 12)");
        }
        // Continuous-time -expm1 offset decay at dt=1.0 s matches 1 - 0.98^10 (~0.1829) without overshoot.
        {
            lg::Mover K;
            lg::ns_hist(K, 0.0, 0.0, 0.0, 10.0, 10.0, true);
            // Offset starts at 0.0. One sample 1.0 s later with offset o=1.0 -> expected ~0.18293 (not old 0.02!).
            lg::ns_hist(K, 100.0, 0.0, 0.0, 11.0, 12.0, true);
            const double expected = 1.0 - std::pow(0.98, 10.0);
            check(K.off.has_value() && std::fabs(*K.off - expected) < 0.005,
                  "mover expm1 decay: dt=1.0 s offset step matches continuous-time 1 - 0.98^10");
        }
        // Exact 2 s p90 jitter quantile: 20% burst captured, isolated 5% spike rejected, >2 s spikes age out.
        {
            lg::Mover K;
            // Anchor baseline offset = 0.0 at t=10.0.
            lg::ns_hist(K, 0.0, 0.0, 0.0, 10.0, 10.0, true);
            // Push 2 jittered samples (o=0.10) + 7 quiet samples -> 2/10 = 20% -> p90 captures spike (~0.095).
            lg::ns_hist(K, 10.0, 0.0, 0.0, 10.05, 10.15, true);
            lg::ns_hist(K, 20.0, 0.0, 0.0, 10.10, 10.20, true);
            for (int i = 1; i <= 7; ++i)
            {
                const double ts = 10.10 + i * 0.05;
                lg::ns_hist(K, 20.0 + i * 10.0, 0.0, 0.0, ts, ts, true);
            }
            const double jit_burst = K.jit;
            // Advance > 2.1 s with clean zero-jitter samples -> old spikes age out completely.
            for (int i = 0; i < 12; ++i)
            {
                const double ts = 12.6 + i * 0.05;
                lg::ns_hist(K, 200.0 + i * 10.0, 0.0, 0.0, ts, ts, true);
            }
            const double jit_aged = K.jit;
            // Push 1 isolated spike followed by 19 clean samples (5% < 10%) -> exact p90 stays near 0.
            lg::ns_hist(K, 400.0, 0.0, 0.0, 13.30, 13.45, true);
            for (int i = 1; i <= 19; ++i)
            {
                const double ts = 13.30 + i * 0.05;
                lg::ns_hist(K, 400.0 + i * 10.0, 0.0, 0.0, ts, ts, true);
            }
            check(jit_burst >= 0.08 && jit_aged < 0.005 && K.jit < 0.005,
                  "mover jitter ring: 2 s p90 captures 20% burst, drops >2 s old spikes, ignores 5% outlier");
        }
        // cap_over non-reversing extrapolation preserved when av=true.
        {
            lg::Mover K;
            K.av = true;
            K.off = 0.0;
            K.T = 0.05;
            K.jit = 0.0;
            K.h.push_back({10.0, 0.0, 0.0, 0.0});
            K.h.push_back({10.1, 100.0, 0.0, 0.0});
            lg::NB nb;
            // D = 0.05 + 0.05 = 0.10; at now=10.35 -> rt=10.25 -> over=0.15 == cap_over=0.15 -> vx must clamp to 0.
            auto p_mid = lg::ns_path(C, nb, K, 10.25); // rt=10.15 -> over=0.05 < cap_over -> vx > 0
            auto p_cap = lg::ns_path(C, nb, K, 10.35); // rt=10.25 -> over=0.15 >= cap_over -> vx == 0, non-reversing
            auto p_far =
                lg::ns_path(C, nb, K, 10.50); // rt=10.40 -> clamped at cap_over, x == p_cap->x (never reverses)
            check(p_mid && p_cap && p_far && p_mid->vx > 0.0 && p_cap->vx == 0.0 &&
                      std::fabs(p_far->x - p_cap->x) < 1e-6 && p_far->x >= p_mid->x,
                  "mover cap_over: avatar extrapolation clamps monotonically without reversing");
        }
    }

    std::printf("r7b: %s (%d failures)\n", g_fails ? "FAIL" : "ALL PASS", g_fails);
    return g_fails ? 1 : 0;
}
