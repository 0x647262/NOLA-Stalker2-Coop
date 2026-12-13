// Private declarations shared by the s2m_bodies_*.cpp translation units.
// Every entity below is defined in exactly one owning .cpp; the other
// translation units only see the declarations.
#pragma once

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "s2m_bodies.h"
#include "s2m_armor_logic.h"
#include "s2m_audio.h"
#include "s2m_bodies_logic.h"
#include "s2m_bodies_ro.h"
#include "s2m_bodies_tp_logic.h"
#include "s2m_avbones_logic.h"
#include "s2m_cgcmc_logic.h"
#include "s2m_equip_parse.h"
#include "s2m_ixtap.h"
#include "s2m_session.h"

#include <polyhook2/Detour/x64Detour.hpp>
#include "s2x_hot.h"
#include "s2m_damage.h"
#include "s2m_items.h"
#include "s2x_extern.h"
#include "s2x_istate_nat.h"
#include "s2n_join_api.h"
#include "s2m_lshold_api.h"
#include "s2n_offsets.h"
#include "nola_diag.h"
#include "nola_math.h"
#include "nola_seh.h"
#include "nola_strmap.h"
#include "nola_time.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <deque>
#include <set>
#include <unordered_set>

#undef far
#undef near

bool s2m_travel_tpf_busy();
bool s2m_travel_cine_on();
bool s2m_travel_remote_cine();

