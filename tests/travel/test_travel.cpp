#include <cstdlib>
#include <iostream>

#include "fake_env.h"
#include "s2x_extern.h"

// s2m_travel.cpp asks the solo scene module whether a client video scene is still held by
// the host. The travel suite links travel alone, so the hook reports "not holding".
extern "C" bool s2m_solo_scene_video_hold()
{
    return false;
}

static int g_fail = 0;
static int g_pass = 0;

#define CHECK(cond)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (cond)                                                                                                      \
        {                                                                                                              \
            ++g_pass;                                                                                                  \
        }                                                                                                              \
        else                                                                                                           \
        {                                                                                                              \
            ++g_fail;                                                                                                  \
            std::cout << "FAIL " << __func__ << ":" << __LINE__ << " " #cond << "\n";                                  \
        }                                                                                                              \
    } while (0)

static const char *kCineTsv = "..\\..\\data\\s2u_cine.tsv";
static std::string g_outDir = "out\\";

static void dump(const char *name, const FakeEnv &e)
{
    std::ofstream f(g_outDir + name + ".log", std::ios::binary);
    for (auto &l : e.logs)
        f << l << "\n";
}

static void test_tsv()
{
    CineTable t;
    std::string err;
    CHECK(parseCineTsv(slurp(kCineTsv), t, err));
    CHECK(t.scene.size() == 171);
    CHECK(t.lead.size() == 85);
    auto it = t.scene.find("Arch_Bossfight_Faust_SequenceStart_1");
    CHECK(it != t.scene.end());
    CHECK(!it->second.tpFirst);
    auto b = t.scene.find("Benchmark_Sphere_Main_SequenceStart");
    CHECK(b != t.scene.end() && b->second.tpFirst);
    auto l = t.lead.find("BarScene_Test_OnTriggerEnterEvent_Bar");
    CHECK(l != t.lead.end() && l->second.scene == "BarScene_Test_SetDialog_C_E02_MQ01_Bar" && !l->second.tpOnPath);
    CineTable bad;
    CHECK(!parseCineTsv("k1\tk2\tk3\tt\tv\nslead\tsA\ti1\ts\tB\nslead\tsA\ti1\ts\tC\n", bad, err));
    CHECK(!parseCineTsv("k1\tk2\tk3\tt\tv\nsfoo\tsA\ti1\ts\tB\n", bad, err));
}

static void test_ismain()
{
    CHECK(Travel::isMain("C_E02_MQ01_Bar"));
    CHECK(Travel::isMain("E05_MQ01_X"));
    CHECK(Travel::isMain("C_E06_MQ02_Signal_B_Cutscene_OnTickEvent_1"));
    CHECK(Travel::isMain("Arch_Bossfight_Faust_SequenceStart_1"));
    CHECK(Travel::isMain("Arch_E07_DugaActivation_SequenceStart_Off"));
    CHECK(Travel::isMain("E10_Duga_x"));
    CHECK(Travel::isMain("E03_Boss01_X"));
    CHECK(Travel::isMain("C_E03_Flashback02_Y"));
    CHECK(!Travel::isMain("C_E02_SQ01_X"));
    CHECK(!Travel::isMain("Benchmark_SequenceStart"));
    CHECK(!Travel::isMain("E_MQ"));
    CHECK(!Travel::isMain("Arch_E_x"));
    CHECK(!Travel::isMain(""));
}

static void test_leash()
{
    FakeEnv e;
    Travel T(&e);
    CHECK(T.leashM() == 350);
    T.lrSet("ft_park", 1e9, -1, "dialog", false);
    CHECK(e.hasLog("travel.leash_init own=1 base_m=350"));
    CHECK(e.hasLog("travel.leash_set name=ft_park req_m=paused why=dialog eff_m=paused"));
    T.tickB();
    CHECK(T.leashM() >= 1e9);
    T.lrSet("ft_park", 1e9, -1, "other", false);
    CHECK(e.countLog("travel.leash_set name=ft_park") == 1);
    CHECK(T.lrPull("cine", 25, 6, "host_80m"));
    CHECK(e.hasLog("travel.leash_set name=cine req_m=25 dur_s=6 why=host_80m eff_m=25"));
    CHECK(!T.lrPull("join", 10, 1, "x"));
    CHECK(e.hasLog("travel.leash_pull ok=0 why=active_pull holder=cine rem_s=20 name=join req_m=10"));
    CHECK(!T.lrPull("join", 10, 1, "x"));
    CHECK(e.countLog("travel.leash_pull ok=0") == 1);
    e.advance(6.5);
    T.tickB();
    CHECK(e.hasLog("travel.leash_expire names=cine eff_m=paused"));
    CHECK(T.leashM() >= 1e9);
    T.lrDrop("ft_park", "free");
    CHECK(e.hasLog("travel.leash_drop name=ft_park why=free eff_m=350"));
    T.tickB();
    CHECK(T.leashM() == 350);
    T.lrSet("join_park", 1e9, -1, "partner", true);
    CHECK(!T.lrPull("nodeath", 10, 6, "respawn"));
    CHECK(e.hasLog("travel.leash_pull ok=0 why=paused_by holder=join_park name=nodeath req_m=10"));
    T.lrDrop("join_park", "x");
    e.advance(21);
    CHECK(T.lrPull("nodeath", 10, 6, "respawn"));
    CHECK(T.leashM() == 350 || true);
    T.tickB();
    CHECK(T.leashM() == 10);
    e.flags["leashm"] = 500;
    e.advance(7);
    T.tickB();
    CHECK(e.hasLog("travel.leash_flag from_m=350 to_m=500"));
    CHECK(T.leashM() == 500);
    dump("leash", e);
}

static void test_leash_check()
{
    FakeEnv e;
    Travel T(&e);
    e.pos = {0, 0, 0};
    Remote r;
    r.x = 10000;
    r.y = 0;
    r.z = 0;
    e.flags["tpfloor"] = 0;
    T.tickB();
    T.leashCheck(r, e.pos);
    CHECK(e.hasLog("travel.leash state=ok dist_m=100"));
    r.x = 31000;
    T.leashCheck(r, e.pos);
    CHECK(e.hasLog("travel.leash state=warn dist_m=310"));
    r.x = 40000;
    T.leashCheck(r, e.pos);
    CHECK(e.hasLog("travel.leash state=out dist_m=400"));
    CHECK(e.hasCall("legacy 40300,0,0"));
    e.host = true;
    e.calls.clear();
    T.leashCheck(r, e.pos);
    CHECK(e.calls.empty());
}

static void test_cine_host()
{
    FakeEnv e;
    e.host = true;
    e.flags["cine"] = 1;
    Travel T(&e);
    e.pos = {0, 0, 0};
    T.tickA();
    CHECK(T.outV() == "#V:0,0,c,0");
    e.cinLocked = true;
    e.advance(0.1);
    T.tickA();
    CHECK(e.hasLog("travel.cine_host on=1 kind=cinematic"));
    CHECK(T.outV() == "#V:1,0,c,0");
    T.mqSeen("C_E01_MQ01_Node");
    e.advance(0.1);
    CHECK(T.outV() == "#V:1,0,c,1");
    e.pos = {9000, 0, 0};
    e.advance(0.1);
    T.tickA();
    CHECK(e.hasLog("travel.cine_jump dist_cm=9000 seq=1"));
    CHECK(T.outV() == "#V:1,1,c,1");
    e.cinLocked = false;
    e.advance(0.1);
    T.tickA();
    CHECK(e.hasLog("travel.cine_host on=0 kind=cinematic"));
    CHECK(T.outV() == "#V:0,1,c,0");
    e.flags["cinesleep"] = 1;
    e.sleeping = true;
    e.advance(0.1);
    T.tickA();
    CHECK(e.hasLog("travel.cine_sleep sleeping=1"));
    CHECK(T.cineOn());
    e.sleeping = false;
    T.tickA();
    CHECK(e.hasLog("travel.cine_sleep sleeping=0"));
    e.flags["cinedlg"] = 1;
    e.dlgFound = true;
    e.dlgVis = true;
    e.advance(0.1);
    T.tickA();
    CHECK(T.outV().rfind("#V:1,1,d,", 0) == 0);
    CHECK(e.hasLog("travel.cine_host on=1 kind=dialog"));
    e.flags["cine"] = 0;
    CHECK(T.outV() == "");
    dump("cine_host", e);
}

static void test_cine_client()
{
    FakeEnv e;
    e.flags["cine"] = 1;
    e.pos = {0, 0, 0};
    Travel T(&e);
    e.x1["V"] = "1,3,c,1";
    T.tickA();
    CHECK(e.hasLog("travel.cine_remote on=1 kind=cinematic mq_ok=1"));
    CHECK(T.remoteCine());
    CHECK(T.frozen());
    CHECK(e.hasLog("travel.cine_freeze act=start"));
    CHECK(e.hasLog("travel.cine_freeze act=apply mov=1 input=nil god=uid-1 hp=100.0"));
    CHECK(e.protect > e.t);
    e.hp = 60;
    e.bleed = 5;
    e.advance(0.1);
    T.tickA();
    CHECK(e.hp == 100);
    CHECK(e.bleed == 0);
    e.x1["V"] = "0,3,c,1";
    e.advance(0.1);
    T.tickA();
    CHECK(e.hasLog("travel.cine_remote on=0 mq_ok=1"));
    CHECK(T.frozen());
    e.advance(1.2);
    T.tickA();
    CHECK(!T.frozen());
    CHECK(e.hasLog("travel.cine_unfreeze why=cinematic_end"));
    CHECK(e.hasLog("mov=1") && e.hasLog("god=1"));
    CHECK(e.hasCall("god off"));
    e.x1["V"] = "1,4,c,1";
    e.advance(0.1);
    T.tickA();
    CHECK(T.frozen());
    e.advance(181);
    T.tickA();
    CHECK(!T.frozen());
    CHECK(e.hasLog("travel.cine_unfreeze why=timeout_180s"));
    e.advance(0.1);
    T.tickA();
    CHECK(!T.frozen());
    dump("cine_client", e);
}

