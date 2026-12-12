// Delayed MV state ring, body gate predicate and the sprint clip fallback.
#include "s2m_bodies_logic.h"

#include <cstdio>
#include <map>
#include <string>

namespace lg = m01::lg;

static std::map<std::string, double> g_fl;
static double FL(const char *k, double d)
{
    auto it = g_fl.find(k);
    return it == g_fl.end() ? d : it->second;
}
static std::string FS(const char *)
{
    return "nil";
}
static void LOG(const std::string &)
{
}
static const lg::Ctx C{&FL, &FS, &LOG};

static int fails = 0;
static void check(bool ok, const char *what)
{
    if (!ok)
    {
        ++fails;
        std::printf("FAIL %s\n", what);
    }
}

static lg::MvRec rec(double t, const char *mv, std::optional<double> yaw = std::nullopt)
{
    return lg::mv_rec(t, lg::mv_parse(mv), yaw);
}
static std::string act_of(const lg::MvRec *r)
{
    return r ? lg::mv_unrec(*r).act.value_or("") : std::string("<null>");
}

static void test_round_trip()
{
    const char *full = "0,1,0,3,rv12";
    lg::Mv a = lg::mv_parse(full), b = lg::mv_unrec(rec(1.0, full));
    check(a.c == b.c && a.a == b.a && a.f == b.f && a.l == b.l && a.act == b.act && b.act == "rv12",
          "ring: act token and lean code survive the compact record");
    lg::Mv s1 = lg::mv_parse("1,0"), s2 = lg::mv_unrec(rec(1.0, "1,0"));
    check(s1.c == s2.c && s1.a == s2.a && s1.f == s2.f && !s2.l && !s2.act, "ring: a short state stays short");
    check(!lg::mv_unrec(rec(1.0, "garbage")).c, "ring: an unparsable string stays unparsable");
    lg::Mv fl = lg::mv_unrec(rec(1.0, "0,0,0,4"));
    check(lg::mv_flash(fl), "ring: the flashlight bit in the lean code survives");
    const char *tok8 = "0,0,0,0,zab1c123";
    lg::Mv z = lg::mv_unrec(rec(1.0, tok8));
    check(z.act && *z.act == "zab1c123" && z.act == lg::mv_parse(tok8).act, "ring: an 8-char custom token fits");
}

static void test_ring()
{
    lg::MvRing R;
    check(R.at(5.0) == nullptr, "ring: empty ring answers nothing");
    R.push(rec(0.0, "0,0,0"));
    R.push(rec(1.0, "0,0,0,0,rv12"));
    R.push(rec(1.5, "1,0,0"));
    const double D = 0.3;
    check(act_of(R.at(1.1 - D)).empty(), "ring: the action token is not shown before its delayed time");
    check(act_of(R.at(1.1)) == "rv12", "ring: with no delay the newest state is read");
    check(act_of(R.at(1.4 - 0.0)) == "rv12" && lg::mv_unrec(*R.at(1.6)).c == "1",
          "ring: zero delay equals the newest state");
    check(act_of(R.at(1.4 - D)) == "rv12", "ring: the token appears once its delayed time arrives");
    check(act_of(R.at(-3.0)).empty() && lg::mv_unrec(*R.at(-3.0)).c == "0",
          "ring: a query before the first entry clamps to the oldest");

    // a repeated identical state inside the gap adds nothing; a changed one is always kept
    lg::MvRing G;
    G.push(rec(0.0, "0,0,0"));
    G.push(rec(0.02, "0,0,0"));
    check(G.n == 1, "ring: an identical state inside the minimum gap is dropped");
    G.push(rec(0.03, "1,0,0"));
    check(G.n == 2, "ring: a changed state is kept at once");
    G.push(rec(0.20, "1,0,0"));
    check(G.n == 3, "ring: an unchanged state is kept again after the gap (yaw keeps moving)");

    // wrap: capacity is bounded and the oldest entry goes first
    lg::MvRing W;
    for (int i = 0; i < 200; i++)
        W.push(rec(i * 0.1, (i & 1) ? "1,0,0" : "0,0,0", double(i)));
    check(W.n == lg::MvRing::kCap && W.back()->t > 19.8, "ring: wraps at capacity keeping the newest");
    check(W.at(0.0)->t > 14.0, "ring: a query older than the ring clamps to its oldest kept entry");
    check(W.at(10.0 + 9.95)->yaw && *W.at(10.0 + 9.95)->yaw == 199.0 - 0, "ring: the yaw travels with the state");

    // a clock that goes backwards restarts the timeline instead of mixing two
    lg::MvRing T;
    T.push(rec(100.0, "0,0,0"));
    T.push(rec(100.5, "1,0,0"));
    T.push(rec(3.0, "0,1,0"));
    check(T.n == 1 && T.back()->t == 3.0, "ring: a timestamp that goes backwards clears the ring");
    T.clear();
    check(T.n == 0 && T.at(1.0) == nullptr, "ring: clear empties it");
}

static void test_gate()
{
    check(!lg::gate_pass(1.0, false), "gate: bodysafe on and gate closed blocks");
    check(lg::gate_pass(1.0, true), "gate: bodysafe on and gate open passes");
    check(lg::gate_pass(0.0, false), "gate: bodysafe off never blocks");
    check(lg::gate_pass(0.0, true), "gate: bodysafe off and gate open passes");
}

static void test_sprint()
{
    auto load = [](const lg::PaEnt &) { return true; };
    auto pick = [&](const char *st, const char *fam) { return lg::pa_clip(C, st, fam, load); };
    auto is_ar_sprint = [](const std::optional<lg::ClipPick> &p) {
        return p && p->e && std::string(p->e->rel).find("AS_tp_ar_combat_sprint_fwd") != std::string::npos;
    };
    check(is_ar_sprint(pick("sprint", "ar")), "sprint: the assault-rifle row is used for its own family");
    check(is_ar_sprint(pick("sprint", "bh")), "sprint: a bare-hands sprint uses the rifle clip");
    check(is_ar_sprint(pick("sprint", "pt")), "sprint: a pistol sprint uses the rifle clip");
    g_fl["pasprintany"] = 0;
    auto off = pick("sprint", "bh");
    check(off && off->st == "run" && !is_ar_sprint(off), "sprint: with the flag off the run fallback is unchanged");
    g_fl.clear();

    auto run = pick("run", "bh");
    check(run && run->st == "run" && std::string(run->e->rel).find("AS_tp_bh_run") != std::string::npos,
          "sprint: run for bare hands keeps its own clip");
    check(!is_ar_sprint(pick("walk", "bh")) && !is_ar_sprint(pick("idle", "pt")), "sprint: other states are untouched");

    // a clip that fails to load still falls back to run
    auto refuse_sprint = [](const lg::PaEnt &e) { return std::string(e.st) != "sprint"; };
    auto fb = lg::pa_clip(C, "sprint", "bh", refuse_sprint);
    check(fb && fb->st == "run", "sprint: an unloadable sprint clip still ends on the run clip");
}

int main()
{
    test_round_trip();
    test_ring();
    test_gate();
    test_sprint();
    std::printf("mvring: %s\n", fails ? "FAIL" : "ok");
    return fails ? 1 : 0;
}
