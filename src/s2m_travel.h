#pragma once
#include "nola_loglevel.h"
#include "s2m_travel_logic.h"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace s2t
{

struct Vec3
{
    double x = 0, y = 0, z = 0;
};

struct Remote
{
    double x = 0, y = 0, z = 0;
    double yaw = 0;
    bool hasYaw = false;
    double recv = 0;
};

struct TraceHit
{
    bool ok = false;
    bool hit = false;
    bool hasZ = false;
    double z = 0;
};

using ActorRef = std::uint64_t;

// What the host knows about a possible conversation partner on one tick (see `talk_evidence`).
struct TalkEv
{
    bool view = false;      // the conversation window is open
    bool ixtap = false;     // the interact-press detour is installed, so a press (or its absence) is observable
    double tapAge = 1e9;    // seconds since the host's last interact press was first seen
    bool haveActor = false; // the pawn's interacted actor is an NPC and its position is known
    bool sameActor = false; // that actor is the one the press was made on
    bool alive = false;     // that actor is alive: a press on a corpse loots or carries it, it never talks
    double distCm = 1e9;    // distance from the pawn to that actor
};

// The name of the evidence that the host is in a face-to-face conversation, or nullptr.
//  view      the conversation window is open, whoever started the conversation
//  ix        the host pressed interact a moment ago on the NPC that is now its interacted actor, within range. The
//            interacted actor alone also names an NPC the host is merely looking at, hence the press and its age.
//  no_ixtap  the press detour is missing, so neither the presence nor the absence of a press can be told; the gate
//            opens rather than silencing every conversation
inline const char *talk_evidence(const TalkEv &e, double tapWindowS, double rangeCm)
{
    if (e.view)
        return "view";
    if (!e.ixtap)
        return "no_ixtap";
    if (e.tapAge <= tapWindowS && e.haveActor && e.sameActor && e.alive && e.distCm <= rangeCm)
        return "ix";
    return nullptr;
}

struct Env
{
    virtual ~Env() = default;
    virtual bool isHost() = 0;
    virtual double now() = 0;
    virtual long long unixTime() = 0;
    virtual void log(const std::string &line) = 0;
    virtual void log(nola::LogLevel, const std::string &line)
    {
        log(line);
    }
    virtual void screen(const char *, const std::string &, double)
    {
    }
    virtual bool flag(const char *name, double &out) = 0;
    virtual bool peerUp() = 0;
    virtual bool x1part(const char *tag, std::string &out) = 0;
    virtual bool remoteIn(const char *what, Remote &out) = 0;
    virtual int views()
    {
        return 1;
    }
    virtual bool hub()
    {
        return false;
    }
    virtual bool x1partV(int v, const char *tag, std::string &out)
    {
        return v == 0 && x1part(tag, out);
    }
    virtual bool remoteInV(int v, const char *what, Remote &out)
    {
        return v == 0 && remoteIn(what, out);
    }
    virtual int viewPid(int v)
    {
        return v == 0 ? (isHost() ? 1 : 0) : -1;
    }
    virtual int myPid()
    {
        return isHost() ? 0 : 1;
    }
    virtual bool inWorld(double x, double y, double z) = 0;
    virtual bool pawnValid() = 0;
    virtual bool pawnPos(Vec3 &out) = 0;
    virtual bool pawnYaw(double &out) = 0;
    virtual std::uint64_t pawnAddr() = 0;
    virtual bool pawnSetLocation(double x, double y, double z) = 0;
    virtual bool pawnTeleportTo(double x, double y, double z, double yaw) = 0;
    virtual bool setMovementMode(int mode) = 0;
    virtual int movementMode() = 0;
    virtual bool disableMovement() = 0;
    virtual bool stopMovement() = 0;
    virtual bool isFalling(bool &out) = 0;
    virtual bool getHP(double &out) = 0;
    virtual bool forceSetHP(double hp) = 0;
    virtual bool getBleeding(double &out) = 0;
    virtual bool forceSetBleeding(double v) = 0;
    virtual bool enableInput() = 0;
    virtual bool disableInput() = 0;
    virtual std::string unkillableOn() = 0;
    virtual bool unkillableOff(const std::string &uid) = 0;
    virtual bool pcCinematicLocked() = 0;
    virtual bool pawnSleeping() = 0;
    virtual void dialogRescan() = 0;
    virtual bool dialogValid() = 0;
    virtual bool dialogVisible() = 0;
    // An active quest-graph dialogue and an open host scene, both already false inside a vendor screen.
    virtual bool questDialogActive() = 0;
    virtual bool hostSceneOpen() = 0;
    // The host is talking to a quest speaker that is not a vendor (false inside a vendor screen).
    virtual bool questSpeakerTalk() = 0;
    // Proof that the host is in a face-to-face conversation with an NPC, as opposed to a radio, PDA or ambient
    // comment line it hears while free to move: the name of the evidence (see `talk_evidence`), or nullptr when
    // there is none. Called once per host tick, because the interact evidence is timed from when a press is first
    // seen.
    virtual const char *talkPartner() = 0;
    // When the host's quest system last did something tied to a quest (a quest-graph answer shown in a dialogue,
    // a quest event or journal change); -1e9 when never, and inside a vendor screen.
    virtual double questSignalAt() = 0;
    virtual TraceHit trace(double ax, double ay, double az, double bx, double by, double bz) = 0;
    virtual ActorRef spawnStreamingSource(double x, double y, double z) = 0;
    virtual int streamReady(double x, double y, double z, double radius) = 0;
    virtual void destroyActor(ActorRef ref) = 0;
    virtual bool moveActor(ActorRef ref, double x, double y, double z)
    {
        (void)ref;
        (void)x;
        (void)y;
        (void)z;
        return false;
    }
    virtual bool legacySafeTeleport(double x, double y, double z) = 0;
    virtual bool lifeDown() = 0;
    virtual bool lifeDownFrozen() = 0;
    virtual bool emGodHeld() = 0;
    virtual bool ndDead() = 0;
    virtual bool leadLockMine() = 0;
    virtual void dmgProtectUntil(double t) = 0;
};

struct SceneRow
{
    std::string kind;
    bool tpFirst = false;
    bool s2c = false;
};

struct LeadRow
{
    std::string scene;
    int steps = 0;
    bool tpOnPath = false;
};

struct CineTable
{
    std::unordered_map<std::string, SceneRow> scene;
    std::unordered_map<std::string, LeadRow> lead;
};

bool parseCineTsv(const std::string &text, CineTable &out, std::string &err);

struct LeashReq
{
    double m = 0;
    bool hasUntil = false;
    double untilT = 0;
    bool hard = false;
    std::string why;
};

struct Leash
{
    bool on = false;
    std::map<std::string, LeashReq> req;
    std::map<std::string, std::string> refused;
    bool hasPull = false;
    std::string pullName;
    double pullUntil = 0;
    double base = 350;
    bool hasLast = false;
    double last = 0;
    double flagSeen = 0;
    bool hasFlagSeen = false;
};

struct Freeze
{
    double at = 0;
    bool hasAddr = false;
    std::uint64_t addr = 0;
    std::optional<double> hp;
    bool move = false;
    std::optional<bool> input;
    std::string god;
    int held = 0;
};

struct Cine
{
    bool on = false;
    bool signal = false; // `on` without the quest scene term
    int tseq = 0;
    std::string kind;
    bool sleep = false;
    double dwAt = 0;
    bool hasDw = false;
    bool hasPos = false;
    Vec3 pos;
    double posT = 0;
    std::string rk;
    bool rm = false;
    bool mEp = false;
    bool rq = false;  // this packet: the host's conversation is a quest one
    bool qEp = false; // a quest conversation was announced during the current remote scene
    bool qd = false;  // host: the current conversation partner is a quest speaker
    double qdAt = -1e9;
    double onAt = -1e9;   // host: when the current scene signal rose (the partner may only show up later)
    bool sceneOn = false; // host: the scene signal was up on the last tick, with or without a partner
    bool talk = false;    // host: a conversation partner was seen during the current non-camera scene
    bool noPartnerLogged = false;
    bool rawOn = false; // host: dialogue, camera or scene evidence on the last tick, before the debounce hold
    bool rc = false;
    double hideUntil = 0;
    bool cjWant = false;
    double offAt = -1e9; // when the remote cinematic edge last dropped
    bool placeEnd = false;
    bool hasFollow = false;
    double followUntil = 0;
    bool hasRts = false;
    long rts = 0;
    std::optional<Freeze> fz;
    bool fzBlock = false;
    bool hasMq0 = false;
    double mq0 = 0;
    bool mqOn = false;
};

struct MqStamp
{
    bool has = false;
    double at = 0;
    std::string sid;
};

struct TpfJob
{
    std::string why;
    double x = 0, y = 0, z = 0;
    bool hasYaw = false;
    double yaw = 0;
    double t0 = 0;
    double next = 0;
    std::string stage;
    int w = 0;
    int m = 0;
    ActorRef src = 0;
    double srcX = 0, srcY = 0, srcZ = 0;
    double tx = 0, ty = 0, tz = 0;
    int falls = 0;
    bool aside = false;
};

struct Tpf
{
    int n = 0;
    std::optional<TpfJob> job;
};

struct FtCand
{
    std::string sid;
    double at = 0;
    double d = 0;
};

struct FtMine
{
    double at = 0;
    std::string sid;
    int seq = 0;
};

struct FtPend
{
    std::string seq;
    std::string sid;
    double x = 0, y = 0, z = 0;
    double at = 0;
    int tries = 0;
    std::string held;
    int view = 0;
};

struct FtFol
{
    double lowUntil = 0;
    bool hasLow = false;
    double waitUntil = 0;
    double t0 = 0;
    int tries = 0;
};

struct FtTp
{
    bool tpf = false;
    double t0 = 0;
    std::string sid;
    double x = 0, y = 0, z = 0;
    std::string stage;
    double t1 = 0;
    double t2 = 0;
    int falls = 0;
    bool told = false;
    double next = -1000;
};

struct FtLp
{
    Vec3 p;
    std::uint64_t addr = 0;
};

struct Ft
{
    double nextAt = -1000;
    std::string lk;
    bool hasLp = false;
    FtLp lp;
    double selfUntil = -1000;
    std::optional<FtCand> cand;
    std::optional<FtMine> mine;
    int seq = 0;
    std::string ev;
    double evUntil = 0;
    std::string rkey;
    std::string rkeyV[4];
    std::optional<FtPend> pend;
    std::optional<FtFol> fol;
    std::optional<FtTp> tp;
    bool hasPark = false;
    std::string park;
    double dlgAt = -1000;
    double dwAt = -1000;
};

class Travel
{
  public:
    explicit Travel(Env *env) : env_(env)
    {
    }
    bool loadCine(const std::string &tsvText);

    void tickA();
    void tickB();
    std::string outV();
    std::string outFt();
    bool remoteCine();
    bool localCine();
    bool remoteCineCamera();
    bool localCineCamera();
    bool cineOn() const
    {
        return cv_.on;
    }
    // The running host scene is a camera-locked cutscene (not a free-roaming dialogue).
    bool cineCamera() const
    {
        return cv_.on && cv_.kind == "c";
    }
    // The host's cinematic/dialogue signal without the quest scene term, for the scene tracker that
    // itself decides whether that scene is still open.
    bool cineSignal() const
    {
        return cv_.signal;
    }
    bool remoteCineCameraView(int view);
    bool frozen() const
    {
        return cv_.fz.has_value();
    }
    bool godHeld() const
    {
        return cv_.fz && !cv_.fz->god.empty();
    }
    std::string ftLockNow();
    void ftSuppress(double secs);
    void shutdown();

    double leashM();
    void leashCheck(const Remote &r, const Vec3 &p);
    void lrSet(const std::string &name, double m, double secs, const std::string &why, bool hard);
    void lrDrop(const std::string &name, const std::string &why);
    bool lrPull(const std::string &name, double m, double secs, const std::string &why);

    bool tpfNow(double x, double y, double z, std::optional<double> yaw, const std::string &why);

    void mqSeen(const std::string &sid);
    bool mqSid(const std::string &sid);
    static bool isMain(const std::string &sid);

    double cjBeforeStart(const std::string &sid);
    bool cjOnRemoteCause(const std::string &sid);

    const Cine &cine() const
    {
        return cv_;
    }
    const Leash &leash() const
    {
        return lr_;
    }
    const Tpf &tpf() const
    {
        return tpf_;
    }
    const Ft &ft() const
    {
        return ft_;
    }
    const CineTable &table() const
    {
        return cj_;
    }

  private:
    double fl(const char *name, double def);
    bool role_client()
    {
        return !env_->isHost();
    }
    void log(const std::string &s)
    {
        env_->log(s);
    }

    static std::string lrFmt(double m);
    double lrEff(double now);
    void lrOn();
    void lrApply();

    bool mqOk();
    bool dlgOk();
    int mqFlag();
    void cineTick0();
    void cineFreeze();
    bool cineRestore(const std::string &why);

    void cjTables();
    bool cjBeside(double x, double y, double z, const char *why);
    bool cjFirstSight(const std::string &sid);

    std::optional<double> tpfFloor(double x, double y, double z);
    struct Spot
    {
        double x, y, z;
        std::string how, tr;
    };
    Spot tpfSpot(double x, double y, double z, std::optional<double> yaw);
    struct Cand
    {
        double x, y;
        std::string label;
    };
    std::vector<Cand> tpfCands(double x, double y, std::optional<double> yaw);
    struct FitResult
    {
        bool ok;
        double x, y, z;
        std::string label;
    };
    FitResult tpfFit(double x, double y, double z, std::optional<double> yaw, bool floor, const std::string &why);
    void tpfEnd(const char *why);
    bool tpfStart(double x, double y, double z, std::optional<double> yaw, const std::string &why);
    bool tpfLeash(double x, double y, double z);
    void tpfStep(TpfJob &J, double now);
    void tpfTick();

    void cfollowTick();

    static const char *ftNear(double x, double y, double z, double &dist);
    bool ftMe(Vec3 &out);
    bool ftRemote(double now, double maxAge, Vec3 &out);
    std::string ftLock(double now);
    void ftPark(bool on, const std::string &why);
    void ftSee(double now);
    void ftSend(double now);
    void ftWaitOther(double now);
    void ftIn(double now);
    void ftInV(double now, int v, const std::string &sg);
    int ftNv();
    bool ftArrived(const Vec3 *q, double now, double t0);
    bool ftGround(double x, double y, double z);
    void ftTpStep(double now);
    void ftFollow(double now);
    void ftTick();

    Env *env_;
    CineTable cj_;
    bool cjLoaded_ = false;
    bool cjAnnounced_ = false;
    std::map<std::string, double> cjCauseAt_; // last accepted remote-caused teleport per trigger
    std::string cjScene_;                     // scene the last remote-caused teleport served
    double cjSceneAt_ = -1e9;
    struct CjStart
    {
        double at = 0;   // last start of the scene sid
        int repeats = 0; // starts suppressed as a loop since the last pull-eligible start
    };
    std::map<std::string, CjStart> cjStartAt_; // a repeat inside the window is a loop
    std::uint64_t cjStartPawn_ = 0;            // local pawn the stamps belong to
    Cine cv_;
    SceneHold hold_;
    MqStamp mq_;
    Leash lr_;
    std::string leashState_;
    Tpf tpf_;
    Ft ft_;
    bool hasCfFall_ = false;
    double cfFallT_ = 0;
    double cfLog_ = 0;
};

std::string luaNum(double v);
std::string luaFloat(double v);

// The #V kind carries "d" for an in-world NPC conversation and "c" for a camera-takeover cutscene.
// Only the latter may park or hide the talking peer's body, so this is the one predicate the travel
// camera state and the puppet hide paths share.
inline bool cine_kind_camera(std::string_view kind)
{
    return kind != "d";
}

} // namespace s2t