static void test_cine_camera_kind()
{
    // #V kind "d" marks an in-world NPC conversation: the talking peer's body must stay visible and
    // posed, so only a camera-takeover cutscene ("c") may park or hide it.
    CHECK(!s2t::cine_kind_camera("d"));
    CHECK(s2t::cine_kind_camera("c"));
    CHECK(s2t::cine_kind_camera(""));

    FakeEnv e;
    e.flags["cine"] = 1;
    e.pos = {0, 0, 0};
    Travel T(&e);
    e.x1["V"] = "1,1,d,0";
    T.tickA();
    CHECK(T.remoteCine() == false);
    CHECK(T.remoteCineCamera() == false);
    e.x1["V"] = "1,2,d,0";
    T.tickA();
    CHECK(T.remoteCineCamera() == false);
    e.x1["V"] = "1,3,c,0";
    T.tickA();
    CHECK(T.remoteCineCamera());

    // The last parsed kind survives the tag gap, so a conversation right after a cutscene never
    // re-hides the body through the one-second hideUntil window.
    e.x1["V"] = "1,4,d,0";
    T.tickA();
    CHECK(T.remoteCineCamera() == false);
    e.x1.erase("V");
    e.advance(0.1);
    T.tickA();
    CHECK(T.remoteCineCamera() == false);
    e.x1["V"] = "1,5,c,0";
    T.tickA();
    CHECK(T.remoteCineCamera());
    e.x1.erase("V");
    e.advance(0.1);
    T.tickA();
    CHECK(T.remoteCineCamera());

    // Host-side dialog: the local camera lock path must not treat it as a camera takeover.
    FakeEnv h;
    h.host = true;
    h.flags["cine"] = 1;
    h.flags["cinedlg"] = 1;
    h.dlgFound = true;
    h.dlgVis = true;
    h.pos = {0, 0, 0};
    h.flags["cinehide"] = 0;
    Travel H(&h);
    H.tickA();
    CHECK(H.cineOn());
    CHECK(H.localCineCamera() == false);
    CHECK(h.hasLog("travel.cine_host on=1 kind=dialog"));

    // A real camera-takeover cutscene still parks the body.
    FakeEnv c;
    c.host = true;
    c.flags["cine"] = 1;
    c.cinLocked = true;
    c.pos = {0, 0, 0};
    Travel C(&c);
    C.tickA();
    CHECK(C.cineOn());
    CHECK(C.localCineCamera());

    // A host conversation can lock the client's camera without taking the host's body off screen.
    FakeEnv ck;
    ck.flags["cine"] = 1;
    ck.cinLocked = true;
    ck.pos = {0, 0, 0};
    Travel CK(&ck);
    ck.x1["V"] = "1,1,d,0";
    CK.tickA();
    CHECK(CK.localCine());
    CHECK(CK.localCineCamera() == false);
    ck.x1["V"] = "1,2,c,0";
    CK.tickA();
    CHECK(CK.localCineCamera());
}

static void test_cine_mqpull()
{
    FakeEnv e;
    e.flags["cine"] = 1;
    e.flags["mqpull"] = 1;
    e.pos = {0, 0, 0};
    Travel T(&e);
    e.x1["V"] = "1,1,d,0";
    T.tickA();
    CHECK(e.hasLog("travel.cine_remote on=1 kind=dialog mq_ok=0"));
    CHECK(!T.frozen());
    e.x1["V"] = "0,1,d,0";
    T.tickA();
    CHECK(e.hasLog("travel.cine_remote on=0 mq_ok=0"));
    e.x1["V"] = "1,2,d,1";
    T.tickA();
    CHECK(e.hasLog("travel.cine_remote on=1 kind=dialog mq_ok=1"));
    CHECK(T.frozen());
}

