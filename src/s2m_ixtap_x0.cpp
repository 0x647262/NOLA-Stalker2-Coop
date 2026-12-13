#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "nola_seh.h"
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include <polyhook2/Detour/x64Detour.hpp>
#include "s2x_hot.h"

#include "s2x.h"
#include "s2m_ixtap.h"
#include "s2m_ixtap_logic.h"

namespace
{
uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

bool rd_u8_seh(uintptr_t p, uint8_t &out)
{
    __try
    {
        out = *reinterpret_cast<const uint8_t *>(p);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool rd_i32_seh(uintptr_t p, int32_t &out)
{
    __try
    {
        std::memcpy(&out, reinterpret_cast<const void *>(p), 4);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

using TapFn = void(__fastcall *)(int64_t);
using Ipu4Fn = void(__fastcall *)(int64_t, int64_t, int64_t, int64_t);
uint64_t g_trampRaw = 0;
uint64_t g_holdTrampRaw = 0;
uint64_t g_skipDlgTrampRaw = 0;
uint64_t g_skipCineTrampRaw = 0;
std::atomic<uint64_t> g_tramp{0};
std::atomic<uint64_t> g_holdTramp{0};
std::atomic<uint64_t> g_skipDlgTramp{0};
std::atomic<uint64_t> g_skipCineTramp{0};
PLH::x64Detour *g_det = nullptr;
PLH::x64Detour *g_holdDet = nullptr;
PLH::x64Detour *g_skipDlgDet = nullptr;
PLH::x64Detour *g_skipCineDet = nullptr;
bool g_tried = false;
bool g_extraTried = false;
std::atomic<s2m_ixtap::Probe> g_probe{nullptr};
std::atomic<s2m_ixtap::TapObserver> g_observer{nullptr};
std::atomic<uint64_t> g_holdPressMs{0};
s2m_ixtap::GateList g_gates;
std::atomic<s2m_ixtap::Gate> g_skipGate{nullptr};
std::mutex g_mu;
std::string g_act;
std::string g_lastAct;
bool g_pend = false;
uint64_t g_seq = 0;
volatile LONG64 g_calls = 0, g_taps = 0, g_holdBlocks = 0, g_skipBlocks = 0;
volatile LONG64 g_lastHoldLogMs = 0, g_lastSkipLogMs = 0;

void log_block_rate(volatile LONG64 &lastMs, const char *which, LONG64 total)
{
    LONG64 nowMs = static_cast<LONG64>(GetTickCount64());
    LONG64 prev = lastMs;
    if (total <= 3 || nowMs - prev >= 5000)
    {
        if (InterlockedCompareExchange64(&lastMs, nowMs, prev) == prev)
            x0::logf("ixtap.blocked which=%s total=%lld", which, (long long)total);
    }
}

int find_vtable_slot_seh(uintptr_t cdo, uintptr_t target)
{
    __try
    {
        if (cdo < 0x10000)
            return -1;
        const uintptr_t *vt = *reinterpret_cast<const uintptr_t *const *>(cdo);
        if (!vt)
            return -1;
        for (int i = 0; i < 128; ++i)
            if (vt[i] == target)
                return i;
        return -1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}

uintptr_t read_vtable_slot_seh(uintptr_t cdo, int slot)
{
    __try
    {
        if (cdo < 0x10000 || slot < 0 || slot >= 128)
            return 0;
        const uintptr_t *vt = *reinterpret_cast<const uintptr_t *const *>(cdo);
        if (!vt)
            return 0;
        return vt[slot];
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}

bool tap_seh(int64_t ipu)
{
    __try
    {
        if (!ipu)
            return false;
        uintptr_t gp = *reinterpret_cast<volatile uintptr_t *>(exe() + 0xa2c85a8);
        if (!gp)
            return false;
        double t = *reinterpret_cast<volatile double *>(gp + 0xa0);
        float p = *reinterpret_cast<volatile float *>(ipu + 0x40);
        return (float)t - p <= 0.3f;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

// Records the tap target the probe names; empty when the tap has none.
std::string note()
{
    auto probe = g_probe.load(std::memory_order_acquire);
    if (!probe)
        return std::string();
    std::string a = probe();
    if (a.empty())
        return a;
    InterlockedIncrement64(&g_taps);
    std::lock_guard<std::mutex> g(g_mu);
    g_act = a;
    g_lastAct = a;
    g_pend = true;
    ++g_seq;
    return a;
}

// The game function behind this detour takes the input unit in rcx only and returns nothing: it reads the unit's
// press time, picks the first active interaction component of the interacted actor and acts on it. Its caller (the
// unit's tick) passes no other argument and ignores the result, so the detour forwards the one argument.
void __fastcall tap_detour(int64_t ipu)
{
    InterlockedIncrement64(&g_calls);
    std::string target;
    if (tap_seh(ipu))
    {
        if (g_gates.any())
            return;
        target = note();
    }
    auto obs = target.empty() ? nullptr : g_observer.load(std::memory_order_acquire);
    if (obs)
        obs(false, target);
    uint64_t tr = g_tramp.load(std::memory_order_acquire);
    if (!tr)
        tr = g_trampRaw;
    if (tr)
        reinterpret_cast<TapFn>(tr)(ipu);
    if (obs)
        obs(true, target);
}

void __fastcall hold_detour(int64_t a1, int64_t a2, int64_t a3, int64_t a4)
{
    if ((a2 & 1) == 0 && g_gates.any())
    {
        LONG64 n = InterlockedIncrement64(&g_holdBlocks);
        log_block_rate(g_lastHoldLogMs, "HoldIPU", n);
        return;
    }
    if ((a2 & 1) == 0)
        g_holdPressMs.store(GetTickCount64(), std::memory_order_relaxed);
    uint64_t tr = g_holdTramp.load(std::memory_order_acquire);
    if (!tr)
        tr = g_holdTrampRaw;
    if (tr)
        reinterpret_cast<Ipu4Fn>(tr)(a1, a2, a3, a4);
}

void __fastcall skip_dlg_detour(int64_t a1, int64_t a2, int64_t a3, int64_t a4)
{
    auto gate = g_skipGate.load(std::memory_order_acquire);
    if (gate && gate())
    {
        LONG64 n = InterlockedIncrement64(&g_skipBlocks);
        log_block_rate(g_lastSkipLogMs, "SkipDialogIPU", n);
        return;
    }
    uint64_t tr = g_skipDlgTramp.load(std::memory_order_acquire);
    if (!tr)
        tr = g_skipDlgTrampRaw;
    if (tr)
        reinterpret_cast<Ipu4Fn>(tr)(a1, a2, a3, a4);
}

void __fastcall skip_cine_detour(int64_t a1, int64_t a2, int64_t a3, int64_t a4)
{
    auto gate = g_skipGate.load(std::memory_order_acquire);
    if (gate && gate())
    {
        LONG64 n = InterlockedIncrement64(&g_skipBlocks);
        log_block_rate(g_lastSkipLogMs, "SkipCutsceneIPU", n);
        return;
    }
    uint64_t tr = g_skipCineTramp.load(std::memory_order_acquire);
    if (!tr)
        tr = g_skipCineTrampRaw;
    if (tr)
        reinterpret_cast<Ipu4Fn>(tr)(a1, a2, a3, a4);
}

void install_extra_ipus(uintptr_t singleFn)
{
    if (g_extraTried)
        return;
    x0::Ref sc = x0::find_path(L"/Script/Stalker2.Default__SingleClickIPU");
    if (!sc)
        return;
    g_extraTried = true;
    int slot = find_vtable_slot_seh(sc.address(), singleFn);
    if (slot < 3)
    {
        x0::logf(x0::LogLevel::Warn, "ixtap.extra ok=0 why=bad_vtable_slot slot=%d", slot);
        return;
    }
    const int pressSlot = slot - 3;
    const uintptr_t base = reinterpret_cast<uintptr_t>(exe());
    auto hook_cdo = [&](const wchar_t *path, const char *label, int targetSlot, bool followTailJmp, uintptr_t skip1,
                        uintptr_t skip2, Ipu4Fn cb, PLH::x64Detour *&det, std::atomic<uint64_t> &tr,
                        uint64_t &rawTr) -> uintptr_t {
        x0::Ref cdo = x0::find_path(path);
        if (!cdo)
        {
            x0::logf(x0::LogLevel::Warn, "ixtap.hook ok=0 why=cdo_not_found name=%s slot=%d", label, targetSlot);
            return 0;
        }
        uintptr_t fn = read_vtable_slot_seh(cdo.address(), targetSlot);
        if (!fn)
        {
            x0::logf(x0::LogLevel::Warn, "ixtap.hook ok=0 why=null_vtable name=%s slot=%d", label, targetSlot);
            return 0;
        }
        uintptr_t target = fn;
        if (followTailJmp)
        {
            uint8_t op = 0;
            int32_t disp = 0;
            if (!rd_u8_seh(fn + 6, op) || op != 0xE9 || !rd_i32_seh(fn + 7, disp))
            {
                x0::logf(x0::LogLevel::Warn, "ixtap.hook ok=0 why=bad_tail_jmp name=%s slot=%d rva=0x%llx op=0x%02x",
                         label, targetSlot, (unsigned long long)(fn - base), (unsigned)op);
                return 0;
            }
            target = static_cast<uintptr_t>(static_cast<intptr_t>(fn + 11) + static_cast<intptr_t>(disp));
        }
        if (target == singleFn || target == skip1 || target == skip2)
        {
            x0::logf("ixtap.hook ok=1 act=skipped why=shared_target name=%s slot=%d target_rva=0x%llx", label,
                     targetSlot, (unsigned long long)(target - base));
            return target;
        }
        uint8_t b0 = 0;
        if (!rd_u8_seh(target, b0) || b0 == 0xC3 || b0 == 0xCC)
        {
            x0::logf(x0::LogLevel::Warn,
                     "ixtap.hook ok=0 why=stub_byte name=%s slot=%d vtable_rva=0x%llx target_rva=0x%llx op=0x%02x",
                     label, targetSlot, (unsigned long long)(fn - base), (unsigned long long)(target - base),
                     (unsigned)b0);
            return 0;
        }
        rawTr = 0;
        det = new x0::hot::Detour((uint64_t)target, (uint64_t)cb, &rawTr);
        if (!det->hook())
        {
            delete det;
            det = nullptr;
            rawTr = 0;
            tr.store(0, std::memory_order_release);
            x0::logf(x0::LogLevel::Warn,
                     "ixtap.hook ok=0 why=detour_failed name=%s slot=%d vtable_rva=0x%llx target_rva=0x%llx", label,
                     targetSlot, (unsigned long long)(fn - base), (unsigned long long)(target - base));
            return 0;
        }
        tr.store(rawTr, std::memory_order_release);
        x0::logf("ixtap.hook ok=1 name=%s slot=%d vtable_rva=0x%llx target_rva=0x%llx", label, targetSlot,
                 (unsigned long long)(fn - base), (unsigned long long)(target - base));
        return target;
    };
    uintptr_t holdFn = hook_cdo(L"/Script/Stalker2.Default__HoldIPU", "HoldIPU", pressSlot, true, 0, 0, &hold_detour,
                                g_holdDet, g_holdTramp, g_holdTrampRaw);
    uintptr_t skipDlgFn = hook_cdo(L"/Script/Stalker2.Default__SkipDialogIPU", "SkipDialogIPU", pressSlot, false,
                                   holdFn, 0, &skip_dlg_detour, g_skipDlgDet, g_skipDlgTramp, g_skipDlgTrampRaw);
    hook_cdo(L"/Script/Stalker2.Default__SkipCutsceneIPU", "SkipCutsceneIPU", pressSlot, false, holdFn, skipDlgFn,
             &skip_cine_detour, g_skipCineDet, g_skipCineTramp, g_skipCineTrampRaw);
}
} // namespace

namespace s2m_ixtap
{
bool installed()
{
    return g_det != nullptr;
}

void set_observer(TapObserver o)
{
    g_observer.store(o, std::memory_order_release);
}

uint64_t last_hold_press_ms()
{
    return g_holdPressMs.load(std::memory_order_relaxed);
}

bool install(Probe p)
{
    g_probe.store(p, std::memory_order_release);
    if (g_det)
    {
        install_extra_ipus((uintptr_t)(exe() + 0xf8bce6));
        return true;
    }
    if (g_tried)
        return false;
    g_tried = true;
    static const uint8_t k[] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x40};
    uint8_t *f = exe() + 0xf8bce6;
    if (!eq_seh(f, k, sizeof k))
    {
        x0::log(x0::LogLevel::Warn, "ixtap.install ok=0 why=sig_mismatch rva=0xf8bce6");
        return false;
    }
    g_trampRaw = 0;
    g_det = new x0::hot::Detour((uint64_t)f, (uint64_t)&tap_detour, &g_trampRaw);
    if (!g_det->hook())
    {
        delete g_det;
        g_det = nullptr;
        g_trampRaw = 0;
        g_tramp.store(0, std::memory_order_release);
        x0::log(x0::LogLevel::Warn, "ixtap.install ok=0 why=detour_failed rva=0xf8bce6");
        return false;
    }
    g_tramp.store(g_trampRaw, std::memory_order_release);
    x0::log("ixtap.install ok=1 rva=0xf8bce6 name=SingleClickIPU");
    install_extra_ipus((uintptr_t)f);
    return true;
}
void add_gate(Gate g)
{
    g_gates.add(g);
}
void skip_gate(Gate g)
{
    g_skipGate.store(g, std::memory_order_release);
    if (g_det)
        install_extra_ipus((uintptr_t)(exe() + 0xf8bce6));
}
bool take(std::string &actor)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_pend)
        return false;
    g_pend = false;
    actor = g_act;
    return true;
}
uint64_t peek(std::string &actor)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_seq)
        return 0;
    actor = g_lastAct;
    return g_seq;
}
std::string stat()
{
    char b[160];
    snprintf(b, sizeof b, "taps=%lld with_target=%lld hold_blk=%lld skip_blk=%lld", (long long)g_calls,
             (long long)g_taps, (long long)g_holdBlocks, (long long)g_skipBlocks);
    return b;
}
} // namespace s2m_ixtap
