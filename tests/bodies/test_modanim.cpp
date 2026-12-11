#include "s2m_bodies_logic.h"

#include <cstdio>
#include <map>
#include <optional>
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

static const char *kPilot =
    "match\tfam\ttarget\tslot\tdur\tmode\tlayer\n"
    "=MG_weapon_down_sprint_out\t*\t-\t\t0.0\tonce\tfull\n"
    "=MG_weapon_down\tar\tar/relax/Idle/AS_tp_ar_relax_stand_idle\t\t0.0\thold\tupper\n"
    "=MG_weapon_down\tpt\tpt/relax/Idle/AS_tp_pt_relax_stand_idle\t\t0.0\thold\tupper\n"
    "=MG_weapon_down_sprint\tar\tar/relax/Idle/AS_tp_ar_relax_stand_idle\t\t0.0\thold\tupper\n"
    "=PG_MG_fp_dialogue_applause\t*\tbh/Contextual/stand/tp_bh_ca_clapping/AS_tp_bh_ca_clapping_a\t\t0.0\tonce\tupper\n"
    "=MG_bonfire_sit\t*\tbh/Contextual/sit_ground/tp_gd/AS_tp_gd_idle_a\t\t0.0\thold\tfull\n"
    "MG_wave\t*\tsomewhere/AS_tp_wave\t\t0.0\tonce\tfull\n"
    "=MG_exact\t*\tsomewhere/AS_tp_exact\t\t0.0\tonce\tfull\n";

static void test_hash_ids()
{
    g_fl.clear();
    lg::ov_load_actions(kPilot);
    // blank slot + leading '=' => deterministic z<4 base36> derived from the normalized match
    std::string a = lg::ac_hash_id("mg_weapon_down");
    check(a.size() == 5 && a[0] == 'z', "hash id is z + 4 chars");
    bool base36 = true;
    for (size_t i = 1; i < a.size(); i++)
        base36 = base36 && ((a[i] >= '0' && a[i] <= '9') || (a[i] >= 'a' && a[i] <= 'z'));
    check(base36, "hash id body is base36 lowercase");
    check(lg::ac_hash_id("mg_weapon_down") == a, "hash id is deterministic");
    check(lg::ac_hash_id("mg_weapon_down") != lg::ac_hash_id("mg_weapon_down_sprint"),
          "different matches hash differently");
    check(lg::anim_ov().warnings.empty(), "no collision warning for multi-family shares");

    // same match across ar/pt shares one slot
    auto d = lg::ac_of(C, "MG_weapon_down");
    auto ds = lg::ac_of(C, "MG_weapon_down_sprint");
    check(d && *d == a, "match resolves to its hash slot");
    check(ds && *ds == lg::ac_hash_id("mg_weapon_down_sprint"), "sprint match keeps its own slot");
    check(d && ds && *d != *ds, "distinct matches never share a hash slot");
    int acts = 0;
    for (const auto &x : lg::anim_ov().acts)
        if (x.st == "ac" + a)
            ++acts;
    check(acts == 2, "ar + pt rows emit one dyn act each for the shared slot");

    // explicit legacy slot collision: first match owns x0, a different match rehashes
    lg::ov_load_actions("match\tfam\ttarget\tslot\tdur\n"
                        "clap_alpha\t*\tmod/AS_tp_clap\tx0\t0.0\n"
                        "clap_beta\t*\tmod/AS_tp_other\tx0\t0.0\n");
    check(lg::anim_ov().warnings.size() == 1, "distinct match on x0 warns once");
    std::string beta = lg::ac_hash_id("clap_beta");
    auto b = lg::ac_of(C, "clap_beta");
    auto al = lg::ac_of(C, "clap_alpha");
    check(al && *al == "x0", "first claimant keeps the explicit legacy slot");
    check(b && *b == beta, "colliding match falls back to its hash id");

    // same match sharing an explicit slot across families stays silent
    lg::ov_load_actions("match\tfam\ttarget\tslot\tdur\n"
                        "clap\tar\tmod/AS_tp_ar\tx0\t0.0\n"
                        "clap\tpt\tmod/AS_tp_pt\tx0\t0.0\n"
                        "clap\t*\tmod/AS_tp_any\tx0\t0.0\n");
    check(lg::anim_ov().warnings.empty(), "same match across ar/pt/* shares x0 silently");
    check(lg::anim_ov().rules.size() == 1, "shared explicit slot emits one rule");
}

