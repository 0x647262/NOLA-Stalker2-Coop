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

static void test_pick_species()
{
    // A dead mutant host record must never bind to an unrelated dead human,
    // and a mutant only to its own species when both sids are known.
    CHECK(!s2nat::pick_species_ok(true, "Burer", false, ""), "a mutant record rejects a human candidate");
    CHECK(s2nat::pick_species_ok(true, "Burer", true, "Burer"), "a mutant adopts its own species");
    CHECK(!s2nat::pick_species_ok(true, "Burer", true, "Snork"), "a mutant rejects a different species");
    CHECK(s2nat::pick_species_ok(true, "Burer", true, ""), "an unknown candidate sid still counts as a mutant");
    CHECK(s2nat::pick_species_ok(true, "", true, "Snork"), "without a host sid any mutant species is acceptable");
    CHECK(!s2nat::pick_species_ok(false, "", true, "Burer"), "a human record never matches a mutant");
    CHECK(s2nat::pick_species_ok(false, "Human", false, "empty"), "a human record matches a human candidate");
}

static void test_floor_snap()
{
    const double zg = 1000.0;
    CHECK(s2nat::floor_snap_ok(zg - 30.0, zg), "-30 cm NavMesh hover is a real floor");
    CHECK(!s2nat::floor_snap_ok(zg - 55.0, zg), "-55 cm balcony drop is not the standing floor");
    CHECK(!s2nat::floor_snap_ok(zg + 18.0, zg), "+18 cm overhead obstacle is not the floor");
    CHECK(s2nat::floor_snap_ok(zg + 8.0, zg), "+8 cm slope step-up is a floor hit");
    CHECK(!s2nat::floor_snap_ok(zg - 51.0, zg), "just below the downward window is rejected");
    CHECK(!s2nat::floor_snap_ok(zg + 13.0, zg), "just above the upward window is rejected");
}

static void test_leap_tracking()
{
    CHECK(s2nat::leap_rate_cap(true, 4, 100.0, 450.0) > 450.0, "a falling leap lifts the correction cap");
    CHECK(s2nat::leap_rate_cap(true, 5, 100.0, 450.0) > 450.0, "a custom-move leap lifts the correction cap");
    CHECK(s2nat::leap_rate_cap(true, 2, 500.0, 450.0) > 450.0, "a host faster than 450 lifts the cap");
    CHECK(s2nat::leap_rate_cap(true, 2, 300.0, 450.0) == 450.0, "a walking mutant keeps the native cap");
    CHECK(s2nat::leap_rate_cap(false, 4, 900.0, 450.0) == 450.0, "a human never lifts the cap");
    CHECK(s2nat::leap_snap_needed(true, 4, 200.0, 120.0), "a lagging leaping mutant snaps before death");
    CHECK(!s2nat::leap_snap_needed(true, 2, 100.0, 120.0), "a grounded mutant inside 150 cm keeps its spot");
    CHECK(s2nat::leap_snap_needed(true, 2, 100.0, 200.0), "a mutant anywhere past 150 cm snaps");
    CHECK(!s2nat::leap_snap_needed(false, 4, 900.0, 500.0), "a human is never snapped by the leap rule");
}

static void test_kill_weapon_strip()
{
    CHECK(s2nat::strip_weapon_before_kill(true), "a client copy is stripped before the kill");
    CHECK(!s2nat::strip_weapon_before_kill(false), "a native actor keeps its own weapon state");
}

static void test_look_body_mesh()
{
    CHECK(!s2nat::look_mesh_skip(true, true, true, true, false),
          "the body root always follows the host mesh, even without a generator copy");
    CHECK(s2nat::look_mesh_skip(true, false, false, true, false), "a modular part still waits for its generator copy");
    CHECK(!s2nat::look_mesh_skip(true, true, false, true, false), "a special non-body part is not skipped");
    CHECK(!s2nat::look_mesh_skip(false, false, false, true, false), "without the generator nothing is skipped");
    CHECK(!s2nat::look_mesh_skip(true, false, false, true, true), "an already-made part follows the host");
}

