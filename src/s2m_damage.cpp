#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "s2m_damage.h"
#include "s2m_damage_dot_logic.h"
#include "s2m_damage_downaggro_logic.h"
#include "s2m_damage_godkeep_logic.h"
#include "s2m_damage_nd_logic.h"
#include "s2m_damage_notice_logic.h"
#include "s2m_damage_relmir_logic.h"
#include "s2m_damage_rescue_logic.h"
#include "s2m_damage_scene_logic.h"
#include "s2m_hitshield.h"
#include "s2m_bodies.h"
#include "s2m_lock.h"
#include "s2m_lshold_api.h"
#include "s2m_session.h"
#include "s2m_travel.h"
#include "s2m_text.h"
#include "nola_fs.h"
#include "s2n_stimm.h"
#include "s2x_archetype.h"
#include "s2x_extern.h"
#include "s2x_ui.h"
#include "s2n_rel_core.h"
#include "nola_diag.h"
#include "nola_time.h"
#include "s2r_net.h"
#include "s2r_x0.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#if __has_include(<polyhook2/Detour/x64Detour.hpp>)
#include <atomic>
#include <polyhook2/Detour/x64Detour.hpp>
#include "nola_seh.h"
#include "s2x_hot.h"
#define S2M_DAMAGE_HAS_DETOUR 1
#else
#define S2M_DAMAGE_HAS_DETOUR 0
#endif

namespace s2m::damage
{
bool wh_detour_active();
namespace
{
using x0::Call;
using x0::Ref;
using x0::Rot;
using x0::Vec3;

const double PI = 3.14159265358979323846;

x0::Flag F_dmgin("dmgin"), F_dmgtest("dmgtest"), F_dmgmode("dmgmode"), F_dmgap10("dmgap10"), F_dmgmax("dmgmax"),
    F_dmgcap("dmgcap"), F_dmgspawn("dmgspawn"), F_dmgfloor("dmgfloor"), F_dmgdown("dmgdown"),
    F_dmgdeadhold("dmgdeadhold"), F_cine("cine"), F_lifeguard("lifeguard"), F_downhp("downhp"), F_downsecs("downsecs"),
    F_downfreeze("downfreeze"), F_revivehp("revivehp"), F_reviveradius("reviveradius"), F_revivesecs("revivesecs"),
    F_downgod("downgod"), F_downdie("downdie"), F_downdot("downdot", int64_t{1}), F_reviveitem("reviveitem"),
    F_reviveheal("reviveheal"), F_bothdie("bothdie"), F_lifegod("lifegod"), F_bothdown("bothdown"),
    F_dieload("dieload"), F_tgtsafe("tgtsafe"), F_tgtdiag("tgtdiag"), F_shotdetect("shotdetect"), F_shotdmg("shotdmg"),
    F_shotlag("shotlag"), F_shotpad("shotpad"), F_shotattr("shotattr"), F_repsync("repsync"), F_repfoe("repfoe"),
    F_repecho("repecho"), F_repechocd("repechocd"), F_relfoe("relfoe"), F_relmir("relmir"), F_relmirs("relmirs"),
    F_relmirr("relmirr"), F_relmirtol("relmirtol"), F_downnoweap("downnoweap"), F_revnobag("revnobag"),
    F_downcam("downcam"), F_downhands("downhands"), F_downhold("downhold"), F_downfx("downfx"),
    F_friendlyfire("friendlyfire"), F_revwait("revwait", 3.3), F_ffscale("ffscale"), F_ffswallow("ffswallow"),
    F_meleesync("meleesync"), F_mdprimary("mdprimary"), F_mdwin("mdwin"), F_mdmaxr("mdmaxr"),
    F_deathneutral("deathneutral"), F_testgod("testgod"), F_revmsg("revmsg", int64_t{1}),
    F_dmgchain("dmgchain", int64_t{1}), F_dmgfoco("dmgfoco", int64_t{0}), F_revnative("revnative", int64_t{1}),
    F_pahitnd("pahitnd", int64_t{1}), F_downrescue("downrescue", int64_t{1}), F_downaggro("downaggro", int64_t{1});

double md_win()
{
    double w = F_mdwin.d();
    return w > 0.0 ? w : 2.5;
}
double md_maxr()
{
    double r = F_mdmaxr.d();
    return r > 0.0 ? r : 60000.0;
}

std::string fmt(const char *f, ...)
{
    char b[1024];
    va_list a;
    va_start(a, f);
    int n = vsnprintf(b, sizeof b, f, a);
    va_end(a);
    if (n < 0)
        return {};
    if (n < (int)sizeof b)
        return std::string(b, (size_t)n);
    std::string s((size_t)n + 1, '\0');
    va_start(a, f);
    vsnprintf(&s[0], s.size(), f, a);
    va_end(a);
    s.resize((size_t)n);
    return s;
}

std::string lnum(double v)
{
    if (std::isnan(v))
        return std::signbit(v) ? "-nan" : "nan";
    if (std::isinf(v))
        return v > 0 ? "inf" : "-inf";
    char b[64];
    snprintf(b, sizeof b, "%.14g", v);
    std::string s = b;
    if (s.find_first_of(".eEn") == std::string::npos)
        s += ".0";
    return s;
}

const char *tf(bool b)
{
    return b ? "true" : "false";
}

std::string lf_quote(const std::string &s)
{
    bool need = s.empty();
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return s;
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

bool multi()
{
    return x0::max_clients() > 1;
}
std::string pname(int pid)
{
    return pid == 0 ? std::string("HOST") : pid > 0 ? "PLAYER " + std::to_string(pid) : std::string("PLAYER ?");
}

std::string after_last(const std::string &s, const char *seps)
{
    size_t p = s.find_last_of(seps);
    return p == std::string::npos ? s : s.substr(p + 1);
}

bool contains(const std::string &s, const char *sub)
{
    return s.find(sub) != std::string::npos;
}

double d2xy(const Vec3 &a, double x, double y)
{
    return (a.x - x) * (a.x - x) + (a.y - y) * (a.y - y);
}

std::vector<std::string> pieces(const std::string &s, char sep)
{
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= s.size())
    {
        size_t j = s.find(sep, i);
        if (j == std::string::npos)
            j = s.size();
        if (j > i)
            out.push_back(s.substr(i, j - i));
        i = j + 1;
    }
    return out;
}

Ref g_pc, g_med;

Ref local_pc()
{
    if (g_pc.valid())
        return g_pc;
    for (const Ref &r : x0::all_of(L"PlayerController"))
        if (x0::call_b(r, L"IsLocalPlayerController", false))
        {
            g_pc = r;
            return r;
        }
    return {};
}

Ref local_pawn()
{
    Ref pc = local_pc();
    Ref p;
    if (!pc || !x0::prop<Ref>(pc, "Pawn", p) || !p.valid())
        return {};
    return p;
}

bool player_fx(bool on, const wchar_t *sid)
{
    if (!local_pawn())
        return false;
    Ref m = x0::first_of(on ? L"CustomConsoleManagerRK" : L"CustomConsoleManagerMH");
    if (!m)
        return false;
    Call c(m, on ? L"XApplyEffectOnPlayer" : L"XRemoveEffectFromPlayer");
    c.s(L"EffectPrototypeSID", sid);
    return c.run();
}

Ref mediator()
{
    if (!g_med.valid())
        g_med = x0::find_path(L"/Script/Stalker2.Default__CppMediator");
    return g_med;
}

bool guid_of(const Ref &a, int64_t &out)
{
    Ref m = mediator();
    if (!m || !a)
        return false;
    Call c(m, L"GetGUID");
    c.o(L"Actor", a);
    if (!c.run())
        return false;
    out = c.ri();
    return true;
}

double hp_of(const Ref &r, double def)
{
    return x0::call_d(r, L"GetHP", def);
}
bool alive_of(const Ref &r)
{
    return x0::call_b(r, L"IsAlive", false);
}
bool loc_of(const Ref &r, Vec3 &v)
{
    return x0::call_v(r, L"K2_GetActorLocation", v);
}

bool force_hp(const Ref &r, double hp)
{
    Call c(r, L"ForceSetHP");
    c.i(L"HP", (int64_t)hp);
    return c.run();
}

double bleed_clear(const Ref &r)
{
    double b = x0::call_d(r, L"GetBleeding", -1);
    if (b > 0)
    {
        Call c(r, L"ForceSetBleeding");
        c.f(L"Bleeding", 0.0f);
        c.run();
    }
    return b;
}

Ref movement_of(const Ref &pw)
{
    Ref cm;
    if (!x0::prop<Ref>(pw, "CharacterMovement", cm))
        return {};
    return cm;
}

bool move_off(const Ref &pw)
{
    Ref cm = movement_of(pw);
    if (!cm)
        return false;
    x0::call0(cm, L"StopMovementImmediately");
    return x0::call0(cm, L"DisableMovement");
}

bool move_on(const Ref &pw)
{
    Ref cm = movement_of(pw);
    if (!cm)
        return false;
    Call c(cm, L"SetMovementMode");
    c.i(L"NewMovementMode", 1).i(L"NewCustomMode", 0);
    return c.run();
}

bool brief_damage(const Ref &o, double dmg, double ap, const wchar_t *bone, bool withUid, int64_t uid, int ty = 6,
                  int src = 2, double bleed = 0.0, double chance = 0.0)
{
    if (!std::isfinite(bleed) || bleed < 0.0)
        bleed = 0.0;
    else if (bleed > 1000.0)
        bleed = 1000.0;
    if (!std::isfinite(chance) || chance < 0.0)
        chance = 0.0;
    else if (chance > 1.0)
        chance = 1.0;
    Call c(o, L"ReceiveDamageStruct");
    c.f(L"BriefDamageData.Damage", (float)dmg)
        .f(L"BriefDamageData.ArmorDamage", 0.0f)
        .f(L"BriefDamageData.ArmorPiercing", (float)ap)
        .f(L"BriefDamageData.Bleeding", (float)bleed)
        .f(L"BriefDamageData.BleedingChance", (float)chance)
        .n(L"BriefDamageData.BoneHit", bone)
        .i(L"BriefDamageData.DamageType", ty)
        .i(L"BriefDamageData.DamageSource", src);
    if (withUid)
        c.i(L"BriefDamageData.AttackerUID.UID", uid);
    return c.run();
}

bool plain_damage(const Ref &o, double dmg, const wchar_t *bone)
{
    Call c(o, L"ReceiveDamage");
    c.f(L"InDamage", (float)dmg)
        .i(L"InDamageType", 6)
        .f(L"ArmorDamage", 0.0f)
        .f(L"ArmorPiercing", 0.0f)
        .f(L"Bleeding", 0.0f)
        .f(L"BleedingChance", 0.0f)
        .n(L"BoneHit", bone);
    return c.run();
}

int g_sv = 0;

struct SvScope
{
    int prev;
    explicit SvScope(int v) : prev(g_sv)
    {
        g_sv = v;
    }
    ~SvScope()
    {
        g_sv = prev;
    }
    SvScope(const SvScope &) = delete;
    SvScope &operator=(const SvScope &) = delete;
};

// m01::target_uid() reports a uid only while the target's pawn is valid (lg::live_uid), so a stale uid
// from a destroyed twin never reaches pick_attacker / foe_uid.
bool tgt_uid(int64_t &out, int view = -1)
{
    auto u = m01::target_uid(view >= 0 ? view : g_sv);
    if (!u)
        return false;
    out = *u;
    return true;
}

double g_anyShotAt = -1e9;
int g_anyShots = 0;
// Local player weapon only, stamped on every shot regardless of which diagnostics are enabled. The anomaly
// transmit gate asks whether the player just fired, so it must not depend on tgtsafe/tgtdiag being on.
double g_localShotAt = -100.0;

struct NCount
{
    int ok = 0, cap = 0, dead = 0, prot = 0, down = 0;
};
struct DIn
{
    std::unordered_map<int64_t, double> seen;
    double pruneAt = -10;
    NCount n;
    Ref pawn;
    double protectUntil = 0;
    double downUntil = 0;
    Ref deadPawn;
    double deadOk = -1;
    bool hasBudget = false;
    double budget = 0, budgetAt = 0;
    double logAt = 0;
    int total = 0;
} DI;

struct Chain
{
    std::unordered_map<int64_t, double> seen;
    double pruneAt = -10;
    int64_t maxSeq = 0;
    int rx = 0, novos = 0, perdidos = 0, off = 0, nd = 0, ndAp = 0;
    double hpLost = 0;
    int64_t lastSeq = 0, lastDrop = 0;
    bool hasLast = false;
    int events = 0, ignoredN = 0, sent = 0, rotaNd = 0, ndSent = 0;
    double ndSum = 0;
    int64_t sentMax = 0, seenMax = 0;
    int foco = 0, focoMax = 0, focoRuns = 0;
    double logAt = 0, focoAt = -10;
} CH;

struct Life
{
    bool down = false;
    double at = 0;
    bool hasNear = false;
    double nearAt = 0;
    int downs = 0;
    bool frozen = false;
    Ref frozenPawn;
    std::string lastBleed = "nil";
    std::string god;
    int lethal = 0;
    bool dieWait = false;
    double killAt = 0;
    int kills = 0;
    int cause = 0;
    Ref godPawn;
    bool godFail = false;
    bool gmKeep = false;
    bool dying = false;
    bool both = false;
    bool loadBlock = false;
    int loadTries = 0;
    int loadBuilds = 0;
    double loadToastAt = -1e9;
    double revGraceUntil = 0;
    bool dotLoaded = false;
    std::vector<s2m_dot::Rule> dotRules;
    s2m_dot::DotThrottle dotThrottle;
} LF;

struct TestGod
{
    Ref pawn;
    int64_t uid = 0;
    bool god = false;
    double seenMax = 100;
    int refills = 0, skipped = 0;
} TG;

struct GodKeepSt
{
    GodKeep gk;
    Ref pawn;
    int64_t uid = 0;
    int lb = -1;
    uint64_t ep = 0;
    bool firstRead = false;
    double sumAt = 0;
    int calls = 0, unread = 0, fails = 0, lost0 = 0;
} GKS;

double g_rvStart = -1;
struct Revive
{
    int64_t rev = 0, die = 0;
    bool seen = false;
    int64_t rRev = 0, rDie = 0;
    int64_t req = 0, reqWaitLog = 0;
    double reqAt = 0;
    bool press = false;
    bool downTxt = false;
    bool downBeingRev = false;
    int downLeft = -1;
    std::string done;
    bool wipeShown = false;
    double wipeAt = -1e9;
    double sentUntil = -1, noUntil = -1, fbUntil = -1;
    bool partnerUiOn = false, partnerUiFb = false, partnerUiNear = false;
    int partnerUiDistM = -1, partnerUiView = -1;
    std::string partnerUiWho;
    double partnerUiAt = -1e9;
    int ctxView = -1;
    bool pd = false, pdWait = false;
    double pdNext = 0;
    int pdTries = 0;
    bool itemsLoaded = false;
    std::vector<std::string> items;
    std::unordered_map<std::string, int> itemSnap;
    bool pendNative = false;
    double nativeAt = -1e9;
    std::string rxL[x0::kMaxClients], rxRV[x0::kMaxClients];
    // P1 revive request/ack: the reviver keeps the medkit until the
    // downed peer accepts the request. pendReq is the local request id
    // (the same value carried as #RV rev); ack* is the last ack
    // received. acks[] is what a downed peer sends back, one slot per
    // view (index 0 for the single-peer path).
    int64_t pendReq = 0, pendTpid = 0;
    std::string pendSid, pendSrc;
    int pendHave = 0, pendView = -1;
    double pendAt = -1, pendDist = -1;
    int64_t ackReq = 0, ackTpid = 0;
    int ackCode = -1;
    double ackAt = -1, ackHDist = -1, ackCDist = -1;
    double ackHx = 0, ackHy = 0, ackHz = 0, ackCx = 0, ackCy = 0, ackCz = 0;
    std::string ackSrc = "none";
    struct AckOut
    {
        int64_t req = 0, tpid = 0;
        int code = 0;
        double until = -1;
        double hd = -1, cd = -1;
        double hx = 0, hy = 0, hz = 0, cx = 0, cy = 0, cz = 0;
        std::string src = "none";
    };
    AckOut acks[x0::kMaxClients];
    double reqDist = -1; // distance the reviver measured, carried in #RV
    std::string takeSid;
    int takeHad = 0;
    double takeAt = -1, takeVerifyAt = -1;
    int takeTries = 0;
    Ref dwPawn;
    bool dwAlive = false;
    int64_t tpid = 0;
    int reqView = 0;
    bool ctx = false;
    int item = 0;
    int reqItem = 0;
    bool healLoaded = false;
    std::map<std::string, std::map<int64_t, std::string>> healFx;
    std::unordered_map<std::string, double> healHp;
    struct Trace
    {
        bool on = false;
        std::string sid;
        double t0 = 0, base = 0, expect = 0;
        size_t next = 0;
    } tr;
} RV;

struct RecentShot
{
    int64_t seq = 0;
    double at = -1e9;
    Vec3 o{};
    Vec3 d{};
    uint64_t epoch = 0;
    int hitsUsed = 0;
};

struct VLife
{
    std::string id;
    int ses = -1;
    bool seen = false;
    int64_t rRev = 0, rDie = 0;
    std::unordered_map<int64_t, double> shotSeen;
    double shotPruneAt = -10;
    int64_t seenMax = 0, sentMax = 0;
    std::unordered_map<int64_t, double> ffSeen;
    double ffPruneAt = -10;
    std::unordered_map<int64_t, double> mdSeen;
    std::unordered_map<int64_t, double> mdDefer;
    double mdPruneAt = -10;
    double lastShotAt = -1e9;
    Vec3 lastShotO{};
    Vec3 lastShotD{};
    std::vector<RecentShot> recentShots;
    PeerDownNotice downNotice;
} VL[x0::kMaxClients];

struct RescueSt
{
    RescueHold hold;
    Ref owner;
} RS;

struct MdSt
{
    int64_t seq = 0;
    struct E
    {
        double t;
        std::string s;
    };
    std::vector<E> q;
    int sent = 0, sentDrop = 0, rx = 0, ok = 0, drop = 0, bad = 0, kill = 0, coalesced = 0, fbSuppressed = 0;
    double sum = 0, hpLost = 0;
    std::map<std::string, int> why;
    double logAt = 0;
    int logN = 0, inLogN = 0;
    bool cfg = false;
} MD;

// Host scene state for the joiner-hit gate: the edge tracker behind the scene log, and the NPCs the host has
// interacted with since the scene began.
struct SceneSt
{
    scene::Tracker tr;
    std::vector<Ref> cast;
    std::vector<std::string> names;
} MS;

struct FfSt
{
    int64_t seq = 0;
    struct E
    {
        double t;
        std::string s;
    };
    std::vector<E> q;
    int sent = 0, sentDrop = 0, dupPup = 0, rx = 0, ok = 0, drop = 0, bad = 0;
    int sentT = 0, okT = 0, dropT = 0;
    double sum = 0, hpLost = 0;
    std::map<std::string, int> why;
    double logAt = 0;
    int logN = 0, inLogN = 0;
    std::string bodies;
} FF;

struct GoSt
{
    int64_t seq = 0;
    std::string txt;
    double at = 0, until = -1;
    bool latched = false;
    bool armed = false;
    int64_t last = 0;
    std::string hostId;
    int hostSes = -1;
    bool dying = false;
} GO;
double g_allDownSince = -1.0;
// A raised game-over is restated for the whole latch, so a client still loading when it is raised receives it.
constexpr double kGoLatchSec = 60.0;

struct SOut
{
    int pending = 0;
    int64_t seq = 0;
    std::vector<int64_t> shotMs; // wall_ms of each detected shot (P1.4)
    struct E
    {
        double t;
        std::string s;
    };
    std::vector<E> q;
} SO;

struct WStat
{
    double v[7];
};
std::map<std::string, WStat> g_weapons;
std::map<std::string, double> g_diff;
bool g_tabLoaded = false;

struct ShotPend
{
    Ref target;
    int64_t uid = 0;
    int64_t attacker = 0;
    int view = -1;
    int session = -1;
    uint64_t epoch = 0;
    int64_t shotSeq = -1;
    double at = 0;
    double hitAt = -1.0;
    int hits = 0;
    double dmg = 0, ap = 0, bleed = 0, chance = 0;
    std::wstring bone = L"None";
};
std::vector<ShotPend> g_shotPend;
constexpr uint64_t kEpochUnknown = UINT64_MAX;
struct ShotCtx
{
    int64_t seq = 0;
    double t = 0;
    int session = -1;
    uint64_t epoch = 0;
    bool consumed = false;
    std::string calKey;
};
std::vector<ShotCtx> g_shotCtx;
// Shot contexts pair an outgoing bullet with the incoming #MD hit it belongs to.
// 48 entries (~1 s of sustained full-auto at 50 Hz) overflowed mid-burst and
// logged `act=queue_full`; 256 covers a full mag dump plus the latency window.
// Entries older than kShotCtxTtl can no longer pair with anything and are pruned
// on push, so the ring stays bounded instead of growing with the burst length.
constexpr size_t kShotCtxMax = 256;
constexpr double kShotCtxTtl = 1.5;
int64_t g_lastCtxSeq = 0;
double g_lastCtxAt = -1e9;
int g_lastCtxSes = -1;
uint64_t g_lastCtxEp = kEpochUnknown;
std::string g_lastCtxCalKey;
constexpr double kCtxGuardSec = 0.5;
struct LearnWpn
{
    double dmg = 0, ap = 0, bleed = 0, chance = 0;
    int hits = 0;
};
std::unordered_map<std::string, LearnWpn> g_mdLearn;
uint64_t g_mdLearnEp = kEpochUnknown;
std::string g_lastHwLog;
std::unordered_map<int64_t, double> g_shotSeen;
double g_shotPruneAt = -10;
int g_cineShots = 0;

struct Rep
{
    int n = 0, kill = 0, echo = 0, fail = 0, nat = 0;
    std::map<std::string, double> at;
    Ref pa;
    bool uidOk = false;
    int64_t uid = 0;
    bool pend = false;
    int64_t pUid = 0;
    Ref pBest;
    double pAt = 0;
    int pAf = 0;
} RP;
struct Attr
{
    int ok = 0, fail = 0;
} AT;
struct Foe
{
    int n = 0, calm = 0, kill = 0, mut = 0, hum = 0, skip = 0;
} FO;
struct RelK
{
    int n = 0, foe = 0;
} RK;
struct RelM
{
    int n = 0, set = 0, copyLog = 0;
    double at = -1e9;
} RM;
namespace rm = s2m::damage::relmir;
// Per (view, npc): the last host-applied hit from that joiner, and the last relation-mirror skip that was logged.
// Pairs (0, npc): the last time a downed-player hold let go of the npc.
rm::Stamps g_prov, g_provSkipLog, g_settle;

// The host applied damage to `npc` on behalf of the joiner of `view`.
void prov_note(const Ref &npc, int view)
{
    int64_t u = 0;
    if (!npc.valid() || !guid_of(npc, u) || u < 0 || u >= 0xfffffff0ll)
        return;
    g_prov.note(view, (uint32_t)u, x0::now());
}

Links g_links;
NdFlinchLatch g_ndFlinch;

std::string g_peerId;
int g_peerSes = -1;
void shot_pend_clear();
void rv_partner_clear();

void session_check()
{
    const x0::Peer &p = x0::peer();
    if (p.id == g_peerId && p.sessions == g_peerSes)
        return;
    g_peerId = p.id;
    g_peerSes = p.sessions;
    g_prov.clear();
    g_provSkipLog.clear();
    g_settle.clear();
    rv_partner_clear();
    RV.ctx = false;
    RV.ctxView = -1;
    for (auto &s : RV.rxL)
        s.clear();
    for (auto &s : RV.rxRV)
        s.clear();
    shot_pend_clear();
    if (!g_shotCtx.empty())
        x0::logf("damage.shotctx act=session_clear dropped=%zu", g_shotCtx.size());
    g_shotCtx.clear();
    g_lastCtxSeq = 0;
    g_lastCtxAt = -1e9;
    g_lastCtxSes = -1;
    g_lastCtxEp = kEpochUnknown;
    g_lastCtxCalKey.clear();
    g_mdLearn.clear();
    g_mdLearnEp = kEpochUnknown;
    g_lastHwLog.clear();
    VL[0].recentShots.clear();
    DI.seen.clear();
    CH.seen.clear();
    CH.maxSeq = 0;
    g_shotSeen.clear();
    // A stale local shot must never open the anomaly transmit window for the first action of a new session.
    g_localShotAt = -100.0;
}

bool host_cine_now()
{
    return F_cine.i() == 1 && g_links.host_cine && g_links.host_cine();
}
bool cine_frozen_now()
{
    return g_links.cine_frozen && g_links.cine_frozen();
}

// What the running host scene refuses from a joiner's melee and bullet hits. A camera-locked cutscene (or a link that
// cannot tell) refuses the whole world; a dialogue refuses only its cast.
scene::Mode scene_mode_now()
{
    if (!host_cine_now())
        return scene::Mode::off;
    return scene::mode_of(true, !g_links.cine_camera || g_links.cine_camera());
}

bool move_back(const Ref &pw)
{
    if (cine_frozen_now())
    {
        x0::log("damage.life_move_skip why=cinematic_frozen");
        return false;
    }
    return move_on(pw);
}

// Releases the down-freeze movement lock exactly once. The revive path holds it
// through the stand-up animation (DV.getup) and calls this from dv_getup_end,
// from the downview safety tick (getup never started / timed out), and from
// every reset path, so the lock can never leak into normal gameplay.
bool move_restore(const char *why)
{
    if (!LF.frozen)
        return false;
    LF.frozen = false;
    Ref pw = LF.frozenPawn ? LF.frozenPawn : local_pawn();
    LF.frozenPawn = Ref{};
    bool ok = pw && move_back(pw);
    x0::logf("damage.life_move ok=%d why=%s", ok ? 1 : 0, why);
    return ok;
}

bool num_run(const std::string &s, size_t &i, double &out)
{
    size_t b = i;
    while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '-' || s[i] == '.'))
        ++i;
    if (i == b)
        return false;
    std::string t = s.substr(b, i - b);
    char *e = nullptr;
    out = std::strtod(t.c_str(), &e);
    if (e == t.c_str() || *e)
        out = std::nan("");
    return true;
}

bool parse_life(char &st, double &hp, double &mx, int view = 0)
{
    std::string sg;
    if (!x0::rpart("L", sg, view) || sg.size() < 2 || sg[1] != ',')
        return false;
    char c = sg[0];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
        return false;
    size_t i = 2;
    if (!num_run(sg, i, hp) || i >= sg.size() || sg[i] != ',')
        return false;
    ++i;
    if (!num_run(sg, i, mx))
        return false;
    st = c;
    return true;
}

void load_tables()
{
    if (g_tabLoaded)
        return;
    g_tabLoaded = true;
    std::vector<x0::TsvRow> rows;
    std::string err;
    if (x0::data_tsv("weapons_main.tsv", rows, &err))
    {
        for (auto &r : rows)
        {
            if (r.key.size() < 2)
                continue;
            int i = std::atoi(r.key[1].c_str());
            if (i < 1 || i > 7)
                continue;
            auto it = g_weapons.find(r.key[0]);
            if (it == g_weapons.end())
                it = g_weapons.emplace(r.key[0], WStat{{0, 0, 0, 0, 0, 0, 0}}).first;
            it->second.v[i - 1] = std::atof(r.v.c_str());
        }
    }
    else
        x0::log("damage.tab_load ok=0 file=weapons_main.tsv err=" + lf_quote(err) + " fallback=flat");
    rows.clear();
    if (x0::data_tsv("diff_weapon_mult_main.tsv", rows, &err))
    {
        for (auto &r : rows)
            if (!r.key.empty())
                g_diff[r.key[0]] = std::atof(r.v.c_str());
    }
    else
        x0::log("damage.tab_load ok=0 file=diff_weapon_mult_main.tsv err=" + lf_quote(err));
    x0::logf("damage.tab_load ok=1 weapons=%d difficulties=%d", (int)g_weapons.size(), (int)g_diff.size());
}

std::string d_out(int view = 0)
{
    m01::Dmg &D = m01::dmg(view);
    int64_t &seenMax = view == 0 ? CH.seenMax : VL[view].seenMax;
    int64_t &sentMax = view == 0 ? CH.sentMax : VL[view].sentMax;
    double now = x0::now();
    for (auto &e : D.list)
        if (e.seq > seenMax)
        {
            seenMax = e.seq;
            if (route_nd())
                CH.rotaNd++;
        }
    if (host_cine_now())
    {
        D.list.clear();
        return "#D:";
    }
    std::vector<m01::DmgEvent> keep;
    std::string t;
    for (auto &e : D.list)
        if (now - e.at < 2)
        {
            keep.push_back(e);
            if (!t.empty())
                t += "|";
            t += fmt("%lld,%.1f", (long long)e.seq, e.amount);
            if (e.seq > sentMax)
            {
                sentMax = e.seq;
                CH.sent++;
            }
        }
    D.list.swap(keep);
    return "#D:" + t;
}

std::string l_out()
{
    Ref pw = local_pawn();
    double hp = -1, mx = -1;
    bool alive = true;
    if (pw)
    {
        hp = x0::call_d(pw, L"GetHP", -1);
        mx = x0::call_d(pw, L"GetMaxHP", -1);
        alive = x0::call_b(pw, L"IsAlive", true);
    }
    const char *st = "a";
    if (LF.down || x0::now() < DI.downUntil)
        st = "w";
    else if (!alive || hp == 0)
        st = "d";
    return fmt("#L:%s,%.0f,%.0f", st, hp, mx);
}

bool parse_dev(const std::string &ev, int64_t &seq, double &amt)
{
    size_t c = ev.find(',');
    if (c == std::string::npos || c == 0 || c + 1 >= ev.size())
        return false;
    for (size_t i = 0; i < c; ++i)
        if (ev[i] < '0' || ev[i] > '9')
            return false;
    for (size_t i = c + 1; i < ev.size(); ++i)
        if (!((ev[i] >= '0' && ev[i] <= '9') || ev[i] == '.'))
            return false;
    std::string a = ev.substr(c + 1);
    char *e = nullptr;
    amt = std::strtod(a.c_str(), &e);
    if (e == a.c_str() || *e)
        return false;
    seq = std::strtoll(ev.substr(0, c).c_str(), nullptr, 10);
    return true;
}

void chain_rx(const std::string &part, double now)
{
    if (now - CH.pruneAt >= 1)
    {
        CH.pruneAt = now;
        for (auto it = CH.seen.begin(); it != CH.seen.end();)
        {
            if (now - it->second > 5)
                it = CH.seen.erase(it);
            else
                ++it;
        }
    }
    for (auto &ev : pieces(part, '|'))
    {
        int64_t seq;
        double amt;
        if (!parse_dev(ev, seq, amt))
            continue;
        CH.rx++;
        bool fresh = CH.seen.find(seq) == CH.seen.end();
        CH.seen[seq] = now;
        if (!fresh)
            continue;
        CH.novos++;
        if (CH.maxSeq && seq > CH.maxSeq + 1 && seq - CH.maxSeq < 1000)
            CH.perdidos += (int)(seq - CH.maxSeq - 1);
        if (seq > CH.maxSeq || CH.maxSeq - seq > 1000)
            CH.maxSeq = seq;
        if (F_dmgin.i() != 1)
            CH.off++;
        if (route_nd())
            CH.nd++;
    }
}

bool dmg_apply(const Ref &pawn, double a)
{
    if (F_dmgmode.i() == 2)
        return plain_damage(pawn, a, L"None");
    return brief_damage(pawn, a, F_dmgap10.d() / 10.0, L"None", false, 0);
}

void dead_track(const Ref &pawn, double now)
{
    double hp = hp_of(pawn, 0);
    if (!alive_of(pawn) || hp <= 0)
    {
        DI.deadPawn = pawn;
        DI.deadOk = -1;
        return;
    }
    if (DI.deadPawn && DI.deadPawn.same(pawn))
    {
        if (DI.deadOk < 0)
            DI.deadOk = now;
        if (now - DI.deadOk >= F_dmgdeadhold.d())
            DI.deadPawn = Ref();
    }
}

bool dead_held(const Ref &pawn)
{
    return F_dmgdeadhold.d() > 0 && DI.deadPawn && DI.deadPawn.same(pawn);
}

