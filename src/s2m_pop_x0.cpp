#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include "s2m_pop.h"
#include "s2x.h"
#include "s2m_bodies.h"
#include "s2x_extern.h"
#include "nola_utf.h"

#include <cstring>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C"
{
    bool s2m_pop_false_addr(uint64_t)
    {
        return false;
    }
    bool s2m_pop_false_uid(int32_t)
    {
        return false;
    }
    bool s2m_pop_false_story(uint64_t, char *, int)
    {
        return false;
    }
    bool s2m_pop_false_trace(double, double, double, double, double, double, bool *, double *)
    {
        return false;
    }
    bool s2m_pop_false_park(uint64_t, long long)
    {
        return false;
    }
    bool s2m_pop_false_inert(uint64_t, long long, int)
    {
        return false;
    }
    void s2m_pop_false_block(const uint32_t *, size_t)
    {
    }
}
#pragma comment(linker, "/alternatename:s2n_nat_is_own=s2m_pop_false_addr")
#pragma comment(linker, "/alternatename:s2n_nat_is_own_non_vendor_spawn=s2m_pop_false_addr")
#pragma comment(linker, "/alternatename:s2n_nat_is_vend_addr=s2m_pop_false_addr")
#pragma comment(linker, "/alternatename:s2n_nat_vend_released=s2m_pop_false_addr")
#pragma comment(linker, "/alternatename:s2n_nat_is_listed_addr=s2m_pop_false_addr")
#pragma comment(linker, "/alternatename:s2n_nat_is_listed_uid=s2m_pop_false_uid")
#pragma comment(linker, "/alternatename:s2n_nat_is_vend_uid=s2m_pop_false_uid")
#pragma comment(linker, "/alternatename:s2n_nat_story_addr=s2m_pop_false_addr")
#pragma comment(linker, "/alternatename:s2n_nat_story_guid=s2m_pop_false_story")
#pragma comment(linker, "/alternatename:s2n_nat_park_twin=s2m_pop_false_park")
#pragma comment(linker, "/alternatename:s2n_nat_inert=s2m_pop_false_inert")
#pragma comment(linker, "/alternatename:s2m_story_npc=s2m_pop_false_story")
#pragma comment(linker, "/alternatename:s2m_trace_line=s2m_pop_false_trace")
#pragma comment(linker, "/alternatename:s2m_cgcmc_set_block_uids=s2m_pop_false_block")

extern "C" bool s2n_nat_story_addr(uint64_t a);
extern "C" bool s2n_nat_story_guid(uint64_t a, char *buf, int cap);
extern "C" void s2m_cgcmc_set_block_uids(const uint32_t *uids, size_t n);

namespace s2m_pop
{
namespace
{

std::wstring widen(const char *s)
{
    return nola::utf::u2w(s);
}

class XEnv : public Env
{
  public:
    std::map<std::tuple<int32_t, int32_t, void *, uint64_t>, Id> ids;
    std::unordered_map<Id, x0::Ref> reg;
    Id next = 1;

    void beginTick()
    {
        if (ids.size() > 4096)
        {
            for (auto it = ids.begin(); it != ids.end();)
            {
                auto rit = reg.find(it->second);
                if (rit == reg.end() || !rit->second.valid())
                {
                    if (rit != reg.end())
                        reg.erase(rit);
                    it = ids.erase(it);
                }
                else
                    ++it;
            }
        }
    }

    Id idOf(const x0::Ref &r)
    {
        auto k = std::make_tuple(r.idx, r.serial, r.raw, r.name);
        auto it = ids.find(k);
        Id id;
        if (it == ids.end())
        {
            id = next++;
            ids[k] = id;
        }
        else
            id = it->second;
        reg[id] = r;
        return id;
    }

    x0::Ref ref(Id id)
    {
        auto it = reg.find(id);
        if (it == reg.end() || !it->second.valid())
            return x0::Ref();
        return it->second;
    }

    x0::Ref mediator()
    {
        return x0::find_path(L"/Script/Stalker2.Default__CppMediator");
    }