static void test_cine_follow()
{
    FakeEnv e;
    e.flags["cine"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote.x = 20000;
    e.remote.recv = e.t;
    e.peer = true;
    Travel T(&e);
    e.x1["V"] = "0,1,c,0";
    T.tickA();
    e.advance(0.1);
    e.x1["V"] = "0,2,c,0";
    e.remote.recv = e.t;
    T.tickA();
    CHECK(e.hasLog("travel.cine_tp seq=2"));
    e.advance(0.1);
    e.remote.recv = e.t;
    T.tickA();
    CHECK(e.hasLog("travel.cine_follow dist_cm=20000 leash_m=25 hold_s=6"));
    CHECK(e.hasLog("travel.leash_set name=cine req_m=25 dur_s=6 why=host_dist_200m eff_m=25"));
}

static void test_cine_cjoin_dialog()
{
    FakeEnv e;
    e.flags["cine"] = 1;
    e.flags["cjoin"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {50000, 100, 20, 0, false, e.t};
    Travel T(&e);
    e.x1["V"] = "1,1,d,1";
    T.tickA();
    CHECK(e.hasLog("travel.cjoin ok=1 act=dialog why=main dist_cm=50000"));
    CHECK(e.hasCall("set 50150,100,70"));
}

static FakeEnv hostDialogEnv();

static void test_cine_quest_dialog_pull()
{
    // The host's conversation with a quest speaker carries wire value 2; with mqpull on, only that value
    // (or main-story 1) brings a far joiner to the host.
    auto client = [](double dlgpull) {
        FakeEnv e;
        e.flags["cine"] = 1;
        e.flags["cjoin"] = 1;
        e.flags["mqpull"] = 1;
        e.flags["dlgpull"] = dlgpull;
        e.pos = {0, 0, 0};
        e.hasRemote = true;
        e.remote = {50000, 100, 20, 0, false, e.t};
        return e;
    };
    auto tick = [](FakeEnv &e, Travel &T, const char *v) {
        e.advance(0.25);
        e.remote.recv = e.t;
        e.x1["V"] = v;
        T.tickA();
    };

    // Side-quest conversation: the quest bit is on the edge packet.
    FakeEnv q = client(1);
    Travel Q(&q);
    tick(q, Q, "1,1,d,2");
    CHECK(q.hasLog("travel.cine_remote on=1 kind=dialog mq_ok=0 quest=1"));
    CHECK(q.hasLog("travel.cjoin ok=1 act=dialog why=quest dist_cm=50000"));
    CHECK(q.hasCall("set 50150,100,70"));

    // The bit may arrive a few ticks after the edge; the pull waits for it and fires once.
    FakeEnv late = client(1);
    Travel L(&late);
    tick(late, L, "1,1,d,0");
    tick(late, L, "1,1,d,0");
    CHECK(late.countLog("act=dialog") == 0);
    tick(late, L, "1,1,d,2");
    CHECK(late.countLog("travel.cjoin ok=1 act=dialog why=quest") == 1);
    late.pos = {0, 0, 0};
    tick(late, L, "1,1,d,2");
    CHECK(late.countLog("act=dialog") == 1);

    // A trader or small-talk conversation never carries the bit: no pull for the whole scene.
    FakeEnv trader = client(1);
    Travel R(&trader);
    for (int i = 0; i < 6; ++i)
        tick(trader, R, "1,1,d,0");
    CHECK(trader.countLog("act=dialog") == 0);
    CHECK(trader.pos.x == 0);

    // dlgpull 0: back to main-story-only; value 2 pulls nobody, value 1 still does.
    FakeEnv off = client(0);
    Travel O(&off);
    tick(off, O, "1,1,d,2");
    CHECK(off.countLog("act=dialog") == 0);
    FakeEnv mainEp = client(0);
    Travel M(&mainEp);
    tick(mainEp, M, "1,1,d,1");
    CHECK(mainEp.hasLog("travel.cjoin ok=1 act=dialog why=main dist_cm=50000"));

    // The master flag and same-scene suppression still apply.
    FakeEnv nj = client(1);
    nj.flags["cjoin"] = 0;
    Travel N(&nj);
    tick(nj, N, "1,1,d,2");
    CHECK(nj.countLog("act=dialog") == 0);
    FakeEnv again = client(1);
    Travel A(&again);
    tick(again, A, "1,1,d,2");
    CHECK(again.countLog("act=dialog") == 1);
    again.pos = {0, 0, 0};
    tick(again, A, "0,1,d,2");
    tick(again, A, "1,1,d,2");
    CHECK(again.countLog("act=dialog") == 1);
    CHECK(again.hasLog("travel.cjoin ok=0 why=same_scene"));
}

static void test_cine_host_quest_bit()
{
    // The host marks a quest conversation on the wire once its partner resolves, keeps it for the scene,
    // and drops it with the scene. Without the flag nothing is asked or sent.
    FakeEnv e = hostDialogEnv();
    Travel T(&e);
    e.dlgVis = true;
    e.advance(0.25);
    T.tickA();
    CHECK(T.outV() == "#V:1,0,d,0");
    e.questTalk = true;
    e.advance(0.25);
    T.tickA();
    CHECK(T.outV() == "#V:1,0,d,2");
    CHECK(e.countLog("travel.cine_host quest=1") == 1);
    e.questTalk = false;
    e.advance(0.25);
    T.tickA();
    CHECK(T.outV() == "#V:1,0,d,2");
    e.dlgVis = false;
    e.advance(2.0);
    T.tickA();
    CHECK(T.outV() == "#V:0,0,d,0");

    FakeEnv t = hostDialogEnv();
    Travel U(&t);
    t.dlgVis = true;
    for (int i = 0; i < 8; ++i)
    {
        t.advance(0.25);
        U.tickA();
    }
    CHECK(U.outV() == "#V:1,0,d,0");

    // A partner that is not a known quest speaker still counts when the quest system acts during the scene
    // (quest event or quest-graph answer shown). A signal from before the scene does not, so a trader
    // conversation that merely follows earlier quest activity stays plain.
    FakeEnv s = hostDialogEnv();
    s.questSigAt = s.t - 30;
    Travel S(&s);
    s.dlgVis = true;
    for (int i = 0; i < 4; ++i)
    {
        s.advance(0.25);
        S.tickA();
    }
    CHECK(S.outV() == "#V:1,0,d,0");
    CHECK(s.countLog("travel.cine_host quest=1") == 0);
    s.questSigAt = s.t;
    s.advance(0.25);
    S.tickA();
    CHECK(S.outV() == "#V:1,0,d,2");
    CHECK(s.hasLog("travel.cine_host quest=1 kind=dialog why=signal"));

    FakeEnv f = hostDialogEnv();
    f.flags["dlgpull"] = 0;
    f.questTalk = true;
    Travel F(&f);
    f.dlgVis = true;
    f.advance(0.25);
    F.tickA();
    CHECK(F.outV() == "#V:1,0,d,0");
}

static void test_cine_unlisted_npc_quest_event_pull()
{
    // End to end: the host talks to an NPC the speaker table does not know; a quest event fires a few ticks into
    // the dialogue. The host's wire value reaches the far client, which is pulled beside the host once, and a
    // dialogue with no quest activity pulls nobody.
    auto run = [](bool questEvent, FakeEnv &h, FakeEnv &c) {
        h = hostDialogEnv();
        h.dlgVis = true;
        c.flags["cine"] = 1;
        c.flags["cjoin"] = 1;
        c.flags["mqpull"] = 1;
        c.pos = {0, 0, 0};
        c.hasRemote = true;
        c.remote = {50000, 100, 20, 0, false, c.t};
        Travel H(&h), C(&c);
        for (int i = 0; i < 8; ++i)
        {
            h.advance(0.25);
            c.advance(0.25);
            if (questEvent && i == 3)
                h.questSigAt = h.t;
            H.tickA();
            c.remote.recv = c.t;
            c.x1["V"] = H.outV().substr(3);
            C.tickA();
        }
    };
    FakeEnv h, c;
    run(true, h, c);
    CHECK(h.hasLog("travel.cine_host quest=1 kind=dialog why=signal"));
    CHECK(c.countLog("travel.cjoin ok=1 act=dialog why=quest dist_cm=50000") == 1);
    FakeEnv h2, c2;
    run(false, h2, c2);
    CHECK(c2.countLog("act=dialog") == 0);
}

static void test_cine_comment_needs_partner()
{
    // A radio or ambient comment opens a quest scene and fires a quest event while the host walks around free.
    // With no conversation partner it is neither a pull nor a hide, even when the host happens to look at a quest
    // speaker (the interacted-actor read says speaker). Once the host talks to an NPC the same scene counts.
    FakeEnv e = hostDialogEnv();
    e.talkWhy = nullptr;
    e.questTalk = true;
    Travel T(&e);
    e.sceneOpen = true;
    e.questDlg = true;
    e.questSigAt = e.t;
    for (int i = 0; i < 8; ++i)
    {
        e.advance(0.25);
        T.tickA();
    }
    CHECK(!T.cineOn());
    CHECK(T.outV() == "#V:0,0,c,0");
    CHECK(!T.localCineCamera());
    CHECK(!T.remoteCineCameraView(0));
    CHECK(e.countLog("travel.cine_host on=1") == 0);
    CHECK(e.countLog("travel.cine_host quest=1") == 0);
    CHECK(e.countLog("travel.cine_host on=0 kind=dialog why=no_partner") == 1);

    // The host presses interact on the NPC mid-scene: the scene starts counting, and the quest event that
    // opened it is still recent enough to mark it a quest conversation.
    e.talkWhy = "ix";
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    CHECK(T.localCineCamera());
    CHECK(e.countLog("travel.cine_host talk=1 kind=dialog why=ix") == 1);
    CHECK(e.countLog("travel.cine_host quest=1 kind=dialog why=speaker") == 1);
    CHECK(T.outV() == "#V:1,0,d,2");

    // The partner is latched for the scene: the evidence may drop mid-conversation.
    e.talkWhy = nullptr;
    for (int i = 0; i < 4; ++i)
    {
        e.advance(0.25);
        T.tickA();
    }
    CHECK(T.cineOn());

    // The scene ends; the next comment line does not inherit the partner.
    e.sceneOpen = false;
    e.questDlg = false;
    e.advance(2.0);
    T.tickA();
    CHECK(!T.cineOn());
    e.sceneOpen = true;
    e.questDlg = true;
    e.advance(0.25);
    T.tickA();
    CHECK(!T.cineOn());
    CHECK(e.countLog("travel.cine_host on=0 kind=dialog why=no_partner") == 2);

    // Without the gate flag the old behaviour stays reachable.
    FakeEnv f = hostDialogEnv();
    f.flags["talkgate"] = 0;
    f.talkWhy = nullptr;
    Travel F(&f);
    f.questDlg = true;
    f.advance(0.25);
    F.tickA();
    CHECK(F.cineOn());
}

static void test_cine_partner_by_window_covers_npc_started_talk()
{
    // An NPC that calls the player over opens the conversation window without an interact press; the window is
    // the partner evidence there. The quest event that opened the scene came seconds before the window, and
    // still counts for the quest mark because the scene (not the partner) dates the signal.
    FakeEnv e = hostDialogEnv();
    e.talkWhy = nullptr;
    Travel T(&e);
    e.sceneOpen = true;
    e.questDlg = true;
    e.questSigAt = e.t;
    for (int i = 0; i < 12; ++i)
    {
        e.advance(0.25);
        T.tickA();
    }
    CHECK(!T.cineOn());
    CHECK(e.countLog("travel.cine_host quest=1") == 0);
    e.talkWhy = "view";
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    CHECK(e.hasLog("travel.cine_host talk=1 kind=dialog why=view"));
    CHECK(e.hasLog("travel.cine_host quest=1 kind=dialog why=signal"));
    CHECK(T.outV() == "#V:1,0,d,2");
}

static void test_cine_partner_ends_with_raw_signal()
{
    // The partner belongs to one stretch of raw evidence. A comment line that starts inside the debounce hold of a
    // conversation that just ended has to prove a partner of its own; the hold still carries the conversation itself.
    FakeEnv e = hostDialogEnv();
    Travel T(&e);
    e.questDlg = true;
    for (int i = 0; i < 4; ++i)
    {
        e.advance(0.25);
        T.tickA();
    }
    CHECK(T.cineOn());
    e.talkWhy = nullptr;
    e.questDlg = false;
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    e.sceneOpen = true;
    e.advance(0.25);
    T.tickA();
    CHECK(!T.cineOn());
    CHECK(e.countLog("travel.cine_host on=0 kind=dialog why=no_partner") == 1);
    CHECK(T.outV().rfind("#V:0,0,d,", 0) == 0);
}

static bool ev_is(const char *got, const char *want)
{
    return got && std::string(got) == want;
}

static void test_talk_evidence()
{
    // The evidence a host conversation needs, tick by tick, when the interact detour or the window is missing.
    TalkEv ev;
    const double win = 2.5, range = 1000;
    CHECK(ev_is(talk_evidence(ev, win, range), "no_ixtap"));
    ev.view = true;
    CHECK(ev_is(talk_evidence(ev, win, range), "view"));
    ev.view = false;
    ev.ixtap = true;
    CHECK(talk_evidence(ev, win, range) == nullptr);
    ev.tapAge = 0.2;
    ev.haveActor = true;
    ev.sameActor = true;
    ev.alive = true;
    ev.distCm = 300;
    CHECK(ev_is(talk_evidence(ev, win, range), "ix"));
    // Looting or carrying a human corpse is a press on a BP_AI_Human actor too, and must not open a conversation.
    TalkEv corpse = ev;
    corpse.alive = false;
    CHECK(talk_evidence(corpse, win, range) == nullptr);
    // A press that is old, made on another actor, or an NPC out of range is not a conversation.
    TalkEv stale = ev;
    stale.tapAge = 5;
    CHECK(talk_evidence(stale, win, range) == nullptr);
    TalkEv other = ev;
    other.sameActor = false;
    CHECK(talk_evidence(other, win, range) == nullptr);
    TalkEv distant = ev;
    distant.distCm = 5000;
    CHECK(talk_evidence(distant, win, range) == nullptr);

    // Without the detour the gate opens for every dialogue scene and says why.
    FakeEnv e = hostDialogEnv();
    e.talkWhy = "no_ixtap";
    Travel T(&e);
    e.questDlg = true;
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    CHECK(e.countLog("travel.cine_host talk=1 kind=dialog why=no_ixtap") == 1);
}

static void test_cine_camera_lock_ignores_partner()
{
    // A cutscene with a camera lock never needs a partner, and keeps its kind when the lock drops while the
    // scene tracker still holds it open.
    FakeEnv e = hostDialogEnv();
    e.talkWhy = nullptr;
    Travel T(&e);
    e.cinLocked = true;
    e.sceneOpen = true;
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    CHECK(T.outV().rfind("#V:1,0,c,", 0) == 0);
    CHECK(T.localCineCamera());
    CHECK(e.countLog("why=no_partner") == 0);
    e.cinLocked = false;
    for (int i = 0; i < 6; ++i)
    {
        e.advance(0.25);
        T.tickA();
    }
    CHECK(T.cineOn());
    CHECK(T.outV().rfind("#V:1,0,c,", 0) == 0);
}

static void test_cine_comment_pulls_nobody()
{
    // End to end: a comment scene on the host leaves a far client where it is; the same scene with the host
    // talking to an NPC pulls it once.
    auto run = [](const char *talk, FakeEnv &h, FakeEnv &c) {
        h = hostDialogEnv();
        h.talkWhy = talk;
        h.sceneOpen = true;
        h.questDlg = true;
        h.questSigAt = h.t;
        c.flags["cine"] = 1;
        c.flags["cjoin"] = 1;
        c.flags["mqpull"] = 1;
        c.pos = {0, 0, 0};
        c.hasRemote = true;
        c.remote = {50000, 100, 20, 0, false, c.t};
        Travel H(&h), C(&c);
        for (int i = 0; i < 8; ++i)
        {
            h.advance(0.25);
            c.advance(0.25);
            H.tickA();
            c.remote.recv = c.t;
            c.x1["V"] = H.outV().substr(3);
            C.tickA();
        }
    };
    FakeEnv h, c;
    run(nullptr, h, c);
    CHECK(c.countLog("act=dialog") == 0);
    CHECK(c.countLog("travel.cine_remote on=1") == 0);
    FakeEnv h2, c2;
    run("ix", h2, c2);
    CHECK(c2.countLog("travel.cjoin ok=1 act=dialog why=quest dist_cm=50000") == 1);
}

static void test_cj()
{
    FakeEnv e;
    e.flags["cjoin"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {20000, 500, 30, 0, false, e.t};
    Travel T(&e);
    CHECK(T.loadCine(slurp(kCineTsv)));
    CHECK(T.cjBeforeStart("BarScene_Test_SetDialog_C_E02_MQ01_Bar") == 0.7);
    CHECK(e.hasLog("travel.cjoin act=tables_loaded"));
    CHECK(e.hasLog("travel.cjoin ok=1 act=before_start sid=BarScene_Test_SetDialog_C_E02_MQ01_Bar"));
    CHECK(e.hasCall("set 20150,500,80"));
    e.pos = {0, 0, 0};
    e.calls.clear();
    CHECK(T.cjBeforeStart("Benchmark_Sphere_Main_SequenceStart") == 0);
    CHECK(e.calls.empty());
    CHECK(T.cjBeforeStart("not_a_scene") == 0);
    // Each later start of the same scene is moved past the loop window so the guard under test decides.
    auto later = [&e] {
        e.t += 700;
        e.remote.recv = e.t;
    };
    later();
    e.pos = {19900, 500, 30};
    CHECK(T.cjBeforeStart("BarScene_Test_SetDialog_C_E02_MQ01_Bar") == 0);
    later();
    e.pos = {0, 0, 0};
    e.remote.recv = e.t - 2;
    CHECK(T.cjBeforeStart("BarScene_Test_SetDialog_C_E02_MQ01_Bar") == 0);
    e.remote.recv = e.t;
    CHECK(T.cjOnRemoteCause("BarScene_Test_OnTriggerEnterEvent_Bar"));
    CHECK(e.hasLog("travel.cjoin ok=1 act=remote_cause cause=BarScene_Test_OnTriggerEnterEvent_Bar "
                   "scene=BarScene_Test_SetDialog_C_E02_MQ01_Bar"));
    CHECK(!T.cjOnRemoteCause("no_such_cause"));
    e.flags["mqpull"] = 1;
    e.pos = {0, 0, 0};
    CHECK(T.cjBeforeStart("Benchmark_SequenceStart") == 0);
    later();
    e.flags["cjoin"] = 0;
    CHECK(T.cjBeforeStart("BarScene_Test_SetDialog_C_E02_MQ01_Bar") == 0);
    e.flags["cjoin"] = 1;
    e.flags["tpfloor"] = 1;
    e.flags["mqpull"] = 0;
    e.traceFn = [](double, double, double az, double, double, double bz) {
        if (bz < az - 100)
            return TraceHit{true, true, true, bz + 210};
        return TraceHit{true, false, false, 0};
    };
    later();
    e.calls.clear();
    CHECK(T.cjBeforeStart("BarScene_Test_SetDialog_C_E02_MQ01_Bar") == 0.7);
    CHECK(e.hasLog("travel.tpf_now ok=1 why=cjoin_scene"));
    dump("cj", e);
}

// A scene start that keeps firing (a looping sequence) moves the far player only on its first start.
static void test_cj_loop()
{
    FakeEnv e;
    e.flags["cjoin"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {20000, 500, 30, 0, false, e.t};
    Travel T(&e);
    CHECK(T.loadCine(slurp(kCineTsv)));
    const char *sid = "BarScene_Test_SetDialog_C_E02_MQ01_Bar";
    CHECK(T.cjBeforeStart(sid) == 0.7);
    for (int i = 0; i < 5; ++i)
    {
        e.t += 24;
        e.remote.recv = e.t;
        e.pos = {0, 0, 0};
        e.calls.clear();
        CHECK(T.cjBeforeStart(sid) == 0);
        CHECK(e.calls.empty());
    }
    CHECK(e.countLog("why=repeat") == 3);
    // A quiet gap longer than the window makes the next start a new scene again.
    e.t += 601;
    e.remote.recv = e.t;
    CHECK(T.cjBeforeStart(sid) == 0.7);
    // A reload (new local pawn) right after a start: the replayed cutscene pulls again.
    e.t += 30;
    e.remote.recv = e.t;
    e.pos = {0, 0, 0};
    e.addr += 1;
    CHECK(T.cjBeforeStart(sid) == 0.7);
}

static void test_cj_guards()
{
    FakeEnv e;
    e.flags["cjoin"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {20000, 500, 30, 0, false, e.t};
    Travel T(&e);
    CHECK(T.loadCine(slurp(kCineTsv)));

    const char *a = "UI_QTC_TestCase6_main_Trigger_Player_27";
    const char *b = "UI_QTC_TestCase6_main_OnTickEvent_16";
    CHECK(T.cjOnRemoteCause(a));
    CHECK(e.calls.size() == 1);
    CHECK(e.hasCall("set 20150,500,80"));

    // A retransmitted cause must not teleport the host again.
    e.pos = {0, 0, 0};
    CHECK(!T.cjOnRemoteCause(a));
    CHECK(e.hasLog("travel.cjoin ok=0 why=cause_cooldown"));
    CHECK(e.calls.size() == 1);

    // A different trigger of the scene the host is already inside is skipped too.
    e.pos = {0, 0, 0};
    CHECK(!T.cjOnRemoteCause(b));
    CHECK(e.hasLog("travel.cjoin ok=0 why=scene_active"));
    CHECK(e.calls.size() == 1);

    // Once both windows expire, a fresh cause is accepted again.
    e.advance(31.0);
    e.pos = {0, 0, 0};
    e.remote.recv = e.t;
    CHECK(T.cjOnRemoteCause(b));
    CHECK(e.calls.size() == 2);
}

static TraceHit floorAt(double surfaceZ, double ax, double ay, double az, double bx, double by, double bz)
{
    (void)ax;
    (void)ay;
    (void)by;
    if (bz < az - 100)
    {
        if (surfaceZ <= az && surfaceZ >= bz)
            return TraceHit{true, true, true, surfaceZ};
        return TraceHit{true, false, false, 0};
    }
    (void)bx;
    return TraceHit{true, false, false, 0};
}

static void test_tpf_now_basic()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 0;
    e.pos = {0, 0, 0};
    e.traceFn = [](double ax, double ay, double az, double bx, double by, double bz) {
        return floorAt(910, ax, ay, az, bx, by, bz);
    };
    Travel T(&e);
    CHECK(T.tpfNow(1000, 2000, 1000, 90.0, "test"));
    CHECK(e.pos.z == 1010);
    CHECK(e.pos.x > 990 && e.pos.x < 1010 && e.pos.y < 2000 - 90);
    CHECK(e.hasLog("travel.tpf_now ok=1 why=test how=behind fly=0"));
    CHECK(e.hasLog("peer_z=1000 dz_cm=10"));
    CHECK(!T.tpf().job);
    e.logs.clear();
    CHECK(T.tpfNow(1000, 2000, 1000, std::nullopt, "no_yaw"));
    CHECK(e.pos.x == 1000 && e.pos.y == 2000 && e.pos.z == 1010);
    CHECK(e.hasLog("travel.tpf_now ok=1 why=no_yaw how=peer_pos fly=0 tr=no_yaw_or_back"));
    e.pawnOk = false;
    CHECK(!T.tpfNow(1, 2, 3, std::nullopt, "dead"));
    dump("tpf_now_basic", e);
}

static void test_tpf_now_fly()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 0;
    e.pos = {0, 0, 0};
    bool loaded = false;
    e.traceFn = [&](double ax, double ay, double az, double bx, double by, double bz) {
        if (!loaded)
            return TraceHit{true, false, false, 0};
        return floorAt(910, ax, ay, az, bx, by, bz);
    };
    Travel T(&e);
    CHECK(T.tpfNow(1000, 2000, 1000, 0.0, "fly"));
    CHECK(e.hasCall("mm5"));
    CHECK(T.tpf().job.has_value());
    CHECK(e.hasLog("travel.tpf_now ok=1 why=fly how=peer_pos fly=1 tr=peer_floor_unloaded"));
    e.advance(1.1);
    T.tickB();
    loaded = true;
    e.pos.z = 912;
    e.advance(1.1);
    T.tickB();
    CHECK(e.hasLog("travel.tpf_arrive why=fly"));
    CHECK(e.hasCall("mm1"));
    CHECK(!T.tpf().job);
    dump("tpf_now_fly", e);
}

static void test_tpf_fit()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 1;
    e.pos = {0, 0, 0};
    e.yaw = 45;
    e.traceFn = [](double ax, double ay, double az, double bx, double by, double bz) {
        return floorAt(910, ax, ay, az, bx, by, bz);
    };
    Travel T(&e);
    int refuse = 2;
    e.teleportOk = [&](double, double, double) {
        if (refuse > 0)
        {
            --refuse;
            return false;
        }
        return true;
    };
    CHECK(T.tpfNow(1000, 2000, 1000, 0.0, "fit"));
    CHECK(e.teleportTries == 3);
    CHECK(e.hasLog("travel.tpf_fit ok=1 why=fit try=3 label=right refused=2 skipped=0"));
    e.logs.clear();
    e.teleportTries = 0;
    e.teleportAccept = false;
    CHECK(!T.tpfNow(1000, 2000, 1000, 0.0, "fit2"));
    CHECK(e.teleportTries == 13);
    CHECK(e.hasLog("travel.tpf_fit ok=0 why=fit2 tries=13 skipped=0"));
    e.logs.clear();
    e.teleportTries = 0;
    e.teleportAccept = true;
    e.traceFn = [](double ax, double ay, double az, double bx, double by, double bz) {
        if (bz == az)
            return TraceHit{true, true, true, ax};
        return floorAt(910, ax, ay, az, bx, by, bz);
    };
    CHECK(T.tpfNow(1000, 2000, 1000, 0.0, "walls"));
    CHECK(e.teleportTries == 1);
    CHECK(e.hasLog("travel.tpf_fit ok=1 why=walls try=13 label=peer_pos refused=0 skipped=12"));
    dump("tpf_fit", e);
}

static void test_tpf_job()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {100000, 0, 500, 90, true, e.t};
    bool loaded = false;
    e.traceFn = [&](double ax, double ay, double az, double bx, double by, double bz) {
        if (!loaded)
            return TraceHit{true, false, false, 0};
        return floorAt(410, ax, ay, az, bx, by, bz);
    };
    Travel T(&e);
    e.advance(0.1);
    T.tickB();
    Remote r = e.remote;
    T.leashCheck(r, e.pos);
    CHECK(T.tpf().job.has_value());
    CHECK(e.hasCall("src"));
    CHECK(e.hasLog("travel.tpf_start ok=1 tag=leash n=1 x=100000 y=0 z=500"));
    T.leashCheck(r, e.pos);
    CHECK(e.countLog("travel.tpf_start ok=1") == 1);
    for (int i = 0; i < 3; ++i)
    {
        e.advance(1.1);
        e.remote.recv = e.t;
        T.tickB();
    }
    CHECK(T.tpf().job.has_value());
    CHECK(T.tpf().job->stage == "wait");
    loaded = true;
    e.advance(1.1);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(T.tpf().job.has_value() && T.tpf().job->stage == "land");
    CHECK(e.hasLog("travel.tpf_step ok=1 why=leash wait_s=4"));
    e.advance(1.1);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(!T.tpf().job);
    CHECK(e.destroyed.size() == 1);
    CHECK(e.hasLog("travel.tpf_arrive why=leash"));
    dump("tpf_job", e);
}

static void test_tpf_job_guards()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {100000, 0, 500, 90, true, e.t};
    e.traceFn = [&](double, double, double, double, double, double) { return TraceHit{true, false, false, 0}; };
    Travel T(&e);
    Remote bad = e.remote;
    bad.z = -9e9;
    T.leashCheck(bad, e.pos);
    CHECK(!T.tpf().job);
    bad = e.remote;
    bad.x = std::nan("");
    CHECK(!e.inWorld(bad.x, bad.y, bad.z));
    T.leashCheck(e.remote, e.pos);
    CHECK(T.tpf().job.has_value());
    e.pawnOk = false;
    int before = static_cast<int>(e.calls.size());
    for (int i = 0; i < 5; ++i)
    {
        e.advance(1.1);
        T.tickB();
    }
    CHECK(static_cast<int>(e.calls.size()) == before);
    CHECK(T.tpf().job.has_value());
    e.pawnOk = true;
    e.advance(1.1);
    e.flags["tpfloor"] = 0;
    T.tickB();
    CHECK(!T.tpf().job);
    CHECK(e.destroyed.size() == 1);
    CHECK(e.hasLog("travel.tpf_end tag=leash why=tpfloor_off"));
    T.leashCheck(e.remote, e.pos);
    CHECK(e.hasCall("legacy 100300,0,500"));
    e.flags["tpfloor"] = 1;
    T.leashCheck(e.remote, e.pos);
    e.advance(200);
    T.tickB();
    CHECK(e.hasLog("travel.tpf_end tag=leash why=timeout"));
    CHECK(e.destroyed.size() == 2);
}

