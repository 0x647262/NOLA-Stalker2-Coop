#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include <polyhook2/Detour/x64Detour.hpp>
#include "s2x_hot.h"

#include "s2x.h"
#include "s2m_ixtap.h"

namespace
{
    uint8_t* exe() { return reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr)); }

    bool eq_seh(const uint8_t* p, const uint8_t* b, size_t n)
    {
        __try { return std::memcmp(p, b, n) == 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    using TapFn = void(__fastcall*)(int64_t);
    uint64_t g_tramp = 0;
    uint64_t g_holdTramp = 0;
    uint64_t g_skipDlgTramp = 0;
    uint64_t g_skipCineTramp = 0;
    PLH::x64Detour* g_det = nullptr;
    PLH::x64Detour* g_holdDet = nullptr;
    PLH::x64Detour* g_skipDlgDet = nullptr;
    PLH::x64Detour* g_skipCineDet = nullptr;
    bool g_tried = false;
    bool g_extraTried = false;
    s2m_ixtap::Probe g_probe = nullptr;
    s2m_ixtap::Gate g_gate = nullptr;
    s2m_ixtap::Gate g_skipGate = nullptr;
    std::mutex g_mu;
    std::string g_act;
    std::string g_lastAct;
    bool g_pend = false;
    uint64_t g_seq = 0;
    volatile LONG64 g_calls = 0, g_taps = 0, g_holdBlocks = 0, g_skipBlocks = 0;

    int find_vtable_slot_seh(uintptr_t cdo, uintptr_t target)
    {
        __try
        {
            if (cdo < 0x10000) return -1;
            const uintptr_t* vt = *reinterpret_cast<const uintptr_t* const*>(cdo);
            if (!vt) return -1;
            for (int i = 0; i < 128; ++i)
                if (vt[i] == target) return i;
            return -1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    uintptr_t read_vtable_slot_seh(uintptr_t cdo, int slot)
    {
        __try
        {
            if (cdo < 0x10000 || slot < 0 || slot >= 128) return 0;
            const uintptr_t* vt = *reinterpret_cast<const uintptr_t* const*>(cdo);
            if (!vt) return 0;
            return vt[slot];
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    bool tap_seh(int64_t ipu)
    {
        __try
        {
            if (!ipu) return false;
            uintptr_t gp = *reinterpret_cast<volatile uintptr_t*>(exe() + 0xa2c85a8);
            if (!gp) return false;
            double t = *reinterpret_cast<volatile double*>(gp + 0xa0);
            float p = *reinterpret_cast<volatile float*>(ipu + 0x40);
            return (float)t - p <= 0.3f;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    void note()
    {
        if (!g_probe) return;
        std::string a = g_probe();
        if (a.empty()) return;
        InterlockedIncrement64(&g_taps);
        std::lock_guard<std::mutex> g(g_mu);
        g_act = a;
        g_lastAct = a;
        g_pend = true;
        ++g_seq;
    }

    void __fastcall tap_detour(int64_t ipu)
    {
        InterlockedIncrement64(&g_calls);
        if (tap_seh(ipu))
        {
            if (g_gate && g_gate()) return;
            note();
        }
        reinterpret_cast<TapFn>(g_tramp)(ipu);
    }

    void __fastcall hold_detour(int64_t ipu)
    {
        if (g_gate && g_gate())
        {
            InterlockedIncrement64(&g_holdBlocks);
            return;
        }
        reinterpret_cast<TapFn>(g_holdTramp)(ipu);
    }

    void __fastcall skip_dlg_detour(int64_t ipu)
    {
        if (g_skipGate && g_skipGate())
        {
            InterlockedIncrement64(&g_skipBlocks);
            return;
        }
        reinterpret_cast<TapFn>(g_skipDlgTramp)(ipu);
    }

    void __fastcall skip_cine_detour(int64_t ipu)
    {
        if (g_skipGate && g_skipGate())
        {
            InterlockedIncrement64(&g_skipBlocks);
            return;
        }
        reinterpret_cast<TapFn>(g_skipCineTramp)(ipu);
    }

    void install_extra_ipus(uintptr_t singleFn)
    {
        if (g_extraTried) return;
        x0::Ref sc = x0::find_path(L"/Script/Stalker2.Default__SingleClickIPU");
        if (!sc) return;
        g_extraTried = true;
        int slot = find_vtable_slot_seh(sc.address(), singleFn);
        if (slot < 0)
        {
            x0::log("NOLA ixtap: Default__SingleClickIPU vtable slot not found; UHoldIPU/USkip* hooks skipped");
            return;
        }
        auto hook_cdo = [&](const wchar_t* path, const char* label, uintptr_t skip1, uintptr_t skip2, void(__fastcall* cb)(int64_t), PLH::x64Detour*& det, uint64_t& tr) -> uintptr_t {
            x0::Ref cdo = x0::find_path(path);
            if (!cdo) return 0;
            uintptr_t fn = read_vtable_slot_seh(cdo.address(), slot);
            if (!fn || fn == singleFn || fn == skip1 || fn == skip2) return fn;
            det = new x0::hot::Detour((uint64_t)fn, (uint64_t)cb, &tr);
            if (!det->hook())
            {
                delete det;
                det = nullptr;
                tr = 0;
                x0::logf("NOLA ixtap: hook %s (slot %d) failed", label, slot);
                return 0;
            }
            x0::logf("NOLA ixtap: hook %s installed (slot %d, rva=0x%llx)", label, slot, (unsigned long long)(fn - (uintptr_t)exe()));
            return fn;
        };
        uintptr_t holdFn = hook_cdo(L"/Script/Stalker2.Default__HoldIPU", "HoldIPU", 0, 0, &hold_detour, g_holdDet, g_holdTramp);
        uintptr_t skipDlgFn = hook_cdo(L"/Script/Stalker2.Default__SkipDialogIPU", "SkipDialogIPU", holdFn, 0, &skip_dlg_detour, g_skipDlgDet, g_skipDlgTramp);
        hook_cdo(L"/Script/Stalker2.Default__SkipCutsceneIPU", "SkipCutsceneIPU", holdFn, skipDlgFn, &skip_cine_detour, g_skipCineDet, g_skipCineTramp);
    }
}

namespace s2m_ixtap
{
    bool install(Probe p)
    {
        g_probe = p;
        if (g_det)
        {
            install_extra_ipus((uintptr_t)(exe() + 0xf8bce6));
            return true;
        }
        if (g_tried) return false;
        g_tried = true;
        static const uint8_t k[] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x40};
        uint8_t* f = exe() + 0xf8bce6;
        if (!eq_seh(f, k, sizeof k))
        {
            x0::log("NOLA pupanim: toque de interacao (exe+0xf8bce6) com bytes diferentes do esperado: portas, itens e interruptores nao mandam acao (paix sem gancho)");
            return false;
        }
        g_det = new x0::hot::Detour((uint64_t)f, (uint64_t)&tap_detour, &g_tramp);
        if (!g_det->hook())
        {
            delete g_det;
            g_det = nullptr;
            g_tramp = 0;
            x0::log("NOLA pupanim: gancho do toque de interacao falhou: portas, itens e interruptores nao mandam acao");
            return false;
        }
        x0::log("NOLA pupanim: gancho do toque de interacao instalado (exe+0xf8bce6 SingleClickIPU)");
        install_extra_ipus((uintptr_t)f);
        return true;
    }
    void gate(Gate g) { g_gate = g; }
    void skip_gate(Gate g)
    {
        g_skipGate = g;
        if (g_det) install_extra_ipus((uintptr_t)(exe() + 0xf8bce6));
    }
    bool take(std::string& actor)
    {
        std::lock_guard<std::mutex> g(g_mu);
        if (!g_pend) return false;
        g_pend = false;
        actor = g_act;
        return true;
    }
    uint64_t peek(std::string& actor)
    {
        std::lock_guard<std::mutex> g(g_mu);
        if (!g_seq) return 0;
        actor = g_lastAct;
        return g_seq;
    }
    std::string stat()
    {
        char b[96];
        snprintf(b, sizeof b, "toques=%lld com_alvo=%lld", (long long)g_calls, (long long)g_taps);
        return b;
    }
}
