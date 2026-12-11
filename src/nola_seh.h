#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#define NOLA_SEH_FILTER(site) ::nola::seh::filter(GetExceptionInformation(), (site), _ReturnAddress())

namespace nola::seh
{
enum Where : uint8_t
{
    kOther = 0,
    kExe = 1,
    kNola = 2
};

struct FaultRec
{
    uint64_t seq = 0;
    uint32_t code = 0;
    uint8_t where = kOther;
    uint64_t rip = 0;
    uint64_t caller = 0;
    uint64_t addr = 0;
    const char *site = nullptr;
};

inline const char *where_name(uint8_t where) noexcept
{
    return where == kExe ? "exe" : (where == kNola ? "nola" : "other");
}

namespace detail
{
inline constexpr uint64_t kRingSize = 64;

// Each slot is published by storing its sequence number last (release). A reader accepts a slot only when the
// sequence matches before and after the copy, so a slot being overwritten is never returned torn.
struct Slot
{
    std::atomic<uint64_t> seq{0};
    FaultRec rec;
};

struct RingState
{
    std::atomic<uintptr_t> exeBase{0}, exeEnd{0}, nolaBase{0}, nolaEnd{0};
    std::atomic<uint64_t> writeSeq{0}, drainedSeq{0};
    Slot slots[kRingSize];
};

// Constant-initialized, so the first fault never takes the function-local static guard lock.
inline RingState &ring() noexcept
{
    static RingState s;
    return s;
}

inline bool read_slot(const RingState &st, uint64_t s, FaultRec &out) noexcept
{
    const Slot &sl = st.slots[s % kRingSize];
    if (sl.seq.load(std::memory_order_acquire) != s)
        return false;
    out = sl.rec;
    std::atomic_thread_fence(std::memory_order_acquire);
    return sl.seq.load(std::memory_order_relaxed) == s;
}
} // namespace detail

// Call once at startup (NEVER inside __except): caches [exe_base, exe_end) and [nola_base, nola_end) via PE headers.
inline void init_module_bounds() noexcept
{
    detail::RingState &st = detail::ring();
    const auto exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(exe);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(exe + dos->e_lfanew);
    st.exeBase.store(exe, std::memory_order_relaxed);
    st.exeEnd.store(exe + nt->OptionalHeader.SizeOfImage, std::memory_order_relaxed);

    HMODULE self = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(reinterpret_cast<uintptr_t>(&init_module_bounds)), &self))
    {
        const auto base = reinterpret_cast<uintptr_t>(self);
        const auto *sdos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        const auto *snt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + sdos->e_lfanew);
        st.nolaBase.store(base, std::memory_order_relaxed);
        st.nolaEnd.store(base + snt->OptionalHeader.SizeOfImage, std::memory_order_relaxed);
    }
}