void dmg_in()
{
    session_check();
    double now = x0::now();
    bool runs = x0::is_client() || F_dmgtest.i() == 1;
    std::string part;
    bool has = runs && x0::rpart("D", part);
    if (has)
        chain_rx(part, now);
    if (F_dmgin.i() != 1 || !runs)
        return;
    Ref pawn = local_pawn();
    if (!pawn)
        return;
    if (!pawn.same(DI.pawn))
    {
        DI.pawn = pawn;
        DI.protectUntil = now + F_dmgspawn.d();
        DI.downUntil = 0;
    }
    double cap = F_dmgcap.d();
    if (!DI.hasBudget)
    {
        DI.hasBudget = true;
        DI.budget = cap;
        DI.budgetAt = now;
    }
    DI.budget = std::min(cap, DI.budget + cap * (now - DI.budgetAt));
    DI.budgetAt = now;
    if (now - DI.pruneAt >= 1)
    {
        DI.pruneAt = now;
        for (auto it = DI.seen.begin(); it != DI.seen.end();)
        {
            if (now - it->second > 5)
                it = DI.seen.erase(it);
            else
                ++it;
        }
    }
    dead_track(pawn, now);
    for (auto &ev : pieces(has ? part : std::string(), '|'))
    {
        int64_t seq;
        double amt;
        if (!parse_dev(ev, seq, amt))
            continue;
        bool first = DI.seen.find(seq) == DI.seen.end();
        DI.seen[seq] = now;
        if (!first)
            continue;
        if (F_testgod.i() == 1)
        {
            TG.skipped++;
            if (TG.skipped <= 5 || TG.skipped % 50 == 0)
                x0::logf("damage.testgod_skip seq=%lld dmg=%.1f count=%d", (long long)seq, amt, TG.skipped);
            continue;
        }
        double hp = hp_of(pawn, 0);
        bool alive = alive_of(pawn);
        if (!alive || hp <= 0 || dead_held(pawn))
            DI.n.dead++;
        else if (now < DI.protectUntil)
            DI.n.prot++;
        else if (now < DI.downUntil)
            DI.n.down++;
        else
        {
            double a = std::min({amt, F_dmgmax.d(), DI.budget});
            if (a < amt)
                DI.n.cap++;
            if (a > 0)
            {
                DI.budget -= a;
                bool ok = dmg_apply(pawn, a);
                double hp1 = hp_of(pawn, std::nan(""));
                double fl = F_dmgfloor.d();
                if (fl > 0 && !std::isnan(hp1) && hp1 < fl)
                {
                    force_hp(pawn, fl);
                    DI.downUntil = now + F_dmgdown.d();
                    x0::logf("damage.dmgin_down hp=%.1f floor=%lld hold_s=%lld", hp1, (long long)F_dmgfloor.i(),
                             (long long)F_dmgdown.i());
                    hp1 = hp_of(pawn, std::nan(""));
                }
                if (!std::isnan(hp1) && hp1 <= 0)
                    dead_track(pawn, now);
                DI.n.ok++;
                DI.total++;
                if (!std::isnan(hp1))
                    CH.hpLost += hp - hp1;
                x0::logf("damage.dmgin ok=%d seq=%lld req=%.1f applied=%.1f hp_before=%.1f hp_after=%s", ok ? 1 : 0,
                         (long long)seq, amt, a, hp, std::isnan(hp1) ? "nil" : lnum(hp1).c_str());
            }
        }
    }
    if (now - DI.logAt >= 10)
    {
        DI.logAt = now;
        NCount &n = DI.n;
        if (n.ok + n.cap + n.dead + n.prot + n.down > 0)
            x0::logf("damage.dmgin_stat10 applied=%d capped=%d skip_dead=%d skip_prot=%d skip_down=%d", n.ok, n.cap,
                     n.dead, n.prot, n.down);
        DI.n = NCount{};
    }
}

bool is_wounded(const Ref &o)
{
    return x0::call_b(o, L"IsWounded", false) || x0::call_b(o, L"IsFallingWounded", false);
}

// Human/mutant name predicates live in nola::archetype (s2x_archetype.h). RatSwarm, Poltergeist and Mutant
// names stay mutants even without a BP_AI_ prefix.
bool human_archetype(const std::string &full)
{
    return nola::archetype::is_human_class(full);
}

bool mutant_archetype(const std::string &full)
{
    if (nola::archetype::is_human_class(full))
        return false;
    return nola::archetype::is_mutant_class(full) || contains(full, "RatSwarm") || contains(full, "Poltergeist") ||
           contains(full, "Mutant");
}

bool shot_ray_hit(const Ref &o, double ox, double oy, double oz, double dx, double dy, double dz, double &bt,
                  double &bh)
{
    Vec3 q;
    if (!loc_of(o, q))
        return false;
    double t0 = (q.x - ox) * dx + (q.y - oy) * dy + (q.z - oz) * dz;
    if (t0 <= -1000 || t0 > 31000)
        return false;
    double ex = ox + dx * t0 - q.x, ey = oy + dy * t0 - q.y, ez = oz + dz * t0 - q.z;
    if (ex * ex + ey * ey + ez * ez > 800.0 * 800.0)
        return false;
    double rr = 0, hh = 0;
    Ref c;
    if (x0::prop<Ref>(o, "CapsuleComponent", c) && c.valid())
    {
        rr = x0::call_d(c, L"GetScaledCapsuleRadius", 0);
        hh = x0::call_d(c, L"GetScaledCapsuleHalfHeight", 0);
    }
    double pad = F_shotpad.d();
    rr = std::max(45.0, rr + pad);
    hh = std::max(95.0, hh + pad);
    if (is_wounded(o) || hp_of(o, 100.0) <= 15.0)
    {
        // Downed NPCs lie horizontally on the ground, offset laterally from the upright capsule origin.
        rr = std::max(rr, 140.0);
        hh = std::max(hh, 120.0);
    }
    Vec3 v;
    if (!x0::call_v(o, L"GetVelocity", v))
        v = Vec3{};
    double L = F_shotlag.d() / 1000.0;
    bool found = false;
    double bd = 0;
    for (int k = 0; k <= 3; ++k)
    {
        double px = q.x - v.x * L * k / 3, py = q.y - v.y * L * k / 3, pz = q.z - v.z * L * k / 3;
        double t = (px - ox) * dx + (py - oy) * dy + (pz - oz) * dz;
        if (t > 0 && t <= 30000)
        {
            double hx = ox + dx * t, hy = oy + dy * t, hz = oz + dz * t;
            double d = (hx - px) * (hx - px) + (hy - py) * (hy - py);
            if (d <= rr * rr && std::fabs(hz - pz) <= hh && (!found || d < bd))
            {
                found = true;
                bt = t;
                bh = hz - pz;
                bd = d;
            }
        }
    }
    if (found && !human_archetype(x0::full_name(o)))
        bh = 0;
    return found;
}

bool rep_uid(const Ref &pawn, const Ref &best, int64_t &out)
{
    if (F_repsync.i() != 1 || !pawn || !best)
        return false;
    RP.pend = false;
    if (!RP.pa.same(pawn))
    {
        RP.pa = pawn;
        RP.uidOk = false;
        int64_t u;
        if (guid_of(pawn, u))
        {
            RP.uidOk = true;
            RP.uid = u;
            x0::logf("damage.rep_init ok=1 host_uid=%lld", (long long)u);
        }
        else
            x0::log("damage.rep_init ok=0 why=host_uid_unreadable");
    }
    if (!RP.uidOk)
        return false;
    RP.pend = true;
    RP.pUid = RP.uid;
    RP.pBest = best;
    RP.pAt = x0::now();
    RP.pAf = AT.fail;
    out = RP.uid;
    return true;
}

const char *dead_state(const Ref &o)
{
    bool w = x0::call_b(o, L"IsWounded", false);
    bool fw = x0::call_b(o, L"IsFallingWounded", false);
    return (w || fw) ? "wounded" : "dead";
}

void rep_after(const Ref &best, const std::string &sid, double h0, double h1, bool okD, int view)
{
    if (!RP.pend)
        return;
    RP.pend = false;
    if (!best)
        return;
    if (!RP.pBest.same(best) || x0::now() - RP.pAt > 1)
        return;
    if (!okD || AT.fail > RP.pAf)
    {
        RP.fail++;
        if (RP.fail <= 3)
            x0::log("damage.rep_hit ok=0 why=call_rejected");
        return;
    }
    RP.n++;
    bool alive = h1 > 0;
    bool dead = h0 > 0 && h1 >= 0 && h1 <= 0.001;
    if (dead)
        RP.kill++;
    if (RP.n <= 5 || RP.n % 50 == 0 || dead)
        x0::logf("damage.rep_hit ok=1 uid=%lld target=%s hp_before=%.1f hp_after=%.1f state=%s hits=%d kills=%d",
                 (long long)RP.pUid, sid.c_str(), h0, h1, dead ? dead_state(best) : "alive", RP.n, RP.kill);
    if ((F_shotattr.i() != 1 && F_repfoe.i() != 1) || !alive || F_repecho.d() <= 0)
        return;
    int64_t tu;
    if (!m01::target(view).valid() || m01::target_parked(view) || !tgt_uid(tu, view) || tu == RP.pUid)
        return;
    double now = x0::now();
    std::string key = sid + "#" + std::to_string(view);
    auto it = RP.at.find(key);
    if (it != RP.at.end() && now - it->second < F_repechocd.d())
        return;
    RP.nat++;
    if (RP.nat > 200)
    {
        RP.at.clear();
        RP.nat = 1;
    }
    RP.at[key] = now;
    if (brief_damage(best, F_repecho.d(), 0.0, L"None", true, tu))
    {
        RP.echo++;
        if (RP.echo <= 3 || RP.echo % 50 == 0)
            x0::logf("damage.rep_echo ok=1 uid=%lld target=%s dmg=%.1f count=%d", (long long)tu, sid.c_str(),
                     F_repecho.d(), RP.echo);
        if (nola::diag::enabled())
            nola::diag::note("SYNC|dmg|aggro", "echo", now, [&] {
                return fmt("damage.aggro_echo uid=%lld target=%s dmg=%.2f%s", (long long)tu, sid.c_str(), F_repecho.d(),
                           nola::time::st(x0::wall_ms()).c_str());
            });
    }
    else
    {
        RP.fail++;
        if (RP.fail <= 3)
            x0::log("damage.rep_echo ok=0 why=call_rejected");
    }
}

bool rel_host(const Ref &pawn, int64_t &hu)
{
    if (RP.uidOk)
    {
        hu = RP.uid;
        return true;
    }
    return guid_of(pawn, hu);
}

int rel_kind(const Ref &pawn, const Ref &best, std::string &txt)
{
    if (F_relfoe.i() != 1 || !best)
        return -1;
    int64_t hu, bu;
    if (!rel_host(pawn, hu) || !guid_of(best, bu))
        return -1;
    int32_t v = 0;
    int lev = -1;
    if (s2rel::get((uint32_t)bu, (uint32_t)hu, v, lev) != 0)
        return -1;
    RK.n++;
    if (lev == 0)
        RK.foe++;
    if (RK.n <= 5 || RK.n % 50 == 0)
        x0::logf("damage.relfoe uid=%lld host_uid=%lld rel=%d level=%d attr=%s reads=%d foes=%d", (long long)bu,
                 (long long)hu, (int)v, lev, lev == 0 ? "client_target" : "host", RK.n, RK.foe);
    if (lev == 0)
    {
        txt = "host_foe_rel_" + std::to_string(v);
        return 1;
    }
    return 0;
}

bool foe_uid(const Ref &pawn, const Ref &best, double dmg, double h0, int64_t &out)
{
    int64_t m = F_repfoe.i();
    if (m <= 0 || !best)
        return false;
    int64_t tu;
    if (!m01::target(g_sv).valid() || m01::target_parked(g_sv) || !tgt_uid(tu))
    {
        FO.skip++;
        return false;
    }
    std::string full = x0::full_name(best);
    const bool mut = mutant_archetype(full);
    std::string kind;
    int k = rel_kind(pawn, best, kind);
    if (k == 0)
        kind.clear();
    else if (k < 0)
    {
        if (mut)
            kind = "mutant";
        else
        {
            Ref m2 = mediator();
            Ref f;
            if (m2)
            {
                Call c(m2, L"GetFocusedEnemy");
                c.o(L"Obj", best);
                if (c.run())
                    f = c.ro();
            }
            if (f.valid())
            {
                for (const Ref &o : {pawn, m01::target(g_sv), m01::puppet(g_sv)})
                    if (o.valid() && o.same(f))
                    {
                        kind = "hostile_human";
                        break;
                    }
                if (kind.empty() && multi() && m01::is_m1_body(f))
                    kind = "hostile_human";
            }
        }
    }
    else if (mut)
        // Relation table says the client is fighting this actor, but a
        // Poltergeist/Snork/... is still a mutant (was reported as humans=1).
        kind = "mutant";
    std::string shortName = after_last(full, ".:");
    if (kind.empty())
    {
        FO.calm++;
        return false;
    }
    if (!(h0 > 0))
    {
        FO.kill++;
        if (FO.kill <= 3 || FO.kill % 50 == 0)
            x0::logf("damage.repfoe_kill attr=host target=%s dmg=%.1f hp=%.1f count=%d", shortName.c_str(), dmg, h0,
                     FO.kill);
        return false;
    }
    FO.n++;
    if (kind == "mutant")
        FO.mut++;
    else
        FO.hum++;
    if (FO.n <= 5 || FO.n % 50 == 0)
        x0::logf("damage.repfoe uid=%lld target=%s kind=%s log_only=%d total=%d mutants=%d humans=%d calm=%d kills=%d",
                 (long long)tu, shortName.c_str(), kind.c_str(), m == 2 ? 1 : 0, FO.n, FO.mut, FO.hum, FO.calm,
                 FO.kill);
    if (nola::diag::enabled())
        nola::diag::note("SYNC|dmg|aggro", "foe_uid", x0::now(), [&] {
            return fmt("damage.aggro_foe uid=%lld target=%s kind=%s hp=%.1f dmg=%.1f%s", (long long)tu,
                       shortName.c_str(), kind.c_str(), h0, dmg, nola::time::st(x0::wall_ms()).c_str());
        });
    if (m != 1)
        return false;
    RP.pend = false;
    out = tu;
    return true;
}

const char *bone_txt(const wchar_t *b)
{
    if (std::wstring(b) == L"jnt_head")
        return "jnt_head";
    if (std::wstring(b) == L"jnt_l_leg")
        return "jnt_l_leg";
    return "None";
}

bool pick_attacker(const Ref &pawn, const Ref &best, double dmg, double h0, int64_t &uid)
{
    if (!pawn.valid())
        return false;
    bool has = false;
    if (F_shotattr.i() == 1 && tgt_uid(uid))
        has = true;
    int64_t rU;
    if (rep_uid(pawn, best, rU))
    {
        uid = rU;
        has = true;
    }
    int64_t fU;
    if (foe_uid(pawn, best, dmg, h0, fU))
    {
        uid = fU;
        has = true;
    }
    return has;
}

bool table_vals_ok(double dmg, double ap, double bleed, double chance, const char *&why)
{
    if (!std::isfinite(dmg) || dmg < 0 || dmg > 10000.0)
    {
        why = "dmg";
        return false;
    }
    if (!std::isfinite(ap) || ap < 0 || ap > 1000.0)
    {
        why = "ap";
        return false;
    }
    if (!std::isfinite(bleed) || bleed < 0 || bleed > 1000.0)
    {
        why = "bleed";
        return false;
    }
    if (!std::isfinite(chance) || chance < 0 || chance > 1.0)
    {
        why = "chance";
        return false;
    }
    return true;
}

uint64_t world_epoch()
{
    uint64_t ep = x0::local_world_epoch();
    return ep ? ep : kEpochUnknown;
}

bool fallback_target_ok(const Ref &t, const char *&why)
{
    if (!t.valid())
    {
        why = "invalid";
        return false;
    }
    if (!alive_of(t))
    {
        why = "dead";
        return false;
    }
    if (m01::is_m1_body(t))
    {
        why = "remote_body";
        return false;
    }
    if ((g_links.shot_deny ? g_links.shot_deny(t) : s2m_lock::shot_deny(t)))
    {
        why = "protected";
        return false;
    }
    return true;
}

uint64_t shotctx_epoch()
{
    return x0::local_world_epoch();
}

void shot_pend_clear()
{
    for (auto it = g_shotPend.begin(); it != g_shotPend.end();)
    {
        int ses = (it->view > 0 && it->view < x0::kMaxClients) ? VL[it->view].ses : g_peerSes;
        if (it->session != ses)
        {
            x0::logf("damage.shotfallback act=stale view=%d uid=%lld old_sid=%d cur_sid=%d", it->view,
                     (long long)it->uid, it->session, ses);
            it = g_shotPend.erase(it);
        }
        else
            ++it;
    }
}
ShotPend *shot_pend_find(int64_t uid, int view, int session, uint64_t epoch, const Ref &target, int64_t shotSeq)
{
    auto baseMatch = [&](const ShotPend &p) {
        return p.uid == uid && p.view == view && p.session == session && p.epoch == epoch && p.hits < 16 &&
               p.target.valid() && p.target.same(target);
    };
    if (shotSeq > 0)
    {
        for (auto &p : g_shotPend)
            if (baseMatch(p) && p.shotSeq == shotSeq)
                return &p;
        for (auto &p : g_shotPend)
            if (baseMatch(p) && p.hits == 0)
                return &p;
        for (auto &p : g_shotPend)
            if (baseMatch(p) && p.shotSeq <= 0)
                return &p;
        return nullptr;
    }
    for (auto &p : g_shotPend)
        if (baseMatch(p) && p.hits == 0)
            return &p;
    for (auto &p : g_shotPend)
        if (baseMatch(p) && p.hits > 0)
            return &p;
    return nullptr;
}
bool shot_pend_has(int64_t uid, int view, int session, uint64_t epoch, const Ref &target, int64_t shotSeq)
{
    return shot_pend_find(uid, view, session, epoch, target, shotSeq) != nullptr;
}
void shot_pend_hit(int64_t uid, int view, int session, uint64_t epoch, const Ref &target, int64_t shotSeq, double now)
{
    ShotPend *p = shot_pend_find(uid, view, session, epoch, target, shotSeq);
    if (!p)
        return;
    if (p->hits == 0)
        p->hitAt = now;
    p->hits++;
}
bool shot_pend_add(const Ref &target, int64_t uid, int64_t attacker, int64_t shotSeq, double dmg, double ap,
                   const wchar_t *bone, double bleed, double chance)
{
    const char *bad = nullptr;
    if (!table_vals_ok(dmg, ap, bleed, chance, bad))
    {
        x0::logf("damage.shotfallback ok=0 why=invalid_table field=%s", bad);
        return false;
    }
    uint64_t ep = world_epoch();
    if (!x0::is_host() || !target.valid() || uid == 0 || ep == kEpochUnknown)
    {
        if (ep == kEpochUnknown)
            x0::logf("damage.shotfallback ok=0 why=epoch_unknown uid=%lld legacy=table", (long long)uid);
        return false;
    }
    int vw = g_sv;
    int nv = 0;
    for (const auto &q : g_shotPend)
        if (q.view == vw)
            ++nv;
    if (nv >= 16)
    {
        for (auto it = g_shotPend.begin(); it != g_shotPend.end(); ++it)
        {
            if (it->view != vw)
                continue;
            int ses = (it->view > 0 && it->view < x0::kMaxClients) ? VL[it->view].ses : g_peerSes;
            if (it->hits == 0 && it->session == ses && it->epoch == ep)
            {
                const char *vbad = nullptr;
                const char *vwhy = nullptr;
                if (it->target.valid() && table_vals_ok(it->dmg, it->ap, it->bleed, it->chance, vbad) &&
                    fallback_target_ok(it->target, vwhy))
                {
                    if (brief_damage(it->target, it->dmg, it->ap, it->bone.c_str(), it->attacker > 0, it->attacker, 6,
                                     2, it->bleed, it->chance))
                        prov_note(it->target, it->view);
                    RP.pend = false;
                    if (it->attacker <= 0)
                        x0::logf("damage.shotfallback act=no_credit view=%d uid=%lld", vw, (long long)it->uid);
                }
                else
                    x0::logf("damage.shotfallback act=drop why=evict_view_invalid view=%d uid=%lld target=%s", vw,
                             (long long)it->uid, vwhy ? vwhy : "invalid");
                if (vbad)
                    x0::logf("damage.shotfallback act=drop why=fallback_invalid view=%d uid=%lld field=%s", vw,
                             (long long)it->uid, vbad);
            }
            g_shotPend.erase(it);
            break;
        }
    }
    if (g_shotPend.size() >= 64)
    {
        ShotPend &old = g_shotPend.front();
        int ses = (old.view > 0 && old.view < x0::kMaxClients) ? VL[old.view].ses : g_peerSes;
        if (old.hits == 0 && old.session == ses && old.epoch == ep)
        {
            const char *vbad = nullptr;
            const char *why = nullptr;
            if (old.target.valid() && table_vals_ok(old.dmg, old.ap, old.bleed, old.chance, vbad) &&
                fallback_target_ok(old.target, why))
            {
                if (brief_damage(old.target, old.dmg, old.ap, old.bone.c_str(), old.attacker > 0, old.attacker, 6, 2,
                                 old.bleed, old.chance))
                    prov_note(old.target, old.view);
                RP.pend = false;
                if (old.attacker <= 0)
                    x0::logf("damage.shotfallback act=no_credit uid=%lld", (long long)old.uid);
            }
            else
                x0::logf("damage.shotfallback act=drop why=evict_invalid uid=%lld target=%s", (long long)old.uid,
                         why ? why : "invalid");
            if (vbad)
                x0::logf("damage.shotfallback act=drop why=fallback_invalid uid=%lld field=%s", (long long)old.uid,
                         vbad);
        }
        x0::logf("damage.shotfallback act=evict uid=%lld attacker=%lld", (long long)old.uid, (long long)old.attacker);
        g_shotPend.erase(g_shotPend.begin());
    }
    ShotPend p;
    p.target = target;
    p.uid = uid;
    p.attacker = attacker;
    p.view = g_sv;
    p.session = (g_sv > 0 && g_sv < x0::kMaxClients) ? VL[g_sv].ses : g_peerSes;
    p.epoch = ep;
    p.shotSeq = shotSeq;
    p.at = x0::now();
    p.dmg = dmg;
    p.ap = ap;
    p.bleed = bleed;
    p.chance = chance;
    p.bone = bone ? bone : L"None";
    const int logView = p.view;
    const int logSession = p.session;
    const uint64_t logEpoch = p.epoch;
    const int64_t logShotSeq = p.shotSeq;
    g_shotPend.push_back(std::move(p));
    RP.pend = false;
    static int keyLog = 0;
    if (keyLog++ < 20)
        x0::logf("damage.mdkey act=pending_shot uid=%lld attacker=%lld view=%d sid=%d epoch=%llu shot=%lld",
                 (long long)uid, (long long)attacker, logView, logSession, (unsigned long long)logEpoch,
                 (long long)logShotSeq);
    return true;
}
void shot_pend_tick(double now)
{
    const uint64_t ep = world_epoch();
    for (auto it = g_shotPend.begin(); it != g_shotPend.end();)
    {
        int ses = (it->view > 0 && it->view < x0::kMaxClients) ? VL[it->view].ses : g_peerSes;
        if (it->session != ses || it->epoch != ep)
        {
            x0::logf("damage.shotfallback act=drop why=stale view=%d uid=%lld old_sid=%d cur_sid=%d old_epoch=%llu "
                     "cur_epoch=%llu",
                     it->view, (long long)it->uid, it->session, ses, (unsigned long long)it->epoch,
                     (unsigned long long)ep);
            it = g_shotPend.erase(it);
            continue;
        }
        if (it->hits > 0)
        {
            if (now - it->hitAt >= 0.15)
                it = g_shotPend.erase(it);
            else
                ++it;
            continue;
        }
        if (now - it->at < 1.2)
        {
            ++it;
            continue;
        }
        const char *bad = nullptr;
        if (!table_vals_ok(it->dmg, it->ap, it->bleed, it->chance, bad))
        {
            x0::logf("damage.shotfallback act=drop why=fallback_invalid uid=%lld field=%s", (long long)it->uid, bad);
            it = g_shotPend.erase(it);
            continue;
        }
        Ref t = it->target;
        const char *twhy = nullptr;
        if (fallback_target_ok(t, twhy))
        {
            bool ok = brief_damage(t, it->dmg, it->ap, it->bone.c_str(), it->attacker > 0, it->attacker, 6, 2,
                                   it->bleed, it->chance);
            if (ok)
                prov_note(t, it->view);
            RP.pend = false;
            if (it->attacker <= 0)
                x0::logf("damage.shotfallback act=no_credit uid=%lld", (long long)it->uid);
            x0::logf("damage.shotfallback ok=%d uid=%lld table=1 dmg=%.2f", ok ? 1 : 0, (long long)it->uid, it->dmg);
        }
        else
        {
            x0::logf("damage.shotfallback act=drop uid=%lld table=1 target=%s dmg=%.2f", (long long)it->uid,
                     twhy ? twhy : "invalid", it->dmg);
        }
        it = g_shotPend.erase(it);
    }
}

void shot_resolve(const std::string &str, const Ref &pawn)
{
    int64_t ageMs = -1;
    int64_t sendWall = -1;
    std::vector<double> v;
    for (auto &p : pieces(str, ';'))
    {
        if (p.size() > 1 && p[0] == 'a')
        {
            char *e = nullptr;
            long long a = std::strtoll(p.c_str() + 1, &e, 10);
            if (e != p.c_str() + 1)
                ageMs = (int64_t)a;
            continue;
        }
        if (p.size() > 1 && p[0] == 'w')
        {
            char *e = nullptr;
            long long w = std::strtoll(p.c_str() + 1, &e, 10);
            if (e != p.c_str() + 1)
                sendWall = (int64_t)w;
            continue;
        }
        char *e = nullptr;
        double x = std::strtod(p.c_str(), &e);
        if (e == p.c_str())
            break;
        v.push_back(x);
    }
    if (v.size() < 8)
        return;
    const int64_t tRecv = (ageMs >= 0 || sendWall >= 0) ? x0::wall_ms() : 0;
    double nowS = x0::now();
    if (nowS - g_shotPruneAt >= 1)
    {
        g_shotPruneAt = nowS;
        for (auto it = g_shotSeen.begin(); it != g_shotSeen.end();)
        {
            if (nowS - it->second > 5)
                it = g_shotSeen.erase(it);
            else
                ++it;
        }
    }
    auto &shotSeen = g_sv == 0 ? g_shotSeen : VL[g_sv].shotSeen;
    double &shotPruneAt = g_sv == 0 ? g_shotPruneAt : VL[g_sv].shotPruneAt;
    if (g_sv != 0 && nowS - shotPruneAt >= 1)
    {
        shotPruneAt = nowS;
        for (auto it = shotSeen.begin(); it != shotSeen.end();)
        {
            if (nowS - it->second > 5)
                it = shotSeen.erase(it);
            else
                ++it;
        }
    }
    int64_t seq = (int64_t)v[0];
    bool seen = shotSeen.find(seq) != shotSeen.end();
    shotSeen[seq] = nowS;
    if (seen)
        return;
    if (scene_mode_now() == scene::Mode::full)
    {
        g_cineShots++;
        return;
    }
    double ox = v[1], oy = v[2], oz = v[3], dx = v[4], dy = v[5], dz = v[6], dmg = v[7];
    if (g_sv >= 0 && g_sv < x0::kMaxClients)
    {
        VL[g_sv].lastShotAt = nowS;
        VL[g_sv].lastShotO = Vec3{ox, oy, oz};
        VL[g_sv].lastShotD = Vec3{dx, dy, dz};
        auto &rs = VL[g_sv].recentShots;
        const double win = md_win();
        while (!rs.empty() && (nowS - rs.front().at > win || rs.size() >= 64))
            rs.erase(rs.begin());
        rs.push_back(RecentShot{seq, nowS, Vec3{ox, oy, oz}, Vec3{dx, dy, dz}, world_epoch(), 0});
    }
    Ref body = m01::puppet(g_sv), body2 = m01::target(g_sv);
    Ref best;
    double bt = 1e18, bh = 0;
    int n = 0;
    bool lag = F_shotlag.d() > 0;
    for (const Ref &o : x0::all_of(L"Pawn"))
    {
        if (!o.valid() || o.same(pawn) || (body.valid() && o.same(body)) || (body2.valid() && o.same(body2)) ||
            m01::is_m1_body(o))
            continue;
        if (!contains(x0::full_name(o), "BP_AI_") || !alive_of(o))
            continue;
        n++;
        if (lag)
        {
            double tt, th;
            if (shot_ray_hit(o, ox, oy, oz, dx, dy, dz, tt, th) && tt < bt)
            {
                best = o;
                bt = tt;
                bh = th;
            }
            continue;
        }
        Vec3 q;
        if (!loc_of(o, q))
            continue;
        double t = (q.x - ox) * dx + (q.y - oy) * dy + (q.z - oz) * dz;
        if (t <= 0 || t > 30000)
            continue;
        double hx = ox + dx * t, hy = oy + dy * t, hz = oz + dz * t;
        double dh = std::sqrt((hx - q.x) * (hx - q.x) + (hy - q.y) * (hy - q.y));
        const bool wnd = is_wounded(o) || hp_of(o, 100.0) <= 15.0;
        const double rmax = wnd ? 140.0 : 45.0;
        const double hmax = wnd ? 120.0 : 95.0;
        if (dh <= rmax && std::fabs(hz - q.z) <= hmax && t < bt)
        {
            best = o;
            bt = t;
            bh = hz - q.z;
        }
    }
    if (!best)
    {
        x0::logf(x0::LogLevel::Debug, "damage.shot_miss seq=%lld tested=%d%s", (long long)seq, n,
                 multi() ? fmt(" pid=%d", x0::view_pid(g_sv)).c_str() : "");
        return;
    }
    if (g_links.shot_deny ? g_links.shot_deny(best) : s2m_lock::shot_deny(best))
        return;
    std::string sid = after_last(x0::full_name(best), ".");
    double h0 = hp_of(best, -1), h1 = -1;
    double mh0 = x0::call_d(best, L"GetMaxHP", -1);
    int64_t targetUid = 0;
    bool hasTargetUid = guid_of(best, targetUid);
    const wchar_t *bone = bh > 60 ? L"jnt_head" : L"None";
    bool okD = false;
    int64_t shotUid = 0;
    bool hasShotUid = false;
    if (v.size() >= 12)
    {
        double ap = v[8], eff = v[9], drop = v[10], minmod = v[11];
        double fall = 1.0;
        if (bt >= eff + drop)
            fall = minmod;
        else if (bt > eff && drop > 0)
            fall = 1.0 - (1.0 - minmod) * (bt - eff) / drop;
        double coef = 1.0;
        if (bh > 60)
            coef = 6.0;
        else if (bh < -10)
        {
            coef = 0.7;
            bone = L"jnt_l_leg";
        }
        dmg = dmg * fall * coef * (v.size() >= 13 ? v[12] : 1.0);
        double bleed = v.size() >= 15 ? v[13] : 0.0;
        double chance = v.size() >= 15 ? v[14] : 0.0;
        if (!std::isfinite(bleed) || bleed < 0.0)
            bleed = 0.0;
        else if (bleed > 1000.0)
            bleed = 1000.0;
        if (!std::isfinite(chance) || chance < 0.0)
            chance = 0.0;
        else if (chance > 1.0)
            chance = 1.0;
        static bool hitfxLogged = false;
        if (!hitfxLogged && (bleed > 0.0 || chance > 0.0))
        {
            hitfxLogged = true;
            x0::log("damage.hitfx mode=hp_plus_tsv_bleed dropped=armor_damage approx=bleeding,bleeding_chance");
        }
        const char *bad = nullptr;
        if (!table_vals_ok(dmg, ap, bleed, chance, bad))
        {
            x0::logf("damage.shotfallback ok=0 why=invalid_table field=%s no_pending=1 no_table=1", bad);
            return;
        }
        int64_t uid = 0;
        bool hasUid = pick_attacker(pawn, best, dmg, h0, uid);
        if (F_mdprimary.i() == 1 && F_meleesync.i() == 1 && hasTargetUid && targetUid > 0 && g_links.md_replicated &&
            g_links.md_replicated(g_sv, targetUid))
        {
            RP.pend = false;
            MD.fbSuppressed++;
            if (nola::diag::enabled())
                nola::diag::note("SYNC|md|fbsup", "skip", nowS, [&] {
                    return fmt("damage.md_fb_suppressed view=%d uid=%lld seq=%lld", g_sv, (long long)targetUid,
                               (long long)seq);
                });
            return;
        }
        if (F_meleesync.i() == 1 && shot_pend_add(best, targetUid, hasUid ? uid : 0, seq, dmg, ap, bone, bleed, chance))
            return;
        if (hasUid)
        {
            shotUid = uid;
            hasShotUid = true;
            okD = brief_damage(best, dmg, ap, bone, true, uid, 6, 2, bleed, chance);
            if (okD)
            {
                AT.ok++;
                if (AT.ok <= 5 || AT.ok % 50 == 0)
                    x0::logf("damage.shotattr ok=1 uid=%lld count=%d", (long long)uid, AT.ok);
            }
            else
            {
                AT.fail++;
                if (AT.fail <= 3)
                    x0::log("damage.shotattr ok=0 why=attacker_uid_rejected");
            }
        }
        if (!hasUid || !okD)
            okD = brief_damage(best, dmg, ap, bone, false, 0, 6, 2, bleed, chance);
    }
    else
    {
        const char *bad = nullptr;
        if (!table_vals_ok(dmg, 0.0, 0.0, 0.0, bad))
        {
            x0::logf("damage.shotfallback ok=0 why=invalid_table field=%s no_pending=1 no_table=1 legacy=1", bad);
            return;
        }
        int64_t uid = 0;
        bool hasUid = pick_attacker(pawn, best, dmg, h0, uid);
        if (F_mdprimary.i() == 1 && F_meleesync.i() == 1 && hasTargetUid && targetUid > 0 && g_links.md_replicated &&
            g_links.md_replicated(g_sv, targetUid))
        {
            RP.pend = false;
            MD.fbSuppressed++;
            if (nola::diag::enabled())
                nola::diag::note("SYNC|md|fbsup", "skip_legacy", nowS, [&] {
                    return fmt("damage.md_fb_suppressed view=%d uid=%lld seq=%lld legacy=1", g_sv, (long long)targetUid,
                               (long long)seq);
                });
            return;
        }
        if (F_meleesync.i() == 1 && shot_pend_add(best, targetUid, hasUid ? uid : 0, seq, dmg, 0.0, bone, 0.0, 0.0))
            return;
        okD = plain_damage(best, dmg, bone);
    }
    h1 = hp_of(best, -1);
    if (okD)
        prov_note(best, g_sv);
    rep_after(best, sid, h0, h1, okD, g_sv);
    const int64_t tFx = x0::wall_ms();
    const int shotSes = (g_sv > 0 && g_sv < x0::kMaxClients) ? VL[g_sv].ses : g_peerSes;
    x0::logf(x0::LogLevel::Debug,
             "damage.shot_hit ok=%d seq=%lld uid=%lld attacker_uid=%lld sid=%lld hit=%s dist_cm=%.0f height_cm=%.0f "
             "bone=%s dmg=%.1f hp_before=%.1f hp_after=%.1f maxhp=%.1f%s%s",
             okD ? 1 : 0, (long long)seq, hasTargetUid ? (long long)targetUid : 0LL,
             hasShotUid ? (long long)shotUid : 0LL, (long long)shotSes, sid.c_str(), bt, bh, bone_txt(bone), dmg, h0,
             h1, mh0, multi() ? fmt(" pid=%d", x0::view_pid(g_sv)).c_str() : "", nola::time::st(tFx).c_str());
    if (ageMs >= 0 || sendWall >= 0)
    {
        long long ss = 0, sr = 0, sf = 0;
        const bool sok = sendWall >= 0 && nola::time::peerView(g_sv, sendWall, ss);
        const bool rok = nola::time::local(tRecv, sr);
        const bool fok = nola::time::local(tFx, sf);
        const int64_t steady = (int64_t)std::llround(x0::now() * 1000.0);
        const int64_t steadyRecv = (int64_t)std::llround(nowS * 1000.0);
        if (sok && rok && fok)
            x0::logf(x0::LogLevel::Debug,
                     "damage.shot_time seq=%lld send_ms=%lld recv_ms=%lld fx_ms=%lld delta_recv_ms=%lld "
                     "delta_fx_ms=%lld queue_age_ms=%lld steady_recv_fx_ms=%lld",
                     (long long)seq, ss, sr, sf, sr - ss, sf - ss, (long long)ageMs, steady - steadyRecv);
        else
            x0::logf(x0::LogLevel::Debug,
                     "damage.shot_time seq=%lld send_ms=omitted recv_ms=%s fx_ms=%s queue_age_ms=%lld "
                     "steady_recv_fx_ms=%lld",
                     (long long)seq, rok ? std::to_string(sr).c_str() : "omitted",
                     fok ? std::to_string(sf).c_str() : "omitted", (long long)ageMs, steady - steadyRecv);
    }
}