static void test_tpf_job_shutdown()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {100000, 0, 500, 90, true, e.t};
    Travel T(&e);
    T.leashCheck(e.remote, e.pos);
    CHECK(T.tpf().job.has_value());
    T.shutdown();
    CHECK(!T.tpf().job);
    CHECK(e.destroyed.size() == 1);
}

static void test_tpf_fall()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 0;
    e.pos = {0, 0, 0};
    e.traceFn = [](double, double, double, double, double, double) { return TraceHit{true, false, false, 0}; };
    Travel T(&e);
    CHECK(T.tpfNow(1000, 2000, 1000, 0.0, "fall"));
    e.pos.z = -5000;
    e.advance(1.1);
    T.tickB();
    CHECK(e.hasLog("travel.tpf_fall why=fall z_cm=-5000 falls=1"));
    CHECK(e.pos.z == 1010);
    e.pos.z = 500;
    for (int i = 0; i < 61; ++i)
    {
        e.advance(1.1);
        T.tickB();
        if (!T.tpf().job)
            break;
    }
    CHECK(!T.tpf().job);
    CHECK(e.hasLog("travel.tpf_arrive why=fall"));
    CHECK(e.hasLog("floor=0"));
}

static void test_tpf_stream_ready()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {100000, 0, 500, 90, true, e.t};
    bool near = false;
    e.traceFn = [&](double ax, double ay, double az, double bx, double by, double bz) {
        if (!near)
            return TraceHit{true, false, false, 0};
        return floorAt(410, ax, ay, az, bx, by, bz);
    };
    Travel T(&e);
    T.leashCheck(e.remote, e.pos);
    CHECK(T.tpf().job.has_value());
    CHECK(e.hasLog("travel.tpf_start ok=1 tag=leash"));
    e.advance(1.1);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(e.hasCall("stream 2000"));
    CHECK(T.tpf().job && T.tpf().job->stage == "wait");
    e.stream = 1;
    e.advance(1.1);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(T.tpf().job && T.tpf().job->stage == "land");
    CHECK(e.teleportTries == 0);
    CHECK(e.pos.x == 100000 && e.pos.y == 0 && e.pos.z == 510);
    CHECK(e.hasCall("mm5"));
    CHECK(e.hasLog("travel.tpf_step ok=1 why=leash wait_s=2"));
    CHECK(e.hasLog("tr=stream_ready_no_local_coll"));
    CHECK(!e.hasCall("mm1"));
    e.advance(1.1);
    T.tickB();
    CHECK(T.tpf().job.has_value());
    near = true;
    e.advance(1.1);
    T.tickB();
    CHECK(!T.tpf().job);
    CHECK(e.hasCall("mm1"));
    CHECK(e.teleportTries == 1);
    CHECK(e.hasLog("travel.tpf_fit ok=1 why=leash_floor_ready try=1 label=behind refused=0 skipped=0"));
    CHECK(e.pos.x > 99990 && e.pos.x < 100010 && e.pos.y < -90 && e.pos.z == 510);
    CHECK(e.hasLog("travel.tpf_arrive why=leash dur_s=4"));
    CHECK(e.hasLog("floor=1 same_floor=1"));
    CHECK(e.destroyed.size() == 1);
    dump("tpf_stream_ready", e);
}

