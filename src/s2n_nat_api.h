#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

void s2n_nat_install();

namespace s2nat
{
// --- NPC copy tuning shared by the native layer and its offline tests ---

// A revived zombie plays its stand-up montage where it fell. Holding the copy
// for this long keeps the montage from being dragged across the floor.
constexpr double kZombieStandUpHold = 3.0;
// A revive further than this still snaps: the stand-up has to play next to the
// host actor, not in the room the copy died in.
constexpr double kZombieReviveSnapXy = 250.0;
constexpr double kZombieReviveSnapZ = 150.0;
// Fast movers carry their charge into the ragdoll and the corpse lands metres
// away from the death spot.
constexpr double kNoImpulseSpeed = 250.0;
// body() state reported while the replacement of a remade corpse is on its way.
// It is distinct from every entry state (0..5), so a loot bind waits for the
// replacement for a bounded extra time instead of falling back to a proxy.
constexpr int kBodyRestoring = -1;
constexpr double kBodyRestoringExtraWaitS = 3.5;
// A corpse that was remade and whose replacement is not shown yet is
// restoring.
inline bool corpse_restoring(bool shown, int deadRm, bool hostAlive)
{
    return !shown && deadRm > 0 && !hostAlive;
}
// Host-published NPC flag bit: ambient human the host can talk to. Bits 0..8,
// 10..13, 14, 15, 16..19 and 23 are taken by alive/gait/focus/zombie/hidden.
constexpr uint32_t kHostTalkable = 1u << 20;
// Host-published NPC flag bit: a summoned clone or psy phantom. It is a
// short-lived puppet of its summoner: no loot, no corpse, nothing to park. An
// old peer never looks at this bit and treats the row as an ordinary mutant.
constexpr uint32_t kHostPhantom = 1u << 30;
// natphantom=0 turns phantom handling off on both roles: the host stops
// marking clones and the client reads every row as an ordinary mutant.
inline bool g_phantomOn = true;
// nabil: 0 turns the ability relay off on both roles, bit 1 relays non-damage
// effects, bit 2 also damage effects.
inline int g_abilMask = 1;
// Summon templates loaded from data/nat_abilities.tsv: prototypes that only a
// summon ability spawns (Faust's clones, the pseudodog and cat clones), never a
// real species. Empty until the table is read.
inline std::unordered_set<std::string> g_summonTemplates;
inline void set_summon_templates(std::unordered_set<std::string> t)
{
    g_summonTemplates = std::move(t);
}
// Prototype sids the summon abilities spawn their clones from. The clone
// shares the class of its summoner, so the prototype is the only static marker.
// Any class qualifies, human or mutant. Without the table the three clones the
// first release knew are used.
inline bool summon_proto_sid(const std::string &sid)
{
    if (!g_summonTemplates.empty())
        return g_summonTemplates.count(sid) > 0;
    return sid == "PseudoDogCombatSummon" || sid == "PseudoDogRetreatSummon" || sid == "Bayun_Collar_Clone";
}
// Why a host row is a phantom when it first appears: its class is a phantom
// class, or its prototype is a summon template. The class kind (human or
// mutant) does not matter: Faust's clones are human-class rows. nullptr when it
// is neither.
inline const char *phantom_first_why(bool clsPhantom, const std::string &nsid)
{
    if (!g_phantomOn)
        return nullptr;
    if (clsPhantom)
        return "class";
    return summon_proto_sid(nsid) ? "proto" : nullptr;
}
// Montage name of a summon cast that spawns same-class clones (the deer summon
// spawns other species and is excluded by the same-class rule on the host).
inline bool summon_montage(const std::string &path)
{
    std::string p;
    p.reserve(path.size());
    for (char c : path)
        p += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return p.find("summon") != std::string::npos;
}
// Coarse ability family of a mutant montage, for the host diagnostics. The
// montage name is the only ability signal that is readable without a native
// hook: abilities without a montage (trick sounds, passive auras) leave no
// trace there.
inline const char *ability_kind(const std::string &path)
{
    std::string p;
    p.reserve(path.size());
    for (char c : path)
        p += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    auto has = [&](const char *t) { return p.find(t) != std::string::npos; };
    if (has("summon"))
        return "summon";
    if (has("roar") || has("growl") || has("howl") || has("grunt"))
        return "roar";
    if (has("psy") || has("phantom"))
        return "psy";
    if (has("blink") || has("teleport"))
        return "blink";
    if (has("throw"))
        return "throw";
    if (has("charge"))
        return "charge";
    if (has("idle") || has("relax"))
        return "idle";
    return "other";
}
// One host ability line per mutant at most this often.
constexpr double kAbilityLogGapS = 0.5;
// A summon cast marks same-class actors that first show up shortly after it,
// close to the summoner, as clones.
constexpr double kSummonWindowS = 10.0;
constexpr double kSummonRadiusCm = 2500.0;
inline bool summon_clone_match(double castAge, double dist, bool sameClass, bool isCaster)
{
    return !isCaster && sameClass && castAge >= 0.0 && castAge <= kSummonWindowS && dist <= kSummonRadiusCm;
}
// Client view of a host row: the host bit, or (for a host that predates the
// bit) the prototype sid it already publishes.
inline bool phantom_row(uint32_t fl, const std::string &nsid)
{
    return g_phantomOn && ((fl & kHostPhantom) != 0 || summon_proto_sid(nsid));
}
// A phantom is gone the moment the host reports it dead or stops listing it:
// there is no corpse to keep and nothing to loot.
inline bool phantom_gone(bool phantom, bool hostAlive, bool lost)
{
    return phantom && (!hostAlive || lost);
}
// A lost dead row keeps its body as a corpse unless it is a phantom.
inline bool lost_corpse_kept(bool phantom, bool lost, bool dead, bool hasBody)
{
    return !phantom && lost && dead && hasBody;
}
// A dead phantom row never creates a copy.
inline bool phantom_row_skip(bool phantom, bool hostAlive, bool haveEnt)
{
    return phantom && !hostAlive && !haveEnt;
}

// True while a stand-up hold keeps the copy planted (order/teleport/nudge off).
inline bool npc_motion_hold(double now, double holdUntil)
{
    return now < holdUntil;
}
// True when a revive is too far from the copy to play the stand-up in place.
inline bool zombie_revive_snap(double dx, double dy, double dz)
{
    return std::hypot(dx, dy) > kZombieReviveSnapXy || std::fabs(dz) > kZombieReviveSnapZ;
}
// A charge this fast, or any mutant, must not push its velocity into the
// ragdoll: the death impulse has to be suppressed instead.
inline bool kill_needs_no_impulse(bool mutant, double speed)
{
    return mutant || speed > kNoImpulseSpeed;
}
// Ambient humans offer dialog/trade only while they are idle and friendly.
inline bool host_talkable(bool alive, bool mutant, bool vendor, bool quest, bool threat, bool shooting,
                          bool playerFocus, bool interaction)
{
    return alive && !mutant && !vendor && !quest && !threat && !shooting && !playerFocus && interaction;
}
// The dialog-enabled copy is only for ambient talkers; vendors, quest givers
// and mutants keep the plain copy prototype.
inline bool talk_copy_wanted(bool talkable, bool vendor, bool quest, bool mutant)
{
    return talkable && !vendor && !quest && !mutant;
}
// A host record may only adopt a native actor of its own species. A mutant
// record never matches a human class (a dead Burer used to bind to an
// unrelated dead human and vanish), and a human record never matches a
// mutant. The published class sid is the spawn prototype: when both sides
// carry one, the mutant species has to agree too.
inline bool pick_species_ok(bool host_mut, const std::string &host_sid, bool cand_mut, const std::string &cand_sid)
{
    if (host_mut)
    {
        if (!cand_mut)
            return false;
        if (!host_sid.empty() && !cand_sid.empty())
            return host_sid == cand_sid;
        return true;
    }
    return !cand_mut;
}
// A mutant caught mid-lunge outruns the copy's positional correction, which
// tops out at the native 450 cm/s run value; the ballistic arc then lags
// metres behind and the corpse lands away from the host death spot.
constexpr double kLeapSpeedCm = 450.0;
constexpr double kLeapRateCm = 900.0;
inline bool leap_fast(bool mutant, int movement_mode, double host_speed)
{
    return mutant && (movement_mode == 4 || movement_mode == 5 || host_speed > kLeapSpeedCm);
}
// Raise a movement/nudge rate cap while the mutant is airborne.
inline double leap_rate_cap(bool mutant, int movement_mode, double host_speed, double cap)
{
    return leap_fast(mutant, movement_mode, host_speed) ? std::max(cap, kLeapRateCm) : cap;
}
// Mid-leap the copy can be a metre or more behind; the death position has to
// be the host's, or the client corpse lands in the wrong room.
inline bool leap_snap_needed(bool mutant, int movement_mode, double host_speed, double err_cm)
{
    if (!mutant)
        return false;
    return err_cm > 150.0 || (leap_fast(mutant, movement_mode, host_speed) && err_cm > 100.0);
}
// Recast NavMesh reports a standing height above the mesh, so a real floor
// sits below the host's ground reference. A hit above the feet is an obstacle
// the capsule already stands clear of, so the window is asymmetric.
inline bool floor_snap_ok(double hitZ, double zg)
{
    return hitZ >= zg - 50.0 && hitZ <= zg + 12.0;
}
// Only a spawned client copy carries a hand weapon the client itself created;
// native actors and host-authoritative drops keep their own weapon state.
inline bool strip_weapon_before_kill(bool copy_body)
{
    return copy_body;
}
// The root CharacterMesh0 is the actor body itself: when the host reports a
// different body mesh, it always has to be applied. The generator never makes
// a copy of the body, so the "no copy yet" skip only applies to the modular
// parts around it.
inline bool look_mesh_skip(bool natg, bool special, bool body, bool mesh_differs, bool made)
{
    if (!natg || made || !mesh_differs || body)
        return false;
    return !special;
}

std::string host(int mode, uint64_t me, double rx, double ry, double rz, uint64_t pup, uint64_t tgt);
struct Player
{
    int view = 0;
    int pid = 0;
    double x = 0, y = 0, z = 0;
    uint64_t pup = 0, tgt = 0;
};
void host_views(uint64_t me, const std::vector<Player> &pl);
std::string host_view(int view);
struct Body
{
    int pid = 0;
    uint64_t a = 0;
};
void bodies(int mypid, const std::vector<Body> &others);
struct Config
{
    int natcb = 1;
    int natlookst = 0;
    int natpark = 0;
    double nathys = 1.0;
    double natparkage = 10.0;
    int natmut = 1;
    int natadopt_kept = 1;
    int offanim = 1;
    int offvb = 1;
    int natwpnsid = 0;
    int natwpnarm = 1;
    int natcpdmg = 2;
    int natcphp = 1;
    int natcover = 1;
    int natmsec = 1;
    int natmre = 1;
    int natgenmre = 1;
    int natmloop = 1;
    int natmsecq = 1;
    int natmkeep = 1;
    int natmovl = 1;
    int natrmoff = 1;
    int natnavw = 1;
    int natwpnhid = 1;
    int natlooksec = 1;
    int natmutlook = 1;
    int natgenmk = 1;
    int natmidsc = 1;
    int natdmg = 0;
    int natmc = 1;
    int natgait = 1;
    int natmab = 3;
    int natcloak = 1;
    int natcopy = 1;
    int natlegs = 1;
    int natmbh = 1;
    int natqgsafe = 1;
    int natlostfix = 1;
    // Ship the look of fixed (vendor / unique) rows so a fallback copy can be dressed.
    int natfixlook = 1;
    // List dead quest NPCs that were never seen alive.
    int natfdq = 0;
    // Seconds before a copy that was given up on is tried again (0 = never).
    double natgiveup = 30.0;
    int nateqfix = 1;
    int natkinmv = 1;
    int nateqsync = 1;
    int natturn = 1;
    int natkin = 1;
    int natkinord = 1;
    int natkinstop = 0;
    int natkinreq = 1;
    int natkinpin = 1;
    int natgaitcp = 1;
    int natloco = 1;
    int natlocoprm = 1;
    int natlocofl = 1;
    int nattraj = 1;
    int nattrajv = 1;
    int natlocosf = 1;
    int nattrajown = 1;
    int natcpvel = 1;
    int natprops = 1;
    int natmshort = 1;
    int nathit = 1;
    int natdupfix = 1;
    int natwpnlocal = 1;
    int npcvis = 1;
    int natqg = 1;
    int natfd = 1;
    int natdeadall = 1;
    int nathotkeep = 1;
    int natdeadkeep = 1;
    int natdeadpos = 1;
    int natphantom = 1;
    int nabil = 1;
    int nateqhold = 1;
    int natwide = 1;
    int natfar = 1;
    double natfardead = 4500.0;
    int natrhost = 1;
    int natcpcap = 256;
    int natdyncls = 1;
    int natlog = 0;
    double natkind = 60.0;
    double natdmax = 500.0;
    double natdcap = 1000.0;
    int natwoundfix = 1;
    int natdeathfx = 1;
};
void apply_config(const Config &cfg);
void cfg_mc(int on);
int mc_on();
bool client(int mode, const std::string &nn, const std::string &nl, uint64_t me, uint64_t pup, uint64_t tgt, int busy,
            int via);
bool own(uint64_t a);
bool own_non_vendor_spawn(uint64_t a);
bool is_vend_addr(uint64_t a);
// Re-writes the host's name into the interaction prompt of a copy; runs every frame.
void prompt_name_frame();
// The copy on this actor was promoted out of vendor mode (it is an ordinary NPC again).
bool vend_released(uint64_t a);
bool bullet_on();
bool host_bullet_covered(uint64_t actorAddr);
bool dead(const std::string &hid);
uint64_t actor(const std::string &nm, uint64_t &weapon, uint64_t &mesh);
bool listed(int32_t uid);
bool listed_addr(uint64_t a);
// The host flags this uid as a vendor (wherever the NPC stands).
bool vend_uid(int32_t uid);
// Story/adopted actors keep a nat-side hold after release: the population
// layer must be able to ask whether an actor is story-owned even when it has
// left the copy roster (Hermann invisibility came from that gap).
bool story_addr(uint64_t a);
std::string story_guid(uint64_t a);
bool park_twin(uint64_t a, int32_t uid);
bool corpse(const std::string &hid, double &x, double &y, double &z);
int natbr();
void natcb(int on);
struct FfBody
{
    int view = 0;
    int pid = 0;
    uint64_t a = 0;
    int puppet = 0;
};
struct FfHit
{
    int view = 0;
    int pid = 0;
    int puppet = 0;
    float f[5] = {};
    uint8_t ty = 0, src = 0, b7a = 0, b7b = 0;
    uint32_t bn = 0;
    double v[6] = {};
    std::string bone;
};
void ff_bodies(int on, const std::vector<FfBody> &b);
std::vector<FfHit> ff_take();
int ff_apply(uint64_t actor, const FfHit &h);
std::string ff_status(bool &any);
struct MdHit
{
    int32_t uid = 0;
    float f[5] = {};
    uint8_t ty = 0, src = 0, b7a = 0, b7b = 0;
    uint32_t bn = 0;
    double v[6] = {};
    std::string bone;
};
void md_cfg(int on);
std::vector<MdHit> md_take();
uint64_t md_find(int32_t uid);
bool replicated_to(int view, int32_t uid);
int md_apply(uint64_t actor, const MdHit &h, int64_t atk);
std::string md_status(bool &any);
void cfg_dmg(int on);
int nd_on();
int last_cause(double &age);
void gc_keep(std::vector<uint64_t> &out);
int cfg_lookre();
void cfg_inert(int on, int dsrc, uint64_t me, uint64_t pup, uint64_t tgt);
bool inert(uint64_t a, int32_t uid, int on);
struct ClsRow
{
    std::string cls, kind, sid;
    double hpmax = 0, walk = 0, run = 0, sprint = 0, invis = 0;
};
void classes(const std::vector<ClsRow> &rows);
// One row of data/nat_abilities.tsv (keys without their type prefix).
struct AbilRow
{
    std::string montage, ability, field, v;
};
void abilities(const std::vector<AbilRow> &rows);
// Wire tag "NA": ability casts for one view (host), and a received value (joiner).
std::string host_ab(int view);
void client_ab(std::string_view s);
std::string lk_hold(const std::string &slot, const std::string &key, double age, double lease, double hmax);
int lk_off(uint64_t a, int on, double lease);
bool cl_swap(const std::string &hid, uint64_t loot, uint64_t src, int &mism);
int cl_swap_tick();
uint64_t body(const std::string &hid, int &st);
void cl_own(uint64_t a, int on);
bool qi_npcadd(const std::string &sid);
bool qr_npc(const std::string &sid, std::string &guid);
std::string b164_status();
struct CenNat
{
    uint64_t a = 0;
    int32_t uid = 0;
    int kind = 0;
    int st = 0;
    bool shown = false;
    int32_t luid = 0;
    double hx = 0, hy = 0, hz = 0;
    int hp = 0;
    double age = -1;
    std::string sid;
};
void census_nat(std::vector<CenNat> &out, int &hu, int &hk_live);
bool census_hk(int32_t uid);
void feed_mode(bool on);
void feed(std::string text, double now);
struct PerfStep
{
    const char *name = "";
    int64_t dn = 0, n = 0;
    double dms = 0, dmx = 0, ms = 0, mx = 0;
    int dover = 0, over = 0;
    int64_t exc = 0;
};
struct Perf
{
    double last_ms = 0;
    const char *last_top = "-";
    double last_top_ms = 0;
    std::vector<PerfStep> steps;
    int64_t pe_fail = 0, no_fn = 0;
    int host_npcs = 0, copies_live = 0, copies_dead = 0, copies_parked = 0;
    int64_t cp_cap_hits = 0;
};
Perf perf_snapshot(bool reset_win = false);
double last_tick_ms(const char *&top_name, double &top_ms);
} // namespace s2nat

// Loot side of a corpse remake, defined by the items module. `busy`: the
// corpse is open in the loot UI or has takes in flight, so it must not be
// replaced. `remade`: the corpse is being replaced; its loot binding is
// dropped and re-established on the replacement.
extern "C" bool s2m_items_corpse_busy(uint64_t addr);
extern "C" void s2m_items_corpse_remade(uint64_t addr);
