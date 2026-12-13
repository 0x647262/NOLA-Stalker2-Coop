#include "../../src/s2m_session.h"
#include "../../src/s2m_session_logic.h"
#include "../../src/s2m_mod_detail.h"
#include "../../src/s2m_wshot_fx_logic.h"
#include "../../src/s2m_digest_logic.h"
#include "../../src/s2r_budget_logic.h"

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <set>
#include <string>
#include <vector>

using namespace s2m;

struct Fake : Env
{
    double t = 100;
    long long unix_ = 1000000;
    bool isHost = false;
    std::vector<std::string> lines;
    std::map<std::string, Val> flags;
    std::map<std::string, std::string> x1;
    int rwx = 0;
    double remoteGt = -1, remoteWt = -1;
    RemoteInfo ri;
    bool haveRemote = true;
    std::string nonce = "AAA", mver = "v37-b53", cver = "b205", md5 = "deadbeef";
    std::string manifest = "1,xxh64,0,0000000000000000";
    std::string detail;
    Clock clk;
    bool clkOk = true;
    int readClockCalls = 0;
    int weather = 0;
    bool wxFail = false;
    bool emOk = true;
    double reqDur = 5;
    int emActive = 0;
    bool emSnapOk = false;
    bool emSnapValid = true;
    bool emSnapPaused = false;
    bool emSnapRawOn = false;
    float emSnapStart = 0.0f;
    float emSnapEnd = 0.0f;
    int emShiftCalls = 0;
    double lastShiftDelta = 0.0;
    bool emRead(double gs, EmSnap &out) override
    {
        if (!emSnapOk)
            return false;
        out.ok = true;
        out.drift = !emSnapValid;
        out.on = emSnapRawOn;
        out.paused = emSnapPaused;
        out.start = emSnapStart;
        out.end = emSnapEnd;
        out.since = gs - emSnapStart;
        return true;
    }
    bool emShift(double gs, double deltaS, EmSnap &out) override
    {
        if (!emSnapOk || !emSnapValid || emSnapPaused)
            return false;
        ++emShiftCalls;
        lastShiftDelta = deltaS;
        emSnapStart = static_cast<float>(emSnapStart + deltaS);
        emSnapEnd = static_cast<float>(emSnapEnd + deltaS);
        return emRead(gs, out);
    }
    uintptr_t pawn = 1000;
    bool sleeping = false, alive = true;
    double hp = 100, sleepiness = 80, hunger = 10;
    bool ioOk = true;
    std::vector<Bed> bedList;
    std::map<std::string, int> bedSets;
    std::string lock;
    std::string customName_, steamName_, nameSeed_;
    bool paused = false;
    bool cine = false, dead = false, down = false, frozen = false;
    long long wall = 5000000;
    long long wallMs() override
    {
        return wall;
    }
    std::vector<std::string> calls;
    int silent = 0, newsess = 0;
    bool godOk = true;
    int nviews = 1, mypid = 1;
    std::map<int, std::map<std::string, std::string>> vx1;
    std::map<int, int> vstate;
    int views() override
    {
        return nviews;
    }
    int viewPid(int v) override
    {
        return isHost ? v + 1 : (v == 0 ? 0 : (v < mypid ? v : v + 1));
    }
    bool linkOn = false;
    s2r::link::Ident linkMe;
    s2r::link::PeerLink linkThem;
    bool linkSelf(s2r::link::Ident &o) override
    {
        o = linkMe;
        return linkOn;
    }
    bool linkPeer(int, s2r::link::PeerLink &o) override
    {
        o = linkThem;
        return linkOn;
    }
    bool x1partView(int v, const char *tag, std::string &out) override
    {
        if (v == 0)
            return x1part(tag, out);
        auto it = vx1[v].find(tag);
        if (it == vx1[v].end())
            return false;
        out = it->second;
        return true;
    }
    int viewState(int v) override
    {
        return v == 0 ? 1 : vstate[v];
    }
    int myPid() override
    {
        return isHost ? 0 : mypid;
    }
    std::string customName() override
    {
        return customName_;
    }
    std::string steamName() override
    {
        return steamName_;
    }
    std::string nameSeed() override
    {
        return nameSeed_;
    }

    double clock() override
    {
        return t;
    }
    long long unixTime() override
    {
        return unix_;
    }
    void log(const std::string &l) override
    {
        lines.push_back(l);
    }
    bool host() override
    {
        return isHost;
    }
    double fnum(const char *k, double d) override
    {
        auto it = flags.find(k);
        if (it == flags.end())
            return d;
        return it->second.t == 1 ? it->second.n : d;
    }
    std::string fstr(const char *k, const std::string &d) override
    {
        auto it = flags.find(k);
        return it == flags.end() ? d : it->second.str();
    }
    int ftype(const char *k) override
    {
        auto it = flags.find(k);
        return it == flags.end() ? 0 : it->second.t;
    }
    Val fget(const char *k) override
    {
        return flags[k];
    }
    std::function<void(const std::string &, const Val &)> onFset;
    void fset(const char *k, const Val &v) override
    {
        flags[k] = v;
        if (onFset)
            onFset(k, v);
    }
    bool x1part(const char *tag, std::string &out) override
    {
        auto it = x1.find(tag);
        if (it == x1.end())
            return false;
        out = it->second;
        return true;
    }
    int remoteWx() override
    {
        return rwx;
    }
    bool remoteTod(const char *key, double &out) override
    {
        double v = std::string(key) == "gt" ? remoteGt : remoteWt;
        if (v < 0)
            return false;
        out = v;
        return true;
    }
    bool remote(RemoteInfo &o) override
    {
        if (!haveRemote)
            return false;
        o = ri;
        o.recv = ri.recv;
        return true;
    }
    bool remotePos(RemotePos &o) override
    {
        o.x = 5000;
        o.y = 0;
        o.z = 0;
        o.yaw = 0;
        o.recv = t;
        return true;
    }
    void onPeerSilent() override
    {
        silent++;
    }
    void onNewSession() override
    {
        newsess++;
    }
    std::string myNonce() override
    {
        return nonce;
    }
    std::string modVer() override
    {
        return mver;
    }
    std::string coreVer() override
    {
        return cver;
    }
    std::string buildMd5() override
    {
        return md5;
    }
    double rxAge = -1.0;
    bool sxBusyFlag = false;
    bool lsholdFlag = false;
    double viewLastRxAge(int) override
    {
        return rxAge;
    }
    bool sxBusy() override
    {
        return sxBusyFlag;
    }
    bool lsholdBusy() override
    {
        return lsholdFlag;
    }
    std::string modManifest() override
    {
        return manifest;
    }
    std::string modDetail() override
    {
        return detail;
    }
    int modBudget = 0;
    int modDetailBudget() override
    {
        return modBudget;
    }
    std::string modDetailForBudget(int b) override
    {
        if (b <= 0)
            return detail;
        return b >= 40 ? "F;BIG" : b >= 10 ? "G;MID" : "S;";
    }
    bool readClock(Clock &c) override
    {
        ++readClockCalls;
        if (!clkOk)
            return false;
        c = clk;
        return true;
    }
    int targetWeather() override
    {
        return weather;
    }
    bool getReqDur(double &d) override
    {
        d = reqDur;
        return true;
    }
    bool setReqDur(double d) override
    {
        reqDur = d;
        return true;
    }
    std::function<SetTime(int, int, int, bool)> onCmdSetTime;
    SetTime cmdSetTime(int h, int m, int s, bool w) override
    {
        calls.push_back("SetTime " + std::to_string(h) + ":" + std::to_string(m) + ":" + std::to_string(s) +
                        (w ? " w" : " g"));
        if (onCmdSetTime)
            return onCmdSetTime(h, m, s, w);
        double tod = h * 3600 + m * 60 + s;
        if (w)
            clk.wt = tod;
        else
            clk.gs = ((tod / 3600 - 9 + 24 * 1000) * 150);
        return SetTime::Ok;
    }
    bool cmdWeather(bool force, int w) override
    {
        calls.push_back(std::string(force ? "XForceWeather " : "XSwitchToWeather ") + std::to_string(w));
        if (wxFail)
            return false;
        weather = w;
        return true;
    }
    bool cmdEm(const char *fn) override
    {
        calls.push_back(fn);
        return emOk;
    }
    bool cmdStartSleep() override
    {
        calls.push_back("XStartSleep");
        return true;
    }
    bool cmdSkipHours(int h) override
    {
        calls.push_back("XSkipTimeHours " + std::to_string(h));
        return true;
    }
    bool cmdUnkillable(const std::string &u, bool on) override
    {
        calls.push_back("Unkillable " + u + (on ? " 1" : " 0"));
        return godOk;
    }
    int emissionActive() override
    {
        return emActive;
    }
    bool ioPawn(uintptr_t &a) override
    {
        if (!ioOk)
            return false;
        a = pawn;
        return true;
    }
    bool anyPawn(uintptr_t &a) override
    {
        if (!ioOk)
            return false;
        a = pawn;
        return true;
    }
    bool pawnSleeping() override
    {
        return sleeping;
    }
    bool pawnAlive(bool &v) override
    {
        v = alive;
        return true;
    }
    bool pawnHp(double &v) override
    {
        v = hp;
        return true;
    }
    bool pawnGuid(std::string &u) override
    {
        u = "GUID1";
        return true;
    }
    bool getSleepiness(double &v) override
    {
        v = sleepiness;
        return true;
    }
    bool weirdFlowerEquipped = false;
    bool setSleepiness(double v) override
    {
        sleepiness = v;
        return true;
    }
    bool applyWeirdFlowerWakeEffect() override
    {
        if (!weirdFlowerEquipped)
            return false;
        calls.push_back("XApplyEffectOnPlayer FlairDistanceModifierEffect");
        return true;
    }
    bool getHunger(double &v) override
    {
        v = hunger;
        return true;
    }
    bool forceSetHp(double v) override
    {
        calls.push_back("ForceSetHP " + std::to_string((int)v));
        hp = v;
        return true;
    }
    bool localPos(double &x, double &y, double &z) override
    {
        x = y = z = 0;
        return true;
    }
    bool tpfNow(double, double, double, double, const char *) override
    {
        calls.push_back("tpfNow");
        return true;
    }
    void beds(std::vector<Bed> &o) override
    {
        o = bedList;
    }
    bool bedSet(const std::string &k, int v) override
    {
        bedSets[k] = v;
        for (auto &b : bedList)
            if (b.key == k)
                b.cur = v;
        return true;
    }
    bool nodeathDead() override
    {
        return dead;
    }
    bool lifeDown() override
    {
        return down;
    }
    std::string ftLock() override
    {
        return lock;
    }
    bool cineGodHeld() override
    {
        return frozen;
    }
    bool gamePaused(bool &p) override
    {
        p = paused;
        return true;
    }
    bool setGamePaused(bool p, bool &r) override
    {
        calls.push_back("SetGamePaused");
        paused = p;
        r = true;
        return true;
    }
    bool inCinematic() override
    {
        return cine;
    }
    std::string pakSig;
    std::string overlayPakSig() override
    {
        return pakSig;
    }
    std::vector<std::string> screens;
    std::vector<std::string> screenIds;
    void screen(const char *id, const std::string &m, double) override
    {
        screenIds.push_back(id ? id : "");
        screens.push_back(m);
    }
    bool shown(const std::string &s)
    {
        for (auto &l : screens)
            if (l.find(s) != std::string::npos)
                return true;
        return false;
    }

    bool has(const std::string &s)
    {
        for (auto &l : lines)
            if (l.find(s) != std::string::npos)
                return true;
        return false;
    }
    bool called(const std::string &s)
    {
        for (auto &c : calls)
            if (c.find(s) != std::string::npos)
                return true;
        return false;
    }
    void setNum(const char *k, double v)
    {
        Val x;
        x.t = 1;
        x.n = v;
        flags[k] = x;
    }
    void setStr(const char *k, const std::string &v)
    {
        Val x;
        x.t = 2;
        x.s = v;
        flags[k] = x;
    }
};

static int fails = 0;
#define CHECK(c)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(c))                                                                                                      \
        {                                                                                                              \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                                \
            fails++;                                                                                                   \
        }                                                                                                              \
    } while (0)

static void run(Fake &f, Session &s, double secs, double step = 0.1)
{
    for (double a = 0; a < secs; a += step)
    {
        f.t += step;
        f.unix_ = 1000000 + (long long)f.t;
        s.tick100();
        if (((int)(f.t * 10)) % 10 == 0)
            s.tick1000();
    }
}

static void defaults(Fake &f)
{
    f.setNum("emsync", 1);
    f.setNum("sleepsync", 1);
    f.setNum("nopause", 1);
    f.setNum("hostcfg", 1);
    f.setNum("wxfollow", 1);
    f.setNum("emgrace", 10);
    f.setNum("emskew", 15);
    f.setNum("emprotect", 120);
    f.setNum("emwait", 20);
    f.setNum("emstopgap", 60);
    f.setNum("peersilent", 10);
    f.setNum("npwait", 3);
    f.setNum("sleepmode", 1);
    f.setNum("sleepnat", 4);
    f.ri.t = 1.0;
    f.ri.sid = "S1";
    f.ri.hello = "host,v37-b53,b205,Medium,BBB";
    f.ri.recv = f.t;
    f.clk.gs = 1000;
    f.clk.wt = 3600 * 12;
}

static void keepFresh(Fake &f, double t1)
{
    f.ri.recv = f.t;
    f.ri.t = t1;
}

static int countLines(Fake &f, const std::string &s)
{
    int n = 0;
    for (auto &l : f.lines)
        if (l.find(s) != std::string::npos)
            ++n;
    return n;
}