    double now() override
    {
        return x0::now();
    }
    double flag(const char *name, double def) override
    {
        x0::Val v = x0::flag(name);
        return v.k == x0::Val::nil ? def : v.num();
    }
    bool isHost() override
    {
        return x0::is_host();
    }
    bool coop() override
    {
        return x0::coop();
    }
    void log(const std::string &l) override
    {
        x0::log(l);
    }
    void log(nola::LogLevel lvl, const std::string &l) override
    {
        x0::log(lvl, l);
    }
    bool readFile(const char *name, std::string &out) override
    {
        if (x0::data(name, out))
            return true;
        return x0::read_text(x0::bridge_file(widen(name)), out);
    }

    bool localPawn(Id &id, V3 &at) override
    {
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref pw;
        if (!pc.valid() || !x0::prop<x0::Ref>(pc, "Pawn", pw) || !pw.valid())
            return false;
        x0::Vec3 v;
        if (!x0::call_v(pw, L"K2_GetActorLocation", v))
            return false;
        id = idOf(pw);
        at = {v.x, v.y, v.z};
        return true;
    }
    void pawns(PawnClass c, std::vector<Id> &out) override
    {
        for (const x0::Ref &r : x0::all_of(c == PawnClass::Humans ? L"BP_AI_Human_C" : L"Pawn", 0.15))
            out.push_back(idOf(r));
    }
    bool valid(Id p) override
    {
        return ref(p).valid();
    }
    bool alive(Id p) override
    {
        x0::Ref r = ref(p);
        return r.valid() && x0::call_b(r, L"IsAlive", true);
    }
    bool loc(Id p, V3 &at) override
    {
        x0::Ref r = ref(p);
        x0::Vec3 v;
        if (!r.valid() || !x0::call_v(r, L"K2_GetActorLocation", v))
            return false;
        at = {v.x, v.y, v.z};
        return true;
    }
    bool hiddenFlag(Id p) override
    {
        bool b = false;
        x0::Ref r = ref(p);
        return r.valid() && x0::prop<bool>(r, "bHidden", b) && b;
    }
    bool maxHp(Id p, double &hp) override
    {
        x0::Ref r = ref(p);
        if (!r.valid())
            return false;
        x0::Call c(r, L"GetMaxHP");
        if (!c.run())
            return false;
        hp = c.rf();
        return true;
    }
    std::string className(Id p) override
    {
        return x0::class_name(ref(p));
    }
    std::string shortName(Id p) override
    {
        return x0::obj_name(ref(p));
    }
    std::string meshName(Id p, const char *comp) override
    {
        x0::Ref r = ref(p), m;
        if (!r.valid())
            return std::string();
        std::string path = std::string(comp) + (std::strcmp(comp, "Mesh") == 0 ? ".SkeletalMesh" : ".StaticMesh");
        if (!x0::prop<x0::Ref>(r, path.c_str(), m) || !m.valid())
            return std::string();
        return x0::obj_name(m);
    }

    bool ownBodyBase(Id p) override
    {
        x0::Ref r = ref(p);
        return r.valid() && m01::is_own_body_except(r, {x0::Mod::pop});
    }
    bool vendBodyBase(Id p) override
    {
        // x0's check covers every taken NAT body (K.own), including adopted native vendors.
        x0::Ref r = ref(p);
        return r.valid() && m01::is_own_body_except(r, {x0::Mod::pop, x0::Mod::x0});
    }
    bool natOwn(Id p) override
    {
        x0::Ref r = ref(p);
        return r.valid() && s2n_nat_is_own(r.address());
    }
    bool natOwnNonVendorSpawn(Id p) override
    {
        x0::Ref r = ref(p);
        return r.valid() && s2n_nat_is_own_non_vendor_spawn(r.address());
    }
    bool isDynamicVendor(Id p) override
    {
        x0::Ref r = ref(p);
        if (!r.valid())
            return false;
        if (s2n_nat_is_vend_addr(r.address()))
            return true;
        x0::Ref comp;
        if ((x0::prop<x0::Ref>(r, "TradeComponent", comp) && comp.valid()) ||
            (x0::prop<x0::Ref>(r, "VendorComponent", comp) && comp.valid()))
            return true;
        return false;
    }
    bool natListed(Id p) override
    {
        x0::Ref r = ref(p);
        return r.valid() && s2n_nat_is_listed_addr(r.address());
    }
    bool natListedUid(long long uid) override
    {
        return s2n_nat_is_listed_uid((int32_t)uid);
    }
    bool natVendorUid(long long uid) override
    {
        return s2n_nat_is_vend_uid((int32_t)uid);
    }
    bool natVendorReleased(Id p) override
    {
        x0::Ref r = ref(p);
        return r.valid() && s2n_nat_vend_released(r.address());
    }
    bool natStory(Id p) override
    {
        x0::Ref r = ref(p);
        return r.valid() && s2n_nat_story_addr(r.address());
    }
    bool natPark(Id p, long long uid) override
    {
        x0::Ref r = ref(p);
        return r.valid() && s2n_nat_park_twin(r.address(), uid);
    }
    bool inert(Id p, long long uid, bool on) override
    {
        if (!on)
        {
            auto it = reg.find(p);
            return it != reg.end() && it->second.raw && s2n_nat_inert(reinterpret_cast<uint64_t>(it->second.raw), 0, 0);
        }
        if (s2m_pop::isVendor(p))
            return false;
        x0::Ref r = ref(p);
        return r.valid() && s2n_nat_inert(r.address(), uid, 1);
    }
    bool storyNpc(Id p, std::string &guid) override
    {
        x0::Ref r = ref(p);
        if (!r.valid())
            return false;
        char buf[96] = {0};
        if (s2m_story_npc(r.address(), buf, sizeof buf) || s2n_nat_story_guid(r.address(), buf, sizeof buf))
        {
            guid = buf;
            return true;
        }
        return false;
    }

