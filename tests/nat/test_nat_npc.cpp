#include "../../src/s2n_nat_api.h"
#include "../../src/s2r_bin.h"

#include <cmath>
#include <cstdio>

static int fails = 0;
#define CHECK(c, m)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            std::printf("FAIL %d: %s\n", __LINE__, m);                                                                 \
            ++fails;                                                                                                   \
        }                                                                                                              \
        else                                                                                                           \
            std::printf("PASS %s\n", m);                                                                               \
    } while (0)

// Mirrors the client spawn decision: the dialog-enabled copy is only chosen for
// ambient talkers that are not vendors, quest givers or mutants.
static bool want_talk_copy(uint32_t fl, bool vend, bool quest, bool mutant)
{
    return s2nat::talk_copy_wanted((fl & s2nat::kHostTalkable) != 0, vend, quest, mutant);
}

static void test_standup_hold()
{
    CHECK(s2nat::kZombieStandUpHold >= 2.5 && s2nat::kZombieStandUpHold <= 3.5,
          "stand-up hold sits in the 2.5-3.5 s window");
    const double now = 100.0;
    const double until = now + s2nat::kZombieStandUpHold;
    CHECK(s2nat::npc_motion_hold(now, until), "motion is held right after the revive");
    CHECK(s2nat::npc_motion_hold(until - 0.01, until), "motion is held up to the last hold tick");
    CHECK(!s2nat::npc_motion_hold(until, until), "motion resumes on the hold deadline");
    CHECK(!s2nat::npc_motion_hold(until + 5.0, until), "motion stays free after the hold");
    CHECK(!s2nat::npc_motion_hold(now, -100.0), "no hold when the window is unset");
}

static void test_revive_snap()
{
    CHECK(!s2nat::zombie_revive_snap(0.0, 0.0, 0.0), "a revive on the spot keeps the copy planted");
    CHECK(!s2nat::zombie_revive_snap(100.0, -80.0, 40.0), "a small revive offset stays in place");
    CHECK(s2nat::zombie_revive_snap(300.0, 0.0, 0.0), "a revive a room away snaps the copy");
    CHECK(s2nat::zombie_revive_snap(-200.0, 200.0, 0.0), "the horizontal radius applies on both axes");
    CHECK(!s2nat::zombie_revive_snap(0.0, 0.0, s2nat::kZombieReviveSnapZ),
          "a revive exactly at the vertical limit is not a snap");
    CHECK(s2nat::zombie_revive_snap(0.0, 0.0, s2nat::kZombieReviveSnapZ + 1.0), "a floor apart snaps the copy");
    CHECK(s2nat::zombie_revive_snap(0.0, 0.0, -s2nat::kZombieReviveSnapZ - 1.0), "the vertical limit is symmetric");
}

static void test_no_impulse_kill()
{
    CHECK(s2nat::kill_needs_no_impulse(true, 0.0), "a still mutant still skips the death impulse");
    CHECK(s2nat::kill_needs_no_impulse(false, 900.0), "a 900 cm/s lunge is damped before the ragdoll");
    CHECK(!s2nat::kill_needs_no_impulse(false, 100.0), "a standing humanoid keeps the normal ragdoll kick");
    CHECK(!s2nat::kill_needs_no_impulse(false, s2nat::kNoImpulseSpeed),
          "the damp threshold is exclusive: a walk is not a lunge");
    CHECK(s2nat::kill_needs_no_impulse(false, s2nat::kNoImpulseSpeed + 1.0), "just over the threshold counts");
}

static void test_talkable_flag()
{
    const uint32_t bit = s2nat::kHostTalkable;
    CHECK(bit == (1u << 20), "kHostTalkable is bit 20");
    CHECK((bit & (bit - 1u)) == 0, "kHostTalkable is a single bit");
    const uint32_t taken[] = {
        s2r::bin::kFlAlive,
        s2r::bin::kFlCrouch,
        s2r::bin::kFlAim,
        s2r::bin::kFlShoot,
        s2r::bin::kFlThreat,
        s2r::bin::kFlRun,
        s2r::bin::kFlMut,
        s2r::bin::kFlZombie,
        s2r::bin::kFlZombFake,
        s2r::bin::kFlHidden,
        1u << 5,
        1u << 6,
        1u << 11,
        1u << 12,
        1u << 13,
        1u << 16,
        1u << 17,
        1u << 18,
        1u << 19,
    };
    for (uint32_t t : taken)
        CHECK((bit & t) == 0, "kHostTalkable does not collide with a published NPC flag bit");
    // The wire carries fl as a full uint32, so the bit survives the reused
    // alive row: everything the client keys off stays clean.
    const uint32_t row = s2r::bin::kFlAlive | bit;
    CHECK((row & s2r::bin::kFlAlive) != 0, "a talkable alive row still reads alive");
    CHECK((row & s2r::bin::kFlZombie) == 0 && (row & s2r::bin::kFlMut) == 0, "talkable does not read as mutant/zombie");
    CHECK((row & s2r::bin::kFlHidden) == 0, "talkable does not read as hidden");
}

static void test_host_talkable()
{
    CHECK(s2nat::host_talkable(true, false, false, false, false, false, false, true),
          "an idle friendly ambient human with an active interaction is talkable");
    CHECK(!s2nat::host_talkable(false, false, false, false, false, false, false, true), "dead NPCs are not talkable");
    CHECK(!s2nat::host_talkable(true, true, false, false, false, false, false, true), "mutants are not talkable");
    CHECK(!s2nat::host_talkable(true, false, true, false, false, false, false, true), "vendors keep their own path");
    CHECK(!s2nat::host_talkable(true, false, false, true, false, false, false, true),
          "quest givers keep their own path");
    CHECK(!s2nat::host_talkable(true, false, false, false, true, false, false, true),
          "an NPC in threat is not talkable");
    CHECK(!s2nat::host_talkable(true, false, false, false, false, true, false, true), "a shooting NPC is not talkable");
    CHECK(!s2nat::host_talkable(true, false, false, false, false, false, true, true),
          "an NPC focused on a player is not talkable");
    CHECK(!s2nat::host_talkable(true, false, false, false, false, false, false, false),
          "an NPC without an active interaction component is not talkable");
}

static void test_talk_copy_selection()
{
    const uint32_t talk = s2nat::kHostTalkable;
    CHECK(want_talk_copy(talk, false, false, false), "a talkable ambient human spawns the dialog copy");
    CHECK(!want_talk_copy(0, false, false, false), "an unmarked ambient human keeps the plain copy");
    CHECK(!want_talk_copy(talk, true, false, false), "vendors never take the dialog copy");
    CHECK(!want_talk_copy(talk, false, true, false), "quest givers never take the dialog copy");
    CHECK(!want_talk_copy(talk, false, false, true), "mutants never take the dialog copy");
    CHECK(want_talk_copy(talk | s2r::bin::kFlAlive | s2r::bin::kFlRun, false, false, false),
          "movement and alive bits do not disturb the selection");
}

int main()
{
    test_standup_hold();
    test_revive_snap();
    test_no_impulse_kill();
    test_talkable_flag();
    test_host_talkable();
    test_talk_copy_selection();
    if (!fails)
        std::printf("nat npc copy logic: all checks passed\n");
    return fails ? 1 : 0;
}