void vl_session(int v);

void shots_in()
{
    if (!x0::is_host())
        return;
    session_check();
    Ref hostPawn = local_pawn();
    if (!hostPawn.valid())
        return;
    if (multi())
    {
        x0::each_view([&](int v, const x0::Snap &s, const x0::Peer &) {
            vl_session(v);
            if (!s.ok || s.shots.empty())
                return;
            SvScope sv(v);
            for (auto &one : pieces(s.shots, '|'))
                shot_resolve(one, hostPawn);
        });
        return;
    }
    const x0::Snap &s = x0::remote();
    if (!s.ok || s.shots.empty())
        return;
    vl_session(0);
    for (auto &one : pieces(s.shots, '|'))
        shot_resolve(one, hostPawn);
}

bool camera_ray(Vec3 &o, Vec3 &d)
{
    Ref pc = local_pc();
    Ref cm;
    if (!pc || !x0::prop<Ref>(pc, "PlayerCameraManager", cm) || !cm.valid())
        return false;
    Rot r;
    Call cl(cm, L"GetCameraLocation");
    if (!cl.run() || !cl.rv(o))
        return false;
    Call cr(cm, L"GetCameraRotation");
    if (!cr.run() || !cr.rr(r))
        return false;
    double cp = std::cos(r.pitch * PI / 180), yw = r.yaw * PI / 180;
    d.x = cp * std::cos(yw);
    d.y = cp * std::sin(yw);
    d.z = std::sin(r.pitch * PI / 180);
    return true;
}

bool ff_on();
void on_shot_sound(const Ref &self)
{
    if (F_tgtsafe.i() == 1 || F_tgtdiag.i() == 1)
    {
        g_anyShotAt = x0::now();
        g_anyShots++;
    }
    Ref lp = local_pawn();
    if (!lp || !self)
        return;
    Ref ow = x0::call_o(self, L"GetOwner");
    if (!ow.valid() || !ow.same(lp))
        return;
    // The local player's own weapon just fired. Stamped before every diagnostic gate so the anomaly transmit window
    // exists even when tgtsafe/tgtdiag are off.
    g_localShotAt = x0::now();
    if (F_shotdetect.i() == 1)
    {
        SO.pending++;
        SO.shotMs.push_back(x0::wall_ms());
        if (x0::coop() && !x0::is_host())
            x0::io_urgent("shot_out");
    }
    Vec3 o, d;
    if (!camera_ray(o, d))
        return;
    if (!ff_on() || (g_links.ff_bodies && !FF.bodies.empty()))
        m01::note_local_shot(o, d);
}

std::string held_cal_key(const HeldWpn &hw, const std::string &wname)
{
    if (!hw.sid.empty())
    {
        if (!hw.ammoSid.empty())
            return hw.sid + ":" + hw.ammoSid;
        if (hw.hasAmmo)
            return hw.sid + ":t" + std::to_string((unsigned)hw.ammoType) + "c" + std::to_string((unsigned)hw.cal);
        return hw.sid;
    }
    return wname;
}

void shots_out_tick()
{
    if (F_shotdetect.i() != 1)
        return;
    int n = SO.pending;
    if (n == 0)
        return;
    Ref pawn = local_pawn();
    if (!pawn)
        return;
    SO.pending = 0;
    Vec3 o, d;
    if (!camera_ray(o, d))
    {
        SO.shotMs.clear();
        x0::log("damage.shot_out ok=0 why=camera_unreadable");
        return;
    }
    load_tables();
    std::string wname = "?";
    const WStat *ws = nullptr;
    Ref w = x0::call_o(pawn, L"GetWeaponInHandsMeshComponent");
    if (w.valid())
    {
        Ref a = x0::call_o(w, L"GetSkeletalMeshAsset");
        if (a.valid())
        {
            wname = after_last(x0::full_name(a), ".");
            auto it = g_weapons.find(wname);
            if (it != g_weapons.end())
                ws = &it->second;
        }
        if (!ws && nola::diag::enabled())
            nola::diag::note("M7|mesh|" + wname, "shotdmg-fallback", x0::now(), [&] {
                return "damage.wpn_mesh why=not_in_table mesh=" + lf_quote(wname) +
                       " fallback_dmg=" + lnum(F_shotdmg.d());
            });
    }
    else if (nola::diag::enabled())
        nola::diag::note("M7|mesh", "no-weapon-mesh-component", x0::now(),
                         [&] { return "damage.wpn_mesh why=no_mesh_comp fallback_dmg=" + lnum(F_shotdmg.d()); });
    HeldWpn hw{};
    bool hasHw = g_links.held_weapon && g_links.held_weapon(pawn, hw);
    std::string calKey = held_cal_key(hw, wname);
    const uint64_t curEp = shotctx_epoch();
    if (g_mdLearnEp != curEp)
    {
        g_mdLearn.clear();
        g_mdLearnEp = curEp;
    }
    const LearnWpn *lw = nullptr;
    if (!calKey.empty() && calKey != "?")
    {
        auto lit = g_mdLearn.find(calKey);
        if (lit != g_mdLearn.end())
            lw = &lit->second;
    }
    if (hasHw)
    {
        std::string hwSig = hw.sid + "|" + hw.ammoSid + "|" + std::to_string((unsigned)hw.ammoType) + "|" +
                            std::to_string((unsigned)hw.cal) + "|" + std::to_string((unsigned)hw.mode);
        if (hwSig != g_lastHwLog)
        {
            g_lastHwLog = hwSig;
            x0::logf("damage.wpn_held sid=%s ammo_sid=%s ammo=t%uc%u mag=%d mode=%u dur=%.2f cal=%d key=%s",
                     hw.sid.c_str(), hw.ammoSid.empty() ? "-" : hw.ammoSid.c_str(), (unsigned)hw.ammoType,
                     (unsigned)hw.cal, hw.rounds, (unsigned)hw.mode, hw.dur, lw ? 1 : 0, calKey.c_str());
            if (nola::diag::enabled())
                nola::diag::note("SYNC|wpn|held", hwSig, x0::now(), [&] {
                    return fmt("damage.wpn_held sid=%s ammo_sid=%s ammo=t%uc%u mag=%d mode=%u dur=%.2f cal=%d",
                               hw.sid.c_str(), hw.ammoSid.empty() ? "-" : hw.ammoSid.c_str(), (unsigned)hw.ammoType,
                               (unsigned)hw.cal, hw.rounds, (unsigned)hw.mode, hw.dur, lw ? 1 : 0);
                });
        }
    }
    std::string tail = fmt("%.1f;0.0;0.0", F_shotdmg.d());
    const char *srcKind = "flat";
    double logDmg = F_shotdmg.d();
    if (lw)
    {
        // Learned dmg is captured at ApplyDamage entry (already distance-attenuated by the
        // client projectile), so send neutral falloff to avoid applying falloff twice on host.
        tail = fmt("%.2f;%.2f;30000;30000;1.000;1.00;%.4f;%.4f", lw->dmg, lw->ap, lw->bleed, lw->chance);
        srcKind = "calibrated";
        logDmg = lw->dmg;
    }
    else if (ws)
    {
        auto it = g_diff.find(x0::flag("difficulty").str());
        double mult = it != g_diff.end() ? it->second : 1.0;
        // Base ammo data has BleedingMod=1.0; HUD ammo-mod lookup is not wired yet.
        double bleed = ws->v[5] * 1.0;
        double chance = ws->v[6];
        tail = fmt("%.2f;%.2f;%.0f;%.0f;%.3f;%.2f;%.4f;%.4f", ws->v[0], ws->v[1], ws->v[2], ws->v[3], ws->v[4], mult,
                   bleed, chance);
        srcKind = "table";
        logDmg = ws->v[0];
    }
    double now = x0::now();
    const int64_t sendMs = x0::wall_ms();
    int64_t oldest = sendMs;
    for (int k = 0; k < n; ++k)
    {
        const int64_t shotMs = (size_t)k < SO.shotMs.size() ? SO.shotMs[(size_t)k] : sendMs;
        const int64_t age = sendMs > shotMs ? sendMs - shotMs : 0;
        if (age > sendMs - oldest)
            oldest = shotMs;
        SO.seq++;
        g_shotCtx.push_back({SO.seq, now, g_peerSes, curEp, false, calKey});
        if (g_shotCtx.size() > kShotCtxMax / 2)
        {
            // Contexts older than the pair window can no longer match an incoming
            // #MD hit; dropping them first keeps the ring from evicting live shots.
            g_shotCtx.erase(std::remove_if(g_shotCtx.begin(), g_shotCtx.end(),
                                           [&](const ShotCtx &c) { return now - c.t > kShotCtxTtl; }),
                            g_shotCtx.end());
        }
        if (g_shotCtx.size() > kShotCtxMax)
        {
            g_shotCtx.erase(g_shotCtx.begin());
            x0::logf("damage.shotctx act=queue_full dropped=1 seq=%lld", (long long)SO.seq);
        }
        static int64_t outLogAt = 0;
        static int outLogN = 0, outLogTotal = 0;
        static long long outLastSeq = 0;
        int64_t olt = x0::wall_ms();
        if (olt - outLogAt > 10000)
        {
            if (outLogTotal > 0)
                x0::logf("damage.bshot_stat10 shots=%d last_seq=%lld", outLogTotal, outLastSeq);
            outLogAt = olt;
            outLogN = 0;
            outLogTotal = 0;
        }
        ++outLogTotal;
        outLastSeq = SO.seq;
        if (outLogN++ < 64)
            x0::logf("damage.bshot_out seq=%lld table_dmg=%.2f weapon=%s key=%s src=%s", (long long)SO.seq, logDmg,
                     wname.c_str(), calKey.c_str(), srcKind);
        // a<ms> is sender queue age; w<wall_ms> is the absolute send wall
        // time. Old peers stop at "a"; new peers can measure wall delta.
        SO.q.push_back(
            {now, fmt("%lld;%.1f;%.1f;%.1f;%.5f;%.5f;%.5f;", (long long)SO.seq, o.x, o.y, o.z, d.x, d.y, d.z) + tail +
                      ";a" + std::to_string((long long)age) + ";w" + std::to_string((long long)sendMs)});
    }
    SO.shotMs.clear();
    x0::logf(x0::LogLevel::Debug,
             "damage.shot_out seq=%lld count=%d weapon=%s src=%s origin=%.0f,%.0f,%.0f dir=%.3f,%.3f,%.3f",
             (long long)SO.seq, n, hasHw && !hw.sid.empty() ? calKey.c_str() : wname.c_str(), srcKind, o.x, o.y, o.z,
             d.x, d.y, d.z);
    if (sendMs > oldest)
        x0::logf(x0::LogLevel::Debug, "damage.shot_out_time count=%d max_queue_ms=%lld%s", n,
                 (long long)(sendMs - oldest), nola::time::st(sendMs).c_str());
}

std::string shots_field()
{
    shots_out_tick();
    double now = x0::now();
    std::vector<SOut::E> keep;
    std::string out;
    for (auto &e : SO.q)
        if (now - e.t < 1.5)
        {
            keep.push_back(e);
            if (!out.empty())
                out += "|";
            out += e.s;
        }
    SO.q.swap(keep);
    return out;
}

bool god_set(int64_t uid, bool on)
{
    Ref m = x0::first_of(L"CustomConsoleManagerBuild");
    if (!m)
        return false;
    Call c(m, L"XSetEntityUnkillableByUID");
    c.i(L"EntityUID", uid).b(L"bGodModeState", on);
    return c.run();
}

bool peer_in()
{
    return x0::coop();
}

bool god_always()
{
    return F_lifegod.i() == 1 && F_lifeguard.i() == 1 && peer_in();
}

void gm_keep(bool on)
{
    if (!on && TG.god)
        return;
    if (LF.gmKeep == on)
        return;
    LF.gmKeep = on;
    bool ok = s2m_life_gm_keep(on);
    x0::logf("damage.life_gm_keep ok=%d on=%d", ok ? 1 : 0, on ? 1 : 0);
}

void god_take(const Ref &pw, bool always)
{
    if (!pw.same(LF.godPawn))
    {
        LF.godPawn = pw;
        LF.god.clear();
        LF.godFail = false;
    }
    if (!LF.god.empty())
        return;
    if (!always && F_downgod.i() != 1)
        return;
    int64_t uid = 0;
    bool ok = guid_of(pw, uid) && god_set(uid, true);
    if (ok)
        LF.god = std::to_string((long long)uid);
    if (ok)
        gm_keep(true);
    if (!ok && LF.godFail)
        return;
    LF.godFail = !ok;
    x0::logf("damage.life_god ok=%d act=take mode=%s uid=%s", ok ? 1 : 0, always ? "always" : "downed",
             ok ? LF.god.c_str() : "nil");
}

void god_drop(const char *why)
{
    if (LF.god.empty())
        return;
    std::string uid = LF.god;
    LF.god.clear();
    gm_keep(false);
    if (g_links.god_other && g_links.god_other())
    {
        x0::logf("damage.life_god act=keep why=%s held_by=cine_or_emission uid=%s", why, uid.c_str());
        return;
    }
    if (TG.god && std::to_string((long long)TG.uid) == uid)
    {
        x0::logf("damage.life_god act=keep why=%s held_by=testgod uid=%s", why, uid.c_str());
        return;
    }
    bool ok = god_set(std::strtoll(uid.c_str(), nullptr, 10), false);
    x0::logf("damage.life_god ok=%d act=drop why=%s uid=%s", ok ? 1 : 0, why, uid.c_str());
}

void testgod_release(const char *why)
{
    if (!TG.god)
        return;
    TG.god = false;
    bool held = LF.god == std::to_string((long long)TG.uid) || (g_links.god_other && g_links.god_other());
    bool ok = held || god_set(TG.uid, false);
    if (LF.god.empty())
        gm_keep(false);
    x0::logf("damage.testgod ok=%d on=0 why=%s uid=%lld kept=%d refills=%d skipped=%d", ok ? 1 : 0, why,
             (long long)TG.uid, held ? 1 : 0, TG.refills, TG.skipped);
    TG.refills = 0;
    TG.skipped = 0;
}

void testgod_tick()
{
    if (F_testgod.i() != 1)
    {
        testgod_release("flag_off");
        TG.pawn = Ref();
        return;
    }
    Ref pw = local_pawn();
    if (!pw)
    {
        testgod_release("no_pawn");
        TG.pawn = Ref();
        return;
    }
    if (!pw.same(TG.pawn))
    {
        testgod_release("pawn_changed");
        TG.pawn = pw;
        TG.seenMax = 100;
        TG.uid = 0;
    }
    double hp = hp_of(pw, std::nan(""));
    if (std::isnan(hp) || !alive_of(pw))
        return;
    if (hp > TG.seenMax)
        TG.seenMax = hp;
    if (!TG.god && guid_of(pw, TG.uid) && god_set(TG.uid, true))
    {
        TG.god = true;
        gm_keep(true);
        x0::logf("damage.testgod ok=1 on=1 uid=%lld", (long long)TG.uid);
    }
    double mx = x0::call_d(pw, L"GetMaxHP", -1);
    if (mx <= 0)
        mx = TG.seenMax;
    if (hp >= mx)
        return;
    force_hp(pw, mx);
    TG.refills++;
    if (TG.refills <= 5 || TG.refills % 50 == 0)
        x0::logf("damage.testgod_refill hp_before=%.1f hp_after=%.1f count=%d", hp, mx, TG.refills);
}

// A single XSetEntityUnkillableByUID right after a load may not hold, and the game's kill paths read the flag. While
// testgod or lifegod holds a pawn, re-set it often in the window after a new hold, pawn or load and rarely after
// that, and read it back. Only a read of "clear" is a loss; see GodKeep.
void god_keep()
{
    const double now = x0::now();
    Ref pw = local_pawn();
    int64_t uid = 0;
    const char *who = nullptr;
    if (pw && TG.god && pw.same(TG.pawn))
    {
        uid = TG.uid;
        who = "testgod";
    }
    else if (pw && !LF.god.empty() && pw.same(LF.godPawn))
    {
        uid = std::strtoll(LF.god.c_str(), nullptr, 10);
        who = "lifegod";
    }
    if (!who)
    {
        GKS = GodKeepSt{};
        return;
    }
    const int lb = s2m_load_begins(nullptr);
    const uint64_t ep = x0::local_world_epoch();
    const bool loaded = GKS.lb >= 0 && lb > GKS.lb;
    const bool moved = GKS.gk.on && ep != GKS.ep;
    GKS.lb = lb;
    GKS.ep = ep;
    if (!GKS.gk.on || !pw.same(GKS.pawn) || uid != GKS.uid || loaded || moved)
    {
        GKS.gk.begin(now);
        GKS.pawn = pw;
        GKS.uid = uid;
        GKS.firstRead = false;
        if (GKS.sumAt <= 0)
            GKS.sumAt = now;
    }
    if (GKS.gk.due(now))
    {
        int was = GodKeep::kNotRead;
        if (GKS.gk.should_read(now))
        {
            const int bits = s2m_life_god_bits(pw.address());
            was = bits < 0 ? -1 : ((bits & 0x2) ? 1 : 0);
            if (!GKS.firstRead)
            {
                GKS.firstRead = true;
                x0::logf("damage.god_keep act=first_read who=%s uid=%lld bits=%s", who, (long long)uid,
                         bits < 0 ? "nil" : fmt("0x%04x", bits).c_str());
            }
        }
        const bool wasPollOff = GKS.gk.pollOff;
        if (GKS.gk.judge(now, was))
        {
            const bool ok = god_set(uid, true);
            GKS.calls++;
            if (!ok)
                GKS.fails++;
            if (was == 0)
                x0::logf("damage.god_keep act=lost who=%s uid=%lld reasserted=%d n=%d", who, (long long)uid, ok ? 1 : 0,
                         GKS.gk.lost);
        }
        if (was < 0)
            GKS.unread++;
        if (GKS.gk.pollOff && !wasPollOff)
            x0::logf("damage.god_keep act=poll_off who=%s uid=%lld why=unreadable reads=%d", who, (long long)uid,
                     GKS.gk.unread);
    }
    if (now - GKS.sumAt >= 60)
    {
        if (GKS.gk.lost != GKS.lost0 || GKS.unread || GKS.fails)
            x0::logf("damage.god_keep act=sum who=%s uid=%lld sets=%d lost=%d unread=%d fails=%d", who, (long long)uid,
                     GKS.calls, GKS.gk.lost - GKS.lost0, GKS.unread, GKS.fails);
        GKS.sumAt = now;
        GKS.calls = GKS.unread = GKS.fails = 0;
        GKS.lost0 = GKS.gk.lost;
    }
}

std::string rv_out()
{
    if (multi())
    {
        // The 5th field is the distance the reviver measured at F time;
        // the downed peer accepts when either side is inside the radius.
        if (RV.reqDist >= 0)
            return fmt("#RV:%lld,%lld,%lld,%d,%lld", (long long)RV.rev, (long long)RV.die, (long long)RV.tpid,
                       RV.item > 0 ? RV.item : 0, (long long)std::llround(RV.reqDist));
        if (RV.item > 0)
            return fmt("#RV:%lld,%lld,%lld,%d", (long long)RV.rev, (long long)RV.die, (long long)RV.tpid, RV.item);
        return fmt("#RV:%lld,%lld,%lld", (long long)RV.rev, (long long)RV.die, (long long)RV.tpid);
    }
    if (RV.reqDist >= 0)
        return fmt("#RV:%lld,%lld,%d,%lld", (long long)RV.rev, (long long)RV.die, RV.item > 0 ? RV.item : 0,
                   (long long)std::llround(RV.reqDist));
    if (RV.item > 0)
        return fmt("#RV:%lld,%lld,%d", (long long)RV.rev, (long long)RV.die, RV.item);
    return fmt("#RV:%lld,%lld", (long long)RV.rev, (long long)RV.die);
}

std::string rv_ack_out(int view)
{
    if (view < 0 || view >= x0::kMaxClients)
        return {};
    const Revive::AckOut &a = RV.acks[view];
    if (!a.req || x0::now() > a.until)
        return {};
    return fmt("#RVA:%lld,%d,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%s", (long long)a.req, a.code,
               (long long)a.tpid, (long long)std::llround(a.hd), (long long)std::llround(a.cd),
               (long long)std::llround(a.hx), (long long)std::llround(a.hy), (long long)std::llround(a.hz),
               (long long)std::llround(a.cx), (long long)std::llround(a.cy), (long long)std::llround(a.cz),
               a.src.c_str());
}

// One active ack: a downed peer services one request at a time, and the
// reviver matches on request id + target pid, so the ack can be a plain
// (broadcast) tag instead of a per-view one.
std::string rv_ack_out_any()
{
    double now = x0::now();
    int best = -1;
    for (int v = 0; v < x0::kMaxClients; ++v)
        if (RV.acks[v].req && now <= RV.acks[v].until && (best < 0 || RV.acks[v].until > RV.acks[best].until))
            best = v;
    return best < 0 ? std::string() : rv_ack_out(best);
}

// Ack/refuse for a revive request: sent by the downed peer, repeated for
// a few seconds so a lost snapshot cannot leave the reviver pending.
void rv_ack_set(int view, int64_t req, int64_t tpid, int code, double hd, double cd, const Vec3 &h, const Vec3 &c,
                const std::string &src)
{
    if (view < 0 || view >= x0::kMaxClients)
        return;
    Revive::AckOut &a = RV.acks[view];
    a.req = req;
    a.tpid = tpid;
    a.code = code;
    a.until = x0::now() + rv_ack_timeout_s();
    a.hd = hd;
    a.cd = cd;
    a.hx = h.x;
    a.hy = h.y;
    a.hz = h.z;
    a.cx = c.x;
    a.cy = c.y;
    a.cz = c.z;
    a.src = src;
}

bool rv_fields(const std::string &s, size_t lo, size_t hi, std::vector<int64_t> &f)
{
    f.clear();
    size_t b = 0;
    while (true)
    {
        size_t e = s.find(',', b);
        std::string p = s.substr(b, e == std::string::npos ? std::string::npos : e - b);
        if (p.empty() || p.size() > 18)
            return false;
        for (char ch : p)
            if (ch < '0' || ch > '9')
                return false;
        f.push_back(std::strtoll(p.c_str(), nullptr, 10));
        if (e == std::string::npos)
            break;
        b = e + 1;
    }
    return f.size() >= lo && f.size() <= hi;
}

bool parse_rv(int64_t &rev, int64_t &die, int64_t &item, double *dist = nullptr)
{
    std::string s;
    std::vector<int64_t> f;
    if (dist)
        *dist = -1;
    if (!x0::rpart("RV", s) || !rv_fields(s, 2, 4, f))
        return false;
    rev = f[0];
    die = f[1];
    item = f.size() >= 3 ? f[2] : 0;
    if (dist && f.size() >= 4)
        *dist = (double)f[3];
    return true;
}

const std::vector<std::string> &rv_items()
{
    static std::string lastExtra;
    x0::Val ev = x0::flag("reviveextra");
    std::string extra = ev.k == x0::Val::nil ? std::string() : ev.str();
    if (RV.itemsLoaded && extra == lastExtra)
        return RV.items;
    RV.itemsLoaded = true;
    lastExtra = extra;
    RV.items.clear();
    std::vector<x0::TsvRow> rows;
    std::string err;
    if (x0::data_tsv("revive_items.tsv", rows, &err))
        for (auto &r : rows)
            if (!r.v.empty())
                RV.items.push_back(r.v);
    if (!extra.empty())
    {
        std::set<std::string> have(RV.items.begin(), RV.items.end());
        std::vector<std::string> add;
        size_t p = 0;
        while (p < extra.size())
        {
            size_t c = extra.find(',', p);
            std::string tok = extra.substr(p, c == std::string::npos ? std::string::npos : c - p);
            p = c == std::string::npos ? extra.size() : c + 1;
            size_t a = tok.find_first_not_of(" \t\r\n");
            size_t b = tok.find_last_not_of(" \t\r\n");
            if (a == std::string::npos)
                continue;
            tok = tok.substr(a, b - a + 1);
            if (!tok.empty() && have.insert(tok).second)
                add.push_back(std::move(tok));
        }
        std::sort(add.begin(), add.end());
        for (auto &s : add)
            RV.items.push_back(std::move(s));
    }
    x0::logf("damage.revive_items ok=%d count=%d%s", RV.items.empty() ? 0 : 1, (int)RV.items.size(),
             RV.items.empty() ? (" err=" + lf_quote(err)).c_str() : "");
    return RV.items;
}

int rv_item_index(const std::string &sid)
{
    const std::vector<std::string> &v = rv_items();
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == sid)
            return (int)i + 1;
    return 0;
}

void heal_load()
{
    if (RV.healLoaded)
        return;
    RV.healLoaded = true;
    std::vector<x0::TsvRow> rows;
    std::string err;
    if (!x0::data_tsv("revive_heal.tsv", rows, &err))
    {
        x0::logf("damage.revive_heal_tab ok=0 err=%s fallback=revivehp", lf_quote(err).c_str());
        return;
    }
    for (auto &r : rows)
    {
        if (r.key.size() != 2)
            continue;
        if (r.ktype.size() == 2 && r.ktype[1] == 'i')
            RV.healFx[r.key[0]][std::strtoll(r.key[1].c_str(), nullptr, 10)] = r.v;
        else if (r.key[1] == "hp")
            RV.healHp[r.key[0]] = std::strtod(r.v.c_str(), nullptr);
    }
    x0::logf("damage.revive_heal_tab ok=1 items=%d", (int)RV.healFx.size());
}

bool revive_heal(const Ref &pw, int idx)
{
    const std::vector<std::string> &items = rv_items();
    if (idx < 1 || (size_t)idx > items.size())
    {
        x0::logf("damage.revive_heal ok=0 why=bad_index idx=%d count=%d fallback=revivehp", idx, (int)items.size());
        return false;
    }
    const std::string &sid = items[idx - 1];
    heal_load();
    auto it = RV.healFx.find(sid);
    if (it == RV.healFx.end() || it->second.empty())
    {
        x0::logf("damage.revive_heal ok=0 why=no_effects item=%s fallback=revivehp", sid.c_str());
        return false;
    }
    Ref rk = x0::first_of(L"CustomConsoleManagerRK");
    if (!rk)
    {
        x0::logf("damage.revive_heal ok=0 why=no_console item=%s fallback=revivehp", sid.c_str());
        return false;
    }
    double hp0 = hp_of(pw, std::nan(""));
    force_hp(pw, F_downhp.d() + 1);
    int ok = 0;
    std::string list;
    for (auto &e : it->second)
    {
        Call c(rk, L"XApplyEffectOnPlayer");
        c.s(L"EffectPrototypeSID", std::wstring(e.second.begin(), e.second.end()));
        bool r = c.run();
        if (r)
            ok++;
        list += (list.empty() ? "" : ",") + e.second + (r ? "" : "!err");
    }
    if (ok != (int)it->second.size())
    {
        x0::logf("damage.revive_heal ok=0 why=partial item=%s applied=%d total=%d fx=%s fallback=revivehp", sid.c_str(),
                 ok, (int)it->second.size(), lf_quote(list).c_str());
        return false;
    }
    auto hh = RV.healHp.find(sid);
    RV.tr.on = true;
    RV.tr.sid = sid;
    RV.tr.t0 = x0::now();
    RV.tr.base = hp_of(pw, std::nan(""));
    RV.tr.expect = hh == RV.healHp.end() ? std::nan("") : hh->second;
    RV.tr.next = 0;
    x0::logf("damage.revive_heal ok=1 item=%s fx=%s hp_before=%s base_hp=%s expect_delta=%s", sid.c_str(),
             lf_quote(list).c_str(), std::isnan(hp0) ? "nil" : lnum(hp0).c_str(),
             std::isnan(RV.tr.base) ? "nil" : lnum(RV.tr.base).c_str(),
             std::isnan(RV.tr.expect) ? "unknown" : lnum(RV.tr.expect).c_str());
    return true;
}

void heal_trace(double now)
{
    static const double T[] = {0.5, 1, 2, 3, 4, 6, 8, 12};
    if (!RV.tr.on)
        return;
    if (RV.tr.next >= sizeof(T) / sizeof(T[0]))
    {
        RV.tr.on = false;
        return;
    }
    if (now - RV.tr.t0 < T[RV.tr.next])
        return;
    Ref pw = local_pawn();
    double hp = pw ? hp_of(pw, std::nan("")) : std::nan("");
    x0::logf("damage.revive_heal_trace item=%s dt_s=%.1f hp=%s base_hp=%s expect_delta=%s", RV.tr.sid.c_str(),
             now - RV.tr.t0, std::isnan(hp) ? "nil" : lnum(hp).c_str(),
             std::isnan(RV.tr.base) ? "nil" : lnum(RV.tr.base).c_str(),
             std::isnan(RV.tr.expect) ? "unknown" : lnum(RV.tr.expect).c_str());
    RV.tr.next++;
}

int item_count(const Ref &pw, const std::string &sid)
{
    Ref med = x0::find_path(L"/Script/Stalker2.Default__CppMediator");
    if (!med)
        return -1;
    std::wstring w(sid.begin(), sid.end());
    Call c(med, L"GetItemsCountInInventory");
    c.o(L"Obj", pw).s(L"ItemName", w);
    if (!c.run())
        return -1;
    return (int)c.ri();
}

// Distance source for revive: the raw snapshot can be stale or hold a
// body that is not where the player really is (far-body/puppet). Build
// every candidate and use the first fresh one, logging all of them.
struct RvPos
{
    bool ok = false;
    double x = 0, y = 0, z = 0, age = -1;
    std::string src = "none";
    std::string str() const
    {
        if (!ok)
            return "nil";
        return fmt("%.0f,%.0f,%.0f@%.2f", x, y, z, age);
    }
};

struct RvProbe
{
    bool has_lp = false;
    Vec3 lp{};
    RvPos snap, pup, tgt, farBody, best;
    std::string str() const
    {
        return "self=" + (has_lp ? fmt("%.0f,%.0f,%.0f", lp.x, lp.y, lp.z) : std::string("nil")) +
               " snap=" + snap.str() + " pup=" + pup.str() + " tgt=" + tgt.str() + " far=" + farBody.str() +
               " use=" + best.src;
    }
};