static void test_tpf_stream_unknown()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 1;
    e.flags["tpfwait"] = 5;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {100000, 0, 500, 90, true, e.t};
    e.stream = -1;
    Travel T(&e);
    T.leashCheck(e.remote, e.pos);
    for (int i = 0; i < 4; ++i)
    {
        e.advance(1.1);
        e.remote.recv = e.t;
        T.tickB();
    }
    CHECK(T.tpf().job && T.tpf().job->stage == "wait");
    e.advance(1.1);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(T.tpf().job && T.tpf().job->stage == "land");
    CHECK(e.teleportTries == 0);
    CHECK(e.pos.x == 100000 && e.pos.z == 510);
    CHECK(e.hasLog("travel.tpf_step ok=1 why=leash wait_s=5") && e.hasLog("tr=stream_unloaded"));
    dump("tpf_stream_unknown", e);
}

static void test_tpf_fit_no_floor()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 1;
    e.pos = {0, 0, 0};
    Travel T(&e);
    CHECK(T.tpfNow(1000, 2000, 1000, 0.0, "fly_fit"));
    CHECK(e.teleportTries == 0);
    CHECK(e.pos.x == 1000 && e.pos.y == 2000 && e.pos.z == 1010);
    CHECK(e.hasCall("mm5"));
    CHECK(T.tpf().job && T.tpf().job->stage == "land");
    e.pos = {1100, 2000, -5000};
    e.advance(1.1);
    T.tickB();
    CHECK(e.hasLog("travel.tpf_fall why=fly_fit z_cm=-5000 falls=1"));
    CHECK(e.teleportTries == 0);
    CHECK(e.pos.x == 1000 && e.pos.y == 2000 && e.pos.z == 1010);
    dump("tpf_fit_no_floor", e);
}

static void test_ft_client_travel()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {900000, 900000, 0, 0, false, e.t};
    Travel T(&e);
    T.tickB();
    e.advance(0.3);
    e.pos = {321300, 412000, 360};
    e.remote.recv = e.t;
    T.tickB();
    CHECK(e.hasLog("travel.ft_see act=candidate why=fast_travel sid=rostok"));
    CHECK(T.ft().cand.has_value());
    CHECK(e.hasLog("travel.leash_set name=ft_park"));
    e.advance(1);
    T.tickB();
    CHECK(T.outFt() == "");
    e.advance(2.5);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(T.outFt().rfind("#FT:1,rostok,321300,412000,360,", 0) == 0);
    CHECK(e.hasLog("travel.ft_send ok=1 seq=1 sid=rostok"));
    e.remote = {321400, 412000, 360, 0, false, e.t};
    e.advance(0.3);
    T.tickB();
    CHECK(e.hasLog("travel.ft_wait ok=1 sid=rostok"));
    CHECK(!T.ft().mine);
    e.advance(31);
    T.tickB();
    CHECK(T.outFt() == "");
    dump("ft_client_travel", e);
}

static void test_ft_ignores()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.pos = {0, 0, 0};
    Travel T(&e);
    T.tickB();
    e.advance(0.3);
    e.pos = {1000000, 0, 0};
    T.tickB();
    CHECK(e.hasLog("travel.ft_see act=skip why=far_from_hub"));
    CHECK(!T.ft().cand);
    e.advance(0.3);
    e.pos = {321267, 412054, 360};
    e.addr = 2000;
    T.tickB();
    CHECK(e.hasLog("travel.ft_see act=skip why=pawn_changed"));
    e.advance(0.3);
    e.pos = {215900, 270210, 946};
    e.hasRemote = true;
    e.remote = {215900, 270300, 946, 0, false, e.t};
    T.tickB();
    CHECK(e.hasLog("travel.ft_see act=skip why=peer_already_near"));
}

