#include "../../src/s2n_wpn_logic.h"
#include "../../src/s2n_wref_logic.h"

#include <cmath>
#include <cstdio>
#include <string>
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
    explicit EqCaller(int c) : copy(c)
    {
    }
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

// Drives the create -> equip -> confirm sequence with the production decision
// helpers against a copy that registers a created item after regDelay seconds
// and whose native equip empties the hand when the item is not there yet.
struct SyncSim
{
    // copy state the sync reads
    bool made = false, pend = false;
    double madeAt = -100.0, at = -100.0;
    std::string hand;
    // engine behaviour
    double regDelay = 0.05;
    bool equipLands = true;
    // observations
    int ok = 0, fail = 0, created = 0, equips = 0, stripped = 0;
    double firstEquipAt = -1.0, createdAt = -1.0, okAt = -1.0, failAt = -1.0;
    std::string want = "rifle";

    int itemN(double now) const
    {
        return made && now - madeAt >= regDelay ? 1 : 0;
    }
    // One sync call at game time `now`, as wpn_step does.
    void tick(double now, bool countKnown = true)
    {
        const bool match = hand == want;
        const s2nwpn::Settle st = s2nwpn::sync_settle(match, pend, at, now);
        if (match)
        {
            if (st == s2nwpn::Settle::Ok)
            {
                ++ok;
                okAt = now;
            }
            pend = false;
            return;
        }
        if (st == s2nwpn::Settle::Timeout)
        {
            pend = false;
            ++fail;
            failAt = now;
        }
        if (pend || now - at < s2nwpn::kSyncGap)
            return;
        s2nwpn::IssueIn in;
        in.made = made;
        in.madeAt = madeAt;
        in.at = at;
        in.drawn = !hand.empty();
        in.now = now;
        if (countKnown && s2nwpn::issue_needs_count(in))
            in.itemN = itemN(now);
        switch (s2nwpn::sync_issue(in))
        {
        case s2nwpn::Issue::Gap:
        case s2nwpn::Issue::WaitItem:
        case s2nwpn::Issue::KeepDrawn:
            return;
        case s2nwpn::Issue::Create:
            made = true;
            madeAt = now;
            ++created;
            if (createdAt < 0)
                createdAt = now;
            return;
        case s2nwpn::Issue::Equip:
            break;
        }
        at = now;
        ++equips;
        if (firstEquipAt < 0)
            firstEquipAt = now;
        if (itemN(now) > 0)
        {
            if (equipLands)
                hand = want;
        }
        else
        {
            if (!hand.empty())
                ++stripped;
            hand.clear();
        }
        pend = true;
    }
};

// A fresh copy gets its item on one tick and the equip on a later one, and the
// confirm tick settles the pending equip into ok without any other trigger.
static void t_create_then_equip_then_confirm()
{
    SyncSim s;
    s.tick(10.0);
    CHECK(s.created == 1 && s.equips == 0, "the first tick only creates the item");
    s.tick(10.0);
    CHECK(s.equips == 0, "a repeat call in the same tick does not equip");
    s.tick(10.05);
    CHECK(s.equips == 0, "the equip waits out the split window");
    s.tick(10.12);
    CHECK(s.equips == 1 && s.firstEquipAt >= 10.1 && s.firstEquipAt > s.createdAt, "the equip runs on a later tick");
    CHECK(s.hand == "rifle" && s.pend && s.ok == 0, "the equip is pending until a tick confirms it");
    s.tick(10.17);
    CHECK(s.ok == 1 && !s.pend && s.fail == 0, "the confirm tick settles the pending equip");
    s.tick(10.2);
    s.tick(11.0);
    CHECK(s.ok == 1 && s.created == 1 && s.equips == 1, "a settled copy is neither re-created nor re-equipped");
}

