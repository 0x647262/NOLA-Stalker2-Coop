// Far-body logic: mesh choice, capture retry, loop rate and the far to near hand-off.
#include "s2m_bodies_logic.h"

#include <cstdio>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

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

struct Mesh
{
    std::string path;
    bool main = false;
    bool vis = true;
};

static bool has_path(const std::vector<Mesh> &v, const char *p)
{
    for (const Mesh &m : v)
        if (m.path == p)
            return true;
    return false;
}

static void test_trim()
{
    // A hidden dummy head (priority 1) must not push a visible suit part (priority 3) out of the cap.
    std::vector<Mesh> list = {
        {"/G/SK_dummy_head", false, false}, {"/G/SK_body", true, true},    {"/G/SK_suit_a", false, true},
        {"/G/SK_suit_b", false, true},      {"/G/SK_suit_c", false, true},
    };
    lg::far_trim(list);
    check(list.size() == 3, "trim: capped at three meshes");
    check(!has_path(list, "/G/SK_dummy_head"), "trim: the hidden head is gone");
    check(has_path(list, "/G/SK_body") && has_path(list, "/G/SK_suit_a") && has_path(list, "/G/SK_suit_b"),
          "trim: main body and the first visible parts stay");
    check(list[0].main, "trim: the main mesh stays first so it leads the pose");

    // Visible head and helmet keep their priority order over plain parts.
    std::vector<Mesh> pri = {
        {"/G/SK_suit_a", false, true}, {"/G/SK_helmet_x", false, true}, {"/G/SK_head_x", false, true},
        {"/G/SK_body", true, true},    {"/G/SK_suit_b", false, true},
    };
    lg::far_trim(pri);
    check(pri.size() == 3 && pri[0].main && pri[1].path == "/G/SK_head_x" && pri[2].path == "/G/SK_helmet_x",
          "trim: main, then head, then helmet");

    // The game's own part names: body, then face, then gloves, ahead of headgear and clothing.
    std::vector<Mesh> game = {
        {"/Game/_STALKER2/Ch/sta/sta_01/SK_tor_sta_01.SK_tor_sta_01", false, true},
        {"/Game/_STALKER2/Ch/sta/sta_01/SK_hea_sta_03_a.SK_hea_sta_03_a", false, true},
        {"/Game/_STALKER2/Ch/gen/SK_glo_gen_01_a.SK_glo_gen_01_a", false, true},
        {"/Game/_STALKER2/Ch/sta/sta_01/SK_ful_sta_01.SK_ful_sta_01", true, true},
        {"/Game/_STALKER2/Ch/gen/SK_fac_30_04.SK_fac_30_04", false, true},
        {"/Game/_STALKER2/Ch/sta/sta_01/SK_mas_sta_03_d.SK_mas_sta_03_d", false, true},
    };
    lg::far_trim(game);
    check(game.size() == 3 && game[0].main, "trim: game naming keeps the body first within the cap");
    check(has_path(game, "/Game/_STALKER2/Ch/gen/SK_fac_30_04.SK_fac_30_04"), "trim: game naming keeps the face");
    check(has_path(game, "/Game/_STALKER2/Ch/gen/SK_glo_gen_01_a.SK_glo_gen_01_a"),
          "trim: game naming keeps the gloves");
    check(lg::far_mesh_prio(false, "/G/Han_02_b.Han_02_b") < lg::far_mesh_prio(false, "/G/SK_hea_x.SK_hea_x") &&
              lg::far_mesh_prio(false, "/G/SK_hea_x.SK_hea_x") < lg::far_mesh_prio(false, "/G/SK_tor_x.SK_tor_x"),
          "trim: hands, then headgear, then clothing");

    std::vector<Mesh> none = {{"/G/SK_dummy_head", false, false}, {"/G/SK_body", true, false}};
    lg::far_trim(none);
    check(none.empty(), "trim: nothing visible leaves an empty list");
}

