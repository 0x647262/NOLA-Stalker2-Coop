#include "../../src/s2n_wpn_logic.h"
#include "../../src/s2n_wref_logic.h"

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
// contextual idle must not make both hand writers take turns: neither sample
// settles, so the copy is never touched.
static void t_oscillation_never_acts()
{
    s2nwpn::EqGate g;
    int copy = 2, acts = 0;
    double t = 0.0;
    for (int i = 0; i < 30; ++i, t += 0.3)
    {
        const int host = (i % 2) ? 2 : 0;
        const s2nwpn::EqPick p = s2nwpn::eq_pick(g, host, copy, true, true, t);
        if (!p.act)
            continue;
        copy = p.eq;
        ++acts;
    }
    CHECK(acts == 0, "an oscillating host never changes the copy, got %d changes", acts);
    CHECK(copy == 2, "copy keeps its weapon, got %d", copy);
}

// The host idle montage reads as unarmed for ~0.33 s every ~2 s while the NPC
// keeps its weapon. Fed at every change and at the poll cadence, the copy must
// never holster or redraw.
static void t_idle_pulse_never_toggles()
{
    s2nwpn::EqGate g;
    const int copy = 2;
    int acts = 0;
    auto feed = [&](int host, double t) { acts += s2nwpn::eq_pick(g, host, copy, true, true, t).act ? 1 : 0; };
    feed(2, 0.0);
    feed(2, 1.3); // the drawn slot settles
    CHECK(g.stable == 2, "the drawn slot settles");
    for (int k = 0; k < 8; ++k)
    {
        const double t0 = 2.0 * k + 2.0;
        feed(0, t0);        // pulse starts (change sample)
        feed(0, t0 + 0.2);  // mid-pulse poll
        feed(2, t0 + 0.33); // pulse ends
        feed(2, t0 + 1.9);  // next poll
    }
    CHECK(acts == 0, "0.33 s 2->0->2 pulses never act, got %d", acts);
    CHECK(g.stable == 2, "the settled slot survives the pulses, got %d", g.stable);
}

// Models combat_tick's real cadence: the gate runs on a changed slot or when
// eq_poll_due says so, never on synthetic polls.
struct EqCaller
{
    s2nwpn::EqGate g;
    int eqSeen = -1;
    double eqAt = -1000.0;
    int copy;
    int acts = 0;
    double lastActAt = -1.0;
    explicit EqCaller(int c) : copy(c) {}
    void tick(int host, double now)
    {
        const bool changed = host != eqSeen;
        if (!s2nwpn::eq_poll_due(g, host, changed, now - eqAt))
            return;
        eqAt = now;
        eqSeen = host;
        const s2nwpn::EqPick p = s2nwpn::eq_pick(g, host, copy, true, true, now);
        if (p.act)
        {
            copy = p.eq;
            ++acts;
            lastActAt = now;
        }
    }
};

// A fresh copy of an NPC whose idle montage reads unarmed for 0.33 s every 2 s
// must settle on the drawn slot once and then never toggle.
static void t_fresh_copy_of_pulsing_npc_settles()
{
    EqCaller c(0);
    for (int i = 0; i < 400; ++i)
    {
        const double t = i * 0.05;
        const double ph = t - 2.0 * static_cast<int>(t / 2.0);
        c.tick(ph >= 1.67 ? 0 : 2, t);
    }
    CHECK(c.copy == 2, "the copy ends drawn, got %d", c.copy);
    CHECK(c.acts == 1, "exactly one hand change for the whole pulsing run, got %d", c.acts);
}

// A real holster must land near the holster window, not at the idle cadence.
static void t_real_holster_latency()
{
    EqCaller c(2);
    for (int i = 0; i <= 200; ++i)
        c.tick(2, i * 0.05);
    CHECK(c.acts == 0, "a settled drawn copy is untouched");
    for (int i = 0; i <= 100; ++i)
        c.tick(0, 10.0 + i * 0.05);
    CHECK(c.copy == 0 && c.acts == 1, "a sustained unarmed host holsters the copy");
    CHECK(c.lastActAt >= 10.8 && c.lastActAt <= 11.1, "holster lands near 0.8 s, got %.2f", c.lastActAt - 10.0);
}