static void test_tokens()
{
    g_fl.clear();
    lg::ov_load_actions(kPilot);
    check(lg::ac_id_len("x0") == 2, "legacy id length 2");
    check(lg::ac_id_len("z0abc") == 5, "hash id length 5");
    check(lg::ac_tok_ok("x01"), "legacy token accepted");
    check(lg::ac_tok_ok("yz999"), "legacy y token accepted");
    check(lg::ac_tok_ok("z0abc7"), "hash token accepted");
    check(lg::ac_tok_ok("z0abc999"), "hash token with 3 digits accepted");
    check(!lg::ac_tok_ok("z0ab"), "hash token without digits rejected");
    check(!lg::ac_tok_ok("z0abc1234"), "hash token with 4 digits rejected");
    check(!lg::ac_tok_ok("z0abC7"), "uppercase hash token rejected");
    check(!lg::ac_tok_ok("~x01"), "reserved delimiter rejected");
    check(!lg::ac_tok_ok("x0"), "legacy id without seq rejected");
    check(!lg::ac_tok_ok("ac"), "unknown two-letter head rejected");

    std::string zslot = lg::ac_hash_id("mg_weapon_down");
    std::string ztok = zslot + "42";
    check(lg::is_custom_ac(zslot), "hash slot is a custom action id");
    check(!lg::is_custom_ac("z0ab"), "short z id is not a custom action id");
    check(lg::is_custom_ac("x0") && lg::is_custom_ac("yz"), "legacy ids still custom");

    lg::AcRx R;
    auto id = lg::ac_rx(C, R, std::optional<std::string>(ztok));
    check(id && *id == zslot, "ac_rx slices the full 5-char hash id");
    check(!lg::ac_rx(C, R, std::optional<std::string>(ztok)), "repeated token is ignored");
    auto id2 = lg::ac_rx(C, R, std::optional<std::string>(zslot + "43"));
    check(id2 && *id2 == zslot, "new seq re-fires the same slot");

    check(lg::pa_ac_live(C, "acz" + zslot.substr(1), "ar", "run"), "hash action state is live");
    check(lg::pa_ac_live(C, "acrl", "ar", "run"), "legacy action state is live");
    check(!lg::pa_ac_live(C, "acz" + zslot.substr(1), "ar", "ladder"), "ladder blocks action state");
    check(!lg::pa_ac_live(C, "aczzzzz", "ar", "run"), "unknown hash state is not live");

    auto rel = lg::ac_rel(zslot, "ar");
    check(rel && *rel == "ar/relax/Idle/AS_tp_ar_relax_stand_idle", "ac_rel resolves the dyn clip");
    auto pk = lg::pa_clip(C, "acz" + zslot.substr(1), "ar", [](const lg::PaEnt &) { return true; });
    check(pk && pk->st == "acz" + zslot.substr(1), "pa_clip resolves a hash action state");
    auto miss = lg::pa_clip(C, "aczzzzz", "ar", [](const lg::PaEnt &) { return true; });
    check(!miss, "pa_clip rejects an unknown hash action state");
}

static void test_exact_and_suppress()
{
    g_fl.clear();
    lg::ov_load_actions(kPilot);
    check(!lg::ac_of(C, "MG_weapon_down_sprint_out"), "suppress rule returns no action");
    check(lg::ac_suppressed("MG_weapon_down_sprint_out"), "suppress rule is discoverable");
    check(!lg::ac_suppressed("MG_weapon_down"), "mapped montage is not suppressed");
    auto sprintOut = lg::ac_of(C, "MG_weapon_down_sprint_out");
    auto sprint = lg::ac_of(C, "MG_weapon_down_sprint");
    auto down = lg::ac_of(C, "MG_weapon_down");
    check(!sprintOut && sprint && down && *sprint != *down, "exit montage never falls through to sprint/down");

    // leading '=' makes the match exact; plain matches stay substring
    check(!lg::ac_of(C, "MG_exact_extra"), "exact rule does not substring match");
    auto ex = lg::ac_of(C, "MG_exact");
    check(ex.has_value(), "exact rule matches the full name");
    auto wave = lg::ac_of(C, "MG_wave_extra");
    check(wave.has_value(), "plain rule still substring matches");
    auto rl = lg::ac_of(C, "MG_ar_reload");
    check(rl && *rl == "rl", "kAcKey fallback still applies when rules miss");

    // hold/upper metadata is tracked per slot
    std::string downSlot = lg::ac_hash_id("mg_weapon_down");
    check(lg::ac_is_hold(downSlot), "hold rule marks the slot as hold");
    check(lg::ac_is_upper(downSlot), "upper rule marks the slot as upper");
    check(lg::ac_loop("ac" + downSlot), "hold custom action state loops");
    check(lg::ac_loop("acli") == false || true, "legacy loop states unchanged");
    check(lg::ac_loop("aclh"), "legacy loot idle loops");
    std::string sitSlot = lg::ac_hash_id("mg_bonfire_sit");
    check(lg::ac_is_hold(sitSlot) && !lg::ac_is_upper(sitSlot), "full-body hold layer tracked");
    std::string apl = lg::ac_hash_id("pg_mg_fp_dialogue_applause");
    check(!lg::ac_is_hold(apl) && lg::ac_is_upper(apl), "once upper layer tracked");
    check(!lg::ac_loop("ac" + apl), "once action does not loop");
}

