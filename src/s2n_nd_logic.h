#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "s2n_mc.h"
#include "s2n_offsets.h"
#include <Windows.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>

namespace s2n_nd
{
constexpr int kViews = s2nmc::kViews;
constexpr uint32_t kRingSlots = 4u;
static_assert((kRingSlots & (kRingSlots - 1u)) == 0u);
constexpr uint32_t kQCap = 32u;
static_assert((kQCap & (kQCap - 1u)) == 0u);
constexpr uint32_t kInvalidId = 0xFFFFFFFFu;
constexpr uint32_t kNoAtkMin = 0x8000000u;
constexpr uint64_t kFreshMs = 2000u;
constexpr uint64_t kIdleMs = 5000u;

struct DRaw
{
    uint32_t atk = 0;
    float f[5]{};
    uint32_t bi = 0;
    uint32_t bn = 0;
    double v[6]{};
    uint8_t ty = 0;
    uint8_t src = 0;
    uint8_t b7a = 0;
    uint8_t b7b = 0;
};
static_assert(std::is_trivially_copyable_v<DRaw>);

struct DHitPod
{
    int seq = 0;
    int64_t ms = 0;
    DRaw r{};
    uint8_t logged = 0;
};
static_assert(std::is_trivially_copyable_v<DHitPod>);

// Fields of a native damage payload, decoded the one way the hook and the
// tests share.
inline void dd_decode(const uint8_t *d, DRaw &r) noexcept
{
    std::memcpy(r.f, d, s2n::off::kDdFloatsSize);
    std::memcpy(&r.atk, d + s2n::off::kDdAtk, sizeof r.atk);
    std::memcpy(&r.bi, d + s2n::off::kDdBoneIdx, sizeof r.bi);
    std::memcpy(&r.bn, d + s2n::off::kDdBoneNum, sizeof r.bn);
    std::memcpy(r.v, d + s2n::off::kDdVec, s2n::off::kDdVecSize);
    r.ty = d[s2n::off::kDdType];
    r.src = d[s2n::off::kDdSrc];
    r.b7a = d[s2n::off::kDdB7a];
    r.b7b = d[s2n::off::kDdB7b];
}

// Entity id the engine keeps in an actor's object data (core). The attacker
// field of a damage payload, the id the damage hook compares an actor against
// (`isLocal`) and the player-id global are all this id: the host player's
// attacker id is the entity id of the host pawn.
inline uint32_t ent_id_of_core(const uint8_t *core) noexcept
{
    uint32_t id = 0;
    std::memcpy(&id, core + s2n::off::kObjEntId, sizeof id);
    return id;
}

// Why an actor's object-data pointer is not worth dereferencing.
enum class EntSkip : uint8_t
{
    ok = 0,
    not_live = 1,     // no longer a registered, un-destroyed object of the current world
    low = 2,          // null or inside the unmapped low page range
    unaligned = 3,    // object data is pointer aligned
    noncanonical = 4, // above the user address space: a dereference raises a general-protection fault
};

inline const char *ent_skip_name(EntSkip w) noexcept
{
    switch (w)
    {
    case EntSkip::ok:
        return "ok";
    case EntSkip::not_live:
        return "not_live";
    case EntSkip::low:
        return "low";
    case EntSkip::unaligned:
        return "unaligned";
    case EntSkip::noncanonical:
        return "noncanonical";
    default:
        return "?";
    }
}

// Highest address of the x64 Windows user address space. A pointer above it is not mapped, and reading it
// faults with address 0xffffffffffffffff regardless of the value.
constexpr uintptr_t kUserPtrMax = 0x00007FFFFFFFFFFFull;

// Gate for the entity pointer read from an actor's object data. `live` is the registry/liveness verdict for the
// actor itself. The whole read span [e, e + span) must lie inside the user address space.
inline EntSkip ent_gate(bool live, uintptr_t e, size_t span) noexcept
{
    if (!live)
        return EntSkip::not_live;
    if (e < s2n::off::kMinValidPtr)
        return EntSkip::low;
    if ((e & 7u) != 0)
        return EntSkip::unaligned;
    if (e > kUserPtrMax || span > kUserPtrMax - e + 1u)
        return EntSkip::noncanonical;
    return EntSkip::ok;
}

// One log line per world epoch and reason for a skipped entity read. The first call of a new epoch forgets the
// previous epoch's reasons. Races between threads can only emit an extra line.
struct EntSkipLog
{
    std::atomic<uint64_t> epoch{~0ull};
    std::atomic<uint32_t> seen{0};

