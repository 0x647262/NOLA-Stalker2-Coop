#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

#include <polyhook2/Detour/x64Detour.hpp>
#include "nola_seh.h"
#include "s2n_peframe.h"
#include "s2x.h"
#include "s2x_hot.h"

namespace
{
uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

// Manifest entry in data/hooks.tsv: fwar.leave (67a7a06)
constexpr uintptr_t kFwarLeave = 0x67a7a06;
constexpr uintptr_t kWorld = 0xb0f6530;

using LeaveFn = void(__fastcall *)(void *);

x0::Flag F_fwarsafe("fwarsafe", int64_t(1));

uint64_t g_tramp = 0;
PLH::x64Detour *g_det = nullptr;
bool g_tried = false;
std::atomic<uint32_t> g_faults{0};
std::atomic<uint64_t> g_lastLogMs{0};

bool match_prologue(const uint8_t *p)
{
    uint8_t b[44]{};
    if (!rd_seh(p, b, sizeof b))
        return false;
    const uint8_t a0[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x38, 0x48, 0x89, 0xce, 0x48, 0x8b, 0x05};
    const uint8_t a1[] = {0x48, 0x31, 0xe0, 0x48, 0x89, 0x44, 0x24, 0x30, 0x48, 0x8b, 0x0d};
    const uint8_t a2[] = {0x48, 0x85, 0xc0, 0x75, 0x18};
    if (std::memcmp(b, a0, sizeof a0) != 0 || std::memcmp(b + 19, a1, sizeof a1) != 0 || b[34] != 0xe8 ||
        std::memcmp(b + 39, a2, sizeof a2) != 0)
        return false;
    int32_t disp = 0;
    std::memcpy(&disp, b + 30, sizeof disp);
    const uint8_t *worldTarget = p + 34 + disp;
    return worldTarget == exe() + kWorld;
}

int fwar_seh_filter(EXCEPTION_POINTERS *ep, DWORD &codeOut, uintptr_t &ripOut, uintptr_t &addrOut)
{
    if (ep && ep->ExceptionRecord)
    {
        codeOut = ep->ExceptionRecord->ExceptionCode;
        ripOut = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
        addrOut = (ep->ExceptionRecord->NumberParameters >= 2)
                      ? static_cast<uintptr_t>(ep->ExceptionRecord->ExceptionInformation[1])
                      : 0;
    }
    return nola::seh::filter(ep, "fwar.leave", _ReturnAddress());
}

__declspec(noinline) bool call_leave_seh(void *self, uint64_t tramp, DWORD &codeOut, uintptr_t &ripOut,
                                         uintptr_t &addrOut)
{
    __try
    {
        reinterpret_cast<LeaveFn>(tramp)(self);
        return true;
    }
    __except (fwar_seh_filter(GetExceptionInformation(), codeOut, ripOut, addrOut))
    {
        return false;
    }
}

void __fastcall leave_detour(void *self)
{
    if (!F_fwarsafe.on())
    {
        reinterpret_cast<LeaveFn>(g_tramp)(self);
        return;
    }
    const uintptr_t pf = s2n_pf::save();
    DWORD code = 0;
    uintptr_t rip = 0;
    uintptr_t addr = 0;
    if (call_leave_seh(self, g_tramp, code, rip, addr))
        return;
    s2n_pf::fix(pf);
    const uint32_t n = g_faults.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint64_t nowMs = GetTickCount64();
    uint64_t prevMs = g_lastLogMs.load(std::memory_order_relaxed);
    const bool logNow = (n <= 5) || ((nowMs >= prevMs + 10000ULL) &&
                                     g_lastLogMs.compare_exchange_strong(prevMs, nowMs, std::memory_order_relaxed));
    if (logNow)
    {
        if (n <= 5)
            g_lastLogMs.store(nowMs, std::memory_order_relaxed);
        const uintptr_t base = reinterpret_cast<uintptr_t>(exe());
        const uintptr_t rva = (rip >= base) ? (rip - base) : 0;
        x0::logf(x0::LogLevel::Warn, "fwar.leave_fault count=%u code=0x%08lx rva=0x%llx addr=0x%llx", n,
                 static_cast<unsigned long>(code), static_cast<unsigned long long>(rva),
                 static_cast<unsigned long long>(addr));
    }
}

void install()
{
    if (g_det || g_tried)
        return;
    g_tried = true;
    uint8_t *b = exe();
    if (!b || !match_prologue(b + kFwarLeave))
    {
        x0::log(x0::LogLevel::Warn, "fwar.install ok=0 why=sig_mismatch rva=0x67a7a06");
        return;
    }
    g_det = new x0::hot::Detour(reinterpret_cast<uint64_t>(b + kFwarLeave), reinterpret_cast<uint64_t>(&leave_detour),
                                &g_tramp);
    if (!g_det->hook())
    {
        delete g_det;
        g_det = nullptr;
        g_tramp = 0;
        x0::log(x0::LogLevel::Warn, "fwar.install ok=0 why=detour_failed rva=0x67a7a06");
        return;
    }
    x0::logf("fwar.install ok=1 rva=0x67a7a06 fwarsafe=%lld", static_cast<long long>(F_fwarsafe.i()));
}

void init()
{
    install();
    x0::status(x0::Mod::world, [] {
        return std::string("fwar: ") + (g_det ? "hooked" : "off") + " flag=" + std::to_string(F_fwarsafe.i()) +
               " faults=" + std::to_string(g_faults.load(std::memory_order_relaxed));
    });
}

::x0::ModReg g_reg(::x0::Mod::world, "fwar", &init);
} // namespace