RvPos rv_pos_actor(const x0::Ref &a, const char *src, double now)
{
    RvPos p;
    p.src = src;
    Vec3 q;
    if (a && loc_of(a, q))
    {
        p.ok = true;
        p.x = q.x;
        p.y = q.y;
        p.z = q.z;
        p.age = 0;
    }
    else if (a)
        p.src = std::string(src) + ":nil";
    (void)now;
    // An actor location is read now, so it is not aged. Keep 0 so the
    // line shows the source freshness rather than a fake age.
    return p;
}

RvProbe rv_probe(const Ref &pw, int view, double now)
{
    RvProbe pr;
    Vec3 lp;
    if (pw && loc_of(pw, lp))
    {
        pr.has_lp = true;
        pr.lp = lp;
    }
    const x0::Snap &r = x0::remote(view);
    pr.snap.src = "snap";
    if (r.ok && r.has_pos)
    {
        pr.snap.ok = true;
        pr.snap.x = r.x;
        pr.snap.y = r.y;
        pr.snap.z = r.z;
        pr.snap.age = now - r.recv;
    }
    else
        pr.snap.src = "snap:nil";
    pr.pup = rv_pos_actor(m01::puppet(view), "pup", now);
    pr.tgt = rv_pos_actor(m01::target(view), "tgt", now);
    pr.farBody = rv_pos_actor(m01::far_body(view), "far", now);
    // Prefer a fresh snapshot (the sender's own pawn), then the local
    // representations the client already drives.
    if (pr.snap.ok && pr.snap.age < 2)
        pr.best = pr.snap;
    else if (pr.pup.ok)
        pr.best = pr.pup;
    else if (pr.tgt.ok)
        pr.best = pr.tgt;
    else if (pr.farBody.ok)
        pr.best = pr.farBody;
    else if (pr.snap.ok)
        pr.best = pr.snap;
    return pr;
}

bool remote_near(const Ref &pw, double now, double radius, double &dist, int view = 0, RvProbe *out = nullptr)
{
    dist = -1;
    RvProbe pr = rv_probe(pw, view, now);
    if (out)
        *out = pr;
    if (!pr.has_lp || !pr.best.ok)
        return false;
    dist = std::sqrt((pr.best.x - pr.lp.x) * (pr.best.x - pr.lp.x) + (pr.best.y - pr.lp.y) * (pr.best.y - pr.lp.y));
    return dist <= radius;
}

bool view_fresh(int v, double now)
{
    const x0::Snap &r = x0::remote(v);
    const x0::Peer &p = x0::peer(v);
    return r.ok && r.has_pos && (now - r.recv) < 2 && p.state == x0::Peer::up && !p.left;
}

bool parse_rv3(int view, int64_t &rev, int64_t &die, int64_t &tpid, bool &three, int64_t &item, double &dist)
{
    std::string s;
    std::vector<int64_t> f;
    dist = -1;
    if (!x0::rpart("RV", s, view) || !rv_fields(s, 2, 5, f))
        return false;
    three = f.size() >= 3;
    rev = f[0];
    die = f[1];
    tpid = three ? f[2] : (int64_t)x0::my_pid();
    item = f.size() >= 4 ? f[3] : 0;
    if (f.size() == 5)
        dist = (double)f[4];
    return true;
}

bool parse_rv_ack(std::string_view v, int64_t &req, int &code, int64_t &tpid, double &hd, double &cd, double &hx,
                  double &hy, double &hz, double &cx, double &cy, double &cz, std::string &src)
{
    auto p = pieces(std::string(v), ',');
    if (p.size() < 4)
        return false;
    for (char c : p[0])
        if (c < '0' || c > '9')
            return false;
    auto parse_i64 = [](const std::string &s, int64_t &out) -> bool {
        if (s.empty())
            return false;
        char *e = nullptr;
        out = std::strtoll(s.c_str(), &e, 10);
        return e && e != s.c_str() && *e == 0;
    };
    int64_t code64 = 0;
    if (!parse_i64(p[0], req) || !parse_i64(p[1], code64) || !parse_i64(p[2], tpid))
        return false;
    code = (int)code64;
    if (req <= 0)
        return false;
    auto num = [](const std::string &s, double &out) -> bool {
        if (s.empty())
            return false;
        char *e = nullptr;
        out = std::strtod(s.c_str(), &e);
        return e && *e == 0 && std::isfinite(out);
    };
    size_t i = 3;
    double *out[8] = {&hd, &cd, &hx, &hy, &hz, &cx, &cy, &cz};
    for (int k = 0; k < 8; ++k, ++i)
        if (i < p.size() && num(p[i], *out[k]))
        {
        }
        else
        {
            *out[k] = 0;
        }
    src = i < p.size() ? p[i] : "none";
    return true;
}

bool parse_go(const std::string &g, int64_t &seq, std::string &kind, int &pid)
{
    auto p = pieces(g, ',');
    if (p.size() < 2 || p.size() > 3)
        return false;
    for (char c : p[0])
        if (c < '0' || c > '9')
            return false;
    seq = std::strtoll(p[0].c_str(), nullptr, 10);
    kind = p[1];
    if (kind != "alldown" && kind != "bleed")
        return false;
    pid = -1;
    if (p.size() == 3)
    {
        for (char c : p[2])
            if (c < '0' || c > '9')
                return false;
        pid = std::atoi(p[2].c_str());
    }
    return seq > 0;
}

void vl_session(int v)
{
    const x0::Peer &p = x0::peer(v);
    VLife &L = VL[v];
    if (p.id == L.id && p.sessions == L.ses)
        return;
    L.id = p.id;
    L.ses = p.sessions;
    L.seen = false;
    L.rRev = L.rDie = 0;
    if (v >= 0 && v < x0::kMaxClients)
    {
        RV.rxL[v].clear();
        RV.rxRV[v].clear();
    }
    L.shotSeen.clear();
    L.ffSeen.clear();
    L.mdSeen.clear();
    L.mdDefer.clear();
    L.recentShots.clear();
    L.downNotice.reset();
}

std::string rv_partner(int view);

std::string rv_partner_for_pid(int pid)
{
    if (pid >= 0)
    {
        for (int v = 0; v < x0::max_clients(); ++v)
        {
            if (x0::view_pid(v) == pid)
                return rv_partner(v);
        }
        return pname(pid);
    }
    return rv_partner(-1);
}

void rv_wipe_toast(bool allDown, int pid, double now)
{
    if (F_revmsg.i() != 1)
        return;
    if (RV.wipeShown && now - RV.wipeAt < 6.0)
        return;
    RV.wipeShown = true;
    RV.wipeAt = now;
    std::string msg = allDown ? nola_text::tx(nola_text::T::rev_all_down)
                              : nola_text::fmt(nola_text::T::rev_partner_bled_out, {{"name", rv_partner_for_pid(pid)}});
    x0::ui_msg("revwipe", msg, 6.0);
}

void go_apply(const std::string &kind, int pid, double now)
{
    int me = x0::my_pid();
    if (kind == "bleed" && pid == me)
        return;
    if (F_bothdie.i() != 1)
    {
        x0::logf("damage.gameover_skip why=bothdie_off kind=%s pid=%d", kind.c_str(), pid);
        return;
    }
    GO.dying = true;
    if (LF.down)
    {
        if (!LF.both)
        {
            LF.both = true;
            LF.killAt = std::max(LF.killAt, now + 1.5);
            rv_wipe_toast(kind == "alldown", pid, now);
            x0::logf("damage.gameover_apply act=die_downed kind=%s pid=%d me=%d", kind.c_str(), pid, me);
        }
        return;
    }
    if (!RV.pd)
    {
        RV.pd = true;
        RV.pdWait = false;
        RV.pdNext = now + 1.5;
        RV.pdTries = 0;
        rv_wipe_toast(kind == "alldown", pid, now);
        x0::logf("damage.gameover_apply act=die_partner kind=%s pid=%d me=%d", kind.c_str(), pid, me);
    }
}

void go_raise(const char *kind, int pid, double now)
{
    if (!x0::is_host() || !multi() || F_bothdie.i() != 1)
        return;
    if (GO.latched)
    {
        x0::logf("damage.gameover_skip why=already_latched seq=%lld kind=%s pid=%d", (long long)GO.seq, kind, pid);
        return;
    }
    GO.seq++;
    GO.latched = true;
    GO.at = now;
    GO.until = now + kGoLatchSec;
    GO.txt = pid >= 0 ? fmt("%lld,%s,%d", (long long)GO.seq, kind, pid) : fmt("%lld,%s", (long long)GO.seq, kind);
    x0::logf("damage.gameover_raise seq=%lld kind=%s pid=%d go=%s", (long long)GO.seq, kind, pid, GO.txt.c_str());
    go_apply(kind, pid, now);
}

std::string go_out()
{
    if (!multi() || !x0::is_host() || GO.txt.empty() || x0::now() >= GO.until)
        return "";
    return "#GO:" + GO.txt;
}

void go_watch(double now)
{
    if (x0::is_host())
    {
        if (GO.latched && now - GO.at > kGoLatchSec)
            GO.latched = false;
        return;
    }
    const x0::Peer &p = x0::peer(0);
    if (p.id != GO.hostId || p.sessions != GO.hostSes)
    {
        GO.hostId = p.id;
        GO.hostSes = p.sessions;
        GO.armed = false;
        GO.last = 0;
    }
    if (!x0::remote(0).ok)
        return;
    std::string g;
    int64_t seq = 0;
    std::string kind;
    int pid = -1;
    bool ok = x0::rpart("GO", g, 0) && parse_go(g, seq, kind, pid);
    if (!GO.armed)
    {
        GO.armed = true;
        GO.last = ok ? seq : 0;
        if (ok)
            x0::logf("damage.gameover_skip why=preexisting go=%s", g.c_str());
        return;
    }
    if (!ok || seq <= GO.last)
        return;
    GO.last = seq;
    x0::logf("damage.gameover_recv seq=%lld kind=%s pid=%d go=%s", (long long)seq, kind.c_str(), pid, g.c_str());
    go_apply(kind, pid, now);
}

void go_alldown(double now)
{
    if (!x0::is_host() || F_bothdown.i() != 1 || F_bothdie.i() != 1 || !LF.down || LF.both)
    {
        g_allDownSince = -1.0;
        return;
    }
    int up = 0;
    bool all = true;
    x0::each_view([&](int v, const x0::Snap &s, const x0::Peer &p) {
        if (!s.ok || p.left)
            return;
        if (p.state != x0::Peer::up)
        {
            all = false;
            return;
        }
        up++;
        char st = 0;
        double rh, rm;
        if (!(parse_life(st, rh, rm, v) && st == 'w' && (now - s.recv) < 2))
            all = false;
    });
    if (up == 0 || !all)
    {
        g_allDownSince = -1.0;
        return;
    }
    if (g_allDownSince < 0.0)
        g_allDownSince = now;
    const double rtt = g_links.link_rtt_s ? g_links.link_rtt_s() : 0.0;
    if (now - g_allDownSince < alldown_debounce_s(rtt))
        return;
    go_raise("alldown", -1, now);
}

void rv_watch_multi(double now)
{
    x0::each_view([&](int v, const x0::Snap &, const x0::Peer &) {
        vl_session(v);
        VLife &L = VL[v];
        int64_t a = 0, b = 0, tp = 0, it = 0;
        bool three = false;
        double rd = -1;
        if (!parse_rv3(v, a, b, tp, three, it, rd))
            return;
        if (!L.seen || a < L.rRev || b < L.rDie)
        {
            L.seen = true;
            L.rRev = a;
            L.rDie = b;
            return;
        }
        int pid = x0::view_pid(v);
        if (a > L.rRev)
        {
            L.rRev = a;
            if (tp == x0::my_pid())
            {
                RV.req = a;
                RV.reqAt = now;
                RV.reqView = v;
                RV.reqItem = (int)it;
                RV.reqDist = rd;
            }
        }
        if (b > L.rDie)
        {
            L.rDie = b;
            if (x0::is_host())
                go_raise("bleed", pid, now);
        }
    });
}

int rv_best_down(const Ref &pw, double now)
{
    int best = -1;
    double bd = 0;
    Vec3 lp;
    bool hl = pw && loc_of(pw, lp);
    x0::each_view([&](int v, const x0::Snap &s, const x0::Peer &) {
        char st = 0;
        double rh, rm;
        bool dn = view_fresh(v, now) && parse_life(st, rh, rm, v) && st == 'w';
        if (!dn)
            return;
        double d = hl ? (s.x - lp.x) * (s.x - lp.x) + (s.y - lp.y) * (s.y - lp.y) : 1e30;
        if (best < 0 || d < bd)
        {
            best = v;
            bd = d;
        }
    });
    return best;
}

bool any_alive_near(const Ref &pw, double now, double rr)
{
    Vec3 lp;
    if (!pw || !loc_of(pw, lp))
        return false;
    bool hit = false;
    x0::each_view([&](int v, const x0::Snap &s, const x0::Peer &) {
        char st = 0;
        double rh, rm;
        if (!view_fresh(v, now) || !parse_life(st, rh, rm, v) || st != 'a')
            return;
        if ((s.x - lp.x) * (s.x - lp.x) + (s.y - lp.y) * (s.y - lp.y) <= rr * rr)
            hit = true;
    });
    return hit;
}

void rv_watch(double now)
{
    if (multi())
    {
        rv_watch_multi(now);
        return;
    }
    int64_t a = 0, b = 0, it = 0;
    double dist = -1;
    if (!parse_rv(a, b, it, &dist))
        return;
    if (!RV.seen || a < RV.rRev || b < RV.rDie)
    {
        RV.seen = true;
        RV.rRev = a;
        RV.rDie = b;
        return;
    }
    if (a > RV.rRev)
    {
        RV.rRev = a;
        RV.req = a;
        RV.reqAt = now;
        RV.reqItem = (int)it;
        RV.reqDist = dist;
    }
    if (b > RV.rDie)
    {
        RV.rDie = b;
        if (F_bothdie.i() != 1)
        {
            x0::logf("damage.partner_die_skip why=bothdie_off seq=%lld", (long long)b);
            return;
        }
        if (!RV.pd)
        {
            RV.pd = true;
            RV.pdWait = false;
            RV.pdNext = now + 1.5;
            RV.pdTries = 0;
            rv_wipe_toast(false, -1, now);
            x0::logf("damage.partner_die_recv seq=%lld", (long long)b);
        }
    }
}

bool life_kill(const Ref &pw)
{
    int c = LF.down ? LF.cause : 0;
    int nt = F_deathneutral.i() == 1 ? 0 : 1;
    int ty = c ? (c & 0xff) : 6 * nt, src = c ? ((c >> 8) & 0xff) : 2 * nt;
    return brief_damage(pw, 100000.0, F_dmgap10.d() / 10.0, L"None", false, 0, ty, src);
}

bool partner_death(const Ref &pw, double now)
{
    if (!RV.pd)
        return false;
    if (!alive_of(pw))
    {
        RV.pd = false;
        RV.wipeShown = false;
        return false;
    }
    if (g_links.god_other && g_links.god_other())
    {
        if (!RV.pdWait)
        {
            RV.pdWait = true;
            x0::logf("damage.partner_die_wait why=god_held kind=%s", GO.dying ? "gameover" : "partner");
        }
        return false;
    }
    if (now < RV.pdNext)
        return true;
    RV.pdNext = now + 1;
    if (RV.pdTries >= 10)
    {
        x0::logf("damage.partner_die_giveup kind=%s tries=%d", GO.dying ? "gameover" : "partner", RV.pdTries);
        RV.pd = false;
        RV.wipeShown = false;
        return false;
    }
    god_drop(GO.dying ? "gameover" : "partner_dead");
    double h0 = hp_of(pw, std::nan(""));
    bool ok = life_kill(pw);
    double h1 = hp_of(pw, std::nan(""));
    RV.pdTries++;
    x0::logf("damage.partner_die_kill ok=%d kind=%s hp_before=%s hp_after=%s alive=%d try=%d", ok ? 1 : 0,
             GO.dying ? "gameover" : "partner", std::isnan(h0) ? "nil" : lnum(h0).c_str(),
             std::isnan(h1) ? "nil" : lnum(h1).c_str(), alive_of(pw) ? 1 : 0, RV.pdTries);
    return true;
}

std::string rv_partner(int view)
{
    if (view >= 0)
    {
        std::string nm = s2m_session::peer_name(view);
        if (!nm.empty())
            return nm;
        int pid = x0::view_pid(view);
        if (pid >= 0)
            return pname(pid);
    }
    return nola_text::tx(nola_text::T::rev_partner);
}

void rv_partner_say_fb(nola_text::T t, const std::string &who, double secs, double now)
{
    RV.fbUntil = std::max(RV.fbUntil, now + secs);
    RV.partnerUiFb = true;
    if (F_revmsg.i() != 1)
        return;
    RV.partnerUiOn = true;
    x0::ui_msg("revpartner", nola_text::fmt(t, {{"name", who}}), secs);
}

void rv_partner_clear()
{
    RV.fbUntil = -1;
    RV.partnerUiFb = false;
    if (!RV.partnerUiOn)
        return;
    RV.partnerUiOn = false;
    RV.partnerUiNear = false;
    RV.partnerUiDistM = -1;
    RV.partnerUiView = -1;
    RV.partnerUiWho.clear();
    RV.partnerUiAt = -1e9;
    x0::screen_text_clear("revpartner");
    x0::log("damage.partner_down_ui on=0");
}

void rv_partner_ui(bool active, int view, const std::string &who, double dist, bool inRange, double now,
                   bool nativeReady = false)
{
    if (!active || F_revmsg.i() != 1)
    {
        rv_partner_clear();
        return;
    }
    if (now < RV.sentUntil || now < RV.fbUntil)
        return;
    if (inRange && nativeReady)
    {
        rv_partner_clear();
        return;
    }
    const int distM = dist >= 0.0 ? std::max(0, (int)std::lround(dist / 100.0)) : 0;
    const bool stateChanged =
        !RV.partnerUiOn || RV.partnerUiWho != who || RV.partnerUiNear != inRange || RV.partnerUiView != view;
    const bool needRedraw = stateChanged || RV.partnerUiFb || (now - RV.partnerUiAt) >= 20.0 ||
                            (!inRange && distM != RV.partnerUiDistM && (now - RV.partnerUiAt) >= 1.0);
    if (!needRedraw)
        return;
    std::string msg;
    if (inRange)
        msg = nola_text::fmt(nola_text::T::rev_prompt, {{"name", who}});
    else
        msg = nola_text::fmt(F_reviveitem.i() == 1 ? nola_text::T::rev_partner_down_item
                                                   : nola_text::T::rev_partner_down_prox,
                             {{"name", who}, {"dist", std::to_string(distM)}});
    x0::ui_msg("revpartner", msg, 20);
    if (stateChanged)
        x0::logf("damage.partner_down_ui on=1 who=%s dist_m=%d near=%d", lf_quote(who).c_str(), distM, inRange ? 1 : 0);
    RV.partnerUiOn = true;
    RV.partnerUiFb = false;
    RV.partnerUiNear = inRange;
    RV.partnerUiDistM = distM;
    RV.partnerUiView = view;
    RV.partnerUiWho = who;
    RV.partnerUiAt = now;
}

int rv_down_left()
{
    if (F_downsecs.d() <= 0)
        return -1;
    double l = F_downsecs.d() - (x0::now() - LF.at);
    return l > 0 ? (int)std::ceil(l) : 0;
}

bool rv_being_revived_now(double now, std::string &byWho)
{
    if (!LF.down || F_reviveitem.i() != 1 || !RV.req || (now - RV.reqAt) >= F_revwait.d())
        return false;
    byWho = multi() ? rv_partner(RV.reqView) : rv_partner(0);
    return true;
}

void rv_down_say(bool fresh = true)
{
    if (F_revmsg.i() != 1)
        return;
    using nola_text::T;
    bool die = F_downdie.i() == 1;
    int left = rv_down_left();
    RV.downLeft = left;
    std::string byWho;
    const bool beingRev = rv_being_revived_now(x0::now(), byWho);
    RV.downBeingRev = beingRev;
    std::string msg;
    if (beingRev)
        msg = nola_text::fmt(T::rev_being_revived, {{"name", byWho}});
    else if (left < 0)
    {
        if (F_reviveitem.i() == 1)
            msg = nola_text::tx(T::rev_down_item_notimer);
        else
            msg = nola_text::fmt(T::rev_down_prox_notimer,
                                 {{"rev", std::to_string((long long)std::llround(F_revivesecs.d()))}});
    }
    else if (F_reviveitem.i() == 1)
        msg = nola_text::fmt(die ? T::rev_down_item_die : T::rev_down_item_up, {{"left", std::to_string(left)}});
    else
        msg = nola_text::fmt(
            die ? T::rev_down_prox_die : T::rev_down_prox_up,
            {{"rev", std::to_string((long long)std::llround(F_revivesecs.d()))}, {"left", std::to_string(left)}});
    if (!beingRev && F_downrescue.i() == 1 && peer_in())
        msg += " " + nola_text::fmt(T::rescue_hint, {{"secs", std::to_string((int)RescueHold::kHold)}});
    if (fresh)
        RV.done.clear();
    RV.downTxt = true;
    x0::ui_top("revdown", msg, 0);
}

void rv_down_clear()
{
    RV.downBeingRev = false;
    if (!RV.downTxt)
        return;
    RV.downTxt = false;
    x0::ui_top_clear("revdown");
}

void rv_done_set(const std::string &name)
{
    (void)name;
    if (F_revmsg.i() != 1)
        return;
    RV.done = nola_text::tx(nola_text::T::rev_done);
}

void rv_done_flush(bool camBusy, bool alive)
{
    std::string byWho;
    const bool beingRev = rv_being_revived_now(x0::now(), byWho);
    if (!LF.down)
        rv_down_clear();
    else if (RV.downTxt && (beingRev != RV.downBeingRev || (!beingRev && rv_down_left() != RV.downLeft)))
        rv_down_say(false);
    if (RV.done.empty() || camBusy)
        return;
    if (alive && !LF.down)
        x0::ui_msg("revdone", RV.done, 4);
    RV.done.clear();
}

void rv_snap_items(const Ref &pw, bool active)
{
    if (!active || !pw || F_reviveitem.i() != 1)
    {
        RV.itemSnap.clear();
        return;
    }
    for (const std::string &sid : rv_items())
        RV.itemSnap[sid] = item_count(pw, sid);
}

void rv_request_send(const Ref &pw, int view, const std::string &who, double dist, const RvProbe &pr,
                     const std::string &got, int have, bool native)
{
    (void)pw;
    double now = x0::now();
    RV.rev++;
    g_rvStart = now;
    RV.item = F_reviveheal.i() == 1 ? rv_item_index(got) : 0;
    RV.tpid = view >= 0 ? x0::view_pid(view) : (x0::is_host() ? 1 : 0);
    RV.reqDist = dist >= 0 ? dist : -1;
    RV.pendReq = RV.rev;
    RV.pendSid = got;
    RV.pendHave = have;
    RV.pendView = view;
    RV.pendAt = now;
    RV.pendDist = dist;
    RV.pendTpid = RV.tpid;
    RV.pendSrc = pr.best.src;
    RV.pendNative = native;
    RV.sentUntil = now + 5;
    x0::io_urgent("life_edge");
    x0::logf("damage.revive_req ok=1 native=%d seq=%lld pid=%lld who=%s item=%s have=%d dist_cm=%lld src=%s %s%s",
             native ? 1 : 0, (long long)RV.rev, (long long)RV.tpid, lf_quote(who).c_str(), got.c_str(), have,
             (long long)std::llround(dist), pr.best.src.c_str(), pr.str().c_str(),
             nola::time::st(x0::wall_ms()).c_str());
    if (native)
        rv_partner_clear();
    else
        rv_partner_say_fb(nola_text::T::rev_sent, who, 3, now);
}

void rv_request(const Ref &pw, int view, const std::string &who, double dist, const RvProbe &pr)
{
    double now = x0::now();
    std::string got;
    int have = 0;
    for (const std::string &sid : rv_items())
    {
        int n = item_count(pw, sid);
        if (n > 0)
        {
            got = sid;
            have = n;
            break;
        }
    }
    if (got.empty())
    {
        RV.noUntil = now + 1;
        x0::logf("damage.revive_req ok=0 why=no_medkit who=%s dist_cm=%.0f checked=%d%s", lf_quote(who).c_str(), dist,
                 (int)rv_items().size(), nola::time::st(x0::wall_ms()).c_str());
        rv_partner_say_fb(nola_text::T::rev_nomedkit, who, 3, now);
        return;
    }
    rv_request_send(pw, view, who, dist, pr, got, have, false);
}

int rv_match_whc_view(const Ref &comp)
{
    if (!comp)
        return -1;
    if (multi())
    {
        if (RV.ctxView >= 0 && m01::wounded_hold_comp(RV.ctxView).same(comp))
            return RV.ctxView;
        for (int v = 0; v < x0::kMaxClients; ++v)
            if (m01::wounded_hold_comp(v).same(comp))
                return v;
        return -1;
    }
    return m01::wounded_hold_comp(0).same(comp) ? 0 : -1;
}

void on_wounded_hold_ref(const Ref &comp, const std::unordered_map<std::string, int> *preSnap)
{
    if (F_lifeguard.i() != 1 || F_reviveitem.i() != 1 || F_revnative.i() != 1)
    {
        x0::logf(x0::LogLevel::Debug, "damage.wh_run act=bail why=flag_off lg=%lld ri=%lld rn=%lld",
                 (long long)F_lifeguard.i(), (long long)F_reviveitem.i(), (long long)F_revnative.i());
        return;
    }
    double now = x0::now();
    if (now - RV.nativeAt < 1.0)
    {
        x0::logf(x0::LogLevel::Debug, "damage.wh_run act=bail why=cooldown dt=%.2f", now - RV.nativeAt);
        return;
    }
    int mview = rv_match_whc_view(comp);
    if (mview < 0)
    {
        x0::logf(x0::LogLevel::Debug, "damage.wh_run act=bail why=not_puppet_whc");
        return;
    }
    Ref pw = local_pawn();
    if (!pw || LF.down || !alive_of(pw))
    {
        x0::logf(x0::LogLevel::Info, "damage.wh_run act=bail why=local_unready view=%d pw=%d down=%d alive=%d", mview,
                 pw ? 1 : 0, LF.down ? 1 : 0, (pw && alive_of(pw)) ? 1 : 0);
        return;
    }
    const auto &snap = (preSnap && !preSnap->empty()) ? *preSnap : RV.itemSnap;
    std::string consumed;
    int had = 0;
    for (const std::string &sid : rv_items())
    {
        auto it = snap.find(sid);
        int prev = it != snap.end() ? it->second : 0;
        int cur = item_count(pw, sid);
        if (prev > 0 && cur < prev)
        {
            consumed = sid;
            had = prev;
            break;
        }
    }
    if (consumed.empty())
    {
        consumed = "Medkit";
        had = 1;
        x0::logf(x0::LogLevel::Info, "damage.wh_run act=fallback_medkit view=%d", mview);
    }
    double dist = -1;
    RvProbe pr;
    remote_near(pw, now, F_reviveradius.d() + 150.0, dist, mview, &pr);
    RV.nativeAt = now;
    m01::note_wounded_heal(mview);
    std::string who = rv_partner(mview);
    rv_request_send(pw, multi() ? mview : -1, who, dist, pr, consumed, had, true);
    rv_snap_items(pw, RV.ctx);
}

void rv_ack_in(std::string_view v, int view)
{
    int64_t req = 0, tpid = 0;
    int code = 0;
    double hd = -1, cd = -1, hx = 0, hy = 0, hz = 0, cx = 0, cy = 0, cz = 0;
    std::string src;
    if (!parse_rv_ack(v, req, code, tpid, hd, cd, hx, hy, hz, cx, cy, cz, src))
        return;
    if (RV.pendView >= 0 && view != RV.pendView)
        return;
    if (!RV.pendReq || req != RV.pendReq || tpid != x0::my_pid())
        return;
    RV.ackReq = req;
    RV.ackTpid = tpid;
    RV.ackCode = code;
    RV.ackAt = x0::now();
    RV.ackHDist = hd;
    RV.ackCDist = cd;
    RV.ackHx = hx;
    RV.ackHy = hy;
    RV.ackHz = hz;
    RV.ackCx = cx;
    RV.ackCy = cy;
    RV.ackCz = cz;
    RV.ackSrc = src;
}

void rv_take_tick(double now)
{
    if (RV.takeSid.empty() || now < RV.takeVerifyAt)
        return;
    Ref pw = local_pawn();
    int n = pw ? item_count(pw, RV.takeSid) : -1;
    std::string ui = g_links.item_refresh ? g_links.item_refresh() : std::string("no_link");
    if (n >= 0 && n < RV.takeHad)
    {
        x0::logf("damage.revive_take ok=1 item=%s before=%d after=%d delta=%d ui=%s%s", RV.takeSid.c_str(), RV.takeHad,
                 n, n - RV.takeHad, lf_quote(ui).c_str(), nola::time::st(x0::wall_ms()).c_str());
        RV.takeSid.clear();
        RV.takeVerifyAt = -1;
        return;
    }
    // Do not retry item_take here: a lagging inventory count after a
    // successful take must not consume a second medkit.
    x0::logf("damage.revive_take ok=0 why=count_unchanged item=%s before=%d after=%d retry=0 ui=%s%s",
             RV.takeSid.c_str(), RV.takeHad, n, lf_quote(ui).c_str(), nola::time::st(x0::wall_ms()).c_str());
    RV.takeSid.clear();
    RV.takeVerifyAt = -1;
}

void rv_ack_tick(double now)
{
    if (!RV.pendReq)
        return;
    if (RV.ackReq == RV.pendReq)
    {
        const int64_t req = RV.pendReq;
        const std::string sid = RV.pendSid;
        const int had = RV.pendHave;
        const bool native = RV.pendNative;
        RV.pendNative = false;
        if (RV.ackCode == 1)
        {
            bool ok = true;
            if (!native)
                ok = g_links.item_take && g_links.item_take(sid);
            std::string ui = g_links.item_refresh ? g_links.item_refresh() : std::string("no_link");
            if (!native && ok)
            {
                RV.takeSid = sid;
                RV.takeHad = had;
                RV.takeAt = now;
                RV.takeVerifyAt = now + 0.6;
                RV.takeTries = 0;
            }
            x0::logf("damage.revive_ack ok=1 seq=%lld native=%d take_ok=%d item=%s had=%d host_cm=%.0f cli_cm=%.0f "
                     "src=%s host_pos=%.0f,%.0f,%.0f cli_pos=%.0f,%.0f,%.0f ui=%s%s",
                     (long long)req, native ? 1 : 0, ok ? 1 : 0, sid.c_str(), had, RV.ackHDist, RV.ackCDist,
                     RV.ackSrc.c_str(), RV.ackHx, RV.ackHy, RV.ackHz, RV.ackCx, RV.ackCy, RV.ackCz,
                     lf_quote(ui).c_str(), nola::time::st(x0::wall_ms()).c_str());
        }
        else
        {
            bool refundOk = false;
            if (native && !sid.empty() && g_links.item_give)
            {
                refundOk = g_links.item_give(sid);
                if (g_links.item_refresh)
                    g_links.item_refresh();
            }
            RV.noUntil = now + 1;
            RV.sentUntil = std::min(RV.sentUntil, now + 1);
            RV.fbUntil = std::min(RV.fbUntil, now + 1);
            x0::logf("damage.revive_ack ok=0 why=refused seq=%lld native=%d refund_ok=%d item=%s had=%d host_cm=%.0f "
                     "cli_cm=%.0f src=%s host_pos=%.0f,%.0f,%.0f cli_pos=%.0f,%.0f,%.0f%s",
                     (long long)req, native ? 1 : 0, refundOk ? 1 : 0, sid.c_str(), had, RV.ackHDist, RV.ackCDist,
                     RV.ackSrc.c_str(), RV.ackHx, RV.ackHy, RV.ackHz, RV.ackCx, RV.ackCy, RV.ackCz,
                     nola::time::st(x0::wall_ms()).c_str());
        }
        RV.pendReq = 0;
        RV.ackReq = 0;
        return;
    }
    const double ackTimeout = rv_ack_timeout_s();
    if (now - RV.pendAt > ackTimeout)
    {
        const bool native = RV.pendNative;
        RV.pendNative = false;
        bool refundOk = false;
        if (native && !RV.pendSid.empty() && g_links.item_give)
        {
            refundOk = g_links.item_give(RV.pendSid);
            if (g_links.item_refresh)
                g_links.item_refresh();
        }
        RV.noUntil = now + 1;
        RV.sentUntil = std::min(RV.sentUntil, now + 1);
        RV.fbUntil = std::min(RV.fbUntil, now + 1);
        x0::logf("damage.revive_ack ok=0 why=timeout seq=%lld native=%d refund_ok=%d wait_s=%.1f item=%s had=%d%s",
                 (long long)RV.pendReq, native ? 1 : 0, refundOk ? 1 : 0, ackTimeout, RV.pendSid.c_str(), RV.pendHave,
                 nola::time::st(x0::wall_ms()).c_str());
        RV.pendReq = 0;
    }
}

