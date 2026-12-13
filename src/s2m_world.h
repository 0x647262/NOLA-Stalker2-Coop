#pragma once
#include "nola_loglevel.h"
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "s2m_qobj_logic.h"
#include "s2m_world_logic.h"

namespace s2m
{

struct Ref
{
    int32_t idx = -1;
    int32_t ser = 0;
    explicit operator bool() const
    {
        return idx >= 0;
    }
    bool operator==(const Ref &o) const
    {
        return idx == o.idx && ser == o.ser;
    }
};

struct Vec3
{
    double x = 0, y = 0, z = 0;
};

struct Arg
{
    enum Kind
    {
        Nil,
        Bool,
        Obj,
        Num
    } kind = Nil;
    bool b = false;
    Ref o;
    double num = 0;
    static Arg nil()
    {
        return Arg();
    }
    static Arg boolean(bool v)
    {
        Arg a;
        a.kind = Bool;
        a.b = v;
        return a;
    }
    static Arg object(Ref r)
    {
        Arg a;
        a.kind = Obj;
        a.o = r;
        return a;
    }
    // Numeric argument: the Env decides float vs integer from the UFunction parameter it resolves.
    static Arg number(double v)
    {
        Arg a;
        a.kind = Num;
        a.num = v;
        return a;
    }
};

struct NamedRef
{
    std::string name;
    Ref ref;
};

enum class MeshRead
{
    Ok,
    NoActor,
    NoComponent,
    NullMesh
};

class Env
{
  public:
    virtual ~Env()
    {
    }
    virtual double now() = 0;
    virtual double flag(const char *name, double def) = 0;
    virtual bool is_host() = 0;
    virtual void log(const std::string &line) = 0;
    virtual void log(nola::LogLevel, const std::string &line)
    {
        log(line);
    }
    virtual bool remote(const char *tag, std::string &out) = 0;
    virtual bool peer_loopback() = 0;
    virtual int peer_sessions() = 0;
    virtual bool local_pawn(Vec3 &pos, int64_t &id) = 0;
    virtual bool gate(std::string &key, bool &open) = 0;
    virtual bool level_name(std::string &out) = 0;
    virtual bool read_data(const char *name, std::string &out) = 0;
    virtual void list_class(const char *cls, std::vector<Ref> &out) = 0;
    virtual bool valid(Ref r) = 0;
    virtual bool location(Ref r, Vec3 &out) = 0;
    virtual bool set_location(Ref, const Vec3 &)
    {
        return false;
    }
    // Move a scene component in world space. The spline anomalies carry their phase on a child component while the
    // actor root stays parked, so the mirror has to drive that component instead of the actor.
    virtual bool set_component_location(Ref, const Vec3 &)
    {
        return false;
    }
    virtual std::string full_name(Ref r) = 0;
    virtual std::string class_name(Ref r) = 0;
    virtual bool class_chain_has(Ref r, const char *cls, int depth) = 0;
    virtual bool prop_bool(Ref r, const char *prop, bool &out) = 0;
    virtual bool prop_obj(Ref r, const char *prop, Ref &out) = 0;
    virtual bool call_vec(Ref r, const char *fn, Vec3 &out) = 0;
    virtual bool call_bool(Ref r, const char *fn, bool &out) = 0;
    virtual bool call_int(Ref r, const char *fn, int &out) = 0;
    // Float/double return value of a reflected UFunction (no parameter names needed for reads).
    virtual bool call_num(Ref, const char *, double &)
    {
        return false;
    }
    // Object return value of a reflected UFunction.
    virtual bool call_obj(Ref, const char *, Ref &)
    {
        return false;
    }
    // PrimaryActorTick.TickInterval of an actor: read it, or write `value` back when `write` is true and then
    // report the interval the engine actually holds. Returns false when the engine build exposes neither path.
    virtual bool actor_tick_interval(Ref, bool /*write*/, float & /*value*/)
    {
        return false;
    }
    // Re-register the actor's tick function so a just-shortened TickInterval is served on the next frame instead of
    // on the next step of the old interval grid.
    virtual bool actor_tick_flush(Ref)
    {
        return false;
    }
    // True when a local gunshot was fired within `window` seconds.
    virtual bool recent_shot(double /*window*/)
    {
        return false;
    }
    // Last known positions of the connected remote players (fresh pose only). Appends to `out`; no peers by default.
    virtual void remote_players(std::vector<Vec3> & /*out*/)
    {
    }
    virtual bool call(Ref r, const char *fn, const std::vector<Arg> &args) = 0;
    virtual MeshRead mesh_name(Ref actor, std::string &out) = 0;
    virtual Ref asset(const char *path) = 0;
    virtual bool spawn_fx(Ref at, Ref niagara) = 0;
    virtual bool play_sound(Ref at, Ref event) = 0;
    virtual bool spawn_fx_at(Ref, Ref, const Vec3 &)
    {
        return false;
    }
    virtual bool play_sound_at(Ref, Ref, const Vec3 &)
    {
        return false;
    }
    virtual void owned_components(Ref actor, const char *comp_class, std::vector<NamedRef> &out) = 0;
    virtual bool set_anim_door_state(Ref actor, const char *comp_prop, int value) = 0;
    virtual void flush_out()
    {
    }
    virtual void flush_out_p0()
    {
        flush_out();
    }
    virtual void note_anom_quiet(double, double, double, double)
    {
    }
    virtual int views()
    {
        return 1;
    }
    virtual bool remote_view(const char *tag, std::string &out, int view)
    {
        return view == 0 && remote(tag, out);
    }
    virtual int view_sessions(int view)
    {
        return view == 0 ? peer_sessions() : 0;
    }
    virtual bool view_loopback(int view)
    {
        return view == 0 && peer_loopback();
    }
    virtual bool quest_obj(Ref)
    {
        return false;
    }
    virtual uint64_t actor_addr(Ref)
    {
        return 0;
    }
    virtual bool near_local_bolt(const Vec3 &, double)
    {
        return false;
    }
    virtual bool clicker_play_cached(const Vec3 &, bool &fxOk, bool &sfxOk)
    {
        fxOk = false;
        sfxOk = false;
        return false;
    }
    virtual void clicker_cache_assets(Ref, Ref)
    {
    }
    virtual void clicker_cache_invalidate()
    {
    }
    virtual std::string brk_event(Ref)
    {
        return {};
    }
    virtual bool anom_shape_bounds(Ref, int &out_r, int &out_h)
    {
        (void)out_r;
        (void)out_h;
        return false;
    }
    // Class chain of an actor ("A > B > C") plus the reflected property and function names that look like movement,
    // targeting or tick control. Diagnostic text for the wanderer probe; empty when the engine build gives nothing.
    virtual std::string anom_reflect(Ref)
    {
        return {};
    }
    // Players that a hunting wanderer could choose: the host's own pawn and every remote player, with the SIDs of
    // the items in their equipment slots (the world keeps those that have an artifact tier). Appends to `out`;
    // nothing by default.
    struct HuntPlayer
    {
        int64_t id = 0;
        Vec3 pos{};
        bool local = false;
        std::vector<std::string> artifacts;
    };
    virtual void hunt_players(std::vector<HuntPlayer> & /*out*/)
    {
    }
    // Steer a wanderer's own target to `at` through whatever target/move-to property or function the engine build
    // exposes. False when no such lever exists.
    virtual bool hunt_steer(Ref, const Vec3 & /*at*/)
    {
        return false;
    }
    // True when hunt_steer can work on this engine build. Asked once; the hunt choice is skipped without a lever.
    virtual bool hunt_lever()
    {
        return false;
    }
};

struct ViewMerge
{
    std::map<std::string, std::map<int, std::pair<std::string, double>>> m;
    std::vector<std::string> merge(const std::vector<std::vector<std::pair<std::string, std::string>>> &per,
                                   double now);
};

struct DestructRow
{
    std::string kind;
    std::string mesh_asset;
    std::string fx;
    std::string au;
    int phases = 1;
};

struct ClickStep
{
    std::string comp;
    std::string ev;
    std::string fn;
    std::string tag;
};

struct ActionRow
{
    std::string rule;
    std::string cc;
    std::string on;
    std::string off;
    std::vector<ClickStep> click;
};

struct AnomalyRow
{
    int cd = 0;
    int h = 0;
    int r = 0;
    std::string n;
    bool roam = false;  // the prototype carries movement parameters: the actor wanders on its own
    bool slots = false; // wanderer hunts artifacts slotted on a player (OnlyDetectSlotsArtifacts)
    int hunt = 0;       // cm within which it picks a hunt target (HuntDistance)
};

struct Tables
{
    std::unordered_map<std::string, DestructRow> destruct;
    std::unordered_map<std::string, ActionRow> actions;
    std::unordered_map<std::string, AnomalyRow> anomaly;
    std::unordered_map<std::string, int> artTier; // artifact SID -> tier (rank of its rarity by cost)
    std::unordered_set<std::string> roamBase;     // native anomaly types of every roaming row
    std::unordered_map<std::string, std::string> lockbrk;
    bool have_destruct = false;
    bool have_actions = false;
    bool have_anomaly = false;
    bool have_lockbrk = false;
};

bool load_destruct(Env &env, std::unordered_map<std::string, DestructRow> &out);
bool load_actions(Env &env, std::unordered_map<std::string, ActionRow> &out);
bool load_anomaly(Env &env, std::unordered_map<std::string, AnomalyRow> &out,
                  std::unordered_map<std::string, int> &tiers);
bool load_lockbrk(Env &env, std::unordered_map<std::string, std::string> &out);
bool load_tables(Env &env, Tables &t);
std::string dump_tables(const Tables &t);

// Kind of an Arch/Spline anomaly family from its Blueprint class name ('T','Q','S','L','M'), or 0 when the class is
// not one of the mirrored families. Matching is exact once the generated "_C" suffix is removed, so a world prop
// whose name merely contains Bulb, Mist or Vortex can never classify as an anomaly.
char arch_kind_of(const std::string &cls);

using UseDeny = std::function<bool(Ref hit, const std::string &key)>;

struct ListOnce;
struct KeyIndex;

class World
{
  public:
    explicit World(Env &env);
    ~World();
    World(const World &) = delete;
    World &operator=(const World &) = delete;
    bool load();
    void frame();
    void tick100();
    void door_tick();
    void dobj_tick();
    void dobj_rx();
    // A local interaction tap on `actor` (the interacted actor's object name). Door and lock changes are attributed
    // to the tapped door only; other doors changing inside the window get no urgent flush.
    void note_ixtap(double now, const std::string &actor);
    void ien_tick();
    void anom_frame_rx();
    void anom_tick();
    void anom_on_activate(Ref actor, const char *src, bool is_active_state = false);
    void anom_clicker_hit(const Vec3 &q);
    // A shot fired by a remote player: origin and direction (any length) in world space. Tests the ray
    // against the bubbles this peer has loaded and pops the first one when the shooter's own pop does not arrive.
    void anom_peer_shot(const Vec3 &origin, const Vec3 &dir);
    struct AnomStats
    {
        int clicker_tx = 0;
        int clicker_rx = 0;
        int act_tx = 0;
        int act_rx = 0;
        int active_tx = 0;
        int ambient_skip = 0;
        int no_asset_drop = 0;
        int hook_echo = 0;
        int hook_far = 0;
        int hook_far_nopeer = 0; // subset of hook_far: no remote player position was known to rescue the event
        int hook_peer = 0;       // hook events kept because a remote player stood inside the near radius
        int rx_miss = 0;
        int skip_active = 0;    // #AN force skipped: local anomaly already in its active phase
        int stage2_confirm = 0; // ;2 arrived while our own force was still in flight (no second force)
        int wake_ok = 0;        // activation tick interval opened to 0 before a peer-triggered force
        int wake_miss = 0;      // engine exposed no tick interval path on that actor
        int move_wake = 0;      // IdleParticle re-activated on a wandering orb
        int bubble_tx = 0;      // bubble pops broadcast to the peer
        int bubble_peer = 0;    // subset of bubble_tx: popped bubble was outside our own range and inside a peer's
        int bubble_far = 0;     // pops of peer-only bubbles dropped: the remote player was no longer near
        int shot_local = 0;     // peer shot popped a local bubble (no host pop within the window)
        int shot_won = 0;       // peer shot hit a bubble but the peer's own pop arrived first
        int shot_far = 0;       // peer shot ray reaches a bubble only beyond the shot-pop range
        int bubble_rx = 0;      // bubble pops replayed from the peer
        int arch_tx = 0;        // #AA entries published
        int arch_rx = 0;        // #AA entries applied
        int mv_tx = 0;          // wanderer poses published
        int mv_rx = 0;          // wanderer poses received
        int mv_bind = 0;        // received wanderers bound to a local actor
        int mv_snap_cm = 0;     // largest jump applied to a bound local wanderer
        int mv_nolever = 0;     // bound wanderers whose own movement could not be switched off
        int hunt_tgt = 0;       // hunt targets steered to a remote player
        int hunt_nolever = 0;   // hunt targets chosen but the engine exposes no lever
    };
    const AnomStats &anom_stats() const
    {
        return anom_.stats;
    }
    std::string out_o();
    std::string out_z();
    std::string out_p();
    std::string out_qo();
    std::string out_an();
    std::string out_aa();
    void aa_frame_rx();
    void aa_recv(const std::string &rem, const std::string &pre, double now, const char *src = "frame");
    bool anom_quiet(double x, double y);
    void set_use_deny(UseDeny f)
    {
        use_deny_ = std::move(f);
    }
    std::string status();
    std::vector<std::string> export_dobj_broken() const;
    // Order-independent 64-bit digest of the broken destructible set (read-only; doors are per-peer, not symmetric).
    uint64_t digest() const;
    void restore_dobj_broken(const std::vector<std::string> &keys);
    const Tables &tables() const
    {
        return tab_;
    }
#if defined(S2X_DEVCMD)
    struct CenRow
    {
        std::string fam, key;
        int v = 0;
    };
    void census(std::vector<CenRow> &out) const;
#endif