namespace s2m_bodies
{
namespace detail
{

using x0::Call;
using x0::Ref;
using x0::Rot;
using x0::Vec3;
namespace lg = m01::lg;
using lg::fmt;
using lg::num;
using lg::tf;
constexpr x0::Mod MOD = x0::Mod::bodies;

double FL_dyn(const char *k, double d);
#define FL(k, defv)                                                                                                    \
    ([]() -> double {                                                                                                  \
        const static x0::Flag f_{(k), static_cast<double>(defv)};                                                      \
        return f_.d();                                                                                                 \
    }())
std::string FS(const char *k);
extern int g_cv;
extern int g_shN[x0::kMaxClients];
extern bool g_inv;
bool multi();
std::string lf_quote(std::string_view s);
void LOG(x0::LogLevel lvl, const std::string &s);
void LOG(const std::string &s);
void LOG_LVL(uint8_t lv, const std::string &s);
const lg::Ctx C{&FL_dyn, &FS, &LOG, &LOG_LVL};

std::wstring W(std::string_view s);
std::string N8(const std::wstring &s);

bool has(const Ref &r);
bool valid(const Ref &r);
std::string strip_full(const std::string &f);
std::string sfull(const Ref &r);
std::string nm(const Ref &r);
std::string leaf_dot(const std::string &s);
std::string ostr(const std::optional<int64_t> &v);
std::string ostrd(const std::optional<double> &v);

bool loc(const Ref &r, Vec3 &v);
bool rot(const Ref &r, Rot &o);
bool hide_actor(const Ref &r, bool h);
void wake_audio(const Ref &r);
bool set_loc(const Ref &r, const Vec3 &v);
bool set_yaw(const Ref &r, double yaw);
bool set_collision(const Ref &r, bool on);
bool no_collision(const Ref &r);
bool destroy_actor(const Ref &r);
bool fcall(const Ref &r, const wchar_t *fn, float &out);
bool bcall(const Ref &r, const wchar_t *fn, bool &out);
Ref ocall(const Ref &r, const wchar_t *fn);
Ref pref(const Ref &r, const char *p);
Ref mediator();
std::optional<int64_t> guid_of(const Ref &o);
bool destroy_model(int64_t uid);
std::vector<Ref> comps(const Ref &o, const wchar_t *cls);
void t0_fix(const Ref &c);
Ref add_comp(const Ref &actor, const wchar_t *cls, bool manual);
bool attach(const Ref &c, const Ref &parent, const std::string &sock);

extern nola::StrMap<Ref> g_seqs;
extern nola::StrSet g_paMiss;
Ref asset(std::string_view path);
Ref seq_asset(std::string_view key, std::string_view path);

struct Pm
{
    bool on = false;
    Ref pawn;
    int rm = 0, mm = 0, snaps = 0, clipN = 0, clipBad = 0;
    std::optional<int64_t> rm0, mm0;
    std::optional<std::string> clip;
    uint64_t clipAI = 0;
    Ref mon;
    std::optional<double> rate;
    lg::PaState pa;
    std::optional<std::string> paLog;
    struct Ov
    {
        std::string key;
        Ref mon;
        uint64_t ai = 0;
        int bad = 0;
    };
    std::map<std::string, Ov> ov;
};
struct Cyc
{
    double t;
    std::string why;
    double hp;
};
struct KickD
{
    int n = 0, s = 0;
    double until = 0, mHA = 0, mHH = 0, mAng = 0, t0 = 0, tPk = 0;
    Vec3 bHA{}, bHH{}, bF{};
};
struct Body
{
    Ref pawn;
    std::optional<std::string> path;
    bool setup = false;
    std::optional<double> ref;
    std::optional<std::string> state;
    lg::PupPos pos;
    std::vector<Ref> wcomps;
    std::vector<Ref> oldW;
    std::optional<std::string> wstr;
    std::string pendFam;
    std::optional<std::string> det;
    std::optional<std::string> art;
    std::optional<std::string> eqStr;
    std::string armorGen;
    std::string armorKey;
    std::string armorPicks; // generator picks of the last successful redress, joined with '/'
    std::string armorList;  // picks the sender's body held, as received; empty without a list
    lg::EqLatch eqLatch;    // last list received for the current worn items
    lg::PartWatch parts;
    double armorTryAt = 0;
    int armorFails = 0;
    std::optional<bool> tgtCrouch;
    int tgtCrouchN = 0;
    Ref tgtCapFor, tgtMeshFor, tgtPoseFor, tgtPoseMesh;
    double tgtHh0 = 0, tgtMeshZ = 0, tgtCrAt = 0, tgtCrDz = 0, tgtHitAt = 0, tgtPoseAt = 0;
    int tgtHitParts = 0, tgtPoseN = 0;
    bool tgtPoseOk = false;
    Ref tgtMon; // clip mirrored onto the hit proxy's own AnimInstance
    uint64_t tgtMonAI = 0;
    // Every active upper-body/action overlay slot the puppet drives, replayed on the proxy's own
    // AnimInstance so the arms follow the same ContextualSlot/FullBody pose while holding a weapon.
    struct TgtOv
    {
        std::string key;
        Ref mon;
        uint64_t ai = 0;
        int bad = 0;
    };
    std::map<std::string, TgtOv> tgtOv;
    double tgtPosePosAt = 0, tgtBoneAt = 0;
    std::vector<std::string> tgtBoneNames; // proxy skeleton names, rebuilt when the meshes or world change
    uintptr_t tgtBoneTm = 0, tgtBonePm = 0;
    uint64_t tgtBoneEp = 0;
    std::vector<uint64_t> tgtHbFor;
    std::optional<double> spawnAt;
    bool hasBefore = false;
    nola::StrSet before;
    std::string pendSeen;
    int asks = 0;
    std::optional<int> rounds;
    bool gaveUp = false;
    double retryAt = 0;
    bool adoptOnly = false;
    double findAt = 0;
    std::optional<double> askedAt;
    int spawnDiag = 0; // spawn diagnostics logged for the current ask: 0 none, 1 first poll, 2 at 5 s
    bool hasSx = false;
    double sx = 0, sy = 0;
    double hpLo = 0, hpHi = 0;
    std::optional<double> lastSpawn;
    std::optional<int> ses;
    bool force = false;
    std::optional<int64_t> uid;
    bool hidden = false;
    bool closeHide = false;
    bool tgtNoColl = false;
    bool tgtMoved = false;
    bool tgtSpineLogged = false;
    Ref abpFor, naFor, uroFor, uroMesh;
    bool uroBool = true;
    uint8_t uroVis = 1;
    std::optional<double> yaw, lastT;
    std::optional<double> yawF, yawSent;
    double yawFT = 0, hbAt = -10;
    Ref yawFor;
    std::optional<lg::PupPos> pmW;
    bool nsYaw = false;
    bool broken = false;
    std::optional<double> nullMeshAt;
    nola::StrSet bad;
    std::optional<double> pfH;
    std::string paFace;
    std::optional<std::string> paSt;
    std::optional<std::string> eqSt;
    double eqUntil = 0;
    std::optional<std::string> acSt, acTok;
    double acUntil = 0;
    std::optional<std::string> ovAcSt, ovAcTok;
    double ovAcUntil = 0;
    lg::CustHoldRx ch;
    Ref vzMesh;
    Vec3 vzBase{};
    double vzCur = 0, vzUntil = 0, vzAt = 0, vzMax = 0, vzHh = 90, vzOx = 0, vzOy = 0, vzDx = 1, vzDy = 0;
    int vzLog = 0;
    bool vzOn = false;
    lg::VzScan vzS;
    std::optional<std::string> vzTok;
    lg::AcRx acRx;
    lg::LhRx lh, pda;
    Ref pdaComp;
    std::optional<std::string> hitTok;
    int hitSeq = 0;
    double hitAt = -100;
    Ref lnFor;
    std::optional<lg::LRot> lnBase;
    double lnCur = 0, lnSet = 0, lnAt = 0;
    int lnWant = 0, lnN = 0, lnLogW = 0;
    lg::YawHold yh;
    lg::LadSt lad;
    std::vector<uint64_t> ladHid;
    Pm pm;
    bool wd = false, wdOut = false, wdGod = false;
    bool wdPromptReady = false, wdHealed = false, wdBarkMuted = false;
    double wdBaseHoldSecs = 0.0, wdHealUntil = 0.0;
    bool wHid = false;   // weapon props hidden for the downed/wake pose
    size_t wHidSeen = 0; // address signature of the wcomps already scanned for hiding
    int wHidN = 0;
    std::vector<Ref> wHidList; // only the components this hide pass turned invisible
    Ref whc;
    bool revAnim = false;
    double revUntil = 0.0;
    Ref revMon, injComp, injMon;
    bool sleepAnim = false, sleepFail = false;
    Ref sleepMon;
    Ref wdFor;
    int wdTry = 0;
    double wdAt = 0, wwAt = 0;
    double wdNext = 0, wdLogAt = 0, wdDeadAt = -1, wdBadSince = 0;
    lg::WdWatch ww;
    double wsnap = 0;
    std::string wsock;
    Ref wsComp;
    bool wsHand = false, rlWant = false, wBolt = false, wKnife = false;
    std::string bKey;
    Vec3 rlLast{};
    Rot rlLastR{};
    bool rlCan = false;
    std::string rlBaseKey;
    const char *acRel = nullptr;
    bool rlKeep = false, wrlAdd = false;
    Vec3 rlKL{};
    Rot rlKR{};
    double rlKT0 = -1;
    std::string wskel, wrlPath, wrlSlot;
    Ref wrlMon;
    double wrlT0 = 0, wrlUntil = 0;
    int shSeen = -1, shN = 0;
    KickD shd;
    int rdN = 0;
    double rdAt = 0;
    bool rlAmmo = false;
    std::map<std::string, double> roA;
    double roAt = 0, roSampAt = 0;
    bool roPt = false;
    std::string roLog, roSamp;
    uint64_t kidMesh = 0;
    bool god = false;
    double godAt = 0;
    std::optional<double> deadAt;
    int held = 0;
    double ignored = 0;
    std::optional<double> realAt;
    int bleedCleared = 0;
    std::optional<std::string> parkOn;
    int parkDrop = 0;
    std::deque<Cyc> cyc;
    int cycN = 0;
    Ref rmFor;
    std::optional<int64_t> rm0;
    int rmN = 0, stopN = 0;
    Ref walkFor;
    int walkN = 0;
    Ref cmcOff;
    int cmcN = 0;
    Ref flComp, flSpot, flExtra, flBeam, flMesh, flFor;
    bool flOn = false;
    bool flLocked = false;
    bool flFallback = false;
    bool flHadComp = false;
    double flEmRetryAt = 0;
    double flRedressAt = 0;
    double flBindAt = 0;
    double flFirstAt = 0;
    double flStateLogAt = 0;
    double flRebindLogAt = 0;
    double flEmLogAt = 0;
};
struct LookE
{
    std::string path;
    std::vector<std::string> mats;
    bool main = false;
    bool vis = true;
    Ref sk;
    std::vector<Ref> matRefs;
};
struct Far
{
    bool on = false;
    Ref actor, main;
    std::optional<bool> hidden;
    std::optional<std::string> state;
    lg::FarPos fp;
    double retryAt = 0;
    size_t buildIdx = 0;
    double rate = 1.0;
    // Far to near hand-off: the far body stays up, moving, until the near puppet is placed.
    bool handoff = false;
    double handoffAt = 0;
    // Rejected-capture backoff (see lg::far_cap_next).
    int capFails = 0;
    double capRetryAt = 0;
};
struct Gate
{
    std::optional<std::string> key;
    Ref lastPw;
    std::string lastKey;
    std::optional<double> since;
    std::optional<std::pair<double, double>> lp;
    bool open = false;
    lg::Hold hold;
    m01::tplg::TpKillState tp;
};
struct Cmo
{
    uint64_t addr = 0;
    Ref a;
    double at = 0;
    int back = 0;
};
struct GM
{
    uint64_t addr = 0;
    Ref a, pmc;
    lg::Mover k;
};
struct Ns
{
    bool made = false;
    std::map<std::string, GM> k;
    lg::NsS s;
    bool live = false;
    int logMk = 0;
};
struct Abg
{
    bool reg = false;
    double next = 0;
    nola::StrSet seen;
    int nseen = 0;
    std::map<std::string, std::vector<double>> kill;
    std::map<std::string, double> cap;
    int lastBad = 0;
};
struct Pai
{
    Ref body;
    bool hasBody = false;
    std::optional<double> t0;
    std::optional<bool> on;
    int n = 0;
    std::optional<double> logAt, capAt;
    std::vector<double> kill;
};
struct CvSaved
{
    double v;
    bool isint;
};
struct Offt
{
    int set = 0, again = 0;
    bool saved = false;
    std::map<std::string, CvSaved> sv;
    uint64_t doneEpoch = 0;
    int doneWant = -1;
    double recheckAt = -1;
    bool rechecked = false;
};
struct SelfLook
{
    struct LastStatics
    {
        std::string wname;
        std::string statics;
    };
    bool has = false;
    std::string wname, str, meshPath;
    double at = 0;
    double changedAt = 0;
    bool emptyStatics = false;
    int emptyRescans = 0;
    std::map<std::string, LastStatics> lastStatics;
    int64_t eqType = -2;
    uint64_t lastPawn = 0;
};
struct Pl
{
    Body pup, tgt;
    Far far;
    lg::JgGate jg;
    bool hasCmo = false;
    Cmo cmo;
    lg::NB nb;
    lg::RVel rvel;
    lg::MvRing mv;
    lg::SmStat sm;
    lg::PfState pf;
    lg::PfxH pfxH;
    std::vector<double> pfxR;
    std::optional<double> jumpUntil;
    m01::Dmg dmg;
    Pai pai;
    bool kzOut = false;
    int kzN = 0;
    int pid = -1;
    bool gone = false;
    double pupLogAt = -100;
    std::string pupLogCause;
};
struct HlStat
{
    int on = 0;
    int off = 0;
    int rebind = 0;
    int emRetry = 0;
    int lockFail = 0;
    double at = 0;
};
struct St
{
    Pl pl[x0::kMaxClients];
    Gate wg;
    int cmoN = 0, cmoBack = 0;
    Ns ns;
    HlStat hl;
    int dgN = 0;
    double dgSweepAt = 0;
    uint64_t dgEpoch = 0;
    struct DgHpEnt
    {
        int32_t idx = -1;
        int32_t serial = 0;
        double mh = 0;
    };
    std::unordered_map<uint64_t, DgHpEnt> dgHpCache;
    uint64_t dgHpGen = 0;
    std::unordered_set<uint64_t> nocol;
    std::optional<lg::Quiet> quiet;
    std::optional<lg::Shot> shot;
    int niN = 0;
    Abg abg;
    Offt offt;
    bool pmVelLog = false;
    m01::tplg::FarLookLru<std::vector<LookE>> farLookByPid;
    SelfLook self;
    double eqNextAt = 0;
    uint64_t eqLastPawn = 0;
    std::string eqCached;
    lg::EqPicks eqPicks;
    std::string eqLogged;
    bool wasGateBusy = false;
    std::vector<std::pair<x0::Mod, m01::OwnCheck>> own;
    m01::Ext ext;
};
St &S();
Pl &V();
Pl &VW(int v);
void publish_keep_uids();
struct CvScope
{
    int was;
    bool in;
    explicit CvScope(int v) : was(g_cv), in(g_inv)
    {
        g_cv = v >= 0 && v < x0::kMaxClients ? v : 0;
        g_inv = true;
    }
    ~CvScope()
    {
        g_cv = was;
        g_inv = in;
    }
    CvScope(const CvScope &) = delete;
    CvScope &operator=(const CvScope &) = delete;
};
std::string pup_key(int v);
bool is_body(const Ref &o);
int body_view(const Ref &o, bool &isTgt);
bool other_spawning();

bool owns_avatar();
bool pm_vel();
Ref local_pawn();
bool local_pos(Vec3 &v);

bool remote_snap(lg::RSnap &r);
std::optional<std::string> rpart(const char *tag);
// Delayed MV animation state (see avanimd): the ring is fed from the puppet tick, readers get the
// state in force one playout delay ago, or the live state when the ring is off or stale.
void mv_feed(const lg::RSnap &r, double now);
lg::Mv mv_view(double now, std::optional<double> *yaw = nullptr);
std::optional<std::string> remote_life();
bool remote_sleeping();
bool remote_down();
bool remote_cine();
bool local_cine();
bool any_cine();
bool loot_pending();
bool loot_body(const Ref &o);

bool body_ok(const Body &B);
bool body_held(const Body &B);
bool gate_open();
void body_lost();

bool in_world(double x, double y, double z);
bool remote_in(const lg::RSnap &r, const char *what);
bool pawn_out(const Ref &o);

void far_hide(Far &F);
void pup_smoother_reset(Pl &s, int v, bool fromFar = false);
bool lock_npc_flashlight(uint64_t pawnAddr);
bool read_fl_lights_on(uint64_t fcAddr, bool &outOn);
void aim_flash(const Body &P, int view);
void pup_flash_reset(Body &B);
void pup_flash_clear(Body &B);
void kz_hold();

void tg_note(const char *why, double hp);
void tg_park(const char *why);
void tg_back();

bool human_class(const Ref &ai);
bool human_anim(const Ref &pawn);
Ref pm_ai(const Body &P);

bool body_remove(Body &B, const char *what);

void destroy_comp_item(const Ref &c);

void comp_no_coll(const Ref &c);

void pup_pda_clear(Body &B);

void pup_inj_clear(Body &B);

void pup_rev_stop(Body &B, bool stopMontage);

void pup_mute_bark(Body &B, bool mute);

bool read_whc_hold_seh(const uint8_t *p, float &out);

bool write_whc_hold_seh(uint8_t *p, float val);

void whc_apply_hold(Body &P, const Ref &whc);

void pup_wounded_iso(Body &P, bool on);

bool whc_transform_locked(const Body &P, double now);

void destroy_wcomps(Body &B);

// The third-person weapon, its attachments and a held detector hang off the puppet's mesh sockets, so
// a downed peer keeps a floating gun beside the body for the whole fall/wake cycle. Only the components
// this pass actually turned invisible are listed for restore, so props the builder already hid (ammo
// shells, unloaded attachments) keep their own state.
void pup_wpn_vis(Body &P, double now);

void tgt_pose_clear(Body &T, const char *why);

void drop_body(Body &B);

int quests_pending_seh(const uint8_t *p);
int quests_pending();

bool body_gate();

int pup_num(const Ref &o);
bool max_hp(const Ref &o, double &mh);
Ref pup_find(Body &P, const Vec3 &lp, double lo, double hi, lg::FindRej *rej = nullptr);

void pup_spawn(Body &P, const lg::RSnap &r, const Vec3 &lp, double now, const char *sid, double lo, double hi,
               const char *tag);

std::wstring far_file();
bool far_capture(const Ref &pawn);
bool far_load();
bool far_build_step(Far &F);
bool far_build(Far &F, const Vec3 &pos);
void far_tick(Far &F, const lg::RSnap &r, const Vec3 &lp, double now, bool jgHold);

Ns &ns_st();
void ns_stop(GM &g);
GM *ns_mover(Ns &N, const Ref &a, const std::string &key, bool &made_new);
bool ns_drive(Ns &N, GM &g, const Ref &a, double now);

double pf_z(Body &P, const lg::RSnap &r);
std::optional<double> pa_yaw(Body &P, const lg::RSnap &r, double speed, double now);

bool ns_pup(Body &P, const lg::RSnap *rp, double now);

void cm_off(Body &P, double now);

void pup_uro(Body &P);

void pup_anim(Body &P);

void pm_clip_stop(Pm &Q, const Ref &ai);
void pm_off(Body &P);

Ref pa_asset(const std::string &rel);
Ref seq_asset(std::string_view full);
bool wrl_play(Body &P, double at);
bool wsh_gun_play(Body &P, const char *path, double rate);
void wrl_start(Body &P, const lg::WrlEnt &e, const std::string &tok, const std::string &fam);

Ref pa_asset(const std::string &rel);
std::string ostrs(const std::optional<std::string> &s);

void pa_overlay(Pm &Q, const Ref &ai, const std::vector<lg::PaOv> &want);

namespace ro = m01::ro;
struct RoArr
{
    ro::Tf *p;
    int32_t n, max;
};
struct RoHook
{
    std::mutex mu;
    std::atomic<uint64_t> mesh{0};
    int n = 0;
    uint64_t at = 0;
    std::vector<int> par;
    std::vector<ro::Tgt> tg;
    bool capReq = false, capDone = false;
    ro::Pick capPick;
    std::vector<ro::Loc> cap;
    std::atomic<uint64_t> hits{0}, done{0};
};
RoHook &roh(int v);
constexpr uintptr_t kFinBone = 0x96a08;
extern const uint8_t kFinBoneSig[];
extern uint64_t g_finTramp;
extern x0::hot::Detour *g_finDet;
extern bool g_finTried;
void ro_post(uint8_t *m);
void ln_post(uint8_t *m);
void ab_post(uint8_t *m);
bool fin_install();
bool fin_sig_ok(const uint8_t *p);
extern std::atomic<uint64_t> g_abSrc, g_abSrcCalls;
extern std::atomic<bool> g_finShuttingDown;
void fin_detour(uint8_t *m);
bool fin_install();
struct RoSkel
{
    uint64_t mesh = 0;
    Ref m;
    ro::Skel k;
    bool bad = false;
};
extern std::unordered_map<uint64_t, RoSkel> g_roSk;
extern uint64_t g_roSkEpoch;
extern std::map<std::string, std::map<int, ro::Loc>> g_roCap;
extern int g_roCapGen;

ro::Tf *ro_buf(uint8_t *m, int n);
bool ro_cap_do(uint8_t *m, RoHook &h);
bool ro_cap_seh(uint8_t *m, RoHook &h);
bool ro_apply_seh(uint8_t *m, RoHook &h);
extern std::atomic<uint64_t> g_roLkMiss, g_lnLkMiss, g_abLkMiss;

void ro_post(uint8_t *m);
const ro::Skel *ro_skel(const Ref &mesh);
void ro_tick(Body &P, const std::string &rh, bool detBase, const std::string &use, bool isAc, bool artBase);

void lad_hide(Body &P, bool on);
void sh_diag(Body &P, bool start);
void rl_hand(Body &P);
void pup_pda_prop(Body &P, bool show);
struct RevTarget
{
    int view = -1;
    Vec3 pos{};
    bool found = false;
};
RevTarget pup_rev_closest(const Body &P, const Vec3 &pp, double maxDistCm);
void pup_rev_face(Body &P);
void pup_rev_start(Body &P, Pm &Q, const Ref &ai, double now);
void pup_rev_tick(Body &P, double now);
double lh_clip(const char *st, const std::string &fam, double def);
bool pa_play_anim(const Ref &ai, const Ref &q, const std::string &slotName, float bi, float bo, float rate,
                  int loopCount, Ref &outMon, bool stopAll);
void pa_clips(Body &P, Pm &Q, const Ref &ai, double speed, double vx, double vy, const lg::RSnap &r);

struct LnArr
{
    lg::LnTf *p;
    int32_t n, max;
};
struct LnHook
{
    std::mutex mu;
    std::atomic<uint64_t> mesh{0};
    int n = 0;
    double deg = 0;
    uint64_t at = 0;
    double ax[3] = {1, 0, 0};
    std::vector<lg::LnStage> st;
    std::atomic<uint64_t> hits{0}, done{0};
};
LnHook &lnh(int v);
extern std::set<uint64_t> g_lnBad;

bool ln_apply_seh(uint8_t *m, const std::vector<lg::LnStage> &st, const double *ax, double deg, int n);
void ln_post(uint8_t *m);
void ln_set(uint64_t mesh, double deg);
bool ln_bind(Body &P, const Ref &mesh);

namespace ab = m01::ab;
struct AbArr
{
    ab::Tf *p;
    int32_t n, max;
};
struct AbSk
{
    int n = 0;
    bool ok = false;
    Ref m;
    std::vector<std::string> names;
    std::vector<int> par;
    ab::Sel sel;
};
struct AbRx
{
    ab::Sel sel;
    std::vector<int> par;
    int n = 0;
    std::deque<ab::Pose> ring;
    ab::Pose tmp;
    double first = 0, last = 0;
    int seq = -1;
    uint64_t pk = 0, calls = 0, hits = 0, done = 0;
    double logAt = 0;
};
struct AbCap
{
    uint64_t mesh = 0;
    Ref ref;
    int n = 0;
    ab::Sel sel;
    std::vector<ab::Tf> buf, tmp;
    double at = 0, hookAt = 0, bindAt = 0;
    uint64_t cnt = 0, miss = 0, direct = 0, dchg = 0, sent = 0;
    double logAt = 0;
    bool noMesh = false;
    bool forced = false;
    uint8_t vbt0 = 0;
};
extern std::mutex g_abm;
extern std::map<uint64_t, AbSk> g_abSk;
extern std::map<uint64_t, AbRx> g_abRx;
extern AbCap g_abCap;
extern std::atomic<bool> g_abOn;
extern std::atomic<double> g_abYaw, g_abDelay;
extern std::set<uint64_t> g_abBadHash;

const AbSk *ab_skel(const Ref &mesh);

bool ab_cap_seh(uint8_t *m, ab::Tf *dst, int n);
bool ab_apply_seh(uint8_t *m, int n, const std::vector<int> &par, const ab::Sel &sel, const ab::Pose &p, double w,
                  double yaw);
void ab_post(uint8_t *m);

uint64_t ab_leader_seh(uint64_t m);
void ab_restore(AbCap &C);

std::string ab_str();

void ab_tick(Body &P);

void pa_lean(Body &P, double now);
bool yaw_frame(const Body &P, double now);

void pup_move(Body &P, double vx, double vy, double speed, double now, const lg::RSnap &r);

bool pup_recycle(const char *why);
bool pfx_tick(Body &P, double speed, double now);

std::string lead_at(const std::string &part);

Vec3 rl_loc();
Rot rl_rot();
void rl_set(Body &P, bool force);
void rl_hand(Body &P);

void pw_snap(Body &P);

void tick_frame();

int mesh_kids_gate(uint64_t m, bool clear);

void pup_kids(Body &P);

void bolt_place(Body &P);
void knife_place(Body &P);
void pup_gun(Body &P, const std::string &x1);
void pup_det(Body &P, const std::string &det);
void pup_art(Body &P, const std::string &spec);
bool rd_sock(const Ref &c, const char *s, Vec3 &v);
double rd_dist(const Vec3 &a, const Vec3 &b);
bool kick_rd(const Ref &pawn, Vec3 &ha, Vec3 &hh, Vec3 &f);
void kick_step(KickD &K, const Ref &pawn, bool start, const char *who, const std::string &tag, double win);
extern Ref g_kN;
extern double g_kNAt, g_kNPos;
extern bool g_kNSh;
extern KickD g_kND;
extern std::string g_kNTag;
void npc_diag();
void sh_diag(Body &P, bool start);
void rl_diag(Body &P);
bool rl_ammo_part(const std::string &path);
void rl_ammo(Body &P);
void pup_weapon(Body &P);

void pup_art(Body &P, const std::string &spec);

void pup_det(Body &P, const std::string &det);

void pup_gun(Body &P, const std::string &x1);

int wd_state(const Ref &pawn);
bool pup_god(Body &P, bool on);
float pup_hp(const Ref &pawn);
void pup_down(Body &P, bool down, const char *why, double now);

constexpr double kSleepMaxSpeed = 50.0; // cm/s: a moving/sprinting peer is never asleep in bed

void pup_sleep(Body &P, bool want, double speed);

std::optional<double> vz_trace(double x, double y, double z0, double z1);

void vz_set(Body &P, double nc);

void vz_begin(Body &P, double now);

void vault_lift(Body &P, double now);

void vz_frame();

const std::unordered_map<std::string, std::string> &armor_gen_map();
const std::unordered_set<std::string> &armor_sids();
bool is_armor_sid(const std::string &sid);
bool read_local_worn(uint64_t pa, s2m_worn::Worn &out);
void refresh_self_scan();

std::string eq_str();
void pup_armor(Body &P);
void pup_parts(Body &P);

void pup_flash(Body &P, const Far &F);

void pup_tick();

void pup_fast();

extern int g_hitN;
std::optional<double> hit_rel(const Ref &pawn, std::string &why);
void hit_tgt(Body &P, const Body &T, const lg::RSnap &r, double amount, double now, const std::optional<double> &relO,
             int zoneO);
void tgt_still(Body &T);

void tgt_walk(Body &T);

void tgt_cmc(Body &T);

struct HitCfg
{
    int parts = 0, tick = 0, paOff = 0, visOk = 0, coll = 0, joints = 0, phys = 0, prof = 0, paN = 0, chans = 0;
    int ce0 = -1, ce1 = -1, meshPa = -1;
    std::string profOwn, profName, profSrc;
};

// Every modular SkeletalMeshComponent on the invisible target (head, torso armour, arms, legs) is
// inspected, but the main mesh is the one that owns the skeleton's kinematic PhysicsAsset bodies:
// modular parts are leader-posed by the body blueprint itself and can never create physics state.
// Kinematic bodies also need bUpdateJointsFromAnimation, otherwise they stay parked at the bind pose.
bool tgt_hb_seen(const Body &T, uint64_t a);

void tgt_hb_mark(Body &T, uint64_t a);

// GetPhysicsAsset() is a plain C++ accessor rather than a reflected UFunction, so calling it through
// the reflection bridge always fails and reported "no physics asset" no matter what the mesh carried.
// The asset is the component's PhysicsAssetOverride, or the physics asset of the mesh asset it draws.
Ref tgt_phys_asset(const Ref &sm);

int tgt_ce(const Ref &sm);

struct HitProf
{
    std::string name; // collision profile read from the reference mesh
    int ce = -1;
    uint8_t resp[32] = {};
    bool respKnown = false;
    std::string src = "fallback";
};

// A live human NPC body is the authority for how a mesh that bullets DO resolve per bone is set up:
// its profile name, its collision mode and its per-channel responses. Reading it costs a handful of
// reflected calls once per setup sweep, and it beats guessing Stalker 2 channel assignments.
HitProf tgt_hit_prof();

// Copies the reference setup onto one component: the named profile when one exists (its responses come
// with it), the reference's per-channel responses when it only had "Custom", or the built-in fallback
// table when there is no reference at all. Pawn is always forced to Ignore, so the invisible twin can
// never block the local player's capsule sweep - matching how a real body's mesh does not stop walkers.
int tgt_hit_apply(const Ref &sm, const HitProf &p, bool perChan);

HitCfg tgt_hitbox_setup(Body &T);

// Leader pose drives the proxy's bones from the puppet, but the engine refuses to create physics state
// on a leader-posed skeletal mesh (USkeletalMeshComponent::ShouldCreatePhysicsState), so the proxy
// loses every PhysicsAsset body a bullet trace can hit. This path is kept only for an explicit A/B run.
void tgt_pose_leader(Body &T, const Ref &tm, const Ref &pm, double now);

// The visible puppet runs the real animation state machine (crouch/aim/run clips); the invisible
// target does not. Since the proxy cannot be a leader-posed follower (that costs it every hit body),
// it keeps its own AnimInstance and replays the same montage the puppet plays: both components pose
// the same skeleton from the same asset, so head, hips, arms and legs land where the shooter sees them,
// while the proxy still owns kinematic PhysicsAsset bodies.
void tgt_pose_sync(Body &T, Body &P, double now, bool moving);

// ACharacter::Crouch() cannot move a pawn whose CharacterMovement is deactivated, so the crouch is
// written straight onto the capsule/mesh: half-height shrinks by `drop`, the mesh lifts by the same
// amount (feet stay planted) and bIsCrouched is published for the anim BP. No CMC re-activation, so
// no locomotion drift comes back.
void tgt_crouch(Body &T, bool want, double now);

// Bone-level proof that the proxy's hit bodies track the pose the shooter sees: samples head, hand and
// thigh sockets on both meshes and reports the distance between them. A large delta means the proxy is
// not being posed by the mirrored clip, so its PhysicsAsset bodies sit somewhere the bullets are not.
void tgt_bones(Body &T, Body &P, double now);

void tgt_tick();

void tgt_fast();

void dup_hide(const Ref &o, const char *kind, const std::string &obj, double maxhp);
void dup_guard();

void ns_tick();

void pup_frame();

bool body_remove(Body &B, const char *what);
void view_gone(const char *why);
bool view_check();

extern bool g_ovInit;
extern Ref g_holdMo, g_holdAi, g_holdDone;
extern double g_holdDoneAt;
extern std::unordered_set<std::string> g_unmappedSeen;
bool montage_playing(const Ref &ai, const Ref &mo);
void act_unmapped_note(const std::string &name, const Ref &comp);
void ensure_anim_ov();
extern std::vector<Ref> g_wdViews;
extern double g_wdViewsAt;
extern std::vector<Ref> g_wdNameTbs;
extern std::vector<int> g_wdNamePrevVis;
extern bool g_wdNameHidden;

int wd_name_slot(const Ref &tb);

void wounded_prompt_name_restore();

// UE rewrites the prompt text from the prototype's NameTextKey every frame, so blanking at 20 Hz can
// never win the race (the error string flashes back between polls). Re-apply the collapse each frame.
void wounded_prompt_name_frame();

// Downed peer's prompt has no NameTextKey (game shows an error string): blank + collapse NameText, restore after.
void wounded_prompt_name_tick(double now);
void tick50();

void tick100();

void tick250();

void tick500();

void no_interact();

std::string emission_str();
bool raw_i64_seh(const uint8_t *p, size_t off, int64_t &out);
bool raw_i64(const Ref &o, size_t off, int64_t &out);
std::string cap_str(const char *key, int def);

void abp_guard();

void pup_ctl();

void pup_ai();

void off_tick();

void tick1000();

extern std::string g_detPath;
extern bool g_detOn;
extern double g_detAt;
std::string det_find(const Ref &pawn);

extern std::string g_artSpec;
extern bool g_artOn;
extern double g_artAt;
bool art_find(const Ref &pawn);

bool hr_rd(const void *p, void *out, size_t n);
extern int g_hrF;
bool hr_safe(uint64_t pawn);
extern bool g_hRelax;
std::string weapon_str();
extern lg::AcTx g_acTx;
extern double g_lastRvAt;
extern double g_fallSince;
extern Ref g_acPawn;
extern std::vector<Ref> g_acComps;
extern double g_acCompAt;
extern int g_acN;
extern lg::VzRange g_vzLocal;
extern int g_vzLocalN;
extern lg::HitSt g_hit;
void hit_poll(const Ref &pawn, double now);
std::string ix_probe();
std::string ac_poll(const Ref &pawn);
extern int g_lnTx, g_lnN;
extern bool g_flTx;
std::string mv_str();
std::string fh_str();

} // namespace detail
} // namespace s2m_bodies