// Toast for each peer that goes down, so a downed peer other than the one the revpartner banner names is not missed.
// Runs only with 2+ clients: with one peer the banner already names it. `shown` is the view that banner names.
void rv_peer_notices(const Ref &pw, int shown, double now)
{
    if (F_revmsg.i() != 1)
        return;
    Vec3 lp;
    const bool hl = pw && loc_of(pw, lp);
    x0::each_view([&](int v, const x0::Snap &s, const x0::Peer &) {
        if (v < 0 || v >= x0::kMaxClients)
            return;
        vl_session(v);
        char st = 0;
        double rh, rm;
        const bool known = view_fresh(v, now) && parse_life(st, rh, rm, v);
        const bool ready = hl && !s2m_session::peer_name(v).empty();
        if (!VL[v].downNotice.step(known, known && st == 'w', ready, v == shown, now))
            return;
        const double dist = hl ? std::sqrt((s.x - lp.x) * (s.x - lp.x) + (s.y - lp.y) * (s.y - lp.y)) : 0.0;
        const int distM = std::max(0, (int)std::lround(dist / 100.0));
        const std::string who = rv_partner(v);
        // A downed player cannot revive anyone, so the revive hint is left out while the local player is down.
        const nola_text::T row = LF.down                 ? nola_text::T::rev_peer_down_self
                                 : F_reviveitem.i() == 1 ? nola_text::T::rev_partner_down_item
                                                         : nola_text::T::rev_partner_down_prox;
        x0::ui_msg("revpeerdown" + std::to_string(v),
                   nola_text::fmt(row, {{"name", who}, {"dist", std::to_string(distM)}}), 6);
        x0::logf("damage.peer_down_ui view=%d who=%s dist_m=%d", v, lf_quote(who).c_str(), distM);
    });
}

// Hold-to-rescue for a downed player. Moves only the local pawn beside the nearest standing peer; health, life state
// and revive requests are untouched, so the player still has to be revived.
bool rescue_blocked(const Ref &pw)
{
    if (!pw || !LF.down || LF.dying || LF.both || GO.dying || !alive_of(pw) || !peer_in())
        return true;
    if (host_cine_now() || cine_frozen_now() || !m01::body_gate())
        return true;
    if (s2m_lshold_busy() || s2m_travel_tpf_busy() || s2m_save_join_busy() || !s2m_travel_ft_lock().empty())
        return true;
    return false;
}

enum class RescueMove
{
    moved,
    none,
    distant,
    blocked
};

RescueMove rescue_move(const Ref &pw, double now, std::string &who)
{
    Vec3 lp;
    if (!loc_of(pw, lp))
        return RescueMove::none;
    int best = -1;
    double bd = 0, yaw = 0;
    Vec3 dest;
    x0::each_view([&](int v, const x0::Snap &r, const x0::Peer &) {
        char st = 0;
        double hp = 0, mx = 0;
        if (!view_fresh(v, now) || !r.has_pos || r.recv > now || !parse_life(st, hp, mx, v) || st != 'a' || hp <= 0 ||
            !std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.z) || !std::isfinite(r.yaw))
            return;
        const double d = (r.x - lp.x) * (r.x - lp.x) + (r.y - lp.y) * (r.y - lp.y) + (r.z - lp.z) * (r.z - lp.z);
        if (!std::isfinite(d) || (best >= 0 && d >= bd))
            return;
        best = v;
        bd = d;
        dest = Vec3{r.x, r.y, r.z};
        yaw = r.yaw;
    });
    if (best < 0)
        return RescueMove::none;
    who = rv_partner(best);
    // Same split as the console teleport: a plain teleport only for a short hop, the travel pull for a long one.
    const double dist = std::sqrt(bd);
    const bool longDist = dist > 20000.0;
    if (longDist && !(x0::port(x0::Mod::travel) && x0::fi("tpfloor", 0) == 1 && s2m_travel_ready()))
    {
        x0::logf("damage.rescue act=none why=too_far who=%s dist_cm=%.0f", lf_quote(who).c_str(), dist);
        return RescueMove::distant;
    }
    s2m_travel_suppress_ft(10.0);
    // The pawn is movement-locked while downed, so land at the peer's own height and let the physics settle.
    for (int i = 0; i < 8; ++i)
    {
        const double a = (yaw + 90 + i * 45) * (PI / 180.0);
        const double x = dest.x + 120 * std::cos(a), y = dest.y + 120 * std::sin(a);
        bool ok;
        if (longDist)
            ok = s2m_travel_pull_now(x, y, dest.z, yaw, "nola rescue");
        else
        {
            Call c(pw, L"K2_TeleportTo");
            c.v(L"DestLocation", Vec3{x, y, dest.z}).r(L"DestRotation", Rot{0.0, yaw, 0.0});
            ok = c.run() && c.rb();
        }
        if (ok)
        {
            x0::logf("damage.rescue act=moved who=%s dist_cm=%.0f method=%s try=%d", lf_quote(who).c_str(), dist,
                     longDist ? "pull_now" : "teleport", i + 1);
            return RescueMove::moved;
        }
        if (longDist)
            break;
    }
    x0::logf("damage.rescue act=blocked who=%s dist_cm=%.0f", lf_quote(who).c_str(), dist);
    return RescueMove::blocked;
}

void rescue_tick()
{
    using nola_text::T;
    const double now = x0::now();
    Ref pw = local_pawn();
    if (!pw.same(RS.owner))
    {
        if (RS.hold.shown >= 0)
            x0::screen_text_clear("s2m_rescue");
        RS.hold.reset();
        RS.owner = pw;
    }
    const bool held = F_downrescue.i() == 1 && x0::key_down(0x24);
    const RescueHold::Out o = RS.hold.step(held, held && !rescue_blocked(pw), now);
    switch (o.act)
    {
    case RescueHold::Act::none:
        break;
    case RescueHold::Act::clear:
        x0::screen_text_clear("s2m_rescue");
        break;
    case RescueHold::Act::progress:
        x0::ui_msg("s2m_rescue", nola_text::fmt(T::rescue_progress, {{"secs", std::to_string(o.remaining)}}), 1.5);
        break;
    case RescueHold::Act::cooling:
        x0::ui_msg("s2m_rescue", nola_text::tx(T::rescue_wait), 3);
        break;
    case RescueHold::Act::fire: {
        std::string who;
        switch (rescue_move(pw, now, who))
        {
        case RescueMove::moved:
            RS.hold.moved(now);
            LF.hasNear = false;
            x0::ui_msg("s2m_rescue", nola_text::tx(T::rescue_done), 5);
            break;
        case RescueMove::none:
            x0::log("damage.rescue act=none why=no_standing_peer");
            x0::ui_msg("s2m_rescue", nola_text::tx(T::rescue_none), 4);
            break;
        case RescueMove::distant:
            x0::ui_msg("s2m_rescue", nola_text::tx(T::rescue_far), 4);
            break;
        case RescueMove::blocked:
            x0::ui_msg("s2m_rescue", nola_text::tx(T::rescue_blocked), 4);
            break;
        }
        break;
    }
    }
}

void rv_tick_multi()
{
    double now = x0::now();
    bool press = RV.press || x0::key_down('F');
    RV.press = false;
    Ref pw = local_pawn();
    bool meOk = F_lifeguard.i() == 1 && pw && !LF.down && alive_of(pw);
    int best = meOk ? rv_best_down(pw, now) : -1;
    rv_peer_notices(pw, best, now);
    std::string who = best >= 0 ? rv_partner(best) : std::string();
    double dist = -1;
    RvProbe pr;
    const double rr = F_reviveradius.d();
    if (best >= 0)
    {
        const double thresh = (RV.ctx && RV.ctxView == best) ? (rr + 50.0) : rr;
        const bool inRange = remote_near(pw, now, thresh, dist, best, &pr);
        RV.ctx = F_reviveitem.i() == 1 && inRange;
        RV.ctxView = RV.ctx ? best : -1;
    }
    else
    {
        RV.ctx = false;
        RV.ctxView = -1;
    }
    rv_snap_items(pw, best >= 0 && dist >= 0.0 && dist <= rr + 150.0);
    const bool nativeReady =
        RV.ctx && F_revnative.i() == 1 && wh_detour_active() && best >= 0 && m01::wounded_prompt_ready(best);
    rv_partner_ui(best >= 0, best, who, dist, RV.ctx, now, nativeReady);
    if (!press || !RV.ctx || nativeReady)
        return;
    if (now < RV.sentUntil || now < RV.noUntil)
        return;
    if (RV.pendReq && now - RV.pendAt < 5)
    {
        x0::logf("damage.revive_skip why=pending_ack seq=%lld wait_s=%.1f%s", (long long)RV.pendReq, now - RV.pendAt,
                 nola::time::st(x0::wall_ms()).c_str());
        return;
    }
    rv_request(pw, best, who, dist, pr);
}

void rv_tick()
{
    double now = x0::now();
    rv_ack_tick(now);
    rv_take_tick(now);
    heal_trace(now);
    if (multi())
    {
        rv_tick_multi();
        return;
    }
    bool press = RV.press || x0::key_down('F');
    RV.press = false;
    Ref pw = local_pawn();
    char st = 0;
    double rh, rm;
    bool meOk = F_lifeguard.i() == 1 && pw && !LF.down && alive_of(pw);
    bool partnerDown = meOk && view_fresh(0, now) && parse_life(st, rh, rm) && st == 'w';
    double dist = -1;
    RvProbe pr;
    const double rr = F_reviveradius.d();
    if (partnerDown)
    {
        const double thresh = (RV.ctx && RV.ctxView == 0) ? (rr + 50.0) : rr;
        const bool inRange = remote_near(pw, now, thresh, dist, 0, &pr);
        RV.ctx = F_reviveitem.i() == 1 && inRange;
        RV.ctxView = RV.ctx ? 0 : -1;
    }
    else
    {
        RV.ctx = false;
        RV.ctxView = -1;
    }
    rv_snap_items(pw, partnerDown && dist >= 0.0 && dist <= rr + 150.0);
    const bool nativeReady = RV.ctx && F_revnative.i() == 1 && wh_detour_active() && m01::wounded_prompt_ready(0);
    std::string who = rv_partner(0);
    rv_partner_ui(partnerDown, 0, who, dist, RV.ctx, now, nativeReady);
    if (!press || !RV.ctx || nativeReady)
        return;
    if (now < RV.sentUntil || now < RV.noUntil)
        return;
    if (RV.pendReq && now - RV.pendAt < 5)
    {
        x0::logf("damage.revive_skip why=pending_ack seq=%lld wait_s=%.1f%s", (long long)RV.pendReq, now - RV.pendAt,
                 nola::time::st(x0::wall_ms()).c_str());
        return;
    }
    rv_request(pw, -1, who, dist, pr);
}

void bleed_out(const Ref &pw, double now)
{
    DI.downUntil = std::max(DI.downUntil, now + 1);
    if (g_links.god_other && g_links.god_other())
    {
        if (!LF.dieWait)
        {
            LF.dieWait = true;
            x0::logf("damage.bleedout_wait why=god_held down_s=%lld", (long long)F_downsecs.i());
        }
        return;
    }
    if (now < LF.killAt)
        return;
    LF.killAt = now + 1;
    LF.dying = true;
    rv_down_clear();
    s2m::hitshield::g_shield.clear();
    god_drop(LF.both ? (multi() ? "gameover" : "both_down") : "timeout");
    double h0 = hp_of(pw, std::nan(""));
    bool ok = life_kill(pw);
    double h1 = hp_of(pw, std::nan(""));
    LF.kills++;
    const char *kind = LF.both ? (multi() ? "gameover" : "both_down") : "bleedout";
    x0::logf("damage.bleedout_kill ok=%d kind=%s down_s=%.1f hp_before=%s hp_after=%s alive=%d try=%d", ok ? 1 : 0,
             kind, now - LF.at, std::isnan(h0) ? "nil" : lnum(h0).c_str(), std::isnan(h1) ? "nil" : lnum(h1).c_str(),
             alive_of(pw) ? 1 : 0, LF.kills);
}

void hitshield_arm_pawn(const Ref &pw)
{
    int64_t uid = 0;
    if (guid_of(pw, uid) && uid > 0 && static_cast<uint64_t>(uid) < s2m::hitshield::kUidLimit)
        s2m::hitshield::g_shield.arm(static_cast<uint32_t>(uid));
}

void stimm_ensure_loaded()
{
    if (s2n_stimm::g_gate.is_loaded())
        return;
    std::vector<x0::TsvRow> rows;
    std::string err;
    if (x0::data_tsv("revive_immune.tsv", rows, &err))
        (void)s2n_stimm::g_gate.load_tsv(rows);
}

void downdot_step(const Ref &pw, double now)
{
    if (F_downdot.i() != 1)
    {
        LF.lastBleed = lnum(bleed_clear(pw));
        return;
    }
    if (!LF.dotLoaded)
    {
        LF.dotLoaded = true;
        std::vector<x0::TsvRow> rows;
        std::string err;
        if (x0::data_tsv("revive_dot.tsv", rows, &err))
            LF.dotRules = s2m_dot::parse_tsv(rows);
    }
    if (LF.dotRules.empty())
    {
        LF.lastBleed = lnum(bleed_clear(pw));
        return;
    }
    if (!LF.dotThrottle.due(now, true))
        return;
    for (const s2m_dot::Rule &r : LF.dotRules)
    {
        const std::wstring wGet(r.getFn.begin(), r.getFn.end());
        const double cur = x0::call_d(pw, wGet.c_str(), -1.0);
        if (r.id == "bleed")
            LF.lastBleed = lnum(cur);
        if (s2m_dot::should_clamp(r, cur))
        {
            const std::wstring wSet(r.setFn.begin(), r.setFn.end());
            const std::wstring wParam(r.param.begin(), r.param.end());
            Call c(pw, wSet.c_str());
            c.f(wParam.c_str(), static_cast<float>(r.to));
            c.run();
        }
    }
}

void life_reset()
{
    DI.downUntil = 0;
    LF.dying = false;
    LF.both = false;
    LF.revGraceUntil = 0;
    RV.wipeShown = false;
    s2m::hitshield::g_shield.clear();
    s2n_stimm::g_gate.disarm();
    LF.dotThrottle.reset();
}

void load_guard(const Ref &pw)
{
    bool dead = false;
    if (pw)
    {
        Call c(pw, L"IsAlive");
        dead = c.run() && !c.rb();
    }
    bool want = F_dieload.i() == 1 && x0::is_client() && dead && peer_in();
    if (want != LF.loadBlock)
    {
        LF.loadBlock = want;
        bool ok = s2m_life_load_block(want);
        if (want)
        {
            LF.loadTries = s2m_life_load_tries();
            s2m_life_load_hidden(&LF.loadBuilds);
            x0::logf("damage.load_guard ok=%d block=1 why=client_dead", ok ? 1 : 0);
        }
        else
            x0::logf("damage.load_guard ok=%d block=0 why=%s", ok ? 1 : 0, dead ? "no_host" : "alive");
    }
    if (LF.loadBlock)
    {
        int b = 0;
        int h = s2m_life_load_hidden(&b);
        if (b > LF.loadBuilds)
        {
            x0::logf("damage.load_guard_ui builds=%d hidden_total=%d", b, h);
            LF.loadBuilds = b;
        }
    }
    int n = LF.loadBlock ? s2m_life_load_tries() : LF.loadTries;
    if (LF.loadBlock && n > LF.loadTries)
    {
        x0::logf("damage.load_guard_deny tries=%d", n);
        LF.loadTries = n;
        const double now = x0::now();
        if (now - LF.loadToastAt >= 3.5)
        {
            LF.loadToastAt = now;
            x0::ui_msg("revloadblk", nola_text::tx(nola_text::T::coop_host_load_only), 3.5);
        }
    }
}

void death_watch(const Ref &pw)
{
    if (!pw)
        return;
    if (!pw.same(RV.dwPawn))
    {
        // A host pawn replaced after one was already seen is a save reload or respawn. A game-over raised for the old
        // pawn no longer applies, so stop restating it to clients that have not loaded yet.
        if (should_clear_go_on_pawn_swap(RV.dwPawn, x0::is_host()))
        {
            GO.txt.clear();
            GO.until = 0;
            GO.latched = false;
        }
        RV.dwPawn = pw;
        RV.dwAlive = false;
        GO.dying = false;
        LF.revGraceUntil = 0;
    }
    Call c(pw, L"IsAlive");
    if (!c.run())
        return;
    if (c.rb())
    {
        RV.dwAlive = true;
        return;
    }
    if (!RV.dwAlive)
        return;
    RV.dwAlive = false;
    const char *how = LF.down ? (LF.both        ? (multi() ? "gameover" : "both_down")
                                 : LF.kills > 0 ? "bleedout"
                                                : "died_downed")
                              : "direct";
    life_reset();
    bool byGo = GO.dying;
    GO.dying = false;
    if (F_bothdie.i() != 1)
        return;
    if (RV.pd || byGo)
    {
        x0::logf("damage.death_echo_skip why=%s", byGo ? "host_gameover" : "partner_death");
        if (x0::is_client() && g_links.die_follow)
            g_links.die_follow();
        return;
    }
    if (multi())
    {
        bool any = false;
        x0::each_view([&](int, const x0::Snap &, const x0::Peer &p) {
            if (p.state == x0::Peer::up)
                any = true;
        });
        if (!any)
        {
            x0::logf("damage.death_local send=0 why=no_peer cause=%s", how);
            return;
        }
        RV.die++;
        x0::io_urgent("life_edge");
        x0::logf("damage.death_local send=1 seq=%lld pid=%d cause=%s hp=%s", (long long)RV.die, x0::my_pid(), how,
                 lnum(hp_of(pw, std::nan(""))).c_str());
        if (x0::is_host())
            go_raise("bleed", 0, x0::now());
        if (x0::is_client() && g_links.die_follow)
            g_links.die_follow();
        return;
    }
    if (x0::peer().state != x0::Peer::up)
    {
        x0::logf("damage.death_local send=0 why=no_peer cause=%s", how);
        return;
    }
    RV.die++;
    x0::io_urgent("life_edge");
    x0::logf("damage.death_local send=1 seq=%lld cause=%s hp=%s", (long long)RV.die, how,
             lnum(hp_of(pw, std::nan(""))).c_str());
    if (x0::is_client() && g_links.die_follow)
        g_links.die_follow();
}

void life_guard()
{
    double now = x0::now();
    Ref pw = local_pawn();
    rv_watch(now);
    if (multi())
        go_watch(now);
    death_watch(pw);
    load_guard(pw);
    if (g_links.nd_dead && g_links.nd_dead())
        return;
    if (pw && partner_death(pw, now))
        return;
    if (F_lifeguard.i() != 1 || !pw)
    {
        move_restore(pw ? "lifeguard_off" : "no_pawn");
        god_drop(pw ? "lifeguard_off" : "no_pawn");
        s2m::hitshield::g_shield.clear();
        s2n_stimm::g_gate.disarm();
        LF.dotThrottle.due(now, false);
        LF.down = false;
        LF.frozen = false;
        LF.revGraceUntil = 0;
        rv_partner_clear();
        RV.ctx = false;
        RV.ctxView = -1;
        return;
    }
    double hp = hp_of(pw, std::nan(""));
    bool alive = alive_of(pw);
    bool held = !LF.god.empty() && pw.same(LF.godPawn) && alive && !std::isnan(hp) && (LF.down || god_always());
    if (std::isnan(hp) || !alive || (hp <= 0 && !held))
    {
        if (LF.down)
            x0::logf("damage.life_died_downed hp=%s alive=%d down_s=%.1f bleed=%s",
                     std::isnan(hp) ? "nil" : lnum(hp).c_str(), alive ? 1 : 0, now - LF.at, LF.lastBleed.c_str());
        god_drop("dead");
        s2m::hitshield::g_shield.clear();
        s2n_stimm::g_gate.disarm();
        LF.dotThrottle.due(now, false);
        if (LF.down || LF.dying)
            life_reset();
        LF.down = false;
        LF.frozen = false;
        LF.revGraceUntil = 0;
        rv_partner_clear();
        RV.ctx = false;
        RV.ctxView = -1;
        return;
    }
    if (god_always() && !LF.dying)
        god_take(pw, true);
    else if (!god_always() && !LF.down && !LF.god.empty())
        god_drop(peer_in() ? "lifegod_off" : "no_peer");
    if (!LF.down)
    {
        if (RV.req)
        {
            x0::logf("damage.revive_recv_skip why=not_downed seq=%lld", (long long)RV.req);
            RV.req = 0;
        }
        if (now < LF.revGraceUntil)
        {
            if (hp < F_downhp.d() + 1.0)
                force_hp(pw, F_downhp.d() + 1.0);
            return;
        }
        if (hp <= F_downhp.d() && peer_in() && F_testgod.i() != 1)
        {
            rv_partner_clear();
            RV.ctx = false;
            RV.ctxView = -1;
            LF.down = true;
            LF.at = now;
            LF.hasNear = false;
            LF.downs++;
            DI.downUntil = F_downsecs.d() > 0 ? (now + F_downsecs.d()) : (now + 3600.0);
            LF.lethal = 0;
            LF.dieWait = false;
            LF.killAt = 0;
            LF.kills = 0;
            RV.req = 0;
            LF.dying = false;
            LF.both = false;
            double lhAge = 1e9;
            int lhC = g_links.last_cause ? g_links.last_cause(lhAge) : 0;
            LF.cause = lhAge <= 1.0 ? lhC : 0;
            force_hp(pw, F_downhp.d());
            god_take(pw, false);
            hitshield_arm_pawn(pw);
            LF.dotThrottle.reset();
            downdot_step(pw, now);
            if (F_downfreeze.i() == 1 && move_off(pw))
            {
                LF.frozen = true;
                LF.frozenPawn = pw;
            }
            if (F_reviveitem.i() == 1)
                x0::logf(
                    "damage.life_down count=%d hp=%.1f thresh=%lld mode=item on_timeout=%s down_s=%lld radius_cm=%lld",
                    LF.downs, hp, (long long)F_downhp.i(), F_downdie.i() == 1 ? "die" : "stand",
                    (long long)F_downsecs.i(), (long long)F_reviveradius.i());
            else
                x0::logf("damage.life_down count=%d hp=%.1f thresh=%lld mode=prox on_timeout=%s down_s=%lld "
                         "radius_cm=%lld revive_s=%lld",
                         LF.downs, hp, (long long)F_downhp.i(), F_downdie.i() == 1 ? "die" : "stand",
                         (long long)F_downsecs.i(), (long long)F_reviveradius.i(), (long long)F_revivesecs.i());
            rv_down_say();
            x0::io_urgent("life_edge");
        }
        return;
    }
    if (hp <= 0)
    {
        LF.lethal++;
        if (LF.lethal <= 5 || LF.lethal % 50 == 0)
            x0::logf("damage.life_lethal_held hp=%s down_s=%.1f count=%d", lnum(hp).c_str(), now - LF.at, LF.lethal);
    }
    if (hp < F_downhp.d())
        force_hp(pw, F_downhp.d());
    hitshield_arm_pawn(pw);
    downdot_step(pw, now);
    if (F_downfreeze.i() == 1)
    {
        Ref cm = movement_of(pw);
        uint8_t mm = 0;
        const bool hasMm = cm && x0::prop<uint8_t>(cm, "MovementMode", mm);
        if (now - LF.at >= 0.5 || !hasMm || mm != 3)
        {
            Vec3 pv{};
            const bool hasVel = x0::call_v(pw, L"GetVelocity", pv);
            const bool sliding = hasVel && (pv.x * pv.x + pv.y * pv.y) > 25.0;
            if ((hasMm && mm != 0) || sliding)
            {
                if (move_off(pw))
                {
                    LF.frozen = true;
                    LF.frozenPawn = pw;
                }
            }
        }
    }
    std::string why;
    int standItem = 0;
    bool byReq = false;
    bool byNear = false;
    std::string byName;
    if (!peer_in())
        why = "no_peer";
    else
    {
        const x0::Snap &r = x0::remote();
        char st = 0;
        double rh, rm;
        bool rl = parse_life(st, rh, rm);
        if (multi())
            go_alldown(now);
        else if (F_bothdown.i() == 1 && F_bothdie.i() == 1 && !LF.both && rl && st == 'w' && (now - r.recv) < 2 &&
                 x0::peer().state == x0::Peer::up)
        {
            LF.both = true;
            LF.killAt = std::max(LF.killAt, now + 1.5);
            rv_wipe_toast(true, -1, now);
            x0::logf("damage.life_both_down down_s=%.1f", now - LF.at);
        }
        if (LF.both)
        {
            bleed_out(pw, now);
            return;
        }
        double rr = F_reviveradius.d();
        if (F_reviveitem.i() == 1 && RV.req && now - RV.reqAt < F_revwait.d())
        {
            if (RV.reqWaitLog != RV.req)
            {
                RV.reqWaitLog = RV.req;
                x0::logf("damage.revive_wait seq=%lld wait_s=%.1f%s", (long long)RV.req, F_revwait.d(),
                         nola::time::st(x0::wall_ms()).c_str());
                if (RV.downTxt && !RV.downBeingRev)
                    rv_down_say(false);
            }
            DI.downUntil = std::max(DI.downUntil, now + 1);
            return;
        }
        if (F_reviveitem.i() == 1)
        {
            if (RV.req && multi())
            {
                double hdist = -1;
                int rv = RV.reqView;
                char st2 = 0;
                double rh2, rm2;
                bool rl2 = parse_life(st2, rh2, rm2, rv);
                RvProbe pr;
                bool inR = remote_near(pw, now, rr * 1.5, hdist, rv, &pr);
                double cdist = RV.reqDist;
                bool cliOk = cdist >= 0 && cdist <= rr + 1;
                bool aliveOk = rl2 && st2 == 'a';
                std::string who = rv_partner(rv);
                Vec3 h = pr.has_lp ? pr.lp : Vec3{};
                Vec3 c = pr.best.ok ? Vec3{pr.best.x, pr.best.y, pr.best.z} : Vec3{};
                const std::string src = pr.best.ok ? pr.best.src : std::string("none");
                if (aliveOk && (inR || cliOk))
                {
                    why = "revive_item";
                    standItem = RV.reqItem;
                    byReq = true;
                    byName = who;
                    rv_ack_set(rv, RV.req, x0::view_pid(rv), 1, hdist, cdist, h, c, src);
                    x0::logf("damage.revive_eval ok=1 seq=%lld view=%d pid=%lld who=%s host_cm=%.0f cli_cm=%.0f src=%s "
                             "state=%c %s%s",
                             (long long)RV.req, rv, (long long)x0::view_pid(rv), lf_quote(who).c_str(), hdist, cdist,
                             src.c_str(), st2, pr.str().c_str(), nola::time::st(x0::wall_ms()).c_str());
                }
                else
                {
                    rv_ack_set(rv, RV.req, x0::view_pid(rv), 0, hdist, cdist, h, c, src);
                    x0::logf("damage.revive_eval ok=0 seq=%lld view=%d pid=%lld who=%s host_cm=%.0f max_host_cm=%.0f "
                             "cli_cm=%.0f max_cli_cm=%.0f state=%c %s%s",
                             (long long)RV.req, rv, (long long)x0::view_pid(rv), lf_quote(who).c_str(), hdist, rr * 1.5,
                             cdist, rr, rl2 ? st2 : '?', pr.str().c_str(), nola::time::st(x0::wall_ms()).c_str());
                }
                RV.req = 0;
            }
            else if (RV.req)
            {
                double hdist = -1;
                RvProbe pr;
                bool inR = remote_near(pw, now, rr * 1.5, hdist, 0, &pr);
                double cdist = RV.reqDist;
                bool cliOk = cdist >= 0 && cdist <= rr + 1;
                Vec3 h = pr.has_lp ? pr.lp : Vec3{};
                Vec3 c = pr.best.ok ? Vec3{pr.best.x, pr.best.y, pr.best.z} : Vec3{};
                const std::string src = pr.best.ok ? pr.best.src : std::string("none");
                if ((inR || cliOk) && rl && st == 'a')
                {
                    why = "revive_item";
                    standItem = RV.reqItem;
                    byReq = true;
                    byName = rv_partner(0);
                    rv_ack_set(0, RV.req, x0::view_pid(0), 1, hdist, cdist, h, c, src);
                    x0::logf("damage.revive_eval ok=1 seq=%lld pair=1 host_cm=%.0f cli_cm=%.0f src=%s %s%s",
                             (long long)RV.req, hdist, cdist, src.c_str(), pr.str().c_str(),
                             nola::time::st(x0::wall_ms()).c_str());
                }
                else
                {
                    rv_ack_set(0, RV.req, x0::view_pid(0), 0, hdist, cdist, h, c, src);
                    x0::logf("damage.revive_eval ok=0 seq=%lld pair=1 host_cm=%.0f max_host_cm=%.0f state=%c %s%s",
                             (long long)RV.req, hdist, rr * 1.5, rl ? st : '?', pr.str().c_str(),
                             nola::time::st(x0::wall_ms()).c_str());
                }
                RV.req = 0;
            }
        }
        else if (multi())
        {
            if (any_alive_near(pw, now, rr))
            {
                if (!LF.hasNear)
                {
                    LF.hasNear = true;
                    LF.nearAt = now;
                }
                if (now - LF.nearAt >= F_revivesecs.d())
                {
                    why = "revive_prox";
                    byNear = true;
                    byName = rv_partner(-1);
                }
            }
            else
                LF.hasNear = false;
        }
        else
        {
            double nd = -1;
            if (rl && st == 'a' && remote_near(pw, now, rr, nd, 0))
            {
                if (!LF.hasNear)
                {
                    LF.hasNear = true;
                    LF.nearAt = now;
                }
                if (now - LF.nearAt >= F_revivesecs.d())
                {
                    why = "revive_prox";
                    byNear = true;
                    byName = rv_partner(0);
                }
            }
            else
                LF.hasNear = false;
        }
        if (why.empty() && F_downsecs.d() > 0 && now - LF.at >= F_downsecs.d())
        {
            if (F_downdie.i() == 1)
            {
                bleed_out(pw, now);
                return;
            }
            why = "timeout";
        }
    }
    if (!why.empty())
    {
        bool healed = F_reviveheal.i() == 1 && standItem > 0 && revive_heal(pw, standItem);
        if (!healed && byReq && standItem <= 0 && F_reviveheal.i() == 1)
            x0::log("damage.revive_heal ok=0 why=no_item_in_req fallback=revivehp");
        if (!healed)
            force_hp(pw, F_revivehp.d());
        if (!god_always())
            god_drop("stand_up");
        s2m::hitshield::g_shield.clear();
        stimm_ensure_loaded();
        s2n_stimm::g_gate.arm_for_now(2500);
        LF.dotThrottle.due(now, false);
        // F7: movement stays locked through DV.getup. dv_cam() starts the
        // stand-up in this same tick and move_restore() runs from dv_getup_end()
        // (or from downview_tick() when no getup starts), so WASD cannot come
        // back before damage.getup_end / damage.downcam_off.
        DI.downUntil = 0;
        DI.protectUntil = now + F_dmgspawn.d();
        if (healed)
            x0::logf("damage.life_up why=%s down_s=%.1f heal=item%s", why.c_str(), now - LF.at,
                     nola::time::st(x0::wall_ms()).c_str());
        else
            x0::logf("damage.life_up why=%s down_s=%.1f heal=hp hp=%lld%s", why.c_str(), now - LF.at,
                     (long long)F_revivehp.i(), nola::time::st(x0::wall_ms()).c_str());
        LF.down = false;
        // LF.frozen stays set: move_restore() clears it once the getup ends.
        LF.revGraceUntil = now + 2.5;
        rv_down_clear();
        if (byReq || byNear)
            rv_done_set(byName);
        x0::io_urgent("life_edge");
    }
    else
        DI.downUntil = std::max(DI.downUntil, now + 1);
}

struct NoWeap
{
    bool on = false;
    Ref pawn;
    bool fail = false;
} NW;

const wchar_t *const NW_SID = L"Nola_DownedBlock";

bool dv_getup_active();

bool nw_effect(bool on)
{
    return player_fx(on, NW_SID);
}

void noweap_tick()
{
    Ref pw = local_pawn();
    bool alive = pw && alive_of(pw);
    // The block outlives the downed state through the stand-up animation: lifting it at the revive
    // lets the game draw the weapon while the hands are still hidden for the getup, so the gun hangs
    // in the air. Released at the getup end, the game plays its normal equip once the player is up.
    bool want = F_downnoweap.i() == 1 && F_lifeguard.i() == 1 && (LF.down || dv_getup_active()) && alive && peer_in();
    if (pw && !pw.same(NW.pawn))
    {
        NW.pawn = pw;
        if (!NW.on && F_downnoweap.i() == 1 && !want)
        {
            bool ok = nw_effect(false);
            x0::logf("damage.noweap ok=%d act=cleanup why=new_pawn", ok ? 1 : 0);
        }
    }
    if (want == NW.on)
        return;
    NW.on = want;
    bool ok = nw_effect(want);
    if (want)
    {
        if (!ok && NW.fail)
            return;
        NW.fail = !ok;
        x0::logf("damage.noweap ok=%d on=1", ok ? 1 : 0);
        return;
    }
    const char *why = F_downnoweap.i() != 1  ? "flag_off"
                      : F_lifeguard.i() != 1 ? "lifeguard_off"
                      : !pw                  ? "no_pawn"
                      : !alive               ? "dead"
                      : !peer_in()           ? "no_peer"
                                             : "stand_up";
    if (!pw)
        x0::log("damage.noweap ok=1 on=0 why=no_pawn mode=pawn_exit");
    else
        x0::logf("damage.noweap ok=%d on=0 why=%s", ok ? 1 : 0, why);
}