  private:
    struct DoorSeen
    {
        double y0 = 0;
        bool open = false;
        bool chg = false;
        double quiet_until = 0;
        bool has_y0 = true;
        bool y0_open = false;
        // Verification of the last remote state this peer applied. Once the leaf settles after the quiet window,
        // the applied target decides whether the closed-pose baseline `y0` was wrong (re-baseline) or the door
        // refused the command (adopt its real state without echoing it back).
        bool verify = false;
        bool tgt_open = false;
        bool pre_valid = false;
        double pre_yaw = 0;
        double verify_until = 0;
        double settle_yaw = 0;
        int settle_n = 0;
        int refused = 0;
        // Times of the latest state changes (ring of 4): a door that flips four times inside the breaker window
        // is fighting another writer and stops syncing.
        double flip_at[4] = {0, 0, 0, 0};
        int flip_n = 0;
        // State changes nobody tapped: a door that keeps doing this on its own is quest- or sensor-driven.
        double untapped_first = 0;
        int untapped_n = 0;
        // Object name of the door actor, matched against tap names (empty until the first read).
        std::string name;
    };
    struct NearDoor
    {
        Ref o;
        std::string k;
        double d2 = 0;
    };
    struct OutEnt
    {
        std::string key;
        bool open = false;
        double at = 0;
        uint32_t seq = 0; // door/lock transition counter; rides the O wire text to defeat NetRel's 300 s dedupe
    };
    struct DoorPend
    {
        std::string st;
        double at = 0;
        int n = 0;
    };
    struct LockSeen
    {
        bool locked = false;
        bool chg = false;
    };
    struct Door
    {
        std::map<std::string, DoorSeen> seen;
        std::vector<OutEnt> out;
        std::unordered_map<std::string, std::string> applied;
        std::map<std::string, DoorPend> pend;
        std::map<std::string, LockSeen> lseen;
        std::vector<OutEnt> lout;
        std::unordered_map<std::string, char> lapp;
        std::unordered_map<std::string, uint32_t> tseq; // per-key transition counter, never reset with the door
        std::map<std::string, DoorPend> lpend;
        std::map<std::string, double> lans;
        // Keys that stopped syncing for the session: the flip-flop breaker tripped on them.
        std::unordered_set<std::string> muted;
        // Doors that change state on their own (quest or sensor logic). Clients send only tapped changes for them.
        std::unordered_set<std::string> autod;
        // Nearest in-range doors from the last full scan, re-read between scans for closed->open edges.
        std::vector<NearDoor> nearby;
        double fast_at = -1e9;
        uint64_t fast_reads = 0; // leaf reads made by the fast path this session (never reset with the doors)
        double list_at = 0;
        double rot_at = 0;
        int rot = 0;
        double rot_log_at = -1e9;
        int rot_log_sup = 0;
        double defer_log_at = -1e9;
        int defer_log_sup = 0;
        std::optional<int> sess;
        std::optional<std::string> nl;
        std::optional<int64_t> pw;
    };

