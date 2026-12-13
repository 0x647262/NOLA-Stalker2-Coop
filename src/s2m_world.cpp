#include "s2m_world.h"
#include "nola_diag.h"
#include "nola_fmt.h"
#include "nola_strmap.h"
#include "nola_time.h"
#include "s2m_digest_logic.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <set>
#include <sstream>

namespace s2m
{
namespace
{

using nola::fmt;

const char *tf(bool v)
{
    return v ? "true" : "false";
}

using nola::lf_q;

std::string anom_dbg_sfx(double now, const char *src)
{
    const long long st_ms = (long long)std::llround(now * 1000.0);
    if (src && *src)
        return fmt(" src=%s st_ms=%lld", src, st_ms);
    return fmt(" st_ms=%lld", st_ms);
}

uint64_t g_worldListCalls = 0;
uint64_t g_worldListEntries = 0;
uint64_t g_dgFindCalls = 0;
uint64_t g_dgAliveCalls = 0;
uint64_t g_dgAliveEntries = 0;

struct DobjCacheEnt
{
    std::string name;
    bool movable = false;
};

uint64_t ref_key(Ref r)
{
    return (static_cast<uint64_t>(static_cast<uint32_t>(r.idx)) << 32) |
           static_cast<uint64_t>(static_cast<uint32_t>(r.ser));
}

struct DobjHookPre
{
    Ref ref;
    std::string name;
    std::string key;
    Vec3 loc{};
    int pre_p = -1;
    std::string pre_m;
    bool watched = false;
    bool movable = false;
};

struct WorldAux
{
    Env *env = nullptr;
    const Tables *tab = nullptr;
    std::unordered_map<uint64_t, DobjCacheEnt> dobj_cache;
    const nola::StrMap<Ref> *scan_by_name = nullptr;
    std::optional<std::string> door_wkey;
    std::optional<std::string> door_level;
    double door_scanX = 0, door_scanY = 0, door_scanZ = 0;
    bool door_hasScanPos = false;
    Vec3 door_pos{};
    bool door_hasPos = false;
    double door_activeUntil = -1e9;
    bool door_forceScan = false;
    // Last local tap time per interacted-actor object name, how many taps were ever seen this session, and how
    // many door changes matched a tap by name. Untapped changes only count toward self-driven doors once a tap
    // has matched a door: without that proof every local open would look untapped.
    std::unordered_map<std::string, double> ixtap_at;
    uint64_t ixtap_n = 0;
    uint64_t ixtap_door_n = 0;
    double ixtap_last = -1e9;
    // Time of the last tap on something that is not a door this world has read (an NPC, a container, an
    // unknown actor): a door changing right after it may be the effect of that tap.
    double ixtap_unmatched = -1e9;
    bool ixtap_nomatch_logged = false;
    std::optional<std::string> ien_wkey;
    std::optional<std::string> ien_level;
    double ien_scanX = 0, ien_scanY = 0, ien_scanZ = 0;
    bool ien_hasScanPos = false;
    double ien_activeUntil = -1e9;
    bool ien_forceScan = false;
    double dobj_scanX = 0, dobj_scanY = 0, dobj_scanZ = 0;
    bool dobj_hasScanPos = false;
    double dobj_activeUntil = -1e9;
    bool dobj_hook_armed = false;
    std::vector<Ref> dobj_hook_ev;
    std::unordered_map<uint64_t, DobjHookPre> dobj_hook_pre;
    uint64_t dobj_hook_calls = 0;
    uint64_t dobj_hook_reports = 0;
    uint64_t dobj_hook_echo = 0;
};

struct WorldAuxStore
{
    std::unordered_map<const World *, WorldAux> map;
    static std::atomic<bool> &alive()
    {
        static std::atomic<bool> a{false};
        return a;
    }
    WorldAuxStore()
    {
        alive().store(true, std::memory_order_release);
    }
    ~WorldAuxStore()
    {
        alive().store(false, std::memory_order_release);
    }
};

WorldAuxStore &world_aux_store()
{
    static WorldAuxStore s;
    return s;
}

std::unordered_map<const World *, WorldAux> &world_aux_map()
{
    return world_aux_store().map;
}

WorldAux &aux_of(const World *w)
{
    return world_aux_map()[w];
}

struct ByNameScope
{
    const nola::StrMap<Ref> *&slot;
    const nola::StrMap<Ref> *prev;
    ByNameScope(const nola::StrMap<Ref> *&s, const nola::StrMap<Ref> *p) : slot(s), prev(s)
    {
        slot = p;
    }
    ~ByNameScope()
    {
        slot = prev;
    }
};

template <class DoorT> void door_reset(DoorT &D, ViewMerge &vm_o)
{
    D.seen.clear();
    D.out.clear();
    D.applied.clear();
    D.pend.clear();
    D.lseen.clear();
    D.lout.clear();
    D.lapp.clear();
    D.lpend.clear();
    D.lans.clear();
    D.nearby.clear();
    // A load or level change gives doors the breaker muted another chance.
    D.muted.clear();
    D.fast_at = -1e9;
    D.list_at = 0;
    D.rot_at = 0;
    D.rot = 0;
    vm_o.m.clear();
}

template <class IenT> void ien_reset(IenT &I, ViewMerge &vm_p)
{
    I.seen.clear();
    I.out.clear();
    I.app.clear();
    I.brk.clear();
    I.bseen.clear();
    I.bout.clear();
    I.pm.clear();
    I.bpend.clear();
    I.list_at = 0;
    I.qst.clear();
    I.qapp.clear();
    I.qmiss.clear();
    I.qlist_at = 0;
    vm_p.m.clear();
}

bool is_cls_or_child(Env &env, Ref o, const std::string &cls, const char *target)
{
    return cls == target || env.class_chain_has(o, target, 4);
}

bool near_hub_pos(const Vec3 &q, double x, double y, double z, double r2)
{
    const double dx = q.x - x;
    const double dy = q.y - y;
    const double dz = q.z - z;
    return dx * dx + dy * dy + dz * dz <= r2;
}

bool is_hub_autodoor(Env &env, Ref o)
{
    if (!env.valid(o))
        return false;
    const std::string cls = env.class_name(o);
    if (is_cls_or_child(env, o, cls, "BP_BunkerDoor_07_C"))
        return true;
    if (!is_cls_or_child(env, o, cls, "BP_BunkerDoor_06_C"))
        return false;
    Vec3 q;
    if (!env.location(o, q))
        return false;
    constexpr double kHubDoorR2 = 1500.0 * 1500.0;
    // Rookie Village (Sidorovich bunker) and NoonBase (Lodochka bunker) autodoors.
    return near_hub_pos(q, 442949.0, 654430.0, -2942.0, kHubDoorR2) ||
           near_hub_pos(q, 500030.0, 530220.0, 790.0, kHubDoorR2);
}

// A local tap attributes a door change to that door for this long.
constexpr double kDoorTapWindow = 4.0;
// A leaf that moved less than this between reads did not move.
constexpr double kDoorMoveDeg = 5.0;
// Two reads this close mean the leaf stopped swinging; give up waiting for that after kDoorSettleMax seconds.
constexpr double kDoorSettleDeg = 1.5;
constexpr double kDoorSettleMax = 8.0;
// Open-baseline tolerance: a door captured open stays open until it leaves this band around that pose.
constexpr double kDoorOpenDeg = 20.0;
// Four state changes of one door inside this window mean two writers are fighting over it.
constexpr double kDoorBreakerWindow = 10.0;
constexpr int kDoorBreakerFlips = 4;
// Doors that refuse an applied state, or flip untapped, this many times are treated as self-driven.
constexpr int kDoorRefuseTrip = 2;
constexpr int kDoorAutoTrip = 2;
constexpr double kDoorAutoWindow = 60.0;
// Doors re-read between full scans.
constexpr size_t kDoorFastCap = 64;

std::string key_of_pos(const Vec3 &q)
{
    return fmt("%.0f,%.0f,%.0f", q.x / 10, q.y / 10, q.z / 10);
}

bool dobj_hidden_of(Env &env, Ref o)
{
    bool h = false;
    if (env.prop_bool(o, "bHidden", h))
        return h;
    return env.call_bool(o, "IsHidden", h) && h;
}

bool is_watched_destruct(const DestructRow *e)
{
    return e && (!e->mesh_asset.empty() || e->kind == "physics" || e->kind == "explode" || e->phases > 1);
}

} // namespace

// Door-key view of one object list, built on the first lookup that wants it. `ents` keeps list order, which decides
// ties; `first` maps an exact key to its earliest entry. Locations are read once at build time.
struct KeyIndex
{
    struct Ent
    {
        Ref o;
        std::string key;
        std::string pre;
        long x = 0, y = 0, z = 0;
        bool parsed = false;
    };
    std::vector<Ent> ents;
    nola::StrMap<size_t> first;
    bool built = false;
    bool parts_done = false;
};

// One class list per tick, loaded only when a lookup actually needs it.
struct ListOnce
{
    std::vector<Ref> v;
    KeyIndex idx;
    bool loaded = false;
    const std::vector<Ref> &get(Env &env, const char *cls)
    {
        if (!loaded)
        {
            env.list_class(cls, v);
            loaded = true;
            ++g_worldListCalls;
            g_worldListEntries += v.size();
        }
        return v;
    }
};

namespace
{

std::vector<std::string> split(const std::string &s, char c)
{
    std::vector<std::string> r;
    size_t a = 0;
    for (;;)
    {
        size_t b = s.find(c, a);
        if (b == std::string::npos)
        {
            r.push_back(s.substr(a));
            break;
        }
        r.push_back(s.substr(a, b - a));
        a = b + 1;
    }
    return r;
}

std::vector<std::string> split_nonempty(const std::string &s, char c)
{
    std::vector<std::string> r;
    for (auto &p : split(s, c))
        if (!p.empty())
            r.push_back(p);
    return r;
}

std::string unescape(const std::string &s)
{
    std::string r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '\\' && i + 1 < s.size())
        {
            char n = s[i + 1];
            if (n == '\\')
            {
                r += '\\';
                ++i;
                continue;
            }
            if (n == 't')
            {
                r += '\t';
                ++i;
                continue;
            }
            if (n == 'r')
            {
                r += '\r';
                ++i;
                continue;
            }
            if (n == 'n')
            {
                r += '\n';
                ++i;
                continue;
            }
        }
        r += s[i];
    }
    return r;
}

bool all_of_set(const std::string &s, const char *set)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!std::strchr(set, c))
            return false;
    return true;
}

bool parse_long(const std::string &s, long &out)
{
    if (s.empty())
        return false;
    char *e = nullptr;
    out = std::strtol(s.c_str(), &e, 10);
    return e && *e == '\0';
}

// Signed decimal with an optional fraction, used by the #AA value fields.
bool parse_num(const std::string &s, double &out)
{
    if (s.empty())
        return false;
    char *e = nullptr;
    out = std::strtod(s.c_str(), &e);
    return e && *e == '\0' && std::isfinite(out);
}

struct TsvRow
{
    std::vector<std::string> keys;
    std::string t;
    std::string v;
};

bool read_tsv(const std::string &text, std::vector<TsvRow> &rows)
{
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line))
        return false;
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    auto hdr = split(line, '\t');
    if (hdr.size() < 3)
        return false;
    size_t depth = hdr.size() - 2;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        auto c = split(line, '\t');
        while (c.size() < depth + 2)
            c.push_back(std::string());
        TsvRow r;
        for (size_t i = 0; i < depth; ++i)
            if (!c[i].empty())
                r.keys.push_back(c[i]);
        r.t = c[depth];
        r.v = unescape(c[depth + 1]);
        rows.push_back(std::move(r));
    }
    return true;
}

std::string key_text(const std::string &cell)
{
    return cell.size() > 1 ? cell.substr(1) : std::string();
}

bool key_index(const std::string &cell, long &out)
{
    if (cell.empty() || cell[0] != 'i')
        return false;
    return parse_long(cell.substr(1), out);
}

double ang_diff(double a, double b)
{
    double d = std::fmod(a - b, 360.0);
    if (d < 0)
        d += 360.0;
    if (d > 180)
        d -= 360;
    return d;
}

double d2xy(const Vec3 &a, const Vec3 &b)
{
    return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y);
}

std::string name_of(const std::string &full)
{
    size_t sp = full.find(' ');
    if (sp == std::string::npos)
        return full;
    return full.substr(sp + 1);
}

std::string first_token(const std::string &full)
{
    size_t sp = full.find(' ');
    return sp == std::string::npos ? full : full.substr(0, sp);
}

// Wanderers (the self-moving balls) are pose-synced via #AN ;M and never "entered": their position is not a zone.
// What counts as a wanderer comes from the data (roaming rows, their native types) and from observed motion, see
// World::anom_roaming().
constexpr double kRoamDetectCm = 100.0;   // root travel between two scans that counts as moving
constexpr double kRoamGateBaseCm = 600.0; // pose-to-track gate: base plus growth per second since the last pose
constexpr double kRoamGateSecCm = 900.0;
constexpr double kRoamGateMaxAge = 3.0;
constexpr double kRoamActGateCm = 1500.0; // activation entry to track gate (the pose may be a second old)
constexpr double kRoamBindCm = 4000.0;    // farthest local actor a new track binds to
constexpr double kRoamTtl = 8.0;          // a track without poses this long is released
constexpr double kRoamExtrapSec = 0.5;    // dead-reckoning horizon past the last pose
constexpr double kRoamSnapCm = 400.0;     // pose error beyond which the local actor is teleported, not blended
constexpr double kRoamBlendPerSec = 12.0; // exponential blend rate toward the target pose
constexpr double kRoamSpeedCap = 1500.0;  // estimated speed cap, cm/s
constexpr double kRelayTtl = 6.0;         // the host's relay advertisement is trusted this long
constexpr double kRelayGapSec = 2.0;      // host: advertisement interval
constexpr double kHuntGapSec = 0.5;       // hunt target re-evaluation interval per wanderer

// Bubbles never run the Anomaly activation state machine; each bubble pops on its own and only the explosion
// Niagara marks the pop, so that effect is what both sides key on.
bool is_bubble_anom_cls(const std::string &cls)
{
    return cls.find("SoapBubble") != std::string::npos;
}

// Arch/Spline anomaly families. They are plain AActors (none inherit AAnomaly), so they are found by their
// Blueprint class name and mirrored through #AA with the state each family actually exposes.
struct ArchCls
{
    const char *name;
    char kind;
};
// Probe list: one engine class lookup per entry instead of a sweep of every placed actor (a 20k..50k actor world
// would miss streamed-in anomalies past any fixed cap and pay a full name read for each actor examined).
const ArchCls kArchCls[] = {
    {"BP_FireBreathArchiAnomaly_C", 'T'},     {"BP_BulbAnomaly_C", 'Q'},   {"BP_WaterElectroTornado_Spline_C", 'S'},
    {"BP_WaterTornado_Spline_C", 'S'},        {"BP_VortexAnomaly_C", 'S'}, {"BP_WanderingLightsArchiAnomaly_C", 'L'},
    {"BP_WanderingLightArchiAnomaly_C", 'L'}, {"BP_MistAnomaly_C", 'M'},
};
// Class-name stems accepted on the wire and in the class filter: the Blueprint variant plus the bare asset name.
// Matching is exact after the generated "_C" suffix is removed, so a world prop that merely contains "Bulb",
// "Mist" or "Vortex" (BP_LightBulb_C, BP_MistVolume_C, BP_VortexDecal_C) can never be routed as an anomaly.
struct ArchStem
{
    const char *name;
    char kind;
};
const ArchStem kArchStems[] = {
    {"BP_FireBreathArchiAnomaly", 'T'},
    {"FireBreathArchiAnomaly", 'T'},
    {"BP_BulbAnomaly", 'Q'},
    {"BulbAnomaly", 'Q'},
    {"BP_WaterElectroTornado_Spline", 'S'},
    {"WaterElectroTornado_Spline", 'S'},
    {"BP_WaterTornado_Spline", 'S'},
    {"WaterTornado_Spline", 'S'},
    {"BP_VortexAnomaly", 'S'},
    {"VortexAnomaly", 'S'},
    {"BP_WanderingLightsArchiAnomaly", 'L'},
    {"WanderingLightsArchiAnomaly", 'L'},
    {"BP_WanderingLightArchiAnomaly", 'L'},
    {"WanderingLightArchiAnomaly", 'L'},
    {"BP_MistAnomaly", 'M'},
    {"MistAnomaly", 'M'},
};

double arch_range(char kind)
{
    switch (kind)
    {
    case 'T':
        return 20000.0;
    case 'Q':
        return 15000.0;
    case 'S':
        return 25000.0;
    case 'L':
        return 15000.0;
    default:
        return 25000.0;
    }
}

// Spline phase carrier of a stationary-root spline actor (Water/Electric/Fire tornado). The actor root never leaves
// the spline origin; a child component is what travels, so that component is the mirrored phase.
constexpr double kArchChildMinOff2 = 5.0 * 5.0;  // farther than 5 cm from the root => it can carry the phase
constexpr double kArchSibNearOff2 = 50.0 * 50.0; // co-moving children stay within 50 cm of the primary
constexpr double kArchRootMoved2 = 5.0 * 5.0;    // the actor root itself travelled between samples
constexpr double kArchSamePos2 = 5.0 * 5.0;      // a component write closer than this is skipped
constexpr double kArchChildRetry = 10.0;         // re-run a failed follower discovery at this rate (s)

// Component names of the spline followers seen on the tornado anomalies. A positional match alone can pick up a
// static helper (audio, arrow) parked off the root, so a name hit outranks any pure distance hit, and a name that
// identifies the anomaly itself outranks a generic effect name.
int arch_comp_name_tier(const std::string &name)
{
    static constexpr const char *kStrong[] = {"Tornado", "Vortex"};
    for (const char *h : kStrong)
        if (name.find(h) != std::string::npos)
            return 2;
    static constexpr const char *kWeak[] = {"Particle", "Anomaly", "Sphere", "Collision", "Damage"};
    for (const char *h : kWeak)
        if (name.find(h) != std::string::npos)
            return 1;
    return 0;
}

double d2xyz(const Vec3 &a, const Vec3 &b)
{
    const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

// How long a local activation keeps us from re-forcing the same anomaly. AnomalyPrototypes.cfg gives Electro
// Cooldown=3.0 / Duration=0.1 / ActivationDelay=0.1, and the 110 ms OnActivationStateStarted ->
// OnActiveStateStarted gap in the playtest logs is exactly ActivationDelay. ForceActivateOnce issued inside the
// cooldown is only a deferred request (825..1998 ms), so its 100 ms effect always lands long after the peer's
// has ended (F4); inside this window we drop the request instead of presenting a stale zap.
constexpr double kAnomActiveHold = 1.5;
// A ;2 that follows our own ForceActivateOnce is the peer confirming the phase we already asked for.
constexpr double kAnomConfirmHold = 2.0;
// How long a peer-triggered anomaly keeps its activation tick opened. A request issued while the actor idles on a
// coarse tick grid otherwise waits for the next grid step, which is what made activations land 0..2000 ms late.
constexpr double kAnomWakeHold = 3.0;
// Re-activating a stopped IdleParticle more often than this only fights the engine's own state machine.
constexpr double kAnomMoveWakeGap = 2.0;
// A popped bubble is one event; the explosion effect stays active for about a second.
constexpr double kAnomBubbleGap = 0.5;
// A peer shot only pops a local bubble within this reach, and only after the peer's own pop had this long to arrive.
constexpr double kAnomShotPopRange = 10000.0;
constexpr double kAnomShotPopWait = 0.3;

std::string last_segment(const std::string &full)
{
    size_t p = full.find_last_of(".:");
    return p == std::string::npos ? full : full.substr(p + 1);
}

std::string dg_mesh_of(Env &env, Ref o, int &mesh_null)
{
    std::string m;
    MeshRead r = env.mesh_name(o, m);
    if (r == MeshRead::Ok)
        return m;
    if (r == MeshRead::NullMesh)
    {
        ++mesh_null;
        int n = mesh_null;
        if (n <= 10 || n % 100 == 0)
        {
            std::string tail = last_segment(env.full_name(o));
            env.log(fmt("world.meshsafe why=null_mesh prop=StaticMeshComponent.StaticMesh n=%d actor=%s", n,
                        tail.empty() ? "unknown" : lf_q(tail).c_str()));
        }
    }
    return std::string();
}

// True when the local player tapped this very actor within the tap window.
bool actor_tapped(Env &env, const WorldAux &aux, Ref o, double now)
{
    if (aux.ixtap_at.empty())
        return false;
    auto it = aux.ixtap_at.find(last_segment(env.full_name(o)));
    return it != aux.ixtap_at.end() && now - it->second <= kDoorTapWindow;
}

template <class V> void put_out(std::vector<V> &v, const std::string &key, V &&e)
{
    for (auto &x : v)
        if (x.key == key)
        {
            x = std::forward<V>(e);
            return;
        }
    v.push_back(std::forward<V>(e));
}

// Door/lock transition counter carried on O entries. Only a real state change or an ask/reply bumps it;
// re-sends keep the current value so a repeated state stays textually identical.
template <class DoorT> uint32_t door_tseq(DoorT &D, const std::string &k, bool bump)
{
    uint32_t &s = D.tseq[k];
    if (bump)
        ++s;
    return s;
}

// O wire entry: "<key>;<st>" or "<key>;<st>;<seq>" with a one-char state. The trailing seq is accepted on
// receive and otherwise ignored; it only makes a re-opened door's text unique for NetRel's 300 s dedupe.
bool o_parse(const std::string &ent, std::string &k, char &st)
{
    size_t a = ent.find(';');
    if (a == std::string::npos || a == 0 || a + 2 > ent.size())
        return false;
    if (a + 2 < ent.size() &&
        (ent[a + 2] != ';' || a + 3 == ent.size() || !all_of_set(ent.substr(a + 3), "0123456789")))
        return false;
    k = ent.substr(0, a);
    st = ent[a + 1];
    return all_of_set(k, "-0123456789,");
}

const char *kLeverPrefix = "BP_Lever";
const char *kHatchEvent =
    "BndEvt__BP_BunkerHatch_Valve_SingleClick_K2Node_ComponentBoundEvent_4_InteractSignature__DelegateSignature";

} // namespace

char arch_kind_of(const std::string &cls)
{
    std::string s = cls;
    if (s.size() > 3 && s.compare(s.size() - 2, 2, "_C") == 0)
        s.resize(s.size() - 2);
    for (const ArchStem &a : kArchStems)
        if (s == a.name)
            return a.kind;
    return 0;
}

bool load_destruct(Env &env, std::unordered_map<std::string, DestructRow> &out)
{
    std::string text;
    if (!env.read_data("s2u_destruct.tsv", text))
        return false;
    std::vector<TsvRow> rows;
    if (!read_tsv(text, rows))
        return false;
    for (auto &r : rows)
    {
        if (r.keys.size() < 2)
            continue;
        auto &d = out[key_text(r.keys[0])];
        std::string f = key_text(r.keys[1]);
        if (f == "k")
            d.kind = r.v;
        else if (f == "nm")
            d.mesh_asset = r.v;
        else if (f == "fx")
            d.fx = r.v;
        else if (f == "au")
            d.au = r.v;
        else if (f == "p")
        {
            long n = 1;
            parse_long(r.v, n);
            d.phases = (int)n;
        }
    }
    return true;
}

bool load_actions(Env &env, std::unordered_map<std::string, ActionRow> &out)
{
    std::string text;
    if (!env.read_data("s2u_actions.tsv", text))
        return false;
    std::vector<TsvRow> rows;
    if (!read_tsv(text, rows))
        return false;
    std::map<std::string, std::map<long, std::array<std::string, 4>>> clicks;
    for (auto &r : rows)
    {
        if (r.keys.size() < 2)
            continue;
        std::string cls = key_text(r.keys[0]);
        auto &a = out[cls];
        std::string f = key_text(r.keys[1]);
        if (r.keys.size() == 2)
        {
            if (f == "rule")
                a.rule = r.v;
            else if (f == "cc")
                a.cc = r.v;
            else if (f == "on")
                a.on = r.v;
            else if (f == "off")
                a.off = r.v;
        }
        else if (r.keys.size() == 4 && f == "click")
        {
            long i = 0, j = 0;
            if (!key_index(r.keys[2], i) || !key_index(r.keys[3], j) || j < 1 || j > 4)
                continue;
            clicks[cls][i][(size_t)(j - 1)] = r.v;
        }
    }
    for (auto &[cls, m] : clicks)
        for (auto &[i, c] : m)
            out[cls].click.push_back(ClickStep{c[0], c[1], c[2], c[3]});
    return true;
}

bool load_anomaly(Env &env, std::unordered_map<std::string, AnomalyRow> &out,
                  std::unordered_map<std::string, int> &tiers)
{
    std::string text;
    if (!env.read_data("s2u_anomaly.tsv", text))
        return false;
    std::vector<TsvRow> rows;
    if (!read_tsv(text, rows))
        return false;
    for (auto &r : rows)
    {
        if (r.keys.size() < 2)
            continue;
        std::string f = key_text(r.keys[1]);
        long n = 0;
        // Artifact tier rows share the file but are not anomaly classes.
        if (f == "tier")
        {
            if (parse_long(r.v, n))
                tiers[key_text(r.keys[0])] = (int)n;
            continue;
        }
        auto &a = out[key_text(r.keys[0])];
        if (f == "m")
        {
            parse_long(r.v, n);
            a.roam = n != 0;
        }
        else if (f == "as")
        {
            parse_long(r.v, n);
            a.slots = n != 0;
        }
        else if (f == "hd")
        {
            parse_long(r.v, n);
            a.hunt = (int)n;
        }
        else if (f == "cd")
        {
            parse_long(r.v, n);
            a.cd = (int)n;
        }
        else if (f == "h")
        {
            parse_long(r.v, n);
            a.h = (int)n;
        }
        else if (f == "r")
        {
            parse_long(r.v, n);
            a.r = (int)n;
        }
        else if (f == "n")
            a.n = r.v;
    }
    return true;
}

bool load_lockbrk(Env &env, std::unordered_map<std::string, std::string> &out)
{
    std::string text;
    if (!env.read_data("s2u_lockbrk.tsv", text))
        return false;
    std::vector<TsvRow> rows;
    if (!read_tsv(text, rows))
        return false;
    for (auto &r : rows)
    {
        if (r.keys.size() < 2 || key_text(r.keys[1]) != "brk")
            continue;
        out[key_text(r.keys[0])] = r.v;
    }
    return true;
}

bool load_tables(Env &env, Tables &t)
{
    t.have_destruct = load_destruct(env, t.destruct);
    t.have_actions = load_actions(env, t.actions);
    t.have_anomaly = load_anomaly(env, t.anomaly, t.artTier);
    for (const auto &[c, a] : t.anomaly)
        if (a.roam && !a.n.empty())
            t.roamBase.insert(a.n);
    t.have_lockbrk = load_lockbrk(env, t.lockbrk);
    return t.have_destruct && t.have_actions && t.have_anomaly;
}

std::string dump_tables(const Tables &t)
{
    std::vector<std::string> lines;
    for (auto &[m, d] : t.destruct)
        lines.push_back(fmt("destruct\t%s\t%s\t%s\t%d\t%s\t%s", m.c_str(), d.kind.c_str(), d.mesh_asset.c_str(),
                            d.phases, d.fx.c_str(), d.au.c_str()));
    for (auto &[c, a] : t.actions)
    {
        lines.push_back(fmt("action\t%s\t%s\t%s\t%s\t%s\t%d", c.c_str(), a.rule.c_str(), a.cc.c_str(), a.on.c_str(),
                            a.off.c_str(), (int)a.click.size()));
        int i = 0;
        for (auto &s : a.click)
            lines.push_back(fmt("click\t%s\t%d\t%s\t%s\t%s\t%s", c.c_str(), ++i, s.comp.c_str(), s.ev.c_str(),
                                s.fn.c_str(), s.tag.c_str()));
    }
    for (auto &[c, a] : t.anomaly)
        lines.push_back(fmt("anomaly\t%s\t%d\t%d\t%s\t%d", c.c_str(), a.cd, a.h, a.n.c_str(), a.r));
    std::sort(lines.begin(), lines.end());
    std::string out;
    for (auto &l : lines)
    {
        out += l;
        out += '\n';
    }
    return out;
}

World::World(Env &env) : env_(env)
{
    WorldAux aux;
    aux.env = &env_;
    aux.tab = &tab_;
    world_aux_map()[this] = std::move(aux);
}

World::~World()
{
    if (!WorldAuxStore::alive().load(std::memory_order_acquire))
        return;
    world_aux_map().erase(this);
}

void dobj_hook_notify(const World *w, bool armed, Ref actor)
{
    if (!w || !WorldAuxStore::alive().load(std::memory_order_acquire))
        return;
    auto &aux = aux_of(w);
    aux.dobj_hook_armed = armed;
    if (actor && aux.dobj_hook_ev.size() < 256 &&
        std::find(aux.dobj_hook_ev.begin(), aux.dobj_hook_ev.end(), actor) == aux.dobj_hook_ev.end())
        aux.dobj_hook_ev.push_back(actor);
}