struct DownView
{
    bool cam = false, hands = false, hold = false, getup = false, fx = false;
    Ref pawn, fxPawn;
    double fxAt = -1, fxProbe = -1;
    std::vector<Ref> hid;
    int camFail = 0;
    double getupAt = -1;
    std::string getupWhy;
} DV;

bool dv_getup_active()
{
    return DV.getup;
}

constexpr double kGetupMax = 4.0;

constexpr int kKdOk = 1;
constexpr int kKdNoHolder = 0;
constexpr int kKdSigMismatch = -1;
constexpr int kKdSehFault = -2;

constexpr int kKdHoldAlreadyClean = 2;
constexpr int kKdHoldOk = 1;
constexpr int kKdHoldInactive = 0;
constexpr int kKdHoldNoAnim = -2;
constexpr int kKdHoldResolveFailed = -3;
constexpr int kKdHoldWriteFailed = -4;

const char *kd_rc_name(int rc)
{
    switch (rc)
    {
    case kKdOk:
        return "ok";
    case kKdNoHolder:
        return "no_holder";
    case kKdSigMismatch:
        return "sig_mismatch";
    case kKdSehFault:
        return "seh_fault";
    default:
        return "unknown";
    }
}

const char *kdhold_rc_name(int rc)
{
    switch (rc)
    {
    case kKdHoldAlreadyClean:
        return "already_clean";
    case kKdHoldOk:
        return "ok";
    case kKdHoldInactive:
        return "inactive";
    case kKdHoldNoAnim:
        return "no_anim";
    case kKdHoldResolveFailed:
        return "resolve_failed";
    case kKdHoldWriteFailed:
        return "write_failed";
    default:
        return "unknown";
    }
}

bool dv_want(const Ref &pw, bool alive)
{
    return F_lifeguard.i() == 1 && LF.down && alive && peer_in() && pw;
}

const char *dv_why(const x0::Flag &f, const Ref &pw, bool alive)
{
    return f.i() != 1             ? "flag_off"
           : F_lifeguard.i() != 1 ? "lifeguard_off"
           : !pw                  ? "no_pawn"
           : !pw.same(DV.pawn)    ? "new_pawn"
           : !alive               ? "dead"
           : !peer_in()           ? "no_peer"
                                  : "stand_up";
}

void dv_unhold(const char *why)
{
    if (!DV.hold)
        return;
    DV.hold = false;
    int r = s2m_life_kdhold(DV.pawn.address(), 0);
    x0::logf("damage.kdhold_restore rc=%s why=%s", kdhold_rc_name(r), why);
}

void dv_knock_off(const char *why)
{
    const bool valid = DV.pawn.valid();
    int r = valid ? s2m_life_knock(DV.pawn.address(), 0) : kKdNoHolder;
    x0::logf("damage.downcam_off rc=%s why=%s", valid ? kd_rc_name(r) : "no_pawn", why);
}

void dv_getup_end(const char *why, double left)
{
    DV.getup = false;
    dv_knock_off(why);
    x0::logf("damage.getup_end why=%s elapsed_s=%.1f rem_s=%.2f", why, x0::now() - DV.getupAt, left);
    // F7: the stand-up animation owns the movement lock; release it here so the
    // last downcam_off and the WASD unlock land on the same frame. A redown keeps
    // it (LF.down is true again) for the next revive cycle.
    if (!LF.down)
        move_restore(why);
}

void dv_cam(const Ref &pw, bool want, bool alive)
{
    if (DV.hold && F_downhold.i() != 1)
        dv_unhold("downhold_off");
    if (want && DV.getup)
    {
        dv_getup_end("redowned", -1);
        return;
    }
    if (want == DV.cam)
        return;
    if (want)
    {
        int r = s2m_life_knock(pw.address(), 1);
        if (r == kKdOk)
        {
            DV.cam = true;
            DV.pawn = pw;
            DV.camFail = 0;
            DV.hold = F_downhold.i() == 1 && s2m_life_kdhold(pw.address(), 1) == kKdHoldOk;
            x0::logf("damage.downcam_on ok=1 rc=ok hold=%d", DV.hold ? 1 : 0);
        }
        else if (DV.camFail++ == 0)
            x0::logf("damage.downcam_on ok=0 rc=%s", kd_rc_name(r));
        return;
    }
    const char *why = dv_why(F_downcam, pw, alive);
    bool hadHold = DV.hold;
    dv_unhold(why);
    DV.cam = false;
    if (hadHold && !LF.down && pw && pw.same(DV.pawn) && alive && F_lifeguard.i() == 1)
    {
        DV.getup = true;
        DV.getupAt = x0::now();
        DV.getupWhy = why;
        x0::logf("damage.getup_start why=%s", why);
        return;
    }
    dv_knock_off(why);
}

void dv_getup_tick(const Ref &pw, bool alive)
{
    if (!DV.getup)
        return;
    double t = x0::now() - DV.getupAt;
    if (!pw || !pw.same(DV.pawn) || !alive || F_lifeguard.i() != 1)
    {
        dv_getup_end(dv_why(F_downcam, pw, alive), -1);
        return;
    }
    double left = s2m_life_kdout_left(pw.address());
    if (t >= kGetupMax || (t >= 0.3 && left >= 0 && left <= 0.05))
        dv_getup_end(DV.getupWhy.c_str(), left);
}

void dv_hands(const Ref &pw, bool want, bool alive, const char *forced = nullptr)
{
    if (want == DV.hands)
        return;
    if (want)
    {
        Ref m;
        if (!x0::prop<Ref>(pw, "Mesh", m) || !m.valid())
            return;
        std::vector<Ref> list{m};
        Call c(m, L"GetChildrenComponents");
        c.b(L"bIncludeAllDescendants", true);
        if (c.run())
            for (const Ref &r : c.rarr(L"Children"))
                list.push_back(r);
        DV.hid.clear();
        for (const Ref &r : list)
        {
            if (!r.valid() || x0::obj_name(r) == "ShadowMesh" || !x0::is_a(r, L"PrimitiveComponent") ||
                !x0::call_b(r, L"IsVisible", false))
                continue;
            if (Call(r, L"SetVisibility").b(L"bNewVisibility", false).b(L"bPropagateToChildren", false).run())
                DV.hid.push_back(r);
        }
        DV.hands = true;
        DV.pawn = pw;
        x0::logf("damage.downhands on=1 hidden=%d", (int)DV.hid.size());
        return;
    }
    int n = 0, gone = 0;
    for (const Ref &r : DV.hid)
    {
        if (!r.valid())
            gone++;
        else if (Call(r, L"SetVisibility").b(L"bNewVisibility", true).b(L"bPropagateToChildren", false).run())
            n++;
    }
    x0::logf("damage.downhands on=0 why=%s shown=%d total=%d gone=%d", forced ? forced : dv_why(F_downhands, pw, alive),
             n, (int)DV.hid.size(), gone);
    DV.hid.clear();
    DV.hands = false;
}

const double kFxWait = 2.5, kFxMin = 0.05;

bool dv_fx_effect(bool on)
{
    return player_fx(on, L"LowHealthPostProcess");
}

void dv_fx(const Ref &pw, bool want, bool alive)
{
    double now = x0::now();
    if (want && DV.fx && !pw.same(DV.fxPawn))
        want = false;
    if (!want)
    {
        DV.fxAt = DV.fxProbe = -1;
        if (!DV.fx)
            return;
        DV.fx = false;
        bool ok = dv_fx_effect(false);
        if (!pw)
            x0::log("damage.downfx ok=1 on=0 why=no_pawn mode=pawn_exit");
        else
            x0::logf("damage.downfx ok=%d on=0 why=%s", ok ? 1 : 0,
                     F_downfx.i() != 1      ? "flag_off"
                     : F_lifeguard.i() != 1 ? "lifeguard_off"
                     : !pw                  ? "no_pawn"
                     : !pw.same(DV.fxPawn)  ? "new_pawn"
                     : !alive               ? "dead"
                     : !peer_in()           ? "no_peer"
                                            : "stand_up");
        return;
    }
    if (DV.fx)
    {
        if (DV.fxProbe >= 0 && now >= DV.fxProbe)
        {
            DV.fxProbe = -1;
            x0::logf("damage.downfx_probe lowhp=%.2f", s2m_life_lowhp());
        }
        return;
    }
    if (DV.fxAt == -2)
        return;
    if (DV.fxAt < 0)
    {
        DV.fxAt = now + kFxWait;
        return;
    }
    if (now < DV.fxAt)
        return;
    DV.fxAt = -2;
    double v = s2m_life_lowhp();
    if (v >= kFxMin)
    {
        x0::logf("damage.downfx act=skip why=already_active lowhp=%.2f", v);
        return;
    }
    bool ok = dv_fx_effect(true);
    DV.fx = ok;
    DV.fxPawn = pw;
    DV.fxProbe = ok ? now + kFxWait : -1;
    x0::logf("damage.downfx ok=%d on=1 lowhp_before=%.2f", ok ? 1 : 0, v);
}

void downview_tick()
{
    Ref pw = local_pawn();
    bool alive = pw && alive_of(pw);
    bool want = dv_want(pw, alive);
    if ((DV.cam || DV.hands || DV.getup) && pw && !pw.same(DV.pawn))
        want = false;
    dv_cam(pw, want && F_downcam.i() == 1, alive);
    dv_getup_tick(pw, alive);
    // F7 safety net: dv_getup_end() owns the normal release. If the getup never
    // started (downcam/hold/flag off, pawn replaced) or somehow outlived
    // kGetupMax, release the movement lock here so it can never stick.
    if (LF.frozen && !LF.down)
    {
        if (!DV.getup)
            move_restore("getup_skip");
        else if (x0::now() - DV.getupAt > kGetupMax + 0.5)
            move_restore("getup_timeout");
    }
    dv_hands(pw, (want || DV.getup) && F_downhands.i() == 1, alive);
    dv_fx(pw, dv_want(pw, alive) && F_downfx.i() == 1, alive);
    rv_done_flush(DV.cam || DV.getup, alive);
}

void downview_unload()
{
    const char *why = "dll_unload";
    dv_unhold(why);
    bool gt = x0::on_game_thread();
    if ((DV.cam || DV.getup) && gt)
        dv_knock_off(why);
    if (DV.hands && gt)
        dv_hands(Ref{}, false, false, why);
    if (DV.fx && gt)
        x0::logf("damage.downfx ok=%d on=0 why=%s", dv_fx_effect(false) ? 1 : 0, why);
    if ((DV.cam || DV.getup || DV.hands || DV.fx) && !gt)
        x0::log("damage.downview_unload why=off_game_thread");
    DV.cam = DV.getup = DV.hands = DV.fx = false;
    DV.hid.clear();
    if (gt)
        move_restore(why);
}

struct NoBag
{
    bool on = false;
    Ref pawn;
    bool fail = false;
} NB;

bool nb_effect(bool on)
{
    return player_fx(on, L"Nola_ReviveNoBag");
}

void nobag_tick()
{
    Ref pw = local_pawn();
    bool ctx = F_revnobag.i() == 1 && RV.ctx && peer_in();
    bool held = x0::key_down('F');
    if (pw && !pw.same(NB.pawn))
    {
        NB.pawn = pw;
        if (!NB.on && F_revnobag.i() == 1 && !ctx)
        {
            bool ok = nb_effect(false);
            x0::logf("damage.nobag ok=%d act=cleanup why=new_pawn", ok ? 1 : 0);
        }
    }
    bool want = ctx || (NB.on && held && F_revnobag.i() == 1 && pw);
    if (want == NB.on)
        return;
    NB.on = want;
    bool ok = nb_effect(want);
    if (want)
    {
        if (!ok && NB.fail)
            return;
        NB.fail = !ok;
        x0::logf("damage.nobag ok=%d on=1", ok ? 1 : 0);
        return;
    }
    if (!pw)
        x0::log("damage.nobag ok=1 on=0 why=no_pawn mode=pawn_exit");
    else
        x0::logf("damage.nobag ok=%d on=0 why=%s", ok ? 1 : 0, F_revnobag.i() != 1 ? "flag_off" : "ctx_end");
}

// ---- Downed-player aggro hold. While a player is downed, every hostile NPC near them has its personal relation toward
// that player's entity held at neutral (host pawn for the host, the remote-target body for a client), so it drops the
// target and picks another one; the saved values are written back when the player is up. Runs on the host only: it
// is the authority for NPC AI and client-side NPCs are copies.
namespace da = s2m::damage::downaggro;

struct DaSlot
{
    da::Latch latch;
    da::Book book;
    std::unordered_map<uint32_t, Ref> refs;
    double sweepAt = -1e9, onAt = 0, saveUntil = 0;
    bool announced = false;
    int taken = 0, reasserted = 0, stuck = 0, sweeps = 0;
};

struct DaSt
{
    // [0, kMaxClients): the target body of that client view. [kMaxClients]: the host's own pawn.
    DaSlot s[x0::kMaxClients + 1];
    int onN = 0, offN = 0, takenTot = 0, restoredTot = 0, failTot = 0, stuckTot = 0;
} DA;
constexpr int kDaHost = x0::kMaxClients;

struct DaEnt
{
    bool ok = false;
    Ref pawn, pup;
    int64_t uid = 0;
};

struct DaSweep
{
    int cand = 0, taken = 0, reasserted = 0, fail = 0, focus = 0, stuck = 0, gone = 0;
    bool relOk = true;
};

const char *da_who(int slot)
{
    return slot == kDaHost ? "host" : "client";
}

int rel_get(uint32_t a, uint32_t b, int32_t &v, int &lev)
{
    const da::RelIo &io = da::io();
    return io.get ? io.get(a, b, v, lev) : s2rel::get(a, b, v, lev);
}

int rel_set(uint32_t a, uint32_t b, int32_t v)
{
    const da::RelIo &io = da::io();
    return io.set ? io.set(a, b, v) : s2rel::set(a, b, v);
}

// Writes `want` and confirms the pair now reads at that level (`exact`: at that value), with one corrected retry.
// `landed` receives the last value read back, when there was one.
bool da_force(uint32_t npc, uint32_t ent, int32_t want, bool exact = false, std::optional<int32_t> *landed = nullptr)
{
    int32_t put = want;
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        int32_t v = 0;
        int lev = -1;
        if (rel_set(npc, ent, put) || rel_get(npc, ent, v, lev))
            return false;
        if (landed)
            *landed = v;
        const std::optional<int32_t> next = exact ? da::retry_exact(put, want, v) : da::retry_value(want, lev, v);
        if (!next)
            return true;
        put = *next;
    }
    return false;
}

// " npc=<actor> uid=<uid> proto=<prototype id>" for the relation logs.
std::string npc_tag(const Ref &o, uint32_t uid)
{
    long long proto = -1;
    Ref m = mediator();
    if (m && o)
    {
        Call c(m, L"GetPrototypeID");
        c.o(L"Actor", o);
        if (c.run())
            proto = (long long)c.ri();
    }
    return fmt(" npc=%s uid=%u proto=%lld", o ? after_last(x0::full_name(o), ".:").c_str() : "?", uid, proto);
}

bool da_uid_ok(int64_t u)
{
    return u >= 0 && u < 0xfffffff0ll;
}

bool da_resolve(int slot, const Ref &pw, DaEnt &e)
{
    e = DaEnt{};
    if (slot == kDaHost)
    {
        if (!pw || !rel_host(pw, e.uid) || !da_uid_ok(e.uid))
            return false;
        e.pawn = pw;
    }
    else
    {
        Ref tg = m01::target(slot);
        if (!tg.valid() || m01::target_parked(slot) || !tgt_uid(e.uid, slot) || !da_uid_ok(e.uid))
            return false;
        e.pawn = tg;
        e.pup = m01::puppet(slot);
    }
    e.ok = true;
    return true;
}

bool da_focused(const Ref &npc, const DaEnt &e)
{
    Ref m = mediator();
    if (!m)
        return false;
    Call c(m, L"GetFocusedEnemy");
    c.o(L"Obj", npc);
    if (!c.run())
        return false;
    Ref f = c.ro();
    return f.valid() && (f.same(e.pawn) || (e.pup.valid() && f.same(e.pup)));
}

// True while a downed player's hold covers this NPC; the relation mirror must not copy hostility back onto it.
bool downaggro_holds(uint32_t npc)
{
    for (const DaSlot &s : DA.s)
        if (s.latch.on && s.book.holds(npc))
            return true;
    return false;
}

DaSweep da_sweep(int slot, const DaEnt &e, const Ref &pw, double now)
{
    DaSlot &S = DA.s[slot];
    DaSweep r;
    S.sweeps++;
    if (size_t dropped = S.book.retarget(e.uid))
    {
        S.refs.clear();
        x0::logf("damage.downaggro act=reset who=%s view=%d uid=%lld why=entity_changed dropped=%d", da_who(slot),
                 slot == kDaHost ? -1 : slot, (long long)e.uid, (int)dropped);
    }
    Vec3 ep{};
    if (!loc_of(e.pawn, ep))
        return r;
    const double r2 = da::kRadiusCm * da::kRadiusCm;
    std::vector<std::pair<double, Ref>> cand;
    for (const Ref &o : x0::all_of(L"Pawn"))
    {
        if (!o.valid() || o.same(e.pawn) || (pw && o.same(pw)) || m01::is_m1_body(o) ||
            !contains(x0::full_name(o), "BP_AI_"))
            continue;
        Vec3 q;
        if (!loc_of(o, q))
            continue;
        const double d = d2xy(q, ep.x, ep.y);
        if (d > r2 || !alive_of(o))
            continue;
        cand.emplace_back(d, o);
    }
    std::sort(cand.begin(), cand.end(),
              [](const std::pair<double, Ref> &a, const std::pair<double, Ref> &b) { return a.first < b.first; });
    if (cand.size() > 2 * da::kMaxHeld)
        cand.resize(2 * da::kMaxHeld);
    r.cand = (int)cand.size();
    const uint32_t ent = (uint32_t)e.uid;
    for (const auto &c : cand)
    {
        int64_t u = 0;
        if (!guid_of(c.second, u) || !da_uid_ok(u) || u == e.uid)
            continue;
        const uint32_t npc = (uint32_t)u;
        int32_t v = 0;
        int lev = -1;
        if (int rc = rel_get(npc, ent, v, lev))
        {
            r.fail++;
            r.relOk = r.relOk && rc != 1 && rc != 3;
            continue;
        }
        const da::Book::Do act = S.book.see(npc, lev);
        if (act == da::Book::Do::none)
            continue;
        if (act == da::Book::Do::take)
        {
            // Recorded before the write: a write that lands but fails its read-back is still undone later.
            S.book.add(npc, v);
            S.refs[npc] = c.second;
        }
        if (!da_force(npc, ent, da::kNeutral))
        {
            r.fail++;
            continue;
        }
        if (act == da::Book::Do::take)
        {
            r.taken++;
            if (S.taken + r.taken <= 16)
            {
                int32_t after = 0;
                int al = -1;
                rel_get(npc, ent, after, al);
                x0::logf("damage.downaggro act=take who=%s view=%d%s before=%d after=%d level=%d->%d", da_who(slot),
                         slot == kDaHost ? -1 : slot, npc_tag(c.second, npc).c_str(), (int)v, lev, (int)after, al);
            }
        }
        else
            r.reasserted++;
    }
    for (size_t i = 0; i < S.book.held.size();)
    {
        da::Entry &h = S.book.held[i];
        auto it = S.refs.find(h.npc);
        if (it == S.refs.end() || !it->second.valid() || !alive_of(it->second))
        {
            S.refs.erase(h.npc);
            S.book.held.erase(S.book.held.begin() + (std::ptrdiff_t)i);
            r.gone++;
            continue;
        }
        const bool focused = da_focused(it->second, e);
        r.focus += focused ? 1 : 0;
        if (h.note_focus(focused, now))
        {
            r.stuck++;
            x0::logf("damage.downaggro act=stuck who=%s uid=%lld npc=%s npc_uid=%u focus_s=%.1f", da_who(slot),
                     (long long)e.uid, after_last(x0::full_name(it->second), ".:").c_str(), h.npc, da::kStuckSec);
        }
        ++i;
    }
    S.taken += r.taken;
    S.reasserted += r.reasserted;
    S.stuck += r.stuck;
    DA.takenTot += r.taken;
    DA.failTot += r.fail;
    DA.stuckTot += r.stuck;
    return r;
}

// Writes every held relation back to its saved value. Entries whose NPC (or the entity) is gone are counted, not
// written: a uid may already belong to something else.
void da_restore(int slot, DaSlot &S, const DaEnt &cur, int &ok, int &fail, int &gone, int *inexact = nullptr)
{
    ok = fail = gone = 0;
    if (inexact)
        *inexact = 0;
    const bool entOk = cur.ok && cur.uid == S.book.ent;
    const double now = x0::now();
    int logged = 0;
    for (const da::Entry &h : S.book.held)
    {
        auto it = S.refs.find(h.npc);
        int64_t u = 0;
        if (!entOk || it == S.refs.end() || !it->second.valid() || !alive_of(it->second) || !guid_of(it->second, u) ||
            u != (int64_t)h.npc)
        {
            gone++;
            continue;
        }
        // The relation mirror leaves the NPC alone while the table settles back to the saved value.
        g_settle.note(0, h.npc, now);
        int32_t before = 0, bl = -1;
        rel_get(h.npc, (uint32_t)S.book.ent, before, bl);
        std::optional<int32_t> landed;
        const bool exact = da_force(h.npc, (uint32_t)S.book.ent, h.orig, true, &landed);
        const bool levelOk = landed && da::level_of(*landed) == da::level_of(h.orig);
        if (exact)
            ok++;
        else if (levelOk)
        {
            ok++;
            if (inexact)
                ++*inexact;
        }
        else
            fail++;
        if (!exact || logged < 16)
        {
            ++logged;
            x0::logf("damage.downaggro act=restore who=%s view=%d%s held=%d want=%d after=%d exact=%d", da_who(slot),
                     slot == kDaHost ? -1 : slot, npc_tag(it->second, h.npc).c_str(), (int)before, (int)h.orig,
                     landed ? (int)*landed : 0, exact ? 1 : 0);
        }
    }
}

void da_end(int slot, const DaEnt &cur, const char *why, double now)
{
    DaSlot &S = DA.s[slot];
    int ok = 0, fail = 0, gone = 0, inexact = 0;
    da_restore(slot, S, cur, ok, fail, gone, &inexact);
    DA.offN++;
    DA.restoredTot += ok;
    DA.failTot += fail;
    x0::logf("damage.downaggro act=off who=%s view=%d why=%s ok=%d restored=%d fail=%d gone=%d inexact=%d "
             "held_s=%.1f taken=%d reasserted=%d stuck=%d sweeps=%d",
             da_who(slot), slot == kDaHost ? -1 : slot, why, fail == 0 ? 1 : 0, ok, fail, gone, inexact, now - S.onAt,
             S.taken, S.reasserted, S.stuck, S.sweeps);
    S.book.clear();
    S.refs.clear();
    S.taken = S.reasserted = S.stuck = S.sweeps = 0;
    S.announced = false;
    S.saveUntil = 0;
}

void da_announce(int slot, const DaEnt &e, const DaSweep &r, const char *why)
{
    DaSlot &S = DA.s[slot];
    S.announced = true;
    DA.onN++;
    const bool ok = e.ok && r.relOk && r.fail == 0;
    x0::logf("damage.downaggro act=on who=%s view=%d uid=%lld ok=%d%s%s cand=%d taken=%d fail=%d focus=%d held=%d "
             "total=%d",
             da_who(slot), slot == kDaHost ? -1 : slot, (long long)e.uid, ok ? 1 : 0, ok ? "" : " why=", ok ? "" : why,
             r.cand, r.taken, r.fail, r.focus, (int)S.book.held.size(), DA.onN);
}

// ---- Saves. A game save stores the relation table, so a save taken while NPCs are held would make them neutral for
// good after a reload. Two guards: the relations are put back just before a save is written (the hold is re-applied
// a moment after), and whatever was still held when a save was serialized is listed in a file beside that save and
// put back when the save is loaded.
struct DaRecover
{
    bool active = false;
    std::vector<da::Saved> todo;
    std::wstring path;
    double loadAt = 0, nextAt = 0;
    int tries = 0, restored = 0, skipped = 0;
} REC;

std::wstring da_sidecar_path(const char *guid, const wchar_t *dir)
{
    if (!guid || !dir || !da::guid_ok(guid))
        return {};
    std::wstring d = dir;
    if (!d.empty() && d.back() != L'\\' && d.back() != L'/')
        d += L'\\';
    const std::string n = da::sidecar_name(guid);
    return d + std::wstring(n.begin(), n.end());
}

void da_release_all_runtime(const char *why)
{
    for (int s = 0; s <= kDaHost; ++s)
    {
        DaSlot &S = DA.s[s];
        if (!S.latch.on)
            continue;
        x0::logf("damage.downaggro act=reset who=%s view=%d why=%s dropped=%d", da_who(s), s == kDaHost ? -1 : s, why,
                 (int)S.book.held.size());
        S.book.clear();
        S.refs.clear();
        S.latch = da::Latch{};
        S.taken = S.reasserted = S.stuck = S.sweeps = 0;
        S.announced = false;
        S.saveUntil = 0;
    }
}

void da_recover_step(double now)
{
    if (!REC.active)
        return;
    if (!x0::is_host())
    {
        REC = DaRecover{};
        return;
    }
    if (now < REC.loadAt + da::kRecoverDelaySec || now < REC.nextAt || !local_pawn().valid())
        return;
    REC.nextAt = now + da::kRecoverRetrySec;
    REC.tries++;
    std::vector<da::Saved> left;
    int fail = 0;
    for (const da::Saved &s : REC.todo)
    {
        int32_t v = 0;
        int lev = -1;
        if (rel_get(s.npc, s.ent, v, lev))
        {
            left.push_back(s);
            continue;
        }
        // Only a pair the hold left neutral is put back; a pair that is hostile, or that something else changed
        // since, is not ours to touch.
        if (lev != da::kNeutralLevel)
        {
            REC.skipped++;
            continue;
        }
        std::optional<int32_t> landed;
        if (da_force(s.npc, s.ent, s.orig, true, &landed) || (landed && da::level_of(*landed) == da::level_of(s.orig)))
        {
            g_settle.note(0, s.npc, now);
            REC.restored++;
        }
        else
        {
            left.push_back(s);
            fail++;
        }
    }
    REC.todo.swap(left);
    if (!REC.todo.empty() && REC.tries < da::kRecoverTries)
        return;
    x0::logf("damage.downaggro act=recover ok=%d n=%d skipped=%d left=%d tries=%d", REC.todo.empty() ? 1 : 0,
             REC.restored, REC.skipped, (int)REC.todo.size(), REC.tries);
    DA.restoredTot += REC.restored;
    if (!REC.path.empty())
        DeleteFileW(REC.path.c_str());
    REC = DaRecover{};
}

void downaggro_tick()
{
    const bool host = x0::is_host();
    const bool flagOn = host && F_downaggro.i() == 1;
    double now = x0::now();
    da_recover_step(now);
    // Held relations are only ever captured after the previous world's leftovers are back.
    if (REC.active)
        return;
    Ref pw;
    bool havePw = false;
    for (int s = 0; s <= kDaHost; ++s)
    {
        DaSlot &S = DA.s[s];
        bool downed = false;
        if (flagOn)
        {
            if (s == kDaHost)
            {
                if (F_lifeguard.i() == 1 && LF.down)
                {
                    if (!havePw)
                    {
                        pw = local_pawn();
                        havePw = true;
                    }
                    downed = pw.valid();
                }
            }
            else if (s < x0::views())
            {
                char st = 0;
                double rh, rm;
                downed = view_fresh(s, now) && parse_life(st, rh, rm, s) && st == 'w';
            }
        }
        if (!S.latch.on && !downed)
            continue;
        if (!havePw)
        {
            pw = local_pawn();
            havePw = true;
        }
        const double grace = flagOn ? da::kReleaseSec : 0.0;
        const da::Latch::Edge edge = S.latch.step(da::want_hold(flagOn, downed), now, grace);
        if (edge == da::Latch::Edge::off)
        {
            DaEnt cur;
            da_resolve(s, pw, cur);
            da_end(s, cur, !host ? "not_host" : F_downaggro.i() != 1 ? "flag_off" : "up", now);
            continue;
        }
        if (edge == da::Latch::Edge::on)
        {
            S.onAt = now;
            S.sweepAt = -1e9;
            S.announced = false;
        }
        if (!S.latch.on || now < S.sweepAt || now < S.saveUntil)
            continue;
        DaEnt e;
        if (!da_resolve(s, pw, e))
        {
            // The body may not exist yet (target still spawning): keep trying, and say so once.
            if (!S.announced && now - S.onAt >= 2.0)
                da_announce(s, e, DaSweep{}, "no_entity");
            continue;
        }
        S.sweepAt = now + da::kSweepSec;
        const DaSweep r = da_sweep(s, e, pw, now);
        if (!S.announced)
            da_announce(s, e, r, r.relOk ? "rel_write" : "rel_unavailable");
        else if (r.taken || r.reasserted || r.fail || r.gone)
        {
            static int n = 0;
            ++n;
            if (n <= 20 || n % 20 == 0)
                x0::logf("damage.downaggro act=sweep who=%s uid=%lld taken=%d reasserted=%d fail=%d gone=%d focus=%d "
                         "held=%d n=%d",
                         da_who(s), (long long)e.uid, r.taken, r.reasserted, r.fail, r.gone, r.focus,
                         (int)S.book.held.size(), n);
        }
    }
}

// Called on the game thread just before a save is written: the table must not carry the hold.
void downaggro_before_save()
{
    if (!x0::on_game_thread())
        return;
    const double now = x0::now();
    Ref pw;
    bool havePw = false;
    for (int s = 0; s <= kDaHost; ++s)
    {
        DaSlot &S = DA.s[s];
        if (!S.latch.on || S.book.held.empty())
        {
            if (S.latch.on)
                S.saveUntil = now + da::kSaveWindowSec;
            continue;
        }
        if (!havePw)
        {
            pw = local_pawn();
            havePw = true;
        }
        DaEnt cur;
        da_resolve(s, pw, cur);
        int ok = 0, fail = 0, gone = 0;
        da_restore(s, S, cur, ok, fail, gone);
        x0::logf("damage.downaggro act=presave who=%s view=%d ok=%d restored=%d fail=%d gone=%d", da_who(s),
                 s == kDaHost ? -1 : s, fail == 0 ? 1 : 0, ok, fail, gone);
        DA.restoredTot += ok;
        DA.failTot += fail;
        // What could not be written back stays held (and listed in the save's sidecar).
        std::vector<da::Entry> keep;
        std::unordered_map<uint32_t, Ref> keepRefs;
        if (fail > 0 && cur.ok && cur.uid == S.book.ent)
            for (const da::Entry &h : S.book.held)
            {
                int32_t v = 0;
                int lev = -1;
                auto it = S.refs.find(h.npc);
                if (it != S.refs.end() && !rel_get(h.npc, (uint32_t)S.book.ent, v, lev) && lev != da::kEnemyLevel)
                {
                    keep.push_back(h);
                    keepRefs[h.npc] = it->second;
                }
            }
        S.book.held.swap(keep);
        S.refs.swap(keepRefs);
        S.saveUntil = now + da::kSaveWindowSec;
        S.sweepAt = std::max(S.sweepAt, S.saveUntil);
    }
}

// Called after the game serialized a save (the bytes are already fixed) and before it is written: records what was
// still held at that moment beside the save, or removes the record a previous save of this slot left.
void downaggro_on_save_enqueue(const char *guid, const wchar_t *dir)
{
    const std::wstring path = da_sidecar_path(guid, dir);
    if (path.empty() || !x0::is_host())
        return;
    std::vector<da::Saved> v;
    for (const DaSlot &S : DA.s)
        if (S.latch.on)
            for (const da::Entry &h : S.book.held)
                if (v.size() < da::kMaxSaved && da::uid_ok(S.book.ent))
                    v.push_back({(uint32_t)S.book.ent, h.npc, h.orig});
    if (v.empty())
    {
        if (DeleteFileW(path.c_str()))
            x0::logf("damage.downaggro act=sidecar ok=1 n=0 save=%.8s", guid);
        return;
    }
    unsigned long err = 0;
    nola::fs::WriteOpts o;
    o.lastErr = &err;
    const bool ok = nola::fs::write_atomic(path, da::encode_saved(v), o);
    x0::logf("damage.downaggro act=sidecar ok=%d n=%d save=%.8s%s", ok ? 1 : 0, (int)v.size(), guid,
             ok ? "" : " why=write_failed");
}

// Called when a save is loaded: the previous world's holds are void, and whatever the loaded save carried as held
// is put back once the new world is up.
void downaggro_on_world_load(const char *guid, const wchar_t *dir)
{
    da_release_all_runtime("world_load");
    REC = DaRecover{};
    const std::wstring path = da_sidecar_path(guid, dir);
    if (path.empty() || !x0::is_host())
        return;
    std::string text;
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return;
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    std::vector<da::Saved> v;
    if (!da::decode_saved(text, v))
    {
        x0::logf("damage.downaggro act=recover ok=0 why=bad_sidecar save=%.8s", guid);
        DeleteFileW(path.c_str());
        return;
    }
    REC.active = !v.empty();
    REC.todo = std::move(v);
    REC.path = path;
    REC.loadAt = x0::now();
    REC.nextAt = 0;
    if (!REC.active)
        DeleteFileW(path.c_str());
}