    struct DCls
    {
        std::string k;
        const DestructRow *e = nullptr;
        bool w = false;
    };
    struct DSeen
    {
        Ref ref;
        double x = 0, y = 0;
        std::string k;
        bool watched = false;
        int p = 0;
        std::string m;
        double at = 0;
    };
    struct DMiss
    {
        int n = 0;
        double x = 0, y = 0;
        std::string k;
        double since = 0;
        double last_seen = 0;
    };
    struct DSig
    {
        int p = 0;
        std::string m;
        int n = 0;
    };
    struct DPend
    {
        double at = 0;
        int p = 0;
        std::string m;
        std::string k;
        std::optional<int> ph;
    };
    struct DOut
    {
        std::string key;
        double at = 0;
    };
    struct Dobj
    {
        bool init = false;
        std::optional<std::string> wkey;
        std::optional<std::string> level;
        std::unordered_set<std::string> broken;
        // Keys that only suppress local echoes (the bare key of a phased break, the object's home key). They are
        // not part of the synced set, so they never reach digest(), saves or the relay.
        std::unordered_set<std::string> broken_local;
        // Remote-broken keys the loaded world has not resolved yet. Kept out of `broken` so digest()
        // and the hide/rehide path only see keys that are actually resolved.
        std::unordered_set<std::string> pending;
        bool held(const std::string &k) const
        {
            return broken.count(k) > 0 || broken_local.count(k) > 0;
        }
        double pend_at = -1e9;
        std::vector<std::string> restored_broken;
        std::map<std::string, DSeen> seen;
        std::map<std::string, DMiss> miss;
        std::vector<DOut> out;
        std::unordered_map<std::string, DCls> cls;
        std::unordered_map<std::string, std::string> home;
        std::unordered_map<std::string, DSig> sigs;
        std::unordered_map<std::string, double> quiet;
        std::map<std::string, DPend> pend;
        std::vector<std::string> mine;
        std::string last_z;
        double list_at = 0;
        double poll_at = 0;
        double rot_at = 0;
        int rot = 0;
        int rehid = 0;
        double st_at = 0;
        int st_n = 0;
        double st_ms = 0;
        int st_all = 0, st_near = 0, st_w = 0;
        int poll_n = 0;
        double poll_gap_max = 0;
        double fx_at = 0;
        int fx_n = 0;
        int mesh_null = 0;
        double crate_log_at = -1e9;
        int crate_log_sup = 0;
    };