// An equip the engine accepts but that never reaches the hand fails after the
// confirm window, and the next attempt waits out the gap without a new item.
static void t_unconfirmed_equip_times_out_then_retries()
{
    SyncSim s;
    s.equipLands = false;
    s.hand = "";
    double t = 20.0;
    s.tick(t);
    t += 0.1;
    s.tick(t);
    CHECK(s.equips == 1 && s.pend, "the equip was issued");
    const double issued = s.at;
    for (; t < issued + s2nwpn::kSyncCheck - 0.01; t += 0.25)
        s.tick(t);
    CHECK(s.fail == 0 && s.pend, "the equip is still pending inside the confirm window");
    s.tick(issued + s2nwpn::kSyncCheck);
    CHECK(s.fail == 1 && s.ok == 0, "an equip that never lands counts as one failure");
    CHECK(s.equips == 1, "the retry waits for the gap after the failed attempt");
    s.tick(issued + s2nwpn::kSyncGap + 0.01);
    CHECK(s.equips == 2 && s.created == 1, "the retry equips again without creating a second item");
}

// An equip issued before the item registers empties the hand. A drawn weapon
// is therefore kept while the inventory reports the item absent; an unreadable
// count equips as before.
static void t_drawn_weapon_kept_until_item_confirmed()
{
    s2nwpn::IssueIn in;
    in.made = true;
    in.madeAt = 10.0;
    in.at = -100.0;
    in.drawn = true;
    in.now = 10.5;
    in.itemN = 0;
    CHECK(s2nwpn::sync_issue(in) == s2nwpn::Issue::KeepDrawn, "a drawn weapon is kept while the item is absent");
    in.itemN = -1;
    CHECK(s2nwpn::sync_issue(in) == s2nwpn::Issue::Equip, "an unreadable count does not hold the drawn weapon");
    in.itemN = 1;
    CHECK(s2nwpn::sync_issue(in) == s2nwpn::Issue::Equip, "a confirmed item replaces the drawn weapon");
    in.drawn = false;
    in.itemN = -1;
    CHECK(s2nwpn::sync_issue(in) == s2nwpn::Issue::Equip, "an empty hand has nothing to lose");

    SyncSim s;
    s.hand = "other_gun";
    s.regDelay = 0.3;
    for (double t = 5.0; t < 5.29; t += 0.05)
        s.tick(t);
    CHECK(s.stripped == 0 && s.hand == "other_gun", "the drawn weapon survives while the item registers");
    for (double t = 5.3; t < 6.0; t += 0.05)
        s.tick(t);
    CHECK(s.hand == "rifle" && s.stripped == 0 && s.ok == 1, "the confirmed item then replaces it without a strip");

    SyncSim blind;
    blind.hand = "other_gun";
    for (double t = 5.0; t < 9.0; t += 0.05)
        blind.tick(t, false);
    CHECK(blind.hand == "rifle" && blind.equips == 1 && blind.ok == 1,
          "without a readable inventory the drawn weapon is replaced once the item exists");
}

// A created item that never shows up is created once more after the recreate
// window, never earlier and never while the count is unknown.
static void t_missing_item_recreated_once_per_window()
{
    s2nwpn::IssueIn in;
    in.made = true;
    in.madeAt = 10.0;
    in.drawn = true;
    in.itemN = 0;
    in.now = 10.0 + s2nwpn::kSyncRecreate - 0.1;
    CHECK(s2nwpn::sync_issue(in) == s2nwpn::Issue::KeepDrawn, "no second item inside the recreate window");
    in.now = 10.0 + s2nwpn::kSyncRecreate;
    CHECK(s2nwpn::sync_issue(in) == s2nwpn::Issue::Create, "a missing item is created again after the window");
    in.itemN = -1;
    CHECK(s2nwpn::sync_issue(in) != s2nwpn::Issue::Create, "an unknown count never stacks another item");
    CHECK(s2nwpn::issue_needs_count(in), "a created item past the split asks the inventory");
    in.now = 10.0 + s2nwpn::kSyncSplit - 0.01;
    CHECK(!s2nwpn::issue_needs_count(in), "no inventory query inside the split window");
    in.now = 10.0 + s2nwpn::kSyncSplit;
    in.at = in.now - 1.0;
    CHECK(!s2nwpn::issue_needs_count(in), "no inventory query while an attempt is cooling");
}

