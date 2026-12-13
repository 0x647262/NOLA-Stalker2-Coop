#include "../../src/s2m_items.h"
#include "../../src/s2m_inter.h"
#include "../../src/s2m_items_a4_logic.h"
#include "../../src/s2m_items_ground_logic.h"
#include "../../src/s2m_items_internal.h"
#include "../../src/s2m_items_saveflush_logic.h"
#include "../../src/s2x_extern.h"
#include "../../src/s2m_items_tapdiag_logic.h"
#include "../../src/s2n_nat_api.h"
#include "../../src/s2m_vault_meta.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <set>
#include <vector>

using namespace s2m_items;
using s2m_items::detail::ClTk;
using s2m_items::detail::S;

namespace
{
struct Act
{
    std::string name, cls;
    V3 pos;
    Rot3 rot{};
    bool alive = true;
    bool live = true;
    bool hid = false;
    bool cont = false;
    bool lb = false;
    bool cc = false;
    bool ion = true;
    std::string mesh;
    double mh = 0;
    long long uid = 0;
    std::map<std::string, long long> inv;
    std::vector<s2x_is::Inst> st;
    long long money = 0;
    std::vector<std::pair<std::string, bool>> ic;
    V3 vel;
    bool glide = false;
    bool phys = true;
};

std::string g_root;
std::vector<std::string> g_out;
std::string g_nm;
void emit(const std::string &s)
{
    g_out.push_back(g_nm + s);
}

struct FlagV
{
    bool num = false;
    double d = 0;
    std::string s;
};

class Fake : public Env
{
  public:
    double t = 0;
    bool isHost = true;
    std::map<std::string, FlagV> fl;
    std::map<std::string, std::string> parts;
    std::vector<Act> acts;
    std::vector<int> order;
    std::map<std::string, int> byName;
    bool vis = false;
    int ia = -1;
    bool keyDown = false;
    std::optional<double> latch;
    bool aa = true;
    bool open = true;
    int rnd = 0;
    std::string lootTsv, qTsv, dropTsv, shareTsv;
    std::map<std::string, std::string> res;
    uint64_t pawnGen = 0;
    int wkGen = 0;
    std::optional<double> gs;
    std::map<std::string, std::string> sid2mesh;
    bool nodeApply = false;
    int spawned = 0;
    bool mcOn = false;
    bool mcWorld = false;
    bool fakeSp = false, natStub = false, swapOk = false, remOn = false;
    std::string wornSids;
    bool wornOk = true;
    double remX = 0, remY = 0;
    int spN = 0;
    int nviews = 1;
    int me = 1;
    std::map<int, std::map<std::string, std::string>> vparts;
    std::map<int, bool> vdown;
    std::map<int, int> vsess;
    std::map<int, V3> vpos;

    static constexpr Obj ME = 1, PC = 2, WID = 3, RK = 4, AA = 5, BASE = 100;
    Fake()
    {
        Act me;
        me.name = "BP_Stalker2Character_C_0";
        me.cls = "BP_Stalker2Character_C";
        acts.push_back(me);
        order.push_back(0);
    }
    Act *act(Obj o)
    {
        if (o == ME)
            return &acts[0];
        if (o >= BASE && o - BASE < acts.size())
            return &acts[(size_t)(o - BASE)];
        return nullptr;
    }
    Obj objOf(int i) const
    {
        return i == 0 ? ME : BASE + (Obj)i;
    }

    double now() override
    {
        return t;
    }
    bool gameThread = true;
    bool onGameThread() override
    {
        return gameThread;
    }
    bool host() override
    {
        return isHost;
    }
    double fnum(const char *key, double def) override
    {
        auto f = fl.find(key);
        return f != fl.end() && f->second.num ? f->second.d : def;
    }
    bool fhas(const char *key) override
    {
        return fl.count(key) != 0;
    }
    std::string fstr(const char *key, const std::string &def) override
    {
        auto f = fl.find(key);
        if (f == fl.end())
            return def;
        return f->second.s;
    }
    void log(const std::string &line) override
    {
        emit("LOG " + line);
    }

    bool part(const char *tag, std::string &out) override
    {
        if (mcOn && vdown[0])
            return false;
        auto f = parts.find(tag);
        if (f == parts.end())
            return false;
        out = f->second;
        return true;
    }
    bool peerLoopback() override
    {
        return false;
    }
    int peerSessions() override
    {
        return 0;
    }
    bool peerSilent() override
    {
        return false;
    }
    bool remote(double &x, double &y, double &r) override
    {
        if (!remOn)
            return false;
        x = remX;
        y = remY;
        r = t;
        return true;
    }
    bool lookOn() override
    {
        return false;
    }
    std::string lookPut(const std::string &) override
    {
        return std::string();
    }
    bool lookGet(const std::string &, std::string &) override
    {
        return false;
    }
    std::optional<double> gameSecs() override
    {
        return gs;
    }
    double wallSecs() override
    {
        return 0;
    }
    int random(int, int) override
    {
        return 1000 + ++rnd;
    }
    std::optional<double> keyLatch() override
    {
        return latch;
    }
    bool keyDownG() override
    {
        return keyDown;
    }

    std::string pfx;
    std::string path(const std::string &n)
    {
        return g_root + pfx + n;
    }
    bool readText(const std::string &name, std::string &out) override
    {
        std::ifstream f(path(name), std::ios::binary);
        if (!f)
            return false;
        std::stringstream ss;
        ss << f.rdbuf();
        out = ss.str();
        return true;
    }
    bool appendText(const std::string &name, const std::string &text) override
    {
        std::ofstream f(path(name), std::ios::binary | std::ios::app);
        if (!f)
            return false;
        f << text;
        return true;
    }
    bool writeText(const std::string &name, const std::string &text) override
    {
        std::ofstream f(path(name), std::ios::binary | std::ios::trunc);
        if (!f)
            return false;
        f << text;
        return true;
    }
    bool dataText(const std::string &name, std::string &out) override
    {
        if (auto r = res.find(name); r != res.end())
        {
            out = r->second;
            return true;
        }
        const std::string &p = name == "loot_sids.tsv"    ? lootTsv
                               : name == "s2u_qitems.tsv" ? qTsv
                               : name == "s2u_drop.tsv"   ? dropTsv
                               : name == "s2u_qshare.tsv" ? shareTsv
                                                          : std::string();
        if (p.empty())
            return false;
        std::ifstream f(p, std::ios::binary);
        if (!f)
            return false;
        std::stringstream ss;
        ss << f.rdbuf();
        out = ss.str();
        return true;
    }

    bool valid(Obj o) override
    {
        if (o == PC || o == WID || o == RK)
            return true;
        if (o == AA)
            return aa;
        Act *a = act(o);
        return a && a->live;
    }
    Obj pawn() override
    {
        return ME;
    }
    Obj controller() override
    {
        return PC;
    }
    Obj first(const char *cls) override
    {
        std::string c = cls;
        if (c == "InventoryNew")
            return WID;
        if (c == "PlayerController")
            return PC;
        if (c == "CustomConsoleManagerRK")
            return RK;
        if (c == "CustomConsoleManagerAA")
            return aa ? AA : 0;
        return 0;
    }
    std::vector<Obj> all(const char *cls) override
    {
        std::vector<Obj> r;
        if (std::string(cls) == "BP_AI_Human_C")
        {
            for (size_t i = 1; i < acts.size(); ++i)
                if (acts[i].lb && acts[i].live)
                    r.push_back(objOf((int)i));
            return r;
        }
        if (mcWorld && std::string(cls) != "Pawn")
        {
            for (size_t i = 1; i < acts.size(); ++i)
                if (acts[i].cls == cls && acts[i].live)
                    r.push_back(objOf((int)i));
            return r;
        }
        if (std::string(cls) != "Pawn")
            return r;
        for (int i : order)
            r.push_back(objOf(i));
        return r;
    }
    uint64_t addr(Obj o) override
    {
        return o * 16 + (o == ME ? pawnGen * 1000000 : 0);
    }
    std::string name(Obj o) override
    {
        Act *a = act(o);
        return a ? a->name : std::string();
    }
    std::string cls(Obj o) override
    {
        Act *a = act(o);
        return a ? a->cls : std::string();
    }
    std::string full(Obj o) override
    {
        Act *a = act(o);
        return a ? a->cls + " /Game/W/World.World:PersistentLevel." + a->name : std::string();
    }
    bool loc(Obj o, V3 &out) override
    {
        Act *a = act(o);
        if (!a)
            return false;
        out = a->pos;
        return true;
    }
    bool setLoc(Obj o, const V3 &v) override
    {
        Act *a = act(o);
        if (!a)
            return false;
        a->pos = v;
        return true;
    }
    bool setArtifactPhysics(Obj o, bool on) override
    {
        Act *a = act(o);
        if (!a)
            return false;
        a->phys = on;
        return true;
    }
    bool alive(Obj o, bool &out) override
    {
        Act *a = act(o);
        if (!a)
            return false;
        out = a->alive;
        return true;
    }
    bool maxHp(Obj o, double &out) override
    {
        Act *a = act(o);
        if (!a || a->mh <= 0)
            return false;
        out = a->mh;
        return true;
    }
    bool hidden(Obj o, bool &out) override
    {
        Act *a = mcWorld ? act(o) : nullptr;
        out = a ? a->hid : false;
        return true;
    }
    bool setHidden(Obj o, bool on) override
    {
        Act *a = mcWorld ? act(o) : nullptr;
        if (a && a->hid != on)
        {
            a->hid = on;
            emit("STUB hide " + a->name + " " + (on ? "1" : "0"));
        }
        return true;
    }
    bool setCollision(Obj, bool) override
    {
        return true;
    }
    bool setActorTick(Obj, bool) override
    {
        return true;
    }
    Obj interacted(Obj) override
    {
        return ia < 0 ? 0 : objOf(ia);
    }
    bool closeLoot(Obj) override
    {
        emit("STUB close");
        return true;
    }
    bool visible(Obj, bool &out) override
    {
        out = vis;
        return true;
    }
    bool natFail = false;
    Act *natAct(Obj o, int where)
    {
        return where == 1 ? (ia < 0 ? nullptr : &acts[(size_t)ia]) : act(o);
    }
    bool natItems(Obj o, int where, bool, Counts &out) override
    {
        out.clear();
        Act *a = natFail ? nullptr : natAct(o, where);
        if (!a)
            return false;
        for (auto &kv : a->inv)
            if (kv.second > 0)
                out[kv.first] = kv.second;
        return true;
    }
    bool natPut(Obj, const std::string &sid, long long d, long long &done) override
    {
        done = 0;
        Act *a = natFail ? nullptr : natAct(0, 1);
        if (!a)
            return false;
        long long &c = a->inv[sid];
        if (d < 0)
            d = -std::min(c, -d);
        c += d;
        done = d;
        if (c <= 0)
            a->inv.erase(sid);
        emit("STUB nput " + sid + " " + std::to_string(d) + " " + a->name);
        return true;
    }
    bool natRefresh(Obj) override
    {
        emit("STUB refresh");
        return true;
    }
    uint32_t nextUid = 5000;
    Act *instAct(Obj o, int where)
    {
        return where == 1 ? (ia < 0 ? nullptr : &acts[(size_t)ia]) : act(o);
    }
    uint32_t synth(const Act *a, const std::string &sid) const
    {
        uint32_t h = 2166136261u;
        for (char c : a->name + "|" + sid)
            h = (h ^ (uint8_t)c) * 16777619u;
        return 0x40000000u | (h & 0x0fffffffu);
    }
    void fixInst(Act *a)
    {
        std::map<std::string, long long> k;
        std::vector<s2x_is::Inst> keep;
        for (auto &i : a->st)
        {
            auto f = a->inv.find(i.st.sid);
            long long have = f == a->inv.end() ? 0 : f->second;
            if (k[i.st.sid] + 1 > have)
                continue;
            k[i.st.sid] += 1;
            keep.push_back(i);
        }
        a->st = keep;
    }
    bool natInst(Obj o, int where, bool, std::vector<s2x_is::Inst> &out) override
    {
        out.clear();
        Act *a = natFail ? nullptr : instAct(o, where);
        if (!a)
            return false;
        fixInst(a);
        std::map<std::string, long long> k;
        for (auto &i : a->st)
        {
            out.push_back(i);
            k[i.st.sid] += 1;
        }
        for (auto &kv : a->inv)
        {
            long long r = kv.second - k[kv.first];
            if (r <= 0)
                continue;
            s2x_is::Inst p;
            p.uid = synth(a, kv.first);
            p.n = r;
            p.st.sid = kv.first;
            out.push_back(p);
        }
        return true;
    }
    bool natPutI(Obj o, int where, const s2x_is::IState &s, long long n, uint32_t &uid) override
    {
        uid = 0;
        Act *a = natFail ? nullptr : instAct(o, where);
        if (!a || n <= 0)
            return false;
        fixInst(a);
        a->inv[s.sid] += n;
        if (!s.plain())
        {
            s2x_is::Inst i;
            i.uid = uid = ++nextUid;
            i.n = 1;
            i.st = s;
            a->st.push_back(i);
        }
        else
            uid = synth(a, s.sid);
        emit("STUB iput " + s2x_is::show(s) + " x" + std::to_string(n) + " " + a->name);
        return true;
    }
    bool natRmI(Obj o, int where, uint32_t uid, long long n, long long &done) override
    {
        done = 0;
        Act *a = natFail ? nullptr : instAct(o, where);
        if (!a)
            return false;
        fixInst(a);
        for (size_t k = 0; k < a->st.size(); ++k)
            if (a->st[k].uid == uid)
            {
                std::string sid = a->st[k].st.sid;
                emit("STUB irm " + s2x_is::show(a->st[k].st) + " " + a->name);
                a->st.erase(a->st.begin() + (long)k);
                if (--a->inv[sid] <= 0)
                    a->inv.erase(sid);
                done = 1;
                return true;
            }
        for (auto &kv : a->inv)
            if (synth(a, kv.first) == uid)
            {
                std::string sid = kv.first;
                long long c = 0;
                for (auto &i : a->st)
                    if (i.st.sid == sid)
                        ++c;
                done = std::min(n, kv.second - c);
                if (done <= 0)
                {
                    done = 0;
                    return false;
                }
                kv.second -= done;
                emit("STUB irm " + sid + " x" + std::to_string(done) + " " + a->name);
                if (kv.second <= 0)
                    a->inv.erase(sid);
                return true;
            }
        return false;
    }
    bool natApplyI(uint32_t uid, const s2x_is::IState &s) override
    {
        for (auto &a : acts)
        {
            fixInst(&a);
            for (auto &i : a.st)
                if (i.uid == uid)
                {
                    i.st = s;
                    emit("STUB iapply " + s2x_is::show(s) + " " + a.name);
                    return true;
                }
            for (auto &kv : a.inv)
                if (synth(&a, kv.first) == uid && kv.first == s.sid)
                {
                    s2x_is::Inst i;
                    i.uid = ++nextUid;
                    i.n = 1;
                    i.st = s;
                    a.st.push_back(i);
                    emit("STUB iapply " + s2x_is::show(s) + " " + a.name);
                    return true;
                }
        }
        return false;
    }
    std::set<Obj> unread;
    bool invReadable(Obj o) override
    {
        return act(o) != nullptr && !unread.count(o);
    }
    bool count(Obj o, const std::string &sid, long long &out) override
    {
        Act *a = act(o);
        if (!a)
            return false;
        if (unread.count(o))
            emit("BADREAD " + a->name);
        auto f = a->inv.find(sid);
        out = f == a->inv.end() ? 0 : f->second;
        return true;
    }
    bool worn(Obj o, std::string &out) override
    {
        out.clear();
        if (!act(o) || !wornOk)
            return false;
        out = wornSids;
        return true;
    }
    std::optional<long long> guid(Obj o) override
    {
        Act *a = act(o);
        if (!a || a->uid <= 0)
            return std::nullopt;
        return a->uid;
    }
    bool money(Obj o, long long &out) override
    {
        Act *a = act(o);
        if (!a)
            return false;
        out = a->money;
        return true;
    }
    bool guidHex(Obj, std::string &) override
    {
        return false;
    }
    std::optional<std::string> meshName(Obj o, const char *) override
    {
        Act *a = act(o);
        if (!a || a->mesh.empty())
            return std::nullopt;
        return a->mesh;
    }
    bool meshVisible(Obj, bool &) override
    {
        return false;
    }
    bool setMeshVisible(Obj, bool) override
    {
        return false;
    }
    int setInteraction(Obj o, bool on) override
    {
        if (Act *b = act(o))
            for (auto &k : b->ic)
                if (s2inter::flip(s2inter::stockOwned([&](const char *n) { return k.first == n; }), true, k.second, on))
                    k.second = on;
        Act *a = mcWorld ? act(o) : nullptr;
        if (!a)
            return 0;
        a->ion = on;
        emit("STUB inter " + a->name + " " + (on ? "1" : "0"));
        return 1;
    }
    std::vector<Obj> comps(Obj o, const char *path) override
    {
        Act *a = act(o);
        if (!a)
            return {};
        std::string p = path;
        if (a->cc && (p == "/Script/Stalker2.ItemContainerInteractionComponent" ||
                      p == "/Script/Stalker2.ItemContainerHoldComponent"))
            return {o};
        if (a->lb && p == "/Script/Stalker2.DeadBody")
            return {o};
        return {};
    }
    bool compActive(Obj, bool &) override
    {
        return false;
    }
    bool compQuiet(Obj, bool) override
    {
        return false;
    }
    bool compWake(Obj, bool) override
    {
        return false;
    }

    bool startNode(const std::string &sid, std::string &) override
    {
        emit("STUB node " + sid);
        if (nodeApply && sid.rfind("S2U_P_", 0) == 0)
        {
            size_t u = sid.rfind('_');
            std::string item = sid.substr(6, u - 6);
            long long k = (long long)std::strtod(sid.substr(u + 1).c_str(), nullptr);
            acts[0].inv[item] -= k;
        }
        return true;
    }
    void loadMeshes()
    {
        if (!sid2mesh.empty() || dropTsv.empty())
            return;
        std::ifstream f(dropTsv, std::ios::binary);
        std::string l;
        while (std::getline(f, l))
        {
            if (!l.empty() && l.back() == '\r')
                l.pop_back();
            size_t a = l.find('\t');
            if (a == std::string::npos)
                continue;
            size_t b = l.find('\t', a + 1);
            sid2mesh[l.substr(0, a)] = l.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
        }
    }
    bool uiDrop(uint32_t uid, long long n) override
    {
        long long done = 0;
        if (!natRmI(pawn(), 0, uid, n, done))
            return false;
        emit("STUB uidrop " + std::to_string(done));
        return true;
    }
    bool spawnItem(const std::string &sid, double x, double y, double z) override
    {
        loadMeshes();
        emit("STUB spawnitem " + sid + " " + std::to_string((long long)x) + " " + std::to_string((long long)y) + " " +
             std::to_string((long long)z));
        Act a;
        a.name = "BP_StaticItemContainer_C_s" + std::to_string(++spawned);
        a.cls = "BP_StaticItemContainer_C";
        a.mesh = sid2mesh[sid];
        a.pos = {x, y, z};
        a.cont = true;
        a.inv[sid] = 1;
        acts.push_back(a);
        byName[a.name] = (int)acts.size() - 1;
        return true;
    }
    bool natSpawnI(const s2x_is::IState &s, double x, double y, double z) override
    {
        loadMeshes();
        emit("STUB ispawn " + s2x_is::show(s) + " " + std::to_string((long long)x) + " " +
             std::to_string((long long)y) + " " + std::to_string((long long)z));
        Act a;
        a.name = "BP_StaticItemContainer_C_s" + std::to_string(++spawned);
        a.cls = "BP_StaticItemContainer_C";
        a.mesh = sid2mesh[s.sid];
        a.pos = {x, y, z};
        a.cont = true;
        a.inv[s.sid] = 1;
        if (!s.plain())
        {
            s2x_is::Inst i;
            i.uid = ++nextUid;
            i.n = 1;
            i.st = s;
            a.st.push_back(i);
        }
        acts.push_back(a);
        byName[a.name] = (int)acts.size() - 1;
        return true;
    }
    bool createItem(const std::string &sid, long long uid, long long n) override
    {
        emit("STUB create " + sid + " " + std::to_string(uid) + " " + std::to_string(n));
        if (uid == 0)
            acts[0].inv[sid] += n;
        else if (fakeSp || !natB.empty())
            for (auto &a : acts)
                if (a.uid == uid)
                    a.inv[sid] += n;
        return true;
    }
    bool spawnObj(const std::string &sid, double x, double y, double z, std::string &) override
    {
        emit("STUB spawn " + sid + " " + std::to_string((long long)x) + " " + std::to_string((long long)y) + " " +
             std::to_string((long long)z));
        if (fakeSp)
        {
            ++spN;
            Act a;
            a.name = "BP_AI_Human_C_" + std::to_string(5000 + spN);
            a.cls = "BP_AI_Human_C";
            a.pos = {x, y, z};
            a.alive = true;
            a.lb = true;
            a.mh = 5000;
            a.uid = 900 + spN;
            acts.push_back(a);
            int i = (int)acts.size() - 1;
            byName[a.name] = i;
            order.push_back(i);
        }
        return true;
    }
    bool killUid(long long u) override
    {
        if (!fakeSp)
            return false;
        for (auto &a : acts)
            if (a.uid == u)
                a.alive = false;
        return true;
    }
    bool setUnkillable(long long, bool) override
    {
        return false;
    }
    bool destroyModel(long long u) override
    {
        emit("STUB destroy " + std::to_string(u));
        for (auto &a : acts)
            if (a.uid == u)
                a.live = false;
        return true;
    }

    bool isOwnBody(Obj) override
    {
        return false;
    }
    Obj targetPawn() override
    {
        return 0;
    }
    Obj puppetPawn() override
    {
        return 0;
    }
    bool bodySpawning() override
    {
        return false;
    }
    std::string worldKey() override
    {
        return "1|me" + std::to_string(wkGen);
    }
    bool worldOpen() override
    {
        return open;
    }
    bool storyNpc(Obj) override
    {
        return true;
    }
    std::optional<long long> npcUid(uint64_t, const std::string &) override
    {
        return std::nullopt;
    }
    bool natOn() override
    {
        return natStub;
    }
    bool natDead(const std::string &) override
    {
        return false;
    }
    bool natCorpse(const std::string &, V3 &) override
    {
        return false;
    }
    std::string lkHold(const std::string &, const std::string &, double, double, double) override
    {
        return std::string();
    }
    int lkOff(uint64_t, int, double) override
    {
        return 0;
    }
    std::optional<double> clSwap(const std::string &h, uint64_t, uint64_t) override
    {
        if (!swapOk)
            return std::nullopt;
        emit("STUB swap " + h);
        return 0.0;
    }
    void clSwapTick() override
    {
    }
    std::map<std::string, std::pair<std::string, int>> natB;
    int gcMode = 0;
    std::vector<uint64_t> gcKeep;
    bool rmOff = false;
    bool removeItem(Obj o, const std::string &sid, long long n, long long &removed) override
    {
        removed = 0;
        Act *a = act(o);
        if (!a || rmOff)
            return false;
        long long &c = a->inv[sid];
        removed = std::min(c, n);
        c -= removed;
        if (c <= 0)
            a->inv.erase(sid);
        emit("STUB remove " + sid + " " + a->name + " " + std::to_string(removed));
        return true;
    }
    uint64_t natBody(const std::string &hid, int &st) override
    {
        st = 0;
        auto f = natB.find(hid);
        if (f == natB.end())
            return 0;
        auto b = byName.find(f->second.first);
        if (b == byName.end())
            return 0;
        st = f->second.second;
        return addr(objOf(b->second));
    }
    void natClOwn(uint64_t a, bool on) override
    {
        Act *x = act(a / 16);
        emit("STUB natown " + (x ? x->name : std::string("?")) + " " + (on ? "1" : "0"));
    }
    void gcFeed(int mode, const std::vector<uint64_t> &keep) override
    {
        gcMode = mode;
        gcKeep = keep;
    }
    std::string gcStat() override
    {
        return "gc=" + std::to_string(gcMode) + " keep=" + std::to_string(gcKeep.size());
    }
    void natGcKeep(std::vector<uint64_t> &) override
    {
    }
    bool qiCorpse(Obj, const std::string &) override
    {
        return false;
    }
    bool qiHostKeep(const std::string &, Obj) override
    {
        return false;
    }

    std::string peerId() override
    {
        return "P1";
    }
    std::string cid;
    std::string campaign() override
    {
        return cid;
    }
    bool cuOn() override
    {
        return false;
    }
    s2m_save::QState *cuQ() override
    {
        return nullptr;
    }
    std::map<std::string, int> *cuApplied() override
    {
        return nullptr;
    }
    int cuApply(const std::string &) override
    {
        return -1;
    }
    bool cuRbReady() override
    {
        return true;
    }
    void cuRbDone(const std::string &) override
    {
    }

    bool mc() override
    {
        return mcOn;
    }
    int views() override
    {
        return mcOn ? nviews : 1;
    }
    int viewPid(int v) override
    {
        if (isHost)
            return v + 1;
        return v == 0 ? 0 : -1;
    }
    int myPid() override
    {
        return isHost ? 0 : me;
    }
    bool partV(const char *tag, std::string &out, int v) override
    {
        if (v == 0)
            return part(tag, out);
        if (vdown[v])
            return false;
        auto &m = vparts[v];
        auto f = m.find(tag);
        if (f == m.end())
            return false;
        out = f->second;
        return true;
    }
    bool remoteV(int v, double &x, double &y, double &recv) override
    {
        auto f = vpos.find(v);
        if (f == vpos.end() || vdown[v])
            return false;
        x = f->second.x;
        y = f->second.y;
        recv = t;
        return true;
    }
    int viewSessions(int v) override
    {
        return v == 0 ? peerSessions() + vsess[0] : vsess[v];
    }
};

std::vector<std::string> words(const std::string &l)
{
    std::vector<std::string> w;
    std::istringstream is(l);
    std::string x;
    while (is >> x)
        w.push_back(x);
    return w;
}

double num(const std::string &s)
{
    return std::strtod(s.c_str(), nullptr);
}

bool isNum(const std::string &s)
{
    if (s.empty())
        return false;
    char *e = nullptr;
    std::strtod(s.c_str(), &e);
    return e && *e == 0;
}

void cmd(Fake &F, const std::string &l, const std::vector<std::string> &w, const std::string &root)
{
    const std::string &c = w[0];
    if (c == "role")
        F.isHost = w[1] == "host";
    else if (c == "flag")
    {
        FlagV v;
        v.s = w.size() > 2 ? w[2] : "";
        v.num = isNum(v.s);
        v.d = v.num ? num(v.s) : 0;
        F.fl[w[1]] = v;
    }
    else if (c == "t")
        F.t = num(w[1]);
    else if (c == "me")
        F.acts[0].pos = {num(w[1]), num(w[2]), num(w[3])};
    else if (c == "myinv")
        F.acts[0].inv[w[1]] = (long long)num(w[2]);
    else if (c == "myworn")
        F.wornSids = w.size() > 1 ? w[1] : "";
    else if (c == "wornok")
        F.wornOk = w[1] == "1";
    else if (c == "money")
        F.acts[0].money = (long long)num(w[1]);
    else if (c == "npc")
    {
        Act a;
        a.name = "BP_AI_Human_C_" + w[1];
        a.cls = "BP_AI_Human_C";
        a.pos = {num(w[2]), num(w[3]), num(w[4])};
        a.alive = w[5] == "1";
        a.ic = {{"DeadBody", false}, {"NPCComponent", true}, {"DeadBodyHoldComponent", true}};
        F.acts.push_back(a);
        int i = (int)F.acts.size() - 1;
        F.order.push_back(i);
        F.byName[a.name] = i;
    }
    else if (c == "npcinv")
        F.acts[(size_t)F.byName["BP_AI_Human_C_" + w[1]]].inv[w[2]] = (long long)num(w[3]);
    else if (c == "kill")
        F.acts[(size_t)F.byName["BP_AI_Human_C_" + w[1]]].alive = false;
    else if (c == "npcuid")
        F.acts[(size_t)F.byName["BP_AI_Human_C_" + w[1]]].uid = (long long)num(w[2]);
    else if (c == "natbody")
    {
        if (w[2] == "-")
            F.natB.erase(w[1]);
        else
            F.natB[w[1]] = {w[2], (int)num(w[3])};
    }
    else if (c == "rmoff")
        F.rmOff = w[1] == "1";
    else if (c == "natfail")
        F.natFail = w[1] == "1";
    else if (c == "res")
    {
        std::string v;
        for (size_t i = 2; i < w.size(); ++i)
            v += (i > 2 ? "\r\n" : "") + w[i];
        for (size_t i = 0; (i = v.find("\\t", i)) != std::string::npos;)
            v.replace(i, 2, "\t");
        F.res[w[1]] = v + "\r\n";
    }
    else if (c == "file")
    {
        std::string v;
        for (size_t i = 2; i < w.size(); ++i)
            v += (i > 2 ? "\n" : "") + w[i];
        for (size_t i = 0; (i = v.find("\\t", i)) != std::string::npos;)
            v.replace(i, 2, "\t");
        F.writeText(w[1], v + "\n");
    }
    else if (c == "newpawn")
        F.pawnGen += 1;
    else if (c == "newworld")
        F.wkGen += 1;
    else if (c == "gs")
    {
        if (w[1] == "-")
            F.gs.reset();
        else
            F.gs = num(w[1]);
    }
    else if (c == "ainv")
    {
        auto f = F.byName.find(w[1]);
        if (f != F.byName.end())
            F.acts[(size_t)f->second].inv[w[2]] = (long long)num(w[3]);
    }
    else if (c == "take")
    {
        auto f = F.byName.find(w[1]);
        if (f != F.byName.end())
        {
            long long &c2 = F.acts[(size_t)f->second].inv[w[2]];
            long long n = std::min(c2, (long long)num(w[3]));
            c2 -= n;
            if (c2 <= 0)
                F.acts[(size_t)f->second].inv.erase(w[2]);
            F.acts[0].inv[w[2]] += n;
        }
    }
    else if (c == "put")
    {
        auto f = F.byName.find(w[1]);
        if (f != F.byName.end())
        {
            long long &c2 = F.acts[0].inv[w[2]];
            long long n = std::min(c2, (long long)num(w[3]));
            c2 -= n;
            if (c2 <= 0)
                F.acts[0].inv.erase(w[2]);
            F.acts[(size_t)f->second].inv[w[2]] += n;
        }
    }
    else if (c == "myst" || c == "ast")
    {
        size_t o = c == "ast" ? 1 : 0;
        Act *a = o ? (F.byName.count(w[1]) ? &F.acts[(size_t)F.byName[w[1]]] : nullptr) : &F.acts[0];
        s2x_is::Inst i;
        i.st.sid = w[1 + o];
        if (a && s2x_is::dec(w.size() > 2 + o ? w[2 + o] : "", i.st))
        {
            F.fixInst(a);
            i.uid = ++F.nextUid;
            i.n = 1;
            a->inv[i.st.sid] += 1;
            a->st.push_back(i);
        }
        else
            emit("BAD " + l);
    }
    else if (c == "puti" || c == "takei" || c == "dropi")
    {
        Act *box = nullptr;
        if (c == "dropi")
        {
            F.loadMeshes();
            Act g;
            g.name = w[1];
            g.cls = "BP_StaticItemContainer_C";
            g.mesh = F.sid2mesh[w[2]];
            g.pos = {num(w[4]), num(w[5]), num(w[6])};
            g.cont = true;
            F.acts.push_back(g);
            F.byName[g.name] = (int)F.acts.size() - 1;
        }
        if (F.byName.count(w[1]))
            box = &F.acts[(size_t)F.byName[w[1]]];
        Act *me = &F.acts[0];
        Act *from = c == "takei" ? box : me;
        Act *to = c == "takei" ? me : box;
        s2x_is::IState want;
        want.sid = w[2];
        if (!from || !to || !s2x_is::dec(w.size() > 3 ? w[3] : "", want))
        {
            emit("BAD " + l);
            return;
        }
        F.fixInst(from);
        F.fixInst(to);
        int best = -1;
        for (size_t k = 0; k < from->st.size(); ++k)
            if (s2x_is::same(from->st[k].st, want))
            {
                best = (int)k;
                break;
            }
        if (want.plain() || best < 0)
        {
            if (!want.plain())
            {
                emit("BAD no instance " + l);
                return;
            }
            if (from->inv[want.sid] <= 0)
            {
                emit("BAD none " + l);
                return;
            }
            if (--from->inv[want.sid] <= 0)
                from->inv.erase(want.sid);
            to->inv[want.sid] += 1;
            return;
        }
        s2x_is::Inst i = from->st[(size_t)best];
        from->st.erase(from->st.begin() + best);
        if (--from->inv[want.sid] <= 0)
            from->inv.erase(want.sid);
        to->inv[want.sid] += 1;
        to->st.push_back(i);
    }
    else if (c == "pickupi")
    {
        auto f = F.byName.find(w[1]);
        if (f == F.byName.end())
        {
            emit("BAD " + l);
            return;
        }
        Act &g = F.acts[(size_t)f->second];
        F.fixInst(&g);
        F.fixInst(&F.acts[0]);
        for (auto &kv : g.inv)
            F.acts[0].inv[kv.first] += kv.second;
        for (auto &i : g.st)
            F.acts[0].st.push_back(i);
        g.inv.clear();
        g.st.clear();
        g.pos = {0, 0, 0};
    }
    else if (c == "insts")
    {
        Act *a = w[1] == "me" ? &F.acts[0] : (F.byName.count(w[1]) ? &F.acts[(size_t)F.byName[w[1]]] : nullptr);
        std::string k;
        if (a)
        {
            std::vector<s2x_is::Inst> v;
            F.natInst(w[1] == "me" ? Fake::ME : F.objOf(F.byName[w[1]]), 0, true, v);
            std::vector<std::string> r;
            for (auto &i : v)
                r.push_back(s2x_is::show(i.st) + (i.n != 1 ? " x" + std::to_string(i.n) : std::string()));
            std::sort(r.begin(), r.end());
            for (auto &x : r)
                k += " | " + x;
        }
        emit("INSTS " + w[1] + k);
    }
    else if (c == "mine")
    {
        std::string k;
        for (auto &kv : F.acts[0].inv)
            if (kv.second != 0)
                k += " " + kv.first + "*" + std::to_string(kv.second);
        emit("MINE" + k);
    }
    else if (c == "myqi")
    {
        std::string k;
        for (auto &kv : F.acts[0].inv)
            if (kv.second != 0 && (isQuestItem(kv.first) || kv.first == "EchoE01"))
                k += " " + kv.first + "*" + std::to_string(kv.second);
        emit("MYQI" + k);
    }
    else if (c == "gcstat")
    {
        std::string k;
        for (uint64_t a : F.gcKeep)
        {
            Act *x = F.act(a / 16);
            k += " " + (x ? x->name : std::string("?"));
        }
        emit("GC mode=" + std::to_string(F.gcMode) + k);
    }
    else if (c == "inv")
    {
        auto f = F.byName.find(w[1]);
        std::string k;
        if (f != F.byName.end())
            for (auto &kv : F.acts[(size_t)f->second].inv)
                k += " " + kv.first + "*" + std::to_string(kv.second);
        emit("INV " + w[1] + k);
    }
    else if (c == "gone")
    {
        auto f = F.byName.find(w[1]);
        if (f != F.byName.end())
            F.acts[(size_t)f->second].live = false;
    }
    else if (c == "cont")
    {
        Act a;
        a.name = w[1] + "_" + w[2];
        a.cls = w[1];
        a.pos = {num(w[3]), num(w[4]), num(w[5])};
        a.cont = true;
        a.cc = true;
        F.acts.push_back(a);
        F.byName[a.name] = (int)F.acts.size() - 1;
    }
    else if (c == "open")
        F.ia = w[1] == "-" ? -1 : F.byName.count(w[1]) ? F.byName[w[1]] : -1;
    else if (c == "vis")
        F.vis = w[1] == "1";
    else if (c == "use")
    {
        auto f = F.byName.find(w[1]);
        if (f == F.byName.end())
            emit("STUB use ? " + w[1]);
        else if (!F.acts[(size_t)f->second].ion)
            emit("STUB no prompt on " + w[1] + ": cannot open");
        else
        {
            F.ia = f->second;
            F.vis = true;
            emit("STUB window open " + w[1]);
        }
    }
    else if (c == "key")
        F.keyDown = w[1] == "1";
    else if (c == "latch")
        F.latch = F.t;
    else if (c == "part")
    {
        size_t p = l.find(w[1], 4) + w[1].size();
        while (p < l.size() && l[p] == ' ')
            ++p;
        F.parts[w[1]] = l.substr(p);
    }
    else if (c == "nopart")
        F.parts.erase(w[1]);
    else if (c == "aa")
        F.aa = w[1] == "1";
    else if (c == "worldopen")
        F.open = w[1] == "1";
    else if (c == "mark")
        emit("MARK t=" + w[1]);
    else if (c == "lootbody")
    {
        Act a;
        a.name = "BP_AI_Human_C_" + w[1];
        a.cls = "BP_AI_Human_C";
        a.pos = {num(w[2]), num(w[3]), num(w[4])};
        a.alive = w[5] == "1";
        a.lb = true;
        a.mh = 5000;
        a.uid = (long long)num(w[6]);
        F.acts.push_back(a);
        F.byName[a.name] = (int)F.acts.size() - 1;
    }
    else if (c == "send" || c == "remove")
    {
        std::string a = w.size() > 2 ? w[2] : "", b = w.size() > 3 ? w[3] : "", d = w.size() > 4 ? w[4] : "",
                    e = w.size() > 5 ? w[5] : "";
        bool ok = c == "send" ? itemSend(w[1], a, b, d) : itemRemove(w[1], a, b, d);
        (void)e;
        emit(std::string("RET ") + (ok ? "true" : "false"));
    }
    else if (c == "idropnow")
        emit("IDROPNOW " + idropNow(w[1], (long long)num(w[2])));
    else if (c == "camp")
        F.cid = w.size() > 1 ? w[1] : "";
    else if (c == "rotate")
        campaignRotated();
    else if (c == "rm")
        std::remove(F.path(w[1]).c_str());
    else if (c == "status")
        emit("STATUS " + status());
    else if (c == "tick")
        tick100();
    else if (c == "outcl")
        emit("OUTCL " + outCl());
    else if (c == "out")
        emit("OUT " + outK() + "|" + outLoot() + "|" + outU());
    else if (c == "mc")
    {
        F.mcOn = w[1] != "0";
        F.nviews = w.size() > 2 ? (int)num(w[2]) : 1;
        if (w.size() > 3)
            F.me = (int)num(w[3]);
    }
    else if (c == "mcworld")
        F.mcWorld = w[1] == "1";
    else if (c == "remote")
    {
        F.remOn = true;
        F.remX = num(w[1]);
        F.remY = num(w[2]);
    }
    else if (c == "fakespawn")
        F.fakeSp = w[1] == "1";
    else if (c == "natstub")
        F.natStub = w[1] == "1";
    else if (c == "swapok")
        F.swapOk = w[1] == "1";
    else if (c == "vpart")
    {
        int v = (int)num(w[1]);
        std::string val;
        for (size_t i = 3; i < w.size(); ++i)
            val += (i > 3 ? " " : "") + w[i];
        if (v == 0)
            F.parts[w[2]] = val;
        else
            F.vparts[v][w[2]] = val;
    }
    else if (c == "vnopart")
    {
        int v = (int)num(w[1]);
        if (v == 0)
            F.parts.erase(w[2]);
        else
            F.vparts[v].erase(w[2]);
    }
    else if (c == "vdown")
        F.vdown[(int)num(w[1])] = w[2] == "1";
    else if (c == "vsess")
        F.vsess[(int)num(w[1])] = (int)num(w[2]);
    else if (c == "vpos")
        F.vpos[(int)num(w[1])] = {num(w[2]), num(w[3]), num(w[4])};
    else if (c == "item")
    {
        Act a;
        a.name = w[1];
        a.cls = w[2];
        a.pos = {num(w[3]), num(w[4]), num(w[5])};
        if (w.size() > 6)
            a.mesh = w[6];
        a.cont = true;
        F.acts.push_back(a);
        F.byName[a.name] = (int)F.acts.size() - 1;
    }
    else if (c == "nodeapply")
        F.nodeApply = w[1] == "1";
    else if (c == "dropitem")
    {
        F.loadMeshes();
        F.acts[0].inv[w[2]] -= (long long)num(w[3]);
        Act a;
        a.name = w[1];
        a.cls = "BP_StaticItemContainer_C";
        a.mesh = F.sid2mesh[w[2]];
        a.pos = {num(w[4]), num(w[5]), num(w[6])};
        a.cont = true;
        F.acts.push_back(a);
        F.byName[a.name] = (int)F.acts.size() - 1;
    }
    else if (c == "worlditem")
    {
        F.loadMeshes();
        Act a;
        a.name = w[1];
        a.cls = "BP_StaticItemContainer_C";
        a.mesh = F.sid2mesh[w[2]];
        a.pos = {num(w[3]), num(w[4]), num(w[5])};
        a.cont = true;
        F.acts.push_back(a);
        F.byName[a.name] = (int)F.acts.size() - 1;
    }
    else if (c == "pickup")
    {
        auto f = F.byName.find(w[1]);
        if (f != F.byName.end())
            F.acts[(size_t)f->second].pos = {0, 0, 0};
        F.acts[0].inv[w[2]] += (long long)num(w[3]);
    }
    else if (c == "dstat")
        emit("DSTAT " + status());
    else if (c == "presave")
        s2m_items_before_save();
    else if (c == "mv" || c == "glide" || c == "where")
    {
        // mv/glide/where take an actor name, or a prefix ending in '*'.
        const std::string &nm = w[1];
        const bool pre = !nm.empty() && nm.back() == '*';
        for (auto &a : F.acts)
        {
            if (pre ? a.name.compare(0, nm.size() - 1, nm, 0, nm.size() - 1) != 0 : a.name != nm)
                continue;
            if (c == "mv")
                a.pos = {num(w[2]), num(w[3]), num(w[4])};
            else if (c == "glide")
            {
                a.vel = {num(w[2]), num(w[3]), num(w[4])};
                a.glide = a.vel.x != 0 || a.vel.y != 0 || a.vel.z != 0;
            }
            else
                emit("WHERE " + a.name + " " + std::to_string((long long)std::llround(a.pos.x)) + " " +
                     std::to_string((long long)std::llround(a.pos.y)) + " " +
                     std::to_string((long long)std::llround(a.pos.z)));
        }
    }
    else if (c == "dropmany")
    {
        // dropmany <prefix> <first> <count> <sid> <x> <y> <z> <dx> <dy>: drops <count> items one after another
        F.loadMeshes();
        const int first = (int)num(w[2]), n = (int)num(w[3]);
        for (int k = 0; k < n; ++k)
        {
            F.acts[0].inv[w[4]] -= 1;
            Act a;
            a.name = w[1] + std::to_string(first + k);
            a.cls = "BP_StaticItemContainer_C";
            a.mesh = F.sid2mesh[w[4]];
            a.pos = {num(w[5]) + num(w[8]) * k, num(w[6]) + num(w[9]) * k, num(w[7])};
            a.cont = true;
            F.acts.push_back(a);
            F.byName[a.name] = (int)F.acts.size() - 1;
        }
    }
    else if (c == "pick")
    {
        auto f = F.byName.find(w[1]);
        if (f != F.byName.end())
            F.acts[(size_t)f->second].live = false;
    }
    else if (c == "hidden")
    {
        auto f = F.byName.find(w[1]);
        emit("HIDDEN " + w[1] + " " + (f != F.byName.end() && F.acts[(size_t)f->second].hid ? "1" : "0"));
    }
    else if (c == "inter")
    {
        auto f = F.byName.find(w[1]);
        std::string s;
        if (f != F.byName.end())
            for (auto &k : F.acts[(size_t)f->second].ic)
                s += " " + k.first + "=" + (k.second ? "1" : "0");
        emit("INTER " + w[1] + s);
    }
    else if (c == "press")
    {
        auto f = F.byName.find(w[1]);
        std::string r = "none";
        if (f != F.byName.end())
            for (auto &k : F.acts[(size_t)f->second].ic)
                if (k.second && (k.first == "DeadBody" || k.first == "NPCComponent"))
                {
                    r = k.first == "DeadBody" ? "drag" : "search";
                    break;
                }
        emit("PRESS " + w[1] + " " + r);
    }
    else if (c == "drag")
    {
        auto f = F.byName.find(w[1]);
        if (f != F.byName.end())
            for (auto &k : F.acts[(size_t)f->second].ic)
                if (k.first == "DeadBody")
                    k.second = w[2] == "1";
    }
    else if (c == "mcout")
        emit("MCOUT " + outKH() + outGH() + outGC() + outGR() + outUR() + outYR() + outCLH() + "|" + outGround() + "|" +
             outStash() + "|" + outU());
    else
        emit("BAD " + l);
}

struct TxStat
{
    size_t bytes = 0, frames = 0, rows = 0;
    std::string last;
    double lastAt = -1e9;
};
struct Node
{
    std::string nm;
    Fake F;
    void *st = nullptr;
    std::string x1, inject;
    bool up = true, drop = false;
    std::map<std::string, TxStat> tx;
};

std::string x1Of()
{
    return outK() + outLoot() + outGround() + outU() + outStash() + outArt() + outCl() + outKH() + outGH() + outGC() +
           outGR() + outUR() + outYR() + outCLH() + outIDR() + outIDM() + outIDS() + outIDU();
}

std::map<std::string, std::string> tagsOf(const std::string &x1)
{
    std::map<std::string, std::string> r;
    size_t i = 0;
    std::vector<std::pair<std::string, size_t>> at;
    while ((i = x1.find('#', i)) != std::string::npos)
    {
        size_t j = i + 1;
        while (j < x1.size() && ((x1[j] >= 'A' && x1[j] <= 'Z') || (x1[j] >= '0' && x1[j] <= '9')))
            ++j;
        if (j > i + 1 && j < x1.size() && x1[j] == ':' && x1[i + 1] >= 'A' && x1[i + 1] <= 'Z')
            at.push_back({x1.substr(i + 1, j - i - 1), i});
        i = j;
    }
    for (size_t k = 0; k < at.size(); ++k)
    {
        size_t b = at[k].second + at[k].first.size() + 2;
        size_t e = k + 1 < at.size() ? at[k + 1].second : x1.size();
        if (!r.count(at[k].first))
            r[at[k].first] = x1.substr(b, e - b);
    }
    return r;
}

void enter(Node &n)
{
    g_nm = n.nm + " ";
    bind(&n.F);
    swapState(n.st);
}
void leaveNode(Node &n)
{
    n.st = swapState(nullptr);
    g_nm.clear();
}
void setView(Fake &F, int v, const std::map<std::string, std::string> &m)
{
    if (v == 0)
        F.parts = m;
    else
        F.vparts[v] = m;
}

std::string dataOf(const std::string &q, const char *n)
{
    size_t p = q.rfind("s2u_qitems.tsv");
    return p == std::string::npos ? std::string() : q.substr(0, p) + n;
}
std::string dropOf(const std::string &q)
{
    return dataOf(q, "s2u_drop.tsv");
}

int runMc(std::ifstream &in, int n, const std::string &root, const std::string &lootTsv, const std::string &qTsv)
{
    std::vector<Node> N((size_t)n);
    for (int k = 0; k < n; ++k)
    {
        Node &d = N[(size_t)k];
        d.nm = k == 0 ? "h" : "c" + std::to_string(k);
        d.F.isHost = k == 0;
        d.F.me = k;
        d.F.mcOn = true;
        d.F.mcWorld = true;
        d.F.nviews = std::max(1, n - 1);
        d.F.lootTsv = lootTsv;
        d.F.qTsv = qTsv;
        d.F.dropTsv = dropOf(qTsv);
        d.F.shareTsv = dataOf(qTsv, "s2u_qshare.tsv");
        d.F.pfx = d.nm + "_";
    }
    auto byName = [&](const std::string &s2) -> Node * {
        for (auto &d : N)
            if (d.nm == s2)
                return &d;
        return nullptr;
    };
    double T = 0, txT0 = 0;
    std::string l;
    while (std::getline(in, l))
    {
        if (!l.empty() && l.back() == '\r')
            l.pop_back();
        auto w = words(l);
        if (w.empty() || w[0][0] == '#')
            continue;
        if (w[0][0] == '@')
        {
            std::string who = w[0].substr(1);
            std::string rest = l.substr(l.find(w[0]) + w[0].size());
            while (!rest.empty() && rest[0] == ' ')
                rest.erase(0, 1);
            auto w2 = words(rest);
            if (w2.empty())
                continue;
            for (auto &d : N)
            {
                if (who != "all" && who != d.nm)
                    continue;
                d.F.t = T;
                enter(d);
                cmd(d.F, rest, w2, root);
                leaveNode(d);
            }
            continue;
        }
        const std::string &c = w[0];
        if (c == "run")
        {
            double end = T + num(w[1]) - 1e-9;
            while (T < end)
            {
                T = std::round((T + 0.1) * 10) / 10;
                for (auto &d : N)
                {
                    if (!d.up)
                        continue;
                    d.F.t = T;
                    for (auto &a : d.F.acts)
                        if (a.glide && a.phys)
                            a.pos = {a.pos.x + a.vel.x * 0.1, a.pos.y + a.vel.y * 0.1, a.pos.z + a.vel.z * 0.1};
                    enter(d);
                    tick100();
                    d.x1 = x1Of() + d.inject;
                    leaveNode(d);
                    // Wire accounting: #IDS counts when its payload changed or the 5 s keyframe is due (the slow
                    // tag path does not resend an unchanged body in between), #IDM counts every non-empty tick.
                    const auto tg = tagsOf(d.x1);
                    for (const char *tag : {"IDS", "IDM"})
                    {
                        auto it = tg.find(tag);
                        if (it == tg.end() || it->second.empty())
                            continue;
                        TxStat &s = d.tx[tag];
                        if (tag[2] == 'S' && it->second == s.last && T - s.lastAt < 5.0)
                            continue;
                        s.last = it->second;
                        s.lastAt = T;
                        s.bytes += it->second.size() + 5;
                        s.frames += 1;
                        s.rows += (size_t)std::count(it->second.begin(), it->second.end(), '|') + 1;
                    }
                }
                Node &h = N[0];
                for (int k = 1; k < n; ++k)
                {
                    Node &d = N[(size_t)k];
                    int v = k - 1;
                    h.F.vdown[v] = !d.up;
                    if (d.up && !d.drop)
                    {
                        setView(h.F, v, tagsOf(d.x1));
                        h.F.vpos[v] = d.F.acts[0].pos;
                        setView(d.F, 0, tagsOf(h.x1));
                        d.F.vpos[0] = h.F.acts[0].pos;
                    }
                }
            }
        }
        else if (c == "mark")
            emit("MARK t=" + w[1]);
        else if (c == "txreset")
        {
            for (auto &d : N)
                d.tx.clear();
            txT0 = T;
        }
        else if (c == "tx" || c == "txmax")
        {
            // tx <node> <TAG>: sent frames/rows/bytes since txreset.
            // txmax <node> <TAG> <frames|rows|bytes> <max>: bytes is per second.
            Node *d = byName(w[1]);
            if (!d)
            {
                emit("BAD " + l);
                continue;
            }
            const TxStat s = d->tx[w[2]];
            if (c == "tx")
                emit("TX " + w[1] + " " + w[2] + " frames=" + std::to_string(s.frames) +
                     " rows=" + std::to_string(s.rows));
            else
            {
                const double v = w[3] == "bytes" ? (double)s.bytes / std::max(0.1, T - txT0)
                                                 : (w[3] == "rows" ? (double)s.rows : (double)s.frames);
                emit("TXMAX " + w[1] + " " + w[2] + " " + w[3] + "<=" + w[4] + " " + (v <= num(w[4]) ? "ok" : "OVER"));
            }
        }
        else if (c == "leave" || c == "join")
        {
            Node *d = byName(w[1]);
            if (!d || d == &N[0])
            {
                emit("BAD " + l);
                continue;
            }
            int v = (int)(d - &N[0]) - 1;
            if (c == "leave")
            {
                d->up = false;
                N[0].F.vdown[v] = true;
                N[0].F.vparts[v].clear();
            }
            else
            {
                enter(*d);
                reset();
                leaveNode(*d);
                d->st = nullptr;
                d->F.parts.clear();
                d->up = true;
                N[0].F.vsess[v] += 1;
                N[0].F.vdown[v] = false;
            }
            emit(std::string(c == "leave" ? "LEAVE " : "JOIN ") + w[1]);
        }
        else if (c == "restart")
        {
            Node *d = byName(w[1]);
            if (!d)
            {
                emit("BAD " + l);
                continue;
            }
            enter(*d);
            reset();
            leaveNode(*d);
            d->st = nullptr;
            d->F.parts.clear();
            d->F.vparts.clear();
            d->F.pawnGen += 1;
            if (d != &N[0])
                N[0].F.vsess[(int)(d - &N[0]) - 1] += 1;
            emit("RESTART " + w[1]);
        }
        else if (c == "drop")
        {
            Node *d = byName(w[1]);
            if (d)
                d->drop = w[2] == "1";
        }
        else if (c == "inject")
        {
            Node *d = byName(w[1]);
            if (d)
                d->inject = w[2] == "-" ? std::string() : w[2];
        }
        else if (c == "x1")
        {
            Node *d = byName(w[1]);
            if (d)
                emit("X1 " + w[1] + " " + d->x1);
        }
        else
            emit("BAD " + l);
    }
    for (auto &d : N)
    {
        enter(d);
        reset();
        leaveNode(d);
    }
    std::ofstream o(root + "run.log", std::ios::binary);
    for (auto &s2 : g_out)
        o << s2 << "\n";
    return 0;
}

int runScenario(const std::string &scen, const std::string &root, const std::string &lootTsv, const std::string &qTsv)
{
    g_root = root;
    Fake F;
    F.lootTsv = lootTsv;
    F.qTsv = qTsv;
    F.dropTsv = dropOf(qTsv);
    F.shareTsv = dataOf(qTsv, "s2u_qshare.tsv");
    bind(&F);
    reset();
    std::ifstream in(scen, std::ios::binary);
    if (!in)
        return 2;
    std::string l;
    while (std::getline(in, l))
    {
        if (!l.empty() && l.back() == '\r')
            l.pop_back();
        auto w = words(l);
        if (w.empty() || w[0][0] == '#')
            continue;
        if (w[0] == "nodes")
            return runMc(in, (int)num(w[1]), root, lootTsv, qTsv);
        cmd(F, l, w, root);
    }
    std::ofstream o(root + "run.log", std::ios::binary);
    for (auto &s : g_out)
        o << s << "\n";
    return 0;
}

int fails = 0;
void check(bool ok, const char *what)
{
    if (!ok)
    {
        ++fails;
        std::printf("FAIL %s\n", what);
    }
}

int unit()
{
    using namespace pure;
    auto xi = xItems("A545Ax30|MedkitCx2|badx");
    check(xi.size() == 2 && xi[0].sid == "A545A" && xi[0].n == 30 && xi[1].n == 2, "xItems");
    check(fmt0(2.5) == "2" || fmt0(2.5) == "3", "fmt0");
    check(lockId("BP_Box_C", 123.4, -56.7, 0) == "BP_Box_C@12,-6,0", "lockId");
    Counts a{{"A", 1}, {"B", 2}}, b{{"A", 3}, {"B", 2}, {"C", 1}};
    check(invDelta(a, b) == "Ax2,Cx1", "invDelta");
    check(invDelta(b, a) == "", "invDelta none");
    check(clEnc({}) == "-", "clEnc empty");
    check(clEnc({{"B", 2}, {"A", 1}}) == "A*1.B*2", "clEnc order");
    Counts d = clDec("A*1.B*2");
    check(d.size() == 2 && d["A"] == 1 && d["B"] == 2, "clDec");
    check(clDec("-").empty(), "clDec dash");
    Counts s = clAdd({{"A", 1}}, {{"A", 2}, {"B", 1}});
    check(s["A"] == 3 && s["B"] == 1, "clAdd");
    long long kx, ky, kz;
    std::string kp;
    check(keyParts("BP_Box_C@12,-6,0", kp, kx, ky, kz) && kp == "BP_Box_C@" && kx == 12 && ky == -6 && kz == 0,
          "keyParts");
    check(keyClose("P@1,2,3", "P@2,2,3", true, 1) && !keyClose("P@1,2,3", "P@3,2,3", true, 1) &&
              !keyClose("P@1,2,3", "P@2,2,3", false, 1),
          "keyClose");
    std::set<std::string> m{"P@2,2,3"};
    check(keyGet(m, "P@1,2,3", true, 1).value_or("") == "P@2,2,3" && !keyGet(m, "P@1,2,3", false, 1), "keyGet");
    auto nb = nodeBits("S2U_P_", "Medkit", 1500);
    check(nb.size() == 17 && nb[0] == "S2U_P_Medkit_512", "nodeBits");
    double x, y, z;
    check(idCoords("BP_Box_C@12,-6,0", x, y, z) && x == 12 && y == -6 && z == 0, "idCoords");
    check(tokOk("Ab_1-2.3") && !tokOk("a b") && !tokOk(""), "tokOk");
    check(stripWs(" a b\t\n") == "ab", "stripWs");
    check(qgGive(3, 3, 0) == 3 && qgGive(3, 3, 3) == 0 && qgGive(3, 4, 2) == 2 && qgGive(1, 1, 5) == 0 &&
              qgGive(2, 5, 4) == 1,
          "qgGive");
    std::string qk = qgKey("qc", "wBP_Box_C@1,2,3", "EchoE01", 2, 2, "c1");
    check(qk == "qc@wBP_Box_C@1,2,3;EchoE01;2;2;c1", "qgKey");
    std::string k1, k2, k3, k4;
    long long n1 = 0, n2 = 0;
    check(qgParse(qk, k1, k2, k3, n1, n2, k4) && k1 == "qc" && k2 == "wBP_Box_C@1,2,3" && k3 == "EchoE01" && n1 == 2 &&
              n2 == 2 && k4 == "c1",
          "qgParse");
    check(qgParse("qg@bh7;EchoE01;1;1;h.1", k1, k2, k3, n1, n2, k4) && k1 == "qg" && k4 == "h.1", "qgParse qg");
    check(!qgParse("qg@bh7;EchoE01;0;1;h.1", k1, k2, k3, n1, n2, k4), "qgParse n0");
    check(!qgParse("qg@bh7;Echo E01;1;1;h", k1, k2, k3, n1, n2, k4) &&
              !qgParse("qg@bh7;EchoE01;1;1;h|x", k1, k2, k3, n1, n2, k4),
          "qgParse bad chars");
    check(!qgParse("qg@b|7;EchoE01;1;1;h", k1, k2, k3, n1, n2, k4) &&
              !qgParse("qg@bh7;EchoE01;1;1", k1, k2, k3, n1, n2, k4) &&
              !qgParse("qx@bh7;EchoE01;1;1;h", k1, k2, k3, n1, n2, k4),
          "qgParse shape");
    check(!qgParse("qg@bh7;EchoE01;1x;1;h", k1, k2, k3, n1, n2, k4) &&
              !qgParse("qg@bh7;EchoE01;1234567890;1;h", k1, k2, k3, n1, n2, k4),
          "qgParse digits");
    Counts led;
    ssOps(led, "+A545Ax30,+MedkitCx2,-A545Ax10");
    check(led["A545A"] == 20 && led["MedkitC"] == 2, "ssOps");
    std::printf("unit: %s\n", fails ? "FAIL" : "ok");
    return fails;
}

std::string slurp(const std::string &p)
{
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static bool loggedSince(size_t mark, const std::string &sub)
{
    for (size_t i = mark; i < g_out.size(); ++i)
        if (g_out[i].find(sub) != std::string::npos)
            return true;
    return false;
}

int roleSwitch()
{
    std::filesystem::path rp = std::filesystem::temp_directory_path() / "nola_items_role";
    std::filesystem::create_directories(rp);
    std::string root = rp.string() + "\\";
    auto put = [&](const char *n, const std::string &t) {
        std::ofstream(root + n, std::ios::binary | std::ios::trunc) << t;
    };
    int before = fails;
    for (int pass = 0; pass < 2; ++pass)
    {
        bool on = pass == 0;
        put("stash_ledger.txt", "1.0\t+HostKitx5\n");
        put("art_taken.txt", "2\t99999\n");
        put("s2u_artspawn.tsv", "A1\tone\t100\t200\t300\nB2\ttwo\t5000\t6000\t700\n");
        put("taken.txt", "");
        g_root = root;
        Fake F;
        F.isHost = false;
        F.fl["artsync"] = FlagV{true, 2, ""};
        F.fl["rolereset"] = FlagV{true, on ? 1.0 : 0.0, ""};
        bind(&F);
        reset();
        std::string c = stashNote("+ClientKitx1");
        outArt();
        F.isHost = true;
        roleChanged();
        std::string h = stashNote("+NewKitx2");
        bool art = artPlaceTaken(1, "host");
        std::string at = slurp(root + "art_taken.txt");
        std::string led = slurp(root + "stash_ledger.txt");
        if (on)
        {
            check(c == "ClientKitx1", "role: client stash before the switch");
            check(h == "HostKitx5,NewKitx2", "role: client -> host reloads the host stash book");
            check(art && at.find("2\t") != std::string::npos && at.find("1\t") != std::string::npos,
                  "role: client -> host keeps the art_taken.txt rows on the next save");
            check(led.find("+HostKitx5") != std::string::npos && led.find("+NewKitx2") != std::string::npos,
                  "role: host stash ledger keeps the old ops");
            F.isHost = false;
            roleChanged();
            check(stashNote("+Ax1") == "Ax1", "role: host -> client drops the host book from the client stash");
        }
        else
            check(h == "ClientKitx1,NewKitx2" && at.find("2\t") == std::string::npos,
                  "role: rolereset=0 keeps the old behaviour");
        reset();
        bind(nullptr);
    }
    // Host -> Client (tkReset) -> Host preserves host taken_mine.txt and qshare_mine.txt
    {
        std::filesystem::path iso = std::filesystem::temp_directory_path() / "nola_items_sidecar_iso";
        std::error_code ec;
        std::filesystem::remove_all(iso, ec);
        std::filesystem::create_directories(iso);
        std::string iroot = iso.string() + "\\";
        auto iput = [&](const char *n, const std::string &t) {
            std::ofstream(iroot + n, std::ios::binary | std::ios::trunc) << t;
        };
        iput("taken.txt", "item@100,200,300;BP_ItemContainer_C;Bandage\n");
        iput("taken_mine.txt", "item@100,200,300;BP_ItemContainer_C;Bandage\n");
        iput("qshare_mine.txt", "c|cAB12;EchoE01\n");
        g_root = iroot;
        Fake F;
        F.isHost = true;
        F.fl["taken"] = FlagV{true, 1, ""};
        F.fl["takenown"] = FlagV{true, 1, ""};
        F.fl["loot"] = FlagV{true, 1, ""};
        F.fl["qshare"] = FlagV{true, 1, ""};
        bind(&F);
        reset();
        F.t = 1.0;
        tick100();
        // Switch to Client and trigger tkReset via host campaign change in #X
        F.isHost = false;
        roleChanged();
        F.parts["X"] = "=campA|item@10,20,30;BP_ItemContainer_C;Bread";
        F.t = 2.0;
        tick100();
        F.parts["X"] = "=campB|item@40,50,60;BP_ItemContainer_C;Vodka";
        F.t = 3.0;
        tick100();
        check(slurp(iroot + "taken_mine.txt").find("item@100,200,300;BP_ItemContainer_C;Bandage") != std::string::npos,
              "sidecar: client tkReset preserves host taken_mine.txt");
        check(slurp(iroot + "qshare_mine.txt").find("c|cAB12;EchoE01") != std::string::npos,
              "sidecar: client tkReset preserves host qshare_mine.txt");
        check(std::filesystem::exists(iso / "client_taken_mine.txt") &&
                  std::filesystem::exists(iso / "client_qshare_mine.txt"),
              "sidecar: client tkReset writes client_taken_mine.txt and client_qshare_mine.txt");
        // Switch back to Host and verify host sidecars remain intact
        F.parts.clear();
        F.isHost = true;
        roleChanged();
        F.t = 4.0;
        tick100();
        check(slurp(iroot + "taken_mine.txt").find("item@100,200,300;BP_ItemContainer_C;Bandage") !=
                      std::string::npos &&
                  slurp(iroot + "qshare_mine.txt").find("c|cAB12;EchoE01") != std::string::npos,
              "sidecar: Host -> Client (tkReset) -> Host keeps host sidecars intact");
        reset();
        bind(nullptr);
        std::filesystem::remove_all(iso, ec);
    }

    // #X epoch (g=) change: the client replaces only the replicated taken ledger; the mine ledger stays intact.
    {
        std::filesystem::path gp = std::filesystem::temp_directory_path() / "nola_items_taken_gen";
        std::error_code ec;
        std::filesystem::create_directories(gp, ec);
        g_root = gp.string() + "\\";
        Fake F;
        F.isHost = true;
        F.fl["taken"] = FlagV{true, 1, ""};
        F.fl["loot"] = FlagV{true, 1, ""};
        bind(&F);
        reset();
        F.t = 1.0;
        tick100();
        F.isHost = false;
        roleChanged();
        F.parts["X"] = "=campE|g=5|item@10,20,30;BP_ItemContainer_C;Bread";
        F.t = 2.0;
        tick100();
        S().tk.mine.insert("item@sentinel");
        const size_t mark = g_out.size();
        F.parts["X"] = "=campE|g=6|item@40,50,60;BP_ItemContainer_C;Vodka";
        F.t = 3.0;
        tick100();
        check(loggedSince(mark, "items.taken_resync act=host_gen_changed prev=5 cur=6"),
              "gen: a host epoch change on #X logs items.taken_resync");
        check(!loggedSince(mark, "items.taken_reset"), "gen: a host epoch change does not call tkReset");
        check(S().tk.set.count("item@10,20,30;BP_ItemContainer_C;Bread") == 0 &&
                  S().tk.set.count("item@40,50,60;BP_ItemContainer_C;Vodka") == 1,
              "gen: a host epoch change replaces the replicated taken set");
        check(S().tk.mine.count("item@sentinel") == 1, "gen: a host epoch change keeps the client mine ledger");
        reset();
        bind(nullptr);
        std::filesystem::remove_all(gp, ec);
    }

    // Host roleChanged (save load / rollback) bumps the ledger epoch so the next #X carries a fresh g=.
    {
        Fake F;
        F.isHost = true;
        F.cid = "campR";
        F.fl["taken"] = FlagV{true, 1, ""};
        F.fl["loot"] = FlagV{true, 1, ""};
        bind(&F);
        reset();
        F.t = 1.0;
        tick100();
        const uint64_t e0 = S().tk.epoch;
        roleChanged();
        check(S().tk.epoch > e0 && S().tk.peerEpoch == 0, "rollback: host roleChanged bumps the ledger epoch");
        F.t = 2.0;
        tick100();
        check(outLoot().find("#X:=campR|g=" + std::to_string(S().tk.epoch)) != std::string::npos,
              "rollback: the next host #X carries the bumped g= epoch");
        reset();
        bind(nullptr);
    }

    // A host load that rewrites taken.txt before the loaded world is scanned (the vault's load-start swap): the list
    // becomes the file's, the epoch of the next host #X moves so joiners follow, and the later key is gone from it.
    {
        std::filesystem::path sp = std::filesystem::temp_directory_path() / "nola_items_taken_swap";
        std::error_code ec;
        std::filesystem::remove_all(sp, ec);
        std::filesystem::create_directories(sp, ec);
        g_root = sp.string() + "\\";
        const std::string key = "item@10,20,30;BP_ItemContainer_C;Bread";
        std::ofstream(g_root + "taken.txt", std::ios::binary) << key << "\n";
        Fake F;
        F.isHost = true;
        F.cid = "campS";
        F.fl["taken"] = FlagV{true, 1, ""};
        F.fl["loot"] = FlagV{true, 1, ""};
        bind(&F);
        reset();
        F.t = 1.0;
        tick100();
        check(S().tk.set.count(key) == 1, "swap: the host starts with the campaign list");
        const uint64_t e0 = S().tk.epoch;
        std::ofstream(g_root + "taken.txt", std::ios::binary | std::ios::trunc) << "";
        roleChanged();
        F.t = 2.0;
        tick100();
        check(S().tk.list.empty() && S().tk.epoch > e0,
              "swap: the list becomes the rewritten file's and the epoch moves");
        check(outLoot().find("#X:=campS|g=" + std::to_string(S().tk.epoch)) != std::string::npos &&
                  outLoot().find(key) == std::string::npos,
              "swap: the next host #X carries the new epoch and not the later key");
        reset();
        bind(nullptr);
        std::filesystem::remove_all(sp, ec);
    }

    std::printf("role: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

class GroundWorld : public Fake
{
  public:
    std::map<std::string, std::string> files;
    bool hideFails = false;
    GroundWorld()
    {
        mcWorld = true;
        acts[0].pos = {5000, 100, 0};
        for (const char *k : {"ground", "taken", "loot"})
            fl[k] = FlagV{true, 1, ""};
        bind(this);
        reset();
    }
    ~GroundWorld()
    {
        reset();
        bind(nullptr);
    }
    bool readText(const std::string &n, std::string &out) override
    {
        auto i = files.find(n);
        if (i == files.end())
            return false;
        out = i->second;
        return true;
    }
    bool writeText(const std::string &n, const std::string &s) override
    {
        files[n] = s;
        return true;
    }
    bool appendText(const std::string &n, const std::string &s) override
    {
        files[n] += s;
        return true;
    }
    bool dataText(const std::string &, std::string &) override
    {
        return false;
    }
    bool setHidden(Obj o, bool on) override
    {
        return !hideFails && Fake::setHidden(o, on);
    }
    int item(double x, const std::string &mesh = "Bandage", const std::string &cls = "BP_ItemContainer_C")
    {
        Act a;
        a.name = "ground_" + std::to_string(acts.size());
        a.cls = cls;
        a.mesh = mesh;
        a.pos = {x, 300, 10};
        a.cont = true;
        acts.push_back(a);
        return (int)acts.size() - 1;
    }
    void step(double at)
    {
        t = at;
        tick100();
    }
};

int groundIdentity()
{
    int before = fails;
    const std::string take = "1;5200,300,10;BP_ItemContainer_C;Bandage";
    for (double gap : {14.0, 18.0, 100.0})
    {
        GroundWorld w;
        int a = w.item(5200), b = w.item(5200 + gap);
        w.ia = a;
        w.step(1);
        w.acts[a].live = false;
        w.ia = -1;
        w.step(2);
        w.step(7);
        w.step(12);
        check(!w.acts[b].hid, "ground: own pickup never sweeps a neighbour");
        check(w.files["taken.txt"].find("item@5200,300,10;") != std::string::npos,
              "ground: own pickup remains recorded");
    }
    for (bool host : {false, true})
    {
        GroundWorld w;
        w.isHost = host;
        int a = w.item(5204), b = w.item(5214);
        w.parts["G"] = take;
        w.step(1);
        check(w.acts[a].hid && !w.acts[b].hid, "ground: remote take tolerates settling without hiding its neighbour");
        w.parts.clear();
        w.step(7);
        check(!w.acts[b].hid, "ground: later sweep cannot select the next item");
        if (host)
        {
            w.acts[a].live = false;
            int streamed = w.item(5204);
            w.step(13);
            check(w.acts[streamed].hid && !w.acts[b].hid, "ground: streamed copy is still removed by its saved key");
        }
    }
    {
        GroundWorld w;
        int b = w.item(5218);
        w.parts["G"] = take;
        w.step(1);
        check(!w.acts[b].hid, "ground: missing copy cannot consume a neighbour");
        w.parts.clear();
        int a = w.item(5208);
        w.step(4);
        check(w.acts[a].hid && !w.acts[b].hid, "ground: pending take resolves when the actual copy appears");
    }
    {
        GroundWorld w;
        int a = w.item(5207), b = w.item(5192);
        w.parts["G"] = take;
        w.step(1);
        w.step(7);
        check(!w.acts[a].hid && !w.acts[b].hid, "ground: nearly equidistant copies hide neither actor");
    }
    {
        GroundWorld w;
        int a = w.item(5200, "Water"), b = w.item(5200, "Bandage", "OtherItemContainer_C"), c = w.item(5216);
        w.parts["G"] = take;
        w.step(1);
        w.step(7);
        check(!w.acts[a].hid && !w.acts[b].hid && !w.acts[c].hid,
              "ground: mesh, class and out-of-range copies stay distinct");
    }
    {
        GroundWorld w;
        w.files["taken.txt"] = "item@5200,300,10;BP_ItemContainer_C;Bandage\n";
        int a = w.item(5204), b = w.item(5214);
        w.step(1);
        w.acts[a].hid = false;
        w.step(7);
        check(w.acts[a].hid && !w.acts[b].hid,
              "ground: legacy taken key re-hides its settled copy without sweeping a neighbour");
    }
    {
        GroundWorld w;
        w.mcOn = true;
        w.nviews = 3;
        w.fl["mcitems"] = FlagV{true, 1, ""};
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.vparts[1]["G"] = "1;5300,300,10;BP_ItemContainer_C;Bandage";
        w.step(2);
        check(outGR().find("5300,300,10") != std::string::npos && status().find("gdup=0") != std::string::npos,
              "ground: different nearby items can belong to different players");
        w.vparts[1].clear();
        w.vparts[2]["G"] = take;
        w.step(3);
        check(status().find("gdup=1") != std::string::npos && outGR().find("3.0;") == std::string::npos,
              "ground: a second player taking the same key is still a duplicate");
    }
    for (const std::string cls : {"BP_ItemContainer_C", "BP_StaticItemContainer_C"})
        for (bool host : {false, true})
            for (double offset : {1.0, 3.0, 8.0, 13.0, 15.0})
            {
                GroundWorld w;
                w.isHost = host;
                int a = w.item(5200 + offset, "Bandage", cls), b = w.item(5230, "Bandage", cls);
                w.parts["G"] = "1;5200,300,10;" + cls + ";Bandage";
                w.step(1);
                w.parts.clear();
                w.step(7);
                check(w.acts[a].hid && !w.acts[b].hid, "ground: real settling offsets match once on either role");
            }
    for (double offset : {15.01, 16.0, 124.0})
    {
        GroundWorld w;
        int a = w.item(5200 + offset);
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.step(7);
        check(!w.acts[a].hid, "ground: outliers never widen the search radius");
    }
    for (bool reverse : {false, true})
    {
        GroundWorld w;
        int a = w.item(reverse ? 5192 : 5205), b = w.item(reverse ? 5205 : 5192);
        w.parts["G"] = take;
        w.step(1);
        w.step(7);
        check(!w.acts[a].hid && !w.acts[b].hid, "ground: 3 cm ambiguity margin is independent of enumeration order");
    }
    for (bool reverse : {false, true})
    {
        // Two identical Medkit actors stacked 3 cm apart at the same XY with a taken key at each
        // actor's own coordinate: each key must retire exactly one copy instead of deadlocking.
        GroundWorld w;
        int a = w.item(5200, "Medkit"), b = w.item(5200, "Medkit");
        w.acts[a].pos = {5200, 300, reverse ? 13.0 : 10.0};
        w.acts[b].pos = {5200, 300, reverse ? 10.0 : 13.0};
        size_t mark = g_out.size();
        w.parts["G"] = "1;5200,300,10;BP_ItemContainer_C;Medkit|2;5200,300,13;BP_ItemContainer_C;Medkit";
        w.step(1);
        int got = 0;
        bool deadlock = false;
        for (size_t i = mark; i < g_out.size(); ++i)
        {
            if (g_out[i].find("LOG items.ground_got ok=1") != std::string::npos)
                ++got;
            if (g_out[i].find("items.ground_got ok=0") != std::string::npos ||
                g_out[i].find("why=nearby_copies") != std::string::npos)
                deadlock = true;
        }
        check(w.acts[a].hid && w.acts[b].hid && got == 2 && !deadlock,
              "ground: stacked copies take one key each and retire both actors");
    }
    {
        // A pending take that times out names its nearest rejected candidate and why it was rejected.
        GroundWorld w;
        (void)w.item(5200, "Medkit");
        (void)w.item(5240, "Bandage");
        size_t mark = g_out.size();
        w.parts["G"] = "1;5200,300,10;BP_ItemContainer_C;Bandage";
        w.step(1);
        w.parts.clear();
        w.step(70);
        bool logged = false;
        for (size_t i = mark; i < g_out.size(); ++i)
            if (g_out[i].find("items.ground_got ok=0 why=timeout") != std::string::npos &&
                g_out[i].find("n_cls=2 mesh_rej=1 dist_rej=1 best_d=0 best_mesh=Medkit best_rej=mesh") !=
                    std::string::npos)
                logged = true;
        check(logged, "ground: timeout names the closest rejected candidate");
    }
    {
        GroundWorld w;
        int a = w.item(5200), b = w.item(5200.3);
        w.acts[a].hid = true;
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.step(7);
        w.acts[a].live = false;
        w.step(10);
        check(!w.acts[b].hid, "ground: hidden nearest copy cannot redirect a take to a visible sibling");
    }
    for (bool host : {false, true})
        for (int offset : {1, 4, 6, 7})
        {
            GroundWorld w;
            w.isHost = host;
            int a = w.item(5200), b = w.item(5214);
            w.ia = a;
            w.step(1);
            w.acts[a].live = false;
            w.ia = -1;
            w.step(2);
            w.parts["G"] = "2;" + std::to_string(5200 + offset) + ",300,10;BP_ItemContainer_C;Bandage";
            w.step(3);
            w.parts.clear();
            w.step(7);
            w.step(64);
            check(!w.acts[b].hid, "ground: late take of a locally collected copy cannot consume a neighbour");
        }
    for (bool host : {false, true})
    {
        GroundWorld w;
        w.isHost = host;
        int a = w.item(5200), b = w.item(5218);
        w.ia = a;
        w.step(1);
        w.acts[a].live = false;
        w.ia = -1;
        w.step(2);
        w.parts["G"] = "2;5208,300,10;BP_ItemContainer_C;Bandage";
        w.step(3);
        w.parts.clear();
        w.step(7);
        w.step(64);
        check(!w.acts[b].hid, "ground: late take at +8 cm still bound to closer locally collected copy");
    }
    for (bool host : {false, true})
    {
        GroundWorld w;
        w.isHost = host;
        int a = w.item(5200), b = w.item(5214);
        w.ia = a;
        w.step(1);
        w.acts[a].live = false;
        w.ia = -1;
        w.step(2);
        // Remote take at 5208 is strictly closer to visible sibling b (6 cm) than already-collected a (8 cm):
        // GROUND_SIBLING_UNBLOCK intentionally skips the already-bound gone sibling so b can be picked up.
        w.parts["G"] = "2;5208,300,10;BP_ItemContainer_C;Bandage";
        w.step(3);
        w.parts.clear();
        w.step(7);
        check(w.acts[b].hid, "ground: sibling unblock hides visible neighbour when take is strictly closer to it");
    }
    {
        GroundWorld w;
        int a = w.item(5204), b = w.item(5214);
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.acts[a].live = false;
        w.acts[b].pos.x = 5201;
        w.step(7);
        check(!w.acts[b].hid, "ground: resolved key remains bound when a neighbour moves closer");
        w.acts[b].pos.x = 5230;
        int reloaded = w.item(5208);
        ++w.wkGen;
        w.step(13);
        check(w.acts[reloaded].hid, "ground: new world resolves saved keys with fresh settling positions");
    }
    for (int offset : {1, 8, 13})
    {
        GroundWorld w;
        w.mcOn = true;
        w.nviews = 2;
        w.fl["mcitems"] = FlagV{true, 1, ""};
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.vparts[1]["G"] = "1;" + std::to_string(5200 + offset) + ",300,10;BP_ItemContainer_C;Bandage";
        w.step(2);
        check(status().find("gdup=1") != std::string::npos && outGR().find("2.0;") == std::string::npos,
              "ground: ownership tolerates real cross-PC offsets when the local copy is absent");
    }
    {
        GroundWorld w;
        w.mcOn = true;
        w.nviews = 3;
        w.fl["mcitems"] = FlagV{true, 1, ""};
        int a = w.item(5204), b = w.item(5218);
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.vparts[1]["G"] = "1;5215,300,10;BP_ItemContainer_C;Bandage";
        w.step(2);
        check(w.acts[a].hid && w.acts[b].hid && status().find("gdup=0") != std::string::npos,
              "ground: two nearby actors retain separate owners despite overlapping tolerances");
        w.vparts[1].clear();
        w.vparts[2]["G"] = "1;5208,300,10;BP_ItemContainer_C;Bandage";
        w.step(3);
        check(status().find("gdup=1") != std::string::npos && outGR().find("3.0;") == std::string::npos,
              "ground: settled copy still has its first owner after a neighbour is taken");
    }
    {
        GroundWorld w;
        int a = w.item(5214), b = w.item(5216);
        w.parts["G"] = take;
        w.step(1);
        check(!w.acts[a].hid && !w.acts[b].hid, "ground: near tie just outside the radius is still ambiguous");
    }
    {
        GroundWorld w;
        w.mcOn = true;
        w.nviews = 3;
        w.fl["mcitems"] = FlagV{true, 1, ""};
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.vparts[1]["G"] = "1;5230,300,10;BP_ItemContainer_C;Bandage";
        w.step(2);
        w.vparts[1].clear();
        w.vparts[2]["G"] = "1;5215,300,10;BP_ItemContainer_C;Bandage";
        w.step(3);
        check(status().find("gdup=0") != std::string::npos && outGR().find("3.0;") == std::string::npos,
              "ground: ambiguous ownership neither invents a duplicate nor relays a guessed take");
    }
    for (bool role : {false, true})
    {
        GroundWorld w;
        int a = w.item(5204);
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.acts[a].live = false;
        int b = w.item(5208);
        if (role)
            roleChanged();
        else
            campaignRotated();
        w.step(7);
        check(w.acts[b].hid, "ground: role/campaign reset discards local bindings before reading saved keys");
    }
    {
        GroundWorld w;
        int a = w.item(5200);
        w.acts[a].pos.y += 8;
        w.acts[a].pos.z += 8;
        w.parts["G"] = take;
        w.step(1);
        check(w.acts[a].hid, "ground: matching uses three-dimensional distance");
    }
    {
        GroundWorld w;
        int a = w.item(5204), b = w.item(5214);
        w.hideFails = true;
        w.parts["G"] = take;
        w.step(1);
        check(!w.acts[a].hid && !w.acts[b].hid, "ground: failed hide changes neither copy");
        w.parts.clear();
        w.hideFails = false;
        w.step(4);
        check(w.acts[a].hid && !w.acts[b].hid, "ground: failed hide remains retryable, never recorded as consumed");
    }
    {
        GroundWorld w;
        w.mcOn = true;
        w.nviews = 2;
        w.fl["mcitems"] = FlagV{true, 1, ""};
        w.item(5204);
        w.item(5218);
        w.parts["G"] = take;
        w.step(1);
        w.parts["G"] = "2;5215,300,10;BP_ItemContainer_C;Bandage";
        w.step(2);
        w.parts.clear();
        w.vparts[1]["G"] = "1;5219,300,10;BP_ItemContainer_C;Bandage";
        w.step(3);
        check(status().find("gdup=1") != std::string::npos && outGR().find("2.0;") == std::string::npos,
              "ground: one player taking neighbours records both ownerships");
    }
    {
        GroundWorld w;
        w.isHost = false;
        int a = w.item(5100), b = w.item(5300);
        w.parts["GT"] = "7;5100,300,10;BP_ItemContainer_C;Bandage";
        w.step(1);
        check(w.acts[a].hid, "ground: #GT adds the late copy to the durable taken sweep");
        check(!w.acts[b].hid, "ground: #GT does not hide an unrelated copy");
    }
    std::printf("ground identity: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}
} // namespace

static int a4Logic()
{
    int before = fails;
    using s2m_items::a4::Verdict;
    using s2m_items::a4::version_ok;
    check(version_ok(false, "E", 5, "E", 1) == Verdict::missing, "A4: unversioned #IDS never reconstructs");
    check(version_ok(true, "E", 5, "E", 5) == Verdict::stale, "A4: same epoch equal seq is stale");
    check(version_ok(true, "E", 4, "E", 5) == Verdict::stale, "A4: same epoch older seq is stale");
    check(version_ok(true, "E", 6, "E", 5) == Verdict::apply, "A4: newer seq applies");
    check(version_ok(true, "F", 1, "E", 5) == Verdict::apply, "A4: a new epoch applies from its first seq");
    check(version_ok(true, "", 1, "E", 5) == Verdict::apply, "A4: empty epoch cannot be proven stale");
    std::printf("a4 logic: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static int run4Fixes()
{
    int before = fails;
    struct R4World : public GroundWorld
    {
        int spawnCalls = 0;
        int stateTrueBp = 0;
        int stateFalseBp = 0;
        std::map<std::string, uint64_t> natBodies;
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_drop.tsv")
            {
                out = "sid\tmesh\nGun_Lynx_SR\tSM_svm\n";
                return true;
            }
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\ni1\ts\tGun_Lynx_SR\ni2\ts\tA919D\ni3\ts\tBread\n";
                return true;
            }
            return false;
        }
        bool spawnItem(const std::string &sid, double x, double y, double z) override
        {
            ++spawnCalls;
            return GroundWorld::spawnItem(sid, x, y, z);
        }
        bool natSpawnI(const s2x_is::IState &s, double x, double y, double z) override
        {
            ++spawnCalls;
            return GroundWorld::natSpawnI(s, x, y, z);
        }
        bool natInst(Obj o, int where, bool state, std::vector<s2x_is::Inst> &out) override
        {
            if (o == ME && where == 0)
            {
                if (state)
                    ++stateTrueBp;
                else
                    ++stateFalseBp;
            }
            return GroundWorld::natInst(o, where, state, out);
        }
        bool worn(Obj o, std::string &out) override
        {
            if (useWornExtra)
            {
                out = wornVal;
                return true;
            }
            return GroundWorld::worn(o, out);
        }
        bool wornExtra(Obj o, std::string &out) override
        {
            if (useWornExtra)
            {
                out = extraWornStr;
                return true;
            }
            return GroundWorld::wornExtra(o, out);
        }
        bool useWornExtra = false;
        std::string wornVal;
        std::string extraWornStr;
        bool natOn() override
        {
            return !natBodies.empty();
        }
        uint64_t natBody(const std::string &hid, int &st) override
        {
            auto it = natBodies.find(hid);
            if (it == natBodies.end())
                return 0;
            st = 3;
            return it->second;
        }
    };

    // Fix 1 + Fix 3 + Fix 4: pre-join drop adoption, state=false D.tbi scan, and range-gated stream-out respawn.
    {
        R4World w;
        w.isHost = false;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["istate"] = FlagV{true, 1, ""};
        w.fl["idropui"] = FlagV{true, 1, ""};
        w.vis = false;
        w.acts[0].inv["Gun_Lynx_SR"] = 1;
        int existing = w.item(5020, "SM_svm", "BP_StaticItemContainer_C");
        w.acts[existing].inv["Gun_Lynx_SR"] = 1;
        w.parts["IDS"] = "V;ep1;1|E;0.0.1;0;1;Gun_Lynx_SR;1;5000;300;10;SM_svm";
        w.step(1.0);
        w.step(1.5);
        check(w.spawnCalls == 0, "R4-1: pre-join drop adopts existing ground container without spawning duplicate");
        check(w.stateTrueBp == 0 && w.stateFalseBp > 0,
              "R4-3: dropTick D.tbi reads backpack with state=false (zero state=true captures)");

        w.acts[0].pos = {50000, 0, 0};
        w.acts[existing].live = false;
        w.step(2.0);
        w.step(5.0);
        w.step(10.0);
        check(w.spawnCalls == 0, "R4-4a: streamed-out drop does not respawn while player is out of range");

        w.acts[0].pos = {5000, 100, 0};
        w.step(13.0);
        check(w.spawnCalls == 1, "R4-4b: streamed-out drop respawns once player returns within idropspawn");
    }

    // Fix 2: client passive corpse recount emits #CLT when items are taken locally without InventoryNew visible.
    {
        R4World w;
        w.isHost = false;
        w.fl["cloot"] = FlagV{true, 1, ""};
        w.fl["clnat"] = FlagV{true, 1, ""};
        w.fl["cllog"] = FlagV{true, 1, ""};
        w.vis = false;
        Act body;
        body.name = "BP_AI_Human_C_local1";
        body.cls = "BP_AI_Human_C";
        body.pos = {5100, 100, 0};
        body.alive = false;
        body.lb = true;
        body.uid = 2798;
        body.inv["A919D"] = 5;
        body.inv["Bread"] = 1;
        w.acts.push_back(body);
        int bi = (int)w.acts.size() - 1;
        w.byName[body.name] = bi;
        w.order.push_back(bi);
        w.natBodies["BP_AI_Human_C_host1"] = w.addr(w.objOf(bi));
        w.parts["CL"] = "BP_AI_Human_C_host1,5100,100,0,2798,1,0,A919D*5.Bread*1";
        w.step(1.0);
        w.step(2.0);
        w.step(3.0);
        w.acts[bi].inv.erase("Bread");
        w.step(4.5);
        std::string clOut = outCl();
        check(clOut.find("#CLT:") != std::string::npos && clOut.find("BP_AI_Human_C_host1") != std::string::npos &&
                  clOut.find("A919D*5") != std::string::npos && clOut.find("Bread") == std::string::npos,
              "R4-2: client passive corpse recount detects local take without InventoryNew and emits #CLT");

        // Corpse take ack identity: the host echoes accepted take ids in the 9th CL field.
        const std::string hid = "BP_AI_Human_C_host1";
        auto pendingId = [&](const std::string &id) {
            for (const auto &t : S().cl->T)
                if (t.id == id)
                    return true;
            return false;
        };
        const std::vector<ClTk> pending = S().cl->T;
        check(pending.size() == 1, "corpse ack: the client take stays pending until the host acks or rejects it");
        if (pending.size() == 1)
        {
            const ClTk tk = pending[0];
            size_t mk = g_out.size();
            w.parts["CL"] = hid + ",5100,100,0,2798," + std::to_string(tk.ver + 1) + ",0,A919D*5," + tk.id;
            w.step(5.0);
            check(!pendingId(tk.id) && !loggedSince(mk, "loot.cl_take_rejected"),
                  "corpse ack: host ack echoing the client take id accepts it silently");
            S().cl->T.push_back(ClTk{"8.1", hid, "Bread*1", 10, 0.0});
            mk = g_out.size();
            w.parts["CL"] = hid + ",5100,100,0,2798,11,0,A919D*5,9.9";
            w.step(6.0);
            check(!pendingId("8.1") &&
                      loggedSince(mk, "loot.cl_take_rejected ok=0 why=competing_take id=8.1 hid=" + hid + " ver=11"),
                  "corpse ack: a host ack without the client take id rejects it as a competing take");
            S().cl->T.push_back(ClTk{"8.2", hid, "Bread*1", 20, 0.0});
            mk = g_out.size();
            w.parts["CL"] = hid + ",5100,100,0,2798,21,0,A919D*5";
            w.step(7.0);
            check(!pendingId("8.2") && !loggedSince(mk, "loot.cl_take_rejected"),
                  "corpse ack: a legacy 8-field CL entry accepts the take as before");
        }

        // The host's last corpse entry is pruned by the explicit-empty '#CL:-' (the relay erases '#CL:').
        check(S().cl->R.count(hid) && !S().cl->R[hid].gone,
              "empty snapshot: corpse entry is live before the empty snapshot");
        w.parts["CL"] = "-";
        w.step(8.0);
        check(S().cl->R.count(hid) && S().cl->R[hid].gone.has_value() && !S().cl->silent,
              "empty snapshot: '#CL:-' marks the last corpse entry gone without parsing '-' as an entry");
    }

    // A local corpse resting 15 m from the host's copy (ragdoll, held dead pose) is still polled: the player
    // loots the body on their own screen, so a take there must reach the host.
    {
        R4World w;
        w.isHost = false;
        w.fl["cloot"] = FlagV{true, 1, ""};
        w.fl["clnat"] = FlagV{true, 1, ""};
        w.fl["cllog"] = FlagV{true, 1, ""};
        w.vis = false;
        w.acts[0].pos = {5000, 100, 0};
        Act body;
        body.name = "BP_AI_Bloodsucker_C_local2";
        body.cls = "BP_AI_Bloodsucker_C";
        body.pos = {5100, 100, 0};
        body.alive = false;
        body.lb = true;
        body.uid = 2910;
        body.inv["A919D"] = 5;
        body.inv["Bread"] = 1;
        w.acts.push_back(body);
        int bi = (int)w.acts.size() - 1;
        w.byName[body.name] = bi;
        w.order.push_back(bi);
        w.natBodies["BP_AI_Bloodsucker_C_host2"] = w.addr(w.objOf(bi));
        w.parts["CL"] = "BP_AI_Bloodsucker_C_host2,6600,100,0,2910,1,0,A919D*5.Bread*1";
        w.step(1.0);
        w.step(2.0);
        w.step(3.0);
        w.acts[bi].inv.erase("Bread");
        w.step(4.5);
        std::string clOut = outCl();
        check(clOut.find("#CLT:") != std::string::npos &&
                  clOut.find("BP_AI_Bloodsucker_C_host2") != std::string::npos &&
                  clOut.find("A919D*5") != std::string::npos && clOut.find("Bread") == std::string::npos,
              "passive take: a local corpse away from the host's position still reports the client take");
    }

    // Run5 Fix 1: wornExtra excludes equipped weapons already in backpack container so drop does not double-count x2.
    {
        R4World w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropui"] = FlagV{true, 1, ""};
        w.useWornExtra = true;
        w.wornVal = "2=Gun_Lynx_SR";
        w.extraWornStr = "";
        w.acts[0].pos = {5000, 300, 10};
        w.acts[0].inv["Gun_Lynx_SR"] = 1;
        w.vis = false;
        w.step(1.0);
        w.vis = true;
        w.step(2.0);
        w.acts[0].inv.erase("Gun_Lynx_SR");
        w.wornVal.clear();
        int gi = w.item(5020, "SM_svm", "BP_StaticItemContainer_C");
        w.acts[gi].inv["Gun_Lynx_SR"] = 1;
        w.step(3.0);
        w.step(4.0);
        std::string ids = outIDS();
        check(ids.find("Gun_Lynx_SR;1;") != std::string::npos && ids.find("Gun_Lynx_SR;2;") == std::string::npos,
              "R5-1: equipped weapon present in backpack drops as x1 (no x2 double-count via wornExtra)");
    }

    // An equipped device that the inventory read also lists is one item: dropping it registers n=1 and the host's
    // container is never topped up. The pawn's two sources overlap here (the worn list still names the device), so
    // only the cap by the container that was read keeps the registry honest.
    {
        struct NvWorld : public R4World
        {
            bool dataText(const std::string &n, std::string &out) override
            {
                if (n == "s2u_drop.tsv")
                {
                    out = "sid\tmesh\nNVG_Gen1\tSM_dev_nvg_body_gen1\n";
                    return true;
                }
                if (n == "loot_sids.tsv")
                {
                    out = "k1\tt\tv\ni1\ts\tNVG_Gen1\n";
                    return true;
                }
                return false;
            }
        };
        NvWorld w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropui"] = FlagV{true, 1, ""};
        w.fl["istate"] = FlagV{true, 1, ""};
        w.useWornExtra = true;
        w.wornVal = "9=NVG_Gen1";
        w.extraWornStr = "9=NVG_Gen1";
        w.acts[0].pos = {5000, 300, 10};
        w.acts[0].inv["NVG_Gen1"] = 1;
        w.vis = false;
        w.step(1.0);
        w.vis = true;
        w.step(2.0);
        w.acts[0].inv.erase("NVG_Gen1");
        w.extraWornStr.clear();
        w.wornVal.clear();
        int gi = w.item(5020, "SM_dev_nvg_body_gen1", "BP_StaticItemContainer_C");
        w.acts[gi].inv["NVG_Gen1"] = 1;
        w.step(3.0);
        w.step(4.0);
        std::string ids = outIDS();
        check(ids.find("NVG_Gen1;1;") != std::string::npos && ids.find("NVG_Gen1;2;") == std::string::npos,
              "device drop: one equipped device that two sources both count is registered as one");

        // A container read while the game is still filling it must not cap the drop: three dropped, one visible at the
        // first scan, three by the time the drop registers.
        NvWorld f;
        f.isHost = true;
        f.fl["idrop"] = FlagV{true, 1, ""};
        f.fl["idropui"] = FlagV{true, 1, ""};
        f.fl["istate"] = FlagV{true, 1, ""};
        f.acts[0].pos = {5000, 300, 10};
        f.acts[0].inv["NVG_Gen1"] = 3;
        f.vis = false;
        f.step(1.0);
        f.vis = true;
        f.step(2.0);
        f.acts[0].inv.erase("NVG_Gen1");
        const int fi = f.item(5020, "SM_dev_nvg_body_gen1", "BP_StaticItemContainer_C");
        f.acts[fi].inv["NVG_Gen1"] = 1;
        f.step(3.0);
        f.acts[fi].inv["NVG_Gen1"] = 3;
        f.step(4.0);
        const std::string fids = outIDS();
        check(fids.find("NVG_Gen1;3;") != std::string::npos,
              "device drop: a container read before the game filled it does not cap the registered count");
    }
    {
        std::set<uint32_t> held{70, 71};
        std::vector<uint32_t> slots(17, 0xffffffffu);
        slots[9] = 70;
        slots[3] = 12;
        std::string dropped;
        check(s2m_items::pure::wornExtraUnique("3=Gun_A,9=NVG_Gen1", slots, held, &dropped) == "3=Gun_A" &&
                  dropped == "9=NVG_Gen1",
              "worn extra: a slot whose item the inventory already lists is left out, the others stay");
        check(s2m_items::pure::wornExtraUnique("3=Gun_A,9=NVG_Gen1", slots, {}) == "3=Gun_A,9=NVG_Gen1",
              "worn extra: with no overlap every slot stays");
        dropped.clear();
        const std::string unconfirmed = s2m_items::pure::wornExtraUnique("3=Gun_A,9=NVG_Gen1", slots, held, &dropped,
                                                                         [](const std::string &) { return false; });
        check(unconfirmed == "3=Gun_A,9=NVG_Gen1" && dropped.empty(),
              "worn extra: a slot stays when the other count does not cover the instances");
        std::vector<std::string> asked;
        s2m_items::pure::wornExtraUnique("3=Gun_A,9=NVG_Gen1", slots, held, nullptr, [&](const std::string &sid) {
            asked.push_back(sid);
            return true;
        });
        check(asked == std::vector<std::string>{"NVG_Gen1"},
              "worn extra: only an overlapping slot is checked against the other count");
        const std::string odd = s2m_items::pure::wornExtraUnique("bad,=x,20=y", slots, held);
        check(s2m_items::pure::wornExtraUnique("", slots, held).empty() && odd == "bad,=x,20=y",
              "worn extra: an empty or malformed list passes through");
    }

    std::printf("run4 fixes: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static int lootAndArtifactRegressions()
{
    int before = fails;

    struct R31World : public GroundWorld
    {
        int spawnCalls = 0;
        bool delaySpawn = false;
        int hideCalls = 0;
        std::map<Obj, bool> coll;
        std::vector<std::string> logs;

        void log(const std::string &line) override
        {
            logs.push_back(line);
            GroundWorld::log(line);
        }
        bool hasLog(const std::string &sub) const
        {
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    return true;
            return false;
        }
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_drop.tsv")
            {
                out = "sid\tmesh\nPIR_cns_EnergyBar\tSM_EnergyBar\nBread\tSM_Bread\nPIR_cns_Medkit\tSM_cns_medkit\n";
                return true;
            }
            return false;
        }
        bool spawnItem(const std::string &sid, double x, double y, double z) override
        {
            ++spawnCalls;
            if (delaySpawn)
                return true;
            return GroundWorld::spawnItem(sid, x, y, z);
        }
        bool setHidden(Obj o, bool on) override
        {
            if (on && !hideFails)
                ++hideCalls;
            return GroundWorld::setHidden(o, on);
        }
        bool setCollision(Obj o, bool on) override
        {
            coll[o] = on;
            return true;
        }
    };

    // #3: Urgent priority queue for #X: container/safe taken keys.
    {
        R31World w;
        w.isHost = true;
        std::string pre;
        for (int i = 0; i < 50; ++i)
            pre += "k" + std::string(i < 10 ? "0" : "") + std::to_string(i) + "\n";
        w.files["taken.txt"] = pre;
        w.step(1.0);
        std::string x0 = outLoot();
        check(x0 == "#X:k00|k01|k02|k03|k04|k05|k06|k07|k08|k09|k10|k11",
              "R3.1-#3a: startup taken.txt replay uses normal round-robin without flooding xUrgent");

        // Trigger a live takenAdd inside the 0.45 s kXPeriod cooldown via local ground pickup.
        int a = w.item(5200);
        w.ia = a;
        w.step(1.05);
        w.acts[a].live = false;
        w.ia = -1;
        w.step(1.1);
        const std::string urgentKey = "item@5200,300,10;BP_ItemContainer_C;Bandage";
        std::string x1 = outLoot();
        check(x1.find("#X:" + urgentKey + "|") == 0,
              "R3.1-#3b: live takenAdd resets xWinAt and emits urgent key first immediately");
        check(x1.find(urgentKey, 4 + urgentKey.size()) == std::string::npos,
              "R3.1-#3c: urgent key is not duplicated in the same #X: batch");

        // Re-emitted within the 2.5 s UDP-loss window (1.1 + 2.5 = 3.6).
        w.step(1.6);
        std::string x2 = outLoot();
        check(x2.find("#X:" + urgentKey + "|") == 0,
              "R3.1-#3d: urgent key stays prioritized during 2.5 s re-send window");

        // Expires after 2.5 s -> back to normal round-robin.
        w.step(4.0);
        std::string x3 = outLoot();
        check(x3.find(urgentKey) == std::string::npos && x3.find("#X:k") == 0,
              "R3.1-#3e: urgent key expires after 2.5 s and normal round-robin resumes");

        // Session reset clears xUrgent.
        int b = w.item(5250);
        w.ia = b;
        w.step(4.05);
        w.acts[b].live = false;
        w.ia = -1;
        w.step(4.1);
        const std::string urgentKey2 = "item@5250,300,10;BP_ItemContainer_C;Bandage";
        check(outLoot().find("#X:" + urgentKey2) == 0, "R3.1-#3f: second live key enters xUrgent");
        w.files["taken.txt"] = pre;
        roleChanged();
        w.step(4.2);
        check(outLoot().find(urgentKey2) == std::string::npos, "R3.1-#3g: roleChanged clears xUrgent");
    }

    // #5a: Dropped item picked up before dropBind runs is claimed via dropClaimPending (no ground_take / no respawn).
    {
        R31World w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropui"] = FlagV{true, 1, ""};
        w.delaySpawn = true;
        w.acts[0].pos = {5000, 300, 10};
        w.parts["IDR"] = "1;PIR_cns_EnergyBar;1;5020;300;10;SM_EnergyBar";
        w.step(1.0);
        w.parts.clear();
        check(w.spawnCalls == 1, "R3.1-#5a1: host spawned remote drop and entered L.wait");

        // Actor appears temporarily hidden from dropBind (simulating spawn between dropBind checks),
        // player interacts with it so groundTick tracks it in G.cand, then player picks it up before bind.
        int gi = w.item(5020, "SM_EnergyBar", "BP_StaticItemContainer_C");
        w.acts[gi].hid = true;
        w.ia = gi;
        w.step(1.05);
        w.acts[gi].live = false;
        w.ia = -1;
        w.acts[0].inv["PIR_cns_EnergyBar"] = 1;
        w.step(1.1);
        check(w.hasLog("drop.claim_pending id=1.0.1"),
              "R3.1-#5a2: vanishing unbound drop claims pending DLoc via dropClaimPending");
        check(!w.hasLog("items.ground_take") && outGround().empty(),
              "R3.1-#5a3: groundTick skips items.ground_take when dropClaimPending claims the drop");
        std::string ids = outIDS();
        check(ids.find("E;1.0.1;") == std::string::npos && ids.find("T;1.0.1;") != std::string::npos,
              "R3.1-#5a4: claimed drop is removed from D.ents and broadcast as taken");
        w.step(7.5);
        check(w.spawnCalls == 1 && !w.hasLog("drop.spawn_timeout"),
              "R3.1-#5a5: claimed drop does not time out or respawn a duplicate 5 s later");
    }

    // An unbound drop that times out reports its nearest rejected actor (wrong mesh 20 cm away, far one 400 cm).
    {
        R31World w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.delaySpawn = true;
        w.acts[0].pos = {5000, 300, 10};
        w.parts["IDR"] = "3;PIR_cns_EnergyBar;1;5020;300;10;SM_EnergyBar";
        w.step(1.0);
        w.parts.clear();
        (void)w.item(5040, "SM_Bread", "BP_StaticItemContainer_C");
        (void)w.item(5420, "SM_EnergyBar", "BP_StaticItemContainer_C");
        w.step(7.0);
        check(w.hasLog("drop.spawn_timeout ok=0") &&
                  w.hasLog("n_cand=2 before=0 dist_rej=1 mesh_rej=1 best_d=20 best_mesh=SM_Bread"),
              "drop: spawn timeout names the nearest rejected actor and its reject counts");
    }

    // #5b: dropBind polls every 100 ms while L.wait is true and prefers exact mesh match over closer wrong mesh.
    {
        R31World w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.delaySpawn = true;
        w.acts[0].pos = {5000, 300, 10};
        w.parts["IDR"] = "2;PIR_cns_EnergyBar;1;5020;300;10;SM_EnergyBar";
        w.step(1.0);
        w.parts.clear();
        check(w.spawnCalls == 1, "R3.1-#5b1: drop spawned and waiting for bind");

        // 0.1 s later (under old 0.4 s throttle), spawn a closer wrong-mesh container and a farther matching-mesh one.
        int wrongMesh = w.item(5021, "SM_Bread", "BP_StaticItemContainer_C");
        int rightMesh = w.item(5040, "SM_EnergyBar", "BP_StaticItemContainer_C");
        (void)wrongMesh;
        w.step(1.1);
        check(w.hasLog("drop.bind id=1.0.2 actor=" + w.acts[rightMesh].name + " mesh=SM_EnergyBar mesh_match=1"),
              "R3.1-#5b2: dropBind binds within 100 ms and prefers exact mesh match over closer wrong mesh");
    }

    // dropBind must not steal an unrelated ground actor whose known static mesh belongs to a
    // different item, while meshless containers keep the blueprint fallback and matching meshes bind.
    {
        R31World w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.delaySpawn = true;
        w.acts[0].pos = {5000, 300, 10};
        w.parts["IDR"] = "1;PIR_cns_Medkit;1;5020;300;10;SM_cns_medkit";
        w.step(1.0);
        w.parts.clear();
        check(w.spawnCalls == 1, "drop mesh: medkit drop spawns and waits for a bind");

        int jacket = w.item(5080, "SM_fol_ban_01", "BP_StaticItemContainer_C");
        w.step(1.1);
        check(!w.hasLog("drop.bind id=1.0.1 actor=" + w.acts[jacket].name),
              "drop mesh: known different static mesh 60 cm away is never bound");

        // No mesh string on the candidate: there is nothing to contradict the blueprint fallback.
        int meshless = w.item(5090, "", "BP_StaticItemContainer_C");
        w.step(1.2);
        check(w.hasLog("drop.bind id=1.0.1 actor=" + w.acts[meshless].name),
              "drop mesh: meshless container still binds via the blueprint fallback");
    }
    {
        R31World w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.delaySpawn = true;
        w.acts[0].pos = {5000, 300, 10};
        w.parts["IDR"] = "1;PIR_cns_Medkit;1;5020;300;10;SM_cns_medkit";
        w.step(1.0);
        w.parts.clear();
        int medkit = w.item(5080, "SM_cns_medkit", "BP_StaticItemContainer_C");
        w.step(1.1);
        check(w.hasLog("drop.bind id=1.0.1 actor=" + w.acts[medkit].name + " mesh=SM_cns_medkit mesh_match=1"),
              "drop mesh: container carrying the drop's own static mesh binds");
    }

    // #9: Taken artifact parks at +50000 Z, keeps T.place sticky past artrad, uses artrad=3500, and restores Z on wake.
    {
        R31World w;
        w.isHost = false;
        w.fl["artsync"] = FlagV{true, 2, ""};
        w.fl["artmute"] = FlagV{true, 1, ""};
        w.files["s2u_artspawn.tsv"] = "AA55AA55\tgrav\t5000\t300\t100\n";
        w.acts[0].pos = {5000, 300, 100};

        // Place55 is at (5000, 300, 100); put artifact 3000 cm away (inside new 3500 cm default, outside old 2500 cm).
        int art = w.item(8000, "ArtMesh", "Artifact");
        w.acts[art].pos = {8000, 300, 120};
        w.parts["AL"] = "1";
        w.step(2.0);
        check(w.acts[art].hid, "R3.1-#9a: default artrad=3500 matches artifact 30 m from place and hides it");
        check(std::fabs(w.acts[art].pos.x - 58000.0) < 1e-3 && std::fabs(w.acts[art].pos.y - 50300.0) < 1e-3 &&
                  std::fabs(w.acts[art].pos.z - 50120.0) < 1e-3,
              "R3.1-#9b: hidden taken artifact is parked +50000 cm in X/Y/Z so detector Dist2D == 0 never pings");

        // Drift artifact while still hidden: T.place must stay sticky (no wake) and repark X/Y/Z.
        w.acts[art].pos = {9500, 300, 120};
        w.step(4.0);
        check(w.acts[art].hid && std::fabs(w.acts[art].pos.x - 58000.0) < 1e-3 &&
                  std::fabs(w.acts[art].pos.y - 50300.0) < 1e-3 && std::fabs(w.acts[art].pos.z - 50120.0) < 1e-3,
              "R3.1-#9c: sticky T.place keeps muted artifact hidden and XY+Z parked");

        // Place reopens (#AL cleared): artifact wakes up and restores full original X/Y/Z (8000, 300, 120).
        w.parts["AL"] = "";
        w.step(6.0);
        check(!w.acts[art].hid && std::fabs(w.acts[art].pos.x - 8000.0) < 1e-3 &&
                  std::fabs(w.acts[art].pos.y - 300.0) < 1e-3 && std::fabs(w.acts[art].pos.z - 120.0) < 1e-3,
              "R3.1-#9d: waking artifact restores original X/Y/Z and unhides cleanly");
    }

    // #14a: gFind keeps m.o = o when matched ground actor has hid == true and is not already hidden by NOLA.
    {
        R31World w;
        int a = w.item(5200);
        Obj oa = w.objOf(a);
        w.acts[a].hid = true;
        w.coll[oa] = true;
        w.hideFails = true;
        w.parts["G"] = "1;5200,300,10;BP_ItemContainer_C;Bandage";
        w.step(1.0);
        check(w.coll[oa] && w.hideCalls == 0,
              "R3.1-#14a1: failed gHide on temporarily-hidden actor keeps entry pending instead of silently dropping");
        w.parts.clear();
        w.hideFails = false;
        w.step(4.0);
        check(!w.coll[oa] && w.hideCalls > 0 && w.acts[a].hid,
              "R3.1-#14a2: gFind runs gHide (disabling collision) on temporarily-hidden actor not yet in G.gone");
    }

    // #14b: gFindSweep re-hides a previously G.gone actor that visibly returns shifted > G_RADIUS.
    {
        R31World w;
        w.files["taken.txt"] = "item@5200,300,10;BP_ItemContainer_C;Bandage\n";
        int a = w.item(5204);
        w.step(1.0);
        check(w.acts[a].hid, "R3.1-#14b1: legacy sweep initially hides actor");
        w.acts[a].hid = false;
        w.acts[a].pos.x = 5229; // shifted 25 cm (> G_RADIUS = 15) while visible
        w.step(7.0);
        check(w.acts[a].hid, "R3.1-#14b2: gFindSweep re-hides visible G.gone actor even when displaced > G_RADIUS");
    }

    // Host G intake rejects a ground take whose item@ key is already in the taken ledger (crash-rejoin duplicate).
    {
        R31World w;
        w.isHost = true;
        w.mcWorld = false;
        w.files["taken.txt"] = "item@5200,300,10;BP_ItemContainer_C;Bandage\n";
        w.parts["G"] = "1;5200,300,10;BP_ItemContainer_C;Bandage";
        w.step(1.0);
        check(w.hasLog("items.ground_take ok=0 why=already_taken"),
              "G-dedupe: host rejects a ground take whose item@ key is already taken");
    }
    {
        R31World w;
        w.isHost = true;
        w.mcWorld = false;
        w.parts["G"] = "1;5200,300,10;BP_ItemContainer_C;Bandage";
        w.step(1.0);
        check(!w.hasLog("already_taken"), "G-dedupe: an untaken ground key is not rejected");
    }

    // A1 #2: dropClaimPending skips pre-existing world ground containers recorded in L.before.
    {
        R31World w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropui"] = FlagV{true, 1, ""};
        w.delaySpawn = true;
        w.acts[0].pos = {5000, 300, 10};
        // Pre-existing world ground item 160 cm away (> 150 cm dropAdopt radius, <= 250 cm dropClaimPending radius).
        int worldBar = w.item(5180, "SM_EnergyBar", "BP_StaticItemContainer_C");
        w.parts["IDR"] = "1;PIR_cns_EnergyBar;1;5020;300;10;SM_EnergyBar";
        w.step(1.0);
        w.parts.clear();
        check(w.spawnCalls == 1, "A1-#2a: remote drop spawns and captures pre-existing worldBar in L.before");

        // Player interacts with and picks up the pre-existing world item while L is still waiting to bind.
        w.ia = worldBar;
        w.step(1.05);
        w.acts[worldBar].live = false;
        w.ia = -1;
        w.step(1.1);
        check(!w.hasLog("drop.claim_pending"),
              "A1-#2b: dropClaimPending skips pre-existing world ground item present in L.before");
        check(w.hasLog("items.ground_take"),
              "A1-#2c: pre-existing world ground item is recorded as normal items.ground_take");
        std::string ids = outIDS();
        check(ids.find("E;1.0.1;") != std::string::npos && ids.find("T;1.0.1;") == std::string::npos,
              "A1-#2d: pending remote drop remains active in registry after world item pickup");

        // The actual freshly-spawned drop appears and binds cleanly to L.
        int spawnedDrop = w.item(5022, "SM_EnergyBar", "BP_StaticItemContainer_C");
        w.step(1.2);
        check(w.hasLog("drop.bind id=1.0.1 actor=" + w.acts[spawnedDrop].name),
              "A1-#2e: freshly-spawned drop still binds cleanly after world item pickup");
    }

    // A1 #7: s2m_items_before_save restores parked artifacts' origZ (keeping hidden/no-collision),
    // next apTick re-parks if still muted, and double-parking guard clamps already sky-parked artifacts.
    {
        R31World w;
        w.isHost = false;
        w.fl["artsync"] = FlagV{true, 2, ""};
        w.fl["artmute"] = FlagV{true, 1, ""};
        w.files["s2u_artspawn.tsv"] = "AA55AA55\tgrav\t5000\t300\t100\n";
        w.acts[0].pos = {5000, 300, 100};

        int art = w.item(8000, "ArtMesh", "Artifact");
        Obj oa = w.objOf(art);
        w.coll[oa] = true;
        w.acts[art].pos = {8000, 300, 120};
        w.parts["AL"] = "1";
        w.step(2.0);
        check(w.acts[art].hid && !w.coll[oa] && std::fabs(w.acts[art].pos.z - 50120.0) < 1e-3,
              "A1-#7a: taken artifact is hidden, no-collision, and parked at origZ + 50000");

        // Before save: Z restores to origZ (120) while staying hidden & no-collision.
        s2m_items_before_save();
        check(std::fabs(w.acts[art].pos.x - 8000.0) < 1e-3 && std::fabs(w.acts[art].pos.y - 300.0) < 1e-3 &&
                  std::fabs(w.acts[art].pos.z - 120.0) < 1e-3,
              "A1-#7b: s2m_items_before_save restores parked artifact Z back to origZ");
        check(w.acts[art].hid && !w.coll[oa],
              "A1-#7c: s2m_items_before_save keeps artifact hidden and collision disabled");

        // Next apTick while still muted re-parks at origZ + 50000 (50120), never double-parked.
        w.step(4.0);
        check(w.acts[art].hid && std::fabs(w.acts[art].pos.z - 50120.0) < 1e-3,
              "A1-#7d: next apTick re-parks still-muted artifact back to origZ + 50000");
    }
    {
        // Double-park guard: artifact already sky-parked (e.g. from pre-fix save) with empty P.origZ.
        R31World w;
        w.isHost = false;
        w.fl["artsync"] = FlagV{true, 2, ""};
        w.fl["artmute"] = FlagV{true, 1, ""};
        w.files["s2u_artspawn.tsv"] = "AA55AA55\tgrav\t5000\t300\t100\n";
        w.acts[0].pos = {5000, 300, 100};

        int art = w.item(8000, "ArtMesh", "Artifact");
        w.acts[art].pos = {8000, 300, 50120}; // already +500m in the sky on load
        w.parts["AL"] = "1";
        w.step(2.0);
        check(w.acts[art].hid && std::fabs(w.acts[art].pos.z - 50100.0) < 1e-3,
              "A1-#7e: double-park guard uses placeZ (100) instead of adding another +50000 (no 100120 Z)");

        s2m_items_before_save();
        check(std::fabs(w.acts[art].pos.z - 100.0) < 1e-3,
              "A1-#7f: s2m_items_before_save brings previously sky-parked artifact down to placeZ");

        w.parts["AL"] = "";
        w.step(4.0);
        check(!w.acts[art].hid && std::fabs(w.acts[art].pos.z - 100.0) < 1e-3,
              "A1-#7g: waking previously sky-parked artifact restores it cleanly to placeZ");
    }

    // Pre-save flush gate: a burst flushes once, park activity re-arms it, and off-thread calls do nothing.
    {
        s2m_items::saveflush::Gate g;
        check(g.due(10.0), "saveflush: a fresh gate is due");
        g.done(10.0);
        check(!g.due(10.0) && !g.due(10.9), "saveflush: calls inside the grace window are skipped");
        check(g.due(11.0), "saveflush: due again once the grace window has elapsed");
        check(g.due(9.0), "saveflush: due when the clock moved backwards");
        g.invalidate();
        check(g.due(10.1), "saveflush: park activity re-arms the gate inside the grace window");
    }
    {
        R31World w;
        w.isHost = false;
        w.fl["artsync"] = FlagV{true, 2, ""};
        w.fl["artmute"] = FlagV{true, 1, ""};
        w.files["s2u_artspawn.tsv"] = "AA55AA55\tgrav\t5000\t300\t100\n";
        w.acts[0].pos = {5000, 300, 100};

        int art = w.item(8000, "ArtMesh", "Artifact");
        Obj oa = w.objOf(art);
        w.coll[oa] = true;
        w.acts[art].pos = {8000, 300, 120};
        w.parts["AL"] = "1";
        w.step(2.0);
        check(std::fabs(w.acts[art].pos.z - 50120.0) < 1e-3, "saveflush-a: taken artifact is parked before the save");

        s2m_items_before_save();
        check(std::fabs(w.acts[art].pos.z - 120.0) < 1e-3, "saveflush-b: first flush restores the artifact");

        // Second save call of the same burst: nothing re-parked it, so it is skipped.
        w.acts[art].pos.z = 50120.0;
        s2m_items_before_save();
        check(std::fabs(w.acts[art].pos.z - 50120.0) < 1e-3, "saveflush-c: a second flush inside the burst is skipped");

        // A tick that re-parks inside the grace window re-arms the flush.
        w.acts[art].pos.z = 120.0;
        S().ap.at = 2.3;
        w.step(2.5);
        check(std::fabs(w.acts[art].pos.z - 50120.0) < 1e-3, "saveflush-d: the tick re-parks the artifact");
        s2m_items_before_save();
        check(std::fabs(w.acts[art].pos.z - 120.0) < 1e-3,
              "saveflush-e: a flush after the tick re-parked the artifact restores it again");

        // Off the game thread the flush does nothing.
        w.step(5.0);
        check(std::fabs(w.acts[art].pos.z - 50120.0) < 1e-3,
              "saveflush-f: artifact is parked again after the grace window");
        w.gameThread = false;
        s2m_items_before_save();
        check(std::fabs(w.acts[art].pos.z - 50120.0) < 1e-3, "saveflush-g: no flush off the game thread");
        w.gameThread = true;
        s2m_items_before_save();
        check(std::fabs(w.acts[art].pos.z - 120.0) < 1e-3, "saveflush-h: the flush runs on the game thread");

        // Per-session state travels with the session state: another session starts with a due gate and no
        // mirror baselines or cross-mesh timers, and the original session gets its own back.
        check(S().ap.saveFlush.valid, "saveflush-i: the flush just done holds the gate");
        S().ap.mirrorInv0["hk"] = 3;
        S().ground.xmeshFirst["gk"] = 1.0;
        void *other = swapState(nullptr);
        check(!S().ap.saveFlush.valid, "saveflush-j: a different session does not inherit the armed gate");
        check(S().ap.mirrorInv0.empty() && S().ground.xmeshFirst.empty(),
              "saveflush-k: a different session does not inherit mirror baselines or cross-mesh timers");
        delete static_cast<detail::State *>(swapState(other));
        check(S().ap.saveFlush.valid && S().ap.mirrorInv0.count("hk") && S().ground.xmeshFirst.count("gk"),
              "saveflush-l: swapping back restores the original session's gate, baselines and timers");
    }

    // H1.1a: host lootTickRun with cloot=1 clears L.corpses and skips E().all("Pawn"),
    // and toggling cloot=0 dynamically resumes scanning immediately.
    {
        struct H11aWorld : public R31World
        {
            int pawnAllCalls = 0;
            std::vector<Obj> all(const char *cls) override
            {
                if (std::string(cls) == "Pawn")
                    ++pawnAllCalls;
                return R31World::all(cls);
            }
        } w;
        w.isHost = true;
        w.fl["loot"] = FlagV{true, 1, ""};
        w.fl["cloot"] = FlagV{true, 1, ""};
        w.acts[0].pos = {5000, 300, 10};
        Act corpse;
        corpse.name = "BP_AI_Human_C_701";
        corpse.cls = "BP_AI_Human_C";
        corpse.pos = {5100, 300, 10};
        corpse.alive = false;
        corpse.lb = false;
        w.acts.push_back(corpse);
        w.byName[corpse.name] = 1;
        w.order.push_back(1);
        w.step(1.0);
        w.step(2.0);
        // clHostScan runs at t=1.0 and t=2.0 (2 Pawn scans); lootTickRun must add 0 Pawn scans and keep #C empty.
        check(w.pawnAllCalls == 2 && outLoot().find("#C:") == std::string::npos,
              "H1.1a: host with cloot=1 skips lootTickRun Pawn scan and keeps #C empty");

        w.fl["cloot"] = FlagV{true, 0, ""};
        w.step(3.0);
        // clTick skips clHostScan when cloot=0; lootTickRun resumes Pawn scan (+1 -> 3) and populates #C.
        check(w.pawnAllCalls == 3 && outLoot().find("#C:BP_AI_Human_C_701") != std::string::npos,
              "H1.1a: toggling cloot=0 dynamically resumes Pawn scan immediately");

        w.fl["cloot"] = FlagV{true, 1, ""};
        w.step(3.2);
        // Dynamic toggle back to cloot=1 clears L.corpses immediately even within the 1s scan window.
        check(outLoot().find("#C:") == std::string::npos,
              "H1.1a: toggling cloot=1 clears L.corpses immediately even within 1s scan window");
    }

    // R7.4: clStep keeps spawned proxy hidden + no collision until !alive, then unhides + enables collision BEFORE
    // clFill1.
    {
        struct R74ClWorld : public R31World
        {
            bool holdKill = true;
            std::vector<std::string> events;
            bool dataText(const std::string &n, std::string &out) override
            {
                if (n == "loot_sids.tsv")
                {
                    out = "k1\tt\tv\ni1\ts\tBread\n";
                    return true;
                }
                return R31World::dataText(n, out);
            }
            bool killUid(long long u) override
            {
                if (holdKill)
                    return true; // simulate async death transition taking >1 tick
                return R31World::killUid(u);
            }
            bool setHidden(Obj o, bool on) override
            {
                if (o >= BASE)
                    events.push_back(std::string("hid:") + (on ? "1" : "0"));
                return R31World::setHidden(o, on);
            }
            bool setCollision(Obj o, bool on) override
            {
                if (o >= BASE)
                    events.push_back(std::string("coll:") + (on ? "1" : "0"));
                return R31World::setCollision(o, on);
            }
            bool destroyModel(long long u) override
            {
                events.push_back("destroy:" + std::to_string(u));
                return R31World::destroyModel(u);
            }
            bool createItem(const std::string &sid, long long uid, long long n) override
            {
                events.push_back("create:" + sid);
                return R31World::createItem(sid, uid, n);
            }
        } w;
        w.isHost = false;
        w.fakeSp = true;
        w.fl["loot"] = FlagV{true, 1, ""};
        w.fl["cloot"] = FlagV{true, 1, ""};
        w.fl["clammo"] = FlagV{true, 1, ""};
        w.acts[0].pos = {5000, 100, 0};
        w.parts["CL"] = "BP_AI_Human_C_host9,5100,100,0,2999,1,0,Bread*1";
        w.step(1.0);
        w.step(2.0);
        check(w.acts.size() == 2, "R7.4 clStep spawned proxy body");
        check(w.acts[1].hid && !w.coll[w.objOf(1)],
              "R7.4 clStep keeps newly bound proxy hidden + no collision while alive");

        // Now kill completes; unhiding + collision must precede createItem inside clFill1.
        w.acts[1].alive = false;
        w.events.clear();
        w.step(2.5);
        check(!w.acts[1].hid && w.coll[w.objOf(1)], "R7.4 clStep unhides and enables collision once !alive");
        auto itHid0 = std::find(w.events.begin(), w.events.end(), "hid:0");
        auto itColl1 = std::find(w.events.begin(), w.events.end(), "coll:1");
        auto itCreate = std::find(w.events.begin(), w.events.end(), "create:Bread");
        check(itHid0 != w.events.end() && itColl1 != w.events.end() && itCreate != w.events.end() &&
                  itHid0 < itCreate && itColl1 < itCreate,
              "R7.4 clStep unhides and restores collision BEFORE clFill1 creates items");

        // R7.4b: If a newly bound proxy streams out while still alive, destroyModel must run so no orphan sticks.
        R74ClWorld wv;
        wv.isHost = false;
        wv.fakeSp = true;
        wv.fl["loot"] = FlagV{true, 1, ""};
        wv.fl["cloot"] = FlagV{true, 1, ""};
        wv.acts[0].pos = {5000, 100, 0};
        wv.parts["CL"] = "BP_AI_Human_C_host10,5100,100,0,2999,1,0,Bread*1";
        wv.step(1.0);
        wv.step(2.0);
        check(wv.acts.size() == 2 && wv.acts[1].hid, "R7.4b proxy spawned & hidden while alive");
        long long proxyUid = wv.acts[1].uid;
        wv.acts.pop_back(); // simulate proxy streaming out before !alive
        wv.events.clear();
        wv.step(2.5);
        check(std::find(wv.events.begin(), wv.events.end(), "destroy:" + std::to_string(proxyUid)) != wv.events.end(),
              "R7.4b clStep destroys unloaded alive proxy model instead of leaking C.own/hidden");
    }

    std::printf("loot/artifact regressions: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static int track8AFixes()
{
    int before = fails;

    struct Track8AWorld : public GroundWorld
    {
        int spawnCalls = 0;
        bool delaySpawn = false;
        int hideCalls = 0;
        std::map<Obj, bool> coll;
        std::vector<std::string> logs;
        std::string detTsv;
        std::string drop5Tsv;
        std::map<std::string, std::string> artBp;
        std::map<Obj, bool> inter;
        std::map<Obj, int> quietCalls;
        std::map<Obj, int> wakeCalls;
        std::map<Obj, bool> actorTick;
        bool spawnArtHidden = false;
        uint64_t epochVal = 1;

        void log(const std::string &line) override
        {
            logs.push_back(line);
            GroundWorld::log(line);
        }
        bool hasLog(const std::string &sub) const
        {
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    return true;
            return false;
        }
        uint64_t localEpoch() override
        {
            return epochVal;
        }
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_detector.tsv" && !detTsv.empty())
            {
                out = detTsv;
                return true;
            }
            if (n == "s2u_drop.tsv" && !drop5Tsv.empty())
            {
                out = drop5Tsv;
                return true;
            }
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\n"
                      "i1\ts\tEArtifactChocolate\n"
                      "i2\ts\tAArtifactWeirdBall\n"
                      "i3\ts\tPArtifactBrain\n"
                      "i4\ts\tPArtifactBrain_Fake\n";
                return true;
            }
            return GroundWorld::dataText(n, out);
        }
        bool setHidden(Obj o, bool on) override
        {
            if (on && !hideFails)
                ++hideCalls;
            return GroundWorld::setHidden(o, on);
        }
        bool setCollision(Obj o, bool on) override
        {
            coll[o] = on;
            return true;
        }
        std::vector<Obj> all(const char *cls) override
        {
            std::string c = cls;
            if (c == "Artifact" || c == "BP_StaticItemContainer_C")
            {
                std::vector<Obj> r;
                for (size_t i = 1; i < acts.size(); ++i)
                {
                    if (!acts[i].live)
                        continue;
                    if (c == "Artifact")
                    {
                        if (acts[i].cls == "Artifact" ||
                            (acts[i].cls.rfind("BP_", 0) == 0 && acts[i].cls.find("Artifact") != std::string::npos))
                            r.push_back(objOf((int)i));
                    }
                    else if (acts[i].cls == c)
                    {
                        r.push_back(objOf((int)i));
                    }
                }
                return r;
            }
            return GroundWorld::all(cls);
        }
        bool spawnItem(const std::string &sid, double x, double y, double z) override
        {
            ++spawnCalls;
            if (delaySpawn)
                return true;
            auto it = artBp.find(sid);
            if (it != artBp.end())
            {
                Act a;
                a.name = it->second + "_s" + std::to_string(++spawned);
                a.cls = it->second;
                a.mesh = sid2mesh.count(sid) ? sid2mesh[sid] : "ArtMesh";
                a.pos = {x, y, z};
                a.hid = spawnArtHidden;
                a.inv[sid] = 1;
                acts.push_back(a);
                int idx = (int)acts.size() - 1;
                byName[a.name] = idx;
                Obj o = objOf(idx);
                coll[o] = !spawnArtHidden;
                inter[o] = !spawnArtHidden;
                return true;
            }
            return GroundWorld::spawnItem(sid, x, y, z);
        }
        int setInteraction(Obj o, bool on) override
        {
            inter[o] = on;
            return GroundWorld::setInteraction(o, on);
        }
        bool setActorTick(Obj o, bool on) override
        {
            actorTick[o] = on;
            return GroundWorld::setActorTick(o, on);
        }
        std::vector<Obj> comps(Obj o, const char *path) override
        {
            Act *a = act(o);
            if (a &&
                (a->cls == "Artifact" || (a->cls.rfind("BP_", 0) == 0 && a->cls.find("Artifact") != std::string::npos)))
            {
                std::string p = path;
                if (p == "/Script/AkAudio.AkComponent" || p == "/Script/Niagara.NiagaraComponent" ||
                    p == "/Script/Stalker2.PhysicsInteractionComponent" ||
                    p == "/Script/Stalker2.ArtifactInteractableComponent")
                    return {o};
            }
            return GroundWorld::comps(o, path);
        }
        bool compActive(Obj, bool &out) override
        {
            out = true;
            return true;
        }
        bool compQuiet(Obj c, bool) override
        {
            ++quietCalls[c];
            return true;
        }
        bool compWake(Obj c, bool) override
        {
            ++wakeCalls[c];
            return true;
        }
        int spawnArt(double x, double y, double z, const std::string &clsName, const std::string &mesh = "ArtMesh")
        {
            Act a;
            a.name = clsName + "_" + std::to_string(acts.size());
            a.cls = clsName;
            a.mesh = mesh;
            a.pos = {x, y, z};
            acts.push_back(a);
            int idx = (int)acts.size() - 1;
            byName[a.name] = idx;
            Obj o = objOf(idx);
            coll[o] = true;
            inter[o] = true;
            return idx;
        }
    };

    // 8A-1: s2u_detector.tsv work_radius=60000 -> detSuppressRad=75000 + parkZ=origZ+75000.
    {
        Track8AWorld w;
        w.isHost = false;
        w.fl["artsync"] = FlagV{true, 2, ""};
        w.fl["artmute"] = FlagV{true, 1, ""};
        w.fl["artdetmult"] = FlagV{true, 1.25, ""};
        w.detTsv = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                   "GilkaMod\tGilka\t60000\t250\t100\n";
        w.files["s2u_artspawn.tsv"] = "AA55AA55\tgrav\t5000\t300\t100\n";
        w.acts[0].pos = {5000, 300, 100};

        int art = w.spawnArt(8000, 300, 120, "Artifact");
        Obj oa = w.objOf(art);
        w.parts["AL"] = "1";
        w.step(2.0);
        check(w.acts[art].hid && !w.coll[oa] && std::fabs(w.acts[art].pos.z - 75120.0) < 1e-3,
              "8A-1a: work_radius=60000 * 1.25 = 75000 parks taken artifact at origZ + 75000 (75120)");

        // Drop below parkOffset * 0.5 (37500) -> next apTick re-parks at 75120.
        w.acts[art].pos.z = 120.0;
        w.step(4.0);
        check(w.acts[art].hid && std::fabs(w.acts[art].pos.z - 75120.0) < 1e-3,
              "8A-1b: artifact dropped below parkOffset*0.5 re-parks to origZ + 75000");

        // Reopen place -> restores origZ (120).
        w.parts["AL"] = "";
        w.step(6.0);
        check(!w.acts[art].hid && w.coll[oa] && std::fabs(w.acts[art].pos.z - 120.0) < 1e-3,
              "8A-1c: reopened artifact restores origZ (120) cleanly");
    }

    const std::string drop5 = "sid\tmesh\tmax_stack\tkind\tbp\n"
                              "EArtifactChocolate\tSM_EArtifactChocolate\t999\tArtifact\tBP_EArtifactChocolate_C\n"
                              "AArtifactWeirdBall\tSM_cha_bpa_01\t1\tArtifact\tBP_AArtifactBall_C\n"
                              "PArtifactBrain\tSM_Kanifol01\t999\tArtifact\tBP_GArtifactNightStar_C\n"
                              "PArtifactBrain_Fake\tSM_Kanifol01\t999\tArtifact\tBP_GArtifactNightStar_C\n";

    std::string places45;
    for (int i = 1; i <= 44; ++i)
    {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "AA0000%02X\tgrav\t%d\t100000\t100\n", i, i * 10000);
        places45 += buf;
    }
    places45 += "BB000045\tgrav\t5000\t300\t100\n";

    // 8A-2a: Client dropping Artifact actors (BP_EArtifactChocolate_C, BP_AArtifactBall_C, BP_GArtifactNightStar_C)
    // inside active muted anomaly zone (place=45) without being sky-parked by apTick().
    {
        Track8AWorld w;
        w.isHost = false;
        w.drop5Tsv = drop5;
        w.files["s2u_artspawn.tsv"] = places45;
        w.fl["artsync"] = FlagV{true, 2, ""};
        w.fl["artmute"] = FlagV{true, 1, ""};
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropui"] = FlagV{true, 1, ""};
        w.fl["idropsettle"] = FlagV{true, 0.5, ""};
        w.acts[0].pos = {5000, 300, 100};
        w.acts[0].inv["EArtifactChocolate"] = 1;
        w.acts[0].inv["AArtifactWeirdBall"] = 1;
        w.acts[0].inv["PArtifactBrain"] = 1;
        w.vis = true; // Inventory open so dropScan samples D.base and arms
        w.parts["AL"] = "45";
        w.step(1.0);

        // Drop all 3 artifacts inside muted place=45; meshOf returns "?" to prove BP class resolution works.
        w.acts[0].inv.erase("EArtifactChocolate");
        w.acts[0].inv.erase("AArtifactWeirdBall");
        w.acts[0].inv.erase("PArtifactBrain");
        int d1 = w.spawnArt(5010, 300, 100, "BP_EArtifactChocolate_C", "?");
        int d2 = w.spawnArt(5030, 300, 100, "BP_AArtifactBall_C", "?");
        int d3 = w.spawnArt(5050, 300, 100, "BP_GArtifactNightStar_C", "?");
        w.step(1.6);
        w.step(2.5);
        std::string idr = outIDR();
        check(!w.acts[d1].hid && std::fabs(w.acts[d1].pos.z - 100.0) < 1e-3 && !w.acts[d2].hid &&
                  std::fabs(w.acts[d2].pos.z - 100.0) < 1e-3 && !w.acts[d3].hid &&
                  std::fabs(w.acts[d3].pos.z - 100.0) < 1e-3,
              "8A-2a1: dropped Artifact actors inside muted place=45 are NOT sky-parked or hidden by apTick");
        check(idr.find(";EArtifactChocolate;") != std::string::npos &&
                  idr.find(";AArtifactWeirdBall;") != std::string::npos &&
                  idr.find(";PArtifactBrain;") != std::string::npos &&
                  idr.find(";PArtifactBrain_Fake;") == std::string::npos,
              "8A-2a2: dropScan resolves BP_*Artifact*_C via D.bp2s (preferring real PArtifactBrain over _Fake) and "
              "sends #IDR");
    }

    // 8A-2b: Host/Client spawning & binding remote dropped Artifact inside active muted anomaly zone (place=45),
    // including 1-tick async spawn delay where apTick must skip pending L.wait before dropBind runs.
    {
        Track8AWorld w;
        w.isHost = true;
        w.drop5Tsv = drop5;
        w.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        w.files["s2u_artspawn.tsv"] = places45;
        w.fl["artsync"] = FlagV{true, 2, ""};
        w.fl["artmute"] = FlagV{true, 1, ""};
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropui"] = FlagV{true, 1, ""};
        w.acts[0].pos = {5000, 300, 100};
        // Pre-mark place=45 taken by host so place=45 is actively muting.
        w.files["art_taken.txt"] = "45\t999999\t1\t0\n";
        w.delaySpawn = true;
        w.parts["IDR"] = "1;EArtifactChocolate;1;5020;300;100;?";
        w.step(1.0);
        w.parts.clear();
        check(w.spawnCalls == 1, "8A-2b1: host spawned remote dropped artifact inside muted place=45");

        // Next tick: actor spawns hidden & quiet, apTick must not sky-park it, and dropBind wakes & unhides it.
        int spArt = w.spawnArt(5025, 300, 100, "BP_EArtifactChocolate_C", "?");
        Obj osp = w.objOf(spArt);
        w.inter[osp] = false;
        w.step(1.1);
        check(w.hasLog("drop.bind id=1.0.1 actor=" + w.acts[spArt].name),
              "8A-2b2: dropBind binds remote dropped BP_EArtifactChocolate_C cleanly");
        check(!w.acts[spArt].hid && w.coll[osp] && w.inter[osp] && w.wakeCalls[osp] > 0 &&
                  std::fabs(w.acts[spArt].pos.z - 100.0) < 1e-3,
              "8A-2b3: dropBind unhides, enables collision/interaction, wakes comps, and avoids sky-park");
    }

    // 8A-3: artsync=3 mirror spawn, >15 cm position update, "AA" single-winner claim + loser removeItem,
    // and artsync 3->2->0 cleanup.
    {
        // Step A: Client receives #AR, suppresses local native inside detSuppressRad, spawns mirror,
        // exempts idrop artifact, moves mirror >15 cm, claims via "AA", and cleans up 3->2->0.
        Track8AWorld c;
        c.isHost = false;
        c.drop5Tsv = drop5;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.detTsv = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                   "Gilka\tGilka\t10000\t250\t100\n";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.fl["artdetmult"] = FlagV{true, 1.25, ""};
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.acts[0].inv["AArtifactWeirdBall"] = 1;
        c.vis = true;
        c.step(1.0); // dropScan arms and samples AArtifactWeirdBall

        // Local native artifact inside detSuppressRad (12500) + local dropped artifact.
        int natArt = c.spawnArt(6000, 300, 120, "BP_FArtifactEye_C", "ArtMesh");
        Obj onat = c.objOf(natArt);
        // Drop during idropscan 0.5s throttle window (t=1.2 < 1.0+0.5): apFlushNearbyDrop flushes dropScan before
        // apHostAuthTick parks it!
        c.acts[0].inv.erase("AArtifactWeirdBall");
        int dropArt = c.spawnArt(5010, 300, 100, "BP_AArtifactBall_C", "?");
        c.parts["AR"] = "1;EArtifactChocolate;5050;300;100";
        c.step(1.2);

        check(c.acts[natArt].hid && !c.coll[onat] && std::fabs(c.acts[natArt].pos.z - 50120.0) < 1e-3,
              "8A-3a: artsync=3 parks & mutes local native artifact inside detSuppressRad");
        check(!c.acts[dropArt].hid && std::fabs(c.acts[dropArt].pos.z - 100.0) < 1e-3,
              "8A-3b: artsync=3 exempts idrop dropped artifact even within 0.5s idropscan window");
        int mirArt = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_EArtifactChocolate_C")
                mirArt = (int)i;
        check(mirArt > 0 && !c.acts[mirArt].hid && std::fabs(c.acts[mirArt].pos.x - 5050.0) < 1e-3,
              "8A-3c: artsync=3 client spawns and keeps mirror artifact visible");

        // Host moves artifact > 15 cm -> mirror updates position.
        c.parts["AR"] = "1;EArtifactChocolate;5085;300;100";
        c.step(1.8);
        check(std::fabs(c.acts[mirArt].pos.x - 5085.0) < 1e-3,
              "8A-3d: artsync=3 updates mirror actor position when host artifact moves > 15 cm");

        // Client picks up mirror -> sends "AA",1,EArtifactChocolate,1.
        c.acts[0].pos = {5070, 300, 100};
        c.acts[mirArt].live = false;
        c.step(2.0);
        check(outU().find(",AA,1,EArtifactChocolate,1") != std::string::npos,
              "8A-3e: picking up artsync=3 mirror emits #U AA claim");

        // Switch artsync 3 -> 2 -> 0: restores parked local native artifact cleanly.
        c.fl["artsync"] = FlagV{true, 2, ""};
        c.step(3.0);
        check(!c.acts[natArt].hid && c.coll[onat] && std::fabs(c.acts[natArt].pos.z - 120.0) < 1e-3,
              "8A-3f: artsync 3->2 restores parked local native artifact");
        c.fl["artsync"] = FlagV{true, 0, ""};
        c.step(4.0);
        check(!c.acts[natArt].hid && c.coll[onat] && std::fabs(c.acts[natArt].pos.z - 120.0) < 1e-3,
              "8A-3g: artsync 2->0 keeps restored native artifact clean");
    }

    // Step B: Host single-winner "AA" claim arbitration + #UR exemption + targeted loser "AL" -> Client removeItem.
    {
        Track8AWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 2;
        h.drop5Tsv = drop5;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.fl["itake"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        int hostArt = h.spawnArt(5050, 300, 100, "BP_EArtifactChocolate_C", "ArtMesh");
        Obj oh = h.objOf(hostArt);
        h.step(1.0);
        check(outArtAR() == "#AR:1;EArtifactChocolate;5050;300;100",
              "8A-3h: host emits #AR: with monotonic hostKey and artifact pos");

        // Both c1 (view 0, pid 1) and c2 (view 1, pid 2) claim hostKey=1 simultaneously.
        h.parts["U"] = "1,AA,1,EArtifactChocolate,1";
        h.vparts[1]["U"] = "1,AA,1,EArtifactChocolate,1";
        h.step(1.2);
        std::string alOut = outArt();
        std::string arOut = outArtAR();
        std::string urOut = outUR();
        check(h.acts[hostArt].hid && !h.coll[oh] && arOut == "#AR:-",
              "8A-3i: host hides/parks won artifact and emits the explicit-empty '#AR:-' (the relay erases '#AR:')");
        check(urOut.find(",AA,") == std::string::npos, "8A-3j: host exempts 'AA' claims from #UR: rebroadcast");
        check(alOut.find("#AL:") != std::string::npos && alOut.find(";2;") != std::string::npos &&
                  alOut.find(";1;1;EArtifactChocolate") == std::string::npos,
              "8A-3k: host sends targeted loser revoke #AL only to losing pid=2");

        // Host leaves range (authParked clears on actor unload), then returns -> claimed actor re-parks without
        // re-registering (must run before c2 rebinds global s2m_items state).
        h.acts[hostArt].live = false;
        h.step(2.0);
        h.acts[hostArt].live = true;
        h.acts[hostArt].hid = false;
        h.coll[oh] = true;
        h.acts[hostArt].pos = {5050, 300, 100};
        h.step(2.5);
        check(h.acts[hostArt].hid && !h.coll[oh] && std::fabs(h.acts[hostArt].pos.z - 50100.0) < 1e-3 &&
                  outArtAR() == "#AR:-",
              "8A-3m: host re-parks claimed artifact on stream-back-in without re-exposing in #AR:");

        // Feed #AL: to losing client c2 (pid=2) who has EArtifactChocolate in inventory -> removeItem removes it.
        Track8AWorld c2;
        c2.isHost = false;
        c2.me = 2;
        c2.drop5Tsv = drop5;
        c2.fl["artsync"] = FlagV{true, 3, ""};
        c2.acts[0].pos = {5050, 300, 100};
        c2.acts[0].inv["EArtifactChocolate"] = 1;
        c2.parts["AL"] = alOut.substr(4); // strip "#AL:"
        c2.step(1.0);
        check(c2.acts[0].inv.count("EArtifactChocolate") == 0,
              "8A-3l: losing client pid=2 processes #AL revoke via removeItem and drops duplicate artifact");
    }

    // an emptied snapshot travels as the '-' sentinel because the relay erases empty tags.
    {
        // Client, artsync=2: '-' empties the taken set exactly like the old empty payload (reopens the place).
        Track8AWorld w;
        w.isHost = false;
        w.fl["artsync"] = FlagV{true, 2, ""};
        w.fl["artmute"] = FlagV{true, 1, ""};
        w.fl["artdetmult"] = FlagV{true, 1.25, ""};
        w.detTsv = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                   "GilkaMod\tGilka\t60000\t250\t100\n";
        w.files["s2u_artspawn.tsv"] = "AA55AA55\tgrav\t5000\t300\t100\n";
        w.acts[0].pos = {5000, 300, 100};
        int art = w.spawnArt(8000, 300, 120, "Artifact");
        Obj oa = w.objOf(art);
        w.parts["AL"] = "1";
        w.step(2.0);
        check(w.acts[art].hid && !w.coll[oa], "empty snapshot: artsync=2 #AL:1 parks the taken place's artifact");
        w.parts["AL"] = "-";
        w.step(6.0);
        check(!w.acts[art].hid && w.coll[oa] && std::fabs(w.acts[art].pos.z - 120.0) < 1e-3,
              "empty snapshot: artsync=2 #AL:- clears the taken set and reopens the place");
    }
    {
        // Host, artsync=2: nothing taken emits '#AL:-', not '#AL:'.
        Track8AWorld h;
        h.isHost = true;
        h.fl["artsync"] = FlagV{true, 2, ""};
        h.acts[0].pos = {5000, 300, 100};
        h.step(1.0);
        check(outArt() == "#AL:-",
              "empty snapshot: artsync=2 host with nothing taken emits the explicit-empty '#AL:-'");
    }
    {
        // Client, artsync=3: '#AR:-' retires the last mirror (Host took the artifact).
        Track8AWorld c;
        c.isHost = false;
        c.drop5Tsv = drop5;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.detTsv = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                   "Gilka\tGilka\t10000\t250\t100\n";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.fl["artdetmult"] = FlagV{true, 1.25, ""};
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.step(1.0);
        c.parts["AR"] = "1;EArtifactChocolate;5050;300;100";
        c.step(1.2);
        int mir = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_EArtifactChocolate_C")
                mir = (int)i;
        c.step(1.8);
        check(mir > 0 && !c.acts[mir].hid, "empty snapshot: artsync=3 #AR spawns a visible mirror");
        c.parts["AR"] = "-";
        c.step(2.6);
        check(mir > 0 && (c.acts[mir].hid || !c.acts[mir].live),
              "empty snapshot: artsync=3 #AR:- retires the last mirror (hidden or destroyed)");
        check(outU().find(",AA,") == std::string::npos,
              "empty snapshot: retiring via #AR:- never raises an 'AA' claim");
    }
    {
        // Client, artsync=3: '#AL:-' carries no revoke and must not touch the inventory.
        Track8AWorld c;
        c.isHost = false;
        c.me = 2;
        c.drop5Tsv = drop5;
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.acts[0].pos = {5050, 300, 100};
        c.acts[0].inv["EArtifactChocolate"] = 1;
        c.parts["AL"] = "-";
        c.step(1.0);
        check(c.acts[0].inv.count("EArtifactChocolate") == 1 && !c.hasLog("items.art_auth_revoke"),
              "empty snapshot: artsync=3 #AL:- is an empty revoke list, not an item named '-'");
    }

    std::printf("track 8A fixes: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static std::string dropMeshFor(const std::map<std::string, std::string> &sid2mesh, const std::string &table,
                               const std::string &sid)
{
    if (auto it = sid2mesh.find(sid); it != sid2mesh.end())
        return it->second;
    std::istringstream is(table);
    std::string l;
    while (std::getline(is, l))
    {
        if (!l.empty() && l.back() == '\r')
            l.pop_back();
        size_t a = l.find('\t');
        if (a == std::string::npos)
            continue;
        size_t b = l.find('\t', a + 1);
        if (l.substr(0, a) == sid)
            return l.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
    }
    return "ArtMesh";
}

static int track9AFixes()
{
    int before = fails;

    struct Track9AWorld : public GroundWorld
    {
        int spawnCalls = 0;
        bool delaySpawn = false;
        std::map<Obj, bool> coll;
        std::map<Obj, bool> inter;
        std::map<Obj, bool> phys;
        std::map<Obj, bool> artVis;
        std::map<Obj, bool> artRevMap;
        bool useArtRevMap = false;
        std::map<Obj, int> wakeCalls;
        std::map<Obj, int> quietCalls;
        std::map<Obj, int> setLocCalls;
        std::map<Obj, int> locCalls;
        std::vector<std::string> callSeq;
        std::vector<std::string> logs;
        std::vector<std::string> urgents;
        struct ScreenRec
        {
            std::string id;
            std::string text;
            double secs = 0;
        };
        std::vector<ScreenRec> screens;
        bool hasRay = false;
        V3 rayOrigin{};
        V3 rayDir{1, 0, 0};
        std::string detTsv;
        std::string drop5Tsv;
        std::map<std::string, std::string> artBp;
        bool detOn = false;
        std::string detSid;
        std::map<int, std::string> remoteDet;
        std::map<Obj, bool> detReqMap;
        int mistOffCalls = 0;
        bool enableRot = false;
        int allCalls = 0;
        bool inspOn = false;
        std::set<Obj> attachedToMe;
        std::map<int, V3> vpos3;
        uint64_t epochVal = 1;

        void stepFrame(double time)
        {
            t = time;
            bind(this);
            frameTick();
        }
        void log(const std::string &line) override
        {
            logs.push_back(line);
            GroundWorld::log(line);
        }
        bool hasLog(const std::string &sub) const
        {
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    return true;
            return false;
        }
        uint64_t localEpoch() override
        {
            return epochVal;
        }
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_detector.tsv" && !detTsv.empty())
            {
                out = detTsv;
                return true;
            }
            if (n == "s2u_drop.tsv" && !drop5Tsv.empty())
            {
                out = drop5Tsv;
                return true;
            }
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\n"
                      "i1\ts\tEArtifactChocolate\n"
                      "i2\ts\tAArtifactWeirdBall\n"
                      "i3\ts\tFArtifactDrops\n"
                      "i4\ts\tMedkit\n";
                return true;
            }
            return GroundWorld::dataText(n, out);
        }
        bool loc(Obj o, V3 &out) override
        {
            ++locCalls[o];
            return GroundWorld::loc(o, out);
        }
        bool setLoc(Obj o, const V3 &v) override
        {
            ++setLocCalls[o];
            return GroundWorld::setLoc(o, v);
        }
        bool setCollision(Obj o, bool on) override
        {
            coll[o] = on;
            return true;
        }
        int setInteraction(Obj o, bool on) override
        {
            inter[o] = on;
            callSeq.push_back(std::string("inter:") + (on ? "1" : "0"));
            return GroundWorld::setInteraction(o, on);
        }
        bool setArtifactPhysics(Obj o, bool on) override
        {
            phys[o] = on;
            callSeq.push_back(std::string("phys:") + (on ? "1" : "0"));
            return true;
        }
        bool artRevealed(Obj o, bool &out) override
        {
            if (useArtRevMap)
            {
                auto it = artRevMap.find(o);
                out = (it != artRevMap.end()) ? it->second : false;
                return true;
            }
            return GroundWorld::artRevealed(o, out);
        }
        bool setArtVisible(Obj o, bool on) override
        {
            artVis[o] = on;
            callSeq.push_back(std::string("vis:") + (on ? "1" : "0"));
            return true;
        }
        bool remoteDetector(int view, std::string &outSid) override
        {
            auto it = remoteDet.find(view);
            if (it != remoteDet.end() && !it->second.empty())
            {
                outSid = it->second;
                return true;
            }
            outSid.clear();
            return false;
        }
        bool artDetectorRequired(Obj o, bool &out) override
        {
            auto it = detReqMap.find(o);
            if (it != detReqMap.end())
            {
                out = it->second;
                return true;
            }
            out = true;
            return false;
        }
        bool disableMistTeleport() override
        {
            ++mistOffCalls;
            return true;
        }
        bool rot(Obj o, Rot3 &out) override
        {
            if (!enableRot)
                return false;
            Act *a = act(o);
            if (!a)
                return false;
            out = a->rot;
            return true;
        }
        bool setRot(Obj o, const Rot3 &r) override
        {
            if (!enableRot)
                return false;
            Act *a = act(o);
            if (!a)
                return false;
            a->rot = r;
            return true;
        }
        bool detectorInHands(Obj, std::string &outSid) override
        {
            outSid = detOn ? detSid : "";
            return detOn;
        }
        void ioUrgent(const char *why) override
        {
            urgents.push_back(why ? why : "");
        }
        void screen(const char *id, const std::string &text, double secs) override
        {
            screens.push_back({id ? id : "", text, secs});
        }
        bool cameraRay(V3 &origin, V3 &dir) override
        {
            if (!hasRay)
                return false;
            origin = rayOrigin;
            dir = rayDir;
            return true;
        }
        bool remoteV3(int v, double &x, double &y, double &z, double &recv) override
        {
            auto f = vpos3.find(v);
            if (f != vpos3.end() && !vdown[v])
            {
                x = f->second.x;
                y = f->second.y;
                z = f->second.z;
                recv = t;
                return true;
            }
            return GroundWorld::remoteV3(v, x, y, z, recv);
        }
        bool pawnInspectingArtifact(Obj) override
        {
            return inspOn;
        }
        bool actorAttachedToPawn(Obj art, Obj) override
        {
            return attachedToMe.count(art) != 0;
        }
        std::vector<Obj> all(const char *cls) override
        {
            ++allCalls;
            std::string c = cls;
            if (c == "Artifact" || c == "BP_StaticItemContainer_C")
            {
                std::vector<Obj> r;
                for (size_t i = 1; i < acts.size(); ++i)
                {
                    if (!acts[i].live)
                        continue;
                    if (c == "Artifact")
                    {
                        if (acts[i].cls == "Artifact" ||
                            (acts[i].cls.rfind("BP_", 0) == 0 && acts[i].cls.find("Artifact") != std::string::npos))
                            r.push_back(objOf((int)i));
                    }
                    else if (acts[i].cls == c)
                    {
                        r.push_back(objOf((int)i));
                    }
                }
                return r;
            }
            return GroundWorld::all(cls);
        }
        bool spawnItem(const std::string &sid, double x, double y, double z) override
        {
            ++spawnCalls;
            if (delaySpawn)
                return true;
            auto it = artBp.find(sid);
            if (it != artBp.end())
            {
                Act a;
                a.name = it->second + "_s" + std::to_string(++spawned);
                a.cls = it->second;
                a.mesh = dropMeshFor(sid2mesh, drop5Tsv, sid);
                a.pos = {x, y, z};
                a.inv[sid] = 1;
                acts.push_back(a);
                int idx = (int)acts.size() - 1;
                byName[a.name] = idx;
                Obj o = objOf(idx);
                coll[o] = true;
                inter[o] = true;
                artVis[o] = true;
                return true;
            }
            return GroundWorld::spawnItem(sid, x, y, z);
        }
        std::vector<Obj> comps(Obj o, const char *path) override
        {
            Act *a = act(o);
            if (a &&
                (a->cls == "Artifact" || (a->cls.rfind("BP_", 0) == 0 && a->cls.find("Artifact") != std::string::npos)))
            {
                std::string p = path;
                if (p == "/Script/AkAudio.AkComponent" || p == "/Script/Niagara.NiagaraComponent" ||
                    p == "/Script/Stalker2.PhysicsInteractionComponent" ||
                    p == "/Script/Stalker2.ArtifactInteractableComponent")
                    return {o};
            }
            return GroundWorld::comps(o, path);
        }
        bool compActive(Obj, bool &out) override
        {
            out = true;
            return true;
        }
        bool compQuiet(Obj c, bool) override
        {
            ++quietCalls[c];
            callSeq.push_back("quiet");
            return true;
        }
        bool compWake(Obj c, bool) override
        {
            ++wakeCalls[c];
            callSeq.push_back("wake");
            return true;
        }
        int spawnArt(double x, double y, double z, const std::string &clsName, const std::string &mesh = "ArtMesh")
        {
            Act a;
            a.name = clsName + "_" + std::to_string(acts.size());
            a.cls = clsName;
            a.mesh = mesh;
            a.pos = {x, y, z};
            acts.push_back(a);
            int idx = (int)acts.size() - 1;
            byName[a.name] = idx;
            Obj o = objOf(idx);
            coll[o] = true;
            inter[o] = true;
            artVis[o] = true;
            return idx;
        }
    };

    const std::string drop5 = "sid\tmesh\tmax_stack\tkind\tbp\n"
                              "EArtifactChocolate\tSM_EArtifactChocolate\t999\tArtifact\tBP_EArtifactChocolate_C\n"
                              "AArtifactWeirdBall\tSM_cha_bpa_01\t1\tArtifact\tBP_AArtifactBall_C\n"
                              "FArtifactDrops\tSM_Kanifol01\t999\tArtifact\tBP_FArtifactDrops_C\n"
                              "Medkit\tSM_Medkit\t999\tConsumable\t\n";

    // #6: lockTick skips loose ground pickups (!partialSid && busyKind==0) & contKey rejects BP_StaticItemContainer_C@
    // / Artifact.
    {
        Track9AWorld w;
        w.isHost = true;
        w.fl["locks"] = FlagV{true, 1, ""};
        w.fl["ptake"] = FlagV{true, 1, ""};
        w.fl["lootshare"] = FlagV{true, 1, ""};
        w.fl["lscont"] = FlagV{true, 1, ""};
        w.fl["contall"] = FlagV{true, 1, ""};
        w.step(0.5);
        check(!contSidId("BP_StaticItemContainer_C@520,30,1").has_value() &&
                  !s2m_items::contSidPos(5200, 300, 10).has_value() &&
                  !contKey("BP_StaticItemContainer_C@520,30,1").has_value() &&
                  !contKey("BP_EArtifactChocolate_C@520,30,1").has_value(),
              "9A-#6a: contKey rejects BP_StaticItemContainer_C@ and Artifact keys without partialSid");

        int looseDrop = w.item(5020, "SM_Medkit", "BP_StaticItemContainer_C");
        int looseArt = w.spawnArt(5040, 300, 10, "BP_EArtifactChocolate_C", "ArtMesh");
        w.vis = true;
        w.ia = looseDrop;
        w.step(1.0);
        check(!lockMine().has_value(), "9A-#6b: lockTick skips loose BP_StaticItemContainer_C pickup");
        w.ia = looseArt;
        w.step(1.1);
        check(!lockMine().has_value(), "9A-#6c: lockTick skips loose Artifact pickup");

        Act box;
        box.name = "BP_Box_C_1";
        box.cls = "BP_Box_C";
        box.pos = {5200, 300, 10};
        box.cont = true;
        box.cc = true;
        w.acts.push_back(box);
        w.ia = (int)w.acts.size() - 1;
        w.step(1.2);
        check(lockMine().has_value() && *lockMine() == "BP_Box_C@520,30,1",
              "9A-#6d: lockTick still locks real container with ItemContainerInteractionComponent");
    }

    // #9: idropmaxwait (default 2.5s) + 15 cm artifact settle deadband (vs 5 cm non-artifact).
    {
        Track9AWorld w;
        w.isHost = true;
        w.drop5Tsv = drop5;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropui"] = FlagV{true, 1, ""};
        w.fl["idropsettle"] = FlagV{true, 1.0, ""};
        w.acts[0].pos = {5000, 300, 100};
        w.acts[0].inv["EArtifactChocolate"] = 1;
        w.acts[0].inv["Medkit"] = 1;
        w.vis = true;
        w.step(1.0);

        w.acts[0].inv.erase("EArtifactChocolate");
        w.acts[0].inv.erase("Medkit");
        int art = w.spawnArt(5010, 300, 100, "BP_EArtifactChocolate_C", "SM_EArtifactChocolate");
        int med = w.item(5030, "SM_Medkit", "BP_StaticItemContainer_C");
        w.acts[med].pos.z = 100;
        w.step(1.5); // dropScan sees both at t=1.5

        // Move both by 10 cm at t=2.0: art <= 15 cm deadband keeps since=1.5; med > 5 cm resets since=2.0.
        w.acts[art].pos.x += 10.0;
        w.acts[med].pos.x += 10.0;
        w.step(2.6); // 2.6 - 1.5 = 1.1 >= 1.0 -> artifact settles; 2.6 - 2.0 = 0.6 < 1.0 -> med still waiting
        std::string ids1 = outIDS();
        check(ids1.find(";EArtifactChocolate;") != std::string::npos && ids1.find(";Medkit;") == std::string::npos,
              "9A-#9a: artifact 15 cm deadband settles 10 cm jitter within 1.0s while non-artifact resets settle");

        // Keep medkit jittering 10 cm at t=3.2 -> registers via default idropmaxwait=2.5 (4.1 - 1.5 = 2.6 > 2.5).
        w.acts[med].pos.x += 10.0;
        w.step(3.2);
        w.acts[med].pos.x += 10.0;
        w.step(4.1);
        check(outIDS().find(";Medkit;") != std::string::npos,
              "9A-#9b: oscillating drop registers after default idropmaxwait=2.5s (not 15s)");
    }

    // #10 & #13: dropRetireHidden + Z-park on gone dropped artifact, dropWakeArtifact physics, and idroppos=1 sync.
    {
        Track9AWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.drop5Tsv = drop5;
        h.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        h.fl["idrop"] = FlagV{true, 1, ""};
        h.fl["idropui"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        h.parts["IDR"] = "1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        h.step(1.0);
        h.parts.clear();

        int hArt = -1;
        for (size_t i = 1; i < h.acts.size(); ++i)
            if (h.acts[i].cls == "BP_EArtifactChocolate_C")
                hArt = (int)i;
        Obj ohArt = h.objOf(hArt);
        check(hArt > 0 && h.phys[ohArt], "9A-#13a: dropBind calls dropWakeArtifact -> setArtifactPhysics(true)");

        // Before 1.5s bindAt gate (spawned at z=130 vs DEnt z=100): must NOT emit false move!
        h.step(2.0);
        check(outIDS().find("P;1.0.1;") == std::string::npos,
              "9A-#13b: idropz=+30 cm spawn offset does not trigger false pos sync before/at 1.5s bindAt");

        // Wait past 1.5s so posBase snapshots at (5020, 300, 130), then move > 15 cm and settle -> Host updates DEnt.
        h.step(2.6);
        h.acts[hArt].pos = {5220, 300, 130};
        h.step(3.0);
        h.step(3.4);
        outIDS(); // notes the move; the snapshot carries the new position once the drop has been still for a second
        h.step(4.6);
        std::string idsPos = outIDS();
        check(idsPos.find("E;1.0.1;1;1;EArtifactChocolate;1;5220;300;130;") != std::string::npos &&
                  idsPos.find("P;1.0.1;1;0") != std::string::npos,
              "9A-#13c: Host post-settle >15 cm move updates DEnt and emits P;id;posSeq;movePid on #IDS");

        // Client side: receives #IDS, spawns/binds, applies Host pos, moves locally > 15 cm -> sends M; on #IDR ->
        // receives ack with movePid==me without echoing setLoc back!
        Track9AWorld c;
        c.isHost = false;
        c.me = 1;
        c.drop5Tsv = drop5;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.parts["IDS"] = "V;ep1;1|E;1.0.1;1;1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        c.step(1.0);
        int cArt = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_EArtifactChocolate_C")
                cArt = (int)i;
        Obj ocArt = c.objOf(cArt);
        check(cArt > 0 && c.phys[ocArt], "9A-#13d: Client dropBind enables artifact physics");

        // Snapshot posBase past 1.5s, then receive Host move P;1.0.1;1;0.
        c.step(2.6);
        c.parts["IDS"] = "V;ep1;2|E;1.0.1;1;1;EArtifactChocolate;1;5220;300;130;SM_EArtifactChocolate|P;1.0.1;1;0";
        c.step(3.0);
        check(std::fabs(c.acts[cArt].pos.x - 5220.0) < 1e-3 && outIDM().find("M;1.0.1;") == std::string::npos,
              "9A-#13e: Client applies Host move without echo-back fighting");

        // Wait past suppressMoveUntil (3.0 + 1.0 = 4.0), then Client moves artifact to 5450 -> emits M; on #IDR.
        c.acts[cArt].pos = {5450, 300, 130};
        c.step(4.2);
        c.step(4.6);
        std::string idmMove = outIDM();
        check(idmMove.find("M;1.0.1;1;5450;300;130") != std::string::npos,
              "9A-#13f: Client settled move emits M;id;posSeq;x;y;z on #IDM");

        // Host acks Client's move (movePid=1 == me): Client clears pending move without calling setLoc again.
        int setLocBeforeAck = c.setLocCalls[ocArt];
        c.parts["IDS"] = "V;ep1;3|E;1.0.1;1;1;EArtifactChocolate;1;5450;300;130;SM_EArtifactChocolate|P;1.0.1;2;1";
        c.step(4.8);
        check(outIDM().find("M;1.0.1;") == std::string::npos && c.setLocCalls[ocArt] == setLocBeforeAck,
              "9A-#13g: Client clears pending M; move on Host ack (movePid==me) without fighting setLoc");

        // #10: Host removes item from #IDS (claimed by another player) -> dropRetireHidden hides, disables
        // inter/physics, silences, retires from ap, and Z-parks +50000 cm; re-parks if it falls, and excluded from
        // dropScan/apTick.
        c.parts["IDS"] = "V;ep1;4|T;1.0.1;0";
        c.step(5.0);
        check(c.acts[ocArt ? cArt : 0].hid && !c.coll[ocArt] && !c.inter[ocArt] && !c.phys[ocArt] &&
                  c.quietCalls[ocArt] > 0 && std::fabs(c.acts[cArt].pos.z - 50130.0) < 1e-3,
              "9A-#10a: dropRetireHidden hides, disables collision/inter/physics, silences, and Z-parks dropped "
              "artifact");
        c.acts[cArt].pos.z = 130.0;
        c.step(5.2);
        check(!c.phys[ocArt] && std::fabs(c.acts[cArt].pos.z - 50130.0) < 1e-3,
              "9A-#10b: dropSync keeps D.parked artifact re-parked overhead with physics disabled");
    }

    // Track 10E: idroppos self-echo while artifact keeps rolling (>15cm drift from echoed pos):
    // Client must NEVER snap E().setLoc back onto our stale echoed position!
    {
        Track9AWorld c;
        c.isHost = false;
        c.me = 1;
        c.drop5Tsv = drop5;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.parts["IDS"] = "V;ep2;1|E;1.0.1;1;1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        c.step(1.0);
        int cArt = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_EArtifactChocolate_C")
                cArt = (int)i;
        Obj ocArt = c.objOf(cArt);
        c.step(2.6);
        c.acts[cArt].pos = {5600, 300, 130};
        c.step(3.0);
        c.step(3.4);
        std::string idmRoll = outIDM();
        check(idmRoll.find("M;1.0.1;1;5600;300;130") != std::string::npos,
              "10E-#1a: rolling artifact emits M;1.0.1;1;5600;300;130 on #IDM");
        // Artifact keeps rolling to 5750 before Host ack for 5600 arrives.
        c.acts[cArt].pos = {5750, 300, 130};
        int setLocBeforeRollAck = c.setLocCalls[ocArt];
        c.parts["IDS"] = "V;ep2;2|E;1.0.1;1;1;EArtifactChocolate;1;5600;300;130;SM_EArtifactChocolate|P;1.0.1;1;1";
        c.step(3.5);
        check(c.setLocCalls[ocArt] == setLocBeforeRollAck && std::fabs(c.acts[cArt].pos.x - 5750.0) < 1e-3,
              "10E-#1b: idroppos self-echo (movePid==me) never snaps rolling artifact back to stale pos");
        c.step(4.0);
        std::string idmRoll2 = outIDM();
        check(idmRoll2.find("M;1.0.1;2;5750;300;130") != std::string::npos,
              "10E-#1d: selfEcho of seq 1 keeps movePending/posBase intact so newer roll 5750 still emits");
        // Peer (movePid=0 != me) move still snaps if drifted >15cm.
        c.parts["IDS"] = "V;ep2;3|E;1.0.1;1;1;EArtifactChocolate;1;5900;300;130;SM_EArtifactChocolate|P;1.0.1;2;0";
        c.step(4.1);
        check(c.setLocCalls[ocArt] == setLocBeforeRollAck + 1 && std::fabs(c.acts[cArt].pos.x - 5900.0) < 1e-3,
              "10E-#1c: remote peer idroppos move (movePid!=me) still applies setLoc");
    }

    // #11: artauthhid=1 stealth, detector reveal, itemsFrame <=50m + ioUrgent + smooth interp, and Client flee parity.
    {
        // Part A: Host unrevealed hidden artifact (artauthhid=1) + itemsFrame 50m gate + ioUrgent + Client flee parity.
        Track9AWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 1;
        h.drop5Tsv = drop5;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.fl["artfastdist"] = FlagV{true, 5000, ""};
        h.acts[0].pos = {5000, 300, 100};
        int art = h.spawnArt(5050, 300, 100, "BP_EArtifactChocolate_C", "ArtMesh");
        Obj oa = h.objOf(art);
        h.acts[art].hid = true;
        h.useArtRevMap = true;
        h.artRevMap[oa] = false;
        h.step(1.0);
        check(outArtAR() == "#AR:1;EArtifactChocolate;5050;300;100;0",
              "9A-#11a: artauthhid=1 registers hidden unrevealed field artifact with rev=0 (;0)");

        // Move Host > 50m away (and Client absent): itemsFrame must NOT sample E().loc(oa).
        h.acts[0].pos = {20000, 300, 100};
        h.locCalls[oa] = 0;
        h.stepFrame(1.016);
        check(h.locCalls[oa] == 0, "9A-#11b: Host itemsFrame skips E().loc when Host and Client > 50m away");

        // Move Host back within 50m; move artifact +5 cm -> throttled >=0.1s; jump +30 cm -> immediate ioUrgent("ar").
        h.acts[0].pos = {5000, 300, 100};
        h.acts[art].pos = {5055, 300, 100};
        h.stepFrame(1.032);
        h.stepFrame(1.048); // < 0.1s from initial frame? No, arUrgentAt=-1e9 so first 5cm at 1.032 fires, second
                            // at 1.048 must NOT!
        size_t u1 = h.urgents.size();
        h.acts[art].pos = {5060, 300, 100};
        h.stepFrame(1.064); // 1.064 - 1.032 = 0.032 < 0.1 -> throttled!
        check(u1 == 1 && h.urgents.size() == 1,
              "9A-#11c: Host itemsFrame throttles small >2 cm moves to >= 0.1s (no 60 Hz spam)");

        h.acts[art].pos = {5500, 300, 100}; // > 15 cm jump!
        h.stepFrame(1.080);                 // 1.080 - 1.032 = 0.048 < 0.1 -> throttled even on jump!
        check(h.urgents.size() == 1,
              "9A-#11d: Host itemsFrame throttles >15 cm jump within 0.1s floor (no anyJump storm)");
        h.stepFrame(1.135); // >= 0.1s -> fires! (moveLogPos updates at t=1.2)
        h.acts[art].pos = {5570, 300, 100};
        h.stepFrame(1.140);
        check(h.urgents.size() == 2 && h.urgents.back() == "ar",
              "9A-#11d2: Host itemsFrame triggers ioUrgent('ar') once >= 0.1s elapsed");

        // Record second hopPoint at 5570 (> 200 cm from 5050), then Client with detector approaches -> Host steps
        // artifact to 5050!
        h.step(1.2); // apHostAuthTick records hopPoints={5050, 5570} and logs items.art_auth_move
        check(h.hasLog("items.art_auth_move hostKey=1"), "9A-#11e: Host logs items.art_auth_move on >15 cm move");
        h.remoteDet[0] = "Gilka";
        h.vpos3[0] = {5350, 300, 100}; // 220 cm from the artifact: detected, outside pickup range
        // The frameTick jumps after 1.08 are native hops: flee stays off until 2.58.
        h.step(2.7);
        check(std::fabs(h.acts[art].pos.x - 5190.0) < 20.0 && h.hasLog("items.art_flee hostKey=1"),
              "9A-#11f: Client flee parity steps Host artifact to farthest hopPoint when Client approaches with "
              "detector");

        // Part B: Client stealth spawn, apSilence FIRST then setArtVisible(false)/setInteraction(false),
        // detector reveal (Gilka 250*1.25=312.5 & DetectorOko fallback 250*1.25), and itemsFrame smooth
        // interp up to 1200 cm with a snap beyond it.
        Track9AWorld c;
        c.isHost = false;
        c.drop5Tsv = drop5;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.detTsv = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                   "Gilka\tGilka\t10000\t250\t100\n";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100}; // 500 cm from (5500, 300, 100) -> outside Gilka 312.5 cm reveal radius
        c.detOn = true;
        c.detSid = "Gilka";
        c.parts["AR"] = "1;EArtifactChocolate;5500;300;100;0";
        c.step(1.0);

        int mir = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_EArtifactChocolate_C")
                mir = (int)i;
        Obj om = c.objOf(mir);
        check(mir > 0 && !c.acts[mir].hid && !c.artVis[om] && !c.inter[om] && c.wakeCalls[om] > 0,
              "9A-#11g: unrevealed mirror wakes detector comps while keeping artVis=0 and inter=0");
        // Verify "wake" preceded "vis:0" and "inter:0" in callSeq!
        int wakePos = -1, vis0Pos = -1, inter0Pos = -1;
        for (int k = 0; k < (int)c.callSeq.size(); ++k)
        {
            if (c.callSeq[(size_t)k] == "wake" && wakePos < 0)
                wakePos = k;
            if (c.callSeq[(size_t)k] == "vis:0" && vis0Pos < 0)
                vis0Pos = k;
            if (c.callSeq[(size_t)k] == "inter:0" && inter0Pos < 0)
                inter0Pos = k;
        }
        check(wakePos >= 0 && vis0Pos > wakePos && inter0Pos > wakePos,
              "9A-#11h: apSilence(..., false) runs BEFORE setArtVisible(false) and setInteraction(false)");

        // Approach within 312.5 cm (dist=280 cm) with DetectorOko (fallback 250*1.25=312.5 cm) -> reveals!
        // A detector-only chase keeps [F] Take and local physics off until the host sets rev=1.
        c.detSid = "DetectorOko";
        c.acts[0].pos = {5220, 300, 100};
        c.step(1.1);
        check(c.artVis[om] && c.coll[om] && !c.inter[om] && !c.phys[om],
              "9A-#11i: Client reveals stealth mirror when detectorInHands within show_radius*1.25 (250 fallback)");

        // Client itemsFrame smooth interpolation (<= 1200 cm) and > 1200 cm snap.
        c.stepFrame(1.116);
        c.parts["AR"] = "1;EArtifactChocolate;5700;300;100;1"; // +200 cm (<= 1200 cm)
        c.step(1.2);
        check(c.inter[om] && c.phys[om], "9A-#11i2: mirror interaction and physics open once the host sets rev=1");
        c.stepFrame(1.216);
        check(c.acts[mir].pos.x > 5505.0 && c.acts[mir].pos.x < 5695.0,
              "9A-#11j: Client itemsFrame smoothly interpolates <=400 cm mirror move");
        c.parts["AR"] = "1;EArtifactChocolate;7200;300;100;1"; // 1500 cm > 1200 cm -> snaps!
        c.step(1.3);
        c.stepFrame(1.316);
        check(std::fabs(c.acts[mir].pos.x - 7200.0) < 1e-3,
              "9A-#11k: Client itemsFrame snaps immediately on a >1200 cm jump");
    }

    // #16 Step 1: 1P Hand-Inspect Guard (Host frame-0 race eviction without AuthWinner + Client frame-0 unpark +
    // dropScan skip).
    {
        // Host frame-0 race + pre-existing ground artifact protection.
        Track9AWorld h;
        h.isHost = true;
        h.drop5Tsv = drop5;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.acts[0].pos = {623735, 614674, 1750};
        // Pre-existing ground artifact 150 cm away, dz = -80 (floor height) at t=0.5.
        int groundArt = h.spawnArt(623600, 614674, 1670, "BP_EArtifactChocolate_C", "ArtMesh");
        h.step(0.5);

        // At t=1.0, 1P inspect artifact spawns at (623624, 614643, 1822) (dist2D=115, dz=+72) BEFORE
        // IsInspectingArtifact latches!
        int inspArt = h.spawnArt(623624, 614643, 1822, "BP_FArtifactDrops_C", "ArtMesh");
        h.step(1.0);
        check(outArtAR().find("FArtifactDrops") != std::string::npos,
              "9A-#16a: frame-0 before IsInspectingArtifact latches registers in #AR");

        // At t=1.1, IsInspectingArtifact turns true -> Host evicts inspArt from #AR WITHOUT AuthWinner, keeps
        // groundArt!
        h.inspOn = true;
        h.step(1.1);
        std::string arAfter = outArtAR();
        check(arAfter.find("FArtifactDrops") == std::string::npos &&
                  arAfter.find("EArtifactChocolate") != std::string::npos,
              "9A-#16b: Host evicts 1P inspect artifact from #AR without touching pre-existing ground artifact");
        // Verify no AuthWinner was recorded for the evicted inspect key (AA claim would fail/revoke instead of matching
        // winner).
        check(arAfter == "#AR:1;EArtifactChocolate;623600;614674;1670",
              "9A-#16c: Host #AR keeps exact pre-existing ground artifact key");

        // Client frame-0 race: inspArt spawns at t=1.0 while inspOn=false -> Client Step 4 sky-parks it (+50000 Z).
        // At t=1.1, inspOn turns true -> Client Step 4 unparks it via apUnparkActor back to origZ (1822)!
        Track9AWorld c;
        c.isHost = false;
        c.drop5Tsv = drop5;
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {623735, 614674, 1750};
        c.step(0.5);

        int cInsp = c.spawnArt(623624, 614643, 1822, "BP_FArtifactDrops_C", "SM_Kanifol01");
        Obj ocInsp = c.objOf(cInsp);
        c.step(1.0);
        check(c.acts[cInsp].hid && std::fabs(c.acts[cInsp].pos.z - 51822.0) < 1e-3,
              "9A-#16d: Client frame-0 before IsInspectingArtifact latches parks artifact");

        c.inspOn = true;
        c.step(1.1);
        check(!c.acts[cInsp].hid && c.coll[ocInsp] && std::fabs(c.acts[cInsp].pos.z - 1822.0) < 1e-3,
              "9A-#16e: Client frame-0 recovery unparks 1P inspect artifact to origZ");

        // Also verify idrop dropScan skips 1P inspect artifact even when inventory count drops by -1 during inspect.
        Track9AWorld cd;
        cd.isHost = false;
        cd.drop5Tsv = drop5;
        cd.fl["artsync"] = FlagV{true, 3, ""};
        cd.fl["artmute"] = FlagV{true, 1, ""};
        cd.fl["idrop"] = FlagV{true, 1, ""};
        cd.fl["idropui"] = FlagV{true, 1, ""};
        cd.acts[0].pos = {623735, 614674, 1750};
        cd.acts[0].inv["FArtifactDrops"] = 1;
        cd.vis = true;
        cd.step(0.5);
        cd.vis = false;
        cd.acts[0].inv.erase("FArtifactDrops");
        cd.inspOn = true;
        int cdInsp = cd.spawnArt(623624, 614643, 1822, "BP_FArtifactDrops_C", "SM_Kanifol01");
        cd.step(1.0);
        cd.step(2.5);
        check(!cd.acts[cdInsp].hid && outIDR().find("FArtifactDrops") == std::string::npos,
              "9A-#16f: dropScan skips 1P inspect artifact when IsInspectingArtifact is active");

        // Frame-0 dropPre race: dropScan grabs inspArt at t=1.0 before inspOn latches -> at t=1.1 inspOn latches
        // and apUpdateInspectActor + dropPre cancel D.pre before it ever registers on #IDR.
        Track9AWorld cp;
        cp.isHost = false;
        cp.drop5Tsv = drop5;
        cp.fl["artsync"] = FlagV{true, 3, ""};
        cp.fl["artmute"] = FlagV{true, 1, ""};
        cp.fl["idrop"] = FlagV{true, 1, ""};
        cp.fl["idropui"] = FlagV{true, 1, ""};
        cp.acts[0].pos = {623735, 614674, 1750};
        cp.acts[0].inv["FArtifactDrops"] = 1;
        cp.vis = true;
        cp.step(0.5);
        cp.vis = false;
        cp.acts[0].inv.erase("FArtifactDrops");
        int cpInsp = cp.spawnArt(623624, 614643, 1822, "BP_FArtifactDrops_C", "SM_Kanifol01");
        cp.step(1.0);
        cp.inspOn = true;
        cp.step(1.1);
        cp.step(2.5);
        check(!cp.acts[cpInsp].hid && outIDR().find("FArtifactDrops") == std::string::npos,
              "9A-#16g: frame-0 dropPre race cancels pending 1P inspect artifact once IsInspectingArtifact latches");
    }

    // Container K claims: an explicit peerLoading signal releases the peer's claim at once and blocks its
    // re-grant while loading; a silent view without that signal never fires the loading release.
    // Drop registry: the near-cap warning is rate-limited, and a client reload clears stale rseen dedupe.
    {
        struct PeerLoadWorld : public GroundWorld
        {
            std::map<int, bool> loadingView;
            std::vector<std::string> logs;
            bool peerLoading(int v) override
            {
                return loadingView[v];
            }
            void log(const std::string &line) override
            {
                logs.push_back(line);
                GroundWorld::log(line);
            }
            int countLog(const std::string &sub) const
            {
                int n = 0;
                for (const auto &l : logs)
                    if (l.find(sub) != std::string::npos)
                        ++n;
                return n;
            }
        };
        PeerLoadWorld w;
        w.mcOn = true;
        w.nviews = 2;
        w.fl["locks"] = FlagV{true, 1, ""};
        w.vparts[1]["K"] = pure::lockId("BP_StaticItemContainer_C", 5180, 300, 100);
        w.step(1);
        check(S().mc.kh.size() == 1 && S().mc.kh[0].pid == 2, "10F-#1a: peer #K claim is held by that peer's pid");
        w.loadingView[1] = true;
        w.step(2);
        check(S().mc.kh.empty() && w.countLog("items.cont_release why=peer_loading pid=2") == 1,
              "10F-#1b: explicit peerLoading releases the peer's container claim at once");
        w.step(3);
        check(S().mc.kh.empty(), "10F-#1c: a loading peer's claim is not re-granted while it loads");
        w.loadingView[1] = false;
        w.step(4);
        check(S().mc.kh.size() == 1, "10F-#1d: the claim is granted again once loading ends");
        w.logs.clear();
        w.vdown[1] = true;
        w.step(5);
        check(w.countLog("items.cont_release") == 0,
              "10F-#1e: a silent view without a loading signal is not released by the loading path");

        // 1v1: a peer still loading holds no container claim, in the busy tick or the lock tick. Once the peer is in
        // the world its claim applies.
        struct LoadingPeerWorld : public Track9AWorld
        {
            bool loading = false;
            bool peerLoading(int v) override
            {
                return v == 0 && loading;
            }
        };
        auto spawnPeerBox = [](LoadingPeerWorld &w) {
            w.isHost = false;
            w.mcWorld = false;
            w.fl["locks"] = FlagV{true, 1, ""};
            w.fl["cbusy"] = FlagV{true, 1, ""};
            w.fl["lockfirst"] = FlagV{true, 1, ""};
            w.acts[0].pos = {5000, 300, 100};
            w.hasRay = true;
            w.rayOrigin = {5000, 300, 160};
            w.rayDir = {1, 0, 0};
            int box = w.spawnArt(5180, 300, 100, "BP_StaticItemContainer_C", "BoxMesh");
            w.acts[box].cc = true;
            Obj obox = w.objOf(box);
            w.inter[obox] = true;
            w.parts["K"] = pure::lockId("BP_StaticItemContainer_C", 5180, 300, 100);
            w.ia = box;
            w.vis = true;
            return obox;
        };
        LoadingPeerWorld loading;
        loading.loading = true;
        Obj lobox = spawnPeerBox(loading);
        loading.step(1.0);
        check(loading.inter[lobox] && !loading.hasLog("items.lock_deny"),
              "10F-#1f: 1v1 peer that is still loading does not claim the container");
        LoadingPeerWorld ready;
        Obj robox = spawnPeerBox(ready);
        ready.step(1.0);
        check(!ready.inter[robox] && ready.hasLog("items.lock_deny"),
              "10F-#1g: 1v1 peer in the world claims the container in the busy and lock ticks");

        // A joiner that finishes loading opens the host's fast pull window.
        S().loot.prevLoadingMask = 0;
        PeerLoadWorld j;
        j.mcOn = true;
        j.nviews = 2;
        j.fl["locks"] = FlagV{true, 1, ""};
        j.step(1);
        j.loadingView[1] = true;
        j.step(2);
        S().loot.xFastUntil = -1e9;
        S().loot.xWinAt = 7.0;
        j.loadingView[1] = false;
        j.step(3);
        check(S().loot.xFastUntil > -1e9 && S().loot.xWinAt == -1e9,
              "10F-#1h: a joiner that finishes loading opens the host's fast pull window");

        PeerLoadWorld d;
        d.fl["idropmax"] = FlagV{true, 60, ""};
        d.step(1);
        for (int i = 1; i <= 55; ++i)
            s2m_items::detail::dropHostAdd(0, i, "0.0", "Bread", "SM_Bread", 1, 5200, 300, 10, "");
        check(d.countLog("drop.registry_near_cap") == 1 && d.countLog("drop.registry_near_cap count=50 cap=60") == 1,
              "10F-#2a: registry near the 60-entry cap logs one rate-limited warning");
        S().drop.rseen["0.0:M:1:1"] = 1.0;
        roleChanged();
        check(S().drop.rseen.empty(), "10F-#2b: client reload clears stale drop dedupe so re-sent drops apply");
    }

    // Track 10E: items.lock_deny reactive toast + raw-'F' aim-cone McOff toast ("lock_loot", debounced 3.0s)
    // plus io_urgent("item_claim") on #K state changes.
    {
        Track9AWorld w;
        w.isHost = false;
        w.mcWorld = true;
        w.fl["locks"] = FlagV{true, 1, ""};
        w.fl["cbusy"] = FlagV{true, 1, ""};
        w.fl["lockfirst"] = FlagV{true, 1, ""};
        w.acts[0].pos = {5000, 300, 100};
        w.hasRay = true;
        w.rayOrigin = {5000, 300, 160};
        w.rayDir = {1, 0, 0};

        int box = w.spawnArt(5180, 300, 100, "BP_StaticItemContainer_C", "BoxMesh");
        w.acts[box].cc = true;
        Obj obox = w.objOf(box);
        w.inter[obox] = true;
        std::string boxKey = pure::lockId("BP_StaticItemContainer_C", 5180, 300, 100);

        // Peer holds box -> busyApplyTick disables interaction (adds to M.koff).
        w.parts["K"] = boxKey;
        w.step(1.0);
        check(w.inter[obox] == false, "10E-#2a: peer #K disables container into McOff");

        // Pressing 'F' looking away (dir={-1,0,0}) must NOT toast.
        w.rayDir = {-1, 0, 0};
        onInteractKey();
        check(w.screens.empty(), "10E-#2b: raw-'F' looking away from McOff container does not toast");

        // Pressing 'F' looking at the locked container triggers "lock_loot" toast.
        w.rayDir = {1, 0, 0};
        onInteractKey();
        check(w.screens.size() == 1 && w.screens[0].id == "lock_loot",
              "10E-#2c: raw-'F' aimed at McOff container triggers lock_loot toast");

        // Debounced within 3.0s; re-fires after >= 3.0s.
        w.step(2.0);
        onInteractKey();
        check(w.screens.size() == 1, "10E-#2d: lock_loot toast is debounced within 3.0s");
        w.step(4.1);
        onInteractKey();
        check(w.screens.size() == 2 && w.screens[1].id == "lock_loot",
              "10E-#2e: lock_loot toast fires again after 3.0s debounce");

        // Reactive items.lock_deny also fires lock_loot toast (and respects 3.0s debounce).
        w.step(8.0);
        w.inter[obox] = true;
        w.parts["K"] = boxKey;
        w.ia = box;
        w.vis = true;
        w.step(8.1);
        check(w.hasLog("items.lock_deny") && w.screens.size() == 3 && w.screens[2].id == "lock_loot",
              "10E-#2f: reactive items.lock_deny emits lock_loot toast");

        // Granting local lock emits io_urgent("item_claim").
        w.vis = false;
        w.ia = -1;
        w.parts.clear();
        w.step(8.5);
        w.urgents.clear();
        int box2 = w.spawnArt(5200, 500, 100, "BP_StaticItemContainer_C", "Box2Mesh");
        w.acts[box2].cc = true;
        w.ia = box2;
        w.vis = true;
        w.step(8.6);
        bool sawClaimUrgent = false;
        for (const auto &u : w.urgents)
            if (u == "item_claim")
                sawClaimUrgent = true;
        check(sawClaimUrgent, "10E-#2g: #K lock grant emits io_urgent(\"item_claim\")");
    }

    // Track 10E: cloot=1 peer-locked corpse resolves C.B/C.K uint64_t ad (!= Obj handle) via clGet -> lock_loot toast.
    {
        struct ClLockWorld : public Track9AWorld
        {
            std::map<std::string, uint64_t> natBodies;
            bool natOn() override
            {
                return !natBodies.empty();
            }
            uint64_t natBody(const std::string &hid, int &st) override
            {
                auto it = natBodies.find(hid);
                if (it == natBodies.end())
                    return 0;
                st = 3;
                return it->second;
            }
        };
        ClLockWorld cw;
        roleChanged();
        cw.isHost = false;
        cw.fl["cloot"] = FlagV{true, 1, ""};
        cw.fl["clnat"] = FlagV{true, 1, ""};
        cw.acts[0].pos = {5000, 100, 0};
        cw.hasRay = true;
        cw.rayOrigin = {5000, 100, 60};
        cw.rayDir = {1, 0, 0};

        int cbi = (int)cw.acts.size();
        {
            Act body;
            body.name = "BP_AI_Human_C_localLock1";
            body.cls = "BP_AI_Human_C";
            body.pos = {5180, 100, 0};
            body.alive = false;
            body.lb = true;
            body.uid = 3301;
            body.inv["Medkit"] = 1;
            cw.acts.push_back(body);
            cw.byName[body.name] = cbi;
            cw.order.push_back(cbi);
        }
        Obj cbObj = cw.objOf(cbi);
        cw.natBodies["BP_AI_Human_C_hostLock1"] = cw.addr(cbObj); // 16 * cbObj != cbObj
        cw.parts["CL"] = "BP_AI_Human_C_hostLock1,5900,100,0,3301,1,0,Medkit*1";
        cw.step(1.0);
        cw.step(2.0);
        cw.step(3.0);
        cw.parts["CL"] = "BP_AI_Human_C_hostLock1,5900,100,0,3301,1,1,Medkit*1";
        cw.step(4.0);
        cw.screens.clear();
        onInteractKey();
        check(cw.screens.size() == 1 && cw.screens[0].id == "lock_loot",
              "10E-#2h: Client C.B live corpse resolves uint64_t ad (!= Obj) via clGet for lock_loot toast");

        // Host C.K resolves uint64_t ad (!= Obj) via clGet when cached C.K pos is out of range (>450cm).
        ClLockWorld hw;
        roleChanged();
        hw.isHost = true;
        hw.remOn = true;
        hw.remX = 5050;
        hw.remY = 100;
        hw.fl["cloot"] = FlagV{true, 1, ""};
        hw.acts[0].pos = {5000, 100, 0};
        hw.hasRay = true;
        hw.rayOrigin = {5000, 100, 60};
        hw.rayDir = {1, 0, 0};
        int hbi = (int)hw.acts.size();
        {
            Act body;
            body.name = "BP_AI_Human_C_hostK1";
            body.cls = "BP_AI_Human_C";
            body.pos = {5900, 100, 0};
            body.alive = false;
            body.lb = true;
            body.uid = 3302;
            body.inv["Medkit"] = 1;
            hw.acts.push_back(body);
            hw.byName[body.name] = hbi;
            hw.order.push_back(hbi);
        }
        hw.parts["CO"] = "BP_AI_Human_C_hostK1";
        hw.step(1.0);
        hw.acts[hbi].pos = {5180, 100, 0};
        hw.t = 1.2;
        hw.screens.clear();
        onInteractKey();
        check(hw.screens.size() == 1 && hw.screens[0].id == "lock_loot",
              "10E-#2i: Host C.K resolves uint64_t ad (!= Obj) via clGet for lock_loot toast");
    }

    // Track 11E: artperplayer=1 + Client bHidden artifact + smooth idroppos frameTick lerp
    {
        Track9AWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.fl["artsync"] = FlagV{true, 2, ""};
        h.fl["artperplayer"] = FlagV{true, 1, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.nviews = 1;
        h.acts[0].pos = {5000, 100, 0};
        Act sp;
        sp.name = "BP_EArtifactSpawner_C_11e";
        sp.cls = "BP_EArtifactSpawner_C";
        sp.pos = {5100, 100, 0};
        h.acts.push_back(sp);
        h.byName[sp.name] = (int)h.acts.size() - 1;
        h.step(1.0);
        check(!h.logs.empty(), "11E-items: artsync=2 artperplayer=1 runs cleanly with 1 active view");
    }

    {
        Track9AWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.drop5Tsv = drop5;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.nviews = 1;
        h.acts[0].pos = {5000, 100, 0};
        int art = h.spawnArt(5200, 100, 50, "BP_EArtifactChocolate_C", "SM_EArtifactChocolate");
        h.acts[art].hid = true; // bHidden!
        h.acts[art].inv["EArtifactChocolate"] = 1;
        h.step(1.0);
        check(outArtAR().find("EArtifactChocolate") != std::string::npos,
              "11E-items: Host detects bHidden ground artifact cleanly");
    }

    {
        Track9AWorld c;
        c.isHost = false;
        c.me = 1;
        c.drop5Tsv = drop5;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.parts["IDS"] = "V;ep11;1|E;1.0.1;1;1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        c.step(1.0);
        int cArt = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_EArtifactChocolate_C")
                cArt = (int)i;
        c.step(2.6);
        // Remote Host move (movePid=0 != me=1) updates target -> frameTick exponentially interpolates toward target
        c.parts["IDS"] = "V;ep11;2|E;1.0.1;1;1;EArtifactChocolate;1;5120;300;100;SM_EArtifactChocolate|P;1.0.1;1;0";
        c.step(3.0);
        c.stepFrame(3.02);
        const double posX = cArt > 0 ? c.acts[cArt].pos.x : 0.0;
        check(posX > 5020.0 && posX <= 5120.0,
              "11E-items: frameTick smoothly interpolates remote idroppos toward target");
    }

    // Dropped-item roll TX 25 Hz from frameTick (no 5 Hz T100 aliasing) + constant-velocity RX interp.
    {
        Track9AWorld c;
        c.isHost = false;
        c.me = 1;
        c.drop5Tsv = drop5;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.parts["IDS"] = "V;ep111;1|E;1.0.1;1;1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        c.step(1.0);
        int cArt = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_EArtifactChocolate_C")
                cArt = (int)i;
        c.step(2.6);
        double x = 5600;
        c.acts[cArt].pos = {x, 300, 130};
        c.step(3.0); // T100 wakes the rest item (first send, rolling=true)
        c.stepFrame(3.0);
        size_t u0 = 0;
        for (const auto &u : c.urgents)
            u0 += (u == "idrop");
        double tt = 3.0;
        for (int k = 1; k <= 60; ++k) // ~1 s @ 60 fps, ~6 T100 ticks interleaved
        {
            tt = 3.0 + k * 0.0167;
            x += 3.0;
            c.acts[cArt].pos = {x, 300, 130};
            c.stepFrame(tt);
            if (k % 6 == 0)
                c.step(tt);
        }
        size_t u1 = 0;
        for (const auto &u : c.urgents)
            u1 += (u == "idrop");
        const size_t sends = u1 - u0;
        check(sends >= 15 && sends <= 26, "11.1-#2a: rolling item TX ~20-25 Hz via frameTick (was 5 Hz aliasing)");
    }
    {
        Track9AWorld c;
        c.isHost = false;
        c.me = 1;
        c.drop5Tsv = drop5;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.parts["IDS"] = "V;ep112;1|E;1.0.1;1;1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        c.step(1.0);
        int cArt = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_EArtifactChocolate_C")
                cArt = (int)i;
        c.step(2.6);
        c.stepFrame(2.9);
        // Host sends a 20 cm step every 40 ms (500 cm/s); Client renders at 60 fps.
        double lastX = c.acts[cArt].pos.x, minD = 1e9, maxD = 0;
        int frames = 0;
        for (int k = 1; k <= 20; ++k)
        {
            const double tp = 3.0 + k * 0.04;
            c.parts["IDS"] = "V;ep112;" + std::to_string(k + 1) + "|E;1.0.1;1;1;EArtifactChocolate;1;" +
                             std::to_string(5020 + 20 * k) + ";300;100;SM_EArtifactChocolate|P;1.0.1;" +
                             std::to_string(k) + ";0";
            c.step(tp);
            for (double f : {0.0167, 0.0333})
            {
                c.stepFrame(tp + f);
                const double nx = c.acts[cArt].pos.x;
                if (k > 5) // warm-up: first packets use the clamped 0.25 s span
                {
                    minD = std::min(minD, nx - lastX);
                    maxD = std::max(maxD, nx - lastX);
                    ++frames;
                }
                lastX = nx;
            }
        }
        check(frames > 20 && minD > 4.0 && maxD < 13.0,
              "11.1-#2b: remote roll rendered at constant velocity (no sawtooth stall between 25 Hz packets)");
    }

    // Far artifact must not flip false->true on steady-state tick (EArtifactSoul revealed from 60 m).
    {
        Track9AWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 1;
        h.drop5Tsv = drop5;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        int art = h.spawnArt(11000, 300, 100, "BP_EArtifactChocolate_C", "ArtMesh"); // 60 m away
        Obj oa = h.objOf(art);
        h.useArtRevMap = true;
        h.artRevMap[oa] = true;
        h.step(1.0);
        check(outArtAR() == "#AR:1;EArtifactChocolate;11000;300;100;0", "11.1-#3a: far artifact registers rev=0");
        h.step(1.2);
        check(outArtAR() == "#AR:1;EArtifactChocolate;11000;300;100;0",
              "11.1-#3b: steady-state tick does not flip far artifact false->true (stays rev=0 at 60 m)");
        h.acts[0].pos = {10800, 300, 100};
        h.step(1.4);
        check(outArtAR() == "#AR:1;EArtifactChocolate;11000;300;100",
              "11.1-#3c: artifact reveals when a player is within 12 m");
    }

    std::printf("track 9A fixes: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static int r12Fixes()
{
    int before = fails;

    struct R12World : public GroundWorld
    {
        int spawnCalls = 0;
        std::map<Obj, bool> coll, inter, phys, artVis, artRevMap, detReqMap;
        bool useArtRevMap = false;
        std::map<Obj, int> wakeCalls, quietCalls, setLocCalls;
        std::vector<std::string> logs, urgents;
        std::string detTsv, drop5Tsv;
        std::map<std::string, std::string> artBp;
        bool detOn = false;
        std::string detSid;
        std::map<int, std::string> remoteDet;
        std::map<int, V3> vpos3;
        int mistOffCalls = 0;
        bool enableRot = false;
        int allCalls = 0;
        int sessCount = 1;

        void stepFrame(double time)
        {
            t = time;
            bind(this);
            frameTick();
        }
        int peerSessions() override
        {
            return sessCount;
        }
        void log(const std::string &line) override
        {
            logs.push_back(line);
            GroundWorld::log(line);
        }
        bool hasLog(const std::string &sub) const
        {
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    return true;
            return false;
        }
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_detector.tsv" && !detTsv.empty())
            {
                out = detTsv;
                return true;
            }
            if (n == "s2u_drop.tsv" && !drop5Tsv.empty())
            {
                out = drop5Tsv;
                return true;
            }
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\ni1\ts\tEArtifactChocolate\ni2\ts\tAArtifactWeirdBall\ni3\ts\tAArtifactWeirdBolt\ni4\ts"
                      "\tAArtifactWeirdKettle\n";
                return true;
            }
            return GroundWorld::dataText(n, out);
        }
        bool setCollision(Obj o, bool on) override
        {
            coll[o] = on;
            return true;
        }
        int setInteraction(Obj o, bool on) override
        {
            inter[o] = on;
            return GroundWorld::setInteraction(o, on);
        }
        bool setArtifactPhysics(Obj o, bool on) override
        {
            phys[o] = on;
            return true;
        }
        bool artRevealed(Obj o, bool &out) override
        {
            if (useArtRevMap)
            {
                auto it = artRevMap.find(o);
                out = it != artRevMap.end() ? it->second : false;
                return true;
            }
            return GroundWorld::artRevealed(o, out);
        }
        bool artDetectorRequired(Obj o, bool &out) override
        {
            auto it = detReqMap.find(o);
            if (it != detReqMap.end())
            {
                out = it->second;
                return true;
            }
            out = true;
            return false;
        }
        bool disableMistTeleport() override
        {
            ++mistOffCalls;
            return true;
        }
        bool setArtVisible(Obj o, bool on) override
        {
            artVis[o] = on;
            return true;
        }
        bool detectorInHands(Obj, std::string &outSid) override
        {
            outSid = detOn ? detSid : "";
            return detOn;
        }
        bool remoteDetector(int view, std::string &outSid) override
        {
            auto it = remoteDet.find(view);
            if (it != remoteDet.end() && !it->second.empty())
            {
                outSid = it->second;
                return true;
            }
            outSid.clear();
            return false;
        }
        void ioUrgent(const char *why) override
        {
            urgents.push_back(why ? why : "");
        }
        bool remoteV3(int v, double &x, double &y, double &z, double &recv) override
        {
            auto f = vpos3.find(v);
            if (f != vpos3.end() && !vdown[v])
            {
                x = f->second.x;
                y = f->second.y;
                z = f->second.z;
                recv = t;
                return true;
            }
            return GroundWorld::remoteV3(v, x, y, z, recv);
        }
        bool rot(Obj o, Rot3 &out) override
        {
            if (!enableRot)
                return false;
            Act *a = act(o);
            if (!a)
                return false;
            out = a->rot;
            return true;
        }
        bool setRot(Obj o, const Rot3 &r) override
        {
            if (!enableRot)
                return false;
            Act *a = act(o);
            if (!a)
                return false;
            a->rot = r;
            return true;
        }
        bool setLoc(Obj o, const V3 &v) override
        {
            ++setLocCalls[o];
            return GroundWorld::setLoc(o, v);
        }
        std::vector<Obj> all(const char *cls) override
        {
            ++allCalls;
            std::string c = cls;
            if (c == "Artifact")
            {
                std::vector<Obj> r;
                for (size_t i = 1; i < acts.size(); ++i)
                    if (acts[i].live &&
                        (acts[i].cls == "Artifact" ||
                         (acts[i].cls.rfind("BP_", 0) == 0 && acts[i].cls.find("Artifact") != std::string::npos)))
                        r.push_back(objOf((int)i));
                return r;
            }
            return GroundWorld::all(cls);
        }
        bool spawnItem(const std::string &sid, double x, double y, double z) override
        {
            ++spawnCalls;
            auto it = artBp.find(sid);
            if (it != artBp.end())
            {
                Act a;
                a.name = it->second + "_s" + std::to_string(acts.size());
                a.cls = it->second;
                a.mesh = "SM_cha_bpa_01";
                a.pos = {x, y, z};
                a.inv[sid] = 1;
                acts.push_back(a);
                int idx = (int)acts.size() - 1;
                byName[a.name] = idx;
                Obj o = objOf(idx);
                coll[o] = true;
                inter[o] = true;
                artVis[o] = true;
                return true;
            }
            return GroundWorld::spawnItem(sid, x, y, z);
        }
        std::vector<Obj> comps(Obj o, const char *path) override
        {
            Act *a = act(o);
            if (a &&
                (a->cls == "Artifact" || (a->cls.rfind("BP_", 0) == 0 && a->cls.find("Artifact") != std::string::npos)))
                return {o};
            return GroundWorld::comps(o, path);
        }
        bool compActive(Obj, bool &out) override
        {
            out = true;
            return true;
        }
        bool compQuiet(Obj c, bool) override
        {
            ++quietCalls[c];
            return true;
        }
        bool compWake(Obj c, bool) override
        {
            ++wakeCalls[c];
            return true;
        }
        int spawnArt(double x, double y, double z, const std::string &clsName,
                     const std::string &mesh = "SM_cha_bpa_01")
        {
            Act a;
            a.name = clsName + "_" + std::to_string(acts.size());
            a.cls = clsName;
            a.mesh = mesh;
            a.pos = {x, y, z};
            acts.push_back(a);
            int idx = (int)acts.size() - 1;
            byName[a.name] = idx;
            Obj o = objOf(idx);
            coll[o] = true;
            inter[o] = true;
            artVis[o] = true;
            return idx;
        }
    };

    const std::string dropR12 = "sid\tmesh\tmax_stack\tkind\tbp\n"
                                "EArtifactChocolate\tSM_EArtifactChocolate\t999\tArtifact\tBP_EArtifactChocolate_C\n"
                                "AArtifactWeirdBall\tSM_cha_bpa_01\t1\tArtifact\tBP_AArtifactBall_C\n"
                                "AArtifactWeirdBolt\tSM_cha_bpa_01\t1\tArtifact\tBP_AArtifactBolt_C\n"
                                "AArtifactWeirdKettle\tSM_cha_bpa_01\t1\tArtifact\tBP_AArtifactKettle_C\n";

    // R12-1a: Weird items forced rev=1 at registration (>600cm) and steady-state (>1200cm), plus
    // artDetectorRequired==false.
    {
        R12World h;
        h.isHost = true;
        h.drop5Tsv = dropR12;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        int wb = h.spawnArt(8000, 300, 100, "BP_AArtifactBall_C"); // 30m away (>600 and >1200)
        int custom = h.spawnArt(8200, 300, 100, "BP_EArtifactChocolate_C", "SM_EArtifactChocolate");
        h.useArtRevMap = true;
        h.artRevMap[h.objOf(wb)] = false;
        h.artRevMap[h.objOf(custom)] = false;
        h.detReqMap[h.objOf(custom)] = false;
        h.step(1.0);
        std::string ar1 = outArtAR();
        check(ar1.find("1;AArtifactWeirdBall;8000;300;100") != std::string::npos && ar1.find(";0") == std::string::npos,
              "R12-1a: WeirdBall and bDetectorRequired==false register rev=1 beyond 600 cm");
        h.step(1.2);
        std::string ar2 = outArtAR();
        check(ar2.find(";0") == std::string::npos,
              "R12-1b: WeirdBall and bDetectorRequired==false stay rev=1 on steady-state beyond 1200 cm");
    }

    // R12-1c: Client WeirdBolt safety: no spawnItem, no park, claim uses lastLocalPos vs Host pos 80m away.
    {
        R12World c;
        c.isHost = false;
        c.drop5Tsv = dropR12;
        c.artBp["AArtifactWeirdBolt"] = "BP_AArtifactBolt_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        int localBolt = c.spawnArt(5100, 300, 100, "BP_AArtifactBolt_C"); // 100cm from Client
        c.parts["AR"] = "7;AArtifactWeirdBolt;13000;300;100";             // Host Tornado 80m away!
        c.step(1.0);
        check(c.spawnCalls == 0 && !c.acts[localBolt].hid && std::fabs(c.acts[localBolt].pos.x - 5100.0) < 1e-3,
              "R12-1c: Client skips spawnItem and never parks native WeirdBolt");
        // Client picks up local WeirdBolt -> claims using lastLocalPos (5100) despite Host M.pos at 13000!
        c.acts[localBolt].live = false;
        c.step(1.1);
        check(outU().find("AA,7,AArtifactWeirdBolt,1") != std::string::npos,
              "R12-1d: Client claims WeirdBolt using lastLocalPos even when Host M.pos is 80m away");
    }

    // R12-1e: artsync=2 Weird spawner sets single=true, until=1e15, never reopens on tick.
    {
        R12World h;
        h.isHost = true;
        h.fl["artsync"] = FlagV{true, 2, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.fl["artcool"] = FlagV{true, 5400, ""};
        h.gs = 1000.0;
        h.files["s2u_artspawn.tsv"] = "sid\tproto\tx\ty\tz\tonstart\n484C79DF466E41A9462B50AE199636B9\tWeirdKettleArtif"
                                      "actSpawner\t227864\t652083\t252\ttrue\n";
        h.acts[0].pos = {227864, 652083, 252};
        int k = h.spawnArt(227864, 652083, 252, "BP_AArtifactKettle_C");
        h.step(1.0);
        h.t = 30.0; // past artquiet=20
        h.step(30.0);
        h.acts[k].live = false;
        h.step(31.0);
        check(outArt() == "#AL:1" && h.mistOffCalls == 1,
              "R12-1e/3a: artsync=2 WeirdKettle spawner marks taken and disables Mist teleport");
        h.gs = 20000.0;
        h.step(32.5);
        check(outArt() == "#AL:1" && !h.hasLog("items.art_reopen place=1"),
              "R12-1f: artsync=2 single Weird spawner never reopens when 1e15 - gs > cool + 60");
    }

    // R12-2a/b: Normal artifact flees 2-8 hops ONLY with detector out, reveals when fleeLeft==0, then re-hides out of
    // range.
    {
        R12World h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 1;
        h.drop5Tsv = dropR12;
        h.detTsv = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\nGilka\tGilka\t10000\t250\t100\n";
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        int art = h.spawnArt(9000, 300, 100, "BP_EArtifactChocolate_C", "SM_EArtifactChocolate");
        Obj oa = h.objOf(art);
        h.useArtRevMap = true;
        h.artRevMap[oa] = false;
        h.step(1.0);

        // Client WITHOUT detector inside 200cm -> must NOT flee or reveal!
        h.vpos3[0] = {8950, 300, 100};
        h.step(1.2);
        check(std::fabs(h.acts[art].pos.x - 9000.0) < 1e-3 && outArtAR().find(";0") != std::string::npos,
              "R12-2a: normal artifact does NOT flee or reveal without detector");

        // Client WITH detector chases artifact until all 2-8 flee hops exhaust and it reveals!
        h.remoteDet[0] = "Gilka";
        int flees = 0;
        double tt = 2.0;
        for (int step = 0; step < 12; ++step)
        {
            // Alternate sides: the chase stays outside pickup range while the artifact keeps
            // bouncing between its two registered hop points instead of stranding on the
            // un-reachable 500 cm prediction.
            h.vpos3[0] = {h.acts[art].pos.x + (step % 2 == 0 ? -230.0 : 230.0), h.acts[art].pos.y, h.acts[art].pos.z};
            double prevX = h.acts[art].pos.x;
            h.step(tt);
            if (std::fabs(h.acts[art].pos.x - prevX) > 200.0)
                ++flees;
            if (outArtAR().find(";0") == std::string::npos)
                break;
            tt += 1.6;
        }
        check(flees >= 2 && flees <= 8 && outArtAR().find(";0") == std::string::npos,
              "R12-2b: normal artifact flees 2-8 hops with detector out before revealing");

        // Out-of-range re-hide: move Client > 250 * 1.35 = 337.5 cm away -> re-hides!
        h.vpos3[0] = {h.acts[art].pos.x - 400.0, h.acts[art].pos.y, h.acts[art].pos.z};
        h.urgents.clear();
        h.step(tt + 1.0);
        check(!h.artVis[oa] && !h.inter[oa] && !h.phys[oa] && outArtAR().find(";0") != std::string::npos &&
                  !h.urgents.empty() && h.urgents.back() == "ar",
              "R12-2c: remoteDetRev artifact re-hides and sends ioUrgent('ar') when detector leaves showRad*1.35");
    }

    // R12-2d: Client art_mute 10 Hz oscillation fixed by testing origPos instead of +50000 parked pos.
    {
        R12World c;
        c.isHost = false;
        c.drop5Tsv = dropR12;
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        int nat = c.spawnArt(5200, 300, 100, "BP_EArtifactChocolate_C", "SM_EArtifactChocolate");
        Obj on = c.objOf(nat);
        c.step(1.0); // parks at +50000
        int q0 = c.quietCalls[on], w0 = c.wakeCalls[on];
        c.step(1.1);
        c.step(1.2);
        c.step(1.3);
        check(c.acts[nat].hid && c.quietCalls[on] == q0 && c.wakeCalls[on] == w0,
              "R12-2d: Client parked artifact does not oscillate mute/wake across 10 Hz ticks");
    }

    // R12-3b: WeirdKettle claimed/removed on Client & claimed on Host invokes disableMistTeleport().
    {
        R12World c;
        c.isHost = false;
        c.drop5Tsv = dropR12;
        c.artBp["AArtifactWeirdKettle"] = "BP_AArtifactKettle_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.parts["AR"] = "9;AArtifactWeirdKettle;5050;300;100";
        c.step(1.0);
        c.parts["AR"] = ""; // Host removed Kettle from #AR while Client within 1200cm -> disableMistTeleport!
        c.step(1.1);
        check(c.mistOffCalls == 1, "R12-3b: removing WeirdKettle from #AR near player invokes disableMistTeleport");

        // Host cell unload (>150m away from Kettle, no player near) must NOT prematurely disable Mist teleport.
        R12World cf;
        cf.isHost = false;
        cf.drop5Tsv = dropR12;
        cf.artBp["AArtifactWeirdKettle"] = "BP_AArtifactKettle_C";
        cf.fl["artsync"] = FlagV{true, 3, ""};
        cf.fl["artmute"] = FlagV{true, 1, ""};
        cf.acts[0].pos = {20000, 300, 100};
        cf.parts["AR"] = "9;AArtifactWeirdKettle;5050;300;100";
        cf.step(1.0);
        cf.parts["AR"] = "";
        cf.step(1.1);
        check(cf.mistOffCalls == 0,
              "R12-3b2: removing WeirdKettle from #AR when all players far away does NOT disable Mist teleport");

        R12World h;
        h.isHost = true;
        h.drop5Tsv = dropR12;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.fl["itake"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        h.spawnArt(5500, 300, 100, "BP_AArtifactKettle_C");
        h.step(1.0);
        h.parts["U"] = "1,AA,1,AArtifactWeirdKettle,1";
        h.step(1.1);
        check(h.mistOffCalls == 1 && h.hasLog("items.art_auth_win hostKey=1"),
              "R12-3c: Host artAuthClaim for WeirdKettle invokes disableMistTeleport");
    }

    // R12-4a: 25 Hz dropPosRxDrain + quantized rotation + shortest-arc nlerp + steep-slope post-settle rebase.
    {
        R12World c;
        c.isHost = false;
        c.me = 1;
        c.enableRot = true;
        c.drop5Tsv = dropR12;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.parts["IDS"] = "V;epr12;1|E;1.0.1;1;1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        c.step(1.0);
        int cArt = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_EArtifactChocolate_C")
                cArt = (int)i;
        c.step(2.6);
        // Set initial yaw = +170 deg, then receive #IDS between tick100s with yaw = -170 deg (shortest-arc crosses 180
        // -> +180/-180, NOT 0!).
        c.acts[cArt].rot = Rot3{0, 170.0, 0};
        c.stepFrame(2.9);
        int allBefore = c.allCalls;
        c.parts["IDS"] =
            "V;epr12;2|E;1.0.1;1;1;EArtifactChocolate;1;5120;300;100;SM_EArtifactChocolate|P;1.0.1;1;0;0;-1700;0";
        c.stepFrame(3.00);
        check(c.allCalls == allBefore, "R12-4a: frameTick dropPosRxDrain never runs FindAllOf");
        c.parts["IDS"] =
            "V;epr12;3|E;1.0.1;1;1;EArtifactChocolate;1;5220;300;100;SM_EArtifactChocolate|P;1.0.1;2;0;0;-1700;0";
        c.stepFrame(3.04);
        c.stepFrame(3.06);
        check(std::fabs(c.acts[cArt].rot.yaw) > 160.0,
              "R12-4b: shortest-arc quaternion nlerp crosses +-180 wrap instead of spinning through 0");

        // Steep-slope post-settle rebase: finish settle at 3.5 -> physPaused clears with +0.5s suppress +
        // rebaseAfterSuppress.
        c.parts["IDS"] =
            "V;epr12;4|E;1.0.1;1;1;EArtifactChocolate;1;5220;300;100;SM_EArtifactChocolate|P;1.0.1;3;0;0;-1700;0";
        c.stepFrame(3.50);
        for (double tf = 3.55; tf <= 3.96; tf += 0.05)
            c.stepFrame(tf); // converge visPos <= 0.5cm and clear physPaused at >= 3.90 -> suppressMoveUntil=4.45
        c.acts[cArt].pos = {5245, 300, 95}; // Chaos slope settle (+25cm!) right after waking physics!
        c.step(4.20);
        check(outIDM().find("M;1.0.1;") == std::string::npos,
              "R12-4c: Chaos slope settle during +0.5s post-wake window is suppressed");
        c.step(4.60); // past suppressMoveUntil -> rebaseAfterSuppress snaps L.posBase = q without emitting M;!
        check(outIDM().find("M;1.0.1;") == std::string::npos,
              "R12-4d: rebaseAfterSuppress snaps L.posBase=q without false M; move");
    }

    // R12-4e: items.taken_sync burst on peer session bump (24 keys/0.1s/600B -> 12 keys/0.45s/400B).
    {
        R12World h;
        h.isHost = true;
        std::string pre;
        for (int i = 0; i < 60; ++i)
            pre += "k" + std::string(i < 10 ? "0" : "") + std::to_string(i) + "\n";
        h.files["taken.txt"] = pre;
        h.sessCount = 1;
        h.step(1.0); // steady initial (12 keys)
        std::string xs0 = outLoot();
        h.sessCount = 2; // peer session bump!
        h.step(1.1);
        std::string xs1 = outLoot();
        h.step(1.2); // 0.10s burst period!
        std::string xs2 = outLoot();
        check(xs0 == "#X:k00|k01|k02|k03|k04|k05|k06|k07|k08|k09|k10|k11" && xs1.find("k35") != std::string::npos &&
                  xs2.find("k59") != std::string::npos,
              "R12-4e: peer session bump bursts 24 keys every 0.10s (vs steady 12 keys / 0.45s)");
    }

    std::printf("R12 fixes: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static int artifactFleeAndRetireFixes()
{
    int before = fails;

    struct R13World : public GroundWorld
    {
        std::map<Obj, bool> coll, inter, phys, artVis, shoot, artRevMap;
        bool useArtRevMap = false;
        std::map<Obj, int> setLocCalls, wakeCalls, quietCalls;
        std::vector<std::string> logs, urgents;
        std::string detTsv, drop5Tsv;
        std::map<std::string, std::string> artBp;
        bool detOn = false;
        std::string detSid;
        std::map<int, std::string> remoteDet;
        std::map<int, V3> vpos3;
        bool inspOn = false;
        std::set<Obj> attached;
        int spawnCalls = 0;
        std::map<std::string, uint64_t> natBodies;

        void stepFrame(double time)
        {
            t = time;
            bind(this);
            frameTick();
        }
        uint64_t natBody(const std::string &hid, int &st) override
        {
            auto it = natBodies.find(hid);
            if (it == natBodies.end())
                return 0;
            st = 3;
            return it->second;
        }
        bool natDead(const std::string &) override
        {
            return true;
        }
        void log(const std::string &line) override
        {
            logs.push_back(line);
            GroundWorld::log(line);
        }
        bool hasLog(const std::string &sub) const
        {
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    return true;
            return false;
        }
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_detector.tsv" && !detTsv.empty())
            {
                out = detTsv;
                return true;
            }
            if (n == "s2u_drop.tsv" && !drop5Tsv.empty())
            {
                out = drop5Tsv;
                return true;
            }
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\ni1\ts\tEArtifactChocolate\ni2\ts\tAArtifactWeirdBall\ni3\ts\tBread\n";
                return true;
            }
            return GroundWorld::dataText(n, out);
        }
        bool setCollision(Obj o, bool on) override
        {
            coll[o] = on;
            return true;
        }
        int setInteraction(Obj o, bool on) override
        {
            inter[o] = on;
            return GroundWorld::setInteraction(o, on);
        }
        bool setArtifactPhysics(Obj o, bool on) override
        {
            phys[o] = on;
            return true;
        }
        bool setArtShootable(Obj o) override
        {
            shoot[o] = true;
            return true;
        }
        bool setArtVisible(Obj o, bool on) override
        {
            artVis[o] = on;
            return true;
        }
        bool artRevealed(Obj o, bool &out) override
        {
            if (useArtRevMap)
            {
                auto it = artRevMap.find(o);
                out = it != artRevMap.end() ? it->second : false;
                return true;
            }
            return GroundWorld::artRevealed(o, out);
        }
        bool artDetectorRequired(Obj, bool &out) override
        {
            out = true;
            return false;
        }
        bool detectorInHands(Obj, std::string &outSid) override
        {
            outSid = detOn ? detSid : "";
            return detOn;
        }
        bool remoteDetector(int view, std::string &outSid) override
        {
            auto it = remoteDet.find(view);
            if (it != remoteDet.end() && !it->second.empty())
            {
                outSid = it->second;
                return true;
            }
            outSid.clear();
            return false;
        }
        bool remoteV3(int v, double &x, double &y, double &z, double &recv) override
        {
            auto f = vpos3.find(v);
            if (f != vpos3.end() && !vdown[v])
            {
                x = f->second.x;
                y = f->second.y;
                z = f->second.z;
                recv = t;
                return true;
            }
            return GroundWorld::remoteV3(v, x, y, z, recv);
        }
        void ioUrgent(const char *why) override
        {
            urgents.push_back(why ? why : "");
        }
        bool pawnInspectingArtifact(Obj) override
        {
            return inspOn;
        }
        bool actorAttachedToPawn(Obj art, Obj) override
        {
            return attached.count(art) != 0;
        }
        bool setLoc(Obj o, const V3 &v) override
        {
            ++setLocCalls[o];
            return GroundWorld::setLoc(o, v);
        }
        std::vector<Obj> all(const char *cls) override
        {
            if (std::string(cls) == "Artifact")
            {
                std::vector<Obj> r;
                for (size_t i = 1; i < acts.size(); ++i)
                    if (acts[i].live &&
                        (acts[i].cls == "Artifact" ||
                         (acts[i].cls.rfind("BP_", 0) == 0 && acts[i].cls.find("Artifact") != std::string::npos)))
                        r.push_back(objOf((int)i));
                return r;
            }
            return GroundWorld::all(cls);
        }
        bool spawnItem(const std::string &sid, double x, double y, double z) override
        {
            ++spawnCalls;
            auto it = artBp.find(sid);
            if (it != artBp.end())
            {
                Act a;
                a.name = it->second + "_s" + std::to_string(acts.size());
                a.cls = it->second;
                a.mesh = "SM_EArtifactChocolate";
                a.pos = {x, y, z};
                a.inv[sid] = 1;
                acts.push_back(a);
                int idx = (int)acts.size() - 1;
                byName[a.name] = idx;
                Obj o = objOf(idx);
                coll[o] = true;
                inter[o] = true;
                artVis[o] = true;
                return true;
            }
            return GroundWorld::spawnItem(sid, x, y, z);
        }
        std::vector<Obj> comps(Obj o, const char *path) override
        {
            Act *a = act(o);
            if (a &&
                (a->cls == "Artifact" || (a->cls.rfind("BP_", 0) == 0 && a->cls.find("Artifact") != std::string::npos)))
                return {o};
            return GroundWorld::comps(o, path);
        }
        bool compActive(Obj, bool &out) override
        {
            out = true;
            return true;
        }
        bool compQuiet(Obj c, bool) override
        {
            ++quietCalls[c];
            return true;
        }
        bool compWake(Obj c, bool) override
        {
            ++wakeCalls[c];
            return true;
        }
        int spawnArt(double x, double y, double z, const std::string &clsName,
                     const std::string &mesh = "SM_EArtifactChocolate")
        {
            Act a;
            a.name = clsName + "_" + std::to_string(acts.size());
            a.cls = clsName;
            a.mesh = mesh;
            a.pos = {x, y, z};
            acts.push_back(a);
            int idx = (int)acts.size() - 1;
            byName[a.name] = idx;
            Obj o = objOf(idx);
            coll[o] = true;
            inter[o] = true;
            artVis[o] = true;
            return idx;
        }
        int artIdx(const std::string &clsName, int from = 0) const
        {
            for (size_t i = (size_t)from; i < acts.size(); ++i)
                if (acts[i].cls == clsName)
                    return (int)i;
            return -1;
        }
    };

    const std::string drop13 = "sid\tmesh\tmax_stack\tkind\tbp\n"
                               "EArtifactChocolate\tSM_EArtifactChocolate\t999\tArtifact\tBP_EArtifactChocolate_C\n";
    const std::string det13 = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                              "Gilka\tGilka\t10000\t250\t100\n";

    // Empty hand on pickup: the host holsters nothing; the client's detector goes to
    // the back during the ~2s pickup animation, so #AR rev=0 arrives while the artifact is in
    // the local pawn's hands. The mirror must not be hidden then.
    {
        R13World c;
        c.isHost = false;
        c.me = 1;
        c.drop5Tsv = drop13;
        c.detTsv = det13;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.detOn = true;
        c.detSid = "Gilka";
        c.parts["AR"] = "1;EArtifactChocolate;5200;300;100;0";
        c.step(1.0);
        int mir = c.artIdx("BP_EArtifactChocolate_C");
        Obj om = c.objOf(mir);
        check(mir > 0 && c.artVis[om] && !c.inter[om] && !c.phys[om],
              "client detector reveal inside show_radius*1.25 shows the #AR mirror without arming pickup");

        // Pickup starts: detector holstered, artifact attached to the pawn, host sends rev=0.
        c.detOn = false;
        c.inspOn = true;
        c.attached.insert(om);
        c.step(1.1);
        check(c.artVis[om] && c.coll[om], "mirror held by the local pickup animation is never hidden (empty-hand fix)");

        c.inspOn = false;
        c.attached.clear();
        c.step(1.2);
        check(!c.artVis[om] && !c.inter[om], "after the pickup ends the stale rev=0 mirror hides again");
    }

    // Invisible hops: the host used to flee at 450 cm while the client only reveals at
    // show_radius (250) -> every hop happened before the artifact was visible. Hops must only
    // fire once the client can see it, and stay inside the 400 cm mirror lerp window.
    {
        R13World h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 1;
        h.drop5Tsv = drop13;
        h.detTsv = det13;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.acts[0].pos = {4000, 300, 100};
        int art = h.spawnArt(5050, 300, 100, "BP_EArtifactChocolate_C");
        h.acts[art].hid = true; // unrevealed artifact
        h.remoteDet[0] = "Gilka";
        h.vpos3[0] = {5450, 300, 100}; // 400 cm: inside the old 450 flee floor, outside reveal
        h.step(1.0);
        check(std::fabs(h.acts[art].pos.x - 5050.0) < 1e-3 && !h.hasLog("items.art_flee"),
              "unrevealed artifact does not flee while the client is outside reveal range");

        h.vpos3[0] = {5270, 300, 100}; // 220 cm: inside the 250 cm reveal radius, outside pickup range
        h.step(1.4);
        const double hop = std::hypot(h.acts[art].pos.x - 5050.0, h.acts[art].pos.y - 300.0);
        check(h.hasLog("items.art_flee") && std::fabs(hop - 380.0) < 1.0,
              "visible flee hop is clamped to 380 cm so the client sees it arc instead of snapping");
    }

    // Native hop at frame rate: the fast loop overwrites a.pos without touching natHopAt, so the
    // 10 Hz auth tick read d == 0 and a chased artifact fled on top of the engine's own jump.
    {
        R13World h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 1;
        h.drop5Tsv = drop13;
        h.detTsv = det13;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.fl["artfastdist"] = FlagV{true, 3000, ""}; // 30 m fast radius
        auto moveCount = [&] {
            int n = 0;
            for (const auto &l : h.logs)
                if (l.find("items.art_auth_move") != std::string::npos)
                    ++n;
            return n;
        };
        h.acts[0].pos = {4000, 300, 100};
        int art = h.spawnArt(5050, 300, 100, "BP_EArtifactChocolate_C");
        h.acts[art].hid = true;
        h.remoteDet[0] = "Gilka";
        h.vpos3[0] = {5500, 300, 100}; // 450 cm: outside the 250 cm reveal radius
        h.step(1.0);
        check(outArtAR().find(";0") != std::string::npos && !h.hasLog("items.art_flee"),
              "native hop: hidden artifact registers without fleeing");

        h.acts[art].pos = {5550, 300, 100}; // 500 cm engine jump inside the fast radius
        h.stepFrame(1.2);
        check(moveCount() == 1 && std::fabs(h.acts[art].pos.x - 5550.0) < 1e-3,
              "native hop: frameTick picks up the >300 cm jump and tracks the new pos");

        h.vpos3[0] = {5330, 300, 100}; // 220 cm away: detected, outside pickup range
        h.step(1.4);
        h.step(2.5);
        check(!h.hasLog("items.art_flee") && std::fabs(h.acts[art].pos.x - 5550.0) < 1e-3,
              "native hop: flee stays suppressed for 1.5 s after a frameTick-observed jump");

        h.step(2.8);
        check(h.hasLog("items.art_flee") && std::fabs(h.acts[art].pos.x - 5170.0) < 1.0,
              "native hop: flee resumes once the 1.5 s settle window expires");

        const int beforeHop = moveCount();
        h.stepFrame(2.9);
        check(moveCount() == beforeHop && std::fabs(h.acts[art].pos.x - 5170.0) < 1.0,
              "native hop: the NOLA flee hop is not re-read as a native jump (a.pos follows setLoc)");
    }

    // Failed re-hide: only detector reveals used to re-hide, so a host-detector reveal
    // stayed visible forever after both players left.
    {
        R13World h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 0;
        h.drop5Tsv = drop13;
        h.detTsv = det13;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        int art = h.spawnArt(5050, 300, 100, "BP_EArtifactChocolate_C");
        h.acts[art].hid = true;
        h.step(1.0);
        check(outArtAR().find(";0") != std::string::npos, "hidden artifact registers rev=0");
        h.acts[art].hid = false;
        h.detOn = true;
        h.detSid = "Gilka";
        h.step(1.4);
        check(outArtAR().find(";0") == std::string::npos, "host detector reveal registers rev=1");
        h.detOn = false;
        h.acts[0].pos = {9000, 300, 100};
        h.step(1.8);
        check(!h.artVis[h.objOf(art)] && h.hasLog("items.art_auth_hide"),
              "host-detector reveal re-hides once every detector leaves (unified re-hide)");
    }

    // XSpawnObjBySID-spawned dropped artifacts must be shootable.
    {
        R13World h;
        h.isHost = true;
        h.mcOn = true;
        h.drop5Tsv = drop13;
        h.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        h.fl["idrop"] = FlagV{true, 1, ""};
        h.fl["idropui"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        h.parts["IDR"] = "1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        h.step(1.0);
        int hArt = h.artIdx("BP_EArtifactChocolate_C");
        check(hArt > 0 && h.shoot[h.objOf(hArt)] && h.phys[h.objOf(hArt)],
              "dropWakeArtifact gives a spawned dropped artifact the shootable drop profile");
    }

    // A #IDM move from the client lands in the host registry like the old #IDR M; did.
    {
        R13World hw;
        hw.isHost = true;
        hw.mcOn = true;
        hw.drop5Tsv = drop13;
        hw.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        hw.fl["idrop"] = FlagV{true, 1, ""};
        hw.fl["idropui"] = FlagV{true, 1, ""};
        hw.acts[0].pos = {5000, 300, 100};
        hw.parts["IDR"] = "1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        hw.step(1.0);
        hw.parts["IDM"] = "M;1.0.1;7;5300;300;110";
        hw.step(1.1);
        hw.stepFrame(1.12);
        check(hw.hasLog("drop.pos_recv") && outIDS().find("5300;300;110;") != std::string::npos,
              "host consumes rolling M; from #IDM into the drop registry");
    }

    // Rolling 25 Hz drop positions must leave the reliable #IDR queue for #IDM.
    {
        R13World c;
        c.isHost = false;
        c.me = 1;
        c.drop5Tsv = drop13;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.parts["IDS"] = "V;ep13;1|E;1.0.1;1;1;EArtifactChocolate;1;5020;300;100;SM_EArtifactChocolate";
        c.step(1.0);
        int cArt = c.artIdx("BP_EArtifactChocolate_C");
        c.step(2.6);
        c.acts[cArt].pos = {5600, 300, 130};
        c.step(3.0);
        c.step(3.4);
        std::string idm = outIDM();
        std::string idr = outIDR();
        check(idm.find("#IDM:M;1.0.1;1;5600;300;130") != std::string::npos && idr.find("M;") == std::string::npos,
              "rolling drop positions ride unreliable #IDM and never reliable #IDR");
    }

    // A proxy corpse spawned during a dead_pose remake gap must rebind to the native
    // corpse once it appears instead of staying stuck on the human proxy.
    {
        R13World w;
        w.isHost = false;
        w.fakeSp = true;
        w.fl["loot"] = FlagV{true, 1, ""};
        w.fl["cloot"] = FlagV{true, 1, ""};
        w.fl["clnat"] = FlagV{true, 1, ""};
        w.fl["cllog"] = FlagV{true, 1, ""};
        w.acts[0].pos = {5000, 100, 0};
        w.parts["CL"] = "BP_AI_Human_C_r13,5100,100,0,2999,1,0,Bread*1";
        w.step(1.0);
        w.step(2.0);
        check(w.acts.size() == 2, "remake gap falls back to a proxy corpse");
        w.acts[1].alive = false;
        w.step(2.5);
        // Replacement native corpse for the same hold id appears.
        int ni = (int)w.acts.size();
        {
            Act b;
            b.name = "BP_AI_Native_r13";
            b.cls = "BP_AI_Human_C";
            b.pos = {5100, 100, 0};
            b.alive = false;
            b.lb = true;
            b.uid = 3301;
            b.inv["Bread"] = 1;
            w.acts.push_back(b);
            w.byName[b.name] = ni;
            w.order.push_back(ni);
        }
        w.natStub = true;
        w.natBodies["BP_AI_Human_C_r13"] = w.addr(w.objOf(ni));
        w.step(3.0);
        check(w.hasLog("loot.cl_nat_rebind"), "proxy loot entry rebinds to the replacement native corpse");
        check(w.acts[1].hid && !w.acts[1].live, "rebound proxy is made inert and its model destroyed");
    }

    std::printf("artifact/drop/loot regression fixes: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static int corpseTapDiagLogic()
{
    int before = fails;
    namespace td = s2m_items::tapdiag;
    using td::Comp;
    using td::Fired;

    // The corpse the joiner log showed at the tap: search first and active, the hold and the item container
    // switched on by the mod. Every component is named with its role, activity and place in the walk.
    const std::vector<Comp> armed{{"DeadBody", "search", true},
                                  {"DeadBodyHoldComponent", "drag", true},
                                  {"ItemContainerInteractionComponent", "other", true}};
    {
        const std::string d = td::describe(armed);
        const size_t a0 = d.find("DeadBody:search"), a1 = d.find("DeadBodyHoldComponent:drag"),
                     a2 = d.find("ItemContainerInteractionComponent");
        check(a0 != std::string::npos && a1 != std::string::npos && a2 != std::string::npos && a0 < a1 && a1 < a2,
              "tapdiag: every component is listed with its role, in walk order");
    }
    {
        std::vector<Comp> read = armed;
        read[0].condN = 3;
        read[0].condBad = 2;
        read[0].bad = "CondA+CondB";
        read[0].blocked = 0;
        read[1].condN = 0;
        read[1].blocked = 1;
        const std::string d = td::describe(read);
        check(d.find("bad=CondA+CondB") != std::string::npos && d.find("gate=1") != std::string::npos &&
                  d.find("ItemContainerInteractionComponent:other:1:2") != std::string::npos &&
                  d.find("ItemContainerInteractionComponent:other:1:2:") == std::string::npos,
              "tapdiag: a component whose conditions were read names the refusing ones and the gate, an unread one "
              "adds nothing");
    }
    check(td::describe({}) == "-", "tapdiag: a corpse without interaction components is described as -");
    check(td::describe(std::vector<Comp>{Comp{"", "", false}}) == "-:other:0:0",
          "tapdiag: an unnamed component keeps its slot");

    // The first active component in the game's order claims the tap, whatever the roles are.
    check(td::firstName(armed) == "DeadBody", "tapdiag: first is the first active component");
    check(td::firstActive(armed) == 0, "tapdiag: first active index is its place in the walk");
    {
        const std::vector<Comp> holdFirst{{"DeadBodyHoldComponent", "drag", true},
                                          {"DeadBody", "search", true},
                                          {"ItemContainerInteractionComponent", "other", false}};
        check(td::firstName(holdFirst) == "DeadBodyHoldComponent" && td::firstActive(holdFirst) == 0,
              "tapdiag: an active hold ahead of the search is reported first");
        const std::vector<Comp> searchOff{{"DeadBody", "search", false},
                                          {"DeadBodyHoldComponent", "drag", true},
                                          {"ItemContainerInteractionComponent", "other", true}};
        check(td::firstName(searchOff) == "DeadBodyHoldComponent" && td::firstActive(searchOff) == 1,
              "tapdiag: an inactive search is skipped when picking first");
        const std::vector<Comp> allOff{{"DeadBody", "search", false}, {"DeadBodyHoldComponent", "drag", false}};
        check(td::firstName(allOff) == "-" && td::firstActive(allOff) == -1,
              "tapdiag: first is - when no component is active");
        check(td::firstName({}) == "-" && td::firstActive({}) == -1, "tapdiag: first is - without components");
    }

    // Outcome: a picked-up body and an open loot window are results; the interacted component is the fallback.
    {
        td::Evidence e;
        check(td::classify(e).fired == Fired::Unknown && std::string(td::classify(e).src) == "none" &&
                  !td::conclusive(e),
              "tapdiag: no signal at all is unknown");
        e.interacted = Fired::Search;
        check(td::classify(e).fired == Fired::Search && std::string(td::classify(e).src) == "ic" && !td::conclusive(e),
              "tapdiag: the interacted component decides only as a fallback and does not end the poll");
        e.windowOpen = true;
        check(td::classify(e).fired == Fired::Search && std::string(td::classify(e).src) == "window" &&
                  td::conclusive(e),
              "tapdiag: an open loot window is a search");
        e.interacted = Fired::Hold;
        check(td::classify(e).fired == Fired::Search, "tapdiag: an open window outranks the interacted component");
        e.dragging = true;
        check(td::classify(e).fired == Fired::Hold && std::string(td::classify(e).src) == "carry" && td::conclusive(e),
              "tapdiag: a picked-up body is a hold and outranks everything else");
        td::Evidence o;
        o.interacted = Fired::Other;
        check(td::classify(o).fired == Fired::Other, "tapdiag: an item container interaction is other");
    }
    check(td::firedOfRole("search") == Fired::Search && td::firedOfRole("drag") == Fired::Hold &&
              td::firedOfRole("npc") == Fired::Other && td::firedOfRole("other") == Fired::Other &&
              td::firedOfRole("container") == Fired::Other,
          "tapdiag: component roles map to what the tap did");
    check(std::string(td::firedName(Fired::Search)) == "search" && std::string(td::firedName(Fired::Hold)) == "hold" &&
              std::string(td::firedName(Fired::Other)) == "other" &&
              std::string(td::firedName(Fired::Unknown)) == "unknown",
          "tapdiag: fired names");

    // The full line, as the live check reads it.
    {
        td::Report r;
        r.actor = "BP_AI_Human_C_2147460658";
        r.comps = armed;
        r.touchS = 0.84;
        r.verdict = {Fired::Hold, "carry"};
        r.holdPress = true;
        r.ic = "DeadBodyHoldComponent";
        // The facts the live check reads are on the line; their layout is not pinned.
        const std::string line = td::line(r);
        auto has = [&](const std::string &s, const char *k) { return s.find(k) != std::string::npos; };
        check(has(line, "loot.tap_diag") && has(line, "BP_AI_Human_C_2147460658") && has(line, "fired=hold") &&
                  has(line, "src=carry") && has(line, "hold_press=1") && has(line, "DeadBodyHoldComponent") &&
                  !has(line, "forced_order"),
              "tapdiag: the line names the corpse, what the tap did, how it was seen and the hold press");
        td::Report n;
        n.actor = "BP_AI_Human_C_1";
        const std::string nl = td::line(n);
        check(has(nl, "fired=unknown") && has(nl, "src=none") && has(nl, "hold_press=0"),
              "tapdiag: a corpse with nothing observed reads unknown");
    }

    std::printf("corpse tap diagnostic logic: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static int corpseInteractionFixes()
{
    int before = fails;
    using namespace pure;

    check(interRole("DeadBody") == InterRole::Search, "corpse: DeadBody classified as search");
    check(interRole("DeadBodyHoldComponent") == InterRole::Drag,
          "corpse: DeadBodyHoldComponent classified as pickup hold");
    check(interRole("NPCComponent") == InterRole::LiveNpc, "corpse: NPCComponent classified as live npc");
    check(interRole("PlayerInteractionComponent") == InterRole::Other, "corpse: unrelated component left alone");
    check(interRole("ItemContainerInteractionComponent") == InterRole::Container,
          "corpse: the item-container prompt has its own role");
    check(interRole("MutantLootInteractionComponent") == InterRole::Other,
          "corpse: a mutant loot prompt is not the container role");

    // The state of a human corpse the game owns: search off, hold on, item container on. A copy that starts in any
    // other state is moved there; a corpse already there is left alone.
    {
        // A fresh copy as the game creates it: search on, hold and container off.
        const std::vector<InterRole> roles{InterRole::Search, InterRole::Container, InterRole::Drag};
        const auto ops = interPlan(roles, {true, false, false}, true);
        std::vector<bool> now{true, false, false};
        for (const auto &op : ops)
            now[(size_t)op.slot] = op.on;
        check(!now[0] && now[1] && now[2], "corpse: a fresh copy ends with search off, container on and hold on");
        check(!ops.empty() && ops[0].slot == 0 && !ops[0].on, "corpse: the search is switched off before the others");
    }
    {
        // The game flipped an armed copy: hold and container switched off, or the search switched back on. The
        // focus-time check applies the same plan, which restores exactly the target state.
        const std::vector<InterRole> roles{InterRole::Search, InterRole::Drag, InterRole::Container};
        const auto off = interPlan(roles, {false, false, false}, true);
        check(off.size() == 2 && off[0].on && off[1].on && off[0].slot != off[1].slot && off[0].slot != 0 &&
                  off[1].slot != 0,
              "corpse: hold and container the game switched off are enabled again, the search stays off");
        const auto flipped = interPlan(roles, {true, true, true}, true);
        check(flipped.size() == 1 && flipped[0].slot == 0 && !flipped[0].on,
              "corpse: a search the game switched back on is the only thing switched off");
    }
    {
        // The corpse the host showed: search off, hold on, container on. Nothing to repair.
        const std::vector<InterRole> roles{InterRole::Search, InterRole::Drag, InterRole::Container};
        check(interPlan(roles, {false, true, true}, true).empty(),
              "corpse: a search that is off beside a hold and a container is the game's own state and stays");
    }
    {
        // Only the missing prompts are enabled and nothing the game has on is cycled.
        const std::vector<InterRole> roles{InterRole::Search, InterRole::Container, InterRole::Drag};
        const auto ops = interPlan(roles, {false, true, false}, true);
        check(ops.size() == 1 && ops[0].slot == 2 && ops[0].on, "corpse: only the hold that was left off is enabled");
    }
    {
        // A prompt the game enabled for another purpose, and live talk/trade, are never touched.
        const std::vector<InterRole> roles{InterRole::Search, InterRole::Drag, InterRole::Container, InterRole::Other,
                                           InterRole::LiveNpc};
        const auto ops = interPlan(roles, {true, false, false, true, false}, true);
        bool touched = false;
        for (const auto &op : ops)
            touched = touched || op.slot == 3 || op.slot == 4;
        check(!touched, "corpse: an unrelated prompt and the live npc components are left alone");
    }
    {
        // A body with a search prompt and no container prompt is looted through the search.
        const auto ops = interPlan({InterRole::Drag, InterRole::Search}, {true, false}, true);
        check(ops.size() == 1 && ops[0].slot == 1 && ops[0].on, "corpse: without a container prompt the search is on");
        check(interPlan({InterRole::Drag, InterRole::Search}, {false, true}, true).empty(),
              "corpse: that search stays on");
    }
    {
        // A mutant has its one other component and no search, hold or container: unchanged.
        const auto ops = interPlan({InterRole::Other}, {false}, true);
        check(ops.size() == 1 && ops[0].slot == 0 && ops[0].on, "corpse: a mutant's loot component is enabled");
        check(interPlan({InterRole::Other}, {true}, true).empty(), "corpse: an enabled mutant loot component stays");
        check(interPlan({InterRole::Drag}, {false}, true).empty(), "corpse: a hold-only body keeps the game's state");
    }
    {
        // Live talk/trade must never be re-enabled on a dead body; disabling still turns it off.
        const auto keep = interPlan({InterRole::LiveNpc}, {false}, true);
        check(keep.empty(), "corpse: inactive live npc component stays off");
        const auto off = interPlan({InterRole::LiveNpc, InterRole::Search}, {true, true}, false);
        check(off.size() == 1 && off[0].slot == 0 && !off[0].on, "corpse: disabling turns talk off and keeps search");
    }

    // ObjPrototype MaxHP of the spawned proxy has to sit inside clTick's adoption window.
    {
        auto fileText = [](const char *rel) {
            for (const char *root : {"", "../../"})
            {
                std::ifstream in(std::string(root) + rel, std::ios::binary);
                if (in)
                {
                    std::stringstream ss;
                    ss << in.rdbuf();
                    return ss.str();
                }
            }
            return std::string();
        };
        auto field = [](const std::string &txt, const char *sid, const char *key) -> std::string {
            const size_t hash = txt.find(std::string(sid) + " : struct.begin");
            if (hash == std::string::npos)
                return std::string();
            const std::string want = std::string(key) + " = ";
            size_t p = txt.find('\n', hash);
            while (p != std::string::npos)
            {
                const size_t nl = txt.find('\n', p + 1);
                std::string line = txt.substr(p + 1, nl == std::string::npos ? std::string::npos : nl - p - 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (line.find(" : struct.begin") != std::string::npos && !line.empty() && line[0] != ' ')
                    return std::string();
                const size_t q = line.find(want);
                if (q != std::string::npos)
                    return line.substr(q + want.size());
                if (nl == std::string::npos)
                    break;
                p = nl;
            }
            return std::string();
        };
        const std::string npc = fileText("paksrc/static/NPCPrototypes/zzzzzz_NolaAvatar.cfg");
        const std::string obj = fileText("paksrc/static/ObjPrototypes/zzzzzz_NolaAvatar.cfg");
        check(!npc.empty() && !obj.empty(), "corpse: prototype configs readable");
        check(field(npc, "Nola_NpcCopyProto", "NameTextKey") == "sid_character_stalker_0",
              "corpse: Nola_NpcCopyProto has a name text key");
        check(field(npc, "Nola_NpcCopyProto", "UseGeneratedName") == "true",
              "corpse: Nola_NpcCopyProto keeps generated names");
        const std::string hp = field(obj, "Nola_LootBody", "MaxHP");
        const double mh = hp.empty() ? 0.0 : std::atof(hp.c_str());
        check(mh >= kProxyHpMin && mh <= kProxyHpMax, "corpse: Nola_LootBody MaxHP inside proxy adoption window");
        check(std::fabs(mh - kProxyHp) < 0.5, "corpse: Nola_LootBody MaxHP matches the proxy sentinel");
    }

    // A spawned proxy corpse with the configured MaxHP is adopted on the first scan and killed
    // cleanly instead of timing out.
    {
        struct ProxyWorld : public GroundWorld
        {
            std::vector<std::string> logs;
            void log(const std::string &line) override
            {
                logs.push_back(line);
                GroundWorld::log(line);
            }
            bool hasLog(const std::string &sub) const
            {
                for (const auto &l : logs)
                    if (l.find(sub) != std::string::npos)
                        return true;
                return false;
            }
            bool dataText(const std::string &n, std::string &out) override
            {
                if (n == "loot_sids.tsv")
                {
                    out = "k1\tt\tv\ni1\ts\tBread\n";
                    return true;
                }
                return GroundWorld::dataText(n, out);
            }
        } w;
        w.isHost = false;
        w.fakeSp = true;
        w.fl["loot"] = FlagV{true, 1, ""};
        w.fl["cloot"] = FlagV{true, 1, ""};
        w.fl["clnat"] = FlagV{true, 1, ""};
        w.fl["cllog"] = FlagV{true, 1, ""};
        w.acts[0].pos = {5000, 100, 0};
        w.parts["CL"] = "BP_AI_Human_C_r17,5100,100,0,2999,1,0,Bread*1";
        w.step(1.0);
        w.step(2.0);
        check(w.acts.size() == 2, "corpse: client spawns a proxy for an unreachable corpse");
        w.step(3.0);
        w.step(8.0);
        check(!w.hasLog("loot.cl_spawn_timeout"), "corpse: Nola_LootBody adopted without spawn timeout");
        check(w.hasLog("loot.cl_ready mode=proxy"), "corpse: proxy corpse reaches the lootable state");
    }

    std::printf("spawned corpse interaction fixes: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static int detectorChaseFixes()
{
    int before = fails;

    const std::string dropPatch = "sid\tmesh\tmax_stack\tkind\tbp\n"
                                  "EArtifactChocolate\tSM_EArtifactChocolate\t999\tArtifact\tBP_EArtifactChocolate_C\n"
                                  "AArtifactWeirdBolt\tSM_cha_bpa_01\t1\tArtifact\tBP_AArtifactBolt_C\n";

    struct DetWorld : public GroundWorld
    {
        std::map<Obj, bool> coll, inter, phys, artVis;
        std::vector<std::string> logs, urgents;
        std::string detTsv, drop5Tsv;
        std::map<std::string, std::string> artBp;
        std::vector<DetCfgOverride> detOvs;
        bool detOn = false;
        std::string detSid;
        std::map<int, std::string> remoteDet;
        std::map<int, V3> vpos3;
        bool inspOn = false;
        std::set<Obj> attached;

        void stepFrame(double time)
        {
            t = time;
            bind(this);
            frameTick();
        }
        void log(const std::string &line) override
        {
            logs.push_back(line);
            GroundWorld::log(line);
        }
        bool hasLog(const std::string &sub) const
        {
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    return true;
            return false;
        }
        int countLog(const std::string &sub) const
        {
            int n = 0;
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    ++n;
            return n;
        }
        void detectorCfgOverrides(std::vector<DetCfgOverride> &out) override
        {
            out = detOvs;
        }
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_detector.tsv" && !detTsv.empty())
            {
                out = detTsv;
                return true;
            }
            if (n == "s2u_drop.tsv" && !drop5Tsv.empty())
            {
                out = drop5Tsv;
                return true;
            }
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\ni1\ts\tEArtifactChocolate\ni2\ts\tAArtifactWeirdBolt\n";
                return true;
            }
            return GroundWorld::dataText(n, out);
        }
        bool setCollision(Obj o, bool on) override
        {
            coll[o] = on;
            return true;
        }
        int setInteraction(Obj o, bool on) override
        {
            inter[o] = on;
            return 1;
        }
        bool setArtifactPhysics(Obj o, bool on) override
        {
            phys[o] = on;
            return true;
        }
        bool setArtVisible(Obj o, bool on) override
        {
            artVis[o] = on;
            return true;
        }
        bool detectorInHands(Obj, std::string &outSid) override
        {
            outSid = detOn ? detSid : "";
            return detOn;
        }
        bool remoteDetector(int view, std::string &outSid) override
        {
            auto it = remoteDet.find(view);
            if (it != remoteDet.end() && !it->second.empty())
            {
                outSid = it->second;
                return true;
            }
            outSid.clear();
            return false;
        }
        bool remoteV3(int v, double &x, double &y, double &z, double &recv) override
        {
            auto f = vpos3.find(v);
            if (f != vpos3.end() && !vdown[v])
            {
                x = f->second.x;
                y = f->second.y;
                z = f->second.z;
                recv = t;
                return true;
            }
            return GroundWorld::remoteV3(v, x, y, z, recv);
        }
        void ioUrgent(const char *why) override
        {
            urgents.push_back(why ? why : "");
        }
        bool pawnInspectingArtifact(Obj) override
        {
            return inspOn;
        }
        bool actorAttachedToPawn(Obj a, Obj) override
        {
            return attached.count(a) != 0;
        }
        std::vector<Obj> all(const char *cls) override
        {
            if (std::string(cls) == "Artifact")
            {
                std::vector<Obj> r;
                for (size_t i = 1; i < acts.size(); ++i)
                    if (acts[i].live &&
                        (acts[i].cls == "Artifact" ||
                         (acts[i].cls.rfind("BP_", 0) == 0 && acts[i].cls.find("Artifact") != std::string::npos)))
                        r.push_back(objOf((int)i));
                return r;
            }
            return GroundWorld::all(cls);
        }
        bool spawnItem(const std::string &sid, double x, double y, double z) override
        {
            auto it = artBp.find(sid);
            if (it == artBp.end())
                return false;
            Act a;
            a.name = it->second + "_s" + std::to_string(acts.size());
            a.cls = it->second;
            a.mesh = "ArtMesh";
            a.pos = {x, y, z};
            a.inv[sid] = 1;
            acts.push_back(a);
            int idx = (int)acts.size() - 1;
            byName[a.name] = idx;
            Obj o = objOf(idx);
            coll[o] = true;
            inter[o] = true;
            artVis[o] = true;
            return true;
        }
        std::vector<Obj> comps(Obj o, const char *path) override
        {
            Act *a = act(o);
            if (a &&
                (a->cls == "Artifact" || (a->cls.rfind("BP_", 0) == 0 && a->cls.find("Artifact") != std::string::npos)))
            {
                std::string p = path;
                if (p == "/Script/AkAudio.AkComponent" || p == "/Script/Niagara.NiagaraComponent" ||
                    p == "/Script/Stalker2.PhysicsInteractionComponent" ||
                    p == "/Script/Stalker2.ArtifactInteractableComponent")
                    return {o};
            }
            return GroundWorld::comps(o, path);
        }
        bool compActive(Obj, bool &out) override
        {
            out = true;
            return true;
        }
        bool compQuiet(Obj, bool) override
        {
            return true;
        }
        bool compWake(Obj, bool) override
        {
            return true;
        }
        int spawnArt(double x, double y, double z, const std::string &clsName)
        {
            Act a;
            a.name = clsName + "_" + std::to_string(acts.size());
            a.cls = clsName;
            a.mesh = "ArtMesh";
            a.pos = {x, y, z};
            acts.push_back(a);
            int idx = (int)acts.size() - 1;
            byName[a.name] = idx;
            Obj o = objOf(idx);
            coll[o] = true;
            inter[o] = true;
            return idx;
        }
        int artIdx(const std::string &clsName) const
        {
            for (size_t i = 1; i < acts.size(); ++i)
                if (acts[i].cls == clsName)
                    return (int)i;
            return -1;
        }
        void tick(double time)
        {
            stepFrame(time);
            step(time);
        }
    };

    const std::string detEcho = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                                "Echo\tEcho\t5000\t230\t230\n";
    const std::string detGilka = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                                 "Gilka\tGilka\t10000\t250\t100\n";

    // Mod pak detector radii: the `{bpatch}` override (Echo show 400) must reach the client reveal,
    // otherwise a 380 cm artifact stays invisible behind the shipped 230 cm table value.
    for (bool useOv : {false, true})
    {
        DetWorld c;
        c.isHost = false;
        c.drop5Tsv = dropPatch;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.detTsv = detEcho;
        c.detOn = true;
        c.detSid = "Echo";
        if (useOv)
            c.detOvs = {DetCfgOverride{"Echo", true, 400.0, false, 0.0}};
        c.parts["AR"] = "1;EArtifactChocolate;5380;300;100;0";
        c.tick(1.0);
        int mir = c.artIdx("BP_EArtifactChocolate_C");
        Obj om = mir > 0 ? c.objOf(mir) : 0;
        if (useOv)
        {
            check(c.artVis[om] && c.coll[om], "detector cfg: bpatch show radius reveals the chase mirror");
            check(!c.inter[om] && !c.phys[om],
                  "detector cfg: reveal while the host is still fleeing keeps [F] Take and physics off");
            check(c.hasLog("items.det_cfg_override") && c.hasLog("by=detector"),
                  "detector cfg: merged override logs items.det_cfg_override and reveals by=detector");
        }
        else
        {
            check(!c.artVis[om], "detector cfg: shipped show radius keeps a 380 cm artifact hidden");
        }
    }

    // Host finished fleeing (rev=1): interaction and physics turn on without a visibility change.
    {
        DetWorld c;
        c.isHost = false;
        c.drop5Tsv = dropPatch;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.detTsv = detEcho;
        c.detOn = true;
        c.detSid = "Echo";
        c.detOvs = {DetCfgOverride{"Echo", true, 400.0, false, 0.0}};
        c.parts["AR"] = "1;EArtifactChocolate;5380;300;100;0";
        c.tick(1.0);
        int mir = c.artIdx("BP_EArtifactChocolate_C");
        Obj om = mir > 0 ? c.objOf(mir) : 0;
        check(c.artVis[om] && !c.inter[om] && !c.phys[om], "mirror chase gate starts closed while rev=0");
        c.parts["AR"] = "1;EArtifactChocolate;5380;300;100;1";
        c.tick(1.2);
        check(c.artVis[om] && c.inter[om] && c.phys[om],
              "mirror gates [F] Take and physics on once the host sets rev=1");
    }

    // The weird bolt is carried natively: the client binds the local actor instead of spawning a
    // mirror, so no duplicate artifact appears and its physics is never toggled by the mirror path.
    {
        DetWorld c;
        c.isHost = false;
        c.drop5Tsv = dropPatch;
        c.artBp["AArtifactWeirdBolt"] = "BP_AArtifactBolt_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.detTsv = detGilka;
        int nat = c.spawnArt(5100, 300, 100, "BP_AArtifactBolt_C");
        c.parts["AR"] = "1;AArtifactWeirdBolt;5100;300;100;1";
        c.tick(1.0);
        c.tick(1.2);
        int bolts = 0;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_AArtifactBolt_C")
                ++bolts;
        check(bolts == 1 && !c.acts[nat].hid, "weird bolt stays the single local actor instead of a spawned mirror");
    }

    // Chase hysteresis: a hop that lands outside showRad keeps the mirror visible through the 2 s
    // grace window, and only hides once the client is past showRad * 1.35 + 450 with no grace left.
    {
        DetWorld c;
        c.isHost = false;
        c.drop5Tsv = dropPatch;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.detTsv = detGilka;
        c.detOn = true;
        c.detSid = "Gilka";
        c.parts["AR"] = "1;EArtifactChocolate;5250;300;100;0";
        c.tick(1.0);
        int mir = c.artIdx("BP_EArtifactChocolate_C");
        Obj om = mir > 0 ? c.objOf(mir) : 0;
        check(c.artVis[om], "chase hysteresis: mirror revealed inside the detector radius");

        // Hop to 700 cm: outside the 250 cm show radius but inside 250 * 1.35 + 450 = 787.5 cm.
        c.parts["AR"] = "1;EArtifactChocolate;5700;300;100;0";
        c.tick(1.1);
        for (int i = 1; i <= 8; ++i)
            c.stepFrame(1.1 + 0.1 * i);
        check(c.artVis[om], "chase hysteresis: a hop inside showRad*1.35+450 keeps the mirror visible");

        // Hop to 1000 cm: outside the keep radius, still inside the 2 s post-hop grace window.
        c.parts["AR"] = "1;EArtifactChocolate;6000;300;100;0";
        c.tick(2.0);
        for (int i = 1; i <= 8; ++i)
            c.stepFrame(2.0 + 0.1 * i);
        check(c.artVis[om], "chase hysteresis: the 2 s post-hop grace window holds the mirror visible");
        c.tick(4.6);
        check(!c.artVis[om] && !c.inter[om],
              "chase hysteresis: mirror hides once past showRad*1.35+450 and the grace window expired");

        // Back inside the detector radius, then holster: hiding is immediate.
        c.parts["AR"] = "1;EArtifactChocolate;5300;300;100;0";
        c.tick(4.8);
        check(c.artVis[om], "chase hysteresis: mirror reveals again inside the detector radius");
        for (int i = 1; i <= 8; ++i)
            c.stepFrame(4.8 + 0.1 * i);
        c.detOn = false;
        c.tick(5.8);
        check(!c.artVis[om], "chase hysteresis: holstering the detector hides the mirror immediately");
    }

    // 400..1200 cm corrections arc instead of snapping: the mirror is never teleported straight to
    // the new host position, and it lands exactly on it.
    {
        DetWorld c;
        c.isHost = false;
        c.drop5Tsv = dropPatch;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.detTsv = detGilka;
        c.parts["AR"] = "1;EArtifactChocolate;5050;300;100;1";
        c.tick(1.0);
        int mir = c.artIdx("BP_EArtifactChocolate_C");
        check(mir > 0 && std::fabs(c.acts[mir].pos.x - 5050.0) < 1e-6, "mirror arc: binds at the host position");

        c.parts["AR"] = "1;EArtifactChocolate;5650;300;100;1";
        c.tick(1.1);
        c.stepFrame(1.2);
        const double midX = c.acts[mir].pos.x;
        const double midZ = c.acts[mir].pos.z;
        check(midX > 5050.0 && midX < 5650.0,
              "mirror arc: a 600 cm correction interpolates instead of hard-teleporting");
        check(midZ > 100.0 && midZ < 100.0 + 160.0, "mirror arc: the hop lifts vertically mid-flight");
        for (int i = 1; i <= 12; ++i)
            c.stepFrame(1.2 + 0.1 * i);
        check(std::fabs(c.acts[mir].pos.x - 5650.0) < 1.0 && std::fabs(c.acts[mir].pos.z - 100.0) < 1.0,
              "mirror arc: the hop finishes exactly on the host position");

        // A 1200 cm correction still arcs; anything beyond it may snap.
        c.parts["AR"] = "1;EArtifactChocolate;6850;300;100;1";
        c.tick(2.6);
        c.stepFrame(2.7);
        check(c.acts[mir].pos.x > 5650.0 && c.acts[mir].pos.x < 6850.0,
              "mirror arc: a 1200 cm correction still interpolates");
    }

    // Carried weird bolt: continuous movement must not wake the wire at frame rate nor spam the
    // move log, while a real hop keeps the 10 Hz cadence.
    {
        check(pure::artMoveOf("AArtifactWeirdBolt", 40.0).carry && !pure::artMoveOf("AArtifactWeirdBolt", 40.0).jump,
              "art move: a carried bolt move is classified as carry");
        check(std::fabs(pure::artMoveLogGap(pure::artMoveOf("AArtifactWeirdBolt", 40.0)) - 5.0) < 1e-9 &&
                  std::fabs(pure::artMoveUrgentGap(pure::artMoveOf("AArtifactWeirdBolt", 40.0)) - 0.2) < 1e-9,
              "art move: carried bolt logs every 5 s and wakes at 5 Hz");
        check(pure::artMoveOf("AArtifactWeirdBolt", 690.0).jump &&
                  std::fabs(pure::artMoveUrgentGap(pure::artMoveOf("AArtifactWeirdBolt", 690.0)) - 0.1) < 1e-9,
              "art move: a 690 cm native hop keeps the 10 Hz cadence");
        check(pure::artMoveOf("EArtifactChocolate", 40.0).jump && !pure::artMoveOf("EArtifactChocolate", 40.0).carry,
              "art move: non-bolt artifacts keep the normal log gap");
    }
    for (bool bolt : {false, true})
    {
        DetWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 1;
        h.drop5Tsv = dropPatch;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        const std::string sip = bolt ? "AArtifactWeirdBolt" : "EArtifactChocolate";
        int art = bolt ? h.spawnArt(5050, 300, 100, "BP_AArtifactBolt_C")
                       : h.spawnArt(5050, 300, 100, "BP_EArtifactChocolate_C");
        h.step(1.0);
        check(h.hasLog("items.art_auth_reg hostKey=1 sid=" + sip),
              bolt ? "bolt throttle: host registers the carried bolt" : "bolt throttle: host registers the artifact");
        // 40 cm per frame for one second: a carried artifact, not a hop.
        for (int i = 1; i <= 60; ++i)
        {
            h.acts[art].pos.x += 40.0;
            h.stepFrame(1.0 + 0.0167 * i);
        }
        if (bolt)
        {
            check(h.urgents.size() <= 8 && h.urgents.size() >= 4,
                  "bolt throttle: carried bolt wakes the wire at ~5 Hz instead of every frame");
            check(h.countLog("items.art_auth_move") <= 1, "bolt throttle: carried bolt logs at most once per 5 s");
        }
        else
        {
            check(h.urgents.size() >= 9, "bolt throttle: a normal artifact keeps the 10 Hz move cadence");
        }
    }

    std::printf("detector cfg + artifact chase polish: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

static int lootDropArtifactFixes()
{
    int before = fails;

    // A native client corpse must stay uninteractable while its loot list is staged and receive the
    // dead-body prompt the moment it goes live.
    struct LootWorld : public GroundWorld
    {
        std::map<std::string, uint64_t> natBodies;
        std::map<Obj, bool> inter;
        std::map<Obj, int> deadCalls, refocusCalls;
        std::vector<std::string> logs;
        bool natOn() override
        {
            return !natBodies.empty();
        }
        uint64_t natBody(const std::string &hid, int &st) override
        {
            auto it = natBodies.find(hid);
            if (it == natBodies.end())
                return 0;
            st = 3;
            return it->second;
        }
        bool natDead(const std::string &) override
        {
            return true;
        }
        void log(const std::string &line) override
        {
            logs.push_back(line);
            GroundWorld::log(line);
        }
        bool hasLog(const std::string &sub) const
        {
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    return true;
            return false;
        }
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\ni1\ts\tA919D\ni2\ts\tBread\n";
                return true;
            }
            if (n == "s2u_drop.tsv")
            {
                out = "sid\tmesh\nA919D\tSM_item\n";
                return true;
            }
            return GroundWorld::dataText(n, out);
        }
        int setInteraction(Obj o, bool on) override
        {
            inter[o] = on;
            return GroundWorld::setInteraction(o, on);
        }
        int setInteractionDeadBody(Obj o, bool on, bool refocus = false) override
        {
            inter[o] = on;
            if (on)
                ++(refocus ? refocusCalls : deadCalls)[o];
            return GroundWorld::setInteraction(o, on);
        }
    };

    {
        LootWorld w;
        w.isHost = false;
        w.fl["cloot"] = FlagV{true, 1, ""};
        w.fl["clnat"] = FlagV{true, 1, ""};
        w.fl["cllog"] = FlagV{true, 1, ""};
        w.vis = false;
        Act body;
        body.name = "BP_AI_Human_C_local1";
        body.cls = "BP_AI_Human_C";
        body.pos = {5100, 100, 0};
        body.alive = false;
        body.lb = true;
        body.uid = 2798;
        body.inv["A919D"] = 2;
        w.acts.push_back(body);
        const int bi = (int)w.acts.size() - 1;
        w.byName[body.name] = bi;
        w.order.push_back(bi);
        const Obj ob = w.objOf(bi);
        w.natBodies["BP_AI_Human_C_host1"] = w.addr(ob);
        w.parts["CL"] = "BP_AI_Human_C_host1,5100,100,0,2798,1,0,A919D*2";

        w.step(1.0);
        check(w.inter.count(ob) && !w.inter[ob], "loot native: corpse interaction stays off while the list is staged");
        w.step(2.0);
        check(w.inter.count(ob) && !w.inter[ob] && w.deadCalls[ob] == 0,
              "loot native: staging never arms dead-body interaction");
        w.step(3.0);
        check(w.hasLog("loot.cl_ready") && w.inter[ob] && w.deadCalls[ob] > 0,
              "loot native: entering live arms dead-body interaction");
        w.step(4.0);
        check(w.inter[ob], "loot native: the staging pass never turns a live corpse back off");
        // The corpse state is set once per bind, and re-checked only for the corpse the player is looking at.
        const int armed = w.deadCalls[ob];
        check(armed == 1, "loot native: a live corpse is armed once");
        w.step(4.2);
        w.step(4.6);
        check(w.deadCalls[ob] == armed && w.refocusCalls[ob] == 0,
              "loot native: an unfocused corpse is never re-checked, however many ticks pass");
        w.ia = bi;
        w.step(5.0);
        check(w.refocusCalls[ob] == 1 && w.deadCalls[ob] == armed,
              "loot native: the focused corpse is re-checked on the next light tick, as a refocus");
        w.step(5.05);
        check(w.refocusCalls[ob] == 1, "loot native: the focus re-check is not repeated every light tick");
        w.step(5.5);
        check(w.refocusCalls[ob] == 2, "loot native: a look that lasts is re-checked a few times a second");
        w.ia = -1;
        w.step(6.0);
        w.step(6.5);
        check(w.refocusCalls[ob] == 2 && w.deadCalls[ob] == armed, "loot native: no focus, no re-check");
    }

    // Remaking a loot-bound corpse drops its list binding; the replacement is bound with the host's inventory and
    // armed again. The old corpse stays untouched while its loot UI is open.
    {
        struct RemakeWorld : public LootWorld
        {
            bool createItem(const std::string &sid, long long uid, long long n) override
            {
                for (auto &a : acts)
                    if (a.uid == uid)
                        a.inv[sid] += n;
                return true;
            }
            int bindCount() const
            {
                int c = 0;
                for (const auto &l : logs)
                    if (l.find("loot.cl_nat_bind ok=1") != std::string::npos)
                        ++c;
                return c;
            }
        };
        RemakeWorld w;
        w.isHost = false;
        w.fl["cloot"] = FlagV{true, 1, ""};
        w.fl["clnat"] = FlagV{true, 1, ""};
        w.fl["cllog"] = FlagV{true, 1, ""};
        w.vis = false;
        auto addBody = [&](const char *nm, long long uid, bool withLoot) {
            Act body;
            body.name = nm;
            body.cls = "BP_AI_Human_C";
            body.pos = {5100, 100, 0};
            body.alive = false;
            body.lb = true;
            body.uid = uid;
            if (withLoot)
                body.inv["A919D"] = 2;
            w.acts.push_back(body);
            const int i = (int)w.acts.size() - 1;
            w.byName[body.name] = i;
            w.order.push_back(i);
            return i;
        };
        const int b1 = addBody("BP_AI_Human_C_local1", 2798, true);
        const Obj o1 = w.objOf(b1);
        w.natBodies["BP_AI_Human_C_host1"] = w.addr(o1);
        w.parts["CL"] = "BP_AI_Human_C_host1,5100,100,0,2798,1,0,A919D*2";
        w.step(1.0);
        w.step(2.0);
        w.step(3.0);
        check(w.bindCount() == 1 && w.hasLog("loot.cl_ready"), "loot remake: the first corpse is bound and live");
        check(!s2m_items_corpse_busy(w.addr(o1)), "loot remake: an idle bound corpse is not busy");
        w.vis = true;
        w.ia = b1;
        check(s2m_items_corpse_busy(w.addr(o1)), "loot remake: a corpse open in the loot UI is busy");
        w.vis = false;
        w.ia = -1;
        check(!s2m_items_corpse_busy(0) && !s2m_items_corpse_busy(w.addr(o1) + 16),
              "loot remake: unknown addresses are never busy");
        s2m_items_corpse_remade(w.addr(o1));
        check(w.hasLog("loot.cl_nat_unbind why=corpse_remake") && w.bindCount() == 1,
              "loot remake: the binding is dropped, nothing is bound in between");
        w.natBodies["BP_AI_Human_C_host1"] = 0; // the game no longer has a body for the host's corpse
        w.step(3.5);
        check(w.bindCount() == 1, "loot remake: nothing is bound while the replacement does not exist");
        const int b2 = addBody("BP_AI_Human_C_local2", 2799, false);
        const Obj o2 = w.objOf(b2);
        w.natBodies["BP_AI_Human_C_host1"] = w.addr(o2);
        w.step(4.0);
        w.step(5.0);
        w.step(6.0);
        check(w.bindCount() == 2, "loot remake: the replacement corpse is bound");
        check(w.acts[b2].inv["A919D"] == 2, "loot remake: the replacement carries the host's inventory");
        check(w.inter.count(o2) && w.inter[o2] && w.deadCalls[o2] > 0,
              "loot remake: the replacement offers the dead-body prompt once live");
        check(s2m_items_corpse_busy(w.addr(o2)) == false, "loot remake: the replacement is idle");
    }

    // A remade corpse's replacement is on its way (body state "restoring"): the loot bind keeps waiting for it,
    // for a bounded extra time, before it falls back to a proxy corpse.
    {
        struct RestoreWorld : public LootWorld
        {
            int stReport = 0;
            bool natOn() override
            {
                return true;
            }
            uint64_t natBody(const std::string &, int &st) override
            {
                st = stReport;
                return 0;
            }
        };
        auto spawnedAt = [&](int stReport) {
            RestoreWorld w;
            w.isHost = false;
            w.stReport = stReport;
            w.fl["cloot"] = FlagV{true, 1, ""};
            w.fl["clnat"] = FlagV{true, 1, ""};
            w.vis = false;
            w.parts["CL"] = "BP_AI_Human_C_host1,5100,100,0,2798,1,0,A919D*2";
            for (int t = 1; t <= 20; ++t)
            {
                const size_t before = g_out.size();
                w.step((double)t);
                for (size_t i = before; i < g_out.size(); ++i)
                    if (g_out[i].find("STUB spawn ") != std::string::npos)
                        return t;
            }
            return -1;
        };
        const int plain = spawnedAt(0);
        const int restoring = spawnedAt(s2nat::kBodyRestoring);
        check(plain > 0, "loot restoring: without a replacement a proxy corpse is spawned");
        check(restoring > plain, "loot restoring: a restoring body delays the proxy fallback");
        // The host row is first seen at t=1; the wait is clnatwait (5 s) plus the restoring extension (3.5 s).
        check(restoring >= 9 && restoring <= 11, "loot restoring: the wait ends at clnatwait plus the extension");
    }

    const std::string artDrop = "sid\tmesh\tmax_stack\tkind\tbp\n"
                                "EArtifactChocolate\tSM_EArtifactChocolate\t999\tArtifact\tBP_EArtifactChocolate_C\n"
                                "Medkit\tSM_Medkit\t999\tConsumable\t\n";

    struct DropWorld : public GroundWorld
    {
        std::map<Obj, bool> coll, inter, phys;
        std::map<Obj, int> childHides;
        std::vector<std::string> logs;
        std::string dropTsv;
        void log(const std::string &line) override
        {
            logs.push_back(line);
            GroundWorld::log(line);
        }
        bool hasLog(const std::string &sub) const
        {
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    return true;
            return false;
        }
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_drop.tsv" && !dropTsv.empty())
            {
                out = dropTsv;
                return true;
            }
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\ni1\ts\tMedkit\ni2\ts\tEArtifactChocolate\n";
                return true;
            }
            return GroundWorld::dataText(n, out);
        }
        bool setCollision(Obj o, bool on) override
        {
            coll[o] = on;
            return true;
        }
        int setInteraction(Obj o, bool on) override
        {
            inter[o] = on;
            return GroundWorld::setInteraction(o, on);
        }
        bool setArtifactPhysics(Obj o, bool on) override
        {
            phys[o] = on;
            return true;
        }
        int hideChildPrims(Obj o) override
        {
            ++childHides[o];
            return 1;
        }
        std::set<Obj> destroyed;
        bool destroyActor(Obj o) override
        {
            // GSC Blueprint containers can ignore K2_DestroyActor and keep living.
            destroyed.insert(o);
            return false;
        }
    };

    // A non-artifact container that survives destruction must not leave a visible, interactable
    // ghost on the floor: its child primitives hide, physics stops and it drops out of the scene.
    {
        DropWorld c;
        c.isHost = false;
        c.me = 1;
        c.dropTsv = artDrop;
        c.fl["idrop"] = FlagV{true, 1, ""};
        c.fl["idropui"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5000, 300, 100};
        c.parts["IDS"] = "V;ep1;1|E;1.0.1;1;1;Medkit;1;5020;300;100;SM_Medkit";
        c.step(1.0);
        int ci = -1;
        for (size_t i = 1; i < c.acts.size(); ++i)
            if (c.acts[i].cls == "BP_StaticItemContainer_C")
                ci = (int)i;
        check(ci > 0, "drop retire: client spawns the dropped container");
        const Obj o = c.objOf(ci);
        const double z0 = c.acts[ci].pos.z;

        c.parts["IDS"] = "V;ep1;2|T;1.0.1;0";
        c.step(2.0);
        check(c.acts[ci].hid && !c.coll[o] && !c.inter[o],
              "drop retire: surviving container hides and drops collision and interaction");
        check(!c.phys[o] && c.childHides[o] > 0,
              "drop retire: surviving container stops physics and hides its child primitives");
        check(c.acts[ci].pos.z <= z0 - 49999.0, "drop retire: surviving container is parked far below the drop site");

        const size_t n0 = c.acts.size();
        c.step(3.0);
        c.step(5.0);
        check(c.acts.size() == n0 && c.acts[ci].pos.z <= z0 - 49999.0,
              "drop retire: the retired container is never respawned or rebound");
    }

    // A retired drop leaves a tombstone: the retired container coming back, or a replacement with the same item
    // at the same place, is retired as well; anything else is left alone, and so is everything once it expired.
    {
        const char *const kCont = "BP_StaticItemContainer_C";
        V3 rest;
        auto retiredDrop = [&](DropWorld &c, const std::function<void(DropWorld &)> &beforeRetire = {},
                               const char *retireIds = "V;ep1;2|T;1.0.1;0") {
            c.isHost = false;
            c.me = 1;
            c.dropTsv = artDrop;
            c.fl["idrop"] = FlagV{true, 1, ""};
            c.fl["idropui"] = FlagV{true, 1, ""};
            c.acts[0].pos = {5000, 300, 100};
            c.parts["IDS"] = "V;ep1;1|E;1.0.1;1;1;Medkit;1;5020;300;100;SM_Medkit";
            c.step(1.0);
            int ci = -1;
            for (size_t i = 1; i < c.acts.size(); ++i)
                if (c.acts[i].cls == kCont)
                    ci = (int)i;
            rest = c.acts[ci].pos;
            if (beforeRetire)
                beforeRetire(c);
            c.parts["IDS"] = retireIds;
            c.step(2.0);
            return ci;
        };
        // A container `dx`, `dy` cm from the retired drop's rest position.
        auto addContainer = [&](DropWorld &c, const std::string &mesh, double dx, double dy) {
            Act a;
            a.name = "late_" + std::to_string(c.acts.size());
            a.cls = kCont;
            a.mesh = mesh;
            a.pos = {rest.x + dx, rest.y + dy, rest.z};
            a.cont = true;
            c.acts.push_back(a);
            return (int)c.acts.size() - 1;
        };
        auto rehides = [&](const DropWorld &c) {
            int n = 0;
            for (const auto &l : c.logs)
                if (l.find("drop.local_hide act=rehide why=tombstone") != std::string::npos)
                    ++n;
            return n;
        };

        // The retired container comes back (hidden flag, collision, interaction and position undone).
        {
            DropWorld c;
            const int ci = retiredDrop(c);
            check(ci > 0 && c.acts[ci].hid, "drop tombstone: the drop is retired when the registry loses it");
            check(c.hasLog("drop.local_hide why=gone_from_registry id=1.0.1 actor=" + c.acts[ci].name +
                           " valid_after_destroy=1 retired=1 pos=" +
                           nola::fmt("%.0f,%.0f,%.0f", rest.x, rest.y, rest.z - 50000.0)),
                  "drop tombstone: the retire log names the actor, whether it outlived destroy and where it ended up");
            const Obj o = c.objOf(ci);
            for (int round = 0; round < 2; ++round)
            {
                c.acts[ci].hid = false;
                c.acts[ci].pos = {rest.x - 83.0, rest.y + 43.0, rest.z};
                c.coll[o] = true;
                c.inter[o] = true;
                c.ia = ci;
                c.step(3.0 + round * 2.0);
                check(c.acts[ci].hid && !c.coll[o] && !c.inter[o] && c.acts[ci].pos.z <= -49000.0,
                      "drop tombstone: the retired container that comes back is retired again at once");
            }
            check(rehides(c) == 1, "drop tombstone: a returning ghost is reported once");
            check(!c.hasLog("items.ground_take"), "drop tombstone: retiring the ghost is not a pickup");
        }

        // A replacement actor: retired once it has been in view long enough to rule out a fresh local drop.
        {
            DropWorld c;
            retiredDrop(c);
            const int ri = addContainer(c, "SM_Medkit", 60.0, 80.0);
            c.step(3.0);
            check(!c.acts[ri].hid, "drop tombstone: a replacement is not retired on first sight");
            c.step(4.0);
            c.step(5.0);
            check(c.acts[ri].hid && c.acts[ri].pos.z <= -49000.0 && rehides(c) == 1,
                  "drop tombstone: a replacement with the same mesh within the radius is retired");
            check(c.hasLog("actor=" + c.acts[ri].name + " dist_cm=100 same=0"),
                  "drop tombstone: the replacement is logged with its distance");
        }

        // Looking at the ghost retires it between two timer scans.
        {
            DropWorld c;
            retiredDrop(c);
            const int ri = addContainer(c, "SM_Medkit", 60.0, 0.0);
            c.step(3.0);
            c.step(4.0);
            c.ia = ri;
            c.step(4.6);
            check(c.acts[ri].hid && rehides(c) == 1,
                  "drop tombstone: the container the player is looking at is retired before it can be picked up");
        }

        // Another item, a far container and a ground container that is a registered drop stay.
        {
            DropWorld c;
            retiredDrop(c);
            const int other = addContainer(c, "SM_Bandage", 40.0, 0.0);
            const int far = addContainer(c, "SM_Medkit", 400.0, 0.0);
            c.step(3.0);
            c.step(5.0);
            c.step(7.0);
            check(!c.acts[other].hid && c.acts[other].pos.z == rest.z,
                  "drop tombstone: a container with another mesh is left alone");
            check(!c.acts[far].hid && c.acts[far].pos.z == rest.z,
                  "drop tombstone: a container outside the radius is left alone");
            check(rehides(c) == 0, "drop tombstone: nothing is reported when nothing matches");
        }

        // A copy that keeps coming back after its tombstone retired one is something the engine recreates: the
        // tombstone stops after one replacement and says so once.
        {
            DropWorld c;
            retiredDrop(c);
            const int first = addContainer(c, "SM_Medkit", 60.0, 0.0);
            for (double t : {3.0, 4.0, 5.0})
                c.step(t);
            check(c.acts[first].hid && rehides(c) == 1, "drop tombstone loop: the first replacement is retired");
            const int again = addContainer(c, "SM_Medkit", 61.0, 0.0);
            const int third = addContainer(c, "SM_Medkit", 62.0, 0.0);
            for (double t : {6.0, 7.0, 8.0, 9.0, 10.0, 11.0, 12.0, 13.0})
                c.step(t);
            check(c.acts[again].hid && c.acts[again].pos.z <= -49000.0 && !c.coll[c.objOf(again)] &&
                      !c.inter[c.objOf(again)],
                  "drop tombstone loop: a replacement over the budget is hidden, collision off and parked, not left "
                  "live");
            check(c.acts[third].hid && c.acts[third].pos.z <= -49000.0,
                  "drop tombstone loop: every later replacement is parked too");
            check(c.destroyed.count(c.objOf(first)) == 1 && c.destroyed.count(c.objOf(again)) == 0 &&
                      c.destroyed.count(c.objOf(third)) == 0,
                  "drop tombstone loop: only the first replacement is destroyed, the rest are not");
            int warns = 0;
            for (const auto &l : c.logs)
                if (l.find("drop.tombstone_loop") != std::string::npos)
                    ++warns;
            check(warns == 1, "drop tombstone loop: the loop is reported once");
        }

        // The retired actor itself coming back stays covered after a replacement used the budget.
        {
            DropWorld c;
            const int ci = retiredDrop(c);
            const int ri = addContainer(c, "SM_Medkit", 60.0, 0.0);
            for (double t : {3.0, 4.0, 5.0})
                c.step(t);
            check(c.acts[ri].hid, "drop tombstone loop: the replacement is retired");
            const Obj o = c.objOf(ci);
            c.acts[ci].hid = false;
            c.acts[ci].pos = {rest.x - 83.0, rest.y + 43.0, rest.z};
            c.coll[o] = true;
            c.step(6.0);
            check(c.acts[ci].hid && c.acts[ci].pos.z <= -49000.0,
                  "drop tombstone loop: the retired actor that comes back is still retired");
        }

        // An entry that left the registry without the other player taking it leaves no tombstone.
        {
            DropWorld c;
            retiredDrop(c, {}, "V;ep1;2");
            const int ri = addContainer(c, "SM_Medkit", 60.0, 0.0);
            for (double t : {3.0, 4.0, 5.0, 6.0})
                c.step(t);
            check(!c.acts[ri].hid && c.acts[ri].pos.z == rest.z && rehides(c) == 0,
                  "drop tombstone: no tombstone when the registry lost the entry without a take");
        }

        // A container ground sync keeps for a ground item is never a ghost.
        {
            DropWorld c;
            retiredDrop(c);
            const int ri = addContainer(c, "SM_Medkit", 60.0, 0.0);
            s2m_items::detail::S().ground.usedLocal.insert(s2m_items::detail::gLocal(c.objOf(ri)));
            for (double t : {3.0, 4.0, 5.0, 6.0})
                c.step(t);
            check(!c.acts[ri].hid && c.acts[ri].pos.z == rest.z && rehides(c) == 0,
                  "drop tombstone: a container ground sync keeps is left alone");
            s2m_items::detail::S().ground.usedLocal.clear();
        }

        // Once the tombstone expired nothing is touched.
        {
            DropWorld c;
            const int ci = retiredDrop(c);
            const int ri = addContainer(c, "SM_Medkit", 60.0, 0.0);
            c.step(3.0);
            c.step(5.0);
            check(c.acts[ri].hid, "drop tombstone: a replacement is retired while the tombstone lives");
            const Obj o = c.objOf(ci);
            const int late = addContainer(c, "SM_Medkit", 60.0, -50.0);
            c.acts[ci].hid = false;
            c.acts[ci].pos = rest;
            c.coll[o] = true;
            for (double t : {123.0, 125.0, 127.0, 129.0})
                c.step(t);
            check(!c.acts[late].hid && c.acts[late].pos.z == rest.z && !c.acts[ci].hid && c.acts[ci].pos.z == rest.z &&
                      c.coll[o] && rehides(c) == 1,
                  "drop tombstone: an expired tombstone retires nothing");
        }

        // World loot with the same mesh that already lay nearby when the drop was retired is never a ghost; a
        // container that shows up afterwards is.
        {
            DropWorld c;
            int loot = -1;
            retiredDrop(c, [&](DropWorld &w) { loot = addContainer(w, "SM_Medkit", -70.0, 30.0); });
            const int late = addContainer(c, "SM_Medkit", 60.0, 80.0);
            for (double t : {3.0, 4.0, 5.0, 7.0})
                c.step(t);
            check(c.acts[late].hid && rehides(c) == 1,
                  "drop tombstone: a same-mesh container that appears after the retire is retired");
            check(!c.acts[loot].hid && c.acts[loot].pos.z == rest.z,
                  "drop tombstone: a same-mesh container that was already lying nearby is left alone");
        }

        // Tombstones are bounded and expire.
        {
            namespace tb = s2m_items::droptomb;
            tb::Set s;
            for (int i = 0; i < 40; ++i)
            {
                tb::Tomb t;
                t.sid = "s" + std::to_string(i);
                tb::add(s, t, 10.0 + i);
            }
            check(s.t.size() == tb::kMax && s.t.front().sid == "s24" && s.t.back().sid == "s39",
                  "drop tombstone: the newest tombstones are kept up to the cap");
            tb::expire(s, 49.0 + tb::kTtlSec - 0.5);
            check(s.t.size() == 1 && s.t.back().sid == "s39", "drop tombstone: expiry drops only the old ones");
            tb::expire(s, 49.0 + tb::kTtlSec + 1.0);
            check(s.t.empty(), "drop tombstone: every tombstone expires");
        }
    }

    struct ArtWorld : public GroundWorld
    {
        std::map<Obj, bool> coll, inter, phys, artVis, shoot;
        std::vector<std::string> logs, urgents;
        std::string dropTsv;
        std::map<std::string, std::string> artBp;
        bool detOn = false;
        std::string detSid;
        std::map<int, std::string> remoteDet;
        std::map<int, V3> vpos3;
        int spawnCalls = 0;
        std::map<Obj, int> setLocCalls;

        void stepFrame(double time)
        {
            t = time;
            bind(this);
            frameTick();
        }
        void log(const std::string &line) override
        {
            logs.push_back(line);
            GroundWorld::log(line);
        }
        bool hasLog(const std::string &sub) const
        {
            for (const auto &l : logs)
                if (l.find(sub) != std::string::npos)
                    return true;
            return false;
        }
        void ioUrgent(const char *why) override
        {
            urgents.push_back(why ? why : "");
        }
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_drop.tsv" && !dropTsv.empty())
            {
                out = dropTsv;
                return true;
            }
            if (n == "s2u_detector.tsv")
            {
                out = "sid\tdetector_type\twork_radius\tshow_radius\tmin_detect_radius\n"
                      "Gilka\tGilka\t10000\t250\t100\n";
                return true;
            }
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\ni1\ts\tEArtifactChocolate\ni2\ts\tAArtifactWeirdBall\n";
                return true;
            }
            return GroundWorld::dataText(n, out);
        }
        bool setCollision(Obj o, bool on) override
        {
            coll[o] = on;
            return true;
        }
        int setInteraction(Obj o, bool on) override
        {
            inter[o] = on;
            return GroundWorld::setInteraction(o, on);
        }
        bool setArtifactPhysics(Obj o, bool on) override
        {
            phys[o] = on;
            return true;
        }
        bool setArtShootable(Obj o) override
        {
            shoot[o] = true;
            return true;
        }
        bool setArtVisible(Obj o, bool on) override
        {
            artVis[o] = on;
            return true;
        }
        bool artDetectorRequired(Obj, bool &out) override
        {
            out = true;
            return false;
        }
        bool detectorInHands(Obj, std::string &outSid) override
        {
            outSid = detOn ? detSid : "";
            return detOn;
        }
        bool remoteDetector(int view, std::string &outSid) override
        {
            auto it = remoteDet.find(view);
            if (it != remoteDet.end() && !it->second.empty())
            {
                outSid = it->second;
                return true;
            }
            outSid.clear();
            return false;
        }
        bool remoteV3(int v, double &x, double &y, double &z, double &recv) override
        {
            auto f = vpos3.find(v);
            if (f != vpos3.end() && !vdown[v])
            {
                x = f->second.x;
                y = f->second.y;
                z = f->second.z;
                recv = t;
                return true;
            }
            return GroundWorld::remoteV3(v, x, y, z, recv);
        }
        bool setLoc(Obj o, const V3 &v) override
        {
            ++setLocCalls[o];
            return GroundWorld::setLoc(o, v);
        }
        std::vector<Obj> all(const char *cls) override
        {
            if (std::string(cls) == "Artifact")
            {
                std::vector<Obj> r;
                for (size_t i = 1; i < acts.size(); ++i)
                    if (acts[i].live &&
                        (acts[i].cls == "Artifact" ||
                         (acts[i].cls.rfind("BP_", 0) == 0 && acts[i].cls.find("Artifact") != std::string::npos)))
                        r.push_back(objOf((int)i));
                return r;
            }
            return GroundWorld::all(cls);
        }
        bool spawnItem(const std::string &sid, double x, double y, double z) override
        {
            ++spawnCalls;
            auto it = artBp.find(sid);
            if (it != artBp.end())
            {
                Act a;
                a.name = it->second + "_s" + std::to_string(acts.size());
                a.cls = it->second;
                a.mesh = "SM_EArtifactChocolate";
                a.pos = {x, y, z};
                a.inv[sid] = 1;
                acts.push_back(a);
                int idx = (int)acts.size() - 1;
                byName[a.name] = idx;
                Obj o = objOf(idx);
                coll[o] = true;
                inter[o] = true;
                artVis[o] = true;
                return true;
            }
            return GroundWorld::spawnItem(sid, x, y, z);
        }
        std::vector<Obj> comps(Obj o, const char *path) override
        {
            Act *a = act(o);
            if (a &&
                (a->cls == "Artifact" || (a->cls.rfind("BP_", 0) == 0 && a->cls.find("Artifact") != std::string::npos)))
                return {o};
            return GroundWorld::comps(o, path);
        }
        bool compActive(Obj, bool &out) override
        {
            out = true;
            return true;
        }
        bool compQuiet(Obj, bool) override
        {
            return true;
        }
        bool compWake(Obj, bool) override
        {
            return true;
        }
        int spawnArt(double x, double y, double z, const std::string &clsName,
                     const std::string &mesh = "SM_EArtifactChocolate")
        {
            Act a;
            a.name = clsName + "_" + std::to_string(acts.size());
            a.cls = clsName;
            a.mesh = mesh;
            a.pos = {x, y, z};
            acts.push_back(a);
            int idx = (int)acts.size() - 1;
            byName[a.name] = idx;
            Obj o = objOf(idx);
            coll[o] = true;
            inter[o] = true;
            artVis[o] = true;
            return idx;
        }
        int artIdx(const std::string &clsName, int from = 0) const
        {
            for (size_t i = (size_t)from; i < acts.size(); ++i)
                if (acts[i].cls == clsName)
                    return (int)i;
            return -1;
        }
        int artCount(const std::string &clsName) const
        {
            int n = 0;
            for (const auto &a : acts)
                if (a.cls == clsName)
                    ++n;
            return n;
        }
    };

    // Client pickup of a mirror latches the claim immediately and a later host flee snapshot for
    // the same hostKey cannot spawn a second, takeable mirror.
    {
        ArtWorld c;
        c.isHost = false;
        c.me = 1;
        c.dropTsv = artDrop;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5100, 300, 100};
        c.parts["AR"] = "1;EArtifactChocolate;5200;300;100";
        c.step(1.0);
        int mir = c.artIdx("BP_EArtifactChocolate_C");
        Obj om = c.objOf(mir);
        check(mir > 0 && c.inter[om], "artifact claim: a host-revealed mirror is takeable");

        // Local pickup consumes the mirror actor.
        c.acts[mir].live = false;
        c.step(1.2);
        check(outU().find(",AA,1,EArtifactChocolate,1") != std::string::npos,
              "artifact claim: the mirror pickup claims its hostKey on #U");
        bool urgent = false;
        for (const auto &u : c.urgents)
            if (u == "item_claim")
                urgent = true;
        check(urgent, "artifact claim: the claim wakes the wire immediately");

        // Late host flee snapshot still lists the same hostKey at a new position.
        c.parts["AR"] = "1;EArtifactChocolate;5400;300;100;0";
        c.step(2.6);
        c.step(4.0);
        check(c.artCount("BP_EArtifactChocolate_C") == 1,
              "artifact claim: a claimed hostKey never rebinds a second mirror");
        check(c.spawnCalls == 1, "artifact claim: exactly one mirror actor was ever spawned");

        // Only an explicit Host deny releases the claim; the artifact may then be rebound.
        c.acts[0].inv["EArtifactChocolate"] = 1;
        c.parts["AL"] = "1;1;t1;1;EArtifactChocolate";
        c.step(5.0);
        check(c.acts[0].inv.count("EArtifactChocolate") == 0 && c.artCount("BP_EArtifactChocolate_C") == 2,
              "artifact claim: a targeted #AL deny removes the copy and releases the hostKey");
    }

    // The inventory-delta path claims even while the mirror actor is still alive.
    {
        ArtWorld c;
        c.isHost = false;
        c.me = 1;
        c.dropTsv = artDrop;
        c.artBp["EArtifactChocolate"] = "BP_EArtifactChocolate_C";
        c.fl["artsync"] = FlagV{true, 3, ""};
        c.fl["artmute"] = FlagV{true, 1, ""};
        c.fl["itake"] = FlagV{true, 1, ""};
        c.acts[0].pos = {5100, 300, 100};
        c.parts["AR"] = "1;EArtifactChocolate;5200;300;100";
        c.step(1.0);
        check(c.artCount("BP_EArtifactChocolate_C") == 1, "artifact claim: mirror bound before the pickup");
        c.acts[0].inv["EArtifactChocolate"] = 1;
        c.step(1.2);
        check(outU().find(",AA,1,EArtifactChocolate,1") != std::string::npos,
              "artifact claim: an inventory delta claims the mirror while its actor still lives");
    }

    // Host: a claim retires the artifact at once, so no flee hop and no Host pickup can follow.
    {
        ArtWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 1;
        h.dropTsv = artDrop;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.fl["itake"] = FlagV{true, 1, ""};
        h.acts[0].pos = {5000, 300, 100};
        int a = h.spawnArt(5050, 300, 100, "BP_EArtifactChocolate_C");
        Obj oa = h.objOf(a);
        h.step(1.0);
        check(outArtAR() == "#AR:1;EArtifactChocolate;5050;300;100",
              "artifact claim: host registers the artifact under hostKey 1");
        h.parts["U"] = "1,AA,1,EArtifactChocolate,1";
        h.step(1.2);
        check(h.acts[a].hid && !h.coll[oa] && outArtAR() == "#AR:-",
              "artifact claim: an incoming claim retires the host artifact immediately");
        check(h.acts[0].inv.count("EArtifactChocolate") == 0,
              "artifact claim: the host keeps no copy of a claimed artifact");
    }

    // Host: never flee an artifact any peer is about to pick up.
    {
        ArtWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 1;
        h.dropTsv = artDrop;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.acts[0].pos = {4000, 300, 100};
        int a = h.spawnArt(5050, 300, 100, "BP_EArtifactChocolate_C");
        h.acts[a].hid = true;
        h.remoteDet[0] = "Gilka";
        h.vpos3[0] = {5150, 300, 100}; // 100 cm: inside pickup range
        h.step(1.0);
        h.step(2.6);
        check(!h.hasLog("items.art_flee") && std::fabs(h.acts[a].pos.x - 5050.0) < 1e-3,
              "artifact flee: no hop while a peer is inside pickup range");
        check(h.hasLog("items.art_auth_reveal") && outArtAR().find(";0") == std::string::npos,
              "artifact flee: the close artifact is revealed so it can be taken");
    }

    // Host: outside pickup range the chase itself must keep working.
    {
        ArtWorld h;
        h.isHost = true;
        h.mcOn = true;
        h.nviews = 1;
        h.dropTsv = artDrop;
        h.fl["artsync"] = FlagV{true, 3, ""};
        h.fl["artmute"] = FlagV{true, 1, ""};
        h.acts[0].pos = {4000, 300, 100};
        int a = h.spawnArt(5050, 300, 100, "BP_EArtifactChocolate_C");
        h.acts[a].hid = true;
        h.remoteDet[0] = "Gilka";
        h.vpos3[0] = {5290, 300, 100}; // 240 cm: detected, but outside pickup range
        h.step(1.0);
        h.step(2.6);
        check(h.hasLog("items.art_flee"), "artifact flee: a detected artifact beyond pickup range still flees");
    }

    std::printf("loot/drop/artifact fixes: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

int worldStashThrowAndInvWidgets()
{
    int fails = 0;
    auto check = [&](bool ok, const char *what) {
        if (!ok)
        {
            std::printf("FAIL world-stash/inv-widgets: %s\n", what);
            ++fails;
        }
    };

    struct ThrowWorld : Fake
    {
        std::vector<std::string> logs;
        std::vector<Obj> widgets;
        std::map<Obj, bool> widgetVis;
        std::vector<Obj> refreshed;
        int closeCount = 0;
        bool suppressRestore = false;
        uint64_t epochVal = 1;
        bool containerNatFail = false;

        ThrowWorld()
        {
            res["loot_sids.tsv"] = "k1\tt\tv\n"
                                   "i1\ts\tMedkit\n"
                                   "i2\ts\tBandage\n"
                                   "i3\ts\tA012A\n"
                                   "i4\ts\tGunAK74_ST\n";
            fl["locks"] = FlagV{true, 1, ""};
            fl["taken"] = FlagV{true, 1, ""};
            fl["loot"] = FlagV{true, 1, ""};
            fl["ptake"] = FlagV{true, 1, ""};
            fl["lootshare"] = FlagV{true, 1, ""};
            fl["lscont"] = FlagV{true, 1, ""};
            fl["contall"] = FlagV{true, 1, ""};
            fl["ground"] = FlagV{true, 0, ""};
            fl["cdeposit"] = FlagV{true, 0, ""};
            fl["lockfirst"] = FlagV{true, 1, ""};
            fl["lsctake"] = FlagV{true, 0.3, ""};
            acts[0].pos = {5000, 100, 0};
        }
        void log(const std::string &line) override
        {
            logs.push_back(line);
        }
        bool readText(const std::string &, std::string &) override
        {
            return false;
        }
        bool appendText(const std::string &, const std::string &) override
        {
            return true;
        }
        bool writeText(const std::string &, const std::string &) override
        {
            return true;
        }
        bool restoreSuppress() override
        {
            return suppressRestore;
        }
        uint64_t localEpoch() override
        {
            return epochVal;
        }
        bool valid(Obj o) override
        {
            for (Obj w : widgets)
                if (w == o)
                    return true;
            return Fake::valid(o);
        }
        Obj first(const char *cls) override
        {
            if (std::string(cls) == "InventoryNew" && !widgets.empty())
                return widgets.front();
            return Fake::first(cls);
        }
        std::vector<Obj> invWidgets() override
        {
            if (!widgets.empty())
                return widgets;
            return Fake::invWidgets();
        }
        bool visible(Obj o, bool &out) override
        {
            auto it = widgetVis.find(o);
            if (it != widgetVis.end())
            {
                out = it->second;
                return true;
            }
            return Fake::visible(o, out);
        }
        bool natRefresh(Obj o) override
        {
            refreshed.push_back(o);
            return true;
        }
        bool closeLoot(Obj) override
        {
            ++closeCount;
            return true;
        }
        bool natItems(Obj o, int where, bool all, Counts &out) override
        {
            if (where == 1 && containerNatFail)
            {
                out.clear();
                return false;
            }
            return Fake::natItems(o, where, all, out);
        }
        int addBox(const std::string &clsName, const std::string &nm, double x, double y, double z)
        {
            Act a;
            a.cls = clsName;
            a.name = nm;
            a.pos = {x, y, z};
            a.cont = true;
            a.cc = true;
            int idx = (int)acts.size();
            acts.push_back(a);
            order.push_back(idx);
            byName[nm] = idx;
            return idx;
        }
        void step(double dt)
        {
            t += dt;
            tick100();
        }
        std::vector<std::string> ctakeKeys() const
        {
            std::vector<std::string> r;
            for (const auto &k : S().tk.list)
                if (k.rfind("ctake@", 0) == 0)
                    r.push_back(k);
            return r;
        }
    };

    // 1. Multi-InventoryNew: refreshUI refreshes all valid widgets and reports visible widget 1.
    {
        ThrowWorld w;
        bind(&w);
        reset();
        constexpr Obj W0 = 30, W1 = 31;
        w.widgets = {W0, W1};
        w.widgetVis[W0] = false;
        w.widgetVis[W1] = true;
        std::string res = refreshUI();
        check(res == "InventoryNew ok vis=1", "refreshUI reports vis=1 when second InventoryNew widget is visible");
        bool hasW0 = std::find(w.refreshed.begin(), w.refreshed.end(), W0) != w.refreshed.end();
        bool hasW1 = std::find(w.refreshed.begin(), w.refreshed.end(), W1) != w.refreshed.end();
        check(hasW0 && hasW1, "refreshUI refreshes every valid InventoryNew widget");
    }

    // 2. Multi-InventoryNew: host body_given close detects visible second InventoryNew widget.
    {
        ThrowWorld w;
        bind(&w);
        reset();
        constexpr Obj W0 = 30, W1 = 31;
        w.widgets = {W0, W1};
        w.widgetVis[W0] = false;
        w.widgetVis[W1] = true;
        Act body;
        body.cls = "BP_AI_Human_C";
        body.name = "BP_AI_Human_C_77";
        body.alive = false;
        body.pos = {5050, 100, 0};
        int bi = (int)w.acts.size();
        w.acts.push_back(body);
        w.order.push_back(bi);
        w.ia = bi;
        S().loot.given.insert("BP_AI_Human_C_77");
        w.step(0.2);
        check(w.closeCount == 1, "host body_given closes loot when second InventoryNew widget is visible");
    }

    // 3. Normal backpack + worn-slot container loot emits 1 ctake@ (zero 2x double-count).
    {
        ThrowWorld w;
        bind(&w);
        reset();
        int bx = w.addBox("BP_Box_C", "BP_Box_C_1", 5200, 300, 10);
        w.acts[(size_t)bx].inv["Medkit"] = 2;
        w.acts[(size_t)bx].inv["GunAK74_ST"] = 1;
        w.step(0.2);
        w.ia = bx;
        w.vis = true;
        w.step(0.1);
        w.step(0.5); // lsCread anchors at +0.3 s
        // Take 1 Medkit into backpack and 1 GunAK74_ST directly into worn slot.
        w.acts[(size_t)bx].inv["Medkit"] = 1;
        w.acts[(size_t)bx].inv.erase("GunAK74_ST");
        w.acts[0].inv["Medkit"] = 1;
        w.wornSids = "1=GunAK74_ST";
        w.step(0.2);
        w.vis = false;
        w.ia = -1;
        w.step(0.2);
        auto ks = w.ctakeKeys();
        check(ks.size() == 1, "normal backpack+worn container loot emits exactly one ctake@ key");
        check(ks.size() == 1 && ks[0].find("Medkitx1") != std::string::npos &&
                  ks[0].find("GunAK74_STx1") != std::string::npos,
              "normal backpack+worn ctake@ carries both taken items without duplicate throw record");
    }

    // 4. Direct world-stash throw (cdeposit=0) emits monotonic pid:seq ctake@.
    {
        ThrowWorld w;
        w.me = 0;
        bind(&w);
        reset();
        int bx = w.addBox("BP_Box_C", "BP_Box_C_2", 5300, 300, 10);
        w.acts[(size_t)bx].inv["Medkit"] = 2;
        w.acts[(size_t)bx].inv["Bandage"] = 1;
        w.step(0.2);
        w.ia = bx;
        w.vis = true;
        w.step(0.1);
        w.step(0.5); // lsCread anchors
        // Throw 1 Medkit directly onto ground: container loses it, pawn does not gain it.
        w.acts[(size_t)bx].inv["Medkit"] = 1;
        w.step(0.2);
        w.vis = false;
        w.ia = -1;
        w.step(0.2);
        auto ks = w.ctakeKeys();
        check(ks.size() == 1, "direct world-stash throw emits one ctake@ key");
        check(ks.size() == 1 && ks[0].find(";t0:1;Medkitx1") != std::string::npos,
              "world-stash throw key uses monotonic pid:seq and thrown item count");
    }

    // 5. Client mixed take + direct throw + deposit (cdeposit=1): both ctake@ keys survive on #T:, deposit ignored.
    {
        ThrowWorld w;
        w.isHost = false;
        w.me = 2;
        w.fl["cdeposit"] = FlagV{true, 1, ""};
        bind(&w);
        reset();
        int bx = w.addBox("BP_Box_C", "BP_Box_C_3", 5400, 300, 10);
        w.acts[(size_t)bx].inv["Medkit"] = 2;
        w.acts[(size_t)bx].inv["Bandage"] = 1;
        w.acts[0].inv["A012A"] = 10;
        w.step(0.2);
        w.ia = bx;
        w.vis = true;
        w.step(0.1);
        w.step(0.5); // lsCread anchors + lsMark sets K.cfirst
        // Take Bandage x1 into backpack, throw Medkit x1 onto ground, deposit A012A x10 into container.
        w.acts[(size_t)bx].inv.erase("Bandage");
        w.acts[0].inv["Bandage"] = 1;
        w.acts[(size_t)bx].inv["Medkit"] = 1;
        w.acts[0].inv.erase("A012A");
        w.acts[(size_t)bx].inv["A012A"] = 10;
        w.step(0.2);
        w.vis = false;
        w.ia = -1;
        w.step(0.2);
        auto ks = w.ctakeKeys();
        std::string wire = outLoot();
        check(ks.size() == 2, "mixed take+throw+deposit emits one take ctake@ and one throw ctake@");
        check(wire.find("Bandagex1") != std::string::npos && wire.find(";t2:1;Medkitx1") != std::string::npos &&
                  wire.find("cput@") != std::string::npos,
              "client #T: carries take, throw, and deposit keys without clobbering");
        check(ks.size() == 2 && ks[1].find("A012A") == std::string::npos,
              "world-stash throw diff ignores deposited items");
    }

    // 6. Modded non-vanilla SID throw (istate=1, syncableSid=true, isSid=false) is synced.
    {
        ThrowWorld w;
        w.fl["istate"] = FlagV{true, 1, ""};
        bind(&w);
        reset();
        int bx = w.addBox("BP_Box_C", "BP_Box_C_4", 5500, 300, 10);
        w.acts[(size_t)bx].inv["ModCustomMedkit"] = 2;
        w.step(0.2);
        w.ia = bx;
        w.vis = true;
        w.step(0.1);
        w.step(0.5);
        w.acts[(size_t)bx].inv["ModCustomMedkit"] = 1;
        w.step(0.2);
        w.vis = false;
        w.ia = -1;
        w.step(0.2);
        auto ks = w.ctakeKeys();
        check(ks.size() == 1 && ks[0].find("ModCustomMedkitx1") != std::string::npos,
              "world-stash throw syncs non-vanilla modded SIDs via syncableSid");
    }

    // 7. restoreSuppress() blocks throw diff emission while vault restore is active.
    {
        ThrowWorld w;
        bind(&w);
        reset();
        int bx = w.addBox("BP_Box_C", "BP_Box_C_5", 5600, 300, 10);
        w.acts[(size_t)bx].inv["Medkit"] = 2;
        w.step(0.2);
        w.ia = bx;
        w.vis = true;
        w.step(0.1);
        w.step(0.5);
        w.acts[(size_t)bx].inv["Medkit"] = 1;
        w.step(0.2);
        w.suppressRestore = true;
        w.vis = false;
        w.ia = -1;
        w.step(0.2);
        check(w.ctakeKeys().empty(), "restoreSuppress suppresses world-stash throw diff");
    }

    // 8. PlayerStash is excluded even with sharedstash=0 (Vault owns PlayerStash).
    {
        ThrowWorld w;
        w.fl["sharedstash"] = FlagV{true, 0, ""};
        bind(&w);
        reset();
        int ps = w.addBox("BP_PlayerStash_C", "BP_PlayerStash_C_1", 5700, 300, 10);
        w.acts[(size_t)ps].inv["Medkit"] = 2;
        w.step(0.2);
        w.ia = ps;
        w.vis = true;
        w.step(0.5);
        w.acts[(size_t)ps].inv["Medkit"] = 1;
        w.step(0.2);
        w.vis = false;
        w.ia = -1;
        w.step(0.2);
        check(w.ctakeKeys().empty(), "PlayerStash drop never emits world-stash throw ctake@");
    }

    // 9. Live remote ctake@ via depSample while open does not trigger a phantom throw on close.
    {
        ThrowWorld w;
        w.fl["cdeposit"] = FlagV{true, 1, ""};
        bind(&w);
        reset();
        int bx = w.addBox("BP_Box_C", "BP_Box_C_6", 5800, 300, 10);
        w.acts[(size_t)bx].inv["Medkit"] = 2;
        w.step(0.2);
        w.ia = bx;
        w.vis = true;
        w.step(0.1);
        w.step(0.5);
        std::string sid = *S().lock.psid;
        std::string remoteKey = "ctake@" + sid + ";c9001;Medkitx1";
        S().tk.set.insert(remoteKey);
        S().tk.list.push_back(remoteKey);
        w.step(0.2); // depSample removes 1 Medkit from widget
        w.vis = false;
        w.ia = -1;
        w.step(0.2);
        auto ks = w.ctakeKeys();
        check(ks.size() == 1 && ks[0] == remoteKey, "remote live ctake@ applied in depSample emits no phantom throw");
    }

    // 10. Pre-lsCread sample + lsEqWin removal + immediate unreadable close emits no phantom throw.
    {
        ThrowWorld w;
        bind(&w);
        reset();
        int bx = w.addBox("BP_Box_C", "BP_Box_C_7", 5900, 300, 10);
        w.acts[(size_t)bx].inv["Medkit"] = 2;
        w.step(0.2);
        w.ia = bx;
        w.vis = true;
        w.step(0.1); // open + pre-lsCread sample while lsCread waits for 0.3 s
        std::string sid = *S().lock.psid;
        std::string canonKey = "lsc@" + sid + ";Medkitx2";
        std::string remoteKey = "ctake@" + sid + ";c9002;Medkitx1";
        S().tk.set.insert(canonKey);
        S().tk.list.push_back(canonKey);
        S().tk.set.insert(remoteKey);
        S().tk.list.push_back(remoteKey);
        w.step(0.3); // lsCread equalizes Medkit 2 -> 1
        w.containerNatFail = true;
        w.vis = false;
        w.ia = -1;
        w.step(0.2);
        auto ks = w.ctakeKeys();
        check(ks.size() == 1 && ks[0] == remoteKey,
              "lsCread equalization updates hold last so unreadable immediate close emits no phantom throw");
    }

    // 11. hold LRU cap stays at 64 entries and lsWorldReset clears hold and tookBySid.
    {
        ThrowWorld w;
        bind(&w);
        reset();
        w.step(0.2);
        std::string firstSid;
        std::string lastSid;
        for (int i = 0; i < 70; ++i)
        {
            int bx = w.addBox("BP_Box_C", "BP_Box_C_lru_" + std::to_string(i), 6000.0 + i * 200.0, 300.0, 10.0);
            w.acts[(size_t)bx].inv["Medkit"] = 1;
            w.ia = bx;
            w.vis = true;
            w.step(0.5);
            if (i == 0 && S().lock.psid)
                firstSid = *S().lock.psid;
            if (i == 69 && S().lock.psid)
                lastSid = *S().lock.psid;
            w.vis = false;
            w.ia = -1;
            w.step(0.2);
        }
        check(S().ls.hold.size() == 64, "ls hold cache enforces 64-entry LRU cap");
        check(!firstSid.empty() && S().ls.hold.count(firstSid) == 0 && !lastSid.empty() &&
                  S().ls.hold.count(lastSid) == 1,
              "ls hold LRU evicts oldest container and retains newest");
        S().ls.tookBySid[lastSid]["Medkit"] = 1;
        w.epochVal = 2;
        w.step(1.2); // lsTick triggers lsWorldReset on localEpoch change
        check(S().ls.hold.empty() && S().ls.tookBySid.empty(), "lsWorldReset clears hold and tookBySid");
    }

    std::printf("world-stash throw & inv widgets: %s\n", fails ? "FAIL" : "ok");
    return fails;
}

static int dropDeltasFixes()
{
    int before = fails;

    struct DeltaWorld : public GroundWorld
    {
        std::vector<std::string> hideOps;
        std::map<Obj, std::map<std::string, std::string>> propMeshes;
        int spawnCalls = 0;

        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "s2u_drop.tsv")
            {
                out = "sid\tmesh\nMedkit\tSM_medkit\nBread\tSM_bread\n";
                return true;
            }
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\ni1\ts\tMedkit\ni2\ts\tBread\n";
                return true;
            }
            return false;
        }
        bool setPhysSim(Obj o, bool on) override
        {
            hideOps.push_back(std::string("phys:") + (on ? "1" : "0"));
            return GroundWorld::setPhysSim(o, on);
        }
        bool setHidden(Obj o, bool on) override
        {
            hideOps.push_back(std::string("hide:") + (on ? "1" : "0"));
            return GroundWorld::setHidden(o, on);
        }
        std::optional<std::string> meshName(Obj o, const char *prop) override
        {
            auto it = propMeshes.find(o);
            if (it != propMeshes.end())
            {
                auto pit = it->second.find(prop ? prop : "");
                if (pit != it->second.end())
                    return pit->second;
                return std::nullopt;
            }
            return GroundWorld::meshName(o, prop);
        }
        bool spawnItem(const std::string &sid, double x, double y, double z) override
        {
            ++spawnCalls;
            return GroundWorld::spawnItem(sid, x, y, z);
        }
    };

    // 1. gndstill=1 calls setPhysSim(o, false) BEFORE setHidden(o, true) in gHide.
    {
        DeltaWorld w;
        w.fl["gndstill"] = FlagV{true, 1, ""};
        int a = w.item(5200, "SM_medkit", "BP_ItemContainer_C");
        w.parts["G"] = "1;5200,300,10;BP_ItemContainer_C;SM_medkit";
        w.step(1.0);
        check(w.acts[(size_t)a].hid, "gndstill: remote ground item hidden");
        check(w.hideOps.size() >= 2 && w.hideOps[0] == "phys:0" && w.hideOps[1] == "hide:1",
              "gndstill: setPhysSim(false) runs before setHidden(true)");
    }

    // 2. meshOf falls back MeshComponent -> StaticMesh -> SkeletalMesh.
    {
        DeltaWorld w;
        int a = w.item(5200, "", "BP_StaticItemContainer_C");
        Obj oa = w.objOf(a);
        w.propMeshes[oa]["SkeletalMesh"] = "SkeletalMesh /Game/Items/SK_CustomRifle.SK_CustomRifle";
        check(s2m_items::detail::meshOf(oa) == "SkeletalMesh /Game/Items/SK_CustomRifle.SK_CustomRifle",
              "meshOf falls back to SkeletalMesh when MeshComponent and StaticMesh are absent");
    }

    // 3. idropclaimwait=1: host defers D.ents erase until backpack rises; false-vanish timeout respawns without
    // take_back;
    //    remote client claim via dropClaimsIn wins cleanly while host claim is pending.
    {
        DeltaWorld w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropclaimwait"] = FlagV{true, 1, ""};
        w.fl["idropclaimwait_s"] = FlagV{true, 2.0, ""};
        w.acts[0].pos = {5000, 300, 10};
        w.acts[0].inv["Medkit"] = 2;
        w.vis = true;
        w.step(1.0);
        // Host drops 1 Medkit -> container appears on ground, settles (idropsettle=1.0s), registered in D.ents.
        w.acts[0].inv["Medkit"] = 1;
        int g = w.item(5020, "SM_medkit", "BP_StaticItemContainer_C");
        w.acts[(size_t)g].inv["Medkit"] = 1;
        w.step(1.6);
        w.step(2.7);
        w.step(2.9);
        check(S().drop.ents.size() == 1, "idropclaimwait: host drop registered in D.ents");
        // False vanish (container disappears without backpack count rising): D.ents stays intact during wait,
        // and after 2.0s timeout claim clears so dropSync respawns it.
        w.acts[(size_t)g].live = false;
        w.step(3.1);
        check(S().drop.ents.size() == 1, "idropclaimwait: D.ents preserved while host claim pending");
        w.step(5.3);
        w.step(5.6);
        check(S().drop.ents.size() == 1 && w.spawnCalls >= 1,
              "idropclaimwait: false vanish timeout clears pending claim and respawns drop");
        // Real pickup of respawned container: container vanishes AND backpack rises 1 -> 2 -> D.ents erased.
        for (size_t i = 1; i < w.acts.size(); ++i)
            w.acts[i].live = false;
        w.acts[0].inv["Medkit"] = 2;
        w.step(6.0);
        w.step(6.3);
        check(S().drop.ents.empty(), "idropclaimwait: confirmed backpack rise erases D.ents entry");
    }

    // 3b. Race with remote client claim via dropClaimsIn (#IDU) while host claim is pending.
    {
        DeltaWorld w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropclaimwait"] = FlagV{true, 1, ""};
        w.fl["idropclaimwait_s"] = FlagV{true, 2.0, ""};
        w.acts[0].pos = {5000, 300, 10};
        w.acts[0].inv["Medkit"] = 2;
        w.vis = true;
        w.step(1.0);
        w.acts[0].inv["Medkit"] = 1;
        int g3 = w.item(5025, "SM_medkit", "BP_StaticItemContainer_C");
        w.acts[(size_t)g3].inv["Medkit"] = 1;
        w.step(1.6);
        w.step(2.7);
        w.step(2.9);
        check(S().drop.ents.size() == 1, "idropclaimwait: second host drop registered for race test");
        std::string raceId = S().drop.ents.empty() ? std::string() : S().drop.ents[0].id;
        w.acts[(size_t)g3].live = false;
        w.step(3.1);
        check(S().drop.ents.size() == 1, "idropclaimwait: race drop stays in D.ents while host claim pending");
        w.parts["IDU"] = "1;" + raceId;
        w.step(3.3);
        w.parts.clear();
        check(S().drop.ents.empty(), "idropclaimwait: remote client claim via dropClaimsIn wins while host waits");
    }

    // 4. idropbf=1: streamed-out/backfill drop waits 3.0s to adopt before spawning; cap 60 evicts oldest left entry.
    {
        DeltaWorld w;
        w.isHost = false;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropbf"] = FlagV{true, 1, ""};
        w.fl["idropbfwait"] = FlagV{true, 3.0, ""};
        w.fl["idropmax"] = FlagV{true, 60, ""};
        w.step(10.0);
        // Backfill entry arrives on first snapshot at t>=5s while local container is not yet streamed in -> waits 3.0s.
        w.parts["IDS"] = "V;epbf;1|E;0.0.1;0;1;Medkit;1;5020;300;10;SM_medkit";
        w.step(10.2);
        w.step(11.5);
        check(w.spawnCalls == 0, "idropbf: backfill drop waits idropbfwait before spawning");
        // Returning container with normalized path mesh arrives at t=12.0 -> adopted with zero spawn.
        int ret = w.item(5020, "", "BP_StaticItemContainer_C");
        w.propMeshes[w.objOf(ret)]["StaticMesh"] = "StaticMesh /Game/Props/SM_medkit.SM_medkit";
        w.acts[(size_t)ret].inv["Medkit"] = 1;
        w.step(12.0);
        w.step(14.0);
        check(w.spawnCalls == 0, "idropbf: normalized StaticMesh asset adopts backfill drop without spawning");

        // Cap-60 oldest-left eviction: fill 60 entries (first 3 marked left), then add 61st -> oldest left evicted.
        S().drop.loc.clear();
        for (int i = 0; i < 60; ++i)
        {
            s2m_items::detail::DLoc dl;
            dl.id = "0.0." + std::to_string(100 + i);
            dl.sid = "Medkit";
            dl.p = {5020.0 + i * 10.0, 300.0, 10.0};
            dl.born = 10.0 + i * 0.01;
            dl.o = (i < 3) ? 0 : (Obj)(1000 + i);
            dl.left = (i < 3);
            dl.leftAt = 10.0 + i * 0.1;
            S().drop.loc.push_back(dl);
        }
        w.parts["IDS"] = "V;epbf;2|E;0.0.999;0;2;Medkit;1;5020;300;10;SM_medkit";
        w.step(15.2);
        bool has999 = false;
        bool has100 = false;
        for (const auto &dl : S().drop.loc)
        {
            if (dl.id == "0.0.999")
                has999 = true;
            if (dl.id == "0.0.100")
                has100 = true;
        }
        check(has999 && !has100, "idropbf: cap-60 evicts oldest streamed-out entry to accept new drop");
    }

    // 5. A client world change latches the registry's ids: their items are likely still in the reloaded
    // level, so they wait to be adopted, while an entry the host added meanwhile spawns at once.
    {
        DeltaWorld w;
        w.isHost = false;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.fl["idropbf"] = FlagV{true, 1, ""};
        w.fl["idropbfwait"] = FlagV{true, 3.0, ""};
        w.step(10.0);
        w.parts["IDS"] = "V;epr;1|E;0.0.1;0;1;Medkit;1;5020;300;10;SM_medkit";
        w.step(10.2);
        w.step(14.0);
        const int firstSpawns = w.spawnCalls;
        check(firstSpawns >= 1, "idropbf: the first snapshot's drop is spawned once its wait is over");
        for (size_t i = 1; i < w.acts.size(); ++i)
            w.acts[i].live = false;
        w.wkGen += 1;
        w.parts["IDS"] =
            "V;epr;2|E;0.0.1;0;1;Medkit;1;5020;300;10;SM_medkit|E;0.0.2;0;2;Medkit;1;5040;300;10;SM_medkit";
        w.step(20.0);
        w.step(20.4);
        check(w.spawnCalls == firstSpawns + 1,
              "idropbf: after a world change only the entry new to the registry spawns at once");
        w.step(22.0);
        check(w.spawnCalls == firstSpawns + 1, "idropbf: an entry carried over a world change waits for adoption");
        w.step(24.0);
        check(w.spawnCalls == firstSpawns + 2, "idropbf: the carried-over entry spawns once the wait has passed");
        w.parts["IDS"] =
            "V;epr;3|E;0.0.1;0;1;Medkit;1;5020;300;10;SM_medkit|E;0.0.2;0;2;Medkit;1;5040;300;10;SM_medkit|E;0.0.3;0;3;"
            "Medkit;1;5060;300;10;SM_medkit";
        w.step(25.0);
        check(w.spawnCalls == firstSpawns + 3, "idropbf: a drop added after the reload is not held back");
    }
    {
        // The host keeps its respawn timing: nothing is latched on a host world change.
        DeltaWorld w;
        w.isHost = true;
        w.fl["idrop"] = FlagV{true, 1, ""};
        w.step(10.0);
        s2m_items::detail::DEnt de;
        de.id = "0.0.1";
        de.sid = "Medkit";
        de.n = 1;
        S().drop.ents.push_back(de);
        w.wkGen += 1;
        w.step(11.0);
        check(S().drop.reloadBf.empty(), "idropbf: a host world change marks no entry for adoption");
    }

    std::printf("drop deltas: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

// A static loot spawn point rolls its item per peer: a taken key may bind to the
// one visible item of another mesh at the same coordinate, but only after the
// same-mesh item has had time to appear, and never across classes or past the
// settle radius.
int groundCrossMesh()
{
    int before = fails;
    const std::string cls = "BP_StaticItemContainer_C";
    const std::string take = "1;5200,300,10;" + cls + ";SM_ammo_545";
    auto xmeshLogged = [](size_t mark) {
        for (size_t i = mark; i < g_out.size(); ++i)
            if (g_out[i].find("items.ground_got ok=1") != std::string::npos &&
                g_out[i].find("xmesh=1 actor_mesh=SM_ammo_762") != std::string::npos)
                return true;
        return false;
    };
    for (bool host : {false, true})
    {
        GroundWorld w;
        w.isHost = host;
        int other = w.item(5204, "SM_ammo_762", cls);
        size_t mark = g_out.size();
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.step(5);
        check(!w.acts[other].hid, "ground xmesh: another mesh waits out the stream-in grace window");
        w.step(11);
        check(w.acts[other].hid && xmeshLogged(mark),
              "ground xmesh: the one other-mesh item at the same coordinate is bound once the grace has passed");
    }
    {
        GroundWorld w;
        w.fl["gndxmesh"] = FlagV{true, 0, ""};
        int other = w.item(5204, "SM_ammo_762", cls);
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.step(11);
        w.step(30);
        check(!w.acts[other].hid, "ground xmesh: the flag off keeps the exact-mesh rule");
    }
    {
        // The same-mesh item streams in during the grace window: it wins and the other mesh stays visible.
        GroundWorld w;
        int other = w.item(5203, "SM_ammo_762", cls);
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        int exact = w.item(5205, "SM_ammo_545", cls);
        w.step(4);
        w.step(12);
        check(w.acts[exact].hid && !w.acts[other].hid, "ground xmesh: an exact-mesh item that appears first wins");
    }
    {
        GroundWorld w;
        int far = w.item(5200 + 20.0, "SM_ammo_762", cls);
        int edge = w.item(5200 + 15.5, "SM_ammo_9x18", cls);
        int wrongClass = w.item(5200, "SM_ammo_762", "BP_ItemContainer_C");
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.step(11);
        w.step(40);
        check(!w.acts[far].hid && !w.acts[edge].hid, "ground xmesh: nothing past the settle radius is bound");
        check(!w.acts[wrongClass].hid, "ground xmesh: another container class at the coordinate is never bound");
    }
    {
        GroundWorld w;
        int a = w.item(5201, "SM_ammo_762", cls), b = w.item(5200, "SM_ammo_9x18", cls);
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.step(11);
        w.step(40);
        check(!w.acts[a].hid && !w.acts[b].hid, "ground xmesh: two other-mesh items inside the margin stay ambiguous");
    }
    {
        // The nearer other-mesh item wins when the second lies outside the margin.
        GroundWorld w;
        int near = w.item(5201, "SM_ammo_762", cls), far = w.item(5210, "SM_ammo_9x18", cls);
        w.parts["G"] = take;
        w.step(1);
        w.parts.clear();
        w.step(11);
        check(w.acts[near].hid && !w.acts[far].hid, "ground xmesh: the nearest unambiguous item is the one bound");
    }
    {
        // Reload: a saved taken key retires the other-mesh roll at its coordinate after the grace window.
        GroundWorld w;
        w.files["taken.txt"] = "item@5200,300,10;" + cls + ";SM_ammo_545\n";
        int other = w.item(5204, "SM_ammo_762", cls);
        w.step(1);
        w.step(5);
        check(!w.acts[other].hid, "ground xmesh: a saved key waits out the grace window too");
        w.step(11);
        w.step(13);
        check(w.acts[other].hid, "ground xmesh: a saved key retires the other-mesh roll at its coordinate");
    }
    {
        using namespace s2m_items::ground;
        std::vector<XCand> c{{5214.9, 300, 10, false, false}};
        check(xmesh_pick(c, 5200, 300, 10) == 0, "ground xmesh: a candidate at the radius edge is accepted");
        c[0].x = 5215.1;
        check(xmesh_pick(c, 5200, 300, 10) == -1, "ground xmesh: a candidate past the radius is refused");
        c[0].x = 5204;
        c[0].hidden = true;
        check(xmesh_pick(c, 5200, 300, 10) == -1, "ground xmesh: a hidden candidate is skipped");
        c[0].hidden = false;
        c[0].bound = true;
        check(xmesh_pick(c, 5200, 300, 10) == -1, "ground xmesh: a candidate standing for another key is skipped");
        check(!xmesh_due(7.9) && xmesh_due(8.0), "ground xmesh: the grace window is eight seconds");
    }
    std::printf("ground xmesh: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

// A static loot spawn point rolls per peer, and the table of those spawn points gives both peers the same
// anchor: a take retires whatever the other peer rolled at that spawn point, whatever its mesh or settle offset.
int groundSpawnPoint()
{
    int before = fails;
    const std::string cls = "BP_StaticItemContainer_C";
    const std::string takeSid = "1;5200,300,10;" + cls + ";SM_ammo_545";
    auto sid = [](int n) {
        char b[40];
        std::snprintf(b, sizeof b, "%032X", n);
        return std::string(b);
    };
    auto row = [&](int n, char kind, double x, double y, double z) {
        char b[160];
        std::snprintf(b, sizeof b, "%s\t%c\t%.1f\t%.1f\t%.1f\tgen\n", sid(n).c_str(), kind, x, y, z);
        return std::string(b);
    };
    const std::string table = row(1, 'P', 5200, 300, 10);
    auto spotLogged = [](size_t mark, const std::string &mesh) {
        for (size_t i = mark; i < g_out.size(); ++i)
            if (g_out[i].find("items.ground_got ok=1") != std::string::npos &&
                g_out[i].find("spot=") != std::string::npos && g_out[i].find("actor_mesh=" + mesh) != std::string::npos)
                return true;
        return false;
    };
    auto put = [](GroundWorld &w, int i, double x, double y, double z) { w.acts[(size_t)i].pos = {x, y, z}; };

    // The logged misses: another mesh 46 and 47 cm from the take, a vertical offset, on both roles, at once.
    for (bool host : {false, true})
        for (double off : {46.0, 47.0})
        {
            GroundWorld w;
            w.isHost = host;
            w.files["s2u_lootsp.tsv"] = table;
            int other = w.item(5200, "SM_ammo_762", cls);
            put(w, other, 5200 + off, 300, 10);
            size_t mark = g_out.size();
            w.parts["G"] = takeSid;
            w.step(1);
            w.parts.clear();
            check(w.acts[(size_t)other].hid && spotLogged(mark, "SM_ammo_762"),
                  off == 46.0 ? "ground spot: another mesh 46 cm away is retired without a grace window"
                              : "ground spot: another mesh 47 cm away is retired without a grace window");
        }
    {
        GroundWorld w;
        w.files["s2u_lootsp.tsv"] = table;
        int up = w.item(5200, "SM_ammo_762", cls);
        put(w, up, 5200, 300, 10 + 45);
        w.parts["G"] = takeSid;
        w.step(1);
        w.parts.clear();
        check(w.acts[(size_t)up].hid, "ground spot: an item that settled 45 cm above the spawn point is retired");
    }
    {
        // 310 cm is no settle offset: that item is not from the spawn point and stays.
        GroundWorld w;
        w.files["s2u_lootsp.tsv"] = table;
        int distant = w.item(5200, "SM_ammo_762", cls);
        put(w, distant, 5200 + 310, 300, 10);
        w.parts["G"] = takeSid;
        w.step(1);
        w.parts.clear();
        w.step(11);
        w.step(70);
        check(!w.acts[(size_t)distant].hid, "ground spot: an item 310 cm from the spawn point stays");
    }
    {
        // The flag off keeps the mesh and coordinate rule: 46 cm of another mesh is not bound.
        GroundWorld w;
        w.files["s2u_lootsp.tsv"] = table;
        w.fl["gndsp"] = FlagV{true, 0, ""};
        int other = w.item(5200, "SM_ammo_762", cls);
        put(w, other, 5246, 300, 10);
        w.parts["G"] = takeSid;
        w.step(1);
        w.parts.clear();
        w.step(11);
        w.step(30);
        check(!w.acts[(size_t)other].hid, "ground spot: the flag off keeps the exact-mesh rule");
    }
    {
        // Without a table the key falls back to the mesh rule.
        GroundWorld w;
        int other = w.item(5200, "SM_ammo_762", cls);
        put(w, other, 5246, 300, 10);
        w.parts["G"] = takeSid;
        w.step(1);
        w.parts.clear();
        w.step(11);
        w.step(30);
        check(!w.acts[(size_t)other].hid, "ground spot: a missing table leaves the mesh rule alone");
    }
    {
        // The spawn point wins over a same-mesh item standing at the neighbouring spawn point.
        GroundWorld w;
        w.files["s2u_lootsp.tsv"] = table + row(2, 'P', 5212, 300, 10);
        int rolled = w.item(5200, "SM_ammo_762", cls);
        int neighbour = w.item(5212, "SM_ammo_545", cls);
        w.parts["G"] = takeSid;
        w.step(1);
        w.parts.clear();
        check(w.acts[(size_t)rolled].hid && !w.acts[(size_t)neighbour].hid,
              "ground spot: the item at the key's own spawn point is retired, the neighbour's item stays");
    }
    {
        // Several items share a spawn point: the key's own mesh goes first, then the nearest.
        GroundWorld w;
        w.files["s2u_lootsp.tsv"] = table;
        int closer = w.item(5200, "SM_ammo_762", cls);
        put(w, closer, 5202, 300, 10);
        int same = w.item(5200, "SM_ammo_545", cls);
        put(w, same, 5230, 300, 10);
        w.parts["G"] = takeSid;
        w.step(1);
        w.parts.clear();
        check(w.acts[(size_t)same].hid && !w.acts[(size_t)closer].hid,
              "ground spot: the item with the key's mesh is retired before a nearer one of another mesh");
    }
    {
        // Two spawn points a few centimetres apart cannot be told apart: nothing is guessed, the mesh
        // rule applies once its grace window has passed.
        using namespace s2m_items::ground;
        SpTable t;
        t.parse(row(1, 'P', 5200, 300, 10) + row(2, 'P', 5214, 300, 10));
        check(t.resolve(5207, 300, 10) == -1, "ground spot: a point between two close spawn points stays unresolved");
        check(t.resolve(5201, 300, 10) == 0 && t.resolve(5213, 300, 10) == 1,
              "ground spot: a point clearly nearer to one of two close spawn points resolves to it");
        SpTable snug;
        snug.parse(row(1, 'P', 5200, 300, 10) + row(2, 'P', 5206, 300, 10));
        check(snug.resolve(5201, 300, 10) == 0 && snug.resolve(5205, 300, 10) == 1 && snug.resolve(5203, 300, 10) == -1,
              "ground spot: an item resting on one of two spawn points a few cm apart resolves, the midpoint does not");
        check(snug.resolve(5192, 300, 10) == -1, "ground spot: a point off the spawn points needs the full margin");
        GroundWorld w;
        w.files["s2u_lootsp.tsv"] = row(1, 'P', 5200, 300, 10) + row(2, 'P', 5214, 300, 10);
        int other = w.item(5207, "SM_ammo_762", cls);
        w.parts["G"] = "1;5207,300,10;" + cls + ";SM_ammo_545";
        w.step(1);
        w.parts.clear();
        w.step(4);
        check(!w.acts[(size_t)other].hid, "ground spot: an unresolved key does not bind before the mesh grace passes");
        w.step(11);
        check(w.acts[(size_t)other].hid, "ground spot: an unresolved key still falls back to the mesh rule");
    }
    {
        // Crate drops: each take retires one drop of the crate, whatever it rolled.
        GroundWorld w;
        w.isHost = false;
        w.files["s2u_lootsp.tsv"] = row(7, 'D', 5200, 300, 10) + row(8, 'P', 5900, 300, 10);
        int d1 = w.item(5200, "SM_ammo_762", cls), d2 = w.item(5200, "SM_ammo_9x18", cls);
        put(w, d1, 5203, 305, 12);
        put(w, d2, 5190, 310, 14);
        int elsewhere = w.item(5900, "SM_ammo_762", cls);
        size_t g_pm = g_out.size();
        w.parts["G"] = "1;5200,301,12;" + cls + ";SM_ammo_545";
        w.step(1);
        w.parts.clear();
        check(w.acts[(size_t)d1].hid != w.acts[(size_t)d2].hid, "ground spot: a crate take retires exactly one drop");
        w.parts["G"] = "2;5210,300,11;" + cls + ";SM_ammo_545x2";
        w.step(4);
        w.parts.clear();
        check(w.acts[(size_t)d1].hid && w.acts[(size_t)d2].hid,
              "ground spot: a second crate take retires the other drop");
        check(!w.acts[(size_t)elsewhere].hid, "ground spot: an item at another spawn point is left alone");
        w.parts["G"] = "3;5205,300,11;" + cls + ";SM_ammo_545x3";
        w.step(7);
        w.parts.clear();
        check(!w.acts[(size_t)elsewhere].hid, "ground spot: a take with no drop left retires nothing else");
    }
    {
        // Reload: a saved key retires the roll at its spawn point.
        GroundWorld w;
        w.files["s2u_lootsp.tsv"] = table;
        w.files["taken.txt"] = "item@5200,300,10;" + cls + ";SM_ammo_545\n";
        int other = w.item(5200, "SM_ammo_762", cls);
        put(w, other, 5250, 300, 10);
        w.step(1);
        w.step(3);
        w.step(5);
        check(w.acts[(size_t)other].hid, "ground spot: a saved key retires the roll at its spawn point");
    }
    {
        // An identical item a few centimetres from the key, settled between two close spawn points, wins over
        // another mesh resting on the key's spawn point.
        GroundWorld w;
        w.files["s2u_lootsp.tsv"] = row(1, 'P', 5200, 300, 10) + row(2, 'P', 5214, 300, 10);
        int rolled = w.item(5200, "SM_ammo_762", cls);
        put(w, rolled, 5199, 300, 10);
        int same = w.item(5200, "SM_ammo_545", cls);
        put(w, same, 5207, 300, 10);
        w.parts["G"] = "1;5201,300,10;" + cls + ";SM_ammo_545";
        w.step(1);
        w.parts.clear();
        check(w.acts[(size_t)same].hid && !w.acts[(size_t)rolled].hid,
              "ground spot: the key's own mesh within the match radius is retired before the spawn point roll");
    }
    {
        // Reload: a saved key at a crate row leaves the drops of a crate broken again alone.
        GroundWorld w;
        w.files["s2u_lootsp.tsv"] = row(7, 'D', 5200, 300, 10);
        w.files["taken.txt"] = "item@5200,300,10;" + cls + ";SM_ammo_545\n";
        int drop = w.item(5200, "SM_ammo_762", cls);
        put(w, drop, 5240, 300, 10);
        w.step(1);
        w.step(3);
        w.step(5);
        check(!w.acts[(size_t)drop].hid, "ground spot: a saved key never retires a crate drop by its spawn point");
    }
    {
        // A crate drop binds for a key taken live in the current epoch, not for one synced as ledger history.
        GroundWorld w;
        w.isHost = false;
        w.files["s2u_lootsp.tsv"] = row(7, 'D', 5200, 300, 10);
        w.parts["X"] = "=camp|g=5";
        w.step(1);
        w.parts.clear();
        w.parts["GT"] = "1;5200,300,10;" + cls + ";SM_ammo_545";
        w.step(2);
        w.parts.clear();
        int drop = w.item(5200, "SM_ammo_762", cls);
        put(w, drop, 5240, 300, 10);
        for (double at : {4.0, 6.0, 8.0})
            w.step(at);
        check(w.acts[(size_t)drop].hid, "ground spot: a crate drop binds to a key taken live in this epoch");
    }
    {
        GroundWorld w;
        w.isHost = false;
        w.files["s2u_lootsp.tsv"] = row(7, 'D', 5200, 300, 10);
        w.parts["X"] = "=camp|g=5|item@5200,300,10;" + cls + ";SM_ammo_545";
        w.step(1);
        w.parts.clear();
        int drop = w.item(5200, "SM_ammo_762", cls);
        put(w, drop, 5240, 300, 10);
        for (double at : {4.0, 6.0, 8.0})
            w.step(at);
        check(!w.acts[(size_t)drop].hid, "ground spot: a key synced as ledger history never binds a crate drop");
    }
    {
        // A new epoch makes the live key history: the crate drop of the new world is left alone.
        GroundWorld w;
        w.isHost = false;
        w.files["s2u_lootsp.tsv"] = row(7, 'D', 5200, 300, 10);
        w.parts["X"] = "=camp|g=5";
        w.step(1);
        w.parts.clear();
        w.parts["GT"] = "1;5200,300,10;" + cls + ";SM_ammo_545";
        w.step(2);
        w.parts.clear();
        w.parts["X"] = "=camp|g=6|item@5200,300,10;" + cls + ";SM_ammo_545";
        w.step(3);
        w.parts.clear();
        int drop = w.item(5200, "SM_ammo_762", cls);
        put(w, drop, 5240, 300, 10);
        for (double at : {5.0, 7.0, 9.0})
            w.step(at);
        check(!w.acts[(size_t)drop].hid, "ground spot: a key of an earlier epoch never binds a crate drop");
    }
    {
        using namespace s2m_items::detail;
        // Host: a live key is fresh until the ledger reloads; a reload keeps the key but not its freshness.
        GroundWorld w;
        w.step(1);
        const std::string live = "item@5200,300,10;" + cls + ";SM_ammo_545";
        const std::string synced = "item@5300,300,10;" + cls + ";SM_ammo_545";
        takenAdd(live, true);
        takenAdd(synced);
        check(takenFresh(live) && !takenFresh(synced), "taken epoch: only a live key is fresh");
        takenLoad();
        check(takenHas(live) && !takenFresh(live), "taken epoch: a reloaded ledger keeps the key as history");
        takenAdd(live + "x", true);
        check(takenFresh(live + "x"), "taken epoch: a key added after the reload is fresh in the new epoch");
    }
    {
        // A quest pickup the host collects itself: a guest's take never hides, saves or relays it on the host.
        const std::string qp = "ground\t" + cls + "\tSM_mar\t405569\t547157\t502\t30\n";
        const std::string take = "1;405569,547157,502;" + cls + ";SM_mar";
        for (bool host : {true, false})
        {
            GroundWorld w;
            w.isHost = host;
            w.files["s2u_qpick.tsv"] = qp;
            int rifle = w.item(5200, "SM_mar", cls);
            put(w, rifle, 405569, 547157, 502);
            w.parts["G"] = take;
            w.step(1);
            w.parts.clear();
            w.step(70);
            check(w.acts[(size_t)rifle].hid != host,
                  host ? "quest pickup: the host keeps the item a guest took"
                       : "quest pickup: a guest still hides the item another player took");
            check(!host || w.files["taken.txt"].find("item@") == std::string::npos,
                  "quest pickup: nothing is saved to taken.txt for a skipped take");
        }
        GroundWorld w;
        w.files["s2u_qpick.tsv"] = qp;
        int rifle = w.item(5200, "SM_mar", cls);
        put(w, rifle, 405569 + 31, 547157, 502);
        w.parts["G"] = "1;405600,547157,502;" + cls + ";SM_mar";
        w.step(1);
        w.parts.clear();
        check(w.acts[(size_t)rifle].hid, "quest pickup: a take of the same mesh 31 cm away is ordinary loot");
        GroundWorld w2;
        w2.files["s2u_qpick.tsv"] = qp;
        w2.files["taken.txt"] = "item@405569,547157,502;" + cls + ";SM_mar\n";
        w2.acts[0].pos = {405500, 547100, 500};
        int kept = w2.item(5200, "SM_mar", cls);
        put(w2, kept, 405569, 547157, 502);
        for (double at : {1.0, 3.0, 5.0})
            w2.step(at);
        check(!w2.acts[(size_t)kept].hid, "quest pickup: a saved key for it never hides it on the host");
    }
    {
        using namespace s2m_quest_pickup;
        Table t;
        const int rows = parse("# note\nnative\tE07_PsyEmitter\r\nground\tC\tM\t1\t2\t3\t30\nground\tC\tM\t1\t2\n"
                               "ground\tC\tM\t1\t2\t3\tx\nlisten\tN\tI\t2\nlisten\tNb\tI\t0\nbogus\tX\nnative",
                               t);
        check(rows == 3 && native_inv(t, "E07_PsyEmitter") && !native_inv(t, "Other"),
              "quest pickup table: valid rows are read, malformed ones skipped");
        check(host_ground(t, 1, 2, 33, "C", "M") && !host_ground(t, 1, 2, 33.1, "C", "M") &&
                  !host_ground(t, 1, 2, 3, "C", "N") && !host_ground(t, 1, 2, 3, "D", "M"),
              "quest pickup table: a ground row matches its class, mesh and radius");
        const Listen *l = listen(t, "N");
        check(l && l->item == "I" && l->count == 2 && !listen(t, "Nb"),
              "quest pickup table: a listen row carries the item and count");
        check(parse("", t) == 0 && t.empty(), "quest pickup table: empty text reads nothing");
    }
    {
        using namespace s2m_items::ground;
        const std::string sid1(32, '1'), sid2(32, '2'), sid3(32, '3');
        SpTable t;
        t.parse(sid1 + "\tP\t10\t20\t30\tg\r\n" + sid2 + "\tD\t5\t6\t7" + "\n" + sid3 + "\tP\tnan\t1\t1\n" + sid3 +
                "\tP\t1\t2");
        check(t.size() == 2 && t.row(0).sid == sid1 && t.row(1).sid == sid2 && t.row(1).z == 7,
              "ground spot: a table parses CRLF and a last line without a newline, and rejects non-finite or short "
              "rows");
        t.parse("");
        check(t.size() == 0 && t.resolve(0, 0, 0) == -1, "ground spot: an empty table resolves nothing");
    }
    {
        using namespace s2m_items::ground;
        SpTable t;
        t.parse("junk\n" + row(1, 'P', 5200, 300, 10) + sid(2) + "\tX\t1\t2\t3\tg\n" + sid(3) + "\tD\t10\t20\n" +
                sid(4) + "\tD\t9000.5\t-20\t7\tA,B\r\n");
        check(t.size() == 2 && t.row(1).kind == 'D' && t.row(1).z == 7 && t.row(1).sid == sid(4),
              "ground spot: the table skips malformed rows and reads the gen column as optional text");
        check(t.resolve(5200 + kSpRadius + 1, 300, 10) == -1 && t.resolve(5200 + kSpRadius - 1, 300, 10) == 0,
              "ground spot: the match radius is a hundred centimetres");
        std::vector<SpCand> c(3);
        c[0] = {5201, 300, 10, 0, false, false, false};
        c[1] = {5210, 300, 10, 0, false, true, true};
        c[2] = {5230, 300, 10, 1, false, false, true};
        check(sp_pick(c, 0, 5200, 300, 10) == 0,
              "ground spot: a bound item and an item of another spawn point are skipped");
        c[0].hidden = true;
        check(sp_pick(c, 0, 5200, 300, 10) == -1, "ground spot: a hidden item is skipped");
    }
    std::printf("ground spot: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

// The client refreshes a corpse's compass marker when its loot changes, empties the local native corpses the
// host reports as empty, and ticks at the configured cadence.
static int corpseMarkRefresh()
{
    int before = fails;
    {
        using namespace s2m_items::cl;
        check(light_period(0.01) == 0.05 && light_period(5.0) == 1.0 && light_period(0.3) == 0.3,
              "corpse mark: the light tick period is clamped to 0.05..1 s");
        check(heavy_period(0.01) == 0.2 && heavy_period(9.0) == 2.0 && heavy_period(0.5) == 0.5,
              "corpse mark: the heavy tick period is clamped to 0.2..2 s");
        check(light_period(std::nan("")) == kLightDefault && heavy_period(std::nan("")) == kHeavyDefault,
              "corpse mark: a non-numeric period falls back to the default");
        check(mark_read(true, 0x00) == MarkRead::Call && mark_read(true, 0x02) == MarkRead::Skip &&
                  mark_read(true, 0xFD) == MarkRead::Call && mark_read(true, 0xFF) == MarkRead::Skip &&
                  mark_read(false, 0) == MarkRead::Fault,
              "corpse mark: the marker is refreshed only while the unit's skip bit is clear");
        MarkLatch l;
        check(!l.fault() && !l.fault(), "corpse mark: two faults leave the refresh on");
        l.ok();
        check(!l.fault() && !l.fault() && !l.off, "corpse mark: a good refresh resets the fault count");
        check(l.fault() && l.off && !l.fault(), "corpse mark: the third consecutive fault switches it off once");
    }

    struct MarkWorld : public GroundWorld
    {
        int markCalls = 0;
        MarkResult result = MarkResult::Called;
        bool dataText(const std::string &n, std::string &out) override
        {
            if (n == "loot_sids.tsv")
            {
                out = "k1\tt\tv\ni1\ts\tA919D\ni2\ts\tBread\n";
                return true;
            }
            if (n == "s2u_qitems.tsv")
            {
                out = "sS\tsQuestKey\t0\t0\t1\n";
                return true;
            }
            return false;
        }
        MarkResult lootMark(Obj) override
        {
            if (result == MarkResult::Called)
                ++markCalls;
            return result;
        }
        int body(const std::string &hid, double x, long long uid)
        {
            Act b;
            b.name = "BP_AI_Human_C_" + hid;
            b.cls = "BP_AI_Human_C";
            b.pos = {x, 100, 0};
            b.alive = false;
            b.lb = true;
            b.uid = uid;
            b.inv["A919D"] = 5;
            b.inv["Bread"] = 1;
            b.inv["QuestKey"] = 1;
            acts.push_back(b);
            int i = (int)acts.size() - 1;
            byName[b.name] = i;
            order.push_back(i);
            natB[hid] = {b.name, 3};
            return i;
        }
    };
    auto client = [](MarkWorld &w) {
        w.isHost = false;
        w.natStub = true;
        for (const char *k : {"cloot", "clnat", "cllog"})
            w.fl[k] = FlagV{true, 1, ""};
        w.vis = false;
    };
    {
        // Adoption trims the local corpse to the host's list, and the marker is refreshed once.
        MarkWorld w;
        client(w);
        int bi = w.body("h1", 5100, 2798);
        w.parts["CL"] = "h1,5100,100,0,2798,1,0,A919D*5";
        w.step(1.0);
        w.step(1.2);
        check(w.markCalls == 1 && !w.acts[(size_t)bi].inv.count("Bread"),
              "corpse mark: trimming an adopted native corpse to the host's list refreshes its marker once");
    }
    {
        // An identical list changes nothing, so the marker is left alone.
        MarkWorld w;
        client(w);
        w.body("h1", 5100, 2798);
        w.parts["CL"] = "h1,5100,100,0,2798,1,0,A919D*5.Bread*1.QuestKey*1";
        w.step(1.0);
        w.step(1.2);
        check(w.markCalls == 0, "corpse mark: an adopted corpse that already matches the host is not refreshed");
    }
    {
        // A native corpse the host reports as empty is emptied (quest items stay) and its marker refreshed.
        MarkWorld w;
        client(w);
        int bi = w.body("h2", 5100, 2799);
        w.parts["CL"] = "h2,5100,100,0,2799,3,0,-";
        w.step(1.0);
        w.step(1.2);
        check(w.markCalls == 0 && w.acts[(size_t)bi].inv.count("Bread") == 1,
              "corpse mark: an empty host list waits past one host recount (it can be an unreadable first count)");
        w.step(7.5);
        check(w.markCalls == 1 && !w.acts[(size_t)bi].inv.count("A919D") && !w.acts[(size_t)bi].inv.count("Bread"),
              "corpse mark: a corpse the host reports empty is emptied and its marker refreshed");
        check(w.acts[(size_t)bi].inv.count("QuestKey") == 1, "corpse mark: emptying a corpse keeps its quest items");
        check(S().cl && S().cl->xe.count("h2") == 1, "corpse mark: the emptied corpse is remembered");
        w.step(7.8);
        w.step(8.1);
        check(w.markCalls == 1, "corpse mark: an emptied corpse is not emptied again");
        w.parts["CL"] = "h2,5100,100,0,2799,4,0,A919D*1";
        w.step(9.0);
        check(S().cl->xe.count("h2") == 0, "corpse mark: a corpse the host lists items for is forgotten");
    }
    {
        MarkWorld w;
        client(w);
        w.fl["clmark"] = FlagV{true, 0, ""};
        int bi = w.body("h4", 5100, 2801);
        w.parts["CL"] = "h4,5100,100,0,2801,3,0,-";
        w.step(1.0);
        w.step(1.2);
        check(w.markCalls == 0 && w.acts[(size_t)bi].inv.count("Bread") == 1,
              "corpse mark: clmark off neither empties corpses nor refreshes markers");
    }
    {
        // Repeated faults switch the refresh off for the session and warn once.
        MarkWorld w;
        client(w);
        w.result = Env::MarkResult::Fault;
        std::string cl;
        for (int i = 0; i < 5; ++i)
        {
            w.body("f" + std::to_string(i), 5100 + 5 * i, 2900 + i);
            cl += (i ? ";" : "") + std::string("f") + std::to_string(i) + ",5100,100,0," + std::to_string(2900 + i) +
                  ",3,0,-";
        }
        w.parts["CL"] = cl;
        size_t mark = g_out.size();
        for (int i = 1; i <= 30; ++i)
            w.step(1.0 + 0.3 * i);
        int warns = 0;
        for (size_t i = mark; i < g_out.size(); ++i)
            if (g_out[i].find("loot.cl_mark ok=0 why=disabled") != std::string::npos)
                ++warns;
        check(S().markLatch.off && warns == 1,
              "corpse mark: three marker faults switch the refresh off for the session with one warning");
    }
    {
        // Tick cadence: the default is 0.1 s / 0.5 s and the flags move it within their clamps.
        MarkWorld w;
        client(w);
        w.step(1.0);
        check(S().cl && std::fabs(S().cl->lt - 1.1) < 1e-9 && std::fabs(S().cl->ht - 1.5) < 1e-9,
              "corpse mark: the loot tick defaults to 0.1 s and the body scan to 0.5 s");
        w.fl["cllight"] = FlagV{true, 0.4, ""};
        w.fl["clheavy"] = FlagV{true, 9.0, ""};
        w.step(2.0);
        check(std::fabs(S().cl->lt - 2.4) < 1e-9 && std::fabs(S().cl->ht - 4.0) < 1e-9,
              "corpse mark: cllight and clheavy set the tick periods, clamped");
    }
    {
        // Version 1 is the host's first count, which may not have been a read: an empty list at version 1
        // empties nothing however long it stays, and version 2 (a recount happened) does.
        MarkWorld w;
        client(w);
        int bi = w.body("h5", 5100, 2802);
        w.parts["CL"] = "h5,5100,100,0,2802,1,0,-";
        for (double t : {1.0, 1.2, 8.0, 20.0, 40.0})
            w.step(t);
        check(w.markCalls == 0 && w.acts[(size_t)bi].inv.count("Bread") == 1,
              "corpse mark: an empty list at host version 1 never empties the corpse");
        w.parts["CL"] = "h5,5100,100,0,2802,2,0,-";
        w.step(41.0);
        w.step(48.0);
        check(w.markCalls == 1 && !w.acts[(size_t)bi].inv.count("Bread"),
              "corpse mark: the same empty list at a later host version empties it");
    }
    {
        // A corpse the NAT layer replaces is a new actor: the empty twin is emptied again.
        MarkWorld w;
        client(w);
        int bi = w.body("h6", 5100, 2803);
        w.parts["CL"] = "h6,5100,100,0,2803,3,0,-";
        w.step(1.0);
        w.step(1.2);
        w.step(7.5);
        check(w.markCalls == 1 && S().cl->xe.count("h6") == 1, "corpse remake: the first twin is emptied");
        int bj = w.body("h6b", 5100, 2803);
        w.natB["h6"] = {w.acts[(size_t)bj].name, 3};
        w.acts[(size_t)bi].live = false;
        s2m_items_corpse_remade(w.addr(w.objOf(bi)));
        check(S().cl->xe.count("h6") == 0, "corpse remake: the old actor's emptied mark is dropped");
        w.step(7.8);
        w.step(8.1);
        check(w.markCalls == 2 && !w.acts[(size_t)bj].inv.count("Bread") && !w.acts[(size_t)bj].inv.count("A919D"),
              "corpse remake: the replacement twin is emptied without waiting again");
    }
    {
        // Without a remake notice, a different actor under the same hid is emptied too.
        MarkWorld w;
        client(w);
        int bi = w.body("h7", 5100, 2804);
        w.parts["CL"] = "h7,5100,100,0,2804,3,0,-";
        w.step(1.0);
        w.step(1.2);
        w.step(7.5);
        int bj = w.body("h7b", 5100, 2804);
        w.natB["h7"] = {w.acts[(size_t)bj].name, 3};
        w.acts[(size_t)bi].live = false;
        w.step(7.8);
        w.step(8.1);
        check(w.markCalls == 2 && !w.acts[(size_t)bj].inv.count("Bread"),
              "corpse remake: a new actor under an emptied hid is emptied");
    }
    {
        // The host publishes an unreadable corpse as empty at version 1 and never turns a known list into an
        // empty one by failing to read it. A recount that reads the corpse empty confirms it with version 2, one
        // corpse per body pass, so a crowd of corpses is confirmed one by one.
        MarkWorld w;
        w.isHost = true;
        w.remOn = true;
        w.remX = 5000;
        w.remY = 100;
        for (const char *k : {"cloot", "cllog"})
            w.fl[k] = FlagV{true, 1, ""};
        const int ui = w.body("u1", 5300, 2811);
        const int ki = w.body("k1", 5400, 2812);
        w.acts[(size_t)ki].inv = {{"Bread", 2}};
        std::vector<std::string> crowd;
        for (int i = 0; i < 14; ++i)
        {
            const std::string hid = "c" + std::to_string(i);
            const int ci_ = w.body(hid, 5500 + 10 * i, 2820 + i);
            w.acts[(size_t)ci_].inv.clear();
            crowd.push_back(hid);
        }
        auto row = [&](const std::string &hid) {
            std::vector<std::string> f;
            std::string out = outCl(), key = "BP_AI_Human_C_" + hid + ",";
            size_t p = out.find(key);
            if (p == std::string::npos)
                return f;
            std::stringstream ss(out.substr(p + key.size(), out.find(';', p) - p - key.size()));
            for (std::string x; std::getline(ss, x, ',');)
                f.push_back(x);
            return f; // x, y, z, uid, version, open, list
        };
        auto ver = [&](const std::string &hid) {
            auto f = row(hid);
            return f.size() > 6 ? std::atoll(f[4].c_str()) : -1LL;
        };
        auto list = [&](const std::string &hid) {
            auto f = row(hid);
            return f.size() > 6 ? f[6] : std::string("?");
        };
        // The host lists the twelve corpses nearest to the peer.
        std::vector<std::string> shown = {"u1", "k1"};
        for (int i = 0; i < 10; ++i)
            shown.push_back(crowd[(size_t)i]);
        w.acts[(size_t)ui].inv.clear();
        w.unread.insert(w.objOf(ui));
        double t = 1.0;
        for (; t < 5.9; t += 0.5)
            w.step(t);
        bool allFirst = true;
        for (const auto &h : shown)
            allFirst = allFirst && ver(h) == 1;
        check(allFirst, "corpse recount: every corpse is first published at version 1");
        w.unread.insert(w.objOf(ki));
        for (; t < 8.1; t += 0.5)
            w.step(t);
        int confirmed = 0;
        for (const auto &h : crowd)
            confirmed += ver(h) > 1 ? 1 : 0;
        check(confirmed >= 1 && confirmed <= 4,
              "corpse recount: a pass confirms one empty corpse, not the whole crowd at once");
        for (; t < 30.0; t += 0.5)
            w.step(t);
        confirmed = 0;
        for (const auto &h : shown)
            confirmed += ver(h) > 1 ? 1 : 0;
        check(confirmed == 10, "corpse recount: later passes confirm the rest of the readable corpses");
        check(ver("u1") == 1 && list("u1") == "-", "corpse recount: an unreadable empty corpse stays at version 1");
        check(ver("k1") == 1 && list("k1") == "Bread*2",
              "corpse recount: a corpse that turns unreadable keeps its last list and version");
        w.unread.clear();
        for (; t < 40.0; t += 0.5)
            w.step(t);
        check(ver("u1") == 2 && list("u1") == "-" && ver("k1") == 1 && list("k1") == "Bread*2",
              "corpse recount: once readable and empty it is confirmed, a readable unchanged list is not bumped");
    }
    std::printf("corpse mark: %s\n", fails > before ? "FAIL" : "ok");
    return fails - before;
}

// The catch-up replay state: the key of the host log position it is done for belongs to the same state as the done
// flag, so a state that is reset or replaced never inherits another one's key.
struct CuWorld : public GroundWorld
{
    s2m_save::QState *q = nullptr;
    std::map<std::string, int> applied;
    std::map<std::string, std::string> look;
    int applies = 0;
    bool lookOn() override
    {
        return true;
    }
    bool lookGet(const std::string &h, std::string &t) override
    {
        auto i = look.find(h);
        if (i == look.end())
            return false;
        t = i->second;
        return true;
    }
    bool cuOn() override
    {
        return true;
    }
    s2m_save::QState *cuQ() override
    {
        return q;
    }
    std::map<std::string, int> *cuApplied() override
    {
        return &applied;
    }
    int cuApply(const std::string &) override
    {
        ++applies;
        return 1;
    }
};

static s2x_is::IState tripWeapon()
{
    s2x_is::IState s;
    s.sid = "GunAK74_ST";
    s.hasDur = true;
    s.dur = s2x_is::durOf(0.35f);
    s.upg = {"GunAK74_Upgrade_Barrel_1", "GunAK74_Upgrade_Body_1"};
    s.att = {"AK74_DefaultMuz", "GunAK74_MagDefault", "RU_X4Scope_1"};
    s.hasAmmo = true;
    s.rounds = 17;
    s.ammo = "t1c4";
    s.ext = {{'f', "1"}, {'m', "3"}, {'o', "GunAK74_Upgrade_Barrel_2"}};
    return s;
}
static s2x_is::IState tripArmor()
{
    s2x_is::IState s;
    s.sid = "HeavyExoskeleton_Monolith_Armor";
    s.hasDur = true;
    s.dur = s2x_is::durOf(0.5f);
    for (int i = 0; i < 23; ++i)
        s.upg.push_back("HeavyExoskeleton_Monolith_Armor_Upgrade_Branch_Left_Tier_" + std::to_string(10 + i));
    return s;
}

static int tripRegressions()
{
    int before = fails;

    {
        CuWorld w;
        w.isHost = false;
        w.fl["qsync"] = FlagV{true, 1, ""};
        w.parts["S"] = "5,h1";
        w.look["h1"] = "QL1~evA;evB";
        s2m_save::QState a;
        w.q = &a;
        s2m_items::catchupIn();
        check(w.applies == 2 && a.cuDone && a.cuKey == "P1/5",
              "cukey-a: the replay marks its state done for this log position");
        s2m_items::catchupIn();
        check(w.applies == 2, "cukey-b: the same position is not replayed twice");

        s2m_save::QState b;
        b.cuDone = true;
        w.q = &b;
        s2m_items::catchupIn();
        check(w.applies == 4 && b.cuKey == "P1/5",
              "cukey-c: a state marked done without this position's key replays, the key is its own");

        a = s2m_save::QState{};
        check(!a.cuDone && a.cuKey.empty(), "cukey-d: a state reset clears the done flag and its key together");
        w.q = &a;
        s2m_items::catchupIn();
        check(w.applies == 6 && a.cuKey == "P1/5", "cukey-e: a reset state replays the same position");
    }

    // Item state through the player record: weapon upgrades, attachments, ammo type and count, condition and the
    // block record survive encode -> record bytes -> decode, for the worn list and the pack list.
    {
        namespace meta = s2m_vault::meta;
        const s2x_is::IState wpn = tripWeapon(), arm = tripArmor();
        meta::EnvPlayer p;
        p.ckey = "ck1";
        p.worn.push_back({3, 1, s2x_is::encSid(arm)});
        p.worn.push_back({1, 2, s2x_is::encSid(wpn)});
        p.pack.push_back({4, s2x_is::encSid(wpn)});
        p.pack.push_back({1, s2x_is::encSid(arm)});
        std::vector<uint8_t> blob = meta::encode_player_blob(p);
        meta::EnvPlayer q;
        check(meta::decode_player_blob(blob, q), "record-a: the player record decodes");
        check(q.worn.size() == 2 && q.pack.size() == 2, "record-b: worn and pack lists keep their length");
        bool ok = q.worn.size() == 2 && q.pack.size() == 2;
        if (ok)
        {
            s2x_is::IState sw, sa, pw, pa;
            ok = s2x_is::decSid(q.worn[0].enc_sid, sa) && s2x_is::decSid(q.worn[1].enc_sid, sw) &&
                 s2x_is::decSid(q.pack[0].enc_sid, pw) && s2x_is::decSid(q.pack[1].enc_sid, pa);
            check(ok, "record-c: every stored state text decodes");
            check(ok && s2x_is::same(sa, arm) && s2x_is::same(sw, wpn) && s2x_is::same(pw, wpn) &&
                      s2x_is::same(pa, arm),
                  "record-d: upgrades, attachments, ammo, condition and flags survive in both lists");
            check(ok && sw.upg == wpn.upg && sw.att == wpn.att && sw.rounds == 17 && sw.ammo == "t1c4" &&
                      sw.dur == wpn.dur && sa.upg.size() == 23,
                  "record-e: the fields the restore reads are intact");
            check(q.worn[0].slot == 3 && q.worn[1].slot == 1 && q.worn[1].stack_count == 2 && q.pack[0].count == 4,
                  "record-f: slot and stack counts survive");
        }

        // A plain unmodified restore must not need a state: the item the restore would create equals the stored one.
        s2x_is::IState plain;
        plain.sid = "Medkit";
        check(s2x_is::decSid(s2x_is::encSid(plain), plain) && plain.plain(), "record-g: a plain item stays plain");
    }

    // A state list that cannot hold every state says so.
    {
        GroundWorld w;
        g_out.clear();
        std::vector<s2x_is::IState> five(5, tripWeapon());
        size_t dropped = 0;
        const std::string whole = s2x_is::encList(five, &dropped);
        std::string e = s2m_items::detail::isEnc(five, "put");
        const std::string want = "istate.trunc what=put kept=" + std::to_string(5 - dropped) +
                                 " dropped=" + std::to_string(dropped) + " bytes=" + std::to_string(whole.size());
        bool logged = false;
        for (const auto &l : g_out)
            if (l.find(want) != std::string::npos)
                logged = true;
        std::vector<s2x_is::IState> back;
        check(dropped > 0 && dropped < 5 && logged && e == whole && e.size() <= s2x_is::kLegacyMaxText,
              "trunc-a: dropped states are logged with their count");
        check(s2x_is::decList(e, back, s2x_is::kLegacyMaxText) && back.size() == 5 - dropped &&
                  s2x_is::same(back[0], tripWeapon()),
              "trunc-c: a list sent to a peer reads whole under the legacy cap and keeps the leading states");
        g_out.clear();
        std::vector<s2x_is::IState> one = {tripWeapon()};
        s2m_items::detail::isEnc(one, "put");
        check(g_out.empty(), "trunc-b: a list that fits logs nothing");
    }

    return fails - before;
}

int main(int argc, char **argv)
{
    if (argc >= 5)
        return runScenario(argv[1], argv[2], argv[3], argv[4]);
    int u = unit();
    int r = roleSwitch();
    int g = groundIdentity();
    int gx = groundCrossMesh();
    int gsp = groundSpawnPoint();
    int cm = corpseMarkRefresh();
    int a = a4Logic();
    int r4 = run4Fixes();
    int r31 = lootAndArtifactRegressions();
    int t8a = track8AFixes();
    int t9a = track9AFixes();
    int r12 = r12Fixes();
    int r13 = artifactFleeAndRetireFixes();
    int dc = detectorChaseFixes();
    int ld = lootDropArtifactFixes();
    int ci = corpseInteractionFixes();
    int tdg = corpseTapDiagLogic();
    int ws = worldStashThrowAndInvWidgets();
    int dd = dropDeltasFixes();
    int tr = tripRegressions();
    return u || r || g || gx || gsp || cm || a || r4 || r31 || t8a || t9a || r12 || r13 || dc || ld || ci || tdg ||
                   ws || dd || tr
               ? 1
               : 0;
}
