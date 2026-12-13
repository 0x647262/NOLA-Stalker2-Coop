#include "../../src/s2n_client_logic.h"
#include "../../src/s2n_dead_logic.h"
#include "../../src/s2n_destroy_logic.h"
#include "../../src/s2n_probe_logic.h"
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

// Feeds `n` probes 0.5 s apart at one spot; returns the last verdict.
static bool feed_still(s2n_cli::HoverTrack &t, double &now, int n, double zg, double floorZ, bool supported = false,
                       double x = 531616.0, double y = 465185.0)
{
    bool r = false;
    for (int i = 0; i < n; ++i)
    {
        r = t.feed(now, x, y, zg, floorZ, true, supported);
        now += 0.5;
    }
    return r;
}

static void test_hover_ground()
{
    const double zg = 3940.0;
    // The measured case (a zombie copy): the host feet reference sat ~92 cm above the client floor.
    {
        s2n_cli::HoverTrack t;
        double now = 100.0;
        CHECK(!t.feed(now, 0, 0, zg, zg - 92.0, true, false), "the first probe of a deep floor is not trusted");
        CHECK(!feed_still(t, now, 1, zg, zg - 92.0), "two probes are still not a hover");
        CHECK(feed_still(t, now, 2, zg, zg - 92.0), "the same deep floor over a second grounds the copy");
        CHECK(t.grounded && std::fabs(t.drop - 92.0) < 1e-9, "the confirmed hover remembers its depth");
    }
    // The same for a human that is not a zombie: nothing in the tracker knows the class.
    {
        s2n_cli::HoverTrack t;
        double now = 10.0;
        CHECK(feed_still(t, now, 4, 1500.0, 1500.0 - 75.0), "a standing human hovering 75 cm is grounded too");
    }
    // A floor inside the NavMesh window is the ordinary snap and never a hover.
    {
        s2n_cli::HoverTrack t;
        double now = 10.0;
        CHECK(!feed_still(t, now, 6, zg, zg - 30.0), "a floor 30 cm below the host feet is not a hover");
        CHECK(!feed_still(t, now, 6, zg, zg - 50.0), "the 50 cm window edge is not a hover");
    }
    // What the 55 cm rejection protects: ledges, stairs, props and one-off hits.
    {
        s2n_cli::HoverTrack t;
        double now = 10.0;
        CHECK(!feed_still(t, now, 8, zg, zg - 92.0, true), "an NPC standing on a prop the probe cannot see stays up");
        CHECK(!feed_still(t, now, 8, zg, zg - 300.0), "a floor a storey down is never the standing floor");
    }
    {
        s2n_cli::HoverTrack t;
        double now = 10.0;
        bool any = false;
        for (int i = 0; i < 10; ++i)
        {
            // Walking down stairs: the floor depth changes with every step.
            any = any || t.feed(now, 100.0 * i, 0.0, zg, zg - 60.0 - 12.0 * i, false, false);
            now += 0.5;
        }
        CHECK(!any, "a moving NPC on stairs is never grounded");
        s2n_cli::HoverTrack u;
        double n2 = 10.0;
        bool wob = false;
        for (int i = 0; i < 10; ++i)
        {
            wob = wob || u.feed(n2, 531616.0, 465185.0, zg, zg - 60.0 - 15.0 * (i % 3), true, false);
            n2 += 0.5;
        }
        CHECK(!wob, "a floor depth that keeps changing never confirms");
    }
    {
        s2n_cli::HoverTrack t;
        double now = 10.0;
        feed_still(t, now, 4, zg, zg - 92.0);
        CHECK(t.grounded, "setup: confirmed hover");
        CHECK(t.feed(now, 531616.0, 465185.0, zg + 3.0, zg - 92.0 + 3.0, false, false),
              "a confirmed hover is kept while the NPC walks at the same depth");
        CHECK(!t.feed(now + 0.5, 531700.0, 465185.0, zg, zg - 30.0, false, false) && !t.grounded,
              "the grounding drops when the floor returns to the ordinary window");
        feed_still(t, now, 4, zg, zg - 92.0);
        CHECK(t.grounded, "setup: confirmed again");
        CHECK(!t.feed(now, 531616.0, 465185.0, zg, zg - 92.0, true, true) && !t.grounded,
              "a prop appearing under the feet drops the grounding");
    }
}

