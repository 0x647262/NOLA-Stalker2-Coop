// Internal declarations shared by the .cpp files of this module.
// Each definition lives in exactly one owning .cpp; the other .cpp files
// only see these declarations.
#pragma once

#include "s2n_ai.h"
#include "s2n_dsdrop.h"
#include "s2n_ag.h"
#include "s2n_peframe.h"
#include "s2n_equip_raw.h"
#include "s2n_nat_api.h"
#include "s2n_gait.h"
#include "s2n_mab.h"
#include "s2n_mc.h"
#include "s2r_bin.h"
#include "s2n_look.h"
#include "s2n_l1_logic.h"
#include "s2m_cgcmc_logic.h"
#include "s2m_inter.h"
#include "s2x.h"
#include "s2x_buildchk.h"
#include "s2x_extern.h"
#include "s2x_fr.h"
#include "nola_diag.h"
#include "nola_strmap.h"
#include "nola_time.h"
#include "s2x_hot.h"
#include "s2x_hot_logic.h"
#include "nola_utf.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <DynamicOutput/DynamicOutput.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>
#include <Unreal/FAssetData.hpp>
#include <Unreal/FField.hpp>
#include <Unreal/FMemory.hpp>
#include <Unreal/FString.hpp>
#include <Unreal/UObjectArray.hpp>
#include <Unreal/NameTypes.hpp>
#include <Unreal/UAssetRegistry.hpp>
#include <Unreal/UAssetRegistryHelpers.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <Unreal/UnrealVersion.hpp>
#include <Unreal/Hooks/Hooks.hpp>
#include <polyhook2/Detour/x64Detour.hpp>

using namespace RC;
using namespace RC::Unreal;