static void test_capture_retry()
{
    check(lg::far_cap_backoff(1) == 1.0 && lg::far_cap_backoff(2) == 2.0 && lg::far_cap_backoff(3) == 4.0 &&
              lg::far_cap_backoff(4) == 8.0 && lg::far_cap_backoff(40) == 8.0,
          "capture retry: wait doubles then caps at 8 s");
    check(lg::far_cap_next(0, 10.0, 0.0) == lg::FarCap::capture, "capture retry: first attempt is immediate");
    check(lg::far_cap_next(1, 10.5, 11.0) == lg::FarCap::wait, "capture retry: waits out the backoff");
    check(lg::far_cap_next(1, 11.0, 11.0) == lg::FarCap::capture, "capture retry: tries again when the wait ends");
    check(lg::far_cap_next(lg::kFarCapMaxFails, 99.0, 0.0) == lg::FarCap::giveup,
          "capture retry: gives up after the budget");

    // A capture that never succeeds: bounded attempts, then the near puppet is released.
    int misses = 0, attempts = 0, waits = 0;
    double retryAt = 0;
    bool gaveUp = false;
    for (double now = 0; now < 120 && !gaveUp; now += 0.1)
    {
        switch (lg::far_cap_next(misses, now, retryAt))
        {
        case lg::FarCap::capture:
            attempts++;
            misses++;
            retryAt = now + lg::far_cap_backoff(misses);
            break;
        case lg::FarCap::wait:
            waits++;
            break;
        case lg::FarCap::giveup:
            gaveUp = true;
            break;
        }
    }
    check(gaveUp && attempts == lg::kFarCapMaxFails && waits > 0,
          "capture retry: a capture that never works is tried a bounded number of times");
}

static void test_rate()
{
    check(lg::far_rate(C, "idle", 0.0) == 1.0, "rate: idle plays at 1.0");
    check(std::fabs(lg::far_rate(C, "run", 388.0) - 388.0 / 285.0) < 1e-9, "rate: run clip follows ground speed");
    check(lg::far_rate(C, "run", 861.0) == 2.5, "rate: sprint speed is capped");
    check(lg::far_rate(C, "walk", 40.0) == 0.6, "rate: slow walk is floored");
    check(std::fabs(lg::far_rate(C, "walk", 114.0) - 1.0) < 1e-9, "rate: walk at its natural speed plays at 1.0");
    check(lg::far_rate(C, "crouch", 300.0) == 1.0, "rate: a state with no natural speed plays at 1.0");
    g_fl["pamaxr"] = 1.5;
    check(lg::far_rate(C, "run", 861.0) == 1.5, "rate: the cap follows the flag");
    g_fl.clear();
}

static void test_handoff()
{
    using H = lg::FarHand;
    check(lg::far_handoff_step(true, false, false, 10.1, 10.0, 3.0) == H::keep,
          "handoff: the far body stays while the puppet is not placed");
    check(lg::far_handoff_step(true, true, false, 10.4, 10.0, 3.0) == H::done,
          "handoff: the far body is released when the puppet is placed");
    check(lg::far_handoff_step(true, false, false, 13.0, 10.0, 3.0) == H::abort, "handoff: a stuck spawn times out");
    check(lg::far_handoff_step(false, false, false, 10.1, 10.0, 3.0) == H::abort,
          "handoff: a destroyed far body ends it");
    check(lg::far_handoff_step(true, true, true, 10.1, 10.0, 3.0) == H::abort,
          "handoff: an away remote (dead, cutscene, stale) ends it even with a puppet");

    // The typical spawn gap of 0.3 to 0.7 s: the far body is shown for every tick of it.
    int shown = 0;
    bool released = false;
    const double ready = 0.4;
    for (double now = 0; now < 2.0 && !released; now += 0.033)
    {
        switch (lg::far_handoff_step(true, now >= ready, false, now, 0.0, 3.0))
        {
        case H::keep:
            shown++;
            break;
        default:
            released = true;
        }
    }
    check(released && shown >= 11, "handoff: no empty frames across the spawn gap");
}

