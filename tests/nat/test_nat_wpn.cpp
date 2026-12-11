#include "../../src/s2n_wpn_logic.h"

#include <cstdio>
#include <unordered_map>

static int g_fail = 0;
#define CHECK(c, ...)                                                                                                  \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL %s:%d ", __FILE__, __LINE__);                                                            \
            std::printf(__VA_ARGS__);                                                                                  \
            std::printf("\n");                                                                                         \
            ++g_fail;                                                                                                  \
        }                                                                                                              \
    } while (0)

// A host that alternates between unarmed and a drawn slot while it plays a
// contextual idle must not make both hand writers take turns: the copy ends
// holstered and is never re-drawn while neither sample settles.
static void t_oscillation_holster_wins()
{
    s2nwpn::EqGate g;
    int copy = 2, to0 = 0, to2 = 0;
    double t = 0.0;
    for (int i = 0; i < 30; ++i, t += 0.3)
    {
        const int host = (i % 2) ? 2 : 0;
        const s2nwpn::EqPick p = s2nwpn::eq_pick(g, host, copy, true, true, t);
        if (!p.act)
            continue;
        CHECK(p.eq == 0, "oscillation only holsters, got eq=%d at t=%.1f", p.eq, t);
        copy = p.eq;
        ++(p.eq == 0 ? to0 : to2);
    }
    CHECK(to0 == 1, "one holster for the whole oscillation, got %d", to0);
    CHECK(to2 == 0, "no redraw while the host oscillates, got %d", to2);
    CHECK(copy == 0, "copy stays holstered, got %d", copy);
}

// A draw needs the sample to hold for the settle window; the copy agrees with a
// stable slot and only the missing anim mesh re-issues the draw, once per cool.
static void t_draw_settles_and_syncs()
{
    s2nwpn::EqGate g;
    int copy = 0;
    s2nwpn::EqPick p = s2nwpn::eq_pick(g, 2, copy, false, true, 0.0);
    CHECK(!p.act, "a fresh draw sample does not act immediately");
    p = s2nwpn::eq_pick(g, 2, copy, false, true, 1.3);
    CHECK(p.act && p.eq == 2 && !p.draw, "settled draw changes the slot");
    copy = 2;
    p = s2nwpn::eq_pick(g, 2, copy, false, true, 1.6);
    CHECK(!p.act, "draw sync waits for the cool window");
    p = s2nwpn::eq_pick(g, 2, copy, false, true, 4.0);
    CHECK(p.act && p.eq == 2 && p.draw, "missing anim mesh re-issues one draw after the cool window");
    p = s2nwpn::eq_pick(g, 2, copy, true, true, 4.1);
    CHECK(!p.act, "a copy that agrees with a drawn anim mesh is done");
}

// Both writers share the gate: an action to one slot blocks the opposite slot
// until the cool window has passed.
static void t_shared_cool_window()
{
    s2nwpn::EqGate g;
    s2nwpn::EqPick p = s2nwpn::eq_pick(g, 0, 2, true, true, 0.0);
    CHECK(p.act && p.eq == 0, "unarmed is applied at once");
    p = s2nwpn::eq_pick(g, 0, 2, true, true, 1.5);
    CHECK(!p.act, "a repeated request waits out the cool window");
    p = s2nwpn::eq_pick(g, 0, 2, true, true, 2.6);
    CHECK(p.act && p.eq == 0, "the same request applies after the cool window");
}

static void t_unknown_and_agreement()
{
    s2nwpn::EqGate g;
    CHECK(!s2nwpn::eq_pick(g, -1, 2, true, true, 0.0).act, "unknown host slot never acts");
    CHECK(!s2nwpn::eq_pick(g, 4, 2, true, true, 0.0).act, "out-of-range host slot never acts");
    CHECK(s2nwpn::eq_need(-1, 2) < 0, "unknown slot needs nothing");
    CHECK(s2nwpn::eq_need(3, 3) < 0, "matching slot needs nothing");
    CHECK(s2nwpn::eq_need(3, 2) == 3, "differing slot follows the host");
}