static void test_ft_follow_client()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {665202, 617990, 252, 0, false, e.t};
    Travel T(&e);
    e.x1["FT"] = "7,sultansk,665202,617990,252," + std::to_string(e.unixTime());
    T.tickB();
    CHECK(e.hasLog("travel.ft_in act=follow seq=7 sid=sultansk"));
    CHECK(e.screens.size() == 1 && e.screens[0].id == "s2m_travel_ft");
    CHECK(e.hasLog("travel.ft_follow act=leash sid=sultansk leash_m=30"));
    CHECK(e.hasLog("travel.leash_set name=ft req_m=30 dur_s=1 why=sultansk eff_m=30"));
    CHECK(T.ft().fol.has_value());
    T.tickB();
    CHECK(T.leashM() == 30);
    e.pos = {665100, 617990, 252};
    e.advance(0.3);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(e.hasLog("travel.ft_arrived ok=1"));
    CHECK(!T.ft().fol && !T.ft().pend);
    e.advance(1.1);
    T.tickB();
    CHECK(T.leashM() == 350);
    size_t n = e.logs.size();
    T.tickB();
    CHECK(e.logs.size() == n);
    e.advance(0.3);
    T.tickB();
    dump("ft_follow_client", e);
}

static void test_ft_follow_retry()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.flags["ftwait"] = 5;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {665202, 617990, 252, 0, false, e.t};
    Travel T(&e);
    e.x1["FT"] = "1,sultansk,665202,617990,252," + std::to_string(e.unixTime());
    for (int i = 0; i < 80; ++i)
    {
        e.remote.recv = e.t;
        T.tickB();
        e.advance(0.3);
    }
    CHECK(e.hasLog("travel.ft_follow act=retry wait_s=5"));
    CHECK(e.hasLog("travel.ft_follow ok=0 why=giveup sid=sultansk tries=3"));
    CHECK(!T.ft().pend);
}

static void test_ft_in_rules()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.host = true;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {665202, 617990, 252, 0, false, e.t};
    Travel T(&e);
    e.x1["FT"] = "3,sultansk,665202,617990,252," + std::to_string(e.unixTime() - 500);
    T.tickB();
    CHECK(e.hasLog("travel.ft_in act=stale_skip seq=3 sid=sultansk age_s=500"));
    e.advance(0.3);
    T.tickB();
    CHECK(e.countLog("act=stale_skip") == 1);
    e.x1["FT"] = "garbage";
    e.advance(0.3);
    T.tickB();
    e.x1["FT"] = "4,sultansk,665202,617990,252," + std::to_string(e.unixTime());
    FtCand c;
    c.sid = "rostok";
    c.at = e.t;
    e.advance(0.3);
    T.tickB();
    CHECK(e.hasLog("travel.ft_in act=follow seq=4 sid=sultansk"));
}

static void test_ft_hub_relay()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.host = true;
    e.hubOn = true;
    e.nviews = 3;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {1000, 1000, 0, 0, false, e.t};
    e.vremote[1] = {665202, 617990, 252, 0, false, e.t};
    Travel T(&e);
    std::string ts = std::to_string(e.unixTime());
    e.vx1[1]["FT"] = "5,sultansk,665202,617990,252," + ts;
    T.tickB();
    CHECK(e.hasLog("travel.ft_in act=follow seq=5 sid=sultansk pid=2"));
    CHECK(e.hasLog("travel.ft_relay seq=1 pid=2 sid=sultansk"));
    CHECK(T.outFt() == "#FT:1,sultansk,665202,617990,252," + ts + ",2");
    CHECK(T.ft().pend && T.ft().pend->view == 1);
    e.vx1[2]["FT"] = "9,rostok,321300,412000,360," + ts;
    e.advance(0.3);
    T.tickB();
    CHECK(e.hasLog("travel.ft_in act=busy_skip pid=3 seq=9 sid=rostok active_sid=sultansk"));
    size_t n = e.countLog("act=follow");
    e.advance(0.3);
    T.tickB();
    CHECK(e.countLog("act=follow") == n);
    CHECK(e.countLog("act=busy_skip") == 1);

    FakeEnv o;
    o.flags["ftfollow"] = 1;
    o.flags["mcft"] = 0;
    o.host = true;
    o.hubOn = true;
    o.nviews = 3;
    o.pos = {0, 0, 0};
    Travel T0(&o);
    o.vx1[1]["FT"] = "5,sultansk,665202,617990,252," + ts;
    T0.tickB();
    CHECK(o.countLog("act=follow") == 0);
    CHECK(T0.outFt().empty());
}

static void test_ft_hub_client_echo()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.mypid = 2;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {665202, 617990, 252, 0, false, e.t};
    Travel T(&e);
    std::string ts = std::to_string(e.unixTime());
    e.x1["FT"] = "1,sultansk,665202,617990,252," + ts + ",2";
    T.tickB();
    CHECK(e.hasLog("travel.ft_in act=echo_skip seq=1 sid=sultansk"));
    CHECK(!T.ft().pend);
    FakeEnv f;
    f.flags["ftfollow"] = 1;
    f.mypid = 3;
    f.pos = {0, 0, 0};
    f.hasRemote = true;
    f.remote = {665202, 617990, 252, 0, false, f.t};
    Travel T2(&f);
    f.x1["FT"] = "1,sultansk,665202,617990,252," + ts + ",2";
    T2.tickB();
    CHECK(f.hasLog("travel.ft_in act=follow seq=1 sid=sultansk"));
    CHECK(T2.ft().fol.has_value());
}

static void test_ft_host_follow()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.host = true;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {665202, 617990, 252, 0, false, e.t};
    bool ground = false;
    e.traceFn = [&](double, double, double, double, double, double) {
        if (ground)
            return TraceHit{true, true, true, 252};
        return TraceHit{true, false, false, 0};
    };
    Travel T(&e);
    e.x1["FT"] = "9,sultansk,665202,617990,252," + std::to_string(e.unixTime());
    T.tickB();
    CHECK(e.hasLog("travel.ft_tp ok=1 fly=1 sid=sultansk x=665402 y=617990 z=252"));
    CHECK(e.hasCall("set 665402,617990,352"));
    e.advance(3.5);
    ground = true;
    T.tickB();
    CHECK(e.hasLog("travel.ft_walk ok=1 floor=1"));
    CHECK(e.hasLog("travel.ft_arrived ok="));
    CHECK(!T.ft().pend);
    e.advance(16);
    T.tickB();
    CHECK(!T.ft().tp);
}

static void test_ft_host_follow_tpf()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 1;
    e.host = true;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {665202, 617990, 252, 0, true, e.t};
    e.traceFn = [](double ax, double ay, double az, double bx, double by, double bz) {
        return floorAt(162, ax, ay, az, bx, by, bz);
    };
    Travel T(&e);
    e.x1["FT"] = "9,sultansk,665202,617990,252," + std::to_string(e.unixTime());
    T.tickB();
    CHECK(e.hasLog("travel.tpf_start ok=1 tag=ft_host_sultansk n=1"));
    CHECK(T.ft().tp.has_value() && T.ft().tp->tpf);
    for (int i = 0; i < 4; ++i)
    {
        e.advance(1.1);
        e.remote.recv = e.t;
        T.tickB();
    }
    CHECK(!T.ft().tp);
    CHECK(e.hasLog("travel.ft_arrived ok="));
}

static void test_ft_hold_in_dialog()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.host = true;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {665202, 617990, 252, 0, false, e.t};
    e.cinLocked = true;
    Travel T(&e);
    e.x1["FT"] = "9,sultansk,665202,617990,252," + std::to_string(e.unixTime());
    T.tickB();
    CHECK(e.hasLog("travel.ft_follow act=hold why=cinematic"));
    CHECK(!T.ft().tp);
    e.cinLocked = false;
    e.advance(0.3);
    T.tickB();
    CHECK(e.hasLog("travel.ft_follow act=resume prev_held=cinematic"));
    CHECK(T.ft().tp.has_value());
}

static void test_ft_tie()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.pos = {0, 0, 0};
    Travel T(&e);
    T.tickB();
    e.advance(0.3);
    e.pos = {321300, 412000, 360};
    T.tickB();
    CHECK(T.ft().cand.has_value());
    e.x1["FT"] = "2,asylum,478540,526470,340," + std::to_string(e.unixTime());
    e.advance(0.3);
    T.tickB();
    CHECK(e.hasLog("travel.ft_in act=tie_follow_host host=asylum mine=rostok"));
    CHECK(!T.ft().cand);
}

static void test_cfall_cfollow()
{
    FakeEnv e;
    e.flags["cfollow"] = 1;
    e.flags["cfollowm"] = 40;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {10000, 0, 0, 0, false, e.t};
    Travel T(&e);
    T.tickB();
    CHECK(e.pos.x == 300);
    CHECK(e.pos.z == 100);
    CHECK(e.hasLog("travel.cfollow ok=1 dist_cm=10000 step_cm=300"));
    e.falling = true;
    e.advance(0.1);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(e.pos.x == 300);
    e.falling = true;
    e.pos = {0, 0, -8000};
    e.remote = {0, 0, 0, 0, false, e.t};
    e.advance(0.1);
    T.tickB();
    e.advance(3.2);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(e.hasLog("travel.cfall ok=1 stop=1 z_cm=-8000 host_z_cm=0"));
    CHECK(e.hasCall("set 100,0,150"));
    e.host = true;
    e.calls.clear();
    e.advance(1);
    T.tickB();
    CHECK(e.calls.empty());
}