static void tLinkLogic()
{
    using namespace s2r::link;
    // A client process joining twice counts 2 and flags the rejoin; a repeat while it is live counts once.
    JoinLedger l;
    JoinStamp a = l.join("c1.aa");
    CHECK(a.n == 1 && a.rejoin == 0);
    CHECK(l.join("c1.aa").n == 1);
    l.leave("c1.aa");
    JoinStamp b = l.join("c1.aa");
    CHECK(b.n == 2 && b.rejoin == 1);
    CHECK(l.join("c2.bb").n == 1 && l.join("c2.bb").rejoin == 0);
    CHECK(!JoinLedger{}.join("").n);
    // A host hot reload keeps the counts; its next join counts as one more. A new host process starts over.
    JoinLedger reloaded;
    reloaded.load(l.serialize());
    JoinStamp c = reloaded.join("c1.aa");
    CHECK(c.n == 3 && c.rejoin == 1);
    JoinLedger fresh;
    CHECK(fresh.join("c1.aa").n == 1 && fresh.join("c1.aa").rejoin == 0);
    JoinLedger junk;
    junk.load("a:1,:3,b:,c:x,e:0,,f:7");
    CHECK(junk.join("a").n == 2 && junk.join("f").n == 8);
    CHECK(junk.join("b").n == 1 && junk.join("c").n == 1 && junk.join("e").n == 1);

    // A hot reload builds the same process and log ids; only the generation moves.
    Ident before = self_ident(0x1a2c, 1797130000, "ce7639be3e129a10", 1797130100, "ab12cd34ef", 5);
    before.gen = 0;
    Ident after = self_ident(0x1a2c, 1797130000, "ce7639be3e129a10", 1797130900, "ab12cd34ef", 5);
    after.gen = *before.gen + 1;
    CHECK(before.proc == proc_id(0x1a2c, 1797130000));
    CHECK(before.proc == after.proc && before.log == after.log && *after.gen == 1 && *before.up_s == 100 &&
          *after.up_s == 900);
    CHECK(before.world == "ab12cd34" && *before.kh == 5 && !self_ident(1, 2, "x", 3, "", -1).kh);
    CHECK(proc_id(0x1a2c, 0x69a1b2c3) == "1a2c.69a1b2c3" && proc_id(7, 0) == "7.0");
    CHECK(proc_id(0x1a2c, 5) != proc_id(0x1a2c, 6) && proc_id(1, 5) != proc_id(2, 5));
    CHECK(clean_id("a b\r\n=\"c.d_e-f") == "abc.d_e-f" && clean_id(std::string(100, 'x')).size() == 40);
    CHECK(hot_line(2, "1a2c.69a1b2c3") == "session.hot gen=2 proc=1a2c.69a1b2c3" &&
          hot_line(1, "") == "session.hot gen=1 proc=-");

    // The two lines pair on host_log == self_log of the host; fields an old peer did not send are `-`.
    PeerLink old;
    Ident me;
    me.proc = "bb.2";
    me.log = "hostlog";
    me.gen = 1;
    me.world = "ab12cd34";
    me.kh = 9;
    CHECK(link_line(true, me, 1, old) ==
          "session.link role=host self_proc=bb.2 self_log=hostlog self_gen=1 peer=1 peer_proc=- peer_log=- peer_gen=- "
          "peer_build=- join_n=- rejoin=- world=ab12cd34 kh=9");
    CHECK(link_line(false, Ident{}, 0, old) ==
          "session.link role=client self_proc=- self_log=- self_gen=- host_proc=- host_log=- host_gen=- host_build=- "
          "host_up_s=- world=- kh=- join_n=- rejoin=-");
}

static void tLink()
{
    // Client: logs which host process it joined, once.
    {
        Fake f;
        defaults(f);
        f.linkOn = true;
        f.linkMe.proc = "aa.1";
        f.linkMe.log = "clientlog";
        f.linkMe.gen = 0;
        f.linkThem.id.proc = "bb.2";
        f.linkThem.id.log = "hostlog";
        f.linkThem.id.build = "wire9";
        f.linkThem.id.gen = 3;
        f.linkThem.id.up_s = 120;
        f.linkThem.id.world = "ab12cd34";
        f.linkThem.id.kh = 7;
        f.linkThem.join.n = 2;
        f.linkThem.join.rejoin = 1;
        Session s(f);
        run(f, s, 1);
        CHECK(f.has("session.link role=client self_proc=aa.1 self_log=clientlog self_gen=0 host_proc=bb.2 "
                    "host_log=hostlog host_gen=3 host_build=wire9 host_up_s=120 world=ab12cd34 kh=7 join_n=2 "
                    "rejoin=1"));
        for (int i = 0; i < 5; i++)
        {
            keepFresh(f, 2.0 + i);
            run(f, s, 1);
        }
        CHECK(countLines(f, "session.link ") == 1);
    }
    // Host: logs each client; a client that sent no ids logs `-`.
    {
        Fake f;
        defaults(f);
        f.isHost = true;
        f.ri.hello = "client,v37-b53,b205,Medium,BBB";
        f.linkOn = true;
        f.linkMe.proc = "bb.2";
        f.linkMe.log = "hostlog";
        f.linkMe.gen = 1;
        f.linkMe.world = "ab12cd34";
        f.linkMe.kh = 7;
        Session s(f);
        run(f, s, 1);
        CHECK(f.has("session.link role=host self_proc=bb.2 self_log=hostlog self_gen=1 peer=1 peer_proc=- peer_log=- "
                    "peer_gen=- peer_build=- join_n=- rejoin=- world=ab12cd34 kh=7"));
    }
}

static void tEmission()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 1);
    CHECK(f.has("session.peer_session pid=0 view=0 n=1"));
    CHECK(f.has("session.peer_up pid=0 view=0 n=1"));
    f.ri.t = 2.0;
    for (int i = 0; i < 150; i++)
    {
        keepFresh(f, 2.0 + i);
        run(f, s, 1);
        if (i == 3)
        {
            f.x1["E"] = "1,1";
            f.weather = 7;
            f.emActive = 1;
        }
        if (i == 60)
        {
            f.x1["E"] = "0,1";
            f.emActive = 1;
        }
        if (i == 80)
            f.emActive = 0;
    }
    CHECK(f.has("session.em_pause ok=1 act=init"));
    CHECK(f.has("session.em_state host=1 mine=1"));
    CHECK(!f.called("XStartEmission"));
    CHECK(f.has("session.em_state host=0"));
    CHECK(f.called("XStopEmission"));
    CHECK(f.has("session.em_stop ok=1") && f.has("n=1 max=3"));
    CHECK(f.emActive == 0);
    CHECK(f.has("session.em_wait host_s=20 mine=active"));
}

static void tEmissionProtect()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 1);
    f.emActive = 1;
    f.pawn = 2000;
    for (int i = 0; i < 40; i++)
    {
        keepFresh(f, 5.0 + i);
        run(f, s, 1);
        if (i == 2)
            f.hp = 50;
    }
    CHECK(f.has("session.em_protect act=arm why=loaded_in_emission"));
    CHECK(f.called("Unkillable GUID1 1"));
    CHECK(s.emNoSave());
    f.emActive = 0;
    for (int i = 0; i < 200; i++)
    {
        keepFresh(f, 100.0 + i);
        run(f, s, 1);
    }
    CHECK(f.has("session.em_protect act=end"));
    CHECK(f.called("Unkillable GUID1 0"));
    CHECK(!s.emNoSave());
}

static void tEmissionHost()
{
    Fake f;
    defaults(f);
    f.isHost = true;
    Session s(f);
    run(f, s, 2);
    CHECK(s.outEm() == "#E:0,0");
    f.emActive = 1;
    run(f, s, 3);
    CHECK(f.has("session.em_host act=start n=1"));
    CHECK(s.outEm() == "#E:1,1");
    f.emActive = 0;
    run(f, s, 3);
    CHECK(f.has("session.em_host act=end n=1"));
    CHECK(s.outEm() == "#E:0,1");
}

static void tWeather()
{
    Fake f;
    defaults(f);
    Session s(f);
    f.rwx = 3;
    f.weather = 0;
    for (int i = 0; i < 10; i++)
    {
        keepFresh(f, 2.0 + i);
        run(f, s, 1);
    }
    CHECK(f.called("XForceWeather 3"));
    CHECK(f.has("session.wx_apply ok=1 host=3 mine=0 cmd=XForceWeather"));
    CHECK(f.has("session.wx_confirm ok=1 want=3"));
    CHECK(f.reqDur == 1e9);
    auto countLog = [&](const std::string &sub) {
        int n = 0;
        for (auto &l : f.lines)
            if (l.find(sub) != std::string::npos)
                ++n;
        return n;
    };
    int locksBefore8 = countLog("session.wx_lock why=after_switch");
    f.reqDur = 42;
    f.rwx = 8; // DWO / non-emission: #E unset -> follows slot 8 AND locks selector
    for (int i = 0; i < 10; i++)
    {
        keepFresh(f, 20.0 + i);
        run(f, s, 1);
    }
    CHECK(f.weather == 8);
    CHECK(f.reqDur == 1e9);
    CHECK(countLog("session.wx_lock why=after_switch") == locksBefore8 + 1);
    CHECK(f.has("session.wx_slot8 act=sync em_now=0"));
    f.reqDur = 42;
    for (int i = 0; i < 12; i++)
    {
        keepFresh(f, 30.0 + i);
        run(f, s, 1);
    }
    CHECK(f.reqDur == 1e9);
    f.x1["E"] = "1,1";
    f.reqDur = 42; // During real emission, slot 8 must NOT be locked
    for (int i = 0; i < 12; i++)
    {
        keepFresh(f, 45.0 + i);
        run(f, s, 1);
    }
    CHECK(f.reqDur == 42);
    f.x1.erase("E");
    f.rwx = 3;
    for (int i = 0; i < 5; i++)
    {
        keepFresh(f, 60.0 + i);
        run(f, s, 1);
    }
    CHECK(f.weather == 3);
    f.x1["E"] = "1,1";
    f.rwx = 8; // Emission active on host -> skips slot 8
    for (int i = 0; i < 10; i++)
    {
        keepFresh(f, 70.0 + i);
        run(f, s, 1);
    }
    CHECK(f.weather == 3);
    CHECK(f.has("session.wx_slot8 act=skip em_now=1"));
    f.x1.erase("E");
    f.rwx = 7;
    for (int i = 0; i < 6; i++)
    {
        keepFresh(f, 85.0 + i);
        run(f, s, 1);
    }
    // Deferred while hostEmOn is false (pre-emission weather ramp)
    CHECK(f.weather == 3);
    CHECK(!f.called("XSwitchToWeather 7"));
    CHECK(!f.called("XForceWeather 7"));
    CHECK(f.has("session.wx_em7_wait mine=3 host_em=0"));
    // Once hostEmOn turns true, live transition uses smooth XSwitchToWeather 7
    f.x1["E"] = "1,2";
    for (int i = 0; i < 6; i++)
    {
        keepFresh(f, 92.0 + i);
        run(f, s, 1);
    }
    CHECK(f.called("XSwitchToWeather 7"));
    CHECK(!f.called("XForceWeather 7"));
    CHECK(f.weather == 7);
    CHECK(f.has("em_mismatch=1"));

    Fake f2;
    defaults(f2);
    Session s2(f2);
    f2.rwx = 3;
    f2.weather = 3;
    for (int i = 0; i < 10; i++)
    {
        keepFresh(f2, 2.0 + i);
        run(f2, s2, 1);
    }
    f2.rwx = 4;
    f2.wxFail = true;
    for (int i = 0; i < 8; i++)
    {
        keepFresh(f2, 20.0 + i);
        run(f2, s2, 1);
    }
    auto count = [&](const std::string &s) {
        int n = 0;
        for (auto &c : f2.calls)
            n += c == s;
        return n;
    };
    CHECK(count("XSwitchToWeather 4") >= 1);
    CHECK(count("XForceWeather 4") >= 1);
    int tries = (int)f2.calls.size();
    for (int i = 0; i < 5; i++)
    {
        keepFresh(f2, 40.0 + i);
        run(f2, s2, 1);
    }
    CHECK((int)f2.calls.size() == tries);
    for (int i = 0; i < 25; i++)
    {
        keepFresh(f2, 100.0 + i);
        run(f2, s2, 1);
    }
    CHECK((int)f2.calls.size() > tries);
    CHECK(count("XForceWeather 4") >= 2);
    CHECK(f2.has("session.wx_confirm ok=0 why=force_failed") && f2.has("retry_s=15"));
}