// The hands-mesh probe never runs on the tick a body is first seen, nor while
// an equip is pending, and waits a settle window after an attempt.
static void t_arm_probe_waits_for_the_equip()
{
    CHECK(!s2nwpn::arm_due(false, false, -100.0, 0.0, 50.0), "an untracked body is never probed");
    CHECK(!s2nwpn::arm_due(true, false, -100.0, 50.0, 50.0), "no probe on the first tick of a body");
    CHECK(!s2nwpn::arm_due(true, false, -100.0, 50.0, 51.9), "no probe inside the settle window");
    CHECK(s2nwpn::arm_due(true, false, -100.0, 50.0, 52.0),
          "a body that never needed an equip is probed after settling");
    CHECK(!s2nwpn::arm_due(true, true, 50.0, 40.0, 60.0), "a pending equip is not probed");
    CHECK(!s2nwpn::arm_due(true, false, 60.0, 40.0, 61.0), "the probe waits a settle window after the attempt");
    CHECK(s2nwpn::arm_due(true, false, 60.0, 40.0, 62.0), "the probe runs after the attempt has settled");
}

// The host publishes its main-hand slot after the idle-montage filter: a zero
// that does not hold for the hold window never leaves the host, so the copy's
// settle logic does not even see the pulse.
static void t_host_filter_swallows_pulses()
{
    s2nwpn::HostEqFilter f;
    bool held = false;
    CHECK(s2nwpn::host_eq_publish(f, 2, 0.0, &held) == 2 && !held, "an armed read publishes as it is");
    int zeros = 0, heldN = 0;
    for (int k = 0; k < 20; ++k)
    {
        const double t0 = 1.0 + 2.0 * k;
        // 0.33 s pulse sampled at 10 Hz: 0.0 .. 0.3 zero, 0.4 armed again.
        for (int s = 0; s < 4; ++s)
        {
            const int pub = s2nwpn::host_eq_publish(f, 0, t0 + 0.1 * s, &held);
            zeros += pub == 0;
            heldN += held;
        }
        zeros += s2nwpn::host_eq_publish(f, 2, t0 + 0.4, &held) == 0;
    }
    CHECK(zeros == 0, "20 idle pulses publish no zero, got %d", zeros);
    CHECK(heldN == 80, "every pulse sample was held, got %d", heldN);
    // End to end with the copy gate: the copy never changes.
    s2nwpn::HostEqFilter f2;
    s2nwpn::EqGate g;
    int copy = 2, acts = 0;
    for (int i = 0; i < 400; ++i)
    {
        const double t = 0.1 * i;
        const bool pulse = std::fmod(t, 2.0) < 0.35;
        const int pub = s2nwpn::host_eq_publish(f2, pulse ? 0 : 2, t);
        const s2nwpn::EqPick p = s2nwpn::eq_pick(g, pub, copy, true, true, t);
        if (p.act)
        {
            copy = p.eq;
            ++acts;
        }
    }
    CHECK(acts == 0 && copy == 2, "pulses filtered on the host never reach the copy (acts=%d)", acts);
}