void downaggro_unload()
{
    bool any = false;
    for (const DaSlot &s : DA.s)
        any = any || s.latch.on;
    if (!any)
        return;
    if (!x0::on_game_thread())
    {
        x0::log("damage.downaggro act=unload why=off_game_thread");
        return;
    }
    const double now = x0::now();
    const Ref pw = local_pawn();
    for (int s = 0; s <= kDaHost; ++s)
    {
        if (!DA.s[s].latch.on)
            continue;
        DaEnt cur;
        da_resolve(s, pw, cur);
        da_end(s, cur, "dll_unload", now);
        DA.s[s].latch = da::Latch{};
    }
}

void down_unload()
{
    downaggro_unload();
    downview_unload();
    rv_partner_clear();
    RV.ctx = false;
    RV.ctxView = -1;
    for (auto &s : RV.rxL)
        s.clear();
    for (auto &s : RV.rxRV)
        s.clear();
    bool gt = x0::on_game_thread();
    if (NW.on && gt)
        x0::logf("damage.noweap ok=%d on=0 why=dll_unload", nw_effect(false) ? 1 : 0);
    if (NB.on && gt)
        x0::logf("damage.nobag ok=%d on=0 why=dll_unload", nb_effect(false) ? 1 : 0);
    if ((NW.on || NB.on) && !gt)
        x0::log("damage.down_unload why=off_game_thread");
    NW.on = NB.on = false;
    NW.pawn = NB.pawn = Ref{};
}

void rel_mir_one(double now, const Ref &pw, int64_t hu, bool hasHp, const Vec3 &hp, const std::vector<Ref> &pawns);

// One skip line per (view, npc) this often.
constexpr double kRelSkipLogSec = 30.0;

const char *rm_why(rm::Why w)
{
    return w == rm::Why::damage ? "damage" : w == rm::Why::focus ? "focus" : "none";
}

void rel_mir_tick()
{
    if (F_relmir.i() != 1 || !x0::is_host())
        return;
    double now = x0::now();
    if (now - RM.at < F_relmirs.d())
        return;
    RM.at = now;
    g_prov.prune(now, rm::kProvokeSec);
    g_settle.prune(now, rm::kSettleSec);
    g_provSkipLog.prune(now, kRelSkipLogSec);
    Ref pw = local_pawn();
    if (!pw)
        return;
    int64_t hu = 0;
    if (!rel_host(pw, hu))
        return;
    int nv = multi() ? x0::views() : 1;
    bool anyTarget = false;
    for (int v = 0; v < nv; ++v)
    {
        Ref tg = m01::target(v);
        int64_t tu = 0;
        if (tg.valid() && !m01::target_parked(v) && tgt_uid(tu, v) && tu != hu)
        {
            anyTarget = true;
            break;
        }
    }
    if (!anyTarget)
        return;
    Vec3 hp{};
    bool hasHp = loc_of(pw, hp);
    std::vector<Ref> pawns = x0::all_of(L"Pawn");
    for (int v = 0; v < nv; ++v)
    {
        SvScope sv(v);
        rel_mir_one(now, pw, hu, hasHp, hp, pawns);
    }
}

void rel_mir_one(double now, const Ref &pw, int64_t hu, bool hasHp, const Vec3 &hp, const std::vector<Ref> &pawns)
{
    Ref tg = m01::target(g_sv);
    int64_t tu;
    if (!tg.valid() || !tgt_uid(tu, g_sv) || m01::target_parked(g_sv) || hu == tu)
        return;
    Vec3 tp;
    if (!loc_of(tg, tp))
        return;
    double r2 = F_relmirr.d() * F_relmirr.d();
    Ref pup = m01::puppet(g_sv);
    std::vector<std::pair<uint32_t, Ref>> list;
    int settled = 0;
    for (const Ref &o : pawns)
    {
        if (list.size() >= 60)
            break;
        if (!o.valid() || o.same(pw) || o.same(tg) || (pup.valid() && o.same(pup)) || (multi() && m01::is_m1_body(o)) ||
            !alive_of(o))
            continue;
        if (!contains(x0::full_name(o), "BP_AI_"))
            continue;
        Vec3 q;
        if (!loc_of(o, q))
            continue;
        bool nearT = d2xy(q, tp.x, tp.y) <= r2;
        bool nearH = hasHp && d2xy(q, hp.x, hp.y) <= r2;
        if (!nearT && !nearH)
            continue;
        int64_t u;
        if (!guid_of(o, u) || u == hu || u == tu || downaggro_holds((uint32_t)u))
            continue;
        if (g_settle.recent_any((uint32_t)u, now, rm::kSettleSec))
        {
            ++settled;
            continue;
        }
        list.emplace_back((uint32_t)u, o);
    }
    if (list.empty())
        return;
    int64_t tol = F_relmirtol.i();
    int nToCli = 0, nToHost = 0, seen = 0, fail = 0, skipped = 0;
    int64_t worst = 0;
    DaEnt standIn;
    standIn.ok = true;
    standIn.pawn = tg;
    standIn.pup = pup;
    standIn.uid = tu;
    for (const auto &it : list)
    {
        if (seen >= 64)
            break;
        ++seen;
        const uint32_t x = it.first;
        int32_t vs = 0, vd = 0;
        int ls = -1, ld = -1;
        if (rel_get(x, (uint32_t)hu, vs, ls) || rel_get(x, (uint32_t)tu, vd, ld))
        {
            ++fail;
            continue;
        }
        const int64_t diff = (int64_t)vs - (int64_t)vd;
        const int64_t dd = diff >= 0 ? diff : -diff;
        rm::Why why = rm::Why::none;
        const rm::Copy cp = rm::decide(
            ld, vs, vd, tol,
            [&] {
                const bool hurt = g_prov.recent(g_sv, x, now, rm::kProvokeSec);
                return rm::provocation(hurt, !hurt && da_focused(it.second, standIn), ls);
            },
            why);
        if (cp == rm::Copy::none)
        {
            if (ld == 0 && diff > tol)
            {
                ++skipped;
                if (!g_provSkipLog.recent(g_sv, x, now, kRelSkipLogSec))
                {
                    g_provSkipLog.note(g_sv, x, now);
                    x0::logf("damage.relmir act=skip why=unprovoked view=%d%s host_rel=%d host_level=%d cli_rel=%d "
                             "cli_level=%d",
                             g_sv, npc_tag(it.second, x).c_str(), (int)vs, ls, (int)vd, ld);
                }
            }
            continue;
        }
        const bool toHost = cp == rm::Copy::to_host;
        const uint32_t dst = toHost ? (uint32_t)hu : (uint32_t)tu;
        const int32_t src = toHost ? vd : vs;
        const int32_t was = toHost ? vs : vd;
        if (rel_set(x, dst, src))
        {
            ++fail;
            continue;
        }
        (toHost ? nToHost : nToCli)++;
        worst = std::max(worst, dd);
        if (RM.copyLog < 60 || RM.copyLog % 20 == 0)
        {
            int32_t now2 = 0;
            int nl = -1;
            rel_get(x, dst, now2, nl);
            x0::logf("damage.relmir act=copy dir=%s view=%d%s why=%s before=%d after=%d copied=%d host_level=%d "
                     "cli_level=%d",
                     toHost ? "cli_to_host" : "host_to_cli", g_sv, npc_tag(it.second, x).c_str(), rm_why(why), (int)was,
                     (int)now2, (int)src, ls, ld);
        }
        RM.copyLog++;
    }
    RM.n++;
    int n = nToCli + nToHost;
    if (n > 0)
    {
        RM.set += n;
        if (RM.set <= 20 || RM.n % 30 == 0)
            x0::logf("damage.relmir view=%d host_uid=%lld target_uid=%lld npcs=%d seen=%d host_to_cli=%d "
                     "cli_to_host=%d fail=%d skipped=%d settled=%d max_diff=%lld total=%d",
                     g_sv, (long long)hu, (long long)tu, n, seen, nToCli, nToHost, fail, skipped, settled,
                     (long long)worst, RM.set);
    }
}

void foco_scan(double now)
{
    if (!x0::is_host() || now - CH.focoAt < 1)
        return;
    CH.focoAt = now;
    Ref tg = m01::target();
    if (!tg.valid())
        return;
    Vec3 tp;
    if (!loc_of(tg, tp))
        return;
    Ref m = mediator();
    if (!m)
        return;
    int n = 0, calls = 0;
    for (const Ref &o : x0::all_of(L"Pawn"))
    {
        if (calls >= 40)
            break;
        if (!o.valid() || o.same(tg))
            continue;
        if (!contains(x0::full_name(o), "BP_AI_") || !alive_of(o))
            continue;
        Vec3 q;
        if (!loc_of(o, q) || d2xy(q, tp.x, tp.y) > 6000.0 * 6000.0)
            continue;
        ++calls;
        Call c(m, L"GetFocusedEnemy");
        c.o(L"Obj", o);
        if (c.run() && c.ro().same(tg))
            ++n;
    }
    CH.foco += n;
    CH.focoRuns++;
    CH.focoMax = std::max(CH.focoMax, n);
}

void host_events()
{
    m01::Dmg &D = m01::dmg();
    if (!CH.hasLast)
    {
        CH.hasLast = true;
        CH.lastSeq = D.seq;
        CH.lastDrop = D.dropped;
        return;
    }
    if (D.seq > CH.lastSeq)
        CH.events += (int)(D.seq - CH.lastSeq);
    if (D.dropped > CH.lastDrop)
        CH.ignoredN += (int)(D.dropped - CH.lastDrop);
    CH.lastSeq = D.seq;
    CH.lastDrop = D.dropped;
}

bool any_peer_up()
{
    if (!x0::is_host())
        return x0::peer().state == x0::Peer::up;
    bool up = false;
    x0::each_view([&](int, const x0::Snap &, const x0::Peer &p) { up = up || p.state == x0::Peer::up; });
    return up;
}

void chain_tick()
{
    if (F_dmgchain.i() != 1)
        return;
    double now = x0::now();
    if (x0::is_host())
    {
        host_events();
        if (any_peer_up() && (F_dmgfoco.i() == 1 || nola::diag::enabled()))
            foco_scan(now);
    }
    if (now - CH.logAt < 10)
        return;
    CH.logAt = now;
    if (any_peer_up())
    {
        const char *rota = route_nd() ? "natdmg" : "D";
        if (x0::is_host())
            x0::logf("damage.chain_stat10 role=host route=%s target=%s focus=%d focus_max=%d focus_runs=%d events=%d "
                     "ignored=%d sent=%d seq_max=%lld route_nd=%d nd_sent=%d nd_dmg=%.1f",
                     rota, m01::target().valid() ? (m01::target_parked() ? "parked" : "yes") : "no", CH.foco,
                     CH.focoMax, CH.focoRuns, CH.events, CH.ignoredN, CH.sent, (long long)CH.sentMax, CH.rotaNd,
                     CH.ndSent, CH.ndSum);
        else
            x0::logf("damage.chain_stat10 role=client route=%s dmgin=%s rx=%d new=%d lost=%d off=%d route_nd=%d "
                     "nd_applied=%d hp_lost=%.1f",
                     rota, x0::flag("dmgin").str().c_str(), CH.rx, CH.novos, CH.perdidos, CH.off, CH.nd, CH.ndAp,
                     CH.hpLost);
    }
    CH.rx = CH.novos = CH.perdidos = CH.off = CH.nd = CH.ndAp = 0;
    CH.hpLost = 0;
    CH.events = CH.ignoredN = CH.sent = CH.rotaNd = CH.ndSent = 0;
    CH.ndSum = 0;
    CH.foco = CH.focoMax = CH.focoRuns = 0;
}

bool ff_on()
{
    return F_friendlyfire.i() == 1 && peer_in() && !host_cine_now();
}

std::string ff_num(double v)
{
    char b[32];
    snprintf(b, sizeof b, "%.6g", v);
    return b;
}

void ff_bodies_tick(bool on)
{
    if (!g_links.ff_bodies)
        return;
    std::vector<FfBody> b;
    std::string txt;
    if (on || F_ffswallow.i() == 1)
        x0::each_view([&](int v, const x0::Snap &, const x0::Peer &p) {
            if (p.state != x0::Peer::up || p.left)
                return;
            int pid = x0::view_pid(v);
            if (pid < 0)
                return;
            Ref t = m01::target(v), u = m01::puppet(v);
            if (t)
                b.push_back({v, pid, t, false});
            if (u)
                b.push_back({v, pid, u, true});
            if (t || u)
                txt += fmt("%sv%d:p%d:%s%s", txt.empty() ? "" : ",", v, pid, t ? "T" : "", u ? "P" : "");
        });
    g_links.ff_bodies(on, b);
    if (txt == FF.bodies)
        return;
    FF.bodies = txt;
    x0::logf("damage.ff_bodies bodies=%s", txt.empty() ? "none" : txt.c_str());
}

void ff_send(double now, bool on)
{
    std::vector<FfHit> hs;
    if (g_links.ff_take)
        hs = g_links.ff_take();
    bool tgtHit[x0::kMaxClients] = {};
    for (const FfHit &h : hs)
        if (!h.puppet && h.view >= 0 && h.view < x0::kMaxClients)
            tgtHit[h.view] = true;
    for (const FfHit &h : hs)
    {
        if (!on || h.pid < 0 || !view_fresh(h.view, now))
        {
            FF.sentDrop++;
            continue;
        }
        if (h.puppet && h.view >= 0 && h.view < x0::kMaxClients && tgtHit[h.view])
        {
            FF.dupPup++;
            continue;
        }
        if (++FF.seq > 999999)
            FF.seq = 1;
        std::string s = fmt("%lld,%d", (long long)FF.seq, h.pid);
        for (double x : h.f)
            s += "," + ff_num(x);
        s += fmt(",%d,%d,%d,%d,%lld", h.ty, h.src, h.b7a, h.b7b, (long long)h.bn);
        for (double x : h.v)
            s += "," + ff_num(x);
        s += "," + h.bone;
        m01::ff_flinch(h.view, h.f[0], h.bone);
        FF.q.push_back({now, s});
        FF.sent++;
        FF.sentT++;
        const int ffLogN = ++FF.logN;
        if (ffLogN <= 30 || ffLogN % 50 == 0)
            x0::logf("damage.ff_send seq=%lld pid=%d body=%s dmg=%.2f armor=%.2f ap=%.2f bleed=%.2f/%.2f bone=%s "
                     "type=%d src=%d",
                     (long long)FF.seq, h.pid, h.puppet ? "puppet" : "target", h.f[0], h.f[1], h.f[2], h.f[3], h.f[4],
                     h.bone.c_str(), h.ty, h.src);
    }
    while (!FF.q.empty() && (now - FF.q.front().t > 1.0 || FF.q.size() > 12))
        FF.q.erase(FF.q.begin());
}

std::string ff_out()
{
    const size_t before = FF.q.size();
    ff_send(x0::now(), ff_on());
    if (FF.q.size() > before && nola::diag::enabled())
        nola::diag::note("SYNC|md|drain", "FF", x0::now(), [&] {
            return fmt("damage.drain tag=FF added=%zu qlen=%zu%s", FF.q.size() - before, FF.q.size(),
                       nola::time::st(x0::wall_ms()).c_str());
        });
    if (FF.q.empty())
        return {};
    std::string o = "#FF:";
    for (size_t i = 0; i < FF.q.size(); ++i)
    {
        if (i)
            o += ";";
        o += FF.q[i].s;
    }
    return o;
}

template <class Hit> bool parse_hit_fields(const std::vector<std::string> &p, int64_t &seq, double &idField, Hit &h)
{
    if (p.size() < 19)
        return false;
    double n[18];
    for (int k = 0; k < 18; ++k)
    {
        char *q = nullptr;
        n[k] = std::strtod(p[k].c_str(), &q);
        if (q == p[k].c_str() || *q || !std::isfinite(n[k]))
            return false;
    }
    seq = (int64_t)n[0];
    idField = n[1];
    for (int k = 0; k < 5; ++k)
        h.f[k] = n[2 + k];
    h.ty = (int)n[7];
    h.src = (int)n[8];
    h.b7a = (int)n[9];
    h.b7b = (int)n[10];
    h.bn = (int64_t)n[11];
    for (int k = 0; k < 6; ++k)
        h.v[k] = n[12 + k];
    h.bone = p[18];
    for (char c : h.bone)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    return seq > 0 && h.f[0] >= 0 && h.ty >= 0 && h.ty < 256 && h.src >= 0 && h.src < 256;
}

bool ff_parse(const std::string &e, int64_t &seq, int &tpid, FfHit &h)
{
    auto p = pieces(e, ',');
    if (p.size() != 19)
        return false;
    double idField = 0;
    if (!parse_hit_fields(p, seq, idField, h))
        return false;
    tpid = (int)idField;
    return true;
}

const char *ff_block(const Ref &pw, double now)
{
    if (F_friendlyfire.i() != 1)
        return "ff_off";
    if (!peer_in())
        return "no_session";
    if (host_cine_now())
        return "cinematic";
    if (F_lifeguard.i() != 1)
        return "lifeguard_off";
    if (!pw)
        return "no_pawn";
    double hp = hp_of(pw, std::nan(""));
    if (!alive_of(pw) || std::isnan(hp) || hp <= 0)
        return "dead";
    if (LF.down || now < DI.downUntil)
        return "downed";
    if (LF.dying || GO.dying || RV.pd)
        return "dying";
    if (LF.god.empty() || !pw.same(LF.godPawn))
        return "no_unkillable";
    if (now < DI.protectUntil)
        return "protected";
    if (F_ffscale.d() <= 0)
        return "ffscale_zero";
    return nullptr;
}

void ff_hit(const Ref &pw, int v, const FfHit &h0)
{
    FfHit h = h0;
    h.f[0] *= F_ffscale.d();
    const int srcPid = x0::view_pid(v);
    double hp0 = hp_of(pw, std::nan(""));
    int r = g_links.ff_apply ? g_links.ff_apply(pw, h) : 0;
    if (r <= 0)
    {
        const char *why = r < 0 ? "exception" : "no_native_hook";
        FF.drop++;
        FF.dropT++;
        FF.why[why]++;
        const int ffInLogN = ++FF.inLogN;
        if (ffInLogN <= 30 || ffInLogN % 50 == 0)
            x0::logf("damage.ff_recv ok=0 why=%s pid=%d dmg=%.2f bone=%s", why, srcPid, h.f[0], h.bone.c_str());
        return;
    }
    double hp1 = hp_of(pw, std::nan(""));
    FF.ok++;
    FF.okT++;
    FF.sum += h.f[0];
    if (!std::isnan(hp0) && !std::isnan(hp1) && hp0 > hp1)
        FF.hpLost += hp0 - hp1;
    bool lethal = !std::isnan(hp1) && hp1 <= F_downhp.d();
    const int ffInLogN = ++FF.inLogN;
    if (ffInLogN <= 30 || ffInLogN % 50 == 0 || lethal)
        x0::logf("damage.ff_recv ok=1 pid=%d dmg=%.2f armor=%.2f ap=%.2f bone=%s type=%d src=%d hp_before=%s "
                 "hp_after=%s lethal=%d",
                 srcPid, h.f[0], h.f[1], h.f[2], h.bone.c_str(), h.ty, h.src,
                 std::isnan(hp0) ? "nil" : lnum(hp0).c_str(), std::isnan(hp1) ? "nil" : lnum(hp1).c_str(),
                 lethal ? 1 : 0);
}

void ff_in(double now)
{
    Ref pw;
    bool pwDone = false;
    int me = x0::my_pid();
    x0::each_view([&](int v, const x0::Snap &, const x0::Peer &) {
        if (v < 0 || v >= x0::kMaxClients)
            return;
        vl_session(v);
        VLife &L = VL[v];
        if (now - L.ffPruneAt >= 1)
        {
            L.ffPruneAt = now;
            for (auto it = L.ffSeen.begin(); it != L.ffSeen.end();)
            {
                if (now - it->second > 30)
                    it = L.ffSeen.erase(it);
                else
                    ++it;
            }
        }
        std::string s;
        if (!x0::rpart("FF", s, v) || s.empty())
            return;
        for (auto &e : pieces(s, ';'))
        {
            int64_t seq = 0;
            int tp = -1;
            FfHit h;
            if (!ff_parse(e, seq, tp, h))
            {
                FF.bad++;
                continue;
            }
            if (tp != me)
                continue;
            auto it = L.ffSeen.find(seq);
            if (it != L.ffSeen.end())
            {
                it->second = now;
                continue;
            }
            L.ffSeen[seq] = now;
            FF.rx++;
            if (!pwDone)
            {
                pw = local_pawn();
                pwDone = true;
            }
            const char *why = ff_block(pw, now);
            if (why)
            {
                FF.drop++;
                FF.dropT++;
                FF.why[why]++;
                const int ffDropLogN = ++FF.inLogN;
                if (ffDropLogN <= 30 || ffDropLogN % 50 == 0)
                    x0::logf("damage.ff_recv ok=0 why=%s seq=%lld pid=%d dmg=%.2f bone=%s", why, (long long)seq,
                             x0::view_pid(v), h.f[0], h.bone.c_str());
                continue;
            }
            ff_hit(pw, v, h);
        }
    });
}

void ff_log(double now)
{
    if (now - FF.logAt < 10)
        return;
    FF.logAt = now;
    bool any = false;
    std::string nat = g_links.ff_stat ? g_links.ff_stat(any) : std::string();
    if (FF.sent || FF.sentDrop || FF.dupPup || FF.rx || FF.bad || any)
    {
        std::string w;
        for (auto &kv : FF.why)
            w += fmt(" drop_%s=%d", kv.first.c_str(), kv.second);
        x0::logf("damage.ff_stat10 ff=%lld scale=%s sent=%d send_drop=%d dup_pup=%d rx=%d ok=%d dmg=%.1f hp_lost=%.1f "
                 "drop=%d%s bad=%d%s",
                 (long long)F_friendlyfire.i(), lnum(F_ffscale.d()).c_str(), FF.sent, FF.sentDrop, FF.dupPup, FF.rx,
                 FF.ok, FF.sum, FF.hpLost, FF.drop, w.c_str(), FF.bad,
                 nat.empty() ? "" : (" native=" + lf_quote(nat)).c_str());
    }
    FF.sent = FF.sentDrop = FF.dupPup = FF.rx = FF.ok = FF.drop = FF.bad = 0;
    FF.sum = FF.hpLost = 0;
    FF.why.clear();
}

// Plays the flinch for NPC hits the #ND emitter latched this tick. The latch holds the biggest new hit per view; the
// attacker is resolved here, on the game thread, because the emitter must not touch UE objects.
void nd_flinch_tick()
{
    static int s_n = 0;
    for (int v = 0; v < NdFlinchLatch::kViews; ++v)
    {
        NdFlinchHit h;
        if (!g_ndFlinch.take(v, h))
            continue;
        if (!x0::is_host() || F_pahitnd.i() != 1)
            continue;
        const char *why = nullptr;
        Ref atk;
        Vec3 from;
        if (h.atk == 0)
            why = "no_atk";
        else if (!g_links.md_find)
            why = "no_link";
        else
        {
            atk = g_links.md_find((int64_t)h.atk);
            if (!atk.valid())
                why = "atk_gone";
            else if (!loc_of(atk, from))
                why = "no_loc";
        }
        if (!why)
            m01::flinch_from(v, from, h.dmg, h.bone);
        const int n = ++s_n;
        if (n <= 30 || n % 50 == 0)
            x0::logf("damage.nd_flinch view=%d atk=0x%x dmg=%.1f bone=%s ok=%d why=%s n=%d", v, (unsigned)h.atk, h.dmg,
                     lf_quote(h.bone).c_str(), why ? 0 : 1, why ? why : "-", n);
    }
}

void ff_tick()
{
    double now = x0::now();
    bool on = ff_on();
    ff_bodies_tick(on);
    nd_flinch_tick();
    ff_send(now, on);
    ff_in(now);
    ff_log(now);
}

bool md_on()
{
    return F_meleesync.i() == 1 && peer_in();
}
bool md_bullet_src(int s);

void md_send(double now, bool on)
{
    if (!x0::is_host() && on)
        shots_out_tick();
    std::vector<MdHit> hs;
    if (g_links.md_take)
        hs = g_links.md_take();
    if (hs.empty())
    {
        while (!MD.q.empty() && (now - MD.q.front().t > 1.0 || MD.q.size() > 64))
            MD.q.erase(MD.q.begin());
        return;
    }
    struct TaggedHit
    {
        MdHit h;
        std::string calKey;
        int merged = 1;
    };
    std::vector<TaggedHit> batch;
    batch.reserve(hs.size());
    std::unordered_map<int64_t, int> seqCount;
    uint64_t curEp = shotctx_epoch();
    if (g_mdLearnEp != curEp)
    {
        g_mdLearn.clear();
        g_mdLearnEp = curEp;
    }
    for (MdHit h : hs)
    {
        if (!on || x0::is_host())
        {
            MD.sentDrop++;
            continue;
        }
        h.shotSeq = -1;
        std::string calKey;
        if (md_bullet_src(h.src))
        {
            int cand = 0, consumed = 0, droppedCtx = 0;
            int64_t qshot = -1;
            double qage = 0;
            ShotCtx *chosen = nullptr;
            int curSes = g_peerSes;
            if (g_lastCtxSes != curSes || g_lastCtxEp != curEp)
            {
                x0::logf("damage.shotctx act=guard_epoch_reset old_sid=%d new_sid=%d old_ep=%llu new_ep=%llu",
                         g_lastCtxSes, curSes, (unsigned long long)g_lastCtxEp, (unsigned long long)curEp);
                g_lastCtxSeq = 0;
                g_lastCtxAt = -1e9;
                g_lastCtxSes = curSes;
                g_lastCtxEp = curEp;
                g_lastCtxCalKey.clear();
            }
            for (auto it = g_shotCtx.begin(); it != g_shotCtx.end();)
            {
                if (it->session != curSes || it->epoch != curEp || now - it->t > 1.5)
                {
                    ++droppedCtx;
                    it = g_shotCtx.erase(it);
                    continue;
                }
                if (it->consumed)
                {
                    ++consumed;
                    ++it;
                    continue;
                }
                ++cand;
                if (!chosen)
                {
                    chosen = &*it;
                    qshot = it->seq;
                    qage = now - it->t;
                }
                ++it;
            }
            if (droppedCtx)
                x0::logf("damage.shotctx act=context_expired dropped=%d", droppedCtx);
            bool sameShot = false;
            if (chosen)
            {
                chosen->consumed = true;
                g_lastCtxSeq = chosen->seq;
                g_lastCtxAt = now;
                g_lastCtxSes = curSes;
                g_lastCtxEp = curEp;
                g_lastCtxCalKey = chosen->calKey;
                h.shotSeq = qshot;
                calKey = chosen->calKey;
            }
            else if (g_lastCtxSeq > 0 && g_lastCtxAt >= 0 && now - g_lastCtxAt < kCtxGuardSec)
            {
                sameShot = true;
                h.shotSeq = g_lastCtxSeq;
                calKey = g_lastCtxCalKey;
            }
            static int mdsLog = 0;
            const int mdsCur = mdsLog++;
            if (mdsCur < 64 || (mdsCur + 1) % 50 == 0)
                x0::logf("damage.mdseq md=%lld shot=%lld candidates=%d consumed=%d age_ms=%.0f exact=%d ambiguous=%d "
                         "fifo=%d same_shot=%d context_consumed=%d",
                         (long long)(MD.seq + 1), (long long)h.shotSeq, cand, consumed, qage * 1000.0,
                         cand == 1 && h.shotSeq > 0 ? 1 : 0, cand > 1 ? 1 : 0, cand > 1 && chosen ? 1 : 0,
                         sameShot ? 1 : 0, chosen ? 1 : 0);
            if (h.shotSeq > 0)
                seqCount[h.shotSeq]++;
        }
        bool merged = false;
        if (md_bullet_src(h.src))
        {
            for (auto &dst : batch)
            {
                if (dst.h.uid == h.uid && dst.h.shotSeq == h.shotSeq && dst.h.bone == h.bone && dst.h.ty == h.ty &&
                    dst.h.src == h.src)
                {
                    dst.h.f[0] = std::min(10000.0, dst.h.f[0] + h.f[0]);
                    dst.h.f[1] = std::min(10000.0, dst.h.f[1] + h.f[1]);
                    dst.h.f[2] = std::max(dst.h.f[2], h.f[2]);
                    dst.h.f[3] = std::min(1000.0, dst.h.f[3] + h.f[3]);
                    double p0 = std::clamp(dst.h.f[4], 0.0, 1.0);
                    double p1 = std::clamp(h.f[4], 0.0, 1.0);
                    dst.h.f[4] = 1.0 - (1.0 - p0) * (1.0 - p1);
                    dst.merged++;
                    MD.coalesced++;
                    merged = true;
                    break;
                }
            }
        }
        if (!merged)
            batch.push_back({std::move(h), std::move(calKey), 1});
    }
    for (const auto &th : batch)
    {
        const MdHit &h = th.h;
        if (md_bullet_src(h.src) && th.merged == 1 && !th.calKey.empty() && th.calKey != "?" && h.f[0] > 0.0 &&
            h.bone != "jnt_head" && (h.shotSeq <= 0 || seqCount[h.shotSeq] == 1))
        {
            auto it = g_mdLearn.find(th.calKey);
            if (it == g_mdLearn.end() && g_mdLearn.size() >= 64)
                g_mdLearn.erase(g_mdLearn.begin());
            LearnWpn &lw = g_mdLearn[th.calKey];
            const bool firstLearn = lw.hits == 0;
            const double newDmg = firstLearn ? h.f[0] : std::max(lw.dmg, h.f[0]);
            const double newAp = std::clamp(h.f[2], 0.0, 1000.0);
            const bool changed = firstLearn || std::fabs(lw.dmg - newDmg) > 0.01 || std::fabs(lw.ap - newAp) > 0.01;
            lw.dmg = newDmg;
            lw.ap = firstLearn ? newAp : std::max(lw.ap, newAp);
            lw.bleed = std::clamp(h.f[3], 0.0, 1000.0);
            lw.chance = std::clamp(h.f[4], 0.0, 1.0);
            lw.hits++;
            if (changed)
            {
                x0::logf("damage.md_learn key=%s dmg=%.2f ap=%.2f bleed=%.2f/%.2f bone=%s", th.calKey.c_str(), lw.dmg,
                         lw.ap, lw.bleed, lw.chance, h.bone.c_str());
                if (nola::diag::enabled())
                    nola::diag::note("SYNC|md|learn", th.calKey, now, [&] {
                        return fmt("damage.md_learn key=%s dmg=%.2f ap=%.2f bleed=%.2f/%.2f bone=%s", th.calKey.c_str(),
                                   lw.dmg, lw.ap, lw.bleed, lw.chance, h.bone.c_str());
                    });
            }
        }
        if (++MD.seq > 999999)
            MD.seq = 1;
        std::string s = fmt("%lld,%lld", (long long)MD.seq, (long long)h.uid);
        for (double x : h.f)
            s += "," + ff_num(x);
        s += fmt(",%d,%d,%d,%d,%lld", h.ty, h.src, h.b7a, h.b7b, (long long)h.bn);
        for (double x : h.v)
            s += "," + ff_num(x);
        s += "," + h.bone;
        if (h.shotSeq > 0)
            s += fmt(",%lld", (long long)h.shotSeq);
        MD.q.push_back({now, s});
        MD.sent++;
        x0::io_urgent("md_out");
        const int mdLogN = ++MD.logN;
        if (mdLogN <= 30 || mdLogN % 50 == 0)
            x0::logf(
                "damage.md_send seq=%lld uid=%lld dmg=%.2f armor=%.2f ap=%.2f bleed=%.2f/%.2f bone=%s type=%d src=%d%s",
                (long long)MD.seq, (long long)h.uid, h.f[0], h.f[1], h.f[2], h.f[3], h.f[4], h.bone.c_str(), h.ty,
                h.src, th.merged > 1 ? fmt(" pellets=%d", th.merged).c_str() : "");
    }
    while (!MD.q.empty() && (now - MD.q.front().t > 1.0 || MD.q.size() > 64))
        MD.q.erase(MD.q.begin());
}

std::string md_out()
{
    const size_t before = MD.q.size();
    md_send(x0::now(), md_on());
    if (MD.q.size() > before && nola::diag::enabled())
        nola::diag::note("SYNC|md|drain", "MD", x0::now(), [&] {
            return fmt("damage.drain tag=MD added=%zu qlen=%zu%s", MD.q.size() - before, MD.q.size(),
                       nola::time::st(x0::wall_ms()).c_str());
        });
    if (MD.q.empty())
        return {};
    std::string o = "#MD:";
    for (size_t i = 0; i < MD.q.size(); ++i)
    {
        if (i)
            o += ";";
        o += MD.q[i].s;
    }
    return o;
}