    void quietAudio(const x0::Ref &r, bool mute)
    {
        x0::Ref k = x0::find_path(L"/Script/AkAudio.AkComponent");
        if (!k.valid() || !r.valid())
            return;
        x0::Call c(r, L"K2_GetComponentsByClass");
        c.o(L"ComponentClass", k);
        if (!c.run())
            return;
        for (const auto &ak : c.rarr())
        {
            if (!ak.valid())
                continue;
            if (mute)
            {
                x0::Call(ak, L"SetOutputBusVolume").f(L"BusVolume", 0.0f).run();
                x0::call0(ak, L"Stop");
                x0::call0(ak, L"Deactivate");
                x0::Call(ak, L"SetActive").b(L"bNewActive", false).b(L"bReset", false).run();
                x0::Call(ak, L"SetComponentTickEnabled").b(L"bEnabled", false).run();
            }
            else
            {
                x0::Call(ak, L"SetComponentTickEnabled").b(L"bEnabled", true).run();
                x0::Call(ak, L"SetActive").b(L"bNewActive", true).b(L"bReset", false).run();
                x0::Call(ak, L"SetOutputBusVolume").f(L"BusVolume", 1.0f).run();
            }
        }
    }
    void setPauseAnims(const x0::Ref &r, bool pause)
    {
        if (!r.valid())
            return;
        x0::Ref m;
        if (!x0::prop<x0::Ref>(r, "Mesh", m) || !m.valid())
            return;
        if (x0::prop_set<bool>(m, "bPauseAnims", pause))
        {
            static int s_paOn = 0, s_paOff = 0;
            int n = pause ? ++s_paOn : ++s_paOff;
            if (n <= 20 || n % 100 == 0)
                x0::logf("pop.pause_anims actor=%s pause=%d n=%d", x0::obj_name(r).c_str(), pause ? 1 : 0, n);
        }
    }
    void unmuteAudio(Id p)
    {
        x0::Ref r = ref(p);
        if (!r.valid())
            return;
        quietAudio(r, false);
        setPauseAnims(r, false);
    }
    void unpauseAnims(Id p)
    {
        x0::Ref r = ref(p);
        if (r.valid())
            setPauseAnims(r, false);
    }
    bool setHidden(Id p, bool h) override
    {
        x0::Ref r = ref(p);
        if (!r.valid())
            return false;
        bool ok = x0::Call(r, L"SetActorHiddenInGame").b(L"bNewHidden", h).run();
        if (ok)
        {
            quietAudio(r, h);
            setPauseAnims(r, h);
        }
        return ok;
    }
    bool setCollision(Id p, bool on) override
    {
        x0::Ref r = ref(p);
        return r.valid() && x0::Call(r, L"SetActorEnableCollision").b(L"bNewActorEnableCollision", on).run();
    }
    bool setInteractionOff(Id p) override
    {
        x0::Ref r = ref(p), c;
        if (!r.valid() || !x0::prop<x0::Ref>(r, "NPCComponent", c) || !c.valid())
            return false;
        return x0::Call(c, L"SetInteractionActive").b(L"bActive", false).run();
    }
    bool destroyActor(Id p) override
    {
        x0::Ref r = ref(p);
        return r.valid() && x0::call0(r, L"K2_DestroyActor");
    }