// An unarmed report that outlasts the holster window still holsters, and the
// matching redraw waits for its own settle and the cool window.
static void t_sustained_unarmed_holsters()
{
    s2nwpn::EqGate g;
    int copy = 2;
    s2nwpn::eq_pick(g, 2, copy, true, true, 0.0);
    s2nwpn::eq_pick(g, 2, copy, true, true, 1.3);
    s2nwpn::EqPick p = s2nwpn::eq_pick(g, 0, copy, true, true, 10.0);
    CHECK(!p.act, "the first unarmed sample waits for confirmation");
    p = s2nwpn::eq_pick(g, 0, copy, true, true, 10.79);
    CHECK(!p.act, "the holster window is inclusive of 0.8 s");
    p = s2nwpn::eq_pick(g, 0, copy, true, true, 10.8);
    CHECK(p.act && p.eq == 0 && !p.draw, "a sustained unarmed report holsters after the holster window");
    copy = p.eq;
    p = s2nwpn::eq_pick(g, 2, copy, true, true, 11.0);
    CHECK(!p.act, "a redraw does not follow an unarmed report at once");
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
    CHECK(!p.act, "unarmed waits for the holster window");
    p = s2nwpn::eq_pick(g, 0, 2, true, true, 0.9);
    CHECK(p.act && p.eq == 0, "a settled unarmed report applies");
    p = s2nwpn::eq_pick(g, 0, 2, true, true, 1.5);
    CHECK(!p.act, "a repeated request waits out the cool window");
    p = s2nwpn::eq_pick(g, 0, 2, true, true, 3.5);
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
    CHECK(!p.act, "a fresh unarmed host sample does not holster at once");
    p = s2nwpn::eq_pick(g, 0, copy, true, true, 0.9);
    CHECK(p.act && p.eq == 0, "an unarmed host sample holsters once it holds");
    copy = p.eq;
    p = s2nwpn::eq_pick(g, 0, copy, true, true, 1.3);
    CHECK(!p.act && g.stable == 0, "the unarmed slot settles without a second hand change");
    for (double t = 1.5; t < 2.7; t += 0.3)
    {
        const s2nwpn::EqPick b = s2nwpn::eq_pick(g, 2, copy, true, true, t);
        CHECK(!b.act && b.eq != 2, "a sample inside its settle window never redraws the copy");
    }
    p = s2nwpn::eq_pick(g, 2, copy, true, true, 3.5);
    CHECK(p.act && p.eq == 2, "the settled drawn sample applies after the cool window");
}

// A removed entity must not carry its stale cooldown into the next life of
// the same uid: the map reset starts a fresh gate.
static void t_gate_reset_clears_cooldown()
{
    std::unordered_map<int32_t, s2nwpn::EqGate> m;
    s2nwpn::eq_pick(m[5], 0, 2, true, true, 0.0);
    s2nwpn::EqPick p = s2nwpn::eq_pick(m[5], 0, 2, true, true, 0.9);
    CHECK(p.act && p.eq == 0, "the first settled unarmed request applies");
    p = s2nwpn::eq_pick(m[5], 0, 2, true, true, 1.0);
    CHECK(!p.act, "the shared cooldown blocks an immediate repeat");
    m.clear();
    s2nwpn::eq_pick(m[5], 0, 2, true, true, 1.0);
    p = s2nwpn::eq_pick(m[5], 0, 2, true, true, 1.9);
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

// The holster settle only governs live equip sync: a copy that dies while the
// gate is still confirming an unarmed sample is stripped at once, because the
// strip decision reads the copy and never the gate.
static void t_death_strip_ignores_holster_settle()
{
    s2nwpn::EqGate g;
    CHECK(!s2nwpn::eq_pick(g, 0, 2, true, true, 0.0).act, "the unarmed sample is still settling");
    s2nwpn::StripGate sg;
    sg.spawned = true;
    sg.equipped = true;
    sg.age = 3.0;
    CHECK(s2nwpn::strip_needed(sg), "death strips an equipped copy while the holster gate is still settling");
}

// WRef validation with serial 0 (the engine never allocates a weak serial for
// most actors and the UE4SS allocator faults): the index, name and flags carry
// the check.
static void t_wref_zero_serial()
{
    using namespace s2nwref;
    const int32_t held = 0;
    SlotObs slot;
    slot.sameObj = true;
    slot.serial = 0;
    ObjObs obj;
    obj.hasClass = true;
    obj.nameEq = true;
    CHECK(slot_ok(held, slot) && obj_ok(obj), "the same live object is accepted with serial 0");

    ObjObs renamed = obj;
    renamed.nameEq = false;
    CHECK(slot_ok(held, slot) && !obj_ok(renamed), "a recycled slot reusing the address under a new FName is rejected");

    ObjObs dying = obj;
    dying.dead = true;
    CHECK(!obj_ok(dying), "an object flagged pending-kill or garbage is rejected");
    ObjObs noClass = obj;
    noClass.hasClass = false;
    CHECK(!obj_ok(noClass), "an object without a class is rejected");

    SlotObs flagged = slot;
    flagged.dead = true;
    CHECK(!slot_ok(held, flagged), "a slot with a dead internal flag is rejected");
    SlotObs moved = slot;
    moved.sameObj = false;
    CHECK(!slot_ok(held, moved), "a slot that now holds another pointer is rejected");

    SlotObs bumped = slot;
    bumped.serial = 7;
    CHECK(slot_ok(held, bumped), "a zero held serial does not depend on the slot serial");
    CHECK(slot_ok(7, bumped), "a matching non-zero serial is accepted");
    bumped.serial = 8;
    CHECK(!slot_ok(7, bumped), "a changed non-zero serial is rejected");
}

int main()
{
    t_oscillation_never_acts();
    t_idle_pulse_never_toggles();
    t_sustained_unarmed_holsters();
    t_fresh_copy_of_pulsing_npc_settles();
    t_real_holster_latency();
    t_draw_settles_and_syncs();
    t_shared_cool_window();
    t_unknown_and_agreement();
    t_gate_holds_unarmed_over_bounce();
    t_gate_reset_clears_cooldown();
    t_strip_policy();
    t_death_strip_ignores_holster_settle();
    t_wref_zero_serial();
    if (g_fail)
    {
        std::printf("test_nat_wpn: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("test_nat_wpn: ok\n");
    return 0;
}