    bool first(uint64_t ep, EntSkip why) noexcept
    {
        if (epoch.load(std::memory_order_relaxed) != ep)
        {
            seen.store(0, std::memory_order_relaxed);
            epoch.store(ep, std::memory_order_relaxed);
        }
        const uint32_t bit = 1u << static_cast<uint32_t>(why);
        return (seen.fetch_or(bit, std::memory_order_relaxed) & bit) == 0;
    }
};

// The host id can only classify a hit when it lies in the entity range.
inline bool host_id_usable(uint32_t id) noexcept
{
    return id != 0 && id < kNoAtkMin;
}

inline const char *host_id_state(uint32_t id) noexcept
{
    if (id == kInvalidId)
        return "unreadable";
    if (id == 0)
        return "zero";
    return id < kNoAtkMin ? "ok" : "out_of_range";
}

enum class DropReason : uint8_t
{
    keep = 0,
    no_atk = 1,
    host_shot = 2,
    bleed = 3,
};

// Host-side NPC damage filter for per-view #ND forwarding:
// - Drop environmental / non-entity hits (atk >= 0x8000000) and host player hits (handled by #FF).
// - Only hits on a joiner's stand-in body reach this filter: the NPC hits #ND forwards are NPC-on-joiner hits, so
//   host_shot counts host-player shots at a joiner body that #FF did not take (friendly fire off), not NPC kills.
// - Drop bleed DoT ticks (ty == 10 || src == 19) because clients simulate bleed locally after the initial hit.
// - No friend/foe filter exists here: the native damage hook only carries attacker entity ID, not faction relation.
//   Mods adding custom bleed DoT type/source IDs can extend this predicate via a data table if needed.
inline DropReason dd_keep_hit(const DRaw &r, uint32_t hostPlayerId) noexcept
{
    if (r.atk >= kNoAtkMin)
        return DropReason::no_atk;
    if (r.atk == hostPlayerId)
        return DropReason::host_shot;
    if (r.ty == 10 || r.src == 19)
        return DropReason::bleed;
    return DropReason::keep;
}

struct DdTgtSnap
{
    uintptr_t tgt[kViews]{};
    uint32_t id[kViews]{kInvalidId, kInvalidId, kInvalidId, kInvalidId};
    uintptr_t pup[kViews]{};
    uint64_t atMs = 0;
    uint8_t activeMask = 0;
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
struct alignas(64) DdViewQ
{
    SRWLOCK lock = SRWLOCK_INIT;
    std::atomic<uint64_t> sendAtMs{0};
    std::atomic<uint64_t> overflowDrops{0};
    std::atomic<uint64_t> idleDrops{0};
    uint32_t head = 0;
    uint32_t count = 0;
    int seq = 0;
    double sumKept = 0.0;
    DHitPod ring[kQCap]{};
};

struct State
{
    DdTgtSnap ring[kRingSlots]{};
    std::atomic<uint32_t> cur{0};
    DdViewQ views[kViews]{};

    static uint64_t stamp_nonzero(uint64_t tickMs) noexcept
    {
        return tickMs == 0 ? 1u : tickMs;
    }

    // Publish all kViews targets/puppets atomically into the next ring slot (GT writer only).
    // Initializes sendAtMs when a view's target becomes non-null (or sendAtMs == 0) so early hits
    // arriving before the first dmg_host_str(v) poll are never dropped by kIdleMs.
    void publish_views(const uintptr_t (&tgts)[kViews], const uint32_t (&ids)[kViews], const uintptr_t (&pups)[kViews],
                       uint64_t tickMs) noexcept
    {
        const uint32_t prevIdx = cur.load(std::memory_order_relaxed);
        const DdTgtSnap &prev = ring[prevIdx];
        const uint32_t nextIdx = (prevIdx + 1u) & (kRingSlots - 1u);
        DdTgtSnap &dst = ring[nextIdx];
        dst = DdTgtSnap{};
        const uint64_t stamp = stamp_nonzero(tickMs);
        dst.atMs = stamp;
        uint8_t mask = 0;
        for (int v = 0; v < kViews; ++v)
        {
            dst.tgt[v] = tgts[v];
            dst.id[v] = tgts[v] ? ids[v] : kInvalidId;
            dst.pup[v] = pups[v];
            if (tgts[v] != 0)
            {
                mask |= static_cast<uint8_t>(1u << v);
                if (prev.tgt[v] == 0 || views[v].sendAtMs.load(std::memory_order_relaxed) == 0)
                    views[v].sendAtMs.store(stamp, std::memory_order_release);
            }
        }
        dst.activeMask = mask;
        cur.store(nextIdx, std::memory_order_release);
    }