// The far body is the remote's only body until the near puppet is placed.
static void test_handoff_pending_spawn()
{
    using H = lg::FarHand;
    // The duplicate guard never hides a far body that is handing over.
    check(!lg::dup_hides_farbody(false, true, true), "dup guard: a hand-off in progress is not hidden");
    check(lg::dup_hides_farbody(false, false, true),
          "dup guard: a lingering far body is hidden once the hand-off is over");
    check(!lg::dup_hides_farbody(true, false, true), "dup guard: the active far body is not hidden");
    check(!lg::dup_hides_farbody(false, false, false), "dup guard: nothing to hide without a far body");

    // A spawn that is still pending keeps the far body up past the short bound, to the spawn window.
    check(lg::far_handoff_step(true, false, false, 14.0, 10.0, 3.0, true, 60.0) == H::keep,
          "pending spawn: the far body outlives the hand-off bound");
    check(lg::far_handoff_step(true, false, false, 69.0, 10.0, 3.0, true, 60.0) == H::keep,
          "pending spawn: still up inside the spawn window");
    check(lg::far_handoff_step(true, false, false, 70.0, 10.0, 3.0, true, 60.0) == H::abort,
          "pending spawn: released when the spawn window is over");
    check(lg::far_handoff_step(true, false, false, 14.0, 10.0, 3.0, false, 60.0) == H::abort,
          "no spawn pending: the short bound still applies");
    check(lg::far_handoff_step(true, true, false, 14.0, 10.0, 3.0, true, 60.0) == H::done,
          "pending spawn: the puppet being placed releases the far body");
    check(lg::far_handoff_step(true, false, true, 14.0, 10.0, 3.0, true, 60.0) == H::abort,
          "pending spawn: an away remote still ends it");
}

static void test_adopt_anchor()
{
    const double r = 5000;
    // The player sprinted 6000 cm on while the pawn was realised at the spawn point.
    const double lx = 6000, ly = 0, ax = 300, ay = 0;
    check(lg::adopt_in_range(ax, ay, lx, ly, r, true, ax, ay, lg::kAdoptAnchorR),
          "adopt: a pawn at the spawn point is taken after the player moved on");
    check(!lg::adopt_in_range(ax, ay, lx, ly, r, false, ax, ay, lg::kAdoptAnchorR),
          "adopt: without a pending spawn only the player's range counts");
    check(lg::adopt_in_range(lx + 100, ly, lx, ly, r, true, ax, ay, lg::kAdoptAnchorR),
          "adopt: the player's own range still works");
    check(!lg::adopt_in_range(ax - lg::kAdoptAnchorR - 50, ay, lx, ly, r, true, ax, ay, lg::kAdoptAnchorR),
          "adopt: a pawn far from both anchors is refused");

    // Spawn point: at the remote when it is in range, otherwise beside the player.
    const lg::XY in = lg::spawn_point(2000, 0, 5, 0, 0, 7, 3000);
    check(in.x == 2000 && in.z == 5, "spawn point: in range, at the remote");
    const lg::XY out = lg::spawn_point(10478, 0, 5, 0, 0, 7, 3000);
    check(out.x == 300 && out.y == 0 && out.z == 7, "spawn point: out of range, beside the player");
}

static void test_playout_delay()
{
    lg::Mover K;
    K.T = 0.1;
    K.av = true;
    K.jit = 0.05;
    K.off = 0.0;
    check(std::fabs(lg::mover_playout_delay_s(C, K) - 0.2) < 1e-9, "playout: interval + pad + jitter");
    check(lg::anim_playout_delay_s(C, K) == 0.0, "playout: a non-interpolating mover has no animation delay");
    g_fl["nsip"] = 1;
    check(std::fabs(lg::anim_playout_delay_s(C, K) - 0.2) < 1e-9,
          "playout: an interpolating mover delays the animation");
    K.jit = 5.0;
    check(std::fabs(lg::mover_playout_delay_s(C, K) - 0.3) < 1e-9, "playout: jitter is capped");
    lg::Mover fresh;
    check(lg::anim_playout_delay_s(C, fresh) == 0.0, "playout: no clock offset yet means no delay");
    g_fl.clear();
}

static std::vector<lg::PartSt> mk_parts(std::initializer_list<std::pair<const char *, bool>> l)
{
    std::vector<lg::PartSt> v;
    for (const auto &[leaf, shown] : l)
    {
        lg::PartSt p;
        p.leaf = leaf;
        p.asset = leaf[0] != 0;
        p.shown = shown;
        v.push_back(p);
    }
    return v;
}