    struct IenApp
    {
        std::string w;
        double at = 0;
    };
    struct IenOut
    {
        std::string key;
        bool en = false;
        double at = 0;
        std::string mask;
    };
    struct IenPm
    {
        std::string mask;
        double at = 0;
    };
    struct Ien
    {
        std::map<std::string, bool> seen;
        std::vector<IenOut> out;
        std::map<std::string, IenApp> app;
        std::map<std::string, bool> brk;
        std::map<std::string, bool> bseen;
        std::vector<std::pair<std::string, double>> bout;
        std::map<std::string, IenPm> pm;
        std::map<std::string, DoorPend> bpend;
        std::optional<int> sess;
        double list_at = 0;
        std::map<std::string, std::string> qst;
        std::map<std::string, std::string> qapp;
        std::unordered_set<std::string> qmiss;
        double qlist_at = 0;
    };

    struct AnomEnt
    {
        std::string key;
        std::string cls;
        Ref ref;
        double x = 0, y = 0, z = 0, r = 0, h = 0, cd = 0;
        double br = 150;       // bubble body radius for the shot hit test
        bool peerOnly = false; // inside a remote player's range only (bubble probe, no enter events)
        bool roam = false;     // self-moving: pose-synced, never entered
    };
    // A bubble a peer shot hit, waiting for the peer's own pop before it is popped locally.
    struct ShotPop
    {
        Ref ref;
        std::string cls, key;
        Vec3 q{};
        double due = 0;
    };
    struct AnomOut
    {
        std::string e;
        double until = 0;
    };
    struct AnomQuiet
    {
        double until = 0, x = 0, y = 0, r = 0;
    };
    struct ClickerSent
    {
        double x = 0, y = 0, z = 0, at = 0;
    };
    struct MoveEnt
    {
        Ref ref;
        std::string cls;
        double txAt = -1e9;
        Vec3 txPos{};
        bool hasTx = false;
        int lastSeq = 0;
    };
    // A host wanderer followed by the pose stream. Identity is continuity of the stream, not a name or an absolute
    // position: the track keeps its local actor for as long as poses keep arriving.
    struct RoamTrack
    {
        std::string cls;
        Vec3 pos{};
        Vec3 vel{};
        double rxAt = 0;
        bool hasVel = false;
        Ref ref; // bound local actor, invalid until one is found
        double bindTryAt = -1e9;
        Vec3 cur{};
        bool hasCur = false;
        double applyAt = 0;
        Vec3 lastSet{};
        bool hasSet = false;
        char lock = 0; // 0 free, 'a' actor tick off, 'c' movement components off, 'x' no lever found
        double unlockUntil = 0;
        std::vector<NamedRef> lockComps;
    };
    struct HuntState
    {
        double at = -1e9;
        int64_t pid = 0;
        bool noLeverLogged = false;
    };
    // Per-actor activation tick keep-alive: anomaly actors idle on a coarse tick interval, and a peer-triggered
    // ForceActivateOnce is only consumed on the next tick of that grid.
    struct TickWake
    {
        Ref ref;
        float orig = 0.f;
        bool saved = false;
        double until = 0;
    };
    // Bubble pop detector state, keyed by anomaly key: the explosion Niagara turning active is the pop event.
    struct BubbleEnt
    {
        bool expl = false;
        double txAt = -1e9;
    };
    // A sibling component riding the same spline follower as the primary child, offset kept relative to it.
    struct ArchSib
    {
        Ref ref;
        Vec3 off{};
    };
    // One Arch/Spline anomaly the host mirrors: state kind plus the last values actually put on the wire.
    struct ArchEnt
    {
        Ref ref;
        std::string cls;
        char kind = 0; // T=time/scale alpha, Q=sequence frame, S=spline actor, L=wandering light, M=mist unlock
        Vec3 pos{};    // mirrored position: the spline follower for 'S', the actor root for every other kind
        double v1 = 0, v2 = 0;
        bool hasV1 = false, hasV2 = false;
        double sentAt = -1e9;
        Vec3 sentPos{};
        bool hasSent = false;
        double missLogAt = -1e9;
        // 'S' only: these spline anomalies park the actor root at the spline origin and drive a child component
        // along the curve, so the phase that has to travel is that child's world location.
        Ref child;             // non-root, non-spline component that carries the phase
        bool probed = false;   // moving-child discovery already ran for this actor
        double probeAt = -1e9; // when it last ran, so a miss is retried at a slow rate
        Vec3 root{};           // last sampled actor root
        bool hasRoot = false;
        bool rootMoves = false;    // the root itself travels (AVortexAnomaly): mirror it, never the child
        std::vector<ArchSib> sibs; // co-moving children replayed together with the primary child
    };
    struct Anom
    {
        int seq = 0;
        std::vector<AnomOut> out;
        std::unordered_map<std::string, double> seen;
        std::vector<AnomEnt> list;
        double list_at = 0;
        std::unordered_map<std::string, bool> inside;
        std::unordered_map<std::string, double> sent;
        std::vector<ClickerSent> clickerSent;
        std::vector<MoveEnt> moveRefs;
        std::vector<RoamTrack> roamTracks;
        std::unordered_map<uint64_t, wl::RootObs> rootSeen; // last scan's root per actor, for the motion detector
        std::unordered_set<uint64_t> roamSeen;              // actors observed travelling (unknown wanderers)
        std::unordered_map<std::string, bool> roamCls;      // class -> roams by table row or native base
        std::unordered_set<std::string> noLeverLogged;
        std::unordered_map<uint64_t, HuntState> hunt;
        double mvTxLogAt = -1e9;
        int mvTxSince = 0;
        double mvRxLogAt = -1e9;
        double mvSnapLogAt = -1e9;
        double mvNoActorLogAt = -1e9;
        double relayAt = -1e9;   // last time the host advertised that it relays wanderer activations
        double relayTxAt = -1e9; // host: last advertisement published
        int huntLever = 0;       // 0 not asked yet, 1 steering possible, 2 no lever on this build
        int mvRxSince = 0;
        AnomQuiet quiet;
        double diagAt = 0;
        std::string diagCause;
        std::unordered_map<uintptr_t, double> forcedUntil;
        std::unordered_map<uintptr_t, double> forcedAt;
        // Local (native) activation timeline per anomaly actor, recorded from the OnActivationStateStarted /
        // OnActiveStateStarted hooks even when the event itself is suppressed as a ForceActivateOnce echo.
        std::unordered_map<uintptr_t, double> localActAt;
        std::unordered_map<uintptr_t, double> localActiveAt;
        // stage=2 (";2") rate limit; kept apart from `sent` so the trailing OnActiveStateStarted of a cycle is
        // not eaten by the Activation limiter (that is why active_tx stayed at 0 on live peers).
        std::unordered_map<std::string, double> activeSent;
        std::unordered_set<std::string> unseenLogged;
        std::unordered_set<uint64_t> moveProbed; // actors already dumped by world.anom_move_probe (pwrldiag=1)
        int64_t nearScanPid = -1;                // pawn already dumped by world.anom_near (pwrldiag>=2)
        Vec3 nearScanPos{};                      // pawn position of that dump (re-runs after 30 m of travel)
        bool hasScanPos = false;
        Vec3 scanPos{};
        std::vector<ShotPop> shotPops;
        double shotFarLogAt = -1e9;
        std::vector<Vec3> peerPos; // remote player positions, refreshed on a short cadence by anom_peers()
        double peerAt = -1e9;
        int hookTx = 0;
        int hookSuppressedEcho = 0;
        int hookFarSkip = 0;
        int rxOk = 0;
        int rxMiss = 0;
        AnomStats stats;
        double clickerTxLogAt = -1e9;
        int clickerTxLogSup = 0;
        double clickerRxLogAt = -1e9;
        int clickerRxLogSup = 0;
        double hookTxLogAt = -1e9;
        int hookTxLogSup = 0;
        std::unordered_map<uintptr_t, TickWake> tickWake;   // actors currently woken for peer-triggered activation
        std::unordered_map<uintptr_t, double> moveWakeAt;   // wandering orb IdleParticle re-activate throttle
        std::unordered_set<uintptr_t> moveWakeLogged;       // orbs already reported by world.anom_move_wake
        std::unordered_map<std::string, BubbleEnt> bubbles; // bubble pop detector state by anomaly key
        std::vector<ArchEnt> arch;                          // Arch/Spline anomalies mirrored through #AA
        std::vector<AnomOut> outAA;                         // pending #AA entries
        double archScanAt = -1e9;
        int archSeq = 0;
        int archMiss = 0;
        std::unordered_map<std::string, double> aaSeen;    // de-duplicated inbound #AA entries
        std::unordered_map<std::string, double> aaApplied; // last value applied per #AA receiver key
        double aaLogAt = -1e9;
        std::optional<int64_t> lastPid;
        std::optional<std::string> lastLevel;
    };