// The writers must follow the gated slot, not the raw host sample: while the
// last settled slot is unarmed, a drawn sample inside its settle window must
// never be applied to the copy.
static void t_gate_holds_unarmed_over_bounce()
{
    s2nwpn::EqGate g;
    int copy = 2;
    s2nwpn::EqPick p = s2nwpn::eq_pick(g, 0, copy, true, true, 0.0);
    CHECK(p.act && p.eq == 0, "an unarmed host sample holsters at once");
    copy = p.eq;
    p = s2nwpn::eq_pick(g, 0, copy, true, true, 1.3);
    CHECK(!p.act && g.stable == 0, "the unarmed slot settles without a second hand change");
    for (double t = 1.5; t < 2.7; t += 0.3)
    {
        const s2nwpn::EqPick b = s2nwpn::eq_pick(g, 2, copy, true, true, t);
        CHECK(!b.act && b.eq != 2, "a sample inside its settle window never redraws the copy");
    }
    p = s2nwpn::eq_pick(g, 2, copy, true, true, 2.8);
    CHECK(p.act && p.eq == 2, "the settled drawn sample applies after the cool window");
}

// A removed entity must not carry its stale cooldown into the next life of
// the same uid: the map reset starts a fresh gate.
static void t_gate_reset_clears_cooldown()
{
    std::unordered_map<int32_t, s2nwpn::EqGate> m;
    s2nwpn::EqPick p = s2nwpn::eq_pick(m[5], 0, 2, true, true, 0.0);
    CHECK(p.act && p.eq == 0, "the first unarmed request applies");
    p = s2nwpn::eq_pick(m[5], 0, 2, true, true, 0.5);
    CHECK(!p.act, "the shared cooldown blocks an immediate repeat");
    m.clear();
    p = s2nwpn::eq_pick(m[5], 0, 2, true, true, 0.5);
    CHECK(p.act && p.eq == 0, "a cleared map starts with a fresh cooldown");
}

// A death strip only makes sense for a spawned copy the weapon sync equipped:
// mutants have no main-hand slot, and a copy killed in its first frame never
// received the item the client would have to holster.
static void t_strip_policy()
{
    s2nwpn::StripGate g;
    g.equipped = true;
    g.age = 5.0;
    CHECK(!s2nwpn::strip_needed(g), "a native actor is never stripped by the copy policy");
    g.spawned = true;
    g.mutant = true;
    CHECK(!s2nwpn::strip_needed(g), "a mutant has no main-hand weapon to strip");
    g.mutant = false;
    g.age = 0.001;
    CHECK(!s2nwpn::strip_needed(g), "a copy killed in its spawn frame is not stripped");
    g.age = 0.249;
    CHECK(!s2nwpn::strip_needed(g), "the fresh-copy window is exclusive");
    g.age = 0.25;
    CHECK(s2nwpn::strip_needed(g), "a copy past the fresh window is stripped");
    g.equipped = false;
    CHECK(!s2nwpn::strip_needed(g), "a spawned copy the sync never equipped has nothing to strip");
    g.equipped = true;
    g.age = 10.0;
    CHECK(s2nwpn::strip_needed(g), "an equipped human copy that lived then died is stripped");
    CHECK(s2nwpn::strip_needed(g, 0.0), "a zero fresh window only requires the sync evidence");
}

int main()
{
    t_oscillation_holster_wins();
    t_draw_settles_and_syncs();
    t_shared_cool_window();
    t_unknown_and_agreement();
    t_gate_holds_unarmed_over_bounce();
    t_gate_reset_clears_cooldown();
    t_strip_policy();
    if (g_fail)
    {
        std::printf("test_nat_wpn: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("test_nat_wpn: ok\n");
    return 0;
}