static void tWeatherDoubleEmission()
{
    auto countCall = [](const Fake &fx, const std::string &name) {
        int n = 0;
        for (auto &c : fx.calls)
            if (c == name)
                ++n;
        return n;
    };
    auto countLog = [](const Fake &fx, const std::string &sub) {
        int n = 0;
        for (auto &l : fx.lines)
            if (l.find(sub) != std::string::npos)
                ++n;
        return n;
    };

    // (a) Host pre-emission ramp sets rwx=7 while #E is still 0,0 -> Client defers until #E=1,1,
    // then enters via smooth XSwitchToWeather 7; after running >15s, exiting 7->6 while Host still rwx=7 is suppressed!
    {
        Fake f;
        defaults(f);
        Session s(f);
        f.rwx = 3;
        f.weather = 3;
        f.x1["E"] = "0,0";
        double rt = 2.0;
        for (int i = 0; i < 3; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        f.rwx = 7;
        for (int i = 0; i < 7; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 0);
        CHECK(countCall(f, "XForceWeather 7") == 0);
        CHECK(f.weather == 3);
        f.x1["E"] = "1,1";
        for (int i = 0; i < 20; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 1);
        CHECK(countCall(f, "XForceWeather 7") == 0);
        CHECK(f.weather == 7);
        // Client naturally exits emission weather 7 -> 6 while Host is still rwx=7
        f.weather = 6;
        for (int i = 0; i < 22; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 1);
        CHECK(countCall(f, "XForceWeather 7") == 0);
        CHECK(f.weather == 6);
        int supLogs = countLog(f, "session.wx_em7_suppress");
        CHECK(supLogs >= 2 && supLogs <= 4);

        // (d) Host exits 7 -> 3 and later starts brand-new Emission #2 -> allowed (smooth XSwitchToWeather 7)!
        f.rwx = 3;
        f.x1["E"] = "0,1";
        for (int i = 0; i < 5; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(f.weather == 3);
        f.rwx = 7;
        f.x1["E"] = "1,2";
        for (int i = 0; i < 5; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 2);
        CHECK(countCall(f, "XForceWeather 7") == 0);
        CHECK(f.weather == 7);
    }

    // (a2) Lagging #E:0,0->1,1 arriving within 30s AFTER em7Done latched is absorbed
    // (does not re-trigger), while a subsequent new emission #2 IS allowed.
    {
        Fake f;
        defaults(f);
        Session s(f);
        f.rwx = 7;
        f.weather = 7;
        f.x1["E"] = "0,0";
        double rt = 2.0;
        for (int i = 0; i < 20; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XForceWeather 7") == 0);
        CHECK(countCall(f, "XSwitchToWeather 7") == 0);
        CHECK(f.weather == 7);
        f.weather = 6;
        for (int i = 0; i < 5; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 0);
        f.x1["E"] = "1,1"; // lagged #E flips ON 5s after latch -> absorbed
        for (int i = 0; i < 10; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 0);
        CHECK(countCall(f, "XForceWeather 7") == 0);
        CHECK(f.weather == 6);
        // Back-to-back emission #2 without rwx leaving 7 -> resets latch & fires smooth switch!
        f.x1["E"] = "0,1";
        for (int i = 0; i < 2; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        f.x1["E"] = "1,2";
        for (int i = 0; i < 5; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 1);
        CHECK(countCall(f, "XForceWeather 7") == 0);
        CHECK(f.weather == 7);
    }

    // (b) fresh save reload while Host rwx=7 & #E=1,1 must NOT false-latch em7Done (and snaps via XForceWeather 7)
    {
        Fake f;
        defaults(f);
        Session s(f);
        f.rwx = 7;
        f.weather = 3;
        f.x1["E"] = "1,1";
        double rt = 2.0;
        for (int i = 0; i < 20; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XForceWeather 7") == 1);
        CHECK(f.weather == 7);
        // Simulate save reload: new pawn address and non-7 weather
        f.pawn = 2000;
        f.weather = 3;
        for (int i = 0; i < 5; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XForceWeather 7") == 2);
        CHECK(f.weather == 7);
    }

    // (c) early flicker (<15s) clears em7Active/em7Since without latching; live retries use XSwitchToWeather 7
    {
        Fake f;
        defaults(f);
        Session s(f);
        f.rwx = 7;
        f.weather = 3;
        f.x1["E"] = "1,1";
        double rt = 2.0;
        for (int i = 0; i < 6; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XForceWeather 7") == 1);
        CHECK(f.weather == 7);
        // Flicker out after 6s (<15s) -> must NOT latch; must retry and clear stale em7Since
        f.weather = 3;
        for (int i = 0; i < 4; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 1);
        CHECK(f.weather == 7);
        // Stay 10s (<15s from new em7Since, even though >15s from first entry) and flicker again
        for (int i = 0; i < 8; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        f.weather = 3;
        for (int i = 0; i < 4; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 2);
        CHECK(f.weather == 7);
    }

    // (f) If live XSwitchToWeather 7 fails to stick within the confirm window, XForceWeather_retry falls back to
    // XForceWeather 7
    {
        Fake f;
        defaults(f);
        Session s(f);
        f.rwx = 3;
        f.weather = 3;
        f.x1["E"] = "0,0";
        double rt = 2.0;
        for (int i = 0; i < 3; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        f.wxFail = true;
        f.rwx = 7;
        f.x1["E"] = "1,1";
        for (int i = 0; i < 3; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 1);
        CHECK(countCall(f, "XForceWeather 7") == 0);
        for (int i = 0; i < 5; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(countCall(f, "XSwitchToWeather 7") == 1);
        CHECK(countCall(f, "XForceWeather 7") == 1);
        CHECK(f.has("session.wx_retry") && f.has("want=7"));
    }

    // (e) emTick() emstart=1 guard: E.seenK == E.hk prevents re-starting same Host emission
    {
        Fake f;
        defaults(f);
        f.setNum("emstart", 1);
        Session s(f);
        double rt = 2.0;
        f.x1["E"] = "0,0";
        f.emActive = 0;
        for (int i = 0; i < 3; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        // Both Host and Client enter emission #1 (e.g. via weather 7)
        f.x1["E"] = "1,1";
        f.emActive = 1;
        for (int i = 0; i < 5; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        // Client emission finishes while Host #E is still 1,1 -> must NOT call XStartEmission!
        f.emActive = 0;
        for (int i = 0; i < 5; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(!f.called("XStartEmission"));
    }
}

// Completes one clock exchange with the peer, the point from which time corrections are allowed.
static void primeClock(Fake &f, Session &s)
{
    std::string ck;
    for (int i = 0; i < 40 && ck.compare(0, 4, "#CK:") != 0; ++i)
    {
        f.ri.recv = f.t;
        run(f, s, 0.1);
        ck = s.outClock();
    }
    CHECK(ck.compare(0, 4, "#CK:") == 0);
    if (ck.compare(0, 4, "#CK:") != 0)
        return;
    std::string rest = ck.substr(4);
    std::vector<std::string> p;
    size_t at = 0;
    for (;;)
    {
        size_t q = rest.find(',', at);
        p.push_back(rest.substr(at, q == std::string::npos ? std::string::npos : q - at));
        if (q == std::string::npos)
            break;
        at = q + 1;
    }
    if (p.size() != 3)
        return;
    long long t0 = std::atoll(p[1].c_str()), w0 = std::atoll(p[2].c_str());
    f.t += 0.1;
    long long t3 = (long long)std::llround(f.t * 1000.0);
    long long t1 = t0 + 1050, t2 = t3 + 1000;
    long long w1 = w0 + 1050, w2 = f.wall + 1000;
    f.x1["CR"] = p[0] + "," + std::to_string(t1) + "," + std::to_string(t2) + "," + std::to_string(w1) + "," +
                 std::to_string(w2);
    s.tick100();
    f.x1.erase("CR");
    f.ri.recv = f.t;
}

static void tSynctime()
{
    Fake f;
    defaults(f);
    f.setNum("synctime", 1);
    f.setNum("syncthresh", 600);
    f.setNum("syncgap", 30);
    f.setNum("syncslew", 0);
    Session s(f);
    primeClock(f, s);
    f.clk.gs = 0;
    f.remoteGt = 10 * 3600;
    f.remoteWt = 10 * 3600;
    f.clk.wt = 8 * 3600;
    s.onSnapshot();
    CHECK(f.called("SetTime 10:0:0 g"));
    CHECK(f.called("SetTime 10:0:0 w"));
    CHECK(f.has("session.time_set ok=1 cmd=XSetGameTime why=sync_gt_"));
    f.calls.clear();
    s.onSnapshot();
    CHECK(f.calls.empty());

    // Host calls fastTime() every 1 s in tick1000
    Fake h;
    defaults(h);
    h.isHost = true;
    Session sh(h);
    h.readClockCalls = 0;
    for (int i = 0; i < 4; ++i)
    {
        h.t += 1.0;
        sh.tick1000();
    }
    CHECK(h.readClockCalls == 4);
}

static void tSynctimeAhead()
{
    // Component 4: by default (syncback=0, syncbackwt=1), gt stays protected against backward wrap
    // while wt reconciles backward via XSetWeatherTime with sync_wt_back_diff_ reason.
    Fake f;
    defaults(f);
    f.setNum("synctime", 1);
    f.setNum("syncthresh", 600);
    f.setNum("syncgap", 30);
    f.setNum("syncslew", 0);
    Session s(f);
    primeClock(f, s);
    f.clk.gs = 150 * 3.0;
    f.remoteGt = 10 * 3600;
    f.remoteWt = 10 * 3600;
    f.clk.wt = 14 * 3600;
    s.onSnapshot();
    CHECK(!f.called("SetTime 10:0:0 g"));
    CHECK(f.called("SetTime 10:0:0 w"));
    CHECK(f.has("session.time_skip why=client_ahead kind=gt"));
    CHECK(f.has("session.time_set ok=1 cmd=XSetWeatherTime why=sync_wt_back_diff_"));
    CHECK(s.wtBackBlocked() == 0);

    // Explicit syncbackwt=0 (with syncback=0) blocks backward wt sync and logs client_ahead_no_wrap.
    f.calls.clear();
    f.lines.clear();
    f.setNum("syncbackwt", 0);
    f.clk.wt = 14 * 3600;
    f.t += 31;
    f.ri.recv = f.t;
    s.onSnapshot();
    CHECK(!f.called("SetTime 10:0:0 g"));
    CHECK(!f.called("SetTime 10:0:0 w"));
    CHECK(f.has("session.time_skip why=client_ahead kind=gt"));
    CHECK(f.has("session.time_skip why=client_ahead_no_wrap kind=wt"));
    CHECK(s.wtBackBlocked() == 1);

    // syncback=1 overrides both gt and wt blocks (even when syncbackwt=0).
    f.calls.clear();
    f.lines.clear();
    f.setNum("syncback", 1);
    f.t += 31;
    f.ri.recv = f.t;
    s.onSnapshot();
    CHECK(f.called("SetTime 10:0:0 g"));
    CHECK(f.called("SetTime 10:0:0 w"));
    CHECK(f.has("session.time_set ok=1 cmd=XSetWeatherTime why=sync_wt_back_diff_"));
}

static void tSynctimeWtBackGuard()
{
    // Case A: XSetWeatherTime refuses to move wt backward (wt stays within 60 s of wtBefore) -> disable guard
    {
        Fake f;
        defaults(f);
        f.setNum("synctime", 1);
        f.setNum("syncthresh", 600);
        f.setNum("syncgap", 30);
        f.setNum("syncslew", 0);
        f.ri.sid = "s1";
        f.ri.hello = "host,v37-b53,b205,Medium,HHH1";
        f.ri.t = 1;
        f.ri.recv = f.t;
        f.onCmdSetTime = [&](int, int, int, bool w) {
            // Mock UE5 ignoring backward XSetWeatherTime (clk.wt stays at 14h)
            (void)w;
            return SetTime::Ok;
        };
        Session s(f);
        primeClock(f, s);
        f.clk.gs = 150 * 3.0; // gt = 12:00
        f.clk.wt = 14 * 3600;
        f.remoteGt = 10 * 3600;
        f.remoteWt = 10 * 3600;
        s.onSnapshot();
        CHECK(f.called("SetTime 10:0:0 w"));
        CHECK(f.has("session.time_skip why=wt_back_guard_disable kind=wt"));

        // 31 s later: guard keeps backward wt disabled (no 30 s retry loop!)
        f.calls.clear();
        f.lines.clear();
        f.t += 31;
        f.ri.recv = f.t;
        s.onSnapshot();
        CHECK(!f.called("SetTime 10:0:0 w"));
        CHECK(f.has("session.time_skip why=client_ahead_no_wrap kind=wt"));
        CHECK(s.wtBackBlocked() == 1);

        // Reconnect (new peer session) resets the guard so backward wt can work again
        f.calls.clear();
        f.lines.clear();
        f.onCmdSetTime = nullptr;
        f.ri.sid = "s2";
        f.ri.hello = "host,v37-b53,b205,Medium,HHH2";
        f.ri.t = 2;
        f.t += 31;
        f.ri.recv = f.t;
        s.tick100();
        primeClock(f, s);
        s.onSnapshot();
        CHECK(f.called("SetTime 10:0:0 w"));
        CHECK(!f.has("wt_back_guard_disable"));
    }

    // Case B: XSetWeatherTime moves wt backward BUT jumps gt forward by +24 h (+3600 gs) -> disable guard
    {
        Fake f;
        defaults(f);
        f.setNum("synctime", 1);
        f.setNum("syncthresh", 600);
        f.setNum("syncgap", 30);
        f.setNum("syncslew", 0);
        f.onCmdSetTime = [&](int h, int m, int sec, bool w) {
            if (w)
            {
                f.clk.wt = h * 3600 + m * 60 + sec;
                f.clk.gs += 24 * 150; // +24h game time wrap
            }
            return SetTime::Ok;
        };
        Session s(f);
        primeClock(f, s);
        f.clk.gs = 150 * 3.0;
        f.clk.wt = 14 * 3600;
        f.remoteGt = 10 * 3600;
        f.remoteWt = 10 * 3600;
        s.onSnapshot();
        CHECK(f.called("SetTime 10:0:0 w"));
        CHECK(f.has("session.time_skip why=wt_back_guard_disable kind=wt"));

        // 31 s later with client wt ahead again: backward wt stays disabled
        f.calls.clear();
        f.lines.clear();
        f.clk.wt = 14 * 3600;
        f.t += 31;
        f.ri.recv = f.t;
        s.onSnapshot();
        CHECK(!f.called("SetTime 10:0:0 w"));
        CHECK(f.has("session.time_skip why=client_ahead_no_wrap kind=wt"));
    }
}

static void tSynctimeStale()
{
    Fake f;
    defaults(f);
    f.setNum("synctime", 1);
    f.setNum("syncthresh", 90);
    f.setNum("syncback", 1);
    Session s(f);
    primeClock(f, s);
    f.clk.gs = 150 * 3.0;
    f.remoteGt = 12 * 3600 - 24 * 5;
    f.remoteWt = 12 * 3600 - 24 * 5;
    f.clk.wt = 12 * 3600;
    f.ri.recv = f.t - 5;
    s.onSnapshot();
    CHECK(!f.called("SetTime"));
}

static void tClockSlewMath()
{
    // Inside the cap the peer's time is taken as it is.
    ClockSlew a = clock_slew(9 * 3600, 9 * 3600 + 600, 900);
    CHECK(!a.slewed && a.target == 9 * 3600 + 600);
    // Beyond the cap the step is exactly the cap, forward or back.
    ClockSlew f = clock_slew(9 * 3600, 10 * 3600 + 480, 900);
    CHECK(f.slewed && f.target == 9 * 3600 + 900);
    ClockSlew b = clock_slew(14 * 3600, 10 * 3600, 900);
    CHECK(b.slewed && b.target == 14 * 3600 - 900);
    // The shorter way round midnight is taken and the result wraps.
    ClockSlew w = clock_slew(23 * 3600 + 50 * 60, 3600, 900);
    CHECK(w.slewed && w.target == 300);
    ClockSlew w2 = clock_slew(300, 23 * 3600 + 30 * 60, 900);
    CHECK(w2.slewed && w2.target == 86400 - 600);
    // A cap of zero keeps the old single jump.
    ClockSlew j = clock_slew(9 * 3600, 20 * 3600, 0);
    CHECK(!j.slewed && j.target == 20 * 3600);
}

static void tSynctimeSlew()
{
    // A 4080 s gap (as after a reload) is closed in capped steps a few seconds apart, never in one jump,
    // and stops inside the correction threshold.
    Fake f;
    defaults(f);
    f.setNum("synctime", 1);
    Session s(f);
    primeClock(f, s);
    f.clk.gs = 0;
    f.clk.wt = 9 * 3600;
    f.remoteGt = -1;
    f.remoteWt = 9 * 3600 + 4080;
    std::vector<double> steps;
    double prev = f.clk.wt.value();
    for (int i = 0; i < 12; ++i)
    {
        f.t += 3.1;
        f.ri.recv = f.t;
        s.onSnapshot();
        double cur = f.clk.wt.value();
        if (cur != prev)
            steps.push_back(cur - prev);
        prev = cur;
    }
    CHECK(steps.size() == 4);
    for (double d : steps)
        CHECK(d > 0 && d <= 900);
    CHECK(f.has("session.time_set ok=1 cmd=XSetWeatherTime why=sync_wt_diff_4080s_slew"));
    CHECK(f.remoteWt - f.clk.wt.value() <= 600);
    // Steps come a few seconds apart: a second snapshot right after the first changes nothing.
    Fake g;
    defaults(g);
    g.setNum("synctime", 1);
    Session sg(g);
    primeClock(g, sg);
    g.clk.gs = 0;
    g.clk.wt = 9 * 3600;
    g.remoteGt = -1;
    g.remoteWt = 9 * 3600 + 4080;
    sg.onSnapshot();
    g.calls.clear();
    g.ri.recv = g.t;
    sg.onSnapshot();
    CHECK(g.calls.empty());
}

static void tSynctimeClockInvalid()
{
    // No clock sample yet (a fresh reload or session): the peer's time is not trusted, so nothing moves.
    Fake f;
    defaults(f);
    f.setNum("synctime", 1);
    f.setNum("syncslew", 0);
    Session s(f);
    f.clk.gs = 0;
    f.clk.wt = 9 * 3600;
    f.remoteGt = 10 * 3600;
    f.remoteWt = 10 * 3600;
    s.onSnapshot();
    CHECK(!f.called("SetTime"));
    CHECK(f.has("session.time_skip why=clock_invalid kind=gt"));
    CHECK(f.has("session.time_skip why=clock_invalid kind=wt"));
    // The first valid sample lifts the hold.
    primeClock(f, s);
    f.clk.gs = 0;
    f.clk.wt = 9 * 3600;
    f.t += 3.1;
    f.ri.recv = f.t;
    s.onSnapshot();
    CHECK(f.called("SetTime 10:0:0 g"));
    CHECK(f.called("SetTime 10:0:0 w"));
}

static void tWeatherConfirmWindow()
{
    // A smooth switch that has not shown up is given the confirm window before it is forced.
    Fake f;
    defaults(f);
    Session s(f);
    f.rwx = 3;
    f.weather = 3;
    for (int i = 0; i < 10; i++)
    {
        keepFresh(f, 2.0 + i);
        run(f, s, 1);
    }
    f.rwx = 4;
    f.wxFail = true;
    double applyAt = -1, forceAt = -1;
    for (int i = 0; i < 40 && forceAt < 0; i++)
    {
        keepFresh(f, 20.0 + i * 0.5);
        run(f, s, 0.5);
        if (applyAt < 0 && f.called("XSwitchToWeather 4"))
            applyAt = f.t;
        if (f.called("XForceWeather 4"))
            forceAt = f.t;
    }
    CHECK(applyAt > 0 && forceAt > 0);
    CHECK(forceAt - applyAt >= 5.5 - 1e-6);
    CHECK(forceAt - applyAt <= 7.0);
    CHECK(f.has("session.wx_retry ok=0 want=4"));

    // A switch that lands during the window is confirmed and never forced.
    Fake g;
    defaults(g);
    Session sg(g);
    g.rwx = 3;
    g.weather = 3;
    for (int i = 0; i < 10; i++)
    {
        keepFresh(g, 2.0 + i);
        run(g, sg, 1);
    }
    g.rwx = 4;
    for (int i = 0; i < 20; i++)
    {
        keepFresh(g, 20.0 + i);
        run(g, sg, 1);
    }
    CHECK(g.called("XSwitchToWeather 4"));
    CHECK(!g.called("XForceWeather 4"));
    CHECK(g.has("session.wx_confirm ok=1 want=4"));
}

static void tNoPause()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 5);
    f.paused = true;
    run(f, s, 0.3);
    CHECK(f.called("SetGamePaused"));
    CHECK(!f.paused);
    CHECK(f.has("session.nopause act=unpause ok=1"));
    f.calls.clear();
    f.paused = true;
    f.cine = true;
    run(f, s, 1);
    CHECK(f.called("SetGamePaused"));
    CHECK(!f.paused);
    f.calls.clear();
    f.setNum("npcine", 0);
    f.paused = true;
    run(f, s, 1);
    CHECK(!f.called("SetGamePaused"));
    f.setNum("npcine", 1);
    f.cine = false;
    f.alive = false;
    run(f, s, 1);
    CHECK(!f.called("SetGamePaused"));
    f.alive = true;
    f.paused = false;
    int n = 0;
    for (int i = 0; i < 40; i++)
    {
        f.paused = true;
        run(f, s, 0.1);
        n++;
    }
    CHECK(f.has("session.nopause act=hold why=rate_limit"));
    f.calls.clear();
    f.paused = true;
    run(f, s, 1);
    CHECK(!f.called("SetGamePaused"));
    Fake g;
    defaults(g);
    g.setNum("nopause", 0);
    Session s2(g);
    run(g, s2, 5);
    g.paused = true;
    run(g, s2, 1);
    CHECK(!g.called("SetGamePaused"));
    f.pawn = 5;
    f.paused = true;
    f.t += 40;
    f.calls.clear();
    run(f, s, 1);
    CHECK(!f.called("SetGamePaused"));
}

static std::string peerSl(int seq, char st, double h, long long ts, int aseq, long long ats, char ans)
{
    char b[200];
    snprintf(b, sizeof b, "%d,%c,%.2f,%lld,%d,%lld,%c", seq, st, h, ts, aseq, ats, ans);
    return b;
}

static long long mineTs(Session &s)
{
    std::string o = s.outTail();
    size_t p = o.find("#SL:");
    if (p == std::string::npos)
        return 0;
    int c = 0;
    size_t i = p;
    while (c < 3 && i < o.size())
    {
        if (o[i] == ',')
            c++;
        i++;
    }
    return atoll(o.c_str() + i);
}

static void tSleepStarter()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 3);
    f.clk.gs = 150 * 10;
    run(f, s, 2);
    f.sleeping = true;
    run(f, s, 1);
    CHECK(f.has("session.sleep_start seq=1"));
    std::string out = s.outTail();
    CHECK(out.find("#SL:1,S,0.00,") != std::string::npos);
    long long ts = mineTs(s);
    f.x1["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'Y');
    run(f, s, 1);
    CHECK(f.has("session.sleep_ans ok=1 act=accept seq=1"));
    f.clk.gs += 150 * 7;
    f.sleeping = false;
    run(f, s, 1);
    CHECK(f.has("session.sleep_wake seq=1 hours=7.00"));
    f.x1["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'D');
    run(f, s, 1);
    CHECK(f.has("session.sleep_done seq=1"));
    CHECK(s.outTail().find("#SL:1,A,7.00,") != std::string::npos);
    CHECK(!f.called("SetTime"));
}

static void tSleepAllConfirm()
{
    Fake f;
    defaults(f);
    f.isHost = true;
    f.nviews = 3;
    f.vstate[1] = 1;
    f.vstate[2] = 1;
    Session s(f);
    run(f, s, 3);
    f.clk.gs = 150 * 10;
    run(f, s, 2);
    f.sleeping = true;
    run(f, s, 1);
    CHECK(f.has("session.sleep_start seq=1"));
    long long ts = mineTs(s);
    f.x1["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'Y') + ",0";
    run(f, s, 1);
    CHECK(f.has("session.sleep_ans ok=1 act=accept pid=1 seq=1"));
    CHECK(!f.has("session.sleep_all act=accepted"));
    f.vx1[1]["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'Y') + ",0";
    run(f, s, 1);
    CHECK(f.has("session.sleep_ans ok=1 act=accept pid=2 seq=1"));
    CHECK(!f.has("session.sleep_all act=accepted"));
    f.vx1[2]["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'Y') + ",5";
    run(f, s, 1);
    CHECK(!f.has("session.sleep_ans ok=1 act=accept pid=3"));
    f.vx1[2]["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'Y') + ",0";
    run(f, s, 1);
    CHECK(f.has("session.sleep_all act=accepted seq=1 players=3"));
    f.clk.gs += 150 * 7;
    f.sleeping = false;
    run(f, s, 1);
    f.x1["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'D') + ",0";
    f.vx1[1]["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'D') + ",0";
    run(f, s, 1);
    CHECK(!f.has("session.sleep_done"));
    f.vx1[2]["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'D') + ",0";
    run(f, s, 1);
    CHECK(f.has("session.sleep_all act=woke seq=1"));
    CHECK(f.has("session.sleep_done seq=1"));
}

static void tSleepOneRefuses()
{
    Fake f;
    defaults(f);
    f.isHost = true;
    f.nviews = 3;
    f.vstate[1] = 1;
    f.vstate[2] = 1;
    Session s(f);
    run(f, s, 3);
    f.clk.gs = 150 * 10;
    run(f, s, 2);
    f.sleeping = true;
    run(f, s, 1);
    long long ts = mineTs(s);
    f.x1["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'Y') + ",0";
    f.vx1[1]["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'B') + ",0";
    run(f, s, 1);
    CHECK(f.has("session.sleep_ans ok=0 why=busy_dialog_or_cinematic pid=2 seq=1"));
    f.sleeping = false;
    run(f, s, 1);
    CHECK(f.has("session.sleep_undo") && f.has("why=seq_1_busy_dialog_or_cinematic_pid_2"));
}

static void tSleepHubFollower()
{
    Fake f;
    defaults(f);
    f.nviews = 3;
    f.mypid = 2;
    f.vstate[1] = 1;
    f.vstate[2] = 1;
    Session s(f);
    run(f, s, 3);
    long long ts = f.unixTime();
    f.vx1[2]["SL"] = peerSl(3, 'S', 0, ts, 0, 0, '-');
    run(f, s, 1);
    CHECK(f.has("session.sleep_req ok=1 act=start_sleep mode=1 seq=3"));
    std::string o = s.outTail();
    CHECK(o.find(",3,") != std::string::npos && o.find(",Y,3") != std::string::npos);
    f.vx1[1]["SL"] = peerSl(3, 'S', 0, ts, 0, 0, '-');
    run(f, s, 1);
    CHECK(f.has("session.sleep_req act=supersede seq=3 prev_seq=3"));
}

static void tSleepRefused()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 3);
    f.clk.gs = 1500;
    run(f, s, 2);
    f.sleeping = true;
    run(f, s, 1);
    long long ts = mineTs(s);
    f.x1["SL"] = peerSl(0, '-', 0, 0, 1, ts, 'B');
    run(f, s, 1);
    CHECK(f.has("session.sleep_ans ok=0 why=busy_dialog_or_cinematic seq=1"));
    f.sleeping = false;
    f.clk.gs += 3000;
    run(f, s, 1);
    CHECK(f.has("session.sleep_undo") && f.has("why=seq_1_busy_dialog_or_cinematic"));
    CHECK(f.called("SetTime"));
    CHECK(s.outTail().find("#SL:1,C,") != std::string::npos);
}

static void tSleepNoAnswer()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 3);
    f.sleeping = true;
    run(f, s, 1);
    run(f, s, 17);
    CHECK(f.has("session.sleep_timeout seq=1 lim_s=15"));
}

static void tSleepFollower()
{
    Fake f;
    defaults(f);
    f.isHost = true;
    Session s(f);
    run(f, s, 3);
    long long ts = f.unix_;
    f.x1["SL"] = peerSl(4, 'S', 0, ts, 0, 0, '-');
    run(f, s, 1);
    CHECK(f.has("session.sleep_req ok=1 act=start_sleep mode=1 seq=4 cmd=XStartSleep"));
    CHECK(f.called("XStartSleep"));
    CHECK(s.outTail().find(",Y") != std::string::npos);
    run(f, s, 5);
    CHECK(f.has("session.sleep_follow act=virt_fallback ok=1 seq=4") && f.has("sleepiness_from=80 sleepiness_to=0"));
    f.weirdFlowerEquipped = true;
    f.x1["SL"] = peerSl(4, 'W', 7.0, ts, 0, 0, '-');
    f.clk.gs = 150 * 20;
    f.clk.wt = 3600 * 5;
    run(f, s, 1);
    CHECK(f.has("session.sleep_follow act=virt_done role=host ok=1 seq=4 hours=7.00") && f.has("weird_flower=1"));
    CHECK(f.called("XApplyEffectOnPlayer FlairDistanceModifierEffect"));
    CHECK(f.called("SetTime"));
    CHECK(s.outTail().find(",D") != std::string::npos);
    f.x1["SL"] = peerSl(4, 'A', 7.0, ts, 0, 0, '-');
    run(f, s, 1);
    CHECK(f.has("session.sleep_follow act=expire") == false);
}

static void tSleepFollowerBusy()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 3);
    f.lock = "dialog";
    long long ts = f.unix_;
    f.x1["SL"] = peerSl(2, 'S', 0, ts, 0, 0, '-');
    run(f, s, 1);
    CHECK(f.has("session.sleep_req ok=0 act=refuse why=busy_dialog_or_cinematic seq=2"));
    CHECK(!f.called("XStartSleep"));
    CHECK(s.outTail().find(",B") != std::string::npos);
}

static void tSleepFollowerNative()
{
    Fake f;
    defaults(f);
    f.setNum("sleepmode", 1);
    Session s(f);
    run(f, s, 3);
    long long ts = f.unix_;
    f.x1["SL"] = peerSl(9, 'S', 0, ts, 0, 0, '-');
    run(f, s, 1);
    f.sleeping = true;
    run(f, s, 1);
    CHECK(f.has("session.sleep_follow act=native_start seq=9"));
    f.sleeping = false;
    run(f, s, 1);
    CHECK(f.has("session.sleep_follow act=woke seq=9"));
    CHECK(s.outTail().find(",D") != std::string::npos);
}

static void tSleepTie()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 3);
    f.sleeping = true;
    run(f, s, 1);
    long long ts = f.unix_;
    f.x1["SL"] = peerSl(1, 'S', 0, ts, 0, 0, '-');
    run(f, s, 1);
    CHECK(f.has("session.sleep_req act=tie"));
}

static void tSleepFollowerCancelAndExpire()
{
    // Peer cancel clears stale 'Y' answer to 'C' immediately instead of clinging for 30 s.
    {
        Fake f;
        defaults(f);
        Session s(f);
        run(f, s, 3);
        long long ts = f.unix_;
        f.x1["SL"] = peerSl(5, 'S', 0, ts, 0, 0, '-');
        run(f, s, 1);
        CHECK(s.outTail().find(",Y") != std::string::npos);
        f.x1["SL"] = peerSl(5, 'C', 0, ts, 0, 0, '-');
        run(f, s, 1);
        CHECK(f.has("session.sleep_peer act=cancel seq=5"));
        CHECK(s.outTail().find(",C") != std::string::npos);
        CHECK(s.outTail().find(",Y") == std::string::npos);
    }
    // Follower expiry clears stale 'Y' answer to 'C' immediately on reset.
    {
        Fake f;
        defaults(f);
        f.setNum("sleepmode", 1);
        Session s(f);
        run(f, s, 3);
        long long ts = f.unix_;
        f.x1["SL"] = peerSl(6, 'S', 0, ts, 0, 0, '-');
        run(f, s, 1);
        f.sleeping = true;
        run(f, s, 1);
        CHECK(f.has("session.sleep_follow act=native_start seq=6"));
        CHECK(s.outTail().find(",Y") != std::string::npos);
        // Advance clock beyond cap (sleepans 15 + sleepwait 60 + 180 = 255 s) without waking.
        f.t += 260.0;
        run(f, s, 1);
        CHECK(f.has("session.sleep_follow act=expire seq=6"));
        CHECK(s.outTail().find(",C") != std::string::npos);
        CHECK(s.outTail().find(",Y") == std::string::npos);
    }
}

static void tBeds()
{
    Fake f;
    defaults(f);
    Session s(f);
    Bed b1;
    b1.key = "BP_Bed_C_1";
    b1.cur = 3;
    Bed b2;
    b2.key = "Default__BP_Bed_C";
    b2.cur = 3;
    f.bedList = {b1, b2};
    run(f, s, 3);
    f.x1["SB"] = "B";
    run(f, s, 2);
    CHECK(f.bedSets["BP_Bed_C_1"] == 0);
    CHECK(f.bedSets.count("Default__BP_Bed_C") == 0);
    CHECK(f.has("session.sleep_bed act=lock why=busy_dialog_or_cinematic ok_n=1 total=1"));
    f.x1.erase("SB");
    run(f, s, 5);
    CHECK(f.bedSets["BP_Bed_C_1"] == 3);
    CHECK(f.has("session.sleep_bed act=unlock ok_n=1 total=1"));
}

static void tHostcfg()
{
    Fake h;
    defaults(h);
    h.isHost = true;
    h.setNum("lead", 1);
    h.setNum("qsync", 1);
    h.setStr("difficulty", "Hard");
    h.setNum("vaultmodsub", 1);
    h.setStr("vaultmodsub_deny", "PIR_ModWorldSubSystem_StashRework_C,Other_Sub_C;bad#strip\"\\ \t");
    h.setStr("reviveextra", "Medkit_Army,Bandage:2;drop");
    Session sh(h);
    run(h, sh, 2);
    std::string out = sh.outHc();
    CHECK(out.find("#HC:deadbeef;") != std::string::npos);
    CHECK(out.find("lead=1") != std::string::npos);
    CHECK(out.find("difficulty=Hard") != std::string::npos);
    CHECK(out.find("vaultmodsub=1") != std::string::npos);
    CHECK(out.find("vaultmodsub_deny=PIR_ModWorldSubSystem_StashRework_C,Other_Sub_Cbadstrip") != std::string::npos);
    CHECK(out.find("reviveextra=Medkit_Army,Bandage:2drop") != std::string::npos);
    CHECK(out.find("bad#") == std::string::npos && out.find(";bad") == std::string::npos &&
          out.find(";drop") == std::string::npos);

    // Component 6: default hckey gap raised from 2.5 s to 5.0 s
    h.t += 2.6;
    CHECK(sh.outHc().empty());
    h.t += 2.3;
    CHECK(sh.outHc().empty());
    h.t += 0.2;
    CHECK(sh.outHc() == out);

    Fake c;
    defaults(c);
    c.setNum("lead", 0);
    c.setNum("qsync", 1);
    c.setStr("difficulty", "Medium");
    c.setNum("vaultmodsub", 0);
    c.setStr("vaultmodsub_deny", "PIR_ModWorldSubSystem_StashRework_C");
    c.setStr("reviveextra", "");
    Session sc(c);
    run(c, sc, 2);
    c.x1["HC"] = out.substr(4);
    run(c, sc, 1);
    CHECK(c.flags["vaultmodsub"].n == 1);
    CHECK(c.flags["vaultmodsub_deny"].s == "PIR_ModWorldSubSystem_StashRework_C,Other_Sub_Cbadstrip");
    CHECK(c.flags["reviveextra"].s == "Medkit_Army,Bandage:2drop");
    // Verify #H: still strips commas via cleanNum()
    h.mver = "v37-b53,bad";
    CHECK(sh.outHello().find("v37-b53bad") != std::string::npos &&
          sh.outHello().find("v37-b53,bad") == std::string::npos);
    h.mver = "v37-b53";
    // Restore original client assertions on explicit payload
    c.setNum("lead", 0);
    c.setStr("difficulty", "Medium");
    c.x1["HC"] = "deadbeef;lead=1;qsync=1;difficulty=Hard;zzz=4";
    run(c, sc, 1);
    CHECK(c.flags["lead"].n == 1);
    CHECK(c.flags["difficulty"].s == "Hard");
    CHECK(!c.flags.count("zzz"));
    CHECK(c.has("session.hostcfg_adopt ok=1 key=lead from=0 to=1 own=0"));
    CHECK(c.has("session.hostcfg_build ok=1"));
    Val fv;
    fv.t = 1;
    fv.n = 0;
    c.flags["lead"] = fv;
    sc.onFlagChanged("lead", fv);
    CHECK(c.flags["lead"].n == 1);
    c.x1["HC"] = "deadbeef;qsync=1";
    run(c, sc, 1);
    CHECK(c.flags["lead"].n == 0);
    CHECK(c.has("session.hostcfg_restore why=host_dropped_lead"));
    c.x1["HC"] = "cafe0000;qsync=1";
    run(c, sc, 1);
    CHECK(c.has("session.hostcfg_build ok=0 why=build_mismatch"));
    c.x1.erase("HC");
    // Latched #HC delivered via on_tag must survive subsequent #HC-less snapshots before hcTick runs.
    for (int i = 0; i < 6; i++)
    {
        keepFresh(c, 450.0 + i * 2.5);
        sc.onHc("cafe0000;qsync=1");
        run(c, sc, 2.5);
    }
    CHECK(!c.has("session.hostcfg_missing ok=0 why=no_hc_10s"));
    // The first #HC is remembered for the peer: later keyframe omissions are
    // steady state, so the watchdog must never warn for this peer again.
    for (int i = 0; i < 12; i++)
    {
        keepFresh(c, 500.0 + i);
        run(c, sc, 1);
    }
    CHECK(!c.has("session.hostcfg_missing ok=0 why=no_hc_10s"));
}

// The missing-config watchdog: a join whose save splice holds the loading
// screen far past the window is not a missing config, and one received #HC
// permanently satisfies the peer.
static void tHostcfgWatchdog()
{
    Fake a;
    defaults(a);
    a.setNum("qsync", 0);
    Session sa(a);
    run(a, sa, 1);
    CHECK(a.has("session.peer_up pid=0 view=0 n=1"));

    a.lsholdFlag = true;
    for (int i = 0; i < 25; i++)
    {
        keepFresh(a, 2.0 + i);
        run(a, sa, 1);
    }
    CHECK(!a.has("session.hostcfg_missing ok=0 why=no_hc_10s"));

    a.lsholdFlag = false;
    run(a, sa, 2);
    a.x1["HC"] = "deadbeef;qsync=1";
    run(a, sa, 1);
    a.x1.erase("HC");
    CHECK(!a.has("session.hostcfg_missing ok=0 why=no_hc_10s"));
    CHECK(a.flags.count("qsync") && a.flags["qsync"].n == 1);
    for (int i = 0; i < 15; i++)
    {
        keepFresh(a, 40.0 + i);
        run(a, sa, 1);
    }
    CHECK(!a.has("session.hostcfg_missing ok=0 why=no_hc_10s"));

    // Without any #HC the clock starts when the hold releases: nine seconds is
    // still quiet, and the warning then fires exactly once.
    Fake w;
    defaults(w);
    Session sw(w);
    run(w, sw, 1);
    w.lsholdFlag = true;
    for (int i = 0; i < 25; i++)
    {
        keepFresh(w, 2.0 + i);
        run(w, sw, 1);
    }
    CHECK(!w.has("session.hostcfg_missing ok=0 why=no_hc_10s"));
    w.lsholdFlag = false;
    for (int i = 0; i < 9; i++)
    {
        keepFresh(w, 40.0 + i);
        run(w, sw, 1);
    }
    CHECK(!w.has("session.hostcfg_missing ok=0 why=no_hc_10s"));
    for (int i = 9; i < 12; i++)
    {
        keepFresh(w, 40.0 + i);
        run(w, sw, 1);
    }
    CHECK(w.has("session.hostcfg_missing ok=0 why=no_hc_10s"));
    int warns = 0;
    for (auto &l : w.lines)
        if (l.find("session.hostcfg_missing") != std::string::npos)
            ++warns;
    CHECK(warns == 1);
}

static void tPeer()
{
    Fake f;
    defaults(f);
    f.mver = "v37-b53";
    Session s(f);
    run(f, s, 1);
    f.haveRemote = false;
    run(f, s, 1);
    f.haveRemote = true;
    f.ri.recv = f.t - 20;
    run(f, s, 0.2);
    CHECK(f.has("session.peer_silent pid=0 view=0 silent_s=10"));
    CHECK(f.silent == 1);
    CHECK(f.shown("The other stalker's signal is lost\xe2\x80\xa6 waiting for them!"));
    f.ri.recv = f.t;
    f.ri.hello = "host,v37-b53,b205,Medium,CCC";
    run(f, s, 0.2);
    CHECK(f.has("session.peer_up pid=0 view=0 n=2 prev=silent"));
    CHECK(!f.shown("The other stalker is back in the Zone!"));
    CHECK(f.has("session.peer_session pid=0 view=0 n=2 relaunch=1"));
    CHECK(f.newsess == 2);
    Fake g;
    defaults(g);
    g.ri.hello = "client,v1,b1,Easy,DDD";
    Session s2(g);
    run(g, s2, 1);
    CHECK(g.has("session.peer_role ok=0 why=same_role pid=0 view=0 role=client"));
    CHECK(g.shown("Two stalkers calling, nobody answering: both games are set as client!"));
    CHECK(g.has("session.peer_ver ok=0 why=mod_mismatch pid=0 view=0 here=v37-b53 there=v1"));
    CHECK(g.has("session.peer_ver ok=0 why=core_mismatch pid=0 view=0 here=b205 there=b1"));
    Fake h;
    defaults(h);
    h.ri.hello = "host,v37-b53,b205,Medium,AAA";
    Session s3(h);
    run(h, s3, 1);
    CHECK(h.has("session.peer_hello ok=1 why=loopback"));
    CHECK(s3.outHello() == "#H:client,v37-b53,b205,Medium,AAA");
    Fake k;
    defaults(k);
    k.ri.hello = "";
    Session s4(k);
    run(k, s4, 1);
    CHECK(k.has("session.peer_hello ok=0 why=no_hello"));
    CHECK(f.has("self_id=AAA peer_id=BBB"));
    CHECK(k.has("self_id=AAA peer_id=nil"));
}

static void tPeerLoadingAndIds()
{
    // #2: keep P.state == "up" + P.loading = true while rxAge < silentSec, sxBusy, or dt > silentSec*0.5
    {
        Fake c;
        defaults(c);
        c.isHost = false;
        c.rxAge = 1.0;
        Session s(c);
        run(c, s, 1.0);
        CHECK(s.peer().state == "up" && !s.peer().loading);

        // Stale snapshot recv, but relay T_PING keeps rxAge < silentSec (10s)
        c.ri.recv = c.t - 20.0;
        c.rxAge = 2.0;
        run(c, s, 0.2);
        CHECK(s.peer().state == "up" && s.peer().loading);
        CHECK(c.silent == 0 && c.shown("Waiting for host to load"));

        // sx_busy keeps P.state == "up" even if rxAge >= silentSec
        c.rxAge = 25.0;
        c.sxBusyFlag = true;
        run(c, s, 0.2);
        CHECK(s.peer().state == "up" && s.peer().loading);
        CHECK(c.silent == 0);

        // Local stall dt > silentSec * 0.5 keeps P.state == "up" on that frame
        c.sxBusyFlag = false;
        c.t += 6.0;
        s.tick100();
        CHECK(s.peer().state == "up" && s.peer().loading);
        CHECK(c.silent == 0);

        // Once transport is truly silent and normal tick dt resumes, transitions to silent
        run(c, s, 0.2);
        CHECK(s.peer().state == "silent" && !s.peer().loading);
        CHECK(c.silent == 1);
    }
    // Host sees "Waiting for peer to load..."
    {
        Fake h;
        defaults(h);
        h.isHost = true;
        h.rxAge = 1.0;
        Session s(h);
        run(h, s, 1.0);
        h.ri.recv = h.t - 20.0;
        h.rxAge = 1.5;
        run(h, s, 0.2);
        CHECK(s.peer().state == "up" && s.peer().loading && h.shown("Waiting for peer to load"));
    }
}

static void tManifest()
{
    Fake f;
    defaults(f);
    f.ri.manifest = f.manifest;
    Session s(f);
    run(f, s, 1);
    CHECK(f.has("session.mod ok=1 pid=0 view=0 manifest=" + f.manifest));
    Fake g;
    defaults(g);
    g.ri.manifest = "1,xxh64,9,0123456789ABCDEF";
    Session s2(g);
    run(g, s2, 1);
    CHECK(g.has("session.mod ok=0 why=manifest_mismatch"));
    CHECK(g.has("strict=0"));
    CHECK(g.has("fallback=whitelist"));
    Fake h;
    defaults(h);
    Session s3(h);
    run(h, s3, 1);
    CHECK(!h.has("why=no_manifest"));
    run(h, s3, 5.5);
    CHECK(h.has("session.mod ok=0 why=no_manifest"));
    CHECK(h.has("fallback=whitelist"));
    CHECK(s3.outManifest() == h.manifest);
    Fake k;
    defaults(k);
    k.manifest = "1,xxh64,3,AAAAAAAAAAAAAAAA";
    k.detail = "F;Content/Paks/~mods/mine.pak=1111111111111111;"
               "Binaries/Win64/ue4ss/Mods/shared/changed.lua=2222222222222222;"
               "Binaries/Win64/ue4ss/Mods/gone/no.txt=3333333333333333;";
    k.ri.manifest = "1,xxh64,3,BBBBBBBBBBBBBBBB";
    k.ri.detail = "F;Content/Paks/~mods/theirs.pak=4444444444444444;"
                  "Binaries/Win64/ue4ss/Mods/shared/changed.lua=5555555555555555;"
                  "Binaries/Win64/ue4ss/Mods/gone/no.txt=3333333333333333;";
    Session s4(k);
    run(k, s4, 1);
    CHECK(k.has("session.mod_diff") && k.has("mode=files"));
    CHECK(k.has("here_only=Content/Paks/~mods/mine.pak"));
    CHECK(k.has("there_only=Content/Paks/~mods/theirs.pak"));
    CHECK(k.has("changed=Binaries/Win64/ue4ss/Mods/shared/changed.lua"));
    CHECK(!k.has("gone/no.txt"));
    std::string safe = moddetail::safe_path("Binaries\\Mods\\Mod #1|"
                                            "\xC3\xA9"
                                            ".lua");
    CHECK(safe.find('\\') == std::string::npos);
    CHECK(safe.find('#') == std::string::npos);
    CHECK(safe.find('|') == std::string::npos);
    for (unsigned char c : safe)
        CHECK(c >= 0x20 && c < 0x7F);
    CHECK(moddetail::unescape_path(safe) == "Binaries/Mods/Mod #1|"
                                            "\xC3\xA9"
                                            ".lua");
    Fake x;
    defaults(x);
    x.manifest = "1,xxh64,1,CCCCCCCCCCCCCCCC";
    x.detail = "F;A/B=1111;";
    x.ri.manifest = "1,xxh64,1,DDDDDDDDDDDDDDDD";
    x.ri.detail = "G;A=1=2222;";
    Session s5(x);
    run(x, s5, 1);
    CHECK(x.has("why=granularity_mismatch"));
    Fake y;
    defaults(y);
    y.manifest = "1,xxh64,1,EEEEEEEEEEEEEEEE";
    y.detail = "T;A=1=3333;";
    y.ri.manifest = "1,xxh64,1,FFFFFFFFFFFFFFFF";
    y.ri.detail = "G;A=1=4444;";
    Session s6(y);
    run(y, s6, 1);
    CHECK(y.has("session.mod_diff") && y.has("mode=summary"));
    CHECK(y.has("truncated=1") && y.has("changed=A"));
    Fake y2;
    defaults(y2);
    y2.manifest = "1,xxh64,1,EEEEEEEEEEEEEEEE";
    y2.detail = "T;A=1=3333;";
    y2.ri.manifest = "1,xxh64,1,FFFFFFFFFFFFFFFF";
    y2.ri.detail = "G;A=1=3333;";
    Session s6b(y2);
    run(y2, s6b, 1);
    CHECK(y2.has("truncated=1") && y2.has("prefix_match=1"));
}

static void tModDetailVariants()
{
    std::vector<std::string> lines;
    for (int i = 0; i < 4; ++i)
        lines.push_back("Binaries\\Win64\\ue4ss\\Mods\\mod0\\file" + std::to_string(i) + ".lua\t12\t0123456789abcdef");
    auto v = moddetail::build(lines, 700);
    CHECK(v.fullComplete);
    CHECK(v.full.rfind("F;", 0) == 0 && v.group.rfind("G;", 0) == 0);
    CHECK(v.shortv.rfind("G;all=4=", 0) == 0);
    CHECK(moddetail::pick(v, 0) == v.shortv);
    CHECK(moddetail::pick(v, (int)v.full.size() + 4) == v.full);
    CHECK(moddetail::pick(v, (int)v.group.size() + 4) == v.group);
    CHECK(moddetail::pick(v, 8).empty());
    for (auto &s : {v.full, v.group, v.shortv})
        CHECK(!s.empty() && s.back() == ';');
    // a cap smaller than the first record must not produce a cut record
    auto w = moddetail::build(lines, 20);
    CHECK(!w.fullComplete && w.full.empty());
    CHECK(!w.group.empty() && w.group.back() == ';');
    CHECK(moddetail::build(std::vector<std::string>{}, 700).full.empty());

    // Lowercase ue4ss/mods/ and binaries/win64/ue4ss/mods/ paths (as emitted by scan_dir) must group by mod folder.
    std::vector<std::string> lowerLines;
    for (int i = 0; i < 60; ++i)
        lowerLines.push_back("ue4ss\\mods\\mod_alpha\\scripts\\f" + std::to_string(i) + ".lua\t12\t0123456789abcdef");
    for (int i = 0; i < 60; ++i)
        lowerLines.push_back("binaries\\win64\\ue4ss\\mods\\mod_beta\\sub\\f" + std::to_string(i) +
                             ".lua\t12\t0123456789abcdef");
    auto lv = moddetail::build(lowerLines, 700);
    CHECK(!lv.fullComplete && lv.group.rfind("G;", 0) == 0);
    CHECK(lv.group.find("ue4ss/mods/mod_alpha=60=") != std::string::npos);
    CHECK(lv.group.find("binaries/win64/ue4ss/mods/mod_beta=60=") != std::string::npos);

    Fake f;
    defaults(f);
    f.detail = "F;A=1;";
    Session s(f);
    f.t = 100.0;
    CHECK(!s.outManifestDetail().empty()); // pulse 1 start
    f.t = 100.15;
    CHECK(!s.outManifestDetail().empty()); // pulse 1 width
    f.t = 100.5;
    CHECK(s.outManifestDetail().empty()); // gap after pulse 1
    f.t = 101.05;
    CHECK(!s.outManifestDetail().empty()); // pulse 2
    f.t = 101.5;
    CHECK(s.outManifestDetail().empty()); // gap after pulse 2
    f.t = 102.05;
    CHECK(!s.outManifestDetail().empty()); // pulse 3
    f.t = 104.0;
    CHECK(s.outManifestDetail().empty()); // burst over, next at +30 s
    f.t = 106.0;
    CHECK(s.outManifestDetail().empty());
    f.t = 131.0;
    CHECK(!s.outManifestDetail().empty()); // periodic pulse start
    f.t = 131.15;
    CHECK(!s.outManifestDetail().empty()); // periodic pulse 0.20s width
    f.t = 131.3;
    CHECK(s.outManifestDetail().empty()); // periodic pulse ended

    Fake b;
    defaults(b);
    b.detail = "F;BIG;";
    b.modBudget = 12;
    Session sb(b);
    b.t = 100;
    CHECK(sb.outManifestDetail() == "G;MID"); // budget picked the smaller variant
    b.modBudget = 4;
    b.t = 100.1;
    CHECK(sb.outManifestDetail() == "S;");

    Fake n;
    defaults(n);
    n.detail = "F;A=1;";
    Session sn(n);
    n.t = 100;
    CHECK(!sn.outManifestDetail().empty()); // initial burst
    n.t = 110;
    CHECK(sn.outManifestDetail().empty()); // burst over, next at +30 s
    n.t = 200;
    CHECK(!sn.outManifestDetail().empty()); // periodic
    n.t = 201;
    CHECK(sn.outManifestDetail().empty());
    n.ri.sid = "S2"; // the other side relaunched
    n.ri.recv = n.t;
    run(n, sn, 0.3);
    CHECK(!sn.outManifestDetail().empty()); // new session re-bursts
}

static void tManifestSkip()
{
    const std::string_view dlls = "ue4ss\\mods\\nolanative\\dlls";
    const std::string_view nola = "ue4ss\\mods\\nolanative";
    const std::string_view packData = "ue4ss\\mods\\nolanative\\pack_data";
    CHECK(moddetail::is_hot_copy_name("hot_12_3.dll"));
    CHECK(!moddetail::is_hot_copy_name("hot_12.dll"));
    CHECK(!moddetail::is_hot_copy_name("hot_a_1.dll"));
    CHECK(!moddetail::is_hot_copy_name("hot__1.dll"));
    CHECK(!moddetail::is_hot_copy_name("hot_1_2.exe"));
    CHECK(moddetail::skip_manifest_file(dlls, "nolanative.dll.prev"));
    CHECK(moddetail::skip_manifest_file(dlls, "nolanative.dll.new"));
    CHECK(moddetail::skip_manifest_file(dlls, "hot_12_3.dll"));
    CHECK(!moddetail::skip_manifest_file(dlls, "nolanative.dll"));
    CHECK(!moddetail::skip_manifest_file(nola, "hot_12_3.dll"));
    CHECK(moddetail::skip_manifest_file(nola, "mod_build_manifest.txt"));
    CHECK(!moddetail::skip_manifest_file(dlls, "mod_build_manifest.txt"));
    CHECK(moddetail::skip_manifest_file(nola, "thumbs.db"));
    CHECK(moddetail::skip_manifest_file(nola, "debug.log"));
    CHECK(moddetail::skip_manifest_file(nola, "x.tmp"));
    CHECK(moddetail::skip_manifest_file(nola, "x.bak"));
    CHECK(moddetail::skip_manifest_file(nola, "old.disabled"));
    CHECK(!moddetail::skip_manifest_file(nola, "config.lua"));
    CHECK(!moddetail::skip_manifest_dir(nola, "pack_data", "abc123"));
    CHECK(!moddetail::skip_manifest_dir(packData, "abc123", "abc123"));
    CHECK(moddetail::skip_manifest_dir(packData, "old999", "abc123"));
    CHECK(moddetail::skip_manifest_dir(packData, "abc123", ""));
    CHECK(moddetail::skip_manifest_dir(packData, "abc123", "vanilla"));
}

static void tPeerLocalEnd()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 1);
    CHECK(f.has("session.peer_up pid=0 view=0 n=1"));
    f.ri.left = true;
    f.ri.local = true;
    run(f, s, 0.3);
    CHECK(f.has("session.peer_end pid=0 view=0 n=1 why=local_end"));
    CHECK(!f.has("session.peer_left"));
    CHECK(!f.shown("closed the game"));
    CHECK(!f.shown("left (no response)"));
    Fake g;
    defaults(g);
    Session s2(g);
    run(g, s2, 1);
    g.ri.left = true;
    g.ri.bye = true;
    run(g, s2, 0.3);
    CHECK(g.has("session.peer_left why=bye pid=0 view=0 n=1"));
    CHECK(g.shown("You got left alone, the other player left the Zone!"));
    g.ri.left = false;
    g.ri.bye = false;
    g.ri.recv = g.t;
    run(g, s2, 0.3);
    CHECK(g.shown("The other stalker is back in the Zone!"));
}

static void tClockFields()
{
    Fake f;
    defaults(f);
    Session s(f);
    f.clk.gs = 150 * 3;
    f.clk.wt = 7200;
    run(f, s, 6);
    std::string h = s.headTimeFields();
    CHECK(h.find("\"gt\":43200.0") != std::string::npos);
    CHECK(h.find("\"wt\":7200.0") != std::string::npos);
    CHECK(h.find("\"wx\":0") != std::string::npos);
    f.setNum("settime", 1230);
    run(f, s, 6);
    CHECK(f.called("SetTime 12:30:0 g"));
}

static void tEmissionCineKeep()
{
    Fake f;
    defaults(f);
    Session s(f);
    run(f, s, 1);
    f.emActive = 1;
    f.pawn = 2000;
    for (int i = 0; i < 40; i++)
    {
        keepFresh(f, 5.0 + i);
        run(f, s, 1);
    }
    CHECK(f.called("Unkillable GUID1 1"));
    CHECK(s.emGod());
    f.frozen = true;
    f.emActive = 0;
    for (int i = 0; i < 200; i++)
    {
        keepFresh(f, 100.0 + i);
        run(f, s, 1);
    }
    CHECK(f.has("session.em_protect act=end"));
    CHECK(!f.called("Unkillable GUID1 0"));
    CHECK(!s.emGod());
}

static void tNet2()
{
    Fake h;
    defaults(h);
    h.isHost = true;
    h.setNum("lead", 1);
    h.setStr("difficulty", "Hard");
    Session sh(h);
    run(h, sh, 1);
    std::string a = sh.outHc();
    CHECK(a.find("#HC:deadbeef;") == 0 && a.find("lead=1") != std::string::npos &&
          a.find("difficulty=Hard") != std::string::npos);
    CHECK(sh.outHc().empty());
    run(h, sh, 1);
    CHECK(sh.outHc().empty());
    run(h, sh, 3);
    CHECK(sh.outHc().empty()); // < 5.0 s default hckey
    run(h, sh, 1.1);
    std::string key = sh.outHc();
    CHECK(!key.empty() && key.find("#HC:deadbeef;") == 0);
    CHECK(sh.outHc().empty());
    h.setNum("lead", 0);
    run(h, sh, 1.1);
    std::string chg = sh.outHc();
    CHECK(!chg.empty() && chg.find("lead=0") != std::string::npos);
    h.ri.hello = "client,v37-b53,b205,Medium,EEE";
    h.ri.sid = "S2";
    run(h, sh, 0.2);
    CHECK(!sh.outHc().empty());

    Fake c;
    defaults(c);
    Session sc(c);
    run(c, sc, 1);
    std::string ca = sc.outHc();
    CHECK(!ca.empty() && ca.find("#HC:deadbeef") == 0);
    CHECK(sc.outHc().empty());
    run(c, sc, 4);
    CHECK(sc.outHc().empty()); // < 5.0 s default hckey
    run(c, sc, 1.1);
    CHECK(!sc.outHc().empty());
}

static void tClock()
{
    Fake f;
    defaults(f);
    f.wall = 1700000000000LL;
    Session s(f);
    run(f, s, 0.5);
    std::string ck = s.outClock();
    CHECK(ck.compare(0, 4, "#CK:") == 0);
    if (ck.compare(0, 4, "#CK:") != 0)
        return;
    std::string rest = ck.substr(4);
    std::vector<std::string> p;
    size_t at = 0;
    for (;;)
    {
        size_t q = rest.find(',', at);
        p.push_back(rest.substr(at, q == std::string::npos ? std::string::npos : q - at));
        if (q == std::string::npos)
            break;
        at = q + 1;
    }
    CHECK(p.size() == 3);
    long long t0 = std::atoll(p[1].c_str()), w0 = std::atoll(p[2].c_str());
    f.t += 0.1;
    long long t3 = (long long)std::llround(f.t * 1000.0);
    long long w3 = f.wall;
    long long t1 = t0 + 1050, t2 = t3 + 1000;
    long long w1 = w0 + 1050, w2 = w3 + 1000;
    f.x1["CR"] = p[0] + "," + std::to_string(t1) + "," + std::to_string(t2) + "," + std::to_string(w1) + "," +
                 std::to_string(w2);
    s.tick100();
    std::string st = s.clockState();
    CHECK(st.find("valid=1") != std::string::npos);
    CHECK(st.find("rtt_ms=50") != std::string::npos);
    CHECK(st.find("offset_ms=1025") != std::string::npos);
    CHECK(st.find("wall_skew_ms=-1025") != std::string::npos);
    long long sl = 0, sp = 0;
    CHECK(s.sentinelLocal(w0, sl) && s.sentinelPeer(w0, sp));
    CHECK(sp == sl - 1025);
    // A subsequent higher-RTT slipped sample must not displace the lower-RTT skew estimate.
    f.x1.erase("CR");
    f.t += 31.0;
    f.wall += 31000;
    keepFresh(f, f.t);
    s.tick100();
    std::string ckSlip = s.outClock();
    CHECK(ckSlip.compare(0, 4, "#CK:") == 0);
    if (ckSlip.compare(0, 4, "#CK:") == 0)
    {
        std::string r = ckSlip.substr(4);
        std::vector<std::string> ps;
        size_t p0 = 0;
        for (;;)
        {
            size_t z = r.find(',', p0);
            ps.push_back(r.substr(p0, z == std::string::npos ? std::string::npos : z - p0));
            if (z == std::string::npos)
                break;
            p0 = z + 1;
        }
        long long st0 = std::atoll(ps[1].c_str()), sw0 = std::atoll(ps[2].c_str());
        f.t += 0.25;
        f.wall += 250;
        long long st3 = (long long)std::llround(f.t * 1000.0);
        long long sw3 = f.wall;
        // Asymmetric 200 ms RTT sample (t1=t0+1200, t2=t3+1000 => offset=1100, skew=-1100, rtt=200 > 50).
        f.x1["CR"] = ps[0] + "," + std::to_string(st0 + 1200) + "," + std::to_string(st3 + 1000) + "," +
                     std::to_string(sw0 + 1200) + "," + std::to_string(sw3 + 1000);
        s.tick100();
        std::string stSlip = s.clockState();
        CHECK(stSlip.find("rtt_ms=50") != std::string::npos);
        CHECK(stSlip.find("wall_skew_ms=-1025") != std::string::npos);
    }
    Fake g;
    defaults(g);
    g.wall = 1700000000000LL;
    Session s2(g);
    run(g, s2, 0.5);
    std::string ck2 = s2.outClock();
    std::string r2 = ck2.substr(4);
    std::vector<std::string> q;
    at = 0;
    for (;;)
    {
        size_t z = r2.find(',', at);
        q.push_back(r2.substr(at, z == std::string::npos ? std::string::npos : z - at));
        if (z == std::string::npos)
            break;
        at = z + 1;
    }
    long long u0 = std::atoll(q[1].c_str()), v0 = std::atoll(q[2].c_str());
    g.t += 0.1;
    long long u3 = (long long)std::llround(g.t * 1000.0);
    long long v3 = g.wall;
    long long u1 = u0, u2 = u3 - 150;
    long long v1 = v0, v2 = v3 - 150;
    g.x1["CR"] = q[0] + "," + std::to_string(u1) + "," + std::to_string(u2) + "," + std::to_string(v1) + "," +
                 std::to_string(v2);
    s2.tick100();
    std::string st2 = s2.clockState();
    CHECK(st2.find("valid=1") != std::string::npos);
    CHECK(st2.find("offset_ms=-75") != std::string::npos);
    CHECK(st2.find("rtt_ms=150") != std::string::npos);
    g.wall += 5000;
    g.t += 1.0;
    g.x1.erase("CR");
    s2.tick100();
    CHECK(g.has("session.time_reset why=wall_jump"));
    g.x1.erase("CR");
    for (int i = 0; i < 130; i++)
    {
        g.t += 1.0;
        s2.tick100();
    }
    CHECK(!s2.sentinelPeer(v0, sp));
}

static void tC7()
{
    using namespace s2m_wshot::fx;
    CHECK(key_of(1, 1) != key_of(1, 2));
    CHECK(key_of(1, 1) != key_of(2, 1));
    CHECK(key_of(0, 1) == 1);
    CHECK(retry_allowed(10.0, 11.0) && !retry_allowed(11.0, 11.0));
    CHECK(!retry_allowed(10.0, std::nan("")));
    CHECK(classify_far(13000.0, 12000.0) == 1.0 && classify_far(9000.0, 12000.0) == 0.0);
    CHECK(classify_far(std::nan(""), 12000.0) == 0.0);
    // C7 far body: the remote snapshot position is the FX anchor, at eye height.
    auto fa = far_anchor(true, true, 100, 200, 300, true, 7.5, 90.0, 140.0);
    CHECK(fa.ok && fa.x == 100 && fa.y == 200 && fa.z == 440 && fa.pitch == 7.5 && fa.yaw == 90.0);
    CHECK(!far_anchor(true, false, 100, 200, 300, true, 7.5, 90.0, 140.0).ok);
    CHECK(!far_anchor(false, true, 100, 200, 300, true, 7.5, 90.0, 140.0).ok);
    CHECK(far_anchor(true, true, 1, 2, 3, false, 0, std::nan(""), 0).pitch == 0.0);
}

static void tBudget()
{
    using namespace s2r_budget;
    std::string x1 = "#NN:t1;r100;#HC:abc;#MH:1,2;#X:311;#AS:16;#QB:61;#NN:t2";
    auto p = present(x1);
    CHECK(p.size() == 1 && p[0] == "MH");
    std::string mh = strip(x1, "MH");
    CHECK(mh.find("#MH:") == std::string::npos);
    CHECK(mh.find("#NN:t1") != std::string::npos && mh.find("#AS:16") != std::string::npos);
    CHECK(strip(x1, "ZZ") == x1);
    CHECK(present("#NN:t1;#CL:x;#QB:y;#X:z;#AS:16").empty());

    // A stripped frame runs to the next '#TAG:' header; a '#' that starts no header stays in the payload.
    CHECK(strip("#AB:x#y", "AB").empty());
    CHECK(strip("#AB:#", "AB").empty());
    CHECK(strip("#AB:x#CD:z", "AB") == "#CD:z" && strip("#AB:x#CD:z", "CD") == "#AB:x");
    CHECK(strip("#AB:", "AB").empty());
    CHECK(strip("#AB x", "AB") == "#AB x");
    CHECK(strip("#AB:1#CD:2", "AB") == "#CD:2");
    CHECK(strip("lead#AB:x", "AB") == "lead");
    CHECK(strip("#AB:x#y#CD:z", "AB") == "#CD:z" && strip("#AB:x#y#CD:z", "CD") == "#AB:x#y");
    CHECK(strip("#AB:1#AB:2#CD:3", "AB") == "#CD:3");
    CHECK(strip("#AB:x#", "AB").empty());
    CHECK(strip("#H:1#y#AB:x#CD:z", "AB") == "#H:1#y#CD:z");
    CHECK(strip("#aB:x#CD:z", "aB") == "#CD:z" && strip("#aB:x#CD:z", "AB") == "#aB:x#CD:z");
    CHECK(has_tag("#AB:x", "AB") && has_tag("lead#AB:", "AB") && !has_tag("#AB x", "AB") && !has_tag("#ABC:x", "AB"));
    CHECK(present("#X:1#y#MH:2").size() == 1 && present("#MH:").size() == 1 && present("#MH x").empty() &&
          present("x#MH").empty());
}

static void tRegressions()
{
    // CRIT-2: live fset invoking onFlagChanged must not re-enter or drop host-adopted difficulty.
    Fake f;
    defaults(f);
    f.isHost = false;
    f.setStr("difficulty", "Easy");
    f.x1["HC"] = "deadbeef;difficulty=Hard";
    Session s(f);
    f.onFset = [&](const std::string &k, const Val &v) { s.onFlagChanged(k, v); };
    run(f, s, 1);
    CHECK(f.fstr("difficulty", "") == "Hard");
    CHECK(s.hcAdopted("difficulty"));
    f.x1["HC"] = "deadbeef;difficulty=Stalker";
    run(f, s, 1);
    CHECK(f.fstr("difficulty", "") == "Stalker");
    // CRIT-3: peer leaves (!s.ok -> remote returns left=true) gives back adopted difficulty.
    f.x1.clear();
    f.ri.left = true;
    f.ri.bye = true;
    run(f, s, 1);
    CHECK(f.fstr("difficulty", "") == "Easy");
    CHECK(!s.hcAdopted("difficulty"));

    // Per-view #CK/#CR isolation + invalid nonce rejection.
    Fake g;
    defaults(g);
    g.isHost = true;
    g.nviews = 2;
    g.vstate[1] = 1;
    Session sg(g);
    g.x1["CK"] = "bad;nonce,1000,5000000";
    sg.tick100();
    CHECK(sg.outClockReplyView(0).empty());
    g.x1["CK"] = "good_n1,1000,5000000";
    g.vx1[1]["CK"] = "good_n2,2000,5000500";
    sg.tick100();
    CHECK(sg.outClockReplyView(0).rfind("#CR:good_n1,", 0) == 0);
    CHECK(sg.outClockReplyView(1).rfind("#CR:good_n2,", 0) == 0);
}

static void tEmissionHygiene()
{
    Fake f;
    defaults(f);
    f.emOk = false;
    Session s(f);
    // emSaveBegin is a no-op when !paused (never overrides story-quest pauses)
    CHECK(!s.emSaveBegin("story"));
    CHECK(!f.called("XResumeScheduledEmission"));
    // Initial pause fails -> stays unpaused, retries after 5 s
    run(f, s, 2);
    CHECK(!s.emPaused());
    f.emOk = true;
    f.calls.clear();
    for (int i = 0; i < 6; ++i)
    {
        keepFresh(f, 10.0 + i);
        run(f, s, 1);
    }
    CHECK(s.emPaused());
    CHECK(f.has("session.em_pause ok=1 act=retry n=1"));
    // Save-time unpause / re-pause cycle
    f.calls.clear();
    CHECK(s.emSaveBegin("csave"));
    CHECK(s.emSaveHeld());
    CHECK(s.emPaused());
    CHECK(f.called("XResumeScheduledEmission"));
    f.t += 0.6;
    f.calls.clear();
    CHECK(s.emSaveEnd("save file changed"));
    CHECK(!s.emSaveHeld());
    CHECK(s.emPaused());
    CHECK(f.called("XPauseScheduledEmission"));
    CHECK(f.has("session.em_save_end ok=1 why=\"save file changed\""));
    // 12 s safety timeout cap
    f.calls.clear();
    CHECK(s.emSaveBegin("csave"));
    for (int i = 0; i < 14; ++i)
    {
        keepFresh(f, 30.0 + i);
        run(f, s, 1);
    }
    CHECK(!s.emSaveHeld());
    CHECK(s.emPaused());
    CHECK(f.has("session.em_save_end ok=1 why=timeout_12s"));
    // emRelease keeps paused=true on failure and retries on success
    f.emOk = false;
    f.setNum("emsync", 0);
    run(f, s, 0.5);
    CHECK(s.emPaused());
    f.emOk = true;
    run(f, s, 2.5);
    CHECK(!s.emPaused());
    // Host role transition releases client pause
    f.setNum("emsync", 1);
    for (int i = 0; i < 2; ++i)
    {
        keepFresh(f, 60.0 + i);
        run(f, s, 1);
    }
    CHECK(s.emPaused());
    f.isHost = true;
    run(f, s, 2);
    CHECK(!s.emPaused());
    CHECK(f.has("session.em_release ok=1 why=host_role"));
    // Manual emresume + status string
    CHECK(s.emResumeManual());
    std::string st = s.status();
    CHECK(st.find("em paused=0 hold=0 ron=0") != std::string::npos);
    CHECK(st.find("wt_back_blk=") != std::string::npos);
}

static void tPlayerNames()
{
    // pct_encode / pct_decode round-trip with x1/JSON delimiters and UTF-8
    const std::string tricky = "Skif #1 \"Zone\" \\a;b|c%9 Дмитро";
    const std::string enc = pct_encode(tricky, 192);
    CHECK(enc.find('#') == std::string::npos);
    CHECK(enc.find('"') == std::string::npos);
    CHECK(enc.find('\\') == std::string::npos);
    CHECK(enc.find(';') == std::string::npos);
    CHECK(enc.find('|') == std::string::npos);
    CHECK(pct_decode(enc) == tricky);

    // sanitize_player_name trims whitespace + matching quotes, strips CR/LF/control chars, caps UTF-8 safely
    CHECK(sanitize_player_name("  \"Strider\r\n\x07 Wolf\"  ") == "Strider Wolf");
    CHECK(sanitize_player_name(" 'Richter' ") == "Richter");
    CHECK(sanitize_player_name("\"unmatched") == "\"unmatched");
    // 17 * 3-byte UTF-8 chars (51 bytes) -> truncated cleanly to 16 chars (48 bytes), no partial sequence
    std::string cjk17;
    for (int i = 0; i < 17; ++i)
        cjk17 += "\xE6\xBD\x9B";
    std::string capped = sanitize_player_name(cjk17, 48);
    CHECK(capped.size() == 48);

    // Display name resolution priority: custom (nola_name.txt) > Steam > STALKER pool
    Fake f;
    defaults(f);
    f.isHost = true;
    f.nameSeed_ = "TEST-RIG";
    Session s(f);
    const std::string def0 = s.localName();
    CHECK(s.localNameSource() == "default" && !def0.empty());
    f.isHost = false;
    f.mypid = 1;
    const std::string def1 = s.localName();
    CHECK(def1 != def0);

    f.steamName_ = "SteamStalker";
    CHECK(s.localNameSource() == "steam" && s.localName() == "SteamStalker");

    f.customName_ = " \"Marked One\" \n";
    CHECK(s.localNameSource() == "custom" && s.localName() == "Marked One");
    CHECK(pct_decode(s.outName()) == "Marked One");

    // #NM: tag parsing on remote views (v=0 and hub v=1), live updates, sanitization, and reset
    struct MultiFake : Fake
    {
        bool remoteView(int v, RemoteInfo &out) override
        {
            return v < nviews && remote(out);
        }
    } h;
    defaults(h);
    h.isHost = true;
    h.nviews = 2;
    h.vstate[1] = 1;
    h.x1["NM"] = pct_encode("Дмитро #1", 192);
    h.vx1[1]["NM"] = pct_encode("Bad\nName|2", 192);
    Session sh(h);
    run(h, sh, 1);
    CHECK(sh.peerName(0) == "Дмитро #1");
    CHECK(sh.peerName(1) == "BadName|2");
    CHECK(h.has("session.peer_name pid=1 view=0 name="));

    // Mid-session rename updates peerName live
    h.x1["NM"] = pct_encode("Ghost", 192);
    run(h, sh, 1);
    CHECK(sh.peerName(0) == "Ghost");

    // View count shrinks -> cleared
    h.nviews = 1;
    run(h, sh, 1);
    CHECK(sh.peerName(1).empty());
}

static void tTrack10ESession()
{
    // 1. Suppress 30s periodic #MH once all active views have detailChecked==true; re-arm on new peer session
    {
        Fake f;
        defaults(f);
        f.detail = "F;A=1;";
        f.ri.manifest = f.manifest; // matches -> modCheck sets detailChecked=true
        Session s(f);
        run(f, s, 1);
        CHECK(!s.outManifestDetail().empty()); // initial burst
        f.t += 3.0;
        CHECK(s.outManifestDetail().empty()); // burst finished
        f.t += 35.0;
        CHECK(s.outManifestDetail().empty()); // 30s periodic suppressed when all views detailChecked
        // New peer session re-arms burst & periodic until checked
        f.ri.sid = "S2";
        f.ri.manifest = "1,xxh64,1,1111111111111111"; // mismatch with no detail yet -> detailChecked stays false
        f.ri.detail.clear();
        f.ri.recv = f.t;
        run(f, s, 0.3);
        CHECK(!s.outManifestDetail().empty()); // re-armed burst on new session
        f.t += 3.0;
        CHECK(s.outManifestDetail().empty());
        f.t += 35.0;
        CHECK(!s.outManifestDetail().empty()); // periodic runs while detailChecked==false
    }

    // 2. revholdsecs in kHcKeys
    CHECK(std::string(Session::kHcKeys).find("revholdsecs") != std::string::npos);

    // 3. modStatus() exposes manifest, overlay_pak_sig, modstrict, and per-peer modDiff
    {
        Fake f;
        defaults(f);
        f.manifest = "1,xxh64,2,abcdef";
        f.detail = "F;a=1;b=2;";
        f.pakSig = "pak123";
        f.setNum("modstrict", 1);
        f.ri.manifest = "1,xxh64,2,999999";
        f.ri.detail = "F;a=1;c=3;";
        Session s(f);
        run(f, s, 1);
        std::string ms = s.modStatus();
        CHECK(ms.find("1,xxh64,2,abcdef") != std::string::npos);
        CHECK(ms.find("pak_sig=pak123") != std::string::npos);
        CHECK(ms.find("modstrict=1") != std::string::npos);
        CHECK(ms.find("mismatch(") != std::string::npos);
    }

    // 4. Sleep toast ("s2m_session_sleep"): not on wait_bed (mode=2), emitted once on actual sleep start / virt_done
    {
        auto countSleepToasts = [](const Fake &fk) {
            int n = 0;
            for (const auto &id : fk.screenIds)
                if (id == "s2m_session_sleep")
                    ++n;
            return n;
        };

        // mode=2: wait_bed does NOT emit toast; native sleep rise emits ONCE
        Fake fm2;
        defaults(fm2);
        fm2.setNum("sleepmode", 2);
        Session sm2(fm2);
        run(fm2, sm2, 3);
        long long ts = fm2.unix_;
        fm2.x1["SL"] = peerSl(1, 'S', 0, ts, 0, 0, '-');
        run(fm2, sm2, 1);
        CHECK(fm2.has("session.sleep_req act=wait_bed"));
        CHECK(countSleepToasts(fm2) == 0);
        fm2.sleeping = true;
        run(fm2, sm2, 1);
        CHECK(countSleepToasts(fm2) == 1);

        // mode=1: XStartSleep emits ONCE, and subsequent virt_done / native_start does NOT emit a second time
        Fake fm1;
        defaults(fm1);
        fm1.isHost = true;
        Session sm1(fm1);
        run(fm1, sm1, 3);
        const long long ts1 = fm1.unix_;
        fm1.x1["SL"] = peerSl(4, 'S', 0, ts1, 0, 0, '-');
        run(fm1, sm1, 1);
        CHECK(countSleepToasts(fm1) == 1);
        run(fm1, sm1, 5);
        fm1.x1["SL"] = peerSl(4, 'W', 7.0, ts1, 0, 0, '-');
        fm1.clk.gs = 150 * 20;
        fm1.clk.wt = 3600 * 5;
        run(fm1, sm1, 1);
        CHECK(fm1.has("session.sleep_follow act=virt_done"));
        CHECK(countSleepToasts(fm1) == 1);

        // Client virt fallback followed by Host #@time jump re-applies Weird Flower wake effect ONCE at jumpAt == now
        Fake fwf;
        defaults(fwf);
        fwf.isHost = false;
        fwf.weirdFlowerEquipped = true;
        Session swf(fwf);
        run(fwf, swf, 3);
        const long long tswf = fwf.unix_;
        fwf.x1["SL"] = peerSl(9, 'S', 0, tswf, 0, 0, '-');
        run(fwf, swf, 5.5);
        CHECK(fwf.has("session.sleep_follow act=virt_done role=client seq=9 weird_flower=1"));
        auto wfCount = [&]() {
            int n = 0;
            for (const auto &c : fwf.calls)
                if (c == "XApplyEffectOnPlayer FlairDistanceModifierEffect")
                    ++n;
            return n;
        };
        CHECK(wfCount() == 1);
        fwf.clk.gs += 150 * 7; // Host #@time clock jump after Host finishes sleeping
        run(fwf, swf, 1.0);
        CHECK(fwf.has("session.sleep_follow act=virt_jump role=client seq=9 weird_flower=1"));
        CHECK(wfCount() == 2);
        run(fwf, swf, 2.0);
        CHECK(wfCount() == 2);
    }
}

static void tDigestCodec()
{
    s2m::digest::Digest d;
    d.ready = true;
    d.tk = 0x0123456789abcdefull;
    d.q = 1;
    d.dr = 0xffffffffffffffffull;
    d.wd = 0;
    d.np = 42;
    s2m::digest::Digest back;
    CHECK(s2m::digest::decode(s2m::digest::encode(d), back));
    CHECK(back.ready && back.tk == d.tk && back.q == d.q && back.dr == d.dr && back.wd == d.wd && back.np == d.np);

    s2m::digest::Digest idle;
    CHECK(s2m::digest::encode(idle) == "0");
    s2m::digest::Digest off;
    off.ready = true;
    CHECK(s2m::digest::decode("0", off) && !off.ready);
    s2m::digest::Digest bad;
    CHECK(!s2m::digest::decode("1;zz", bad) && !bad.ready);
    CHECK(!s2m::digest::decode("1;0,0,0,0", bad) && !bad.ready);
}

static void tDigestSetOrder()
{
    const std::vector<std::string> ab = {"alpha", "beta"};
    const std::vector<std::string> ba = {"beta", "alpha"};
    uint64_t h1 = 0, h2 = 0, h3 = 0;
    for (const std::string &s : ab)
        h1 = s2m::digest::set_add(h1, s2m::digest::fnv64_str(s));
    for (const std::string &s : ba)
        h2 = s2m::digest::set_add(h2, s2m::digest::fnv64_str(s));
    for (const char *s : {"alpha", "gamma"})
        h3 = s2m::digest::set_add(h3, s2m::digest::fnv64_str(s));
    CHECK(h1 == h2);
    CHECK(h1 != h3);
}

static void tDigestTracker()
{
    s2m::digest::Digest a, b, quiet;
    a.ready = b.ready = true;
    a.q = 1;
    b.q = 2;
    s2m::digest::Tracker t;
    CHECK(t.observe(a, b, 100.0).empty());
    const auto fired = t.observe(a, b, 110.0);
    CHECK(fired.size() == 1 && fired[0].fam == s2m::digest::kQuest && fired[0].streak == 2);
    CHECK(t.observe(a, a, 120.0).empty());
    CHECK(t.observe(a, b, 130.0).empty());
    CHECK(t.observe(a, quiet, 140.0).empty());
    CHECK(t.observe(a, b, 150.0).empty());
    CHECK(t.observe(a, b, 160.0).empty());
    CHECK(t.observe(a, b, 170.0).size() == 1);
    CHECK(t.observe(a, quiet, 180.0).empty());
    t.reset();
    CHECK(t.observe(a, b, 190.0).empty());
    CHECK(t.observe(a, b, 191.0).size() == 1);
}

// The taken ledger fires only after kTakenTrigger stable windows: a value still moving on either side restarts the
// count.
static void tDigestTakenStreak()
{
    s2m::digest::Digest a, b;
    a.ready = b.ready = true;
    s2m::digest::Tracker t;
    double now = 1000.0;
    for (uint64_t w = 0; w < 40; ++w)
    {
        a.tk = 100 + w;
        b.tk = 200 + w;
        CHECK(t.observe(a, b, now += 10.0).empty());
    }
    a.tk = 1;
    b.tk = 2;
    CHECK(t.observe(a, b, now += 10.0).empty());
    for (int w = 1; w <= 10; ++w)
        CHECK(t.observe(a, b, now += 10.0).empty());
    b.tk = 3;
    CHECK(t.observe(a, b, now += 10.0).empty());
    for (int w = 1; w < s2m::digest::Tracker::kTakenTrigger; ++w)
        CHECK(t.observe(a, b, now += 10.0).empty());
    const auto fired = t.observe(a, b, now += 10.0);
    CHECK(fired.size() == 1 && fired[0].fam == s2m::digest::kTaken &&
          fired[0].streak == s2m::digest::Tracker::kTakenTrigger);
}

// Flight-recorder dumps are rate limited per (view, family).
static void tDigestFrGate()
{
    s2m::digest::FrGate g;
    CHECK(g.allow(s2m::digest::kTaken, 100.0));
    CHECK(!g.allow(s2m::digest::kTaken, 110.0));
    CHECK(g.allow(s2m::digest::kQuest, 110.0));
    CHECK(!g.allow(s2m::digest::kTaken, 399.0));
    CHECK(g.allow(s2m::digest::kTaken, 400.0));
}

static void tDigestViewComparable()
{
    CHECK(s2m::digest::view_comparable(true, true, true, false));
    CHECK(!s2m::digest::view_comparable(true, true, true, true));
    CHECK(!s2m::digest::view_comparable(true, true, false, false));
    CHECK(!s2m::digest::view_comparable(false, true, true, false));
    CHECK(!s2m::digest::view_comparable(true, false, true, false));
}

static void tDigestSettle()
{
    s2m::digest::Settle s;
    CHECK(!s.update(true, 0.0));
    CHECK(!s.update(true, 9.0));
    CHECK(s.update(true, 10.0));
    CHECK(!s.update(false, 11.0));
    CHECK(!s.update(true, 12.0));
    CHECK(s.update(true, 22.0));
}

static void tSleepClockSkew()
{
    // The peer's OS clock runs 180 s behind ours: its sleep stamps are 180 s old on arrival. The measured skew
    // (wall_skew_ms = local - peer) must come out before the stale check.
    Fake f;
    defaults(f);
    f.isHost = true;
    f.wall = 1700000000000LL;
    Session s(f);
    run(f, s, 3);
    s.clockPing();
    run(f, s, 0.1);
    const std::string ck = s.outClock();
    CHECK(ck.compare(0, 4, "#CK:") == 0);
    if (ck.compare(0, 4, "#CK:") != 0)
        return;
    std::vector<std::string> p;
    size_t at = 4;
    for (;;)
    {
        const size_t q = ck.find(',', at);
        p.push_back(ck.substr(at, q == std::string::npos ? std::string::npos : q - at));
        if (q == std::string::npos)
            break;
        at = q + 1;
    }
    CHECK(p.size() == 3);
    if (p.size() != 3)
        return;
    const long long t0 = std::atoll(p[1].c_str()), w0 = std::atoll(p[2].c_str());
    f.t += 0.1;
    f.wall = w0 + 100;
    const long long t3 = (long long)std::llround(f.t * 1000.0);
    const long long w3 = f.wall;
    // Remote wall = local - 180000 ms; symmetric 25 ms legs keep rtt = 50 ms and the wall RTT consistent.
    f.x1["CR"] = p[0] + "," + std::to_string(t0 + 25) + "," + std::to_string(t3 - 25) + "," +
                 std::to_string(w0 - 180000 + 25) + "," + std::to_string(w3 - 180000 - 25);
    s.tick100();
    CHECK(s.clockState().find("valid=1") != std::string::npos);
    CHECK(s.clockState().find("wall_skew_ms=180000") != std::string::npos);
    f.x1.erase("CR");

    // Stamped 180 s behind us: 0 s after the skew comes out, so the request is taken.
    f.x1["SL"] = peerSl(4, 'S', 0, f.unix_ - 180, 0, 0, '-');
    run(f, s, 1);
    CHECK(f.has("session.sleep_req ok=1 act=start_sleep mode=1 seq=4"));
    CHECK(!f.has("session.sleep_skip why=stale seq=4"));

    // 310 s raw, 130 s once the skew is removed: genuinely old, still skipped.
    f.x1["SL"] = peerSl(5, 'S', 0, f.unix_ - 180 - 130, 0, 0, '-');
    run(f, s, 1);
    CHECK(f.has("session.sleep_skip why=stale seq=5"));
}

static void tEmissionMirrorAndAlign()
{
    // 1. Host emits 3-field #E:1,<n>,<elapsed_s> when emRead is valid, and 2-field fallback otherwise.
    {
        Fake f;
        defaults(f);
        f.isHost = true;
        f.clk.gs = 1000.0;
        f.emActive = 1;
        f.emSnapOk = true;
        f.emSnapRawOn = true;
        f.emSnapValid = true;
        f.emSnapStart = 975.0f;
        f.emSnapEnd = 1175.0f;
        Session s(f);
        run(f, s, 2);
        std::string em = s.outEm();
        CHECK(em.find("#E:1,1,25") == 0);

        f.emSnapOk = false;
        run(f, s, 2);
        CHECK(s.outEm() == "#E:1,1");
    }

    // 2. emmirror=1 holds weather 7 while local emission is active, with 15s hold ceiling after host exits.
    {
        Fake f;
        defaults(f);
        f.setNum("emmirror", 1);
        f.rwx = 7;
        f.weather = 3;
        f.emActive = 1;
        f.x1["E"] = "1,1,10.0";
        Session s(f);
        double rt = 2.0;
        for (int i = 0; i < 4; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(f.weather == 7);
        // Host ends emission while client local emission is still active: held for 5s, released past 15s ceiling.
        f.rwx = 3;
        f.x1["E"] = "0,1";
        for (int i = 0; i < 5; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(f.weather == 7);
        for (int i = 0; i < 15; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }
        CHECK(f.weather == 3);
    }

    // 3. OFF self-check does NOT false-latch alignDisabled even when stale start/end are out of range;
    //    then ON aligns within deadband/cooldown/cap=3, clamps delta/age, rejects NaN, and resets on wave/solo/drop.
    {
        Fake f;
        defaults(f);
        f.setNum("emalign", 3);
        f.clk.gs = 5000.0;
        f.emActive = 0;
        f.emSnapOk = true;
        f.emSnapRawOn = false;
        f.emSnapValid = true;
        f.emSnapStart = 100.0f; // stale old emission timestamp while OFF
        f.emSnapEnd = 200.0f;
        f.x1["E"] = "0,0";
        Session s(f);
        double rt = 2.0;
        for (int i = 0; i < 3; ++i)
        {
            keepFresh(f, rt += 1.0);
            run(f, s, 1);
        }

        // Now emission #1 turns ON: host is 20s ahead of client -> client shifts start/end earlier (-20s).
        f.emActive = 1;
        f.emSnapRawOn = true;
        f.emSnapStart = 4990.0f; // local since = 10s
        f.emSnapEnd = 5190.0f;
        f.x1["E"] = "1,1,30.0";
        keepFresh(f, rt += 1.0);
        run(f, s, 1);
        CHECK(f.emShiftCalls == 1);
        CHECK(f.lastShiftDelta < -15.0 && f.lastShiftDelta > -25.0);

        // Non-finite elapsed is rejected.
        f.x1["E"] = "1,1,nan";
        f.t += 6.0;
        keepFresh(f, rt += 1.0);
        run(f, s, 1);
        CHECK(f.emShiftCalls == 1);

        // Delta clamp [-120, +120] + cap 3 per wave + cooldown 5s.
        f.x1["E"] = "1,1,500.0";
        f.t += 6.0;
        keepFresh(f, rt += 1.0);
        run(f, s, 1);
        CHECK(f.emShiftCalls == 2);
        CHECK(f.lastShiftDelta >= -120.5 && f.lastShiftDelta <= -119.5);

        f.x1["E"] = "1,1,700.0";
        f.t += 6.0;
        keepFresh(f, rt += 1.0);
        run(f, s, 1);
        CHECK(f.emShiftCalls == 3);

        // 4th attempt in same wave is blocked by emalign=3 cap.
        f.x1["E"] = "1,1,900.0";
        f.t += 6.0;
        keepFresh(f, rt += 1.0);
        run(f, s, 1);
        CHECK(f.emShiftCalls == 3);

        // New wave #2 resets cap -> 4th shift succeeds.
        f.x1["E"] = "1,2,45.0";
        f.emSnapStart = 4995.0f;
        f.emSnapEnd = 5195.0f;
        f.t += 6.0;
        keepFresh(f, rt += 1.0);
        run(f, s, 1);
        CHECK(f.emShiftCalls == 4);
    }

    // 4. ON drift self-check (invalid snapshot while ON) fail-soft disables emalign without shifting.
    {
        Fake f;
        defaults(f);
        f.setNum("emalign", 3);
        f.clk.gs = 5000.0;
        f.emActive = 1;
        f.emSnapOk = true;
        f.emSnapRawOn = true;
        f.emSnapValid = false;
        f.x1["E"] = "1,1,40.0";
        Session s(f);
        double rt = 2.0;
        keepFresh(f, rt += 1.0);
        run(f, s, 1);
        CHECK(f.emShiftCalls == 0);
        // Even if snapshot later claims valid, drift latch remains disabled.
        f.emSnapValid = true;
        f.emSnapStart = 4990.0f;
        f.emSnapEnd = 5190.0f;
        f.t += 6.0;
        keepFresh(f, rt += 1.0);
        run(f, s, 1);
        CHECK(f.emShiftCalls == 0);
    }
}

int main()
{
    tDigestCodec();
    tDigestSetOrder();
    tDigestTracker();
    tDigestTakenStreak();
    tDigestFrGate();
    tDigestViewComparable();
    tDigestSettle();
    tLinkLogic();
    tLink();
    tPeer();
    tPeerLoadingAndIds();
    tManifest();
    tModDetailVariants();
    tManifestSkip();
    tPeerLocalEnd();
    tEmission();
    tEmissionProtect();
    tEmissionCineKeep();
    tEmissionHost();
    tEmissionHygiene();
    tEmissionMirrorAndAlign();
    tWeather();
    tWeatherDoubleEmission();
    tSynctime();
    tSynctimeAhead();
    tSynctimeWtBackGuard();
    tSynctimeStale();
    tClockSlewMath();
    tSynctimeSlew();
    tSynctimeClockInvalid();
    tWeatherConfirmWindow();
    tNoPause();
    tSleepStarter();
    tSleepAllConfirm();
    tSleepOneRefuses();
    tSleepHubFollower();
    tSleepRefused();
    tSleepNoAnswer();
    tSleepFollower();
    tSleepFollowerBusy();
    tSleepFollowerNative();
    tSleepTie();
    tSleepFollowerCancelAndExpire();
    tSleepClockSkew();
    tBeds();
    tHostcfg();
    tHostcfgWatchdog();
    tNet2();
    tClock();
    tC7();
    tBudget();
    tRegressions();
    tClockFields();
    tPlayerNames();
    tTrack10ESession();
    printf(fails ? "FAILED %d\n" : "ALL PASS\n", fails);
    return fails ? 1 : 0;
}