void dobj_hook_pre(const World *w, Ref actor)
{
    if (!w || !WorldAuxStore::alive().load(std::memory_order_acquire))
        return;
    auto &aux = aux_of(w);
    aux.dobj_hook_armed = true;
    if (!actor || !aux.env)
        return;
    Env &env = *aux.env;
    if (env.flag("dobj", 0) != 1 || env.flag("dobjgen", 0) < 1)
        return;
    if (!env.valid(actor) || dobj_hidden_of(env, actor))
        return;
    const uint64_t rk = ref_key(actor);
    if (!aux.dobj_hook_pre.count(rk))
    {
        Vec3 q;
        if (env.location(actor, q))
        {
            std::string full = env.full_name(actor);
            std::string name = full.empty() ? full : name_of(full);
            if (!name.empty())
            {
                const_cast<World *>(w)->load();
                int dummy_null = 0;
                std::string ms = dg_mesh_of(env, actor, dummy_null);
                const DestructRow *e = nullptr;
                if (aux.tab && aux.tab->have_destruct && !ms.empty())
                {
                    auto t = aux.tab->destruct.find(ms);
                    if (t != aux.tab->destruct.end())
                        e = &t->second;
                }
                DobjHookPre pre;
                pre.ref = actor;
                pre.name = std::move(name);
                pre.key = key_of_pos(q);
                pre.loc = q;
                if (e && e->kind == "movable")
                    pre.movable = true;
                else if (is_watched_destruct(e))
                {
                    pre.watched = true;
                    pre.pre_p = -1;
                    int v = 0;
                    if (env.call_int(actor, "GetCurrentPhaseIndex", v))
                        pre.pre_p = v;
                    pre.pre_m = ms.empty() ? std::string("?") : std::move(ms);
                }
                if (aux.dobj_hook_pre.size() < 256)
                    aux.dobj_hook_pre[rk] = std::move(pre);
            }
        }
    }
    if (aux.dobj_hook_ev.size() < 256 &&
        std::find(aux.dobj_hook_ev.begin(), aux.dobj_hook_ev.end(), actor) == aux.dobj_hook_ev.end())
        aux.dobj_hook_ev.push_back(actor);
}

bool World::load()
{
    if (loaded_)
        return true;
    loaded_ = true;
    return load_tables(env_, tab_);
}

std::string World::key_of(const Vec3 &q) const
{
    return key_of_pos(q);
}

bool World::key_parts(const std::string &k, std::string &p, long &x, long &y, long &z) const
{
    size_t c2 = k.rfind(',');
    if (c2 == std::string::npos || c2 == 0)
        return false;
    size_t c1 = k.rfind(',', c2 - 1);
    if (c1 == std::string::npos || c1 == 0)
        return false;
    std::string zs = k.substr(c2 + 1), ys = k.substr(c1 + 1, c2 - c1 - 1);
    size_t xe = c1;
    size_t xs = xe;
    while (xs > 0 && std::isdigit((unsigned char)k[xs - 1]))
        --xs;
    if (xs == xe)
        return false;
    if (xs > 0 && k[xs - 1] == '-')
        --xs;
    std::string xstr = k.substr(xs, xe - xs);
    auto okint = [](const std::string &s) {
        size_t i = (!s.empty() && s[0] == '-') ? 1 : 0;
        if (i >= s.size())
            return false;
        for (; i < s.size(); ++i)
            if (!std::isdigit((unsigned char)s[i]))
                return false;
        return true;
    };
    if (!okint(xstr) || !okint(ys) || !okint(zs))
        return false;
    p = k.substr(0, xs);
    x = std::strtol(xstr.c_str(), nullptr, 10);
    y = std::strtol(ys.c_str(), nullptr, 10);
    z = std::strtol(zs.c_str(), nullptr, 10);
    return true;
}

bool World::key_close(const std::string &a, const std::string &b)
{
    if (a == b)
        return true;
    if (env_.flag("keyfix", 0) != 1)
        return false;
    std::string pa, pb;
    long ax, ay, az, bx, by, bz;
    if (!key_parts(a, pa, ax, ay, az) || !key_parts(b, pb, bx, by, bz))
        return false;
    if (pa != pb)
        return false;
    long t = (long)env_.flag("keytol", 1);
    return std::labs(ax - bx) <= t && std::labs(ay - by) <= t && std::labs(az - bz) <= t;
}

bool World::key_beyond(const std::string &k, const Vec3 &pos, double r2) const
{
    std::string p;
    long kx = 0, ky = 0, kz = 0;
    if (!key_parts(k, p, kx, ky, kz))
        return false;
    const double dx = kx * 10.0 - pos.x;
    const double dy = ky * 10.0 - pos.y;
    return (dx * dx + dy * dy) > r2;
}

Ref World::key_find(const std::vector<Ref> &objs, const std::string &k, KeyIndex *idx)
{
    if (idx)
    {
        if (!idx->built)
        {
            idx->built = true;
            idx->ents.reserve(objs.size());
            for (Ref o : objs)
            {
                if (!env_.valid(o))
                    continue;
                KeyIndex::Ent e;
                if (!door_key(o, e.key))
                    continue;
                e.o = o;
                idx->first.emplace(e.key, idx->ents.size());
                idx->ents.push_back(std::move(e));
            }
        }
        auto it = idx->first.find(k);
        if (it != idx->first.end())
            for (size_t i = it->second; i < idx->ents.size(); ++i)
            {
                const KeyIndex::Ent &e = idx->ents[i];
                if (e.key == k && env_.valid(e.o))
                    return e.o;
            }
        if (env_.flag("keyfix", 0) != 1)
            return Ref();
        std::string kp;
        long kx = 0, ky = 0, kz = 0;
        if (!key_parts(k, kp, kx, ky, kz))
            return Ref();
        if (!idx->parts_done)
        {
            idx->parts_done = true;
            for (KeyIndex::Ent &e : idx->ents)
                e.parsed = key_parts(e.key, e.pre, e.x, e.y, e.z);
        }
        const long t = (long)env_.flag("keytol", 1);
        Ref best;
        long bd = -1;
        for (const KeyIndex::Ent &e : idx->ents)
        {
            if (!e.parsed || e.pre != kp)
                continue;
            if (std::labs(e.x - kx) > t || std::labs(e.y - ky) > t || std::labs(e.z - kz) > t)
                continue;
            if (!env_.valid(e.o))
                continue;
            const long d = std::labs(e.x - kx) + std::labs(e.y - ky) + std::labs(e.z - kz);
            if (bd < 0 || d < bd)
            {
                best = e.o;
                bd = d;
            }
        }
        return best;
    }
    Ref best, exact;
    long bd = -1;
    // The close-match setup is only needed once an object's key differs from `k`.
    bool prepared = false;
    bool close_ok = false;
    long kx = 0, ky = 0, kz = 0;
    for (Ref o : objs)
    {
        if (exact)
            break;
        if (!env_.valid(o))
            continue;
        std::string ok2;
        if (!door_key(o, ok2))
            continue;
        if (ok2 == k)
        {
            exact = o;
            break;
        }
        if (!prepared)
        {
            prepared = true;
            std::string kp;
            close_ok = env_.flag("keyfix", 0) == 1 && key_parts(k, kp, kx, ky, kz);
        }
        if (close_ok && key_close(ok2, k))
        {
            std::string op;
            long ox, oy, oz;
            if (!key_parts(ok2, op, ox, oy, oz))
                continue;
            long d = std::labs(ox - kx) + std::labs(oy - ky) + std::labs(oz - kz);
            if (bd < 0 || d < bd)
            {
                best = o;
                bd = d;
            }
        }
    }
    return exact ? exact : best;
}

bool World::door_key(Ref o, std::string &k)
{
    Vec3 q;
    if (!env_.location(o, q))
        return false;
    k = key_of(q);
    return true;
}

bool World::door_leaf_yaw(Ref o, double &yaw)
{
    Ref c;
    if (!env_.prop_obj(o, "FirstLeafMeshComponent", c) || !env_.valid(c))
        return false;
    Vec3 r;
    if (!env_.call_vec(c, "K2_GetComponentRotation", r))
        return false;
    yaw = r.y;
    return true;
}

bool World::lock_on()
{
    return env_.flag("lockbrk", 1) == 1;
}

std::string World::brk_event(Ref o)
{
    std::string ev = env_.brk_event(o);
    if (!ev.empty())
        return ev;
    load();
    if (tab_.lockbrk.empty())
        return {};
    auto it = tab_.lockbrk.find(env_.class_name(o));
    return it == tab_.lockbrk.end() ? std::string() : it->second;
}

void World::lock_scan(Ref o, const std::string &k, double now)
{
    Door &D = door_;
    bool lk = false;
    if (!env_.call_bool(o, "IsLocked", lk))
        return;
    auto it = D.lseen.find(k);
    bool first = it == D.lseen.end();
    if (!first && it->second.locked == lk)
        return;
    char st = lk ? 'l' : 'u';
    auto ap = D.lapp.find(k);
    bool echo = ap != D.lapp.end() && ap->second == st;
    LockSeen &s = D.lseen[k];
    s.locked = lk;
    if (first)
    {
        if (lk && !env_.is_host() && !echo)
        {
            put_out(D.lout, k, OutEnt{k, true, now, door_tseq(D, k, true)});
            env_.log("world.doorlock_ask key=" + k);
            if (actor_tapped(env_, aux_of(this), o, now))
                env_.flush_out();
        }
        return;
    }
    s.chg = true;
    D.lapp[k] = st;
    if (echo)
        return;
    put_out(D.lout, k, OutEnt{k, lk, now, door_tseq(D, k, true)});
    aux_of(this).door_activeUntil = std::max(aux_of(this).door_activeUntil, now + 4.0);
    env_.log(fmt("world.doorlock_state key=%s locked=%d", k.c_str(), lk ? 1 : 0));
    if (actor_tapped(env_, aux_of(this), o, now))
        env_.flush_out();
}

void World::lock_receive(const std::string &k, char st, double now, ListOnce *list)
{
    Door &D = door_;
    bool ask = st == 'l' && env_.is_host();
    std::string sts(1, st);
    auto pit = D.lpend.find(k);
    bool has_pn = pit != D.lpend.end() && pit->second.st == sts;
    DoorPend pn = has_pn ? pit->second : DoorPend();
    if (has_pn && now - pn.at < (pn.n < 10 ? 2 : 10))
        return;
    if (!has_pn)
    {
        if (ask)
        {
            auto a = D.lans.find(k);
            if (a != D.lans.end() && now - a->second < env_.flag("doorhold", 6))
                return;
        }
        else
        {
            auto ap = D.lapp.find(k);
            if (ap != D.lapp.end() && ap->second == st)
                return;
        }
    }
    std::vector<Ref> local;
    const std::vector<Ref> *doors = list ? &list->get(env_, "DoorView") : nullptr;
    if (!doors)
    {
        env_.list_class("DoorView", local);
        doors = &local;
        ++g_worldListCalls;
        g_worldListEntries += local.size();
    }
    Ref hit = key_find(*doors, k, list ? &list->idx : nullptr);
    bool cur = false;
    if (!hit || !env_.call_bool(hit, "IsLocked", cur))
    {
        int n = pn.n + 1;
        if (n == 1)
            env_.log("world.doorlock_miss why=not_found pending=1 key=" + k);
        if (n > 200)
        {
            D.lpend.erase(k);
            if (ask)
                D.lans[k] = now;
            else
                D.lapp[k] = st;
            env_.log("world.doorlock_giveup why=not_found key=" + k);
        }
        else
            D.lpend[k] = DoorPend{sts, now, n};
        return;
    }
    D.lpend.erase(k);
    std::string lk = k;
    door_key(hit, lk);
    if (ask)
    {
        D.lans[k] = now;
        if (!cur)
        {
            put_out(D.lout, lk, OutEnt{lk, false, now, door_tseq(D, lk, true)});
            env_.log("world.doorlock_reply act=resend_unlocked key=" + k);
        }
        return;
    }
    bool want = st == 'l';
    D.lapp[k] = st;
    D.lapp[lk] = st;
    if (cur == want)
        return;
    bool ok = env_.call(hit, want ? "LockDoor" : "UnlockDoor", {});
    bool nl = cur;
    bool have = env_.call_bool(hit, "IsLocked", nl);
    aux_of(this).door_activeUntil = std::max(aux_of(this).door_activeUntil, now + 4.0);
    env_.log(fmt("world.doorlock_apply ok=%d act=%s key=%s locked=%s", ok ? 1 : 0, want ? "lock" : "unlock", k.c_str(),
                 have ? (nl ? "1" : "0") : "nil"));
}

void World::frame()
{
    dobj_tick();
    anom_frame_rx();
    aa_frame_rx();
}

void World::tick100()
{
    door_tick();
    ien_tick();
    anom_tick();
    if (env_.flag("anomsync", 0) == 1)
        arch_tick(env_.now());
}

void World::door_tick()
{
    if (env_.flag("doors", 1) != 1)
        return;
    Door &D = door_;
    ListOnce doorsOnce;
    Vec3 lpos;
    int64_t pid = 0;
    if (!env_.local_pawn(lpos, pid))
        return;
    double now = env_.now();
    auto &aux = aux_of(this);
    aux.door_pos = lpos;
    aux.door_hasPos = true;
    {
        std::string gkey;
        bool gopen = true;
        if (env_.gate(gkey, gopen))
        {
            if (aux.door_wkey && *aux.door_wkey != gkey)
            {
                env_.log("world.door_reset why=pawn_changed");
                door_reset(D, vm_o_);
                aux.door_hasScanPos = false;
                aux.door_activeUntil = now + 4.0;
            }
            aux.door_wkey = gkey;
        }
        std::string lvl;
        if (env_.level_name(lvl))
        {
            if (aux.door_level && *aux.door_level != lvl)
            {
                door_reset(D, vm_o_);
                aux.door_hasScanPos = false;
                aux.door_activeUntil = now + 4.0;
                env_.log("world.door_reset why=level_changed level=" + lf_q(lvl.substr(0, 60)));
            }
            aux.door_level = lvl;
        }
    }
    bool dfix = env_.flag("doorfix", 1) != 0;
    bool host = env_.is_host();
    if (env_.flag("doorre", 0) == 1)
    {
        if (host)
        {
            std::string nl;
            if ((mc_on() ? rem_union("N", nl) : env_.remote("N", nl)) && (!D.nl || *D.nl != nl))
            {
                if (D.nl)
                    D.sess = -1;
                D.nl = nl;
            }
        }
        else if (!D.pw || *D.pw != pid)
        {
            if (D.pw)
            {
                D.applied.clear();
                D.seen.clear();
                D.pend.clear();
                D.lseen.clear();
                D.lapp.clear();
                D.lpend.clear();
                D.lans.clear();
                D.list_at = 0;
                aux.door_hasScanPos = false;
                aux.door_activeUntil = now + 4.0;
                env_.log("world.door_reset why=new_pawn");
            }
            D.pw = pid;
        }
    }
    if (dfix && host)
    {
        int sn = mc_on() ? sessions_all() : env_.peer_sessions();
        if (!D.sess || *D.sess != sn)
        {
            if (D.sess)
            {
                const double dr = env_.flag("doorr", 4500);
                const double r2 = dr * dr;
                const bool prune_far = env_.flag("doorrot", 0) == 1;
                int c = 0;
                for (auto &[k, e] : D.seen)
                {
                    if (prune_far && key_beyond(k, lpos, r2))
                    {
                        e.chg = false;
                        continue;
                    }
                    if (e.open || e.chg)
                    {
                        put_out(D.out, k, OutEnt{k, e.open, now, door_tseq(D, k, false)});
                        ++c;
                    }
                }
                if (c > 0)
                    env_.log(fmt("world.door_resend sid=%d count=%d", sn, c));
                int lc = 0;
                if (lock_on())
                    for (auto &[k, e] : D.lseen)
                    {
                        if (prune_far && key_beyond(k, lpos, r2))
                        {
                            e.chg = false;
                            continue;
                        }
                        if (e.chg)
                        {
                            put_out(D.lout, k, OutEnt{k, e.locked, now, door_tseq(D, k, false)});
                            ++lc;
                        }
                    }
                if (lc > 0)
                    env_.log(fmt("world.doorlock_resend sid=%d count=%d", sn, lc));
                aux.door_activeUntil = std::max(aux.door_activeUntil, now + 4.0);
            }
            D.sess = sn;
        }
    }
    std::vector<std::pair<std::string, std::string>> ents;
    nola::StrSet have;
    std::vector<std::pair<std::string, char>> lents;
    nola::StrSet lhave;
    bool lon = lock_on();
    std::string rem;
    if (mc_on() ? rem_merge("O", rem, vm_o_, true) : env_.remote("O", rem))
        for (auto &ent : split_nonempty(rem, '|'))
        {
            std::string k;
            char st = 0;
            if (!o_parse(ent, k, st))
                continue;
            if (st == 'u' || st == 'l')
            {
                if (lon)
                {
                    lents.push_back({k, st});
                    lhave.insert(k + st);
                }
                continue;
            }
            if (st != '0' && st != '1')
                continue;
            ents.push_back({k, std::string(1, st)});
            have.insert(k);
        }
    if (lon)
    {
        for (auto &[k, p] : D.lpend)
            if (!p.st.empty() && !lhave.count(k + p.st[0]))
                lents.push_back({k, p.st[0]});
        for (auto &[k, st] : lents)
            lock_receive(k, st, now, &doorsOnce);
    }
    if (dfix)
        for (auto &[k, p] : D.pend)
            if (!have.count(k))
                ents.push_back({k, p.st});
    for (auto &e2 : ents)
    {
        const std::string &k = e2.first;
        const std::string &st = e2.second;
        auto pit = D.pend.find(k);
        bool has_pn = pit != D.pend.end();
        DoorPend pn = has_pn ? pit->second : DoorPend();
        auto ap = D.applied.find(k);
        if (ap != D.applied.end() && ap->second == st)
        {
            if (has_pn)
                D.pend.erase(k);
            continue;
        }
        double lim = (has_pn ? (pn.n < 10 ? 2 : 10) : 0);
        if (has_pn && pn.st == st && now - pn.at < lim)
            continue;
        if (env_.flag("doorrot", 0) == 1 && !host)
        {
            bool fresh_local = false;
            for (const auto &oe : D.out)
            {
                if ((oe.key == k || key_close(oe.key, k)) && now - oe.at < 2.0 && (oe.open ? "1" : "0") != st)
                {
                    fresh_local = true;
                    break;
                }
            }
            if (fresh_local)
                continue;
        }
        if (!dfix)
            D.applied[k] = st;
        Ref hit = key_find(doorsOnce.get(env_, "DoorView"), k, &doorsOnce.idx);
        if (hit)
        {
            D.applied[k] = st;
            D.pend.erase(k);
            std::string lk = k;
            door_key(hit, lk);
            if (lk != k)
            {
                D.applied[lk] = st;
                env_.log("world.keyfix kind=door key=" + k + " local_key=" + lk);
            }
            if (is_hub_autodoor(env_, hit) || D.muted.count(lk))
                continue;
            const bool want_open = st == "1";
            auto s0 = D.seen.find(lk);
            if (s0 != D.seen.end() && s0->second.open != want_open && door_flip_trips(s0->second, now))
            {
                door_mute(lk, now, s0->second);
                continue;
            }
            double pre_yaw = 0;
            const bool pre_ok = door_leaf_yaw(hit, pre_yaw);
            bool ok = env_.call(hit, want_open ? "ForceOpenDoor" : "ForceCloseDoor", {});
            if (s0 != D.seen.end())
            {
                s0->second.open = want_open;
                s0->second.chg = true;
                s0->second.quiet_until = now + 2.0;
            }
            else
            {
                DoorSeen ns;
                ns.y0 = 0;
                ns.open = want_open;
                ns.chg = true;
                ns.quiet_until = now + 2.0;
                ns.has_y0 = false;
                ns.y0_open = false;
                D.seen[lk] = ns;
                nola::diag::note("door|y0defer|" + lk, "defer", now,
                                 [&] { return fmt("world.door_y0 act=defer key=%s wait_s=2.0", lk.c_str()); });
                if (env_.flag("doorrot", 0) != 0)
                {
                    if (now - D.defer_log_at >= 2.0)
                    {
                        int sup = D.defer_log_sup;
                        D.defer_log_at = now;
                        D.defer_log_sup = 0;
                        std::string supStr = sup > 0 ? fmt(" sup=%d", sup) : std::string();
                        env_.log(fmt("world.door_y0 act=defer key=%s wait_s=2.0%s", lk.c_str(), supStr.c_str()));
                    }
                    else
                    {
                        ++D.defer_log_sup;
                    }
                }
            }
            DoorSeen &sv = D.seen[lk];
            sv.verify = true;
            sv.tgt_open = want_open;
            sv.pre_valid = pre_ok;
            sv.pre_yaw = pre_yaw;
            sv.verify_until = sv.quiet_until + kDoorSettleMax;
            sv.settle_n = 0;
            aux.door_activeUntil = std::max(aux.door_activeUntil, now + 4.0);
            env_.log(fmt("world.door_apply ok=%d act=%s key=%s", ok ? 1 : 0, st == "1" ? "open" : "close", k.c_str()));
        }
        else if (dfix)
        {
            int n = ((has_pn && pn.st == st) ? pn.n : 0) + 1;
            if (n == 1)
                env_.log("world.door_miss why=not_found pending=1 key=" + k);
            if (n > 200)
            {
                D.pend.erase(k);
                D.applied[k] = st;
                env_.log("world.door_giveup why=not_found key=" + k);
            }
            else
            {
                DoorPend np;
                np.st = st;
                np.at = now;
                np.n = n;
                D.pend[k] = np;
            }
        }
        else
            env_.log("world.door_miss why=not_found pending=0 key=" + k);
    }
    const double base_period = env_.flag("doorsec", 1);
    bool moved_far = !aux.door_hasScanPos;
    if (!moved_far)
    {
        const double dx = lpos.x - aux.door_scanX;
        const double dy = lpos.y - aux.door_scanY;
        const double dz = lpos.z - aux.door_scanZ;
        moved_far = (dx * dx + dy * dy + dz * dz) >= 1000.0 * 1000.0;
    }
    bool verifying = false;
    {
        const double vr = env_.flag("doorr", 4500);
        for (const auto &[k, s] : D.seen)
        {
            if (s.verify && !key_beyond(k, lpos, vr * vr))
            {
                verifying = true;
                break;
            }
        }
    }
    const bool active = (D.list_at == 0) || verifying || !D.pend.empty() || !D.lpend.empty() || !D.out.empty() ||
                        !D.lout.empty() || (now < aux.door_activeUntil);
    double period = base_period;
    if (!moved_far && !active)
    {
        const double idle_sec = host ? 2.5 : 3.0;
        if (period < idle_sec)
            period = idle_sec;
    }
    const bool due = aux.door_forceScan || (D.list_at == 0 && !aux.door_hasScanPos) || (now - D.list_at >= period) ||
                     (moved_far && aux.door_hasScanPos);
    if (!due)
    {
        door_fast(now);
        return;
    }
    aux.door_forceScan = false;
    if (!aux.door_hasScanPos || moved_far)
        aux.door_activeUntil = std::max(aux.door_activeUntil, now + 4.0);
    aux.door_hasScanPos = true;
    aux.door_scanX = lpos.x;
    aux.door_scanY = lpos.y;
    aux.door_scanZ = lpos.z;
    D.list_at = now;
    D.fast_at = now;
    double dr = env_.flag("doorr", 4500);
    double r2 = dr * dr;
    const bool fast_on = env_.flag("doorfast", 1) == 1;
    const double fr = env_.flag("doorfr", 1500);
    const double fr2 = fr * fr;
    D.nearby.clear();
    const std::vector<Ref> &doors = doorsOnce.get(env_, "DoorView");
    for (Ref o : doors)
    {
        if (!env_.valid(o))
            continue;
        Vec3 q;
        if (!env_.location(o, q))
            continue;
        const double d2 = d2xy(q, lpos);
        if (d2 > r2)
            continue;
        std::string k = key_of(q);
        if (lon)
            lock_scan(o, k, now);
        if (is_hub_autodoor(env_, o))
            continue;
        double y;
        if (!door_leaf_yaw(o, y))
            continue;
        door_leaf(o, k, y, now, false);
        if (fast_on && d2 <= fr2 && !D.muted.count(k))
            D.nearby.push_back(NearDoor{o, std::move(k), d2});
    }
    if (D.nearby.size() > kDoorFastCap)
    {
        std::nth_element(D.nearby.begin(), D.nearby.begin() + (std::ptrdiff_t)kDoorFastCap, D.nearby.end(),
                         [](const NearDoor &a, const NearDoor &b) { return a.d2 < b.d2; });
        D.nearby.resize(kDoorFastCap);
    }
    for (auto it = D.seen.begin(); it != D.seen.end();)
    {
        if (key_beyond(it->first, lpos, r2))
        {
            it->second.chg = false;
            if (!it->second.open && it->second.has_y0)
            {
                it = D.seen.erase(it);
                continue;
            }
        }
        ++it;
    }
    for (auto &[k, e] : D.lseen)
    {
        if (key_beyond(k, lpos, r2))
            e.chg = false;
    }
}

bool World::door_flip_trips(DoorSeen &s, double now)
{
    if (s.flip_n >= kDoorBreakerFlips - 1)
    {
        // flip_at keeps the latest kDoorBreakerFlips - 1 changes; the oldest is the one this change must beat.
        if (now - s.flip_at[0] <= kDoorBreakerWindow)
            return true;
    }
    if (s.flip_n < kDoorBreakerFlips - 1)
        s.flip_at[s.flip_n++] = now;
    else
    {
        for (int i = 0; i + 1 < kDoorBreakerFlips - 1; ++i)
            s.flip_at[i] = s.flip_at[i + 1];
        s.flip_at[kDoorBreakerFlips - 2] = now;
    }
    return false;
}

void World::door_mute(const std::string &k, double now, const DoorSeen &s)
{
    door_.muted.insert(k);
    env_.log(nola::LogLevel::Warn,
             fmt("world.door_breaker key=%s flips=%d window_s=%.0f act=mute open=%d span_s=%.1f", k.c_str(),
                 kDoorBreakerFlips, kDoorBreakerWindow, s.open ? 1 : 0, now - s.flip_at[0]));
}

void World::door_fast(double now)
{
    Door &D = door_;
    if (D.nearby.empty() || env_.flag("doorfast", 1) != 1)
        return;
    if (now - D.fast_at < env_.flag("doorfsec", 0.1))
        return;
    D.fast_at = now;
    for (const NearDoor &n : D.nearby)
    {
        double y;
        if (!env_.valid(n.o) || !door_leaf_yaw(n.o, y))
            continue;
        ++D.fast_reads;
        door_leaf(n.o, n.k, y, now, true);
    }
}