    bool aiFeatures(bool off, long long mask) override
    {
        x0::Ref am = x0::first_of(L"CustomConsoleManagerAM");
        return am.valid() &&
               x0::Call(am, off ? L"XDeactivateAIFeature" : L"XActivateAIFeature").i(L"Feature", mask).run();
    }
    bool aLife(bool off) override
    {
        x0::Ref ss = x0::first_of(L"CustomConsoleManagerSS");
        return ss.valid() && x0::call0(ss, off ? L"XALifeDisable" : L"XALifeEnable");
    }
    bool inThreat(Id p) override
    {
        x0::Ref r = ref(p);
        return r.valid() && x0::call_b(r, L"IsInThreat", false);
    }
    bool focusIsLocal(Id p) override
    {
        x0::Ref r = ref(p), med = mediator();
        Id lp;
        V3 at;
        if (!r.valid() || !med.valid() || !localPawn(lp, at))
            return false;
        x0::Call c(med, L"GetFocusedEnemy");
        c.o(L"Obj", r);
        if (!c.run())
            return false;
        x0::Ref f = c.ro();
        return f.valid() && f.same(ref(lp));
    }
    bool guid(Id p, long long &uid) override
    {
        x0::Ref r = ref(p), med = mediator();
        if (!r.valid() || !med.valid())
            return false;
        x0::Call c(med, L"GetGUID");
        c.o(L"Actor", r);
        if (!c.run())
            return false;
        uid = c.ri();
        return true;
    }
    bool protoId(Id p, long long &id) override
    {
        x0::Ref r = ref(p), med = mediator();
        if (!r.valid() || !med.valid())
            return false;
        x0::Call c(med, L"GetPrototypeID");
        c.o(L"Actor", r);
        if (!c.run())
            return false;
        id = c.ri();
        return true;
    }
    bool killByUid(long long uid) override
    {
        x0::Ref m = x0::first_of(L"CustomConsoleManagerDC");
        return m.valid() && x0::Call(m, L"XKillNpcByUID").i(L"NpcUID", uid).run();
    }
    bool destroyModel(long long uid) override
    {
        x0::Ref m = x0::first_of(L"CustomConsoleManagerAI2");
        return m.valid() && x0::Call(m, L"XDestroyModel").i(L"UID", uid).run();
    }
    bool despawnDeadAtRadius(double r) override
    {
        x0::Ref m = x0::first_of(L"CustomConsoleManagerAA");
        return m.valid() && x0::Call(m, L"XDespawnDeadNPCsAtRadius").f(L"Radius", (float)r).run();
    }

    Body body(const x0::Ref &r, std::optional<int64_t> uid)
    {
        Body b;
        if (!r.valid())
            return b;
        b.ok = true;
        b.pawn = idOf(r);
        b.hasUid = uid.has_value();
        b.uid = uid ? *uid : 0;
        b.spawnPending = m01::spawn_pending();
        return b;
    }
    Body target() override
    {
        return body(m01::target(), m01::target_uid());
    }
    Body puppet() override
    {
        return body(m01::puppet(), m01::puppet_uid());
    }
    int bodyViews() override
    {
        return x0::kMaxClients;
    }
    bool bodyViewLive(int view) override
    {
        return m01::view_live(view);
    }
    Body target(int view) override
    {
        return body(m01::target(view), m01::target_uid(view));
    }
    Body puppet(int view) override
    {
        return body(m01::puppet(view), m01::puppet_uid(view));
    }
    bool worldKey(std::string &key) override
    {
        Id lp;
        V3 at;
        if (!localPawn(lp, at))
            return false;
        key = std::to_string(lp);
        return true;
    }
    bool worldOpen() override
    {
        return m01::body_gate();
    }
    bool clPending() override
    {
        auto &f = m01::ext().loot_pending;
        return f && f();
    }