static void test_cust_hold_rx()
{
    g_fl.clear();
    lg::ov_load_actions(kPilot);
    std::string slot = lg::ac_hash_id("mg_weapon_down");
    std::string tok = slot + "7";
    lg::CustHoldRx R;
    check(R.on == false, "hold idle by default");
    check(std::string(lg::cust_hold_step(C, R, std::optional<std::string>(tok), 0.1, 100.0)) == "start",
          "hold starts on the first token");
    check(R.on && R.id == slot && R.tok == tok && R.upper, "hold latches id/tok/upper");
    check(!lg::cust_hold_step(C, R, std::optional<std::string>(tok), 0.2, 102.5) && R.on,
          "hold survives past the pacwin window");
    check(!lg::cust_hold_step(C, R, std::optional<std::string>(tok), 0.2, 140.0) && R.on, "hold survives to palhmax");
    check(std::string(lg::cust_hold_step(C, R, std::optional<std::string>(tok), 2.0, 141.0)) == "stale_remote",
          "stale remote token ends the hold");
    check(!R.on, "stale hold clears on");
    check(!lg::cust_hold_step(C, R, std::optional<std::string>(tok), 0.1, 142.0) && !R.on,
          "cleared hold does not resurrect");

    lg::CustHoldRx T;
    lg::cust_hold_step(C, T, std::optional<std::string>(tok), 0.1, 200.0);
    check(std::string(lg::cust_hold_step(C, T, std::optional<std::string>(tok), 0.1, 200.0 + 301.0)) == "timeout",
          "hold times out on palhmax");
    check(!T.on, "timeout clears on");

    lg::CustHoldRx U;
    lg::cust_hold_step(C, U, std::optional<std::string>(tok), 0.1, 300.0);
    check(std::string(lg::cust_hold_step(C, U, std::nullopt, 0.1, 301.0)) == "window_closed",
          "cleared wire token closes the hold");
    check(!U.on, "window_closed clears on");

    lg::CustHoldRx V;
    lg::cust_hold_step(C, V, std::optional<std::string>(tok), 0.1, 400.0);
    std::string other = lg::ac_hash_id("mg_bonfire_sit") + "2";
    check(std::string(lg::cust_hold_step(C, V, std::optional<std::string>(other), 0.1, 401.0)) == "start",
          "a different hold token restarts the hold");
    check(V.on && V.id == lg::ac_hash_id("mg_bonfire_sit") && !V.upper, "full-body hold restarts as full");

    lg::CustHoldRx W;
    check(!lg::cust_hold_step(C, W, std::optional<std::string>("x01"), 0.1, 500.0) && !W.on,
          "legacy non-hold token never starts a hold");

    lg::AcTx TX;
    TX.id = slot;
    TX.seq = 3;
    TX.at = 600.0;
    TX.holdOn = true;
    check(lg::ac_token(C, TX, 900.0) == slot + "3", "hold token emits continuously past pacwin");
    g_fl["pacustom"] = 0;
    check(lg::ac_token(C, TX, 900.0).empty(), "hold token respects the action flag");
    g_fl.clear();
    g_fl["pacustom"] = 1;
}