static void test_parts_plan()
{
    const auto picks = lg::parts_picks("Ful_sta_01/Fac_30_08_mas_01_a/-/Empty/");
    check(picks.size() == 2 && picks[0] == "ful_sta_01" && picks[1] == "fac_30_08_mas_01_a",
          "parts: picks are split, lower-cased and the empty slots dropped");

    lg::PartPlan ok = lg::parts_plan(picks, mk_parts({{"sk_ful_sta_01", true}, {"sk_fac_30_08_mas_01_a", true}}));
    check(ok.lack == 0 && ok.shown == 2 && ok.reshow.empty(), "parts: body and face rendering is healthy");

    // The face exists but does not render: it is shown again, so nothing is lacking.
    lg::PartPlan hid = lg::parts_plan(picks, mk_parts({{"sk_ful_sta_01", true}, {"sk_fac_30_08_mas_01_a", false}}));
    check(hid.reshow.size() == 1 && hid.reshow[0] == 1 && hid.lack == 0, "parts: a hidden face is shown again");

    // A leftover hidden part that is not one of the picks is never shown.
    lg::PartPlan junk = lg::parts_plan(picks, mk_parts({{"sk_ful_sta_01", true}, {"sk_hea_old", false}}));
    check(junk.reshow.empty() && junk.lack == 1,
          "parts: a hidden part outside the picks stays hidden and the face is lacking");

    // The face component is gone (or has no asset): the shortage is reported.
    lg::PartPlan gone = lg::parts_plan(picks, mk_parts({{"sk_ful_sta_01", true}, {"", true}}));
    check(gone.lack == 1 && gone.bare == 1, "parts: a part without an asset does not stand for a pick");

    lg::PartPlan unk = lg::parts_plan({}, mk_parts({{"sk_ful_sta_01", true}}));
    check(unk.lack == 0 && unk.reshow.empty(), "parts: unknown picks never report a shortage");
}

static void test_parts_watch()
{
    using A = lg::PartAct;
    const auto picks = lg::parts_picks("Ful_x/Fac_y");
    const lg::PartPlan lack = lg::parts_plan(picks, mk_parts({{"sk_ful_x", true}}));
    const lg::PartPlan good = lg::parts_plan(picks, mk_parts({{"sk_ful_x", true}, {"sk_fac_y", true}}));

    lg::PartWatch w;
    check(!lg::parts_due(w, 100.0), "parts watch: an unarmed watch never fires");
    lg::parts_arm(w, 10.0, true);
    check(!lg::parts_due(w, 10.5) && lg::parts_due(w, 11.0), "parts watch: first check one second after arming");

    // A shortage is confirmed on a second check before the puppet is re-dressed, at most twice.
    check(lg::parts_step(w, 11.0, lack) == A::ok, "parts watch: first sighting of a shortage waits");
    check(lg::parts_step(w, 12.0, lack) == A::redress, "parts watch: the confirmed shortage re-dresses");
    lg::parts_arm(w, 12.5, false);
    check(lg::parts_step(w, 13.5, lack) == A::ok, "parts watch: the re-dressed puppet is confirmed again");
    check(lg::parts_step(w, 14.5, lack) == A::redress, "parts watch: second re-dress");
    lg::parts_arm(w, 15.0, false);
    lg::parts_step(w, 16.0, lack);
    check(lg::parts_step(w, 17.0, lack) == A::giveup, "parts watch: the budget runs out and is reported once");
    check(lg::parts_step(w, 19.0, lack) == A::ok, "parts watch: giving up is reported once");
    check(w.redress == lg::kPartRedressMax, "parts watch: re-dress count stays bounded");

    // A healthy audit clears the budget and the shortage count.
    lg::PartWatch h;
    lg::parts_arm(h, 0.0, true);
    lg::parts_step(h, 1.0, lack);
    check(lg::parts_step(h, 2.0, good) == A::ok && h.shortRuns == 0 && h.redress == 0,
          "parts watch: a healthy check resets the shortage run");

    // Hidden-then-shown wins over a re-dress and the schedule goes idle after the burst.
    lg::PartWatch r;
    lg::parts_arm(r, 0.0, true);
    const lg::PartPlan hid = lg::parts_plan(picks, mk_parts({{"sk_ful_x", true}, {"sk_fac_y", false}}));
    check(lg::parts_step(r, 1.0, hid) == A::reshow, "parts watch: a hidden pick part is shown before anything else");
    for (int i = 0; i < lg::kPartBurst; ++i)
        lg::parts_step(r, 10.0 + i, good);
    check(std::fabs(r.nextAt - (10.0 + lg::kPartBurst - 1 + lg::kPartIdleS)) < 1e-9,
          "parts watch: after the burst the audit ticks slowly");
}

