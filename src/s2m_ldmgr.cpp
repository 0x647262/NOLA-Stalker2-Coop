#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <string>

#include <polyhook2/Detour/x64Detour.hpp>
#include "nola_time.h"
#include "s2x_hot.h"

#include "s2x.h"

namespace
{
    uint8_t* exe() { return reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr)); }

    bool rd_seh(const void* p, void* out, size_t n)
    {
        __try { std::memcpy(out, p, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool wr_seh(void* p, const void* in, size_t n)
    {
        __try { std::memcpy(p, in, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    const uintptr_t kCleanup = 0x361d26e;
    const uintptr_t kResetAll = 0x6b306ea;
    const uintptr_t kStopAll = 0x6b30888;
    const uintptr_t kWorld = 0xb0f6530;
    const uintptr_t kStarted = 0xb0f6a81;
    const uintptr_t kProj = 0xa2c8770;
    const uintptr_t kAlifeRad = 0x236663a;
    const uintptr_t kAlifeChk = 0x2410880;
    const uintptr_t kAlifeChk2 = 0x241064a;
    const uintptr_t kAlifeTick = 0x221dae6;
    const uint32_t* g_playerUidPtr = nullptr;

    using CleanupFn = void (*)(void*, void*, bool, bool);
    using AlifeRadFn = void* (__fastcall*)(void*, uint8_t*);
    using AlifeChkFn = uint64_t (__fastcall*)(uint8_t*, uint32_t);
    using AlifeChk2Fn = uint64_t (__fastcall*)(uint8_t*, void*);
    using AlifeTickFn = void (__fastcall*)(uint8_t*, float);

    x0::Flag F_ldmgr("ldmgr");

    uint64_t g_tramp = 0;
    PLH::x64Detour* g_det = nullptr;
    bool g_tried = false;
    int g_n = 0;
    int g_seen = 0;
    std::string g_last = "none";

    uint64_t g_arTramp = 0, g_acTramp = 0, g_ac2Tramp = 0, g_atTramp = 0;
    PLH::x64Detour* g_arDet = nullptr;
    PLH::x64Detour* g_acDet = nullptr;
    PLH::x64Detour* g_ac2Det = nullptr;
    PLH::x64Detour* g_atDet = nullptr;
    bool g_alifeTried = false;
    volatile LONG g_alifeOn = 1;
    volatile LONG64 g_alifeSaved = 0;
    volatile LONG64 g_alife98Saved = 0;
    volatile LONG64 g_alifeTickSaved = 0;

    bool eq_seh(const uint8_t* p, const uint8_t* b, size_t n)
    {
        __try { return std::memcmp(p, b, n) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool ai_beh_null_disarm_seh(uint8_t* unit, uint32_t& uid)
    {
        uid = 0;
        if (!unit) return false;
        __try
        {
            uint8_t* ai = *reinterpret_cast<uint8_t* volatile*>(unit + 0x660);
            if (reinterpret_cast<uintptr_t>(ai) < 0x10000) return false;
            void* beh = *reinterpret_cast<void* volatile*>(ai + 0x38);
            if (beh != nullptr) return false;
            uid = *reinterpret_cast<uint32_t volatile*>(unit + 0x10) & 0x7ffffffu;
            // Permanently detach the broken AI struct whose +0x38 behavior was never initialized
            // (0x8483fe is the sole initializer, called only inside FUnitModel ctor 0x846476).
            // All 81 inlined callers check [unit+0x660]!=null before reading [[unit+0x660]+0x38]+0x154.
            *reinterpret_cast<void* volatile*>(unit + 0x660) = nullptr;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool unit_bad98_seh(uint8_t* unit, uint32_t& uid, uint8_t& state)
    {
        uid = 0;
        state = 0;
        if (!unit) return false;
        __try
        {
            void* p98 = *reinterpret_cast<void* volatile*>(unit + 0x98);
            if (reinterpret_cast<uintptr_t>(p98) >= 0x10000) return false;
            uid = *reinterpret_cast<uint32_t volatile*>(unit + 0x10) & 0x7ffffffu;
            state = *reinterpret_cast<uint8_t volatile*>(unit + 0x1d0);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool unit_bad_tick_seh(uint8_t* unit, uint32_t& uid, uint8_t& state, uintptr_t& p98, uintptr_t& p698)
    {
        uid = 0;
        state = 0;
        p98 = 0;
        p698 = 0;
        if (!unit) return false;
        __try
        {
            p98 = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* volatile*>(unit + 0x98));
            p698 = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* volatile*>(unit + 0x698));
            uint32_t rawId = *reinterpret_cast<uint32_t volatile*>(unit + 0x10);
            bool isPlayer = g_playerUidPtr && rawId == *static_cast<const volatile uint32_t*>(g_playerUidPtr);
            if (p98 >= 0x10000 && (isPlayer || p698 >= 0x10000)) return false;
            uid = rawId & 0x7ffffffu;
            state = *reinterpret_cast<uint8_t volatile*>(unit + 0x1d0);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool disarm_unit(void* unit, const char* site)
    {
        if (!g_alifeOn || !unit) return false;
        uint32_t uid = 0;
        if (!ai_beh_null_disarm_seh(reinterpret_cast<uint8_t*>(unit), uid)) return false;
        LONG64 n = InterlockedIncrement64(&g_alifeSaved);
        if (n <= 10 || (n & (n - 1)) == 0)
            x0::logf("NOLA alifenull: disarmed 0x154 AV in exe+%s (unit uid=%u had [ai+0x38]==null, cleared [unit+0x660], #%lld)%s",
                     site, uid, (long long)n, nola::time::st(x0::wall_ms()).c_str());
        return true;
    }

    bool check_bad98(void* unit, const char* site, uint8_t* stateOut = nullptr)
    {
        if (!g_alifeOn || !unit) return false;
        uint32_t uid = 0;
        uint8_t st = 0;
        if (!unit_bad98_seh(reinterpret_cast<uint8_t*>(unit), uid, st)) return false;
        if (stateOut) *stateOut = st;
        LONG64 n = InterlockedIncrement64(&g_alife98Saved);
        if (n <= 10 || (n & (n - 1)) == 0)
            x0::logf("NOLA alifenull: skipped null [unit+0x98] in exe+%s (unit uid=%u state=%u, #%lld)%s",
                     site, uid, (unsigned)st, (long long)n, nola::time::st(x0::wall_ms()).c_str());
        return true;
    }

    void* __fastcall alife_rad_detour(void* out, uint8_t* unit)
    {
        disarm_unit(unit, "0x236663a");
        return reinterpret_cast<AlifeRadFn>(g_arTramp)(out, unit);
    }

    uint64_t __fastcall alife_chk_detour(uint8_t* unit, uint32_t edx)
    {
        disarm_unit(unit, "0x2410880");
        uint8_t st = 0;
        if (check_bad98(unit, "0x2410880", &st)) return st;
        return reinterpret_cast<AlifeChkFn>(g_acTramp)(unit, edx);
    }

    uint64_t __fastcall alife_chk2_detour(uint8_t* unit, void* arg2)
    {
        disarm_unit(unit, "0x241064a");
        if (check_bad98(unit, "0x241064a")) return 0;
        return reinterpret_cast<AlifeChk2Fn>(g_ac2Tramp)(unit, arg2);
    }

    void __fastcall alife_tick_detour(uint8_t* unit, float dt)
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
                    x0::logf("NOLA alifenull: skipped broken unit in exe+0x221dae6 (unit uid=%u state=%u p98=0x%llx p698=0x%llx, #%lld)%s",
                             uid, (unsigned)st, (unsigned long long)p98, (unsigned long long)p698, (long long)n, nola::time::st(x0::wall_ms()).c_str());
                return;
            }
        }
        reinterpret_cast<AlifeTickFn>(g_atTramp)(unit, dt);
    }

    void install_alife_guard()
    {
        InterlockedExchange(&g_alifeOn, x0::fi("alifenull", 1) == 1 ? 1 : 0);
        if (g_alifeTried) return;
        g_alifeTried = true;
        uint8_t* b = exe();
        static const uint8_t kArPro[] = {0x56, 0x57, 0x48, 0x83, 0xec, 0x28, 0x48, 0x89, 0xd7, 0x48, 0x89, 0xce, 0x0f, 0x57, 0xc0, 0x0f, 0x11, 0x41, 0x04};
        static const uint8_t kArSite[] = {0x48, 0x8b, 0x87, 0x60, 0x06, 0x00, 0x00, 0x48, 0x85, 0xc0, 0x0f, 0x84, 0x8b, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x40, 0x38, 0x80, 0xb8, 0x54, 0x01, 0x00, 0x00, 0x00};
        static const uint8_t kAcPro[] = {0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x30, 0x89, 0xd3, 0x48, 0x89, 0xce};
        static const uint8_t kAcSite[] = {0x48, 0x8b, 0x81, 0x60, 0x06, 0x00, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x0d, 0x48, 0x8b, 0x40, 0x38, 0x80, 0xb8, 0x54, 0x01, 0x00, 0x00, 0x00};
        static const uint8_t kAc2Pro[] = {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0x8b, 0x49, 0x10, 0x3b, 0x0d};
        static const uint8_t kAc2Site[] = {0x4c, 0x8b, 0x86, 0x60, 0x06, 0x00, 0x00, 0x4d, 0x85, 0xc0, 0x0f, 0x84, 0x4e, 0xff, 0xff, 0xff, 0x4d, 0x8b, 0x40, 0x38, 0x41, 0x80, 0xb8, 0x54, 0x01, 0x00, 0x00, 0x00};
        static const uint8_t kAtPro[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xec, 0xb0, 0x00, 0x00, 0x00};
        static const uint8_t kAtPlHead[] = {0x8b, 0x46, 0x10, 0x3b, 0x05};
        static const uint8_t kAtPlJe[] = {0x74, 0x0f};
        static const uint8_t kAtSite[] = {0x48, 0x8b, 0x8e, 0x98, 0x06, 0x00, 0x00, 0x0f, 0x28, 0xce, 0xe8, 0x8d, 0x08, 0x00, 0x00};
        if (eq_seh(b + kAlifeRad, kArPro, sizeof kArPro) && eq_seh(b + kAlifeRad + 0x87, kArSite, sizeof kArSite))
        {
            g_arDet = new x0::hot::Detour((uint64_t)(b + kAlifeRad), (uint64_t)&alife_rad_detour, &g_arTramp);
            if (!g_arDet->hook()) { delete g_arDet; g_arDet = nullptr; g_arTramp = 0; }
        }
        if (eq_seh(b + kAlifeChk, kAcPro, sizeof kAcPro) && eq_seh(b + kAlifeChk + 0x1e, kAcSite, sizeof kAcSite))
        {
            g_acDet = new x0::hot::Detour((uint64_t)(b + kAlifeChk), (uint64_t)&alife_chk_detour, &g_acTramp);
            if (!g_acDet->hook()) { delete g_acDet; g_acDet = nullptr; g_acTramp = 0; }
        }
        if (eq_seh(b + kAlifeChk2, kAc2Pro, sizeof kAc2Pro) && eq_seh(b + kAlifeChk2 + 0x13b, kAc2Site, sizeof kAc2Site))
        {
            g_ac2Det = new x0::hot::Detour((uint64_t)(b + kAlifeChk2), (uint64_t)&alife_chk2_detour, &g_ac2Tramp);
            if (!g_ac2Det->hook()) { delete g_ac2Det; g_ac2Det = nullptr; g_ac2Tramp = 0; }
        }
        if (eq_seh(b + kAlifeTick, kAtPro, sizeof kAtPro) && eq_seh(b + kAlifeTick + 0x75, kAtPlHead, sizeof kAtPlHead) &&
            eq_seh(b + kAlifeTick + 0x7e, kAtPlJe, sizeof kAtPlJe) && eq_seh(b + kAlifeTick + 0x80, kAtSite, sizeof kAtSite))
        {
            int32_t disp = 0;
            if (rd_seh(b + kAlifeTick + 0x7a, &disp, sizeof disp))
            {
                g_playerUidPtr = reinterpret_cast<const uint32_t*>(b + kAlifeTick + 0x7e + disp);
                g_atDet = new x0::hot::Detour((uint64_t)(b + kAlifeTick), (uint64_t)&alife_tick_detour, &g_atTramp);
                if (!g_atDet->hook()) { delete g_atDet; g_atDet = nullptr; g_atTramp = 0; g_playerUidPtr = nullptr; }
            }
        }
        x0::logf("NOLA alifenull: 0x154 guard rad(0x236663a)=%s chk(0x2410880)=%s chk2(0x241064a)=%s tick(0x221dae6)=%s alifenull=%ld",
                 g_arDet ? "on" : "off", g_acDet ? "on" : "off", g_ac2Det ? "on" : "off", g_atDet ? "on" : "off", (long)g_alifeOn);
    }

    bool match(const uint8_t* p)
    {
        uint8_t b[42];
        if (!rd_seh(p, b, sizeof b)) return false;
        const uint8_t a0[] = {0x48, 0x83, 0xec, 0x28, 0x48, 0x39, 0x15};
        const uint8_t a1[] = {0x75, 0x09, 0x80, 0x3d};
        const uint8_t a2[] = {0x00, 0x75, 0x05, 0x48, 0x83, 0xc4, 0x28, 0xc3, 0xe8};
        const uint8_t a3[] = {0x90, 0x48, 0x83, 0xc4, 0x28, 0xe9};
        if (std::memcmp(b, a0, sizeof a0) || std::memcmp(b + 11, a1, sizeof a1) || std::memcmp(b + 19, a2, sizeof a2) || std::memcmp(b + 32, a3, sizeof a3)) return false;
        auto rel = [&](int at, int end) { int32_t r; std::memcpy(&r, b + at, 4); return p + end + r; };
        uint8_t* e = exe();
        return rel(7, 11) == e + kWorld && rel(15, 20) == e + kStarted && rel(28, 32) == e + kStopAll && rel(38, 42) == e + kResetAll;
    }

    void cleanup_detour(void* gi, void* world, bool a, bool b)
    {
        uint8_t* e = exe();
        void* cur = nullptr;
        uint8_t started = 1;
        uint8_t* proj = nullptr;
        uint8_t st = 0;
        int32_t cnt = 0;
        rd_seh(e + kWorld, &cur, 8);
        rd_seh(e + kStarted, &started, 1);
        if (rd_seh(e + kProj, &proj, 8) && proj)
        {
            rd_seh(proj + 0x70, &st, 1);
            rd_seh(proj + 0x74, &cnt, 4);
        }
        if (world && world == cur && started == 0)
        {
            ++g_seen;
            if (F_ldmgr.on() && st == 2)
            {
                ++g_n;
                uint8_t one = 1;
                bool set = wr_seh(e + kStarted, &one, 1);
                g_last = std::string(set ? "stop+reset" : "started byte write failed") + " (projectile manager state 2 counter " + std::to_string(cnt) + ")";
                x0::logf("NOLA ldmgr: world cleanup with loaded but never started managers (load issued before press-any-key): running the stock StopAll + ResetAll so manager lists are emptied and the next LoadMap wait stays balanced (#%d, projectile state %d counter %d, started byte set %d)", g_n, (int)st, cnt, set ? 1 : 0);
            }
            else
            {
                g_last = "skipped (flag " + std::to_string(F_ldmgr.i()) + " projectile state " + std::to_string((int)st) + ")";
                x0::logf("NOLA ldmgr: world cleanup with never started managers left to stock (ldmgr=%d, projectile state %d counter %d)", F_ldmgr.i(), (int)st, cnt);
            }
        }
        reinterpret_cast<CleanupFn>(g_tramp)(gi, world, a, b);
    }

    void install()
    {
        if (g_det || g_tried) return;
        g_tried = true;
        uint8_t* b = exe();
        if (!match(b + kCleanup))
        {
            x0::log("NOLA ldmgr: GameInstance world cleanup handler exe+0x361d26e with unexpected bytes: manager reset fix NOT installed");
            return;
        }
        g_det = new x0::hot::Detour((uint64_t)(b + kCleanup), (uint64_t)&cleanup_detour, &g_tramp);
        if (!g_det->hook())
        {
            delete g_det;
            g_det = nullptr;
            g_tramp = 0;
            x0::log("NOLA ldmgr: detour of the world cleanup handler exe+0x361d26e failed: manager reset fix NOT installed");
            return;
        }
        x0::logf("NOLA ldmgr: world cleanup handler exe+0x361d26e hooked (ldmgr=%d)", F_ldmgr.i());
    }

    void init()
    {
        x0::every(x0::Mod::save, "ldmgrInstall", x0::Rate::t1000, [] { install(); install_alife_guard(); });
        x0::status(x0::Mod::save, [] {
            return std::string("ldmgr: ") + (g_det ? "hooked" : "off") + " flag=" + std::to_string(F_ldmgr.i()) + " unstarted=" + std::to_string(g_seen) + " resets=" + std::to_string(g_n) + " last=" + g_last
                + " | alifenull=" + std::to_string((long)g_alifeOn) + " rad=" + (g_arDet ? "on" : "off")
                + " chk=" + (g_acDet ? "on" : "off") + " chk2=" + (g_ac2Det ? "on" : "off")
                + " tick=" + (g_atDet ? "on" : "off")
                + " disarmed=" + std::to_string((long long)g_alifeSaved)
                + " null98=" + std::to_string((long long)g_alife98Saved)
                + " nulltick=" + std::to_string((long long)g_alifeTickSaved);
        });
    }

    ::x0::ModReg g_reg(::x0::Mod::save, "ldmgr", &init);
}

extern "C" bool s2m_alife_disarm_unit(void* unit, const char* site)
{
    return disarm_unit(unit, site);
}

extern "C" bool s2m_alife_unit_bad98(void* unit, const char* site)
{
    return check_bad98(unit, site);
}