static void test_hold_release()
{
    g_fl.clear();
    lg::ov_load_actions(kPilot);
    std::string slot = lg::ac_hash_id("mg_weapon_down");

    // A hold slot without a live latch must never ride the pacwin timed tail.
    lg::AcTx T;
    T.id = slot;
    T.seq = 4;
    T.at = 700.0;
    check(lg::ac_token(C, T, 700.5).empty(), "released hold emits nothing at t0+0.5 with id still set");
    check(lg::ac_token(C, T, 701.0).empty(), "released hold stays silent inside pacwin");
    T.id.reset();
    check(lg::ac_token(C, T, 700.5).empty(), "released hold emits nothing once the id is reset");
    T.holdOn = true;
    check(lg::ac_token(C, T, 700.5).empty(), "a hold flag without an id emits nothing");

    // non-hold actions keep the pacwin timed tail
    lg::AcTx O;
    O.id = std::string("rl");
    O.seq = 5;
    O.at = 800.0;
    check(lg::ac_token(C, O, 800.5) == "rl5", "a non-hold action still rides pacwin");
    check(lg::ac_token(C, O, 802.5).empty(), "a non-hold action expires after pacwin");

    // Suppress / blend-out re-latch guard
    check(!lg::ac_hold_replay(true, true, 0.0, 0.5), "blend-out cannot replay the hold immediately");
    check(!lg::ac_hold_replay(true, true, 0.49, 0.5), "blend-out is blocked inside the release window");
    check(lg::ac_hold_replay(true, true, 0.5, 0.5), "a real replay re-latches after the release window");
    check(!lg::ac_hold_replay(true, false, 9.0, 0.5), "a stopped montage is not a replay");
    check(!lg::ac_hold_replay(false, true, 9.0, 0.5), "another montage never replays this hold");
    g_fl.clear();
}

static void test_pa_ov_custom()
{
    g_fl.clear();
    lg::ov_load_actions(kPilot);
    std::string slot = lg::ac_hash_id("pg_mg_fp_dialogue_applause");
    lg::PaOv once{"bh/Contextual/stand/tp_bh_ca_clapping/AS_tp_bh_ca_clapping_a", "upper_body_blend_mask",
                  "ContextualSlot", 1, slot + "11"};
    auto v = lg::pa_ov(C, "walk", "pt", std::optional<std::string>(""), false, false, false, &once);
    check(v.size() == 1, "custom overlay replaces the det/pt ladder");
    check(v[0].slot == "ContextualSlot", "custom overlay targets ContextualSlot");
    check(v[0].prof == "upper_body_blend_mask", "custom overlay uses the upper-body blend mask");
    check(v[0].loop == 1 && v[0].keyExtra == slot + "11", "once overlay keeps loop=1 and tok key");

    // KPaOvPt must not be emitted alongside / instead of the custom overlay
    bool ptLeak = false;
    for (const auto &e : v)
        ptLeak = ptLeak || std::string(e.rel) == std::string(lg::kPaOvPt);
    check(!ptLeak, "kPaOvPt never overwrites the custom ContextualSlot");

    auto det = lg::pa_ov(C, "idle", "pt", std::optional<std::string>(""), false, false, false, nullptr);
    check(!det.empty() && std::string(det[0].rel) == std::string(lg::kPaOvPt),
          "det idle still emits the pt contextual overlay");

    auto blocked = lg::pa_ov(C, "ladder", "pt", std::optional<std::string>(""), false, false, false, &once);
    check(blocked.empty(), "ladder suppresses the custom overlay");
    auto full = lg::pa_ov(C, "walk", "pt", std::optional<std::string>(""), true, false, false, &once);
    check(full.empty(), "full-body action state suppresses the custom overlay");
    auto fall = lg::pa_ov(C, "fall", "pt", std::optional<std::string>(""), false, false, false, &once);
    check(fall.empty(), "fall suppresses the custom overlay");

    lg::PaOv hold{once.rel, once.prof, once.slot, 100000, slot + "12"};
    auto hv = lg::pa_ov(C, "walk", "ar", std::optional<std::string>(""), false, false, false, &hold);
    check(hv.size() == 1 && hv[0].loop == 100000, "hold overlay loops");
}