    std::string key_of(const Vec3 &q) const;
    bool key_parts(const std::string &k, std::string &p, long &x, long &y, long &z) const;
    bool key_close(const std::string &a, const std::string &b);
    // Exact key first, else with keyfix the nearest key within keytol (first in list order wins ties). With `idx` the
    // list is indexed once and reused across lookups; the list must not change while `idx` lives.
    Ref key_find(const std::vector<Ref> &objs, const std::string &k, KeyIndex *idx = nullptr);
    bool door_key(Ref o, std::string &k);
    bool door_leaf_yaw(Ref o, double &yaw);
    // One leaf reading of one door: baseline capture, post-apply verification, edge detection and TX. `fast` reads
    // report closed->open edges only; everything else waits for the full scan.
    void door_leaf(Ref o, const std::string &k, double yaw, double now, bool fast);
    void door_fast(double now);
    // Records a state change of the door; true when it is the fourth inside the breaker window.
    static bool door_flip_trips(DoorSeen &s, double now);
    void door_mute(const std::string &k, double now, const DoorSeen &s);
    bool lock_on();
    std::string brk_event(Ref o);
    void lock_receive(const std::string &k, char st, double now, ListOnce *list = nullptr);
    void lock_scan(Ref o, const std::string &k, double now);
    bool ien_break(const std::string &k, double now, ListOnce *list = nullptr);