static void t_host_filter_real_holster_and_draw()
{
    s2nwpn::HostEqFilter f;
    bool held = false;
    s2nwpn::host_eq_publish(f, 2, 0.0);
    CHECK(s2nwpn::host_eq_publish(f, 0, 1.0, &held) == 2 && held, "the first zero is held");
    CHECK(s2nwpn::host_eq_publish(f, 0, 1.0 + s2nwpn::kHostEqZeroHold - 0.01, &held) == 2 && held,
          "a zero shorter than the hold window is still held");
    CHECK(s2nwpn::host_eq_publish(f, 0, 1.0 + s2nwpn::kHostEqZeroHold, &held) == 0 && !held,
          "a zero that holds is a real holster");
    CHECK(s2nwpn::host_eq_publish(f, 0, 3.0, &held) == 0 && !held, "a holstered NPC keeps publishing zero");
    CHECK(s2nwpn::host_eq_publish(f, 3, 4.0, &held) == 3 && !held, "a draw publishes at once");
    CHECK(s2nwpn::host_eq_publish(f, 1, 4.1) == 1, "a slot change publishes at once");
    // An unreadable slot is passed through and does not arm or clear anything.
    CHECK(s2nwpn::host_eq_publish(f, -1, 4.2, &held) == -1 && !held, "an unreadable slot passes through");
    CHECK(s2nwpn::host_eq_publish(f, 0, 4.3, &held) == 1 && held, "the armed slot survives an unreadable sample");
    // Never armed: unarmed right away.
    s2nwpn::HostEqFilter n;
    CHECK(s2nwpn::host_eq_publish(n, 0, 0.0, &held) == 0 && !held, "an NPC that was never armed reads unarmed");
    // A zero run restarts when the slot comes back.
    s2nwpn::HostEqFilter r;
    s2nwpn::host_eq_publish(r, 2, 0.0);
    s2nwpn::host_eq_publish(r, 0, 1.0);
    s2nwpn::host_eq_publish(r, 2, 1.3);
    CHECK(s2nwpn::host_eq_publish(r, 0, 1.6, &held) == 2 && held, "a new zero run restarts the hold");
    CHECK(s2nwpn::host_eq_publish(r, 0, 1.6 + s2nwpn::kHostEqZeroHold - 0.01, &held) == 2,
          "the hold is counted from the new run, not the first");
}

// A held stage that timed out has nothing left to re-enter the sequence; the
// confirm driver asks again once the created item is old enough to be created
// anew, then at the attempt gap.
static void t_stale_created_item_is_revisited()
{
    using namespace s2nwpn;
    CHECK(!recreate_due(false, false, 0.0, -100.0, 100.0), "nothing made, nothing to revisit");
    CHECK(!recreate_due(true, true, 0.0, -100.0, 100.0), "a pending equip is settled by the pending path");
    CHECK(!recreate_due(true, false, 0.0, -100.0, kSyncRecreate - 0.01), "a young item is left alone");
    CHECK(recreate_due(true, false, 0.0, -100.0, kSyncRecreate), "an item old enough is revisited");
    CHECK(!recreate_due(true, false, 0.0, kSyncRecreate, kSyncRecreate + kSyncGap - 0.01),
          "revisits are spaced by the attempt gap");
    CHECK(recreate_due(true, false, 0.0, kSyncRecreate, kSyncRecreate + kSyncGap), "and repeat at the gap");
    // End to end: a drawn wrong weapon with an unconfirmed item is held for the stage, then re-created at the window.
    IssueIn in;
    in.made = true;
    in.madeAt = 0.0;
    in.drawn = true;
    in.itemN = 0;
    in.now = 3.5; // stage expired, nothing re-enters
    CHECK(sync_issue(in) == Issue::KeepDrawn, "the hold persists inside the recreate window");
    in.now = kSyncRecreate;
    CHECK(recreate_due(true, false, 0.0, -100.0, in.now) && sync_issue(in) == Issue::Create,
          "the revisit at the window re-creates the item");
}

// Ticks one copy through the empty-hand watch the way the per-tick driver
// does: the hand is empty until `fillAt` (negative: never).
struct HoldRun
{
    double since = -1.0;
    int stage = 0;
    double unarmedAt = -100.0;
    int readdAt = -1, unarmedAtTick = -1;
};
static HoldRun run_hold(double fillAt, double length, double step = 0.5)
{
    HoldRun r;
    int tick = 0;
    for (double t = 0.0; t <= length; t += step, ++tick)
    {
        if (r.stage == 2 && !s2nwpn::hold_unarmed_active(2, r.unarmedAt, t))
        {
            r.stage = 0;
            r.since = -1.0;
        }
        if (r.stage == 2)
            continue;
        const bool empty = fillAt < 0.0 || t < fillAt;
        r.since = s2nwpn::hold_track(r.since, empty, true, t);
        if (!empty)
            r.stage = 0;
        const s2nwpn::Hold h = s2nwpn::hold_step(r.since, r.stage, t);
        if (h == s2nwpn::Hold::Readd)
        {
            r.stage = 1;
            r.readdAt = tick;
        }
        else if (h == s2nwpn::Hold::Unarmed)
        {
            r.stage = 2;
            r.unarmedAt = t;
            r.unarmedAtTick = tick;
        }
    }
    return r;
}