void s2m_travel_init(s2t::Env *env, const std::string &cineTsvText);
bool s2m_travel_ready();
void s2m_travel_tick_a();
void s2m_travel_tick_b();
std::string s2m_travel_out_v();
std::string s2m_travel_out_ft();
bool s2m_travel_remote_cine();
bool s2m_travel_local_cine();
bool s2m_travel_cine_on();
bool s2m_travel_cine_camera();
bool s2m_travel_cine_signal();
bool s2m_travel_remote_cine_cam_view(int view);
// The peer's body must stay visible through an in-world NPC conversation: only a camera-takeover
// cutscene parks or hides it, so the puppet hide paths consume the camera-only predicate.
bool s2m_travel_remote_cine_cam();
bool s2m_travel_local_cine_cam();
bool s2m_travel_frozen();
bool s2m_travel_god_held();
bool s2m_travel_tpf_busy();
std::string s2m_travel_ft_lock();
void s2m_travel_suppress_ft(double secs);
void s2m_travel_shutdown();
double s2m_travel_leash_m();
void s2m_travel_leash_check(const s2t::Remote &r, const s2t::Vec3 &p);
void s2m_travel_lr_set(const std::string &name, double m, double secs, const std::string &why, bool hard);
void s2m_travel_lr_drop(const std::string &name, const std::string &why);
bool s2m_travel_lr_pull(const std::string &name, double m, double secs, const std::string &why);
bool s2m_travel_pull_now(double x, double y, double z, std::optional<double> yaw, const std::string &why);
void s2m_travel_mq_seen(const std::string &sid);
bool s2m_travel_mq_sid(const std::string &sid);
bool s2m_travel_is_main(const std::string &sid);
double s2m_travel_cj_before_start(const std::string &sid);
bool s2m_travel_cj_on_remote_cause(const std::string &sid);