// Lock-free, allocation-free SEH filter. Returns EXCEPTION_CONTINUE_SEARCH on STATUS_STACK_OVERFLOW (0xC00000FD).
inline int filter(EXCEPTION_POINTERS *ep, const char *site, void *callerIp) noexcept
{
    const DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
    if (code == STATUS_STACK_OVERFLOW)
        return EXCEPTION_CONTINUE_SEARCH;

    uint64_t rip = 0;
#if defined(_M_AMD64)
    if (ep && ep->ContextRecord)
        rip = ep->ContextRecord->Rip;
#endif
    const uint64_t addr = (ep && ep->ExceptionRecord && ep->ExceptionRecord->NumberParameters >= 2)
                              ? ep->ExceptionRecord->ExceptionInformation[1]
                              : 0;

    detail::RingState &st = detail::ring();
    uint8_t where = kOther;
    if (rip >= st.exeBase.load(std::memory_order_relaxed) && rip < st.exeEnd.load(std::memory_order_relaxed))
        where = kExe;
    else if (rip >= st.nolaBase.load(std::memory_order_relaxed) && rip < st.nolaEnd.load(std::memory_order_relaxed))
        where = kNola;

    const uint64_t s = st.writeSeq.fetch_add(1, std::memory_order_relaxed) + 1;
    detail::Slot &sl = st.slots[s % detail::kRingSize];
    sl.seq.store(0, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    sl.rec = FaultRec{s, static_cast<uint32_t>(code), where, rip, reinterpret_cast<uintptr_t>(callerIp), addr, site};
    sl.seq.store(s, std::memory_order_release);
    return EXCEPTION_EXECUTE_HANDLER;
}

// Game-thread helpers for rate-limited logging and `nola debug seh`.
inline uint64_t total_faults() noexcept
{
    return detail::ring().writeSeq.load(std::memory_order_acquire);
}

// Copies up to `cap` faults not yet drained, oldest first; faults overwritten by newer ones are skipped.
inline size_t drain(FaultRec *out, size_t cap) noexcept
{
    detail::RingState &st = detail::ring();
    const uint64_t last = st.writeSeq.load(std::memory_order_acquire);
    const uint64_t oldest = last > detail::kRingSize ? last - detail::kRingSize + 1 : 1;
    uint64_t s = st.drainedSeq.load(std::memory_order_relaxed) + 1;
    if (s < oldest)
        s = oldest;
    size_t n = 0;
    while (s <= last && n < cap)
    {
        const uint64_t published = st.slots[s % detail::kRingSize].seq.load(std::memory_order_acquire);
        if (published < s)
            break; // reserved but not yet published; retry on the next drain
        if (published == s && detail::read_slot(st, s, out[n]))
            ++n;
        ++s;
    }
    st.drainedSeq.store(s - 1, std::memory_order_relaxed);
    return n;
}

// Copies up to `cap` of the most recent faults, oldest first, without consuming them from drain().
inline size_t recent(FaultRec *out, size_t cap) noexcept
{
    detail::RingState &st = detail::ring();
    const uint64_t last = st.writeSeq.load(std::memory_order_acquire);
    if (last == 0 || cap == 0)
        return 0;
    uint64_t first = last > detail::kRingSize ? last - detail::kRingSize + 1 : 1;
    if (last - first + 1 > cap)
        first = last - cap + 1;
    size_t n = 0;
    for (uint64_t s = first; s <= last; ++s)
        if (detail::read_slot(st, s, out[n]))
            ++n;
    return n;
}

inline void reset_for_test() noexcept
{
    detail::RingState &st = detail::ring();
    st.writeSeq.store(0, std::memory_order_release);
    st.drainedSeq.store(0, std::memory_order_relaxed);
    for (detail::Slot &sl : st.slots)
    {
        sl.seq.store(0, std::memory_order_relaxed);
        sl.rec = FaultRec{};
    }
}

__declspec(noinline) inline bool rd_seh(const void *p, void *out, size_t n)
{
    __try
    {
        std::memcpy(out, p, n);
        return true;
    }
    __except (NOLA_SEH_FILTER("rd_seh"))
    {
        return false;
    }
}

__declspec(noinline) inline bool wr_seh(void *p, const void *in, size_t n)
{
    __try
    {
        std::memcpy(p, in, n);
        return true;
    }
    __except (NOLA_SEH_FILTER("wr_seh"))
    {
        return false;
    }
}

__declspec(noinline) inline bool eq_seh(const uint8_t *p, const uint8_t *b, size_t n)
{
    __try
    {
        return std::memcmp(p, b, n) == 0;
    }
    __except (NOLA_SEH_FILTER("eq_seh"))
    {
        return false;
    }
}

template <class T> __declspec(noinline) inline bool rd_val(const void *p, T &out)
{
    static_assert(std::is_trivially_copyable_v<T>, "nola::seh::rd_val requires trivially copyable T");
    __try
    {
        std::memcpy(&out, p, sizeof(T));
        return true;
    }
    __except (NOLA_SEH_FILTER("rd_val"))
    {
        return false;
    }
}

template <class T> __declspec(noinline) inline bool wr_val(void *p, const T &in)
{
    static_assert(std::is_trivially_copyable_v<T>, "nola::seh::wr_val requires trivially copyable T");
    __try
    {
        std::memcpy(p, &in, sizeof(T));
        return true;
    }
    __except (NOLA_SEH_FILTER("wr_val"))
    {
        return false;
    }
}
} // namespace nola::seh

using nola::seh::eq_seh;
using nola::seh::rd_seh;
using nola::seh::rd_val;
using nola::seh::wr_seh;
using nola::seh::wr_val;
