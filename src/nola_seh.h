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

// Slot seqlock: seq is (s << 1) once record s is published and (s << 1) | 1 while a writer owns the slot.
struct Slot
{
    std::atomic<uint64_t> seq{0};
    FaultRec rec;
};

struct RingState
{
    std::atomic<uintptr_t> exeBase{0}, exeEnd{0}, nolaBase{0}, nolaEnd{0};
    std::atomic<uint64_t> writeSeq{0}, drainedSeq{0}, dropped{0}, skipped{0};
    // Drain-thread only: the sequence that was still unpublished on the previous tick.
    uint64_t pendingSeq = 0;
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
    const uint64_t want = s << 1;
    if (sl.seq.load(std::memory_order_acquire) != want)
        return false;
    out = sl.rec;
    std::atomic_thread_fence(std::memory_order_acquire);
    return sl.seq.load(std::memory_order_relaxed) == want;
}

// Claims the slot for record s and publishes it. A writer claims only a published slot older than s, so a stale writer
// never regresses a newer record and two writers never write one slot at once. A slot owned by a newer record, or
// mid-write by another writer, drops this record instead.
inline bool publish(RingState &st, uint64_t s, const FaultRec &rec) noexcept
{
    Slot &sl = st.slots[s % kRingSize];
    const uint64_t want = s << 1;
    uint64_t cur = sl.seq.load(std::memory_order_acquire);
    do
    {
        if ((cur & 1) || cur >= want)
        {
            st.dropped.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    } while (!sl.seq.compare_exchange_weak(cur, want | 1, std::memory_order_acq_rel, std::memory_order_acquire));
    sl.rec = rec;
    sl.seq.store(want, std::memory_order_release);
    return true;
}
} // namespace detail

// Reads the PE headers at `base` and returns the end of its image. False for a null base or a block that is not a PE
// image, so a bad module handle leaves its bounds at zero rather than faulting.
inline bool pe_image_end(uintptr_t base, uintptr_t &end) noexcept
{
    if (base == 0)
        return false;
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < static_cast<LONG>(sizeof(IMAGE_DOS_HEADER)) ||
        dos->e_lfanew >= 0x100000)
        return false;
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return false;
    end = base + nt->OptionalHeader.SizeOfImage;
    return true;
}

// Call once at startup (NEVER inside __except): caches [exe_base, exe_end) and [nola_base, nola_end) via PE headers.
inline void init_module_bounds() noexcept
{
    detail::RingState &st = detail::ring();
    const auto exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    uintptr_t exeEnd = 0;
    if (pe_image_end(exe, exeEnd))
    {
        st.exeBase.store(exe, std::memory_order_relaxed);
        st.exeEnd.store(exeEnd, std::memory_order_relaxed);
    }

    HMODULE self = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(reinterpret_cast<uintptr_t>(&init_module_bounds)), &self))
    {
        const auto base = reinterpret_cast<uintptr_t>(self);
        uintptr_t end = 0;
        if (pe_image_end(base, end))
        {
            st.nolaBase.store(base, std::memory_order_relaxed);
            st.nolaEnd.store(end, std::memory_order_relaxed);
        }
    }
}

// Module bounds as cached by init_module_bounds(); 0 until it has run.
inline uint64_t exe_base() noexcept
{
    return detail::ring().exeBase.load(std::memory_order_relaxed);
}
inline uint64_t nola_base() noexcept
{
    return detail::ring().nolaBase.load(std::memory_order_relaxed);
}

// Which module a code address lies in: the game exe, the NOLA module, or neither.
inline uint8_t classify(uint64_t va) noexcept
{
    const detail::RingState &st = detail::ring();
    if (va >= st.exeBase.load(std::memory_order_relaxed) && va < st.exeEnd.load(std::memory_order_relaxed))
        return kExe;
    if (va >= st.nolaBase.load(std::memory_order_relaxed) && va < st.nolaEnd.load(std::memory_order_relaxed))
        return kNola;
    return kOther;
}

// Offset of va inside the module that `where` names, for symbolizing against that module's PDB; 0 for kOther.
inline uint64_t rva_of(uint64_t va, uint8_t where) noexcept
{
    const uint64_t base = where == kExe ? exe_base() : (where == kNola ? nola_base() : 0);
    return base ? va - base : 0;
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
    const uint64_t s = st.writeSeq.fetch_add(1, std::memory_order_relaxed) + 1;
    detail::publish(st, s,
                    FaultRec{s, static_cast<uint32_t>(code), classify(rip), rip, reinterpret_cast<uintptr_t>(callerIp),
                             addr, site});
    return EXCEPTION_EXECUTE_HANDLER;
}

// Game-thread helpers for rate-limited logging and `nola debug seh`.
inline uint64_t total_faults() noexcept
{
    return detail::ring().writeSeq.load(std::memory_order_acquire);
}

// Records lost to a slot owned by a newer record (writer side) and records the drain gave up on (drain side).
inline uint64_t dropped_total() noexcept
{
    return detail::ring().dropped.load(std::memory_order_acquire);
}
inline uint64_t skipped_total() noexcept
{
    return detail::ring().skipped.load(std::memory_order_acquire);
}

// Copies up to `cap` faults not yet drained, oldest first. Overwritten faults are skipped; a slot still unpublished one
// tick after a newer record was published is given up, so a stalled writer cannot wedge the ring.
inline size_t drain(FaultRec *out, size_t cap) noexcept
{
    detail::RingState &st = detail::ring();
    const uint64_t last = st.writeSeq.load(std::memory_order_acquire);
    const uint64_t oldest = last > detail::kRingSize ? last - detail::kRingSize + 1 : 1;
    uint64_t s = st.drainedSeq.load(std::memory_order_relaxed) + 1;
    if (s < oldest)
    {
        st.skipped.fetch_add(oldest - s, std::memory_order_relaxed);
        s = oldest;
    }
    size_t n = 0;
    while (s <= last && n < cap)
    {
        const uint64_t cur = st.slots[s % detail::kRingSize].seq.load(std::memory_order_acquire);
        if (cur == (s << 1))
        {
            if (detail::read_slot(st, s, out[n]))
                ++n;
            else
                st.skipped.fetch_add(1, std::memory_order_relaxed);
        }
        else if ((cur >> 1) > s || (s < last && st.pendingSeq == s))
        {
            st.skipped.fetch_add(1, std::memory_order_relaxed);
            st.pendingSeq = 0;
        }
        else if (s == last)
            break; // the newest record may still be mid-write; picked up on the next drain
        else
        {
            st.pendingSeq = s; // a newer record is published: allow this writer one tick to finish
            break;
        }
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
    st.dropped.store(0, std::memory_order_relaxed);
    st.skipped.store(0, std::memory_order_relaxed);
    st.pendingSeq = 0;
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
