// Offline tests for the pure scene state machines in src/s2m_solo_logic.h.
// These cover the host dialog/cutscene lifecycle, the cutscene sub-quest exemption and the
// natnpc spawner-signal policy without touching the Unreal engine.
#include "s2m_solo_logic.h"

#include <cstdio>

static int g_fail = 0;
static int g_pass = 0;

static void check(bool ok, const char *expr, int line)
{
    if (ok)
        ++g_pass;
    else
    {
        ++g_fail;
        std::printf("FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(x) check((x), #x, __LINE__)

static void test_chained_dialog()
{
    solo::SceneHostCfg cfg;
    solo::SceneHostState s;

    // Chained SetDialog: the previous scene was open and the new node reuses the same
    // UDialogView, so shown stays true and the view pointer never changes. The handoff
    // must promote to open instead of sitting at starting until qscenewait expires.
    solo::scene_host_begin(s, 100.0, false, true, true, 7);
    CHECK(s.st == solo::scStarting);
    solo::SceneHostEv ev = solo::scene_host_step(s, solo::SceneHostTick{100.1, true, 7, false}, cfg);
    CHECK(ev == solo::SceneHostEv::opened);
    CHECK(s.st == solo::scOpen);

    // Shown never dropped but the previous scene was not open: promote after the grace.
    solo::scene_host_begin(s, 200.0, false, true, false, 9);
    ev = solo::scene_host_step(s, solo::SceneHostTick{200.3, true, 9, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    CHECK(s.st == solo::scStarting);
    ev = solo::scene_host_step(s, solo::SceneHostTick{201.1, true, 9, false}, cfg);
    CHECK(ev == solo::SceneHostEv::opened);
    CHECK(s.st == solo::scOpen);

    // A new widget (closed then shown, or a different view) opens immediately.
    solo::scene_host_begin(s, 250.0, false, false, false, 0);
    ev = solo::scene_host_step(s, solo::SceneHostTick{250.2, true, 12, false}, cfg);
    CHECK(ev == solo::SceneHostEv::opened);

    // A genuinely failed dialog (never shown) still times out at qscenewait.
    solo::scene_host_begin(s, 300.0, false, false, false, 0);
    ev = solo::scene_host_step(s, solo::SceneHostTick{307.9, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    CHECK(s.st == solo::scStarting);
    ev = solo::scene_host_step(s, solo::SceneHostTick{308.2, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::timeout);
    CHECK(s.st == solo::scClosed);
}

static void test_video_lifecycle()
{
    solo::SceneHostCfg cfg;
    cfg.minOpen = 2.0;
    cfg.blind = 0; // the safety cap is the only bound here
    solo::SceneHostState s;

    // The Bink player replaces the cinematic lock right after starting: cine shows for a
    // few hundred milliseconds and never comes back. That blip is not a close signal.
    solo::scene_host_begin(s, 500.0, true, false, false, 0);
    solo::SceneHostEv ev = solo::scene_host_step(s, solo::SceneHostTick{500.5, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    ev = solo::scene_host_step(s, solo::SceneHostTick{501.5, false, 0, true}, cfg);
    CHECK(ev == solo::SceneHostEv::opened);
    CHECK(s.st == solo::scOpen);

    // Cine drops immediately; with no video widget ever observed the scene must stay open
    // instead of closing at the +2 s startup window.
    ev = solo::scene_host_step(s, solo::SceneHostTick{503.1, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    ev = solo::scene_host_step(s, solo::SceneHostTick{503.9, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    CHECK(s.st == solo::scOpen);
    ev = solo::scene_host_step(s, solo::SceneHostTick{510.0, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    CHECK(s.st == solo::scOpen);

    // Only the safety cap ends a video whose player was never observed.
    ev = solo::scene_host_step(s, solo::SceneHostTick{1099.0, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    CHECK(s.st == solo::scOpen);
    ev = solo::scene_host_step(s, solo::SceneHostTick{1101.0, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::closed);
    CHECK(s.st == solo::scClosed);

    // A video that never shows any sign of life is not timed out at qscenewait either.
    solo::scene_host_begin(s, 600.0, true, false, false, 0);
    ev = solo::scene_host_step(s, solo::SceneHostTick{608.1, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    CHECK(s.st == solo::scStarting);
    ev = solo::scene_host_step(s, solo::SceneHostTick{1201.0, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::timeout);
    CHECK(s.st == solo::scClosed);
}

static void test_video_blind_bound()
{
    solo::SceneHostCfg cfg;
    cfg.minOpen = 2.0;
    cfg.blind = 90.0;
    solo::SceneHostState s;

    // A video whose player was never observed holds the scene only up to `blind`, not the 600 s cap: an open
    // scene freezes and hides the clients on the host.
    solo::scene_host_begin(s, 500.0, true, false, false, 0);
    solo::SceneHostEv ev = solo::scene_host_step(s, solo::SceneHostTick{501.0, false, 0, true}, cfg);
    CHECK(ev == solo::SceneHostEv::opened);
    ev = solo::scene_host_step(s, solo::SceneHostTick{502.5, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    ev = solo::scene_host_step(s, solo::SceneHostTick{590.0, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none && s.st == solo::scOpen); // 89 s after it opened: still held
    ev = solo::scene_host_step(s, solo::SceneHostTick{591.5, false, 0, false}, cfg);
    CHECK(ev == solo::SceneHostEv::closed && s.st == solo::scClosed); // past the bound, quiet for 89 s

    // Any sign of life past the bound keeps the scene open (the bound only replaces the blind hold).
    solo::scene_host_begin(s, 700.0, true, false, false, 0);
    ev = solo::scene_host_step(s, solo::SceneHostTick{701.0, false, 0, true}, cfg);
    CHECK(ev == solo::SceneHostEv::opened);
    for (double t = 710.0; t <= 900.0; t += 10.0)
    {
        ev = solo::scene_host_step(s, solo::SceneHostTick{t, false, 0, true}, cfg);
        CHECK(ev == solo::SceneHostEv::none && s.st == solo::scOpen);
    }

    // A player that was seen is not subject to the bound; the normal close rules apply.
    solo::scene_host_begin(s, 1000.0, true, false, false, 0);
    ev = solo::scene_host_step(s, solo::SceneHostTick{1000.5, false, 0, false, true}, cfg);
    CHECK(ev == solo::SceneHostEv::opened && s.vidEverSeen);
    ev = solo::scene_host_step(s, solo::SceneHostTick{1010.0, false, 0, false, false}, cfg);
    ev = solo::scene_host_step(s, solo::SceneHostTick{1010.8, false, 0, false, false}, cfg);
    CHECK(ev == solo::SceneHostEv::closed);
}

static void test_video_widget_lifecycle()
{
    solo::SceneHostCfg cfg;
    cfg.minOpen = 2.0;
    solo::SceneHostState s;

    // The live Bink widget keeps the scene open for as long as it plays, even though the
    // dialog widget and the cinematic lock are both absent.
    solo::scene_host_begin(s, 700.0, true, false, false, 0);
    solo::SceneHostEv ev = solo::scene_host_step(s, solo::SceneHostTick{700.5, false, 0, false, true}, cfg);
    CHECK(ev == solo::SceneHostEv::opened);
    CHECK(s.st == solo::scOpen);
    CHECK(s.vidEverSeen);
    for (double t = 705.0; t <= 735.0; t += 5.0)
    {
        ev = solo::scene_host_step(s, solo::SceneHostTick{t, false, 0, false, true}, cfg);
        CHECK(ev == solo::SceneHostEv::none);
    }
    CHECK(s.st == solo::scOpen);

    // The player closes: the normal debounce then ends the scene.
    ev = solo::scene_host_step(s, solo::SceneHostTick{735.1, false, 0, false, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    ev = solo::scene_host_step(s, solo::SceneHostTick{735.5, false, 0, false, false}, cfg);
    CHECK(ev == solo::SceneHostEv::none);
    CHECK(s.st == solo::scOpen);
    ev = solo::scene_host_step(s, solo::SceneHostTick{735.9, false, 0, false, false}, cfg);
    CHECK(ev == solo::SceneHostEv::closed);
    CHECK(s.st == solo::scClosed);

    // A video that only ever exposes the live player (no cine at all) still opens.
    solo::scene_host_begin(s, 800.0, true, false, false, 0);
    ev = solo::scene_host_step(s, solo::SceneHostTick{800.2, false, 0, false, true}, cfg);
    CHECK(ev == solo::SceneHostEv::opened);
    CHECK(s.st == solo::scOpen);
}

static void test_client_video()
{
    // The take survives the asynchronous StartNode dispatch for a video scene only.
    solo::SceneApplyPlan v = solo::scene_apply_plan(true, true, false);
    CHECK(v.take);
    CHECK(!v.hostOpen);
    solo::SceneApplyPlan d = solo::scene_apply_plan(false, true, true);
    CHECK(!d.take);
    CHECK(d.hostOpen);
    solo::SceneApplyPlan off = solo::scene_apply_plan(true, false, false);
    CHECK(!off.take);
    CHECK(!off.hostOpen);

    // The host alive flag closes the client video; before the first alive=1 tick only the
    // startup grace may end it, and a missing field never ends it.
    CHECK(!solo::scene_video_dead(false, 1, 10.0, 0.0, 3.0));
    CHECK(!solo::scene_video_dead(true, 1, 10.0, 0.0, 3.0));
    CHECK(solo::scene_video_dead(true, 0, 10.0, 0.0, 3.0));
    CHECK(!solo::scene_video_dead(false, 0, 2.0, 0.0, 3.0));
    CHECK(solo::scene_video_dead(false, 0, 3.5, 0.0, 3.0));
    CHECK(!solo::scene_video_dead(false, -1, 100.0, 0.0, 3.0));
}

static void test_cutscene_helpers()
{
    constexpr std::wstring_view kQuest = L"c_e06_mq02_thecaribbeanexperiment_cutscene";
    CHECK(solo::is_cutscene_quest(kQuest));
    CHECK(solo::is_cutscene_quest(L"c_e06_mq02_signal_a_cutscene"));
    CHECK(!solo::is_cutscene_quest(L"e11_mq03"));

    // The internal start node of the cutscene sub-quest runs while its scene is active.
    CHECK(solo::scene_helper_node(L"c_e06_mq02_thecaribbeanexperiment_cutscene_start", kQuest, true));
    CHECK(solo::scene_helper_node(L"c_e06_mq02_thecaribbeanexperiment_cutscene_setdialog_dalin", kQuest, true));

    // Unrelated quest nodes stay muted, as does anything when the owner is not a cutscene.
    CHECK(!solo::scene_helper_node(L"e11_mq03_setdialog_vartaohr", kQuest, true));
    CHECK(!solo::scene_helper_node(L"c_e06_mq02_other_quest_setdialog_x", kQuest, true));
    CHECK(!solo::scene_helper_node(L"c_e06_mq02_thecaribbeanexperiment_cutscene_onplayerdeathevent", kQuest, true));
    CHECK(!solo::scene_helper_node(L"c_e06_mq02_thecaribbeanexperiment_cutscene_start", kQuest, false));
    CHECK(!solo::scene_helper_node(L"c_e06_mq02_thecaribbeanexperiment_cutscene", kQuest, true));
}

static void test_video_widget_probe()
{
    // A widget left in the viewport but collapsed (or hidden in the viewport) is not a playing video.
    CHECK(!solo::video_widget_on(true, false));
    CHECK(!solo::video_widget_on(false, true));
    CHECK(!solo::video_widget_on(false, false));
    CHECK(solo::video_widget_on(true, true));
}

static void test_spawner_signals()
{
    CHECK(solo::is_npc_spawner_signal("E06_MQ02_C02_SendSignalIllusionVartaEnableSpawnReceiver"));
    CHECK(solo::is_npc_spawner_signal("E06_MQ03_C03_SendSignal_MonolithAfterSignal2EnableSpawnReceiver"));
    CHECK(solo::is_npc_spawner_signal("EQ166_EncounterNPCSpawner_EQ166EnableSpawnReceiver_200901"));
    CHECK(!solo::is_npc_spawner_signal("E06_MQ02_C02_SendSignalIllusionVartaDespawnReceiver"));
    CHECK(!solo::is_npc_spawner_signal("E11_MQ03_OnSignalReceived_Button"));
    CHECK(!solo::is_npc_spawner_signal(""));

    CHECK(solo::is_playvideo_node("E06_MQ02_C01_PlayVideo_ZoneMustGo"));
    CHECK(!solo::is_playvideo_node("E06_MQ02_C01_ItemRemove_Gun"));
}

static void test_vendor_dialog_sid()
{
    // Vendor names count only as a whole token (optionally with a suffix), never inside a longer word.
    CHECK(!solo::is_vendor_dialog_sid(L"E14_MQ02_SetDialog_E14_MQ02_Dialog_RichterRedForest"));
    CHECK(!solo::is_vendor_dialog_sid(L"E03_MQ02_SetDialog_E03_MQ02_Dialog_KunitsaBeforeStar"));
    CHECK(!solo::is_vendor_dialog_sid(L"E04_MQ01_SetDialog_E04_MQ01_Dialog_InjuredNoonBeforeStorage"));
    CHECK(!solo::is_vendor_dialog_sid(L"E05_MQ01_SetDialog_E05_MQ01_Comment_Kudravyj_BeforeStashFound"));
    CHECK(!solo::is_vendor_dialog_sid(L"E01_MQ01_OnSignalReceived_Button"));
    CHECK(solo::is_vendor_dialog_sid(L"E01_SetDialog_Sidorovich_Hello"));
    CHECK(solo::is_vendor_dialog_sid(L"E02_SetDialog_OnTihijBase"));
    CHECK(solo::is_vendor_dialog_sid(L"E02_SetDialog_Doktor_Hananasvili_Hello"));
    CHECK(solo::is_vendor_dialog_sid(L"npc_hellotopic_1"));
}

static void test_scene_teardown_and_end_stamp()
{
    // scene_should_stamp_end stamps only on non-video scenes that actually ran (not start_failed).
    CHECK(solo::scene_should_stamp_end(false, "done"));
    CHECK(solo::scene_should_stamp_end(false, "timeout"));
    CHECK(solo::scene_should_stamp_end(false, "superseded"));
    CHECK(!solo::scene_should_stamp_end(true, "done"));
    CHECK(!solo::scene_should_stamp_end(false, "start_failed"));
    CHECK(!solo::scene_should_stamp_end(false, ""));

    // Normal close with qsceneclose=1 tries surgical close_active_dlg first and skips XClearDialogQueue when clean.
    {
        auto p = solo::scene_teardown_plan(false, true, false, "done", false, false, false, true);
        CHECK(p.run && p.tryCloseFirst && !p.clearQueue);
        CHECK(!solo::scene_fallback_clear_queue(false, true, false));
    }
    // If surgical close fails, dialog stays active, or scene was superseded, falls back to XClearDialogQueue.
    {
        CHECK(solo::scene_fallback_clear_queue(false, false, false));
        CHECK(solo::scene_fallback_clear_queue(false, true, true));
        CHECK(solo::scene_fallback_clear_queue(true, true, false));
    }
    // Vendor, active travel cinematic, active scene, or qsceneclose=0 skips teardown.
    {
        CHECK(!solo::scene_teardown_plan(false, true, false, "done", true, false, false, true).run);
        CHECK(!solo::scene_teardown_plan(false, true, false, "done", false, true, false, true).run);
        CHECK(!solo::scene_teardown_plan(false, true, false, "done", false, false, true, true).run);
        auto pOff = solo::scene_teardown_plan(false, true, false, "done", false, false, false, false);
        CHECK(!pOff.run && !pOff.tryCloseFirst && !pOff.clearQueue);
    }
}

int main()
{
    test_chained_dialog();
    test_video_lifecycle();
    test_video_blind_bound();
    test_video_widget_lifecycle();
    test_video_widget_probe();
    test_client_video();
    test_cutscene_helpers();
    test_spawner_signals();
    test_vendor_dialog_sid();
    test_scene_teardown_and_end_stamp();
    std::printf("solo_logic: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