static void t_empty_hand_watch_escalates()
{
    const HoldRun stuck = run_hold(-1.0, 30.0);
    CHECK(stuck.readdAt == (int)(s2nwpn::kHoldReadd / 0.5), "the item is added again after the readd window, tick %d",
          stuck.readdAt);
    CHECK(stuck.stage == 2 && stuck.unarmedAt >= s2nwpn::kHoldUnarmed && stuck.unarmedAt < s2nwpn::kHoldUnarmed + 1.0,
          "a hand that stays empty is set unarmed after the unarmed window, at %.1f", stuck.unarmedAt);
    const HoldRun healthy = run_hold(3.0, 60.0);
    CHECK(healthy.readdAt < 0 && healthy.stage == 0, "a copy that draws within seconds is never touched");
    const HoldRun late = run_hold(s2nwpn::kHoldReadd + 2.0, 60.0);
    CHECK(late.readdAt >= 0 && late.stage == 0 && late.unarmedAtTick < 0,
          "a draw after the readd leaves the copy armed (stage %d)", late.stage);
    const HoldRun again = run_hold(-1.0, s2nwpn::kHoldUnarmed + s2nwpn::kHoldUnarmedFor + 10.0);
    CHECK(again.stage == 1 && again.readdAt > (int)((s2nwpn::kHoldUnarmed + s2nwpn::kHoldUnarmedFor) / 0.5),
          "the sequence starts over after the unarmed hold lapses");
}

static void t_empty_hand_watch_tracking()
{
    CHECK(s2nwpn::hold_track(-1.0, true, true, 5.0) == 5.0, "an empty hand starts the run");
    CHECK(s2nwpn::hold_track(5.0, true, true, 9.0) == 5.0, "the run keeps its start");
    CHECK(s2nwpn::hold_track(5.0, false, true, 9.0) < 0.0, "a filled hand ends the run");
    CHECK(s2nwpn::hold_track(5.0, true, false, 9.0) < 0.0, "a lapse in observation (host holstered) ends the run");
    CHECK(s2nwpn::hold_step(-1.0, 0, 100.0) == s2nwpn::Hold::None, "no run, no action");
    CHECK(s2nwpn::hold_step(0.0, 0, s2nwpn::kHoldReadd - 0.1) == s2nwpn::Hold::None,
          "inside the window nothing happens");
    CHECK(s2nwpn::hold_step(0.0, 0, s2nwpn::kHoldReadd) == s2nwpn::Hold::Readd, "first action is the readd");
    CHECK(s2nwpn::hold_step(0.0, 1, s2nwpn::kHoldReadd + 1.0) == s2nwpn::Hold::None,
          "the unarmed step waits its window");
    CHECK(s2nwpn::hold_step(0.0, 1, s2nwpn::kHoldUnarmed) == s2nwpn::Hold::Unarmed, "second action is unarmed");
    CHECK(s2nwpn::hold_step(0.0, 2, 1000.0) == s2nwpn::Hold::None, "an unarmed copy is not acted on again");
    CHECK(s2nwpn::hold_unarmed_active(2, 10.0, 10.0 + s2nwpn::kHoldUnarmedFor - 1.0), "the hold lasts its window");
    CHECK(!s2nwpn::hold_unarmed_active(2, 10.0, 10.0 + s2nwpn::kHoldUnarmedFor), "the hold lapses");
    CHECK(!s2nwpn::hold_unarmed_active(1, 10.0, 11.0), "only the unarmed stage holds");
}

int main()
{
    t_empty_hand_watch_escalates();
    t_empty_hand_watch_tracking();
    t_host_filter_swallows_pulses();
    t_host_filter_real_holster_and_draw();
    t_stale_created_item_is_revisited();
    t_create_then_equip_then_confirm();
    t_unconfirmed_equip_times_out_then_retries();
    t_drawn_weapon_kept_until_item_confirmed();
    t_missing_item_recreated_once_per_window();
    t_arm_probe_waits_for_the_equip();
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