    void publish_1v1(uintptr_t tgt0, uint32_t id0, uintptr_t pup0, uint64_t tickMs) noexcept
    {
        uintptr_t tgts[kViews]{};
        uint32_t ids[kViews]{kInvalidId, kInvalidId, kInvalidId, kInvalidId};
        uintptr_t pups[kViews]{};
        tgts[0] = tgt0;
        ids[0] = id0;
        pups[0] = pup0;
        publish_views(tgts, ids, pups, tickMs);
    }

    void reset_view(int v) noexcept
    {
        if (v < 0 || v >= kViews)
            return;
        DdViewQ &q = views[v];
        AcquireSRWLockExclusive(&q.lock);
        q.head = 0;
        q.count = 0;
        q.seq = 0;
        q.sumKept = 0.0;
        ReleaseSRWLockExclusive(&q.lock);
        q.sendAtMs.store(0, std::memory_order_release);

        const uint32_t prevIdx = cur.load(std::memory_order_relaxed);
        const uint32_t nextIdx = (prevIdx + 1u) & (kRingSlots - 1u);
        DdTgtSnap &dst = ring[nextIdx];
        dst = ring[prevIdx];
        dst.tgt[v] = 0;
        dst.id[v] = kInvalidId;
        dst.pup[v] = 0;
        dst.activeMask &= static_cast<uint8_t>(~(1u << v));
        cur.store(nextIdx, std::memory_order_release);
    }

    void reset_all() noexcept
    {
        for (int v = 0; v < kViews; ++v)
        {
            DdViewQ &q = views[v];
            AcquireSRWLockExclusive(&q.lock);
            q.head = 0;
            q.count = 0;
            q.seq = 0;
            q.sumKept = 0.0;
            ReleaseSRWLockExclusive(&q.lock);
            q.sendAtMs.store(0, std::memory_order_release);
        }
        const uint32_t prevIdx = cur.load(std::memory_order_relaxed);
        const uint32_t nextIdx = (prevIdx + 1u) & (kRingSlots - 1u);
        ring[nextIdx] = DdTgtSnap{};
        cur.store(nextIdx, std::memory_order_release);
    }

    // Match entity pointer against published per-view targets (lock-free, any thread).
    // Guard unsigned underflow when cross-thread GetTickCount64() samples slightly ahead of GT's store.
    int match_target(uintptr_t ent, uint64_t nowMs, uint32_t &outExpectedId) const noexcept
    {
        if (ent == 0)
            return -1;
        const DdTgtSnap &s = ring[cur.load(std::memory_order_acquire)];
        if (s.activeMask == 0 || s.atMs == 0)
            return -1;
        if (nowMs >= s.atMs && (nowMs - s.atMs) >= kFreshMs)
            return -1;
        for (int v = 0; v < kViews; ++v)
        {
            if (s.tgt[v] == ent)
            {
                outExpectedId = s.id[v];
                return v;
            }
        }
        return -1;
    }

    bool match_puppet(uintptr_t ent) const noexcept
    {
        if (ent == 0)
            return false;
        const DdTgtSnap &s = ring[cur.load(std::memory_order_acquire)];
        for (int v = 0; v < kViews; ++v)
            if (s.pup[v] == ent)
                return true;
        return false;
    }