static void test_host_feet()
{
    // Mesh root on the capsule bottom: nothing to correct.
    s2n_cli::FeetTrack t;
    for (int i = 0; i < 6; ++i)
        CHECK(t.feed(0.0) == 0.0, "a mesh on the capsule bottom needs no correction");
    // The measured case: the mesh stands ~75 cm below the capsule bottom.
    s2n_cli::FeetTrack u;
    CHECK(u.feed(-75.0) == 0.0 && u.feed(-74.0) == 0.0, "a displaced mesh is not trusted on one or two samples");
    CHECK(u.feed(-75.0) == -75.0, "three agreeing samples correct the feet reference");
    CHECK(u.feed(-120.0) == 0.0 && u.applied == 0.0, "a disagreeing sample drops the correction");
    CHECK(u.feed(-5.0) == 0.0, "a mesh within the capsule tolerance is left alone");
    CHECK(u.feed(-400.0) == 0.0, "a mesh implausibly far below is ignored");
    CHECK(u.feed(40.0) == 0.0, "a mesh above the capsule bottom never lowers the reference");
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

static void test_spawn_backoff()
{
    using namespace s2n_cli;
    CHECK(spawn_backoff_s(0) == 0.0, "no failure, no wait");
    CHECK(spawn_backoff_s(1) == kSpawnRetryBaseS, "first timeout waits the base delay");
    CHECK(spawn_backoff_s(2) == 2 * kSpawnRetryBaseS && spawn_backoff_s(3) == 4 * kSpawnRetryBaseS,
          "the delay doubles per timeout");
    CHECK(spawn_backoff_s(40) == kSpawnRetryMaxS, "the delay never passes the cap");

    // The logged storm: one uid timing out again and again at the same spot with the client standing still.
    SpawnRetry r;
    double wait = 0.0;
    int parks = 0, attempts = 0;
    for (int i = 0; i < 40; ++i)
    {
        const SpawnFailStep s = spawn_retry_fail(r, 7, 516224.0, 469632.0, 1000.0, 2000.0, true);
        wait += s.backoffS;
        parks += s.park ? 1 : 0;
        ++attempts;
        if (wait > 60.0)
            break;
    }
    CHECK(attempts <= 6, "a minute of timeouts at one spot costs a handful of attempts, not one per 1.5 s");
    CHECK(parks == 1 && r.parked, "the uid is parked exactly once");

    // A parked uid stays parked for the rest of the episode; only a move wakes it.
    CHECK(!spawn_retry_moved(r, 516224.0, 469632.0, 1000.0, 2000.0, true), "nothing moved: keep waiting");
    CHECK(!spawn_retry_moved(r, 516224.0 + kSpawnRetryHostMoveCm - 1.0, 469632.0, 1000.0, 2000.0, true),
          "a host drift inside the limit keeps waiting");
    CHECK(spawn_retry_moved(r, 516224.0 + kSpawnRetryHostMoveCm + 1.0, 469632.0, 1000.0, 2000.0, true),
          "the host NPC moving on ends the wait");
    CHECK(spawn_retry_moved(r, 516224.0, 469632.0, 1000.0 + kSpawnRetryClientMoveCm + 1.0, 2000.0, true),
          "the client travelling far ends the wait");
    CHECK(!spawn_retry_moved(r, 516224.0, 469632.0, 1e9, 1e9, false), "an unknown client position never wakes it");
    CHECK(!spawn_retry_moved(SpawnRetry{}, 1e9, 1e9, 1e9, 1e9, true), "a uid with no failures has nothing to wake");

    // A timeout after a move starts a fresh episode at the base delay and can park again.
    const SpawnFailStep again = spawn_retry_fail(r, 7, 516224.0 + 5000.0, 469632.0, 1000.0, 2000.0, true);
    CHECK(again.tries == 1 && again.backoffS == kSpawnRetryBaseS && !again.park, "a move restarts the back-off");
    // A reused uid (new host actor generation) never inherits the old wait.
    const SpawnFailStep reuse = spawn_retry_fail(r, 8, 516224.0 + 5000.0, 469632.0, 1000.0, 2000.0, true);
    CHECK(reuse.tries == 1 && reuse.backoffS == kSpawnRetryBaseS, "a new actor generation starts fresh");
}

static void test_dead_latch()
{
    using namespace s2n_cli;
    DeadLatch l;
    CHECK(!l.respawn_silent(3, false), "an NPC never seen dead respawns normally");
    l.confirm(3);
    CHECK(l.respawn_silent(3, false), "a confirmed-dead NPC respawns as a silent corpse");
    CHECK(!l.respawn_silent(3, true), "a host row that is alive again is not a corpse respawn");
    CHECK(!l.respawn_silent(4, false), "a reused uid (new actor generation) does not inherit the latch");
    l.revived();
    CHECK(!l.respawn_silent(3, false), "a revive clears the latch so a later death plays normally");
    l.confirm(4);
    CHECK(!l.respawn_silent(3, false) && l.respawn_silent(4, false), "confirming a new generation replaces the old");

    // The per-tick report of a dead entry fires on state changes only.
    DeadLatch n;
    int fired = 0;
    for (int i = 0; i < 1000; ++i)
        fired += n.note_due(5, false) ? 1 : 0;
    CHECK(fired == 1, "a thousand dead ticks report once");
    CHECK(n.note_due(5, true) && !n.note_due(5, true), "the host revive reports once");
    CHECK(n.note_due(5, false), "dying again reports again");
    n.noteState = -1;
    CHECK(n.note_due(5, false), "a re-armed latch reports the next kill");
    n.confirm(5);
    n.revived();
    CHECK(!n.note_due(5, false), "a revive on the latch keeps the report state");
}

// A snork killed at a dead run: the host corpse slides 3.49 m before the
// settled-body check, the copy's ragdoll is thrown further. The copy stood at
// the death spot, so it is moved back, not destroyed.
static void test_kill_spot()
{
    using namespace s2ndead;
    CHECK(kill_spot_ok(true, 80.0, 450.0, 0.2, 349.0, 0.0),
          "run-speed kill 3.49 m from the host corpse is the same spot");
    CHECK(!kill_spot_ok(true, 80.0, 0.0, 0.2, 349.0, 0.0), "a standing copy 3.49 m off was not at the death spot");
    CHECK(!kill_spot_ok(true, 80.0, 450.0, 0.2, 2000.0, 0.0), "20 m off is another place at any speed");
    CHECK(kill_spot_tol_cm(true, 80.0, 450.0, 0.5) > kill_spot_tol_cm(true, 80.0, 450.0, 0.1),
          "a later copy view widens the band");
    CHECK(kill_spot_tol_cm(true, 80.0, 450.0, 0.0) == kill_spot_tol_cm(true, 80.0, 450.0, kLatDefaultS),
          "no latency measurement uses the default");
    CHECK(kill_spot_tol_cm(true, 80.0, 450.0, 60.0) == kill_spot_tol_cm(true, 80.0, 450.0, kLatMaxS),
          "a stalled order cannot widen the band without bound");
    CHECK(kill_spot_ok(false, 88.0, 450.0, 0.2, 300.0, 20.0), "a running human is held to its speed-scaled band");
    CHECK(!kill_spot_ok(false, 88.0, 0.0, 0.2, 200.0, 20.0), "a standing human 2 m off is misplaced");
    CHECK(!kill_spot_ok(false, 88.0, 450.0, 0.2, 100.0, 200.0), "another floor is not the death spot");
    CHECK(!kill_spot_ok(true, 80.0, 450.0, 0.2, -1.0, 0.0), "an unmeasurable distance never matches");
    CHECK(sample_speed_cm_s(100.0, 0.1) == 1000.0, "sample speed is distance over time");
    CHECK(sample_speed_cm_s(100.0, 0.001) < 0.0, "a zero-length interval has no speed");
}

static void test_move_height()
{
    using namespace s2ndead;
    CHECK(lying_target_z(100.0, 88.0, Measured::Pelvis) == 100.0 + kLyingPelvisCm,
          "move height: a lying pelvis goes to about 20 cm above the ground");
    CHECK(lying_target_z(100.0, 88.0, Measured::Head) < lying_target_z(100.0, 88.0, Measured::ActorOrigin),
          "move height: only an actor origin uses the half-height");
    CHECK(move_dz_cm(190.0, lying_target_z(100.0, 88.0, Measured::Pelvis)) == -70.0,
          "move height: a pelvis hanging 90 cm up is lowered to the lying height");
    CHECK(move_dz_cm(130.0, lying_target_z(100.0, 88.0, Measured::Pelvis)) == 0.0,
          "move height: a body near its lying height keeps its own height");
}

static void test_settle_act()
{
    using namespace s2ndead;
    Verdict v;
    CHECK(settle_act(v) == Act::Keep, "a corpse inside the band is left alone");
    v.misplaced = true;
    v.haveSpot = true;
    v.spotOk = true;
    CHECK(settle_act(v) == Act::Move, "a thrown ragdoll that died at the right spot is moved back");
    Verdict again = v;
    again.moved = true;
    CHECK(settle_act(again) == Act::Remake, "a body that stays away after the move is rebuilt");
    Verdict wrong = v;
    wrong.spotOk = false;
    CHECK(settle_act(wrong) == Act::Remake, "a copy that died elsewhere is rebuilt");
    Verdict none = v;
    none.haveSpot = false;
    CHECK(settle_act(none) == Act::Remake, "no kill record keeps the rebuild");
    Verdict up = v;
    up.upStill = true;
    CHECK(settle_act(up) == Act::Remake, "an upright copy is rebuilt, not moved");
    Verdict upOnly;
    upOnly.upStill = true;
    CHECK(settle_act(upOnly) == Act::Remake, "an upright copy inside the band is rebuilt");
}

static void test_destroy_queue()
{
    using namespace s2ndestroy;
    using Q = Queue<int>;
    auto issueAll = [](const Item<int> &) { return Skip::None; };
    auto ignore = [](const Item<int> &, Skip) {};

    Q q;
    CHECK(q.push(10, 0, 1u, false, 0, 0.0) == Skip::NoActor, "destroy: a copy with no actor is never destroyed by id");
    CHECK(q.push(10, 0xA0, 1u, true, 0, 0.0) == Skip::None, "destroy: a copy with an actor is queued");
    CHECK(q.push(10, 0xA0, 1u, true, 0, 0.1) == Skip::Duplicate, "destroy: the same copy is queued once");
    CHECK(q.push(10, 0xB0, 1u, true, 0, 0.1) == Skip::None,
          "destroy: a different actor under a reused id is its own request");

    int issued = q.drain(0.05, issueAll, ignore);
    CHECK(issued == 0 && q.pending() == 2, "destroy: nothing runs in the tick it was requested");
    issued = q.drain(0.1 + kMinAgeS + 0.01, issueAll, ignore);
    CHECK(issued == 2 && q.pending() == 0, "destroy: both run once they are old enough");
    CHECK(q.push(10, 0xA0, 1u, true, 0, 1.0) == Skip::Duplicate,
          "destroy: a copy destroyed a moment ago is not destroyed again");
    CHECK(q.push(10, 0xA0, 1u, true, 0, kRecentS + 2.0) == Skip::None,
          "destroy: the memory of a finished destroy expires");

    // A teleport releases many copies at once: they are torn down over several ticks.
    Q burst;
    for (int i = 0; i < 7; ++i)
        burst.push(100 + i, 0x1000 + i, 1u, true, i, 0.0);
    std::vector<int> order;
    int ticks = 0;
    double t = 1.0;
    while (burst.pending() > 0 && ticks < 20)
    {
        const int n = burst.drain(
            t,
            [&](const Item<int> &it) {
                order.push_back(it.data);
                return Skip::None;
            },
            ignore);
        CHECK(n <= kPerTick, "destroy: a tick issues at most kPerTick destroys");
        t += 0.016;
        ++ticks;
    }
    CHECK(ticks == (7 + kPerTick - 1) / kPerTick, "destroy: seven releases take four ticks");
    bool fifo = order.size() == 7;
    for (size_t i = 0; i < order.size(); ++i)
        fifo = fifo && order[i] == (int)i;
    CHECK(fifo, "destroy: requests run in arrival order");

    // Dropped requests do not use up the tick's budget; the guard decides per request.
    Q mix;
    mix.push(1, 0x11, 1u, true, 1, 0.0);
    mix.push(2, 0x22, 1u, true, 2, 0.0);
    mix.push(3, 0x33, 1u, true, 3, 0.0);
    mix.push(4, 0x44, 1u, true, 4, 0.0);
    std::vector<int> skipped;
    issued = mix.drain(
        1.0,
        [&](const Item<int> &it) {
            return it.data == 1 ? resolve_verdict(true, 99, it.luid) : resolve_verdict(true, it.luid, it.luid);
        },
        [&](const Item<int> &it, Skip) { skipped.push_back(it.data); });
    CHECK(issued == 2 && skipped.size() == 1 && skipped[0] == 1 && mix.pending() == 1,
          "destroy: a stale id is dropped and the budget goes to the next request");

    Q old;
    old.push(5, 0x55, 1u, true, 5, 0.0);
    Skip why = Skip::None;
    issued = old.drain(kMaxAgeS + 1.0, issueAll, [&](const Item<int> &, Skip s) { why = s; });
    CHECK(issued == 0 && why == Skip::Expired && old.pending() == 0,
          "destroy: a request that waited too long is dropped");

    CHECK(resolve_verdict(false, 0, 7) == Skip::ActorGone,
          "destroy: an actor that no longer resolves is not destroyed");
    CHECK(resolve_verdict(true, 8, 7) == Skip::StaleId,
          "destroy: an actor that now carries another id is not destroyed");
    CHECK(resolve_verdict(true, 7, 7) == Skip::None, "destroy: an actor that still carries its id is destroyed");
}

static void test_destroy_guards()
{
    using namespace s2ndestroy;
    using Q = Queue<int>;
    Q q;
    CHECK(q.push(7, 0xC0, 1u, true, 0, 0.0) == Skip::None, "destroy: first copy at an address is queued");
    CHECK(q.push(7, 0xC0, 2u, true, 0, 0.1) == Skip::None,
          "destroy: a new copy generation at a reused address is its own request");
    CHECK(q.push(7, 0xC0, 2u, true, 0, 0.2) == Skip::Duplicate,
          "destroy: the same generation at the address is a duplicate");
    CHECK(q.drain(
              1.0, [](const Item<int> &) { return Skip::None; }, [](const Item<int> &, Skip) {}) == 2,
          "destroy: both generations are destroyed");
    CHECK(q.push(7, 0xC0, 1u, true, 0, 2.0) == Skip::Duplicate && q.push(7, 0xC0, 3u, true, 0, 2.0) == Skip::None,
          "destroy: the finished-destroy memory also compares the generation");

    LostIds lost;
    lost.note(500, 0.0);
    CHECK(lost.has(500) && !lost.has(501), "lost ids: a noted id is remembered");
    CHECK(lost.take(500, 10.0) && !lost.has(500), "lost ids: a fresh id is handed out once");
    CHECK(!lost.take(500, 11.0), "lost ids: it is not handed out twice");
    lost.note(600, 0.0);
    CHECK(!lost.take(600, kLostTtlS + 1.0), "lost ids: a stale id is not acted on");
    LostIds many;
    for (int i = 0; i < 200; ++i)
        many.note(1000 + i, 1.0 + i * 0.01);
    CHECK(many.size() == kLostMax && !many.has(1000) && many.has(1199), "lost ids: bounded, oldest dropped first");
    LostIds aged;
    aged.note(1, 0.0);
    aged.note(2, kLostTtlS + 5.0);
    CHECK(aged.size() == 1 && aged.has(2), "lost ids: expired entries are pruned on the next note");
    CHECK(!lost.take(0, 0.0) && (lost.note(0, 0.0), lost.empty()), "lost ids: id 0 is never kept");

    CHECK(!s2nprobe::exhausted(119, 120) && s2nprobe::exhausted(120, 120),
          "probe: stops reading once its log lines are used up");
    CHECK(!s2nprobe::map_full(511, 512) && s2nprobe::map_full(512, 512), "probe: the per-uid map is bounded");
}

int main()
{
    test_destroy_guards();
    test_move_height();
    test_destroy_queue();
    test_kill_spot();
    test_settle_act();
    test_spawn_backoff();
    test_dead_latch();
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
    test_hover_ground();
    test_host_feet();
    test_leap_tracking();
    test_kill_weapon_strip();
    test_look_body_mesh();
    if (!fails)
        std::printf("nat npc copy logic: all checks passed\n");
    return fails ? 1 : 0;
}