    void dobj_reset();
    std::string dg_name(Ref o);
    std::string dg_mesh(Ref o);
    void dg_sig(Ref o, int &p, std::string &m);
    DCls dg_info(Ref o, const std::string &name);
    std::string dg_replay(Ref o, const DCls &c, std::optional<int> ph, double now);
    std::string dg_apply(Ref o, const std::string &name, const std::string &k, std::optional<int> ph, double now);
    bool dg_find(const std::string &k, Ref &o, std::string &name, const std::vector<Ref> *cached = nullptr);
    bool dg_alive(const std::string &name, bool has_pos, double x, double y, const std::vector<Ref> *cached = nullptr);
    void dg_report(const std::string &k, double now, const std::string &why);
    std::string dobj_hide(Ref o);
    bool dobj_hidden(Ref o);
    void dobj_receive(double now);
    void dobj_evaluate(std::map<std::string, DSeen> &cur, double now, const Vec3 &lpos, double r2,
                       const std::vector<Ref> *cached = nullptr);
    void dobj_scan(double now, const Vec3 &lpos, double r2);
    void dobj_poll(double now, const Vec3 &lpos, double r2);

    bool ien_table();
    std::string ien_apply_act(Ref hit, const std::string &cls, bool want);
    void ien_apply_mask(Ref o, const std::string &mask, const std::string &k);
    std::string ien_mask(Ref o);
    void ien_receive(double now);
    void ien_scan(double now, const Vec3 &lpos);
    bool qobj_on();
    bool qobj_read(Ref o, qobj::ObjState &s);
    void qobj_tick(double now);