void World::door_leaf(Ref o, const std::string &k, double y, double now, bool fast)
{
    Door &D = door_;
    auto &aux = aux_of(this);
    if (D.muted.count(k))
        return;
    auto sit = D.seen.find(k);
    if (sit == D.seen.end())
    {
        if (fast)
            return;
        DoorSeen ns;
        ns.y0 = y;
        ns.open = false;
        ns.has_y0 = true;
        ns.y0_open = false;
        ns.name = last_segment(env_.full_name(o));
        D.seen[k] = ns;
        return;
    }
    DoorSeen &s = sit->second;
    if (s.name.empty())
        s.name = last_segment(env_.full_name(o));
    if (now < s.quiet_until)
        return;
    // Closed-baseline side uses the tight `doorang` band so a slightly ajar door reads open; an open baseline keeps
    // the wide band so a wobble around the captured open pose does not read closed.
    const auto open_of = [&](double yy) {
        const double d = std::fabs(ang_diff(yy, s.y0));
        return s.y0_open ? d <= kDoorOpenDeg : d > env_.flag("doorang", 8);
    };
    if (s.verify)
    {
        if (fast)
            return;
        const bool unread = s.settle_n == 0;
        const bool settled = !unread && std::fabs(ang_diff(y, s.settle_yaw)) <= kDoorSettleDeg;
        s.settle_yaw = y;
        s.settle_n = 1;
        if (!settled && now < s.verify_until)
            return;
        s.verify = false;
        // A door nobody read during its settle window (out of range, level streamed out) has no usable pre-command
        // pose any more.
        const bool usable = s.pre_valid && !(unread && now > s.verify_until);
        const bool moved = usable && std::fabs(ang_diff(y, s.pre_yaw)) > kDoorMoveDeg;
        if (!s.has_y0)
        {
            // Door first met through a remote apply: the pose before the command is its rest pose when the leaf
            // moved on open; otherwise the settled pose is the baseline.
            if (s.tgt_open && moved)
            {
                s.y0 = s.pre_yaw;
                s.y0_open = false;
            }
            else
            {
                s.y0 = y;
                s.y0_open = s.tgt_open;
            }
            s.has_y0 = true;
            aux.door_activeUntil = std::max(aux.door_activeUntil, now + 4.0);
            nola::diag::note("door|y0defer|" + k, "captured", now,
                             [&] { return fmt("world.door_y0 act=captured key=%s yaw=%.0f", k.c_str(), y); });
            if (env_.flag("doorrot", 0) != 0)
            {
                if (now - D.defer_log_at >= 2.0)
                {
                    int sup = D.defer_log_sup;
                    D.defer_log_at = now;
                    D.defer_log_sup = 0;
                    std::string supStr = sup > 0 ? fmt(" sup=%d", sup) : std::string();
                    env_.log(fmt("world.door_y0 act=captured key=%s yaw=%.0f%s", k.c_str(), y, supStr.c_str()));
                }
                else
                {
                    ++D.defer_log_sup;
                }
            }
            return;
        }
        if (!usable)
            return;
        const bool derived = open_of(y);
        if (derived == s.tgt_open)
        {
            // Only a leaf that actually moved proves the door obeys; a door already in the target state says nothing.
            if (moved)
                s.refused = 0;
            return;
        }
        if (moved)
        {
            // The command moved the leaf but the old baseline reads the new rest pose as the other state: the
            // baseline was captured while the door was in the wrong pose. Re-baseline from the settled pose.
            const double from = s.y0;
            s.y0 = s.tgt_open ? s.pre_yaw : y;
            s.y0_open = false;
            s.refused = 0;
            env_.log(fmt("world.door_rebase key=%s act=%s y0_from=%.0f y0_to=%.0f yaw=%.0f", k.c_str(),
                         s.tgt_open ? "open" : "close", from, s.y0, y));
            return;
        }
        // The leaf did not follow the command: something else owns this door. Keep its real state, send nothing.
        s.open = derived;
        ++s.refused;
        env_.log(fmt("world.door_refused key=%s want=%d yaw=%.0f n=%d", k.c_str(), s.tgt_open ? 1 : 0, y, s.refused));
        if (s.refused >= kDoorRefuseTrip && D.autod.insert(k).second)
            env_.log(fmt("world.door_auto key=%s why=refused cls=%s", k.c_str(), lf_q(env_.class_name(o)).c_str()));
        return;
    }
    const bool open = open_of(y);
    // The fast path reports closed->open edges only; the full scan owns every other transition.
    if (open == s.open || (fast && !open))
        return;
    if (door_flip_trips(s, now))
    {
        door_mute(k, now, s);
        return;
    }
    const bool tapped = actor_tapped(env_, aux, o, now);
    s.open = open;
    if (tapped)
        ++aux.ixtap_door_n;
    else if (aux.ixtap_door_n == 0 && aux.ixtap_n > 0 && now - aux.ixtap_last <= kDoorTapWindow &&
             !aux.ixtap_nomatch_logged)
    {
        aux.ixtap_nomatch_logged = true;
        env_.log(fmt("world.door_tap_match ok=0 key=%s taps=%llu", k.c_str(), (unsigned long long)aux.ixtap_n));
    }
    if (!tapped && aux.ixtap_door_n > 0)
    {
        if (now - s.untapped_first > kDoorAutoWindow)
        {
            s.untapped_first = now;
            s.untapped_n = 0;
        }
        if (++s.untapped_n >= kDoorAutoTrip && D.autod.insert(k).second)
            env_.log(fmt("world.door_auto key=%s why=untapped_flips n=%d window_s=%.0f cls=%s", k.c_str(), s.untapped_n,
                         kDoorAutoWindow, lf_q(env_.class_name(o)).c_str()));
    }
    if (!tapped && !env_.is_host() && D.autod.count(k))
    {
        env_.log(fmt("world.door_state key=%s open=%d y0=%.0f yaw=%.0f tx=0 why=self_driven", k.c_str(), open ? 1 : 0,
                     s.y0, y));
        return;
    }
    s.chg = true;
    put_out(D.out, k, OutEnt{k, open, now, door_tseq(D, k, true)});
    D.applied[k] = open ? "1" : "0";
    D.pend.erase(k);
    aux.door_activeUntil = std::max(aux.door_activeUntil, now + 4.0);
    env_.log(fmt("world.door_state key=%s open=%d y0=%.0f yaw=%.0f", k.c_str(), open ? 1 : 0, s.y0, y));
    // Until a tap has matched a door by name, any tap opens the old window: a door changing within it goes out at
    // once, so a client's own doors still sync promptly when tap names never match.
    const bool tap_window = aux.ixtap_door_n == 0 && aux.ixtap_n > 0 && now - aux.ixtap_last <= kDoorTapWindow;
    // A tap that named no door we know may still have caused this one (a switch, a lever, an NPC): flush for
    // it too, but only inside that tap's own window.
    const bool unmatched_tap = now - aux.ixtap_unmatched <= kDoorTapWindow;
    if (tapped || tap_window || unmatched_tap)
        env_.flush_out();
}

std::string World::out_o()
{
    double now = env_.now();
    double hold = env_.flag("doorhold", 6);
    std::string t;
    std::vector<OutEnt> keep;
    for (auto &e : door_.out)
    {
        if (now - e.at < hold)
        {
            if (!t.empty())
                t += '|';
            t += e.key + ";" + (e.open ? "1" : "0") + ";" + std::to_string(e.seq);
            keep.push_back(e);
        }
    }
    door_.out = std::move(keep);
    std::vector<OutEnt> lkeep;
    for (auto &e : door_.lout)
    {
        if (now - e.at < hold)
        {
            if (!t.empty())
                t += '|';
            t += e.key + ";" + (e.open ? "l" : "u") + ";" + std::to_string(e.seq);
            lkeep.push_back(e);
        }
    }
    door_.lout = std::move(lkeep);
    if (env_.flag("doorrot", 0) == 1 && env_.is_host())
    {
        auto &aux = aux_of(this);
        Vec3 lpos{};
        bool have_pos = aux.door_hasPos;
        if (have_pos)
            lpos = aux.door_pos;
        else
        {
            int64_t pid = 0;
            have_pos = env_.local_pawn(lpos, pid);
        }
        const double dr = env_.flag("doorr", 4500);
        const double r2 = dr * dr;
        std::vector<std::string> pool;
        pool.reserve(door_.seen.size() + door_.lseen.size());
        for (auto &[k, e] : door_.seen)
        {
            if (have_pos && key_beyond(k, lpos, r2))
            {
                e.chg = false;
                continue;
            }
            if (!e.open && !e.chg)
                continue;
            bool in_out = false;
            for (const auto &oe : door_.out)
                if (oe.key == k)
                {
                    in_out = true;
                    break;
                }
            if (!in_out)
                pool.push_back(k + ";" + (e.open ? "1" : "0") + ";" + std::to_string(door_tseq(door_, k, false)));
        }
        if (lock_on())
        {
            for (auto &[k, e] : door_.lseen)
            {
                if (have_pos && key_beyond(k, lpos, r2))
                {
                    e.chg = false;
                    continue;
                }
                if (!e.chg)
                    continue;
                bool in_out = false;
                for (const auto &oe : door_.lout)
                    if (oe.key == k)
                    {
                        in_out = true;
                        break;
                    }
                if (!in_out)
                    pool.push_back(k + ";" + (e.locked ? "l" : "u") + ";" + std::to_string(door_tseq(door_, k, false)));
            }
        }
        const int n_pool = (int)pool.size();
        if (n_pool > 0)
        {
            constexpr int kDoorRotBatch = 4;
            const int n = std::min(n_pool, kDoorRotBatch);
            bool advanced = false;
            if (now - door_.rot_at >= 2.0)
            {
                door_.rot_at = now;
                door_.rot = (door_.rot + n) % n_pool;
                advanced = true;
            }
            else if (door_.rot >= n_pool)
            {
                door_.rot = 0;
            }
            for (int i = 0; i < n; ++i)
            {
                if (!t.empty())
                    t += '|';
                t += pool[(size_t)((door_.rot + i) % n_pool)];
            }
            if (advanced)
            {
                nola::diag::note("door|rot", "emit", now,
                                 [&] { return fmt("world.door_rot emit=%d pool=%d idx=%d", n, n_pool, door_.rot); });
                if (now - door_.rot_log_at >= 30.0)
                {
                    int sup = door_.rot_log_sup;
                    door_.rot_log_at = now;
                    door_.rot_log_sup = 0;
                    std::string supStr = sup > 0 ? fmt(" sup=%d", sup) : std::string();
                    env_.log(fmt("world.door_rot emit=%d pool=%d idx=%d%s", n, n_pool, door_.rot, supStr.c_str()));
                }
                else
                {
                    ++door_.rot_log_sup;
                }
            }
        }
    }
    if (t.empty())
        return std::string();
    return "#O:" + t;
}

void World::dobj_reset()
{
    Dobj &B = dobj_;
    B.broken.clear();
    B.broken_local.clear();
    B.pending.clear();
    B.pend_at = -1e9;
    B.seen.clear();
    B.miss.clear();
    B.out.clear();
    B.cls.clear();
    B.home.clear();
    B.sigs.clear();
    B.quiet.clear();
    B.pend.clear();
    B.mine.clear();
    B.last_z.clear();
    B.crate_log_at = -1e9;
    B.crate_log_sup = 0;
    for (const std::string &k : B.restored_broken)
    {
        B.broken.insert(k);
        B.mine.push_back(k);
    }
    auto &aux = aux_of(this);
    aux.dobj_cache.clear();
    aux.dobj_hasScanPos = false;
    aux.dobj_scanX = aux.dobj_scanY = aux.dobj_scanZ = 0;
    aux.dobj_activeUntil = -1e9;
    if (B.init)
    {
        aux.dobj_hook_ev.clear();
        aux.dobj_hook_pre.clear();
    }
}

std::string World::dg_name(Ref o)
{
    std::string f = env_.full_name(o);
    if (f.empty())
        return f;
    return name_of(f);
}

std::string World::dg_mesh(Ref o)
{
    return dg_mesh_of(env_, o, dobj_.mesh_null);
}

void World::dg_sig(Ref o, int &p, std::string &m)
{
    p = -1;
    int v = 0;
    if (env_.call_int(o, "GetCurrentPhaseIndex", v))
        p = v;
    m = dg_mesh(o);
    if (m.empty())
        m = "?";
}

World::DCls World::dg_info(Ref o, const std::string &name)
{
    auto it = dobj_.cls.find(name);
    if (it != dobj_.cls.end())
        return it->second;
    std::string ms = dg_mesh(o);
    const DestructRow *e = nullptr;
    if (tab_.have_destruct && !ms.empty())
    {
        auto t = tab_.destruct.find(ms);
        if (t != tab_.destruct.end())
            e = &t->second;
    }
    DCls c;
    c.k = e ? e->kind : "?";
    c.e = e;
    if (is_watched_destruct(e))
        c.w = true;
    bool safe = env_.flag("meshsafe", 1) == 1;
    if (!ms.empty() || !safe)
    {
        dobj_.cls[name] = c;
    }
    return c;
}

std::string World::dobj_hide(Ref o)
{
    bool ok = env_.call(o, "SetActorHiddenInGame", {Arg::boolean(true)}) &&
              env_.call(o, "SetActorEnableCollision", {Arg::boolean(false)});
    return fmt("act=hide act_ok=%d", ok ? 1 : 0);
}

bool World::dobj_hidden(Ref o)
{
    return dobj_hidden_of(env_, o);
}

std::string World::dg_replay(Ref o, const DCls &c, std::optional<int> ph, double now)
{
    static const DestructRow none;
    const DestructRow &e = c.e ? *c.e : none;
    std::vector<std::string> r;
    Dobj &B = dobj_;
    if (now - B.fx_at >= 1)
    {
        B.fx_at = now;
        B.fx_n = 0;
    }
    if (B.fx_n < (int)env_.flag("dobjfxmax", 4))
    {
        ++B.fx_n;
        if (!e.fx.empty())
        {
            Ref ns = env_.asset(e.fx.c_str());
            if (ns && env_.spawn_fx(o, ns))
                r.push_back("vfx=1");
        }
        if (!e.au.empty())
        {
            Ref ev = env_.asset(e.au.c_str());
            if (ev && env_.play_sound(o, ev))
                r.push_back("sfx=1");
        }
    }
    const bool loot_crate = (c.e && c.e->phases > 1);
    const std::string &k = c.k;
    if (loot_crate || (!ph && (k == "destroy" || k == "fx" || k == "?")))
        r.push_back(dobj_hide(o));
    else if (!e.mesh_asset.empty())
    {
        bool ok = false;
        Ref comp, mesh = env_.asset(e.mesh_asset.c_str());
        if (mesh && env_.prop_obj(o, "StaticMeshComponent", comp) && env_.valid(comp))
            ok = env_.call(comp, "SetStaticMesh", {Arg::object(mesh)});
        r.push_back(fmt("act=mesh act_ok=%d", ok ? 1 : 0));
    }
    else if (k == "physics")
    {
        bool ok = false;
        Ref comp;
        if (env_.prop_obj(o, "StaticMeshComponent", comp) && env_.valid(comp))
            ok = env_.call(comp, "SetSimulatePhysics", {Arg::boolean(true)});
        r.push_back(fmt("act=physics act_ok=%d", ok ? 1 : 0));
    }
    else if (!ph)
        r.push_back(dobj_hide(o));
    std::string out = "mode=replay";
    for (auto &s : r)
        out += " " + s;
    return out;
}

std::string World::dg_apply(Ref o, const std::string &name, const std::string &k, std::optional<int> ph, double now)
{
    Dobj &B = dobj_;
    DCls c = dg_info(o, name);
    double quiet = env_.flag("dobjquiet", 6);
    B.quiet[name] = now + quiet;
    const bool loot_crate = (c.e && c.e->phases > 1);
    // The synced key was admitted by the caller. The bare key of a phased break and the object's home key only
    // keep this peer from echoing the change back, so they stay out of the synced set the digest covers.
    if (!ph || loot_crate)
    {
        if (loot_crate && !B.broken.count(k))
            B.broken_local.insert(k);
        auto h = B.home.find(name);
        if (h != B.home.end() && !B.broken.count(h->second))
            B.broken_local.insert(h->second);
    }
    if (loot_crate)
    {
        std::string rep = dg_replay(o, c, std::nullopt, now);
        nola::diag::note("dobj|crate|" + k, "no_loot", now,
                         [&] { return fmt("world.dobj_crate key=%s %s no_loot=1", k.c_str(), rep.c_str()); });
        if (now - B.crate_log_at >= 1.0)
        {
            int sup = B.crate_log_sup;
            B.crate_log_at = now;
            B.crate_log_sup = 0;
            std::string supStr = sup > 0 ? fmt(" sup=%d", sup) : std::string();
            env_.log(fmt("world.dobj_crate key=%s %s no_loot=1%s", k.c_str(), rep.c_str(), supStr.c_str()));
        }
        else
        {
            ++B.crate_log_sup;
        }
        return "kind=" + c.k + " " + rep + " no_loot=1";
    }
    int m = (int)env_.flag("dobjfx", 0);
    // An explosive barrel's native destruction is the only path that plays the blast VFX/SFX and applies
    // the area damage on the host; the replay reproduces neither. dobjexp=0 is the kill-switch, and a
    // failed StartDestructActions call falls back to dg_replay below.
    if (c.k == "explode")
        m = env_.flag("dobjexp", 1) != 0 ? 1 : 2;
    if (m == 1)
    {
        int p0;
        std::string m0;
        dg_sig(o, p0, m0);
        bool ok = env_.call(o, "StartDestructActions", {});
        if (ok)
        {
            DPend p;
            p.at = now;
            p.p = p0;
            p.m = m0;
            p.k = k;
            p.ph = ph;
            B.pend[name] = p;
            B.quiet[name] = now + quiet;
            return "kind=" + c.k + " act=sda act_ok=1 check_s=2";
        }
        env_.log("world.dobj_sda ok=0 act=fallback_replay");
    }
    else if (m == 0 && !ph)
        return "kind=" + c.k + " " + dobj_hide(o);
    return "kind=" + c.k + " " + dg_replay(o, c, ph, now);
}

bool World::dg_find(const std::string &k, Ref &found, std::string &fname, const std::vector<Ref> *cached)
{
    ++g_dgFindCalls;
    Dobj &B = dobj_;
    long kx = 0, ky = 0, kz = 0;
    std::string pre;
    bool kok = key_parts(k, pre, kx, ky, kz) && pre.empty();
    double nearR = env_.flag("dobjnear", 120);
    double bd = nearR * nearR;
    Ref best;
    std::string bn;
    std::vector<Ref> local;
    const std::vector<Ref> *all = cached;
    if (!all)
    {
        env_.list_class("DestructibleObject", local);
        all = &local;
        ++g_worldListCalls;
        g_worldListEntries += local.size();
    }
    for (Ref o : *all)
    {
        if (!env_.valid(o))
            continue;
        std::string n = dg_name(o);
        if (n.empty())
            continue;
        Vec3 q;
        if (!env_.location(o, q))
            continue;
        std::string ck = key_of(q);
        auto h = B.home.find(n);
        if ((h != B.home.end() && h->second == k) || (h == B.home.end() && ck == k))
        {
            found = o;
            fname = n;
            return true;
        }
        bool hidden = false;
        env_.prop_bool(o, "bHidden", hidden);
        if (kok && !hidden)
        {
            double d = (q.x - kx * 10.0) * (q.x - kx * 10.0) + (q.y - ky * 10.0) * (q.y - ky * 10.0) +
                       (q.z - kz * 10.0) * (q.z - kz * 10.0);
            if (d < bd)
            {
                best = o;
                bn = n;
                bd = d;
            }
        }
    }
    found = best;
    fname = bn;
    return (bool)best;
}

bool World::dg_alive(const std::string &name, bool has_pos, double x, double y, const std::vector<Ref> *cached)
{
    ++g_dgAliveCalls;
    auto &aux = aux_of(this);
    if (aux.scan_by_name)
    {
        ++g_dgAliveEntries;
        auto it = aux.scan_by_name->find(name);
        if (it == aux.scan_by_name->end())
            return false;
        Ref o = it->second;
        if (!env_.valid(o) || dobj_hidden(o))
            return false;
        if (!has_pos)
            return true;
        Vec3 q;
        if (!env_.location(o, q))
            return false;
        return (q.x - x) * (q.x - x) + (q.y - y) * (q.y - y) <= 500.0 * 500.0;
    }
    std::vector<Ref> local;
    const std::vector<Ref> *all = cached;
    if (!all)
    {
        env_.list_class("DestructibleObject", local);
        all = &local;
        ++g_worldListCalls;
        g_worldListEntries += local.size();
    }
    for (Ref o : *all)
    {
        ++g_dgAliveEntries;
        if (!env_.valid(o) || dobj_hidden(o))
            continue;
        if (dg_name(o) != name)
            continue;
        if (!has_pos)
            return true;
        Vec3 q;
        if (!env_.location(o, q))
            continue;
        if ((q.x - x) * (q.x - x) + (q.y - y) * (q.y - y) <= 500.0 * 500.0)
            return true;
    }
    return false;
}

void World::dg_report(const std::string &k, double now, const std::string &why)
{
    aux_of(this).dobj_activeUntil = std::max(aux_of(this).dobj_activeUntil, now + 3.0);
    if ((int)env_.flag("dobjgen", 0) == 2)
    {
        env_.log("world.dobj_broken dry=1 key=" + k + " " + why);
        return;
    }
    put_out(dobj_.out, k, DOut{k, now});
    dobj_.mine.push_back(k);
    env_.log("world.dobj_broken dry=0 key=" + k + " " + why);
    env_.flush_out();
}

void World::dobj_receive(double now)
{
    Dobj &B = dobj_;
    ListOnce dobjOnce;
    std::string z;
    bool mc = mc_on();
    if (!(mc ? rem_union("Z", z) : env_.remote("Z", z)))
        z.clear();
    const bool changed = z != B.last_z;
    if (changed)
        B.last_z = z;
    // Unresolved keys retry at a bounded cadence even while Z is steady, so a destructible that
    // streams in later still resolves without waiting for Z to change.
    const bool retry = !B.pending.empty() && now - B.pend_at >= 5.0;
    if (!changed && !retry)
        return;
    int gen = (int)env_.flag("dobjgen", 0);
    bool keep = mc && env_.is_host();
    struct RecvEnt
    {
        Ref o;
        std::string name;
        Vec3 q;
    };
    bool indexed = false;
    std::vector<RecvEnt> rentries;
    nola::StrMap<size_t> rby_key;
    auto ensure_index = [&]() {
        if (indexed)
            return;
        indexed = true;
        const std::vector<Ref> &all = dobjOnce.get(env_, "DestructibleObject");
        auto &cache = aux_of(this).dobj_cache;
        rentries.reserve(all.size());
        rby_key.reserve(all.size());
        for (Ref o : all)
        {
            if (!env_.valid(o))
                continue;
            const uint64_t rk = ref_key(o);
            auto cit = cache.find(rk);
            std::string n = (cit != cache.end()) ? cit->second.name : dg_name(o);
            if (n.empty())
                continue;
            Vec3 q;
            if (!env_.location(o, q))
                continue;
            auto h = B.home.find(n);
            std::string ek = (h != B.home.end()) ? h->second : key_of(q);
            size_t idx = rentries.size();
            rentries.push_back(RecvEnt{o, std::move(n), q});
            rby_key.emplace(std::move(ek), idx);
        }
    };
    // The host relays every key it holds, resolved or parked, so 3rd+ clients still learn of the break.
    auto own = [&](const std::string &ent) {
        if (keep && std::find(B.mine.begin(), B.mine.end(), ent) == B.mine.end())
            B.mine.push_back(ent);
    };
    // Enter a key into the broken set. Runs before the apply so dg_apply sees it as broken.
    auto admit = [&](const std::string &ent) {
        B.broken.insert(ent);
        aux_of(this).dobj_activeUntil = std::max(aux_of(this).dobj_activeUntil, now + 3.0);
        own(ent);
    };
    // Resolve one Z key against the loaded world. A miss parks the key in `pending` (logged once, on
    // first sight); a hit migrates it into `broken` and applies it.
    auto resolve = [&](const std::string &ent, bool first) {
        std::string k = ent;
        std::optional<int> ph;
        size_t at = ent.find('@');
        if (at != std::string::npos)
        {
            std::string ks = ent.substr(0, at), ps = ent.substr(at + 1);
            long pv;
            if (all_of_set(ks, "-0123456789,") && parse_long(ps, pv) && all_of_set(ps, "0123456789"))
            {
                k = ks;
                ph = (int)pv;
            }
        }
        if (gen == 2)
        {
            B.pending.erase(ent);
            env_.log("world.dobj_recv dry=1 ent=" + ent);
            admit(ent);
            return;
        }
        ensure_index();
        ++g_dgFindCalls;
        Ref o;
        std::string n;
        bool hit = false;
        auto kit = rby_key.find(k);
        if (kit != rby_key.end())
        {
            const RecvEnt &re = rentries[kit->second];
            o = re.o;
            n = re.name;
            hit = true;
        }
        else
        {
            long kx = 0, ky = 0, kz = 0;
            std::string pre;
            if (key_parts(k, pre, kx, ky, kz) && pre.empty())
            {
                double nearR = env_.flag("dobjnear", 120);
                double bd = nearR * nearR;
                for (const RecvEnt &re : rentries)
                {
                    double d = (re.q.x - kx * 10.0) * (re.q.x - kx * 10.0) +
                               (re.q.y - ky * 10.0) * (re.q.y - ky * 10.0) +
                               (re.q.z - kz * 10.0) * (re.q.z - kz * 10.0);
                    if (d >= bd)
                        continue;
                    bool hidden = false;
                    env_.prop_bool(re.o, "bHidden", hidden);
                    if (hidden)
                        continue;
                    o = re.o;
                    n = re.name;
                    bd = d;
                    hit = true;
                }
            }
        }
        if (!hit)
        {
            own(ent);
            if (!first)
                return;
            if (B.pending.empty())
                B.pend_at = now;
            B.pending.insert(ent);
            env_.log("world.dobj_recv ok=0 why=not_found pending=1 ent=" + ent);
            return;
        }
        B.pending.erase(ent);
        admit(ent);
        env_.log(fmt("world.dobj_recv ok=1 ent=%s fx=%d %s", ent.c_str(), (int)env_.flag("dobjfx", 0),
                     dg_apply(o, n, k, ph, now).c_str()));
    };
    if (changed)
        for (auto &ent : split_nonempty(z, '|'))
            if (!B.broken.count(ent) && !B.pending.count(ent))
                resolve(ent, true);
    if (retry)
    {
        B.pend_at = now;
        const std::vector<std::string> due(B.pending.begin(), B.pending.end());
        for (const std::string &ent : due)
            resolve(ent, false);
    }
}

void World::dobj_evaluate(std::map<std::string, DSeen> &cur, double now, const Vec3 &lpos, double r2,
                          const std::vector<Ref> *cached)
{
    Dobj &B = dobj_;
    ListOnce dobjOnce;
    int gen = (int)env_.flag("dobjgen", 0);
    bool safe = env_.flag("meshsafe", 1) == 1;
    for (auto it = B.pend.begin(); it != B.pend.end();)
    {
        if (now - it->second.at >= 2)
        {
            std::string name = it->first;
            DPend p = it->second;
            it = B.pend.erase(it);
            auto v = cur.find(name);
            if (v == cur.end())
                env_.log("world.dobj_sda_check ok=1 effect=gone key=" + p.k);
            else
            {
                int ph;
                std::string ms;
                dg_sig(v->second.ref, ph, ms);
                if (ph != p.p || ms != p.m || dobj_hidden(v->second.ref))
                    env_.log(fmt(
                        "world.dobj_sda_check ok=1 effect=sig key=%s phase_from=%d phase_to=%d mesh_from=%s mesh_to=%s",
                        p.k.c_str(), p.p, ph, lf_q(p.m).c_str(), lf_q(ms).c_str()));
                else
                {
                    DCls c = dg_info(v->second.ref, name);
                    env_.log("world.dobj_sda_check ok=0 effect=none key=" + p.k + " " +
                             dg_replay(v->second.ref, c, p.ph, now));
                }
                B.quiet[name] = now + 2;
            }
        }
        else
            ++it;
    }
    for (auto &[name, v] : cur)
    {
        auto qt = B.quiet.find(name);
        double quiet = qt == B.quiet.end() ? 0 : qt->second;
        if (B.held(v.k) && gen == 1 && !B.pend.count(name) && now >= quiet && !dobj_hidden(v.ref))
        {
            std::string r = dobj_hide(v.ref);
            ++B.rehid;
            if (B.rehid <= 20)
                env_.log(fmt("world.dobj_rehide key=%s %s n=%d", v.k.c_str(), r.c_str(), B.rehid));
        }
        else if (v.watched && !(safe && v.m == "?"))
        {
            auto sit = B.sigs.find(name);
            if (sit == B.sigs.end() || now < quiet)
            {
                DSig s;
                s.p = v.p;
                s.m = v.m;
                s.n = sit == B.sigs.end() ? 0 : sit->second.n;
                B.sigs[name] = s;
            }
            else if (sit->second.p != v.p || sit->second.m != v.m)
            {
                DSig old = sit->second;
                int step = (v.p > old.p) ? v.p : old.n + 1;
                std::string ent = fmt("%s@%d", v.k.c_str(), step);
                DSig s;
                s.p = v.p;
                s.m = v.m;
                s.n = step;
                B.sigs[name] = s;
                if (!B.broken.count(ent))
                {
                    B.broken.insert(ent);
                    dg_report(ent, now,
                              fmt("why=sig phase_from=%d phase_to=%d mesh_from=%s mesh_to=%s", old.p, v.p,
                                  lf_q(old.m).c_str(), lf_q(v.m).c_str()));
                }
            }
        }
    }
    bool fast = env_.flag("dobjfast", 1) == 1;
    for (auto &[name, v] : B.seen)
    {
        if (!cur.count(name) && !B.miss.count(name))
        {
            Vec3 still;
            if (fast && env_.valid(v.ref) && !dobj_hidden(v.ref) && env_.location(v.ref, still) &&
                (still.x - v.x) * (still.x - v.x) + (still.y - v.y) * (still.y - v.y) <= 500.0 * 500.0)
                continue;
            double dx = v.x - lpos.x, dy = v.y - lpos.y;
            if (dx * dx + dy * dy <= r2)
            {
                DMiss m;
                m.x = v.x;
                m.y = v.y;
                m.k = v.k;
                m.since = now;
                m.last_seen = v.at;
                B.miss[name] = m;
            }
        }
    }
    int need = fast ? (int)env_.flag("dobjfmiss", 1) : (int)env_.flag("dobjmiss", 3);
    auto &aux = aux_of(this);
    nola::StrMap<Ref> poll_by_name;
    bool poll_indexed = false;
    for (auto it = B.miss.begin(); it != B.miss.end();)
    {
        const std::string name = it->first;
        DMiss &e = it->second;
        if (cur.count(name))
        {
            it = B.miss.erase(it);
            continue;
        }
        if ((e.x - lpos.x) * (e.x - lpos.x) + (e.y - lpos.y) * (e.y - lpos.y) > r2)
        {
            it = B.miss.erase(it);
            continue;
        }
        ++e.n;
        if (e.n >= need)
        {
            DMiss m = e;
            it = B.miss.erase(it);
            if (B.held(m.k))
                continue;
            const std::vector<Ref> *list = cached ? cached : &dobjOnce.get(env_, "DestructibleObject");
            bool alive = false;
            if (aux.scan_by_name)
            {
                alive = dg_alive(name, true, m.x, m.y, list);
            }
            else
            {
                if (!poll_indexed)
                {
                    poll_indexed = true;
                    poll_by_name.reserve(list->size());
                    for (Ref o : *list)
                    {
                        if (!env_.valid(o))
                            continue;
                        const uint64_t rk = ref_key(o);
                        auto cit = aux.dobj_cache.find(rk);
                        if (cit != aux.dobj_cache.end())
                        {
                            if (!cit->second.movable)
                                poll_by_name[cit->second.name] = o;
                        }
                        else
                        {
                            std::string n = dg_name(o);
                            if (!n.empty())
                                poll_by_name[std::move(n)] = o;
                        }
                    }
                }
                ByNameScope guard(aux.scan_by_name, &poll_by_name);
                alive = dg_alive(name, true, m.x, m.y, list);
            }
            if (!alive)
            {
                auto qt = B.quiet.find(name);
                if (B.held(m.k) || now < (qt == B.quiet.end() ? 0 : qt->second))
                    B.broken.insert(m.k);
                else
                {
                    B.broken.insert(m.k);
                    dg_report(m.k, now,
                              fast ? fmt("why=gone scans=%d elapsed_s=%.2f seen_ago_s=%.2f", m.n, now - m.since,
                                         now - m.last_seen)
                                   : std::string("why=gone"));
                }
            }
        }
        else
            ++it;
    }
    B.seen = cur;
}