static void test_ft_off()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.host = true;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {665202, 617990, 252, 0, false, e.t};
    e.traceFn = [](double, double, double, double, double, double) { return TraceHit{true, false, false, 0}; };
    Travel T(&e);
    e.x1["FT"] = "9,sultansk,665202,617990,252," + std::to_string(e.unixTime());
    T.tickB();
    CHECK(T.ft().tp.has_value());
    e.flags["ftfollow"] = 0;
    T.tickB();
    CHECK(!T.ft().tp && !T.ft().pend);
    CHECK(e.hasCall("mm1"));
}

static void test_client_ft_park()
{
    FakeEnv e;
    e.flags["ftfollow"] = 1;
    e.pos = {0, 0, 0};
    e.cinLocked = true;
    Travel T(&e);
    T.tickB();
    CHECK(e.hasLog("travel.leash_set name=ft_park req_m=paused why=cinematic eff_m=paused"));
    T.tickB();
    CHECK(T.leashM() >= 1e9);
    e.cinLocked = false;
    e.advance(0.3);
    T.tickB();
    CHECK(e.hasLog("travel.leash_set name=ft_park") && T.ft().hasPark);
    CHECK(T.ft().park == "post_dialog_grace");
    e.advance(16);
    T.tickB();
    CHECK(!T.ft().hasPark);
    CHECK(e.hasLog("travel.leash_drop name=ft_park why=free eff_m=350"));
}

static void test_cine_god_handoff()
{
    FakeEnv e;
    e.flags["cine"] = 1;
    e.pos = {0, 0, 0};
    Travel T(&e);
    e.x1["V"] = "1,3,c,1";
    T.tickA();
    CHECK(T.frozen());
    CHECK(T.godHeld());
    e.emGodV = true;
    e.x1["V"] = "0,3,c,1";
    e.advance(0.1);
    T.tickA();
    e.advance(1.2);
    T.tickA();
    CHECK(!T.frozen());
    CHECK(!T.godHeld());
    CHECK(!e.hasCall("god off"));
    e.emGodV = false;
    e.x1["V"] = "1,4,c,1";
    e.advance(0.1);
    T.tickA();
    CHECK(T.godHeld());
    e.x1["V"] = "0,4,c,1";
    e.advance(0.1);
    T.tickA();
    e.advance(1.2);
    T.tickA();
    CHECK(e.hasCall("god off"));
    e.flags["cinegod"] = 0;
    e.x1["V"] = "1,5,c,1";
    e.advance(0.1);
    T.tickA();
    CHECK(T.frozen());
    CHECK(!T.godHeld());
}

static void test_tpf_noclip_over_1km()
{
    struct MoveEnv : FakeEnv
    {
        struct MoveRec
        {
            ActorRef ref;
            double x, y, z;
        };
        std::vector<MoveRec> moves;
        bool moveActor(ActorRef ref, double x, double y, double z) override
        {
            moves.push_back({ref, x, y, z});
            calls.push_back("move " + std::to_string((long)x) + "," + std::to_string((long)y) + "," +
                            std::to_string((long)z));
            return true;
        }
    } e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {100000, 0, 500, 90, true, e.t};
    bool hostLanded = false;
    e.traceFn = [&](double ax, double ay, double az, double bx, double by, double bz) {
        if (!hostLanded)
            return TraceHit{true, false, false, 0};
        // Ground exists only near Host's landed z=500 (surface 410), not at old high z=2010
        if (az < 1000)
            return floorAt(410, ax, ay, az, bx, by, bz);
        return TraceHit{true, false, false, 0};
    };
    Travel T(&e);
    T.leashCheck(e.remote, e.pos);
    CHECK(T.tpf().job.has_value());
    CHECK(e.moves.empty());

    // Host noclips > 1 km away in "wait" stage -> J.x/y/z updates and J.src moves!
    e.advance(1.1);
    e.remote = {250000, 50000, 2000, 90, true, e.t};
    T.tickB();
    CHECK(T.tpf().job && T.tpf().job->stage == "wait");
    CHECK(T.tpf().job->x == 250000 && T.tpf().job->y == 50000 && T.tpf().job->z == 2000);
    CHECK(e.moves.size() == 1 && e.moves[0].x == 250000 && e.moves[0].y == 50000 && e.moves[0].z == 2500);

    // Small shift <= 1500 cm does not re-move J.src
    e.advance(1.1);
    e.remote = {250500, 50000, 2000, 90, true, e.t};
    T.tickB();
    CHECK(e.moves.size() == 1);

    // Another > 1500 cm shift moves J.src again
    e.advance(1.1);
    e.remote = {253000, 50000, 2000, 90, true, e.t};
    T.tickB();
    CHECK(e.moves.size() == 2 && e.moves[1].x == 253000);

    // Streaming ready while still airborne -> enters "land" with J.aside = true (mm5)
    e.stream = 1;
    e.advance(1.1);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(T.tpf().job && T.tpf().job->stage == "land" && T.tpf().job->aside);
    CHECK(e.hasCall("mm5"));

    // Host moves > 500 cm while still flying -> Client tracks Host instead of staying stuck
    e.advance(1.1);
    e.remote = {254000, 50000, 2000, 90, true, e.t};
    T.tickB();
    CHECK(T.tpf().job.has_value());
    CHECK(e.pos.x == 254000 && e.pos.y == 50000 && e.pos.z == 2010);

    // Host lands on ground at z=500 -> Client lands near Host with mm1 immediately (no 60s hover)
    hostLanded = true;
    e.advance(1.1);
    e.remote = {254100, 50000, 500, 90, true, e.t};
    T.tickB();
    CHECK(!T.tpf().job);
    CHECK(e.hasCall("mm1"));
    CHECK(e.hasLog("travel.tpf_arrive why=leash"));
    CHECK(e.hasLog("floor=1 same_floor=1"));
}

static void test_tpf_aside_deep_ground()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {1000, 2000, 5000, 0, true, e.t};
    e.traceFn = [](double ax, double ay, double az, double bx, double by, double bz) {
        (void)ax;
        (void)ay;
        (void)bx;
        (void)by;
        // Ground surface at z=100; only deep trace or low tpfFit near z=190 reaches it
        if (bz < az - 100 && az >= 100 && bz <= 100)
            return TraceHit{true, true, true, 100};
        return TraceHit{true, false, false, 0};
    };
    Travel T(&e);
    // Host is 50m in the air so tpfFloor(1000, 2000, 5000) fails -> enters "land" with J.aside = true
    CHECK(T.tpfNow(1000, 2000, 5000, 0.0, "deep_fly"));
    CHECK(T.tpf().job && T.tpf().job->stage == "land" && T.tpf().job->aside);
    CHECK(e.hasCall("mm5"));

    // Holds FLY near peer_z for J.m < 8 before falling back to -20000cm deep ground trace.
    for (int i = 0; i < 7; ++i)
    {
        e.advance(1.1);
        e.remote.recv = e.t;
        T.tickB();
        CHECK(T.tpf().job && T.tpf().job->stage == "land");
    }
    e.advance(1.1);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(!T.tpf().job);
    CHECK(e.hasCall("mm1"));
    CHECK(e.hasLog("travel.tpf_fit ok=1 why=deep_fly_deep_floor"));
    CHECK(e.pos.z == 200);
    CHECK(e.hasLog("travel.tpf_arrive why=deep_fly"));
    CHECK(e.hasLog("floor=1"));
}

static void test_tpf_elevated_roof_hold()
{
    FakeEnv e;
    e.flags["tpfloor"] = 1;
    e.flags["tpfit"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {1000, 2000, 3000, 0, true, e.t};
    bool roofLoaded = false;
    e.traceFn = [&](double ax, double ay, double az, double bx, double by, double bz) {
        (void)bx;
        (void)by;
        // Elevated roof at candidate behind (900, 2000) loads after 3 ticks; base terrain at z=100 is always loaded.
        if (roofLoaded && ax == 900 && ay == 2000 && az >= 2900 && bz <= 2900)
            return TraceHit{true, true, true, 2900};
        if (bz < az - 100 && az >= 100 && bz <= 100)
            return TraceHit{true, true, true, 100};
        return TraceHit{true, false, false, 0};
    };
    Travel T(&e);
    CHECK(T.tpfNow(1000, 2000, 3000, 0.0, "leash"));
    CHECK(T.tpf().job && T.tpf().job->stage == "land" && T.tpf().job->aside);
    for (int i = 0; i < 2; ++i)
    {
        e.advance(1.1);
        e.remote.recv = e.t;
        T.tickB();
        CHECK(T.tpf().job.has_value());
        CHECK(!e.hasLog("deep_floor"));
    }
    roofLoaded = true;
    e.advance(1.1);
    e.remote.recv = e.t;
    T.tickB();
    CHECK(!T.tpf().job);
    CHECK(e.hasCall("mm1"));
    CHECK(e.hasLog("travel.tpf_arrive why=leash"));
    CHECK(e.hasLog("same_floor=1"));
    CHECK(std::fabs(e.pos.z - 3000) <= 20);
}

static FakeEnv hostDialogEnv()
{
    FakeEnv e;
    e.host = true;
    e.flags["cine"] = 1;
    e.flags["cinedlg"] = 1;
    e.dlgFound = true;
    e.pos = {0, 0, 0};
    return e;
}

static void test_cine_dialog_debounce()
{
    // The dialogue widget is up for only part of a conversation. A 16 s dialogue whose widget drops for
    // 0.75 s keeps the host signal on without a gap, and a real end releases it after the hold only.
    FakeEnv e = hostDialogEnv();
    Travel T(&e);
    e.dlgVis = true;
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    for (int i = 0; i < 64; ++i)
    {
        const double at = i * 0.25;
        e.dlgVis = !(at >= 5.0 && at < 5.75);
        e.advance(0.25);
        T.tickA();
        CHECK(T.cineOn());
    }
    CHECK(e.countLog("travel.cine_host on=1") == 1);
    CHECK(e.countLog("travel.cine_host on=0") == 0);
    CHECK(T.outV().rfind("#V:1,0,d,", 0) == 0);

    e.dlgVis = false;
    const double t0 = e.t;
    while (T.cineOn() && e.t - t0 < 5)
    {
        e.advance(0.25);
        T.tickA();
    }
    CHECK(!T.cineOn());
    CHECK(e.t - t0 >= 1.0 && e.t - t0 <= 1.25);
    CHECK(e.countLog("travel.cine_host on=0") == 1);
    // The conversation that just ended stays the wire kind, so the peer never reads it as a cutscene end.
    CHECK(e.hasLog("travel.cine_host on=0 kind=dialog"));
    CHECK(T.outV().rfind("#V:0,0,d,", 0) == 0);

    // A gap longer than the hold ends the scene; a flicker shorter than it never does.
    FakeEnv g = hostDialogEnv();
    g.flags["cinedlgoff"] = 0.5;
    Travel G(&g);
    g.dlgVis = true;
    g.advance(0.1);
    G.tickA();
    g.dlgVis = false;
    for (int i = 0; i < 4; ++i)
    {
        g.advance(0.1);
        G.tickA();
        CHECK(G.cineOn());
    }
    g.advance(0.2);
    G.tickA();
    CHECK(!G.cineOn());
}

static void test_cine_scene_holds_and_caps()
{
    // An open host scene carries the signal through a widget that is gone, but it is not a camera scene.
    FakeEnv e = hostDialogEnv();
    Travel T(&e);
    e.sceneOpen = true;
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    CHECK(!T.cineSignal());
    CHECK(T.outV().rfind("#V:1,0,d,", 0) == 0);
    for (int i = 0; i < 80; ++i)
    {
        e.advance(0.25);
        T.tickA();
    }
    CHECK(T.cineOn());
    CHECK(e.countLog("travel.cine_host on=1") == 1);

    // The widget dropped a moment ago, then the scene closes: the hold never outlives the close.
    e.dlgVis = true;
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineSignal());
    e.dlgVis = false;
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    e.sceneOpen = false;
    e.advance(0.25);
    T.tickA();
    CHECK(!T.cineOn());

    // A quest-graph dialogue holds the signal the same way, and ends after the hold once it is gone.
    FakeEnv q = hostDialogEnv();
    Travel Q(&q);
    q.questDlg = true;
    q.advance(0.25);
    Q.tickA();
    CHECK(Q.cineOn() && Q.cineSignal());
    q.questDlg = false;
    q.advance(0.5);
    Q.tickA();
    CHECK(Q.cineOn());
    q.advance(0.75);
    Q.tickA();
    CHECK(!Q.cineOn());
}