    // Push a filtered POD hit into view v's fixed ring (zero allocations).
    // Returns true if queued (caller notifies io_urgent_p0 outside lock).
    bool push_hit(int v, const DRaw &r, int64_t wnow, uint64_t tickMs) noexcept
    {
        if (v < 0 || v >= kViews)
            return false;
        DdViewQ &q = views[v];
        const uint64_t sa = q.sendAtMs.load(std::memory_order_acquire);
        if (sa == 0 || (tickMs > sa && (tickMs - sa) > kIdleMs))
        {
            q.idleDrops.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
        DHitPod h{};
        h.ms = wnow;
        h.r = r;
        h.logged = 0;
        AcquireSRWLockExclusive(&q.lock);
        if (++q.seq > 999999)
            q.seq = 1;
        h.seq = q.seq;
        if (q.count >= kQCap)
        {
            q.ring[q.head] = h;
            q.head = (q.head + 1u) & (kQCap - 1u);
            q.overflowDrops.fetch_add(1u, std::memory_order_relaxed);
        }
        else
        {
            const uint32_t tail = (q.head + q.count) & (kQCap - 1u);
            q.ring[tail] = h;
            ++q.count;
        }
        q.sumKept += r.f[0];
        ReleaseSRWLockExclusive(&q.lock);
        return true;
    }

    // Snapshot & prune view v's queue into caller stack buffer (releasing SRWLOCK before bone/send work).
    uint32_t drain_view(int v, int64_t wnow, uint64_t tickMs, int64_t keepMs, bool allowSend, DHitPod (&outHits)[kQCap],
                        uint8_t (&outNewlyLogged)[kQCap]) noexcept
    {
        if (v < 0 || v >= kViews)
            return 0;
        DdViewQ &q = views[v];
        q.sendAtMs.store(stamp_nonzero(tickMs), std::memory_order_release);
        uint32_t n = 0;
        AcquireSRWLockExclusive(&q.lock);
        while (q.count > 0 && wnow - q.ring[q.head].ms > keepMs)
        {
            q.head = (q.head + 1u) & (kQCap - 1u);
            --q.count;
        }
        if (!allowSend)
        {
            q.head = 0;
            q.count = 0;
        }
        else
        {
            n = q.count;
            for (uint32_t i = 0; i < n; ++i)
            {
                DHitPod &slot = q.ring[(q.head + i) & (kQCap - 1u)];
                outHits[i] = slot;
                if (slot.logged == 0)
                {
                    slot.logged = 1;
                    outNewlyLogged[i] = 1;
                }
                else
                {
                    outNewlyLogged[i] = 0;
                }
            }
        }
        ReleaseSRWLockExclusive(&q.lock);
        return n;
    }

    void take_stats(double &sumKeptOut, uint64_t &overflowOut, uint64_t &idleOut) noexcept
    {
        double sum = 0.0;
        uint64_t ov = 0;
        uint64_t id = 0;
        for (int v = 0; v < kViews; ++v)
        {
            DdViewQ &q = views[v];
            AcquireSRWLockExclusive(&q.lock);
            sum += q.sumKept;
            q.sumKept = 0.0;
            ReleaseSRWLockExclusive(&q.lock);
            ov += q.overflowDrops.exchange(0, std::memory_order_relaxed);
            id += q.idleDrops.exchange(0, std::memory_order_relaxed);
        }
        sumKeptOut = sum;
        overflowOut = ov;
        idleOut = id;
    }
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

inline void sanitize_bone(std::string &b)
{
    std::string o;
    o.reserve(b.size());
    for (char c : b)
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')
            o += c;
    b = o.empty() ? std::string("None") : std::move(o);
}

template <class ResolveBoneFn, class OnNewHitFn>
std::string format_nd_wire(const DHitPod *hits, const uint8_t *newlyLogged, uint32_t n, ResolveBoneFn &&resolveBone,
                           OnNewHitFn &&onNewHit)
{
    if (n == 0)
        return {};
    std::string out;
    out.reserve(static_cast<size_t>(n) * 160u);
    for (uint32_t i = 0; i < n; ++i)
    {
        const DHitPod &h = hits[i];
        const DRaw &r = h.r;
        std::string bone = r.bi != 0 ? resolveBone(r.bi) : std::string("None");
        sanitize_bone(bone);
        char t[520];
        std::snprintf(t, sizeof t, "%d,%lld,%u,%.7g,%.7g,%.7g,%.7g,%.7g,%u,%u,%u,%u,%u,%.7g,%.7g,%.7g,%.7g,%.7g,%.7g,",
                      h.seq, static_cast<long long>(h.ms), r.atk, r.f[0], r.f[1], r.f[2], r.f[3], r.f[4],
                      static_cast<unsigned>(r.ty), static_cast<unsigned>(r.src), static_cast<unsigned>(r.b7a),
                      static_cast<unsigned>(r.b7b), r.bn, r.v[0], r.v[1], r.v[2], r.v[3], r.v[4], r.v[5]);
        if (!out.empty())
            out += ";";
        out += t;
        out += bone;
        if (newlyLogged[i] != 0)
            onNewHit(h, bone);
    }
    return out.empty() ? out : "#ND:" + out;
}

template <class SendOkFn, class ResolveBoneFn, class OnNewHitFn>
std::string emit_host_nd(State &st, int v, int64_t wnow, uint64_t tickMs, int64_t keepMs, bool natdmgOn,
                         SendOkFn &&sendOk, ResolveBoneFn &&resolveBone, OnNewHitFn &&onNewHit,
                         uint32_t *sentCountOut = nullptr)
{
    if (v < 0 || v >= kViews)
        return {};
    const bool allow = natdmgOn && sendOk(v);
    DHitPod hits[kQCap]{};
    uint8_t newly[kQCap]{};
    const uint32_t n = st.drain_view(v, wnow, tickMs, keepMs, allow, hits, newly);
    if (sentCountOut)
        *sentCountOut = n;
    return format_nd_wire(hits, newly, n, std::forward<ResolveBoneFn>(resolveBone), std::forward<OnNewHitFn>(onNewHit));
}
} // namespace s2n_nd
