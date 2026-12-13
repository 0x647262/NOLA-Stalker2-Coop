// Internal declarations shared by the .cpp files of this module.
// Each definition lives in exactly one owning .cpp; the other .cpp files
// only see these declarations.
#pragma once

#include "s2n_ability_logic.h"
#include "s2n_ai.h"
#include "s2n_dsdrop.h"
#include "s2n_ag.h"
#include "s2n_peframe.h"
#include "s2n_root_logic.h"
#include "s2n_equip_raw.h"
#include "s2n_nat_api.h"
#include "s2n_gait.h"
#include "s2n_mab.h"
#include "s2n_mc.h"
#include "s2n_client_logic.h"
#include "s2n_nd_logic.h"
#include "s2n_wpn_logic.h"
#include "s2n_wref_logic.h"
#include "s2n_visual_logic.h"
#include "s2n_offsets.h"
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
#include "s2x_ue_bool.h"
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
    int natfixlook = 1;
    int natfdq = 0;
    double natgiveup = 30;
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
    int natmshort = 1;
    int nathit = 1;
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
    int nateqhold = 1;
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
        FName fn(v, FNAME_Add);
        std::memcpy(b + p->GetOffset_Internal(), &fn, std::min<size_t>(sizeof fn, (size_t)p->GetSize()));
        return *this;
    }
    auto nm(const wchar_t *n, FName fname) -> Call &
    {
        FProperty *p = P(n);
        if (!p || p->GetSize() < 8)
        {
            bad = true;
            return *this;
        }
        std::memcpy(b + p->GetOffset_Internal(), &fname, std::min<size_t>(sizeof fname, (size_t)p->GetSize()));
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
    auto rname(const wchar_t *n = STR("ReturnValue")) -> FName
    {
        FProperty *p = P(n);
        FName out{};
        if (p && p->GetSize() >= 8)
            std::memcpy(&out, b + p->GetOffset_Internal(), std::min<size_t>(sizeof out, (size_t)p->GetSize()));
        return out;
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
        if (data && num > 0 && num <= 4096)
        {
            const int32_t lim = std::min<int32_t>(num, 256);
            for (int32_t k = 0; k < lim; ++k)
                out.push_back(data[k]);
        }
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
auto tk_probe_step(const char *role, UObject *mut, int mutUid, const std::string &mcls, double mx, double my, double mz,
                   double now) -> void;
auto tk_probe_disarm(const char *role) -> void;
auto local_garbage(UObject *r) -> bool;
auto wref_obj_obs_seh(UObject *o, const FName &nm, s2nwref::ObjObs &out) -> bool;
auto idx_actor_live(UObject *o) -> bool;
auto actor_spawn_ready_seh(UObject *o) -> bool;
auto spawn_wait_filter_skip(UObject *o) -> bool;
auto spawn_wait_note_scan(int scanned, int skipped, UObject *localPawn) -> void;
extern s2n_cli::SpawnWaitGuard g_spawnWait;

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
        if (i < 0 || i >= FUObjectArray::GetNumElements())
            return;
        FUObjectItem *it = FUObjectArray::IndexToObject(i);
        if (!it || it->GetUObject() != o)
            return;
        if (it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21))))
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
        if (!raw || idx < 0 || idx >= FUObjectArray::GetNumElements())
            return nullptr;
        FUObjectItem *it = FUObjectArray::IndexToObject(idx);
        if (!it)
            return nullptr;
        s2nwref::SlotObs so;
        so.sameObj = it->GetUObject() == raw;
        so.serial = it->GetSerialNumber();
        so.dead = it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21)));
        if (!s2nwref::slot_ok(serial, so))
            return nullptr;
        s2nwref::ObjObs oo;
        if (!wref_obj_obs_seh(raw, nm, oo) || !s2nwref::obj_ok(oo))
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
    double arr = -100;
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
    std::string nsid;
    std::string qg;
    bool mut() const
    {
        return (fl & 1024) != 0;
    }
    bool phantom() const
    {
        return s2nat::phantom_row(fl, nsid);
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
    bool vSit = false, vSeat = false;
    s2n_cli::VendHandState vHand{};
    s2n_cli::VendLatch vl{};
    double fixedFirstAt = -1.0;
    int vendTries = 0;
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
        bool loopHold = false;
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
    s2nmc::DeadMutantAudio deathAudio;
    bool zombFakeDown = false;
    double knockUpUntil = -100;
    float mws0 = -1;
    int sh0 = 0, brain0 = -1;
    bool uk0 = false;
    double err = 0, snapSince = -1, aiAt = -100;
    double desyncAt = -100;
    double frcUntil = -100, frcAt = -1;
    double prAt = -100, prSince = -1;
    WRef heldProps[s2n_vis::kMaxHeldProps]{};
    uint8_t heldPropN = 0;
    struct CHit
    {
        uint16_t seq = 0;
        uint8_t part = 0;
        float dir = 0.f;
        float v = 0.f;
    } hitRx{};
    bool hitDoneHas = false;
    uint16_t hitDoneSeq = 0;
    int frcIn = -1, frcCl = -1, frcRx = -1;
    bool covSrc = false, covLearned = false;
    s2n_cli::CoverNearGate covGate{};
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
    using KSmp = s2n_cli::KinSmp;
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
    double gaveAt = -100;
    // Consecutive snap teleports that did not bring the copy back, and the last one.
    int teleFails = 0;
    double teleAt = -100;
    double lx = 0, ly = 0, lz = 0;
    int hgtLog = 0;
    int deadRm = 0;
    double deadChkAt = -100;
    int deadChkN = 0;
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
using WsInternFn = uint32_t (*)(void *, const wchar_t *, char);
using WsEquipFn = uint8_t (*)(void *, uint32_t, uint32_t *);
using WsRecFn = uint8_t *(*)(void *, uint32_t);
extern int g_wsOn;
struct WsHost
{
    std::string sid;
    int left = 0;
    double at = -100, seen = 0;
};
struct WsCli
{
    std::string want, tried;
    void *body = nullptr;
    double seen = 0, at = -100, gaveAt = -100, madeAt = -100;
    int fails = 0, nativeFails = 0;
    bool pend = false, made = false, gave = false, nativeDead = false;
};
extern std::unordered_map<int32_t, WsHost> g_wsHost;
extern std::unordered_map<int32_t, WsCli> g_wsCli;
extern int g_wsArmOn;
extern std::unordered_map<int32_t, double> g_wsArmAt;
struct WsArmRaw
{
    int has = -1, osd = -1, eqt = -1;
    void *wmesh = nullptr;
    void *comp = nullptr;
    void *cache = nullptr;
};
auto ws_host_reenter(int32_t uid) -> void;
auto wpn_host(UObject *o, int32_t uid, double now, std::string &mm) -> void;
auto wpn_rx(const std::string &e, double now) -> void;
auto wpn_apply(UObject *a, int32_t luid, int32_t huid, int hostEq, double now) -> int;
auto wpn_confirm(UObject *a, int32_t luid, int32_t huid, int how, double now) -> int;
auto wpn_ensure_item(int32_t luid, int32_t huid, double now) -> bool;
auto wpn_strip_on_death(UObject *a, int32_t luid, int32_t huid, double now) -> bool;
struct LkSlot
{
    std::string key;
    double since = 0;
    bool capLog = false, ageLog = false;
};
auto lk_hold_api(const std::string &slot, const std::string &key, double age, double lease, double hmax) -> std::string;
struct OffE
{
    WRef r;
    double at = 0;
};
auto lk_off_api(uint64_t a, int on, double lease) -> int;
struct SwE
{
    WRef loot, src;
    std::string hid;
    bool nat = false;
    double at = 0;
};
auto swapped_src(UObject *a) -> bool;
auto cl_swap_api(const std::string &hid, uint64_t la, uint64_t sa, int &mism) -> bool;
auto cl_swap_tick_api() -> int;
struct B164Tab
{
    std::unordered_set<std::string> qi;
    std::unordered_map<std::string, std::string> qr;
};
auto qi_npcadd_api(const std::string &s) -> bool;
auto qr_npc_api(const std::string &s, std::string &guid) -> bool;
auto b164_status_api() -> std::string;
// ---- shared by the s2n_nat translation units ----
// Native module base lookup, injectable so tests can run against a synthetic image.
using BaseModuleFn = HMODULE (*)();
auto base_module() -> HMODULE;
void set_base_module_for_test(HMODULE (*fn)());

extern PLH::x64Detour *g_ddDet;
extern PLH::x64Detour *g_genDet;
extern PLH::x64Detour *g_gsDet;
extern PLH::x64Detour *g_luDet;
extern PLH::x64Detour *g_nwDet;
extern PLH::x64Detour *g_sp2Det;
extern PLH::x64Detour *g_tbDet;
extern PLH::x64Detour *g_wpDet;
extern SRWLOCK g_dsLock;
extern SRWLOCK g_ffLock;
extern SRWLOCK g_mdLock;
extern ULONGLONG g_ddLogAt;
extern WRef g_asMe;
extern bool g_genArmorActive;
extern bool g_luTagOk;
extern const char *g_bState;
extern const char *g_cvState;
extern const char *g_ddState;
extern const char *g_genState;
extern const char *g_gsState;
extern const char *g_hoState;
extern const char *g_iaState;
extern const char *g_imState;
extern const char *g_ivState;
extern const char *g_lkState;
extern const char *g_luState;
extern const char *g_maState;
extern const char *g_mpState;
extern const char *g_nwState;
extern const char *g_stState;
extern const char *g_tbState;
extern const char *g_thState;
extern const char *g_wpState;
extern const x0::Flag f_natfloor;
extern const x0::Flag f_nattalk;
extern double g_asWait;
extern double g_asWaitMax;
extern double g_bAgeMax;
extern double g_bAgeSum;
extern double g_bUs;
extern double g_bUsMax;
extern double g_cpHpErrMax;
extern double g_dcAgeMax;
extern double g_dcAgeSum;
extern double g_dcBudAt;
extern double g_dcBudget;
extern double g_dcHp;
extern double g_dcProtUntil;
extern double g_dcPruneAt;
extern double g_dcSum;
extern double g_fSlowMax;
extern double g_fSlowMs;
extern double g_genMsMax;
extern double g_lgUs;
extern double g_lgUsMax;
extern double g_pollMs;
extern double g_profAt;
extern int g_agN;
extern int g_animLost;
extern int g_asDone;
extern int g_asFail;
extern int g_asLeft;
extern int g_asN;
extern int g_asSync;
extern int g_asTo;
extern int g_asWaitN;
extern int g_assetMiss;
extern int g_assetReload;
extern int g_assetRooted;
extern int g_bExc;
extern int g_bFire;
extern int g_bFr;
extern int g_bLost;
extern int g_bNew;
extern int g_bNoComp;
extern int g_bNoCopy;
extern int g_bNoEnt;
extern int g_bOffT;
extern int g_bRx;
extern int g_bStale;
extern int g_bhOff;
extern int g_bhRead;
extern int g_bhSel;
extern int g_bhShots;
extern int g_clExc;
extern int g_clMaxErr;
extern int g_clRe;
extern int g_clRx;
extern int g_clSnap;
extern int g_covBad;
extern int g_covClr;
extern int g_covHold;
extern int g_covMode;
extern int g_covModeFail;
extern int g_covSent;
extern int g_covW;
extern int g_cpHp;
extern int g_cpOn;
extern int g_cpdDif;
extern int g_cpdFail;
extern int g_cpdSet;
extern int g_dcBad;
extern int g_dcCap;
extern int g_dcDead;
extern int g_dcExc;
extern int g_dcLogN;
extern int g_dcLos;
extern int g_dcLosLogN;
extern int g_dcLost;
extern int g_dcMax;
extern int g_dcNew;
extern int g_dcNoEnt;
extern int g_dcOff;
extern int g_dcOk;
extern int g_dcProt;
extern int g_dcRx;
extern int g_ddLogN;
extern int g_dsOn;
extern int g_eqNow;
extern int g_fFast;
extern int g_fFound;
extern int g_fSlow;
extern int g_faceInit;
extern int g_faceRetire;
extern int g_faceSkip;
extern int g_genDrop;
extern int g_genFail;
extern int g_genHook;
extern int g_genMiss;
extern int g_genMk;
extern int g_genMkFail;
extern int g_genMkMade;
extern int g_genMkReuse;
extern int g_genMre;
extern int g_genN;
extern int g_genOk;
extern int g_genRe;
extern int g_genRemk;
extern int g_genSent;
extern int g_hoSkip;
extern int g_koKeep;
extern int g_koWhy[6];
extern int g_lgCalls;
extern int g_lgHum;
extern int g_lgHumDiff;
extern int g_lgHumHost;
extern int g_lgNoSock;
extern int g_lgOff;
extern int g_lookFaceMade;
extern int g_lookFaceMiss;
extern int g_lookFail;
extern int g_lookMade;
extern int g_lookMakeFail;
extern int g_lookNoSpecial;
extern int g_lookSet;
extern int g_mEqSkip;
extern int g_mLostCalm;
extern int g_mRefresh;
extern int g_mSync;
extern int g_maCopy;
extern int g_maSkip;
extern int g_midDif;
extern int g_midFail;
extern int g_midHost;
extern int g_midSet;
extern int g_moAll;
extern int g_moHost;
extern int g_moPlay;
extern int g_moStop;
extern int g_moSync;
extern int g_mpCopy;
extern int g_mpFree;
extern int g_msClamp;
extern int g_msFail;
extern int g_msKeep;
extern int g_msLoop;
extern int g_msMis;
extern int g_msNext;
extern int g_msRate;
extern int g_msWrap;
extern int g_mutLookH;
extern int g_mxEnd;
extern int g_mxLog;
extern int g_mxOther;
extern int g_mxShort;
extern int g_mxWait;
extern int g_natDesyncLog;
extern int g_pollBad;
extern int g_pollRead;
extern int g_pollSkip;
extern int g_prCut;
extern int g_prCutFail;
extern int g_prEv;
extern int g_prFail;
extern int g_prLog;
extern int g_qgCalls;
extern int g_qgFail;
extern int g_qgSkip;
extern int g_qgThrow;
extern int g_secDif;
extern int g_secFail;
extern int g_secSet;
extern int g_ssClr;
extern int g_ssW;
extern int g_talkMarkN;
extern int g_turnFail;
extern int g_turnOrd;
extern int g_viaP;
extern int g_visN;
extern int g_wpFail;
extern int g_wpNoCls;
extern int g_wpReread;
extern int g_wpSet;
extern int g_yawHold;
extern long g_cpHpFail;
extern long g_cpHpOk;
extern long g_cpHpSet;
extern long g_inMaHid;
extern long g_inMaIn;
extern nola::WStrSet g_assetNeg;
extern s2n_ds::Tracker g_dsLocal;
extern size_t g_clsBaseN;
extern std::atomic<uint32_t> g_cpCur;
extern std::atomic<uint32_t> g_ffCur;
extern std::atomic<uint32_t> g_nwCur;
extern std::atomic<uint64_t> g_profCpHit;
extern std::atomic<uint64_t> g_profCpLook;
extern std::atomic<uint64_t> g_profCpTrunc;
extern std::atomic<uint64_t> g_profNwHit;
extern std::atomic<uint64_t> g_profNwLook;
extern std::map<std::string, int> g_propMissWho;
struct NatHiddenDead
{
    WRef r;
    int32_t uid = 0;
    uint32_t actorGen = 0;
};
extern std::unordered_map<int32_t, NatHiddenDead> g_natHiddenDead;
extern std::string g_mpLastWho;
extern std::string g_qgLast;
extern std::string g_stMsg;
extern std::unordered_map<FProperty *, bool> g_boolProps;
extern std::unordered_map<UObject *, std::vector<std::string>> g_madeEver;
extern std::unordered_map<const void *, bool> g_stockOwnedCache;
extern std::unordered_map<int, double> g_dcSeen;
extern std::unordered_map<std::wstring, double> g_asReq;
extern std::unordered_map<void *, int> g_clsOf;
extern std::unordered_map<void *, nola::WStrMap<PropHit>> g_clsProps;
extern std::unordered_map<void *, nola::WStrMap<PropHit>> g_fnProps;
extern std::unordered_map<void *, nola::WStrMap<UFunction *>> g_fn;
extern std::unordered_map<void *, nola::WStrMap<int>> g_off168;
extern std::unordered_set<std::wstring> g_asGive;
extern thread_local int t_killBypass;
extern thread_local uintptr_t t_killEnt;
extern uint32_t g_genIds[48];
extern uint64_t g_genTramp;
extern uint64_t g_luTagS[2][2][5];
extern uint64_t g_luTag[2][2][5];
extern uint64_t g_propHits;
extern uint64_t g_propLookups;
extern uint64_t g_propMisses;
extern uint64_t g_reflGen;
extern uint8_t *g_bE87;
extern uint8_t *g_bTime;
extern uint8_t *g_ddBuild;
extern uint8_t *g_genTab;
extern uintptr_t g_dcMe;
extern uintptr_t g_genArmorPend;
extern uintptr_t g_genPend;
extern uintptr_t g_mpLastRet;
extern volatile LONG *g_cvHits;
extern volatile LONG g_bBlk;
extern volatile LONG g_bImp;
extern volatile LONG g_bProj;
extern volatile LONG g_bPt;
extern volatile LONG g_cpDrop;
extern volatile LONG g_cpFlinch;
extern volatile LONG g_cpMaxN;
extern volatile LONG g_cpSeen;
extern volatile LONG g_ddBleed;
extern volatile LONG g_ddHost;
extern volatile LONG g_ddKept;
extern volatile LONG g_ddNoAtk;
extern volatile LONG g_ddPupN;
extern volatile LONG g_ddRead;
extern volatile LONG g_ddSentN;
extern volatile LONG g_ddTgtN;
extern volatile LONG g_dsBleed;
extern volatile LONG g_dsDropped;
extern volatile LONG g_dsFull;
extern volatile LONG g_dsSeen;
extern volatile LONG g_ffApExc;
extern volatile LONG g_ffApOk;
extern volatile LONG g_ffBleed;
extern volatile LONG g_ffFull;
extern volatile LONG g_ffKept;
extern volatile LONG g_ffOff;
extern volatile LONG g_ffOther;
extern volatile LONG g_ffOtherPup;
extern volatile LONG g_ffOtherTgt;
extern volatile LONG g_ffRead;
extern volatile LONG g_ffSeen;
extern volatile LONG g_gsCp;
extern volatile LONG g_gsIdle;
extern volatile LONG g_gsMv;
extern volatile LONG g_gsOv;
extern volatile LONG g_gsWhy[6];
extern volatile LONG g_imDead;
extern volatile LONG g_imExc;
extern volatile LONG g_imForced;
extern volatile LONG g_imHit;
extern volatile LONG g_imWr;
extern volatile LONG g_ivCalls;
extern volatile LONG g_ivGuard;
extern volatile LONG g_ivGuardTot;
extern volatile LONG g_killBypassHit;
extern volatile LONG g_lhCause;
extern volatile LONG g_luBad;
extern volatile LONG g_luBits;
extern volatile LONG g_luCall;
extern volatile LONG g_luCp;
extern volatile LONG g_luFail;
extern volatile LONG g_luIdle;
extern volatile LONG g_luKeep;
extern volatile LONG g_luMove;
extern volatile LONG g_luOther;
extern volatile LONG g_luPrmBad;
extern volatile LONG g_luPrmOk;
extern volatile LONG g_luSfFix;
extern volatile LONG g_luSpW;
extern volatile LONG g_luStockMode;
extern volatile LONG g_luStrafe;
extern volatile LONG g_luTagW;
extern volatile LONG g_luWr;
extern volatile LONG g_mdApExc;
extern volatile LONG g_mdApOk;
extern volatile LONG g_mdBleed;
extern volatile LONG g_mdBullet;
extern volatile LONG g_mdBySrc[48];
extern volatile LONG g_mdFull;
extern volatile LONG g_mdKept;
extern volatile LONG g_mdOn;
extern volatile LONG g_mdOther;
extern volatile LONG g_mdOtherAtk;
extern volatile LONG g_mdOtherSrc;
extern volatile LONG g_mdRead;
extern volatile LONG g_mdSeen;
extern volatile LONG g_mpNull;
extern volatile LONG g_mpNullTot;
extern volatile LONG g_nwMaxN;
extern volatile LONG g_nwPass;
extern volatile LONG g_nwSkip;
extern volatile LONG g_stForced;
extern volatile LONG g_stSame;
extern volatile LONG g_tbCall;
extern volatile LONG g_tbCp;
extern volatile LONG g_tbCv;
extern volatile LONG g_tbCvBad;
extern volatile LONG g_tbCvMut;
extern volatile LONG g_tbFail;
extern volatile LONG g_tbFill;
extern volatile LONG g_tbGrow;
extern volatile LONG g_tbIdle;
extern volatile LONG g_tbOwnBack[2];
extern volatile LONG g_tbOwnOff[2];
extern volatile LONG g_tbOwn[2];
extern volatile LONG g_tbStill;
extern volatile LONG g_tbStock;
extern volatile LONG g_tbVel;
extern volatile LONG g_tbVelBad;
extern volatile LONG g_tbVelJump;
extern volatile LONG g_thKeep;
extern volatile LONG g_thNat;
extern volatile LONG64 g_lhAt;
extern volatile uintptr_t g_ivLastRet;

auto ST() -> std::string;
auto ag_tick() -> void;
auto ag_update(UObject *const *tgts, int n) -> void;
auto ag_update(UObject *tgt) -> void;
auto ai_s_of(UObject *a) -> uint8_t *;
auto anim_fast(UObject *comp) -> UObject *;
auto anim_state(UObject *a) -> std::string;
auto anim_watch(UObject *a, const char *who) -> void;
auto apply_look(UObject *a, const std::string &look, int &mism, std::string *why, bool mut) -> void;
auto asset_ready(const std::wstring &path) -> bool;
auto asset_state(const std::wstring &w) -> int;
auto bown_clear() -> void;
auto bown_erase_actor(uintptr_t a) -> void;
auto bown_prune() -> void;
auto brain_of(UObject *a) -> UObject *;
auto brain_st(UObject *a) -> int;
auto bullet_frame() -> void;
auto c_float(UObject *o, const wchar_t *fnName, float def) -> float;
auto c_u8(UObject *o, const wchar_t *fnName, int def) -> int;
auto c_vec(UObject *o, const wchar_t *fnName, double &x, double &y, double &z) -> bool;
auto cc_uid(WRef &r, const wchar_t *cls, const wchar_t *fnName, const wchar_t *arg, int32_t uid) -> bool;
auto class_prop(UObject *o, const wchar_t *n) -> PropHit;
auto clear_refl_caches() -> void;
struct SeatBoolField
{
    bool valid = false;
    uint16_t byteOff = 0;
    uint8_t readMask = 0;
    uint8_t writeBit = 0;
};
struct SeatFields
{
    uint64_t gen = 0;
    bool ok = false;
    SeatBoolField ctx;
    SeatBoolField noLegIk;
    SeatBoolField sitting;
};
struct HitDataLayout
{
    uint64_t gen = 0;
    int hitBase = -1;
    int partOff = -1;
    int dirOff = -1;
    int calcDirOff = -1;
    int hitsArrOff = -1;
    size_t hitStride = 0;
    int elemPartOff = -1;
    int elemDirOff = -1;
    int elemCalcDirOff = -1;
    bool hasScalars = false;
    bool hasHits = false;
    bool ok = false;
};

auto seat_fields_of(UObject *ai) -> const SeatFields *;
auto seat_read_seh(UObject *ai, const SeatFields *sf) -> int;
auto seat_write_seh(UObject *ai, const SeatFields *sf, bool on) -> bool;
auto hit_layout_of(UObject *ai) -> const HitDataLayout *;
auto hit_read_seh(UObject *ai, const HitDataLayout *hl, int &part, float &dir, float &v) -> bool;
auto hit_apply_seh(UObject *ai, const HitDataLayout *hl, uint8_t part, float dir, float v) -> bool;
auto proto_sid_of(UObject *o) -> std::string;
auto cloak_apply_seh(uint8_t *ic, float v) -> int;
auto cloak_rd_seh(const uint8_t *ic, float &cur, float &tgt) -> bool;
auto cls_all(std::vector<UObject *> &out, std::vector<UObject *> *rawPawns = nullptr) -> void;
auto cls_by_sid(const std::wstring &sid) -> int;
auto cls_cut(int i) -> double;
auto cls_mut(int i) -> bool;
auto cls_phantom(int i) -> bool;
auto cls_of(UObject *o) -> int;
auto cls_sid(int i) -> std::wstring;
auto cov_hex(uint8_t *S, int uid, char *vb, size_t n) -> int;
auto cov_raw_seh(uint8_t *S, uint8_t raw[0xa0], int16_t &pp, int16_t &pv) -> bool;
auto cov_scp(int act, int valid) -> uint8_t;
auto cover_cb(UObject *a, uint8_t *S) -> uint8_t *;
auto cp_log_flush() -> void;
auto cp_publish_empty() -> void;
auto cp_uid_clear() -> void;
auto cp_uid_hits(int32_t uid) -> LONG;
auto cvt_clear_all() -> void;
auto cvt_key_off(uintptr_t k) -> void;
auto cvt_mark(uintptr_t k, uint8_t scp) -> void;
auto dd_bone_ok(std::string &b) -> void;
auto dd_ent_seh(UObject *a, uint32_t *id) -> uintptr_t;
auto dmg_host_str(int v, int64_t wnow) -> std::string;
auto dmg_update(UObject *tgt, UObject *pup) -> void;
auto dmg_update_views(UObject *const (&tgts)[s2nmc::kViews], UObject *const (&pups)[s2nmc::kViews]) -> void;
auto dmg_reset_view(int v) -> void;
auto dmg_reset_all() -> void;
auto ds_local_note(uint32_t id) -> void;
auto ds_local_note_batch(const std::vector<uint32_t> &ids) -> void;
auto face_retire(UObject *a) -> int;
auto face_setup(UObject *comp, UObject *body) -> bool;
auto find_asset(const std::wstring &path) -> UObject *;
auto find_asset_once(const std::wstring &path) -> UObject *;
auto fnv(const std::string &s) -> uint32_t;
auto focus_of(UObject *a) -> UObject *;
auto gen_armor_canonicalize(uintptr_t gen) -> void;
auto gen_keep(std::vector<Part> &host, const std::vector<Part> &cl, std::string *why = nullptr, bool count = false)
    -> int;
auto gen_of(void *a) -> uintptr_t;
auto gen_on() -> bool;
auto gen_same(UObject *a, const std::string &g) -> bool;
auto look_gave_up(UObject *a, const std::string &gs) -> bool;
auto look_budget_forget(UObject *a) -> void;
auto gen_write_ids_seh(uintptr_t gen, const uint32_t *ids, int n) -> bool;
auto guid_of(UObject *a) -> int32_t;
auto half_height(UObject *a) -> double;
auto half_height_try(UObject *a, double &out) -> bool;
auto has_active_interaction(UObject *a) -> bool;
auto head_of(UObject *a, double &x, double &y, double &z) -> bool;
auto host_api(int mode, uint64_t meA, double rx, double ry, double rz, uint64_t pupA, uint64_t tgtA) -> std::string;
auto host_api_bin(int mode, uint64_t meA, double rx, double ry, double rz, uint64_t pupA, uint64_t tgtA,
                  std::string &bin_out) -> std::string;
auto host_mc_api(uint64_t meA, const std::vector<s2nat::Player> &in) -> void;
auto host_mc_api_bin(uint64_t meA, const std::vector<s2nat::Player> &in, std::string &bin_out) -> std::string;
auto hot_out() -> void;
auto hp_mirror(const Ent &e, UObject *a) -> void;
auto in_block(UObject *o) -> int;
auto in_note(UObject *o, int why) -> void;
auto interaction_live(UObject *a) -> bool;
auto inv_comp(UObject *a) -> uint8_t *;
auto inv_entries() -> int;
auto inv_set(uintptr_t c, int st) -> void;
auto is_ours(UObject *o) -> bool;
auto is_rat_swarm_cls(UObject *a) -> bool;
auto is_real_fast(const void *p) -> bool;
auto is_zombie_seh(UObject *a) -> bool;
auto keep_loaded(UObject *o) -> void;
auto root_epoch_sync() -> void;
auto unroot_loaded() -> void;
auto root_epoch_poll() -> void;
auto legs_seen(UObject *a) -> bool;
auto legs_step(LegSt &L, UObject *a, double now, double &ratio, int &off) -> bool;
auto local_garbage(UObject *r) -> bool;
auto look_diff(const std::vector<Part> &host, const std::vector<Part> &cl, std::string *why, bool noExtra = false,
               bool mut = false, bool natg = false) -> int;
auto look_gen(const std::string &look) -> std::string;
auto look_name(const std::string &look) -> std::string;
auto look_stop_raw(uint8_t *a, uint8_t *ai, uint8_t *lad) -> int;
auto lu_tags() -> void;
auto md_bullet(uint8_t s) -> bool;
auto mediator() -> UObject *;
auto mem_eq_seh(const uint8_t *p, const uint8_t *b, size_t n) -> bool;
auto mont_active(UObject *ai, UObject **out, int cap) -> int;
auto mont_inst(UObject *ai, UObject *m) -> uint8_t *;
auto mont_msec(UObject *ai, UObject *m, int rate, const std::vector<int> &nx) -> void;
auto mont_nx_raw(uint8_t *in, float &rate, int32_t *nx, int cap) -> int;
auto mont_play(UObject *ai, UObject *m, float at, bool stopAll, float rate = 1.f) -> float;
auto mont_playing(UObject *ai, UObject *m) -> bool;
auto mont_pos(UObject *ai, UObject *m) -> float;
auto mont_seq_len(UObject *m) -> float;
auto mont_setpos(UObject *ai, UObject *m, float p) -> bool;
auto mont_stop(UObject *ai, UObject *m, float blend) -> bool;
auto msec_at(UObject *m, double pos, double at, const std::vector<int> &nx, double *loop_dur = nullptr,
             double cur_pos = -1.0) -> double;
auto nat_cli_r() -> double;
auto nat_list_gap_s() -> double;
auto nd_los_blocked(UObject *me, uint32_t atkUid, double &hostDistM, int &losDiag) -> bool;
auto npc_disp_name(UObject *o) -> std::string;
auto nw_publish_empty() -> void;
auto obj_at(UObject *o, const wchar_t *n) -> UObject *;
auto obj_index_seh(const void *p, int32_t &out) -> bool;
auto pack_path(std::string p) -> std::string;
auto parse_look(const std::string &s, std::vector<Part> &out) -> void;
auto parts_of(UObject *a, std::vector<Part> &out, bool slots) -> void;
auto pawn_scan_cached(std::vector<UObject *> &out) -> void;
auto pe_last() -> std::string;
auto pelvis_of(UObject *a, double &x, double &y, double &z, int8_t *hasCache = nullptr) -> bool;
auto pid_of(UObject *a) -> int32_t;
auto pl_id() -> uint32_t;
auto prop_set_bool(UObject *o, const wchar_t *n, bool v) -> bool;
auto props_of(UObject *a, std::vector<UObject *> &out) -> int;
auto qg_of(UObject *a, bool *thr = nullptr) -> std::string;
auto rd_d_seh(const uint8_t *p) -> double;
auto rd_f_seh(const uint8_t *p) -> float;
auto rd_p_seh(const uint8_t *p) -> UObject *;
auto rd_u8_seh(const uint8_t *p) -> int;
auto resident(const std::wstring &path) -> UObject *;
auto root_mont(const std::string &p) -> bool;
auto selftest() -> bool;
auto shooter_on(UObject *a) -> int;
auto st_flags(UObject *a, uint64_t &f250, uint64_t &f258) -> int;
auto stance_entries() -> int;
auto stance_set(UObject *ai, int st) -> void;
auto stop_death_velocity(UObject *a) -> bool;
auto swarm_sync_actor(UObject *a, double hp, double mh, bool hostSide) -> void;
auto teleport(UObject *a, double x, double y, double z, double yaw) -> bool;
auto thr_clear_all() -> void;
auto thr_mark(uint8_t *S, bool on, uint8_t want = 1) -> void;
auto tick_cb() -> void;
auto unpack_path(const std::string &p0) -> std::string;
auto wall_ms() -> int64_t;
auto weak_get_seh(const uint8_t *w) -> UObject *;
auto wpn_key(const std::string &k) -> bool;
auto wpn_split(const std::string &f, std::string &mesh, std::string &cls) -> void;
auto wr_f_seh(uint8_t *p, float v) -> bool;
auto wr_u8_seh(uint8_t *p, int v) -> bool;
auto wr_v3_seh(uint8_t *p, double x, double y, double z) -> bool;
auto yaw_of(UObject *a) -> double;
constexpr auto root_motion_mode_name(int m) -> const char *;

using Clock = std::chrono::steady_clock;

enum class ERootMotionMode : uint8_t
{
    FromMontagesOnly = 0,
    Ignore = 1,
    NoExtraction = 2,
    FromEverything = 3,
};

constexpr auto root_motion_mode_name(int m) -> const char *
{
    switch (m)
    {
    case static_cast<int>(ERootMotionMode::FromMontagesOnly):
        return "montages_only";
    case static_cast<int>(ERootMotionMode::Ignore):
        return "ignore";
    case static_cast<int>(ERootMotionMode::NoExtraction):
        return "no_extraction";
    case static_cast<int>(ERootMotionMode::FromEverything):
        return "everything";
    default:
        return "unknown";
    }
}

namespace CopyHow = s2n_cli::CopyHow;
using s2n_cli::copy_how_name;

struct FastFn
{
    struct Slot
    {
        UClass *cls = nullptr;
        UFunction *fn = nullptr;
        uint16_t parmsSz = 0;
        uint16_t retOff = 0;
        uint8_t retMask = 0;
        uint8_t retSz = 0;
        bool hasRet = false;
        uint16_t locOff = 0, rotOff = 0, swpOff = 0, telOff = 0;
        uint8_t swpBit = 0, telBit = 0;
        bool hasLoc = false, hasRot = false, hasSwp = false, hasTel = false;
    };
    Slot s[2]{};
    uint64_t gen = 0;
    uint8_t next = 0;

    enum class Mode : uint8_t
    {
        Ret = 0,
        SetRot,
        SetLoc,
        SetLocRot
    };

    const Slot *resolve(UObject *o, const wchar_t *fnName, Mode mode)
    {
        if (!o)
            return nullptr;
        UClass *c = o->GetClassPrivate();
        if (!c)
            return nullptr;
        if (gen != g_reflGen)
        {
            s[0] = {};
            s[1] = {};
            gen = g_reflGen;
            next = 0;
        }
        if (s[0].cls == c)
            return s[0].fn ? &s[0] : nullptr;
        if (s[1].cls == c)
            return s[1].fn ? &s[1] : nullptr;
        Slot &dst = s[next & 1];
        next ^= 1;
        dst = {};
        dst.cls = c;
        UFunction *f = fn_of(o, fnName);
        if (!f)
        {
            ++g_noFn;
            return nullptr;
        }
        int32_t ps = f->GetPropertiesSize();
        if (ps < 0 || ps > 0xFFFF)
            return nullptr;
        dst.fn = f;
        dst.parmsSz = (uint16_t)ps;
        auto bind_bool = [&](const wchar_t *pn, uint16_t &boff, uint8_t &wbit, bool &ok) {
            FProperty *p = prop_cache(f, pn).prop;
            if (!p)
                return;
            int off = p->GetOffset_Internal();
            if (off < 0 || off >= ps)
                return;
            if (is_bool(p))
            {
                uint8_t rm = 0;
                nola::ue::bool_prop_masks(static_cast<FBoolProperty *>(p), off, ps, boff, rm, wbit);
            }
            else
            {
                boff = (uint16_t)off;
                wbit = 1;
            }
            ok = true;
        };
        if (mode == Mode::Ret)
        {
            FProperty *rp = prop_cache(f, STR("ReturnValue")).prop;
            if (rp)
            {
                int off = rp->GetOffset_Internal();
                if (off >= 0 && off + rp->GetSize() <= ps)
                {
                    dst.hasRet = true;
                    dst.retOff = (uint16_t)off;
                    dst.retSz = (uint8_t)std::min(rp->GetSize(), 255);
                    if (is_bool(rp))
                    {
                        uint8_t wb = 0;
                        nola::ue::bool_prop_masks(static_cast<FBoolProperty *>(rp), off, ps, dst.retOff, dst.retMask,
                                                  wb);
                    }
                    else
                        dst.retMask = 0xFF;
                }
            }
        }
        else if (mode == Mode::SetRot)
        {
            FProperty *pr = prop_cache(f, STR("NewRotation")).prop;
            if (pr && pr->GetSize() == 24 && pr->GetOffset_Internal() >= 0 && pr->GetOffset_Internal() + 24 <= ps)
            {
                dst.rotOff = (uint16_t)pr->GetOffset_Internal();
                dst.hasRot = true;
            }
            bind_bool(STR("bTeleportPhysics"), dst.telOff, dst.telBit, dst.hasTel);
        }
        else
        {
            FProperty *pl = prop_cache(f, STR("NewLocation")).prop;
            if (pl && pl->GetSize() == 24 && pl->GetOffset_Internal() >= 0 && pl->GetOffset_Internal() + 24 <= ps)
            {
                dst.locOff = (uint16_t)pl->GetOffset_Internal();
                dst.hasLoc = true;
            }
            if (mode == Mode::SetLocRot)
            {
                FProperty *pr = prop_cache(f, STR("NewRotation")).prop;
                if (pr && pr->GetSize() == 24 && pr->GetOffset_Internal() >= 0 && pr->GetOffset_Internal() + 24 <= ps)
                {
                    dst.rotOff = (uint16_t)pr->GetOffset_Internal();
                    dst.hasRot = true;
                }
            }
            bind_bool(STR("bSweep"), dst.swpOff, dst.swpBit, dst.hasSwp);
            bind_bool(STR("bTeleport"), dst.telOff, dst.telBit, dst.hasTel);
        }
        return &dst;
    }

    auto call_vec(UObject *o, const wchar_t *fnName, double &x, double &y, double &z) -> bool
    {
        const Slot *sl = resolve(o, fnName, Mode::Ret);
        if (!sl || !sl->hasRet || sl->retSz != 24)
            return false;
        alignas(16) uint8_t buf[32];
        if (sl->parmsSz > sizeof(buf))
            return c_vec(o, fnName, x, y, z);
        if (sl->parmsSz > 0)
            std::memset(buf, 0, sl->parmsSz);
        if (!pe_seh(o, sl->fn, buf))
        {
            ++g_peFail;
            pe_note(sl->fn);
            return false;
        }
        const auto *q = reinterpret_cast<const double *>(buf + sl->retOff);
        x = q[0];
        y = q[1];
        z = q[2];
        return true;
    }

    auto call_bool(UObject *o, const wchar_t *fnName, bool def) -> bool
    {
        const Slot *sl = resolve(o, fnName, Mode::Ret);
        if (!sl || !sl->hasRet)
            return def;
        alignas(16) uint8_t buf[32];
        if (sl->parmsSz > sizeof(buf))
            return c_bool(o, fnName, def);
        if (sl->parmsSz > 0)
            std::memset(buf, 0, sl->parmsSz);
        if (!pe_seh(o, sl->fn, buf))
        {
            ++g_peFail;
            pe_note(sl->fn);
            return def;
        }
        return (buf[sl->retOff] & sl->retMask) != 0;
    }

    auto call_u8(UObject *o, const wchar_t *fnName, int def) -> int
    {
        const Slot *sl = resolve(o, fnName, Mode::Ret);
        if (!sl || !sl->hasRet)
            return def;
        alignas(16) uint8_t buf[32];
        if (sl->parmsSz > sizeof(buf))
        {
            Call c(o, fnName);
            if (!c.run())
                return def;
            FProperty *p = c.P(STR("ReturnValue"));
            return p ? (int)c.b[p->GetOffset_Internal()] : def;
        }
        if (sl->parmsSz > 0)
            std::memset(buf, 0, sl->parmsSz);
        if (!pe_seh(o, sl->fn, buf))
        {
            ++g_peFail;
            pe_note(sl->fn);
            return def;
        }
        return (int)buf[sl->retOff];
    }

    auto call_float(UObject *o, const wchar_t *fnName, float def) -> float
    {
        const Slot *sl = resolve(o, fnName, Mode::Ret);
        if (!sl || !sl->hasRet || sl->retSz != 4)
            return def;
        alignas(16) uint8_t buf[32];
        if (sl->parmsSz > sizeof(buf))
            return c_float(o, fnName, def);
        if (sl->parmsSz > 0)
            std::memset(buf, 0, sl->parmsSz);
        if (!pe_seh(o, sl->fn, buf))
        {
            ++g_peFail;
            pe_note(sl->fn);
            return def;
        }
        return *reinterpret_cast<const float *>(buf + sl->retOff);
    }

    auto call_obj(UObject *o, const wchar_t *fnName) -> UObject *
    {
        const Slot *sl = resolve(o, fnName, Mode::Ret);
        if (!sl || !sl->hasRet || sl->retSz != 8)
            return nullptr;
        alignas(16) uint8_t buf[32];
        if (sl->parmsSz > sizeof(buf))
            return c_obj(o, fnName);
        if (sl->parmsSz > 0)
            std::memset(buf, 0, sl->parmsSz);
        if (!pe_seh(o, sl->fn, buf))
        {
            ++g_peFail;
            pe_note(sl->fn);
            return nullptr;
        }
        return *reinterpret_cast<UObject *const *>(buf + sl->retOff);
    }

    auto call_set_rot(UObject *o, double yaw, bool teleportPhysics) -> bool
    {
        const Slot *sl = resolve(o, STR("K2_SetActorRotation"), Mode::SetRot);
        if (!sl)
            return false;
        alignas(16) uint8_t buf[32];
        if (!sl->hasRot || !sl->hasTel || sl->parmsSz > sizeof(buf))
        {
            Call c(o, STR("K2_SetActorRotation"));
            c.vec(STR("NewRotation"), 0, yaw, 0).bl(STR("bTeleportPhysics"), teleportPhysics);
            return c.run();
        }
        if (sl->parmsSz > 0)
            std::memset(buf, 0, sl->parmsSz);
        auto *q = reinterpret_cast<double *>(buf + sl->rotOff);
        q[0] = 0.0;
        q[1] = yaw;
        q[2] = 0.0;
        if (teleportPhysics)
            buf[sl->telOff] |= sl->telBit;
        if (!pe_seh(o, sl->fn, buf))
        {
            ++g_peFail;
            pe_note(sl->fn);
            return false;
        }
        return true;
    }

    auto call_set_rel_loc(UObject *o, double x, double y, double z, bool sweep, bool teleport) -> bool
    {
        const Slot *sl = resolve(o, STR("K2_SetRelativeLocation"), Mode::SetLoc);
        if (!sl)
            return false;
        alignas(16) uint8_t buf[0x200];
        if (!sl->hasLoc || !sl->hasSwp || !sl->hasTel || sl->parmsSz > sizeof(buf))
        {
            Call c(o, STR("K2_SetRelativeLocation"));
            c.vec(STR("NewLocation"), x, y, z).bl(STR("bSweep"), sweep).bl(STR("bTeleport"), teleport);
            return c.run();
        }
        if (sl->parmsSz > 0)
            std::memset(buf, 0, sl->parmsSz);
        auto *q = reinterpret_cast<double *>(buf + sl->locOff);
        q[0] = x;
        q[1] = y;
        q[2] = z;
        if (sweep)
            buf[sl->swpOff] |= sl->swpBit;
        if (teleport)
            buf[sl->telOff] |= sl->telBit;
        if (!pe_seh(o, sl->fn, buf))
        {
            ++g_peFail;
            pe_note(sl->fn);
            return false;
        }
        return true;
    }

    auto call_set_loc(UObject *o, double x, double y, double z, bool sweep, bool teleport) -> bool
    {
        const Slot *sl = resolve(o, STR("K2_SetActorLocation"), Mode::SetLoc);
        if (!sl)
            return false;
        alignas(16) uint8_t buf[0x200];
        if (!sl->hasLoc || !sl->hasSwp || !sl->hasTel || sl->parmsSz > sizeof(buf))
        {
            Call c(o, STR("K2_SetActorLocation"));
            c.vec(STR("NewLocation"), x, y, z).bl(STR("bSweep"), sweep).bl(STR("bTeleport"), teleport);
            return c.run();
        }
        if (sl->parmsSz > 0)
            std::memset(buf, 0, sl->parmsSz);
        auto *q = reinterpret_cast<double *>(buf + sl->locOff);
        q[0] = x;
        q[1] = y;
        q[2] = z;
        if (sweep)
            buf[sl->swpOff] |= sl->swpBit;
        if (teleport)
            buf[sl->telOff] |= sl->telBit;
        if (!pe_seh(o, sl->fn, buf))
        {
            ++g_peFail;
            pe_note(sl->fn);
            return false;
        }
        return true;
    }

    auto call_set_loc_rot(UObject *o, double x, double y, double z, double yaw, bool sweep, bool teleport) -> bool
    {
        const Slot *sl = resolve(o, STR("K2_SetActorLocationAndRotation"), Mode::SetLocRot);
        if (!sl)
            return false;
        alignas(16) uint8_t buf[0x200];
        if (!sl->hasLoc || !sl->hasRot || !sl->hasSwp || !sl->hasTel || sl->parmsSz > sizeof(buf))
        {
            Call c(o, STR("K2_SetActorLocationAndRotation"));
            c.vec(STR("NewLocation"), x, y, z)
                .vec(STR("NewRotation"), 0, yaw, 0)
                .bl(STR("bSweep"), sweep)
                .bl(STR("bTeleport"), teleport);
            return c.run();
        }
        if (sl->parmsSz > 0)
            std::memset(buf, 0, sl->parmsSz);
        auto *ql = reinterpret_cast<double *>(buf + sl->locOff);
        ql[0] = x;
        ql[1] = y;
        ql[2] = z;
        auto *qr = reinterpret_cast<double *>(buf + sl->rotOff);
        qr[0] = 0.0;
        qr[1] = yaw;
        qr[2] = 0.0;
        if (sweep)
            buf[sl->swpOff] |= sl->swpBit;
        if (teleport)
            buf[sl->telOff] |= sl->telBit;
        if (!pe_seh(o, sl->fn, buf))
        {
            ++g_peFail;
            pe_note(sl->fn);
            return false;
        }
        return true;
    }
};

struct FastProp
{
    struct Slot
    {
        UClass *cls = nullptr;
        int off = -1;
        int sz = 0;
        uint16_t boolByteOff = 0;
        uint8_t boolMask = 0xFF;
        bool hasBool = false;
    };
    Slot s[2]{};
    uint64_t gen = 0;
    uint8_t next = 0;

    const Slot *resolve(UObject *o, const wchar_t *name, bool wantBool)
    {
        if (!o)
            return nullptr;
        UClass *c = o->GetClassPrivate();
        if (!c)
            return nullptr;
        if (gen != g_reflGen)
        {
            s[0] = {};
            s[1] = {};
            gen = g_reflGen;
            next = 0;
        }
        if (s[0].cls == c)
            return &s[0];
        if (s[1].cls == c)
            return &s[1];
        Slot &dst = s[next & 1];
        next ^= 1;
        dst = {};
        dst.cls = c;
        if (wantBool)
        {
            FProperty *p = class_prop(o, name).prop;
            if (p)
            {
                dst.off = p->GetOffset_Internal();
                dst.sz = p->GetSize();
                if (dst.off >= 0 && dst.off <= 0xFFFF)
                {
                    dst.hasBool = true;
                    if (is_bool(p))
                    {
                        uint8_t wb = 0;
                        nola::ue::bool_prop_masks(static_cast<FBoolProperty *>(p), dst.off, 0, dst.boolByteOff,
                                                  dst.boolMask, wb);
                    }
                    else
                    {
                        dst.boolByteOff = (uint16_t)dst.off;
                        dst.boolMask = 0xFF;
                    }
                }
            }
        }
        else
        {
            dst.off = off_of(o, name);
        }
        return &dst;
    }

    auto off(UObject *o, const wchar_t *name) -> int
    {
        const Slot *sl = resolve(o, name, false);
        return sl ? sl->off : -1;
    }

    auto obj(UObject *o, const wchar_t *name) -> UObject *
    {
        const Slot *sl = resolve(o, name, false);
        return (sl && sl->off >= 0) ? rd_p_seh(reinterpret_cast<const uint8_t *>(o) + sl->off) : nullptr;
    }

    auto bl(UObject *o, const wchar_t *name, bool def) -> bool
    {
        const Slot *sl = resolve(o, name, true);
        if (!sl || !sl->hasBool)
            return def;
        int v = rd_u8_seh(reinterpret_cast<const uint8_t *>(o) + sl->boolByteOff);
        return v >= 0 ? ((v & sl->boolMask) != 0) : def;
    }
};

struct NCls
{
    std::wstring cls;
    bool mut = false;
    std::wstring sid;
    double hpmax = 0;
    s2ngait::Spd spd;
    bool invis = false;
    bool dyn = false;
    bool phantom = false;
};

struct VRow
{
    double x, y, z;
    std::string kind;
    std::string sid;
};

struct VPos
{
    UObject *o;
    double x, y, z;
};

struct AddrRef
{
    uintptr_t addr = 0;
    bool real = false;
    WRef r;
    auto get(uint64_t a) -> UObject *
    {
        auto p = static_cast<uintptr_t>(a);
        if (p != addr)
        {
            addr = p;
            real = false;
            r.reset();
            if (p && is_real_fast(reinterpret_cast<void *>(p)))
            {
                real = true;
                r.set(reinterpret_cast<UObject *>(p));
            }
        }
        else if (p && (!real || !r.get()))
        {
            real = false;
            r.reset();
            if (is_real_fast(reinterpret_cast<void *>(p)))
            {
                real = true;
                r.set(reinterpret_cast<UObject *>(p));
            }
        }
        return real ? r.get() : nullptr;
    }
};

constexpr double kQgWait = 3.0;

constexpr uint32_t kHostZombie = 1u << 14;

constexpr uint32_t kHostZombFake = 1u << 15;

constexpr uint32_t kHostSeat = 1u << 29;

constexpr uint32_t kHostTalkable = s2nat::kHostTalkable;

struct AnimSt
{
    int inCombat = -1, hasW = -1, ls = -1, hitPart = -1;
    float hitDir = 0, hitV = 0;
};

using GenSidFn = uint32_t (*)(void *, const wchar_t *, char);

using GenResizeFn = void (*)(uintptr_t, int);

using GenPickFn = void (*)(uintptr_t, uint32_t *);

using GenRedressFn = void (*)(void *, uint32_t *);

struct LegH
{
    int n = 0, b[6] = {};
    std::vector<double> v;
    void add(double r)
    {
        ++n;
        v.push_back(r);
        ++b[r < 0.1 ? 0 : r < 0.3 ? 1 : r < 0.6 ? 2 : r < 1.0 ? 3 : r < 2.0 ? 4 : 5];
    }
    double med()
    {
        if (v.empty())
            return -1;
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    }
    std::string text(const char *tag)
    {
        char b2[200];
        snprintf(b2, sizeof b2, "%s_n=%d %s_med=%.2f %s_b=%d,%d,%d,%d,%d,%d", tag, n, tag, med(), tag, b[0], b[1], b[2],
                 b[3], b[4], b[5]);
        return b2;
    }
    void clear()
    {
        n = 0;
        std::fill(std::begin(b), std::end(b), 0);
        v.clear();
    }
};

struct HSel
{
    WRef r;
    int32_t uid = 0, pid = 0;
    std::string nm;
    double hh = 88;
    double hhAt = -100;
    bool hhCrouch = false;
    double px = 0, py = 0, pt = -1, vx = 0, vy = 0;
    bool dead = false, fd = false, zombFake = false;
    double deadAt = 0;
    std::string look;
    uint32_t lk = 0;
    double lookAt = -100;
    UObject *wMesh = nullptr;
    UObject *wCls = nullptr;
    int lookSent = 0;
    int lookSentV[s2nmc::kViews] = {};
    int own = -1;
    double d2 = 0;
    bool vend = false, fixed = false, hid = false;
    bool talkable = false;
    double talkAt = -100;
    struct HMon
    {
        UObject *m = nullptr;
        int seq = 0;
        float pos = 0;
        std::string path;
        double at = -100;
        float rate = 1.f;
        bool loopHold = false;
        std::string nx;
        UObject *om = nullptr;
        float opos = 0;
        std::string opath;
        float orate = 1.f;
        std::string onx;
    } mon[2];
    int hitN = 0, hitPart = -1;
    float hitDir = 0, hitV = 0;
    struct HShot
    {
        int seq = 0;
        int64_t ms = 0;
        int sx = 0, sy = 0, sz = 0, f = 0, n = 0;
        int d[36] = {};
    };
    std::vector<HShot> shots;
    int shSeq = 0;
    int ci = -1;
    bool mut = false;
    bool phantom = false;
    int nsidTries = 0;
    double nsidAt = -100;
    bool abNew = false;
    // The montage object changed to a new one this tick (a cast, not a section or rate bump).
    bool abMont = false;
    double abLogAt = -100;
    s2nwpn::HostEqFilter eqf;
    int eqHeldN = 0;
    std::string sid;
    std::string nsid;
    std::string qg;
    float og0 = -1;
    int ov0 = -1;
    WRef ovMesh;
    LegSt lg;
    double prAt = -100;
    int prN = 0;
    float maxHp = 0.f;
    double maxHpAt = -100;
    int8_t hasPelvis = -1;
    double deadPrevAt = -1.0, deadPrevX = 0, deadPrevY = 0, deadPrevZ = 0, deadSpd = 0;
};

struct HostSt
{
    std::unordered_map<UObject *, HSel> sel;
    std::unordered_map<int32_t, UObject *> byUid;
    std::vector<UObject *> order;
    int viewPid[s2nmc::kViews] = {-1, -1, -1, -1};
    int lookRereadLeft = 0;
    double listAt = -100, lookRR = 0;
    size_t rr = 0, mrr = 0;
    AddrRef me, pup, tgt;
    uintptr_t meAddr = 0;
    int32_t meIdx = -1;
    FName meNm{};
    double at = 0;
    int snaps = 0, sent = 0, looks = 0, nall = 0;
    size_t bytes = 0;
    double ms = 0, msmax = 0;
    std::unordered_set<UObject *> vend;
    // Recent summon casts (a mutant starting its summon montage): same-class
    // actors that first appear near one shortly after are its clones.
    struct SummonEv
    {
        double at = 0, x = 0, y = 0;
        int ci = -1;
        UObject *caster = nullptr;
        int32_t casterUid = 0;
    };
    std::vector<SummonEv> summons;
    // Ability casts aimed at a remote player's stand-in, queued per view for the "NA" tag.
    s2n_abil::Outbox abOut[s2nmc::kViews];
    s2n_abil::RateGate abRate;
    int phantomN = 0;
    int vendRows = 0, nFixed = 0, nRand = 0, nVend = 0;
    int combat = 0, monts = 0, montDyn = 0, hits = 0, mRe = 0;
    size_t mBytes = 0;
    int nMut = 0, nMutSent = 0, offOn = 0, offBack = 0;
    std::string nu;
    bool nuDue = false;
    int nNu = 0, nuSent = 0;
    bool mc = false;
    s2nmc::ViewSt vs[s2nmc::kViews];
    std::vector<UObject *> ordV[s2nmc::kViews];
    std::unordered_set<uintptr_t> perPrev[s2nmc::kViews];
    std::string nuV[s2nmc::kViews];
    bool nuDueV[s2nmc::kViews] = {};
    std::string outV[s2nmc::kViews];
    AddrRef plPup[s2nmc::kViews], plTgt[s2nmc::kViews];
    int nPl = 0, nPlMax = 0, nUnion = 0, mcSnaps = 0;
    int mcN[s2nmc::kViews] = {};
    size_t mcBytes[s2nmc::kViews] = {}, mcMax[s2nmc::kViews] = {};
    struct QgC
    {
        int32_t uid = 0;
        std::string qg;
        double at = 0;
    };
    std::unordered_map<UObject *, QgC> qgc;
    s2nmc::FreshDead fd;
    double fdX = 0, fdY = 0;
    bool fdHas = false;
    double qgcAt = 0;
    int nQgRows = 0, nQgNu = 0;
    double nr = 0, rR = 0, rK = 0, rLog = -1;
    int rSrc = 0, rSrcLog = -1;
    double lastGoodR = 0;
    uint32_t joinWakeEpoch = 0;
};

constexpr uint32_t kHostHid = 1u << 23;

constexpr double kL1ReviveHold = 2.0;

constexpr double kL1ZombieReviveHold = 0.25;

constexpr int kCbProp = 1 << 21, kCbPropOk = 1 << 22;

struct ActorKey
{
    uint32_t uid = 0;
    uint32_t actorGen = 0;
    uint64_t maskGen = 0;
    bool operator==(const ActorKey &o) const noexcept
    {
        return uid == o.uid && actorGen == o.actorGen && maskGen == o.maskGen;
    }
};

struct ActorKeyHash
{
    size_t operator()(const ActorKey &k) const noexcept
    {
        size_t h = std::hash<uint32_t>{}(k.uid);
        h ^= std::hash<uint32_t>{}(k.actorGen) + 0x9e3779b9 + (h << 6) + (h >> 2);
        h ^= std::hash<uint64_t>{}(k.maskGen) + 0x9e3779b9 + (h << 6) + (h >> 2);
        return h;
    }
};

struct Grave
{
    WRef r;
    int32_t luid = 0;
    int32_t hostUid = 0;
    uint32_t actorGen = 0;
    double at = 0;
    int step = 0;
    bool spawned = false;
};

struct Pend
{
    int32_t key = 0;
    int32_t uid = 0;
    uint32_t actorGen = 0;
    double x = 0, y = 0, z = 0, at = 0;
    int ci = -1;
    bool isCopy = false;
    bool isVendNpc = false;
    // Native corpse the swap gate refused because it lies away from the host
    // death spot; hidden once the dead copy actually exists.
    WRef refusedNative;
    std::unordered_set<UObject *> before;
};

struct IdxE
{
    FName nm;
    int32_t uid = 0, pid = 0;
    uint32_t actorGen = 0;
    int ci = -1;
    double seen = 0;
    std::string qg;
    std::string nsid;
    double qgAt = -100;
    int qgN = 0;
};

struct CliSt
{
    std::unordered_map<int32_t, Ent> E;
    std::vector<Grave> graves;
    bool pending = false;
    Pend pend;
    double idxAt = -100;
    std::unordered_map<UObject *, IdxE> idx;
    std::unordered_map<int32_t, UObject *> byUid;
    std::unordered_map<int32_t, std::vector<UObject *>> byUidAll;
    std::unordered_map<int32_t, uint32_t> byUidGen;
    nola::StrMap<UObject *> byQg;
    nola::StrMap<std::vector<UObject *>> byNsid;
    nola::StrMap<std::pair<int32_t, uint32_t>> rowQg;
    nola::StrMap<double> hq;
    int fdRows = 0;
    int qgAdopt = 0, qgAdoptW = 0, qgRowsRx = 0, qgTwin = 0, qgListed = 0, qgPendSkip = 0, qgWait = 0, qgKeep = 0;
    std::unordered_set<UObject *> idxList;
    std::string lastNN, lastNL;
    int nnGen = 0;
    bool nnFull = false;
    bool nnPartial = false;
    std::unordered_set<int32_t> despawned;
    double hostR = 0;
    int hpScale = 100;
    AddrRef me, pup, tgt;
    uintptr_t meAddr = 0;
    int32_t meIdx = -1;
    FName meNm{};
    int myPid = -1;
    std::vector<std::pair<int, uint64_t>> plA;
    AddrRef plR[8];
    std::vector<std::pair<int, UObject *>> pl;
    std::unordered_set<UObject *> plSet;
    uint32_t plGen = 0;
    std::unordered_set<uintptr_t> own;
    s2n_l1::RelMap rel;
    uint32_t relGen = 1;
    struct Twin
    {
        WRef r;
        int32_t uid = 0;
        uint32_t actorGen = 0;
        double at = 0;
        double holdAt = -100;
        std::string qg;
    };
    std::unordered_map<uintptr_t, Twin> twin;
    double twinAt = -100;
    std::unordered_set<uint64_t> pkLogged;
    std::unordered_map<int32_t, double> hu;
    double nuAt = -100;
    s2nmc::LostSeen lostSeen;
    int nuRx = 0;
    int parkIn = 0, parkBack = 0, parkOut = 0, twinIn = 0, twinBack = 0, twinOut = 0, dupSpawn = 0, pendWorld = 0,
        swapReal = 0, dupW = 0, swapW = 0, pkDeadW = 0, pkRefW = 0, pkWaitW = 0, parkHold = 0, parkHoldFail = 0,
        lookStop = 0, lookStopFail = 0, lookSkip = 0, lookNoop = 0;
    double at = 0;
    int orders = 0, tele = 0, takes = 0, adopt = 0, spawns = 0, copySpawn = 0, spawnFail = 0, kills = 0, removed = 0,
        errs = 0, errN = 0, ordFail = 0, looksApplied = 0;
    double errSum = 0, errMax = 0;
    s2n_cli::DriftTop drift;
    int hMov[41] = {}, hStill[41] = {};
    long long hidRel = 0;
    int staleDead = 0, hideSweep = 0, hideSweepMiss = 0, unhideSweep = 0, vendPromoted = 0, refusedHidden = 0;
    std::unordered_map<int32_t, WRef> hidLocal;
    double mvSum = 0, stSum = 0;
    int mvN = 0, stN = 0, gaitN[6] = {}, keepOrd = 0;
    std::string lastErr;
    int noLook = 0;
    bool stLogged = false;
    double inertAt = -100;
    double offWin = 1e9, offMin = 1e9, offAt = 0;
    s2n_cli::ClockFallback clockFb{};
    bool sameClock = true, hasStamp = false;
    int clockMode = 0; // 0=same-clock wall, 1=rolling-min wall, 2=sentinel (#CK/#CR)
    int ageH[101] = {}, ageN = 0, latH[31] = {}, latN = 0, latCap = 0, ratN = 0, nudges = 0, vendPause = 0,
        fixedWait = 0, corpseCap = 0;
    double ageSum = 0, ageMax = 0, latSum = 0, latMax = 0, ratSum = 0;
    std::unordered_set<UObject *> vend;
    double vendAt = -100;
    int vendRows = 0;
    int cN = 0, cIn = 0, cW = 0, cEq = 0, cLs = 0, eqSet = 0, eqFail = 0, shOff = 0, lsSet = 0, lsFail = 0, wound = 0,
        knock = 0, hits = 0;
    int mPlay = 0, mFail = 0, mMiss = 0, mDyn = 0, mStop = 0, faceN = 0, faceFix = 0, spdSet = 0, holds = 0, nudgeS = 0;
    double faceSum = 0;
    int keptFull = 0, keptSoft = 0, keptTalk = 0, keptRel = 0, keptProto = 0, noSid = 0;
    int snapDefer = 0, snapNow = 0, mGate = 0, mGateStop = 0, aiOn = 0, thrN = 0, thrOn = 0, relaxN = 0, cLook = 0,
        nudgeCap = 0;
    int frcW = 0, frcKept = 0, frcLost = 0, thrKept = 0, thrLost = 0, thrNoS = 0, frcN = 0, atkShoot = 0, atkN = 0,
        cInC = 0, cliN = 0;
    double frcUs = 0, cliMs = 0, cliMax = 0;
    int mutLook = 0;
    int gbUp = 0, gbDn = 0, faceSkip = 0, lookDefer = 0, mLoadDefer = 0, mGateKeep = 0, idxN = 0, mwsN = 0, mwsRw = 0,
        rgN[6] = {};
    double rgS[6] = {}, rgV[6] = {}, mwsPrev = 0;
    int lookLeft = 0, mLoadLeft = 0, ldLeft = 0;
    int lookWait = 0, lookLoads = 0;
    UObject *talkTo = nullptr;
    int dAgeH[101] = {}, dAgeN = 0, mAsyncWait = 0, viaBr = 0, viaT = 0;
    double dAgeSum = 0, dAgeMax = 0;
    std::unordered_map<int32_t, s2nmc::HotDead> hotDead;
    double hotAt = -1;
    bool hotTaken = false;
    // One death visual per host UID: set when the local copy is killed (or
    // the corpse is remade), cleared when the host reports the UID alive
    // again. natfd must not spawn a second copy while it is set.
    std::unordered_map<ActorKey, double, ActorKeyHash> deadMask;
    uint64_t maskGen = 0;
    int fdSkipDead = 0;
    int hotBack = 0, hotDrop = 0, hotBad = 0, deadUp = 0, deadFlat = 0, deadNoRag = 0, deadNear = 0, deadExtra = 0,
        garbRej = 0, deadRemade = 0;
    int deadRagKick = 0, deadRagKickOk = 0, dupStaleHidSup = 0;
    std::unordered_set<uintptr_t> noAdoptAddr;
    std::unordered_set<int32_t> noAdoptUid;
    int rmModeSet = 0, rmModeRest = 0, rmEscKick = 0, rmEscCopy = 0;
    int flOk = 0, flMiss = 0, flRej = 0, pkSpW = 0;
    double flMaxDz = 0;
    double lookTickUs = 0;
    int lookTickUsed = 0, lookTickGen = 0, lookBudgetExtra = 0, combatEarlyUnhide = 0;
    double pendScanAt = -100;
    int pendFastN = 0;
    double pendFastSum = 0, pendFastMax = 0;
    double deadDistMax = 0;
    double deadScanAt = -100;
    int32_t copyPid = 0;
    std::unordered_map<uintptr_t, std::string> nameByActor;
    double lastMeX = 0, lastMeY = 0;
    bool hasLastMe = false;
    double tpSettleUntil = -100;
    // Every live prompt widget instance (the game keeps more than one HUD tree).
    std::vector<WRef> ivList;
    UObject *ivTgt = nullptr;
    std::string ivName;
    double ivNameAt = -100, ivScanAt = -100;
    struct PendOrph
    {
        double x = 0, y = 0, until = 0;
        std::unordered_set<UObject *> before;
    };
    std::vector<PendOrph> pendOrphs;
    double pendOrphScanAt = -100;
    // Host actor-identity churn, per uid (survives entry teardown, which is
    // exactly what the lost path does between two re-listings).
    struct ReidRec
    {
        std::string nm;
        double at = -1000, seen = -1000;
        int n = 0;
    };
    std::unordered_map<int32_t, ReidRec> reid;
    double reidPruneAt = -100;
    int reidSoft = 0, churnPark = 0, churnParkLog = 0, ambientLog = 0;
};

constexpr uint32_t kNoAtk = 0xFFFFFFFEu;

using DRaw = s2n_nd::DRaw;

constexpr int kCpCap = 512;

constexpr int kDetRing = 4;

struct CpRow
{
    uintptr_t e = 0;
    uint32_t id = 0;
    int32_t u = 0;
    int32_t g = 0;
    uintptr_t a = 0;
    int32_t sp = 0;
    int32_t hc = 0;
    uintptr_t xh = 0;
    uintptr_t xm = 0;
    uintptr_t cmc = 0;
    float vx = 0.f;
    float vy = 0.f;
    float vz = 0.f;
    float hpMax = 0.f;
};

struct CpPtrIdx
{
    uintptr_t p = 0;
    uint16_t idx = 0;
};

struct CpSnap
{
    int32_t n = 0;
    int32_t tbN = 0;
    ULONGLONG at = 0;
    CpRow rows[kCpCap];
    CpPtrIdx tb[kCpCap * 2];
};

using PrmFn = float (*)(uintptr_t, uint8_t);

struct NwSnap
{
    int32_t n = 0;
    ULONGLONG at = 0;
    uintptr_t cmc[kCpCap];
};

constexpr int kFfN = 16;

struct FfRow
{
    uintptr_t e = 0;
    uint32_t id = 0;
    int32_t view = 0;
    int32_t pid = 0;
    int32_t puppet = 0;
};

struct FfSnap
{
    int32_t n = 0;
    int32_t ffOn = 0;
    int32_t ffLive = 0;
    ULONGLONG at = 0;
    FfRow rows[kFfN];
};

struct FRaw
{
    int view = 0, pid = 0, puppet = 0;
    DRaw r{};
};

struct MRaw
{
    int32_t uid = 0;
    DRaw r{};
};

struct SRaw
{
    uint32_t atk = 0;
    float dmg = 0;
    uint8_t ty = 0, src = 0;
    int64_t ms = 0;
};

using LookReqFn = void (*)(void *, uint8_t *);

using InvApplyFn = void (*)(void *);

constexpr uintptr_t kIdleNonCoverVtRva = 0x8e727c0;

struct CoverCb
{
    uint8_t *cb = nullptr;
    uintptr_t vtRva = 0;
    bool back = false;
};

extern CliSt K;
extern CpSnap g_cpRing[kDetRing];
extern FfSnap g_ffRing[kDetRing];
extern GenRedressFn g_genRedress;
extern GenResizeFn g_genResize;
extern GenSidFn g_genSid;
extern HostSt H;
extern InvApplyFn g_iaFn;
extern LookReqFn g_lkFn;
extern NwSnap g_nwRing[kDetRing];
extern PrmFn g_luPrm;
extern s2n_nd::State g_dd;
extern std::vector<FRaw> g_ffQ;
extern std::vector<MRaw> g_mdQ;
extern std::vector<NCls> g_cls;
extern std::vector<SRaw> g_dsQ;

auto anim_state(UObject *ai, AnimSt &s) -> bool;
auto cover_probe(UObject *a, uint8_t *S) -> CoverCb;
auto dd_apply_seh(uint8_t *actor, const DRaw *a, uint32_t atk = kNoAtk) -> int;
auto vend_pick(const std::vector<VPos> &live, const std::vector<s2nmc::Pt> &cs, double R,
               std::unordered_set<UObject *> &out) -> int;
auto vend_table() -> const std::vector<VRow> &;
} // namespace s2nat_impl