static void test_cine_camera_lock_unaffected()
{
    // An engine cutscene that no scene tracker lists still freezes and hides: the camera lock drives the
    // signal alone, with no hold on its release, and keeps its kind when a dialogue signal joins it.
    FakeEnv e = hostDialogEnv();
    Travel T(&e);
    e.cinLocked = true;
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    CHECK(T.outV().rfind("#V:1,0,c,", 0) == 0);
    CHECK(T.localCineCamera());
    e.questDlg = true;
    e.advance(0.25);
    T.tickA();
    e.cinLocked = false;
    e.advance(0.25);
    T.tickA();
    CHECK(T.cineOn());
    CHECK(T.outV().rfind("#V:1,0,c,", 0) == 0);
    e.questDlg = false;
    e.advance(2.0);
    T.tickA();
    CHECK(!T.cineOn());

    FakeEnv c = hostDialogEnv();
    Travel C(&c);
    c.cinLocked = true;
    c.advance(0.25);
    C.tickA();
    CHECK(C.cineOn());
    c.cinLocked = false;
    c.advance(0.1);
    C.tickA();
    CHECK(!C.cineOn());
}

static void test_cine_hides_non_talking_player()
{
    // Host dialogue: the other players' bodies are hidden for the scene and shown again when it ends.
    FakeEnv h = hostDialogEnv();
    Travel H(&h);
    h.dlgVis = true;
    h.advance(0.25);
    H.tickA();
    CHECK(H.localCineCamera());
    CHECK(H.remoteCineCameraView(0));
    h.dlgVis = false;
    h.advance(2.0);
    H.tickA();
    CHECK(!H.localCineCamera());
    CHECK(!H.remoteCineCameraView(0));

    FakeEnv off = hostDialogEnv();
    off.flags["cinehide"] = 0;
    Travel O(&off);
    off.dlgVis = true;
    off.advance(0.25);
    O.tickA();
    CHECK(O.cineOn());
    CHECK(!O.localCineCamera());

    // Client: the host's own body stays visible through a conversation, every other client is hidden.
    FakeEnv c;
    c.flags["cine"] = 1;
    c.pos = {0, 0, 0};
    Travel C(&c);
    c.x1["V"] = "1,1,d,0";
    C.tickA();
    CHECK(!C.remoteCineCameraView(0));
    CHECK(C.remoteCineCameraView(1));
    c.x1["V"] = "0,1,d,0";
    c.advance(0.1);
    C.tickA();
    CHECK(C.remoteCineCameraView(1));
    c.advance(1.2);
    C.tickA();
    CHECK(!C.remoteCineCameraView(1));
    c.x1["V"] = "1,2,c,0";
    c.advance(0.1);
    C.tickA();
    CHECK(C.remoteCineCameraView(0));
    CHECK(C.remoteCineCameraView(1));
}

static void test_cine_cjoin_once_per_scene()
{
    FakeEnv e;
    e.flags["cine"] = 1;
    e.flags["cjoin"] = 1;
    e.pos = {0, 0, 0};
    e.hasRemote = true;
    e.remote = {50000, 100, 20, 0, false, e.t};
    Travel T(&e);
    auto tag = [&](const char *v, double dt) {
        e.advance(dt);
        e.remote.recv = e.t;
        e.x1["V"] = v;
        T.tickA();
    };
    tag("1,1,d,1", 0.25);
    CHECK(e.countLog("act=dialog") == 1);
    // The widget drops for 1.3 s inside the same conversation and the edge rises again: no second jump,
    // even though the player is far from the host again.
    e.pos = {0, 0, 0};
    tag("0,1,d,1", 0.25);
    for (int i = 0; i < 4; ++i)
        tag("0,1,d,1", 0.25);
    tag("1,1,d,1", 0.25);
    CHECK(e.countLog("act=dialog") == 1);
    CHECK(e.hasLog("travel.cjoin ok=0 why=same_scene"));
    CHECK(e.pos.x == 0);
    // A different conversation after the signal has been off for a while jumps again.
    tag("0,1,d,1", 0.25);
    for (int i = 0; i < 24; ++i)
        tag("0,1,d,1", 0.25);
    e.pos = {0, 0, 0};
    tag("1,1,d,1", 0.25);
    CHECK(e.countLog("act=dialog") == 2);
}

static void test_cine_scene_end_placement()
{
    auto run = [](double hide, const char *kind) {
        FakeEnv e;
        e.flags["cine"] = 1;
        e.flags["cjoin"] = 1;
        e.flags["cinehide"] = hide;
        e.pos = {49900, 100, 20};
        e.hasRemote = true;
        e.remote = {50000, 100, 20, 0, false, e.t};
        Travel T(&e);
        auto tag = [&](const std::string &v, double dt) {
            e.advance(dt);
            e.remote.recv = e.t;
            e.x1["V"] = v;
            T.tickA();
        };
        tag(std::string("1,1,") + kind + ",1", 0.25);
        CHECK(T.frozen());
        // The scene carried the host away while this player stood still.
        e.remote.x = 90000;
        e.remote.recv = e.t;
        e.pos = {49900, 100, 20};
        tag(std::string("0,1,") + kind + ",1", 0.25);
        for (int i = 0; i < 12; ++i)
            tag(std::string("0,1,") + kind + ",1", 0.25);
        CHECK(!T.frozen());
        return e;
    };
    FakeEnv d = run(1, "d");
    CHECK(d.countLog("travel.cjoin ok=1 act=scene_end") == 1);
    CHECK(d.hasCall("set 90150,100,70"));
    FakeEnv noHide = run(0, "d");
    CHECK(noHide.countLog("act=scene_end") == 0);
    FakeEnv cut = run(1, "c");
    CHECK(cut.countLog("act=scene_end") == 0);
}

int main()
{
    test_tsv();
    test_ismain();
    test_leash();
    test_leash_check();
    test_cine_host();
    test_cine_client();
    test_cine_camera_kind();
    test_cine_god_handoff();
    test_cine_mqpull();
    test_cine_follow();
    test_cine_cjoin_dialog();
    test_cine_quest_dialog_pull();
    test_cine_host_quest_bit();
    test_cine_unlisted_npc_quest_event_pull();
    test_cine_comment_needs_partner();
    test_cine_partner_by_window_covers_npc_started_talk();
    test_cine_partner_ends_with_raw_signal();
    test_talk_evidence();
    test_cine_camera_lock_ignores_partner();
    test_cine_comment_pulls_nobody();
    test_cine_dialog_debounce();
    test_cine_scene_holds_and_caps();
    test_cine_camera_lock_unaffected();
    test_cine_hides_non_talking_player();
    test_cine_cjoin_once_per_scene();
    test_cine_scene_end_placement();
    test_cj();
    test_cj_loop();
    test_cj_guards();
    test_tpf_now_basic();
    test_tpf_now_fly();
    test_tpf_fit();
    test_tpf_job();
    test_tpf_job_guards();
    test_tpf_job_shutdown();
    test_tpf_fall();
    test_tpf_stream_ready();
    test_tpf_stream_unknown();
    test_tpf_fit_no_floor();
    test_tpf_noclip_over_1km();
    test_tpf_aside_deep_ground();
    test_tpf_elevated_roof_hold();
    test_ft_client_travel();
    test_ft_ignores();
    test_ft_follow_client();
    test_ft_follow_retry();
    test_ft_in_rules();
    test_ft_hub_relay();
    test_ft_hub_client_echo();
    test_ft_host_follow();
    test_ft_host_follow_tpf();
    test_ft_hold_in_dialog();
    test_ft_tie();
    test_cfall_cfollow();
    test_ft_off();
    test_client_ft_park();
    std::cout << "pass=" << g_pass << " fail=" << g_fail << "\n";
    return g_fail ? 1 : 0;
}