// The EQ tag value: worn items plus, optionally, the sender's generator picks as one more token.
static void test_dress_list()
{
    const std::unordered_map<std::string, std::string> gmap = {{"Heavy_Svoboda_Armor", "SVO_02_a_MeshGenerator"}};

    // Wire shape: an older peer reads the same worn items whether or not the token is there.
    const std::string plain = "6=Zz_Nightwatch_Rig";
    const std::string wire = lg::eq_join(plain, "Ful_zz_01/Hea_zz_01_b_fac_20_01");
    check(wire == plain + ",P=Ful_zz_01/Hea_zz_01_b_fac_20_01", "dress list: the picks are one extra EQ token");
    check(s2m_worn::str(s2m_worn::parse(wire)) == s2m_worn::str(s2m_worn::parse(plain)),
          "dress list: an older peer parses the worn items unchanged");
    const lg::EqSplit sp = lg::eq_split(wire);
    check(sp.worn == plain && sp.picks == "Ful_zz_01/Hea_zz_01_b_fac_20_01", "dress list: split returns both parts");
    check(lg::eq_split(plain).picks.empty() && lg::eq_split(plain).worn == plain,
          "dress list: no token, no list, worn untouched");
    check(lg::eq_join("-", "") == "-" && lg::eq_join(plain, "") == plain, "dress list: an empty list adds nothing");

    // A suit the item table has never seen is dressed from the list, verbatim.
    const lg::Dress none = lg::armor_dress(plain, gmap, true);
    check(!none.armor.mapped, "dress list: without a list the unknown suit stays unmapped");
    const lg::Dress mod = lg::armor_dress(wire, gmap, true);
    check(mod.armor.mapped && mod.picks == "Ful_zz_01/Hea_zz_01_b_fac_20_01" &&
              mod.armor.suitGen == s2m_armor::kDefaultSuitGen && mod.armor.helmetMesh.empty(),
          "dress list: an unknown suit is dressed with the list as sent and no helmet rule");

    // A suit the old table knows: the list still wins and the face/helmet rules are not consulted.
    const lg::Dress svo =
        lg::armor_dress("6=Heavy_Svoboda_Armor,P=Ful_svo_02/Hea_svo_02_b_fac_20_01_with_Hea_dol_03_b", gmap, true);
    check(svo.armor.suitGen == "SVO_02_a_MeshGenerator" &&
              svo.picks == "Ful_svo_02/Hea_svo_02_b_fac_20_01_with_Hea_dol_03_b",
          "dress list: a known suit keeps its generator and takes the list verbatim");

    // No list (older host) or the flag off: today's table-driven dressing.
    const lg::Dress old = lg::armor_dress("6=Heavy_Svoboda_Armor", gmap, true);
    check(old.picks.empty() && old.armor.mapped && old.armor.suitGen == "SVO_02_a_MeshGenerator" &&
              old.key() == old.armor.key(),
          "dress list: an older host keeps the canonical path");
    const lg::Dress off = lg::armor_dress("6=Heavy_Svoboda_Armor,P=Ful_svo_02", gmap, false);
    check(off.picks.empty() && off.key() == old.key(), "dress list: the flag off ignores a received list");

    // A list change re-dresses once; a reorder or a repeat does not.
    const std::string k0 = lg::armor_dress("6=Heavy_Svoboda_Armor,P=Ful_svo_02/Fac_30_04", gmap, true).key();
    check(s2m_armor::should_redress("", k0), "dress list: a new body is dressed");
    check(!s2m_armor::should_redress(k0,
                                     lg::armor_dress("6=Heavy_Svoboda_Armor,P=Ful_svo_02/Fac_30_04", gmap, true).key()),
          "dress list: the same list does not re-dress");
    check(!s2m_armor::should_redress(k0,
                                     lg::armor_dress("6=Heavy_Svoboda_Armor,P=Fac_30_04/Ful_svo_02", gmap, true).key()),
          "dress list: the order of the picks does not re-dress");
    check(s2m_armor::should_redress(k0, lg::armor_dress("6=Heavy_Svoboda_Armor,P=Ful_svo_02/Hea_x", gmap, true).key()),
          "dress list: a different list re-dresses");
    check(s2m_armor::should_redress(k0, old.key()), "dress list: dropping the list re-dresses to the canonical look");

    // Malformed lists are rejected whole.
    check(lg::eq_split("6=A,P=Ful_x/bad name").picks.empty(), "dress list: a malformed pick rejects the list");
    std::string many = "Ful_0";
    for (int i = 1; i <= (int)lg::kEqPicksMax; ++i)
        many += "/Fac_" + std::to_string(i);
    check(lg::eq_picks_clean(many).empty(), "dress list: too many picks rejects the list");
    check(lg::eq_picks_clean("Ful_x/-/Empty//Fac_y") == "Ful_x/Fac_y", "dress list: empty slots are dropped");
}

