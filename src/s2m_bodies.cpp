#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "s2m_bodies.h"
#include "s2m_armor_logic.h"
#include "s2m_audio.h"
#include "s2m_bodies_logic.h"
#include "s2m_bodies_ro.h"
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

extern "C" uint64_t s2m_bodies_load_asset_none(const wchar_t *)
{
    return 0;
}
extern "C" uint64_t s2m_bodies_spawn_actor_none(const wchar_t *, double, double, double, double, double, double)
{
    return 0;
}
extern "C" bool s2m_bodies_worn_none(uint64_t, std::string *)
{
    return false;
}
extern "C" bool s2m_bodies_redress_none(uint64_t, const char *)
{
    return false;
}
extern "C" bool s2m_bodies_redress_ex_none(uint64_t, const char *, const char *, bool, char *, int, int *)
{
    return false;
}
#pragma comment(linker, "/alternatename:s2x_load_asset=s2m_bodies_load_asset_none")
#pragma comment(linker, "/alternatename:s2x_spawn_actor=s2m_bodies_spawn_actor_none")
#pragma comment(linker, "/alternatename:s2n_join_api_worn=s2m_bodies_worn_none")
#pragma comment(linker, "/alternatename:s2n_nat_redress=s2m_bodies_redress_none")
#pragma comment(linker, "/alternatename:s2n_nat_redress_ex=s2m_bodies_redress_ex_none")

bool s2m_travel_tpf_busy();

namespace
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

double FL_dyn(const char *k, double d)
{
    return x0::fd(k, d);
}
#define FL(k, defv)                                                                                                    \
    ([]() -> double {                                                                                                  \
        static const x0::Flag f_{(k), static_cast<double>(defv)};                                                      \
        return f_.d();                                                                                                 \
    }())
std::string FS(const char *k)
{
    x0::Val v = x0::flag(k);
    if (v.k == x0::Val::nil)
        return "nil";
    if (v.k == x0::Val::f)
        return num(v.fv);
    return v.str();
}
int g_cv = 0;
int g_shN[x0::kMaxClients] = {};
bool g_inv = false;
bool multi()
{
    return x0::max_clients() > 1;
}
std::string lf_quote(std::string_view s)
{
    bool need = s.empty();
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return std::string(s);
    std::string out;
    out.reserve(s.size() + 2);
    out += '"';
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            out += '\\';
            out += (char)c;
        }
        else if (c < 0x20)
            out += ' ';
        else
            out += (char)c;
    }
    out += '"';
    return out;
}
void LOG(x0::LogLevel lvl, const std::string &s)
{
    if (g_inv && multi() && s.find(" pid=") == std::string::npos)
        x0::log(lvl, s + " pid=" + std::to_string(x0::view_pid(g_cv)));
    else
        x0::log(lvl, s);
}
void LOG(const std::string &s)
{
    LOG(x0::LogLevel::Info, s);
}
void LOG_LVL(uint8_t lv, const std::string &s)
{
    LOG(static_cast<x0::LogLevel>(lv), s);
}
const lg::Ctx C{&FL_dyn, &FS, &LOG, &LOG_LVL};

std::wstring W(std::string_view s)
{
    std::wstring o;
    size_t i = 0;
    while (i < s.size())
    {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = c;
        int n = 0;
        if (c >= 0xF0)
        {
            cp = c & 0x07;
            n = 3;
        }
        else if (c >= 0xE0)
        {
            cp = c & 0x0F;
            n = 2;
        }
        else if (c >= 0xC0)
        {
            cp = c & 0x1F;
            n = 1;
        }
        i++;
        for (int k = 0; k < n && i < s.size(); k++, i++)
            cp = (cp << 6) | ((unsigned char)s[i] & 0x3F);
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            o += (wchar_t)(0xD800 + (cp >> 10));
            o += (wchar_t)(0xDC00 + (cp & 0x3FF));
        }
        else
            o += (wchar_t)cp;
    }
    return o;
}
std::string N8(const std::wstring &s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); i++)
    {
        uint32_t cp = (uint16_t)s[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size())
        {
            cp = 0x10000 + ((cp - 0xD800) << 10) + ((uint16_t)s[i + 1] - 0xDC00);
            i++;
        }
        if (cp < 0x80)
            o += (char)cp;
        else if (cp < 0x800)
        {
            o += (char)(0xC0 | (cp >> 6));
            o += (char)(0x80 | (cp & 0x3F));
        }
        else if (cp < 0x10000)
        {
            o += (char)(0xE0 | (cp >> 12));
            o += (char)(0x80 | ((cp >> 6) & 0x3F));
            o += (char)(0x80 | (cp & 0x3F));
        }
        else
        {
            o += (char)(0xF0 | (cp >> 18));
            o += (char)(0x80 | ((cp >> 12) & 0x3F));
            o += (char)(0x80 | ((cp >> 6) & 0x3F));
            o += (char)(0x80 | (cp & 0x3F));
        }
    }
    return o;
}

bool has(const Ref &r)
{
    return r.raw != nullptr;
}
bool valid(const Ref &r)
{
    return r.valid();
}
std::string strip_full(const std::string &f)
{
    size_t k = f.find(' ');
    if (k == std::string::npos || k == 0)
        return f;
    return f.substr(k + 1);
}
std::string sfull(const Ref &r)
{
    return strip_full(x0::full_name(r));
}
std::string nm(const Ref &r)
{
    return valid(r) ? x0::obj_name(r) : std::string("nulo");
}
std::string leaf_dot(const std::string &s)
{
    return lg::leaf_of(s, '.');
}
std::string ostr(const std::optional<int64_t> &v)
{
    return v ? lg::inum(*v) : std::string("nil");
}
std::string ostrd(const std::optional<double> &v)
{
    return v ? num(*v) : std::string("nil");
}

bool loc(const Ref &r, Vec3 &v)
{
    static x0::FastCall fc;
    return valid(r) && fc.call_v(r, L"K2_GetActorLocation", v);
}
bool rot(const Ref &r, Rot &o)
{
    static x0::FastCall fc;
    return valid(r) && fc.call_r(r, L"K2_GetActorRotation", o);
}
bool hide_actor(const Ref &r, bool h)
{
    return valid(r) && Call(r, L"SetActorHiddenInGame").b(L"bNewHidden", h).run();
}
void wake_audio(const Ref &r)
{
    if (!valid(r))
        return;
    Ref mesh;
    if (x0::prop<Ref>(r, "Mesh", mesh) && valid(mesh))
        x0::prop_set<bool>(mesh, "bPauseAnims", false);
    Ref k = x0::find_path(L"/Script/AkAudio.AkComponent");
    if (!valid(k))
        return;
    Call c(r, L"K2_GetComponentsByClass");
    c.o(L"ComponentClass", k);
    if (!c.run())
        return;
    for (const Ref &ak : c.rarr())
    {
        if (!valid(ak))
            continue;
        Call(ak, L"SetComponentTickEnabled").b(L"bEnabled", true).run();
        Call(ak, L"SetActive").b(L"bNewActive", true).b(L"bReset", false).run();
        Call(ak, L"SetOutputBusVolume").f(L"BusVolume", 1.0f).run();
    }
}
bool set_loc(const Ref &r, const Vec3 &v)
{
    return valid(r) &&
           Call(r, L"K2_SetActorLocation").v(L"NewLocation", v).b(L"bSweep", false).b(L"bTeleport", true).run();
}
bool set_yaw(const Ref &r, double yaw)
{
    static x0::FastCall fc;
    return valid(r) && fc.call_set_rot(r, L"K2_SetActorRotation", Rot{0, yaw, 0}, false);
}
bool set_collision(const Ref &r, bool on)
{
    return valid(r) && Call(r, L"SetActorEnableCollision").b(L"bNewActorEnableCollision", on).run();
}
bool no_collision(const Ref &r)
{
    return set_collision(r, false);
}
bool destroy_actor(const Ref &r)
{
    return valid(r) && x0::call0(r, L"K2_DestroyActor");
}
bool fcall(const Ref &r, const wchar_t *fn, float &out)
{
    if (!valid(r))
        return false;
    Call c(r, fn);
    if (!c.run())
        return false;
    out = c.rf();
    return true;
}
bool bcall(const Ref &r, const wchar_t *fn, bool &out)
{
    if (!valid(r))
        return false;
    Call c(r, fn);
    if (!c.run())
        return false;
    out = c.rb();
    return true;
}
Ref ocall(const Ref &r, const wchar_t *fn)
{
    return valid(r) ? x0::call_o(r, fn) : Ref{};
}
Ref pref(const Ref &r, const char *p)
{
    Ref o;
    if (valid(r) && x0::prop<Ref>(r, p, o) && valid(o))
        return o;
    return Ref{};
}
Ref mediator()
{
    return x0::find_path(L"/Script/Stalker2.Default__CppMediator");
}
std::optional<int64_t> guid_of(const Ref &o)
{
    Ref med = mediator();
    if (!valid(med) || !valid(o))
        return std::nullopt;
    Call c(med, L"GetGUID");
    c.o(L"Actor", o);
    if (!c.run())
        return std::nullopt;
    return c.ri();
}
bool destroy_model(int64_t uid)
{
    Ref ai2 = x0::first_of(L"CustomConsoleManagerAI2");
    return valid(ai2) && Call(ai2, L"XDestroyModel").i(L"UID", uid).run();
}
std::vector<Ref> comps(const Ref &o, const wchar_t *cls)
{
    Ref c = x0::find_path(cls);
    if (!valid(c) || !valid(o))
        return {};
    if (!x0::class_is_a(c, L"ActorComponent"))
    {
        x0::log_everyf(x0::LogLevel::Warn, "bodies.comps_nc", 300.0, "bodies.comps_not_component cls=%ls", cls);
        return {};
    }
    Call k(o, L"K2_GetComponentsByClass");
    k.o(L"ComponentClass", c);
    if (!k.run())
        return {};
    return k.rarr();
}
void t0_fix(const Ref &c)
{
    Call(c, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", Vec3{0, 0, 0})
        .r(L"NewRotation", Rot{0, 0, 0})
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    Call(c, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{1, 1, 1}).run();
}
Ref add_comp(const Ref &actor, const wchar_t *cls, bool manual)
{
    Ref k = x0::find_path(cls);
    if (!valid(k) || !valid(actor))
        return Ref{};
    Call c(actor, L"AddComponentByClass");
    c.o(L"Class", k).b(L"bManualAttachment", manual).b(L"bDeferredFinish", false);
    if (!c.run())
        return Ref{};
    Ref r = c.ro();
    if (valid(r) && x0::is_a(r, L"SceneComponent"))
        t0_fix(r);
    return r;
}
bool attach(const Ref &c, const Ref &parent, const std::string &sock)
{
    std::wstring ws = W(sock);
    return Call(c, L"K2_AttachToComponent")
        .o(L"Parent", parent)
        .n(L"SocketName", ws.c_str())
        .i(L"LocationRule", 2)
        .i(L"RotationRule", 2)
        .i(L"ScaleRule", 2)
        .b(L"bWeldSimulatedBodies", false)
        .run();
}

nola::StrMap<Ref> g_seqs;
nola::StrSet g_paMiss;
Ref asset(std::string_view path)
{
    std::wstring w = W(path);
    Ref a = x0::find_path(w.c_str());
    if (valid(a))
        return a;
    uint64_t p = s2x_load_asset(w.c_str());
    if (p)
        a = Ref::addr(p);
    if (!valid(a))
        a = x0::find_path(w.c_str());
    return valid(a) ? a : Ref{};
}
Ref seq_asset(std::string_view key, std::string_view path)
{
    auto it = g_seqs.find(key);
    if (it != g_seqs.end() && valid(it->second))
        return it->second;
    Ref q = asset(path);
    if (it != g_seqs.end())
        it->second = q;
    else
        g_seqs.emplace(std::string(key), q);
    return q;
}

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
    double armorTryAt = 0;
    int armorFails = 0;
    std::optional<bool> tgtCrouch;
    int tgtCrouchN = 0;
    Ref tgtCapFor, tgtMeshFor, tgtPoseFor, tgtPoseMesh;
    double tgtHh0 = 0, tgtMeshZ = 0, tgtCrAt = 0, tgtCrDz = 0, tgtHitAt = 0, tgtPoseAt = 0;
    int tgtHitParts = 0, tgtPoseN = 0;
    bool tgtPoseOk = false;
    Ref tgtMon;                 // clip mirrored onto the hit proxy's own AnimInstance
    uint64_t tgtMonAI = 0;
    double tgtPosePosAt = 0, tgtBoneAt = 0;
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
    bool wHid = false;          // weapon props hidden for the downed/wake pose
    size_t wHidSeen = 0;        // wcomps count already scanned for hiding
    int wHidN = 0;
    std::vector<Ref> wHidList;  // only the components this hide pass turned invisible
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
    uint64_t wsComp = 0;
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
    bool afOff = false;
    bool pmVelLog = false;
    bool hasFarLook = false;
    std::vector<LookE> farLook;
    SelfLook self;
    double eqNextAt = 0;
    uint64_t eqLastPawn = 0;
    std::string eqCached;
    bool wasGateBusy = false;
    std::vector<std::pair<x0::Mod, m01::OwnCheck>> own;
    m01::Ext ext;
};
St &S()
{
    static St s;
    return s;
}
Pl &V()
{
    return S().pl[g_cv];
}
Pl &VW(int v)
{
    return S().pl[v >= 0 && v < x0::kMaxClients ? v : 0];
}
void publish_keep_uids()
{
    uint32_t uids[cgcmc::kMaxKeepUids];
    size_t n = 0;
    const St &st = S();
    for (int v = 0; v < x0::kMaxClients && n < cgcmc::kMaxKeepUids; ++v)
    {
        const Pl &pl = st.pl[v];
        if (has(pl.pup.pawn) && pl.pup.uid && *pl.pup.uid > 0 && n < cgcmc::kMaxKeepUids)
            uids[n++] = static_cast<uint32_t>(*pl.pup.uid);
        if (has(pl.tgt.pawn) && pl.tgt.uid && *pl.tgt.uid > 0 && n < cgcmc::kMaxKeepUids)
            uids[n++] = static_cast<uint32_t>(*pl.tgt.uid);
    }
    cgcmc::set_keep_uids(uids, n);
}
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
std::string pup_key(int v)
{
    return v == 0 ? std::string("pup") : "pup" + std::to_string(v);
}
bool is_body(const Ref &o)
{
    if (!has(o))
        return false;
    for (const Pl &p : S().pl)
        if ((has(p.pup.pawn) && o.same(p.pup.pawn)) || (has(p.tgt.pawn) && o.same(p.tgt.pawn)))
            return true;
    return false;
}
int body_view(const Ref &o, bool &isTgt)
{
    isTgt = false;
    if (!has(o))
        return -1;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        const Pl &p = S().pl[v];
        if (has(p.pup.pawn) && o.same(p.pup.pawn))
            return v;
        if (has(p.tgt.pawn) && o.same(p.tgt.pawn))
        {
            isTgt = true;
            return v;
        }
    }
    return -1;
}
bool other_spawning()
{
    bool sp[x0::kMaxClients];
    for (int v = 0; v < x0::kMaxClients; ++v)
        sp[v] = S().pl[v].pup.spawnAt.has_value() || S().pl[v].tgt.spawnAt.has_value();
    return !lg::spawn_turn(g_cv, sp, x0::kMaxClients);
}

bool owns_avatar()
{
    return x0::fs("avatarmode") == "npcpuppet" && FL("corepuppet", 0) == 1;
}
bool pm_vel()
{
    double m = FL("pupmove", 0);
    return (m == 1 || m == 3) && FL("pupanimbp", 0) == 1 && FL("nsmooth", 0) != 1;
}
Ref local_pawn()
{
    return x0::first_of(L"BP_Stalker2Character_C");
}
bool local_pos(Vec3 &v)
{
    return loc(local_pawn(), v);
}

bool remote_snap(lg::RSnap &r)
{
    const x0::Snap &s = x0::remote(g_cv);
    if (!s.ok || !s.has_pos)
        return false;
    r.seq = s.seq;
    r.x = s.x;
    r.y = s.y;
    r.z = s.z;
    r.vx = s.vx;
    r.vy = s.vy;
    r.yaw = s.yaw;
    if (s.t >= 0)
        r.t = s.t;
    else
        r.t.reset();
    r.recv = s.recv;
    return true;
}
std::optional<std::string> rpart(const char *tag)
{
    std::string o;
    if (x0::rpart(tag, o, g_cv))
        return o;
    return std::nullopt;
}
std::optional<std::string> remote_life()
{
    return lg::remote_life(rpart("L"));
}
bool remote_sleeping()
{
    return lg::remote_sleeping(rpart("SL"));
}
bool remote_down()
{
    auto st = remote_life();
    return st && *st != "a";
}
bool remote_cine()
{
    auto &fv = S().ext.remote_cine_v;
    if (fv && (g_cv > 0 || multi()))
        return fv(g_cv);
    if (g_cv > 0)
        return false;
    auto &f = S().ext.remote_cine;
    return f ? f() : false;
}
bool local_cine()
{
    auto &f = S().ext.local_cine;
    return f ? f() : false;
}
bool any_cine()
{
    return remote_cine() || local_cine();
}
bool loot_pending()
{
    auto &f = S().ext.loot_pending;
    return f ? f() : false;
}
bool loot_body(const Ref &o)
{
    auto &f = S().ext.loot_body;
    return f ? f(o) : false;
}

bool body_ok(const Body &B)
{
    return valid(B.pawn);
}
bool body_held(const Body &B)
{
    if (FL("bodysafe", 1) == 1)
        return body_ok(B);
    return valid(B.pawn);
}
bool gate_open()
{
    return !(FL("bodysafe", 1) == 1 && !S().wg.open);
}
void body_lost()
{
    auto &w = S().wg;
    if (FL("bodysafe", 1) == 1 && w.since)
    {
        w.since = std::max(*w.since, x0::now());
        w.open = false;
    }
}

bool in_world(double x, double y, double z)
{
    return FL("kzsafe", 0) != 1 || x0::in_world(x, y, z);
}
bool remote_in(const lg::RSnap &r, const char *what)
{
    Pl &s = V();
    if (FL("kzsafe", 0) != 1 || x0::in_world(r.x, r.y, r.z))
    {
        if (s.kzOut)
        {
            s.kzOut = false;
            LOG(fmt("body.kzsafe act=return z=%.0f rejects=%d", r.z, s.kzN));
            s.kzN = 0;
        }
        return true;
    }
    s.kzN++;
    if (!s.kzOut)
    {
        s.kzOut = true;
        LOG(fmt("body.kzsafe act=out_of_world what=%s pos=%s,%s,%s killz=%s", what, num(r.x).c_str(), num(r.y).c_str(),
                num(r.z).c_str(), FS("killz").c_str()));
    }
    return false;
}
bool pawn_out(const Ref &o)
{
    if (FL("kzsafe", 0) != 1 || !x0::is_host() || !valid(o))
        return false;
    Vec3 q;
    if (!loc(o, q))
        return false;
    return !x0::in_world(q.x, q.y, q.z);
}

void far_hide(Far &F)
{
    if (valid(F.actor))
        hide_actor(F.actor, true);
    F.hidden = true;
}
void pup_smoother_reset(Pl &s, int v)
{
    Body &P = s.pup;
    P.pos = lg::PupPos{};
    P.pmW.reset();
    P.lastT.reset();
    P.yaw.reset();
    s.far.fp.has = false;
    s.rvel = lg::RVel{};
    s.sm = lg::SmStat{};
    s.nb = lg::NB{};
    S().ns.k.erase(pup_key(v));
}
bool lock_npc_flashlight(uint64_t pawnAddr)
{
    if (!pawnAddr)
        return false;
    __try
    {
        uint8_t *objData = *reinterpret_cast<uint8_t *const *>(pawnAddr + s2n::off::kObjData);
        if (!objData)
            return false;
        objData[s2n::off::kObjForceFlashOff] |= s2n::off::kObjForceFlashBit;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
bool read_fl_lights_on(uint64_t fcAddr, bool &outOn)
{
    if (!fcAddr)
        return false;
    __try
    {
        outOn = (*reinterpret_cast<const uint8_t *>(fcAddr + s2n::off::kFlLightsOn)) != 0;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
void aim_flash(const Body &P, int view)
{
    const x0::Snap &snap = x0::remote(view);
    Rot r{snap.has_pt ? snap.pt : 0.0, P.yawF.value_or(P.yaw.value_or(0.0)), 0.0};
    auto set_rot = [&](const Ref &c) {
        if (valid(c))
            Call(c, L"K2_SetWorldRotation").r(L"NewRotation", r).b(L"bSweep", false).b(L"bTeleport", true).run();
    };
    set_rot(P.flSpot);
    set_rot(P.flExtra);
    set_rot(P.flBeam);
}
void pup_flash_reset(Body &B)
{
    B.flComp.reset();
    B.flSpot.reset();
    B.flExtra.reset();
    B.flBeam.reset();
    B.flMesh.reset();
    B.flFor.reset();
    B.flOn = false;
    B.flLocked = false;
    B.flFallback = false;
    B.flHadComp = false;
    B.flEmRetryAt = 0;
    B.flRedressAt = 0;
    B.flBindAt = 0;
    B.flFirstAt = 0;
    B.flStateLogAt = 0;
    B.flRebindLogAt = 0;
    B.flEmLogAt = 0;
}
void pup_flash_clear(Body &B)
{
    if (valid(B.pawn) && (valid(B.flComp) || valid(pref(B.pawn, "FlashlightComponent"))))
    {
        if (B.flOn)
            S().hl.off++;
        x0::call0(B.pawn, L"ForceTurnOffFlashlight");
    }
    pup_flash_reset(B);
}
void kz_hold()
{
    Pl &s = V();
    Body &P = s.pup;
    if (has(P.pawn) && !P.hidden && valid(P.pawn))
    {
        P.hidden = true;
        hide_actor(P.pawn, true);
    }
    if (P.flOn || has(P.flComp) || has(P.flFor) || P.flLocked)
        pup_flash_clear(P);
    if (has(s.far.actor) && !s.far.hidden.value_or(false))
        far_hide(s.far);
}

void tg_note(const char *why, double hp)
{
    Body &T = V().tgt;
    T.cyc.push_back(Cyc{x0::now(), why, hp});
    if (T.cyc.size() > 10)
        T.cyc.pop_front();
    T.cycN++;
    if (T.cycN <= 20 || T.cycN % 50 == 0)
        LOG(fmt("body.tgtcyc why=%s hp=%.1f count=%d", lf_quote(why).c_str(), hp, T.cycN));
}
void tg_park(const char *why)
{
    Body &T = V().tgt;
    if (FL("tgtpark", 0) != 1)
        return;
    if (!T.parkOn)
    {
        T.parkOn = why;
        tg_note((std::string("parked:") + why).c_str(), -1);
    }
    if (T.ref)
        T.parkDrop++;
    T.ref.reset();
}
void tg_back()
{
    Body &T = V().tgt;
    if (T.parkOn)
    {
        T.parkOn.reset();
        tg_note("return", -1);
    }
}

bool human_class(const Ref &ai)
{
    return valid(ai) && x0::is_a(ai, L"AnimInstanceHuman");
}
bool human_anim(const Ref &pawn)
{
    Ref mesh = pref(pawn, "Mesh");
    if (!valid(mesh))
        return false;
    Call m(mesh, L"GetAnimationMode");
    if (!m.run() || m.ri() != 0)
        return false;
    Ref ai = ocall(mesh, L"GetAnimInstance");
    return human_class(ai);
}
Ref pm_ai(const Body &P)
{
    Ref mesh = pref(P.pawn, "Mesh");
    Ref ai = ocall(mesh, L"GetAnimInstance");
    return valid(ai) ? ai : Ref{};
}

bool body_remove(Body &B, const char *what);

void destroy_comp_item(const Ref &c)
{
    if (x0::is_a(c, L"NiagaraComponent"))
        x0::call0(c, L"Deactivate");
    Call(c, L"K2_DestroyComponent").o(L"Object", c).run();
}

void comp_no_coll(const Ref &c)
{
    if (!valid(c))
        return;
    if (x0::is_a(c, L"PrimitiveComponent"))
    {
        Call(c, L"SetCollisionEnabled").i(L"NewType", 0).run();
        Call(c, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
    }
    destroy_comp_item(c);
}

void pup_pda_clear(Body &B)
{
    B.pda = lg::LhRx{};
    if (B.acSt && lg::pd_is(*B.acSt))
    {
        B.acSt.reset();
        B.acTok.reset();
        B.acUntil = 0;
        B.acRel = nullptr;
    }
    if (has(B.pdaComp))
    {
        comp_no_coll(B.pdaComp);
        B.pdaComp.reset();
    }
}

void pup_inj_clear(Body &B)
{
    if (has(B.injComp))
    {
        comp_no_coll(B.injComp);
        B.injComp.reset();
    }
    B.injMon.reset();
}

void pup_rev_stop(Body &B, bool stopMontage = true)
{
    if (stopMontage && B.revAnim && valid(B.pawn) && valid(B.revMon))
    {
        Ref ai = pm_ai(B);
        if (valid(ai))
            Call(ai, L"Montage_Stop").f(L"InBlendOutTime", 0.2f).o(L"Montage", B.revMon).run();
    }
    B.revAnim = false;
    B.revUntil = 0.0;
    B.revMon.reset();
    pup_inj_clear(B);
}

void pup_mute_bark(Body &B, bool mute)
{
    if (!valid(B.pawn))
    {
        B.wdBarkMuted = false;
        return;
    }
    if (!mute && !B.wdBarkMuted)
        return;
    std::vector<Ref> spks = comps(B.pawn, L"/Script/Stalker2.AkVoiceoverSpeakerComponent");
    // VoiceoverSpeechComponent is a UObject, not a UActorComponent: K2_GetComponentsByClass AVs on it.
    for (const Ref &vc : x0::all_of(L"VoiceoverSpeechComponent", 1.5))
    {
        Ref spk = pref(vc, "AkVoiceoverSpeakerComponent");
        if (valid(spk) && ocall(spk, L"GetOwner").same(B.pawn))
            spks.push_back(spk);
    }
    for (const Ref &spk : spks)
    {
        if (!valid(spk))
            continue;
        if (mute)
            x0::call0(spk, L"Stop");
        Call(spk, L"SetOutputBusVolume").f(L"BusVolume", mute ? 0.0f : 1.0f).run();
    }
    B.wdBarkMuted = mute;
}

bool read_whc_hold_seh(const uint8_t *p, float &out)
{
    __try
    {
        float v = *reinterpret_cast<const float *>(p + 0x250);
        if (!(v >= 0.05f && v <= 30.0f))
            return false;
        out = v;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool write_whc_hold_seh(uint8_t *p, float val)
{
    __try
    {
        float cur = *reinterpret_cast<const float *>(p + 0x250);
        if (!(cur >= 0.05f && cur <= 30.0f))
            return false;
        *reinterpret_cast<float *>(p + 0x250) = val;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void whc_apply_hold(Body &P, const Ref &whc)
{
    if (!valid(whc))
        return;
    float base = 0.0f;
    bool got = x0::prop<float>(whc, "InteractionProgressFillTimeInSeconds", base);
    if (!got && x0::is_a(whc, L"HoldComponent") && whc.get())
        got = read_whc_hold_seh(reinterpret_cast<const uint8_t *>(whc.get()), base);
    if (P.wdBaseHoldSecs <= 0.0 && got && base >= 0.05f && base <= 30.0f)
        P.wdBaseHoldSecs = (double)base;
    const double ov = FL("revholdsecs", 0.0);
    const float want =
        ov > 0.0 ? std::clamp((float)ov, 0.2f, 15.0f) : (float)(P.wdBaseHoldSecs > 0.0 ? P.wdBaseHoldSecs : 1.0);
    if (!x0::prop_set<float>(whc, "InteractionProgressFillTimeInSeconds", want) && x0::is_a(whc, L"HoldComponent") &&
        whc.get())
        write_whc_hold_seh(reinterpret_cast<uint8_t *>(whc.get()), want);
}

void pup_wounded_iso(Body &P, bool on)
{
    if (!on)
    {
        P.wdPromptReady = false;
        if (valid(P.whc))
            Call(P.whc, L"SetInteractionActive").b(L"bActive", false).run();
        if (valid(P.pawn))
        {
            for (const char *cn : {"CapsuleComponent", "Mesh"})
            {
                Ref pc = pref(P.pawn, cn);
                if (valid(pc))
                {
                    Call(pc, L"SetCollisionEnabled").i(L"NewType", 0).run();
                    Call(pc, L"SetCollisionResponseToAllChannels").i(L"NewResponse", 0).run();
                }
            }
            no_collision(P.pawn);
        }
        P.whc.reset();
        return;
    }
    if (!valid(P.pawn))
        return;
    Ref whc = pref(P.pawn, "WoundedHoldComponent");
    if (!valid(whc))
        return;
    P.whc = whc;
    for (const Ref &ic : comps(P.pawn, L"/Script/Stalker2.InteractionComponent"))
    {
        if (valid(ic) && !ic.same(whc))
            Call(ic, L"SetInteractionActive").b(L"bActive", false).run();
    }
    for (const Ref &pc : comps(P.pawn, L"/Script/Engine.PrimitiveComponent"))
    {
        if (!valid(pc))
            continue;
        Call(pc, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
        Call(pc, L"SetCollisionResponseToAllChannels").i(L"NewResponse", 0).run();
    }
    for (const char *cn : {"CapsuleComponent", "Mesh"})
    {
        Ref pc = pref(P.pawn, cn);
        if (valid(pc))
        {
            Call(pc, L"SetCollisionEnabled").i(L"NewType", 1).run();
            Call(pc, L"SetCollisionResponseToChannel").i(L"Channel", 15).i(L"NewResponse", 2).run();
        }
    }
    set_collision(P.pawn, true);
    whc_apply_hold(P, whc);
    Call(whc, L"SetInteractionActive").b(L"bActive", true).run();
    P.wdPromptReady = true;
}

bool whc_transform_locked(const Body &P, double now)
{
    if (!(P.wd || P.wdHealed) || !valid(P.pawn))
        return false;
    if (now < P.wdHealUntil)
        return true;
    if (valid(P.whc))
    {
        Ref cur = pref(P.whc, "CurrentInteractingActor");
        if (valid(cur))
            return true;
    }
    return false;
}

void destroy_wcomps(Body &B)
{
    for (auto it = B.wcomps.rbegin(); it != B.wcomps.rend(); ++it)
        if (valid(*it) && (!valid(B.pawn) || ocall(*it, L"GetOwner").same(B.pawn)))
            destroy_comp_item(*it);
    for (auto it = B.oldW.rbegin(); it != B.oldW.rend(); ++it)
        if (valid(*it) && valid(B.pawn) && ocall(*it, L"GetOwner").same(B.pawn))
            destroy_comp_item(*it);
    B.wcomps.clear();
    B.oldW.clear();
    B.wHidList.clear();
    B.wHidSeen = 0;
    B.wHid = false;
}

// The third-person weapon, its attachments and a held detector hang off the puppet's mesh sockets, so
// a downed peer keeps a floating gun beside the body for the whole fall/wake cycle. Only the components
// this pass actually turned invisible are listed for restore, so props the builder already hid (ammo
// shells, unloaded attachments) keep their own state.
void pup_wpn_vis(Body &P, double now)
{
    lg::WdWpn st = lg::wd_wpn_step(P.wd, P.wdOut, now, P.wdHealUntil, P.wHid, FL("paeqt", 0.8));
    if (st.hide)
    {
        const bool enter = !P.wHid;
        if (!enter && P.wHidSeen == P.wcomps.size())
            return;
        if (P.hidden)
        {
            // The whole puppet is hidden (away, cutscene, overlap), so its props are not on screen
            // either: nothing to record yet, and the next visible frame rescans and hides them.
            P.wHid = true;
            P.wHidSeen = 0;
            return;
        }
        int n = 0;
        for (const Ref &c : P.wcomps)
        {
            if (!valid(c))
                continue;
            bool vis = true;
            if (!bcall(c, L"IsVisible", vis) || !vis)
                continue;
            if (Call(c, L"SetVisibility").b(L"bNewVisibility", false).b(L"bPropagateToChildren", true).run())
            {
                P.wHidList.push_back(c);
                n++;
            }
        }
        P.wHidSeen = P.wcomps.size();
        P.wHid = true;
        if (enter || n)
        {
            P.wHidN++;
            LOG(fmt("body.puppet_wpn_hide act=hide parts=%d down=%d wake=%d heal_s=%.1f n=%d", n, P.wd ? 1 : 0,
                    P.wdOut ? 1 : 0, std::max(0.0, P.wdHealUntil - now), P.wHidN));
        }
        return;
    }
    if (!P.wHid)
        return;
    for (const Ref &c : P.wHidList)
        if (valid(c))
            Call(c, L"SetVisibility").b(L"bNewVisibility", true).b(L"bPropagateToChildren", true).run();
    const int n = (int)P.wHidList.size();
    P.wHidList.clear();
    P.wHidSeen = 0;
    P.wHid = false;
    const std::string fam = P.wstr ? lg::pa_famc(C, *P.wstr) : std::string();
    std::optional<std::string> eq;
    if (st.equip)
        eq = lg::wd_wpn_equip(C, fam);
    if (eq)
    {
        P.eqSt = *eq;
        P.eqUntil = st.until;
    }
    LOG(fmt("body.puppet_wpn_show act=show parts=%d fam=%s equip=%s stand=%d", n, fam.empty() ? "nil" : fam.c_str(),
            eq ? eq->c_str() : "none", st.equip ? 1 : 0));
}

void tgt_pose_clear(Body &T, const char *why)
{
    const bool hadMirror = valid(T.tgtMon);
    if (hadMirror)
    {
        Ref ai = pm_ai(T);
        if (valid(ai))
            Call(ai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", T.tgtMon).run();
        T.tgtMon.reset();
        T.tgtMonAI = 0;
    }
    const bool hadLeader = T.tgtPoseFor.valid();
    if (hadLeader)
    {
        Ref tm = valid(T.pawn) ? pref(T.pawn, "Mesh") : T.tgtPoseMesh;
        if (valid(tm))
            Call(tm, L"SetLeaderPoseComponent")
                .o(L"NewLeaderBoneComponent", Ref{})
                .b(L"bForceUpdate", true)
                .b(L"bInFollowerShouldTickPose", true)
                .run();
    }
    T.tgtPoseFor.reset();
    T.tgtPoseMesh.reset();
    const bool had = hadMirror || hadLeader || T.tgtPoseOk;
    T.tgtPoseOk = false;
    if (had)
        LOG(std::string("body.target_pose on=0 why=") + why);
}

void drop_body(Body &B)
{
    pup_flash_reset(B);
    pup_pda_clear(B);
    pup_rev_stop(B, false);
    pup_wounded_iso(B, false);
    pup_mute_bark(B, false);
    B.pawn.reset();
    B.path.reset();
    B.setup = false;
    B.ref.reset();
    B.state.reset();
    B.pos = lg::PupPos{};
    if (FL("pupwfree", 1) == 1)
        B.oldW.insert(B.oldW.end(), B.wcomps.begin(), B.wcomps.end());
    B.rlAmmo = false;
    B.wcomps.clear();
    B.wstr.reset();
    B.pendFam.clear();
    B.wskel.clear();
    B.wrlPath.clear();
    B.wrlSlot.clear();
    B.wrlMon.reset();
    B.wrlUntil = 0;
    B.det.reset();
    B.art.reset();
    B.eqStr.reset();
    B.armorGen.clear();
    B.armorKey.clear();
    B.armorTryAt = 0;
    B.armorFails = 0;
    B.spawnAt.reset();
    B.hasBefore = false;
    B.before.clear();
    B.pendSeen.clear();
    B.asks = 0;
    B.rounds.reset();
    B.gaveUp = false;
    B.retryAt = 0;
    B.adoptOnly = false;
    B.findAt = 0;
    B.askedAt.reset();
    B.hasSx = false;
    B.force = false;
    B.uid.reset();
    B.hidden = false;
    B.closeHide = false;
    B.tgtNoColl = false;
    B.tgtCapFor.reset();
    B.tgtMeshFor.reset();
    B.tgtPoseFor.reset();
    B.tgtPoseMesh.reset();
    B.tgtHh0 = 0;
    B.tgtMeshZ = 0;
    B.tgtCrAt = 0;
    B.tgtCrDz = 0;
    B.tgtHitAt = 0;
    B.tgtPoseAt = 0;
    B.tgtHitParts = 0;
    B.tgtPoseN = 0;
    B.tgtPoseOk = false;
    B.tgtMon.reset();
    B.tgtMonAI = 0;
    B.tgtPosePosAt = 0;
    B.tgtBoneAt = 0;
    B.tgtHbFor.clear();
    B.wHid = false;
    B.wHidSeen = 0;
    B.wHidN = 0;
    B.wHidList.clear();
    B.tgtCrouch.reset();
    B.abpFor.reset();
    B.naFor.reset();
    B.uroFor.reset();
    B.uroMesh.reset();
    B.nullMeshAt.reset();
    B.pm = Pm{};
    B.wdFor.reset();
    B.wd = false;
    B.wdOut = false;
    B.wdGod = false;
    B.wdPromptReady = false;
    B.wdHealed = false;
    B.wdBaseHoldSecs = 0.0;
    B.wdHealUntil = 0.0;
    B.whc.reset();
    B.sleepAnim = false;
    B.sleepFail = false;
    B.sleepMon.reset();
    B.lnFor.reset();
    B.vzMesh.reset();
    B.kidMesh = 0;
    B.vzOn = false;
    B.vzCur = 0;
    B.yawF.reset();
    B.yawSent.reset();
    B.yawFor.reset();
    publish_keep_uids();
}

int quests_pending_seh(const uint8_t *p)
{
    __try
    {
        if (!*reinterpret_cast<void *const *>(p + 0x580))
            return 0;
        return *reinterpret_cast<const int32_t *>(p + 0x588) - *reinterpret_cast<const int32_t *>(p + 0x5b4);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -1;
    }
}
int quests_pending()
{
    x0::Ref m = x0::first_of(L"ScenarioManager");
    auto *p = reinterpret_cast<const uint8_t *>(m.get());
    if (!p)
        return -1;
    return quests_pending_seh(p);
}

bool body_gate()
{
    St &s = S();
    if (FL("bodysafe", 1) != 1)
        return true;
    Gate &G = s.wg;
    double now = x0::now();
    std::optional<std::string> key;
    Ref pw = local_pawn();
    if (valid(pw))
    {
        if (!pw.same(G.lastPw))
        {
            G.lastPw = pw;
            G.lastKey = lg::inum((int64_t)pw.address()) + "|" + x0::full_name(pw);
        }
        key = G.lastKey;
    }
    else
    {
        G.lastPw.reset();
        G.lastKey.clear();
    }
    auto drop = [&](const std::string &why, bool destroy = false) {
        bool had = false;
        for (Pl &p : s.pl)
        {
            Body &P = p.pup;
            Body &T = p.tgt;
            Far &F = p.far;
            had = had || has(P.pawn) || has(T.pawn) || P.spawnAt || T.spawnAt || has(F.actor);
            if (destroy)
            {
                body_remove(T, "target");
                body_remove(P, "puppet");
                if (valid(F.actor))
                    destroy_actor(F.actor);
            }
            drop_body(P);
            drop_body(T);
            P.lastSpawn.reset();
            T.lastSpawn.reset();
            F.actor.reset();
            F.main.reset();
            F.buildIdx = 0;
            F.main.reset();
            F.on = false;
            F.hidden.reset();
        }
        LOG(fmt("body.gate_drop why=%s destroy=%d had=%d", lf_quote(why).c_str(), destroy ? 1 : 0, had ? 1 : 0));
    };
    if (key != G.key)
    {
        if (G.key)
            drop(key ? "pawn_changed" : "pawn_gone");
        G.key = key;
        if (key)
            G.since = now;
        else
            G.since.reset();
        G.lp.reset();
        lg::hold_arm(G.hold, key.has_value() && FL("qhold", 1) == 1, now);
    }
    double tp = FL("tpdrop", 5000);
    if (key && tp > 0)
    {
        Vec3 q;
        if (loc(pw, q))
        {
            if (G.lp)
            {
                double dx = q.x - G.lp->first, dy = q.y - G.lp->second;
                if (dx * dx + dy * dy > tp * tp)
                {
                    drop(fmt("teleport_%.0fm", std::sqrt(dx * dx + dy * dy) / 100), true);
                    G.since = now;
                }
            }
            G.lp = std::make_pair(q.x, q.y);
        }
    }
    bool stable = key.has_value() && now - G.since.value_or(now) >= FL("bodywait", 5);
    if (G.hold.held)
    {
        std::string m = lg::hold_step(G.hold, FL("qhold", 1) == 1, stable, stable ? quests_pending() : 0, now,
                                      FL("qholdmax", 300), FL("qholdstall", 8));
        if (!m.empty())
            LOG(m);
    }
    bool open = stable && !G.hold.held;
    if (open && !G.open)
        LOG(fmt("body.gate_open wait_s=%d", (int)FL("bodywait", 5)));
    G.open = open;
    return open;
}

int pup_num(const Ref &o)
{
    std::string n = x0::obj_name(o);
    size_t k = n.size();
    while (k > 0 && n[k - 1] >= '0' && n[k - 1] <= '9')
        k--;
    if (k == n.size())
        return 0;
    return std::atoi(n.c_str() + k);
}
bool max_hp(const Ref &o, double &mh)
{
    float f = 0;
    if (!fcall(o, L"GetMaxHP", f))
        return false;
    mh = f;
    return true;
}
Ref pup_find(Body &P, const Vec3 &lp, double lo, double hi)
{
    Ref best;
    bool bNew = false;
    int bNum = 0;
    double r = FL("pupadoptr", 5000);
    for (const Ref &o : x0::all_of(L"Pawn"))
    {
        if (!valid(o) || o.same(P.pawn) || is_body(o))
            continue;
        std::string full = x0::full_name(o);
        if (full.find("BP_AI_Human_C") == std::string::npos)
            continue;
        double mh;
        if (!max_hp(o, mh) || mh < lo || mh > hi)
            continue;
        bool alive = false;
        if (!bcall(o, L"IsAlive", alive) || !alive)
            continue;
        if (P.bad.count(strip_full(full)))
            continue;
        if (!valid(pref(o, "Mesh")))
            continue;
        Vec3 q;
        if (!loc(o, q))
            continue;
        if ((q.x - lp.x) * (q.x - lp.x) + (q.y - lp.y) * (q.y - lp.y) > r * r)
            continue;
        bool isNew = !(P.hasBefore && P.before.count(full));
        int n = pup_num(o);
        if (!has(best) || (isNew && !bNew) || (isNew == bNew && n < bNum))
        {
            best = o;
            bNew = isNew;
            bNum = n;
        }
    }
    return best;
}

void pup_spawn(Body &P, const lg::RSnap &r, const Vec3 &lp, double now, const char *sid, double lo, double hi,
               const char *tag)
{
    bool isPup = std::string(tag) == "puppet";
    bool adopt = isPup && FL("pupadopt", 1) == 1;
    if (P.spawnAt)
    {
        if (now < *P.spawnAt)
            return;
        Ref best;
        bool bdSet = false;
        double bd = 0;
        if (adopt)
        {
            best = pup_find(P, lp, lo, hi);
            bdSet = true;
            bd = 0;
        }
        if (!bdSet)
        {
            for (const Ref &o : x0::all_of(L"Pawn"))
            {
                if (!valid(o) || is_body(o))
                    continue;
                std::string full = x0::full_name(o);
                if (P.before.count(full) || full.find("BP_AI_Human_C") == std::string::npos)
                    continue;
                double mh;
                if (!max_hp(o, mh) || mh < lo || mh > hi)
                    continue;
                Vec3 q;
                if (!loc(o, q))
                    continue;
                double d = (q.x - P.sx) * (q.x - P.sx) + (q.y - P.sy) * (q.y - P.sy);
                if (d < 800.0 * 800.0 && (!bdSet || d < bd))
                {
                    best = o;
                    bd = d;
                    bdSet = true;
                }
            }
        }
        if (!has(best) || !valid(best))
        {
            if (P.adoptOnly)
            {
                P.adoptOnly = false;
                P.spawnAt.reset();
                P.hasBefore = false;
                P.before.clear();
                return;
            }
            double win = adopt ? FL("pupwin", 60) : 20;
            if (now - P.askedAt.value_or(now) < win)
            {
                P.spawnAt = lg::next_spawn_poll(P.askedAt.value_or(now), now);
                return;
            }
            P.spawnAt.reset();
            P.hasBefore = false;
            P.before.clear();
            P.retryAt = now + 10;
            LOG(fmt("body.spawn_timeout kind=%s wait_s=%s asks=%lld", tag,
                    (adopt ? FS("pupwin") : std::string("20")).c_str(), (long long)P.asks));
            return;
        }
        bool adoptOnly = P.adoptOnly;
        std::optional<double> askedAt = P.askedAt;
        P.adoptOnly = false;
        P.spawnAt.reset();
        P.hasBefore = false;
        P.before.clear();
        P.asks = 0;
        P.gaveUp = false;
        P.rounds.reset();
        std::string full = x0::full_name(best);
        P.path = strip_full(full);
        P.pawn = best;
        P.state.reset();
        P.hidden = false;
        P.pos = lg::PupPos{};
        P.yaw.reset();
        P.wstr.reset();
        P.pendFam.clear();
        P.det.reset();
        P.art.reset();
        P.eqStr.reset();
        P.armorGen.clear();
        P.armorKey.clear();
        P.armorTryAt = 0;
        P.armorFails = 0;
        P.tgtCrouch.reset();
        int freed = 0;
        if (FL("pupwfree", 1) == 1)
            P.oldW.insert(P.oldW.end(), P.wcomps.begin(), P.wcomps.end());
        P.rlAmmo = false;
        for (auto it = P.oldW.rbegin(); it != P.oldW.rend(); ++it)
            if (valid(*it) && ocall(*it, L"GetOwner").same(best))
            {
                destroy_comp_item(*it);
                freed++;
            }
        if (freed)
            LOG(fmt("body.puppet_old_weapons freed=%d", freed));
        P.oldW.clear();
        P.wcomps.clear();
        P.wskel.clear();
        P.wrlSlot.clear();
        P.wrlMon.reset();
        P.wrlUntil = 0;
        pup_pda_clear(P);
        pup_rev_stop(P, false);
        pup_wounded_iso(P, false);
        pup_mute_bark(P, false);
        P.wdHealed = false;
        P.wdHealUntil = 0.0;
        P.wdBaseHoldSecs = 0.0;
        P.ref.reset();
        P.uid = guid_of(best);
        P.uroFor.reset();
        P.uroMesh.reset();
        P.nullMeshAt.reset();
        P.tgtCapFor.reset();
        P.tgtMeshFor.reset();
        P.tgtPoseFor.reset();
        P.tgtPoseMesh.reset();
        P.tgtHh0 = 0;
        P.tgtMeshZ = 0;
        P.tgtCrAt = 0;
        P.tgtCrDz = 0;
        P.tgtHitAt = 0;
        P.tgtPoseAt = 0;
        P.tgtHitParts = 0;
        P.tgtPoseN = 0;
        P.tgtPoseOk = false;
        P.tgtMon.reset();
        P.tgtMonAI = 0;
        P.tgtPosePosAt = 0;
        P.tgtBoneAt = 0;
        P.tgtHbFor.clear();
        P.wHid = false;
        P.wHidSeen = 0;
        P.wHidN = 0;
        P.wHidList.clear();
        P.sleepAnim = false;
        P.sleepFail = false;
        P.sleepMon.reset();
        publish_keep_uids();
        P.pendSeen.clear();
        if (!isPup)
            hide_actor(best, true);
        if (isPup)
        {
            set_loc(best, Vec3{r.x, r.y, r.z});
            bool okH = hide_actor(best, false);
            P.hidden = !okH;
            wake_audio(best);
            bool okC = no_collision(best);
            LOG(fmt("body.puppet_nocoll ok=%d", okC ? 1 : 0));
        }
        double mh = 0;
        std::string mhs = max_hp(best, mh) ? num(mh) : std::string("nil");
        std::string extra;
        if (adopt)
            extra = fmt(" src=%s dt_s=%.1f", adoptOnly ? "existing" : "spawn", now - askedAt.value_or(now));
        bool col = false;
        std::string cols = bcall(best, L"GetActorEnableCollision", col) ? (col ? "1" : "0") : "nil";
        LOG(fmt("body.adopted kind=%s actor=%s uid=%s maxhp=%s coll=%s%s", tag, leaf_dot(full).c_str(),
                ostr(P.uid).c_str(), mhs.c_str(), cols.c_str(), extra.c_str()));
        return;
    }
    int ses = x0::peer(g_cv).sessions;
    if (FL("pupretry", 1) == 1 && (!P.ses || *P.ses != ses))
    {
        if (P.ses && (P.asks > 0 || P.rounds || P.gaveUp))
            LOG(fmt("body.spawn_reset kind=%s why=new_session", tag));
        P.ses = ses;
        P.asks = 0;
        P.rounds.reset();
        P.gaveUp = false;
        P.retryAt = 0;
        P.lastSpawn.reset();
    }
    if (other_spawning())
        return;
    if (adopt && now >= P.findAt)
    {
        P.findAt = now + 1;
        if (has(pup_find(P, lp, lo, hi)))
        {
            P.hasBefore = true;
            P.before.clear();
            P.hasSx = true;
            P.sx = lp.x;
            P.sy = lp.y;
            P.hpLo = lo;
            P.hpHi = hi;
            P.askedAt = now;
            P.spawnAt = now;
            P.adoptOnly = true;
            return;
        }
    }
    if (now < P.retryAt)
        return;
    if (FL("pupretry", 1) == 1 && P.asks >= 4)
    {
        P.rounds = P.rounds.value_or(0) + 1;
        double w = FL("pupback", 60) * (*P.rounds > 1 ? 2 : 1);
        P.asks = 0;
        P.gaveUp = false;
        P.retryAt = now + w;
        LOG(fmt("body.spawn_backoff kind=%s asks=4 wait_s=%d round=%d", tag, (int)w, *P.rounds));
        return;
    }
    if (P.asks >= 4)
    {
        if (!P.gaveUp)
        {
            P.gaveUp = true;
            LOG(fmt("body.spawn_giveup kind=%s asks=4", tag));
        }
        return;
    }
    double md = FL("maxdist", 15000);
    if (!P.force && md > 0 && (r.x - lp.x) * (r.x - lp.x) + (r.y - lp.y) * (r.y - lp.y) > md * md)
        return;
    if (loot_pending())
        return;
    if (FL("bodysafe", 1) == 1 && now - P.lastSpawn.value_or(-1e9) < FL("spawngap", 10))
        return;
    double sx = r.x, sy = r.y, sz = r.z;
    if ((sx - lp.x) * (sx - lp.x) + (sy - lp.y) * (sy - lp.y) > 3000.0 * 3000.0)
    {
        sx = lp.x + 300;
        sy = lp.y;
        sz = lp.z;
    }
    P.hasBefore = true;
    P.before.clear();
    for (const Ref &o : x0::all_of(L"Pawn"))
        if (valid(o))
            P.before.insert(x0::full_name(o));
    P.hasSx = true;
    P.sx = sx;
    P.sy = sy;
    P.hpLo = lo;
    P.hpHi = hi;
    P.lastSpawn = now;
    P.adoptOnly = false;
    Ref rk = x0::first_of(L"CustomConsoleManagerRK");
    bool ok = valid(rk) && Call(rk, L"XSpawnObjBySID")
                               .s(L"PrototypeSID", W(sid))
                               .i(L"Rank", 1)
                               .b(L"bDestroyOnOffline", false)
                               .f(L"Px", (float)sx)
                               .f(L"Py", (float)sy)
                               .f(L"Pz", (float)(sz + 50))
                               .f(L"Pitch", 0.f)
                               .f(L"Yaw", 0.f)
                               .f(L"Roll", 0.f)
                               .run();
    LOG(fmt("body.spawn_req ok=%d kind=%s sid=%s", ok ? 1 : 0, tag, sid));
    P.askedAt = now;
    P.spawnAt = lg::next_spawn_poll(now, now);
    P.asks++;
    P.gaveUp = false;
}

std::wstring far_file()
{
    return x0::bridge_file(L"farlook.txt");
}
int far_mesh_prio(const LookE &e)
{
    if (e.main)
        return 0;
    std::string low = lg::det_lower(e.path);
    if (low.find("head") != std::string::npos || low.find("face") != std::string::npos ||
        low.find("hair") != std::string::npos)
        return 1;
    if (low.find("helmet") != std::string::npos || low.find("mask") != std::string::npos ||
        low.find("hood") != std::string::npos)
        return 2;
    return 3;
}
void far_trim_list(std::vector<LookE> &list)
{
    std::stable_sort(list.begin(), list.end(),
                     [](const LookE &x, const LookE &y) { return far_mesh_prio(x) < far_mesh_prio(y); });
    if (list.size() > 3)
        list.resize(3);
}
bool far_capture(const Ref &pawn)
{
    St &s = S();
    std::vector<LookE> list;
    for (const Ref &c : comps(pawn, L"/Script/Engine.SkeletalMeshComponent"))
    {
        if (!valid(c))
            continue;
        Ref a = ocall(c, L"GetSkeletalMeshAsset");
        if (!valid(a))
            continue;
        LookE e;
        for (int i = 0; i <= 15; i++)
        {
            Call g(c, L"GetMaterial");
            g.i(L"ElementIndex", i);
            if (!g.run())
                break;
            Ref m = g.ro();
            if (!valid(m))
                break;
            e.mats.push_back(sfull(m));
        }
        e.path = sfull(a);
        e.main = x0::obj_name(c) == "CharacterMesh0";
        list.push_back(e);
    }
    if (list.empty())
        return false;
    far_trim_list(list);
    std::string text;
    for (size_t i = 0; i < list.size(); i++)
    {
        if (i)
            text += "\n";
        text += list[i].path + "|";
        for (size_t j = 0; j < list[i].mats.size(); j++)
            text += (j ? "," : "") + list[i].mats[j];
    }
    x0::write_text(far_file(), text, false);
    LOG(fmt("body.farbody_capture meshes=%d", (int)list.size()));
    s.farLook = list;
    s.hasFarLook = true;
    return true;
}
bool far_load()
{
    St &s = S();
    std::string t;
    if (!x0::read_text(far_file(), t))
        return false;
    std::vector<LookE> list;
    for (std::string ln : x0::split(t, '\n', true))
    {
        if (!ln.empty() && ln.back() == '\r')
            ln.pop_back();
        if (ln.empty() || ln[0] == '|')
            continue;
        size_t k = ln.find('|');
        LookE e;
        e.path = ln.substr(0, k);
        if (k != std::string::npos)
            e.mats = lg::split_nonempty(ln.substr(k + 1), ',');
        list.push_back(e);
    }
    if (list.empty())
        return false;
    far_trim_list(list);
    s.farLook = list;
    s.hasFarLook = true;
    return true;
}
bool far_build_step(Far &F)
{
    St &s = S();
    size_t cap = std::min<size_t>(s.farLook.size(), 3);
    if (!valid(F.actor) || F.buildIdx >= cap)
        return false;
    LookE &e = s.farLook[F.buildIdx++];
    if (!valid(e.sk))
        e.sk = asset(e.path);
    if (valid(e.sk))
    {
        Ref c = add_comp(F.actor, L"/Script/Engine.SkeletalMeshComponent", false);
        if (valid(c))
        {
            Call(c, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", e.sk).b(L"bReinitPose", true).run();
            if (e.matRefs.size() != e.mats.size())
                e.matRefs.resize(e.mats.size());
            for (size_t mi = 0; mi < e.mats.size(); mi++)
            {
                if (!valid(e.matRefs[mi]))
                    e.matRefs[mi] = asset(e.mats[mi]);
                if (valid(e.matRefs[mi]))
                    Call(c, L"SetMaterial").i(L"ElementIndex", (int64_t)mi).o(L"Material", e.matRefs[mi]).run();
            }
            Call(c, L"SetCollisionEnabled").i(L"NewType", 0).run();
            x0::prop_set<uint8_t>(c, "VisibilityBasedAnimTickOption", (uint8_t)0);
            if (!has(F.main))
                F.main = c;
            else
                Call(c, L"SetLeaderPoseComponent")
                    .o(L"NewLeaderBoneComponent", F.main)
                    .b(L"bForceUpdate", true)
                    .b(L"bInFollowerShouldTickPose", true)
                    .run();
        }
    }
    if (F.buildIdx >= cap)
    {
        if (!has(F.main))
        {
            destroy_actor(F.actor);
            F.actor.reset();
            F.buildIdx = 0;
            return false;
        }
        LOG(fmt("body.farbody_create meshes=%d", (int)cap));
    }
    return true;
}
bool far_build(Far &F, const Vec3 &pos)
{
    St &s = S();
    if (s.farLook.empty())
        return false;
    uint64_t p = s2x_spawn_actor(L"/Script/Engine.Actor", pos.x, pos.y, pos.z, 0, 0, 0);
    Ref a = p ? Ref::addr(p) : Ref{};
    if (!valid(a))
        return false;
    F.actor = a;
    F.main.reset();
    F.state.reset();
    F.fp.has = false;
    F.buildIdx = 0;
    far_build_step(F);
    return valid(F.actor);
}
void far_tick(Far &F, const lg::RSnap &r, const Vec3 &lp, double now, bool jgHold = false)
{
    St &g = S();
    Pl &s = V();
    Body &P = s.pup;
    if (body_ok(P))
    {
        if (!g.hasFarLook)
            far_capture(P.pawn);
        pup_flash_clear(P);
        pup_pda_clear(P);
        pup_rev_stop(P);
        pup_wounded_iso(P, false);
        pup_mute_bark(P, false);
        if (!P.hidden)
        {
            P.hidden = true;
            hide_actor(P.pawn, true);
        }
        tgt_pose_clear(s.tgt, "far_destroy_pup");
        destroy_wcomps(P);
        bool dok = false;
        if (P.uid && *P.uid > 0)
            dok = destroy_model(*P.uid);
        if (!dok)
            dok = destroy_actor(P.pawn);
        if (P.path)
            P.bad.insert(*P.path);
        LOG(fmt("body.farbody_destroy_pup ok=%d target_kept=%d", dok ? 1 : 0, x0::is_host() ? 1 : 0));
    }
    else
    {
        pup_pda_clear(P);
        pup_rev_stop(P, false);
        pup_wounded_iso(P, false);
        destroy_wcomps(P);
    }
    drop_body(P);
    P.oldW.clear();
    if (!x0::is_host() && has(s.tgt.pawn))
    {
        body_remove(s.tgt, "target");
        drop_body(s.tgt);
    }
    if (!g.hasFarLook)
    {
        if (far_load())
            LOG("body.farbody_load ok=1 file=farlook.txt");
    }
    if (!g.hasFarLook)
        return;
    double age = now - r.recv;
    auto life = remote_life();
    bool away = age > 5 || FL("avatar", 1) != 1 || (life && *life == "d") || any_cine() || jgHold;
    if (!valid(F.actor))
    {
        F.actor.reset();
        F.main.reset();
        F.buildIdx = 0;
        if (away || now < F.retryAt)
            return;
        F.retryAt = now + 5;
        if (!far_build(F, Vec3{r.x, r.y, r.z - 90}))
            return;
    }
    else if (!away && F.buildIdx < std::min<size_t>(g.farLook.size(), 3))
    {
        if (!far_build_step(F) && !valid(F.actor))
            return;
    }
    if (away != F.hidden.value_or(false))
    {
        F.hidden = away;
        hide_actor(F.actor, away);
    }
    if (away)
        return;
    auto v = lg::r_vel(C, s.rvel, r, now);
    lg::FarOut o = lg::far_step(C, F.fp, now, r.recv, r.x, r.y, r.z, r.yaw, v.first, v.second);
    if (!set_loc(F.actor, Vec3{o.x, o.y, o.z}))
        return;
    set_yaw(F.actor, o.yaw - 90);
    std::string st = lg::speed_state(o.speed);
    if (!F.state || *F.state != st)
    {
        Ref q = seq_asset(st, lg::pup_anim(st));
        if (valid(q) && valid(F.main) &&
            Call(F.main, L"PlayAnimation").o(L"NewAnimToPlay", q).b(L"bLooping", true).run())
            F.state = st;
    }
}

Ns &ns_st()
{
    Ns &N = S().ns;
    if (!N.made)
    {
        N.made = true;
        N.s = lg::ns_s0(x0::now());
    }
    return N;
}
void ns_stop(GM &g)
{
    if (valid(g.pmc))
        x0::prop_set<Vec3>(g.pmc, "Velocity", Vec3{0, 0, 0});
    g.k.stopped = true;
}
GM *ns_mover(Ns &N, const Ref &a, const std::string &key, bool &made_new)
{
    made_new = false;
    uint64_t addr = valid(a) ? a.address() : 0;
    auto it = N.k.find(key);
    if (it != N.k.end() && it->second.addr == addr && valid(it->second.pmc))
    {
        it->second.a = a;
        return &it->second;
    }
    Ref cls = x0::find_path(L"/Script/Engine.ProjectileMovementComponent");
    if (!valid(cls))
    {
        N.s.fail++;
        return nullptr;
    }
    Ref pmc;
    bool made = false;
    {
        Call g(a, L"GetComponentByClass");
        g.o(L"ComponentClass", cls);
        if (g.run())
            pmc = g.ro();
    }
    if (!valid(pmc))
    {
        pmc = add_comp(a, L"/Script/Engine.ProjectileMovementComponent", false);
        made = true;
    }
    if (!valid(pmc))
    {
        N.s.fail++;
        return nullptr;
    }
    std::vector<std::string> bad;
    if (!x0::prop_set<float>(pmc, "ProjectileGravityScale", 0.f))
        bad.push_back("ProjectileGravityScale");
    if (!x0::prop_set<bool>(pmc, "bSweepCollision", false))
        bad.push_back("bSweepCollision");
    if (!x0::prop_set<bool>(pmc, "bShouldBounce", false))
        bad.push_back("bShouldBounce");
    if (!x0::prop_set<bool>(pmc, "bRotationFollowsVelocity", false))
        bad.push_back("bRotationFollowsVelocity");
    if (!x0::prop_set<bool>(pmc, "bInitialVelocityInLocalSpace", false))
        bad.push_back("bInitialVelocityInLocalSpace");
    if (!x0::prop_set<float>(pmc, "MaxSpeed", 0.f))
        bad.push_back("MaxSpeed");
    if (!x0::prop_set<bool>(pmc, "bSimulationEnabled", true))
        bad.push_back("bSimulationEnabled");
    x0::prop_set<Vec3>(pmc, "Velocity", Vec3{0, 0, 0});
    bool act = true;
    if (bcall(pmc, L"IsActive", act) && !act)
        Call(pmc, L"Activate").b(L"bReset", true).run();
    Ref u;
    bool upd = false;
    if (!(x0::prop<Ref>(pmc, "UpdatedComponent", u) && valid(u)))
    {
        Ref root = ocall(a, L"K2_GetRootComponent");
        Call(pmc, L"SetUpdatedComponent").o(L"NewUpdatedComponent", root).run();
        u = Ref{};
        x0::prop<Ref>(pmc, "UpdatedComponent", u);
    }
    upd = valid(u);
    GM g;
    g.addr = addr;
    g.a = a;
    g.pmc = pmc;
    g.k.st = x0::now();
    N.k[key] = g;
    if (made)
        N.s.mk++;
    N.logMk++;
    if (N.logMk <= 10 || N.logMk % 100 == 0)
    {
        std::string cn = valid(a) ? x0::obj_name(a) : std::string("?");
        std::string b;
        if (!bad.empty())
        {
            b = " fails=";
            for (size_t i = 0; i < bad.size(); i++)
                b += (i ? "," : "") + bad[i];
        }
        LOG(fmt("body.nsmooth_mover act=%s key=%s actor=%s updated=%d yaw_hz=10%s", made ? "create" : "reuse",
                key.c_str(), cn.c_str(), upd ? 1 : 0, b.c_str()));
    }
    made_new = true;
    return &N.k[key];
}
bool ns_drive(Ns &N, GM &g, const Ref &a, double now)
{
    if (!g.k.has)
        return false;
    Vec3 A;
    if (!loc(a, A))
        return false;
    std::optional<double> cur;
    if (g.k.yaw)
    {
        Rot R;
        if (rot(a, R))
            cur = R.yaw;
    }
    lg::DriveOut o = lg::ns_drive(C, V().nb, N.s, g.k, A.x, A.y, A.z, cur, now);
    if (!o.ok)
        return false;
    if (o.snap)
        set_loc(a, Vec3{o.sx, o.sy, o.sz});
    if (!x0::prop_set<Vec3>(g.pmc, "Velocity", Vec3{o.vx, o.vy, o.vz}))
        return false;
    if (o.rot)
        set_yaw(a, o.yaw);
    return true;
}

double pf_z(Body &P, const lg::RSnap &r)
{
    std::optional<double> own;
    Ref cap = pref(P.pawn, "CapsuleComponent");
    float h = 0;
    static x0::FastCall fcHalfH;
    if (valid(cap) && fcHalfH.call_f(cap, L"GetScaledCapsuleHalfHeight", h))
        own = h;
    return lg::pf_z(C, r.z, rpart("FH"), own, P.pfH, V().pf);
}
std::optional<double> pa_yaw(Body &P, const lg::RSnap &r, double speed, double now)
{
    double mv = FL("pupmove", 0);
    if (FL("pupanim", 0) != 1 || FL("pupanimbp", 0) != 1 || (mv != 2 && mv != 3))
    {
        P.yh = lg::YawHold{};
        return std::nullopt;
    }
    if (P.paFace == "look" && r.yaw)
        return lg::yaw_hold(C, P.yh, speed < 30 && lg::pa_still(P.paSt), r.yaw, P.yaw, now);
    P.yh = lg::YawHold{};
    return std::nullopt;
}

bool ns_pup(Body &P, const lg::RSnap *rp, double now)
{
    Pl &s = V();
    P.nsYaw = false;
    if (FL("nsmooth", 0) != 1)
        return false;
    if (!(rp && valid(P.pawn)))
        return false;
    const lg::RSnap &r = *rp;
    Ns &N = ns_st();
    bool made = false;
    GM *g = ns_mover(N, P.pawn, pup_key(g_cv), made);
    if (!g)
        return false;
    auto v = lg::r_vel(C, s.rvel, r, now);
    if (made || !g->k.rt || *g->k.rt != r.recv)
    {
        g->k.rt = r.recv;
        N.s.smp++;
        lg::ns_sample(C, g->k, r.x + FL("avoffx", 0), r.y, pf_z(P, r), std::nullopt, r.t, r.recv, v.first, v.second,
                      0.0, false);
    }
    g->k.yaw.reset();
    g->k.av = true;
    P.hbAt = now;
    bool ok;
    if (FL("avframe", 0) == 1 && g->k.at && now - *g->k.at <= 0.1 && !g->k.stopped)
        ok = true;
    else
        ok = ns_drive(N, *g, P.pawn, now);
    if (ok)
        N.s.pup++;
    P.nsYaw = false;
    return ok;
}

void cm_off(Body &P, double now)
{
    St &g = S();
    Pl &s = V();
    bool want = FL("pupcmoff", 0) == 1 && !pm_vel();
    if (!valid(P.pawn))
        return;
    uint64_t addr = P.pawn.address();
    if (s.hasCmo && s.cmo.addr != addr)
        s.hasCmo = false;
    if (!want)
    {
        if (s.hasCmo)
        {
            Ref cm = pref(P.pawn, "CharacterMovement");
            bool ok = valid(cm) && Call(cm, L"SetComponentTickEnabled").b(L"bEnabled", true).run();
            LOG(fmt("body.pupcmoff ok=%d act=restore", ok ? 1 : 0));
            s.hasCmo = false;
        }
        return;
    }
    Ref cm = pref(P.pawn, "CharacterMovement");
    if (!valid(cm))
        return;
    bool on = true;
    bcall(cm, L"IsComponentTickEnabled", on);
    if (s.hasCmo)
    {
        s.cmo.a = P.pawn;
        s.cmo.at = now;
    }
    if (s.hasCmo && !on)
        return;
    x0::call0(cm, L"StopMovementImmediately");
    bool ok = Call(cm, L"SetComponentTickEnabled").b(L"bEnabled", false).run();
    if (!s.hasCmo)
    {
        s.hasCmo = true;
        s.cmo = Cmo{addr, P.pawn, now, 0};
        std::string cn = x0::class_name(cm);
        g.cmoN++;
        LOG(fmt("body.pupcmoff ok=%d act=disable count=%d cls=%s was_on=%d", ok ? 1 : 0, g.cmoN, cn.c_str(),
                on ? 1 : 0));
    }
    else
    {
        s.cmo.back++;
        g.cmoBack++;
        if (s.cmo.back <= 5 || s.cmo.back % 50 == 0)
            LOG(fmt("body.pupcmoff ok=%d act=redisable count=%d total=%d", ok ? 1 : 0, s.cmo.back, g.cmoBack));
    }
}

void pup_uro(Body &P)
{
    bool want = FL("avuro", 1) == 1;
    Ref m = pref(P.pawn, "Mesh");
    if (!valid(m))
        return;
    if (want)
    {
        if (P.uroFor.same(P.pawn) && P.uroMesh.same(m))
            return;
        P.uroBool = true;
        P.uroVis = 1;
        x0::prop(m, "bEnableUpdateRateOptimizations", P.uroBool);
        x0::prop(m, "VisibilityBasedAnimTickOption", P.uroVis);
        P.uroFor = P.pawn;
        P.uroMesh = m;
        bool a = x0::prop_set<bool>(m, "bEnableUpdateRateOptimizations", false);
        bool b = x0::prop_set<uint8_t>(m, "VisibilityBasedAnimTickOption", (uint8_t)0);
        LOG(fmt("body.puppet_uro act=disable uro_from=%d uro_ok=%d vis_from=%d vis_ok=%d", (int)P.uroBool, (int)a,
                (int)P.uroVis, (int)b));
    }
    else
    {
        if (!P.uroFor.same(P.pawn))
            return;
        if (P.uroMesh.same(m))
        {
            x0::prop_set<bool>(m, "bEnableUpdateRateOptimizations", P.uroBool);
            x0::prop_set<uint8_t>(m, "VisibilityBasedAnimTickOption", P.uroVis);
        }
        P.uroFor.reset();
        P.uroMesh.reset();
        LOG(fmt("body.puppet_uro act=restore uro=%d vis=%d", (int)P.uroBool, (int)P.uroVis));
    }
}

void pup_anim(Body &P)
{
    if (FL("pupanimbp", 0) != 1)
        return;
    if (!P.abpFor.same(P.pawn) && !P.state && FL("pupnoreinit", 0) == 1 && human_anim(P.pawn))
    {
        P.abpFor = P.pawn;
        LOG("body.puppet_animbp act=keep why=already_active");
    }
    if (!P.abpFor.same(P.pawn) || P.state)
    {
        LOG(fmt("body.puppet_animbp act=keep human=%d prev=%s", human_anim(P.pawn) ? 1 : 0,
                P.state ? P.state->c_str() : "nil"));
        P.abpFor = P.pawn;
        P.state.reset();
    }
    if (FL("pupabpstill", 0) == 1 && !pm_vel())
    {
        Ref cm = pref(P.pawn, "CharacterMovement");
        uint8_t mm = 0;
        if (valid(cm) && x0::prop<uint8_t>(cm, "MovementMode", mm) && mm != 0)
            x0::call0(cm, L"DisableMovement");
    }
}

void pm_clip_stop(Pm &Q, const Ref &ai)
{
    if (valid(ai))
    {
        if (valid(Q.mon) && x0::is_a(Q.mon, L"AnimMontage"))
            Call(ai, L"Montage_Stop").f(L"InBlendOutTime", (float)FL("pablendout", 0.25)).o(L"Montage", Q.mon).run();
        std::wstring slot = W(x0::fs("pupmvslot", "DefaultSlot"));
        Call(ai, L"StopSlotAnimation")
            .f(L"InBlendOutTime", (float)FL("pablendout", 0.25))
            .n(L"SlotNodeName", slot.c_str())
            .run();
    }
    Q.clip.reset();
    Q.mon.reset();
    Q.clipAI = 0;
}
void pm_off(Body &P)
{
    Pm Q = P.pm;
    P.pm = Pm{};
    if (!(Q.on && Q.pawn.same(P.pawn) && valid(P.pawn)))
        return;
    Ref ai = pm_ai(P);
    std::vector<std::string> r;
    if (Q.clip)
    {
        pm_clip_stop(Q, ai);
        r.push_back("clip_stopped=1");
    }
    if (Q.rm > 0 && valid(ai) && Q.rm0)
    {
        bool ok = x0::prop_set<uint8_t>(ai, "RootMotionMode", (uint8_t)*Q.rm0);
        r.push_back(fmt("rm_mode=%lld rm_ok=%d", (long long)*Q.rm0, ok ? 1 : 0));
    }
    std::string j;
    for (size_t i = 0; i < r.size(); i++)
        j += (i ? " " : "") + r[i];
    LOG(j.empty() ? std::string("body.pupmove act=off") : "body.pupmove act=off " + j);
}

Ref pa_asset(const std::string &rel);
Ref seq_asset(std::string_view full)
{
    auto it = g_seqs.find(full);
    if (it != g_seqs.end() && valid(it->second))
        return it->second;
    if (g_paMiss.count(full))
        return Ref{};
    Ref q = asset(full);
    if (valid(q))
    {
        if (it != g_seqs.end())
            it->second = q;
        else
            g_seqs.emplace(std::string(full), q);
    }
    else
    {
        g_paMiss.emplace(full);
        LOG("body.anim_clip ok=0 path=" + lf_quote(full));
    }
    return q;
}
bool wrl_play(Body &P, double at)
{
    if (P.wcomps.empty() || !valid(P.wcomps[0]) || !x0::is_a(P.wcomps[0], L"SkeletalMeshComponent"))
        return false;
    Ref wq = seq_asset(P.wrlPath);
    if (!valid(wq))
        return false;
    if (FL("pwrlgun", 1) != 1)
        return true;
    Call pc(P.wcomps[0], L"PlayAnimation");
    pc.o(L"NewAnimToPlay", wq).b(L"bLooping", false);
    bool ok = pc.run();
    if (ok)
        Call(P.wcomps[0], L"SetPlayRate").f(L"Rate", 1.0f).run();
    if (ok && at > 0.05)
        Call(P.wcomps[0], L"SetPosition").f(L"InPos", (float)at).b(L"bFireNotifies", false).run();
    return ok;
}
bool wsh_gun_play(Body &P, const char *path, double rate)
{
    if (P.wcomps.empty() || !valid(P.wcomps[0]) || !x0::is_a(P.wcomps[0], L"SkeletalMeshComponent"))
        return false;
    Ref wq = seq_asset(path);
    if (!valid(wq))
        return false;
    Call pc(P.wcomps[0], L"PlayAnimation");
    pc.o(L"NewAnimToPlay", wq).b(L"bLooping", false);
    bool ok = pc.run();
    if (ok)
        Call(P.wcomps[0], L"SetPlayRate").f(L"Rate", (float)rate).run();
    return ok;
}
void wrl_start(Body &P, const lg::WrlEnt &e, const std::string &tok, const std::string &fam)
{
    double now = x0::now();
    P.wrlPath = e.wpn;
    P.wrlSlot.clear();
    P.wrlMon.reset();
    P.wrlT0 = now;
    P.wrlUntil = now + e.len / (e.rate > 0 ? e.rate : 1.0);
    bool ok = wrl_play(P, 0);
    if (!ok)
        P.wrlUntil = 0;
    P.wrlAdd = lg::wrl_chr(C, &e) != nullptr || lg::wrl_ms(C, &e, fam) != nullptr;
    P.rdN = 0;
    LOG(fmt("body.anim_reload ok=%d tok=%s skel=%s clip=%s len_s=%.2f", ok ? 1 : 0, tok.c_str(), e.skel,
            lg::leaf_of(e.wpn, '.').c_str(), e.len));
}

Ref pa_asset(const std::string &rel)
{
    std::string full = lg::pa_path(rel);
    auto it = g_seqs.find(full);
    if (it != g_seqs.end() && valid(it->second))
        return it->second;
    if (g_paMiss.count(full))
        return Ref{};
    Ref q = asset(full);
    if (valid(q))
        g_seqs[full] = q;
    else
    {
        g_paMiss.insert(full);
        LOG("body.anim_clip ok=0 path=" + lf_quote(full));
    }
    return q;
}
std::string ostrs(const std::optional<std::string> &s)
{
    return s ? *s : std::string("nil");
}

void pa_overlay(Pm &Q, const Ref &ai, const std::vector<lg::PaOv> &want)
{
    std::set<std::string> keep;
    for (const auto &w : want)
    {
        keep.insert(w.slot);
        Pm::Ov &o = Q.ov[w.slot];
        std::string key = w.rel + "|" + w.prof + "|" + w.keyExtra;
        if (o.bad >= 5 || (o.key == key && o.ai == ai.address() && valid(o.mon)))
            continue;
        Ref q = pa_asset(w.rel);
        Ref bp = asset("/Game/_STALKER2/SkeletalMeshes/SK_stalker_Skeleton.SK_stalker_Skeleton:" + w.prof);
        if (!valid(q) || !valid(bp))
        {
            o.bad = 5;
            LOG(fmt("body.anim_layer ok=0 why=missing_asset slot=%s prof=%s clip=%d bp=%d", w.slot.c_str(),
                    w.prof.c_str(), valid(q) ? 1 : 0, valid(bp) ? 1 : 0));
            continue;
        }
        uint8_t in[0x20] = {}, out[0x20] = {};
        uint64_t bpa = bp.address();
        float bt = (float)FL("padetovbt", 0.25);
        std::memcpy(in, &bpa, 8);
        std::memcpy(in + 0x10, &bt, 4);
        std::memcpy(out, &bpa, 8);
        std::memcpy(out + 0x10, &bt, 4);
        std::wstring ws = W(w.slot);
        Call c(ai, L"PlaySlotAnimationAsDynamicMontage_WithBlendSettings");
        c.o(L"Asset", q)
            .n(L"SlotNodeName", ws.c_str())
            .raw(L"BlendInSettings", in, 0x20)
            .raw(L"BlendOutSettings", out, 0x20)
            .f(L"InPlayRate", 1.0f)
            .i(L"LoopCount", w.loop)
            .f(L"BlendOutTriggerTime", -1.0f)
            .f(L"InTimeToStartMontageAt", 0.0f);
        bool ok = c.run();
        Ref mon = ok ? c.ro() : Ref{};
        if (!(ok && valid(mon)))
            o.bad++;
        o.key = key;
        o.mon = mon;
        o.ai = ai.address();
        LOG(fmt("body.anim_layer ok=%d act=start slot=%s clip=%s prof=%s mon=%d", ok ? 1 : 0, w.slot.c_str(),
                lg::leaf_of(w.rel, '/').c_str(), w.prof.c_str(), valid(mon) ? 1 : 0));
    }
    for (auto it = Q.ov.begin(); it != Q.ov.end();)
    {
        if (keep.count(it->first))
        {
            ++it;
            continue;
        }
        if (valid(ai) && !it->second.key.empty())
        {
            std::wstring ws = W(it->first);
            Call(ai, L"StopSlotAnimation")
                .f(L"InBlendOutTime", (float)FL("padetovbt", 0.25))
                .n(L"SlotNodeName", ws.c_str())
                .run();
            LOG("body.anim_layer act=stop slot=" + it->first);
        }
        it = Q.ov.erase(it);
    }
}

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
RoHook &roh(int v = g_cv)
{
    static std::array<RoHook, x0::kMaxClients> h;
    return h[std::clamp(v, 0, x0::kMaxClients - 1)];
}
constexpr uintptr_t kFinBone = 0x96a08;
const uint8_t kFinBoneSig[] = {0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0xe8};
uint64_t g_finTramp = 0;
x0::hot::Detour *g_finDet = nullptr;
bool g_finTried = false;
void ro_post(uint8_t *m);
void ln_post(uint8_t *m);
void ab_post(uint8_t *m);
bool fin_install();
bool fin_sig_ok(const uint8_t *p)
{
    __try
    {
        return std::memcmp(p, kFinBoneSig, sizeof kFinBoneSig) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
std::atomic<uint64_t> g_abSrc{0}, g_abSrcCalls{0};
std::atomic<bool> g_finShuttingDown{false};
void fin_detour(uint8_t *m)
{
    if (g_finShuttingDown.load(std::memory_order_acquire))
    {
        reinterpret_cast<void (*)(uint8_t *)>(g_finTramp)(m);
        return;
    }
    if ((uint64_t)m == g_abSrc.load(std::memory_order_relaxed))
        g_abSrcCalls.fetch_add(1, std::memory_order_relaxed);
    bool flip = (m[0x771] & 2) != 0;
    reinterpret_cast<void (*)(uint8_t *)>(g_finTramp)(m);
    if (!flip || g_finShuttingDown.load(std::memory_order_acquire))
        return;
    ro_post(m);
    ln_post(m);
    ab_post(m);
}
bool fin_install()
{
    if (g_finDet)
        return true;
    if (g_finTried)
        return false;
    g_finTried = true;
    uint8_t *b = reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
    if (!fin_sig_ok(b + kFinBone))
    {
        LOG("body.fin_hook ok=0 why=sig_mismatch rva=0x96a08");
        return false;
    }
    g_finDet = new x0::hot::Detour((uint64_t)(b + kFinBone), (uint64_t)&fin_detour, &g_finTramp);
    if (!g_finDet->hook())
    {
        delete g_finDet;
        g_finDet = nullptr;
        g_finTramp = 0;
        LOG("body.fin_hook ok=0 why=detour_failed rva=0x96a08");
        return false;
    }
    LOG("body.fin_hook ok=1 rva=0x96a08");
    return true;
}
struct RoSkel
{
    uint64_t mesh = 0;
    Ref m;
    ro::Skel k;
    bool bad = false;
};
std::unordered_map<uint64_t, RoSkel> g_roSk;
uint64_t g_roSkEpoch = 0;
std::map<std::string, std::map<int, ro::Loc>> g_roCap;
int g_roCapGen = 0;

ro::Tf *ro_buf(uint8_t *m, int n)
{
    int ri = *reinterpret_cast<int32_t *>(m + 0x5e0);
    if (ri < 0 || ri > 1)
        return nullptr;
    RoArr *a = reinterpret_cast<RoArr *>(m + 0x598 + ri * 0x10);
    if (!a->p || a->n != n)
        return nullptr;
    return a->p;
}
bool ro_cap_do(uint8_t *m, RoHook &h)
{
    ro::Tf *b = ro_buf(m, h.n);
    if (!b)
        return false;
    h.cap = ro::capture(b, h.n, h.capPick);
    return true;
}
bool ro_cap_seh(uint8_t *m, RoHook &h)
{
    __try
    {
        return ro_cap_do(m, h);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
bool ro_apply_seh(uint8_t *m, RoHook &h)
{
    __try
    {
        ro::Tf *b = ro_buf(m, h.n);
        if (!b)
            return false;
        ro::apply(b, h.n, h.par, h.tg);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
static std::atomic<uint64_t> g_roLkMiss{0}, g_lnLkMiss{0}, g_abLkMiss{0};

void ro_post(uint8_t *m)
{
    const uint64_t ma = (uint64_t)m;
    for (int i = 0; i < x0::kMaxClients; ++i)
    {
        RoHook &h = roh(i);
        if (h.mesh.load(std::memory_order_relaxed) != ma)
            continue;
        std::unique_lock<std::mutex> g(h.mu, std::try_to_lock);
        if (!g.owns_lock())
        {
            g_roLkMiss.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (h.mesh.load(std::memory_order_relaxed) != ma || GetTickCount64() - h.at > 500)
            return;
        if (h.capReq && !h.capDone && ro_cap_seh(m, h))
            h.capDone = true;
        if (h.tg.empty())
            return;
        h.hits++;
        if (ro_apply_seh(m, h))
            h.done++;
        return;
    }
}
const ro::Skel *ro_skel(const Ref &mesh)
{
    uint64_t ep = x0::local_world_epoch();
    if (ep != g_roSkEpoch)
    {
        g_roSk.clear();
        g_roSkEpoch = ep;
    }
    uint64_t a = mesh.address();
    auto it = g_roSk.find(a);
    if (it != g_roSk.end() && valid(it->second.m))
        return it->second.bad ? nullptr : &it->second.k;
    if (g_roSk.size() >= 16)
        g_roSk.clear();
    RoSkel &sk = g_roSk[a];
    sk = RoSkel{};
    sk.mesh = a;
    sk.m = mesh;
    sk.bad = true;
    Call cn(mesh, L"GetNumBones");
    int n = cn.run() ? (int)cn.ri() : 0;
    if (n <= 0 || n > 1024)
        return nullptr;
    ro::Skel k;
    k.names.resize(n);
    k.par.assign(n, -1);
    for (int i = 0; i < n; i++)
    {
        Call c(mesh, L"GetBoneName");
        c.i(L"BoneIndex", i);
        if (c.run())
            k.names[i] = c.rn();
    }
    for (int i = 0; i < n; i++)
    {
        if (k.names[i].empty())
            continue;
        std::wstring wn = W(k.names[i]);
        Call c(mesh, L"GetParentBone");
        c.n(L"BoneName", wn.c_str());
        std::string pn = c.run() ? c.rn() : std::string();
        if (pn.empty() || pn == "None")
            continue;
        k.par[i] = k.idx(pn);
    }
    int hr = ro::hand_r(k), cr = ro::clav(k, hr), hl = hr >= 0 ? k.idx(ro::mirror(k.names[hr])) : -1,
        cl = ro::clav(k, hl);
    int w = k.idx("jnt_r_weapon"), itb = k.idx("jnt_item");
    auto nm = [&](int i) {
        return i >= 0 ? k.names[i] + "<" + (k.par[i] >= 0 ? k.names[k.par[i]] : std::string("-")) : std::string("?");
    };
    LOG(fmt("body.ro_skel bones=%d hand_r=%s clav_r=%s hand_l=%s clav_l=%s wpn=%s item=%s", n, nm(hr).c_str(),
            nm(cr).c_str(), nm(hl).c_str(), nm(cl).c_str(), nm(w).c_str(), nm(itb).c_str()));
    if (FL("parobones", 0) == 1)
        for (int i = 0; i < n; i++)
            LOG(fmt("body.ro_bone idx=%d name=%s parent=%d", i, k.names[i].c_str(), k.par[i]));
    if (hr < 0 || cr < 0)
        return nullptr;
    sk.k = std::move(k);
    sk.bad = false;
    return &sk.k;
}
void ro_tick(Body &P, const std::string &rh, bool detBase, const std::string &use, bool isAc, bool artBase = false)
{
    double now = x0::now();
    double dt = P.roAt > 0 ? std::min(0.2, now - P.roAt) : 0;
    P.roAt = now;
    std::vector<std::string> want = ro::fams(C, rh, P.det.has_value(), use, isAc, detBase, P.art.has_value(), artBase);
    std::string sf;
    std::string samp = FS("parosamp");
    if (ro::samp_clip(samp))
    {
        sf = ro::samp_fam(samp);
        want.clear();
    }
    P.roPt = std::find(want.begin(), want.end(), "pt") != want.end() && FL("parosock", 1) == 1;
    ro::weights(P.roA, want, dt, FL("parobt", 0.2));
    if (P.roA.empty() && sf.empty() && !g_finDet)
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh) || !fin_install())
        return;
    const ro::Skel *sk = ro_skel(mesh);
    if (!sk)
        return;
    RoHook &h = roh();
    std::vector<ro::Tgt> tg;
    int cm = (int)FL("paroclav", 2);
    for (int ord = 0; ord < 2; ord++)
        for (const auto &[f, a] : P.roA)
        {
            if ((f == "pt") != (ord == 0))
                continue;
            auto ci = g_roCap.find(f);
            std::vector<ro::Tgt> t = ro::targets(*sk, f, ci != g_roCap.end() ? &ci->second : nullptr, cm);
            if (ro::item_free(C, f, P.det.has_value() && !P.art.has_value()))
                ro::drop_bone(t, sk->idx("jnt_item"));
            for (auto &x : t)
                x.w = a;
            tg.insert(tg.end(), t.begin(), t.end());
        }
    std::string rk = ro::key(want);
    std::string lk = rk + "#" + std::to_string(tg.size());
    if (lk != P.roLog)
    {
        P.roLog = lk;
        LOG(fmt("body.ro_pose item=%s det=%d state=%s fams=%s bones=%d done=%llu hits=%llu",
                rh.empty() ? "-" : rh.c_str(), P.det.has_value() ? 1 : 0, use.c_str(), rk.empty() ? "-" : rk.c_str(),
                (int)tg.size(), (unsigned long long)h.done.load(), (unsigned long long)h.hits.load()));
    }
    std::lock_guard<std::mutex> g(h.mu);
    if (h.mesh.load(std::memory_order_relaxed) != mesh.address())
    {
        h.capReq = false;
        h.capDone = false;
    }
    h.mesh.store(mesh.address(), std::memory_order_relaxed);
    h.n = (int)sk->names.size();
    h.par = sk->par;
    h.tg = std::move(tg);
    h.at = GetTickCount64();
    if (sf.empty())
    {
        P.roSamp.clear();
        h.capReq = false;
        return;
    }
    if (P.roSamp != samp)
    {
        P.roSamp = samp;
        P.roSampAt = now + FL("parosampt", 1.5);
        h.capReq = false;
        h.capDone = false;
        return;
    }
    if (!h.capReq && now >= P.roSampAt && P.roSampAt > 0)
    {
        h.capPick = ro::pick(*sk, sf, (int)FL("paroclav", 2));
        h.capReq = true;
        h.capDone = false;
        return;
    }
    if (h.capReq && h.capDone)
    {
        std::map<int, ro::Loc> m;
        for (size_t i = 0; i < h.capPick.bones.size() && i < h.cap.size(); i++)
        {
            int b = h.capPick.bones[i];
            const ro::Loc &l = h.cap[i];
            m[b] = l;
            LOG(fmt("body.ro_cap samp=%s fam=%s%s bone=%s q=%.6f,%.6f,%.6f,%.6f t=%.4f,%.4f,%.4f", samp.c_str(),
                    sf.c_str(), b == h.capPick.rot ? "h" : "", sk->names[b].c_str(), l.q[0], l.q[1], l.q[2], l.q[3],
                    l.t[0], l.t[1], l.t[2]));
        }
        LOG(fmt("body.ro_cap_done samp=%s bones=%d", samp.c_str(), (int)m.size()));
        g_roCap[sf] = std::move(m);
        g_roCapGen++;
        h.capReq = false;
        P.roSampAt = 0;
    }
}

void lad_hide(Body &P, bool on)
{
    std::vector<uint64_t> now;
    if (on)
        for (const Ref &c : P.wcomps)
            if (valid(c))
                now.push_back(c.address());
    if (now == P.ladHid)
        return;
    for (const Ref &c : P.wcomps)
    {
        if (!valid(c))
            continue;
        bool was = std::find(P.ladHid.begin(), P.ladHid.end(), c.address()) != P.ladHid.end();
        bool want = std::find(now.begin(), now.end(), c.address()) != now.end();
        if (was != want)
            Call(c, L"SetHiddenInGame").b(L"NewHidden", want).b(L"bPropagateToChildren", true).run();
    }
    if (on != !P.ladHid.empty())
        LOG(fmt("body.ladder_wpn hidden=%d count=%d", on ? 1 : 0, (int)(on ? now.size() : P.ladHid.size())));
    P.ladHid = now;
}
void sh_diag(Body &P, bool start);
void rl_hand(Body &P);
void pup_pda_prop(Body &P, bool show)
{
    if (!show || !valid(P.pawn))
    {
        if (has(P.pdaComp))
        {
            comp_no_coll(P.pdaComp);
            P.pdaComp.reset();
        }
        return;
    }
    if (valid(P.pdaComp))
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    Ref pa = asset("/Game/_STALKER2/SkeletalMeshes/item/pda/tp/SK_pda_tp.SK_pda_tp");
    if (!valid(mesh) || !valid(pa))
        return;
    Ref pc = add_comp(P.pawn, L"/Script/Engine.SkeletalMeshComponent", true);
    if (!valid(pc))
        return;
    Call(pc, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", pa).b(L"bReinitPose", true).run();
    Call(pc, L"SetCollisionEnabled").i(L"NewType", 0).run();
    Call(pc, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
    attach(pc, mesh, "jnt_item");
    P.pdaComp = pc;
}
struct RevTarget
{
    int view = -1;
    Vec3 pos{};
    bool found = false;
};
RevTarget pup_rev_closest(const Body &P, const Vec3 &pp, double maxDistCm)
{
    RevTarget out;
    double bestD2 = maxDistCm * maxDistCm;
    auto consider = [&](int view, const Ref &pawn) {
        Vec3 tp{};
        if (!loc(pawn, tp))
            return;
        double d2 = (tp.x - pp.x) * (tp.x - pp.x) + (tp.y - pp.y) * (tp.y - pp.y);
        if (d2 > 1.0 && (!out.found ? d2 <= bestD2 : d2 < bestD2))
        {
            bestD2 = d2;
            out.view = view;
            out.pos = tp;
            out.found = true;
        }
    };
    if (s2m::damage::local_downed())
    {
        Ref lp = local_pawn();
        if (valid(lp))
            consider(-1, lp);
    }
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        const Body &D = S().pl[v].pup;
        if (&D == &P || !D.wd || D.wdHealed || !valid(D.pawn))
            continue;
        consider(v, D.pawn);
    }
    return out;
}
void pup_rev_face(Body &P)
{
    if (!valid(P.pawn))
        return;
    Vec3 pp{};
    if (!loc(P.pawn, pp))
        return;
    RevTarget tgt = pup_rev_closest(P, pp, 400.0);
    if (tgt.found)
        set_yaw(P.pawn, lg::datan2(tgt.pos.y - pp.y, tgt.pos.x - pp.x));
}
void pup_rev_start(Body &P, Pm &Q, const Ref &ai, double now)
{
    pm_clip_stop(Q, ai);
    P.lh = lg::LhRx{};
    pup_pda_clear(P);
    P.acSt.reset();
    P.acTok.reset();
    P.acUntil = 0;
    P.acRel = nullptr;
    P.ovAcSt.reset();
    P.ovAcTok.reset();
    P.ovAcUntil = 0;
    P.ch = lg::CustHoldRx{};
    pa_overlay(Q, ai, {});
    pup_rev_stop(P, true);
    P.revAnim = true;
    P.revUntil = now + 6.3;
    lad_hide(P, true);
    pup_rev_face(P);
    Vec3 pp{};
    if (loc(P.pawn, pp))
    {
        RevTarget tgt = pup_rev_closest(P, pp, 300.0);
        if (tgt.found && tgt.view >= 0)
        {
            Body &D = S().pl[tgt.view].pup;
            D.wdHealed = true;
            D.wdHealUntil = now + 6.3;
            pup_wounded_iso(D, false);
            pup_mute_bark(D, true);
            Call(D.pawn, L"WakeUpWounded").b(L"bHeal", true).run();
        }
    }
    static constexpr std::string_view kRevMon =
        "/Game/_STALKER2/Animations/Characters/AnimSequences/ar/common/knock/MG_tp_bh_ca_wounded_give_heal."
        "MG_tp_bh_ca_wounded_give_heal";
    Ref mon = seq_asset(kRevMon);
    bool mok = false;
    if (valid(mon) && valid(ai))
    {
        Call play(ai, L"Montage_Play");
        play.o(L"MontageToPlay", mon)
            .f(L"InPlayRate", 1.0f)
            .i(L"ReturnValueType", 0)
            .f(L"InTimeToStartMontageAt", 0.0f)
            .b(L"bStopAllMontages", true);
        mok = play.run() && play.rf() > 0.0f;
        if (mok)
            P.revMon = mon;
    }
    bool iok = false;
    Ref mesh = pref(P.pawn, "Mesh");
    Ref injMesh = asset("/Game/_STALKER2/SkeletalMeshes/item/injector/fp/SK_injector.SK_injector");
    static constexpr std::string_view kInjMon =
        "/Game/_STALKER2/Animations/item/Injector/tp/AnimSequences/MG_injector_tp_bh_ca_wounded_give_heal."
        "MG_injector_tp_bh_ca_wounded_give_heal";
    if (valid(mesh) && valid(injMesh))
    {
        Ref ic = add_comp(P.pawn, L"/Script/Engine.SkeletalMeshComponent", true);
        if (valid(ic))
        {
            Call(ic, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", injMesh).b(L"bReinitPose", true).run();
            Call(ic, L"SetCollisionEnabled").i(L"NewType", 0).run();
            Call(ic, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
            attach(ic, mesh, "jnt_r_hand");
            P.injComp = ic;
            Ref imon = seq_asset(kInjMon);
            if (valid(imon))
            {
                Ref iai = ocall(ic, L"GetAnimInstance");
                if (valid(iai))
                {
                    Call ip(iai, L"Montage_Play");
                    ip.o(L"MontageToPlay", imon)
                        .f(L"InPlayRate", 1.0f)
                        .i(L"ReturnValueType", 0)
                        .f(L"InTimeToStartMontageAt", 0.0f)
                        .b(L"bStopAllMontages", true);
                    iok = ip.run() && ip.rf() > 0.0f;
                }
                if (!iok)
                    iok = Call(ic, L"PlayAnimation").o(L"NewAnimToPlay", imon).b(L"bLooping", false).run();
                if (iok)
                    P.injMon = imon;
            }
        }
    }
    LOG(fmt("body.puppet_rev_anim ok=%d inj=%d", mok ? 1 : 0, iok ? 1 : 0));
}
void pup_rev_tick(Body &P, double now)
{
    if (!P.revAnim)
        return;
    if (!valid(P.pawn) || P.hidden || P.wd || P.sleepAnim || now >= P.revUntil)
    {
        pup_rev_stop(P, true);
        lad_hide(P, P.pda.ph != 0);
        return;
    }
    pup_rev_face(P);
    if (valid(P.revMon) && now - (P.revUntil - 6.3) > 0.25)
    {
        Ref ai = pm_ai(P);
        Call isP(ai, L"Montage_IsPlaying");
        isP.o(L"Montage", P.revMon);
        if (valid(ai) && isP.run() && !isP.rb())
        {
            pup_rev_stop(P, false);
            lad_hide(P, P.pda.ph != 0);
        }
    }
}
double lh_clip(const char *st, const std::string &fam, double def)
{
    const lg::PaEnt *e = lg::ac_ent(st, fam);
    Ref q = e ? pa_asset(e->rel) : Ref{};
    float len = 0;
    return valid(q) && fcall(q, L"GetPlayLength", len) && len > 0.1f ? (double)len : def;
}
bool pa_play_anim(const Ref &ai, const Ref &q, const std::string &slotName, float bi, float bo, float rate,
                  int loopCount, Ref &outMon, bool stopAll = false)
{
    outMon.reset();
    if (!(valid(ai) && valid(q)))
        return false;
    if (x0::is_a(q, L"AnimMontage"))
    {
        Call mc(ai, L"Montage_Play");
        mc.o(L"MontageToPlay", q)
            .f(L"InPlayRate", rate)
            .i(L"ReturnValueType", 0)
            .f(L"InTimeToStartMontageAt", 0.0f)
            .b(L"bStopAllMontages", stopAll);
        if (!mc.run() || mc.rf() <= 0.0f)
            return false;
        outMon = q;
        return true;
    }
    std::wstring sw = W(slotName);
    Call c(ai, L"PlaySlotAnimationAsDynamicMontage");
    c.o(L"Asset", q)
        .n(L"SlotNodeName", sw.c_str())
        .f(L"BlendInTime", bi)
        .f(L"BlendOutTime", bo)
        .f(L"InPlayRate", rate)
        .i(L"LoopCount", loopCount)
        .f(L"BlendOutTriggerTime", -1.0f)
        .f(L"InTimeToStartMontageAt", 0.0f);
    if (!c.run())
        return false;
    outMon = c.ro();
    return valid(outMon);
}
void pa_clips(Body &P, Pm &Q, const Ref &ai, double speed, double vx, double vy, const lg::RSnap &r)
{
    if (Q.clipBad >= 5)
        return;
    double now = x0::now();
    lg::pa_turn_feed(C, Q.pa, r.yaw, r.t, r.recv, now);
    auto turn = lg::yaw_hold_turn(C, P.yh, lg::pa_turn_now(Q.pa, now));
    lg::Mv mv = lg::mv_parse(rpart("MV").value_or(""));
    std::string sec = lg::pa_sector(r.yaw, vx, vy, speed);
    std::string fam = P.wstr ? lg::pa_famc(C, *P.wstr) : (!P.pendFam.empty() ? P.pendFam : std::string("bh"));
    auto pk = lg::pa_pick(C, speed, sec, mv.c && *mv.c == "1", lg::pa_aim_mv(C, mv.a, fam, speed), mv.f && *mv.f == "1",
                          turn, lg::mv_ladder(mv));
    std::string st = lg::pa_pistol_run(C, pk.first, sec, speed, fam);
    lg::pa_hold(C, Q.pa, st, pk.second);
    P.paFace = *Q.pa.face;
    P.paSt = Q.pa.st;
    std::optional<std::string> atok = mv.act;
    auto id = lg::ac_rx(C, P.acRx, mv.act);
    if (!id && (id = lg::hit_local(C, P.hitTok)))
        atok = std::string(*id) + "h" + lg::inum(P.hitSeq);
    P.hitTok.reset();
    if (const char *hw = lg::cust_hold_step(C, P.ch, mv.act, now - r.recv, now))
        LOG(fmt("body.anim_hold_cust why=%s id=%s tok=%s upper=%d dt_s=%.1f", lf_quote(hw).c_str(),
                P.ch.id.c_str(), P.ch.tok.c_str(), P.ch.upper ? 1 : 0, now - P.ch.t0));
    if (P.ch.on)
    {
        std::string hs = "ac" + P.ch.id;
        if (P.ch.upper)
        {
            P.ovAcSt = hs;
            P.ovAcTok = P.ch.tok;
            P.ovAcUntil = now + 1.0;
        }
        else
        {
            P.acSt = hs;
            P.acTok = P.ch.tok;
            P.acRel = nullptr;
            P.acUntil = now + 1.0;
        }
        if (id && *id == P.ch.id)
            id.reset();
    }
    else if (!P.ch.id.empty())
    {
        std::string hs = "ac" + P.ch.id;
        if (P.ch.upper)
        {
            if (P.ovAcSt && *P.ovAcSt == hs)
            {
                P.ovAcSt.reset();
                P.ovAcTok.reset();
                P.ovAcUntil = 0;
            }
        }
        else if (P.acSt && *P.acSt == hs)
        {
            P.acSt.reset();
            P.acTok.reset();
            P.acUntil = 0;
            P.acRel = nullptr;
        }
        P.ch.id.clear();
    }
    bool lightHit = id && id->size() == 2 && (*id)[0] == 'q' && FL("pahitup", 1) == 1;
    if (lightHit)
    {
        std::string as = "ac" + *id;
        const lg::PaEnt *ae = lg::ac_ent(as, fam);
        Ref aq = ae ? pa_asset(ae->rel) : Ref{};
        if (valid(aq))
        {
            std::string hslot = x0::fs("pahitslot", "ContextualSlot");
            Ref hmon;
            bool hok = pa_play_anim(ai, aq, hslot, (float)FL("pahitbi", 0.1), (float)FL("pahitbo", 0.3), 1.0f, 1, hmon);
            if (hok)
                Q.ov.erase(hslot);
            LOG(fmt("body.anim_hit ok=%d tok=%s fam=%s slot=%s clip=%s mon=%d", hok ? 1 : 0, atok->c_str(), fam.c_str(),
                    hslot.c_str(), lg::leaf_of(ae->rel, '/').c_str(), valid(hmon) ? 1 : 0));
        }
        else
            LOG(fmt("body.anim_hit ok=0 why=no_clip tok=%s fam=%s", atok->c_str(), fam.c_str()));
        id.reset();
    }
    if (id && *id == "rv")
    {
        pup_rev_start(P, Q, ai, now);
        return;
    }
    if (id && *id == "lh")
    {
        if (P.pda.ph)
        {
            LOG(fmt("body.anim_pda_cut pda_tok=%s by_tok=%s", P.pda.tok.c_str(), atok.value_or("unknown").c_str()));
            pup_pda_clear(P);
        }
        double il = lh_clip("acli", fam, 2.4);
        lg::lh_go(P.lh, atok.value_or(""), now, lg::lh_len(C, il));
        LOG(fmt("body.anim_loot_start tok=%s intro_s=%.2f fam=%s", atok->c_str(), il, fam.c_str()));
        id.reset();
    }
    else if (id && P.lh.ph)
    {
        LOG(fmt("body.anim_loot_cut loot_tok=%s by_tok=%s", P.lh.tok.c_str(), atok.value_or("unknown").c_str()));
        P.lh = lg::LhRx{};
    }
    if (id && *id == "pd")
    {
        double il = lh_clip("acpi", fam, 3.07);
        lg::lh_go(P.pda, atok.value_or(""), now, lg::lh_len(C, il));
        LOG(fmt("body.anim_pda_start tok=%s intro_s=%.2f fam=%s", atok->c_str(), il, fam.c_str()));
        id.reset();
    }
    else if (id && P.pda.ph)
    {
        LOG(fmt("body.anim_pda_cut pda_tok=%s by_tok=%s", P.pda.tok.c_str(), atok.value_or("unknown").c_str()));
        pup_pda_clear(P);
    }
    const lg::WrlEnt *we = id ? lg::wrl_pick(C, *id, P.wskel) : nullptr;
    if (we)
        wrl_start(P, *we, atok.value_or(""), fam);
    if (id)
    {
        const lg::PaEnt *le = lg::ac_ent("ac" + *id, fam);
        const char *ms = lg::wrl_ms(C, we, fam);
        const char *wc = ms ? ms : lg::wrl_chr(C, we);
        Ref lq = wc ? seq_asset(wc) : Ref{};
        if (!valid(lq))
        {
            ms = nullptr;
            lq = le ? pa_asset(le->rel) : Ref{};
        }
        else
            le = nullptr;
        std::string lname = le ? lg::leaf_of(le->rel, '/') : lg::leaf_of(wc ? wc : "", '.');
        uint8_t at = 0;
        bool hasAt = valid(lq) && x0::prop<uint8_t>(lq, "AdditiveAnimType", at);
        if (valid(lq) && (ms || lg::ac_layer(C, hasAt ? (int)at : 0)))
        {
            std::string ls = ms ? x0::fs("pwrlslot", "FullBody") : x0::fs("paaddslot", "ContextualSlot");
            Ref lmon;
            bool lok = pa_play_anim(ai, lq, ls, (float)FL("paaddbi", 0.2), (float)FL("paaddbo", 0.25), 1.0f, 1, lmon);
            if (lok && *id == "rl")
            {
                P.wrlSlot = ls;
                if (valid(lmon) && x0::is_a(lmon, L"AnimMontage"))
                    P.wrlMon = lmon;
            }
            LOG(fmt("body.anim_act_add ok=%d tok=%s id=ac%s fam=%s add_type=%d slot=%s clip=%s mon=%d", lok ? 1 : 0,
                    atok->c_str(), id->c_str(), fam.c_str(), (int)at, ls.c_str(), lname.c_str(), valid(lmon) ? 1 : 0));
            id.reset();
        }
    }
    if (id)
    {
        std::string as = "ac" + *id;
        const lg::PaEnt *ae = lg::ac_ent(as, fam);
        const char *br = lg::wrl_body(C, we, fam);
        Ref bq = br ? seq_asset(br) : Ref{};
        if (!valid(bq))
            br = nullptr;
        Ref aq = br ? bq : (ae ? pa_asset(ae->rel) : Ref{});
        if (valid(aq))
        {
            float len = 0;
            double d = (fcall(aq, L"GetPlayLength", len) && len > 0.1f) ? (double)len : FL("pacmax", 3.5);
            double bo = FL("pablendout", 0.25);
            double dd = lg::ac_dur(C, *id, ro::rh_fam(P.wstr.value_or("")) == "kn", std::min(d, FL("pacmax", 3.5)));
            double until = now + (FL("pablendearly", 1) == 1 && dd > 3.0 * bo ? dd - bo : dd);
            const bool upper = lg::ac_is_upper(*id);
            if (upper)
            {
                P.ovAcSt = as;
                P.ovAcTok = atok;
                P.ovAcUntil = until;
            }
            else
            {
                P.acSt = as;
                P.acTok = atok;
                P.acRel = br;
                P.acUntil = until;
            }
            LOG(fmt("body.anim_act tok=%s state=%s fam=%s clip=%s dur_s=%.2f src=%s layer=%s", atok->c_str(),
                    as.c_str(), fam.c_str(),
                    br ? lg::leaf_of(br, '.').c_str() : lg::leaf_of(ae->rel, '/').c_str(), until - now,
                    br ? "wpn_table" : "act_table", upper ? "upper" : "full"));
        }
        else
            LOG(fmt("body.anim_act ok=0 why=no_clip tok=%s fam=%s", atok->c_str(), fam.c_str()));
    }
    if (P.lh.ph)
    {
        int ph0 = P.lh.ph;
        const char *why = lg::lh_rx(C, P.lh, mv.act, now - r.recv, now, lg::lh_len(C, lh_clip("aclo", fam, 2.67)));
        const char *hs = lg::lh_st(P.lh.ph);
        if (hs && !lg::pa_ac_live(C, hs, fam, *Q.pa.st))
        {
            why = "ladder_or_fall";
            P.lh.ph = 0;
            hs = nullptr;
        }
        if (why)
            LOG(fmt("body.anim_loot_phase tok=%s from=%d to=%d why=%s dt_s=%.1f", P.lh.tok.c_str(), ph0, P.lh.ph,
                    lf_quote(why).c_str(), now - P.lh.t0));
        if (hs)
        {
            P.acSt = std::string(hs);
            P.acTok = P.lh.tok;
            P.acUntil = P.lh.ph == 2 ? now + 1 : P.lh.until;
            P.acRel = nullptr;
        }
        else
        {
            P.lh = lg::LhRx{};
            if (P.acSt && lg::lh_is(*P.acSt))
            {
                P.acSt.reset();
                P.acTok.reset();
                P.acUntil = 0;
                P.acRel = nullptr;
            }
        }
    }
    if (P.pda.ph)
    {
        int ph0 = P.pda.ph;
        const char *why = lg::lh_rx(C, P.pda, mv.act, now - r.recv, now, lg::lh_len(C, lh_clip("acpo", fam, 3.23)));
        const char *ps = lg::pd_st(P.pda.ph);
        if (ps && !lg::pa_ac_live(C, ps, fam, *Q.pa.st))
        {
            why = "ladder_or_fall";
            P.pda.ph = 0;
            ps = nullptr;
        }
        if (why)
            LOG(fmt("body.anim_pda_phase tok=%s from=%d to=%d why=%s dt_s=%.1f", P.pda.tok.c_str(), ph0, P.pda.ph,
                    lf_quote(why).c_str(), now - P.pda.t0));
        if (ps)
        {
            P.acSt = std::string(ps);
            P.acTok = P.pda.tok;
            P.acUntil = P.pda.ph == 2 ? now + 1 : P.pda.until;
            P.acRel = nullptr;
        }
        else
        {
            pup_pda_clear(P);
        }
    }
    pup_pda_prop(P, P.pda.ph == 1 || P.pda.ph == 2);
    if (P.acSt && !lg::pa_ac_live(C, *P.acSt, fam, *Q.pa.st))
    {
        P.acSt.reset();
        P.acTok.reset();
        P.acUntil = 0;
        P.acRel = nullptr;
    }
    if (P.ovAcSt && (now >= P.ovAcUntil || !lg::pa_ac_live(C, *P.ovAcSt, fam, *Q.pa.st)))
    {
        P.ovAcSt.reset();
        P.ovAcTok.reset();
        P.ovAcUntil = 0;
    }
    std::string use = lg::pa_use(lg::pa_rl_base(C, *Q.pa.st, P.wrlAdd && x0::now() < P.wrlUntil), P.eqSt, P.eqUntil,
                                 P.acSt, P.acUntil, now);
    bool isAc = P.acSt && use == *P.acSt;
    bool lad = use == "ladder" && FL("paladder", 1) == 1 && FL("paladclip", 1) == 1;
    if (lad)
    {
        int n0 = P.lad.n;
        use = lg::lad_step(C, P.lad, r.seq, r.z, r.t.value_or(r.recv), now);
        if (P.lad.n != n0 && (P.lad.n <= 60 || P.lad.n % 100 == 0))
            LOG(fmt("body.anim_ladder step=%d state=%s vz=%.1f rate=%.2f", P.lad.n, use.c_str(), P.lad.vz, P.lad.rate));
    }
    else
        P.lad = lg::LadSt{};
    lad_hide(P, (lad && FL("paladhide", 1) == 1) || (P.pda.ph != 0) || P.revAnim);
    bool shNew = lg::wsh_new(P.shSeen, g_shN[g_cv]);
    sh_diag(P, shNew);
    if (shNew && FL("pashoot", 1) == 1)
    {
        const lg::WshEnt *se = lg::wsh_pick(C, P.wskel, fam);
        if (se && FL("pashcancel", 1) == 1 && !lad && (!isAc || *P.acSt == "acrl") &&
            (now < P.wrlUntil || (P.acSt && *P.acSt == "acrl")))
        {
            P.wrlUntil = 0;
            P.wrlAdd = false;
            if (!P.wrlSlot.empty())
            {
                std::wstring rslot = W(P.wrlSlot);
                Call(ai, L"StopSlotAnimation").f(L"InBlendOutTime", 0.1f).n(L"SlotNodeName", rslot.c_str()).run();
                P.wrlSlot.clear();
            }
            if (valid(P.wrlMon))
            {
                Call(ai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", P.wrlMon).run();
                P.wrlMon.reset();
            }
            if (P.acSt && *P.acSt == "acrl")
            {
                P.acSt.reset();
                P.acTok.reset();
                P.acUntil = 0;
                P.acRel = nullptr;
            }
            use = lg::pa_use(lg::pa_rl_base(C, *Q.pa.st, false), P.eqSt, P.eqUntil, P.acSt, P.acUntil, now);
            isAc = P.acSt && use == *P.acSt;
            P.rlWant = lg::w_rl_hand(C, P.acSt, isAc, fam);
            if (!P.wcomps.empty() && valid(P.wcomps[0]))
                rl_hand(P);
        }
        bool go = se && lg::wsh_go(now, P.wrlUntil, isAc, lad);
        Ref sq = go ? seq_asset(se->chr) : Ref{};
        bool sok = false, gok = false;
        double srate = (se && se->rate > 0 ? se->rate : 1.0) * FL("pashrk", 1.0);
        if (valid(sq))
        {
            Ref smon;
            sok = pa_play_anim(ai, sq, x0::fs("pashslot", "FullBody"), (float)lg::wsh_blend(C, "pashbi", se->bi),
                               (float)lg::wsh_blend(C, "pashbo", se->bo), (float)srate, 1, smon);
        }
        const char *gp = go ? lg::wsh_gun(C, se, P.wskel) : nullptr;
        if (gp)
            gok = wsh_gun_play(P, gp, srate);
        P.shN++;
        if (P.shN <= 40 || P.shN % 100 == 0)
            LOG(fmt("body.anim_shoot ok=%d count=%d skel=%s fam=%s clip=%s slot=%s gun=%s gun_ok=%d src=%s",
                    sok ? 1 : 0, P.shN, P.wskel.c_str(), fam.c_str(), se ? lg::leaf_of(se->chr, '.').c_str() : "none",
                    x0::fs("pashslot", "FullBody").c_str(), gp ? lg::leaf_of(gp, '.').c_str() : "-", gok ? 1 : 0,
                    !se                          ? "none"
                    : !go                        ? "busy"
                    : se == lg::wsh_ent(P.wskel) ? "exact"
                                                 : "family"));
    }
    Ref q;
    P.rlWant = lg::w_rl_hand(C, P.acSt, isAc, fam);
    std::optional<lg::ClipPick> pick;
    if (const lg::PaEnt *ae = isAc ? nullptr : lg::pa_art(C, use, P.art))
    {
        q = pa_asset(ae->rel);
        if (!valid(q))
        {
            for (const auto &de : lg::kPaDet)
            {
                if (std::strcmp(de.fam, "echo") == 0)
                {
                    q = pa_asset(de.rel);
                    if (valid(q))
                    {
                        ae = &de;
                        break;
                    }
                }
            }
        }
        if (valid(q))
            pick = lg::ClipPick{ae, ae->st};
    }
    if (!pick)
        if (const lg::PaEnt *de = isAc ? nullptr : lg::pa_det(C, use, P.det))
        {
            q = pa_asset(de->rel);
            if (valid(q))
                pick = lg::ClipPick{de, de->st};
        }
    static lg::PaEnt sEnt{"samp", "any", "", 0.0, false};
    if (const char *sc = ro::samp_clip(FS("parosamp")))
    {
        sEnt.rel = sc;
        Ref sq = pa_asset(sc);
        if (valid(sq))
        {
            q = sq;
            pick = lg::ClipPick{&sEnt, "samp"};
            isAc = false;
        }
        else
            LOG(fmt("body.anim_samp ok=0 clip=%s", lf_quote(sc).c_str()));
    }
    static lg::PaEnt rEnt{"acrl", "pt", "", 0.0, false};
    if (!pick && isAc && P.acRel)
    {
        Ref rq = seq_asset(P.acRel);
        if (valid(rq))
        {
            rEnt.rel = P.acRel;
            q = rq;
            pick = lg::ClipPick{&rEnt, use};
        }
    }
    const bool bhHeld =
        P.det.has_value() || P.art.has_value() || (P.pda.ph != 0) || !ro::rh_fam(P.wstr.value_or("")).empty();
    if (!pick)
        pick = lg::pa_clip(
            C, use, fam,
            [&](const lg::PaEnt &e) {
                q = pa_asset(e.rel);
                return valid(q);
            },
            bhHeld);
    if (!pick && isAc)
    {
        P.acSt.reset();
        P.acTok.reset();
        P.acUntil = 0;
        P.acRel = nullptr;
        isAc = false;
        use = lg::pa_use(*Q.pa.st, P.eqSt, P.eqUntil, P.acSt, P.acUntil, now);
        pick = lg::pa_clip(
            C, use, fam,
            [&](const lg::PaEnt &e) {
                q = pa_asset(e.rel);
                return valid(q);
            },
            bhHeld);
    }
    if (!pick)
    {
        Q.clipBad++;
        LOG(fmt("body.anim_state ok=0 why=no_clip state=%s fam=%s fail=%d disabled=%d", Q.pa.st->c_str(), fam.c_str(),
                Q.clipBad, Q.clipBad == 5 ? 1 : 0));
        return;
    }
    const lg::PaEnt &e = *pick->e;
    const bool artBase = P.art.has_value() && (pick->st == "artidle" || pick->st == "dtidle");
    const bool detBase = !P.art.has_value() && pick->st == "dtidle";
    std::optional<lg::PaOv> cuv;
    if (!isAc && P.ovAcSt && now < P.ovAcUntil)
    {
        if (auto rel = lg::ac_rel(P.ovAcSt->substr(2), fam))
            cuv = lg::PaOv{*rel, lg::ov_slot(C, "paptovprof", "upper_body_blend_mask"),
                           lg::ov_slot(C, "padetrslot", "ContextualSlot"),
                           lg::ac_loop(*P.ovAcSt) ? 100000 : 1, P.ovAcTok.value_or("")};
    }
    pa_overlay(Q, ai, lg::pa_ov(C, use, fam, P.det, isAc, detBase, P.art.has_value(), cuv ? &*cuv : nullptr));
    ro_tick(P, ro::rh_fam(P.wstr.value_or("")), detBase, use, isAc, artBase);
    double rate = lg::pa_rate(C, e, speed);
    if (isAc)
        rate = 1.0;
    if (lad)
        rate = std::max(0.01, P.lad.rate);
    std::string ck = std::string("pa:") + e.rel + (isAc ? "#" + P.acTok.value_or("") : std::string());
    uint64_t aa = ai.address();
    if (!Q.clip || ck != *Q.clip || aa != Q.clipAI || (!isAc && !valid(Q.mon)))
    {
        if (aa == Q.clipAI && valid(Q.mon) && x0::is_a(Q.mon, L"AnimMontage"))
            Call(ai, L"Montage_Stop").f(L"InBlendOutTime", (float)FL("pablendout", 0.25)).o(L"Montage", Q.mon).run();
        Ref mon;
        bool ok = pa_play_anim(ai, q, x0::fs("pupmvslot", "DefaultSlot"),
                               (float)(lad ? FL("paladbi", 0.1) : FL("pablendin", 0.2)), (float)FL("pablendout", 0.25),
                               (float)rate, isAc && !lg::ac_loop(use) ? 1 : 100000, mon);
        Q.clipN++;
        if (!ok && !x0::is_a(q, L"AnimMontage"))
            Q.clipBad++;
        if (Q.clipN <= 30 || Q.clipN % 50 == 0 || Q.clipBad == 5)
        {
            LOG(fmt("body.anim_state ok=%d from=%s to=%s pick=%s fam=%s v=%.0f dir=%s crouch=%s aim=%s fall=%s turn=%s "
                    "face=%s rate=%.2f clip=%s mon=%d disabled=%d",
                    ok ? 1 : 0, ostrs(Q.paLog).c_str(), Q.pa.st->c_str(), pick->st.c_str(), fam.c_str(), speed,
                    sec.c_str(), ostrs(mv.c).c_str(), ostrs(mv.a).c_str(), ostrs(mv.f).c_str(), ostrs(turn).c_str(),
                    Q.pa.face->c_str(), rate, lg::leaf_of(e.rel, '/').c_str(), valid(mon) ? 1 : 0,
                    Q.clipBad == 5 ? 1 : 0));
        }
        Q.clip = ck;
        Q.clipAI = aa;
        Q.mon = mon;
        Q.rate = rate;
        Q.paLog = Q.pa.st;
    }
    else if (std::fabs(rate - Q.rate.value_or(1)) > 0.15)
    {
        Q.rate = rate;
        Call(ai, L"Montage_SetPlayRate").o(L"Montage", Q.mon).f(L"NewPlayRate", (float)rate).run();
    }
}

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
LnHook &lnh(int v = g_cv)
{
    static std::array<LnHook, x0::kMaxClients> h;
    return h[std::clamp(v, 0, x0::kMaxClients - 1)];
}
std::set<uint64_t> g_lnBad;

bool ln_apply_seh(uint8_t *m, const std::vector<lg::LnStage> &st, const double *ax, double deg, int n)
{
    __try
    {
        int ri = *reinterpret_cast<int32_t *>(m + 0x5e0);
        if (ri < 0 || ri > 1)
            return false;
        LnArr *a = reinterpret_cast<LnArr *>(m + 0x598 + ri * 0x10);
        if (!a->p || a->n != n)
            return false;
        lg::ln_apply(a->p, a->n, st, ax, deg);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
void ln_post(uint8_t *m)
{
    const uint64_t ma = (uint64_t)m;
    for (int i = 0; i < x0::kMaxClients; ++i)
    {
        LnHook &h = lnh(i);
        if (h.mesh.load(std::memory_order_relaxed) != ma)
            continue;
        std::unique_lock<std::mutex> g(h.mu, std::try_to_lock);
        if (!g.owns_lock())
        {
            g_lnLkMiss.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (h.mesh.load(std::memory_order_relaxed) != ma || std::fabs(h.deg) < 0.05 || GetTickCount64() - h.at > 500)
            return;
        h.hits++;
        if (ln_apply_seh(m, h.st, h.ax, h.deg, h.n))
            h.done++;
        return;
    }
}
void ln_set(uint64_t mesh, double deg)
{
    LnHook &h = lnh();
    std::lock_guard<std::mutex> g(h.mu);
    if (h.mesh.load(std::memory_order_relaxed) == mesh)
    {
        h.deg = deg;
        h.at = GetTickCount64();
    }
}
bool ln_bind(Body &P, const Ref &mesh)
{
    LnHook &h = lnh();
    uint64_t a = mesh.address();
    {
        std::lock_guard<std::mutex> g(h.mu);
        if (h.mesh.load(std::memory_order_relaxed) == a && !h.st.empty())
            return true;
    }
    if (g_lnBad.count(a))
        return false;
    if (g_lnBad.size() >= 16)
        g_lnBad.clear();
    g_lnBad.insert(a);
    Call cn(mesh, L"GetNumBones");
    int n = cn.run() ? (int)cn.ri() : 0;
    if (n <= 0 || n > 1024)
        return false;
    std::vector<std::string> names(n);
    for (int i = 0; i < n; i++)
    {
        Call c(mesh, L"GetBoneName");
        c.i(L"BoneIndex", i);
        if (c.run())
            names[i] = c.rn();
    }
    std::vector<int> par(n, -1);
    for (int i = 0; i < n; i++)
    {
        if (names[i].empty())
            continue;
        std::wstring wn = W(names[i]);
        Call c(mesh, L"GetParentBone");
        c.n(L"BoneName", wn.c_str());
        std::string pn = c.run() ? c.rn() : std::string();
        if (pn.empty() || pn == "None")
            continue;
        for (int k = 0; k < n; k++)
            if (names[k] == pn)
            {
                par[i] = k;
                break;
            }
    }
    std::vector<lg::LnStage> st = lg::ln_stages(par, names);
    size_t nb = st.empty() ? 0 : st[0].bones.size();
    LOG(fmt("body.lean_skel bones=%d stages=%d stage1_bones=%d", n, (int)st.size(), (int)nb));
    if (st.empty())
        return false;
    g_lnBad.erase(a);
    double ax[3];
    lg::ln_axis(*P.lnBase, ax);
    std::lock_guard<std::mutex> g(h.mu);
    h.mesh.store(a, std::memory_order_relaxed);
    h.n = n;
    h.st = std::move(st);
    h.deg = 0;
    for (int k = 0; k < 3; k++)
        h.ax[k] = ax[k];
    return true;
}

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
std::mutex g_abm;
std::map<uint64_t, AbSk> g_abSk;
std::map<uint64_t, AbRx> g_abRx;
AbCap g_abCap;
std::atomic<bool> g_abOn{false};
std::atomic<double> g_abYaw{0}, g_abDelay{0.25};
std::set<uint64_t> g_abBadHash;

const AbSk *ab_skel(const Ref &mesh)
{
    uint64_t a = mesh.address();
    auto it = g_abSk.find(a);
    if (it != g_abSk.end() && it->second.n > 0 && valid(it->second.m))
        return it->second.ok ? &it->second : nullptr;
    if (g_abSk.size() > 16)
        g_abSk.clear();
    AbSk &S = g_abSk[a];
    S = AbSk{};
    S.m = mesh;
    Call cn(mesh, L"GetNumBones");
    int n = cn.run() ? (int)cn.ri() : 0;
    if (n <= 0 || n > 1024)
        return nullptr;
    S.n = n;
    ro::Skel k;
    k.names.resize(n);
    k.par.assign(n, -1);
    for (int i = 0; i < n; i++)
    {
        Call c(mesh, L"GetBoneName");
        c.i(L"BoneIndex", i);
        if (c.run())
            k.names[i] = c.rn();
    }
    for (int i = 0; i < n; i++)
    {
        if (k.names[i].empty())
            continue;
        std::wstring wn = W(k.names[i]);
        Call c(mesh, L"GetParentBone");
        c.n(L"BoneName", wn.c_str());
        std::string pn = c.run() ? c.rn() : std::string();
        if (pn.empty() || pn == "None")
            continue;
        k.par[i] = k.idx(pn);
    }
    int hr = ro::hand_r(k);
    int hl = hr >= 0 ? k.idx(ro::mirror(k.names[hr])) : -1;
    if (hr < 0)
    {
        LOG("body.avbones_skel ok=0 why=no_hand_r");
        return nullptr;
    }
    S.names = k.names;
    S.par = k.par;
    S.sel = ab::select(S.names, S.par, hr, hl);
    S.ok = !S.sel.idx.empty();
    LOG(fmt("body.avbones_skel ok=%d mesh=%s bones=%d streamed=%d bytes=%d hash=%08x", S.ok ? 1 : 0, nm(mesh).c_str(),
            n, (int)S.sel.idx.size(), (int)ab::payload_bytes(S.sel), (unsigned)S.sel.hash));
    return S.ok ? &S : nullptr;
}

bool ab_cap_seh(uint8_t *m, ab::Tf *dst, int n)
{
    __try
    {
        int ri = *reinterpret_cast<int32_t *>(m + 0x5e0);
        if (ri < 0 || ri > 1)
            return false;
        AbArr *a = reinterpret_cast<AbArr *>(m + 0x598 + ri * 0x10);
        if (!a->p || a->n != n)
            return false;
        std::memcpy(dst, a->p, sizeof(ab::Tf) * (size_t)n);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
bool ab_apply_seh(uint8_t *m, int n, const std::vector<int> &par, const ab::Sel &sel, const ab::Pose &p, double w,
                  double yaw)
{
    __try
    {
        int ri = *reinterpret_cast<int32_t *>(m + 0x5e0);
        if (ri < 0 || ri > 1)
            return false;
        AbArr *a = reinterpret_cast<AbArr *>(m + 0x598 + ri * 0x10);
        if (!a->p || a->n != n)
            return false;
        ab::apply(a->p, n, par, sel, p, w, yaw);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
void ab_post(uint8_t *m)
{
    if (!g_abOn.load())
        return;
    uint64_t a = (uint64_t)m;
    std::unique_lock<std::mutex> g(g_abm, std::try_to_lock);
    if (!g.owns_lock())
    {
        g_abLkMiss.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (a == g_abCap.mesh && g_abCap.n > 0)
    {
        if (ab_cap_seh(m, g_abCap.buf.data(), g_abCap.n))
        {
            g_abCap.at = g_abCap.hookAt = x0::now();
            g_abCap.cnt++;
        }
        else
            g_abCap.miss++;
        return;
    }
    auto it = g_abRx.find(a);
    if (it == g_abRx.end())
        return;
    AbRx &R = it->second;
    R.calls++;
    if (R.ring.empty())
        return;
    double now = x0::now();
    double w = ab::weight(now, R.first, R.last);
    if (w <= 0)
        return;
    if (!ab::sample(R.ring, now - g_abDelay.load(), R.tmp))
        return;
    R.hits++;
    if (ab_apply_seh(m, R.n, R.par, R.sel, R.tmp, w, g_abYaw.load()))
        R.done++;
}

uint64_t ab_leader_seh(uint64_t m)
{
    __try
    {
        return *reinterpret_cast<uint64_t *>(m + 0x530);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}
void ab_restore(AbCap &C)
{
    if (!C.forced)
        return;
    C.forced = false;
    bool ok = valid(C.ref) && x0::prop_set<uint8_t>(C.ref, "VisibilityBasedAnimTickOption", C.vbt0);
    LOG(fmt("body.avbones_restore ok=%d vbt=%d", ok ? 1 : 0, (int)C.vbt0));
}

std::string ab_str()
{
    bool on = FL("avbones", 0) == 1;
    g_abOn = on;
    if (!on)
    {
        if (g_abCap.mesh)
        {
            std::lock_guard<std::mutex> g(g_abm);
            ab_restore(g_abCap);
            g_abCap.mesh = 0;
            g_abCap.ref = Ref{};
            g_abSrc = 0;
        }
        return "";
    }
    Ref pawn = local_pawn();
    if (!valid(pawn))
        return "";
    Ref sm = pref(pawn, "ShadowMeshComponent");
    double now = x0::now();
    if (!valid(sm))
    {
        if (!g_abCap.noMesh)
        {
            g_abCap.noMesh = true;
            LOG("body.avbones_src ok=0 why=no_shadow_mesh");
        }
        return "";
    }
    if (!fin_install())
        return "";
    const AbSk *sk = ab_skel(sm);
    if (!sk)
        return "";
    std::string out;
    std::lock_guard<std::mutex> g(g_abm);
    AbCap &C = g_abCap;
    if (C.mesh != sm.address() || !valid(C.ref))
    {
        ab_restore(C);
        C.mesh = sm.address();
        C.ref = sm;
        C.n = sk->n;
        C.sel = sk->sel;
        C.buf.assign((size_t)sk->n, ab::Tf{});
        C.tmp.assign((size_t)sk->n, ab::Tf{});
        C.at = C.hookAt = 0;
        C.bindAt = now;
        C.logAt = now - 8;
        C.cnt = C.miss = C.direct = C.dchg = C.sent = 0;
        g_abSrcCalls = 0;
        g_abSrc = C.mesh;
        uint8_t vbt = 255;
        x0::prop<uint8_t>(sm, "VisibilityBasedAnimTickOption", vbt);
        LOG(fmt("body.avbones_bind mesh=%s bones=%d vbt=%d leader=%d", nm(sm).c_str(), sk->n, (int)vbt,
                ab_leader_seh(C.mesh) ? 1 : 0));
    }
    if (now - C.hookAt > 1.0 && now - C.bindAt > 1.0)
    {
        if (FL("avbonesforce", 1) == 1)
        {
            uint8_t vbt = 255;
            if (x0::prop<uint8_t>(sm, "VisibilityBasedAnimTickOption", vbt) && vbt != 0)
            {
                bool ok = x0::prop_set<uint8_t>(sm, "VisibilityBasedAnimTickOption", (uint8_t)0);
                if (!C.forced)
                    C.vbt0 = vbt;
                C.forced = C.forced || ok;
                LOG(fmt("body.avbones_force_vbt ok=%d from=%d to=0", ok ? 1 : 0, (int)vbt));
            }
        }
        if (ab_cap_seh((uint8_t *)C.mesh, C.tmp.data(), C.n))
        {
            C.direct++;
            if (std::memcmp(C.tmp.data(), C.buf.data(), sizeof(ab::Tf) * (size_t)C.n) != 0)
            {
                C.dchg++;
                C.buf.swap(C.tmp);
            }
            C.at = now;
        }
        else
            C.miss++;
    }
    bool fresh = now - C.at <= 0.5;
    static uint8_t seq = 0;
    if (fresh)
        out = ab::encode(C.sel, ++seq, C.buf.data(), C.n);
    if (!out.empty())
        C.sent++;
    if (now - C.logAt > 10)
    {
        C.logAt = now;
        LOG(fmt("body.avbones_src_stat10 fresh=%d calls=%llu captures=%llu misses=%llu direct=%llu changed=%llu "
                "sent=%llu bones=%d b64_b=%d forced=%d",
                fresh ? 1 : 0, (unsigned long long)g_abSrcCalls.load(), (unsigned long long)C.cnt,
                (unsigned long long)C.miss, (unsigned long long)C.direct, (unsigned long long)C.dchg,
                (unsigned long long)C.sent, (int)C.sel.idx.size(), (int)out.size(), C.forced ? 1 : 0));
    }
    return out;
}

void ab_tick(Body &P)
{
    bool on = FL("avbones", 0) == 1;
    if (!on)
    {
        if (g_abOn.exchange(false))
        {
            std::lock_guard<std::mutex> g(g_abm);
            g_abRx.clear();
        }
        return;
    }
    g_abOn = true;
    g_abYaw = FL("avbonesyaw", 0);
    g_abDelay = FL("avbonesdelay", 0.25);
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    uint64_t a = mesh.address();
    auto s = rpart("AB");
    if (!s || s->empty())
        return;
    uint8_t seq;
    int cnt;
    uint32_t h;
    if (!ab::header(*s, seq, cnt, h))
        return;
    {
        std::lock_guard<std::mutex> g(g_abm);
        auto f = g_abRx.find(a);
        if (f != g_abRx.end() && f->second.seq == (int)seq)
            return;
    }
    if (!fin_install())
        return;
    const AbSk *sk = ab_skel(mesh);
    if (!sk)
        return;
    if (sk->sel.hash != h || (int)sk->sel.idx.size() != cnt)
    {
        if (g_abBadHash.insert(a).second)
            LOG(fmt("body.avbones_rx ok=0 why=skel_mismatch mesh=%s local_hash=%08x local_bones=%d rem_hash=%08x "
                    "rem_bones=%d",
                    nm(mesh).c_str(), (unsigned)sk->sel.hash, (int)sk->sel.idx.size(), (unsigned)h, cnt));
        return;
    }
    ab::Pose p;
    if (!ab::decode(*s, sk->sel, p))
        return;
    double now = x0::now();
    std::lock_guard<std::mutex> g(g_abm);
    for (auto it = g_abRx.begin(); it != g_abRx.end();)
    {
        if (it->first != a && now - it->second.last > 30)
            it = g_abRx.erase(it);
        else
            ++it;
    }
    bool fresh = g_abRx.find(a) == g_abRx.end();
    AbRx &R = g_abRx[a];
    if (fresh)
    {
        R.sel = sk->sel;
        R.par = sk->par;
        R.n = sk->n;
        R.logAt = now - 8;
    }
    if (R.seq == (int)seq)
        return;
    R.seq = seq;
    if (R.ring.empty() || now - R.last > 0.5)
    {
        R.ring.clear();
        R.first = now;
        LOG(fmt("body.avbones_rx_start view=%d mesh=%s bones=%d", g_cv, nm(mesh).c_str(), (int)R.sel.idx.size()));
    }
    R.last = now;
    p.at = now;
    R.ring.push_back(std::move(p));
    while (R.ring.size() > 8)
        R.ring.pop_front();
    R.pk++;
    if (now - R.logAt > 10)
    {
        R.logAt = now;
        LOG(fmt("body.avbones_rx_stat10 view=%d packets=%llu calls=%llu sampled=%llu applied=%llu", g_cv,
                (unsigned long long)R.pk, (unsigned long long)R.calls, (unsigned long long)R.hits,
                (unsigned long long)R.done));
    }
}

void pa_lean(Body &P, double now)
{
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    if (!P.lnFor.same(mesh))
    {
        P.lnFor = mesh;
        P.lnBase.reset();
        P.lnCur = 0;
        P.lnSet = 0;
        P.lnAt = 0;
    }
    int mode = (int)FL("palean", 1);
    int want = (!P.wd && (mode == 1 || mode == 2)) ? lg::mv_lean(lg::mv_parse(rpart("MV").value_or(""))) : 0;
    double deg = FL("paleandeg", 15);
    double dt = P.lnAt > 0 ? std::min(0.2, now - P.lnAt) : 0;
    P.lnAt = now;
    if (!P.lnBase)
    {
        if (want == 0)
            return;
        Rot b;
        if (!x0::prop<Rot>(mesh, "RelativeRotation", b))
            return;
        P.lnBase = lg::LRot{b.pitch, b.yaw, b.roll};
    }
    double cur = lg::lean_step(P.lnCur, want * deg, dt, deg * 5);
    P.lnCur = cur;
    if (want != P.lnWant)
    {
        P.lnWant = want;
        P.lnN++;
        if (P.lnN <= 50 || P.lnN % 50 == 0)
            LOG(fmt("body.lean_rx side=%s deg=%.1f base=%.1f,%.1f,%.1f count=%d",
                    want < 0   ? "left"
                    : want > 0 ? "right"
                               : "none",
                    want * deg, P.lnBase->p, P.lnBase->y, P.lnBase->r, P.lnN));
    }
    if (mode == 1)
    {
        if (P.lnSet != 0)
        {
            if (Call(mesh, L"K2_SetRelativeRotation")
                    .r(L"NewRotation", Rot{P.lnBase->p, P.lnBase->y, P.lnBase->r})
                    .b(L"bSweep", false)
                    .b(L"bTeleport", true)
                    .run())
                P.lnSet = 0;
        }
        if (cur != 0 && fin_install())
            ln_bind(P, mesh);
        ln_set(mesh.address(), cur);
        if (want != P.lnLogW)
        {
            P.lnLogW = want;
            LOG(fmt("body.lean_apply deg=%.1f done=%llu hits=%llu", cur, (unsigned long long)lnh().done.load(),
                    (unsigned long long)lnh().hits.load()));
        }
        return;
    }
    ln_set(mesh.address(), 0);
    if (std::fabs(cur - P.lnSet) < 0.05)
        return;
    lg::LRot q = cur == 0 ? *P.lnBase : lg::lean_rot(*P.lnBase, cur);
    if (Call(mesh, L"K2_SetRelativeRotation")
            .r(L"NewRotation", Rot{q.p, q.y, q.r})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run())
        P.lnSet = cur;
}
bool yaw_frame(const Body &P, double now)
{
    return FL("avframe", 0) == 1 && FL("avyawf", 0) > 0 && FL("nsmooth", 0) == 1 && now - P.hbAt <= 0.25;
}

void pup_move(Body &P, double vx, double vy, double speed, double now, const lg::RSnap &r)
{
    St &s = S();
    double mv = FL("pupmove", 0);
    bool vel = pm_vel(), clips = (mv == 2 || mv == 3);
    pup_anim(P);
    if (P.broken || !valid(P.pawn))
        return;
    Pm &Q = P.pm;
    if (!Q.on || !Q.pawn.same(P.pawn))
    {
        Q = Pm{};
        Q.on = true;
        Q.pawn = P.pawn;
        Ref ai0 = pm_ai(P);
        uint8_t b = 0;
        if (valid(ai0) && x0::prop<uint8_t>(ai0, "RootMotionMode", b))
            Q.rm0 = b;
        Ref cm0 = pref(P.pawn, "CharacterMovement");
        if (valid(cm0) && x0::prop<uint8_t>(cm0, "MovementMode", b))
            Q.mm0 = b;
        std::string n0 = x0::obj_name(P.pawn);
        if (n0.empty())
            n0 = "?";
        LOG(fmt("body.pupmove act=init actor=%s mode=%d vel=%d clips=%d rm_mode=%s mm=%s uid=%s", n0.c_str(), (int)mv,
                vel ? 1 : 0, clips ? 1 : 0, ostr(Q.rm0).c_str(), ostr(Q.mm0).c_str(), ostr(P.uid).c_str()));
    }
    Ref ai = pm_ai(P);
    if (valid(ai) && FL("pupmvrm", 1) == 1)
    {
        uint8_t rm = 0;
        bool got = x0::prop<uint8_t>(ai, "RootMotionMode", rm);
        if (!got || rm != 1)
        {
            bool ok = x0::prop_set<uint8_t>(ai, "RootMotionMode", (uint8_t)1);
            Q.rm++;
            if (Q.rm <= 3 || Q.rm % 50 == 0)
                LOG(fmt("body.pupmove_rm ok=%d from=%s to=1 count=%lld", ok ? 1 : 0, got ? lg::inum(rm).c_str() : "nil",
                        (long long)Q.rm));
        }
    }
    if (vel && !s.pmVelLog)
    {
        s.pmVelLog = true;
        LOG(fmt("body.pupmove_vel mode=%d fallback=mover", (int)mv));
    }
    const bool locked = whc_transform_locked(P, now);
    if (locked)
    {
        auto it = S().ns.k.find(pup_key(g_cv));
        if (it != S().ns.k.end() && valid(it->second.pmc))
            ns_stop(it->second);
        P.pmW.reset();
    }
    else
    {
        bool nsOn = ns_pup(P, &r, now);
        if (nsOn)
            P.pmW.reset();
        else
        {
            set_loc(P.pawn, Vec3{P.pos.x, P.pos.y, P.pos.z});
            P.pmW = P.pos;
        }
        if (!P.nsYaw && P.yaw && !yaw_frame(P, now) && !P.revAnim)
            set_yaw(P.pawn, *P.yaw);
    }
    pa_lean(P, now);
    if (P.revAnim)
    {
        pup_rev_tick(P, now);
        lad_hide(P, P.revAnim || (P.pda.ph != 0));
    }
    if (clips && valid(ai) && !P.wd && !P.sleepAnim && !P.revAnim)
    {
        if (FL("pupanim", 0) == 1)
            pa_clips(P, Q, ai, speed, vx, vy, r);
    }
    else if (Q.clip && !P.sleepAnim && !P.revAnim)
        pm_clip_stop(Q, ai);
}

bool pup_recycle(const char *why)
{
    Body &P = V().pup;
    if (!has(P.pawn))
        return false;
    pup_flash_clear(P);
    pup_pda_clear(P);
    pup_rev_stop(P);
    pup_wounded_iso(P, false);
    pup_mute_bark(P, false);
    std::string how = "already_invalid", name = "unknown";
    bool ok = true;
    double now = x0::now();
    tgt_pose_clear(V().tgt, "pup_recycle");
    if (valid(P.pawn) && (!P.path || sfull(P.pawn) == *P.path))
    {
        name = x0::obj_name(P.pawn);
        hide_actor(P.pawn, true);
        ok = false;
        if (P.uid && *P.uid > 0)
        {
            how = "destroy_model";
            ok = destroy_model(*P.uid);
        }
        if (!ok)
        {
            how = "destroy_actor";
            ok = destroy_actor(P.pawn);
        }
    }
    else if (!valid(P.pawn) && P.uid && *P.uid > 0 && valid(local_pawn()))
    {
        how = "destroy_model_offline";
        ok = destroy_model(*P.uid);
    }
    if (P.path)
        P.bad.insert(*P.path);
    LOG(fmt("body.pup_recycle ok=%d why=%s actor=%s how=%s", ok ? 1 : 0, lf_quote(why).c_str(), name.c_str(),
            how.c_str()));
    P.pawn.reset();
    P.path.reset();
    P.state.reset();
    P.hidden = false;
    P.closeHide = false;
    P.tgtNoColl = false;
    P.abpFor.reset();
    P.naFor.reset();
    P.uroFor.reset();
    P.uroMesh.reset();
    P.nullMeshAt.reset();
    P.uid.reset();
    P.wrlSlot.clear();
    P.wrlMon.reset();
    P.wd = false;
    P.wdOut = false;
    P.wdGod = false;
    P.wdPromptReady = false;
    P.wdHealed = false;
    P.wdBaseHoldSecs = 0.0;
    P.wdHealUntil = 0.0;
    P.whc.reset();
    P.sleepAnim = false;
    P.sleepFail = false;
    P.sleepMon.reset();
    P.pm = Pm{};
    P.pmW.reset();
    P.pos = lg::PupPos{};
    P.retryAt = now + 2;
    publish_keep_uids();
    return ok;
}
bool pfx_tick(Body &P, double speed, double now)
{
    if (!(P.pmW && valid(P.pawn)))
        return false;
    Vec3 A;
    if (!loc(P.pawn, A))
        return false;
    double f = std::sqrt((A.x - P.pmW->x) * (A.x - P.pmW->x) + (A.y - P.pmW->y) * (A.y - P.pmW->y));
    Pl &s = V();
    if (lg::pfx_tick(C, s.pfxH, s.pfxR, P.path, P.uid, f, A.x, A.y, A.z, speed, now) == lg::Pfx::recycle)
    {
        pup_recycle("pupfix");
        return true;
    }
    return false;
}

std::string lead_at(const std::string &part)
{
    auto in = [](char ch) { return ch == '/' || ch == '.' || ch == '@'; };
    size_t i = 0;
    while (i < part.size())
    {
        if (in(part[i]))
        {
            i++;
            continue;
        }
        size_t e = i;
        while (e < part.size() && !in(part[e]))
            e++;
        if (e < part.size() && part[e] == '@')
            return part.substr(i, e - i + 1);
        i = e;
    }
    return "?";
}

Vec3 rl_loc()
{
    bool t = FL("pwtrig", 1) == 1;
    return Vec3{FL("pwrlx", 7.15) + (t ? FL("pwtx", 2.5) : 0), FL("pwrly", 2.4) + (t ? FL("pwty", -1.3) : 0),
                FL("pwrlz", -1.8) + (t ? FL("pwtz", -0.6) : 0)};
}
Rot rl_rot()
{
    return Rot{FL("pwrlp", 2.4), FL("pwrlw", -0.9), FL("pwrlr", -168.2)};
}
void rl_set(Body &P, bool force)
{
    if (P.wcomps.empty() || !valid(P.wcomps[0]))
        return;
    const Ref &wc = P.wcomps[0];
    Vec3 l = rl_loc();
    Rot r = rl_rot();
    std::string key = fmt("%.2f,%.2f,%.2f,%.2f,%.2f,%.2f", l.x, l.y, l.z, r.pitch, r.yaw, r.roll);
    bool newBase = key != P.rlBaseKey;
    if (P.rlCan)
    {
        ro::Tf off{};
        Call g(wc, L"GetSocketTransform");
        g.n(L"InSocketName", L"jnt_offset").i(L"TransformSpace", 2);
        if (g.ok() && g.run() && g.rraw(&off, sizeof off))
        {
            ro::Loc gp;
            ro::r2q(r.pitch, r.yaw, r.roll, gp.q);
            gp.t[0] = l.x;
            gp.t[1] = l.y;
            gp.t[2] = l.z;
            ro::Loc c = ro::grip_cancel(gp, off);
            l = Vec3{c.t[0], c.t[1], c.t[2]};
            ro::q2r(c.q, r.pitch, r.yaw, r.roll);
        }
    }
    auto nd = [](double a, double b) { return std::fabs(a - b) < 0.01; };
    if (!force && !newBase && nd(l.x, P.rlLast.x) && nd(l.y, P.rlLast.y) && nd(l.z, P.rlLast.z) &&
        nd(r.pitch, P.rlLastR.pitch) && nd(r.yaw, P.rlLastR.yaw) && nd(r.roll, P.rlLastR.roll))
        return;
    Call(wc, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", l)
        .r(L"NewRotation", r)
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    P.rlLast = l;
    P.rlLastR = r;
    if (newBase)
    {
        P.rlBaseKey = key;
        LOG(fmt("body.pistol_off rel=%s cancel=%d", key.c_str(), P.rlCan ? 1 : 0));
    }
}
void rl_hand(Body &P)
{
    const Ref &wc = P.wcomps[0];
    if (wc.address() != P.wsComp)
    {
        P.wsComp = wc.address();
        P.wsHand = false;
    }
    std::string fam = P.wstr ? lg::pa_famc(C, *P.wstr) : (!P.pendFam.empty() ? P.pendFam : std::string("bh"));
    bool live = x0::now() < P.wrlUntil;
    bool stk = lg::w_rl_stock(C, live, fam);
    bool ar = !stk && lg::w_rl_ar(C, fam, live);
    bool want = !stk && (ar || (P.rlWant && fam == "pt" && FL("pwrlhand", 1) >= 1) ||
                         (lg::w_det_hand(C, P.det.has_value(), fam) && !P.roPt));
    if (want && P.wsHand && P.rlKeep && !ar)
        P.wsHand = false;
    if (want == P.wsHand && ar != P.rlKeep && want)
        P.wsHand = false;
    if (ar && want == P.wsHand)
        return;
    if (ar)
    {
        Ref mesh = pref(P.pawn, "Mesh");
        if (!valid(mesh))
            return;
        bool fresh = P.rlKT0 != P.wrlT0;
        std::wstring rw = L"jnt_r_weapon";
        bool ok = Call(wc, L"K2_AttachToComponent")
                      .o(L"Parent", mesh)
                      .n(L"SocketName", rw.c_str())
                      .i(L"LocationRule", fresh ? 1 : 2)
                      .i(L"RotationRule", fresh ? 1 : 2)
                      .i(L"ScaleRule", 1)
                      .b(L"bWeldSimulatedBodies", false)
                      .run();
        if (fresh)
        {
            Vec3 l{};
            Rot r{};
            if (x0::prop<Vec3>(wc, "RelativeLocation", l) && x0::prop<Rot>(wc, "RelativeRotation", r))
            {
                P.rlKL = l;
                P.rlKR = r;
                P.rlKT0 = P.wrlT0;
            }
        }
        else
            Call(wc, L"K2_SetRelativeLocationAndRotation")
                .v(L"NewLocation", P.rlKL)
                .r(L"NewRotation", P.rlKR)
                .b(L"bSweep", false)
                .b(L"bTeleport", true)
                .run();
        P.wsHand = true;
        P.rlKeep = true;
        LOG(fmt("body.rifle_hand ok=%d fresh=%d sock=jnt_r_weapon rel=%.1f,%.1f,%.1f rot=%.1f,%.1f,%.1f", ok ? 1 : 0,
                fresh ? 1 : 0, P.rlKL.x, P.rlKL.y, P.rlKL.z, P.rlKR.pitch, P.rlKR.yaw, P.rlKR.roll));
        return;
    }
    P.rlKeep = false;
    bool can = lg::w_rl_cancel(C, fam, want);
    if (can != P.rlCan)
    {
        P.rlCan = can;
        P.rlBaseKey.clear();
    }
    if (want && P.wsHand)
        rl_set(P, false);
    if (want == P.wsHand)
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    bool ok = attach(wc, mesh, want ? std::string("jnt_r_weapon") : P.wsock);
    if (want)
        rl_set(P, true);
    P.wsHand = want;
    Vec3 l = rl_loc();
    LOG(fmt("body.pistol_hand ok=%d sock=%s rel=%.1f,%.1f,%.1f", ok ? 1 : 0, want ? "jnt_r_weapon" : P.wsock.c_str(),
            l.x, l.y, l.z));
}

void pw_snap(Body &P)
{
    if (P.wcomps.empty() || !valid(P.wcomps[0]))
        return;
    P.wsnap = (P.wsnap == 0.001) ? 0 : 0.001;
    if (P.wsHand)
    {
        Vec3 l = P.rlKeep ? P.rlKL : rl_loc();
        l.x += P.wsnap;
        Call(P.wcomps[0], L"K2_SetRelativeLocationAndRotation")
            .v(L"NewLocation", l)
            .r(L"NewRotation", P.rlKeep ? P.rlKR : rl_rot())
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
    }
    else
        Call(P.wcomps[0], L"K2_SetRelativeLocation")
            .v(L"NewLocation", Vec3{P.wsnap, 0, 0})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
}

void tick_frame()
{
    bool snap = FL("pwsnap", 0) == 2;
    bool own = owns_avatar();
    double now = x0::now();
    int nv = multi() ? x0::kMaxClients : 1;
    static int lastDiagKey = -1;
    const int diagKey = (own ? 1 : 0) | ((snap ? 1 : 0) << 1) | (nv << 2);
    if (diagKey != lastDiagKey && nola::diag::enabled())
    {
        lastDiagKey = diagKey;
        nola::diag::note("P1|bodies|avatar", own ? "on" : "off", now, [&] {
            return fmt("body.avatar_mode mode=%s views=%d snap=%d", own ? "on" : "off", nv, snap ? 1 : 0);
        });
    }
    if (!own)
        return;
    for (int v = 0; v < nv; ++v)
    {
        CvScope cv(v);
        if (V().gone)
            continue;
        Body &P = V().pup;
        if (!snap && !(P.rlCan && P.wsHand && now < P.wrlUntil + FL("pwrlcant", 0.3)))
            continue;
        if (!body_ok(P))
            continue;
        if (snap)
            pw_snap(P);
        else
            rl_set(P, false);
    }
}

int mesh_kids_gate(uint64_t m, bool clear)
{
    __try
    {
        volatile uint8_t *g = reinterpret_cast<volatile uint8_t *>(m + 0xA3B);
        const uint8_t hi = *reinterpret_cast<volatile uint8_t *>(m + 0xA3A);
        if (hi & 0x80)
            return 2;
        if (!(*g & 1))
            return 0;
        if (clear)
            *g = (uint8_t)(*g & 0xFE);
        return 1;
    }
    __except (1)
    {
        return -1;
    }
}

void pup_kids(Body &P)
{
    if (FL("pupkids", 1) != 1 || !valid(P.pawn))
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh) || !x0::is_a(mesh, L"SkeletalMeshComponent"))
        return;
    int r = mesh_kids_gate(mesh.address(), true);
    if (P.kidMesh != mesh.address())
    {
        P.kidMesh = mesh.address();
        LOG(fmt("body.pupkids mesh=0x%llx gate_was=%d", (unsigned long long)mesh.address(), r));
    }
}

void bolt_place(Body &P)
{
    if (!P.wBolt || P.wcomps.empty() || !valid(P.wcomps[0]))
        return;
    Vec3 l{FL("pabx", 0), FL("paby", 0), FL("pabz", 0)};
    Rot r{FL("pabp", 0), FL("pabw", 0), FL("pabr", 0)};
    double s = FL("pabs", 1);
    const char *src = "pab";
    if (FL("pabarm", 1) == 1)
    {
        ro::Loc it;
        bool got = false;
        auto ci = g_roCap.find("bo");
        Ref pmesh = pref(P.pawn, "Mesh");
        auto si = valid(pmesh) ? g_roSk.find(pmesh.address()) : g_roSk.end();
        if (ci != g_roCap.end() && si != g_roSk.end() && !si->second.bad)
        {
            auto f = ci->second.find(si->second.k.idx("jnt_item"));
            if (f != ci->second.end())
            {
                it = f->second;
                got = true;
                src = "capture";
            }
        }
        if (!got)
            if (const ro::Row *rw = ro::row("bo", "jnt_item"))
            {
                for (int q = 0; q < 4; q++)
                    it.q[q] = rw->q[q];
                for (int q = 0; q < 3; q++)
                    it.t[q] = rw->t[q];
                got = true;
                src = "table";
            }
        if (got)
        {
            l = Vec3{it.t[0], it.t[1], it.t[2]};
            ro::q2r(it.q, r.pitch, r.yaw, r.roll);
        }
    }
    std::string key =
        fmt("%s:%d:%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f", src, g_roCapGen, l.x, l.y, l.z, r.pitch, r.yaw, r.roll, s);
    if (key == P.bKey)
        return;
    const Ref &wc = P.wcomps[0];
    Call(wc, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", l)
        .r(L"NewRotation", r)
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    Call(wc, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{s, s, s}).run();
    P.bKey = key;
    LOG(fmt("body.bolt_place sock=%s rel=%s", P.wsock.c_str(), key.c_str()));
}
void knife_place(Body &P)
{
    if (!P.wKnife || P.wcomps.empty() || !valid(P.wcomps[0]))
        return;
    Vec3 l{FL("pakx", 8.8), FL("paky", 0.7), FL("pakz", -5.04)};
    Rot r{FL("pakp", 10.77), FL("pakw", 23.71), FL("pakr", -152.91)};
    std::string key = fmt("k:%.2f,%.2f,%.2f,%.2f,%.2f,%.2f", l.x, l.y, l.z, r.pitch, r.yaw, r.roll);
    if (key == P.bKey)
        return;
    Call(P.wcomps[0], L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", l)
        .r(L"NewRotation", r)
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    P.bKey = key;
    LOG(fmt("body.knife_place sock=%s rel=%s", P.wsock.c_str(), key.c_str()));
}
void pup_gun(Body &P, const std::string &x1);
void pup_det(Body &P, const std::string &det);
void pup_art(Body &P, const std::string &spec);
bool rd_sock(const Ref &c, const char *s, Vec3 &v)
{
    std::wstring w = W(s);
    Call d(c, L"GetSocketLocation");
    d.n(L"InSocketName", w.c_str());
    return d.run() && d.rv(v);
}
static double rd_dist(const Vec3 &a, const Vec3 &b)
{
    double x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}
bool kick_rd(const Ref &pawn, Vec3 &ha, Vec3 &hh, Vec3 &f)
{
    Ref mesh = pref(pawn, "Mesh");
    Vec3 a, h, d;
    if (!(valid(mesh) && loc(pawn, a) && rd_sock(mesh, "jnt_r_hand", h) && rd_sock(mesh, "jnt_head", d)))
        return false;
    Call rc(mesh, L"GetSocketRotation");
    std::wstring w = W("jnt_r_hand");
    rc.n(L"InSocketName", w.c_str());
    Rot r;
    if (!(rc.run() && rc.rr(r)))
        return false;
    double p = nola::math::deg_to_rad(r.pitch), y = nola::math::deg_to_rad(r.yaw);
    ha = Vec3{h.x - a.x, h.y - a.y, h.z - a.z};
    hh = Vec3{h.x - d.x, h.y - d.y, h.z - d.z};
    f = Vec3{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
    return true;
}
void kick_step(KickD &K, const Ref &pawn, bool start, const char *who, const std::string &tag, double win)
{
    double now = x0::now();
    if (!start && K.until <= 0)
        return;
    Vec3 ha, hh, f;
    bool ok = valid(pawn) && kick_rd(pawn, ha, hh, f);
    if (K.until > 0 && (start || now > K.until))
    {
        LOG(fmt("body.kickdiag who=%s shot=%d tag=%s pashoot=%d ha_max_cm=%.2f hh_max_cm=%.2f ang_max=%.2f peak_s=%.3f "
                "samples=%d",
                who, K.n, tag.c_str(), (int)FL("pashoot", 1), K.mHA, K.mHH, K.mAng, K.tPk, K.s));
        K.until = 0;
    }
    if (start && ok)
    {
        K.n++;
        K.bHA = ha;
        K.bHH = hh;
        K.bF = f;
        K.mHA = K.mHH = K.mAng = K.tPk = 0;
        K.s = 0;
        K.t0 = now;
        K.until = now + win;
        return;
    }
    if (!ok || K.until <= 0)
        return;
    K.s++;
    double dha = rd_dist(ha, K.bHA), dhh = rd_dist(hh, K.bHH);
    double c = std::clamp(f.x * K.bF.x + f.y * K.bF.y + f.z * K.bF.z, -1.0, 1.0),
           ang = nola::math::rad_to_deg(std::acos(c));
    if (dhh > K.mHH)
        K.tPk = now - K.t0;
    K.mHA = std::max(K.mHA, dha);
    K.mHH = std::max(K.mHH, dhh);
    K.mAng = std::max(K.mAng, ang);
}
Ref g_kN;
double g_kNAt = 0, g_kNPos = -1;
bool g_kNSh = false;
KickD g_kND;
std::string g_kNTag;
void npc_diag()
{
    if (FL("pashdiagn", 0) != 1)
        return;
    double now = x0::now();
    if (now - g_kNAt > 2 || !valid(g_kN))
    {
        g_kNAt = now;
        Ref lp = local_pawn();
        Vec3 me;
        Ref best;
        double bd = FL("pashdiagnr", 40) * 100;
        if (loc(lp, me))
            for (const Ref &o : x0::all_of(L"BP_AI_Human_C"))
            {
                Vec3 q;
                if (!valid(o) || is_body(o) || loot_body(o) || !loc(o, q))
                    continue;
                double dd = rd_dist(q, me);
                if (dd < bd)
                {
                    bd = dd;
                    best = o;
                }
            }
        if (valid(best) && !best.same(g_kN))
            LOG(fmt("body.kickdiag_ref npc=%s dist_cm=%.0f", x0::obj_name(best).c_str(), bd));
        if (valid(best))
            x0::prop_set<float>(best, "CustomTimeDilation", (float)FL("pashdiagnd", 1));
        if (!best.same(g_kN))
        {
            g_kNSh = false;
            g_kNPos = -1;
            g_kND = KickD{};
        }
        g_kN = best;
    }
    if (!valid(g_kN))
        return;
    Ref ai = ocall(pref(g_kN, "Mesh"), L"GetAnimInstance");
    bool start = false;
    if (valid(ai))
    {
        Call mc(ai, L"GetCurrentActiveMontage");
        Ref m = mc.run() ? mc.ro() : Ref{};
        std::string mn = valid(m) ? x0::obj_name(m) : std::string();
        bool sh = mn.find("shoot") != std::string::npos;
        double pos = -1;
        if (sh)
        {
            Call pc(ai, L"Montage_GetPosition");
            pc.o(L"Montage", m);
            if (pc.run())
                pos = pc.rf();
            if (!g_kNSh || pos + 1e-3 < g_kNPos)
            {
                start = true;
                g_kNTag = mn;
            }
        }
        g_kNSh = sh;
        g_kNPos = pos;
    }
    kick_step(g_kND, g_kN, start, "npc", g_kNTag, FL("pashdiagt", 0.45) / std::max(0.05, FL("pashdiagnd", 1)));
}
void sh_diag(Body &P, bool start)
{
    if (FL("pashdiag", 0) != 1)
        return;
    npc_diag();
    kick_step(P.shd, P.pawn, start, "puppet", P.wskel, FL("pashdiagt", 0.45));
}
void rl_diag(Body &P)
{
    double now = x0::now();
    if (FL("pwrldiag", 0) != 1 || P.wcomps.empty() || !valid(P.wcomps[0]) || now > P.wrlUntil + 0.3 || now < P.rdAt)
        return;
    P.rdAt = now + FL("pwrldiagdt", 0.12);
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    const Ref &wc = P.wcomps[0];
    Vec3 br, bl, gr, gl, bw, go;
    bool ok = rd_sock(mesh, "jnt_r_hand", br) && rd_sock(mesh, "jnt_l_hand", bl) && rd_sock(wc, "jnt_r_hand", gr) &&
              rd_sock(wc, "jnt_l_hand", gl);
    rd_sock(mesh, "jnt_weapon", bw);
    rd_sock(wc, "jnt_offset", go);
    std::string mg;
    std::vector<Ref> all(P.wcomps.begin() + 1, P.wcomps.end());
    for (size_t i = 0; i < all.size() && mg.size() < 900; i++)
    {
        const Ref &sc = all[i];
        if (!valid(sc))
            continue;
        Call ks(sc, L"GetAttachSocketName");
        std::string sn = ks.run() ? ks.rn() : std::string();
        if (sn.find("magaz") == std::string::npos && sn.find("clip") == std::string::npos &&
            sn.find("belt") == std::string::npos && sn.find("shell") == std::string::npos &&
            sn.find("bullet") == std::string::npos)
            continue;
        Vec3 cl{}, sl{};
        Call g(sc, L"K2_GetComponentLocation");
        if (!(g.run() && g.rv(cl)) || !rd_sock(wc, sn.c_str(), sl))
            continue;
        bool vis = false;
        bcall(sc, L"IsVisible", vis);
        mg += fmt(" %s_follow=%.1f %s_handl=%.1f %s_vis=%d", sn.c_str(), rd_dist(cl, sl), sn.c_str(), rd_dist(cl, bl),
                  sn.c_str(), vis ? 1 : 0);
    }
    int gate = x0::is_a(wc, L"SkeletalMeshComponent") ? mesh_kids_gate(wc.address(), false) : -2;
    LOG(fmt("body.rrdiag ok=%d dt_s=%.2f n=%d dr_cm=%.1f dl_cm=%.1f hands_cm=%.1f wpn_cm=%.1f off_cm=%.1f gate=%d%s",
            ok ? 1 : 0, now - P.wrlT0, P.rdN++, rd_dist(br, gr), rd_dist(bl, gl), rd_dist(br, bl), rd_dist(bw, go),
            rd_dist(go, br), gate, mg.c_str()));
}
static bool rl_ammo_part(const std::string &path)
{
    return path.find("bullet") != std::string::npos && path.find("shell") == std::string::npos;
}
void rl_ammo(Body &P)
{
    double now = x0::now();
    bool live = now < P.wrlUntil && !P.wcomps.empty() && valid(P.wcomps[0]);
    std::string fam = P.wstr ? lg::pa_famc(C, *P.wstr) : (!P.pendFam.empty() ? P.pendFam : std::string("bh"));
    bool rifle = live && !fam.empty() && fam != "pt";
    bool wantAmmo = rifle && FL("pwrlammo", 0) == 1 && FL("pupammo", 1) == 1;
    if (wantAmmo != P.rlAmmo)
    {
        int n = 0;
        for (size_t i = 1; i < P.wcomps.size(); i++)
        {
            const Ref &sc = P.wcomps[i];
            if (!valid(sc))
                continue;
            Ref sm = pref(sc, "StaticMesh");
            if (!valid(sm) || !rl_ammo_part(sfull(sm)))
                continue;
            Call(sc, L"SetVisibility").b(L"bNewVisibility", wantAmmo).b(L"bPropagateToChildren", false).run();
            n++;
        }
        P.rlAmmo = wantAmmo;
        if (n)
            LOG(fmt("body.reload_ammo vis=%d parts=%d", wantAmmo ? 1 : 0, n));
    }
}
void pup_weapon(Body &P)
{
    pup_kids(P);
    if (!P.wcomps.empty() && valid(P.wcomps[0]))
        rl_hand(P);
    rl_ammo(P);
    rl_diag(P);
    bolt_place(P);
    knife_place(P);
    if (FL("pwsnap", 0) == 1)
        pw_snap(P);
    std::string x1;
    x0::rpart("@W", x1, g_cv);
    size_t h = x1.find('#');
    if (h != std::string::npos)
        x1 = x1.substr(0, h);
    std::string wHash, wFam;
    if (lg::w2_parse(x1, wHash, wFam))
    {
        P.pendFam = wFam;
        std::string t;
        x1 = x0::look_get(wHash, t) ? t : std::string();
        if (!x1.empty())
            P.pendFam.clear();
    }
    else if (x1.compare(0, 3, "W1~") == 0)
    {
        P.pendFam.clear();
    }
    if (FL("pupweapon", 1) != 1)
    {
        x1 = "W1~~";
        P.pendFam.clear();
    }
    if (x1.empty() || (P.wstr && x1 == *P.wstr))
        return;
    double wnow = x0::now();
    bool wlive = wnow < P.wrlUntil;
    if (P.wstr && lg::wrl_hold(C, *P.wstr, x1, wlive))
        return;
    if (wlive && !(P.wstr && lg::w_same_part(*P.wstr, x1)))
        P.wrlUntil = 0;
    if (P.wstr)
    {
        if (auto e = lg::pa_equip_swap(C, *P.wstr, x1))
        {
            P.eqSt = e;
            P.eqUntil = x0::now() + FL("paeqt", 0.8);
            LOG(fmt("body.wpn_swap from=%s to=%s state=%s", lg::pa_famc(C, *P.wstr).c_str(), lg::pa_famc(C, x1).c_str(),
                    P.eqSt->c_str()));
        }
    }
    P.wstr = x1;
    for (auto it = P.wcomps.rbegin(); it != P.wcomps.rend(); ++it)
        if (valid(*it))
            destroy_comp_item(*it);
    P.wcomps.clear();
    P.wHidSeen = 0;
    P.rlAmmo = false;
    std::string art;
    bool hasArt = lg::w_art(x1, art) && FL("paart", 1) == 1;
    if (hasArt)
        P.art = art;
    else
        P.art.reset();
    std::string det;
    bool hasDet = lg::w_det(x1, det) && FL("padet", 1) == 1;
    if (hasDet && !hasArt)
        P.det = det;
    else
        P.det.reset();
    pup_gun(P, x1);
    if (wnow < P.wrlUntil)
        wrl_play(P, wnow - P.wrlT0);
    if (hasArt)
        pup_art(P, art);
    else if (hasDet)
        pup_det(P, det);
    // A weapon rebuilt while the peer is downed must not flash beside the fallen body.
    pup_wpn_vis(P, wnow);
}

void pup_art(Body &P, const std::string &spec)
{
    lg::ArtVis vis = lg::art_decode(spec);
    if (vis.meshes.empty() && vis.vfx.empty())
        return;
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    std::string sock = FS("paartsock");
    if (sock.empty() || sock == "nil")
        sock = "jnt_item";
    bool hasSock = false;
    {
        std::wstring ws = W(sock);
        Call d(mesh, L"DoesSocketExist");
        d.n(L"InSocketName", ws.c_str());
        if (d.run())
            hasSock = d.rb();
    }
    Ref root = add_comp(P.pawn, L"/Script/Engine.SceneComponent", true);
    if (!valid(root))
    {
        LOG("body.puppet_art ok=0 why=add_comp_failed");
        return;
    }
    attach(root, mesh, sock);
    Call(root, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", Vec3{FL("paartx", 0), FL("paarty", 0), FL("paartz", 0)})
        .r(L"NewRotation", Rot{FL("paartp", 0), FL("paartw", 0), FL("paartr", 0)})
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    P.wcomps.push_back(root);
    int nMesh = 0, nVfx = 0;
    for (const lg::ArtMesh &m : vis.meshes)
    {
        Ref ma = asset(m.path);
        if (!valid(ma))
            continue;
        Ref sc = add_comp(
            P.pawn, m.skel ? L"/Script/Engine.PoseableMeshComponent" : L"/Script/Engine.StaticMeshComponent", true);
        if (!valid(sc))
            continue;
        if (m.skel)
            Call(sc, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", ma).b(L"bReinitPose", true).run();
        else
            Call(sc, L"SetStaticMesh").o(L"NewMesh", ma).run();
        Call(sc, L"SetCollisionEnabled").i(L"NewType", 0).run();
        Call(sc, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run();
        for (size_t i = 0; i < m.mats.size(); ++i)
        {
            if (m.mats[i].empty())
                continue;
            Ref mat = asset(m.mats[i]);
            if (valid(mat))
                Call(sc, L"SetMaterial").i(L"ElementIndex", (int64_t)i).o(L"Material", mat).run();
        }
        attach(sc, root, "None");
        Call(sc, L"K2_SetRelativeLocationAndRotation")
            .v(L"NewLocation", Vec3{m.tx, m.ty, m.tz})
            .r(L"NewRotation", Rot{m.rp, m.ry, m.rr})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
        Call(sc, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{m.sx, m.sy, m.sz}).run();
        P.wcomps.push_back(sc);
        nMesh++;
    }
    if (!vis.vfx.empty())
    {
        Ref nfl = x0::find_path(L"/Script/Niagara.Default__NiagaraFunctionLibrary");
        if (valid(nfl))
        {
            for (const lg::ArtVfx &v : vis.vfx)
            {
                Ref sys = asset(v.path);
                if (!valid(sys))
                    continue;
                Call sp(nfl, L"SpawnSystemAttached");
                sp.o(L"SystemTemplate", sys)
                    .o(L"AttachToComponent", root)
                    .n(L"AttachPointName", L"None")
                    .v(L"Location", Vec3{v.tx, v.ty, v.tz})
                    .r(L"Rotation", Rot{v.rp, v.ry, v.rr})
                    .i(L"LocationType", 0)
                    .b(L"bAutoDestroy", false)
                    .b(L"bAutoActivate", true)
                    .i(L"PoolingMethod", 0)
                    .b(L"bPreCullCheck", true);
                Ref nc = sp.run() ? sp.ro() : Ref{};
                if (valid(nc))
                {
                    Call(nc, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{v.sx, v.sy, v.sz}).run();
                    P.wcomps.push_back(nc);
                    nVfx++;
                }
            }
        }
    }
    LOG(fmt("body.puppet_art ok=1 meshes=%d vfx=%d sock=%s sock_exists=%d", nMesh, nVfx, lf_quote(sock).c_str(),
            hasSock ? 1 : 0));
}

void pup_det(Body &P, const std::string &det)
{
    std::string path = det.empty() ? std::string(lg::kDetDef) : det;
    Ref da = asset(path);
    if (!valid(da))
    {
        LOG("body.puppet_det ok=0 why=no_mesh path=" + lf_quote(path));
        return;
    }
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    std::string sock = FS("padetsock");
    if (sock.empty() || sock == "nil")
        sock = "jnt_item";
    bool hasSock = false;
    {
        std::wstring ws = W(sock);
        Call d(mesh, L"DoesSocketExist");
        d.n(L"InSocketName", ws.c_str());
        if (d.run())
            hasSock = d.rb();
    }
    Ref dc = add_comp(P.pawn, L"/Script/Engine.PoseableMeshComponent", true);
    if (!valid(dc))
    {
        LOG("body.puppet_det ok=0 why=add_comp_failed");
        return;
    }
    Call(dc, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", da).b(L"bReinitPose", true).run();
    attach(dc, mesh, sock);
    Call(dc, L"K2_SetRelativeLocationAndRotation")
        .v(L"NewLocation", Vec3{FL("padetx", 0), FL("padety", 0), FL("padetz", 0)})
        .r(L"NewRotation", Rot{FL("padetp", 0), FL("padetw", 0), FL("padetr", 0)})
        .b(L"bSweep", false)
        .b(L"bTeleport", true)
        .run();
    P.wcomps.push_back(dc);
    LOG(fmt("body.puppet_det ok=1 mesh=%s model=%s sock=%s sock_exists=%d", leaf_dot(path).c_str(),
            lg::det_model(path).c_str(), sock.c_str(), hasSock ? 1 : 0));
}

void pup_gun(Body &P, const std::string &x1)
{
    std::string part, statics;
    P.wBolt = false;
    P.wKnife = false;
    if (!lg::w1_split(x1, part, statics) || part.empty())
    {
        LOG("body.puppet_wpn mesh=none");
        return;
    }
    lg::WPart wp = lg::w_part(part);
    if (!wp.ok)
        return;
    Ref wa = asset(wp.pth);
    if (!valid(wa))
    {
        LOG("body.puppet_wpn ok=0 why=no_mesh path=" + lf_quote(wp.pth));
        return;
    }
    Ref mesh = pref(P.pawn, "Mesh");
    if (!valid(mesh))
        return;
    std::string sock = lg::w_sock(C, wp.pth, wp.psock);
    bool hasSock = false;
    {
        std::wstring ws = W(sock);
        Call d(mesh, L"DoesSocketExist");
        d.n(L"InSocketName", ws.c_str());
        if (d.run())
            hasSock = d.rb();
    }
    std::wstring wcls = W(lg::w_cls(C));
    Ref wc = add_comp(P.pawn, wcls.c_str(), true);
    if (!valid(wc))
    {
        LOG("body.puppet_wpn ok=0 why=add_comp_failed");
        return;
    }
    Call(wc, L"SetSkinnedAssetAndUpdate").o(L"NewMesh", wa).b(L"bReinitPose", true).run();
    Ref wsk = ocall(wa, L"GetSkeleton");
    P.wskel = valid(wsk) ? x0::obj_name(wsk) : std::string();
    if (x0::is_a(wc, L"SkeletalMeshComponent"))
    {
        Call(wc, L"SetCollisionEnabled").i(L"NewType", 0).run();
        x0::prop_set<uint8_t>(wc, "VisibilityBasedAnimTickOption", (uint8_t)0);
        x0::prop_set<bool>(wc, "bPauseAnims", false);
        if (!(x0::now() < P.wrlUntil))
        {
            const char *posePath = lg::w_pose_clip(P.wskel);
            Ref sq = posePath ? seq_asset(posePath) : Ref{};
            if (valid(sq) && Call(wc, L"PlayAnimation").o(L"NewAnimToPlay", sq).b(L"bLooping", false).run())
            {
                Call(wc, L"SetPosition").f(L"InPos", 0.0f).b(L"bFireNotifies", false).run();
                Call(wc, L"SetPlayRate").f(L"Rate", 0.0f).run();
            }
        }
    }
    attach(wc, mesh, sock);
    P.wBolt = lg::w_bolt(C, wp.pth);
    P.wKnife = lg::w_knife(C, wp.pth);
    P.bKey.clear();
    P.wcomps.push_back(wc);
    P.wsock = sock;
    bolt_place(P);
    knife_place(P);
    P.wsComp = wc.address();
    P.wsHand = false;
    std::map<std::string, Ref> byName;
    byName[wp.pname] = wc;
    int ns = 0;
    std::vector<std::string> pend = lg::split_nonempty(statics, '|');
    for (int round = 0; round < 5; round++)
    {
        std::vector<std::string> rest;
        for (const std::string &ent : pend)
        {
            lg::WStatic sd = lg::w_static(ent);
            if (sd.ok && byName.count(sd.par))
            {
                Ref sa = asset(sd.path);
                if (!valid(sa))
                    continue;
                if (sd.v.size() < 9)
                    continue;
                bool allv = true;
                for (int i = 0; i < 9; i++)
                    if (!sd.v[i])
                        allv = false;
                if (!allv)
                    continue;
                Ref sc = add_comp(P.pawn, L"/Script/Engine.StaticMeshComponent", true);
                if (!valid(sc))
                    continue;
                Call(sc, L"SetStaticMesh").o(L"NewMesh", sa).run();
                Call(sc, L"SetCollisionEnabled").i(L"NewType", 0).run();
                attach(sc, byName[sd.par], sd.sock);
                auto &v = sd.v;
                Call(sc, L"K2_SetRelativeLocationAndRotation")
                    .v(L"NewLocation", Vec3{*v[0], *v[1], *v[2]})
                    .r(L"NewRotation", Rot{*v[3], *v[4], *v[5]})
                    .b(L"bSweep", false)
                    .b(L"bTeleport", true)
                    .run();
                Call(sc, L"SetRelativeScale3D").v(L"NewScale3D", Vec3{*v[6], *v[7], *v[8]}).run();
                if (FL("pupammo", 1) == 1 &&
                    (sd.path.find("bullet") != std::string::npos || sd.path.find("shell") != std::string::npos))
                    Call(sc, L"SetVisibility").b(L"bNewVisibility", false).b(L"bPropagateToChildren", false).run();
                byName[sd.nm] = sc;
                ns++;
                P.wcomps.push_back(sc);
            }
            else if (sd.ok)
                rest.push_back(ent);
        }
        pend = rest;
        if (pend.empty())
            break;
    }
    LOG(fmt("body.puppet_wpn ok=1 mesh=%s sock=%s sock_exists=%d statics=%d orphans=%d cls=%s skel=%s reload=%d",
            leaf_dot(wp.pth).c_str(), sock.c_str(), hasSock ? 1 : 0, ns, (int)pend.size(),
            lg::leaf_of(lg::w_cls(C), '.').c_str(), P.wskel.c_str(), lg::wrl_ent(P.wskel) != nullptr ? 1 : 0));
    rl_hand(P);
}

int wd_state(const Ref &pawn)
{
    Call c(pawn, L"GetWoundedState_BP");
    return c.run() ? (int)c.ri() : -1;
}
bool pup_god(Body &P, bool on)
{
    if (!P.uid)
    {
        P.uid = guid_of(P.pawn);
        if (P.uid)
            publish_keep_uids();
    }
    Ref b = x0::first_of(L"CustomConsoleManagerBuild");
    bool ok = P.uid && valid(b) &&
              Call(b, L"XSetEntityUnkillableByUID").i(L"EntityUID", *P.uid).b(L"bGodModeState", on).run();
    if (ok)
        P.wdGod = on;
    return ok;
}
float pup_hp(const Ref &pawn)
{
    float f = -1;
    fcall(pawn, L"GetHP", f);
    return f;
}
void pup_down(Body &P, bool down, const char *why, double now)
{
    if (!P.wdFor.same(P.pawn))
    {
        P.wdFor = P.pawn;
        P.wd = P.wdOut = P.wdGod = P.wdPromptReady = P.wdHealed = false;
        P.wdBadSince = 0;
        P.wdBaseHoldSecs = 0.0;
        P.wdHealUntil = 0.0;
        P.whc.reset();
        pup_mute_bark(P, false);
        P.wdTry = 0;
        P.wdNext = P.wdLogAt = 0;
        if (valid(P.pawn) && !down)
        {
            int st = wd_state(P.pawn);
            if (st > 0 && st != 3)
            {
                P.wdOut = true;
                P.wdAt = 0;
                double mh = 0;
                bool hpOk = max_hp(P.pawn, mh) && Call(P.pawn, L"ForceSetHP").i(L"HP", (int64_t)mh).run();
                LOG(fmt("body.puppet_wake_adopted ok=%d state=%d hp=%.0f", hpOk ? 1 : 0, st, mh));
            }
        }
    }
    if (!valid(P.pawn))
        return;
    bool want = down && FL("downanim", 1) == 1;
    if (want && !P.wd)
    {
        if (now < P.wdNext)
            return;
        if (wd_state(P.pawn) == 3)
        {
            P.wdNext = now + 0.35; // wake-up still running: FallWounded would be ignored
            return;
        }
        int ty = (int)FL("downanimtype", 2);
        bool god = pup_god(P, true);
        bool ok = Call(P.pawn, L"FallWounded").i(L"NewWoundedType", ty).run();
        const int stAfter = ok ? wd_state(P.pawn) : -1;
        if (ok && stAfter != 1 && stAfter != 2)
        {
            if (now >= P.wdLogAt)
            {
                P.wdLogAt = now + 2.0;
                LOG(fmt("body.puppet_fall ok=0 why=state_ignored type=%d state=%d hp=%.0f uid=%s", ty, stAfter,
                        pup_hp(P.pawn), ostr(P.uid).c_str()));
            }
            if (god)
                pup_god(P, false);
            P.wdNext = now + 0.5;
            return;
        }
        if (!ok)
        {
            if (god)
                pup_god(P, false);
            P.wdNext = now + 0.5;
            if (now >= P.wdLogAt)
            {
                P.wdLogAt = now + 2.0;
                LOG(fmt("body.puppet_fall ok=0 type=%d state=%d hp=%.0f uid=%s", ty, wd_state(P.pawn), pup_hp(P.pawn),
                        ostr(P.uid).c_str()));
            }
            return;
        }
        P.wdNext = 0;
        P.wd = true;
        P.wdBadSince = 0;
        P.wdOut = false;
        P.wdHealed = false;
        P.wdHealUntil = 0.0;
        if (P.pm.clip)
            pm_clip_stop(P.pm, pm_ai(P));
        if (FL("reviveitem", 1) == 1 && FL("revnative", 1) == 1)
            pup_wounded_iso(P, true);
        LOG(fmt("body.puppet_fall ok=1 type=%d state=%d hp=%.0f god=%d uid=%s prompt=%d", ty, wd_state(P.pawn),
                pup_hp(P.pawn), god ? 1 : 0, ostr(P.uid).c_str(), P.wdPromptReady ? 1 : 0));
        lg::wd_arm(P.ww, now);
        P.wwAt = now + 0.5;
        return;
    }
    if (want && P.wd)
    {
        if (!P.wdHealed)
        {
            const int st = wd_state(P.pawn);
            if (lg::wd_stuck(P.wdBadSince, st, now))
            {
                P.wd = false;
                pup_wounded_iso(P, false);
                if (P.wdGod)
                    pup_god(P, false);
                P.wdNext = now + 0.5;
                LOG(fmt("body.puppet_down_recover state=%d hp=%.0f uid=%s", st, pup_hp(P.pawn), ostr(P.uid).c_str()));
                return;
            }
        }
        const bool wantIso = !P.wdHealed && FL("reviveitem", 1) == 1 && FL("revnative", 1) == 1;
        if (wantIso && !P.wdPromptReady)
            pup_wounded_iso(P, true);
        else if (!wantIso && P.wdPromptReady)
            pup_wounded_iso(P, false);
        else if (P.wdPromptReady && valid(P.whc))
            whc_apply_hold(P, P.whc);
        if (FL("downwatch", 1) == 1 && now >= P.wwAt)
        {
            P.wwAt = now + 0.5;
            std::string m = lg::wd_watch(P.ww, wd_state(P.pawn), pup_hp(P.pawn), now, 35);
            if (!m.empty())
                LOG(m);
        }
        return;
    }
    if (!want && P.wd)
    {
        P.wd = false;
        P.wdOut = true;
        P.wdTry = 0;
        P.wdAt = 0;
        P.wdNext = P.wdLogAt = 0;
        pup_wounded_iso(P, false);
        double mh = 0;
        bool hpOk = max_hp(P.pawn, mh) && Call(P.pawn, L"ForceSetHP").i(L"HP", (int64_t)mh).run();
        bool god = P.wdGod ? pup_god(P, false) : true;
        LOG(fmt("body.puppet_down_end why=%s hp=%.0f hp_ok=%d god_off_ok=%d heal=%d", lf_quote(why).c_str(), mh,
                hpOk ? 1 : 0, god ? 1 : 0, P.wdHealed ? 1 : 0));
    }
    if (!P.wdOut)
    {
        if (P.wdHealed && now >= P.wdHealUntil)
        {
            P.wdHealed = false;
            pup_mute_bark(P, false);
        }
        return;
    }
    if (now < P.wdAt)
        return;
    int st = wd_state(P.pawn);
    if (st == 0 || st == 3 || st < 0 || P.wdTry >= 10 || (P.wdHealed && st == 2 && now >= P.wdHealUntil))
    {
        P.wdOut = false;
        if (now >= P.wdHealUntil)
        {
            P.wdHealed = false;
            pup_mute_bark(P, false);
        }
        LOG(fmt("body.puppet_wake_done state=%d tries=%d", st, P.wdTry));
        return;
    }
    if (P.wdHealed && st != 1)
    {
        P.wdAt = now + 0.25;
        return;
    }
    bool ok = Call(P.pawn, L"WakeUpWounded").b(L"bHeal", P.wdHealed).run();
    P.wdTry++;
    P.wdAt = now + 0.5;
    LOG(fmt("body.puppet_wake_try ok=%d prev_state=%d try=%d heal=%d", ok ? 1 : 0, st, P.wdTry, P.wdHealed ? 1 : 0));
}

constexpr double kSleepMaxSpeed = 50.0; // cm/s: a moving/sprinting peer is never asleep in bed

void pup_sleep(Body &P, bool want, double speed = 0.0)
{
    if (speed > kSleepMaxSpeed)
        want = false;
    if (!want)
    {
        P.sleepFail = false;
        if (!P.sleepAnim)
            return;
        if (valid(P.pawn))
        {
            Ref ai = pm_ai(P);
            if (valid(ai) && valid(P.sleepMon))
                Call(ai, L"Montage_Stop").f(L"InBlendOutTime", 0.25f).o(L"Montage", P.sleepMon).run();
        }
        P.pm.clip.reset();
        P.pm.mon.reset();
        P.pm.clipAI = 0;
        P.sleepAnim = false;
        P.sleepMon.reset();
        LOG("body.puppet_sleep act=stop");
        return;
    }
    if (!valid(P.pawn))
        return;
    Ref ai = pm_ai(P);
    if (!valid(ai))
        return;
    if (P.sleepAnim && valid(P.sleepMon))
    {
        Call isP(ai, L"Montage_IsPlaying");
        isP.o(L"Montage", P.sleepMon);
        if (isP.run() && isP.rb())
            return;
    }
    static constexpr std::string_view kSleepMon =
        "/Game/_STALKER2/Animations/Characters/AnimSequences/bh/contextual/lie_bed/MG_tp_bs.MG_tp_bs";
    Ref mon = valid(P.sleepMon) ? P.sleepMon : seq_asset(kSleepMon);
    bool ok = false;
    if (valid(mon))
    {
        Call play(ai, L"Montage_Play");
        play.o(L"MontageToPlay", mon)
            .f(L"InPlayRate", 1.0f)
            .i(L"ReturnValueType", 0)
            .f(L"InTimeToStartMontageAt", 0.0f)
            .b(L"bStopAllMontages", true);
        ok = play.run() && play.rf() > 0.0f;
        if (ok)
        {
            Call(ai, L"Montage_JumpToSection").n(L"SectionName", L"idle_a").o(L"Montage", mon).run();
            P.sleepMon = mon;
            P.pm.clip.reset();
            P.pm.mon.reset();
            P.pm.clipAI = 0;
        }
    }
    if (ok)
    {
        if (!P.sleepAnim)
            LOG("body.puppet_sleep act=start ok=1");
        P.sleepAnim = true;
        P.sleepFail = false;
    }
    else if (!P.sleepFail)
    {
        LOG("body.puppet_sleep act=start ok=0");
        P.sleepFail = true;
    }
}

std::optional<double> vz_trace(double x, double y, double z0, double z1)
{
    Ref ksl = x0::find_path(L"/Script/Engine.Default__KismetSystemLibrary");
    Ref w = x0::world();
    if (!valid(ksl) || !valid(w))
        return std::nullopt;
    std::vector<void *> skip;
    Ref lp = local_pawn();
    if (valid(lp))
        skip.push_back(lp.get());
    for (const Pl &p : S().pl)
    {
        if (valid(p.tgt.pawn))
            skip.push_back(p.tgt.pawn.get());
        if (valid(p.pup.pawn))
            skip.push_back(p.pup.pawn.get());
    }
    struct Arr
    {
        void *d;
        int32_t n, m;
    } ign{skip.empty() ? nullptr : skip.data(), static_cast<int32_t>(skip.size()), static_cast<int32_t>(skip.size())};
    Call c(ksl, L"LineTraceSingle");
    c.o(L"WorldContextObject", w)
        .v(L"Start", Vec3{x, y, z0})
        .v(L"End", Vec3{x, y, z1})
        .i(L"TraceChannel", 0)
        .b(L"bTraceComplex", false)
        .raw(L"ActorsToIgnore", &ign, static_cast<int>(sizeof ign))
        .i(L"DrawDebugType", 0)
        .b(L"bIgnoreSelf", true)
        .f(L"DrawTime", 0.0f);
    if (!c.run() || !c.rb())
        return std::nullopt;
    Vec3 ip;
    if (!c.rv(ip, L"OutHit.ImpactPoint"))
        return std::nullopt;
    return ip.z;
}

void vz_set(Body &P, double nc)
{
    if (nc != P.vzCur && valid(P.vzMesh))
        Call(P.vzMesh, L"K2_SetRelativeLocation")
            .v(L"NewLocation", Vec3{P.vzBase.x, P.vzBase.y, P.vzBase.z + nc})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
    P.vzCur = nc;
}

void vz_begin(Body &P, double now)
{
    Ref mesh = pref(P.pawn, "Mesh");
    Vec3 A;
    Rot R;
    if (!valid(mesh) || !loc(P.pawn, A) || !rot(P.pawn, R))
        return;
    if (!P.vzMesh.same(mesh) || P.vzCur == 0)
    {
        Vec3 b;
        if (!x0::prop<Vec3>(mesh, "RelativeLocation", b))
            return;
        P.vzMesh = mesh;
        P.vzBase = b;
        P.vzCur = 0;
    }
    Ref cap = pref(P.pawn, "CapsuleComponent");
    float h = 0;
    P.vzHh = (valid(cap) && fcall(cap, L"GetScaledCapsuleHalfHeight", h) && h > 10) ? (double)h : P.pfH.value_or(90);
    double feet = A.z - P.vzHh, up = FL("pavtzup", 150), yr = nola::math::deg_to_rad(R.yaw);
    P.vzOx = A.x;
    P.vzOy = A.y;
    P.vzDx = std::cos(yr);
    P.vzDy = std::sin(yr);
    std::vector<std::pair<double, std::optional<double>>> pts;
    double scan = FL("pavtzscan", 250);
    for (double d = 0; d <= scan; d += 10)
        pts.push_back({d, vz_trace(A.x + P.vzDx * d, A.y + P.vzDy * d, feet + up, feet - 10)});
    P.vzS = lg::vz_scan(pts, feet, up, FL("pavtzmin", 25));
    P.vzOn = true;
    P.vzAt = now;
    P.vzMax = 0;
    if (++P.vzLog <= 50)
    {
        if (P.vzS.ok)
            LOG(fmt("body.vaultz_start hit=1 d0_cm=%.0f d1_cm=%.0f yaw=%.0f top_cm=%.0f", P.vzS.d0, P.vzS.d1, R.yaw,
                    P.vzS.top - feet));
        else
            LOG(fmt("body.vaultz_start hit=0 scan_cm=%.0f yaw=%.0f", scan, R.yaw));
    }
}

void vault_lift(Body &P, double now)
{
    if (FL("pavtz", 1) != 1)
    {
        if (P.vzCur != 0)
            vz_set(P, 0);
        P.vzOn = false;
        return;
    }
    bool vt = P.acSt && *P.acSt == "acvt";
    if (vt && P.acTok && P.acTok != P.vzTok)
    {
        P.vzTok = P.acTok;
        vz_begin(P, now);
    }
    if (vt)
        P.vzUntil = std::max(P.vzUntil, P.acUntil + FL("pavtzt", 0.4));
}

void vz_frame()
{
    double now = x0::now();
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        Body &P = S().pl[v].pup;
        if (!P.vzOn && P.vzCur == 0)
            continue;
        CvScope cv(v);
        if (!valid(P.pawn) || !valid(P.vzMesh) || !P.vzMesh.same(pref(P.pawn, "Mesh")))
        {
            P.vzOn = false;
            P.vzCur = 0;
            P.vzMesh = Ref{};
            continue;
        }
        bool on = P.vzOn && now < P.vzUntil && FL("pavtz", 1) == 1;
        double want = 0;
        Vec3 A;
        if (on && loc(P.pawn, A))
        {
            double s = (A.x - P.vzOx) * P.vzDx + (A.y - P.vzOy) * P.vzDy;
            want = lg::vz_lift(P.vzS, s, A.z - P.vzHh, FL("pavtzr", 40), FL("pavtzramp", 60), FL("pavtzm", 5));
        }
        double dt = P.vzAt > 0 ? now - P.vzAt : 0;
        P.vzAt = now;
        vz_set(P, lg::vz_step(P.vzCur, want, dt, FL("pavtzrate", 800)));
        P.vzMax = std::max(P.vzMax, P.vzCur);
        if (!on && P.vzOn)
        {
            P.vzOn = false;
            if (P.vzLog <= 50)
                LOG(fmt("body.vaultz_end max_lift_cm=%.0f", P.vzMax));
        }
    }
}

const std::unordered_map<std::string, std::string> &armor_gen_map()
{
    static bool init = false;
    static std::unordered_map<std::string, std::string> map;
    if (!init)
    {
        init = true;
        std::string txt;
        if (x0::table("pup_armor_gen.tsv", txt))
        {
            for (std::string ln : x0::split(txt, '\n', false))
            {
                if (!ln.empty() && ln.back() == '\r')
                    ln.pop_back();
                auto c = x0::split(ln, '\t', true);
                if (c.size() >= 2 && !c[0].empty() && !c[1].empty())
                    map[c[0]] = c[1];
            }
        }
    }
    return map;
}
const std::unordered_set<std::string> &armor_sids()
{
    static bool init = false;
    static std::unordered_set<std::string> set;
    if (!init)
    {
        init = true;
        std::string txt;
        if (x0::table("s2u_equip.tsv", txt))
        {
            s2m_equip::parse(txt, [&](s2m_equip::Row &&r) {
                if (r.kind == "armor")
                    set.insert(std::move(r.sid));
            });
        }
        for (const auto &[k, _] : armor_gen_map())
            set.insert(k);
    }
    return set;
}
bool is_armor_sid(const std::string &sid)
{
    return s2m_armor::is_armor_sid(sid, armor_sids());
}
bool read_local_worn(uint64_t pa, s2m_worn::Worn &out)
{
    out.clear();
    std::string ws;
    if (s2n_join_api_worn(pa, &ws))
    {
        out = s2m_worn::parse(ws);
        return true;
    }
    // Fallback: s2n_join_api_worn aborts the entire map if any non-armor slot fails tok_ok;
    // read slots individually via s2x_isn so slot 5/6 changes never get stuck.
    if (!s2x_isn::ready())
        return false;
    uint32_t eqIds[17] = {};
    if (!s2x_isn::eq_uids(static_cast<uintptr_t>(pa), eqIds))
        return false;
    for (int s = 1; s <= 16; ++s)
    {
        uint32_t uid = eqIds[s];
        if (uid == 0 || uid >= 0xfffffff0u)
            continue;
        s2x_is::IState st;
        if (!s2x_isn::capture(uid, st) || !s2m_worn::sidOk(st.sid))
            continue;
        out[s] = st.sid;
    }
    return true;
}
void refresh_self_scan()
{
    St &s = S();
    bool busy = s2m_lshold_busy() || s2m_save_join_busy() || s2m_travel_tpf_busy();
    if (s.wasGateBusy && !busy)
    {
        s.self.at = 0;
        s.self.wname.clear();
        s.eqNextAt = 0;
    }
    s.wasGateBusy = busy;
}

std::string eq_str()
{
    if (FL("puparmor", 0) != 1)
        return "";
    refresh_self_scan();
    St &s = S();
    Ref pawn = local_pawn();
    if (!valid(pawn))
    {
        s.eqCached.clear();
        s.eqLastPawn = 0;
        s.eqNextAt = 0;
        return "";
    }
    double now = x0::now();
    uint64_t pa = pawn.address();
    if (pa != s.eqLastPawn)
    {
        s.eqLastPawn = pa;
        s.eqNextAt = 0;
        s.self.at = 0;
    }
    if (now < s.eqNextAt)
        return s.eqCached;
    s.eqNextAt = now + 0.5;
    s2m_worn::Worn parsed;
    if (!read_local_worn(pa, parsed))
        return s.eqCached;
    s2m_worn::Worn filt = s2m_armor::filter_worn_armor(parsed, armor_sids());
    std::string out = s2m_worn::str(filt);
    if (out.empty())
        out = "-";
    if (out != s.eqCached)
    {
        s.eqCached = out;
        LOG("body.armor_local eq=" + lf_quote(out));
    }
    return s.eqCached;
}
void pup_armor(Body &P)
{
    if (FL("puparmor", 0) != 1 || !valid(P.pawn))
        return;
    std::string eqs;
    x0::rpart("EQ", eqs, g_cv);
    if (eqs.empty())
        return;
    if (P.eqStr && *P.eqStr == eqs)
        return;
    double now = x0::now();
    if (now < P.armorTryAt)
        return;
    const auto &gmap = armor_gen_map();
    const s2m_armor::ResolvedArmor res = s2m_armor::resolve_worn(eqs, gmap);
    if (!res.mapped)
    {
        P.eqStr = eqs;
        LOG(fmt("body.armor_unmapped eq=%s table=%zu", lf_quote(eqs).c_str(), gmap.size()));
        return;
    }
    const std::string wantKey = res.key();
    if (!s2m_armor::should_redress(P.armorKey, wantKey))
    {
        P.eqStr = eqs;
        return;
    }
    int mBefore = (int)comps(P.pawn, L"/Script/Engine.SkeletalMeshComponent").size();
    char picksBuf[512] = {};
    int noop = 0;
    bool ok = s2n_nat_redress_ex(P.pawn.address(), res.suitGen.c_str(), res.helmetMesh.c_str(), true, picksBuf,
                                 static_cast<int>(sizeof picksBuf), &noop);
    if (ok)
    {
        P.eqStr = eqs;
        P.armorGen = res.suitGen;
        P.armorKey = wantKey;
        P.armorFails = 0;
        P.state.reset();
        P.uroFor.reset();
        P.uroMesh.reset();
        P.flRedressAt = now;
        S().hasFarLook = false;
        int mAfter = (int)comps(P.pawn, L"/Script/Engine.SkeletalMeshComponent").size();
        LOG(fmt("body.armor_redress ok=1 noop=%d eq=%s gen=%s helmet=%s picks=%s meshes_before=%d meshes_after=%d",
                noop, lf_quote(eqs).c_str(), lf_quote(res.suitGen).c_str(),
                res.helmetMesh.empty() ? "-" : lf_quote(res.helmetMesh).c_str(),
                picksBuf[0] ? lf_quote(picksBuf).c_str() : "-", mBefore, mAfter));
    }
    else
    {
        P.armorFails++;
        P.armorTryAt = now + (P.armorFails < 5 ? 0.5 : 5.0);
        if (P.armorFails <= 3 || P.armorFails % 10 == 0)
            LOG(fmt("body.armor_redress ok=0 eq=%s gen=%s helmet=%s try=%d", lf_quote(eqs).c_str(),
                    lf_quote(res.suitGen).c_str(), res.helmetMesh.empty() ? "-" : lf_quote(res.helmetMesh).c_str(),
                    P.armorFails));
    }
}

void pup_flash(Body &P, const Far &F)
{
    if (!valid(P.pawn))
    {
        P.flOn = false;
        return;
    }
    double now = x0::now();
    lg::Mv mv = lg::mv_parse(rpart("MV").value_or(""));
    bool want = !P.hidden && !F.on && lg::mv_flash(mv);

    // Per-pawn init / pawn swap detection
    if (!P.flFor.same(P.pawn))
    {
        pup_flash_reset(P);
        P.flFor = P.pawn;
        P.flFirstAt = now;
    }
    if (!P.flLocked)
    {
        if (lock_npc_flashlight(P.pawn.address()))
            P.flLocked = true;
        else
            S().hl.lockFail++;
    }

    // Cache keyed on FlashlightComponent Ref (survives puparmor redress async recreate)
    Ref fc = pref(P.pawn, "FlashlightComponent");
    bool fcChanged = !fc.same(P.flComp);
    bool hadSpot = valid(P.flSpot);
    bool hadMesh = valid(P.flMesh);
    bool needSub = valid(fc) &&
                   ((want && !hadSpot) ||
                    (((P.flBindAt > 0 && now - P.flBindAt < 2.0) || (P.flRedressAt > 0 && now - P.flRedressAt < 2.0)) &&
                     (!hadSpot || !valid(P.flExtra) || !valid(P.flBeam) || !hadMesh)));
    bool didRebind = false;
    if (fcChanged)
    {
        P.flComp = fc;
        if (valid(fc))
        {
            P.flBindAt = now;
            P.flEmRetryAt = 0;
            if (P.flHadComp)
            {
                didRebind = true;
                S().hl.rebind++;
                if (lock_npc_flashlight(P.pawn.address()))
                    P.flLocked = true;
                else
                {
                    P.flLocked = false;
                    S().hl.lockFail++;
                }
            }
            P.flHadComp = true;
        }
        else
        {
            P.flSpot.reset();
            P.flExtra.reset();
            P.flBeam.reset();
            P.flMesh.reset();
        }
    }
    bool meshNewlyResolved = false;
    if (valid(fc) && (fcChanged || needSub))
    {
        if (fcChanged || !valid(P.flSpot))
            P.flSpot = pref(fc, "SpotLightComponent");
        if (fcChanged || !valid(P.flExtra))
            P.flExtra = pref(fc, "ExtraSpotLightComponent");
        if (fcChanged || !valid(P.flBeam))
            P.flBeam = pref(fc, "FakeLightBeamComponent");
        if (fcChanged || !valid(P.flMesh))
            P.flMesh = pref(fc, "MainMeshComponent");
        meshNewlyResolved = !hadMesh && valid(P.flMesh);
        if (P.flFallback)
            P.flFallback = false;
        if (didRebind || (!hadSpot && valid(P.flSpot)))
            P.flEmRetryAt = 0;
    }
    if (didRebind && now >= P.flRebindLogAt)
    {
        P.flRebindLogAt = now + 2.0;
        LOG(fmt("body.headlamp_rebind pid=%d fc=%d spot=%d extra=%d beam=%d mesh=%d lock=%d", x0::view_pid(g_cv),
                valid(P.flComp) ? 1 : 0, valid(P.flSpot) ? 1 : 0, valid(P.flExtra) ? 1 : 0, valid(P.flBeam) ? 1 : 0,
                valid(P.flMesh) ? 1 : 0, P.flLocked ? 1 : 0));
    }

    // Graceful null handling when a mesh has no native FlashlightComponent
    if (!valid(P.flComp))
    {
        P.flOn = false;
        bool inGrace = (P.flFirstAt > 0 && now - P.flFirstAt < 2.0) || (P.flRedressAt > 0 && now - P.flRedressAt < 2.0);
        if (want && !inGrace && !P.flFallback)
        {
            P.flFallback = true;
            LOG(fmt("body.headlamp_missing pid=%d lock=%d", x0::view_pid(g_cv), P.flLocked ? 1 : 0));
        }
        return;
    }

    // Native edge-triggered toggle + post-Emission stuck-dark recovery
    bool curOn = P.flOn;
    bcall(P.pawn, L"IsEnabledFlashlight", curOn);
    if (want != curOn)
    {
        bool ok = x0::call0(P.pawn, want ? L"ForceTurnOnFlashlight" : L"ForceTurnOffFlashlight");
        if (ok)
        {
            P.flOn = want;
            P.flEmRetryAt = want ? (now + 1.5) : 0.0;
            if (want)
                S().hl.on++;
            else
                S().hl.off++;
            if (now >= P.flStateLogAt)
            {
                P.flStateLogAt = now + ((S().hl.on + S().hl.off > 20) ? 2.0 : 0.25);
                LOG(fmt("body.headlamp_set pid=%d on=%d fc=%d spot=%d extra=%d beam=%d mesh=%d lock=%d",
                        x0::view_pid(g_cv), want ? 1 : 0, valid(P.flComp) ? 1 : 0, valid(P.flSpot) ? 1 : 0,
                        valid(P.flExtra) ? 1 : 0, valid(P.flBeam) ? 1 : 0, valid(P.flMesh) ? 1 : 0,
                        P.flLocked ? 1 : 0));
            }
        }
    }
    else
    {
        P.flOn = curOn;
        if (!want && ((fcChanged && valid(fc)) || meshNewlyResolved))
        {
            // Binary-verified ForceTurnOffFlashlight (0x1406a1c8e) unconditionally hides
            // fc+0x108 (MainMeshComponent) silently when fc+0xc8 == 0 (skips audio click).
            x0::call0(P.pawn, L"ForceTurnOffFlashlight");
        }
        else if (want && curOn)
        {
            bool lightsOn = true;
            bool readOk = read_fl_lights_on(P.flComp.address(), lightsOn);
            if (!readOk && valid(P.flSpot))
            {
                bool vis = true;
                if (bcall(P.flSpot, L"IsVisible", vis))
                    lightsOn = vis;
            }
            if (!lightsOn && now >= P.flEmRetryAt)
            {
                P.flEmRetryAt = now + 1.5;
                x0::call0(P.pawn, L"ForceTurnOnFlashlight");
                S().hl.emRetry++;
                if (now >= P.flEmLogAt)
                {
                    P.flEmLogAt = now + 5.0;
                    LOG(fmt("body.headlamp_retry pid=%d fc=%d spot=%d extra=%d beam=%d lock=%d", x0::view_pid(g_cv),
                            valid(P.flComp) ? 1 : 0, valid(P.flSpot) ? 1 : 0, valid(P.flExtra) ? 1 : 0,
                            valid(P.flBeam) ? 1 : 0, P.flLocked ? 1 : 0));
                }
            }
        }
    }

    if (want && P.flOn)
        aim_flash(P, g_cv);
}

void pup_tick()
{
    Pl &s = V();
    Body &P = s.pup;
    lg::RSnap r;
    bool hr = remote_snap(r);
    Vec3 lp;
    bool hl = local_pos(lp);
    if (hr && FL("kzsafe", 0) == 1 && !remote_in(r, "puppet"))
    {
        kz_hold();
        return;
    }
    if (!(hr && hl))
        return;
    double now = x0::now();
    Far &F = s.far;
    auto pup_diag = [&](const char *cause) {
        if (!nola::diag::enabled())
            return;
        if (now - s.pupLogAt < 1.0 && cause == s.pupLogCause)
            return;
        s.pupLogAt = now;
        s.pupLogCause = cause;
        auto locs = [&](const Ref &a) -> std::string {
            Vec3 q;
            return a && loc(a, q) ? fmt("%.0f,%.0f,%.0f", q.x, q.y, q.z) : std::string("nil");
        };
        nola::diag::note("PUP|pos|" + std::to_string(g_cv), cause, now, [&] {
            return "body.pup_pos view=" + std::to_string(g_cv) + " why=" + cause +
                   " role=" + (x0::is_host() ? "host" : "client") + " remote=" + fmt("%.0f,%.0f,%.0f", r.x, r.y, r.z) +
                   " age_s=" + fmt("%.2f", now - r.recv) + " pup=" + locs(P.pawn) + " tgt=" + locs(s.tgt.pawn) +
                   " far=" + locs(s.far.actor) + " far_on=" + (F.on ? "1" : "0") + " src=snap" +
                   nola::time::st(x0::wall_ms());
        });
    };
    auto jg = rpart("JG");
    bool jgCap = false;
    bool jgHold = lg::jg_hold(s.jg, jg && *jg == "1", x0::peer(g_cv).sessions, now, 15.0, &jgCap);
    if (jgCap)
        LOG(fmt("body.jg_timeout view=%d wait_s=15", g_cv));
    if (FL("farbody", 0) == 1)
    {
        double d2 = (r.x - lp.x) * (r.x - lp.x) + (r.y - lp.y) * (r.y - lp.y);
        if (FL("kzsafe", 0) == 1)
            d2 += (r.z - lp.z) * (r.z - lp.z);
        double pf = lg::clamp_pupfar(FL("pupfar", 11500));
        if (!F.on && d2 > pf * pf)
        {
            F.on = true;
            LOG(fmt("body.farbody_mode on=1 dist_cm=%.0f", std::sqrt(d2)));
        }
        else if (F.on && d2 < (pf - 1000) * (pf - 1000))
        {
            F.on = false;
            far_hide(F);
            pup_smoother_reset(s, g_cv);
            P.force = false;
            LOG(fmt("body.farbody_mode on=0 dist_cm=%.0f", std::sqrt(d2)));
        }
    }
    else if (F.on)
    {
        F.on = false;
        far_hide(F);
        pup_smoother_reset(s, g_cv);
    }
    if (F.on)
    {
        pup_flash(P, F);
        pup_diag("far");
        far_tick(F, r, lp, now, jgHold);
        return;
    }
    bool meshOk = true;
    if (FL("bodysafe", 1) == 1 && has(P.pawn) && (FL("kzsafe", 0) != 1 || valid(P.pawn)))
    {
        meshOk = valid(pref(P.pawn, "Mesh"));
        if (P.broken)
            meshOk = false;
    }
    if (!meshOk)
    {
        LOG("body.puppet_drop why=null_mesh");
        pup_recycle("null_mesh");
        P.broken = false;
        if (!valid(local_pawn()))
            body_lost();
    }
    if (!body_ok(P))
    {
        if (has(P.pawn))
        {
            LOG("body.puppet_drop why=invalid_pawn");
            pup_recycle("invalid_pawn");
            if (!valid(local_pawn()))
                body_lost();
        }
        if (!jgHold && FL("avatar", 1) == 1 && now - r.recv < 5)
            pup_spawn(P, r, lp, now, "Nola_RemotePlayer", 90000, 1e9, "puppet");
        if (!body_ok(P))
            return;
    }
    if (!P.uid || *P.uid <= 0)
    {
        auto u = guid_of(P.pawn);
        if (u && *u > 0)
        {
            P.uid = u;
            publish_keep_uids();
        }
    }
    pup_uro(P);
    cm_off(P, now);
    double age = now - r.recv;
    auto life = remote_life();
    if (P.wd && life && *life == "d")
    {
        if (P.wdDeadAt < 0)
            P.wdDeadAt = now;
        if (now - P.wdDeadAt < 0.6)
            *life = "w";
    }
    else
        P.wdDeadAt = -1;
    const bool dn = life && *life == "w";
    const double dxy = std::hypot(lp.x - r.x, lp.y - r.y);
    const double dz = std::fabs(lp.z - r.z);
    if (dn)
        P.closeHide = false;
    else if (!P.closeHide && dxy < 25.0 && dz < 120.0)
        P.closeHide = true;
    else if (P.closeHide && (dxy > 40.0 || dz > 140.0))
        P.closeHide = false;
    const bool cine = any_cine();
    bool away = age > 5 || FL("avatar", 1) != 1 || (life && *life == "d") || cine || P.closeHide || jgHold;
    {
        bool actualHid = P.hidden;
        bool hasHid = x0::prop<bool>(P.pawn, "bHidden", actualHid);
        if (away != P.hidden || (hasHid && actualHid != away))
        {
            bool ok = hide_actor(P.pawn, away);
            if (ok)
                P.hidden = away;
            LOG(std::string("body.puppet_hide ok=") + tf(ok) + " hidden=" + tf(away));
        }
    }
    if (!away)
    {
        Ref m = pref(P.pawn, "Mesh");
        if (valid(m))
        {
            bool hig = false;
            if (x0::prop<bool>(m, "bHiddenInGame", hig) && hig)
                Call(m, L"SetHiddenInGame").b(L"NewHidden", false).b(L"bPropagateToChildren", true).run();
            bool vis = true;
            if (bcall(m, L"IsVisible", vis) && !vis)
                Call(m, L"SetVisibility").b(L"bNewVisibility", true).b(L"bPropagateToChildren", true).run();
            bool ons = false;
            if (x0::prop<bool>(m, "bOwnerNoSee", ons) && ons)
                x0::prop_set<bool>(m, "bOwnerNoSee", false);
            bool pa = false;
            if (x0::prop<bool>(m, "bPauseAnims", pa) && pa)
                x0::prop_set<bool>(m, "bPauseAnims", false);
            bool hasAsset = valid(ocall(m, L"GetSkeletalMeshAsset"));
            switch (lg::null_mesh_step(P.nullMeshAt, hasAsset, now, 2.0))
            {
            case lg::NullMeshAct::redress:
                P.eqStr.reset();
                P.armorKey.clear();
                break;
            case lg::NullMeshAct::recycle:
                LOG("body.puppet_drop why=null_mesh_asset");
                pup_recycle("null_mesh");
                if (!valid(local_pawn()))
                    body_lost();
                return;
            case lg::NullMeshAct::ok:
                break;
            }
        }
    }
    else
        P.nullMeshAt.reset();
    {
        const char *why = FL("downanim", 1) != 1   ? "downanim_off"
                          : (life && *life == "d") ? "dead"
                          : age > 5                ? "stale_remote"
                          : cine                   ? "cinematic"
                          : P.closeHide            ? "overlap"
                          : jgHold                 ? "join_gate"
                          : FL("avatar", 1) != 1   ? "avatar_off"
                                                   : "revived";
        pup_down(P, dn && !away, why, now);
        pup_wpn_vis(P, now);
    }
    pup_diag(away ? ((life && *life == "d") ? "dead"
                     : cine                 ? "cine"
                     : P.closeHide          ? "overlap"
                     : jgHold               ? "jg"
                                            : "away")
                  : "puppet");
    if (away)
    {
        pup_sleep(P, false);
        pup_pda_clear(P);
        pup_rev_stop(P);
        return;
    }
    ab_tick(P);
    auto v = lg::r_vel(C, s.rvel, r, now);
    const double rSpeed = now - r.recv > 0.6 ? 0.0 : std::sqrt(v.first * v.first + v.second * v.second);
    pup_sleep(P, remote_sleeping() && !dn, rSpeed);
    vault_lift(P, now);
}

void pup_fast()
{
    Pl &s = V();
    Body &P = s.pup;
    if (s.far.on || !body_ok(P) || P.hidden || FL("avatar", 1) != 1 || any_cine())
        return;
    lg::RSnap r;
    if (!remote_snap(r))
        return;
    double now = x0::now();
    if (now - r.recv > 5.0 || (FL("kzsafe", 0) == 1 && !remote_in(r, "puppet")))
        return;
    auto life = remote_life();
    if (life && *life == "d")
        return;
    auto v = lg::r_vel(C, s.rvel, r, now);
    const double rSpeed = now - r.recv > 0.6 ? 0.0 : std::sqrt(v.first * v.first + v.second * v.second);
    lg::PupStepIn in;
    in.now = now;
    in.recv = r.recv;
    in.rx = r.x;
    in.ry = r.y;
    in.ryaw = r.yaw;
    in.vx = v.first;
    in.vy = v.second;
    in.tz = pf_z(P, r);
    in.pa_yaw = pa_yaw(P, r, rSpeed, now);
    lg::PupStepOut o = lg::pup_step(C, P.pos, P.yaw, P.lastT, in);
    const bool locked = whc_transform_locked(P, now);
    if (o.jump)
    {
        s.jumpUntil = now + 1.5;
        LOG(fmt("body.puppet_jump dist_cm=%.0f pause_s=1.5", o.jump_m * 100.0));
        auto it = S().ns.k.find(pup_key(g_cv));
        if (it != S().ns.k.end())
            lg::ns_jump_reset(it->second.k);
        if (!locked)
            set_loc(P.pawn, Vec3{P.pos.x, P.pos.y, P.pos.z});
    }
    lg::sm_stat(C, s.sm, r.recv, now, o.step);
    if (FL("pupfix", 0) == 1 && pfx_tick(P, o.speed, now))
        return;
    if (FL("pupmove", 0) > 0 && FL("pupanimbp", 0) == 1)
    {
        pup_move(P, o.vx, o.vy, o.speed, now, r);
        vault_lift(P, now);
    }
    else
    {
        if (P.pm.on)
            pm_off(P);
        pup_pda_clear(P);
        pup_rev_stop(P);
        if (locked)
        {
            auto it = S().ns.k.find(pup_key(g_cv));
            if (it != S().ns.k.end() && valid(it->second.pmc))
                ns_stop(it->second);
            P.pmW.reset();
        }
        else
        {
            bool nsOn = ns_pup(P, &r, now);
            if (!nsOn && !set_loc(P.pawn, Vec3{P.pos.x, P.pos.y, P.pos.z}))
                return;
            if (!P.nsYaw && P.yaw && !yaw_frame(P, now) && !P.revAnim)
                set_yaw(P.pawn, *P.yaw);
            pup_anim(P);
            if (!nsOn)
                P.pmW = P.pos;
            else
                P.pmW.reset();
        }
    }
    pup_weapon(P);
}

int g_hitN = 0;
std::optional<double> hit_rel(const Ref &pawn, std::string &why)
{
    Ref ai;
    uint8_t e = 0;
    for (const Ref &c : comps(pawn, L"/Script/Engine.SkeletalMeshComponent"))
    {
        if (!valid(c))
            continue;
        Ref a = ocall(c, L"GetAnimInstance");
        if (valid(a) && x0::prop<uint8_t>(a, "HitData.HitAnimDirection", e))
        {
            ai = a;
            break;
        }
    }
    float hd = 0, cd = 0;
    bool he = valid(ai);
    bool hdok = he && x0::prop<float>(ai, "HitData.HitDirection", hd);
    bool cdok = he && x0::prop<float>(ai, "HitData.CalculatedHitDirection", cd);
    why = fmt("enum=%s dir=%s calc=%s", he ? lg::inum(e).c_str() : "nil", hdok ? num(hd).c_str() : "nil",
              cdok ? num(cd).c_str() : "nil");
    int src = (int)FL("pahitsrc", 1);
    if (src == 1 && he)
        return lg::hit_enum_deg(e);
    if (src == 2 && hdok)
        return (double)hd;
    if (src == 3 && cdok)
        return (double)cd;
    return std::nullopt;
}
void hit_tgt(Body &P, const Body &T, const lg::RSnap &r, double amount, double now,
             const std::optional<double> &relO = std::nullopt, int zoneO = -1)
{
    if (!lg::hit_big(C, amount))
    {
        if (!lg::hit_gate(C, P.hitAt, amount, now, FL("pahitltcd", 0.4)))
            return;
        Rot tr;
        std::string why;
        auto rel = relO ? relO : hit_rel(T.pawn, why);
        uint8_t zone = 1;
        if (zoneO >= 0)
            zone = (uint8_t)zoneO;
        else
        {
            Ref tai = pm_ai(T);
            if (valid(tai))
                x0::prop<uint8_t>(tai, "HitData.LastHittedBodyPart", zone);
        }
        const char *side = (rel && rot(T.pawn, tr) && r.yaw) ? lg::hit_partner(*rel, tr.yaw, *r.yaw) : nullptr;
        std::string id = side ? lg::hit_light_id(zone, side) : std::string();
        if (side)
        {
            P.hitSeq = P.hitSeq % 999 + 1;
            P.hitTok = id + lg::inum(P.hitSeq);
        }
        g_hitN++;
        if (g_hitN <= 50 || g_hitN % 50 == 0)
            LOG(fmt("body.anim_tgt_hit kind=light dmg=%.1f zone=%d side=%s tok=%s %s n=%d", amount, (int)zone,
                    side ? side : "nil", side ? P.hitTok->c_str() : "none", why.c_str(), g_hitN));
        return;
    }
    if (!lg::hit_gate(C, P.hitAt, amount, now))
        return;
    std::string why;
    Rot tr;
    auto rel = relO ? relO : hit_rel(T.pawn, why);
    bool hr = rot(T.pawn, tr);
    const char *side = (rel && hr && r.yaw) ? lg::hit_partner(*rel, tr.yaw, *r.yaw) : nullptr;
    if (side)
    {
        P.hitSeq = P.hitSeq % 999 + 1;
        P.hitTok = std::string("g") + side + lg::inum(P.hitSeq);
    }
    g_hitN++;
    if (g_hitN <= 50 || g_hitN % 50 == 0)
        LOG(fmt("body.anim_tgt_hit kind=heavy dmg=%.1f side=%s tok=%s %s tgt_yaw=%s peer_yaw=%s src=%d n=%d", amount,
                side ? side : "nil", P.hitTok && side ? P.hitTok->c_str() : "none", why.c_str(),
                hr ? num(tr.yaw).c_str() : "nil", r.yaw ? num(*r.yaw).c_str() : "nil", (int)FL("pahitsrc", 1), g_hitN));
}
void tgt_still(Body &T)
{
    Ref ai = pm_ai(T);
    if (FL("tgtstill", 1) != 1)
    {
        if (T.rmFor.same(T.pawn) && T.rm0 && valid(ai))
        {
            bool ok = x0::prop_set<uint8_t>(ai, "RootMotionMode", (uint8_t)*T.rm0);
            LOG("body.tgt_still ok=" + std::string(tf(ok)) + " act=restore rm=" + lg::inum(*T.rm0));
        }
        T.rmFor.reset();
        T.rm0.reset();
        return;
    }
    if (!valid(ai))
        return;
    uint8_t rm = 0;
    bool got = x0::prop<uint8_t>(ai, "RootMotionMode", rm);
    if (!T.rmFor.same(T.pawn))
    {
        T.rmFor = T.pawn;
        T.rm0.reset();
        if (got)
            T.rm0 = rm;
    }
    if (!got || rm != 1)
    {
        bool ok = x0::prop_set<uint8_t>(ai, "RootMotionMode", (uint8_t)1);
        T.rmN++;
        if (T.rmN <= 3 || T.rmN % 50 == 0)
            LOG("body.tgt_still ok=" + std::string(tf(ok)) + " act=ignore obj=" + lf_quote(x0::obj_name(T.pawn)) +
                " from=" + (got ? lg::inum(rm) : std::string("nil")) + " to=1 n=" + lg::inum(T.rmN));
    }
    Ref cm = pref(T.pawn, "CharacterMovement");
    Vec3 v;
    if (!valid(cm) || !x0::prop<Vec3>(cm, "Velocity", v) || v.x * v.x + v.y * v.y + v.z * v.z < 1)
        return;
    x0::call0(cm, L"StopMovementImmediately");
    T.stopN++;
    if (T.stopN <= 3 || T.stopN % 50 == 0)
        LOG(fmt("body.tgt_stop obj=%s speed_cms=%.0f n=%d", lf_quote(x0::obj_name(T.pawn)).c_str(),
                std::sqrt(v.x * v.x + v.y * v.y), T.stopN));
}

void tgt_walk(Body &T)
{
    Ref cm = pref(T.pawn, "CharacterMovement");
    uint8_t mm = 0;
    std::optional<int> cur;
    if (valid(cm) && x0::prop<uint8_t>(cm, "MovementMode", mm))
        cur = mm;
    auto nm = lg::tgt_mode(C, cur, T.walkFor.same(T.pawn));
    if (!nm)
        return;
    bool ok = Call(cm, L"SetMovementMode").i(L"NewMovementMode", *nm).i(L"NewCustomMode", 0).run();
    if (*nm == 1)
        T.walkFor = T.pawn;
    else
        T.walkFor.reset();
    T.walkN++;
    if (T.walkN <= 3 || T.walkN % 50 == 0)
        LOG(fmt("body.tgt_walk ok=%s obj=%s from=%d to=%d n=%d", tf(ok), lf_quote(x0::obj_name(T.pawn)).c_str(),
                (int)mm, *nm, T.walkN));
}

void tgt_cmc(Body &T)
{
    Ref cm = pref(T.pawn, "CharacterMovement");
    bool a = false;
    std::optional<bool> act;
    if (valid(cm) && x0::prop<bool>(cm, "bIsActive", a))
        act = a;
    auto on = lg::tgt_cmc(C, act, T.cmcOff.same(T.pawn));
    if (!on)
        return;
    bool ok = *on ? Call(cm, L"Activate").b(L"bReset", true).run() : x0::call0(cm, L"Deactivate");
    if (*on)
        T.cmcOff.reset();
    else
        T.cmcOff = T.pawn;
    T.cmcN++;
    if (T.cmcN <= 3 || T.cmcN % 50 == 0)
        LOG(fmt("body.tgt_cmc ok=%s act=%s obj=%s n=%d", tf(ok), *on ? "activate" : "deactivate",
                lf_quote(x0::obj_name(T.pawn)).c_str(), T.cmcN));
}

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
bool tgt_hb_seen(const Body &T, uint64_t a)
{
    return std::find(T.tgtHbFor.begin(), T.tgtHbFor.end(), a) != T.tgtHbFor.end();
}

void tgt_hb_mark(Body &T, uint64_t a)
{
    if (tgt_hb_seen(T, a))
        return;
    if (T.tgtHbFor.size() >= 64)
        T.tgtHbFor.clear();
    T.tgtHbFor.push_back(a);
}

// GetPhysicsAsset() is a plain C++ accessor rather than a reflected UFunction, so calling it through
// the reflection bridge always fails and reported "no physics asset" no matter what the mesh carried.
// The asset is the component's PhysicsAssetOverride, or the physics asset of the mesh asset it draws.
Ref tgt_phys_asset(const Ref &sm)
{
    if (!valid(sm))
        return Ref{};
    Ref pa;
    if (x0::prop<Ref>(sm, "PhysicsAssetOverride", pa) && valid(pa))
        return pa;
    Ref mesh;
    if (!x0::prop<Ref>(sm, "SkeletalMeshAsset", mesh) || !valid(mesh))
        if (!x0::prop<Ref>(sm, "SkinnedAsset", mesh) || !valid(mesh))
            return Ref{};
    if (x0::prop<Ref>(mesh, "PhysicsAsset", pa) && valid(pa))
        return pa;
    return Ref{};
}

int tgt_ce(const Ref &sm)
{
    Call c(sm, L"GetCollisionEnabled");
    return c.run() ? (int)c.ri() : -1;
}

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
HitProf tgt_hit_prof()
{
    HitProf p;
    for (const Ref &o : x0::all_of(L"Pawn"))
    {
        if (!valid(o) || is_body(o))
            continue;
        if (x0::full_name(o).find("BP_AI_Human_C") == std::string::npos)
            continue;
        Ref m = pref(o, "Mesh");
        if (!valid(m))
            continue;
        Call g(m, L"GetCollisionProfileName");
        if (g.run())
            p.name = g.rn();
        p.ce = tgt_ce(m);
        p.src = "npc";
        for (int ch = 0; ch < 32; ch++)
        {
            Call c(m, L"GetCollisionResponseToChannel");
            c.i(L"Channel", ch);
            if (!c.run())
                break;
            p.resp[ch] = (uint8_t)c.ri();
            p.respKnown = ch == 31;
        }
        break;
    }
    return p;
}

// Copies the reference setup onto one component: the named profile when one exists (its responses come
// with it), the reference's per-channel responses when it only had "Custom", or the built-in fallback
// table when there is no reference at all. Pawn is always forced to Ignore, so the invisible twin can
// never block the local player's capsule sweep - matching how a real body's mesh does not stop walkers.
int tgt_hit_apply(const Ref &sm, const HitProf &p, bool perChan)
{
    int chans = 0;
    if (lg::tgt_prof_usable(p.name))
    {
        std::wstring w = W(p.name);
        Call(sm, L"SetCollisionProfileName").n(L"InCollisionProfileName", w.c_str()).run();
    }
    else if (perChan && p.respKnown)
    {
        for (int ch = 0; ch < 32; ch++)
        {
            const int r = ch == 2 ? 0 : (int)p.resp[ch];
            Call(sm, L"SetCollisionResponseToChannel").i(L"Channel", ch).i(L"NewResponse", r).run();
        }
        chans = 1;
    }
    else if (perChan)
    {
        for (int ch = 0; ch < 32; ch++)
            Call(sm, L"SetCollisionResponseToChannel")
                .i(L"Channel", ch)
                .i(L"NewResponse", lg::tgt_channel_response(ch))
                .run();
        chans = 1;
    }
    // A named profile may block Pawn; the hit proxy must stay walk-through.
    Call(sm, L"SetCollisionResponseToChannel").i(L"Channel", 2).i(L"NewResponse", 0).run();
    return chans;
}

HitCfg tgt_hitbox_setup(Body &T)
{
    HitCfg o;
    Ref mesh = pref(T.pawn, "Mesh");
    std::vector<Ref> sms = comps(T.pawn, L"/Script/Engine.SkeletalMeshComponent");
    if (valid(mesh) && std::none_of(sms.begin(), sms.end(), [&](const Ref &c) { return c.same(mesh); }))
        sms.push_back(mesh);
    if (valid(mesh))
    {
        Call g(mesh, L"GetCollisionProfileName");
        if (g.run())
            o.profOwn = g.rn();
        o.ce0 = tgt_ce(mesh);
        o.meshPa = valid(tgt_phys_asset(mesh)) ? 1 : 0;
    }
    const bool collide = FL("tgthb", 1) == 1;
    const bool perChan = FL("tgtchan", 1) == 1;
    HitProf prof;
    bool haveProf = false;
    for (const Ref &sm : sms)
    {
        if (!valid(sm))
            continue;
        o.parts++;
        if (x0::prop_set<bool>(sm, "bPauseAnims", false))
            o.paOff++;
        if (Call(sm, L"SetComponentTickEnabled").b(L"bEnabled", true).run())
            o.tick++;
        x0::prop_set<bool>(sm, "bEnableUpdateRateOptimizations", false);
        x0::prop_set<bool>(sm, "bNoSkeletonUpdate", false);
        if (x0::prop_set<uint8_t>(sm, "VisibilityBasedAnimTickOption", (uint8_t)0))
            o.visOk++;
        if (!collide)
            continue;
        if (valid(tgt_phys_asset(sm)))
            o.paN++;
        if (x0::prop_set<bool>(sm, "bUpdateJointsFromAnimation", true))
            o.joints++;
        if (x0::prop_set<bool>(sm, "bAlwaysCreatePhysicsState", true))
            o.phys++;
        if (!haveProf)
        {
            prof = tgt_hit_prof();
            // The reference mesh usually reports "Custom", which carries no channel responses at all,
            // so the configured fallback has to be resolved *before* the parts are touched:
            // tgt_hit_apply() writes whatever name it is handed onto every mesh component.
            prof.name = lg::tgt_prof_choice(prof.name, FS("tgthbprof"));
            haveProf = true;
        }
        // Setting a profile recreates the physics state, so the reference setup is applied exactly
        // once per component: re-applying it on every sweep would keep dropping the bodies.
        if (!tgt_hb_seen(T, sm.address()))
        {
            if (lg::tgt_prof_usable(prof.name))
                o.prof++;
            o.chans += tgt_hit_apply(sm, prof, perChan);
            tgt_hb_mark(T, sm.address());
        }
        // The collision mode is re-read every sweep (cheap) and re-forced when the game turned it off.
        if (!lg::tgt_ce_ok(tgt_ce(sm)) && Call(sm, L"SetCollisionEnabled").i(L"NewType", 3).run())
            o.coll++;
    }
    o.profName = lg::tgt_prof_choice(prof.name, FS("tgthbprof"));
    o.profSrc = prof.src;
    o.ce1 = tgt_ce(mesh);
    return o;
}

// Leader pose drives the proxy's bones from the puppet, but the engine refuses to create physics state
// on a leader-posed skeletal mesh (USkeletalMeshComponent::ShouldCreatePhysicsState), so the proxy
// loses every PhysicsAsset body a bullet trace can hit. This path is kept only for an explicit A/B run.
void tgt_pose_leader(Body &T, const Ref &tm, const Ref &pm, double now)
{
    if (T.tgtPoseFor.same(pm) && T.tgtPoseMesh.same(tm))
        return;
    Ref aa = ocall(tm, L"GetSkeletalMeshAsset");
    Ref ab = ocall(pm, L"GetSkeletalMeshAsset");
    Ref skA, skB;
    bool skSame = false;
    if (valid(aa) && valid(ab))
        skSame = aa.same(ab) || (x0::prop<Ref>(aa, "Skeleton", skA) && x0::prop<Ref>(ab, "Skeleton", skB) &&
                                 valid(skA) && skA.same(skB));
    if (!skSame)
    {
        if (T.tgtPoseN <= 3)
        {
            T.tgtPoseN++;
            LOG("body.target_pose on=0 why=skeleton_mismatch");
        }
        return;
    }
    const bool ok = Call(tm, L"SetLeaderPoseComponent")
                        .o(L"NewLeaderBoneComponent", pm)
                        .b(L"bForceUpdate", true)
                        .b(L"bInFollowerShouldTickPose", false)
                        .run();
    if (ok)
    {
        T.tgtPoseFor = pm;
        T.tgtPoseMesh = tm;
    }
    else
        T.tgtPoseAt = now + 30; // do not hammer a rejected leader
    const bool prevOk = T.tgtPoseOk;
    T.tgtPoseOk = ok;
    if (T.tgtPoseN <= 3 || ok != prevOk)
    {
        T.tgtPoseN++;
        LOG(fmt("body.target_pose on=1 ok=%s mode=leader leader=%s same_asset=%d", tf(ok),
                lf_quote(x0::obj_name(pm)).c_str(), aa.same(ab) ? 1 : 0));
    }
}

// The visible puppet runs the real animation state machine (crouch/aim/run clips); the invisible
// target does not. Since the proxy cannot be a leader-posed follower (that costs it every hit body),
// it keeps its own AnimInstance and replays the same montage the puppet plays: both components pose
// the same skeleton from the same asset, so head, hips, arms and legs land where the shooter sees them,
// while the proxy still owns kinematic PhysicsAsset bodies.
void tgt_pose_sync(Body &T, Body &P, double now)
{
    const lg::TgtPoseMode mode = lg::tgt_pose_mode((int)FL("tgtpose", 1));
    Ref tm = pref(T.pawn, "Mesh");
    if (!valid(tm))
        return;
    if (mode == lg::TgtPoseMode::off)
    {
        tgt_pose_clear(T, "off");
        return;
    }
    const bool havePup = body_ok(P) && !V().far.on;
    Ref pm = havePup ? pref(P.pawn, "Mesh") : Ref{};
    if (!valid(pm) || pm.same(tm))
    {
        tgt_pose_clear(T, valid(pm) ? "same_mesh" : "no_puppet");
        return;
    }
    if (mode == lg::TgtPoseMode::leader)
    {
        if (valid(T.tgtMon))
            tgt_pose_clear(T, "leader_mode");
        tgt_pose_leader(T, tm, pm, now);
        return;
    }
    Ref tai = pm_ai(T);
    if (!valid(tai))
    {
        T.tgtPoseOk = false;
        T.tgtPoseN++;
        if (T.tgtPoseN <= 3)
            LOG("body.target_pose on=0 why=no_anim_instance");
        return;
    }
    const lg::TgtPoseSrc src = lg::tgt_pose_src(P.sleepAnim, valid(P.sleepMon), valid(P.pm.mon), P.pm.rate);
    const Ref mon = src.sleep ? P.sleepMon : P.pm.mon;
    const bool haveCur = valid(T.tgtMon) && T.tgtMonAI == tai.address();
    const bool curIsWant = haveCur && valid(mon) && T.tgtMon.same(mon);
    // The proxy's own AnimInstance can end a mirrored clip on its own (hit-react, staged transition)
    // while the puppet keeps playing it. It is asked once per resync window, on the frame that would
    // otherwise keep the clip, and a false answer replays it, so an interrupt can never leave the hit
    // bodies frozen in pose; asking every tick would spend a reflected call on a state that changes
    // at most once per clip.
    bool playing = true;
    if (curIsWant && now >= T.tgtPosePosAt)
    {
        Call ip(tai, L"Montage_IsPlaying");
        ip.o(L"Montage", T.tgtMon);
        playing = ip.run() && ip.rb();
    }
    const lg::TgtPoseAct act = lg::tgt_pose_act(haveCur, curIsWant, valid(mon), playing);
    if (act == lg::TgtPoseAct::stop)
    {
        Call(tai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", T.tgtMon).run();
        T.tgtMon.reset();
        T.tgtMonAI = 0;
        T.tgtPoseOk = false;
        LOG("body.target_pose on=0 why=clip_done");
        return;
    }
    if (act == lg::TgtPoseAct::play)
    {
        if (haveCur)
            Call(tai, L"Montage_Stop").f(L"InBlendOutTime", 0.1f).o(L"Montage", T.tgtMon).run();
        const float rate = (float)src.rate;
        Call mp(tai, L"Montage_Play");
        mp.o(L"MontageToPlay", mon)
            .f(L"InPlayRate", rate)
            .i(L"ReturnValueType", 0)
            .f(L"InTimeToStartMontageAt", 0.0f)
            .b(L"bStopAllMontages", src.sleep);
        const bool ok = mp.run() && mp.rf() > 0.0f;
        T.tgtMon = ok ? mon : Ref{};
        T.tgtMonAI = ok ? tai.address() : 0;
        T.tgtPoseOk = ok;
        T.tgtPosePosAt = 0;
        T.tgtPoseN++;
        if (ok && src.section)
        {
            // The puppet is put to sleep by jumping the montage to its idle section; the mirror has
            // to land in the same section or the position resync below fights the clip.
            const std::wstring sec = W(src.section);
            Call(tai, L"Montage_JumpToSection").n(L"SectionName", sec.c_str()).o(L"Montage", mon).run();
        }
        if (T.tgtPoseN <= 5 || T.tgtPoseN % 100 == 0)
            LOG(fmt("body.target_pose on=1 ok=%s mode=mirror clip=%s rate=%.2f ai=%s n=%d", tf(ok),
                    lf_quote(src.sleep ? std::string("sleep")
                                       : lg::leaf_of(P.pm.clip.value_or(std::string()), '/'))
                        .c_str(),
                    rate, lf_quote(x0::obj_name(tai)).c_str(), T.tgtPoseN));
        if (!ok)
            return;
    }
    else
        // `pose` means "our clip drives the proxy right now": the crouch mesh lift is only correct
        // when a mirrored crouch clip is actually folding the skeleton.
        T.tgtPoseOk = valid(T.tgtMon);
    // A long clip drifts when one instance drops frames; resync from the puppet's own position so the
    // hit bodies stay on the pose the shooter sees instead of sliding behind it.
    if (valid(T.tgtMon) && now >= T.tgtPosePosAt)
    {
        T.tgtPosePosAt = now + 0.25;
        Call(tai, L"Montage_SetPlayRate")
            .o(L"Montage", T.tgtMon)
            .f(L"NewPlayRate", (float)src.rate)
            .run();
        Ref pai = ocall(pm, L"GetAnimInstance");
        if (valid(pai))
        {
            Call gp(pai, L"Montage_GetPosition");
            gp.o(L"Montage", T.tgtMon);
            if (gp.run())
                Call(tai, L"Montage_SetPosition").o(L"Montage", T.tgtMon).f(L"NewPosition", gp.rf()).run();
        }
    }
}

// ACharacter::Crouch() cannot move a pawn whose CharacterMovement is deactivated, so the crouch is
// written straight onto the capsule/mesh: half-height shrinks by `drop`, the mesh lifts by the same
// amount (feet stay planted) and bIsCrouched is published for the anim BP. No CMC re-activation, so
// no locomotion drift comes back.
void tgt_crouch(Body &T, bool want, double now)
{
    Ref cap = pref(T.pawn, "CapsuleComponent");
    Ref mesh = pref(T.pawn, "Mesh");
    float hh = 0;
    const bool gotHh = valid(cap) && fcall(cap, L"GetScaledCapsuleHalfHeight", hh);
    if (!T.tgtCapFor.same(cap) || !(T.tgtHh0 > 1))
    {
        T.tgtCapFor = cap;
        T.tgtHh0 = gotHh && hh > 10 ? (double)hh : 88.0;
        T.tgtCrouch.reset();
        T.tgtCrAt = 0;
    }
    const bool cur = T.tgtCrouch.value_or(false);
    if (gotHh && !cur && (double)hh > T.tgtHh0 + 0.5)
        T.tgtHh0 = hh;
    if (FL("tgtcrouch", 1) != 1)
        return;
    if (valid(mesh) && !T.tgtMeshFor.same(mesh))
    {
        Vec3 b;
        T.tgtMeshFor = mesh;
        T.tgtMeshZ = x0::prop<Vec3>(mesh, "RelativeLocation", b) ? b.z : 0;
    }
    const double drop = FL("tgtcrdrop", 40);
    lg::CrouchPose cp = lg::tgt_crouch_pose(T.tgtHh0, drop, want);
    // The mesh lift is UE's ACharacter crouch compensation (actor drops by the shrink, mesh rises by it,
    // so the feet stay planted). It is only correct when the skeleton actually folds into a crouch --
    // i.e. when the pose leader drives the crouch clip; otherwise the hit proxy would float.
    const double meshDz = T.tgtPoseOk ? cp.mesh_dz : 0.0;
    if (cur == want && std::fabs(T.tgtCrDz - meshDz) < 0.01 && now - T.tgtCrAt < 2.0)
        return;
    bool ok = true;
    if (valid(cap))
        ok = Call(cap, L"SetCapsuleHalfHeight").f(L"HalfHeight", (float)cp.hh).b(L"bUpdateOverlaps", false).run();
    Vec3 ml;
    if (valid(mesh) && x0::prop<Vec3>(mesh, "RelativeLocation", ml))
    {
        const double wantZ = T.tgtMeshZ + meshDz;
        if (std::fabs(ml.z - wantZ) > 0.05)
            Call(mesh, L"K2_SetRelativeLocation")
                .v(L"NewLocation", Vec3{ml.x, ml.y, wantZ})
                .b(L"bSweep", false)
                .b(L"bTeleport", true)
                .run();
    }
    x0::prop_set<bool>(T.pawn, "bIsCrouched", want);
    T.tgtCrouch = want;
    T.tgtCrAt = now;
    T.tgtCrDz = meshDz;
    T.tgtCrouchN++;
    if (T.tgtCrouchN <= 8 || T.tgtCrouchN % 50 == 0)
    {
        bool isCr = false;
        x0::prop<bool>(T.pawn, "bIsCrouched", isCr);
        float nowHh = 0;
        fcall(cap, L"GetScaledCapsuleHalfHeight", nowHh);
        LOG(fmt("body.target_crouch ok=%s want=%d cur=%d hh_cm=%.1f n=%d mode=capsule base_cm=%.1f drop_cm=%.0f "
                "mesh_dz_cm=%.1f pose=%d",
                tf(ok), want ? 1 : 0, isCr ? 1 : 0, nowHh, T.tgtCrouchN, T.tgtHh0, drop, meshDz,
                T.tgtPoseOk ? 1 : 0));
    }
}

// Bone-level proof that the proxy's hit bodies track the pose the shooter sees: samples head, hand and
// thigh sockets on both meshes and reports the distance between them. A large delta means the proxy is
// not being posed by the mirrored clip, so its PhysicsAsset bodies sit somewhere the bullets are not.
void tgt_bones(Body &T, Body &P, double now)
{
    if (FL("tgtbones", 1) != 1 || now < T.tgtBoneAt)
        return;
    T.tgtBoneAt = now + 10;
    if (!body_ok(P) || V().far.on)
        return;
    Ref tm = pref(T.pawn, "Mesh"), pm = pref(P.pawn, "Mesh");
    if (!(valid(tm) && valid(pm)))
        return;
    const char *bones[] = {"jnt_head", "jnt_l_hand", "jnt_l_thigh"};
    double d[3] = {};
    for (int i = 0; i < 3; i++)
    {
        Vec3 a, b;
        if (!(rd_sock(tm, bones[i], a) && rd_sock(pm, bones[i], b)))
            return;
        d[i] = rd_dist(a, b);
    }
    LOG(fmt("body.target_bones d_head_cm=%.1f d_hand_cm=%.1f d_thigh_cm=%.1f pose=%d clip=%s", d[0], d[1], d[2],
            T.tgtPoseOk ? 1 : 0, lf_quote(lg::leaf_of(P.pm.clip.value_or(std::string()), '/')).c_str()));
}

void tgt_tick()
{
    Pl &s = V();
    Body &T = s.tgt;
    Body &P = s.pup;
    lg::RSnap r;
    bool hr = remote_snap(r);
    Vec3 lp;
    bool hl = local_pos(lp);
    if (hr && FL("kzsafe", 0) == 1 && !remote_in(r, "target"))
    {
        tg_park("kz");
        return;
    }
    if (!(hr && hl))
        return;
    double now = x0::now();
    if (s.far.on && !x0::is_host())
    {
        tg_park("far");
        return;
    }
    if (any_cine())
    {
        tg_park("cine");
        if (body_ok(T) && !T.tgtNoColl)
        {
            set_collision(T.pawn, false);
            T.tgtNoColl = true;
            LOG("body.target_coll on=0 why=cine");
        }
        return;
    }
    tg_back();
    if (!body_ok(T))
    {
        if (has(T.pawn))
        {
            std::string how = "gone";
            bool ok = true;
            if (T.uid && *T.uid > 0 && valid(local_pawn()))
            {
                how = "destroy_model_offline";
                ok = destroy_model(*T.uid);
            }
            LOG(fmt("body.target_drop why=invalid_pawn ok=%d how=%s", ok ? 1 : 0, how.c_str()));
            tg_note("invalid", -1);
            pup_flash_reset(T);
            tgt_pose_clear(T, "pawn_drop");
            T.pawn.reset();
            T.path.reset();
            T.uid.reset();
            T.setup = false;
            T.tgtNoColl = false;
            T.tgtMoved = false;
            T.tgtSpineLogged = false;
            T.tgtBoneAt = 0;
            T.retryAt = now + 2;
            publish_keep_uids();
            if (!valid(local_pawn()))
                body_lost();
        }
        if (P.spawnAt || (!body_ok(P) && !(s.far.on && x0::is_host())))
            return;
        T.force = s.far.on && x0::is_host();
        if (FL("avatar", 1) == 1 && now - r.recv < 5)
            pup_spawn(T, r, lp, now, "Nola_RemoteTarget", 4000, 6000, "target");
        return;
    }
    const bool fresh = !T.setup;
    bool okH = false, tickOn = false;
    int ovOff = 0, visOk = 0, paOff = 0, smTick = 0, meshColl = -1;
    HitCfg hb;
    if (fresh)
    {
        T.setup = true;
        T.tgtNoColl = false;
        T.tgtMoved = false;
        T.tgtSpineLogged = false;
        T.god = false;
        T.godAt = 0;
        T.deadAt.reset();
        pup_flash_reset(T);
        tg_note("ready", -1);
        okH = hide_actor(T.pawn, true);
        tickOn = Call(T.pawn, L"SetActorTickEnabled").b(L"bEnabled", true).run();
        for (const Ref &pc : comps(T.pawn, L"/Script/Engine.PrimitiveComponent"))
        {
            if (valid(pc) && Call(pc, L"SetGenerateOverlapEvents").b(L"bInGenerateOverlapEvents", false).run())
                ovOff++;
        }
        // Hidden actor skips RefreshBoneTransforms: keep bone hitboxes (PhysicsAsset) following the pawn.
        hb = tgt_hitbox_setup(T);
        visOk = hb.visOk;
        paOff = hb.paOff;
        smTick = hb.tick;
        T.tgtHitParts = hb.parts;
        T.tgtHitAt = now;
        tgt_pose_sync(T, P, now);
        {
            Ref mesh = pref(T.pawn, "Mesh");
            meshColl = tgt_ce(mesh);
            // A pose change must never leave the proxy without physics state: re-force the mode and
            // report what it settled on, which is the number that explains missing limb hitboxes.
            if (meshColl != -1 && !lg::tgt_ce_ok(meshColl) &&
                Call(mesh, L"SetCollisionEnabled").i(L"NewType", 3).run())
                meshColl = tgt_ce(mesh);
        }
        T.tgtBoneAt = 0;
        tgt_bones(T, P, now);
        const lg::TgtPoseMode pmode = lg::tgt_pose_mode((int)FL("tgtpose", 1));
        LOG(fmt("body.target_hitbox parts=%d pa=%d mesh_pa=%d coll=%d joints=%d phys=%d prof=%s prof_own=%s prof_src=%s "
                "prof_n=%d chans=%d pose=%d mode=%s ce=%d/%d/%d",
                hb.parts, hb.paN, hb.meshPa, hb.coll, hb.joints, hb.phys, hb.profName.c_str(), hb.profOwn.c_str(),
                hb.profSrc.c_str(), hb.prof, hb.chans, T.tgtPoseOk ? 1 : 0,
                pmode == lg::TgtPoseMode::mirror ? "mirror" : pmode == lg::TgtPoseMode::leader ? "leader" : "off",
                hb.ce0, hb.ce1, meshColl));
    }
    else if (now - T.tgtHitAt >= 2.0)
    {
        // Modular parts keep arriving after the spawn (armour/head slots), so re-scan and re-enable.
        T.tgtHitAt = now;
        // The hit proxy must never become visible (a posed mesh would render a second body).
        bool hig = false;
        if (x0::prop<bool>(T.pawn, "bHidden", hig) && !hig && hide_actor(T.pawn, true))
            LOG("body.target_hide again=1 why=unhidden");
        HitCfg rc = tgt_hitbox_setup(T);
        if (rc.parts != T.tgtHitParts || lg::tgt_ce_ok(rc.ce1) != lg::tgt_ce_ok(rc.ce0))
        {
            LOG(fmt("body.target_hitbox parts=%d new=%d pa=%d mesh_pa=%d coll=%d ce=%d/%d pose=%d", rc.parts,
                    rc.parts - T.tgtHitParts, rc.paN, rc.meshPa, rc.coll, rc.ce0, rc.ce1, T.tgtPoseOk ? 1 : 0));
            T.tgtHitParts = rc.parts;
        }
    }
    {
        // Mirroring runs faster than the leader path: a stale clip puts the proxy's bodies behind the
        // pose the shooter aims at.
        const double poseSecs =
            lg::tgt_pose_mode((int)FL("tgtpose", 1)) == lg::TgtPoseMode::leader ? 0.5 : 0.1;
        if (!fresh && now - T.tgtPoseAt >= poseSecs)
        {
            T.tgtPoseAt = now;
            tgt_pose_sync(T, P, now);
        }
    }
    tgt_bones(T, P, now);
    // Prevent night AI from turning on a phantom floating headlamp on the invisible remote target pawn
    if (!T.flFor.same(T.pawn))
    {
        pup_flash_reset(T);
        T.flFor = T.pawn;
    }
    {
        bool justLocked = false;
        if (!T.flLocked)
        {
            if (lock_npc_flashlight(T.pawn.address()))
            {
                T.flLocked = true;
                justLocked = true;
            }
            else
            {
                S().hl.lockFail++;
            }
        }
        Ref tfc = pref(T.pawn, "FlashlightComponent");
        if (valid(tfc) && (justLocked || !tfc.same(T.flComp)))
        {
            T.flComp = tfc;
            x0::call0(T.pawn, L"ForceTurnOffFlashlight");
        }
    }
    if (FL("tgtgod", 0) == 1 && now >= T.godAt)
    {
        T.godAt = now + 5;
        bool ok = false;
        if (!T.uid)
        {
            T.uid = guid_of(T.pawn);
            if (T.uid)
                publish_keep_uids();
        }
        if (T.uid)
        {
            Ref b = x0::first_of(L"CustomConsoleManagerBuild");
            ok = valid(b) &&
                 Call(b, L"XSetEntityUnkillableByUID").i(L"EntityUID", *T.uid).b(L"bGodModeState", true).run();
        }
        if (!T.god || !ok)
            LOG("body.target_unkillable ok=" + std::string(tf(ok)) + " uid=" + ostr(T.uid) +
                (ok ? "" : " why=call_failed"));
        T.god = ok;
    }
    tgt_still(T);
    tgt_walk(T);
    tgt_cmc(T);
    {
        lg::Mv mv = lg::mv_parse(rpart("MV").value_or(""));
        tgt_crouch(T, mv.c && *mv.c == "1", now);
    }
    lg::PupPos pos = (s.far.on || !body_ok(P)) ? lg::PupPos{} : P.pos;
    if (!pos.has)
    {
        pos.x = r.x;
        pos.y = r.y;
        pos.z = r.z;
    }
    {
        const double dxy = std::hypot(lp.x - pos.x, lp.y - pos.y);
        const double dz = std::fabs(lp.z - pos.z);
        const bool wantNoColl = T.tgtNoColl ? (dxy < 95.0 && dz < 200.0) : (dxy < 75.0 && dz < 180.0);
        if (wantNoColl != T.tgtNoColl || fresh)
        {
            set_collision(T.pawn, !wantNoColl);
            T.tgtNoColl = wantNoColl;
            LOG(fmt("body.target_coll on=%d why=%s", wantNoColl ? 0 : 1, wantNoColl ? "overlap" : "clear"));
        }
        if (fresh)
            LOG(fmt("body.target_hide ok=%s overlap_off=%d vis_ok=%d pa_off=%d sm_tick=%d actor_tick=%d mesh_coll=%d "
                    "coll=%d",
                    tf(okH), ovOff, visOk, paOff, smTick, tickOn ? 1 : 0, meshColl, wantNoColl ? 0 : 1));
        if (!fresh && T.tgtMoved && !T.tgtSpineLogged)
        {
            Ref mesh = pref(T.pawn, "Mesh");
            Vec3 aloc{}, sloc{};
            if (valid(mesh) && loc(T.pawn, aloc) && rd_sock(mesh, "jnt_spine_01", sloc))
            {
                T.tgtSpineLogged = true;
                LOG(fmt("body.target_spine d_cm=%.1f dz_cm=%.1f actor_z=%.0f spine_z=%.0f", rd_dist(aloc, sloc),
                        sloc.z - aloc.z, aloc.z, sloc.z));
            }
        }
    }
}

void tgt_fast()
{
    St &g = S();
    Pl &s = V();
    Body &T = s.tgt;
    Body &P = s.pup;
    if ((s.far.on && !x0::is_host()) || any_cine() || !body_ok(T) || !T.setup || T.parkOn)
        return;
    lg::RSnap r;
    if (!remote_snap(r))
        return;
    if (FL("kzsafe", 0) == 1 && !remote_in(r, "target"))
        return;
    double now = x0::now();
    lg::PupPos pos = (s.far.on || !body_ok(P)) ? lg::PupPos{} : P.pos;
    if (!pos.has)
    {
        pos.x = r.x;
        pos.y = r.y;
        pos.z = r.z;
    }
    if (!set_loc(T.pawn, Vec3{pos.x, pos.y, pos.z}))
        return;
    T.tgtMoved = true;
    if (const auto yw = (!s.far.on && body_ok(P) && P.yaw) ? P.yaw : r.yaw)
        set_yaw(T.pawn, *yw);
    float hpf = 0;
    if (!fcall(T.pawn, L"GetHP", hpf))
        return;
    double hp = hpf;
    bool alive = true;
    if (!bcall(T.pawn, L"IsAlive", alive))
        return;
    bool dead = !alive;
    if (dead && T.god && FL("tgtgod", 0) == 1)
    {
        bool first = !T.deadAt;
        if (first)
            T.deadAt = now;
        if (now - *T.deadAt < FL("tgtgodwait", 2))
        {
            dead = false;
            if (first)
            {
                T.held++;
                if (T.held <= 5 || T.held % 50 == 0)
                    LOG(fmt("body.target_lethal_held hp=%.1f ref=%s n=%d", hp, ostrd(T.ref).c_str(), T.held));
            }
        }
    }
    else
        T.deadAt.reset();
    if (dead)
    {
        LOG(fmt("body.target_dead hp=%.1f ref=%s retry_s=5", hp, ostrd(T.ref).c_str()));
        tg_note("dead", hp);
        if (FL("bodysafe", 1) != 1)
            hide_actor(T.pawn, true);
        pup_flash_clear(T);
        T.pawn.reset();
        T.path.reset();
        T.setup = false;
        T.tgtNoColl = false;
        T.ref.reset();
        T.retryAt = now + 5;
        return;
    }
    if (T.ref && hp < *T.ref - 0.05 && remote_down())
        T.ignored += *T.ref - hp;
    else if (T.ref && hp < *T.ref - 0.05)
    {
        m01::Dmg &D = s.dmg;
        double amount = (*T.ref - hp) * FL("dmgscale", 1);
        lg::HitIn hi;
        hi.ref = *T.ref;
        hi.hp = hp;
        hi.now = now;
        hi.px = pos.x;
        hi.py = pos.y;
        hi.pz = pos.z;
        hi.jump_until = s.jumpUntil;
        hi.quiet = g.quiet;
        hi.shot = g.shot;
        auto why = lg::hit_why(C, hi, amount, T.realAt);
        if (why)
        {
            D.dropped++;
            if (D.dropped <= 20 || D.dropped % 50 == 0)
                LOG(fmt("body.target_dmg_drop why=%s dmg=%.1f dropped=%d", lf_quote(*why).c_str(), amount,
                        (int)D.dropped));
        }
        else
        {
            D.seq++;
            D.total += amount;
            D.list.push_back(m01::DmgEvent{D.seq, amount, now});
            x0::io_urgent("dmg_out");
            hit_tgt(P, T, r, amount, now);
            bool al = false;
            bcall(T.pawn, L"IsAlive", al);
            LOG(fmt("body.target_dmg seq=%d dmg=%.1f hp_from=%.1f hp_to=%.1f total=%.1f alive=%s", (int)D.seq, amount,
                    *T.ref, hp, D.total, tf(al)));
        }
    }
    if (hp < lg::kTgtHp - 0.05)
    {
        Call(T.pawn, L"ForceSetHP").i(L"HP", (int64_t)lg::kTgtHp).run();
        if (fcall(T.pawn, L"GetHP", hpf))
            hp = hpf;
        float b = 0;
        if (fcall(T.pawn, L"GetBleeding", b) && b > 0 && Call(T.pawn, L"ForceSetBleeding").f(L"Bleeding", 0.0f).run())
        {
            T.bleedCleared++;
            float b2 = 0;
            fcall(T.pawn, L"GetBleeding", b2);
            if (T.bleedCleared <= 5 || T.bleedCleared % 50 == 0)
                LOG(fmt("body.target_bleed_clear from=%.2f to=%.2f n=%d", (double)b, (double)b2, T.bleedCleared));
        }
    }
    T.ref = hp;
}

void dup_hide(const Ref &o, const char *kind, const std::string &obj = std::string(), double maxhp = -1)
{
    St &s = S();
    bool h = true;
    if (!x0::prop<bool>(o, "bHidden", h))
        h = true;
    if (h)
        return;
    bool ok = hide_actor(o, true);
    s.dgN++;
    if (s.dgN <= 20 || s.dgN % 50 == 0)
    {
        std::string msg = std::string("body.dup_hide ok=") + tf(ok) + " kind=" + kind;
        if (!obj.empty())
            msg += " obj=" + lf_quote(obj);
        if (maxhp >= 0)
            msg += " maxhp=" + num(maxhp);
        msg += " n=" + lg::inum(s.dgN);
        LOG(msg);
    }
}
void dup_guard()
{
    St &s = S();
    if (FL("bodysafe", 1) == 1 && !s.wg.open)
        return;
    int nv = multi() ? x0::kMaxClients : 1;
    bool anySpawnWin = false;
    const bool pupRetry = FL("pupretry", 1) == 1;
    for (int v = 0; v < nv; ++v)
    {
        Pl &p = s.pl[v];
        if (p.tgt.spawnAt && p.tgt.hasBefore && p.tgt.hasSx)
            anySpawnWin = true;
        if (!pupRetry && p.pup.spawnAt && p.pup.hasBefore && p.pup.hasSx)
            anySpawnWin = true;
    }
    std::vector<Ref> pawns;
    if (anySpawnWin)
        pawns = x0::all_of(L"Pawn");
    for (int v = 0; v < nv; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        Body &T = p.tgt;
        Body &P = p.pup;
        Far &F = p.far;
        if (body_held(T))
            dup_hide(T.pawn, "hidden_target", x0::obj_name(T.pawn));
        for (Body *Q : {&T, &P})
        {
            if (!(Q->spawnAt && Q->hasBefore && Q->hasSx && !(pupRetry && Q == &P)))
                continue;
            for (const Ref &o : pawns)
            {
                if (!valid(o) || is_body(o))
                    continue;
                Vec3 q;
                if (!loc(o, q))
                    continue;
                if ((q.x - Q->sx) * (q.x - Q->sx) + (q.y - Q->sy) * (q.y - Q->sy) >= 800.0 * 800.0)
                    continue;
                std::string full = x0::full_name(o);
                if (Q->before.count(full) || full.find("BP_AI_Human_C") == std::string::npos || loot_body(o))
                    continue;
                double mh;
                if (!max_hp(o, mh) || mh < Q->hpLo || mh > Q->hpHi)
                    continue;
                dup_hide(o, "pre_adopt", x0::obj_name(o));
            }
        }
        bool farOn = F.on;
        if (farOn && body_held(P))
            dup_hide(P.pawn, "far_puppet");
        if (!farOn && valid(F.actor))
            dup_hide(F.actor, "near_farbody");
    }
    double now = x0::now();
    const uint64_t ep = x0::local_world_epoch();
    if (s.dgEpoch != ep)
    {
        s.dgEpoch = ep;
        s.dgSweepAt = now + 0.15;
        s.dgHpCache.clear();
        return;
    }
    if (now < s.dgSweepAt)
        return;
    s.dgSweepAt = now + 2;
    std::vector<lg::RSnap> rs;
    bool allHeld = true;
    for (int v = 0; v < nv; ++v)
    {
        CvScope cv(v);
        lg::RSnap r;
        if (V().gone || !remote_snap(r))
            continue;
        rs.push_back(r);
        if (!body_held(V().pup))
            allHeld = false;
    }
    if (rs.empty())
        return;
    const uint64_t cgen = x0::cache_gen();
    if (s.dgHpGen != cgen || s.dgHpCache.size() > 1024)
    {
        s.dgHpGen = cgen;
        s.dgHpCache.clear();
    }
    for (const Ref &o : x0::all_of(L"BP_AI_Human_C"))
    {
        if (!valid(o))
            continue;
        if (loot_body(o))
        {
            auto &f = s.ext.loot_reshow;
            if (f)
                f(o);
            continue;
        }
        if (is_body(o))
            continue;
        if (pupRetry)
        {
            bool fresh = false;
            for (const Pl &p : s.pl)
                if (p.pup.spawnAt && p.pup.hasBefore && !p.pup.before.count(x0::full_name(o)))
                    fresh = true;
            if (fresh)
                continue;
        }
        const uint64_t addr = o.address();
        auto hit = s.dgHpCache.find(addr);
        double mh = 0;
        if (hit != s.dgHpCache.end() && hit->second.idx == o.idx && hit->second.serial == o.serial)
        {
            mh = hit->second.mh;
        }
        else
        {
            if (!max_hp(o, mh))
                continue;
            if (mh != 100000 && mh != 5000)
                s.dgHpCache[addr] = St::DgHpEnt{o.idx, o.serial, mh};
        }
        if (mh == 100000 || mh == 5000)
        {
            Vec3 q;
            if (!loc(o, q))
                continue;
            bool near = false;
            for (const lg::RSnap &r : rs)
                if ((q.x - r.x) * (q.x - r.x) + (q.y - r.y) * (q.y - r.y) < 300.0 * 300.0)
                    near = true;
            if (near)
                dup_hide(o, "extra_body", x0::obj_name(o), mh);
            else if (FL("pupadopt", 1) == 1 && mh == 100000 && allHeld)
                dup_hide(o, "orphan_puppet", x0::obj_name(o));
            if (FL("pupadopt", 1) == 1 && mh == 100000)
            {
                uint64_t a = o.address();
                if (!s.nocol.count(a))
                {
                    s.nocol.insert(a);
                    no_collision(o);
                }
            }
        }
    }
}

void ns_tick()
{
    St &s = S();
    double t0 = x0::now(), now = t0;
    for (Pl &p : s.pl)
    {
        if (!p.hasCmo)
            continue;
        const Ref &cur = p.pup.pawn;
        if (!(valid(cur) && cur.address() == p.cmo.addr))
        {
            if (now - p.cmo.at < 0.25 && valid(p.cmo.a))
            {
                Ref cm = pref(p.cmo.a, "CharacterMovement");
                if (valid(cm))
                    Call(cm, L"SetComponentTickEnabled").b(L"bEnabled", true).run();
            }
            p.hasCmo = false;
        }
    }
    Ns &N0 = s.ns;
    if (FL("nsmooth", 0) != 1)
    {
        if (N0.made && N0.live)
        {
            for (Pl &p : s.pl)
                p.pup.nsYaw = false;
            for (auto &kv : N0.k)
                if (valid(kv.second.a) && kv.second.a.address() == kv.second.addr)
                    ns_stop(kv.second);
            N0.k.clear();
            N0.live = false;
            LOG("body.nsmooth_off");
        }
        return;
    }
    Ns &N = ns_st();
    N.live = true;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        Body &P = s.pl[v].pup;
        std::string key = pup_key(v);
        auto it = N.k.find(key);
        if (it != N.k.end())
        {
            GM &K = it->second;
            const Ref &cur = P.pawn;
            if (!(valid(cur) && cur.address() == K.addr))
            {
                if (now - K.k.at.value_or(0) < 0.25 && !K.k.stopped && valid(K.a))
                    ns_stop(K);
                N.k.erase(it);
            }
            else if (now - K.k.at.value_or(0) > 0.15 && !K.k.stopped)
                ns_stop(K);
        }
        auto ip = N.k.find(key);
        if (!(ip != N.k.end() && now - ip->second.k.at.value_or(0) <= 0.15))
            P.nsYaw = false;
    }
    lg::NsS &Sx = N.s;
    Sx.n++;
    double ms = (x0::now() - t0) * 1000;
    Sx.ms += ms;
    if (ms > Sx.msmax)
        Sx.msmax = ms;
    if (now - Sx.at >= 10)
    {
        if (FL("nslog", 0) == 1 && Sx.dr > 0)
        {
            LOG(fmt("body.nsmooth_stat10 pup_cmds=%d cmds=%d samples=%d smp20=%d period_ms=%.1f jit_ms=%.1f "
                    "ffv_avg=%.0f err_avg_cm=%.1f err_max_cm=%.0f snaps=%d created=%d fails=%d yaw=%s uro=false "
                    "cmoff_back=%d tick_avg_ms=%.2f tick_max_ms=%.2f",
                    Sx.pup, Sx.dr, Sx.smp, Sx.smp20, Sx.t_sum / std::max(1, Sx.ip_n) * 1000,
                    Sx.jit_sum / std::max(1, Sx.ip_n) * 1000, Sx.ffv_sum / std::max(1, Sx.ip_n),
                    Sx.es / std::max(1, Sx.en), Sx.emax, Sx.sn, Sx.mk, Sx.fail, FL("nsyaw", 0) == 1 ? "frame" : "10hz",
                    s.cmoBack, Sx.ms / std::max(1, Sx.n), Sx.msmax));
        }
        N.s = lg::ns_s0(now);
    }
}

void pup_frame()
{
    if (FL("avframe", 0) != 1 || FL("nsmooth", 0) != 1)
        return;
    St &s = S();
    Ns &N = ns_st();
    double now = x0::now();
    double yf = FL("avyawf", 20);
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        Body &P = s.pl[v].pup;
        if (!valid(P.pawn) || P.hidden || now - P.hbAt > 0.25)
        {
            P.yawF.reset();
            P.yawSent.reset();
            continue;
        }
        CvScope cv(v);
        const bool locked = whc_transform_locked(P, now);
        auto it = N.k.find(pup_key(v));
        if (it != N.k.end())
        {
            GM &g = it->second;
            if (g.addr == P.pawn.address())
            {
                if (locked)
                {
                    if (valid(g.pmc))
                        ns_stop(g);
                }
                else
                {
                    if (!s.pl[v].gone && !s.pl[v].far.on)
                    {
                        lg::RSnap r;
                        if (remote_snap(r) && !(FL("kzsafe", 0) == 1 && !remote_in(r, "puppet")))
                        {
                            if (!g.k.rt || *g.k.rt != r.recv)
                            {
                                auto rv = lg::r_vel(C, s.pl[v].rvel, r, now);
                                g.k.rt = r.recv;
                                N.s.smp++;
                                N.s.smp20++;
                                lg::ns_sample(C, g.k, r.x + FL("avoffx", 0), r.y, pf_z(P, r), std::nullopt, r.t, r.recv,
                                              rv.first, rv.second, 0.0, false);
                            }
                        }
                    }
                    if (g.k.has && !g.k.stopped && g.k.at && now - *g.k.at <= 0.15)
                        ns_drive(N, g, P.pawn, now);
                }
            }
        }
        if (!locked && !P.revAnim && yaw_frame(P, now) && P.yaw && !P.nsYaw)
        {
            if (!P.yawFor.same(P.pawn) || !P.yawF)
            {
                P.yawFor = P.pawn;
                P.yawF = *P.yaw;
                P.yawSent.reset();
            }
            else
            {
                double dt = std::min(std::max(now - P.yawFT, 0.001), 0.1);
                P.yawF = *P.yawF + lg::ang_diff(*P.yaw, *P.yawF) * (1 - std::exp(-dt * yf));
            }
            P.yawFT = now;
            if (!P.yawSent || std::fabs(lg::ang_diff(*P.yawF, *P.yawSent)) >= 0.05)
            {
                set_yaw(P.pawn, *P.yawF);
                P.yawSent = *P.yawF;
            }
        }
        else
        {
            P.yawF.reset();
            P.yawSent.reset();
        }
        if (P.flOn && !s.pl[v].far.on)
            aim_flash(P, v);
    }
}

bool body_remove(Body &B, const char *what)
{
    if (!has(B.pawn))
        return false;
    pup_flash_clear(B);
    pup_pda_clear(B);
    pup_rev_stop(B, false);
    pup_wounded_iso(B, false);
    pup_mute_bark(B, false);
    std::string how = "already_invalid", name = "?";
    bool ok = true;
    if (valid(B.pawn))
    {
        name = x0::obj_name(B.pawn);
        hide_actor(B.pawn, true);
        ok = false;
        if (B.uid && *B.uid > 0)
        {
            how = "destroy_model";
            ok = destroy_model(*B.uid);
        }
        if (!ok)
        {
            how = "destroy_actor";
            ok = destroy_actor(B.pawn);
        }
    }
    else if (B.uid && *B.uid > 0 && valid(local_pawn()))
    {
        how = "destroy_model_offline";
        ok = destroy_model(*B.uid);
    }
    std::string msg =
        std::string("body.remove ok=") + tf(ok) + " role=" + what + " obj=" + lf_quote(name) + " how=" + how;
    if (B.uid && *B.uid > 0)
        msg += " uid=" + lg::inum(*B.uid);
    LOG(msg);
    return true;
}
void view_gone(const char *why)
{
    Pl &p = V();
    bool had = has(p.pup.pawn) || has(p.tgt.pawn) || has(p.far.actor) || p.pup.spawnAt || p.tgt.spawnAt;
    if (had)
        LOG(std::string("body.view_gone why=") + lf_quote(why));
    body_remove(p.tgt, "target");
    body_remove(p.pup, "puppet");
    if (valid(p.far.actor))
        destroy_actor(p.far.actor);
    p = Pl{};
    p.gone = true;
}
bool view_check()
{
    Pl &p = V();
    const x0::Snap &sn = x0::remote(g_cv);
    const x0::Peer &pe = x0::peer(g_cv);
    const char *why = multi() ? lg::view_why(multi(), g_cv, x0::views(), sn.ok, pe.left, pe.bye)
                              : ((!sn.ok || pe.left) ? (pe.bye ? "bye" : "left") : nullptr);
    if (!why)
    {
        if (p.gone)
        {
            p.gone = false;
            LOG("body.view_back");
        }
        return false;
    }
    if (!p.gone)
        view_gone(why);
    return true;
}

bool g_ovInit = false;
Ref g_holdMo, g_holdAi, g_holdDone;
double g_holdDoneAt = -1e9;
std::unordered_set<std::string> g_unmappedSeen;
bool montage_playing(const Ref &ai, const Ref &mo)
{
    if (!valid(ai) || !valid(mo))
        return false;
    Call c(ai, L"Montage_IsPlaying");
    c.o(L"Montage", mo);
    return c.run() && c.rb();
}
void act_unmapped_note(const std::string &name, const Ref &comp)
{
    if (FL("nlogdebug", 0) == 0 || g_unmappedSeen.size() >= 256 || !g_unmappedSeen.insert(name).second)
        return;
    LOG(x0::LogLevel::Debug, fmt("body.local_act_unmapped montage=%s comp=%s", lf_quote(name).c_str(),
                                 lf_quote(x0::obj_name(comp)).c_str()));
}
void ensure_anim_ov()
{
    if (g_ovInit)
        return;
    g_ovInit = true;
    lg::ov_clear();
    g_unmappedSeen.clear();
    std::string txt;
    if (x0::data("pup_actions.tsv", txt))
        lg::ov_load_actions(txt);
    for (const auto &w : lg::anim_ov().warnings)
        LOG("body.anim_slot_collision " + w);
    if (x0::data("pup_wshot_anim.tsv", txt))
        lg::ov_load_wshot(txt);
    if (x0::data("pup_wreload_anim.tsv", txt))
        lg::ov_load_wreload(txt);
}
std::vector<Ref> g_wdViews;
double g_wdViewsAt = -1e9;
std::vector<Ref> g_wdNameTbs;
std::vector<int> g_wdNamePrevVis;
bool g_wdNameHidden = false;

int wd_name_slot(const Ref &tb)
{
    for (size_t i = 0; i < g_wdNameTbs.size(); ++i)
        if (g_wdNameTbs[i].same(tb))
            return (int)i;
    return -1;
}

void wounded_prompt_name_restore()
{
    if (!g_wdNameHidden)
        return;
    g_wdNameHidden = false;
    for (size_t i = 0; i < g_wdNameTbs.size(); ++i)
        if (valid(g_wdNameTbs[i]))
            Call(g_wdNameTbs[i], L"SetVisibility").i(L"InVisibility", g_wdNamePrevVis[i]).run();
    g_wdNameTbs.clear();
    g_wdNamePrevVis.clear();
}

// UE rewrites the prompt text from the prototype's NameTextKey every frame, so blanking at 20 Hz can
// never win the race (the error string flashes back between polls). Re-apply the collapse each frame.
void wounded_prompt_name_frame()
{
    if (!g_wdNameHidden)
        return;
    for (const Ref &tb : g_wdNameTbs)
    {
        if (!valid(tb))
            continue;
        x0::text_set(tb, "");
        Call(tb, L"SetVisibility").i(L"InVisibility", 1).run();
    }
}

// Downed peer's prompt has no NameTextKey (game shows an error string): blank + collapse NameText, restore after.
void wounded_prompt_name_tick(double now)
{
    int readyCount = 0;
    for (int v = 0; v < x0::kMaxClients; ++v)
        if (m01::wounded_prompt_ready(v))
            ++readyCount;
    Ref lp = local_pawn();
    if (readyCount == 0 || !valid(lp))
    {
        wounded_prompt_name_restore();
        return;
    }
    Ref tgt = ocall(lp, L"GetInteractionTarget");
    Ref ia = ocall(lp, L"GetInteractedActor");
    Ref ic = ocall(lp, L"GetInteractedComponent");
    Ref icOwn = valid(ic) ? ocall(ic, L"GetOwner") : Ref{};
    int matchedV = -1, fallbackV = -1;
    Vec3 me;
    const bool hasMe = local_pos(me);
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        if (!m01::wounded_prompt_ready(v))
            continue;
        const Body &P = VW(v).pup;
        if ((valid(tgt) && tgt.same(P.pawn)) || (valid(ia) && ia.same(P.pawn)) || (valid(ic) && ic.same(P.whc)) ||
            (valid(icOwn) && icOwn.same(P.pawn)))
        {
            matchedV = v;
            break;
        }
        // fallback: GetInteractionTarget may not report the wounded pawn; a downed peer within 350 cm counts
        if (fallbackV < 0 && hasMe && P.pos.has && std::hypot(me.x - P.pos.x, me.y - P.pos.y) < 350.0 &&
            std::fabs(me.z - P.pos.z) < 200.0)
            fallbackV = v;
    }
    // The co-located Nola_RemoteTarget hit proxy is one of our own bodies, not "another actor".
    // Treating it as one restored the widget text every poll and let the empty-NameTextKey string in.
    const bool other = lg::wd_other_actor(valid(tgt), valid(tgt) && is_body(tgt), valid(ia), valid(ia) && is_body(ia),
                                          valid(icOwn), valid(icOwn) && is_body(icOwn));
    if (now - g_wdViewsAt >= 0.25)
    {
        g_wdViewsAt = now;
        g_wdViews = x0::all_of(L"InteractView");
    }
    bool anyVisible = false;
    for (const Ref &iv : g_wdViews)
        if (valid(iv) && x0::call_b(iv, L"IsVisible", false))
        {
            anyVisible = true;
            break;
        }
    if (!lg::wd_prompt_show(matchedV >= 0, fallbackV >= 0, other, anyVisible))
    {
        wounded_prompt_name_restore();
        return;
    }
    // Blank + collapse NameText on every prompt instance the player can see; the game also mirrors the
    // HUD in more than one widget tree, so a single first_of() instance was not always the live one.
    bool found = false;
    for (const Ref &iv : g_wdViews)
    {
        if (!valid(iv))
            continue;
        Ref nameTb = pref(iv, "NameText");
        if (!valid(nameTb))
            continue;
        const bool ours = wd_name_slot(nameTb) >= 0;
        Call gv(nameTb, L"GetVisibility");
        const int vis = gv.run() ? (int)gv.ri() : 3;
        if (ours && vis == 1)
        {
            found = true;
            continue;
        }
        if (!ours && vis == 1)
            continue;
        if (!x0::call_b(iv, L"IsVisible", false))
            continue;
        found = true;
        if (ours)
            continue;
        if ((int)g_wdNameTbs.size() < 8)
        {
            g_wdNameTbs.push_back(nameTb);
            g_wdNamePrevVis.push_back(vis);
        }
    }
    if (!found)
    {
        wounded_prompt_name_restore();
        return;
    }
    g_wdNameHidden = true;
    wounded_prompt_name_frame();
}
void tick50()
{
    ensure_anim_ov();
    refresh_self_scan();
    bool gateOk = body_gate();
    if (!gateOk || !owns_avatar())
    {
        wounded_prompt_name_restore();
        return;
    }
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        if (p.gone)
            continue;
        if (FL("coretarget", 0) == 1)
            tgt_fast();
        pup_fast();
    }
    wounded_prompt_name_tick(x0::now());
}

void tick100()
{
    bool gateOk = body_gate();
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        if (view_check())
            continue;
        if (owns_avatar() && FL("coretarget", 0) == 1 && gateOk)
            tgt_tick();
        if (owns_avatar())
        {
            if (gateOk)
                pup_tick();
        }
        else if (gateOk && p.pup.state && body_held(p.pup))
        {
            p.pup.state.reset();
            LOG("body.puppet_mode on=0 why=no_set_anim_mode");
        }
    }
    ns_tick();
}

void tick250()
{
    dup_guard();
    if (!body_gate() || !owns_avatar())
        return;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        if (!p.gone)
            pup_flash(p.pup, p.far);
    }
}

void tick500()
{
    if (!body_gate() || !owns_avatar())
        return;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        if (!p.gone && !p.far.on && !p.pup.hidden)
            pup_armor(p.pup);
    }
}

void no_interact()
{
    St &s = S();
    if (FL("tgtnoint", 0) != 1)
        return;
    for (int v = 0; v < x0::kMaxClients; ++v)
    {
        CvScope cv(v);
        Pl &p = V();
        for (Body *B : {&p.tgt, &p.pup})
        {
            if (!valid(B->pawn))
                continue;
            Ref c = pref(B->pawn, "NPCComponent");
            bool act = false;
            if (!valid(c) || !x0::prop<bool>(c, "bIsInteractionActive", act) || !act)
                continue;
            if (!Call(c, L"SetInteractionActive").b(L"bActive", false).run())
                continue;
            s.niN++;
            bool now = false;
            std::string ns = x0::prop<bool>(c, "bIsInteractionActive", now) ? tf(now) : "nil";
            if (s.niN <= 5 || s.niN % 100 == 0)
                LOG(fmt("body.noint role=%s active=%s n=%d", B == &p.tgt ? "target" : "puppet", ns.c_str(), s.niN));
        }
    }
}

std::string emission_str()
{
    Ref med = mediator();
    bool on = false;
    if (bcall(med, L"IsEmissionActive", on))
        return tf(on);
    return "?";
}
bool raw_i64_seh(const uint8_t *p, size_t off, int64_t &out)
{
    __try
    {
        out = *reinterpret_cast<const int64_t *>(p + off);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
bool raw_i64(const Ref &o, size_t off, int64_t &out)
{
    if (!x0::is_a(o, L"Agent"))
        return false;
    x0::UObject *p = o.get();
    if (!p)
        return false;
    return raw_i64_seh(reinterpret_cast<const uint8_t *>(p), off, out);
}
std::string cap_str(const char *key, int def)
{
    x0::Val v = x0::flag(key);
    if (v.k == x0::Val::nil)
        return lg::inum(def);
    return FS(key);
}

void abp_guard()
{
    St &s = S();
    double md = FL("abpguard", 0);
    if (md == 0)
        return;
    Abg &G = s.abg;
    double now = x0::now();
    if (!G.reg)
    {
        G.reg = true;
        LOG("body.abp_init ok=true");
    }
    if (now < G.next)
        return;
    G.next = now + std::max(1.0, FL("abpsec", 2));
    std::string em = emission_str();
    auto addr_view = [&](uint64_t ad, bool &isT) -> int {
        isT = false;
        for (int v = 0; v < x0::kMaxClients; ++v)
        {
            const Pl &p = s.pl[v];
            if (valid(p.pup.pawn) && p.pup.pawn.address() == ad)
                return v;
            if (valid(p.tgt.pawn) && p.tgt.pawn.address() == ad)
            {
                isT = true;
                return v;
            }
        }
        return -1;
    };
    Vec3 lpos;
    bool hasL = local_pos(lpos);
    bool host = x0::is_host();
    bool gateOk = gate_open();
    int n = 0, bad = 0;
    std::vector<std::string> names;
    struct Act
    {
        Ref o;
        std::string tag, name;
        int v;
    };
    std::vector<Act> acts;
    for (const Ref &o : x0::all_of(L"BP_AI_Human_C"))
    {
        bool alive = false;
        if (!valid(o) || !bcall(o, L"IsAlive", alive) || !alive)
            continue;
        n++;
        int64_t h = 0, m = 0;
        bool hm = raw_i64(o, 0xAC8, h) && raw_i64(o, 0xAD0, m);
        Ref mesh = pref(o, "Mesh");
        Ref ai = ocall(mesh, L"GetAnimInstance");
        bool hum = human_class(ai);
        bool noCtl = hm ? (h == 0 && m == 0) : !hum;
        if (!noCtl)
            continue;
        bad++;
        std::string name = nm(o);
        uint64_t ad = o.address();
        bool isT = false;
        int bv = addr_view(ad, isT);
        std::string tag = bv < 0 ? "other" : isT ? "target" : "puppet";
        bool gate = gateOk && !s.pl[bv < 0 ? 0 : bv].far.on;
        names.push_back(name + "/" + tag);
        std::string key = name + "|" + tf(hum);
        if (!G.seen.count(key))
        {
            if (G.nseen > 500)
            {
                G.seen.clear();
                G.nseen = 0;
            }
            G.seen.insert(key);
            G.nseen++;
            double d = -1;
            Vec3 q;
            if (hasL && loc(o, q))
                d = std::sqrt((q.x - lpos.x) * (q.x - lpos.x) + (q.y - lpos.y) * (q.y - lpos.y) +
                              (q.z - lpos.z) * (q.z - lpos.z)) /
                    100;
            bool hb = false;
            std::string hid = x0::prop<bool>(o, "bHidden", hb) ? tf(hb) : "?";
            std::string mode = "?";
            if (valid(mesh))
            {
                Call gm(mesh, L"GetAnimationMode");
                if (gm.run())
                    mode = lg::inum(gm.ri());
            }
            LOG(fmt(
                "body.abp_missing role=%s obj=%s ctl=%s/%s inst=%s human=%s mode=%s hidden=%s dist_cm=%.0f emission=%s",
                tag.c_str(), lf_quote(name).c_str(), hm ? lg::inum(h).c_str() : "nil", hm ? lg::inum(m).c_str() : "nil",
                lf_quote(nm(ai)).c_str(), tf(hum), mode.c_str(), hid.c_str(), d >= 0 ? d * 100.0 : -1.0, em.c_str()));
        }
        if ((tag != "other" && md >= 2 && gate && (tag == "target" || owns_avatar())) ||
            (tag == "other" && md >= 3 && host && gate))
            acts.push_back(Act{o, tag, name, bv});
    }
    if (bad != G.lastBad)
    {
        G.lastBad = bad;
        std::string j;
        for (size_t i = 0; i < names.size() && i < 12; i++)
            j += (i ? "," : "") + names[i];
        LOG(fmt("body.abp_census alive=%d bad=%d emission=%s list=%s", n, bad, em.c_str(),
                j.empty() ? "none" : lf_quote(j).c_str()));
    }
    for (const Act &a : acts)
    {
        const std::string &role = a.tag;
        std::vector<double> q;
        for (double at : G.kill[role])
            if (now - at < 600)
                q.push_back(at);
        G.kill[role] = q;
        bool outro = role == "other";
        double cap = outro ? FL("abpmax3", 6) : FL("abpmax", 4);
        if ((double)q.size() >= cap)
        {
            auto c = G.cap.find(role);
            if (c == G.cap.end() || now - c->second > 600)
            {
                G.cap[role] = now;
                LOG("body.abp_cap role=" + role + " cap=" + (outro ? cap_str("abpmax3", 6) : cap_str("abpmax", 4)) +
                    " win_s=600");
            }
        }
        else
        {
            G.kill[role].push_back(now);
            CvScope cv(a.v < 0 ? g_cv : a.v);
            if (a.v < 0)
                g_inv = false;
            Body &P = s.pl[a.v < 0 ? 0 : a.v].pup;
            Body &T = s.pl[a.v < 0 ? 0 : a.v].tgt;
            if (role == "puppet" && a.o.same(P.pawn))
            {
                pup_flash_clear(P);
                pup_pda_clear(P);
                pup_rev_stop(P, false);
                pup_wounded_iso(P, false);
                pup_mute_bark(P, false);
            }
            else if (role == "target" && a.o.same(T.pawn))
                pup_flash_clear(T);
            hide_actor(a.o, true);
            bool okD = destroy_actor(a.o);
            if (role == "puppet")
            {
                pup_flash_reset(P);
                P.pawn.reset();
                P.path.reset();
                P.state.reset();
                P.uid.reset();
                P.wrlSlot.clear();
                P.wrlMon.reset();
                P.wd = false;
                P.wdOut = false;
                P.wdGod = false;
                P.wdPromptReady = false;
                P.wdHealed = false;
                P.wdBaseHoldSecs = 0.0;
                P.wdHealUntil = 0.0;
                P.whc.reset();
                P.hidden = false;
                P.closeHide = false;
                P.sleepAnim = false;
                P.sleepFail = false;
                P.sleepMon.reset();
                P.tgtNoColl = false;
                P.abpFor.reset();
                P.retryAt = now + 2;
                publish_keep_uids();
                if (!valid(local_pawn()))
                    body_lost();
            }
            else if (role == "target")
            {
                pup_flash_reset(T);
                T.pawn.reset();
                T.path.reset();
                T.uid.reset();
                T.setup = false;
                T.tgtNoColl = false;
                T.retryAt = now + 2;
                publish_keep_uids();
                if (!valid(local_pawn()))
                    body_lost();
            }
            LOG(fmt("body.abp_recycle ok=%s role=%s obj=%s n=%d cap=%d win_s=600", tf(okD), role.c_str(),
                    lf_quote(a.name).c_str(), (int)G.kill[role].size(), (int)cap));
        }
    }
}

void pup_ctl()
{
    Pl &s = V();
    double na = FL("pupnoai", 0);
    if (na == 0 || !owns_avatar())
        return;
    Body &P = s.pup;
    if (na >= 1 && body_ok(P) && gate_open() && !s.far.on && !P.naFor.same(P.pawn))
    {
        P.naFor = P.pawn;
        Ref c = ocall(P.pawn, L"GetController");
        std::vector<std::string> r;
        auto st = [&](const char *k, bool ok, const char *err) {
            r.push_back(std::string(k) + "=" + (ok ? "ok" : err));
        };
        if (valid(c))
        {
            Ref b = pref(c, "BrainComponent");
            if (!valid(b))
                st("brain", false, "no_brain");
            else
                st("brain", Call(b, L"StopLogic").s(L"Reason", L"nola").run(), "call_failed");
            st("tickctl", Call(c, L"SetActorTickEnabled").b(L"bEnabled", false).run(), "call_failed");
        }
        st("path", Call(P.pawn, L"TogglePathFollowingComponent").b(L"bEnable", false).run(), "call_failed");
        std::string j;
        for (size_t i = 0; i < r.size(); i++)
            j += (i ? " " : "") + r[i];
        LOG("body.pupnoai obj=" + lf_quote(nm(P.pawn)) + " ctl=" + lf_quote(nm(c)) + " " + j);
    }
}

void pup_ai()
{
    Pl &s = V();
    double md = FL("pupai", 1);
    if (md == 0 || !owns_avatar())
        return;
    Body &P = s.pup;
    Pai &Wp = s.pai;
    double now = x0::now();
    if (!body_ok(P) || !gate_open() || s.far.on)
    {
        Wp.hasBody = false;
        Wp.t0.reset();
        Wp.on.reset();
        return;
    }
    if (!Wp.hasBody || !Wp.body.same(P.pawn))
    {
        Wp.body = P.pawn;
        Wp.hasBody = true;
        Wp.t0.reset();
        Wp.on.reset();
    }
    bool thr = false;
    bcall(P.pawn, L"IsInThreat", thr);
    std::string name = valid(P.pawn) ? x0::obj_name(P.pawn) : std::string("?");
    if (thr != Wp.on.value_or(false))
    {
        Wp.on = thr;
        Wp.n++;
        if (now - Wp.logAt.value_or(-1e9) >= 5 || Wp.n <= 20)
        {
            Wp.logAt = now;
            LOG(fmt("body.pupai_threat threat=%s obj=%s n=%d", tf(thr), lf_quote(name).c_str(), Wp.n));
        }
    }
    if (!thr)
    {
        Wp.t0.reset();
        return;
    }
    if (!Wp.t0)
        Wp.t0 = now;
    if (md != 1 || now - *Wp.t0 < FL("pupais", 90))
        return;
    std::vector<double> q;
    for (double at : Wp.kill)
        if (now - at < 600)
            q.push_back(at);
    Wp.kill = q;
    double cap = FL("pupaimax", 2);
    if ((double)q.size() >= cap)
    {
        if (!Wp.capAt || now - *Wp.capAt > 600)
        {
            Wp.capAt = now;
            LOG(fmt("body.pupai_cap obj=%s dur_s=%.0f n=%d win_s=600", lf_quote(name).c_str(), now - *Wp.t0,
                    (int)q.size()));
        }
        return;
    }
    Wp.kill.push_back(now);
    std::string full = sfull(P.pawn);
    pup_flash_clear(P);
    pup_pda_clear(P);
    pup_rev_stop(P, false);
    pup_wounded_iso(P, false);
    pup_mute_bark(P, false);
    tgt_pose_clear(V().tgt, "pupai_recycle");
    hide_actor(P.pawn, true);
    std::string how = "destroy_actor";
    bool ok = false;
    if (P.uid && *P.uid > 0)
    {
        how = "destroy_model";
        ok = destroy_model(*P.uid);
    }
    if (!ok)
    {
        how = "destroy_actor";
        ok = destroy_actor(P.pawn);
    }
    if (!full.empty())
        P.bad.insert(full);
    LOG(fmt("body.pupai_recycle ok=%s obj=%s dur_s=%.0f how=%s n=%d cap=%d win_s=600", tf(ok), lf_quote(name).c_str(),
            now - *Wp.t0, how.c_str(), (int)Wp.kill.size(), (int)cap));
    P.pawn.reset();
    P.path.reset();
    P.state.reset();
    P.hidden = false;
    P.closeHide = false;
    P.tgtNoColl = false;
    P.abpFor.reset();
    P.naFor.reset();
    P.uroFor.reset();
    P.uroMesh.reset();
    P.nullMeshAt.reset();
    P.uid.reset();
    P.wrlSlot.clear();
    P.wrlMon.reset();
    P.wd = false;
    P.wdOut = false;
    P.wdGod = false;
    P.wdPromptReady = false;
    P.wdHealed = false;
    P.wdBaseHoldSecs = 0.0;
    P.wdHealUntil = 0.0;
    P.whc.reset();
    P.sleepAnim = false;
    P.sleepFail = false;
    P.sleepMon.reset();
    P.retryAt = now + 2;
    publish_keep_uids();
    if (!valid(local_pawn()))
        body_lost();
    Wp.hasBody = false;
    Wp.t0.reset();
    Wp.on.reset();
}

void anim_fix()
{
    St &s = S();
    double fx = FL("pupanimfix", 0);
    if (fx != 0 && !s.afOff)
    {
        s.afOff = true;
        LOG("body.animfix_skip why=deprecated val=" + lf_quote(FS("pupanimfix")));
    }
}

void off_tick()
{
    St &s = S();
    Offt &O = s.offt;
    x0::Val fv = x0::flag("offtick");
    double k = fv.k == x0::Val::nil ? 0 : (fv.k == x0::Val::s ? lg::tonum(fv.sv).value_or(0) : fv.num());
    if (k <= 0 && !O.saved)
        return;
    Ref KS = x0::find_path(L"/Script/Engine.Default__KismetSystemLibrary");
    Ref pw = local_pawn();
    if (!(valid(KS) && valid(pw)))
        return;
    auto get = [&](const char *n, double &v) -> bool {
        Call c(KS, L"GetConsoleVariableFloatValue");
        c.s(L"VariableName", W(n));
        if (!c.run())
            return false;
        v = c.rf();
        return true;
    };
    auto put = [&](const char *n, const std::string &v) -> bool {
        return Call(KS, L"ExecuteConsoleCommand")
            .o(L"WorldContextObject", pw)
            .s(L"Command", W(std::string(n) + " " + v))
            .run();
    };
    auto gs = [&](const char *n) -> std::string {
        double v;
        return get(n, v) ? num(v) : std::string("nil");
    };
    if (k > 0)
    {
        int want = lg::offt_want(k);
        const uint64_t ep = x0::local_world_epoch();
        const double now = x0::now();
        if (O.saved && O.doneEpoch == ep && O.doneWant == want)
        {
            if (O.rechecked || now < O.recheckAt)
                return;
        }
        if (!O.saved)
        {
            O.saved = true;
            O.sv.clear();
            for (const auto &cv : lg::kOfftCv)
            {
                double v = 0;
                bool got = get(cv.name, v);
                if (!got || v == want)
                    O.sv[cv.name] = CvSaved{cv.def, true};
                else
                    O.sv[cv.name] = CvSaved{v, false};
            }
            auto fmtv = [](const CvSaved &c) { return c.isint ? lg::inum((int64_t)c.v) : num(c.v); };
            LOG(fmt("body.offtick_save mid=%s far=%s rate=%s want=%d", fmtv(O.sv[lg::kOfftCv[0].name]).c_str(),
                    fmtv(O.sv[lg::kOfftCv[1].name]).c_str(), lf_quote(FS("offtick")).c_str(), want));
        }
        bool allOk = true;
        for (const auto &cv : lg::kOfftCv)
        {
            double cur = 0;
            bool hc = get(cv.name, cur);
            if (hc && cur == want)
                continue;
            put(cv.name, lg::inum(want));
            double nw = 0;
            bool hn = get(cv.name, nw);
            if (!(hn && nw == want))
                allOk = false;
            if (O.set >= (int)(sizeof lg::kOfftCv / sizeof lg::kOfftCv[0]))
                O.again++;
            O.set++;
            if (O.set <= 20 || O.set % 100 == 0)
                LOG(fmt("body.offtick_set ok=%s cvar=%s from=%s to=%s want=%d reapply=%d",
                        (hn && nw == want) ? "true" : "false", cv.name, hc ? num(cur).c_str() : "nil",
                        hn ? num(nw).c_str() : "nil", want, O.again));
        }
        if (allOk)
        {
            if (O.doneEpoch == ep && O.doneWant == want)
                O.rechecked = true;
            else
            {
                O.doneEpoch = ep;
                O.doneWant = want;
                O.recheckAt = now + 5.0;
                O.rechecked = false;
            }
        }
        else
        {
            O.doneEpoch = 0;
            O.doneWant = -1;
        }
    }
    else
    {
        for (const auto &cv : lg::kOfftCv)
        {
            auto it = O.sv.find(cv.name);
            if (it == O.sv.end())
                continue;
            std::string v = it->second.isint ? lg::inum((int64_t)it->second.v) : num(it->second.v);
            put(cv.name, v);
            LOG(fmt("body.offtick_restore cvar=%s want=%s cur=%s", cv.name, v.c_str(), gs(cv.name).c_str()));
        }
        O.saved = false;
        O.sv.clear();
        O.set = 0;
        O.doneEpoch = 0;
        O.doneWant = -1;
        O.recheckAt = -1;
        O.rechecked = false;
    }
}

void tick1000()
{
    no_interact();
    abp_guard();
    int nv = multi() ? x0::kMaxClients : 1;
    for (int v = 0; v < nv; ++v)
    {
        CvScope cv(v);
        if (V().gone)
            continue;
        pup_ctl();
        pup_ai();
    }
    anim_fix();
    off_tick();
    publish_keep_uids();
    {
        HlStat &h = S().hl;
        double now = x0::now();
        if (h.at == 0)
            h.at = now;
        if (now - h.at >= 10.0)
        {
            if (h.on || h.off || h.rebind || h.emRetry || h.lockFail)
            {
                LOG(fmt("body.headlamp_stat10 on=%d off=%d rebind=%d em_retry=%d lock_fail=%d", h.on, h.off, h.rebind,
                        h.emRetry, h.lockFail));
                h.on = h.off = h.rebind = h.emRetry = h.lockFail = 0;
            }
            h.at = now;
        }
        s2m_audio::db_log_10s(now);
    }
}

std::string g_detPath;
bool g_detOn = false;
double g_detAt = 0;
std::string det_find(const Ref &pawn)
{
    bool on = false;
    if (FL("padet", 1) != 1 || !bcall(pawn, L"IsDetectorInHands", on))
        on = false;
    double now = x0::now();
    if (on && (!g_detOn || now >= g_detAt))
    {
        std::string found;
        for (const Ref &sc : comps(pawn, L"/Script/Engine.SkeletalMeshComponent"))
        {
            if (!valid(sc))
                continue;
            Ref a = ocall(sc, L"GetSkeletalMeshAsset");
            if (!valid(a))
                continue;
            std::string p = sfull(a);
            if (lg::det_path(p))
            {
                found = p;
                break;
            }
        }
        if (found != g_detPath || !g_detOn)
            LOG("body.local_det on=1 mesh=" + (found.empty() ? std::string("default") : lf_quote(found)));
        g_detPath = found;
        g_detAt = now + 2;
    }
    if (!on && g_detOn)
        LOG("body.local_det on=0");
    g_detOn = on;
    s2m_audio::db_note_local_det(on);
    return lg::det_tag(on, g_detPath);
}

std::string g_artSpec;
bool g_artOn = false;
double g_artAt = 0;
bool art_find(const Ref &pawn)
{
    static x0::FastCall fcInsp;
    bool on = false;
    if (FL("paart", 1) != 1 || !fcInsp.call_b(pawn, L"IsInspectingArtifact", on))
        on = false;
    s2m_audio::db_note_local_art_inspect(on);
    double now = x0::now();
    if (on && (!g_artOn || (g_artSpec.empty() && now >= g_artAt)))
    {
        Ref act;
        Call ga(pawn, L"GetAttachedActors");
        ga.b(L"bResetArray", true);
        if (ga.run())
        {
            for (const Ref &a : ga.rarr(L"OutActors"))
            {
                if (valid(a) && x0::is_a(a, L"Artifact"))
                {
                    act = a;
                    break;
                }
            }
        }
        if (!valid(act))
        {
            Vec3 pp{};
            bool hasPp = loc(pawn, pp);
            double bestD2 = 1e30;
            for (const Ref &a : x0::all_of(L"Artifact", 0.0))
            {
                if (!valid(a))
                    continue;
                Ref par = ocall(a, L"GetAttachParentActor");
                Ref own = ocall(a, L"GetOwner");
                if (par.same(pawn) || own.same(pawn))
                {
                    act = a;
                    break;
                }
                if (!hasPp)
                    continue;
                bool hid = false;
                if (x0::prop<bool>(a, "bHidden", hid) && hid)
                    continue;
                Vec3 ap{};
                if (!loc(a, ap))
                    continue;
                double dz = ap.z - pp.z;
                if (dz < -20.0 || dz > 160.0)
                    continue;
                double d2 = (ap.x - pp.x) * (ap.x - pp.x) + (ap.y - pp.y) * (ap.y - pp.y);
                if (d2 <= 180.0 * 180.0 && d2 < bestD2)
                {
                    bestD2 = d2;
                    act = a;
                }
            }
        }
        if (valid(act))
        {
            lg::ArtVis vis;
            auto read_xf = [](const Ref &c, Vec3 &l, Rot &r, Vec3 &s) {
                return x0::prop<Vec3>(c, "RelativeLocation", l) && x0::prop<Rot>(c, "RelativeRotation", r) &&
                       x0::prop<Vec3>(c, "RelativeScale3D", s);
            };
            auto read_mats = [](const Ref &c, std::vector<std::string> &mats) {
                Call nm(c, L"GetNumMaterials");
                if (!nm.run())
                    return;
                int n = std::min((int)nm.ri(), 8);
                mats.reserve((size_t)n);
                for (int i = 0; i < n; ++i)
                {
                    Call gm(c, L"GetMaterial");
                    gm.i(L"ElementIndex", i);
                    Ref m = gm.run() ? gm.ro() : Ref{};
                    mats.push_back(valid(m) ? sfull(m) : std::string());
                }
            };
            for (const Ref &sc : comps(act, L"/Script/Engine.StaticMeshComponent"))
            {
                bool visOk = false;
                if (!valid(sc) || !bcall(sc, L"IsVisible", visOk) || !visOk)
                    continue;
                Ref sm = pref(sc, "StaticMesh");
                if (!valid(sm))
                    continue;
                std::string mp = sfull(sm);
                if (mp.find("SM_cha_bpa_01") != std::string::npos)
                    continue;
                Vec3 l{}, s{1, 1, 1};
                Rot r{};
                if (!read_xf(sc, l, r, s))
                    continue;
                lg::ArtMesh am;
                am.skel = false;
                am.path = std::move(mp);
                read_mats(sc, am.mats);
                am.tx = l.x;
                am.ty = l.y;
                am.tz = l.z;
                am.rp = r.pitch;
                am.ry = r.yaw;
                am.rr = r.roll;
                am.sx = s.x;
                am.sy = s.y;
                am.sz = s.z;
                vis.meshes.push_back(std::move(am));
                if (vis.meshes.size() >= 8)
                    break;
            }
            if (vis.meshes.size() < 8)
            {
                for (const Ref &sc : comps(act, L"/Script/Engine.SkeletalMeshComponent"))
                {
                    bool visOk = false;
                    if (!valid(sc) || !bcall(sc, L"IsVisible", visOk) || !visOk)
                        continue;
                    Ref sm = ocall(sc, L"GetSkeletalMeshAsset");
                    if (!valid(sm))
                        continue;
                    Vec3 l{}, s{1, 1, 1};
                    Rot r{};
                    if (!read_xf(sc, l, r, s))
                        continue;
                    lg::ArtMesh am;
                    am.skel = true;
                    am.path = sfull(sm);
                    read_mats(sc, am.mats);
                    am.tx = l.x;
                    am.ty = l.y;
                    am.tz = l.z;
                    am.rp = r.pitch;
                    am.ry = r.yaw;
                    am.rr = r.roll;
                    am.sx = s.x;
                    am.sy = s.y;
                    am.sz = s.z;
                    vis.meshes.push_back(std::move(am));
                    if (vis.meshes.size() >= 8)
                        break;
                }
            }
            for (const Ref &nc : comps(act, L"/Script/Niagara.NiagaraComponent"))
            {
                bool actv = false;
                if (!valid(nc) || !bcall(nc, L"IsActive", actv) || !actv)
                    continue;
                std::string ncn = x0::obj_name(nc);
                if (ncn.find("Strafe") != std::string::npos || ncn.find("Fake") != std::string::npos)
                    continue;
                Ref sys = ocall(nc, L"GetAsset");
                if (!valid(sys))
                    continue;
                Vec3 l{}, s{1, 1, 1};
                Rot r{};
                if (!read_xf(nc, l, r, s))
                    continue;
                lg::ArtVfx av;
                av.path = sfull(sys);
                av.tx = l.x;
                av.ty = l.y;
                av.tz = l.z;
                av.rp = r.pitch;
                av.ry = r.yaw;
                av.rr = r.roll;
                av.sx = s.x;
                av.sy = s.y;
                av.sz = s.z;
                vis.vfx.push_back(std::move(av));
                if (vis.vfx.size() >= 6)
                    break;
            }
            g_artSpec = lg::art_encode(vis);
            LOG(fmt("body.local_art on=1 actor=%s meshes=%d vfx=%d", lf_quote(x0::obj_name(act)).c_str(),
                    (int)vis.meshes.size(), (int)vis.vfx.size()));
        }
        g_artAt = now + 0.2;
    }
    if (!on && g_artOn)
    {
        g_artSpec.clear();
        g_artAt = 0;
        LOG("body.local_art on=0");
    }
    else if (!on)
    {
        g_artSpec.clear();
    }
    g_artOn = on;
    return on;
}

bool hr_rd(const void *p, void *out, size_t n)
{
    return rd_seh(p, out, n);
}
int g_hrF = -1;
bool hr_safe(uint64_t pawn)
{
    uint64_t rec = 0;
    uint16_t f = 0;
    bool ok = pawn && hr_rd(reinterpret_cast<void *>(pawn + s2n::off::kObjData), &rec, 8) && rec &&
              hr_rd(reinterpret_cast<void *>(rec + s2n::off::kObjHolsterFlags), &f, 2);
    g_hrF = ok ? f : -1;
    return ok && (f & 0x20);
}
bool g_hRelax = false;
std::string weapon_str()
{
    St &s = S();
    if (FL("pupweapon", 1) != 1)
        return "";
    refresh_self_scan();
    Ref pawn = local_pawn();
    if (!valid(pawn))
    {
        s.self.lastPawn = 0;
        s.self.has = false;
        s.self.wname.clear();
        s.self.str.clear();
        s.self.at = 0;
        s.self.eqType = -2;
        s.eqNextAt = 0;
        g_artOn = false;
        g_artSpec.clear();
        g_artAt = 0;
        s2m_audio::db_note_local_art_inspect(false);
        return "";
    }
    uint64_t pa = pawn.address();
    if (pa != s.self.lastPawn)
    {
        s.self.lastPawn = pa;
        s.self.has = false;
        s.self.wname.clear();
        s.self.str.clear();
        s.self.at = 0;
        s.self.eqType = -2;
        s.eqNextAt = 0;
    }
    std::string dt = det_find(pawn);
    if (art_find(pawn))
    {
        g_hRelax = false;
        return "W2~bh~" + x0::look_put("W1~~~A" + g_artSpec);
    }
    if (FL("pathold", 1) == 1)
    {
        Call et(pawn, L"GetMainHandEquipType");
        int64_t t = et.run() ? et.ri() : -1;
        if (t != s.self.eqType)
        {
            s.self.eqType = t;
            LOG("body.local_eqtype eqtype=" + lg::inum(t));
        }
        if (lg::pa_throwable(t) && !(t == 6 && FL("pabolt", 1) == 1))
        {
            g_hRelax = false;
            return "W1~~";
        }
    }
    Ref w = ocall(pawn, L"GetWeaponInHandsMeshComponent");
    if (valid(w) && !dt.empty())
    {
        Ref wa0 = ocall(w, L"GetSkeletalMeshAsset");
        if (valid(wa0) && lg::det_path(sfull(wa0)))
            w = Ref{};
    }
    if (!valid(w))
    {
        bool rx = false;
        if (dt.empty() && FL("pahrelax", 1) == 1 && s.self.has)
        {
            Call et(pawn, L"GetMainHandEquipType");
            bool blk = false;
            rx = et.run() && et.ri() == 0 && !(bcall(pawn, L"ShouldBlockEquipMainHandActions", blk) && blk) &&
                 !(FL("pahrsafe", 1) == 1 && hr_safe(pawn.address()));
        }
        if (rx != g_hRelax)
            LOG(std::string("body.local_holster relax=") + tf(rx) + " flags=" + lg::inum(g_hrF));
        g_hRelax = rx;
        if (rx)
            return "W2~" + lg::pa_famc(C, s.self.str) + "~" + x0::look_put(s.self.str);
        return dt.empty() ? std::string("W1~~") : "W2~bh~" + x0::look_put("W1~~" + dt);
    }
    g_hRelax = false;
    std::string wname = x0::obj_name(w);
    SelfLook &c = s.self;
    double now = x0::now();
    const bool wChanged = !(c.has && c.wname == wname);
    if (wChanged || (c.emptyStatics && now >= c.at) || (FL("pwrescan", 0) == 1 && now >= c.at))
    {
        if (wChanged)
        {
            c.changedAt = now;
            c.emptyRescans = 0;
        }
        std::string part, meshPath;
        std::vector<std::string> statics;
        Ref wa = ocall(w, L"GetSkeletalMeshAsset");
        if (valid(wa))
        {
            Call k(w, L"GetAttachSocketName");
            std::string sock;
            if (k.run())
                sock = k.rn();
            meshPath = sfull(wa);
            part = meshPath + "@@" + wname + "@" + sock;
        }
        std::set<std::string> known{wname};
        std::vector<Ref> list = comps(pawn, L"/Script/Engine.StaticMeshComponent");
        for (int pass = 0; pass < 4; pass++)
        {
            for (const Ref &sc : list)
            {
                bool vis = false;
                if (!valid(sc) || !bcall(sc, L"IsVisible", vis) || !vis)
                    continue;
                std::string scn = x0::obj_name(sc);
                if (known.count(scn))
                    continue;
                Ref par = ocall(sc, L"GetAttachParent");
                if (!valid(par))
                    continue;
                std::string pn = x0::obj_name(par);
                if (!known.count(pn))
                    continue;
                Ref sm = pref(sc, "StaticMesh");
                if (!valid(sm))
                    continue;
                std::string smPath = sfull(sm);
                if (FL("pupammo", 1) == 1 &&
                    (smPath.find("bullet") != std::string::npos || smPath.find("shell") != std::string::npos))
                    continue;
                Vec3 l, k;
                Rot rr;
                if (!x0::prop<Vec3>(sc, "RelativeLocation", l) || !x0::prop<Rot>(sc, "RelativeRotation", rr) ||
                    !x0::prop<Vec3>(sc, "RelativeScale3D", k))
                    continue;
                known.insert(scn);
                Call ks(sc, L"GetAttachSocketName");
                std::string ssock;
                if (ks.run())
                    ssock = ks.rn();
                if (statics.size() < 32)
                    statics.push_back(fmt("%s>%s>%s>%s>%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f", scn.c_str(),
                                          pn.c_str(), ssock.c_str(), smPath.c_str(), l.x, l.y, l.z, rr.pitch, rr.yaw,
                                          rr.roll, k.x, k.y, k.z));
            }
        }
        std::sort(statics.begin(), statics.end());
        std::string old = c.has ? c.str : std::string();
        bool hadOld = c.has;
        std::string j;
        for (size_t i = 0; i < statics.size(); i++)
            j += (i ? "|" : "") + statics[i];
        if (!statics.empty())
        {
            c.emptyStatics = false;
            c.emptyRescans = 0;
            if (!meshPath.empty())
            {
                if (c.lastStatics.size() >= 64 && !c.lastStatics.count(meshPath))
                    c.lastStatics.clear();
                c.lastStatics[meshPath] = {wname, j};
            }
        }
        else
        {
            c.emptyStatics = !part.empty();
            if (!wChanged)
                c.emptyRescans++;
            if (c.emptyRescans >= 2 && !meshPath.empty())
                c.lastStatics.erase(meshPath);
            if (!meshPath.empty() && (now - c.changedAt <= 1.5))
            {
                auto it = c.lastStatics.find(meshPath);
                if (it != c.lastStatics.end() && !it->second.statics.empty())
                {
                    j = it->second.statics;
                    if (!it->second.wname.empty() && it->second.wname != wname)
                    {
                        std::string needle = ">" + it->second.wname + ">";
                        std::string repl = ">" + wname + ">";
                        size_t pos = 0;
                        while ((pos = j.find(needle, pos)) != std::string::npos)
                        {
                            j.replace(pos, needle.size(), repl);
                            pos += repl.size();
                        }
                    }
                }
            }
        }
        c.has = true;
        c.wname = wname;
        c.meshPath = meshPath;
        c.str = "W1~" + part + "~" + j;
        if (c.emptyStatics)
            c.at = now + (c.emptyRescans == 0 ? 0.5 : (c.emptyRescans == 1 ? 1.0 : FL("pwscan", 3)));
        else
            c.at = now + FL("pwscan", 3);
        if (!(hadOld && old == c.str))
            LOG("body.local_wpn part=" + lf_quote(lead_at(part)) + " statics=" + lg::inum((int64_t)statics.size()) +
                " bytes_b=" + lg::inum((int64_t)c.str.size()));
    }
    std::string ws = c.str + dt;
    return "W2~" + lg::pa_famc(C, ws) + "~" + x0::look_put(ws);
}
lg::AcTx g_acTx;
double g_lastRvAt = -1.0;
double g_fallSince = -1.0;
Ref g_acPawn;
std::vector<Ref> g_acComps;
double g_acCompAt = 0;
int g_acN = 0;
lg::VzRange g_vzLocal;
int g_vzLocalN = 0;
lg::HitSt g_hit;
void hit_poll(const Ref &pawn, double now)
{
    float hp = 0;
    if (x0::is_client() || !fcall(pawn, L"GetHP", hp))
        return;
    double prev = g_hit.hp;
    if (!lg::hit_feed(C, g_hit, hp, now))
        return;
    std::string why;
    auto rel = hit_rel(pawn, why);
    const char *side = rel ? lg::hit_side(*rel) : nullptr;
    g_hitN++;
    bool sent = lg::ac_hit(C, g_acTx, side, now);
    if (g_hitN <= 50 || g_hitN % 50 == 0)
        LOG(fmt("body.local_hit hp_from=%.1f hp_to=%.1f side=%s act=%s %s src=%d n=%d", prev, (double)hp,
                side ? side : "nil", sent ? (*g_acTx.id + lg::inum(g_acTx.seq)).c_str() : "none", why.c_str(),
                (int)FL("pahitsrc", 1), g_hitN));
}
std::string ix_probe()
{
    Ref a = ocall(local_pawn(), L"GetInteractedActor");
    if (!valid(a))
        return std::string();
    bool obj = x0::is_a(a, L"Obj");
    return lg::ix_body(C, x0::obj_name(a), obj, obj ? x0::call_b(a, L"IsAlive", true) : true);
}
std::string ac_poll(const Ref &pawn)
{
    ensure_anim_ov();
    double now = x0::now();
    if (FL("paix", 1) == 1 && s2m_ixtap::install(&ix_probe))
    {
        std::string act;
        if (s2m_ixtap::take(act) && lg::ac_ix(C, g_acTx, act, now))
        {
            g_acN++;
            if (g_acN <= 50 || g_acN % 50 == 0)
                LOG(fmt("body.local_ix act=%s%d obj=%s n=%d stat=%s", g_acTx.id->c_str(), g_acTx.seq,
                        lf_quote(act).c_str(), g_acN, lf_quote(s2m_ixtap::stat()).c_str()));
        }
    }
    if (g_acTx.lhOn)
    {
        bool open = s2m_items::lockMine().has_value() || s2m_items::stashOpen();
        Vec3 lp{};
        bool hasPos = loc(pawn, lp);
        float hp = -1;
        if (!fcall(pawn, L"GetHP", hp))
            hp = -1;
        if (const char *why = lg::lh_tick(C, g_acTx, open, hasPos, lp.x, lp.y, hp, now))
            LOG(fmt("body.local_loot_end why=%s seq=%d dur_s=%.1f seen=%s", why, g_acTx.seq, now - g_acTx.at,
                    tf(g_acTx.lhSeen)));
    }
    if (!g_acPawn.same(pawn) || now >= g_acCompAt)
    {
        g_acComps = comps(pawn, L"/Script/Engine.SkeletalMeshComponent");
        g_acPawn = pawn;
        g_acCompAt = now + 5;
    }
    hit_poll(pawn, now);
    bool v = false;
    if (FL("pavt", 1) == 1 && bcall(pawn, L"IsVaulting", v) && lg::ac_vault(C, g_acTx, v, now))
    {
        g_acN++;
        if (g_acN <= 50 || g_acN % 50 == 0)
            LOG(fmt("body.local_vault act=%s%d n=%d", g_acTx.id->c_str(), g_acTx.seq, g_acN));
    }
    Vec3 vp;
    if (FL("pavt", 1) == 1 && loc(pawn, vp) && lg::vz_track(g_vzLocal, v, vp.z, now) && ++g_vzLocalN <= 50)
        LOG(fmt("body.vaultz_local_end z0_cm=%.0f min_cm=%.0f max_cm=%.0f rise_cm=%.0f dur_s=%.2f", g_vzLocal.z0,
                g_vzLocal.lo, g_vzLocal.hi, g_vzLocal.hi - g_vzLocal.z0, now - g_vzLocal.t0));
    bool pdaOpen = false;
    if (FL("papda", 1) == 1)
    {
        static x0::FastCall fcPda;
        fcPda.call_b(pawn, L"IsUsingPDA", pdaOpen);
    }
    if (const char *pdaWhy = lg::ac_pda_tick(C, g_acTx, pdaOpen, now))
        LOG(fmt("body.local_pda act=%s seq=%d", pdaWhy, g_acTx.seq));
    std::string key, name;
    double rvAt = s2m::damage::revive_start_at();
    bool suppressRevMontage = false;
    if (rvAt > 0 && now - rvAt < 4.1 && FL("revnative", 1) == 1)
    {
        suppressRevMontage = true;
        if (rvAt != g_lastRvAt && now - rvAt < 1.0)
        {
            g_lastRvAt = rvAt;
            if (lg::ac_force(C, g_acTx, "rv", now, 0.5))
            {
                g_acN++;
                if (g_acN <= 50 || g_acN % 50 == 0)
                    LOG(fmt("body.local_act act=rv%d src=revive_native n=%d", g_acTx.seq, g_acN));
            }
        }
    }
    else if (rvAt > 0 && now - rvAt < 1)
    {
        key = "rv" + lg::inum((int64_t)(rvAt * 1000));
        name = "revive";
    }
    if (!suppressRevMontage)
    {
        if (g_acTx.holdOn && !montage_playing(g_holdAi, g_holdMo))
        {
            g_holdDone = g_holdMo;
            g_holdDoneAt = now;
            g_acTx.holdOn = false;
            g_acTx.id.reset();
            g_holdMo.reset();
            g_holdAi.reset();
            LOG(fmt("body.local_act_hold_end why=montage_done seq=%d dur_s=%.1f", g_acTx.seq, now - g_acTx.at));
        }
        std::string hitId;
        Ref hitMo, hitAi;
        bool sup = false;
        for (const Ref &c : g_acComps)
        {
            if (!key.empty() || sup)
                break;
            if (!valid(c))
                continue;
            Ref ai = ocall(c, L"GetAnimInstance");
            if (!valid(ai))
                continue;
            Ref mo = ocall(ai, L"GetCurrentActiveMontage");
            if (!valid(mo))
                continue;
            name = x0::obj_name(mo);
            if (lg::ac_suppressed(name))
            {
                sup = true;
                break;
            }
            auto acid = lg::ac_of(C, name);
            if (!acid)
            {
                act_unmapped_note(name, c);
                continue;
            }
            hitId = *acid;
            hitMo = mo;
            hitAi = ai;
            key = lg::inum((int64_t)mo.address()) + ":" + name;
            break;
        }
        if (sup)
        {
            // The exit montage matched a suppress rule, so drop the hold now instead of
            // waiting for the held montage's blend-out tail.
            if (g_acTx.holdOn)
            {
                g_holdDone = g_holdMo;
                g_holdDoneAt = now;
                g_acTx.holdOn = false;
                g_acTx.id.reset();
                g_holdMo.reset();
                g_holdAi.reset();
                LOG(fmt("body.local_act_hold_end why=suppress montage=%s", lf_quote(name).c_str()));
            }
            key.clear();
            name.clear();
        }
        else if (!key.empty() && lg::ac_is_hold(hitId))
        {
            // A released or suppressed montage lingers in GetCurrentActiveMontage
            // during blend-out. Only a montage that stopped and came back after the release
            // window may replay the hold; the blend-out tail can never re-latch it.
            const bool replay = lg::ac_hold_replay(g_holdDone.same(hitMo), montage_playing(hitAi, hitMo),
                                                   now - g_holdDoneAt, 0.5);
            if (g_holdDone.same(hitMo) && !replay && now - g_holdDoneAt < 2.0)
                key.clear();
            else if (replay || !g_acTx.holdOn || !g_holdMo.same(hitMo))
            {
                g_holdMo = hitMo;
                g_holdAi = hitAi;
                g_holdDone.reset();
                g_acTx.holdOn = true;
                g_acTx.seq = g_acTx.seq % 999 + 1;
                g_acTx.id = hitId;
                g_acTx.at = now;
                g_acN++;
                if (g_acN <= 50 || g_acN % 50 == 0)
                    LOG(fmt("body.local_act_hold act=%s%d src=%s n=%d", hitId.c_str(), g_acTx.seq,
                            lf_quote(name).c_str(), g_acN));
                key.clear();
            }
            else
            {
                g_holdMo = hitMo;
                key.clear();
            }
        }
        if (lg::ac_feed(C, g_acTx, key, name, now))
        {
            g_acTx.holdOn = false;
            g_holdMo.reset();
            g_holdAi.reset();
            g_acN++;
            if (g_acN <= 50 || g_acN % 50 == 0)
                LOG(fmt("body.local_act act=%s%d src=%s n=%d", g_acTx.id->c_str(), g_acTx.seq, lf_quote(name).c_str(),
                        g_acN));
        }
    }
    return lg::ac_token(C, g_acTx, now);
}
int g_lnTx = 0, g_lnN = 0;
bool g_flTx = false;
std::string mv_str()
{
    if (FL("pupmove", 0) <= 0)
    {
        g_fallSince = -1.0;
        return "";
    }
    Ref pawn = local_pawn();
    if (!valid(pawn))
    {
        g_fallSince = -1.0;
        return "";
    }
    Ref cm = pref(pawn, "CharacterMovement");
    static x0::FastCall fcCrouch, fcCmCrouch, fcAim, fcFall, fcJump, fcCmFall, fcLeanL, fcLeanR, fcClimb, fcFlash;
    bool b = false;
    int c = 0, a = 0;
    if (fcCrouch.call_b(pawn, L"IsCrouching", b))
        c = b ? 1 : 0;
    else if (valid(cm) && fcCmCrouch.call_b(cm, L"IsCrouching", b))
        c = b ? 1 : 0;
    if (fcAim.call_b(pawn, L"IsAiming", b))
        a = b ? 1 : 0;
    if (!a && g_hRelax)
        a = 2;
    if (FL("pupanim", 0) == 1)
    {
        int l = (FL("paladder", 1) == 1 && fcClimb.call_b(pawn, L"IsClimbing", b) && b) ? 1 : 0;
        bool falling = false, jumping = false;
        if (fcJump.call_b(pawn, L"IsJumping", b))
            jumping = b;
        if (fcFall.call_b(pawn, L"IsFalling", b))
            falling = b;
        else if (valid(cm) && fcCmFall.call_b(cm, L"IsFalling", b))
            falling = b;
        int f = lg::fall_hold(C, g_fallSince, falling, jumping, l == 1, x0::now());
        std::string at = ac_poll(pawn);
        int ln = 0;
        if (FL("palean", 1) == 1)
        {
            if (fcLeanL.call_b(pawn, L"IsLeaningLeft", b) && b)
                ln = -1;
            else if (fcLeanR.call_b(pawn, L"IsLeaningRight", b) && b)
                ln = 1;
        }
        if (ln != g_lnTx)
        {
            g_lnTx = ln;
            g_lnN++;
            if (g_lnN <= 50 || g_lnN % 50 == 0)
                LOG(fmt("body.local_lean dir=%s n=%d", ln < 0 ? "left" : ln > 0 ? "right" : "none", g_lnN));
        }
        bool fl = false;
        fcFlash.call_b(pawn, L"IsEnabledFlashlight", fl);
        if (fl != g_flTx)
        {
            g_flTx = fl;
            LOG(fmt("body.local_flash on=%d", fl ? 1 : 0));
        }
        int lc = lg::mv_lcode(l == 1, ln, fl);
        if (!at.empty())
            return fmt("#MV:%d,%d,%d,%d,%s", c, a, f, lc, at.c_str());
        if (FL("paladder", 1) == 1 || lc)
            return fmt("#MV:%d,%d,%d,%d", c, a, f, lc);
        return fmt("#MV:%d,%d,%d", c, a, f);
    }
    g_fallSince = -1.0;
    return fmt("#MV:%d,%d", c, a);
}
std::string fh_str()
{
    if (FL("pupfeet", 0) != 1)
        return "";
    Ref cap = pref(local_pawn(), "CapsuleComponent");
    float h = 0;
    static x0::FastCall fcHalfH;
    if (valid(cap) && fcHalfH.call_f(cap, L"GetScaledCapsuleHalfHeight", h) && h > 1)
        return fmt("#FH:%.1f", (double)h);
    return "";
}
} // namespace

namespace m01
{
x0::Ref puppet()
{
    return S().pl[0].pup.pawn;
}
x0::Ref target()
{
    return S().pl[0].tgt.pawn;
}
x0::Ref far_body()
{
    return S().pl[0].far.actor;
}
x0::Ref puppet(int view)
{
    return VW(view).pup.pawn;
}
x0::Ref puppet_weapon(int view)
{
    const auto &w = VW(view).pup.wcomps;
    return !w.empty() && w[0].valid() ? w[0] : x0::Ref{};
}
x0::Ref target(int view)
{
    return VW(view).tgt.pawn;
}
void ff_flinch(int view, double amount, const std::string &bone)
{
    if (FL("pahitff", 1) != 1)
        return;
    CvScope cv(view);
    Pl &s = V();
    lg::RSnap r;
    Vec3 lp, tp;
    Rot tr;
    if (!remote_snap(r) || !body_ok(s.pup) || !body_ok(s.tgt) || !local_pos(lp) || !loc(s.tgt.pawn, tp) ||
        !rot(s.tgt.pawn, tr))
        return;
    double bearing = nola::math::rad_to_deg(std::atan2(lp.y - tp.y, lp.x - tp.x));
    double rel = lg::ang_diff(bearing, tr.yaw);
    int zone = bone.find("head") != std::string::npos || bone.find("neck") != std::string::npos ? 0
               : (bone.find("spine_01") != std::string::npos || bone.find("pelvis") != std::string::npos ||
                  bone.find("thigh") != std::string::npos || bone.find("calf") != std::string::npos ||
                  bone.find("foot") != std::string::npos)
                   ? 3
                   : (rel > 0 ? 2 : 1);
    hit_tgt(s.pup, s.tgt, r, amount, x0::now(), rel, zone);
}
void note_throw()
{
    if (lg::ac_force(C, g_acTx, "th", x0::now(), FL("pathgap", 2.5)))
    {
        g_acN++;
        LOG(fmt("body.local_throw act=th%d n=%d", g_acTx.seq, g_acN));
    }
}
double last_th_at()
{
    return lg::ac_th_at(C, g_acTx, x0::now());
}
void note_partner_shot(int view)
{
    if (view >= 0 && view < x0::kMaxClients)
        g_shN[view]++;
}
bool wounded_prompt_ready(int view)
{
    const Body &P = VW(view).pup;
    return FL("revnative", 1) == 1 && P.wd && P.wdPromptReady && valid(P.pawn) && valid(P.whc);
}
x0::Ref wounded_hold_comp(int view)
{
    const Body &P = VW(view).pup;
    return (P.wd && valid(P.whc)) ? P.whc : x0::Ref{};
}
void note_wounded_heal(int view)
{
    CvScope cv(view);
    Body &P = V().pup;
    const double now = x0::now();
    P.wdHealed = true;
    P.wdHealUntil = now + 6.3;
    pup_wounded_iso(P, false);
    pup_mute_bark(P, true);
    LOG(fmt("body.puppet_heal_native view=%d", view));
}
bool remote_detector(int view, std::string &detSid)
{
    detSid.clear();
    if (!view_live(view) || x0::peer(view).state != x0::Peer::up)
        return false;
    const Pl &pl = VW(view);
    std::optional<std::string> det = pl.pup.det;
    if (!det && (!valid(pl.pup.pawn) || pl.far.on) && FL("padet", 1) == 1)
    {
        std::string x1;
        if (x0::rpart("@W", x1, view))
        {
            size_t h = x1.find('#');
            if (h != std::string::npos)
                x1.resize(h);
            std::string wHash, wFam;
            if (lg::w2_parse(x1, wHash, wFam))
            {
                std::string t;
                x1 = x0::look_get(wHash, t) ? t : std::string();
            }
            std::string d, art;
            if (!x1.empty() && !(FL("paart", 1) == 1 && lg::w_art(x1, art)) && lg::w_det(x1, d))
                det = d;
        }
    }
    if (!det)
        return false;
    std::string m = lg::det_model(det->empty() ? std::string(lg::kDetDef) : *det);
    if (m == "bear")
        detSid = "Bear";
    else if (m == "veles")
        detSid = "Veles";
    else if (m == "gilka")
        detSid = "Gilka";
    else
        detSid = "Echo";
    return true;
}
x0::Ref far_body(int view)
{
    return VW(view).far.actor;
}
int view_of_body(const x0::Ref &r)
{
    bool t = false;
    return body_view(r, t);
}
void bodies(std::vector<x0::Ref> &out)
{
    for (const Pl &p : S().pl)
    {
        if (has(p.tgt.pawn))
            out.push_back(p.tgt.pawn);
        if (has(p.pup.pawn))
            out.push_back(p.pup.pawn);
    }
}
bool view_live(int view)
{
    return view >= 0 && view < x0::kMaxClients && (view == 0 || (multi() && view < x0::views())) && !S().pl[view].gone;
}
bool is_m1_body(const x0::Ref &r)
{
    return is_body(r);
}
bool pend_body(const x0::Ref &r)
{
    if (!valid(r))
        return false;
    std::string full;
    bool named = false;
    for (Pl &p : S().pl)
        for (Body *Q : {&p.tgt, &p.pup})
        {
            if (!(Q->spawnAt && Q->hasBefore && Q->hasSx))
                continue;
            if (!named)
            {
                named = true;
                full = x0::full_name(r);
                if (full.find("BP_AI_Human_C") == std::string::npos)
                    return false;
            }
            bool isPup = Q == &p.pup;
            double mh;
            Vec3 q;
            if (!max_hp(r, mh) || !loc(r, q))
                continue;
            if (!lg::pend_hit(!isPup, Q->before.count(full) > 0, mh, Q->hpLo, Q->hpHi, q.x - Q->sx, q.y - Q->sy,
                              isPup ? FL("pupadoptr", 5000) : 800))
                continue;
            if (Q->pendSeen != full)
            {
                Q->pendSeen = full;
                LOG(std::string("body.pend_seen role=") + (isPup ? "puppet" : "target") +
                    " obj=" + lf_quote(leaf_dot(full)) + " maxhp=" + num(mh));
            }
            return true;
        }
    return false;
}
bool is_own_body(const x0::Ref &r)
{
    if (is_m1_body(r))
        return true;
    if (pawn_out(r))
        return true;
    if (pend_body(r))
        return true;
    for (auto &c : S().own)
        if (c.second && c.second(r))
            return true;
    return false;
}
bool body_gate()
{
    return FL("bodysafe", 1) != 1 || S().wg.open;
}
bool far_on()
{
    return S().pl[0].far.on;
}
bool far_on(int view)
{
    return VW(view).far.on;
}
bool world_held()
{
    return FL("bodysafe", 1) == 1 && FL("qhold", 1) == 1 && S().wg.hold.held;
}
int quests_held()
{
    return quests_pending();
}
bool sm_tick_off(const uint8_t *p)
{
    __try
    {
        return p[0x83] == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
bool quest_graph_held()
{
    x0::Ref m = x0::first_of(L"ScenarioManager");
    auto *p = reinterpret_cast<const uint8_t *>(m.get());
    if (!p)
        return false;
    return sm_tick_off(p);
}
bool spawn_pending()
{
    for (const Pl &p : S().pl)
        if (p.pup.spawnAt.has_value() || p.tgt.spawnAt.has_value())
            return true;
    return false;
}
bool adopt_pending()
{
    for (const Pl &p : S().pl)
        if (p.pup.hasBefore || p.tgt.hasBefore)
            return true;
    return false;
}
std::optional<int64_t> puppet_uid()
{
    return S().pl[0].pup.uid;
}
std::optional<int64_t> target_uid()
{
    return S().pl[0].tgt.uid;
}
std::optional<int64_t> puppet_uid(int view)
{
    return VW(view).pup.uid;
}
std::optional<int64_t> target_uid(int view)
{
    return VW(view).tgt.uid;
}
std::string puppet_state()
{
    return S().pl[0].pup.state ? *S().pl[0].pup.state : std::string("nil");
}
bool target_parked()
{
    return S().pl[0].tgt.parkOn.has_value();
}
bool target_parked(int view)
{
    return VW(view).tgt.parkOn.has_value();
}
void target_note(const char *why, double hp)
{
    CvScope cv(0);
    g_inv = false;
    tg_note(why, hp);
}
void target_park(const char *why)
{
    CvScope cv(0);
    g_inv = false;
    tg_park(why);
}
void target_back()
{
    CvScope cv(0);
    g_inv = false;
    tg_back();
}
void target_note(int view, const char *why, double hp)
{
    CvScope cv(view);
    tg_note(why, hp);
}
void target_park(int view, const char *why)
{
    CvScope cv(view);
    tg_park(why);
}
void target_back(int view)
{
    CvScope cv(view);
    tg_back();
}
Dmg &dmg()
{
    return S().pl[0].dmg;
}
Dmg &dmg(int view)
{
    return VW(view).dmg;
}
void note_local_shot(const x0::Vec3 &o, const x0::Vec3 &d)
{
    S().shot = lg::Shot{x0::now(), o.x, o.y, o.z, d.x, d.y, d.z};
}
void note_anom_quiet(double x, double y, double r, double until_t)
{
    S().quiet = lg::Quiet{x, y, r, until_t};
}
double jump_until()
{
    return S().pl[0].jumpUntil.value_or(0);
}
double jump_until(int view)
{
    return VW(view).jumpUntil.value_or(0);
}
void add_own_check(x0::Mod m, OwnCheck f)
{
    S().own.emplace_back(m, std::move(f));
}
Ext &ext()
{
    return S().ext;
}
} // namespace m01

X0_MODULE(bodies)
{
    x0::hot::on_shutdown([] {
        g_finShuttingDown.store(true, std::memory_order_release);
        s2m_audio::db_note_local_art_inspect(false);
        s2m_audio::db_note_local_det(false);
        g_acTx = lg::AcTx{};
        g_holdMo.reset();
        g_holdAi.reset();
        g_holdDone.reset();
        g_holdDoneAt = -1e9;
        g_unmappedSeen.clear();
        g_lastRvAt = -1.0;
        g_fallSince = -1.0;
        g_wdViews.clear();
        g_wdViewsAt = -1e9;
        lg::ov_clear();
        g_ovInit = false;
        if (!x0::on_game_thread())
            return;
        wounded_prompt_name_restore();
        for (LookE &le : S().farLook)
        {
            le.sk.reset();
            le.matRefs.clear();
        }
        for (Pl &pl : S().pl)
        {
            pup_pda_clear(pl.pup);
            pup_rev_stop(pl.pup, false);
            pup_wounded_iso(pl.pup, false);
            pup_mute_bark(pl.pup, false);
            destroy_wcomps(pl.pup);
            body_remove(pl.tgt, "target");
            body_remove(pl.pup, "puppet");
            if (valid(pl.far.actor))
                destroy_actor(pl.far.actor);
            drop_body(pl.pup);
            drop_body(pl.tgt);
            pl.far = Far{};
        }
        g_artOn = false;
        g_artSpec.clear();
        g_artAt = 0;
        g_detOn = false;
        g_detPath.clear();
        g_detAt = 0;
        S().self = SelfLook{};
    });
    auto &I = x0::iface();
    I.puppet = [] { return m01::puppet(); };
    I.target = [] { return m01::target(); };
    I.is_own_body = [](const x0::Ref &r) { return m01::is_own_body(r); };
    I.body_gate = [] { return m01::body_gate(); };
    x0::own_tag(MOD, "@W", [] { return weapon_str(); });
    x0::own_tag(MOD, "MV", [] { return mv_str(); });
    x0::own_tag(MOD, "FH", [] { return fh_str(); });
    x0::own_tag(MOD, "AB", [] { return ab_str(); });
    x0::own_tag(MOD, "EQ", [] { return eq_str(); });
    x0::own_tag(MOD, "DB", [] { return s2m_audio::out_db(); });
    x0::every(MOD, "bodies50", x0::Rate::t50, [] { tick50(); });
    x0::every(MOD, "bodies100", x0::Rate::t100, [] { tick100(); });
    x0::every(MOD, "bodies250", x0::Rate::t250, [] { tick250(); });
    x0::every(MOD, "bodies500", x0::Rate::t500, [] { tick500(); });
    x0::every(MOD, "bodies1000", x0::Rate::t1000, [] { tick1000(); });
    x0::on_flag(MOD, "offtick", [](const std::string &, const x0::Val &, const x0::Val &) {
        Offt &O = S().offt;
        O.doneEpoch = 0;
        O.doneWant = -1;
        O.recheckAt = -1;
        O.rechecked = false;
    });
    x0::every(MOD, "bodiesFrame", x0::Rate::frame, [] {
        tick_frame();
        pup_frame();
        vz_frame();
        wounded_prompt_name_frame();
        s2m_audio::db_frame();
    });
    x0::bodies_v().puppet = [](int v) { return m01::puppet(v); };
    x0::bodies_v().target = [](int v) { return m01::target(v); };
    x0::status(MOD, [] {
        St &s = S();
        Pl &p = s.pl[0];
        std::string o =
            fmt("bodies: puppet=%s estado=%s target=%s dano_total=%.1f far=%s gate=%s", tf(valid(p.pup.pawn)),
                m01::puppet_state().c_str(), tf(valid(p.tgt.pawn)), p.dmg.total, tf(p.far.on), tf(s.wg.open));
        uint64_t rm = g_roLkMiss.load(std::memory_order_relaxed), lm = g_lnLkMiss.load(std::memory_order_relaxed),
                 am = g_abLkMiss.load(std::memory_order_relaxed);
        if (rm || lm || am)
            o += fmt(" lkmiss=%llu/%llu/%llu", (unsigned long long)rm, (unsigned long long)lm, (unsigned long long)am);
        if (multi())
        {
            for (int v = 0; v < x0::views(); ++v)
            {
                Pl &q = s.pl[v];
                o += fmt(" | pid %d: puppet=%s target=%s dano=%.1f%s", x0::view_pid(v), tf(valid(q.pup.pawn)),
                         tf(valid(q.tgt.pawn)), q.dmg.total, q.gone ? " fora" : "");
            }
        }
        return o;
    });
}