void World::dobj_scan(double now, const Vec3 &lpos, double r2)
{
    Dobj &B = dobj_;
    auto &aux = aux_of(this);
    aux.dobj_scanX = lpos.x;
    aux.dobj_scanY = lpos.y;
    aux.dobj_scanZ = lpos.z;
    aux.dobj_hasScanPos = true;
    auto &cache = aux.dobj_cache;
    double t0 = env_.now();
    std::map<std::string, DSeen> cur;
    nola::StrMap<Ref> by_name;
    int n_all = 0, n_w = 0;
    std::vector<Ref> all;
    env_.list_class("DestructibleObject", all);
    const double r_alive = std::sqrt(r2) + 500.0;
    const double r_alive2 = r_alive * r_alive;
    for (Ref o : all)
    {
        ++n_all;
        if (!env_.valid(o))
            continue;
        const uint64_t rk = ref_key(o);
        auto cit = cache.find(rk);
        if (cit != cache.end() && cit->second.movable)
            continue;
        if (dobj_hidden(o))
            continue;
        Vec3 q;
        if (!env_.location(o, q))
            continue;
        double dx = q.x - lpos.x, dy = q.y - lpos.y;
        double d2 = dx * dx + dy * dy;
        if (d2 > r2)
        {
            if (cit != cache.end() && d2 <= r_alive2)
                by_name[cit->second.name] = o;
            continue;
        }
        std::string name;
        DCls c;
        if (cit != cache.end())
        {
            name = cit->second.name;
            auto ct = B.cls.find(name);
            c = ct != B.cls.end() ? ct->second : dg_info(o, name);
            if (c.k == "movable")
            {
                cit->second.movable = true;
                continue;
            }
        }
        else
        {
            name = dg_name(o);
            if (name.empty())
                continue;
            auto ct = B.cls.find(name);
            c = ct != B.cls.end() ? ct->second : dg_info(o, name);
            bool mov = (c.k == "movable");
            cache[rk] = DobjCacheEnt{name, mov};
            if (mov)
                continue;
        }
        by_name[name] = o;
        auto h = B.home.find(name);
        std::string k;
        if (h == B.home.end())
        {
            k = key_of(q);
            B.home[name] = k;
        }
        else
            k = h->second;
        DSeen v;
        v.ref = o;
        v.x = q.x;
        v.y = q.y;
        v.k = k;
        v.at = now;
        if (c.w)
        {
            v.watched = true;
            dg_sig(o, v.p, v.m);
            ++n_w;
        }
        cur[name] = v;
    }
    {
        ByNameScope guard(aux.scan_by_name, &by_name);
        dobj_evaluate(cur, now, lpos, r2, &all);
    }
    B.st_n += 1;
    B.st_ms += (env_.now() - t0) * 1000;
    B.st_all = n_all;
    B.st_near = (int)B.seen.size();
    B.st_w = n_w;
    if (B.st_at == 0)
        B.st_at = now;
    if (env_.flag("dobjstat", 1) == 1 && now - B.st_at >= 60)
    {
        std::string line = fmt("world.dobj_stat scans=%d avg_ms=%.2f loaded=%d near=%d watched=%d", B.st_n,
                               B.st_n ? B.st_ms / B.st_n : 0.0, B.st_all, B.st_near, B.st_w);
        if (env_.flag("dobjfast", 1) == 1)
            line += fmt(" polls=%d poll_gap_max_ms=%.0f", B.poll_n, B.poll_gap_max * 1000);
        line += fmt(" lists=%llu entries=%llu dg_find=%llu dg_alive=%llu dg_entries=%llu",
                    (unsigned long long)g_worldListCalls, (unsigned long long)g_worldListEntries,
                    (unsigned long long)g_dgFindCalls, (unsigned long long)g_dgAliveCalls,
                    (unsigned long long)g_dgAliveEntries);
        if (aux.dobj_hook_armed)
        {
            line +=
                fmt(" hook_armed=1 hook_ev=%llu hook_rep=%llu hook_echo=%llu", (unsigned long long)aux.dobj_hook_calls,
                    (unsigned long long)aux.dobj_hook_reports, (unsigned long long)aux.dobj_hook_echo);
            aux.dobj_hook_calls = aux.dobj_hook_reports = aux.dobj_hook_echo = 0;
        }
        g_worldListCalls = g_worldListEntries = g_dgFindCalls = g_dgAliveCalls = g_dgAliveEntries = 0;
        env_.log(line);
        B.st_at = now;
        B.st_n = 0;
        B.st_ms = 0;
        B.poll_n = 0;
        B.poll_gap_max = 0;
    }
}

void World::dobj_poll(double now, const Vec3 &lpos, double r2)
{
    Dobj &B = dobj_;
    std::map<std::string, DSeen> cur;
    for (auto &[name, v] : B.seen)
    {
        if (!env_.valid(v.ref) || dobj_hidden(v.ref))
            continue;
        Vec3 q;
        if (!env_.location(v.ref, q))
            continue;
        double dx = q.x - lpos.x, dy = q.y - lpos.y;
        if (dx * dx + dy * dy > r2)
            continue;
        DSeen n = v;
        n.x = q.x;
        n.y = q.y;
        n.at = now;
        if (n.watched)
            dg_sig(v.ref, n.p, n.m);
        cur[name] = n;
    }
    dobj_evaluate(cur, now, lpos, r2);
}

void World::dobj_tick()
{
    if (env_.flag("dobj", 0) != 1)
        return;
    int gen = (int)env_.flag("dobjgen", 0);
    if (gen < 1)
        return;
    Dobj &B = dobj_;
    if (!B.init)
    {
        load();
        if (tab_.have_destruct)
            env_.log(fmt("world.dobj_tab ok=1 file=s2u_destruct.tsv meshes=%d", (int)tab_.destruct.size()));
        else
            env_.log("world.dobj_tab ok=0 why=missing file=s2u_destruct.tsv fallback=destroy");
        dobj_reset();
        B.init = true;
        B.list_at = 0;
    }
    bool fast = env_.flag("dobjfast", 1) == 1;
    double dobjsec = env_.flag("dobjsec", 1);
    double period = fast ? env_.flag("dobjfsec", 0.15) : dobjsec;
    double t0 = env_.now();
    if (fast)
    {
        auto &aux0 = aux_of(this);
        const bool has_hook_ev = !aux0.dobj_hook_ev.empty();
        const bool active0 =
            has_hook_ev || (aux0.dobj_hasScanPos && t0 < aux0.dobj_activeUntil) || !B.pend.empty() || !B.miss.empty();
        double poll_period = period;
        double idle_sec = dobjsec;
        if (aux0.dobj_hasScanPos && !active0)
        {
            if (aux0.dobj_hook_armed)
            {
                poll_period = std::max(period, dobjsec);
                idle_sec = std::max(dobjsec, 5.0);
            }
            else
                idle_sec = std::max(dobjsec, env_.is_host() ? 2.5 : 3.0);
        }
        if (!has_hook_ev && t0 - B.poll_at < poll_period && t0 - B.list_at < idle_sec)
            return;
    }
    else
    {
        if (B.poll_at > 0 && t0 - B.poll_at < 0.1 && B.list_at > 0 && t0 - B.list_at < period)
            return;
    }
    Vec3 lpos;
    int64_t pid = 0;
    if (!env_.local_pawn(lpos, pid))
        return;
    double now = env_.now();
    std::string key;
    bool open = true;
    bool has_gate = env_.gate(key, open);
    if (has_gate && (!B.wkey || *B.wkey != key))
    {
        if (B.wkey)
            env_.log("world.dobj_reset why=pawn_changed");
        B.wkey = key;
        dobj_reset();
    }
    if (has_gate && !open)
    {
        B.seen.clear();
        B.miss.clear();
    }
    std::string lvl;
    if (env_.level_name(lvl) && (!B.level || *B.level != lvl))
    {
        B.level = lvl;
        dobj_reset();
        env_.log("world.dobj_reset why=level_changed level=" + lf_q(lvl.substr(0, 60)));
    }
    dobj_receive(now);
    auto &aux = aux_of(this);
    double dr = env_.flag("dobjr", 2500);
    double r2 = dr * dr;
    double hdr = env_.flag("dobjhookr", 9000);
    double hr2 = hdr * hdr;
    if (!aux.dobj_hook_ev.empty())
    {
        std::vector<Ref> hook_evs;
        hook_evs.swap(aux.dobj_hook_ev);
        const bool safe = env_.flag("meshsafe", 1) == 1;
        auto check_hook_sig = [&](const std::string &name, const std::string &k, Ref actor, int &out_p,
                                  std::string &out_m, const DSig *fallback_old) {
            dg_sig(actor, out_p, out_m);
            if (safe && out_m == "?")
                return;
            auto sig_it = B.sigs.find(name);
            DSig old;
            if (sig_it != B.sigs.end())
                old = sig_it->second;
            else if (fallback_old)
            {
                old = *fallback_old;
                B.sigs[name] = old;
            }
            else
                return;
            if (old.p != out_p || old.m != out_m)
            {
                int step = (out_p > old.p) ? out_p : old.n + 1;
                std::string ent = fmt("%s@%d", k.c_str(), step);
                B.sigs[name] = DSig{out_p, out_m, step};
                if (!B.broken.count(ent))
                {
                    B.broken.insert(ent);
                    ++aux.dobj_hook_reports;
                    dg_report(ent, now,
                              fmt("why=hook_sig phase_from=%d phase_to=%d mesh_from=%s mesh_to=%s", old.p, out_p,
                                  lf_q(old.m).c_str(), lf_q(out_m).c_str()));
                }
            }
        };
        for (Ref actor : hook_evs)
        {
            const uint64_t rk = ref_key(actor);
            DobjHookPre pre;
            bool has_pre = false;
            auto pre_it = aux.dobj_hook_pre.find(rk);
            if (pre_it != aux.dobj_hook_pre.end())
            {
                pre = std::move(pre_it->second);
                aux.dobj_hook_pre.erase(pre_it);
                has_pre = true;
            }
            ++aux.dobj_hook_calls;
            if (has_gate && !open)
                continue;
            auto sit_seen = B.seen.end();
            for (auto it = B.seen.begin(); it != B.seen.end(); ++it)
            {
                if (it->second.ref == actor)
                {
                    sit_seen = it;
                    break;
                }
            }
            if (sit_seen != B.seen.end())
            {
                const std::string name = sit_seen->first;
                const std::string k = sit_seen->second.k;
                auto qt = B.quiet.find(name);
                if (qt != B.quiet.end() && now < qt->second)
                {
                    ++aux.dobj_hook_echo;
                    continue;
                }
                aux.dobj_activeUntil = std::max(aux.dobj_activeUntil, now + 3.0);
                if (!env_.valid(actor) || dobj_hidden(actor))
                {
                    const char *why = env_.valid(actor) ? "why=hook_hide" : "why=hook_gone";
                    if (!B.held(k))
                    {
                        B.broken.insert(k);
                        B.miss.erase(name);
                        B.seen.erase(sit_seen);
                        ++aux.dobj_hook_reports;
                        dg_report(k, now, why);
                    }
                    continue;
                }
                if (sit_seen->second.watched)
                {
                    int p = -1;
                    std::string m;
                    check_hook_sig(name, k, actor, p, m, nullptr);
                    sit_seen->second.p = p;
                    sit_seen->second.m = m;
                }
                B.poll_at = 0;
                continue;
            }
            if (has_pre)
            {
                if (pre.movable)
                    continue;
                if (d2xy(pre.loc, lpos) > hr2)
                    continue;
                auto qt = B.quiet.find(pre.name);
                if (qt != B.quiet.end() && now < qt->second)
                {
                    ++aux.dobj_hook_echo;
                    continue;
                }
                auto h = B.home.find(pre.name);
                std::string k;
                if (h == B.home.end())
                {
                    k = pre.key;
                    B.home[pre.name] = k;
                }
                else
                    k = h->second;
                aux.dobj_activeUntil = std::max(aux.dobj_activeUntil, now + 3.0);
                if (!env_.valid(actor) || dobj_hidden(actor))
                {
                    const char *why = env_.valid(actor) ? "why=hook_hide" : "why=hook_gone";
                    if (!B.held(k))
                    {
                        B.broken.insert(k);
                        ++aux.dobj_hook_reports;
                        dg_report(k, now, why);
                    }
                    continue;
                }
                DSeen v;
                v.ref = actor;
                v.x = pre.loc.x;
                v.y = pre.loc.y;
                v.k = k;
                v.at = now;
                if (pre.watched)
                {
                    v.watched = true;
                    DSig pre_sig{pre.pre_p, pre.pre_m, 0};
                    const DSig *fallback = (safe && pre.pre_m == "?") ? nullptr : &pre_sig;
                    check_hook_sig(pre.name, k, actor, v.p, v.m, fallback);
                    if (!fallback && !(safe && v.m == "?"))
                        B.sigs[pre.name] = DSig{v.p, v.m, 0};
                }
                B.seen[pre.name] = v;
                B.poll_at = 0;
                continue;
            }
            if (!env_.valid(actor))
            {
                aux.dobj_activeUntil = std::max(aux.dobj_activeUntil, now + 3.0);
                B.poll_at = 0;
                continue;
            }
            Vec3 q;
            if (!env_.location(actor, q) || d2xy(q, lpos) > hr2)
                continue;
            std::string name = dg_name(actor);
            if (name.empty())
                continue;
            auto qt = B.quiet.find(name);
            if (qt != B.quiet.end() && now < qt->second)
            {
                ++aux.dobj_hook_echo;
                continue;
            }
            DCls c = dg_info(actor, name);
            if (c.k == "movable")
                continue;
            auto h = B.home.find(name);
            std::string k;
            if (h == B.home.end())
            {
                k = key_of(q);
                B.home[name] = k;
            }
            else
                k = h->second;
            aux.dobj_activeUntil = std::max(aux.dobj_activeUntil, now + 3.0);
            if (dobj_hidden(actor))
            {
                if (!B.held(k))
                {
                    B.broken.insert(k);
                    ++aux.dobj_hook_reports;
                    dg_report(k, now, "why=hook_hide");
                }
            }
            else
            {
                DSeen v;
                v.ref = actor;
                v.x = q.x;
                v.y = q.y;
                v.k = k;
                v.at = now;
                if (c.w)
                {
                    v.watched = true;
                    dg_sig(actor, v.p, v.m);
                    if (!(safe && v.m == "?"))
                        B.sigs[name] = DSig{v.p, v.m, 0};
                }
                B.seen[name] = v;
                B.poll_at = 0;
            }
        }
    }
    double base_period = env_.flag("dobjsec", 1);
    double full_period = base_period;
    bool moved_far = false;
    bool active = false;
    if (fast)
    {
        if (!aux.dobj_hasScanPos)
            moved_far = true;
        else
        {
            double dx = lpos.x - aux.dobj_scanX;
            double dy = lpos.y - aux.dobj_scanY;
            double dz = lpos.z - aux.dobj_scanZ;
            moved_far = (dx * dx + dy * dy + dz * dz) >= 1000.0 * 1000.0;
        }
        active = (now < aux.dobj_activeUntil) || !B.pend.empty() || !B.miss.empty();
        if (!moved_far && !active)
        {
            double idle_sec = aux.dobj_hook_armed ? 5.0 : (env_.is_host() ? 2.5 : 3.0);
            if (full_period < idle_sec)
                full_period = idle_sec;
        }
    }
    bool full_due = (now - B.list_at >= full_period) || (fast && moved_far && aux.dobj_hasScanPos);
    if (!fast)
    {
        B.poll_at = now;
        if (!full_due)
            return;
    }
    else
    {
        double eff_period = (aux.dobj_hook_armed && !active) ? std::max(period, base_period) : period;
        if (now - B.poll_at < eff_period && !full_due)
            return;
    }
    if (fast)
    {
        if (B.poll_at > 0)
            B.poll_gap_max = std::max(B.poll_gap_max, now - B.poll_at);
        ++B.poll_n;
        B.poll_at = now;
    }
    if (full_due || !fast)
    {
        B.list_at = now;
        dobj_scan(now, lpos, r2);
    }
    else
        dobj_poll(now, lpos, r2);
}

void World::dobj_rx()
{
    if (env_.flag("dobj", 0) != 1 || (int)env_.flag("dobjgen", 0) < 1 || !dobj_.init)
        return;
    dobj_receive(env_.now());
}

void World::note_ixtap(double now, const std::string &actor)
{
    auto &aux = aux_of(this);
    aux.door_forceScan = true;
    aux.ien_forceScan = true;
    aux.door_activeUntil = std::max(aux.door_activeUntil, now + 4.0);
    aux.ien_activeUntil = std::max(aux.ien_activeUntil, now + 4.0);
    ++aux.ixtap_n;
    aux.ixtap_last = now;
    bool known_door = false;
    if (!actor.empty())
        for (const auto &kv : door_.seen)
            if (kv.second.name == actor)
            {
                known_door = true;
                break;
            }
    if (!known_door)
        aux.ixtap_unmatched = now;
    for (auto it = aux.ixtap_at.begin(); it != aux.ixtap_at.end();)
        it = now - it->second > 2 * kDoorTapWindow ? aux.ixtap_at.erase(it) : std::next(it);
    if (!actor.empty())
        aux.ixtap_at[actor] = now;
}

std::string World::out_z()
{
    Dobj &B = dobj_;
    double now = env_.now();
    double hold = env_.flag("dobjhold", 6);
    std::vector<std::string> t;
    std::vector<DOut> keep;
    for (auto &e : B.out)
    {
        if (now - e.at < hold)
        {
            t.push_back(e.key);
            keep.push_back(e);
        }
    }
    B.out = std::move(keep);
    int n_mine = (int)B.mine.size();
    if (n_mine > 0)
    {
        int n = std::min(n_mine, (int)env_.flag("dobjrot", 10));
        if (now - B.rot_at >= 1)
        {
            B.rot_at = now;
            B.rot = (B.rot + n) % n_mine;
        }
        for (int i = 0; i < n; ++i)
            t.push_back(B.mine[(size_t)((B.rot + i) % n_mine)]);
    }
    if (t.empty())
        return std::string();
    std::string s = "#Z:";
    for (size_t i = 0; i < t.size(); ++i)
    {
        if (i)
            s += '|';
        s += t[i];
    }
    return s;
}

std::string World::ien_apply_act(Ref o, const std::string &cls, bool target)
{
    auto en = [&](Ref r, bool &v) {
        bool b = false;
        if (!env_.call_bool(r, "IsEnabled", b))
            return false;
        v = b;
        return true;
    };
    if (env_.flag("ientab", 0) != 1)
        return "off";
    bool cur;
    if (!en(o, cur))
        return "noactor";
    if (cur == target)
        return "same";
    auto rit = tab_.actions.find(cls);
    const ActionRow *r = rit == tab_.actions.end() ? nullptr : &rit->second;
    std::vector<std::string> steps;
    auto step = [&](const std::string &fn, const std::vector<Arg> &args) {
        bool ok = env_.call(o, fn.c_str(), args);
        steps.push_back(fn.substr(0, 40) + (ok ? "" : "!err"));
        return ok;
    };
    const char *want = target ? "on" : "off";
    if (r)
    {
        const std::string &named = target ? r->on : r->off;
        bool bnd = named.rfind("BndEvt__", 0) == 0;
        if (!named.empty() && !bnd)
            step(named, {});
        else if (!r->click.empty() && (r->cc == "toggle" || r->cc == want))
        {
            std::string comp;
            bool found = false;
            for (auto &c : r->click)
            {
                Ref co;
                bool act = false;
                if (env_.prop_obj(o, c.comp.c_str(), co) && env_.valid(co))
                    env_.prop_bool(co, "bIsInteractionActive", act);
                if (act)
                {
                    comp = c.comp;
                    found = true;
                    break;
                }
            }
            if (!found)
                comp = r->click[0].comp;
            for (auto &c : r->click)
                if (c.comp == comp)
                    step(c.fn, {});
        }
        else if (!named.empty())
            step(named, {});
    }
    bool now_en;
    if (!en(o, now_en) || now_en != target)
        step("SetEnabled", {Arg::boolean(target)});
    if (env_.flag("ienanim", 0) == 1)
    {
        step("PauseSkeletalComponent", {Arg::boolean(false)});
        if (!r || r->rule != "explicit")
            env_.call(o, "StateChange", {});
    }
    bool nw = false;
    bool have_now = en(o, nw);
    std::string nows = have_now ? (nw ? "1" : "0") : "nil";
    std::string joined;
    for (size_t i = 0; i < steps.size(); ++i)
    {
        if (i)
            joined += ',';
        joined += steps[i];
    }
    env_.log(fmt("world.ien_tab cls=%s from=%d to=%d via=%s now=%s", cls.c_str(), cur ? 1 : 0, target ? 1 : 0,
                 lf_q(joined).c_str(), nows.c_str()));
    return (have_now && nw == target) ? "ok" : "miss";
}

void World::ien_apply_mask(Ref o, const std::string &mask, const std::string &k)
{
    if (!env_.valid(o))
        return;
    std::vector<NamedRef> cs;
    env_.owned_components(o, "InteractionComponent", cs);
    std::sort(cs.begin(), cs.end(), [](const NamedRef &a, const NamedRef &b) { return a.name < b.name; });
    int n = 0;
    for (size_t i = 0; i < cs.size() && i < mask.size(); ++i)
    {
        char b = mask[i];
        if (b != '0' && b != '1')
            continue;
        bool cur = false;
        bool got = env_.prop_bool(cs[i].ref, "bIsInteractionActive", cur);
        if (!got || cur != (b == '1'))
            if (env_.call(cs[i].ref, "SetInteractionActive", {Arg::boolean(b == '1')}))
                ++n;
    }
    if (n > 0)
        env_.log(fmt("world.ien_prompt key=%s mask=%s changed=%d", k.c_str(), mask.c_str(), n));
}

std::string World::ien_mask(Ref o)
{
    std::string m;
    if (!env_.valid(o))
        return m;
    std::vector<NamedRef> cs;
    env_.owned_components(o, "InteractionComponent", cs);
    std::sort(cs.begin(), cs.end(), [](const NamedRef &a, const NamedRef &b) { return a.name < b.name; });
    for (auto &c : cs)
    {
        bool a = false;
        env_.prop_bool(c.ref, "bIsInteractionActive", a);
        m += a ? '1' : '0';
    }
    return m;
}

void World::ien_receive(double now)
{
    Ien &I = ien_;
    ListOnce iensOnce;
    for (auto it = I.pm.begin(); it != I.pm.end();)
    {
        if (now >= it->second.at)
        {
            std::string qk = it->first;
            IenPm q = it->second;
            it = I.pm.erase(it);
            Ref h = key_find(iensOnce.get(env_, "InteractableObject"), qk, &iensOnce.idx);
            if (h && env_.valid(h))
                ien_apply_mask(h, q.mask, qk);
        }
        else
            ++it;
    }
    std::string rem;
    nola::StrSet bhave;
    bool got_rem = mc_on() ? rem_merge("P", rem, vm_p_, false) : env_.remote("P", rem);
    for (auto &ent : split_nonempty(got_rem ? rem : std::string(), '|'))
    {
        size_t sc = ent.find(';');
        if (sc == std::string::npos || sc + 1 >= ent.size())
            continue;
        std::string k = ent.substr(0, sc);
        if (!all_of_set(k, "-0123456789,"))
            continue;
        char st = ent[sc + 1];
        if (st != '0' && st != '1' && st != 'b')
            continue;
        size_t pos = sc + 2;
        if (pos < ent.size() && ent[pos] == ';')
            ++pos;
        if (pos < ent.size() && ent[pos] == 'm')
            ++pos;
        std::string mk = ent.substr(pos);
        bool okmk = true;
        for (char c : mk)
            if (c != '0' && c != '1')
                okmk = false;
        if (!okmk)
            continue;
        if (st == 'b')
        {
            bhave.insert(k);
            ien_break(k, now, &iensOnce);
            continue;
        }
        bool want = st == "1"[0];
        std::string wants = want ? "1" : "0";
        auto sit = I.seen.find(k);
        auto apit = I.app.find(k);
        bool recent =
            apit != I.app.end() && apit->second.w == wants && now - apit->second.at < env_.flag("ienecho", 10);
        if (!((sit == I.seen.end() || sit->second != want) && !recent))
            continue;
        Ref hit = key_find(iensOnce.get(env_, "InteractableObject"), k, &iensOnce.idx);
        bool refused = false;
        if (hit && use_deny_ && use_deny_(hit, k))
        {
            IenApp a;
            a.w = wants;
            a.at = now;
            I.app[k] = a;
            refused = true;
        }
        if (!hit)
        {
            if (I.qmiss.insert("M" + k).second)
                env_.log("world.ien_miss why=not_found key=" + k);
            continue;
        }
        if (refused)
            continue;
        if (qobj::skip_sync(qobj_on(), env_.quest_obj(hit)))
        {
            if (I.qmiss.insert("P" + k).second)
                env_.log("world.objstate_skip why=quest_obj src=P key=" + k + " cls=" + env_.class_name(hit));
            continue;
        }
        if (is_hub_autodoor(env_, hit))
        {
            if (I.qmiss.insert("A" + k).second)
                env_.log("world.ien_skip why=hub_autodoor key=" + k + " cls=" + lf_q(env_.class_name(hit)));
            continue;
        }
        bool cur_val = false;
        bool cur_is_bool = env_.prop_bool(hit, "bEnabled", cur_val);
        bool lamp = false;
        if (env_.flag("ienlamp", 0) == 1)
            lamp = env_.class_chain_has(hit, "BP_Light_Base_C", 4);
        if (lamp)
        {
            bool ok = env_.call(hit, want ? "LightOn" : "LightOff", {});
            bool be = false;
            if (env_.prop_bool(hit, "bEnabled", be) && be != want)
                env_.call(hit, "SetEnabled", {Arg::boolean(want)});
            std::string vis = "nil";
            Ref ml;
            if (env_.prop_obj(hit, "MainLight", ml) && env_.valid(ml))
            {
                bool v = false;
                if (env_.call_bool(ml, "IsVisible", v))
                    vis = v ? "1" : "0";
            }
            env_.log(fmt("world.ien_apply ok=%d act=%s key=%s vis=%s", ok ? 1 : 0, want ? "light_on" : "light_off",
                         k.c_str(), vis.c_str()));
            cur_val = want;
            cur_is_bool = true;
        }
        std::string cls = env_.class_name(hit);
        bool use_tab = env_.flag("ientab", 0) == 1 && ien_table();
        if (use_tab && tab_.actions.count(cls) && cur_is_bool && cur_val != want)
        {
            ien_apply_act(hit, cls, want);
            cur_val = want;
        }
        if (cur_is_bool && cur_val != want)
        {
            std::string how = "SetEnabled";
            bool ok = false;
            bool hatch = false;
            if (env_.flag("ienhatch", 0) == 1 && want)
                hatch = cls == "BP_BunkerHatch_Valve_C";
            if (hatch)
            {
                how = "HatchClick";
                ok = env_.call(hit, kHatchEvent, {});
            }
            else if (env_.flag("ientoggle", 1) == 1)
            {
                how = "Toggle";
                ok = env_.call(hit, "Toggle", {});
                bool n2 = false;
                bool g2 = env_.prop_bool(hit, "bEnabled", n2);
                if (!g2 || n2 != want)
                {
                    how = "Toggle+SetEnabled";
                    ok = env_.call(hit, "SetEnabled", {Arg::boolean(want)});
                }
            }
            else
                ok = env_.call(hit, "SetEnabled", {Arg::boolean(want)});
            env_.call(hit, "StateChange", {});
            if (env_.flag("ienanim", 0) == 1)
            {
                for (const char *cn : {"SkeletalMesh", "Hatch", "Mesh"})
                {
                    bool okA = env_.set_anim_door_state(hit, cn, want ? 0 : 1);
                    if (okA)
                    {
                        how += fmt("+DoorState%d", want ? 0 : 1);
                        break;
                    }
                }
                if (env_.call(hit, "PauseSkeletalComponent", {Arg::boolean(false)}))
                    how += "+Unpause";
            }
            env_.log(fmt("world.ien_apply ok=%d act=%s want=%d key=%s", ok ? 1 : 0, lf_q(how + "+StateChange").c_str(),
                         st == '1' ? 1 : 0, k.c_str()));
        }
        I.seen[k] = want;
        IenApp a;
        a.w = wants;
        a.at = now;
        I.app[k] = a;
        aux_of(this).ien_activeUntil = std::max(aux_of(this).ien_activeUntil, now + 4.0);
        std::string lk;
        if (door_key(hit, lk) && lk != k)
        {
            I.seen[lk] = want;
            I.app[lk] = a;
        }
        if (env_.flag("ienprompt", 0) == 1 && !mk.empty())
        {
            IenPm pm;
            pm.mask = mk;
            pm.at = now + 1.5;
            I.pm[k] = pm;
        }
    }
    if (!lock_on())
        return;
    std::vector<std::string> pk;
    for (auto &[k, p] : I.bpend)
        if (!bhave.count(k))
            pk.push_back(k);
    for (auto &k : pk)
        ien_break(k, now, &iensOnce);
}