static void test_phantom_rows()
{
    using namespace s2nat;
    CHECK(summon_proto_sid("PseudoDogCombatSummon") && summon_proto_sid("PseudoDogRetreatSummon") &&
              summon_proto_sid("Bayun_Collar_Clone"),
          "summon prototypes mark clones");
    CHECK(!summon_proto_sid("") && !summon_proto_sid("PseudoDog") && !summon_proto_sid("Boar") &&
              !summon_proto_sid("Tushkan"),
          "real mutants and the deer summons are not clones");
    CHECK(phantom_row(kHostPhantom | 1u | 1024u, "") && !phantom_row(1u | 1024u, "Boar"),
          "the host bit marks a phantom row; an ordinary mutant row is not one");
    CHECK(phantom_row(1u | 1024u, "PseudoDogCombatSummon"), "a host that predates the bit is read by its prototype");
    CHECK((kHostPhantom &
           (kHostTalkable | (1u << 23) | (1u << 29) | 0x7FFFu | (0xFu << 16) | (0xFu << 24) | (1u << 28))) == 0,
          "the phantom bit does not overlap a published flag");
    // natphantom=0 reads every row as an ordinary mutant.
    g_phantomOn = false;
    CHECK(!phantom_row(kHostPhantom | 1u | 1024u, "PseudoDogCombatSummon"), "phantom handling switched off");
    g_phantomOn = true;
    CHECK(phantom_row(kHostPhantom | 1u | 1024u, ""), "phantom handling switched back on");
    // Corpse keeping: a lost dead row keeps its body, unless it is a phantom.
    CHECK(lost_corpse_kept(false, true, true, true), "an ordinary dead mutant stays as a corpse when the host stops");
    CHECK(!lost_corpse_kept(true, true, true, true), "a phantom bypasses corpse-keep");
    CHECK(!lost_corpse_kept(false, false, true, true) && !lost_corpse_kept(false, true, false, true) &&
              !lost_corpse_kept(false, true, true, false),
          "no corpse is kept without lost, dead and a body");
    // A phantom goes at once when the host reports it dead or stops sending it.
    CHECK(phantom_gone(true, false, false), "a dead phantom row is gone at once");
    CHECK(phantom_gone(true, true, true), "a phantom the host dropped is gone");
    CHECK(!phantom_gone(true, true, false), "a live listed phantom stays");
    CHECK(!phantom_gone(false, false, true), "an ordinary mutant is never culled by this rule");
    // A dead phantom row never creates a copy, but an existing one is still updated so it can be culled.
    CHECK(phantom_row_skip(true, false, false), "a dead phantom row creates no entry");
    CHECK(!phantom_row_skip(true, false, true), "a dead phantom row still reaches an existing entry");
    CHECK(!phantom_row_skip(true, true, false) && !phantom_row_skip(false, false, false),
          "live phantoms and dead ordinary rows are unaffected");
}

static void test_summon_clone_marking()
{
    using namespace s2nat;
    CHECK(summon_montage(
              "~Animations/Creatures/pseudodog/AnimSequnces/combat/other/AS_pseudog_combat_summon_clone_Montage"),
          "the pseudodog summon montage is a summon cast");
    CHECK(summon_montage("MG_cat_SUMMON") && !summon_montage("MG_pseudodog_attack_jump") && !summon_montage(""),
          "montage match is case blind and exact on the word");
    // 5 clones spawn 3-4 s after the cast, within 14 m of the caster.
    CHECK(summon_clone_match(3.5, 1000.0, true, false), "a same-class actor near the caster after the cast is a clone");
    CHECK(!summon_clone_match(3.5, 1000.0, false, false), "another species is not a clone (the deer summon)");
    CHECK(!summon_clone_match(3.5, 1000.0, true, true), "the caster itself is never its own clone");
    CHECK(!summon_clone_match(kSummonWindowS + 0.1, 1000.0, true, false), "after the window it is a real actor");
    CHECK(!summon_clone_match(-0.5, 1000.0, true, false), "an actor seen before the cast is not a clone");
    CHECK(!summon_clone_match(3.5, kSummonRadiusCm + 1.0, true, false), "a same-class actor far away is not a clone");
}

static void test_ability_kind()
{
    using namespace s2nat;
    const std::string cs =
        "~Animations/Creatures/pseudodog/AnimSequnces/combat/other/AS_pseudog_combat_summon_clone_Montage";
    CHECK(std::string(ability_kind(cs)) == "summon", "summon montage");
    CHECK(std::string(ability_kind(
              "~Animations/Creatures/pseudogiant/AnimSequences/combat/attack/MG_pseudogiant_combat_roar")) == "roar",
          "roar montage");
    CHECK(std::string(ability_kind("MG_pseudog_combat_howl")) == "roar", "howl is a roar family ability");
    CHECK(std::string(ability_kind("MG_cat_relax_idle")) == "idle", "an idle montage is not an ability");
    CHECK(std::string(ability_kind("MG_cat_combat_jump")) == "other", "a jump is not classified further");
    CHECK(std::string(ability_kind("MG_burer_throw")) == "throw" &&
              std::string(ability_kind("MG_x_Psy_strike")) == "psy",
          "throw and psy families");
}

int main()
{
    test_phantom_rows();
    test_summon_clone_marking();
    test_ability_kind();
    test_standup_hold();
    test_revive_snap();
    test_no_impulse_kill();
    test_talkable_flag();
    test_host_talkable();
    test_talk_copy_selection();
    test_pick_species();
    test_floor_snap();
    test_leap_tracking();
    test_kill_weapon_strip();
    test_look_body_mesh();
    if (!fails)
        std::printf("nat npc copy logic: all checks passed\n");
    return fails ? 1 : 0;
}