// A list is only good when it holds a face or head: a player body generator has one body pick.
static void test_dress_list_head()
{
    const std::unordered_map<std::string, std::string> gmap = {{"Heavy_Svoboda_Armor", "SVO_02_a_MeshGenerator"}};
    check(lg::eq_picks_clean("Player_svo_02").empty(), "head rule: a player body pick alone is no list");
    check(lg::eq_picks_clean("Ful_svo_02").empty(), "head rule: a body without a face or head is no list");
    check(lg::eq_picks_clean("Player_svo_02/Fac_30_04/Ful_x") == "Fac_30_04/Ful_x",
          "head rule: player picks are dropped from a list that has a face");
    check(!lg::eq_picks_clean("Ful_x/Hea_y_b").empty(), "head rule: a head pick is enough");

    const lg::Dress plain = lg::armor_dress("6=Heavy_Svoboda_Armor", gmap, true);
    const lg::Dress headless = lg::armor_dress("6=Heavy_Svoboda_Armor,P=Player_svo_02", gmap, true);
    check(headless.picks.empty() && headless.key() == plain.key(),
          "head rule: a received list without a head falls back to the table");
    const lg::Dress headless2 = lg::armor_dress("6=Heavy_Svoboda_Armor,P=Ful_svo_02", gmap, true);
    check(headless2.picks.empty() && headless2.armor.suitGen == "SVO_02_a_MeshGenerator",
          "head rule: a body-only list falls back too");
}