    bool mc_on();
    bool rem_merge(const char *tag, std::string &out, ViewMerge &vm, bool door);
    bool rem_union(const char *tag, std::string &out);
    int sessions_all();
    bool key_beyond(const std::string &k, const Vec3 &pos, double r2) const;
    void anom_ensure_tab();
    // Remote player positions, cached for a quarter second so per-event hooks stay cheap.
    const std::vector<Vec3> &anom_peers(double now);
    double anom_peer_d2(const Vec3 &q, double now); // squared distance to the nearest remote player (inf if none)
    bool anom_near_peer(const Vec3 &q, double radius, double now);
    // anompeerr (cm): radius around a remote player inside which anomaly events are relevant; 0 turns it off.
    double anom_peer_radius();
    void anom_shotpop_tick(double now);
    // True (and the pending local pop is cancelled) when the peer's own pop for a shot-hit bubble arrived.
    bool anom_shotpop_won(const Vec3 &q, double now);
    void anom_bubble_emit(const std::string &cls, const std::string &key, double now, bool peerOnly);
    void anom_recv(const std::string &rem, const std::string &pre, double now, const char *src = "frame");
    // Opens the activation tick of one anomaly actor so a peer-triggered ForceActivateOnce is consumed on the
    // next frame instead of the next coarse tick; the original interval is restored by anom_wake_expire().
    bool anom_wake_up(Ref actor, const char *src);
    void anom_wake_expire(double now);
    // Re-activates an idle VFX component (IdleParticle) that is visible but stopped, as seen on the circus orbs.
    void anom_move_wake(Ref actor, const std::string &cls, double now);
    // True for a self-moving actor: its table row or native base says so, or its root was seen travelling.
    bool anom_roaming(Ref actor, const std::string &cls);
    bool anom_roam_class(Ref actor, const std::string &cls);
    // Follower: fold one host pose into the track list (binding a local actor on first sight).
    void anom_roam_rx(const std::string &cls, const Vec3 &pose, double now, ListOnce &once);
    RoamTrack *anom_roam_find(const std::string &cls, const Vec3 &pos, double now, double baseCm, double perSecCm);
    void anom_roam_apply(double now);
    void anom_roam_lock(RoamTrack &t);
    void anom_roam_release(RoamTrack &t);
    void anom_roam_unlock_for(Ref actor, double now);
    void anom_roam_probe(Ref actor, const std::string &cls, const std::string &key);
    void anom_hunt_tick(double now);