namespace s2nat_impl
{


auto now_s() -> double;
using nola::lf_q;
using nola::utf::u2w;
using nola::utf::w2u;
auto logl(x0::LogLevel lvl, const std::string &s) -> void;
auto logl(const std::string &s) -> void;
struct Cfg
{
    double natr = 7000;
    int natmax = 8;
    double natdead = 30;
    int natlookn = 4;
    double natlookp = 2;
    int natlookmax = 1400;
    double natlost = 3;
    int natrhost = 1;
    double natlead = 1.5;
    double natang = 25;
    double natcatch2 = 80;
    double natnudge = 450;
    double natagemax = 0.6;
    double natvendr = 1500;
    int natcorpsemax = 24;
    int natvend = 1;
    int natkept = 2;
    int natfixed = 1;
    double natre = 80;
    double natrate = 3;
    double natkeep = 1.0;
    double natok = 60;
    double natcatch = 200;
    double natsprint = 450;
    int natgaitmax = 4;
    int natgait = 1;
    int natmab = 3;
    int natcloak = 1;
    int natcopy = 1;
    double natsucc = 30;
    double natsnap = 800;
    double natshow = 4;
    double natrun = 230;
    double natstill = 30;
    int natspawn = 1;
    int natadopt = 1;
    int natlook = 1;
    int natlog = 0;
    int natcb = 1;
    int natmstop = 1;
    int natwound = 1, natwoundfix = 1, natdeathfx = 1;
    int natface = 1;
    int natrot = 1;
    int natspd = 1;
    double natmwin = 0.7;
    double natfaceang = 12;
    double natkeepc = 1.5;
    double natnudges = 0;
    double natspdmax = 750;
    int natthr = 0;
    int natforce = 3;
    int natmkmax = 4;
    double natmerr = 150;
    double natsnapt = 1.5;
    double natnudgek = 0.6;
    double natspdw = 0;
    double natspdr = 0;
    double natfacer = 240;
    double natlookbk = 30;
    int natgad = 1;
    double natgadlo = 0.85;
    double natgadhi = 1.2;
    double natgadt = 0.8;
    int natfacemv = 0;
    int natmgate = 1;
    int natwpnlook = 0;
    int natlookpt = 1;
    int natmloadpt = 1;
    int natlookld = 1;
    int natmroot = 1;
    double natidxs = 5;
    int natasync = 1;
    double natasyncto = 5;
    int natasyncpt = 8;
    int natbr = 1;
    int natfind = 1;
    int natpoll = 1;
    int natkin = 1;
    double natkind = 60;
    double natkinext = 250;
    double natking = 10;
    double natkinsnap = 300;
    int natkinreq = 1;
    double natkinmws = 1.1;
    int natkinord = 1;
    int natkinstop = 0;
    int natkinpin = 1;
    int natkinmv = 1;
    double natkinlead = 3.0;
    int natfloor = 1;
    int nateqsync = 1;
    int natturn = 1;
    int natgaitcp = 1;
    int natwpnlocal = 1;
    int natloco = 1;
    int natlocoprm = 1;
    int natlocofl = 1;
    int nattraj = 1;
    int nattrajv = 1;
    int natlocosf = 1;
    int nattrajown = 1;
    int natcpvel = 1;
    double nattrajvmax = 1800;
    int nattrajn = 30;
    double nattrajh = 1.0;
    double nattrajmin = 50;
    int natprops = 1;
    int natdupfix = 1;
    int natwpnguard = 1;
    int montnull = 1;
    int natthrsrc = 1;
    int nathol = 1;
    int natgen = 1;
    int natcover = 1;
    int natmsec = 1;
    int natmre = 1;
    int natgenmre = 1;
    int natmloop = 1;
    int natmkeep = 1;
    int natmovl = 1;
    int natmsecq = 1;
    int natrmoff = 1;
    int natnavw = 1;
    int natwpnhid = 1;
    int natlooksec = 1;
    int natmutlook = 1;
    int natgenmk = 1;
    int natmidsc = 1;
    int natgenmkmax = 12;
    double natrmpin = 100;
    int natlookst = 0;
    int natpark = 0;
    double nathys = 1.0;
    double natparkage = 10;
    double natparkr = 15000;
    int natstsrc = 1;
    int natstance = 0;
    int natnoatk = 1;
    int natbullet = 1;
    double natbwin = 0.6;
    double natbdel = 0.15;
    int natdmg = 0;
    double natdwin = 1.0;
    double natdmax = 500;
    double natdcap = 1000;
    double natdspawn = 3;
    int aggrop = 1;
    int natmc = 1;
    int invnull = 1;
    double natagek = 1.0;
    int natmut = 1;
    int natadopt_kept = 1;
    int offanim = 1;
    int offvb = 1;
    double natkeptr = 1500;
    int npcvis = 1;
    int natqg = 1;
    int natfd = 1;
    int natdeadall = 1;
    int natdeadpos = 1;
    int natlegs = 0;
    int natmbh = 1;
    int natqgsafe = 1;
    int natlostfix = 1;
    int natlostmax = 3;
    int nateqfix = 1;
    int natfar = 1;
    double natfardead = 4500;
    int nathotkeep = 1;
    int natdeadkeep = 1;
    int natcpcap = 256;
    int natdyncls = 1;
    std::wstring natsid = L"GeneralNPC_Bandit_Stormtrooper";
    std::wstring natcls = L"BP_AI_Human_C";
    std::wstring natcopysid = L"Nola_NpcCopy";
    std::wstring nattalksid = L"Nola_NpcTalkCopy";
    int nattalk = 1;
};
extern Cfg C;
auto pe_seh(UObject *o, UFunction *f, void *p) -> bool;
auto fn_of(UObject *o, const wchar_t *name) -> UFunction *;
struct PropHit
{
    FProperty *prop = nullptr;
    int offset = 0;
    uint8_t kind = 0;
};
auto prop_cache(UFunction *f, const wchar_t *n) -> PropHit;
auto is_bool(FProperty *p) -> bool;
extern int g_peFail, g_noFn;
auto pe_note(UFunction *f) -> void;
struct Call
{
    UObject *o = nullptr;
    UFunction *f = nullptr;
    bool bad = false;
    std::vector<uint8_t *> strs;
    alignas(16) uint8_t b[0x400];
    Call(UObject *obj, const wchar_t *name) : o(obj)
    {
        if (!o)
        {
            bad = true;
            return;
        }
        f = fn_of(o, name);
        if (!f)
        {
            bad = true;
            ++g_noFn;
            return;
        }
        int32_t ps = f->GetPropertiesSize();
        if (ps < 0 || ps > (int32_t)sizeof b)
        {
            f = nullptr;
            bad = true;
            return;
        }
        if (ps > 0)
            std::memset(b, 0, (size_t)ps);
    }
    ~Call()
    {
        for (auto *d : strs)
            reinterpret_cast<FString *>(d)->~FString();
    }
    Call(const Call &) = delete;
    Call &operator=(const Call &) = delete;
    auto P(const wchar_t *n) -> FProperty *
    {
        return f ? prop_cache(f, n).prop : nullptr;
    }
    auto at(const wchar_t *n, int need) -> uint8_t *
    {
        FProperty *p = P(n);
        if (!p || (need > 0 && p->GetSize() != need))
        {
            bad = true;
            return nullptr;
        }
        return b + p->GetOffset_Internal();
    }
    auto i(const wchar_t *n, int64_t v) -> Call &
    {
        FProperty *p = P(n);
        if (!p)
        {
            bad = true;
            return *this;
        }
        uint8_t *d = b + p->GetOffset_Internal();
        switch (p->GetSize())
        {
        case 1:
            *d = (uint8_t)v;
            break;
        case 2:
            *reinterpret_cast<int16_t *>(d) = (int16_t)v;
            break;
        case 4:
            *reinterpret_cast<int32_t *>(d) = (int32_t)v;
            break;
        case 8:
            *reinterpret_cast<int64_t *>(d) = v;
            break;
        default:
            bad = true;
        }
        return *this;
    }
    auto fl(const wchar_t *n, float v) -> Call &
    {
        if (auto *d = at(n, 4))
            *reinterpret_cast<float *>(d) = v;
        return *this;
    }
    auto bl(const wchar_t *n, bool v) -> Call &
    {
        FProperty *p = P(n);
        if (!p)
        {
            bad = true;
            return *this;
        }
        if (is_bool(p))
            static_cast<FBoolProperty *>(p)->SetPropertyValue(b + p->GetOffset_Internal(), v);
        else
            b[p->GetOffset_Internal()] = v ? 1 : 0;
        return *this;
    }
    auto ob(const wchar_t *n, UObject *v) -> Call &
    {
        if (auto *d = at(n, 8))
            *reinterpret_cast<UObject **>(d) = v;
        return *this;
    }
    auto nm(const wchar_t *n, const wchar_t *v) -> Call &
    {
        FProperty *p = P(n);
        if (!p || p->GetSize() < 8)
        {
            bad = true;
            return *this;
        }
        FName f(v, FNAME_Add);
        std::memcpy(b + p->GetOffset_Internal(), &f, std::min<size_t>(sizeof f, (size_t)p->GetSize()));
        return *this;
    }
    auto nm(const wchar_t *n, FName f) -> Call &
    {
        FProperty *p = P(n);
        if (!p || p->GetSize() < 8)
        {
            bad = true;
            return *this;
        }
        std::memcpy(b + p->GetOffset_Internal(), &f, std::min<size_t>(sizeof f, (size_t)p->GetSize()));
        return *this;
    }
    auto vec(const wchar_t *n, double x, double y, double z) -> Call &
    {
        if (auto *d = at(n, 24))
        {
            auto *q = reinterpret_cast<double *>(d);
            q[0] = x;
            q[1] = y;
            q[2] = z;
        }
        return *this;
    }
    auto str(const wchar_t *n, const std::wstring &s) -> Call &
    {
        if (auto *d = at(n, (int)sizeof(FString)))
        {
            new (d) FString(s.c_str());
            strs.push_back(d);
        }
        return *this;
    }
    auto run() -> bool
    {
        if (bad || !f)
            return false;
        if (!pe_seh(o, f, b))
        {
            ++g_peFail;
            pe_note(f);
            return false;
        }
        return true;
    }
    auto rb(const wchar_t *n = STR("ReturnValue")) -> bool
    {
        FProperty *p = P(n);
        if (!p)
            return false;
        if (is_bool(p))
            return static_cast<FBoolProperty *>(p)->GetPropertyValue(b + p->GetOffset_Internal());
        return b[p->GetOffset_Internal()] != 0;
    }
    auto rf(const wchar_t *n = STR("ReturnValue")) -> float
    {
        FProperty *p = P(n);
        return (p && p->GetSize() == 4) ? *reinterpret_cast<float *>(b + p->GetOffset_Internal()) : 0.f;
    }
    auto ri(const wchar_t *n = STR("ReturnValue")) -> int32_t
    {
        FProperty *p = P(n);
        return (p && p->GetSize() == 4) ? *reinterpret_cast<int32_t *>(b + p->GetOffset_Internal()) : 0;
    }
    auto ro(const wchar_t *n = STR("ReturnValue")) -> UObject *
    {
        FProperty *p = P(n);
        return (p && p->GetSize() == 8) ? *reinterpret_cast<UObject **>(b + p->GetOffset_Internal()) : nullptr;
    }
    auto rv(double &x, double &y, double &z, const wchar_t *n = STR("ReturnValue")) -> bool
    {
        FProperty *p = P(n);
        if (!p || p->GetSize() != 24)
            return false;
        auto *q = reinterpret_cast<double *>(b + p->GetOffset_Internal());
        x = q[0];
        y = q[1];
        z = q[2];
        return true;
    }
    auto rarr(std::vector<UObject *> &out, const wchar_t *n = STR("ReturnValue")) -> void
    {
        FProperty *p = P(n);
        if (!p || p->GetSize() != 16)
            return;
        uint8_t *d = b + p->GetOffset_Internal();
        auto *data = *reinterpret_cast<UObject ***>(d);
        int32_t num = *reinterpret_cast<int32_t *>(d + 8);
        for (int32_t k = 0; data && k < num && k < 256; ++k)
            out.push_back(data[k]);
        if (data)
            (*GMalloc)->Free(data);
        *reinterpret_cast<void **>(d) = nullptr;
    }
};
auto c_bool(UObject *o, const wchar_t *fnName, bool def) -> bool;
auto c_obj(UObject *o, const wchar_t *fnName) -> UObject *;
auto c_set_bool(UObject *o, const wchar_t *fnName, const wchar_t *arg, bool v) -> bool;
auto off_of(UObject *o, const wchar_t *n) -> int;
auto prop_obj(UObject *o, const wchar_t *n) -> UObject *;
auto prop_bool(UObject *o, const wchar_t *n, bool def) -> bool;
auto loc_of(UObject *a, double &x, double &y, double &z) -> bool;
auto alive_of(UObject *a) -> bool;
auto pooled(double x, double y) -> bool;
struct WRef
{
    UObject *raw = nullptr;
    int32_t idx = -1;
    int32_t serial = 0;
    FName nm{};
    auto set(UObject *o) -> void
    {
        reset();
        if (!o)
            return;
        int32_t i = o->GetInternalIndex();
        FUObjectItem *it = FUObjectArray::IndexToObject(i);
        if (!it || it->GetUObject() != o)
            return;
        raw = o;
        idx = i;
        serial = it->GetSerialNumber();
        nm = o->GetNamePrivate();
    }
    auto reset() -> void
    {
        raw = nullptr;
        idx = -1;
        serial = 0;
        nm = FName();
    }
    auto get() const -> UObject *
    {
        if (!raw || idx < 0)
            return nullptr;
        FUObjectItem *it = FUObjectArray::IndexToObject(idx);
        if (!it || it->GetUObject() != raw)
            return nullptr;
        if (serial != 0 && it->GetSerialNumber() != serial)
            return nullptr;
        if (it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21))))
            return nullptr;
        if (!(raw->GetNamePrivate() == nm))
            return nullptr;
        return raw;
    }
};
extern WRef g_med, g_ai2, g_dc, g_op, g_vp, g_rk, g_build;
auto single(WRef &r, const wchar_t *cls) -> UObject *;
auto comps_of(UObject *a, const wchar_t *clsPath, std::vector<UObject *> &out) -> void;
auto set_hidden(UObject *a, bool h, bool unmute = true) -> void;
auto stock_owned(UObject *c) -> bool;
auto interaction_off(UObject *a) -> int;
auto interaction_on(UObject *a) -> int;
auto anim_of(UObject *comp) -> UObject *;
auto mont_cur(UObject *ai) -> UObject *;
extern DWORD g_gtid;
struct Part
{
    std::string key, mesh;
    std::vector<std::string> mats;
    bool vis = true;
    UObject *comp = nullptr;
    UObject *skel = nullptr;
    bool self = false, made = false;
    bool ext = false;
    int nlod = -1;
    std::vector<uint32_t> hid;
    std::vector<float> cpd;
    std::vector<s2nlook::Sc> sc;
};
auto parts_of(UObject *a, std::vector<Part> &out, bool slots = false) -> void;
auto look_str(const std::vector<Part> &ps) -> std::string;
auto gen_str(void *a) -> std::string;
auto apply_look(UObject *a, const std::string &look, int &mism, std::string *why, bool mut = false) -> void;
extern thread_local int t_wpnOurs;
extern volatile LONG g_wpOurs, g_wpBlk, g_wpBlkImpl;
struct LegSt
{
    double t = -1, ot = -1, w0 = -1, bx = 0, by = 0, fx[2] = {}, fy[2] = {}, body = 0, foot = 0, mmAdv = 0, mmT = 0,
           mmRate = -1;
    uintptr_t mmS = 0;
    int mmN = -1, sk = -1;
};
struct HRec
{
    int32_t uid = 0, pid = 0;
    std::string nm;
    double x = 0, y = 0, zg = 0, yaw = 0, vx = 0, vy = 0;
    uint32_t fl = 0, lk = 0;
    int hp = 10000;
    int hpS = 100;
    double recv = -100;
    double presAt = -100;
    uint8_t tier = 0;
    bool sleeping = false;
    bool settled = false;
    int gen = 0;
    bool ext = false;
    int eq = -1, ls = 0, cb = 0, bs = 0, ws = 0;
    double fx = 0, fy = 0, fz = 0;
    double covRecv = -200;
    uint8_t cov[0xa0] = {};
    int covP = 0, covV = 0;
    std::string sid;
    std::string qg;
    bool mut() const
    {
        return (fl & 1024) != 0;
    }
};
enum St
{
    NONE = 0,
    PEND = 1,
    LIVE = 2,
    DEAD = 3,
    KEPT = 4,
    PARK = 5
};
struct Ent
{
    HRec h;
    std::string look;
    uint32_t lookH = 0;
    std::string dispName;
    WRef body;
    int32_t luid = 0;
    int how = 0;
    int st = NONE;
    bool shown = false;
    double wpnAt = 0;
    double takeAt = 0, lookChk = 0, keptChk = 0, failUntil = 0, killAt = 0, intAt = 0, lookAtT = 0;
    uint32_t lookDone = 0;
    int mism = -1, reapply = 0;
    bool lookRechk = false;
    std::string why;
    double ordAt = -100, ox = 0, oy = 0;
    int ogait = 0;
    bool crouch = false, aim = false;
    double hh = 88;
    double hhAt = -100;
    bool hhCrouch = false;
    double floorZ = 0, floorAt = -100, floorX = 0, floorY = 0;
    bool hasFloor = false;
    UObject *relMe = nullptr;
    UObject *relPup = nullptr;
    UObject *relTgt = nullptr;
    uint32_t relGen = 0;
    int killTry = 0;
    bool vend = false, catchUp = false, lostDead = false, hHid = false, qgAd = false;
    float hpMax = 0.f;
    int fdLog = 0;
    double qgSeen = -1;
    double latAt = -1, nudgeAt = 0, csp = 0, oax = 0, oay = 0;
    int ordN = 0;
    struct CMon
    {
        int seq = 0;
        std::string path;
        double pos = 0, recv = -100;
        int rate = 0;
        std::vector<int> nx;
    } mon[3];
    int mDone[2] = {0, 0};
    double mdWait[2] = {-1, -1}, mdAt = 0;
    int mdWaitSeq[2] = {0, 0}, mdEndSeq = 0;
    double reloadRetryAt[2] = {-100, -100};
    int reloadRetrySeq[2] = {0, 0}, reloadRetryN[2] = {0, 0};
    double mbSyncRecv = -100;
    double eqAt = -100, eqChg = -100, wpnChk = 0, shAt = -100, statAt = -100, wpnChgSince = -1;
    double lsChkAt = -100, tagChkAt = -100;
    int lsDone = -1, ows = -1, cbPrev = 0;
    bool lsLost = false;
    double wfAt = -100, wfSince = -1, kfSince = -1;
    int wfTries = 0, kfRecTries = 0;
    bool knockActive = false;
    double knockAt = -100;
    int kfTries = 0;
    bool zombFake = false;
    bool zombFakeDown = false;
    double knockUpUntil = -100;
    float mws0 = -1;
    int sh0 = 0, brain0 = -1;
    bool uk0 = false;
    double err = 0, snapSince = -1, aiAt = -100;
    double desyncAt = -100;
    double frcUntil = -100, frcAt = -1;
    double prAt = -100, prSince = -1;
    int frcIn = -1, frcCl = -1, frcRx = -1;
    bool covSrc = false, covLearned = false;
    uintptr_t covKey = 0;
    int covMm0 = -1, covCm0 = 0;
    bool lookOn = false;
    double parkAt = -1, holdAt = -100;
    bool stSrc = false;
    bool frcThr = false;
    uintptr_t thrKey = 0;
    int gb = 0, mGateSeq = 0;
    double gbAt = -100, rs = 0, abAt = -100, awAt = -100;
    float mwsW = -1;
    WRef aiB, aiW;
    struct KSmp
    {
        double t, x, y, zg, yaw, vx, vy;
    };
    KSmp ks[16];
    int kn = 0;
    bool kOn = false;
    double kx = 0, ky = 0, kz = 0, kyaw = 0, kvx = 0, kvy = 0, kvz = 0, kAt = -1, kmx = 0, kmy = 0, kmt = -1, kcsp = 0;
    bool kHasLast = false;
    double kLastX = 0, kLastY = 0, kLastZ = 0, kLastYaw = 0;
    float kmws0 = -1, rms0 = -1;
    double rmAt = -100;
    bool rmPin = false;
    int pinHit = 0;
    int rmMode0 = -1;
    bool rmTalkRestored = false;
    double pinWin[4] = {};
    int pinWinN = 0;
    bool rmEscalate = false;
    int rmEscStage = 0;
    double rmEscAt = -100;
    double clAt = -1e9;
    struct BShot
    {
        double t = 0;
        int seq = 0;
        float f = 0;
        double sx = 0, sy = 0, sz = 0;
        int n = 0;
        double d[36] = {};
    };
    std::vector<BShot> bq;
    int bSeq = 0;
    LegSt lg;
    int lostN = 0, eqWant = -1, eqDead = -1, eqSeen = -2, lgait = 0;
    double eqDeadAt = -100;
    int mDefer[2] = {0, 0};
    double turnAt = -100, turnTry = -100, yawHoldAt = -1;
    bool turnOk = false;
    bool gaveUp = false, farLost = false;
    double lx = 0, ly = 0, lz = 0;
    int hgtLog = 0;
    int deadRm = 0;
    double aliveAt = -1;
    int32_t lastUid = 0;
    uint32_t actorGen = 0;
    uint32_t copyActorGen = 0;
    // Park this entry instead of destroying it when the host keeps
    // re-creating the actor behind the same uid (identity churn).
    bool churnHold = false;
    double churnUntil = -100;
};
auto suffix_of(const std::string &s) -> std::string;
auto shown_by_nm(const std::string &sx, bool deadOnly) -> Ent *;
using WsInternFn = uint32_t (*)(void*, const wchar_t*, char);
using WsEquipFn = uint8_t (*)(void*, uint32_t, uint32_t*);
using WsRecFn = uint8_t* (*)(void*, uint32_t);
extern int g_wsOn;
struct WsHost { std::string sid; int left = 0; double at = -100, seen = 0; };
struct WsCli
    {
        std::string want, tried;
        void* body = nullptr;
        double seen = 0, at = -100, gaveAt = -100, madeAt = -100;
        int fails = 0, nativeFails = 0;
        bool pend = false, made = false, gave = false, nativeDead = false;
    };