// The token is on the wire for a short window after a change and then rarely; the receiver keeps it.
static void test_eq_token_window()
{
    lg::EqPicks s;
    check(!lg::eq_picks_window(s, 0.0), "token: nothing stable, nothing sent");
    s.stable = "Ful_a/Fac_b";
    check(lg::eq_picks_window(s, 100.0), "token: a new list opens the window");
    check(lg::eq_picks_window(s, 100.0 + lg::kEqPicksOpenS - 0.5), "token: still on inside the window");
    check(!lg::eq_picks_window(s, 100.0 + lg::kEqPicksOpenS + 0.5), "token: off after the window");
    check(!lg::eq_picks_window(s, 100.0 + lg::kEqPicksEveryS - 1.0), "token: quiet between refreshes");
    check(lg::eq_picks_window(s, 100.0 + lg::kEqPicksEveryS + 0.1), "token: refreshed for late joiners");
    s.stable = "Ful_a/Fac_c";
    check(lg::eq_picks_window(s, 200.0 + lg::kEqPicksOpenS + 5.0), "token: a changed list reopens it at once");

    lg::EqLatch l;
    const std::string with = "6=Suit,P=Ful_a/Fac_b";
    check(lg::eq_split(lg::eq_latch(l, with)).picks == "Ful_a/Fac_b", "latch: the list passes through");
    check(lg::eq_split(lg::eq_latch(l, "6=Suit")).picks == "Ful_a/Fac_b",
          "latch: kept while the worn items are the same");
    check(lg::eq_split(lg::eq_latch(l, "6=Other")).picks.empty(), "latch: dropped when the worn items change");
    check(lg::eq_split(lg::eq_latch(l, "6=Suit")).picks.empty(), "latch: not revived by the old items");
    lg::EqLatch none;
    check(lg::eq_latch(none, "6=Suit") == "6=Suit", "latch: an older host's value is untouched");

    // Dropping the token does not re-dress: the dress key is the same with and without it.
    const std::unordered_map<std::string, std::string> gmap = {{"Heavy_Svoboda_Armor", "SVO_02_a_MeshGenerator"}};
    lg::EqLatch r;
    const std::string v1 = "6=Heavy_Svoboda_Armor,P=Ful_svo_02/Fac_30_04";
    const std::string k1 = lg::armor_dress(lg::eq_latch(r, v1), gmap, true).key();
    const std::string k2 = lg::armor_dress(lg::eq_latch(r, "6=Heavy_Svoboda_Armor"), gmap, true).key();
    check(k1 == k2, "latch: the token leaving the wire keeps the same dressing");
}

static void test_eq_picks_publish()
{
    lg::EqPicks s;
    const std::string w1 = "6=A", w2 = "6=B";
    lg::eq_picks_step(s, w1, "Ful_a");
    check(!s.ready, "publish: one reading is not enough");
    lg::eq_picks_step(s, w1, "Ful_a");
    check(s.ready && s.stable == "Ful_a", "publish: two equal readings publish the list");

    // A reading that flickers is not published; an unreadable body keeps the last list.
    lg::eq_picks_step(s, w1, "Ful_a/Fac_x");
    check(s.stable == "Ful_a", "publish: a single changed reading is held back");
    lg::eq_picks_step(s, w1, "");
    lg::eq_picks_step(s, w1, "Ful_a/Fac_x");
    check(s.stable == "Ful_a", "publish: an unreadable sample breaks the run");
    lg::eq_picks_step(s, w1, "Ful_a/Fac_x");
    check(s.stable == "Ful_a/Fac_x", "publish: a stable change replaces the list");
    lg::eq_picks_step(s, w1, "");
    lg::eq_picks_step(s, w1, "");
    check(s.ready && s.stable == "Ful_a/Fac_x", "publish: an unreadable body never drops a published list");

    // New worn items hold the previous publication until the body is readable.
    lg::eq_picks_step(s, w2, "Ful_old");
    check(!s.ready && s.stable.empty(), "publish: a suit change waits for the new body");
    lg::eq_picks_step(s, w2, "Ful_b");
    check(!s.ready, "publish: the old body's reading does not count for the new suit");
    lg::eq_picks_step(s, w2, "Ful_b");
    check(s.ready && s.stable == "Ful_b", "publish: the new suit publishes its own list");

    // A body that cannot be read publishes without a list after a bounded wait.
    lg::EqPicks u;
    for (int i = 0; i < lg::kEqPicksWait - 1; ++i)
    {
        lg::eq_picks_step(u, w1, "");
        check(!u.ready, "publish: still waiting for the body");
    }
    lg::eq_picks_step(u, w1, "");
    check(u.ready && u.stable.empty(), "publish: an unreadable body falls back to no list");
}

int main()
{
    test_handoff_pending_spawn();
    test_adopt_anchor();
    test_dress_list();
    test_dress_list_head();
    test_eq_token_window();
    test_eq_picks_publish();
    test_parts_plan();
    test_parts_watch();
    test_trim();
    test_capture_retry();
    test_rate();
    test_handoff();
    test_playout_delay();
    std::printf("farbody: %s\n", fails ? "FAIL" : "ok");
    return fails ? 1 : 0;
}
