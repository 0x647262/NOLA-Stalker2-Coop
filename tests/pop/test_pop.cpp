#include "../../src/s2m_pop.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

using namespace s2m_pop;

struct P
{
    V3 at;
    bool alive = true, hidden = false, coll = true, human = true, threat = false, focus = false, inter = true,
         destroyed = false;
    double maxhp = 100;
    std::string cls = "BP_AI_Human_C", name;
    long long uid = 0, proto = 0;
    std::string story, mesh;
    bool nat = false, listed = false, own = false, natstory = false, natNonVendSpawn = false, dynVend = false;
    bool released = false;
};

struct Fake : Env
{
    double t = 0;
    std::map<std::string, double> flags;
    std::map<Id, P> ps;
    std::vector<std::string> logs;
    std::map<std::string, std::string> files;
    Id lp = 1;
    bool hasLp = true;
    bool host = false;
    bool aiOk = true;
    bool coopOn = true;
    int aiFailN = 0; // the next N aiFeatures calls fail
    int pawnsAllCalls = 0;
    int guidCalls = 0;
    std::vector<std::string> calls;
    Body tg, pu;
    std::string wk = "w1";
    std::vector<Cont> conts;
    bool invOpen = false;
    bool traceRan = true, traceHit = true;
    double traceZ = 0;
    std::set<long long> listedUid;
    std::set<long long> vendorUid;
    std::map<Id, long long> inr;
    bool inertOk = true;
    int inOff = 0;
    int humanPawnCalls = 0;
    int hostLinkVal = 1;
    Id interactedId = 0;
    std::vector<std::vector<long long>> blockSyncs;

    int hostLink() override
    {
        return hostLinkVal;
    }
    Id interactedActor() override
    {
        return interactedId;
    }

    void syncBlockUids(const std::vector<long long> &uids) override
    {
        blockSyncs.push_back(uids);
    }

    double now() override
    {
        return t;
    }
    bool coop() override
    {
        return coopOn;
    }
    double flag(const char *n, double d) override
    {
        auto i = flags.find(n);
        return i == flags.end() ? d : i->second;
    }
    bool isHost() override
    {
        return host;
    }
    void log(const std::string &l) override
    {
        logs.push_back(l);
    }
    bool readFile(const char *n, std::string &o) override
    {
        auto i = files.find(n);
        if (i == files.end())
            return false;
        o = i->second;
        return true;
    }
    bool localPawn(Id &id, V3 &at) override
    {
        if (!hasLp)
            return false;
        id = lp;
        at = ps[lp].at;
        return true;
    }
    void pawns(PawnClass c, std::vector<Id> &out) override
    {
        if (c == PawnClass::Humans)
            ++humanPawnCalls;
        if (c == PawnClass::All)
            ++pawnsAllCalls;
        for (auto &kv : ps)
            if (c == PawnClass::All || kv.second.human)
                out.push_back(kv.first);
    }
    bool valid(Id p) override
    {
        return ps.count(p) && !ps[p].destroyed;
    }
    bool alive(Id p) override
    {
        return ps[p].alive;
    }
    bool loc(Id p, V3 &at) override
    {
        at = ps[p].at;
        return true;
    }
    bool hiddenFlag(Id p) override
    {
        return ps[p].hidden;
    }
    bool maxHp(Id p, double &h) override
    {
        h = ps[p].maxhp;
        return true;
    }
    std::string className(Id p) override
    {
        return ps[p].cls;
    }
    std::string shortName(Id p) override
    {
        return ps[p].name;
    }
    std::string meshName(Id p, const char *) override
    {
        return ps.count(p) ? ps[p].mesh : "";
    }
    bool ownBodyBase(Id p) override
    {
        return ps[p].own;
    }
    bool natOwn(Id p) override
    {
        return ps[p].nat;
    }
    bool natOwnNonVendorSpawn(Id p) override
    {
        return ps[p].natNonVendSpawn;
    }
    bool isDynamicVendor(Id p) override
    {
        return ps[p].dynVend;
    }
    bool natListed(Id p) override
    {
        return ps[p].listed;
    }
    bool natListedUid(long long u) override
    {
        return listedUid.count(u) != 0;
    }
    bool natVendorUid(long long u) override
    {
        return vendorUid.count(u) != 0;
    }
    bool natVendorReleased(Id p) override
    {
        return ps[p].released;
    }
    bool natStory(Id p) override
    {
        return ps[p].natstory;
    }
    bool inert(Id p, long long u, bool on) override
    {
        if (!on)
        {
            inOff += (int)inr.erase(p);
            return true;
        }
        if (!inertOk)
            return false;
        if (!inr.count(p) || u)
            inr[p] = u;
        return true;
    }
    bool storyNpc(Id p, std::string &g) override
    {
        g = ps[p].story;
        return !g.empty();
    }
    bool setHidden(Id p, bool h) override
    {
        ps[p].hidden = h;
        return true;
    }
    bool setCollision(Id p, bool c) override
    {
        ps[p].coll = c;
        return true;
    }
    bool setInteractionOff(Id p) override
    {
        ps[p].inter = false;
        return true;
    }
    bool destroyActor(Id p) override
    {
        ps[p].destroyed = true;
        return true;
    }
    bool aiFeatures(bool off, long long m) override
    {
        calls.push_back(std::string(off ? "deact " : "act ") + std::to_string(m));
        if (aiFailN > 0)
        {
            --aiFailN;
            return false;
        }
        return aiOk;
    }
    bool aLife(bool off) override
    {
        calls.push_back(off ? "alife off" : "alife on");
        return aiOk;
    }
    bool inThreat(Id p) override
    {
        return ps[p].threat;
    }
    bool focusIsLocal(Id p) override
    {
        return ps[p].focus;
    }
    bool guid(Id p, long long &u) override
    {
        ++guidCalls;
        u = ps[p].uid;
        return u != 0;
    }
    bool protoId(Id p, long long &i) override
    {
        i = ps[p].proto;
        return i != 0;
    }
    bool killByUid(long long u) override
    {
        calls.push_back("kill " + std::to_string(u));
        return true;
    }
    bool destroyModel(long long u) override
    {
        calls.push_back("destroymodel " + std::to_string(u));
        return true;
    }
    bool despawnDeadAtRadius(double r) override
    {
        calls.push_back("despawn " + std::to_string((long long)r));
        return true;
    }
    Body target() override
    {
        return tg;
    }
    Body puppet() override
    {
        return pu;
    }
    int nv = 1;
    std::set<int> live = {0};
    std::map<int, Body> tgv, puv;
    int bodyViews() override
    {
        return nv;
    }
    bool bodyViewLive(int v) override
    {
        return live.count(v) != 0;
    }
    Body target(int v) override
    {
        return v == 0 ? tg : tgv.count(v) ? tgv[v] : Body{};
    }
    Body puppet(int v) override
    {
        return v == 0 ? pu : puv.count(v) ? puv[v] : Body{};
    }
    bool worldKey(std::string &k) override
    {
        k = wk;
        return true;
    }
    bool worldOpen() override
    {
        return true;
    }
    bool clPending() override
    {
        return false;
    }
    bool inventoryOpen() override
    {
        return invOpen;
    }
    void containers(std::vector<Cont> &o) override
    {
        o = conts;
    }
    bool trace(double, double, double, double, double, double, bool &h, double &z) override
    {
        h = traceHit;
        z = traceZ;
        return traceRan;
    }
    bool simPhysicsOff(Id) override
    {
        return true;
    }
    bool setLoc(Id id, double x, double y, double z) override
    {
        for (auto &c : conts)
            if (c.id == id)
            {
                c.x = x;
                c.y = y;
                c.z = z;
            }
        return true;
    }
};

int fails = 0;
void check(bool c, const char *what)
{
    if (!c)
    {
        std::printf("FAIL %s\n", what);
        fails++;
    }
    else
        std::printf("ok   %s\n", what);
}

bool has(const Fake &f, const std::string &sub)
{
    for (auto &l : f.logs)
        if (l.find(sub) != std::string::npos)
            return true;
    return false;
}