extern std::unordered_map<int32_t, WsHost> g_wsHost;
extern std::unordered_map<int32_t, WsCli> g_wsCli;
extern int g_wsArmOn;
extern std::unordered_map<int32_t, double> g_wsArmAt;
struct WsArmRaw { int has = -1, osd = -1, eqt = -1; void* wmesh = nullptr; void* comp = nullptr; void* cache = nullptr; };
auto ws_host_reenter(int32_t uid) -> void;
auto wpn_host(UObject* o, int32_t uid, double now, std::string& mm) -> void;
auto wpn_rx(const std::string& e, double now) -> void;
auto wpn_apply(UObject* a, int32_t luid, int32_t huid, int hostEq, double now) -> int;
auto wpn_ensure_item(int32_t luid, int32_t huid, double now) -> bool;
struct LkSlot { std::string key; double since = 0; bool capLog = false, ageLog = false; };
auto lk_hold_api(const std::string& slot, const std::string& key, double age, double lease, double hmax) -> std::string;
struct OffE { WRef r; double at = 0; };
auto lk_off_api(uint64_t a, int on, double lease) -> int;
struct SwE { WRef loot, src; std::string hid; bool nat = false; double at = 0; };
auto swapped_src(UObject* a) -> bool;
auto cl_swap_api(const std::string& hid, uint64_t la, uint64_t sa, int& mism) -> bool;
auto cl_swap_tick_api() -> int;
struct B164Tab
    {
        std::unordered_set<std::string> qi;
        std::unordered_map<std::string, std::string> qr;
    };
auto qi_npcadd_api(const std::string& s) -> bool;
auto qr_npc_api(const std::string& s, std::string& guid) -> bool;
auto b164_status_api() -> std::string;
} // namespace s2nat_impl