bool World::ien_break(const std::string &k, double now, ListOnce *list)
{
    Ien &I = ien_;
    bool lon = lock_on();
    auto pit = I.bpend.find(k);
    bool has_pn = lon && pit != I.bpend.end();
    if (has_pn && now - pit->second.at < (pit->second.n < 10 ? 2 : 10))
        return false;
    if (I.brk.count(k) && I.brk[k])
        return true;
    I.brk[k] = true;
    std::vector<Ref> local;
    const std::vector<Ref> *objs = list ? &list->get(env_, "InteractableObject") : nullptr;
    if (!objs)
    {
        env_.list_class("InteractableObject", local);
        objs = &local;
        ++g_worldListCalls;
        g_worldListEntries += local.size();
    }
    Ref hit = key_find(*objs, k, list ? &list->idx : nullptr);
    if (!hit)
    {
        I.brk.erase(k);
        if (!lon)
        {
            env_.log("world.ien_break_miss why=not_found pending=0 key=" + k);
            return false;
        }
        int n = (has_pn ? pit->second.n : 0) + 1;
        if (n == 1)
            env_.log("world.ien_break_miss why=not_found pending=1 key=" + k);
        if (n > 200)
        {
            I.bpend.erase(k);
            env_.log("world.ien_break_giveup why=not_found key=" + k);
        }
        else
            I.bpend[k] = DoorPend{"b", now, n};
        return false;
    }
    I.bpend.erase(k);
    if (qobj::skip_sync(qobj_on(), env_.quest_obj(hit)))
    {
        I.brk.erase(k);
        if (I.qmiss.insert("b" + k).second)
            env_.log("world.objstate_skip why=quest_obj src=break key=" + k + " cls=" + env_.class_name(hit));
        return true;
    }
    std::string lk;
    if (door_key(hit, lk) && lk != k)
    {
        I.brk[lk] = true;
        I.bseen[lk] = true;
    }
    bool cur_broken = false;
    bool got = env_.prop_bool(hit, "bBroken", cur_broken);
    bool ok = true;
    std::string ev = (lon && !(got && cur_broken)) ? brk_event(hit) : std::string();
    if (!ev.empty())
    {
        bool rok = env_.call(hit, ev.c_str(), {});
        bool rb = false;
        bool have_rb = env_.prop_bool(hit, "bBroken", rb);
        env_.log(fmt("world.ien_break_replay ok=%d key=%s cls=%s broken=%s", rok ? 1 : 0, k.c_str(),
                     env_.class_name(hit).c_str(), have_rb ? (rb ? "1" : "0") : "nil"));
        if (have_rb && rb)
            return true;
    }
    if (!(got && cur_broken))
        ok = env_.call(hit, "SetBroken", {Arg::boolean(true)});
    env_.call(hit, "StateChange", {});
    bool nb = false;
    bool have_nb = env_.prop_bool(hit, "bBroken", nb);
    aux_of(this).ien_activeUntil = std::max(aux_of(this).ien_activeUntil, now + 4.0);
    env_.log(fmt("world.ien_break_apply ok=%d act=set_broken key=%s broken=%s", ok ? 1 : 0, k.c_str(),
                 have_nb ? (nb ? "1" : "0") : "nil"));
    return true;
}

void World::ien_scan(double now, const Vec3 &lpos)
{
    Ien &I = ien_;
    auto &aux = aux_of(this);
    const double base_period = env_.flag("iensec", 1);
    bool moved_far = !aux.ien_hasScanPos;
    if (!moved_far)
    {
        const double dx = lpos.x - aux.ien_scanX;
        const double dy = lpos.y - aux.ien_scanY;
        const double dz = lpos.z - aux.ien_scanZ;
        moved_far = (dx * dx + dy * dy + dz * dz) >= 1000.0 * 1000.0;
    }
    const bool active = (I.list_at == 0) || !I.pm.empty() || !I.bpend.empty() || !I.out.empty() || !I.bout.empty() ||
                        (now < aux.ien_activeUntil);
    double period = base_period;
    if (!moved_far && !active)
    {
        const double idle_sec = env_.is_host() ? 2.5 : 3.0;
        if (period < idle_sec)
            period = idle_sec;
    }
    const bool due = aux.ien_forceScan || (I.list_at == 0 && !aux.ien_hasScanPos) || (now - I.list_at >= period) ||
                     (moved_far && aux.ien_hasScanPos);
    if (!due)
        return;
    aux.ien_forceScan = false;
    if (!aux.ien_hasScanPos || moved_far)
        aux.ien_activeUntil = std::max(aux.ien_activeUntil, now + 4.0);
    aux.ien_hasScanPos = true;
    aux.ien_scanX = lpos.x;
    aux.ien_scanY = lpos.y;
    aux.ien_scanZ = lpos.z;
    I.list_at = now;
    double rr = env_.flag("ienr", 4500);
    double r2 = rr * rr;
    double brr = std::max(rr, env_.flag("ienbrkr", 15000));
    double br2 = brr * brr;
    std::vector<Ref> objs;
    env_.list_class("InteractableObject", objs);
    bool keyfix = env_.flag("keyfix", 0) == 1;
    double echo = env_.flag("ienecho", 10);
    for (Ref o : objs)
    {
        if (!env_.valid(o))
            continue;
        Vec3 q;
        if (!env_.location(o, q))
            continue;
        double d2 = d2xy(q, lpos);
        if (d2 > br2)
            continue;
        if (qobj::skip_sync(qobj_on(), env_.quest_obj(o)))
            continue;
        if (is_hub_autodoor(env_, o))
            continue;
        bool en = false;
        if (!env_.prop_bool(o, "bEnabled", en))
            continue;
        std::string k = key_of(q);
        bool br = false;
        bool has_br = env_.prop_bool(o, "bBroken", br);
        auto bs = I.bseen.find(k);
        if (has_br && br && bs != I.bseen.end() && !bs->second && !(I.brk.count(k) && I.brk[k]))
        {
            I.brk[k] = true;
            bool dup = false;
            for (auto &b : I.bout)
                if (b.first == k)
                {
                    b.second = now;
                    dup = true;
                }
            if (!dup)
                I.bout.push_back({k, now});
            aux.ien_activeUntil = std::max(aux.ien_activeUntil, now + 4.0);
            env_.log("world.ien_broken key=" + k);
            if (actor_tapped(env_, aux, o, now))
                env_.flush_out();
        }
        if (has_br && !br && bs != I.bseen.end() && bs->second)
            nola::diag::note("D4|ien|" + k, "unbreak-not-sent", now,
                             [&] { return "world.ien_unbreak why=one_way key=" + k; });
        if (has_br)
            I.bseen[k] = br;
        if (d2 > r2)
            continue;
        auto sit = I.seen.find(k);
        if (sit == I.seen.end())
        {
            I.seen[k] = en;
            continue;
        }
        bool s = sit->second;
        const IenApp *ap = nullptr;
        auto ait = I.app.find(k);
        if (ait != I.app.end())
            ap = &ait->second;
        std::string foundk;
        if (s != en && !ap && keyfix)
        {
            std::string kp;
            long x, y, z;
            if (key_parts(k, kp, x, y, z))
            {
                long t = (long)env_.flag("keytol", 1);
                for (long dx = -t; dx <= t && !ap; ++dx)
                    for (long dy = -t; dy <= t && !ap; ++dy)
                        for (long dz = -t; dz <= t && !ap; ++dz)
                        {
                            auto a2 = I.app.find(fmt("%s%ld,%ld,%ld", kp.c_str(), x + dx, y + dy, z + dz));
                            if (a2 != I.app.end())
                                ap = &a2->second;
                        }
            }
        }
        if (s != en && ap && now - ap->at < echo)
        {
            nola::diag::note("D4|ien|" + k, "echo-swallow", now, [&] {
                return fmt("world.ien_echo_swallow key=%s state=%s dt_s=%.3f win_s=%.3f", k.c_str(), en ? "on" : "off",
                           now - ap->at, echo);
            });
            I.seen[k] = en;
            continue;
        }
        if (s != en)
        {
            I.seen[k] = en;
            IenOut e;
            e.key = k;
            e.en = en;
            e.at = now;
            std::string cn = env_.class_name(o);
            if (env_.flag("ienprompt", 0) == 1 && cn.compare(0, 8, kLeverPrefix) == 0)
                e.mask = ien_mask(o);
            put_out(I.out, k, std::move(e));
            aux.ien_activeUntil = std::max(aux.ien_activeUntil, now + 4.0);
            env_.log(fmt("world.ien_state key=%s on=%d", k.c_str(), en ? 1 : 0));
            if (actor_tapped(env_, aux, o, now))
                env_.flush_out();
        }
    }
}

bool World::ien_table()
{
    if (!ien_logged_)
    {
        ien_logged_ = true;
        load();
        if (tab_.have_actions)
            env_.log(fmt("world.ien_tab_load ok=1 file=s2u_actions.tsv classes=%d", (int)tab_.actions.size()));
        else
            env_.log("world.ien_tab_load ok=0 why=missing file=s2u_actions.tsv");
    }
    return tab_.have_actions;
}

void World::ien_tick()
{
    if (env_.flag("ien", 0) != 1)
        return;
    Vec3 lpos;
    int64_t pid = 0;
    if (!env_.local_pawn(lpos, pid))
        return;
    double now = env_.now();
    Ien &I = ien_;
    auto &aux = aux_of(this);
    {
        std::string gkey;
        bool gopen = true;
        if (env_.gate(gkey, gopen))
        {
            if (aux.ien_wkey && *aux.ien_wkey != gkey)
            {
                env_.log("world.ien_reset why=pawn_changed");
                ien_reset(I, vm_p_);
                aux.ien_hasScanPos = false;
                aux.ien_activeUntil = now + 4.0;
            }
            aux.ien_wkey = gkey;
        }
        std::string lvl;
        if (env_.level_name(lvl))
        {
            if (aux.ien_level && *aux.ien_level != lvl)
            {
                ien_reset(I, vm_p_);
                aux.ien_hasScanPos = false;
                aux.ien_activeUntil = now + 4.0;
                env_.log("world.ien_reset why=level_changed level=" + lf_q(lvl.substr(0, 60)));
            }
            aux.ien_level = lvl;
        }
    }
    if (env_.is_host() && lock_on())
    {
        int sn = mc_on() ? sessions_all() : env_.peer_sessions();
        if (I.sess && *I.sess != sn)
        {
            int c = 0;
            for (auto &[k, b] : I.brk)
            {
                auto bs = I.bseen.find(k);
                if (!b || bs == I.bseen.end() || !bs->second)
                    continue;
                bool dup = false;
                for (auto &o : I.bout)
                    if (o.first == k)
                    {
                        o.second = now;
                        dup = true;
                    }
                if (!dup)
                    I.bout.push_back({k, now});
                ++c;
            }
            if (c > 0)
            {
                aux.ien_activeUntil = std::max(aux.ien_activeUntil, now + 4.0);
                env_.log(fmt("world.ien_resend sid=%d broken=%d", sn, c));
            }
        }
        I.sess = sn;
    }
    ien_receive(now);
    ien_scan(now, lpos);
    qobj_tick(now);
}

bool World::qobj_on()
{
    return env_.flag("qobjsync", 1) == 1;
}

bool World::qobj_read(Ref o, qobj::ObjState &s)
{
    bool b = false;
    s.hid = env_.prop_bool(o, "bHidden", b) && b;
    s.en = !env_.prop_bool(o, "bEnabled", b) || b;
    s.br = env_.prop_bool(o, "bBroken", b) && b;
    s.st = -1;
    std::vector<NamedRef> cs;
    env_.owned_components(o, "TopazScannerComponent", cs);
    int v = 0;
    if (!cs.empty() && env_.call_int(cs[0].ref, "GetCurrentState", v))
        s.st = v;
    return true;
}

void World::qobj_tick(double now)
{
    if (!qobj_on())
        return;
    Ien &I = ien_;
    auto &aux = aux_of(this);
    std::string rem;
    const bool has_rem = !env_.is_host() && env_.remote("QO", rem) && !rem.empty();
    const double base_period = env_.flag("iensec", 1);
    const bool active = (I.qlist_at == 0) || has_rem || (now < aux.ien_activeUntil);
    double period = base_period;
    if (!active)
    {
        const double idle_sec = env_.is_host() ? 2.5 : 3.0;
        if (period < idle_sec)
            period = idle_sec;
    }
    if (I.qlist_at != 0 && now - I.qlist_at < period)
        return;
    I.qlist_at = now;
    std::vector<Ref> objs;
    env_.list_class("InteractableObject", objs);
    if (env_.is_host())
    {
        for (Ref o : objs)
        {
            if (!env_.valid(o) || !env_.quest_obj(o))
                continue;
            Vec3 q;
            if (!env_.location(o, q))
                continue;
            std::string k = key_of(q);
            qobj::ObjState s;
            qobj_read(o, s);
            std::string e = qobj::enc(s);
            auto it = I.qst.find(k);
            if (it != I.qst.end() && it->second == e)
                continue;
            I.qst[k] = e;
            aux.ien_activeUntil = std::max(aux.ien_activeUntil, now + 4.0);
            env_.log(fmt("world.objstate cls=%s key=%s vis=%d active=%d broken=%d state=%d", env_.class_name(o).c_str(),
                         k.c_str(), s.hid ? 0 : 1, s.en ? 1 : 0, s.br ? 1 : 0, s.st));
        }
        return;
    }
    if (!has_rem)
        return;
    KeyIndex objIdx;
    for (auto &ent : split_nonempty(rem, '|'))
    {
        std::string k;
        qobj::ObjState want;
        if (!qobj::wire_parse(ent, k, want))
            continue;
        Ref hit = key_find(objs, k, &objIdx);
        if (!hit || !env_.valid(hit))
        {
            if (I.qmiss.insert("Q" + k).second)
                env_.log("world.objstate_miss why=not_found pending=1 key=" + k);
            continue;
        }
        qobj::ObjState have;
        qobj_read(hit, have);
        std::vector<qobj::Step> calls;
        int steps = qobj::plan(have, want, calls);
        std::string how;
        for (auto &c : calls)
        {
            bool ok = env_.call(hit, c.fn.c_str(), {Arg::boolean(c.arg)});
            if (!how.empty())
                how += ',';
            how += c.fn + "(" + tf(c.arg) + ")" + (ok ? "" : "!err");
        }
        if (steps > 0)
        {
            std::vector<NamedRef> cs;
            env_.owned_components(hit, "TopazScannerComponent", cs);
            int done = 0;
            for (int i = 0; i < steps && i < 5 && !cs.empty(); ++i)
            {
                if (!env_.call(cs[0].ref, "ChangeState", {}))
                    break;
                ++done;
            }
            if (!how.empty())
                how += ',';
            how += fmt("ChangeState:%d/%d", done, steps);
        }
        qobj::ObjState after;
        qobj_read(hit, after);
        std::string base = qobj::enc(want) + "|" + qobj::enc(after) + "|";
        auto ap = I.qapp.find(k);
        if (ap != I.qapp.end() && (how.empty() ? ap->second.rfind(base, 0) == 0 : ap->second == base + how))
        {
            if (how.empty())
                ap->second = base;
            continue;
        }
        I.qapp[k] = base + how;
        aux.ien_activeUntil = std::max(aux.ien_activeUntil, now + 4.0);
        std::string cls = env_.class_name(hit);
        env_.log(fmt("world.objstate cls=%s key=%s vis=%d active=%d broken=%d state=%d", cls.c_str(), k.c_str(),
                     after.hid ? 0 : 1, after.en ? 1 : 0, after.br ? 1 : 0, after.st) +
                 (how.empty() ? std::string(" match=host") : " via=" + lf_q(how) + " host=" + qobj::enc(want)));
    }
}

std::string World::out_qo()
{
    Ien &I = ien_;
    if (!qobj_on() || !env_.is_host() || I.qst.empty())
        return std::string();
    std::string s = "#QO:";
    bool first = true;
    for (auto &[k, e] : I.qst)
    {
        if (!first)
            s += '|';
        first = false;
        s += k + ";" + e;
    }
    return s;
}

std::string World::out_p()
{
    Ien &I = ien_;
    double now = env_.now();
    double hold = env_.flag("ienhold", 6);
    std::vector<std::string> t;
    std::vector<IenOut> keep;
    for (auto &e : I.out)
    {
        if (now - e.at < hold)
        {
            t.push_back(e.key + ";" + (e.en ? "1" : "0") + (e.mask.empty() ? "" : ";m" + e.mask));
            keep.push_back(e);
        }
    }
    I.out = std::move(keep);
    std::vector<std::pair<std::string, double>> bk;
    for (auto &b : I.bout)
    {
        if (now - b.second < hold)
        {
            t.push_back(b.first + ";b");
            bk.push_back(b);
        }
    }
    I.bout = std::move(bk);
    if (t.empty())
        return std::string();
    std::string s = "#P:";
    for (size_t i = 0; i < t.size(); ++i)
    {
        if (i)
            s += '|';
        s += t[i];
    }
    return s;
}

void World::anom_ensure_tab()
{
    if (!anom_logged_)
    {
        anom_logged_ = true;
        load();
        if (tab_.have_anomaly)
            env_.log(fmt("world.anom_tab ok=1 file=s2u_anomaly.tsv rows=%d", (int)tab_.anomaly.size()));
        else
            env_.log("world.anom_tab ok=0 why=missing file=s2u_anomaly.tsv");
    }
}

void World::anom_frame_rx()
{
    if (env_.flag("anomsync", 0) != 1)
    {
        anom_roam_release_all("anomsync_off");
        return;
    }
    anom_ensure_tab();
    Anom &A = anom_;
    double now = env_.now();
    if (mc_on())
    {
        for (int v = 0; v < env_.views(); ++v)
        {
            std::string rv;
            if (!env_.view_loopback(v) && env_.remote_view("AN", rv, v))
                anom_recv(rv, v == 0 ? std::string() : std::to_string(v) + "/", now, "frame");
        }
    }
    else
    {
        bool echo = env_.peer_loopback();
        std::string rem;
        if (!echo && env_.remote("AN", rem))
            anom_recv(rem, std::string(), now, "frame");
    }
    for (auto it = A.seen.begin(); it != A.seen.end();)
    {
        if (now - it->second > 30)
            it = A.seen.erase(it);
        else
            ++it;
    }
    for (auto it = A.forcedUntil.begin(); it != A.forcedUntil.end();)
    {
        if (now >= it->second)
        {
            A.forcedAt.erase(it->first);
            it = A.forcedUntil.erase(it);
        }
        else
            ++it;
    }
    for (auto it = A.activeSent.begin(); it != A.activeSent.end();)
    {
        if (now - it->second > 10.0)
            it = A.activeSent.erase(it);
        else
            ++it;
    }
    for (auto it = A.localActAt.begin(); it != A.localActAt.end();)
    {
        if (now - it->second > 10.0)
            it = A.localActAt.erase(it);
        else
            ++it;
    }
    for (auto it = A.localActiveAt.begin(); it != A.localActiveAt.end();)
    {
        if (now - it->second > 10.0)
            it = A.localActiveAt.erase(it);
        else
            ++it;
    }
    if (env_.is_host())
        anom_roam_release_all("host");
    else if (sessions_all() == 0)
        anom_roam_release_all("session_end");
    else
        anom_roam_apply(now);
    A.clickerSent.erase(std::remove_if(A.clickerSent.begin(), A.clickerSent.end(),
                                       [now](const ClickerSent &s) { return now - s.at >= 1.0; }),
                        A.clickerSent.end());
    anom_wake_expire(now);
    for (auto it = A.aaSeen.begin(); it != A.aaSeen.end();)
    {
        if (now - it->second > 30)
            it = A.aaSeen.erase(it);
        else
            ++it;
    }
}

void World::anom_tick()
{
    if (env_.flag("anomsync", 0) != 1)
        return;
    anom_ensure_tab();
    Anom &A = anom_;
    Vec3 pp;
    int64_t pid = 0;
    if (!env_.local_pawn(pp, pid))
        return;
    anom_shotpop_tick(env_.now());
    {
        bool changed = false;
        if (!A.lastPid || *A.lastPid != pid)
        {
            if (A.lastPid)
                changed = true;
            A.lastPid = pid;
        }
        std::string lvl;
        if (env_.level_name(lvl))
        {
            if (A.lastLevel && *A.lastLevel != lvl)
                changed = true;
            A.lastLevel = lvl;
        }
        if (changed)
        {
            env_.clicker_cache_invalidate();
            A.moveProbed.clear();
            // Arch anomaly classes come from the placed level actors, so a new level invalidates the whole cache.
            A.arch.clear();
            A.archScanAt = -1e9;
            A.aaApplied.clear();
            A.aaSeen.clear();
            anom_roam_release_all("level");
            A.rootSeen.clear();
            A.roamSeen.clear();
            A.moveRefs.clear();
        }
    }
    double now = env_.now();
    const bool dbg = (env_.flag("nlogdebug", 0) != 0) || nola::diag::enabled();
    if (tab_.have_anomaly)
    {
        const bool movedFar = !A.hasScanPos || ((pp.x - A.scanPos.x) * (pp.x - A.scanPos.x) +
                                                (pp.y - A.scanPos.y) * (pp.y - A.scanPos.y) +
                                                (pp.z - A.scanPos.z) * (pp.z - A.scanPos.z)) > 1000.0 * 1000.0;
        if (now >= A.list_at || movedFar)
        {
            A.list_at = now + 4;
            A.hasScanPos = true;
            A.scanPos = pp;
            double R = env_.flag("anomr", 6000);
            std::unordered_map<uint64_t, MoveEnt> prevMove;
            for (auto &m : A.moveRefs)
                prevMove[ref_key(m.ref)] = std::move(m);
            std::vector<MoveEnt> newMove;
            std::unordered_map<uint64_t, wl::RootObs> nextSeen;
            std::vector<AnomEnt> L;
            std::vector<Ref> objs;
            env_.list_class("Anomaly", objs);
            // Bubbles near a remote player also go on the probe list (nearest first, capped): the pop is only visible
            // to this peer's simulation, and the player standing next to it cannot report it from here.
            const double peerR = anom_peer_radius();
            const double peerListR = peerR + 500.0;
            static const std::vector<Vec3> kNoPeers;
            const std::vector<Vec3> &peers = peerR > 0 ? anom_peers(now) : kNoPeers;
            std::vector<std::pair<double, AnomEnt>> peerExtra;
            for (Ref o : objs)
            {
                if (!env_.valid(o))
                    continue;
                std::string c = first_token(env_.full_name(o));
                Vec3 q;
                const bool haveQ = env_.location(o, q);
                if (haveQ)
                {
                    // Motion detector: a root that travelled on two consecutive scans is a wanderer from then on,
                    // whatever its class is called.
                    const uint64_t rk = ref_key(o);
                    auto ps = A.rootSeen.find(rk);
                    wl::RootObs obs;
                    // A table row without `sm=1` is an explicit "this class stays put": motion never overrides it.
                    const auto trow = tab_.anomaly.find(c);
                    const bool detectable = trow == tab_.anomaly.end();
                    if (detectable &&
                        wl::roam_observe(ps == A.rootSeen.end() ? nullptr : &ps->second, q.x, q.y, q.z, now,
                                         kRoamDetectCm, kRoamSpeedCap, obs) &&
                        A.roamSeen.insert(rk).second)
                        env_.log(
                            fmt("world.anom_move act=detected cls=%s pos=%.0f,%.0f,%.0f", c.c_str(), q.x, q.y, q.z));
                    nextSeen[rk] = obs;
                }
                const bool moving = anom_roaming(o, c);
                if (moving && haveQ &&
                    ((q.x - pp.x) * (q.x - pp.x) + (q.y - pp.y) * (q.y - pp.y) < R * R ||
                     (!peers.empty() && anom_peer_d2(q, now) < R * R)))
                {
                    MoveEnt me{o, c};
                    auto pit = prevMove.find(ref_key(o));
                    if (pit != prevMove.end())
                    {
                        me.txAt = pit->second.txAt;
                        me.txPos = pit->second.txPos;
                        me.hasTx = pit->second.hasTx;
                        me.lastSeq = pit->second.lastSeq;
                    }
                    newMove.push_back(std::move(me));
                }
                auto row = tab_.anomaly.find(c);
                if (row == tab_.anomaly.end())
                    continue;
                if (!haveQ)
                    continue;
                bool peerOnly = false;
                double peerD2 = 0;
                if ((q.x - pp.x) * (q.x - pp.x) + (q.y - pp.y) * (q.y - pp.y) >= R * R)
                {
                    if (peers.empty() || !is_bubble_anom_cls(c))
                        continue;
                    peerD2 = anom_peer_d2(q, now);
                    if (peerD2 > peerListR * peerListR)
                        continue;
                    peerOnly = true;
                }
                Vec3 s{1, 1, 1};
                Vec3 s2;
                if (env_.call_vec(o, "GetActorScale3D", s2))
                    s = s2;
                AnomEnt a;
                a.key = fmt("%.0f,%.0f,%.0f", q.x, q.y, q.z);
                a.cls = c;
                a.ref = o;
                a.x = q.x;
                a.y = q.y;
                a.z = q.z;
                a.r = row->second.r * std::max(s.x, s.y);
                a.h = row->second.h * s.z;
                a.cd = std::max((double)row->second.cd, env_.flag("anomcd", 3));
                a.peerOnly = peerOnly;
                a.roam = moving;
                if (is_bubble_anom_cls(c))
                {
                    int sr = 0, sh = 0;
                    if (env_.anom_shape_bounds(o, sr, sh) && sr > 0)
                        a.br = std::min(std::max((double)sr, 100.0), 300.0);
                }
                if (peerOnly)
                    peerExtra.emplace_back(peerD2, std::move(a));
                else
                    L.push_back(std::move(a));
            }
            constexpr size_t kPeerBubbleCap = 32;
            if (peerExtra.size() > kPeerBubbleCap)
            {
                std::partial_sort(peerExtra.begin(), peerExtra.begin() + (std::ptrdiff_t)kPeerBubbleCap,
                                  peerExtra.end(), [](const auto &l, const auto &r) { return l.first < r.first; });
                peerExtra.resize(kPeerBubbleCap);
            }
            for (auto &pe : peerExtra)
                L.push_back(std::move(pe.second));
            A.list = std::move(L);
            A.moveRefs = std::move(newMove);
            A.rootSeen = std::move(nextSeen);
            for (auto it = A.roamSeen.begin(); it != A.roamSeen.end();)
                it = A.rootSeen.count(*it) ? std::next(it) : A.roamSeen.erase(it);
            // pwrldiag>=2: one-shot dump of the non-AAnomaly actor classes within 12 m of the pawn. Anomalous
            // field props such as the Electro water tornado (777356,708648,215) and the Arch anomalies are plain
            // AActors, so list_class("Anomaly") can never see them (F10).
            const double nearMoved = (pp.x - A.nearScanPos.x) * (pp.x - A.nearScanPos.x) +
                                     (pp.y - A.nearScanPos.y) * (pp.y - A.nearScanPos.y) +
                                     (pp.z - A.nearScanPos.z) * (pp.z - A.nearScanPos.z);
            if (env_.flag("pwrldiag", 0) >= 2 && (A.nearScanPid != pid || nearMoved > 3000.0 * 3000.0))
            {
                A.nearScanPid = pid;
                A.nearScanPos = pp;
                std::vector<Ref> actors;
                env_.list_class("Actor", actors);
                struct NearRow
                {
                    double d2;
                    std::string cls;
                };
                std::vector<NearRow> hits;
                std::set<std::string> seenCls;
                size_t examined = 0;
                const bool trunc = actors.size() > 6000;
                for (Ref o : actors)
                {
                    if (examined >= 6000)
                        break;
                    ++examined;
                    if (!env_.valid(o))
                        continue;
                    Vec3 q;
                    if (!env_.location(o, q))
                        continue;
                    const double dx = q.x - pp.x, dy = q.y - pp.y, dz = q.z - pp.z;
                    const double d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 > 1200.0 * 1200.0)
                        continue;
                    std::string oc = first_token(env_.full_name(o));
                    if (oc.empty() || oc.find("Default__") != std::string::npos || tab_.anomaly.count(oc))
                        continue;
                    if (!seenCls.insert(oc).second)
                        continue;
                    hits.push_back(NearRow{d2, std::move(oc)});
                }
                std::sort(hits.begin(), hits.end(), [](const NearRow &a, const NearRow &b) { return a.d2 < b.d2; });
                int nearLogged = 0;
                for (const NearRow &h : hits)
                {
                    if (nearLogged++ >= 24)
                        break;
                    env_.log(fmt("world.anom_near near=%s dist_cm=%.0f", h.cls.c_str(), std::sqrt(h.d2)));
                }
                env_.log(fmt("world.anom_near_scan ok=1 actors=%zu examined=%zu near=%zu trunc=%d", actors.size(),
                             examined, hits.size(), trunc ? 1 : 0));
            }
        }
        bool pushedEnter = false;
        for (auto &a : A.list)
        {
            if (a.roam && env_.valid(a.ref))
            {
                Vec3 mq;
                if (env_.location(a.ref, mq))
                {
                    std::string oldKey = a.key;
                    a.x = mq.x;
                    a.y = mq.y;
                    a.z = mq.z;
                    a.key = fmt("%.0f,%.0f,%.0f", mq.x, mq.y, mq.z);
                    if (oldKey != a.key && A.inside.erase(oldKey) > 0)
                        A.inside[a.key] = true;
                }
            }
            // Both peers watch their own bubble effect: a client pop is relayed to the host the same way a host pop
            // reaches a client, and the receiver claims it so it is never echoed back.
            if (is_bubble_anom_cls(a.cls) && env_.valid(a.ref))
            {
                // Peer-only means outside this pawn's own range right now, not just when the list was built.
                const double ownR = env_.flag("anomr", 6000);
                const bool outsideOwn = (a.x - pp.x) * (a.x - pp.x) + (a.y - pp.y) * (a.y - pp.y) >= ownR * ownR;
                anom_bubble_probe(a.ref, a.cls, a.key, Vec3{a.x, a.y, a.z}, now, a.peerOnly && outsideOwn);
            }
            bool inside = (a.x - pp.x) * (a.x - pp.x) + (a.y - pp.y) * (a.y - pp.y) <= a.r * a.r &&
                          std::fabs(pp.z - a.z) <= std::max(a.h, 200.0);
            auto st = A.sent.find(a.key);
            double last = st == A.sent.end() ? -1e9 : st->second;
            const bool isClicker = a.cls.find("Clicker") != std::string::npos;
            if (!isClicker && !a.roam && inside && !A.inside.count(a.key) && now - last >= a.cd)
            {
                A.sent[a.key] = now;
                ++A.seq;
                std::string e = fmt("%d;%s;%s", A.seq, a.cls.c_str(), a.key.c_str());
                A.out.push_back(AnomOut{e, now + 3});
                pushedEnter = true;
                env_.log("world.anom_enter ent=" + e + (dbg ? anom_dbg_sfx(now, "tick100") : std::string()));
            }
            if (inside)
                A.inside[a.key] = true;
            else
                A.inside.erase(a.key);
        }
        if (pushedEnter)
            env_.flush_out_p0();
    }
    // Wanderers (listed or not): probe once, keep the idle effect alive on both peers.
    for (auto &m : A.moveRefs)
    {
        if (!env_.valid(m.ref))
            continue;
        if (env_.flag("pwrldiag", 0) >= 1 && A.moveProbed.insert(ref_key(m.ref)).second)
        {
            Vec3 mq;
            const bool haveQ = env_.location(m.ref, mq);
            anom_roam_probe(m.ref, m.cls, haveQ ? fmt("%.0f,%.0f,%.0f", mq.x, mq.y, mq.z) : std::string("-"));
        }
        // The circus orbs keep a visible but stopped IdleParticle when the effect is re-enabled after the
        // actor was pooled, which renders the fireball as nothing. Wake it on both peers.
        anom_move_wake(m.ref, m.cls, now);
    }
    if (env_.is_host() && !A.moveRefs.empty())
    {
        const double mr = std::min(env_.flag("anomr", 6000), 6000.0);
        const double mr2 = mr * mr;
        const double peerCap = anom_peer_radius() > 0 ? mr2 : -1.0;
        for (auto &m : A.moveRefs)
        {
            if (!env_.valid(m.ref))
                continue;
            Vec3 q;
            if (!env_.location(m.ref, q))
                continue;
            // The host's own range, or a remote player's: a ball next to the joiner has to move there too.
            if ((q.x - pp.x) * (q.x - pp.x) + (q.y - pp.y) * (q.y - pp.y) > mr2 &&
                !(peerCap > 0 && anom_peer_d2(q, now) <= peerCap))
                continue;
            if (now - m.txAt < 0.2)
                continue;
            const double dx = q.x - m.txPos.x, dy = q.y - m.txPos.y, dz = q.z - m.txPos.z;
            if (m.hasTx && (dx * dx + dy * dy + dz * dz) < 30.0 * 30.0 && now - m.txAt < 1.0)
                continue;
            m.txAt = now;
            m.txPos = q;
            m.hasTx = true;
            ++A.seq;
            std::string e = fmt("%d;%s;%.0f,%.0f,%.0f;M", A.seq, m.cls.c_str(), q.x, q.y, q.z);
            if (m.lastSeq > 0)
            {
                const std::string prevPfx = std::to_string(m.lastSeq) + ";";
                A.out.erase(std::remove_if(A.out.begin(), A.out.end(),
                                           [&prevPfx](const AnomOut &o) {
                                               return o.e.size() > prevPfx.size() + 2 &&
                                                      o.e.compare(0, prevPfx.size(), prevPfx) == 0 &&
                                                      o.e.compare(o.e.size() - 2, 2, ";M") == 0;
                                           }),
                            A.out.end());
            }
            m.lastSeq = A.seq;
            A.out.push_back(AnomOut{e, now + 0.5});
            ++A.stats.mv_tx;
            ++A.mvTxSince;
            if (now - A.relayTxAt >= kRelayGapSec)
            {
                A.relayTxAt = now;
                ++A.seq;
                A.out.push_back(AnomOut{fmt("%d;Roam;0,0,0;R", A.seq), now + 3});
            }
            if (now - A.mvTxLogAt >= 2.0)
            {
                env_.log(fmt("world.anom_move_tx cls=%s pos=%.0f,%.0f,%.0f seq=%d n=%d", m.cls.c_str(), q.x, q.y, q.z,
                             A.seq, A.mvTxSince));
                A.mvTxLogAt = now;
                A.mvTxSince = 0;
            }
        }
        anom_hunt_tick(now);
    }
    if (nola::diag::enabled())
    {
        const AnomEnt *z = nullptr;
        for (auto &a : A.list)
            if (A.inside.count(a.key))
            {
                z = &a;
                break;
            }
        const char *cause = z ? "inside" : "outside";
        if (now - A.diagAt >= 1.0 || cause != A.diagCause)
        {
            A.diagAt = now;
            A.diagCause = cause;
            int art = 0;
            std::string artSrc = "none";
            if (z)
            {
                std::vector<Ref> objs;
                env_.list_class("Artifact", objs);
                for (Ref o : objs)
                {
                    Vec3 q;
                    if (!env_.valid(o) || !env_.location(o, q))
                        continue;
                    if ((q.x - z->x) * (q.x - z->x) + (q.y - z->y) * (q.y - z->y) + (q.z - z->z) * (q.z - z->z) <=
                        300.0 * 300.0)
                        ++art;
                }
                artSrc = "scan";
            }
            // Windows FILETIME ms (1601 epoch) to match x0::wall_ms() / Session::tb_.wall0.
            const long long wms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::system_clock::now().time_since_epoch())
                                      .count() +
                                  11644473600000LL;
            nola::diag::note("ANOM|zone|" + (z ? z->key : std::string("none")), cause, now, [&] {
                return "world.anom_zone zone=" + (z ? z->key : std::string("none")) +
                       " actor=" + (z ? z->cls : std::string("-")) + " class=" + (z ? z->cls : std::string("-")) +
                       " host_active=" + ((env_.is_host() && z) ? "1" : "0") +
                       " client_active=" + ((!env_.is_host() && z) ? "1" : "0") +
                       " pos=" + fmt("%.0f,%.0f,%.0f", pp.x, pp.y, pp.z) + " artifact_count=" + std::to_string(art) +
                       " source=" + artSrc + nola::time::st(wms);
            });
        }
    }
}