bool md_parse(const std::string &e, int64_t &seq, MdHit &h)
{
    auto p = pieces(e, ',');
    if (p.size() != 19 && p.size() != 20)
        return false;
    double idField = 0;
    if (!parse_hit_fields(p, seq, idField, h))
        return false;
    h.uid = (int64_t)idField;
    h.shotSeq = -1;
    if (p.size() == 20)
    {
        char *qe = nullptr;
        long long sq = std::strtoll(p[19].c_str(), &qe, 10);
        if (!qe || qe == p[19].c_str() || *qe || sq <= 0)
            return false;
        h.shotSeq = (int64_t)sq;
    }
    return h.uid != 0;
}

bool md_bullet_src(int s)
{
    return s == 2 || s == 23 || s == 24;
}

void md_refuse(const char *why, int v, const MdHit &h)
{
    MD.drop++;
    MD.why[why]++;
    const int mdInLogN = ++MD.inLogN;
    if (mdInLogN <= 30 || mdInLogN % 50 == 0)
        x0::logf("damage.md_recv ok=0 why=%s pid=%d uid=%lld dmg=%.2f src=%d", why, x0::view_pid(v), (long long)h.uid,
                 h.f[0], h.src);
}

// True when a hit on `npc` is refused because the running dialogue holds it: the NPC the host interacted with since
// the scene began, or an NPC standing next to the host.
bool scene_cast_refuses(const Ref &npc, const Ref &hostPawn)
{
    if (scene_mode_now() != scene::Mode::narrow)
        return false;
    bool partner = false;
    for (const Ref &c : MS.cast)
        partner = partner || c.same(npc);
    double dist = -1.0;
    Vec3 a, b;
    if (hostPawn.valid() && loc_of(hostPawn, a) && loc_of(npc, b))
        dist = std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
    return scene::refuses(scene::Mode::narrow, partner, dist);
}

// Once per host tick: learn the dialogue's cast and log the scene's edges. A start edge reports the partner known so
// far, an end edge reports that stretch's refused and applied hit counts.
void scene_tick()
{
    const scene::Mode m = scene_mode_now();
    if (m == scene::Mode::narrow && g_links.scene_partner)
    {
        Ref p = g_links.scene_partner();
        bool known = !p.valid();
        for (const Ref &c : MS.cast)
            known = known || c.same(p);
        if (!known && MS.cast.size() < 8)
        {
            MS.cast.push_back(p);
            MS.names.push_back(x0::obj_name(p));
        }
    }
    const scene::Tracker::Step st = MS.tr.step(m);
    std::string who;
    for (const std::string &n : MS.names)
        who += (who.empty() ? "" : ",") + n;
    if (who.empty())
        who = "-";
    if (st.ended != scene::Mode::off)
        x0::logf("damage.md_scene act=%s edge=end partner=%s dropped=%d applied=%d", scene::name(st.ended),
                 lf_quote(who).c_str(), st.endedDropped, st.endedApplied);
    if (st.started != scene::Mode::off)
        x0::logf("damage.md_scene act=%s edge=start partner=%s dropped=0 applied=0", scene::name(st.started),
                 lf_quote(who).c_str());
    if (m == scene::Mode::off)
    {
        MS.cast.clear();
        MS.names.clear();
    }
}

bool md_hit(const Ref &pawn, int v, const MdHit &h, double now, bool *pendMiss = nullptr)
{
    if (pendMiss)
        *pendMiss = false;
    const bool bullet = md_bullet_src(h.src);
    if (h.ty == 10 || h.src == 19)
    {
        md_refuse("bleeding", v, h);
        return false;
    }
    if (!std::isfinite(h.f[0]) || h.f[0] < 0 || h.f[0] > 10000.0)
    {
        md_refuse("cap_dmg", v, h);
        return false;
    }
    if (!std::isfinite(h.f[2]) || h.f[2] < 0 || h.f[2] > 1000.0)
    {
        md_refuse("cap_ap", v, h);
        return false;
    }
    if (!std::isfinite(h.f[1]) || h.f[1] < 0 || h.f[1] > 10000.0)
    {
        md_refuse("cap_armor", v, h);
        return false;
    }
    if (!std::isfinite(h.f[3]) || h.f[3] < 0 || h.f[3] > 1000.0)
    {
        md_refuse("cap_bleed", v, h);
        return false;
    }
    if (!std::isfinite(h.f[4]) || h.f[4] < 0 || h.f[4] > 1.0)
    {
        md_refuse("cap_bleed_chance", v, h);
        return false;
    }
    Ref npc = g_links.md_find ? g_links.md_find(h.uid) : Ref{};
    if (!npc)
    {
        md_refuse("npc_not_found", v, h);
        return false;
    }
    Ref body = m01::puppet(v), body2 = m01::target(v);
    std::string full = x0::full_name(npc);
    if (npc.same(pawn) || (body.valid() && npc.same(body)) || (body2.valid() && npc.same(body2)) ||
        m01::is_m1_body(npc) || (!contains(full, "BP_AI_") && !contains(full, "RatSwarm")))
    {
        md_refuse("not_host_npc", v, h);
        return false;
    }
    if (!alive_of(npc))
    {
        md_refuse("npc_dead", v, h);
        return false;
    }
    if (g_links.shot_deny ? g_links.shot_deny(npc) : s2m_lock::shot_deny(npc))
    {
        md_refuse("npc_protected", v, h);
        return false;
    }
    if (scene_cast_refuses(npc, pawn))
    {
        MS.tr.dropped++;
        md_refuse("scene_cast", v, h);
        return false;
    }
    std::string sid = after_last(full, ".");
    double h0 = hp_of(npc, -1);
    // A shotgun delivers every pellet in the same tick. Once one pellet drops the target's HP to zero,
    // IsAlive can still report true for a frame, so the remaining pellets would re-enter the damage hook
    // and replay pain/death barks and kill credit on a body that is already down. Wounded targets keep
    // accepting hits: their state flag, not the HP value, is what marks them as still alive.
    if (!std::isnan(h0) && h0 >= 0.0 && h0 <= 0.001 && !is_wounded(npc))
    {
        md_refuse("already_dead", v, h);
        return false;
    }
    int mdSes = (v > 0 && v < x0::kMaxClients) ? VL[v].ses : g_peerSes;
    uint64_t mdEp = world_epoch();
    bool hasMatchedRs = false;
    RecentShot snapRs{};
    if (bullet)
    {
        if (mdEp == kEpochUnknown)
        {
            md_refuse("epoch_unknown", v, h);
            return false;
        }
        if (F_mdprimary.i() == 1)
        {
            const double win = md_win();
            bool sawExhausted = false;
            if (v >= 0 && v < x0::kMaxClients)
            {
                auto &rvec = VL[v].recentShots;
                if (h.shotSeq > 0)
                {
                    for (auto it = rvec.rbegin(); it != rvec.rend(); ++it)
                    {
                        if (it->seq == h.shotSeq && it->epoch == mdEp && now - it->at <= win)
                        {
                            if (it->hitsUsed >= 16)
                                sawExhausted = true;
                            else
                            {
                                snapRs = *it;
                                hasMatchedRs = true;
                            }
                            break;
                        }
                    }
                }
                else
                {
                    const double pairWin = md_pair_window_s(h.shotSeq, win);
                    for (auto it = rvec.rbegin(); it != rvec.rend(); ++it)
                    {
                        if (it->epoch != mdEp || now - it->at > pairWin)
                            continue;
                        if (it->hitsUsed < 16)
                        {
                            snapRs = *it;
                            hasMatchedRs = true;
                            break;
                        }
                        sawExhausted = true;
                    }
                }
            }
            if (!hasMatchedRs)
            {
                if (sawExhausted)
                {
                    md_refuse("env_budget", v, h);
                    return false;
                }
                if (pendMiss)
                    *pendMiss = true;
                return false;
            }
            Vec3 q;
            if (!loc_of(npc, q))
            {
                md_refuse("env_noloc", v, h);
                return false;
            }
            const double t =
                (q.x - snapRs.o.x) * snapRs.d.x + (q.y - snapRs.o.y) * snapRs.d.y + (q.z - snapRs.o.z) * snapRs.d.z;
            const double maxR = md_maxr();
            if (t < -150.0 || t > maxR)
            {
                if (nola::diag::enabled())
                    nola::diag::note("SYNC|md|env", "refuse_range", now, [&] {
                        return fmt("damage.md_env ok=0 why=env_range uid=%lld seq=%lld t_cm=%.0f max_cm=%.0f",
                                   (long long)h.uid, (long long)snapRs.seq, t, maxR);
                    });
                md_refuse("env_range", v, h);
                return false;
            }
            const double tPos = std::max(0.0, t);
            const double rx = snapRs.o.x + snapRs.d.x * t;
            const double ry = snapRs.o.y + snapRs.d.y * t;
            const double rz = snapRs.o.z + snapRs.d.z * t;
            const double dh = std::hypot(q.x - rx, q.y - ry);
            const bool isMut = mutant_archetype(full);
            const double coneFloor = isMut ? 800.0 : 600.0;
            const double cone = std::max(coneFloor, tPos * 0.18);
            if (dh > cone)
            {
                if (nola::diag::enabled())
                    nola::diag::note("SYNC|md|env", "refuse_cone", now, [&] {
                        return fmt(
                            "damage.md_env ok=0 why=env_cone uid=%lld seq=%lld t_cm=%.0f dh_cm=%.0f cone_cm=%.0f",
                            (long long)h.uid, (long long)snapRs.seq, t, dh, cone);
                    });
                md_refuse("env_cone", v, h);
                return false;
            }
            const double dz = q.z - rz;
            if (dz > 0.0)
            {
                if (dz > cone)
                {
                    if (nola::diag::enabled())
                        nola::diag::note("SYNC|md|env", "refuse_up", now, [&] {
                            return fmt("damage.md_env ok=0 why=env_cone_up uid=%lld seq=%lld t_cm=%.0f dz_cm=%.0f "
                                       "cone_cm=%.0f",
                                       (long long)h.uid, (long long)snapRs.seq, t, dz, cone);
                        });
                    md_refuse("env_cone", v, h);
                    return false;
                }
            }
            else
            {
                const double tf = tPos / 30000.0;
                const double dropAllow = std::max(coneFloor, 0.5 * 980.0 * tf * tf + tPos * 0.18);
                if (-dz > dropAllow)
                {
                    if (nola::diag::enabled())
                        nola::diag::note("SYNC|md|env", "refuse_drop", now, [&] {
                            return fmt(
                                "damage.md_env ok=0 why=env_drop uid=%lld seq=%lld t_cm=%.0f dz_cm=%.0f allow_cm=%.0f",
                                (long long)h.uid, (long long)snapRs.seq, t, dz, dropAllow);
                        });
                    md_refuse("env_drop", v, h);
                    return false;
                }
            }
            if (nola::diag::enabled())
                nola::diag::note("SYNC|md|env", "accept", now, [&] {
                    return fmt(
                        "damage.md_env ok=1 uid=%lld seq=%lld t_cm=%.0f dh_cm=%.0f dz_cm=%.0f bone=%s dmg=%.1f used=%d",
                        (long long)h.uid, (long long)snapRs.seq, t, dh, dz, h.bone.c_str(), h.f[0],
                        snapRs.hitsUsed + 1);
                });
        }
        else
        {
            bool pending = shot_pend_has(h.uid, v, mdSes, mdEp, npc, h.shotSeq);
            if (!pending && (is_wounded(npc) || (h0 > 0 && h0 <= 15.0)) && v >= 0 && v < x0::kMaxClients &&
                now - VL[v].lastShotAt <= 1.5)
            {
                Vec3 q;
                if (loc_of(npc, q))
                {
                    const Vec3 &o = VL[v].lastShotO;
                    const Vec3 &d = VL[v].lastShotD;
                    const double t = (q.x - o.x) * d.x + (q.y - o.y) * d.y + (q.z - o.z) * d.z;
                    if (t > -100.0 && t <= 30000.0)
                    {
                        const double ex = o.x + d.x * t - q.x, ey = o.y + d.y * t - q.y, ez = o.z + d.z * t - q.z;
                        const double dist = std::sqrt(ex * ex + ey * ey + ez * ez);
                        if (dist <= 250.0)
                        {
                            pending = true;
                            if (nola::diag::enabled())
                                nola::diag::note("SYNC|md|downed", "accept", now, [&] {
                                    return fmt("damage.md_downed ok=1 uid=%lld hp=%.1f ray_cm=%.0f%s", (long long)h.uid,
                                               h0, dist, nola::time::st(x0::wall_ms()).c_str());
                                });
                        }
                    }
                }
            }
            if (!pending)
            {
                if (pendMiss)
                    *pendMiss = true;
                return false;
            }
        }
    }
    int64_t uid = 0;
    bool has;
    {
        SvScope sv(v);
        has = pick_attacker(pawn, npc, h.f[0], h0, uid);
    }
    static bool rawpathLogged = false;
    if (!rawpathLogged && bullet)
    {
        rawpathLogged = true;
        x0::log("damage.rawpath status=verified_entry_replay bone_preserved=1");
    }
    int r = g_links.md_apply ? g_links.md_apply(npc, h, has ? uid : -1) : 0;
    double h1 = hp_of(npc, -1);
    if (r <= 0)
    {
        RP.pend = false;
        md_refuse(r < 0 ? "exception" : "no_native_hook", v, h);
        return false;
    }
    prov_note(npc, v);
    rep_after(npc, sid, h0, h1, true, v);
    if (MS.tr.mode != scene::Mode::off)
        MS.tr.applied++;
    if (hasMatchedRs && v >= 0 && v < x0::kMaxClients)
    {
        auto &rvec = VL[v].recentShots;
        for (auto it = rvec.rbegin(); it != rvec.rend(); ++it)
            if (it->seq == snapRs.seq && it->epoch == snapRs.epoch)
            {
                it->hitsUsed++;
                break;
            }
    }
    if (bullet)
        shot_pend_hit(h.uid, v, mdSes, mdEp, npc, h.shotSeq, now);
    MD.ok++;
    MD.sum += h.f[0];
    bool dead = h0 > 0 && h1 >= 0 && h1 <= 0.001;
    if (dead)
        MD.kill++;
    if (!std::isnan(h0) && !std::isnan(h1) && h0 > h1)
        MD.hpLost += h0 - h1;
    if (dead || (!std::isnan(h0) && !std::isnan(h1) && h0 > h1))
    {
        x0::io_urgent(dead ? "md_kill" : "md_hit");
        if (nola::diag::enabled())
            nola::diag::note("SYNC|md|fastkill", dead ? "kill" : "hit", now, [&] {
                return fmt("damage.md_fastpush uid=%lld hp_before=%.1f hp_after=%.1f dead=%d%s", (long long)h.uid, h0,
                           h1, dead ? 1 : 0, nola::time::st(x0::wall_ms()).c_str());
            });
    }
    const int mdOkLogN = ++MD.inLogN;
    if (mdOkLogN <= 30 || mdOkLogN % 50 == 0 || dead)
        x0::logf("damage.md_recv ok=1 pid=%d uid=%lld target=%s src=%d type=%d dmg=%.2f armor=%.2f bone=%s "
                 "credit_uid=%lld hp_before=%.1f hp_after=%.1f state=%s",
                 x0::view_pid(v), (long long)h.uid, sid.c_str(), h.src, h.ty, h.f[0], h.f[1], h.bone.c_str(),
                 has ? (long long)uid : -1LL, h0, h1, dead ? dead_state(npc) : "alive");
    return true;
}

void md_in(double now)
{
    if (!x0::is_host())
        return;
    session_check();
    shot_pend_tick(now);
    scene_tick();
    Ref hostPawn = local_pawn();
    x0::each_view([&](int v, const x0::Snap &, const x0::Peer &) {
        if (v < 0 || v >= x0::kMaxClients)
            return;
        vl_session(v);
        VLife &L = VL[v];
        if (now - L.mdPruneAt >= 1)
        {
            L.mdPruneAt = now;
            for (auto it = L.mdSeen.begin(); it != L.mdSeen.end();)
            {
                if (now - it->second > 30)
                    it = L.mdSeen.erase(it);
                else
                    ++it;
            }
            for (auto it = L.mdDefer.begin(); it != L.mdDefer.end();)
            {
                if (now - it->second > 5)
                    it = L.mdDefer.erase(it);
                else
                    ++it;
            }
        }
        std::string s;
        if (!x0::rpart("MD", s, v) || s.empty())
            return;
        for (auto &e : pieces(s, ';'))
        {
            int64_t seq = 0;
            MdHit h;
            if (!md_parse(e, seq, h))
            {
                MD.bad++;
                continue;
            }
            auto it = L.mdSeen.find(seq);
            if (it != L.mdSeen.end())
            {
                it->second = now;
                continue;
            }
            if (!hostPawn.valid())
            {
                L.mdSeen[seq] = now;
                md_refuse("no_pawn", v, h);
                continue;
            }
            if (F_meleesync.i() != 1)
            {
                L.mdSeen[seq] = now;
                md_refuse("meleesync_off", v, h);
                continue;
            }
            if (!peer_in())
            {
                L.mdSeen[seq] = now;
                md_refuse("no_session", v, h);
                continue;
            }
            if (scene_mode_now() == scene::Mode::full)
            {
                L.mdSeen[seq] = now;
                MS.tr.dropped++;
                md_refuse("cinematic", v, h);
                continue;
            }
            bool pendMiss = false;
            md_hit(hostPawn, v, h, now, &pendMiss);
            if (pendMiss)
            {
                auto di = L.mdDefer.find(seq);
                if (di == L.mdDefer.end())
                {
                    L.mdDefer[seq] = now;
                    continue;
                }
                if (now - di->second < 0.45)
                    continue;
                L.mdDefer.erase(di);
                L.mdSeen[seq] = now;
                MD.rx++;
                md_refuse(F_mdprimary.i() == 1 ? "no_recent_shot" : "no_pending_shot", v, h);
                continue;
            }
            L.mdDefer.erase(seq);
            L.mdSeen[seq] = now;
            MD.rx++;
        }
    });
}

void md_log(double now)
{
    if (now - MD.logAt < 10)
        return;
    MD.logAt = now;
    bool any = false;
    std::string nat = g_links.md_stat ? g_links.md_stat(any) : std::string();
    if (MD.sent || MD.sentDrop || MD.rx || MD.bad || MD.coalesced || MD.fbSuppressed || any)
    {
        std::string w;
        for (auto &kv : MD.why)
            w += fmt(" drop_%s=%d", kv.first.c_str(), kv.second);
        x0::logf("damage.md_stat10 meleesync=%lld mdprimary=%lld sent=%d coalesced=%d fb_suppressed=%d send_drop=%d "
                 "rx=%d ok=%d kills=%d dmg=%.1f hp_lost=%.1f drop=%d%s bad=%d%s",
                 (long long)F_meleesync.i(), (long long)F_mdprimary.i(), MD.sent, MD.coalesced, MD.fbSuppressed,
                 MD.sentDrop, MD.rx, MD.ok, MD.kill, MD.sum, MD.hpLost, MD.drop, w.c_str(), MD.bad,
                 nat.empty() ? "" : (" native=" + lf_quote(nat)).c_str());
    }
    MD.sent = MD.sentDrop = MD.rx = MD.ok = MD.drop = MD.bad = MD.kill = MD.coalesced = MD.fbSuppressed = 0;
    MD.sum = MD.hpLost = 0;
    MD.why.clear();
}

void md_tick()
{
    double now = x0::now();
    bool on = md_on();
    if (on != MD.cfg)
    {
        MD.cfg = on;
        if (g_links.md_cfg)
            g_links.md_cfg(on);
        x0::logf("damage.md_cfg on=%d", on ? 1 : 0);
    }
    md_send(now, on);
    md_in(now);
    md_log(now);
}

std::string status_line()
{
    std::string o =
        fmt("dmg rota=%s alvo=%s seq_out=%lld aplicados_total=%d caido=%s tiros_out=%lld", route_nd() ? "natdmg" : "D",
            m01::target().valid() ? "sim" : "nao", (long long)m01::dmg().seq, DI.total, tf(LF.down), (long long)SO.seq);
    if (FF.sentT || FF.okT || FF.dropT)
        o += fmt(" ff=enviados %d aplicados %d recusados %d", FF.sentT, FF.okT, FF.dropT);
    if (multi())
    {
        o += fmt(" eu=%s fim_de_jogo=#%lld%s", pname(x0::my_pid()).c_str(),
                 (long long)(x0::is_host() ? GO.seq : GO.last), GO.latched ? " (anunciado)" : "");
        x0::each_view([&](int v, const x0::Snap &, const x0::Peer &) {
            char st = 0;
            double rh, rm;
            bool rl = parse_life(st, rh, rm, v);
            o += fmt(" | %s vida=%c", pname(x0::view_pid(v)).c_str(), rl ? st : '?');
        });
    }
    return o;
}
} // namespace

// Unsequenced MD hit (shotSeq <= 0): only a shot fired within 0.25 s may pair with it. An older shot's ray belongs to a
// previous target, so the hit defers onto the incoming @shots instead.
double md_pair_window_s(int64_t shotSeq, double win)
{
    return shotSeq > 0 ? win : std::min(win, 0.25);
}
double alldown_debounce_s(double rtt_s)
{
    return std::max(0.5, 2.0 * std::max(0.0, rtt_s));
}
double rv_ack_timeout_s()
{
    return std::max(5.0, F_revwait.d() + 3.0);
}
bool go_latched()
{
    return GO.latched;
}
double go_until()
{
    return GO.until;
}

Links &links()
{
    return g_links;
}

void protect_until(double t)
{
    DI.protectUntil = std::max(DI.protectUntil, t);
}

void down_until(double t)
{
    DI.downUntil = std::max(DI.downUntil, t);
}

void respawn_reset(double protect_t)
{
    DI.downUntil = 0;
    DI.protectUntil = protect_t;
    LF.revGraceUntil = 0;
    rv_partner_clear();
    RV.ctx = false;
    RV.ctxView = -1;
    for (auto &s : RV.rxL)
        s.clear();
    for (auto &s : RV.rxRV)
        s.clear();
}

bool mutant_class(const std::string &full)
{
    return mutant_archetype(full);
}

bool remote_life(char &st, double &hp, double &mx)
{
    return parse_life(st, hp, mx);
}

double revive_start_at()
{
    return g_rvStart;
}
bool remote_down()
{
    char st;
    double hp, mx;
    return parse_life(st, hp, mx) && st != 'a';
}

bool remote_life(int view, char &st, double &hp, double &mx)
{
    return parse_life(st, hp, mx, view);
}

bool remote_down(int view)
{
    char st;
    double hp, mx;
    return parse_life(st, hp, mx, view) && st != 'a';
}

bool local_downed()
{
    return LF.down;
}
bool life_frozen_now()
{
    return LF.frozen;
}
bool life_god_now()
{
    return !LF.god.empty() || TG.god;
}
double last_shot_heard()
{
    return g_anyShotAt;
}
double last_local_shot()
{
    return g_localShotAt;
}
int shots_heard()
{
    return g_anyShots;
}

bool route_nd()
{
    return g_links.nd_on && g_links.nd_on();
}

bool nd_send_allowed()
{
    return !host_cine_now() && !remote_down();
}

bool nd_send_allowed(int view)
{
    return !host_cine_now() && !remote_down(view);
}

bool nd_apply_allowed()
{
    double now = x0::now();
    if (F_dmgin.i() != 1)
        return false;
    if (g_links.nd_dead && g_links.nd_dead())
        return false;
    Ref pw = local_pawn();
    if (pw)
        dead_track(pw, now);
    if (pw && dead_held(pw))
        return false;
    return now >= DI.protectUntil && now >= DI.downUntil;
}

void nd_sent(double amount)
{
    CH.ndSent++;
    CH.ndSum += amount;
}

void nd_hit(int view, uint32_t atk, double dmg, const char *bone)
{
    g_ndFlinch.note(view, atk, dmg, bone);
}

void nd_applied(double amount, double hp0, double hp1)
{
    (void)amount;
    CH.ndAp++;
    DI.total++;
    if (hp0 > hp1)
        CH.hpLost += hp0 - hp1;
}
#if S2M_DAMAGE_HAS_DETOUR
constexpr uint32_t kWhOnRunAction = 0x6843842;
const uint8_t kWhOnRunPro[] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00};
x0::hot::Detour *g_whDet = nullptr;
uint64_t g_whTramp = 0;
std::atomic<bool> g_whShutDown{false};
using WhRunFn = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

bool wh_detour_active()
{
    return g_whDet != nullptr && g_whTramp != 0 && !g_whShutDown.load(std::memory_order_acquire);
}

uint64_t wh_on_run_detour(uint64_t rcx, uint64_t rdx, uint64_t r8, uint64_t r9, uint64_t s5, uint64_t s6, uint64_t s7,
                          uint64_t s8)
{
    std::unordered_map<std::string, int> preSnap;
    Ref comp;
    if (!g_whShutDown.load(std::memory_order_acquire) && x0::on_game_thread() && rcx >= 0x10000)
    {
        Ref pw = local_pawn();
        Ref c = x0::Ref::addr(rcx);
        const int mview = c ? rv_match_whc_view(c) : -1;
        if (!pw || rdx != pw.address())
        {
            x0::logf(
                x0::LogLevel::Info, "damage.wh_run act=bail why=not_local_pawn rcx=0x%llx rdx=0x%llx pw=0x%llx view=%d",
                (unsigned long long)rcx, (unsigned long long)rdx, (unsigned long long)(pw ? pw.address() : 0), mview);
        }
        else if (mview < 0)
        {
            x0::logf(x0::LogLevel::Debug, "damage.wh_run act=bail why=not_puppet_whc rcx=0x%llx rdx=0x%llx",
                     (unsigned long long)rcx, (unsigned long long)rdx);
        }
        else
        {
            comp = c;
            for (const std::string &sid : rv_items())
                preSnap[sid] = item_count(pw, sid);
            x0::logf(x0::LogLevel::Info, "damage.wh_run act=entry view=%d rcx=0x%llx rdx=0x%llx medkit=%d", mview,
                     (unsigned long long)rcx, (unsigned long long)rdx, preSnap.count("Medkit") ? preSnap["Medkit"] : 0);
        }
    }
    const uint64_t ret = reinterpret_cast<WhRunFn>(g_whTramp)(rcx, rdx, r8, r9, s5, s6, s7, s8);
    if (comp && !g_whShutDown.load(std::memory_order_acquire))
        on_wounded_hold_ref(comp, &preSnap);
    return ret;
}

void install_wh_detour()
{
    static bool s_tried = false;
    if (s_tried)
        return;
    s_tried = true;
    x0::hot::on_shutdown([] { g_whShutDown.store(true, std::memory_order_release); });
    const uint8_t *base = reinterpret_cast<const uint8_t *>(GetModuleHandleW(nullptr));
    if (!base)
        return;
    uint8_t got[sizeof kWhOnRunPro] = {};
    if (!nola::seh::rd_seh(base + kWhOnRunAction, got, sizeof got) || std::memcmp(got, kWhOnRunPro, sizeof got) != 0)
    {
        x0::logf(x0::LogLevel::Warn, "damage.wh_detour ok=0 why=bad_prologue rva=0x%x", kWhOnRunAction);
        return;
    }
    g_whDet = new x0::hot::Detour(reinterpret_cast<uint64_t>(base + kWhOnRunAction),
                                  reinterpret_cast<uint64_t>(&wh_on_run_detour), &g_whTramp);
    const bool ok = g_whDet && g_whDet->hook() && g_whTramp != 0;
    if (!ok)
    {
        delete g_whDet;
        g_whDet = nullptr;
        g_whTramp = 0;
    }
    x0::logf(ok ? x0::LogLevel::Info : x0::LogLevel::Warn, "damage.wh_detour ok=%d rva=0x%x", ok ? 1 : 0,
             kWhOnRunAction);
}
#else
bool g_whDetourTest = true;
bool wh_detour_active()
{
    return g_whDetourTest;
}
void wh_detour_test_set(bool on)
{
    g_whDetourTest = on;
}
void wh_on_run_test(const x0::Ref &comp)
{
    on_wounded_hold_ref(comp, nullptr);
}
#endif
} // namespace s2m::damage

extern "C" bool s2m_damage_life_frozen()
{
    return s2m::damage::local_downed() && s2m::damage::life_frozen_now();
}
extern "C" bool s2m_damage_god_held()
{
    return s2m::damage::life_god_now();
}
extern "C" void s2m_damage_before_save()
{
    s2m::damage::downaggro_before_save();
}

extern "C" void s2m_damage_on_save_enqueue(const char *guid, const wchar_t *dir)
{
    s2m::damage::downaggro_on_save_enqueue(guid, dir);
}

extern "C" void s2m_damage_on_world_load(const char *guid, const wchar_t *dir)
{
    s2m::damage::downaggro_on_world_load(guid, dir);
}

extern "C" void s2m_downview_unload()
{
    s2m::damage::down_unload();
}
extern "C" void s2m_damage_nd_hit(int view, uint32_t atk, double dmg, const char *bone)
{
    s2m::damage::nd_hit(view, atk, dmg, bone);
}

X0_MODULE(damage)
{
    using namespace s2m::damage;
    x0::iface().local_downed = [] { return local_downed(); };
    x0::own_tag(x0::Mod::damage, "D", [] { return x0::hub() ? std::string() : d_out(); });
    x0::own_tag_view(x0::Mod::damage, "Dv", [](int v) { return x0::hub() ? d_out(v) : std::string(); });
    x0::on_tag(x0::Mod::damage, "D", [](std::string_view, const x0::Snap &) { dmg_in(); });
    x0::own_tag(x0::Mod::damage, "GO", [] { return go_out(); });
    x0::own_tag(x0::Mod::damage, "L", [] { return l_out(); });
    x0::own_tag(x0::Mod::damage, "RV", [] { return rv_out(); });
    x0::on_tag_view(x0::Mod::damage, "L", [](std::string_view val, const x0::Snap &, int v) {
        if (v >= 0 && v < x0::kMaxClients && val != RV.rxL[v])
        {
            RV.rxL[v] = std::string(val);
            life_guard();
            rv_tick();
        }
    });
    x0::on_tag_view(x0::Mod::damage, "RV", [](std::string_view val, const x0::Snap &, int v) {
        if (v >= 0 && v < x0::kMaxClients && val != RV.rxRV[v])
        {
            RV.rxRV[v] = std::string(val);
            life_guard();
            rv_tick();
        }
    });
    x0::own_tag(x0::Mod::damage, "RVA", [] { return rv_ack_out_any(); });
    x0::on_tag_view(x0::Mod::damage, "RVA", [](std::string_view v, const x0::Snap &, int view) { rv_ack_in(v, view); });
    x0::own_tag(x0::Mod::damage, "FF", [] { return ff_out(); });
    x0::on_tag_view(x0::Mod::damage, "FF", [](std::string_view, const x0::Snap &, int) { ff_in(x0::now()); });
    x0::own_tag(x0::Mod::damage, "@shots", [] { return shots_field(); });
    x0::own_tag(x0::Mod::damage, "MD", [] { return md_out(); });
    x0::on_tag_view(x0::Mod::damage, "MD", [](std::string_view, const x0::Snap &, int) {
        shots_in();
        md_in(x0::now());
    });
    x0::key(x0::Mod::damage, 'F', [] { RV.press = true; });
    x0::hook(x0::Mod::damage, L"/Script/Stalker2.ItemAppearanceComponent:OnShotSoundStart", false,
             [](const x0::Ref &self) { on_shot_sound(self); });
#if S2M_DAMAGE_HAS_DETOUR
    install_wh_detour();
#endif
    x0::every(x0::Mod::damage, "testGod", x0::Rate::t100, [] { testgod_tick(); });
    x0::every(x0::Mod::damage, "lifeGuard", x0::Rate::t100, [] {
        life_guard();
        god_keep();
        rescue_tick();
        downview_tick();
        noweap_tick();
    });
    x0::every(x0::Mod::damage, "revive", x0::Rate::t100, [] {
        rv_tick();
        nobag_tick();
    });
    x0::every(x0::Mod::damage, "dmgIn", x0::Rate::t100, [] { dmg_in(); });
    x0::every(x0::Mod::damage, "ff", x0::Rate::t100, [] { ff_tick(); });
    x0::every(x0::Mod::damage, "md", x0::Rate::t100, [] { md_tick(); });
    x0::every(x0::Mod::damage, "mdSend", x0::Rate::frame, [] {
        if (x0::coop() && !x0::is_host())
            md_send(x0::now(), md_on());
    });
    x0::every(x0::Mod::damage, "shotsOut", x0::Rate::t50, [] { shots_out_tick(); });
    x0::every(x0::Mod::damage, "shotsIn", x0::Rate::t50, [] { shots_in(); });
    x0::every(x0::Mod::damage, "cadeia", x0::Rate::t100, [] { chain_tick(); });
    x0::every(x0::Mod::damage, "relMir", x0::Rate::t1000, [] { rel_mir_tick(); });
    x0::every(x0::Mod::damage, "downAggro", x0::Rate::t100, [] { downaggro_tick(); });
    x0::status(x0::Mod::damage, [] { return status_line(); });
    x0::logf("damage.init role=%s dmgin=%s natdmg=%s", x0::role().c_str(), x0::flag("dmgin").str().c_str(),
             x0::flag("natdmg").str().c_str());
}

// C-linkage setter for the net layer (s2r_x0.cpp) to publish the measured peer RTT; a null pointer clears it.
extern "C" void s2m_damage_set_link_rtt(double (*fn)())
{
    s2m::damage::links().link_rtt_s = fn;
}