int main(int argc, char **argv)
{
    std::string dir = argc > 1 ? argv[1] : "../../data";
    std::ifstream in(dir + "/s2u_vendor.tsv", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    std::string vtsv = ss.str();

    {
        Fake f;
        init(&f);
        size_t n = loadVendorRows(vtsv);
        check(n == 99, "vendor tsv loads 99 rows");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["alifekeepnat"] = 0;
        f.files["s2u_vendor.tsv"] = vtsv;
        f.ps[1] = P();
        f.ps[1].at = {0, 0, 0};
        f.ps[1].name = "BP_Player";
        P far;
        far.at = {900000, 900000, 0};
        far.name = "Far_1";
        far.cls = "BP_AI_Human_C";
        far.maxhp = 100;
        P hub;
        hub.at = {421180, 412370, 0};
        hub.name = "Hub_1";
        P own;
        own.at = {5, 5, 0};
        own.own = true;
        own.name = "Own_1";
        P dog;
        dog.at = {800000, 800000, 0};
        dog.name = "Dog_1";
        dog.cls = "BP_AI_Dog_C";
        dog.maxhp = 150;
        dog.threat = true;
        dog.uid = 777;
        f.ps[2] = far;
        f.ps[3] = hub;
        f.ps[4] = own;
        f.ps[5] = dog;
        init(&f);
        tick1000();
        check(f.calls.empty(), "first beat does nothing (beat%2)");
        tick1000();
        check(f.calls.size() >= 2 && f.calls[0] == "deact 203647" && f.calls[1] == "alife off", "AI features off once");
        check(has(f, "pop.alife act=disable ok=1 ai_ok=1 alife_ok=1 mask=203647"), "log disable");
        check(f.ps[2].hidden && !f.ps[2].coll, "far NPC hidden, no collision");
        check(!f.ps[3].hidden, "hub NPC kept");
        check(!f.ps[4].hidden, "own body untouched");
        check(isHiddenLocal(2) && !isHiddenLocal(3), "hidden set");
        check(has(f, "pop.alife act=hide hidden=2 alive_local=3 total_hidden=2 classes=BP_AI_Human_C,BP_AI_Dog_C"),
              "hide log");
        check(has(f, "pop.hidnpc ok=1 act=kill cmd=XKillNpcByUID uid=777 why=threat dist_cm=1131371 maxhp=150 "
                     "actor=Dog_1 n=1"),
              "hidnpc kill log");
        check(f.calls.size() == 3 && f.calls[2] == "kill 777", "hidnpc killed by uid");
        f.t = 2;
        tick1000();
        tick1000();
        check(f.calls.size() == 3, "hidnpc retry waits 5 s");
        f.t = 10;
        tick1000();
        tick1000();
        check(f.calls.size() == 4 && f.calls[3] == "destroymodel 777", "hidnpc second try uses the other call");
        f.t = 20;
        tick1000();
        tick1000();
        check(f.calls.size() == 4, "hidnpc stops after 2 tries");
        check(has(f, "pop.hidnpc act=giveup uid=777 tries=2"), "give up log");
        f.ps[2].alive = false;
        f.ps[2].hidden = false;
        f.t = 30;
        tick1000();
        tick1000();
        check(f.ps[2].hidden, "dead hidden NPC stays hidden");
        check(has(f, "pop.alife act=rehide_dead actor=Far_1 n=1"), "dead rehide log");
        f.flags["alifeoff"] = 0;
        f.t = 40;
        tick1000();
        tick1000();
        check(f.calls.size() == 6 && f.calls[4] == "act 4194303", "AI back on");
        check(!f.ps[5].hidden && f.ps[5].coll, "NPCs shown again");
        check(has(f, "pop.alife act=enable ok=1 ai_ok=1 alife_ok=1 mask=203647 shown=3"), "log enable");
        check(f.inr.empty(), "AI back on: no NPC left inert");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["alifekeepnat"] = 0;
        f.ps[1] = P();
        f.ps[1].at = {0, 0, 0};
        f.ps[1].name = "BP_Player";
        P st;
        st.at = {3000, 0, 0};
        st.name = "Bandit_Story";
        st.threat = true;
        st.uid = 501;
        st.story = "CF5DB084";
        P calm;
        calm.at = {900000, 900000, 0};
        calm.name = "Calm_1";
        calm.uid = 502;
        P nou;
        nou.at = {4000, 0, 0};
        nou.name = "NoUid_1";
        nou.threat = true;
        nou.cls = "BP_AI_Poltergeist_C";
        P boss;
        boss.at = {5000, 0, 0};
        boss.name = "Boss_1";
        boss.maxhp = 9000;
        boss.uid = 504;
        boss.threat = true;
        P lst;
        lst.at = {6000, 0, 0};
        lst.name = "Listed_1";
        lst.uid = 505;
        lst.threat = true;
        P hub;
        hub.at = {421180, 412370, 0};
        hub.name = "Hub_1";
        hub.uid = 506;
        hub.threat = true;
        P own;
        own.at = {5, 5, 0};
        own.nat = true;
        own.name = "Copy_1";
        own.uid = 507;
        own.threat = true;
        f.ps[2] = st;
        f.ps[3] = calm;
        f.ps[4] = nou;
        f.ps[5] = boss;
        f.ps[6] = lst;
        f.ps[7] = hub;
        f.ps[8] = own;
        f.listedUid.insert(505);
        init(&f);
        tick1000();
        tick1000();
        check(f.inr.count(2) && f.inr[2] == 501, "story NPC in combat is inert (uid passed)");
        check(f.inr.count(3) && f.inr[3] == 502, "calm hidden NPC is inert too");
        check(f.inr.count(4) && f.inr[4] == 0, "no-uid NPC (poltergeist) is inert without uid");
        check(f.inr.count(5) && f.inr.count(6), "boss and host-listed hidden NPCs are inert");
        check(!f.inr.count(7) && !f.inr.count(8) && !f.inr.count(1),
              "kept hub NPC, native copy and local player never inert");
        bool killSafe = false;
        for (auto &c : f.calls)
            if (c == "kill 501" || c == "destroymodel 501" || c == "kill 505" || c == "kill 504")
                killSafe = true;
        check(!killSafe, "story, listed and boss NPCs are not killed");
        check(has(f, "pop.inert cat=story uid=501 actor=Bandit_Story cls=BP_AI_Human_C choice=CF5DB084"),
              "story inert log");
        check(has(f, "pop.hidnpc act=skip cat=story why=story_npc uid=501 actor=Bandit_Story keep=hidden_inert "
                     "choice=CF5DB084"),
              "story hidnpc log");
        check(has(f, "pop.inert cat=no_uid uid=0 actor=NoUid_1 cls=BP_AI_Poltergeist_C"), "no-uid inert log");
        size_t n = f.logs.size();
        f.t = 2;
        tick1000();
        tick1000();
        int again = 0;
        for (size_t i = n; i < f.logs.size(); ++i)
            if (f.logs[i].find("pop.inert ") != std::string::npos)
                again++;
        check(again == 0, "inert log once per NPC");
        f.ps[2].alive = false;
        f.ps[3].nat = true;
        f.t = 4;
        tick1000();
        tick1000();
        check(!f.inr.count(2), "dead NPC dropped from inert set");
        check(!f.inr.count(3), "NPC adopted as copy leaves the inert set");
        f.ps.erase(4);
        f.t = 6;
        tick1000();
        tick1000();
        check(!f.inr.count(4) && f.inr.count(5), "gone NPC leaves the inert set, the others stay");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["clinert"] = 0;
        f.ps[1] = P();
        f.ps[1].at = {0, 0, 0};
        f.ps[1].name = "BP_Player";
        P st;
        st.at = {3000, 0, 0};
        st.name = "Bandit_Story";
        st.threat = true;
        st.uid = 501;
        st.story = "CF5DB084";
        f.ps[2] = st;
        init(&f);
        tick1000();
        tick1000();
        check(f.inr.empty(), "clinert=0: nothing inert");
        check(f.ps[2].hidden, "clinert=0: still hidden");
        check(has(f, "cat=story") && has(f, "keep=hidden_only"), "clinert=0: story NPC only hidden (old behaviour)");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["alifekeepnat"] = 0;
        f.ps[1] = P();
        f.ps[1].at = {0, 0, 0};
        f.ps[1].name = "BP_Player";
        P qg;
        qg.at = {3000, 0, 0};
        qg.name = "Quest_Pseudogiant";
        qg.cls = "BP_AI_Pseudogiant_C";
        qg.maxhp = 2500;
        qg.uid = 701;
        qg.natstory = true;
        P rel;
        rel.at = {4000, 0, 0};
        rel.name = "Hermann";
        rel.uid = 702;
        rel.listed = true;
        P storyMut;
        storyMut.at = {5000, 0, 0};
        storyMut.name = "Quest_Mutant";
        storyMut.cls = "BP_AI_Burer_C";
        storyMut.maxhp = 400;
        storyMut.uid = 703;
        storyMut.story = "1843DCC1";
        P commonMut;
        commonMut.at = {6000, 0, 0};
        commonMut.name = "Common_Burer";
        commonMut.cls = "BP_AI_Burer_C";
        commonMut.maxhp = 400;
        commonMut.uid = 704;
        f.ps[2] = qg;
        f.ps[3] = rel;
        f.ps[4] = storyMut;
        f.ps[5] = commonMut;
        init(&f);
        tick1000();
        tick1000();
        check(!f.ps[2].hidden && !f.inr.count(2), "quest-guid mutant stays visible and never inert");
        check(!f.ps[3].hidden && !f.inr.count(3), "released stay-visible story actor is never hidden");
        bool killed = false;
        for (auto &c : f.calls)
            if (c.find("701") != std::string::npos || c.find("702") != std::string::npos ||
                c.find("703") != std::string::npos)
                killed = true;
        check(!killed, "quest mutant, released story actor and story mutant are never killed");
        bool blocked = false;
        for (auto &b : f.blockSyncs)
            for (auto u : b)
                if (u == 701 || u == 703)
                    blocked = true;
        check(!blocked, "quest-guid mutants never enter the common block set");
        check(!has(f, "cat=common uid=703") && !has(f, "cat=common uid=701"),
              "quest-guid mutants are never classified as common");
        check(f.ps[4].hidden && f.inr.count(4), "a story mutant is still hidden by the old offscreen rule");
        bool common = false;
        for (auto &b : f.blockSyncs)
            for (auto u : b)
                if (u == 704)
                    common = true;
        check(common, "an untagged mutant is still common and blocked");
        check(has(f, "pop.inert cat=story uid=703 actor=Quest_Mutant cls=BP_AI_Burer_C choice=1843DCC1"),
              "the story mutant classifies as story, not common");
    }

    {
        // A host-flagged vendor that lost its table row to a nearer NPC (a
        // bartender 4.1 m from the anchor) is neither hidden nor inerted; once
        // the flag arrives after a hide it is shown again with collision.
        Fake f;
        f.flags["alifeoff"] = 1;
        f.ps[1] = P();
        f.ps[1].at = {0, 0, 0};
        f.ps[1].name = "BP_Player";
        P ed;
        ed.at = {300000, 0, 0};
        ed.name = "Bartender_Ed";
        ed.uid = 670;
        P late;
        late.at = {310000, 0, 0};
        late.name = "Vendor_Late";
        late.uid = 671;
        f.ps[2] = ed;
        f.ps[3] = late;
        f.vendorUid.insert(670);
        init(&f);
        tick1000();
        tick1000();
        check(!f.ps[2].hidden && f.ps[2].coll && !f.inr.count(2), "a host-flagged vendor is never hidden or inerted");
        check(f.ps[3].hidden && !f.ps[3].coll, "an unflagged far NPC is hidden");
        f.vendorUid.insert(671);
        for (int i = 0; i < 12; ++i)
        {
            f.t += 0.6;
            tick1000();
        }
        check(!f.ps[3].hidden && f.ps[3].coll && !f.inr.count(3),
              "a vendor flagged after the hide is shown again with collision");
    }

    {
        // The host-vendor keep costs a reflected GetGUID per actor: only a client holds vendor rows, and it asks
        // once per second per actor, not once per pass.
        Fake f;
        f.host = true;
        f.flags["alifeoff"] = 1;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        P farNpc;
        farNpc.at = {300000, 0, 0};
        farNpc.name = "Bartender_Ed";
        farNpc.uid = 670;
        f.ps[2] = farNpc;
        f.vendorUid.insert(670);
        init(&f);
        tickAlifeFast();
        tickAlifeFast();
        tickAlifeFast();
        check(f.ps[2].hidden, "host: the client-side vendor-row keep does not apply");
        Fake c;
        c.flags["alifeoff"] = 1;
        c.ps[1] = P();
        c.ps[1].name = "BP_Player";
        P cfar;
        cfar.at = {300000, 0, 0};
        cfar.name = "Merc_Far";
        cfar.uid = 671;
        c.ps[2] = cfar;
        init(&c);
        c.t = 10;
        for (int i = 0; i < 4; ++i)
        {
            c.t += 0.25;
            tickAlifeFast();
        }
        check(c.ps[2].hidden, "client: an unflagged far NPC is hidden");
        const int within = c.guidCalls;
        c.t = 10.0 + 0.25 * 4;
        for (int i = 0; i < 8; ++i)
        {
            c.t += 0.1;
            tickAlifeFast();
        }
        check(c.guidCalls - within <= 2 * 2,
              "client: the vendor-flag lookup repeats about once a second per actor, not every pass");
        c.vendorUid.insert(671);
        c.t += 1.2;
        tickAlifeFast();
        check(!c.ps[2].hidden && c.ps[2].coll, "client: a vendor flagged later is shown within a second");
    }

    {
        // Leaving co-op after a failed disable: the enable must still be delivered and retried through the 250 ms
        // path, the unhide sweep runs once, and a retry that lands clears the pending state.
        Fake f;
        f.flags["alifeoff"] = 1;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        P farNpc;
        farNpc.at = {300000, 0, 0};
        farNpc.name = "Merc_Far";
        farNpc.uid = 801;
        f.ps[2] = farNpc;
        init(&f);
        f.t = 1;
        tickAlifeFast();
        check(has(f, "pop.alife act=disable ok=1") && f.ps[2].hidden, "co-op on: AI off and the far NPC is hidden");
        f.coopOn = false;
        f.aiFailN = 2;
        f.calls.clear();
        const int sweepBase = f.pawnsAllCalls;
        f.t = 2;
        tickAlifeFast();
        check(has(f, "pop.alife ok=0 why=cmd_failed") && !has(f, "act=enable"),
              "left co-op: a failed enable is reported, not swallowed");
        const size_t callsAfterFirst = f.calls.size();
        f.t = 2.3;
        tickAlifeFast();
        check(f.calls.size() == callsAfterFirst, "left co-op: retries are throttled to about one a second");
        f.t = 3.1;
        tickAlifeFast();
        check(!has(f, "act=enable"), "left co-op: the second failure still has not enabled");
        f.t = 4.2;
        tickAlifeFast();
        check(has(f, "pop.alife act=enable ok=1"), "left co-op: the retry lands once the engine accepts it");
        check(!f.ps[2].hidden && f.ps[2].coll, "left co-op: the hidden NPC is shown again");
        check(f.pawnsAllCalls - sweepBase >= 1, "left co-op: the unhide sweep ran");
        const size_t callsDone = f.calls.size();
        f.t = 6;
        tickAlifeFast();
        tickAlifeFast();
        check(f.calls.size() == callsDone, "left co-op: nothing is retried after the enable landed");
    }

    {
        // The unhide sweep walks every pawn once per episode, not once per retry.
        Fake f;
        f.flags["alifeoff"] = 1;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        init(&f);
        f.t = 1;
        tickAlifeFast();
        f.coopOn = false;
        f.aiFailN = 3;
        const int base = f.pawnsAllCalls;
        for (int i = 0; i < 5; ++i)
        {
            f.t = 2 + i * 1.1;
            tickAlifeFast();
        }
        check(has(f, "pop.alife act=enable ok=1"), "sweep: the enable landed after three failures");
        int sweeps = 0;
        for (auto &l : f.logs)
            sweeps += l.find("act=enable") != std::string::npos;
        check(sweeps == 1, "sweep: the enable is logged once");
        // Each tick also lists pawns for the maintenance pass only while co-op is on; here it is off.
        check(f.pawnsAllCalls - base == 1, "sweep: every pawn is walked once across the retries");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.inertOk = false;
        f.ps[1] = P();
        f.ps[1].at = {0, 0, 0};
        f.ps[1].name = "BP_Player";
        P st;
        st.at = {3000, 0, 0};
        st.name = "Bandit_Story";
        st.uid = 501;
        st.story = "CF5DB084";
        f.ps[2] = st;
        init(&f);
        tick1000();
        tick1000();
        check(!has(f, "pop.inert "), "native refused (host or flag off): no inert log");
        f.inertOk = true;
        f.t = 2;
        tick1000();
        tick1000();
        check(f.inr.count(2) && has(f, "pop.inert cat=story uid=501 actor=Bandit_Story"),
              "inert retried once native accepts");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["alifekeepnat"] = 0;
        f.ps[1] = P();
        f.ps[1].at = {0, 0, 0};
        f.ps[1].name = "BP_Player";
        P q;
        q.at = {3000, 0, 0};
        q.name = "Bandit_Quest";
        q.uid = 601;
        P pl;
        pl.at = {4000, 0, 0};
        pl.name = "Pool_1";
        pl.uid = 602;
        P re;
        re.at = {5000, 0, 0};
        re.name = "Reused_1";
        re.uid = 603;
        P hub;
        hub.at = {421180, 412370, 0};
        hub.name = "Hub_1";
        hub.uid = 604;
        f.ps[2] = q;
        f.ps[3] = pl;
        f.ps[4] = re;
        f.ps[5] = hub;
        init(&f);
        tick1000();
        tick1000();
        check(f.ps[2].hidden && !f.ps[2].coll && f.inr.count(2),
              "npcvis: quest NPC hidden, no collision, inert on first sight");
        check(!has(f, "pop.npcvis"), "npcvis: no re-hide log on first sight");
        f.ps[2].hidden = false;
        f.ps[2].coll = true;
        f.ps[3].at = {50, 50, 0};
        f.ps[3].hidden = false;
        f.ps[4].uid = 699;
        f.ps[4].hidden = false;
        f.t = 2;
        tick1000();
        tick1000();
        check(f.ps[2].hidden && !f.ps[2].coll && f.inr.count(2),
              "npcvis: NPC unhidden by the game is hidden again, collision off, still inert");
        check(has(f, "pop.npcvis why=unhidden uid=601 prev_uid=601 actor=Bandit_Quest cls=BP_AI_Human_C n=1"),
              "npcvis: unhidden log");
        check(f.ps[4].hidden && f.inr.count(4) && f.inr[4] == 699 &&
                  has(f, "pop.npcvis why=new_uid uid=699 prev_uid=603 actor=Reused_1 cls=BP_AI_Human_C"),
              "npcvis: actor reused for a new unit is hidden again and inert with the new uid");
        auto hasPoolVis = [&] {
            for (auto &l : f.logs)
                if (l.find("pop.npcvis ") != std::string::npos && l.find("actor=Pool_1") != std::string::npos)
                    return true;
            return false;
        };
        check(!f.ps[3].hidden && !hasPoolVis(), "npcvis: actor parked at the pool is left alone");
        f.ps[3].at = {7000, 0, 0};
        f.t = 4;
        tick1000();
        tick1000();
        check(f.ps[3].hidden && !f.ps[3].coll &&
                  has(f, "pop.npcvis why=left_pool uid=602 prev_uid=602 actor=Pool_1 cls=BP_AI_Human_C"),
              "npcvis: actor back from the pool is hidden again");
        check(!f.ps[5].hidden && f.ps[5].coll, "npcvis: kept hub NPC stays visible");
        size_t n = f.logs.size();
        f.t = 6;
        tick1000();
        tick1000();
        int again = 0;
        for (size_t i = n; i < f.logs.size(); ++i)
            if (f.logs[i].find("pop.npcvis") != std::string::npos)
                again++;
        check(again == 0, "npcvis: stable hidden NPCs give no more logs");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["npcvis"] = 0;
        f.ps[1] = P();
        f.ps[1].at = {0, 0, 0};
        f.ps[1].name = "BP_Player";
        P q;
        q.at = {3000, 0, 0};
        q.name = "Bandit_Quest";
        q.uid = 601;
        f.ps[2] = q;
        init(&f);
        tick1000();
        tick1000();
        f.ps[2].hidden = false;
        f.ps[2].coll = true;
        f.t = 2;
        tick1000();
        tick1000();
        check(!f.ps[2].hidden && f.ps[2].coll && !has(f, "pop.npcvis"),
              "npcvis=0: old behaviour, an unhidden NPC stays visible");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.aiOk = false;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        init(&f);
        for (int i = 0; i < 8; ++i)
            tick1000();
        check(has(f, "pop.alife ok=0 why=cmd_failed ai_ok=0 alife_ok=0 tries=1") && !has(f, "act=disable"),
              "failed calls retried, no disable");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["vendmir"] = 1;
        f.flags["alifekeephubs"] = 0;
        f.flags["alifekeepquest"] = 0;
        f.files["s2u_vendor.tsv"] = vtsv;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        P v1;
        v1.at = {664295, 618840, 287};
        v1.name = "Vend_near";
        P v2;
        v2.at = {667295, 618840, 287};
        v2.name = "Vend_far";
        P x;
        x.at = {10, 10, 0};
        x.name = "Rnd";
        f.ps[2] = v1;
        f.ps[3] = v2;
        f.ps[4] = x;
        init(&f);
        tick1000();
        tick1000();
        check(!f.ps[2].hidden, "nearest NPC to a vendor row is kept (vendone)");
        check(f.ps[3].hidden, "second NPC near the same row hidden");
        check(f.ps[4].hidden, "other NPC hidden");
        check(isVendor(2) && !isVendor(3), "isVendor");
        f.host = true;
        check(vendSkip(2) && !vendSkip(4), "host vendSkip");
        check(has(f, "pop.vend_skip why=vendor kind=bartender obj=BanditPonuryj dist_cm=0 x=664295 y=618840 z=287"),
              "vendSkip log");
        check(has(f, "pop.vend_load ok=1 rows=99"), "vend rows log");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["alifekeepnat"] = 0;
        f.flags["vendmir"] = 1;
        f.flags["alifekeephubs"] = 1;
        f.flags["alifekeepquest"] = 1;
        f.files["s2u_vendor.tsv"] = vtsv;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        P v1;
        v1.at = {664295, 618840, 287};
        v1.name = "Vend_near";
        P m;
        m.at = {664295, 618840, 287};
        m.name = "Bloodsucker_local";
        m.cls = "BP_AI_Bloodsucker_C";
        m.human = false;
        f.ps[2] = v1;
        f.ps[3] = m;
        init(&f);
        tick1000();
        tick1000();
        check(!f.ps[2].hidden && f.ps[2].coll, "keep zone still keeps the local human");
        check(f.ps[3].hidden && !f.ps[3].coll, "keep zone no longer keeps a local mutant");
    }

    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["vendmir"] = 1;
        f.files["s2u_vendor.tsv"] = vtsv;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        P v1;
        v1.at = {664295, 618840, 287};
        v1.name = "Vend_near";
        P hub;
        hub.at = {430180, 412370, 0};
        hub.name = "Hub_1";
        P tr;
        tr.at = {664295, 619840, 287};
        tr.name = "Town_1";
        f.ps[2] = v1;
        f.ps[3] = hub;
        f.ps[4] = tr;
        init(&f);
        tick1000();
        tick1000();
        check(!f.ps[2].hidden && f.ps[2].coll, "alifekeepnat=1: the vendor stays local");
        check(f.ps[3].hidden && !f.ps[3].coll, "alifekeepnat=1: a local hub human is hidden like everywhere else");
        check(f.ps[4].hidden && !f.ps[4].coll, "alifekeepnat=1: a local human near a trade place is hidden");
    }

    {
        Fake f;
        f.flags["orphsweep"] = 1;
        f.flags["orphrm"] = 3;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        f.ps[1].human = false;
        P t;
        t.maxhp = 5000;
        t.uid = 900;
        t.proto = 55;
        t.name = "Tgt_A";
        t.at = {1000, 1000, 0};
        f.ps[10] = t;
        f.tg.ok = true;
        f.tg.pawn = 10;
        f.tg.hasUid = true;
        f.tg.uid = 900;
        P o;
        o.maxhp = 5000;
        o.uid = 900;
        o.proto = 55;
        o.name = "Tgt_B";
        o.at = {2000, 2000, 0};
        f.ps[11] = o;
        P r;
        r.maxhp = 100;
        r.uid = 5;
        r.proto = 8;
        r.name = "Real_1";
        r.at = {3000, 3000, 0};
        f.ps[12] = r;
        init(&f);
        f.t = 1;
        tick1000();
        check(has(f, "pop.orphan act=register kind=target actor=Tgt_A uid=900 proto=55"), "adopted body registered");
        check(f.ps[11].hidden && !f.ps[11].coll && !f.ps[11].inter, "orphan hidden, no collision, no interaction");
        check(has(f, "pop.orphan act=sweep kind=target why=guid_900 alive=1 maxhp=5000 dist_cm=2828 actor=Tgt_B "
                     "hidden=1 nocoll=1 nointer=1 alife_act=hide_only alife_why=adopted_body uid=900"),
              "orphan log");
        check(!f.ps[10].hidden && !f.ps[12].hidden, "adopted and real NPC untouched");
        f.t = 17;
        P o2;
        o2.maxhp = 5000;
        o2.uid = 900;
        o2.proto = 55;
        o2.name = "Tgt_C";
        o2.at = {2500, 2500, 0};
        f.ps[13] = o2;
        tick1000();
        check(f.ps[13].hidden, "second orphan with the same guid hidden");
        bool noRemove = true;
        for (auto &c : f.calls)
            if (c.find("destroymodel 900") != std::string::npos)
                noRemove = false;
        check(noRemove, "adopted guid never removed from A-Life");
        P o3;
        o3.maxhp = 5000;
        o3.uid = 900;
        o3.name = "Tgt_D";
        o3.at = {2500, 2600, 0};
        f.ps[14] = o3;
        f.flags["orphsweep"] = 2;
        f.t = 25;
        tick1000();
        check(!f.ps[14].hidden && has(f, "dry_run=1 plan=hide_nocoll_nointer_alife uid=900"), "dry run does not hide");
    }

    {
        Fake f;
        f.flags["orphsweep"] = 1;
        f.flags["orphrm"] = 3;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        f.ps[1].human = false;
        P t;
        t.maxhp = 5000;
        t.uid = 900;
        t.proto = 55;
        t.name = "Tgt_A";
        t.at = {1000, 1000, 0};
        f.ps[10] = t;
        f.tg.ok = true;
        f.tg.pawn = 10;
        f.tg.hasUid = true;
        f.tg.uid = 900;
        P o;
        o.maxhp = 5000;
        o.uid = 901;
        o.proto = 55;
        o.name = "Tgt_E";
        o.at = {2000, 2000, 0};
        f.ps[11] = o;
        init(&f);
        f.t = 1;
        tick1000();
        check(!f.ps[11].hidden, "unknown guid and prototype not yet proven: not ours");
        f.ps[11].uid = 900;
        f.t = 20;
        tick1000();
        check(f.ps[11].hidden, "orphan sharing the adopted guid is hidden");
        check(has(f, "alife_act=hide_only alife_why=adopted_body uid=900"), "adopted guid protected from removal");
    }

    {
        Fake f;
        f.flags["orphsweep"] = 1;
        f.flags["orphrm"] = 3;
        f.nv = 4;
        f.live = {0, 1, 2};
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        f.ps[1].human = false;
        P t;
        t.maxhp = 5000;
        t.uid = 900;
        t.proto = 55;
        t.name = "Tgt_A";
        t.at = {1000, 1000, 0};
        f.ps[10] = t;
        f.tg.ok = true;
        f.tg.pawn = 10;
        f.tg.hasUid = true;
        f.tg.uid = 900;
        P t2 = t;
        t2.uid = 920;
        t2.name = "Tgt_V1";
        t2.at = {1500, 1500, 0};
        f.ps[20] = t2;
        f.tgv[1].ok = true;
        f.tgv[1].pawn = 20;
        f.tgv[1].hasUid = true;
        f.tgv[1].uid = 920;
        P p0;
        p0.maxhp = 100000;
        p0.uid = 950;
        p0.name = "Pup_V0";
        p0.at = {1200, 1200, 0};
        f.ps[30] = p0;
        f.pu.ok = true;
        f.pu.pawn = 30;
        f.pu.hasUid = true;
        f.pu.uid = 950;
        P p1 = p0;
        p1.uid = 960;
        p1.name = "Pup_V1";
        p1.at = {1300, 1300, 0};
        f.ps[31] = p1;
        f.puv[1].ok = true;
        f.puv[1].pawn = 31;
        f.puv[1].hasUid = true;
        f.puv[1].uid = 960;
        P o;
        o.maxhp = 5000;
        o.uid = 920;
        o.proto = 55;
        o.name = "Tgt_V1_orf";
        o.at = {2000, 2000, 0};
        f.ps[21] = o;
        P po = p0;
        po.uid = 960;
        po.name = "Pup_V1_orf";
        po.at = {2200, 2200, 0};
        f.ps[32] = po;
        init(&f);
        f.t = 1;
        tick1000();
        check(has(f, "pop.orphan act=register kind=target actor=Tgt_V1 uid=920"), "view 1 target registered");
        check(has(f, "pop.orphan act=register kind=puppet actor=Pup_V1 uid=960"), "view 1 puppet registered");
        check(!f.ps[10].hidden && !f.ps[20].hidden && !f.ps[30].hidden && !f.ps[31].hidden,
              "every view's bodies untouched");
        check(f.ps[21].hidden, "orphan of view 1's target hidden");
        check(!f.ps[32].hidden, "puppet orphans wait while view 2 has no puppet");
        f.live = {0, 1};
        f.t = 10;
        tick1000();
        check(f.ps[32].hidden, "puppet orphan hidden once every live view holds a puppet");
    }

    {
        Fake f;
        f.t = 100;
        init(&f);
        QGuard g;
        QSense s;
        s.pawn = 7;
        QRes r = qgDead(g, s, true);
        check(!r.skip, "alive and no guard: send");
        s.alive = false;
        r = qgDead(g, s, true);
        check(r.skip && r.dropPending && has(f, "pop.qdead act=hold why=dead"), "dead: skip + drop");
        s.alive = true;
        s.pawn = 8;
        f.t = 104;
        r = qgDead(g, s, true);
        check(!r.skip && r.rebase && has(f, "pop.qdead act=resume why=new_pawn rebase=1 dur_s=4"), "new pawn: rebase");
        s.pawn = 9;
        s.lifeDown = true;
        r = qgDead(g, s, false);
        check(r.skip && has(f, "pop.qdead act=hold why=downed"), "downed");
        s.lifeDown = false;
        f.t = 110;
        r = qgDead(g, s, false);
        check(r.skip, "standing again: wait qmset");
        f.t = 114;
        r = qgDead(g, s, false);
        check(!r.skip && has(f, "pop.qdead act=resume why=stood_up rebase=0 dur_s=10"), "released after qmset");
    }

    {
        // A pawn that reads dead while a god hold keeps it unkillable gets 0.2 s before the guard latches.
        Fake f;
        f.t = 100;
        init(&f);
        QGuard g;
        QSense s;
        s.pawn = 7;
        s.hasHp = true;
        s.hp = 0;
        s.godHeld = true;
        QRes r = qgDead(g, s, true);
        check(r.skip && !r.dropPending && !g.active, "god held, hp 0 blip: skip, nothing latched");
        f.t = 100.15;
        r = qgDead(g, s, true);
        check(r.skip && !r.dropPending && !g.active, "god held, hp 0 inside 0.2 s: still no latch");
        s.hp = 50;
        f.t = 100.2;
        r = qgDead(g, s, true);
        check(!r.skip && !g.active && !has(f, "pop.qdead"), "blip over: counts are sent again, no guard");
        s.hp = 0;
        f.t = 200;
        r = qgDead(g, s, true);
        check(r.skip && !r.dropPending && !g.active, "a second blip gets its own 0.2 s");
        f.t = 200.3;
        r = qgDead(g, s, true);
        check(r.skip && r.dropPending && g.active && g.dead && has(f, "pop.qdead act=hold why=dead"),
              "god held, hp 0 past 0.2 s: dead latch with pending counts dropped");
    }

    {
        Fake f;
        f.t = 300;
        init(&f);
        QGuard g;
        QSense s;
        s.pawn = 7;
        s.hasHp = true;
        s.hp = 0;
        s.godHeld = true;
        s.ndDead = true;
        QRes r = qgDead(g, s, true);
        check(r.skip && r.dropPending && g.active && g.dead, "a nat-reported death skips the god grace");

        QGuard h;
        QSense t;
        t.pawn = 7;
        t.alive = false;
        t.godHeld = false;
        r = qgDead(h, t, true);
        check(r.skip && r.dropPending && h.active, "dead without a god hold latches at once");

        QGuard p;
        QSense u;
        u.pawn = 7;
        u.hasHp = true;
        u.hp = 0;
        u.godHeld = true;
        f.t = 400;
        qgDead(p, u, true);
        f.t = 400.1;
        qgDead(p, u, true);
        u.pawn = 8;
        f.t = 400.3;
        r = qgDead(p, u, true);
        check(r.skip && !r.dropPending && !p.active, "a new pawn gets a fresh god grace");
        f.t = 400.4;
        u.pawn = 7;
        r = qgDead(p, u, true);
        check(r.skip && !r.dropPending && !p.active, "swapping back starts the allowance over too");
    }

    {
        Fake f;
        f.t = 0;
        f.ps[1] = P();
        f.ps[1].at = {0, 0, 1000};
        f.ps[1].name = "BP_Player";
        f.conts.push_back({50, 100, 100, 990});
        init(&f);
        f.invOpen = true;
        tick1000();
        f.invOpen = false;
        f.conts.push_back({51, 200, 200, 300});
        f.traceHit = true;
        f.traceZ = 920;
        f.t = 2;
        tick1000();
        check(has(f, "pop.qfall ok=1 phys_off=1 why=inventory how=trace_floor drop_cm=700 z_cm=925 mesh=? n=1"),
              "qfall fix log");
        check(f.conts[1].z == 925, "container put back on the ground");
        f.t = 3;
        tick1000();
        size_t c = 0;
        for (auto &l : f.logs)
            if (l.find("pop.qfall") != std::string::npos)
                c++;
        check(c == 1, "container fixed once while it rests");
        f.t = 20;
        tick1000();
        qfArm("teste");
    }

    // H1.5c: orphSweep skips Pawns scan when idle & stationary, triggers on >1500 cm move or >=15s idle
    {
        Fake f;
        f.flags["orphsweep"] = 1;
        f.flags["orphrm"] = 3;
        f.flags["orphsec"] = 5;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        f.ps[1].human = false;
        f.ps[1].at = {0, 0, 0};
        P t;
        t.maxhp = 5000;
        t.uid = 900;
        t.proto = 55;
        t.name = "Tgt_A";
        t.at = {1000, 1000, 0};
        f.ps[10] = t;
        f.tg.ok = true;
        f.tg.pawn = 10;
        f.tg.hasUid = true;
        f.tg.uid = 900;
        init(&f);
        f.t = 1;
        tick1000();
        check(f.humanPawnCalls == 1, "H1.5c initial sweep scans Humans once");

        P o1;
        o1.maxhp = 5000;
        o1.uid = 900;
        o1.proto = 55;
        o1.name = "Tgt_Idle";
        o1.at = {2000, 2000, 0};
        f.ps[11] = o1;
        f.t = 7;
        tick1000();
        check(f.humanPawnCalls == 1 && !f.ps[11].hidden,
              "H1.5c stationary player with no state change skips Humans scan at +6s");

        // Small move (<= 1500 cm) still skips
        f.ps[1].at = {1000, 0, 0};
        f.t = 8;
        tick1000();
        check(f.humanPawnCalls == 1 && !f.ps[11].hidden, "H1.5c <=1500 cm move still skips Humans scan");

        // Move > 1500 cm from last sweep origin (0,0) -> immediate sweep!
        f.ps[1].at = {1600, 0, 0};
        f.t = 9;
        tick1000();
        check(f.humanPawnCalls == 2 && f.ps[11].hidden, "H1.5c >1500 cm move triggers immediate sweep before 15s idle");

        // Idle fallback after >= 15.0 s on stationary player
        P o2;
        o2.maxhp = 5000;
        o2.uid = 900;
        o2.proto = 55;
        o2.name = "Tgt_Idle2";
        o2.at = {2100, 2000, 0};
        f.ps[12] = o2;
        f.t = 15;
        tick1000();
        check(f.humanPawnCalls == 2 && !f.ps[12].hidden, "H1.5c <15s stationary skips Humans scan");
        f.t = 24;
        tick1000();
        check(f.humanPawnCalls == 3 && f.ps[12].hidden, "H1.5c >=15s stationary triggers idle fallback sweep");
    }

    // 9D-#3a: Post-load new_local_pawn grace window delays alife hide/inert, while natOwn restores collision only if
    // visible
    {
        Fake f;
        f.flags["alifeoff"] = 1;
        f.flags["alifekeepnat"] = 0;
        f.flags["alifeloadgrace"] = 4;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player_1";
        f.ps[1].at = {0, 0, 0};
        P pre;
        pre.at = {900000, 900000, 0};
        pre.name = "Pre_NPC";
        f.ps[2] = pre;
        P natHid;
        natHid.at = {905000, 905000, 0};
        natHid.name = "NatHid_NPC";
        f.ps[3] = natHid;
        P ownHid;
        ownHid.at = {906000, 906000, 0};
        ownHid.name = "OwnHid_NPC";
        f.ps[4] = ownHid;
        init(&f);
        f.t = 1;
        tick1000();
        tick1000();
        check(f.ps[2].hidden && !f.ps[2].coll && f.ps[3].hidden && !f.ps[3].coll && f.ps[4].hidden && !f.ps[4].coll,
              "9D-#3a initial startup (hasPawn=false) hides immediately");

        // Now NPCs 2, 3, 4 are claimed:
        // 2: natOwn + visible -> collision restored
        // 3: natOwn + hidden (e.g. cl_swap / nat-hidden) -> collision stays false
        // 4: ownBody + hidden -> collision restored unconditionally
        f.ps[2].nat = true;
        f.ps[2].hidden = false;
        f.ps[3].nat = true;
        f.ps[3].hidden = true;
        f.ps[4].own = true;
        f.ps[4].hidden = true;
        f.t = 2;
        tick1000();
        tick1000();
        check(f.ps[2].coll, "9D-#3a natOwn visible NPC gets collision restored");
        check(!f.ps[3].coll, "9D-#3a natOwn hidden NPC does NOT gain invisible collision");
        check(f.ps[4].coll, "9D-#3a ownBody restores collision unconditionally");

        // Simulate post-load local pawn change (hasPawn=true && lp != A.pawn) -> arm 4s load grace
        f.ps[100] = P();
        f.ps[100].name = "BP_Player_2";
        f.ps[100].at = {0, 0, 0};
        f.lp = 100;
        P freshClaimed;
        freshClaimed.at = {910000, 910000, 0};
        freshClaimed.name = "Fresh_Nat";
        P freshUnclaimed;
        freshUnclaimed.at = {920000, 920000, 0};
        freshUnclaimed.name = "Fresh_Extra";
        f.ps[5] = freshClaimed;
        f.ps[6] = freshUnclaimed;
        f.t = 10;
        tick1000();
        tick1000();
        check(has(f, "pop.alife act=reapply why=new_local_pawn"), "9D-#3a logs new_local_pawn reapply");
        check(!f.ps[5].hidden && f.ps[5].coll && !f.inr.count(5),
              "9D-#3a during load grace: NPC 5 not hidden/coll-off/inert");
        check(!f.ps[6].hidden && f.ps[6].coll && !f.inr.count(6),
              "9D-#3a during load grace: NPC 6 not hidden/coll-off/inert");

        // #NN arrives at t=12 (before t=14 grace end) and claims NPC 5
        f.ps[5].nat = true;
        f.t = 12;
        tick1000();
        tick1000();
        check(!f.ps[5].hidden && f.ps[5].coll && !f.ps[6].hidden, "9D-#3a still in grace at t=12");

        // Grace expires at t=15 -> claimed NPC 5 stays visible/collidable, unclaimed NPC 6 gets hidden
        f.t = 15;
        tick1000();
        tick1000();
        check(!f.ps[5].hidden && f.ps[5].coll, "9D-#3a claimed NPC 5 stays visible and collidable after grace");
        check(f.ps[6].hidden && !f.ps[6].coll, "9D-#3a unclaimed NPC 6 hidden after grace");
    }

    // Track 11E: Client alifeclgate blockUids + natListedUid unblock + tickAlifeFast fastActive dedupe
    {
        Fake f;
        f.host = false;
        f.flags["alifeoff"] = 1;
        f.flags["alifekeepnat"] = 0;
        f.flags["alifeclgate"] = 1;
        f.flags["alifelive"] = 0;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player_1";
        f.ps[1].at = {0, 0, 0};
        P commonNpc;
        commonNpc.name = "Bandit_1";
        commonNpc.at = {900000, 900000, 0};
        commonNpc.uid = 9001;
        f.ps[2] = commonNpc;
        init(&f);
        f.t = 1;
        tickAlifeFast();
        tickAlifeFast();
        check(!f.blockSyncs.empty() && f.blockSyncs.back().size() == 1 && f.blockSyncs.back()[0] == 9001,
              "11E-pop: Client alifeclgate adds hidden HN_COMMON uid=9001 to blockUids");

        // tick1000 skips duplicate alifeTick once tickAlifeFast set fastActive=true
        const int beforeCalls = f.humanPawnCalls;
        f.t = 2;
        tick1000();
        check(f.humanPawnCalls == beforeCalls,
              "11E-pop: tick1000 skips duplicate alifeTick when tickAlifeFast is active");

        // natListedUid (e.g. #NN arrives claiming 9001) unblocks 9001
        f.listedUid.insert(9001);
        f.t = 2.5;
        tickAlifeFast();
        check(!f.blockSyncs.empty() && f.blockSyncs.back().empty(),
              "11E-pop: natListedUid immediately removes uid=9001 from blockUids");

        // Host NEVER populates blockUids
        Fake hf;
        hf.host = true;
        hf.flags["alifeoff"] = 1;
        hf.flags["alifeclgate"] = 1;
        hf.ps[1] = P();
        hf.ps[1].name = "BP_Host_1";
        hf.ps[2] = commonNpc;
        init(&hf);
        hf.t = 1;
        tickAlifeFast();
        tickAlifeFast();
        check(hf.blockSyncs.empty(), "11E-pop: Host never populates Client blockUids");
    }

    // Quest-safe alifedeadown & alifedeadtwin: hide unclaimed local corpses after 15 s within 50 m and dead twins,
    // exempting natStory, storyNpc (alifekeepquest=1), and interactedActor(), gated on hostLink==1 and loadGrace.
    {
        Fake f;
        f.host = false;
        f.flags["alifeoff"] = 1;
        f.flags["alifekeepnat"] = 0;
        f.flags["alifekeepquest"] = 1;
        f.flags["alifedeadown"] = 1;
        f.flags["alifedeadtwin"] = 1;
        f.flags["alifedeadr"] = 5000;
        f.flags["alifedeadage"] = 15;
        f.flags["alifeloadgrace"] = 4;

        f.ps[1] = P();
        f.ps[1].name = "BP_Player_1";
        f.ps[1].at = {0, 0, 0};

        // Common local unclaimed corpse within 50 m
        P commonDead;
        commonDead.alive = false;
        commonDead.name = "Corpse_Common";
        commonDead.at = {1000, 0, 0};
        commonDead.uid = 5001;
        f.ps[10] = commonDead;

        // Story corpse (storyNpc) within 50 m -> MUST stay visible
        P storyDead = commonDead;
        storyDead.name = "Corpse_Story";
        storyDead.uid = 5002;
        storyDead.story = "GUID_STORY_QUEST";
        f.ps[11] = storyDead;

        // natStory corpse within 50 m -> MUST stay visible
        P natStoryDead = commonDead;
        natStoryDead.name = "Corpse_NatStory";
        natStoryDead.uid = 5003;
        natStoryDead.natstory = true;
        f.ps[12] = natStoryDead;

        // Actively-looted corpse (GetInteractedActor) -> MUST stay visible
        P lootedDead = commonDead;
        lootedDead.name = "Corpse_Looted";
        lootedDead.uid = 5004;
        f.ps[13] = lootedDead;
        f.interactedId = 13;

        // Dead local twin of a host-listed NPC (alifedeadtwin) -> hidden immediately once past loadGrace
        P twinDead = commonDead;
        twinDead.name = "Corpse_Twin";
        twinDead.uid = 5005;
        f.ps[14] = twinDead;
        f.listedUid.insert(5005);

        init(&f);
        // Establish initial pawn (lp=1), then swap to lp=2 at t=1 to arm 4 s loadGraceUntil=5
        f.t = 0.5;
        tickAlifeFast();
        f.ps[2] = P();
        f.ps[2].name = "BP_Player_2";
        f.ps[2].at = {0, 0, 0};
        f.lp = 2;
        f.t = 1.0;
        tickAlifeFast();
        check(!f.ps[10].hidden && !f.ps[14].hidden, "alifedead: loadGrace suppresses dead hiding");

        // Tick past loadGrace (t=6) with hostLink=0: gated off
        f.hostLinkVal = 0;
        f.t = 6.0;
        tickAlifeFast();
        check(!f.ps[10].hidden && !f.ps[14].hidden, "alifedead: hostLink != 1 suppresses dead hiding");

        // Host link up (t=6.5): twinDead hides immediately; commonDead starts 15 s age timer
        f.hostLinkVal = 1;
        f.t = 6.5;
        tickAlifeFast();
        check(!f.ps[10].hidden && f.ps[14].hidden,
              "alifedead: dead twin hides immediately; common corpse waits for 15 s age");

        // At t=22 (> 6.5 + 15): commonDead hides; story, natStory, and actively-looted corpses stay visible!
        f.t = 22.0;
        tickAlifeFast();
        check(f.ps[10].hidden, "alifedeadown: common corpse hidden after 15 s within 50 m");
        check(!f.ps[11].hidden, "alifedeadown: storyNpc corpse exempt when alifekeepquest=1");
        check(!f.ps[12].hidden, "alifedeadown: natStory corpse exempt");
        check(!f.ps[13].hidden, "alifedeadown: actively-looted GetInteractedActor corpse exempt");

        // Symmetric un-hide when player starts looting a previously hidden corpse
        f.interactedId = 10;
        f.t = 23.0;
        tickAlifeFast();
        check(!f.ps[10].hidden && f.ps[10].coll, "alifedeadown: symmetric un-hide when corpse becomes interacted");

        // Re-hide once interaction ends, then symmetric un-hide when hostLink drops
        f.interactedId = 0;
        f.t = 24.0;
        tickAlifeFast();
        f.t = 40.0;
        tickAlifeFast();
        check(f.ps[10].hidden, "alifedeadown: corpse re-hides after interaction ends and age elapses");
        f.hostLinkVal = 0;
        f.t = 41.0;
        tickAlifeFast();
        check(!f.ps[10].hidden && !f.ps[14].hidden, "alifedead: symmetric un-hide when hostLink drops");

        // Symmetric un-hide & counter reset on pawnChanged
        f.hostLinkVal = 1;
        f.t = 42.0;
        tickAlifeFast();
        check(f.ps[14].hidden, "alifedead: twin re-hides once hostLink returns");
        f.ps[3] = P();
        f.ps[3].name = "BP_Player_3";
        f.ps[3].at = {0, 0, 0};
        f.lp = 3;
        f.t = 43.0;
        tickAlifeFast();
        check(!f.ps[14].hidden, "alifedead: pawnChanged symmetrically un-hides dnHid and re-arms loadGrace");
    }

    // Vendor anchor matching: greedy 1-to-1 assignment, ownBodyBase skip, and stale-cache invalidation.
    {
        const std::string twoRows = "k1\tk2\tk3\tt\tv\n"
                                    "sn\t\t\ti\t2\n"
                                    "srows\ti1\ti1\ti\t10000\n"
                                    "srows\ti1\ti2\ti\t10000\n"
                                    "srows\ti1\ti3\ti\t100\n"
                                    "srows\ti1\ti4\ts\ttrader\n"
                                    "srows\ti1\ti5\ts\tTraderAlpha\n"
                                    "srows\ti2\ti1\ti\t10200\n"
                                    "srows\ti2\ti2\ti\t10000\n"
                                    "srows\ti2\ti3\ti\t100\n"
                                    "srows\ti2\ti4\ts\ttechnician\n"
                                    "srows\ti2\ti5\ts\tTechBeta\n";
        Fake f;
        f.flags["vendone"] = 1;
        f.flags["vendr"] = 1500;
        f.files["s2u_vendor.tsv"] = twoRows;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        f.ps[1].at = {0, 0, 0};

        // Own-body pawn sitting right on anchor 1 must be skipped, not steal anchor 1 from TraderA.
        P ownBodyPawn;
        ownBodyPawn.at = {10000, 10000, 100};
        ownBodyPawn.name = "PeerBody";
        ownBodyPawn.own = true;
        f.ps[2] = ownBodyPawn;

        // Spawned non-vendor host copy sitting right on anchor 1 must also be skipped.
        P nonVendCopy;
        nonVendCopy.at = {10000, 10000, 100};
        nonVendCopy.name = "SpawnedBanditCopy";
        nonVendCopy.nat = true;
        nonVendCopy.natNonVendSpawn = true;
        f.ps[6] = nonVendCopy;

        // Pawn 3 is closest to BOTH anchor 1 (d=100) and anchor 2 (d=100), while Pawn 4 is at (10450, 10000, 100)
        // (d=250 to anchor 2). Greedy 1-to-1 matching assigns Pawn 3 to anchor 1 and Pawn 4 to anchor 2 so neither
        // trader is dropped.
        P traderA;
        traderA.at = {10100, 10000, 100};
        traderA.name = "TraderA";
        traderA.nat = true; // adopted native vendor must remain eligible
        f.ps[3] = traderA;

        P traderB;
        traderB.at = {10450, 10000, 100};
        traderB.name = "TraderB";
        f.ps[4] = traderB;

        // Dynamic/modded trader far from any static TSV anchor
        P modTrader;
        modTrader.at = {80000, 80000, 100};
        modTrader.name = "ModdedTrader";
        modTrader.dynVend = true;
        f.ps[7] = modTrader;

        init(&f);
        f.t = 10.0;
        check(!isVendor(2), "vendSet skips ownBodyBase pawn without recursion");
        check(!isVendor(6), "vendSet skips spawned non-vendor host copy");
        check(isVendor(3), "vendSet preserves adopted native vendor on anchor 1");
        check(isVendor(4), "vendSet greedy 1-to-1 matching assigns second anchor to second trader");
        check(isVendor(7), "isVendor recognizes dynamic vendor outside static anchor table");

        // Destroy cached TraderA within the 2 s cache window and spawn a replacement on anchor 1:
        // cache hit must detect !valid(p) and rebuild immediately.
        f.ps[3].destroyed = true;
        P replacement;
        replacement.at = {10005, 10000, 100};
        replacement.name = "TraderA_Replacement";
        f.ps[5] = replacement;
        f.t = 10.5;
        check(isVendor(5), "vendSet invalidates cached set when a cached vendor pawn becomes invalid");
    }

    // A vendor the nat layer promoted out of vendor mode (a mercenary that went to a fight) is an ordinary NPC
    // again: it is no longer a vendor for the lock or the population code, even standing on its old booth, and
    // the vendor next to it is unaffected.
    for (int vendone : {1, 0})
    {
        const std::string rows = "k1\tk2\tk3\tt\tv\n"
                                 "sn\t\t\ti\t2\n"
                                 "srows\ti1\ti1\ti\t10000\n"
                                 "srows\ti1\ti2\ti\t10000\n"
                                 "srows\ti1\ti3\ti\t100\n"
                                 "srows\ti1\ti4\ts\tmerc\n"
                                 "srows\ti1\ti5\ts\tMercA\n"
                                 "srows\ti2\ti1\ti\t20000\n"
                                 "srows\ti2\ti2\ti\t20000\n"
                                 "srows\ti2\ti3\ti\t100\n"
                                 "srows\ti2\ti4\ts\ttrader\n"
                                 "srows\ti2\ti5\ts\tTraderB\n";
        Fake f;
        f.flags["vendone"] = vendone;
        f.flags["vendr"] = 1500;
        f.files["s2u_vendor.tsv"] = rows;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        f.ps[1].at = {0, 0, 0};
        P merc;
        merc.at = {10050, 10000, 100};
        merc.name = "Merc";
        merc.nat = true;
        f.ps[3] = merc;
        P trader;
        trader.at = {20050, 20000, 100};
        trader.name = "Trader";
        trader.nat = true;
        f.ps[4] = trader;
        init(&f);
        f.t = 10.0;
        check(isVendor(3) && isVendor(4), "promoted vendor: both are vendors before the promotion");
        f.ps[3].released = true;
        f.t = 20.0; // past the cached vendor set
        std::vector<Id> ids;
        vendorIds(ids);
        check(!isVendor(3), "promoted vendor: a released merc is no longer a vendor");
        check(isVendor(4), "promoted vendor: the other vendor is unaffected");
        check(vendone != 1 || (ids.size() == 1 && ids[0] == 4), "promoted vendor: vendorIds omits the released merc");
        f.ps[3].dynVend = true;
        f.t = 30.0;
        check(!isVendor(3), "promoted vendor: a trade component does not bring a released merc back");
    }

    // An env callback that re-enters isVendor/vendSet while the set is being rebuilt must terminate, get the
    // previous set back, and log pop.vend_reenter once. Reloading the rows or re-initialising must drop the
    // previous set, so a re-entry can never see a row index from the old table.
    {
        struct ReFake : Fake
        {
            int depth = 0, maxDepth = 0, inner = 0;
            bool innerSawPrev = true;
            int innerFive = -1; // isVendor(5) as seen by the most recent re-entry
            bool armed = false;
            bool natOwnNonVendorSpawn(Id p) override
            {
                if (armed && p != 3)
                {
                    ++depth;
                    maxDepth = std::max(maxDepth, depth);
                    ++inner;
                    // Previous set had pawn 3 as a vendor; the mid-build call must still see it.
                    innerSawPrev = innerSawPrev && isVendor(3);
                    innerFive = isVendor(5) ? 1 : 0;
                    --depth;
                }
                return Fake::natOwnNonVendorSpawn(p);
            }
        };
        const std::string oneRow = "k1\tk2\tk3\tt\tv\n"
                                   "sn\t\t\ti\t1\n"
                                   "srows\ti1\ti1\ti\t10000\n"
                                   "srows\ti1\ti2\ti\t10000\n"
                                   "srows\ti1\ti3\ti\t100\n"
                                   "srows\ti1\ti4\ts\ttrader\n"
                                   "srows\ti1\ti5\ts\tTraderAlpha\n";
        const std::string twoRows = oneRow + "srows\ti2\ti1\ti\t20000\n"
                                             "srows\ti2\ti2\ti\t20000\n"
                                             "srows\ti2\ti3\ti\t100\n"
                                             "srows\ti2\ti4\ts\ttechnician\n"
                                             "srows\ti2\ti5\ts\tTechBeta\n";
        auto reenterLogs = [](const Fake &fk) {
            int c = 0;
            for (auto &l : fk.logs)
                c += l.find("pop.vend_reenter") != std::string::npos;
            return c;
        };
        ReFake f;
        f.flags["vendone"] = 1;
        f.flags["vendr"] = 1500;
        f.files["s2u_vendor.tsv"] = twoRows;
        f.ps[1] = P();
        f.ps[1].name = "BP_Player";
        f.ps[1].at = {0, 0, 0};
        P trader;
        trader.at = {10100, 10000, 100};
        trader.name = "TraderA";
        f.ps[3] = trader;
        P bystander;
        bystander.at = {50000, 50000, 100};
        bystander.name = "Bystander";
        f.ps[4] = bystander;
        P tech;
        tech.at = {20050, 20000, 100};
        tech.name = "TechB";
        f.ps[5] = tech;
        init(&f);
        f.t = 10.0;
        check(isVendor(3) && isVendor(5) && f.inner == 0 && !has(f, "pop.vend_reenter"),
              "vend re-entry: cold build with no re-entry");
        f.armed = true;
        f.t = 20.0; // past the 2 s cache: the next isVendor rebuilds and the callback re-enters
        check(isVendor(3), "vend re-entry: rebuild terminates and the vendor is still found");
        check(f.inner >= 1 && f.maxDepth == 1 && f.innerSawPrev,
              "vend re-entry: inner call returned the previous set with bounded depth");
        check(reenterLogs(f) == 1, "vend re-entry: pop.vend_reenter logged once");

        // The guard must release after a build: a leaked flag would return the stale set without calling the
        // callbacks and without noticing that pawn 3 left and pawn 4 took its booth.
        const int innerBefore = f.inner;
        f.t = 30.0;
        f.ps[3].destroyed = true;
        f.ps[4].at = {10050, 10000, 100};
        check(!isVendor(3) && isVendor(4) && f.inner > innerBefore,
              "vend re-entry: the guard releases after the build (next rebuild is normal)");
        check(reenterLogs(f) == 1, "vend re-entry: repeat re-entries do not re-log");

        // Reloading the vendor rows drops the previous set: the old pawn 5 -> row 1 entry must not be visible to a
        // re-entry once the table shrinks to one row.
        loadVendorRows(oneRow);
        f.innerFive = -1;
        f.t = 40.0;
        check(isVendor(4) && !isVendor(5), "vend re-entry: reload with fewer rows rebuilds against the new table");
        check(f.innerFive == 0, "vend re-entry: re-entry after loadVendorRows sees no stale row index");

        // Same for init(): rows reload lazily from the (now one-row) file inside the first rebuild.
        loadVendorRows(twoRows);
        f.t = 50.0;
        check(isVendor(4) && isVendor(5), "vend re-entry: both vendors found again under the two-row table");
        f.files["s2u_vendor.tsv"] = oneRow;
        init(&f);
        f.armed = true;
        f.innerFive = -1;
        f.t = 60.0;
        check(isVendor(4) && f.innerFive == 0, "vend re-entry: re-entry after init() sees no stale row index");
        f.t = 70.0;
        check(isVendor(4) && reenterLogs(f) == 2,
              "vend re-entry: a new episode (after init) logs once more, and only once");
    }

    std::printf("%s (%d failures)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