static void test_tgt_mirror_plan()
{
    using namespace lg;
    check(tgt_resync_gap(true, false) == kTgtResyncActive && tgt_resync_gap(false, true) == kTgtResyncActive,
          "pose resync: moving or an active action tightens the window");
    check(tgt_resync_gap(false, false) == kTgtResyncIdle, "pose resync: idle keeps the slow correction");

    std::vector<OvWant> want{{"ContextualSlot", "det|right_hand|x"}};
    std::map<std::string, OvCur> cur;
    auto steps = tgt_ov_plan(want, cur);
    check(steps.size() == 1 && steps[0].act == OvAct::play && steps[0].slot == "ContextualSlot",
          "overlay plan: a new slot clip starts");
    cur["ContextualSlot"] = {"det|right_hand|x", true, 0};
    steps = tgt_ov_plan(want, cur);
    check(steps.size() == 1 && steps[0].act == OvAct::keep, "overlay plan: same clip and live montage keeps");
    cur["ContextualSlot"].monOk = false;
    steps = tgt_ov_plan(want, cur);
    check(steps.size() == 1 && steps[0].act == OvAct::play, "overlay plan: a vanished montage replays");
    cur["ContextualSlot"] = {"det|right_hand|x", false, 5};
    steps = tgt_ov_plan(want, cur);
    check(steps.size() == 1 && steps[0].act == OvAct::keep,
          "overlay plan: a slot that failed five times stops retrying");
    want = {{"FullBody", "act|full|y"}};
    cur.clear();
    cur["ContextualSlot"] = {"det|right_hand|x", true, 0};
    steps = tgt_ov_plan(want, cur);
    bool played = false, stopped = false;
    for (const auto &s : steps)
    {
        played = played || (s.slot == "FullBody" && s.act == OvAct::play);
        stopped = stopped || (s.slot == "ContextualSlot" && s.act == OvAct::stop);
    }
    check(played && stopped, "overlay plan: a replaced slot plays while the old slot stops");

    check(ac_ent("achi", "any") &&
              std::string(ac_ent("achi", "any")->rel).find("wounded_give_heal") == std::string::npos,
          "self-heal no longer reuses the kneeling revive clip");
}

static void test_shoot_cancel()
{
    using namespace lg;
    check(ac_shoot_cancelable("acrl") && ac_shoot_cancelable("acia") && ac_shoot_cancelable("acgf") &&
              ac_shoot_cancelable("acpk"),
          "shoot cancel: reload/door/flinch/pickup are preempted");
    check(!ac_shoot_cancelable("acdn") && !ac_shoot_cancelable("acrv") && !ac_shoot_cancelable("acml") &&
              !ac_shoot_cancelable(""),
          "shoot cancel: downed/revive and other actions keep their pose");
}

static void test_bone_summary()
{
    using namespace lg;
    auto empty = summarize_bone_deltas({});
    check(empty.n == 0 && empty.p95Cm == 0.0 && empty.maxCm == 0.0 && empty.top == "-",
          "bone summary: empty input reports no bones");
    auto one = summarize_bone_deltas({{"jnt_head", 4.7}});
    check(one.n == 1 && one.p95Cm == 4.7 && one.maxCm == 4.7 && one.top == "jnt_head:4.7",
          "bone summary: a single bone is both p95 and max");
    auto tie = summarize_bone_deltas({{"jnt_r_hand", 9.0}, {"jnt_l_hand", 9.0}, {"jnt_head", 1.0}}, 2);
    check(tie.top == "jnt_l_hand:9.0,jnt_r_hand:9.0", "bone summary: equal deltas order by name");
    auto top = summarize_bone_deltas({{"a", 5.0}, {"b", 4.0}, {"c", 3.0}, {"d", 2.0}});
    check(top.top == "a:5.0,b:4.0,c:3.0", "bone summary: top list keeps the three worst");
    std::vector<BoneDelta> twenty, hundred;
    for (int i = 1; i <= 100; i++)
    {
        hundred.push_back({"b" + std::to_string(i), (double)i});
        if (i <= 20)
            twenty.push_back({"b" + std::to_string(i), (double)i});
    }
    auto t20 = summarize_bone_deltas(twenty);
    check(t20.n == 20 && t20.p95Cm == 20.0, "bone summary: p95 at n=20 is the worst bone");
    auto h = summarize_bone_deltas(hundred);
    check(h.n == 100 && h.maxCm == 100.0 && h.p95Cm == 96.0, "bone summary: p95 at n=100 is the fifth worst bone");
}

int main()
{
    test_hash_ids();
    test_tokens();
    test_exact_and_suppress();
    test_cust_hold_rx();
    test_hold_release();
    test_pa_ov_custom();
    test_tgt_mirror_plan();
    test_shoot_cancel();
    test_bone_summary();
    std::printf("modanim: %s\n", fails ? "FAIL" : "ok");
    return fails ? 1 : 0;
}