  public:
    // Gives every held-off wanderer copy its own movement back and forgets the pose tracks. Called on hot reload,
    // when the module port goes off, and by the frame path on a role change, anomsync 0 or the end of the session.
    void anom_roam_release_all(const char *why);

  private:
    // Detects a bubble pop from its explosion Niagara and queues the #AN ;B entry. `peerOnly` marks a bubble that is
    // outside the local player's range and only watched because a remote player is near it; its pop is sent only
    // while that player is within anompeerr of `q`.
    void anom_bubble_probe(Ref actor, const std::string &cls, const std::string &key, const Vec3 &q, double now,
                           bool peerOnly);
    // Receiver: replays a popped bubble on the matching local actor and claims the pop so the local probe does not
    // send it straight back.
    bool anom_bubble_pop(Ref actor, const std::string &cls, const std::string &key, const Vec3 &q);
    void arch_scan(double now);
    void arch_tick(double now);
    // 'S' phase carrier: the non-root, non-spline child that travels the spline. Discovered once per actor.
    bool arch_moving_child(ArchEnt &e);
    // Position the wire carries for one entry: the follower of a stationary-root spline actor, else the actor root.
    bool arch_mirror_pos(ArchEnt &e, Vec3 &out);
    // Replay one received position onto the same component the sender sampled.
    bool arch_apply_pos(ArchEnt &e, const Vec3 &want);

    Env &env_;
    Tables tab_;
    bool loaded_ = false;
    bool ien_logged_ = false;
    bool anom_logged_ = false;
    Door door_;
    Dobj dobj_;
    Ien ien_;
    Anom anom_;
    ViewMerge vm_o_, vm_p_;
    UseDeny use_deny_;
};

std::vector<std::string> world_export_dobj_broken();
// A remote player's shot as received (pitch/yaw in degrees, world space). Origin is taken from that player's pose.
void world_peer_shot(int view, double pitchDeg, double yawDeg);
void world_restore_dobj_broken(const std::vector<std::string> &keys);
uint64_t world_digest();

} // namespace s2m
