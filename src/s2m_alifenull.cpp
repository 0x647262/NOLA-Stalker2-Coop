#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <string>

#include <polyhook2/Detour/x64Detour.hpp>
#include "nola_seh.h"
#include "nola_time.h"
#include "s2x_hot.h"
#include "s2x.h"
#include "s2x_extern.h"

namespace
{
uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

const uintptr_t kAlifeRad = 0x236663a;
const uintptr_t kAlifeChk = 0x2410880;
const uintptr_t kAlifeChk2 = 0x241064a;
const uintptr_t kAlifeTick = 0x221dae6;
const uintptr_t kAlifeBones = 0x0a5864;
const uint32_t *g_playerUidPtr = nullptr;

using AlifeRadFn = void *(__fastcall *)(void *, uint8_t *);
using AlifeChkFn = uint64_t(__fastcall *)(uint8_t *, uint32_t);
using AlifeChk2Fn = uint64_t(__fastcall *)(uint8_t *, void *);
using AlifeTickFn = void(__fastcall *)(uint8_t *, float);
using AlifeBonesFn = void(__fastcall *)(void *, void *, void *, void *);

uint64_t g_arTramp = 0, g_acTramp = 0, g_ac2Tramp = 0, g_atTramp = 0, g_abTramp = 0;
PLH::x64Detour *g_arDet = nullptr;
PLH::x64Detour *g_acDet = nullptr;
PLH::x64Detour *g_ac2Det = nullptr;
PLH::x64Detour *g_atDet = nullptr;
PLH::x64Detour *g_abDet = nullptr;
bool g_alifeTried = false;
volatile LONG g_alifeOn = 1;
volatile LONG64 g_alifeSaved = 0;
volatile LONG64 g_alife98Saved = 0;
volatile LONG64 g_alifeTickSaved = 0;
volatile LONG64 g_alifeBonesSaved = 0;

bool ai_beh_null_disarm_seh(uint8_t *unit, uint32_t &uid)
{
    uid = 0;
    if (!unit)
        return false;
    __try
    {
        uint8_t *ai = *reinterpret_cast<uint8_t *volatile *>(unit + 0x660);
        if (reinterpret_cast<uintptr_t>(ai) < 0x10000)
            return false;
        void *beh = *reinterpret_cast<void *volatile *>(ai + 0x38);
        if (beh != nullptr)
            return false;
        uid = *reinterpret_cast<uint32_t volatile *>(unit + 0x10) & 0x7ffffffu;
        // Permanently detach the broken AI struct whose +0x38 behavior was never initialized
        // (0x8483fe is the sole initializer, called only inside FUnitModel ctor 0x846476).
        // All 81 inlined callers check [unit+0x660]!=null before reading [[unit+0x660]+0x38]+0x154.
        *reinterpret_cast<void *volatile *>(unit + 0x660) = nullptr;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool unit_bad98_seh(uint8_t *unit, uint32_t &uid, uint8_t &state)
{
    uid = 0;
    state = 0;
    if (!unit)
        return false;
    __try
    {
        void *p98 = *reinterpret_cast<void *volatile *>(unit + 0x98);
        if (reinterpret_cast<uintptr_t>(p98) >= 0x10000)
            return false;
        uid = *reinterpret_cast<uint32_t volatile *>(unit + 0x10) & 0x7ffffffu;
        state = *reinterpret_cast<uint8_t volatile *>(unit + 0x1d0);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool unit_bad_tick_seh(uint8_t *unit, uint32_t &uid, uint8_t &state, uintptr_t &p98, uintptr_t &p698)
{
    uid = 0;
    state = 0;
    p98 = 0;
    p698 = 0;
    if (!unit)
        return false;
    __try
    {
        p98 = reinterpret_cast<uintptr_t>(*reinterpret_cast<void *volatile *>(unit + 0x98));
        p698 = reinterpret_cast<uintptr_t>(*reinterpret_cast<void *volatile *>(unit + 0x698));
        uint32_t rawId = *reinterpret_cast<uint32_t volatile *>(unit + 0x10);
        bool isPlayer = g_playerUidPtr && rawId == *static_cast<const volatile uint32_t *>(g_playerUidPtr);
        if (p98 >= 0x10000 && (isPlayer || p698 >= 0x10000))
            return false;
        uid = rawId & 0x7ffffffu;
        state = *reinterpret_cast<uint8_t volatile *>(unit + 0x1d0);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool disarm_unit(void *unit, const char *site)
{
    if (!g_alifeOn || !unit)
        return false;
    uint32_t uid = 0;
    if (!ai_beh_null_disarm_seh(reinterpret_cast<uint8_t *>(unit), uid))
        return false;
    LONG64 n = InterlockedIncrement64(&g_alifeSaved);
    if (n <= 10 || (n & (n - 1)) == 0)
        x0::logf(x0::LogLevel::Warn, "alifenull.disarm uid=%u site=%s n=%lld%s", uid, site, (long long)n,
                 nola::time::st(x0::wall_ms()).c_str());
    return true;
}

bool check_bad98(void *unit, const char *site, uint8_t *stateOut = nullptr)
{
    if (!g_alifeOn || !unit)
        return false;
    uint32_t uid = 0;
    uint8_t st = 0;
    if (!unit_bad98_seh(reinterpret_cast<uint8_t *>(unit), uid, st))
        return false;
    if (stateOut)
        *stateOut = st;
    LONG64 n = InterlockedIncrement64(&g_alife98Saved);
    if (n <= 10 || (n & (n - 1)) == 0)
        x0::logf(x0::LogLevel::Warn, "alifenull.bad98 uid=%u site=%s state=%u n=%lld%s", uid, site, (unsigned)st,
                 (long long)n, nola::time::st(x0::wall_ms()).c_str());
    return true;
}

void *__fastcall alife_rad_detour(void *out, uint8_t *unit)
{
    disarm_unit(unit, "0x236663a");
    return reinterpret_cast<AlifeRadFn>(g_arTramp)(out, unit);
}

uint64_t __fastcall alife_chk_detour(uint8_t *unit, uint32_t edx)
{
    disarm_unit(unit, "0x2410880");
    uint8_t st = 0;
    if (check_bad98(unit, "0x2410880", &st))
        return st;
    return reinterpret_cast<AlifeChkFn>(g_acTramp)(unit, edx);
}

uint64_t __fastcall alife_chk2_detour(uint8_t *unit, void *arg2)
{
    disarm_unit(unit, "0x241064a");
    if (check_bad98(unit, "0x241064a"))
        return 0;
    return reinterpret_cast<AlifeChk2Fn>(g_ac2Tramp)(unit, arg2);
}

void __fastcall alife_tick_detour(uint8_t *unit, float dt)
{
    disarm_unit(unit, "0x221dae6");
    if (g_alifeOn && unit)
    {
        uint32_t uid = 0;
        uint8_t st = 0;
        uintptr_t p98 = 0, p698 = 0;
        if (unit_bad_tick_seh(unit, uid, st, p98, p698))
        {
            LONG64 n = InterlockedIncrement64(&g_alifeTickSaved);
            if (n <= 10 || (n & (n - 1)) == 0)
                x0::logf(x0::LogLevel::Warn,
                         "alifenull.skip_tick uid=%u site=0x221dae6 state=%u p98=0x%llx p698=0x%llx n=%lld%s", uid,
                         (unsigned)st, (unsigned long long)p98, (unsigned long long)p698, (long long)n,
                         nola::time::st(x0::wall_ms()).c_str());
            return;
        }
    }
    reinterpret_cast<AlifeTickFn>(g_atTramp)(unit, dt);
}

bool bones_bad_seh(const void *srcArr, const void *dstArr, int32_t &srcNum, int32_t &dstNum, uintptr_t &srcData,
                   uintptr_t &dstData)
{
    srcNum = 0;
    dstNum = 0;
    srcData = 0;
    dstData = 0;
    if (reinterpret_cast<uintptr_t>(srcArr) < 0x10000 || reinterpret_cast<uintptr_t>(dstArr) < 0x10000)
        return true;
    __try
    {
        const uint8_t *s = reinterpret_cast<const uint8_t *>(srcArr);
        const uint8_t *d = reinterpret_cast<const uint8_t *>(dstArr);
        srcNum = *reinterpret_cast<const volatile int32_t *>(s + 8);
        if (srcNum <= 0)
            return false;
        srcData = reinterpret_cast<uintptr_t>(*reinterpret_cast<void *const volatile *>(s));
        dstData = reinterpret_cast<uintptr_t>(*reinterpret_cast<void *const volatile *>(d));
        dstNum = *reinterpret_cast<const volatile int32_t *>(d + 8);
        return srcData < 0x10000 || dstData < 0x10000 || dstNum < srcNum;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return true;
    }
}

void __fastcall alife_bones_detour(void *asset, void *srcArr, void *reqBones, void *dstArr)
{
    if (g_alifeOn)
    {
        int32_t srcNum = 0, dstNum = 0;
        uintptr_t srcData = 0, dstData = 0;
        if (bones_bad_seh(srcArr, dstArr, srcNum, dstNum, srcData, dstData))
        {
            LONG64 n = InterlockedIncrement64(&g_alifeBonesSaved);
            if (n <= 10 || (n & (n - 1)) == 0)
                x0::logf(x0::LogLevel::Warn,
                         "alifenull.skip_bones site=0x0a5864 src_n=%d dst_n=%d src=0x%llx dst=0x%llx n=%lld%s",
                         (int)srcNum, (int)dstNum, (unsigned long long)srcData, (unsigned long long)dstData,
                         (long long)n, nola::time::st(x0::wall_ms()).c_str());
            return;
        }
    }
    reinterpret_cast<AlifeBonesFn>(g_abTramp)(asset, srcArr, reqBones, dstArr);
}

void install_alife_guard()
{
    InterlockedExchange(&g_alifeOn, x0::fi("alifenull", 1) == 1 ? 1 : 0);
    if (g_alifeTried)
        return;
    g_alifeTried = true;
    uint8_t *b = exe();
    static const uint8_t kArPro[] = {0x56, 0x57, 0x48, 0x83, 0xec, 0x28, 0x48, 0x89, 0xd7, 0x48,
                                     0x89, 0xce, 0x0f, 0x57, 0xc0, 0x0f, 0x11, 0x41, 0x04};
    static const uint8_t kArSite[] = {0x48, 0x8b, 0x87, 0x60, 0x06, 0x00, 0x00, 0x48, 0x85,
                                      0xc0, 0x0f, 0x84, 0x8b, 0x00, 0x00, 0x00, 0x48, 0x8b,
                                      0x40, 0x38, 0x80, 0xb8, 0x54, 0x01, 0x00, 0x00, 0x00};
    static const uint8_t kAcPro[] = {0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83,
                                     0xec, 0x30, 0x89, 0xd3, 0x48, 0x89, 0xce};
    static const uint8_t kAcSite[] = {0x48, 0x8b, 0x81, 0x60, 0x06, 0x00, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x0d,
                                      0x48, 0x8b, 0x40, 0x38, 0x80, 0xb8, 0x54, 0x01, 0x00, 0x00, 0x00};
    static const uint8_t kAc2Pro[] = {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0x8b, 0x49, 0x10, 0x3b, 0x0d};
    static const uint8_t kAc2Site[] = {0x4c, 0x8b, 0x86, 0x60, 0x06, 0x00, 0x00, 0x4d, 0x85, 0xc0,
                                       0x0f, 0x84, 0x4e, 0xff, 0xff, 0xff, 0x4d, 0x8b, 0x40, 0x38,
                                       0x41, 0x80, 0xb8, 0x54, 0x01, 0x00, 0x00, 0x00};
    static const uint8_t kAtPro[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x55,
                                     0x53, 0x48, 0x81, 0xec, 0xb0, 0x00, 0x00, 0x00};
    static const uint8_t kAtPlHead[] = {0x8b, 0x46, 0x10, 0x3b, 0x05};
    static const uint8_t kAtPlJe[] = {0x74, 0x0f};
    static const uint8_t kAtSite[] = {0x48, 0x8b, 0x8e, 0x98, 0x06, 0x00, 0x00, 0x0f,
                                      0x28, 0xce, 0xe8, 0x8d, 0x08, 0x00, 0x00};
    static const uint8_t kAbPro[] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48,
                                     0x83, 0xec, 0x40, 0x83, 0x7a, 0x08, 0x00};
    if (eq_seh(b + kAlifeRad, kArPro, sizeof kArPro) && eq_seh(b + kAlifeRad + 0x87, kArSite, sizeof kArSite))
    {
        g_arDet = new x0::hot::Detour((uint64_t)(b + kAlifeRad), (uint64_t)&alife_rad_detour, &g_arTramp);
        if (!g_arDet->hook())
        {
            delete g_arDet;
            g_arDet = nullptr;
            g_arTramp = 0;
        }
    }
    if (eq_seh(b + kAlifeChk, kAcPro, sizeof kAcPro) && eq_seh(b + kAlifeChk + 0x1e, kAcSite, sizeof kAcSite))
    {
        g_acDet = new x0::hot::Detour((uint64_t)(b + kAlifeChk), (uint64_t)&alife_chk_detour, &g_acTramp);
        if (!g_acDet->hook())
        {
            delete g_acDet;
            g_acDet = nullptr;
            g_acTramp = 0;
        }
    }
    if (eq_seh(b + kAlifeChk2, kAc2Pro, sizeof kAc2Pro) && eq_seh(b + kAlifeChk2 + 0x13b, kAc2Site, sizeof kAc2Site))
    {
        g_ac2Det = new x0::hot::Detour((uint64_t)(b + kAlifeChk2), (uint64_t)&alife_chk2_detour, &g_ac2Tramp);
        if (!g_ac2Det->hook())
        {
            delete g_ac2Det;
            g_ac2Det = nullptr;
            g_ac2Tramp = 0;
        }
    }
    if (eq_seh(b + kAlifeTick, kAtPro, sizeof kAtPro) && eq_seh(b + kAlifeTick + 0x75, kAtPlHead, sizeof kAtPlHead) &&
        eq_seh(b + kAlifeTick + 0x7e, kAtPlJe, sizeof kAtPlJe) &&
        eq_seh(b + kAlifeTick + 0x80, kAtSite, sizeof kAtSite))
    {
        int32_t disp = 0;
        if (rd_seh(b + kAlifeTick + 0x7a, &disp, sizeof disp))
        {
            g_playerUidPtr = reinterpret_cast<const uint32_t *>(b + kAlifeTick + 0x7e + disp);
            g_atDet = new x0::hot::Detour((uint64_t)(b + kAlifeTick), (uint64_t)&alife_tick_detour, &g_atTramp);
            if (!g_atDet->hook())
            {
                delete g_atDet;
                g_atDet = nullptr;
                g_atTramp = 0;
                g_playerUidPtr = nullptr;
            }
        }
    }
    if (eq_seh(b + kAlifeBones, kAbPro, sizeof kAbPro))
    {
        g_abDet = new x0::hot::Detour((uint64_t)(b + kAlifeBones), (uint64_t)&alife_bones_detour, &g_abTramp);
        if (!g_abDet->hook())
        {
            delete g_abDet;
            g_abDet = nullptr;
            g_abTramp = 0;
        }
    }
    x0::logf("alifenull.install rad=%s chk=%s chk2=%s tick=%s bones=%s enabled=%ld", g_arDet ? "on" : "off",
             g_acDet ? "on" : "off", g_ac2Det ? "on" : "off", g_atDet ? "on" : "off", g_abDet ? "on" : "off",
             (long)g_alifeOn);
}

void init()
{
    x0::every(x0::Mod::save, "alifenullInstall", x0::Rate::t1000, [] { install_alife_guard(); });
    x0::status(x0::Mod::save, [] {
        return std::string("alifenull=") + std::to_string((long)g_alifeOn) + " rad=" + (g_arDet ? "on" : "off") +
               " chk=" + (g_acDet ? "on" : "off") + " chk2=" + (g_ac2Det ? "on" : "off") +
               " tick=" + (g_atDet ? "on" : "off") + " bones=" + (g_abDet ? "on" : "off") +
               " disarmed=" + std::to_string((long long)g_alifeSaved) +
               " null98=" + std::to_string((long long)g_alife98Saved) +
               " nulltick=" + std::to_string((long long)g_alifeTickSaved) +
               " nullbones=" + std::to_string((long long)g_alifeBonesSaved);
    });
}

::x0::ModReg g_reg(::x0::Mod::save, "alifenull", &init);
} // namespace

extern "C" bool s2m_alife_disarm_unit(void *unit, const char *site)
{
    return disarm_unit(unit, site);
}

extern "C" bool s2m_alife_unit_bad98(void *unit, const char *site)
{
    return check_bad98(unit, site);
}