    bool inventoryOpen() override
    {
        for (const x0::Ref &w : x0::all_of(L"InventoryNew", 0.5))
        {
            if (!w.valid() || x0::obj_name(w).rfind("Default__", 0) == 0)
                continue;
            if (x0::call_b(w, L"IsVisible", false))
                return true;
        }
        return false;
    }
    void containers(std::vector<Cont> &out) override
    {
        for (const x0::Ref &r : x0::all_of(L"BP_StaticItemContainer_C"))
        {
            bool h = false;
            if (!r.valid() || (x0::prop<bool>(r, "bHidden", h) && h))
                continue;
            if (!x0::call_b(r, L"GetActorEnableCollision", true))
                continue;
            x0::Vec3 v;
            if (!x0::call_v(r, L"K2_GetActorLocation", v))
                continue;
            out.push_back({idOf(r), v.x, v.y, v.z});
        }
    }
    bool trace(double ax, double ay, double az, double bx, double by, double bz, bool &hit, double &iz) override
    {
        return s2m_trace_line(ax, ay, az, bx, by, bz, &hit, &iz);
    }
    bool simPhysicsOff(Id p) override
    {
        x0::Ref r = ref(p), m;
        if (!r.valid() || !x0::prop<x0::Ref>(r, "MeshComponent", m) || !m.valid())
            return false;
        return x0::Call(m, L"SetSimulatePhysics").b(L"bSimulate", false).run();
    }
    bool setLoc(Id p, double x, double y, double z) override
    {
        x0::Ref r = ref(p);
        return r.valid() && x0::Call(r, L"K2_SetActorLocation")
                                .v(L"NewLocation", x0::Vec3{x, y, z})
                                .b(L"bSweep", false)
                                .b(L"bTeleport", true)
                                .run();
    }
    void syncBlockUids(const std::vector<long long> &uids) override
    {
        std::vector<uint32_t> tmp;
        tmp.reserve(uids.size());
        for (long long u : uids)
            if (u > 0)
                tmp.push_back(static_cast<uint32_t>(u) & 0x7ffffffu);
        s2m_cgcmc_set_block_uids(tmp.empty() ? nullptr : tmp.data(), tmp.size());
    }
    int hostLink() override
    {
        return s2m_ls_host_up() ? 1 : 0;
    }
    Id interactedActor() override
    {
        Id lp = 0;
        V3 at;
        if (!localPawn(lp, at))
            return 0;
        x0::Ref a = x0::call_o(ref(lp), L"GetInteractedActor");
        return a.valid() ? idOf(a) : 0;
    }
};

XEnv g_xenv;

} // namespace
} // namespace s2m_pop

namespace s2m_pop
{
// The actor itself is a vendor. Population ids are sequential handles, not addresses: map the reference first.
bool is_vendor_ref(const x0::Ref &a)
{
    return a.valid() && isVendor(g_xenv.idOf(a));
}

void vendor_addrs(std::unordered_set<uint64_t> &out)
{
    std::vector<Id> ids;
    vendorIds(ids);
    for (Id id : ids)
    {
        const x0::Ref r = g_xenv.ref(id);
        if (r.valid())
            out.insert(r.address());
    }
}
} // namespace s2m_pop

extern "C" void s2m_pop_unmute_audio(uint64_t p)
{
    s2m_pop::g_xenv.unmuteAudio(p);
}

extern "C" void s2m_pop_unpause_anims(uint64_t p)
{
    s2m_pop::g_xenv.unpauseAnims(p);
}

X0_MODULE(pop)
{
    s2m_pop::init(&s2m_pop::g_xenv);
    x0::every(x0::Mod::pop, "pop", x0::Rate::t1000, [] {
        s2m_pop::g_xenv.beginTick();
        s2m_pop::tick1000();
    });
    x0::every(x0::Mod::pop, "pop_alife", x0::Rate::t250, [] {
        s2m_pop::g_xenv.beginTick();
        s2m_pop::tickAlifeFast();
    });
    x0::iface().is_vendor = [](int32_t uid) -> bool {
        std::vector<s2m_pop::Id> ps;
        s2m_pop::g_xenv.pawns(s2m_pop::PawnClass::All, ps);
        for (s2m_pop::Id p : ps)
        {
            long long g = 0;
            if (s2m_pop::isVendor(p) && s2m_pop::g_xenv.guid(p, g) && g == uid)
                return true;
        }
        return false;
    };
    m01::add_own_check(x0::Mod::pop, [](const x0::Ref &r) -> bool {
        return x0::fd("vendmir", 0) > 0 && x0::is_host() && s2m_pop::vendSkip(s2m_pop::g_xenv.idOf(r));
    });
}