void World::anom_clicker_hit(const Vec3 &q)
{
    if (env_.flag("anomsync", 0) != 1)
        return;
    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z))
        return;
    anom_ensure_tab();
    Anom &A = anom_;
    Vec3 pp;
    int64_t pid = 0;
    if (!env_.local_pawn(pp, pid))
        return;
    const double dx = q.x - pp.x, dy = q.y - pp.y, dz = q.z - pp.z;
    const double d2 = dx * dx + dy * dy + dz * dz;
    const bool nearPlayer = d2 <= 1500.0 * 1500.0;
    const bool nearBolt = !nearPlayer && d2 <= 4500.0 * 4500.0 && env_.near_local_bolt(q, 500.0);
    // A gunshot can trip an anomaly far outside the player's own 15 m ring; keep the event while a local shot is
    // still fresh and the anomaly sits inside 60 m of the shooter.
    const bool nearShot = !nearPlayer && !nearBolt && d2 <= 6000.0 * 6000.0 && env_.recent_shot(0.75);
    if (!nearPlayer && !nearBolt && !nearShot)
    {
        ++A.hookFarSkip;
        ++A.stats.hook_far;
        return;
    }
    double now = env_.now();
    constexpr double kClickerDedupSec = 0.3;
    constexpr double kClickerDedupR2 = 150.0 * 150.0;
    A.clickerSent.erase(std::remove_if(A.clickerSent.begin(), A.clickerSent.end(),
                                       [now](const ClickerSent &s) { return now - s.at >= kClickerDedupSec; }),
                        A.clickerSent.end());
    for (const auto &s : A.clickerSent)
    {
        const double cx = s.x - q.x, cy = s.y - q.y, cz = s.z - q.z;
        if (cx * cx + cy * cy + cz * cz <= kClickerDedupR2)
            return;
    }
    A.clickerSent.push_back(ClickerSent{q.x, q.y, q.z, now});
    ++A.seq;
    ++A.hookTx;
    ++A.stats.clicker_tx;
    std::string key = fmt("%.0f,%.0f,%.0f", q.x, q.y, q.z);
    std::string e = fmt("%d;BP_ClickerAnomaly_C;%s", A.seq, key.c_str());
    A.out.push_back(AnomOut{e, now + 3});
    env_.flush_out_p0();
    const bool dbg = (env_.flag("nlogdebug", 0) != 0) || nola::diag::enabled();
    if (now - A.clickerTxLogAt >= 0.5)
    {
        int sup = A.clickerTxLogSup;
        A.clickerTxLogAt = now;
        A.clickerTxLogSup = 0;
        std::string supStr = sup > 0 ? fmt(" sup=%d", sup) : std::string();
        env_.log(fmt("world.anom_clicker_tx ent=%s dist_cm=%.0f bolt=%d shot=%d%s%s", e.c_str(), std::sqrt(d2),
                     nearBolt ? 1 : 0, nearShot ? 1 : 0, supStr.c_str(),
                     dbg ? anom_dbg_sfx(now, "clicker").c_str() : ""));
    }
    else
    {
        ++A.clickerTxLogSup;
    }
}

void World::anom_on_activate(Ref actor, const char *src, bool is_active_state)
{
    if (env_.flag("anomsync", 0) != 1)
        return;
    if (!env_.valid(actor))
        return;
    anom_ensure_tab();
    Anom &A = anom_;
    double now = env_.now();
    const bool dbg = (env_.flag("nlogdebug", 0) != 0) || nola::diag::enabled();
    uint64_t rawId = env_.actor_addr(actor);
    uintptr_t aid = (uintptr_t)(rawId ? rawId : ref_key(actor));
    if (aid)
    {
        // Record the local state timeline first: the echo branch below returns early, but a receiver needs
        // "is my own copy of this anomaly already active?" to answer why ForceActivateOnce stalls (F4).
        if (is_active_state)
            A.localActiveAt[aid] = now;
        else
            A.localActAt[aid] = now;
        auto fit = A.forcedUntil.find(aid);
        if (fit != A.forcedUntil.end() && now < fit->second)
        {
            ++A.hookSuppressedEcho;
            ++A.stats.hook_echo;
            auto fat = A.forcedAt.find(aid);
            const long long forcedDtMs =
                fat != A.forcedAt.end() ? (long long)std::llround((now - fat->second) * 1000.0) : -1;
            std::string c = first_token(env_.full_name(actor));
            env_.log(fmt("world.anom_hook_forced cls=%s stage=%s src=%s forced_dt_ms=%lld%s",
                         c.empty() ? "-" : c.c_str(), is_active_state ? "active" : "act", src && *src ? src : "unknown",
                         forcedDtMs, dbg ? anom_dbg_sfx(now, nullptr).c_str() : ""));
            return;
        }
    }
    std::string fn = env_.full_name(actor);
    if (fn.empty() || fn.find("Default__") != std::string::npos)
        return;
    std::string c = first_token(fn);
    if (c.empty() || !all_of_set(c, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"))
        return;
    if (c.find("Clicker") != std::string::npos || env_.class_chain_has(actor, "ClickerAnomaly", 4))
        return;
    // A wanderer's activation is the host's: a client copy is only ever driven by it.
    const bool roaming = anom_roaming(actor, c);
    if (roaming && !env_.is_host())
        return;
    auto it = tab_.anomaly.find(c);
    if (is_active_state && it != tab_.anomaly.end() && it->second.cd == 0)
    {
        ++A.stats.ambient_skip;
        return;
    }
    Vec3 pp;
    int64_t pid = 0;
    if (!env_.local_pawn(pp, pid))
        return;
    Vec3 q;
    if (!env_.location(actor, q))
        return;
    const double d2 = (q.x - pp.x) * (q.x - pp.x) + (q.y - pp.y) * (q.y - pp.y) + (q.z - pp.z) * (q.z - pp.z);
    const bool nearPlayer = d2 <= 1500.0 * 1500.0;
    const bool nearBolt = !nearPlayer && d2 <= 4500.0 * 4500.0 && env_.near_local_bolt(q, 500.0);
    // Gunshot-triggered anomalies outside the player's own ring still matter to the peer for 0.75 s after a shot.
    const bool nearShot = !nearPlayer && !nearBolt && d2 <= 6000.0 * 6000.0 && env_.recent_shot(0.75);
    // The other player's own ring counts as well: an activation next to them is relevant even when it is far from
    // this pawn.
    const double peerR = anom_peer_radius();
    const bool nearPeer = !nearPlayer && !nearBolt && !nearShot && peerR > 0 && anom_near_peer(q, peerR, now);
    if (!nearPlayer && !nearBolt && !nearShot && !nearPeer)
    {
        ++A.hookFarSkip;
        ++A.stats.hook_far;
        if (anom_peers(now).empty())
            ++A.stats.hook_far_nopeer;
        return;
    }
    AnomalyRow row{3, 200, 250, c};
    if (it != tab_.anomaly.end())
    {
        row = it->second;
    }
    else
    {
        int sr = 0, sh = 0;
        bool fromShape = env_.anom_shape_bounds(actor, sr, sh);
        if (fromShape)
        {
            row.r = sr;
            row.h = sh;
        }
        else
        {
            row.r = std::min(row.r, 500);
        }
        if (A.unseenLogged.insert(c).second)
            env_.log(fmt("world.anom_unlisted src=hook cls=%s cooldown_s=%d height_cm=%d radius_cm=%d shape=%d",
                         c.c_str(), row.cd, row.h, row.r, fromShape ? 1 : 0));
    }
    double cd = std::max((double)row.cd, env_.flag("anomcd", 3));
    std::string key = fmt("%.0f,%.0f,%.0f", q.x, q.y, q.z);
    // A wanderer's position changes constantly, so its rate limit is keyed by the actor instead.
    const std::string limitKey = roaming ? fmt("r%llx", (unsigned long long)aid) : key;
    if (is_active_state)
    {
        auto at = A.activeSent.find(limitKey);
        if (at != A.activeSent.end() && now - at->second < cd)
            return;
        A.activeSent[limitKey] = now;
    }
    else
    {
        auto st = A.sent.find(limitKey);
        if (st != A.sent.end() && now - st->second < cd)
            return;
        A.sent[limitKey] = now;
    }
    ++A.seq;
    ++A.hookTx;
    if (nearPeer)
        ++A.stats.hook_peer;
    if (is_active_state)
        ++A.stats.active_tx;
    else
        ++A.stats.act_tx;
    std::string e = is_active_state ? fmt("%d;%s;%s;2", A.seq, c.c_str(), key.c_str())
                                    : fmt("%d;%s;%s", A.seq, c.c_str(), key.c_str());
    A.out.push_back(AnomOut{e, now + 3});
    env_.flush_out_p0();
    // stage=2 is a distinct event, so it is never folded into an act line's sup counter.
    if (is_active_state || now - A.hookTxLogAt >= 0.2)
    {
        int sup = A.hookTxLogSup;
        A.hookTxLogAt = now;
        A.hookTxLogSup = 0;
        std::string supStr = sup > 0 ? fmt(" sup=%d", sup) : std::string();
        env_.log(fmt("world.anom_hook_tx src=%s stage=%s ent=%s dist_cm=%.0f bolt=%d shot=%d peer=%d%s%s",
                     src && *src ? src : "unknown", is_active_state ? "active" : "act", e.c_str(), std::sqrt(d2),
                     nearBolt ? 1 : 0, nearShot ? 1 : 0, nearPeer ? 1 : 0, supStr.c_str(),
                     dbg ? anom_dbg_sfx(now, nullptr).c_str() : ""));
    }
    else
    {
        ++A.hookTxLogSup;
    }
}

bool World::anom_wake_up(Ref actor, const char *src)
{
    Anom &A = anom_;
    if (!env_.valid(actor))
        return false;
    double now = env_.now();
    uint64_t rawId = env_.actor_addr(actor);
    uintptr_t aid = (uintptr_t)(rawId ? rawId : ref_key(actor));
    if (!aid)
        return false;
    auto it = A.tickWake.find(aid);
    if (it != A.tickWake.end())
    {
        // Already open: only extend the hold, so repeated peer requests do not rewrite the interval every frame.
        it->second.until = now + kAnomWakeHold;
        return true;
    }
    float before = -1.f;
    const bool readable = env_.actor_tick_interval(actor, false, before);
    float opened = 0.f;
    const bool ok = env_.actor_tick_interval(actor, true, opened);
    TickWake W;
    W.ref = actor;
    W.orig = before;
    W.saved = readable && before >= 0.f;
    W.until = now + kAnomWakeHold;
    A.tickWake[aid] = W;
    if (ok)
        ++A.stats.wake_ok;
    else
        ++A.stats.wake_miss;
    // UE5 holds the next tick of a FTickFunction in the level's cooldown bucket (0..2000 ms). Shortening the
    // interval leaves the actor queued in that old bucket, so the activation would still land up to 2 s late.
    // Re-registering the tick function once drops the actor out of the bucket and serves it on the next frame.
    const bool flushed = ok && readable && before > 0.05f && opened <= 0.05f && env_.actor_tick_flush(actor);
    std::string c = first_token(env_.full_name(actor));
    env_.log(fmt("world.anom_wake cls=%s src=%s ok=%d before=%s after=%s flush=%d", c.empty() ? "-" : c.c_str(),
                 src && *src ? src : "rx", ok ? 1 : 0, readable ? fmt("%.2f", before).c_str() : "-",
                 ok ? fmt("%.2f", opened).c_str() : "-", flushed ? 1 : 0));
    return ok;
}

void World::anom_wake_expire(double now)
{
    Anom &A = anom_;
    for (auto it = A.tickWake.begin(); it != A.tickWake.end();)
    {
        TickWake &W = it->second;
        if (now < W.until)
        {
            ++it;
            continue;
        }
        if (W.saved && env_.valid(W.ref))
        {
            // Put the actor back on its idle cadence; a leftover 0.0 interval would keep every anomaly that was
            // ever triggered ticking per frame for the rest of the session.
            float v = W.orig;
            env_.actor_tick_interval(W.ref, true, v);
        }
        it = A.tickWake.erase(it);
    }
}

void World::anom_move_wake(Ref actor, const std::string &cls, double now)
{
    Anom &A = anom_;
    uint64_t rawId = env_.actor_addr(actor);
    uintptr_t aid = (uintptr_t)(rawId ? rawId : ref_key(actor));
    if (!aid)
        return;
    auto sit = A.moveWakeAt.find(aid);
    if (sit != A.moveWakeAt.end() && now - sit->second < kAnomMoveWakeGap)
        return;
    A.moveWakeAt[aid] = now;
    bool hidden = false;
    (void)env_.prop_bool(actor, "bHidden", hidden);
    if (hidden)
        return;
    std::vector<NamedRef> nias;
    env_.owned_components(actor, "/Script/Niagara.NiagaraComponent", nias);
    if (nias.empty())
        return;
    // Prefer the named idle effect: the orb's own Niagara list can also carry trail and impact effects.
    size_t order[3] = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
    size_t n = 0;
    for (size_t i = 0; i < nias.size() && n < 3; ++i)
        if (nias[i].name.find("IdleParticle") != std::string::npos)
            order[n++] = i;
    for (size_t i = 0; i < nias.size() && n < 3; ++i)
        if (nias[i].name.find("IdleParticle") == std::string::npos)
            order[n++] = i;
    for (size_t k = 0; k < n; ++k)
    {
        const NamedRef &c = nias[order[k]];
        if (!env_.valid(c.ref))
            continue;
        bool vis = false, act = false;
        if (!env_.call_bool(c.ref, "IsVisible", vis) || !vis)
            continue;
        if (!env_.call_bool(c.ref, "IsActive", act))
            act = false;
        if (act)
            continue;
        const bool ok = env_.call(c.ref, "Activate", {Arg::boolean(true)});
        if (ok)
            ++A.stats.move_wake;
        if (A.moveWakeLogged.insert(aid).second || ok)
            env_.log(fmt("world.anom_move_wake cls=%s comp=%s vis=%d act=%d ok=%d", cls.c_str(),
                         c.name.empty() ? "-" : lf_q(c.name).c_str(), vis ? 1 : 0, act ? 1 : 0, ok ? 1 : 0));
        if (ok)
            break;
    }
}

bool World::anom_roam_class(Ref actor, const std::string &cls)
{
    Anom &A = anom_;
    auto it = A.roamCls.find(cls);
    if (it != A.roamCls.end())
        return it->second;
    bool r = false;
    auto row = tab_.anomaly.find(cls);
    if (row != tab_.anomaly.end() && row->second.roam)
        r = true;
    else
        for (const std::string &base : tab_.roamBase)
            if (env_.class_chain_has(actor, base.c_str(), 16))
            {
                r = true;
                break;
            }
    A.roamCls[cls] = r;
    return r;
}

bool World::anom_roaming(Ref actor, const std::string &cls)
{
    return anom_.roamSeen.count(ref_key(actor)) > 0 || anom_roam_class(actor, cls);
}

World::RoamTrack *World::anom_roam_find(const std::string &cls, const Vec3 &pos, double now, double baseCm,
                                        double perSecCm)
{
    Anom &A = anom_;
    std::vector<wl::TrackPose> poses;
    std::vector<size_t> idx;
    for (size_t i = 0; i < A.roamTracks.size(); ++i)
    {
        const RoamTrack &t = A.roamTracks[i];
        if (t.cls != cls)
            continue;
        poses.push_back(wl::TrackPose{t.pos.x, t.pos.y, t.pos.z, t.vel.x, t.vel.y, t.vel.z, now - t.rxAt});
        idx.push_back(i);
    }
    const int k = wl::track_pick(poses, pos.x, pos.y, pos.z, baseCm, perSecCm, kRoamGateMaxAge);
    return k < 0 ? nullptr : &A.roamTracks[idx[(size_t)k]];
}

void World::anom_roam_rx(const std::string &cls, const Vec3 &p, double now, ListOnce &once)
{
    Anom &A = anom_;
    ++A.stats.mv_rx;
    RoamTrack *t = anom_roam_find(cls, p, now, kRoamGateBaseCm, kRoamGateSecCm);
    if (!t)
    {
        RoamTrack n;
        n.cls = cls;
        n.pos = p;
        n.rxAt = now;
        A.roamTracks.push_back(std::move(n));
        t = &A.roamTracks.back();
    }
    else
    {
        const double dt = now - t->rxAt;
        if (dt > 0.02 && dt < 2.0)
        {
            Vec3 v{(p.x - t->pos.x) / dt, (p.y - t->pos.y) / dt, (p.z - t->pos.z) / dt};
            const double sp = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            if (sp > kRoamSpeedCap)
            {
                v.x *= kRoamSpeedCap / sp;
                v.y *= kRoamSpeedCap / sp;
                v.z *= kRoamSpeedCap / sp;
            }
            if (t->hasVel)
                v = Vec3{(t->vel.x + v.x) * 0.5, (t->vel.y + v.y) * 0.5, (t->vel.z + v.z) * 0.5};
            t->vel = v;
            t->hasVel = true;
        }
        else if (dt >= 2.0)
        {
            t->vel = Vec3{};
            t->hasVel = false;
        }
        if (dt > 0.02)
        {
            t->pos = p;
            t->rxAt = now;
        }
    }
    if ((!t->ref || !env_.valid(t->ref)) && now - t->bindTryAt >= 0.5)
    {
        t->bindTryAt = now;
        t->ref = Ref{};
        t->lock = 0;
        t->hasCur = false;
        t->hasSet = false;
        Ref best;
        double bd = kRoamBindCm * kRoamBindCm;
        const std::vector<Ref> &objs = once.get(env_, "Anomaly");
        for (Ref o : objs)
        {
            if (!env_.valid(o) || first_token(env_.full_name(o)) != cls)
                continue;
            bool taken = false;
            for (const RoamTrack &other : A.roamTracks)
                if (&other != t && other.ref && ref_key(other.ref) == ref_key(o))
                {
                    taken = true;
                    break;
                }
            Vec3 q;
            if (taken || !env_.location(o, q))
                continue;
            const double d = (q.x - p.x) * (q.x - p.x) + (q.y - p.y) * (q.y - p.y) + (q.z - p.z) * (q.z - p.z);
            if (d < bd)
            {
                bd = d;
                best = o;
            }
        }
        if (best)
        {
            t->ref = best;
            ++A.stats.mv_bind;
            env_.log(fmt("world.anom_move_rx act=bind cls=%s host=%.0f,%.0f,%.0f gap_cm=%.0f tracks=%zu", cls.c_str(),
                         p.x, p.y, p.z, std::sqrt(bd), A.roamTracks.size()));
        }
        else if (now - A.mvNoActorLogAt >= 5.0)
        {
            A.mvNoActorLogAt = now;
            env_.log(fmt("world.anom_move_rx ok=0 why=no_actor cls=%s host=%.0f,%.0f,%.0f radius_cm=%.0f", cls.c_str(),
                         p.x, p.y, p.z, kRoamBindCm));
        }
    }
    ++A.mvRxSince;
    if (now - A.mvRxLogAt >= 2.0)
    {
        env_.log(fmt("world.anom_move_rx cls=%s pos=%.0f,%.0f,%.0f bound=%d n=%d", cls.c_str(), p.x, p.y, p.z,
                     t->ref ? 1 : 0, A.mvRxSince));
        A.mvRxLogAt = now;
        A.mvRxSince = 0;
    }
}

void World::anom_roam_lock(RoamTrack &t)
{
    Anom &A = anom_;
    // Lever 1: the actor's own tick. The native wander runs from it, and every actor has one.
    bool ok = env_.call(t.ref, "SetActorTickEnabled", {Arg::boolean(false)});
    bool en = true;
    const bool verified = ok && env_.call_bool(t.ref, "IsActorTickEnabled", en);
    if (ok && (!verified || !en))
    {
        t.lock = 'a';
    }
    else
    {
        // Lever 2: any movement component the actor owns.
        std::vector<NamedRef> comps;
        env_.owned_components(t.ref, "/Script/Engine.MovementComponent", comps);
        t.lockComps.clear();
        for (const NamedRef &c : comps)
            if (env_.valid(c.ref) && env_.call(c.ref, "SetComponentTickEnabled", {Arg::boolean(false)}))
            {
                (void)env_.call(c.ref, "StopMovementImmediately", {});
                t.lockComps.push_back(c);
            }
        t.lock = t.lockComps.empty() ? 'x' : 'c';
    }
    if (A.noLeverLogged.insert(t.cls + (t.lock == 'x' ? "|n" : "|y")).second)
    {
        if (t.lock == 'x')
            env_.log(fmt("world.anom_move act=no_lever cls=%s", t.cls.c_str()));
        else
            env_.log(fmt("world.anom_move act=lock cls=%s via=%s verified=%d", t.cls.c_str(),
                         t.lock == 'a' ? "actor_tick" : "movement_comp", verified ? 1 : 0));
    }
    if (t.lock == 'x')
        ++A.stats.mv_nolever;
}

void World::anom_roam_release(RoamTrack &t)
{
    if ((t.lock == 'a' || t.lock == 'c') && t.ref && env_.valid(t.ref))
    {
        if (t.lock == 'a')
            (void)env_.call(t.ref, "SetActorTickEnabled", {Arg::boolean(true)});
        else
            for (const NamedRef &c : t.lockComps)
                if (env_.valid(c.ref))
                    (void)env_.call(c.ref, "SetComponentTickEnabled", {Arg::boolean(true)});
    }
    t.lockComps.clear();
    t.lock = 0;
}

void World::anom_roam_release_all(const char *why)
{
    Anom &A = anom_;
    A.relayAt = -1e9;
    if (A.roamTracks.empty())
        return;
    for (RoamTrack &t : A.roamTracks)
        anom_roam_release(t);
    env_.log(fmt("world.anom_move act=release_all why=%s tracks=%zu", why ? why : "-", A.roamTracks.size()));
    A.roamTracks.clear();
}

void World::anom_roam_unlock_for(Ref actor, double now)
{
    for (RoamTrack &t : anom_.roamTracks)
        if (t.ref && t.ref == actor)
        {
            // ForceActivateOnce is only consumed on a tick, so the actor ticks for the activation window.
            if (t.lock == 'a' || t.lock == 'c')
                anom_roam_release(t);
            t.unlockUntil = now + kAnomWakeHold;
        }
}

void World::anom_roam_apply(double now)
{
    Anom &A = anom_;
    if (A.roamTracks.empty())
        return;
    const bool lockOn = env_.flag("anomroamlock", 1) == 1;
    for (size_t i = 0; i < A.roamTracks.size();)
    {
        RoamTrack &t = A.roamTracks[i];
        if (now - t.rxAt > kRoamTtl)
        {
            env_.log(fmt("world.anom_move act=release cls=%s why=ttl", t.cls.c_str()));
            anom_roam_release(t);
            A.roamTracks.erase(A.roamTracks.begin() + (std::ptrdiff_t)i);
            continue;
        }
        ++i;
        if (!t.ref || !env_.valid(t.ref))
        {
            t.ref = Ref{};
            t.lock = 0;
            t.hasCur = false;
            continue;
        }
        // The native tick also runs the activation state machine, so the copy is only held off while the host is
        // known to relay its activations (it advertises that), and only for classes the data or the native chain
        // name as wanderers: a class flagged by the host's motion detector alone is followed but never locked.
        const bool relay = now - A.relayAt < kRelayTtl;
        const bool mayLock = lockOn && relay && anom_roam_class(t.ref, t.cls);
        if (mayLock)
        {
            if (t.lock == 0 && now >= t.unlockUntil)
                anom_roam_lock(t);
        }
        else if (t.lock == 'a' || t.lock == 'c')
        {
            anom_roam_release(t);
        }
        const double age = std::min(now - t.rxAt, kRoamExtrapSec);
        const Vec3 tg{t.pos.x + t.vel.x * age, t.pos.y + t.vel.y * age, t.pos.z + t.vel.z * age};
        if (!t.hasCur)
        {
            Vec3 l;
            if (!env_.location(t.ref, l))
                continue;
            t.cur = l;
            t.hasCur = true;
            t.applyAt = now;
        }
        const double dt = std::min(std::max(now - t.applyAt, 0.0), 0.1);
        t.applyAt = now;
        const double err = wl::dist3(t.cur.x, t.cur.y, t.cur.z, tg.x, tg.y, tg.z);
        if (err > kRoamSnapCm)
        {
            A.stats.mv_snap_cm = std::max(A.stats.mv_snap_cm, (int)std::llround(err));
            if (now - A.mvSnapLogAt >= 1.0)
            {
                A.mvSnapLogAt = now;
                env_.log(fmt("world.anom_move_rx act=snap cls=%s snap_cm=%.0f", t.cls.c_str(), err));
            }
            t.cur = tg;
        }
        else
        {
            const double k = 1.0 - std::exp(-dt * kRoamBlendPerSec);
            t.cur =
                Vec3{t.cur.x + (tg.x - t.cur.x) * k, t.cur.y + (tg.y - t.cur.y) * k, t.cur.z + (tg.z - t.cur.z) * k};
        }
        // Without a working lever the native AI steps the actor every frame, so the pose is written every frame.
        const bool held = t.lock == 'a' || t.lock == 'c';
        if (!held || !t.hasSet || wl::dist3(t.cur.x, t.cur.y, t.cur.z, t.lastSet.x, t.lastSet.y, t.lastSet.z) > 2.0)
            if (env_.set_location(t.ref, t.cur))
            {
                t.lastSet = t.cur;
                t.hasSet = true;
            }
    }
}

void World::anom_roam_probe(Ref actor, const std::string &cls, const std::string &key)
{
    bool hid = false, b = false;
    (void)env_.prop_bool(actor, "bHidden", hid);
    std::vector<NamedRef> prims, nias, movers;
    env_.owned_components(actor, "/Script/Engine.PrimitiveComponent", prims);
    env_.owned_components(actor, "/Script/Niagara.NiagaraComponent", nias);
    env_.owned_components(actor, "/Script/Engine.MovementComponent", movers);
    int pv = 0, nv = 0, na = 0;
    for (const auto &p : prims)
        if (env_.call_bool(p.ref, "IsVisible", b) && b)
            ++pv;
    // Component names are the only way to tell a dead effect (inactive Niagara on the actor itself)
    // from one driven by a child orb, without a live FModel probe (F11).
    std::string niaSfx;
    for (size_t i = 0; i < nias.size() && i < 3; ++i)
    {
        bool nv1 = false, na1 = false;
        (void)env_.call_bool(nias[i].ref, "IsVisible", nv1);
        (void)env_.call_bool(nias[i].ref, "IsActive", na1);
        if (nv1)
            ++nv;
        if (na1)
            ++na;
        niaSfx += fmt(" nia%zu=%s nia%zu_act=%d nia%zu_vis=%d", i, nias[i].name.empty() ? "-" : nias[i].name.c_str(), i,
                      na1 ? 1 : 0, i, nv1 ? 1 : 0);
    }
    env_.log(fmt("world.anom_move_probe cls=%s key=%s hidden=%d prim=%zu prim_vis=%d nia=%zu nia_vis=%d "
                 "nia_active=%d%s",
                 cls.c_str(), key.c_str(), hid ? 1 : 0, prims.size(), pv, nias.size(), nv, na, niaSfx.c_str()));
    bool tickOn = false;
    const bool haveTick = env_.call_bool(actor, "IsActorTickEnabled", tickOn);
    float iv = 0.f;
    const bool haveIv = env_.actor_tick_interval(actor, false, iv);
    std::string movers_s;
    for (size_t i = 0; i < movers.size() && i < 4; ++i)
        movers_s += (i ? "," : "") + (movers[i].name.empty() ? std::string("-") : movers[i].name);
    std::string refl = env_.anom_reflect(actor);
    std::replace(refl.begin(), refl.end(), '\n', '|');
    const auto row = tab_.anomaly.find(cls);
    const char *by = anom_.roamSeen.count(ref_key(actor))              ? "detected"
                     : (row != tab_.anomaly.end() && row->second.roam) ? "row"
                                                                       : "chain";
    env_.log(fmt("world.anom_move_probe_ref cls=%s by=%s tick_enabled=%s tick_interval=%s move_comps=%zu[%s] %s",
                 cls.c_str(), by, haveTick ? (tickOn ? "1" : "0") : "-", haveIv ? fmt("%.2f", iv).c_str() : "-",
                 movers.size(), movers_s.c_str(), refl.empty() ? "reflect=-" : refl.c_str()));
}

void World::anom_hunt_tick(double now)
{
    Anom &A = anom_;
    // Without a way to steer, choosing a target is pure cost: ask once and stop.
    if (A.huntLever == 0)
    {
        A.huntLever = env_.hunt_lever() ? 1 : 2;
        if (A.huntLever == 2)
            env_.log("world.anom_hunt act=no_lever");
    }
    if (A.huntLever != 1 || tab_.artTier.empty())
        return;
    std::vector<Env::HuntPlayer> players;
    bool loaded = false;
    for (const MoveEnt &m : A.moveRefs)
    {
        auto row = tab_.anomaly.find(m.cls);
        if (row == tab_.anomaly.end() || !row->second.roam || !row->second.slots || !env_.valid(m.ref))
            continue;
        HuntState &H = A.hunt[ref_key(m.ref)];
        if (now - H.at < kHuntGapSec)
            continue;
        H.at = now;
        Vec3 q;
        if (!env_.location(m.ref, q))
            continue;
        if (!loaded)
        {
            loaded = true;
            env_.hunt_players(players);
            if (players.empty() && A.noLeverLogged.insert("hunt|nosrc").second)
                env_.log("world.anom_hunt act=no_source");
        }
        std::vector<wl::HuntCand> cands;
        cands.reserve(players.size());
        for (const Env::HuntPlayer &pl : players)
        {
            wl::HuntCand c;
            c.id = pl.id;
            c.local = pl.local;
            c.dist = wl::dist3(q.x, q.y, q.z, pl.pos.x, pl.pos.y, pl.pos.z);
            for (const std::string &sid : pl.artifacts)
            {
                // Worn slots also hold armor and weapons: only items with an artifact tier count.
                auto t = tab_.artTier.find(sid);
                if (t != tab_.artTier.end())
                    c.tiers.push_back(t->second);
            }
            cands.push_back(std::move(c));
        }
        const double range = row->second.hunt > 0 ? row->second.hunt : 300.0;
        const wl::HuntPick pick =
            wl::hunt_pick(cands, range, true, m.cls + fmt("#%llx", (unsigned long long)ref_key(m.ref)));
        if (pick.idx < 0 || cands[(size_t)pick.idx].local)
        {
            H.pid = 0;
            continue;
        }
        const Env::HuntPlayer &w = players[(size_t)pick.idx];
        if (!env_.hunt_steer(m.ref, w.pos))
        {
            ++A.stats.hunt_nolever;
            if (!H.noLeverLogged)
            {
                H.noLeverLogged = true;
                env_.log(fmt("world.anom_hunt act=no_lever cls=%s pid=%lld score=%d", m.cls.c_str(), (long long)w.id,
                             pick.score));
            }
            continue;
        }
        ++A.stats.hunt_tgt;
        if (H.pid != w.id)
        {
            H.pid = w.id;
            env_.log(fmt("world.anom_hunt act=target cls=%s pid=%lld score=%d tied=%d dist_cm=%.0f", m.cls.c_str(),
                         (long long)w.id, pick.score, pick.tied, cands[(size_t)pick.idx].dist));
        }
    }
}

const std::vector<Vec3> &World::anom_peers(double now)
{
    Anom &A = anom_;
    if (now - A.peerAt >= 0.25 || now < A.peerAt)
    {
        A.peerAt = now;
        A.peerPos.clear();
        env_.remote_players(A.peerPos);
    }
    return A.peerPos;
}

double World::anom_peer_d2(const Vec3 &q, double now)
{
    double best = std::numeric_limits<double>::infinity();
    for (const Vec3 &p : anom_peers(now))
    {
        const double dx = q.x - p.x, dy = q.y - p.y, dz = q.z - p.z;
        best = std::min(best, dx * dx + dy * dy + dz * dz);
    }
    return best;
}

bool World::anom_near_peer(const Vec3 &q, double radius, double now)
{
    return anom_peer_d2(q, now) <= radius * radius;
}

double World::anom_peer_radius()
{
    return std::max(0.0, env_.flag("anompeerr", 2500));
}

void World::anom_bubble_probe(Ref actor, const std::string &cls, const std::string &key, const Vec3 &q, double now,
                              bool peerOnly)
{
    Anom &A = anom_;
    if (!env_.valid(actor))
        return;
    std::vector<NamedRef> nias;
    env_.owned_components(actor, "/Script/Niagara.NiagaraComponent", nias);
    bool active = false;
    for (const NamedRef &c : nias)
    {
        if (!env_.valid(c.ref))
            continue;
        if (c.name.find("Explosion") == std::string::npos && c.name.find("Splash") == std::string::npos)
            continue;
        bool a = false;
        if (env_.call_bool(c.ref, "IsActive", a) && a)
        {
            active = true;
            break;
        }
    }
    BubbleEnt &B = A.bubbles[key];
    const bool rose = active && !B.expl;
    B.expl = active;
    if (!rose || now - B.txAt < kAnomBubbleGap)
        return;
    // A bubble that is only on the list because a remote player was near it is sent only while that player still is.
    if (peerOnly && !anom_near_peer(q, anom_peer_radius(), now))
    {
        ++A.stats.bubble_far;
        return;
    }
    anom_bubble_emit(cls, key, now, peerOnly);
}

void World::anom_bubble_emit(const std::string &cls, const std::string &key, double now, bool peerOnly)
{
    Anom &A = anom_;
    A.bubbles[key].txAt = now;
    ++A.seq;
    ++A.stats.bubble_tx;
    if (peerOnly)
        ++A.stats.bubble_peer;
    std::string e = fmt("%d;%s;%s;B", A.seq, cls.c_str(), key.c_str());
    A.out.push_back(AnomOut{e, now + 1.0});
    env_.flush_out_p0();
    env_.log(fmt("world.anom_bubble_tx ent=%s peer=%d", e.c_str(), peerOnly ? 1 : 0));
}

void World::anom_peer_shot(const Vec3 &o, const Vec3 &d)
{
    if (env_.flag("anomsync", 0) != 1 || env_.flag("anomshotpop", 1) != 1)
        return;
    Anom &A = anom_;
    const double len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (!std::isfinite(len) || len < 1e-6 || !std::isfinite(o.x + o.y + o.z))
        return;
    const double ux = d.x / len, uy = d.y / len, uz = d.z / len;
    const double now = env_.now();
    const AnomEnt *best = nullptr;
    double bestT = std::numeric_limits<double>::infinity();
    bool farHit = false;
    for (const AnomEnt &a : A.list)
    {
        if (!is_bubble_anom_cls(a.cls) || !env_.valid(a.ref))
            continue;
        const double cx = a.x - o.x, cy = a.y - o.y, cz = a.z - o.z;
        const double t = cx * ux + cy * uy + cz * uz;
        const double perp2 = cx * cx + cy * cy + cz * cz - t * t;
        if (t < 0 || perp2 > a.br * a.br)
            continue;
        const double entry = std::max(0.0, t - std::sqrt(a.br * a.br - perp2));
        if (entry > kAnomShotPopRange)
        {
            farHit = true;
            continue;
        }
        if (entry < bestT)
        {
            bestT = entry;
            best = &a;
        }
    }
    if (!best)
    {
        if (farHit)
        {
            ++A.stats.shot_far;
            if (now - A.shotFarLogAt >= 1.0)
            {
                A.shotFarLogAt = now;
                env_.log("world.anom_shot_pop act=miss_far");
            }
        }
        return;
    }
    for (const ShotPop &p : A.shotPops)
        if (p.key == best->key)
            return;
    auto bi = A.bubbles.find(best->key);
    if (bi != A.bubbles.end() && (bi->second.expl || now - bi->second.txAt < 1.0))
    {
        // The pop already happened here (the peer's pop beat its shot).
        ++A.stats.shot_won;
        env_.log(fmt("world.anom_shot_pop act=host_won ent=%s early=1", best->key.c_str()));
        return;
    }
    A.shotPops.push_back(
        ShotPop{best->ref, best->cls, best->key, Vec3{best->x, best->y, best->z}, now + kAnomShotPopWait});
}

bool World::anom_shotpop_won(const Vec3 &q, double now)
{
    Anom &A = anom_;
    (void)now;
    for (auto it = A.shotPops.begin(); it != A.shotPops.end(); ++it)
    {
        const double dx = it->q.x - q.x, dy = it->q.y - q.y, dz = it->q.z - q.z;
        if (dx * dx + dy * dy + dz * dz > 300.0 * 300.0)
            continue;
        ++A.stats.shot_won;
        env_.log(fmt("world.anom_shot_pop act=host_won ent=%s", it->key.c_str()));
        A.shotPops.erase(it);
        return true;
    }
    return false;
}

void World::anom_shotpop_tick(double now)
{
    Anom &A = anom_;
    if (A.shotPops.empty())
        return;
    std::vector<ShotPop> due;
    for (auto it = A.shotPops.begin(); it != A.shotPops.end();)
    {
        if (it->due <= now)
        {
            due.push_back(std::move(*it));
            it = A.shotPops.erase(it);
        }
        else
            ++it;
    }
    for (ShotPop &p : due)
    {
        if (!env_.valid(p.ref))
            continue;
        const bool ok = anom_bubble_pop(p.ref, p.cls, p.key, p.q);
        if (ok)
        {
            ++A.stats.shot_local;
            anom_bubble_emit(p.cls, p.key, now, false);
        }
        env_.log(fmt("world.anom_shot_pop act=local ent=%s ok=%d", p.key.c_str(), ok ? 1 : 0));
    }
}

bool World::anom_bubble_pop(Ref actor, const std::string &cls, const std::string &key, const Vec3 &q)
{
    Anom &A = anom_;
    if (!env_.valid(actor))
        return false;
    std::vector<NamedRef> nias;
    env_.owned_components(actor, "/Script/Niagara.NiagaraComponent", nias);
    int acts = 0;
    for (const NamedRef &c : nias)
    {
        if (!env_.valid(c.ref))
            continue;
        if (c.name.find("Explosion") == std::string::npos && c.name.find("Splash") == std::string::npos)
            continue;
        if (env_.call(c.ref, "Activate", {Arg::boolean(true)}))
            ++acts;
    }
    // Replaying the explosion makes this peer's own probe see the same rising edge, which would bounce the pop back
    // to the sender. Claim the entry here: the probe only transmits a rising edge it did not already record.
    if (!key.empty())
    {
        BubbleEnt &B = A.bubbles[key];
        B.expl = true;
        B.txAt = env_.now();
    }
    std::vector<NamedRef> prims;
    env_.owned_components(actor, "/Script/Engine.PrimitiveComponent", prims);
    int vis = 0;
    for (const NamedRef &c : prims)
    {
        bool v = false;
        if (env_.valid(c.ref) && env_.call_bool(c.ref, "IsVisible", v) && v)
            ++vis;
    }
    if (acts > 0)
        ++A.stats.bubble_rx;
    Vec3 pp;
    int64_t pid = 0;
    double dist = -1.0;
    if (env_.local_pawn(pp, pid))
        dist = std::sqrt((q.x - pp.x) * (q.x - pp.x) + (q.y - pp.y) * (q.y - pp.y) + (q.z - pp.z) * (q.z - pp.z));
    env_.log(fmt("world.anom_bubble_rx cls=%s ok=%d acts=%d prim_vis=%d dist_cm=%.0f", cls.c_str(), acts > 0 ? 1 : 0,
                 acts, vis, dist));
    return acts > 0;
}

void World::anom_recv(const std::string &rem, const std::string &pre, double now, const char *src)
{
    Anom &A = anom_;
    const bool dbg = (env_.flag("nlogdebug", 0) != 0) || nola::diag::enabled();
    const char *srcTag = (src && *src) ? src : "frame";
    ListOnce anomsOnce;
    {
        for (auto &ent : split_nonempty(rem, '|'))
        {
            if (A.seen.count(pre + ent))
                continue;
            A.seen[pre + ent] = now;
            auto f = split(ent, ';');
            const bool isMoveSync = (f.size() == 4 && f[3] == "M");
            const bool isRelay = (f.size() == 4 && f[3] == "R");
            const bool isBubble = (f.size() == 4 && f[3] == "B");
            const bool hasStage = (f.size() == 4 && (f[3] == "1" || f[3] == "2"));
            if (!isMoveSync && !isBubble && !hasStage && !isRelay && f.size() != 3)
                continue;
            long seq;
            if (!parse_long(f[0], seq) || !all_of_set(f[0], "0123456789"))
                continue;
            const std::string &c = f[1];
            if (!all_of_set(c, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"))
                continue;
            auto p = split(f[2], ',');
            if (p.size() != 3)
                continue;
            long lx, ly, lz;
            if (!all_of_set(p[0], "-0123456789") || !all_of_set(p[1], "-0123456789") ||
                !all_of_set(p[2], "-0123456789"))
                continue;
            if (!parse_long(p[0], lx) || !parse_long(p[1], ly) || !parse_long(p[2], lz))
                continue;
            double x = (double)lx, y = (double)ly, z = (double)lz;
            if (isRelay)
            {
                // The host publishes wanderer activations: a held-off copy still gets zapped through them.
                if (!env_.is_host())
                    A.relayAt = now;
                continue;
            }
            if (isMoveSync)
            {
                // The host's classification is authoritative: any class name is accepted and followed by identity.
                if (env_.is_host())
                    continue;
                anom_roam_rx(c, Vec3{x, y, z}, now, anomsOnce);
                continue;
            }
            AnomalyRow row{3, 200, 250, c};
            auto it = tab_.anomaly.find(c);
            const bool unlisted = (it == tab_.anomaly.end());
            if (!unlisted)
            {
                row = it->second;
            }
            else
            {
                row.r = std::min(row.r, 500);
            }
            const bool isClicker = c.find("Clicker") != std::string::npos;
            if (isClicker)
            {
                if (unlisted && A.unseenLogged.insert(c).second)
                    env_.log(fmt("world.anom_unlisted src=recv cls=%s cooldown_s=%d height_cm=%d radius_cm=%d",
                                 c.c_str(), row.cd, row.h, row.r));
                const Vec3 loc{x, y, z};
                Vec3 pp;
                int64_t pid = 0;
                const bool havePawn = env_.local_pawn(pp, pid);
                const double pd2 =
                    havePawn ? ((x - pp.x) * (x - pp.x) + (y - pp.y) * (y - pp.y) + (z - pp.z) * (z - pp.z)) : 0.0;
                if (havePawn && pd2 > 4500.0 * 4500.0)
                {
                    ++A.rxMiss;
                    ++A.stats.rx_miss;
                    if (now - A.clickerRxLogAt >= 1.0)
                    {
                        A.clickerRxLogAt = now;
                        env_.log(fmt("world.anom_clicker_rx ok=0 why=out_of_range ent=%s dist_cm=%.0f max_cm=4500",
                                     ent.c_str(), std::sqrt(pd2)));
                    }
                    continue;
                }
                bool fxOk = false;
                bool sfxOk = false;
                if (env_.clicker_play_cached(loc, fxOk, sfxOk))
                {
                    if (fxOk || sfxOk)
                    {
                        ++A.rxOk;
                        ++A.stats.clicker_rx;
                    }
                    else
                    {
                        ++A.rxMiss;
                        ++A.stats.rx_miss;
                    }
                    if (now - A.clickerRxLogAt >= 0.5)
                    {
                        int sup = A.clickerRxLogSup;
                        A.clickerRxLogAt = now;
                        A.clickerRxLogSup = 0;
                        std::string supStr = sup > 0 ? fmt(" sup=%d", sup) : std::string();
                        env_.log(fmt("world.anom_clicker_rx ok=%d src=cached ent=%s fx=%d sfx=%d dist_cm=%.0f%s%s",
                                     (fxOk || sfxOk) ? 1 : 0, ent.c_str(), fxOk ? 1 : 0, sfxOk ? 1 : 0, std::sqrt(pd2),
                                     supStr.c_str(), dbg ? anom_dbg_sfx(now, nullptr).c_str() : ""));
                    }
                    else
                    {
                        ++A.clickerRxLogSup;
                    }
                    continue;
                }
                Ref best;
                double bd = 4000.0 * 4000.0;
                const std::vector<Ref> &objs = anomsOnce.get(env_, "Anomaly");
                for (Ref o : objs)
                {
                    if (!env_.valid(o))
                        continue;
                    std::string oc = first_token(env_.full_name(o));
                    if (oc != c && !env_.class_chain_has(o, "ClickerAnomaly", 4))
                        continue;
                    Vec3 q;
                    if (!env_.location(o, q))
                        continue;
                    double d = (q.x - x) * (q.x - x) + (q.y - y) * (q.y - y) + (q.z - z) * (q.z - z);
                    if (d < bd)
                    {
                        best = o;
                        bd = d;
                    }
                }
                if (!best)
                {
                    ++A.stats.no_asset_drop;
                    ++A.rxMiss;
                    ++A.stats.rx_miss;
                    if (now - A.clickerRxLogAt >= 1.0)
                    {
                        A.clickerRxLogAt = now;
                        env_.log(fmt("world.anom_clicker_rx ok=0 why=no_actor ent=%s radius_cm=4000 no_asset_drop=%d",
                                     ent.c_str(), A.stats.no_asset_drop));
                    }
                    continue;
                }
                Ref ns, ev;
                const bool hasNs = env_.prop_obj(best, "ExplosionParticle", ns);
                const bool hasEv = env_.prop_obj(best, "ExplosionSoundEvent", ev);
                if (!hasNs && !hasEv)
                {
                    ++A.stats.no_asset_drop;
                    ++A.rxMiss;
                    ++A.stats.rx_miss;
                    if (now - A.clickerRxLogAt >= 1.0)
                    {
                        A.clickerRxLogAt = now;
                        env_.log(fmt("world.anom_clicker_rx ok=0 why=no_assets ent=%s no_asset_drop=%d", ent.c_str(),
                                     A.stats.no_asset_drop));
                    }
                    continue;
                }
                env_.clicker_cache_assets(hasNs ? ns : Ref{}, hasEv ? ev : Ref{});
                fxOk = hasNs ? env_.spawn_fx_at(best, ns, loc) : false;
                sfxOk = hasEv ? env_.play_sound_at(best, ev, loc) : false;
                if (fxOk || sfxOk)
                {
                    ++A.rxOk;
                    ++A.stats.clicker_rx;
                }
                else
                {
                    ++A.rxMiss;
                    ++A.stats.rx_miss;
                }
                if (now - A.clickerRxLogAt >= 0.5)
                {
                    int sup = A.clickerRxLogSup;
                    A.clickerRxLogAt = now;
                    A.clickerRxLogSup = 0;
                    std::string supStr = sup > 0 ? fmt(" sup=%d", sup) : std::string();
                    env_.log(fmt("world.anom_clicker_rx ok=%d src=field ent=%s fx=%d sfx=%d field_cm=%.0f%s%s",
                                 (fxOk || sfxOk) ? 1 : 0, ent.c_str(), fxOk ? 1 : 0, sfxOk ? 1 : 0, std::sqrt(bd),
                                 supStr.c_str(), dbg ? anom_dbg_sfx(now, nullptr).c_str() : ""));
                }
                else
                {
                    ++A.clickerRxLogSup;
                }
                continue;
            }
            // A wanderer is found through its pose-stream binding: its absolute position on the host is no
            // address for any local actor once the two copies have drifted apart.
            Ref bound;
            double boundD2 = 0;
            if (!env_.is_host())
            {
                if (RoamTrack *rt = anom_roam_find(c, Vec3{x, y, z}, now, kRoamActGateCm, 0.0))
                {
                    Vec3 bq;
                    if (!rt->ref || !env_.valid(rt->ref) || !env_.location(rt->ref, bq))
                    {
                        ++A.rxMiss;
                        ++A.stats.rx_miss;
                        env_.log("world.anom_rx ok=0 why=roam_unbound ent=" + ent +
                                 (dbg ? anom_dbg_sfx(now, srcTag) : std::string()));
                        continue;
                    }
                    bound = rt->ref;
                    boundD2 = (bq.x - x) * (bq.x - x) + (bq.y - y) * (bq.y - y) + (bq.z - z) * (bq.z - z);
                }
                else
                {
                    auto rc = A.roamCls.find(c);
                    auto row0 = tab_.anomaly.find(c);
                    if ((rc != A.roamCls.end() && rc->second) || (row0 != tab_.anomaly.end() && row0->second.roam))
                    {
                        env_.log("world.anom_rx ok=0 why=moving_cls ent=" + ent +
                                 (dbg ? anom_dbg_sfx(now, srcTag) : std::string()));
                        continue;
                    }
                }
            }
            const double matchR = 300.0;
            bool mine = false;
            for (auto &[k, t] : A.sent)
            {
                size_t cm = k.find(',');
                if (cm == std::string::npos)
                    continue;
                size_t c2 = k.find(',', cm + 1);
                std::string xs = k.substr(0, cm),
                            ys = k.substr(cm + 1, c2 == std::string::npos ? std::string::npos : c2 - cm - 1);
                long kx, ky;
                if (!parse_long(xs, kx) || !parse_long(ys, ky))
                    continue;
                if (now - t < 3 &&
                    ((double)kx - x) * ((double)kx - x) + ((double)ky - y) * ((double)ky - y) < matchR * matchR)
                    mine = true;
            }
            if (mine)
            {
                env_.log("world.anom_rx ok=0 why=echo ent=" + ent + (dbg ? anom_dbg_sfx(now, srcTag) : std::string()));
                continue;
            }
            Ref best = bound;
            double bd = bound ? boundD2 : matchR * matchR;
            double nearestCls2 = -1.0;
            double nearestAny2 = -1.0;
            std::string nearestAnyCls;
            const std::vector<Ref> &objs = anomsOnce.get(env_, "Anomaly");
            for (Ref o : objs)
            {
                if (bound)
                    break;
                if (!env_.valid(o))
                    continue;
                std::string oc = first_token(env_.full_name(o));
                Vec3 q;
                if (!env_.location(o, q))
                    continue;
                double d = (q.x - x) * (q.x - x) + (q.y - y) * (q.y - y) + (q.z - z) * (q.z - z);
                if (nearestAny2 < 0 || d < nearestAny2)
                {
                    nearestAny2 = d;
                    nearestAnyCls = oc;
                }
                if (oc != c)
                    continue;
                if (nearestCls2 < 0 || d < nearestCls2)
                    nearestCls2 = d;
                if (d < bd)
                {
                    best = o;
                    bd = d;
                }
            }
            if (unlisted)
            {
                int sr = 0, sh = 0;
                bool fromShape = best && env_.anom_shape_bounds(best, sr, sh);
                if (fromShape)
                {
                    row.r = sr;
                    row.h = sh;
                }
                if (A.unseenLogged.insert(c).second)
                    env_.log(fmt("world.anom_unlisted src=recv cls=%s cooldown_s=%d height_cm=%d radius_cm=%d shape=%d",
                                 c.c_str(), row.cd, row.h, row.r, fromShape ? 1 : 0));
            }
            if (best)
            {
                A.quiet.until = now + 3;
                A.quiet.x = x;
                A.quiet.y = y;
                A.quiet.r = std::min(row.r, 500) + 300.0;
                env_.note_anom_quiet(x, y, A.quiet.r, A.quiet.until);
                if (isBubble)
                {
                    // A bubble has no activation cycle: the pop is the explosion effect itself.
                    anom_shotpop_won(Vec3{x, y, z}, now);
                    const bool ok = anom_bubble_pop(best, c, f[2], Vec3{x, y, z});
                    if (ok)
                        ++A.rxOk;
                    else
                        ++A.rxMiss;
                    env_.log(fmt("world.anom_rx ok=%d act=bubble_pop ent=%s dist_cm=%.0f%s", ok ? 1 : 0, ent.c_str(),
                                 std::sqrt(bd), dbg ? anom_dbg_sfx(now, srcTag).c_str() : ""));
                    continue;
                }
                uint64_t rawId = env_.actor_addr(best);
                uintptr_t aid = (uintptr_t)(rawId ? rawId : ref_key(best));
                const bool stageActive = hasStage && f[3] == "2";
                std::string dtSfx;
                if (aid)
                {
                    auto la = A.localActiveAt.find(aid);
                    auto lac = A.localActAt.find(aid);
                    const double sinceActive = la != A.localActiveAt.end() ? now - la->second : -1.0;
                    const double sinceAct = lac != A.localActAt.end() ? now - lac->second : -1.0;
                    const double sinceCycle = sinceAct < 0      ? sinceActive
                                              : sinceActive < 0 ? sinceAct
                                                                : std::min(sinceAct, sinceActive);
                    if (dbg)
                        dtSfx = fmt(" since_active_ms=%lld since_act_ms=%lld",
                                    (long long)std::llround(sinceActive * 1000.0),
                                    (long long)std::llround(sinceAct * 1000.0));
                    auto fi = A.forcedAt.find(aid);
                    if (stageActive && fi != A.forcedAt.end() && now - fi->second < kAnomConfirmHold)
                    {
                        // ;2 confirming the activation we already forced: no second ProcessEvent.
                        // Checked before sinceCycle so a localActAt recorded on the forced stage=act
                        // does not misclassify the trailing ;2 as why=recent_cycle.
                        ++A.rxOk;
                        ++A.stats.stage2_confirm;
                        env_.log(fmt("world.anom_rx ok=1 act=force_activate stage=active why=confirm ent=%s "
                                     "dist_cm=%.0f since_force_ms=%lld%s",
                                     ent.c_str(), std::sqrt(bd), (long long)std::llround((now - fi->second) * 1000.0),
                                     dbg ? anom_dbg_sfx(now, srcTag).c_str() : ""));
                        continue;
                    }
                    if (sinceCycle >= 0 && sinceCycle < kAnomActiveHold)
                    {
                        // Our own copy ran a cycle moments ago, so ForceActivateOnce would only be deferred to the
                        // end of the engine cooldown and land as a stale 100 ms zap. Keep the echo window so this
                        // activation does not bounce back to the peer, count it, and report the skip.
                        A.forcedUntil[aid] = now + 5.0;
                        A.forcedAt[aid] = now;
                        ++A.rxOk;
                        ++A.stats.skip_active;
                        env_.log(fmt("world.anom_rx ok=1 act=skip why=recent_cycle ent=%s dist_cm=%.0f stage=%s%s%s",
                                     ent.c_str(), std::sqrt(bd), stageActive ? "active" : "act", dtSfx.c_str(),
                                     dbg ? anom_dbg_sfx(now, srcTag).c_str() : ""));
                        continue;
                    }
                    A.forcedUntil[aid] = now + 5.0;
                    A.forcedAt[aid] = now;
                }
                // Open the actor's activation tick first: the request is otherwise only consumed on the next step
                // of the anomaly's idle tick grid, which is what put the peer's zap 0..2000 ms behind.
                if (bound)
                    anom_roam_unlock_for(best, now);
                anom_wake_up(best, "rx");
                bool ok = env_.call(best, "ForceActivateOnce", {});
                if (ok)
                {
                    ++A.rxOk;
                    ++A.stats.act_rx;
                }
                else
                {
                    ++A.rxMiss;
                    ++A.stats.rx_miss;
                }
                std::string stageSfx =
                    (hasStage || dbg) ? fmt(" stage=%s", stageActive ? "active" : "act") : std::string();
                env_.log(fmt("world.anom_rx ok=%d act=force_activate ent=%s dist_cm=%.0f%s%s%s", ok ? 1 : 0,
                             ent.c_str(), std::sqrt(bd), stageSfx.c_str(), dtSfx.c_str(),
                             dbg ? anom_dbg_sfx(now, srcTag).c_str() : ""));
            }
            else
            {
                ++A.rxMiss;
                ++A.stats.rx_miss;
                std::string distStr = nearestCls2 >= 0
                                          ? fmt("nearest_cm=%.0f", std::sqrt(nearestCls2))
                                          : (nearestAny2 >= 0 ? fmt("nearest=none_same_cls any_cls=%s any_cm=%.0f",
                                                                    nearestAnyCls.c_str(), std::sqrt(nearestAny2))
                                                              : std::string("nearest=none"));
                env_.log(fmt("world.anom_rx ok=0 why=not_found ent=%s radius_cm=%.0f %s%s", ent.c_str(), matchR,
                             distStr.c_str(), dbg ? anom_dbg_sfx(now, srcTag).c_str() : ""));
            }
        }
    }
}

std::vector<std::string> ViewMerge::merge(const std::vector<std::vector<std::pair<std::string, std::string>>> &per,
                                          double now)
{
    std::set<std::pair<std::string, int>> live;
    for (int v = 0; v < (int)per.size(); ++v)
        for (const auto &[k, e] : per[(size_t)v])
        {
            auto &slot = m[k];
            auto it = slot.find(v);
            if (it == slot.end() || it->second.first != e)
                slot[v] = {e, now};
            live.emplace(k, v);
        }
    std::vector<std::string> out;
    for (auto it = m.begin(); it != m.end();)
    {
        for (auto s = it->second.begin(); s != it->second.end();)
        {
            if (!live.count({it->first, s->first}))
                s = it->second.erase(s);
            else
                ++s;
        }
        if (it->second.empty())
        {
            it = m.erase(it);
            continue;
        }
        const std::pair<std::string, double> *best = nullptr;
        for (const auto &[v, e] : it->second)
            if (!best || e.second > best->second)
                best = &e;
        out.push_back(best->first);
        ++it;
    }
    return out;
}

bool World::mc_on()
{
    return env_.views() > 1 && env_.flag("mcworld", 1) == 1;
}

bool World::rem_merge(const char *tag, std::string &out, ViewMerge &vm, bool door)
{
    out.clear();
    bool any = false;
    std::vector<std::vector<std::pair<std::string, std::string>>> per((size_t)env_.views());
    for (int v = 0; v < env_.views(); ++v)
    {
        std::string s;
        if (!env_.remote_view(tag, s, v))
            continue;
        any = true;
        for (auto &ent : split_nonempty(s, '|'))
        {
            size_t sc = ent.find(';');
            if (sc == std::string::npos)
                continue;
            std::string k = ent.substr(0, sc);
            if (!door && sc + 1 < ent.size() && ent[sc + 1] == 'b')
                k += "#b";
            if (door && sc + 1 < ent.size() && (ent[sc + 1] == 'u' || ent[sc + 1] == 'l'))
                k += std::string("#") + ent[sc + 1];
            per[(size_t)v].push_back({k, ent});
        }
    }
    std::vector<std::string> m = vm.merge(per, env_.now());
    for (size_t i = 0; i < m.size(); ++i)
    {
        if (i)
            out += '|';
        out += m[i];
    }
    return any;
}

bool World::rem_union(const char *tag, std::string &out)
{
    out.clear();
    bool any = false;
    for (int v = 0; v < env_.views(); ++v)
    {
        std::string s;
        if (!env_.remote_view(tag, s, v))
            continue;
        any = true;
        if (s.empty())
            continue;
        if (!out.empty())
            out += '|';
        out += s;
    }
    return any;
}

int World::sessions_all()
{
    int n = 0;
    for (int v = 0; v < env_.views(); ++v)
        n += env_.view_sessions(v);
    return n;
}

std::string World::out_an()
{
    Anom &A = anom_;
    if (env_.flag("anomsync", 0) != 1)
        return std::string();
    double now = env_.now();
    std::vector<std::string> r;
    std::vector<AnomOut> keep;
    for (auto &o : A.out)
        if (now < o.until)
        {
            r.push_back(o.e);
            keep.push_back(o);
        }
    A.out = std::move(keep);
    while (r.size() > 10)
        r.erase(r.begin());
    if (r.empty())
        return std::string();
    std::string s = "#AN:";
    for (size_t i = 0; i < r.size(); ++i)
    {
        if (i)
            s += '|';
        s += r[i];
    }
    return s;
}

std::string World::out_aa()
{
    Anom &A = anom_;
    if (env_.flag("anomsync", 0) != 1 || !env_.is_host())
        return std::string();
    double now = env_.now();
    std::vector<std::string> r;
    std::vector<AnomOut> keep;
    for (auto &o : A.outAA)
        if (now < o.until)
        {
            r.push_back(o.e);
            keep.push_back(o);
        }
    A.outAA = std::move(keep);
    while (r.size() > 6)
        r.erase(r.begin());
    if (r.empty())
        return std::string();
    std::string s = "#AA:";
    for (size_t i = 0; i < r.size(); ++i)
    {
        if (i)
            s += '|';
        s += r[i];
    }
    return s;
}

void World::arch_scan(double now)
{
    std::vector<ArchEnt> next;
    // Arch/Spline anomalies do not inherit AAnomaly, so each family is resolved by its Blueprint class name. Every
    // probe is one engine lookup over the object table; no actor-count cap exists, so anomalies streamed in past any
    // fixed index are still found, and no per-actor full_name string is built.
    // One lookup per surviving actor instead of a quadratic walk: the probe list is short but a level can hold
    // thousands of wandering lights, and this scan repeats every 15 s.
    std::unordered_map<uintptr_t, const ArchEnt *> prev;
    prev.reserve(anom_.arch.size() * 2);
    for (const ArchEnt &p : anom_.arch)
        prev[(uintptr_t)ref_key(p.ref)] = &p;
    std::vector<Ref> objs;
    for (const ArchCls &ac : kArchCls)
    {
        env_.list_class(ac.name, objs);
        for (Ref o : objs)
        {
            if (!env_.valid(o))
                continue;
            // Each probe names one leaf class, so an object comes back at most once; the class-name check below is
            // what rejects a subclass that is not one of the mirrored families.
            std::string c = env_.class_name(o);
            if (c.empty() || arch_kind_of(c) != ac.kind)
                continue;
            Vec3 q;
            if (!env_.location(o, q))
                continue;
            ArchEnt e;
            e.ref = o;
            e.cls = std::move(c);
            e.kind = ac.kind;
            e.pos = q;
            // Carry the follower/root state of an actor that survived the previous scan: re-discovering it would
            // enumerate components again for no reason and briefly mirror the parked root instead of the phase.
            auto pit = prev.find((uintptr_t)ref_key(o));
            if (pit != prev.end())
            {
                const ArchEnt &p = *pit->second;
                e.child = p.child;
                e.sibs = p.sibs;
                e.probed = p.probed;
                e.probeAt = p.probeAt;
                e.root = p.root;
                e.hasRoot = p.hasRoot;
                e.rootMoves = p.rootMoves;
            }
            next.push_back(std::move(e));
        }
    }
    anom_.arch = std::move(next);
    anom_.archScanAt = now;
    env_.log(fmt("world.aa_scan ok=1 actors=%zu probes=%zu", anom_.arch.size(), sizeof kArchCls / sizeof kArchCls[0]));
}

bool World::arch_moving_child(ArchEnt &e)
{
    if (e.kind != 'S')
        return false;
    if (e.child && env_.valid(e.child))
        return true;
    const double now = env_.now();
    if (e.probed && now - e.probeAt < kArchChildRetry)
        return false;
    e.probed = true;
    e.probeAt = now;
    e.child = Ref{};
    e.sibs.clear();
    Vec3 root;
    if (!env_.location(e.ref, root))
        return false;
    Ref rootComp;
    const bool hasRoot = env_.prop_obj(e.ref, "RootComponent", rootComp);
    // SceneComponent covers every candidate: Niagara, primitive, collision and spline components all derive from it.
    std::vector<NamedRef> comps;
    env_.owned_components(e.ref, "/Script/Engine.SceneComponent", comps);
    Vec3 bestOff;
    double bestScore = 0;
    for (const NamedRef &c : comps)
    {
        if (!env_.valid(c.ref) || (hasRoot && c.ref == rootComp))
            continue;
        if (env_.class_chain_has(c.ref, "SplineComponent", 4))
            continue;
        Vec3 q;
        if (!env_.call_vec(c.ref, "K2_GetComponentLocation", q))
            continue;
        const Vec3 off{q.x - root.x, q.y - root.y, q.z - root.z};
        const double d2 = off.x * off.x + off.y * off.y + off.z * off.z;
        // The follower can sit on the root at spline phase 0; the name is what still marks it as the carrier there.
        const int tier = arch_comp_name_tier(c.name);
        if (d2 <= kArchChildMinOff2 && tier == 0)
            continue;
        const double score = (double)tier * 1e12 + d2;
        if (score <= bestScore)
            continue;
        bestScore = score;
        e.child = c.ref;
        bestOff = off;
    }
    if (!e.child)
        return false;
    // Components of the anomaly's own rig (VFX sphere, collision, damage volume) ride the follower and keep their
    // offset to it; a close component without such a name is part of the follower too.
    for (const NamedRef &c : comps)
    {
        if (!env_.valid(c.ref) || c.ref == e.child || (hasRoot && c.ref == rootComp))
            continue;
        if (env_.class_chain_has(c.ref, "SplineComponent", 4))
            continue;
        Vec3 q;
        if (!env_.call_vec(c.ref, "K2_GetComponentLocation", q))
            continue;
        ArchSib s;
        s.ref = c.ref;
        s.off = {q.x - root.x - bestOff.x, q.y - root.y - bestOff.y, q.z - root.z - bestOff.z};
        if (arch_comp_name_tier(c.name) == 0 && d2xyz(s.off, Vec3{}) > kArchSibNearOff2)
            continue;
        e.sibs.push_back(s);
    }
    return true;
}

bool World::arch_mirror_pos(ArchEnt &e, Vec3 &out)
{
    if (e.kind == 'S' && !e.rootMoves && arch_moving_child(e) && env_.call_vec(e.child, "K2_GetComponentLocation", out))
        return true;
    return env_.location(e.ref, out);
}

bool World::arch_apply_pos(ArchEnt &e, const Vec3 &want)
{
    if (e.kind == 'S')
    {
        // The peer mirrors the actor root when that root is the one travelling; a target that lands on our own root
        // is that case, and moving a child instead would leave the whole effect behind.
        Vec3 root;
        const bool atRoot = env_.location(e.ref, root) && d2xyz(want, root) <= kArchSamePos2;
        if (!atRoot && arch_moving_child(e))
        {
            Vec3 cur;
            if (env_.call_vec(e.child, "K2_GetComponentLocation", cur) && d2xyz(cur, want) <= kArchSamePos2)
                return true;
            if (!env_.set_component_location(e.child, want))
                return false;
            for (const ArchSib &s : e.sibs)
            {
                if (!env_.valid(s.ref))
                    continue;
                Vec3 sq;
                if (!env_.call_vec(s.ref, "K2_GetComponentLocation", sq))
                    continue;
                const Vec3 tgt{want.x + s.off.x, want.y + s.off.y, want.z + s.off.z};
                if (d2xyz(sq, tgt) <= kArchSamePos2)
                    continue;
                env_.set_component_location(s.ref, tgt);
            }
            return true;
        }
    }
    Vec3 cur;
    if (env_.location(e.ref, cur) && d2xyz(cur, want) <= kArchSamePos2 * 4.0)
        return true;
    return env_.set_location(e.ref, want);
}

void World::arch_tick(double now)
{
    Anom &A = anom_;
    if (env_.flag("anomsync", 0) != 1)
        return;
    // Both peers need the class-matched actor cache: the host samples it, the receiver resolves #AA entries through
    // the same list instead of paying a per-entry class lookup.
    const double scanGap = A.arch.empty() ? 60.0 : 15.0;
    if (now - A.archScanAt >= scanGap)
        arch_scan(now);
    if (!env_.is_host())
        return;
    Vec3 pp;
    int64_t pid = 0;
    if (!env_.local_pawn(pp, pid))
        return;
    for (auto &e : A.arch)
    {
        if (!env_.valid(e.ref))
            continue;
        // Track the actor root first: a spline actor whose root itself travels (the vortex anomaly) must be mirrored
        // through the root, while a parked root means the moving child carries the phase.
        Vec3 root;
        if (env_.location(e.ref, root))
        {
            if (e.hasRoot && d2xyz(root, e.root) > kArchRootMoved2)
                e.rootMoves = true;
            e.root = root;
            e.hasRoot = true;
        }
        Vec3 q;
        if (!arch_mirror_pos(e, q))
            continue;
        e.pos = q;
        const double r = arch_range(e.kind);
        if ((q.x - pp.x) * (q.x - pp.x) + (q.y - pp.y) * (q.y - pp.y) > r * r)
            continue;
        double v1 = 0, v2 = 0;
        bool has1 = false, has2 = false;
        double gap = 0.2;
        if (e.kind == 'T')
        {
            double t = 0, s = 0;
            const bool okT = env_.call_num(e.ref, "GetTimeAlpha", t);
            const bool okS = env_.call_num(e.ref, "GetScaleAlpha", s);
            if (!okT && !okS)
            {
                if (now - e.missLogAt >= 30)
                {
                    e.missLogAt = now;
                    env_.log(fmt("world.aa_miss cls=%s ok=0 fn=GetTimeAlpha", e.cls.c_str()));
                }
                continue;
            }
            v1 = t;
            v2 = s;
            has1 = okT;
            has2 = okS;
            // Fire breath ramps fast; a 30 Hz mirror keeps the flame column in step without flooding the lane.
            gap = 0.05;
        }
        else if (e.kind == 'Q')
        {
            Ref seq;
            if (!env_.prop_obj(e.ref, "LevelSequenceActor", seq) || !env_.valid(seq))
            {
                if (now - e.missLogAt >= 30)
                {
                    e.missLogAt = now;
                    env_.log(fmt("world.aa_miss cls=%s ok=0 prop=LevelSequenceActor", e.cls.c_str()));
                }
                continue;
            }
            int frames = 0;
            if (!env_.call_int(seq, "GetPlaybackPositionInFrames", frames))
                continue;
            v1 = (double)frames;
            has1 = true;
            gap = 0.2;
        }
        else if (e.kind == 'S' || e.kind == 'L')
        {
            gap = 0.1; // 10 Hz spline phase / light position
        }
        else // 'M'
        {
            // Mist teleportation is only ever turned off; a safety unlock, never a re-arm.
            v1 = 0;
            has1 = true;
            gap = 5.0;
        }
        if (e.hasSent && now - e.sentAt < gap)
            continue;
        const double dx = q.x - e.sentPos.x, dy = q.y - e.sentPos.y, dz = q.z - e.sentPos.z;
        const bool moved = !e.hasSent || (dx * dx + dy * dy + dz * dz) > 30.0 * 30.0;
        const bool changed = !e.hasSent || (has1 && (!e.hasV1 || std::fabs(v1 - e.v1) > 1e-3)) ||
                             (has2 && (!e.hasV2 || std::fabs(v2 - e.v2) > 1e-3));
        if (!moved && !changed && e.kind != 'M')
            continue;
        e.sentAt = now;
        e.sentPos = q;
        e.hasSent = true;
        e.v1 = v1;
        e.v2 = v2;
        e.hasV1 = has1;
        e.hasV2 = has2;
        ++A.archSeq;
        ++A.stats.arch_tx;
        std::string ent = fmt("%d;%s;%.0f,%.0f,%.0f;%c", A.archSeq, e.cls.c_str(), q.x, q.y, q.z, e.kind);
        if (has1)
            ent += fmt(";%.3f", v1);
        if (has2)
            ent += fmt(";%.3f", v2);
        A.outAA.push_back(AnomOut{ent, now + 0.4});
        if (A.outAA.size() == 1)
            env_.flush_out_p0();
    }
}

void World::aa_frame_rx()
{
    if (env_.flag("anomsync", 0) != 1)
        return;
    Anom &A = anom_;
    double now = env_.now();
    if (mc_on())
    {
        for (int v = 0; v < env_.views(); ++v)
        {
            std::string rv;
            if (!env_.view_loopback(v) && env_.remote_view("AA", rv, v))
                aa_recv(rv, v == 0 ? std::string() : std::to_string(v) + "/", now, "frame");
        }
    }
    else
    {
        std::string rem;
        if (!env_.peer_loopback() && env_.remote("AA", rem))
            aa_recv(rem, std::string(), now, "frame");
    }
    for (auto it = A.aaApplied.begin(); it != A.aaApplied.end();)
    {
        if (now - it->second > 30)
            it = A.aaApplied.erase(it);
        else
            ++it;
    }
}

void World::aa_recv(const std::string &rem, const std::string &pre, double now, const char *src)
{
    if (rem.empty() || env_.is_host())
        return;
    Anom &A = anom_;
    const bool dbg = (env_.flag("nlogdebug", 0) != 0) || nola::diag::enabled();
    const char *srcTag = (src && *src) ? src : "frame";
    for (auto &ent : split_nonempty(rem, '|'))
    {
        // An entry that could not be resolved yet (the arch cache is built once per level) must stay unclaimed so
        // the next identical publish can still be applied.
        if (A.aaSeen.count(pre + ent))
            continue;
        auto f = split(ent, ';');
        if (f.size() < 4)
            continue;
        long seq = 0;
        if (!parse_long(f[0], seq))
            continue;
        const std::string &c = f[1];
        if (c.empty() || !all_of_set(c, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"))
            continue;
        auto p = split(f[2], ',');
        if (p.size() != 3)
            continue;
        double x = 0, y = 0, z = 0;
        if (!parse_num(p[0], x) || !parse_num(p[1], y) || !parse_num(p[2], z))
            continue;
        if (f[3].size() != 1)
            continue;
        const char kind = f[3][0];
        const char want = arch_kind_of(c);
        if (!want || kind != want)
            continue;
        double v1 = 0, v2 = 0;
        const bool has1 = f.size() > 4 && parse_num(f[4], v1);
        const bool has2 = f.size() > 5 && parse_num(f[5], v2);
        Ref best;
        ArchEnt *bestE = nullptr;
        double bd = -1.0;
        for (ArchEnt &e : A.arch)
        {
            if (e.cls != c || !env_.valid(e.ref))
                continue;
            // Match on the position the sender actually put on the wire: for a spline anomaly that is the moving
            // child, not the parked actor root.
            Vec3 q;
            if (!arch_mirror_pos(e, q))
                continue;
            const double d = (q.x - x) * (q.x - x) + (q.y - y) * (q.y - y) + (q.z - z) * (q.z - z);
            if (bd < 0 || d < bd)
            {
                bd = d;
                best = e.ref;
                bestE = &e;
            }
        }
        const double rr = arch_range(kind);
        if (!best || bd > rr * rr)
        {
            ++A.archMiss;
            if (now - A.aaLogAt >= 1.0)
            {
                A.aaLogAt = now;
                env_.log(fmt("world.aa_rx ok=0 why=not_found cls=%s dist_cm=%.0f%s", c.c_str(),
                             bd < 0 ? -1.0 : std::sqrt(bd), dbg ? anom_dbg_sfx(now, srcTag).c_str() : ""));
            }
            continue;
        }
        bool ok = false;
        const std::string ak = pre + ent.substr(ent.find(';') + 1, std::string::npos);
        auto ap = A.aaApplied.find(ak);
        if (ap != A.aaApplied.end() && now - ap->second < 0.05)
            continue;
        A.aaApplied[ak] = now;
        if (kind == 'T')
        {
            bool a = !has1, b = !has2;
            if (has1)
                a = env_.call(best, "SetTimeAlpha", {Arg::number(v1)});
            if (has2)
                b = env_.call(best, "SetScaleAlpha", {Arg::number(v2)});
            ok = a && b;
        }
        else if (kind == 'Q')
        {
            Ref so;
            if (has1 && env_.prop_obj(best, "LevelSequenceActor", so) && env_.valid(so))
                ok = env_.call(so, "SetPlaybackPositionInFrames", {Arg::number(v1)});
        }
        else if (kind == 'M')
        {
            ok = env_.call(best, "SetTeleportationEnabled", {Arg::boolean(false)});
        }
        else
        {
            ok = bestE && arch_apply_pos(*bestE, Vec3{x, y, z});
        }
        if (ok)
        {
            ++A.stats.arch_rx;
            A.aaSeen[pre + ent] = now;
        }
        if (dbg || !ok)
            env_.log(fmt("world.aa_rx ok=%d cls=%s kind=%c dist_cm=%.0f v1=%.2f v2=%.2f%s", ok ? 1 : 0, c.c_str(), kind,
                         std::sqrt(bd), has1 ? v1 : 0.0, has2 ? v2 : 0.0,
                         dbg ? anom_dbg_sfx(now, srcTag).c_str() : ""));
    }
}

bool World::anom_quiet(double x, double y)
{
    const AnomQuiet &q = anom_.quiet;
    if (env_.now() >= q.until)
        return false;
    return (x - q.x) * (x - q.x) + (y - q.y) * (y - q.y) < q.r * q.r;
}

#if defined(S2X_DEVCMD)
void World::census(std::vector<CenRow> &out) const
{
    for (auto &[k, s] : door_.seen)
        out.push_back({"door", k, s.open ? 1 : 0});
    for (auto &[k, s] : door_.lseen)
        out.push_back({"lock", k, s.locked ? 1 : 0});
    for (auto &k : dobj_.broken)
        out.push_back({"broken", k, 1});
}
#endif

std::vector<std::string> World::export_dobj_broken() const
{
    std::vector<std::string> out(dobj_.broken.begin(), dobj_.broken.end());
    // Unresolved keys ride along so a save keeps what this client has not matched yet.
    out.insert(out.end(), dobj_.pending.begin(), dobj_.pending.end());
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

uint64_t World::digest() const
{
    uint64_t h = 0;
    const uint64_t brokenSeed = s2m::digest::fnv64_str("broken");
    // A phased key `k@n` supersedes the bare key `k`: peers that restored a save or echoed the break can hold both,
    // the host holds only the phased one, and both must hash the same.
    std::unordered_set<std::string> phased;
    for (const auto *set : {&dobj_.broken, &dobj_.pending})
        for (const std::string &k : *set)
        {
            const size_t at = k.find('@');
            if (at != std::string::npos && at > 0)
                phased.insert(k.substr(0, at));
        }
    const auto add = [&](const std::string &k) {
        if (k.find('@') == std::string::npos && phased.count(k))
            return;
        h = s2m::digest::set_add(h, s2m::digest::fnv64_str(k, brokenSeed));
    };
    for (const std::string &k : dobj_.broken)
        add(k);
    // Unresolved keys count too, so a destructible broken outside this peer's loaded cell still matches the host.
    for (const std::string &k : dobj_.pending)
        if (!dobj_.broken.count(k))
            add(k);
    return h;
}

void World::restore_dobj_broken(const std::vector<std::string> &keys)
{
    dobj_.restored_broken.clear();
    std::unordered_set<std::string> seen;
    seen.reserve(keys.size() * 2);
    for (const std::string &k : keys)
    {
        if (k.empty())
            continue;
        if (seen.insert(k).second)
            dobj_.restored_broken.push_back(k);
        const size_t at = k.find('@');
        if (at != std::string::npos)
        {
            const std::string base = k.substr(0, at);
            const std::string ps = k.substr(at + 1);
            if (!base.empty() && !ps.empty() && all_of_set(ps, "0123456789") && seen.insert(base).second)
                dobj_.restored_broken.push_back(base);
        }
    }
    dobj_reset();
}

std::string World::status()
{
    return fmt(
        "world door.seen=%d door.pend=%d dobj.seen=%d dobj.miss=%d dobj.broken=%d dobj.mine=%d ien.seen=%d "
        "anom.list=%d door.lock=%d door.lpend=%d ien.bpend=%d anom.htx=%d anom.hecho=%d anom.hfar=%d anom.rxok=%d "
        "anom.rxmiss=%d anom.ctx=%d anom.crx=%d anom.atx=%d anom.arx=%d anom.actv=%d anom.amb=%d anom.noas=%d "
        "anom.wake=%d anom.wmiss=%d anom.mwake=%d anom.btx=%d anom.brx=%d aa.tx=%d aa.rx=%d aa.miss=%d door.fast=%llu "
        "anom.hpeer=%d anom.hfarnp=%d anom.bpeer=%d anom.bfar=%d anom.spl=%d anom.spw=%d anom.spf=%d "
        "anom.mvtx=%d anom.mvrx=%d anom.mvbind=%d anom.mvsnapcm=%d anom.mvnolever=%d anom.hunttgt=%d "
        "anom.huntnolever=%d",
        (int)door_.seen.size(), (int)door_.pend.size(), (int)dobj_.seen.size(), (int)dobj_.miss.size(),
        (int)dobj_.broken.size(), (int)dobj_.mine.size(), (int)ien_.seen.size(), (int)anom_.list.size(),
        (int)door_.lseen.size(), (int)door_.lpend.size(), (int)ien_.bpend.size(), anom_.hookTx,
        anom_.hookSuppressedEcho, anom_.hookFarSkip, anom_.rxOk, anom_.rxMiss, anom_.stats.clicker_tx,
        anom_.stats.clicker_rx, anom_.stats.act_tx, anom_.stats.act_rx, anom_.stats.active_tx, anom_.stats.ambient_skip,
        anom_.stats.no_asset_drop, anom_.stats.wake_ok, anom_.stats.wake_miss, anom_.stats.move_wake,
        anom_.stats.bubble_tx, anom_.stats.bubble_rx, anom_.stats.arch_tx, anom_.stats.arch_rx, anom_.archMiss,
        (unsigned long long)door_.fast_reads, anom_.stats.hook_peer, anom_.stats.hook_far_nopeer,
        anom_.stats.bubble_peer, anom_.stats.bubble_far, anom_.stats.shot_local, anom_.stats.shot_won,
        anom_.stats.shot_far, anom_.stats.mv_tx, anom_.stats.mv_rx, anom_.stats.mv_bind, anom_.stats.mv_snap_cm,
        anom_.stats.mv_nolever, anom_.stats.hunt_tgt, anom_.stats.hunt_nolever);
}

} // namespace s2m
