#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

namespace s2m::hitshield
{
inline constexpr uint32_t kUidLimit = 0x8000000u;
inline constexpr uint64_t kUidMask = 0x7FFFFFFull;
inline constexpr uint64_t kActiveBit = 1ull << 27;
inline constexpr uint64_t kClockMask = 0xFFFFFFFFFull;
inline constexpr uint64_t kClockSign = 1ull << 35;
inline constexpr int64_t kLeaseMs = 1500;
inline constexpr int64_t kSlackMs = 250;

inline uint64_t clock_ms() noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

inline uint64_t pack(uint32_t uid, uint64_t expireMs) noexcept
{
    return ((expireMs & kClockMask) << 28) | kActiveBit | (static_cast<uint64_t>(uid) & kUidMask);
}

inline int64_t diff36(uint64_t expireMs, uint64_t nowMs) noexcept
{
    const uint64_t raw = (expireMs - nowMs) & kClockMask;
    return (raw & kClockSign) != 0ull ? static_cast<int64_t>(raw | ~kClockMask) : static_cast<int64_t>(raw);
}

struct Shield
{
    std::atomic<uint64_t> state_{0};
    std::atomic<uint32_t> blocked_{0};

    bool arm_at(uint32_t uid, uint64_t nowMs, int64_t leaseMs = kLeaseMs) noexcept
    {
        if (uid == 0u || uid >= kUidLimit || leaseMs <= 0)
            return false;
        const int64_t clamped = leaseMs > kLeaseMs ? kLeaseMs : leaseMs;
        state_.store(pack(uid, nowMs + static_cast<uint64_t>(clamped)), std::memory_order_release);
        return true;
    }

    bool arm(uint32_t uid, int64_t leaseMs = kLeaseMs) noexcept
    {
        return arm_at(uid, clock_ms(), leaseMs);
    }

    void clear() noexcept
    {
        state_.store(0ull, std::memory_order_release);
    }

    template <class ClockFn> bool blocks_with_clock(uint32_t uid, ClockFn &&clockFn) noexcept
    {
        if (uid == 0u || uid >= kUidLimit)
            return false;
        const uint64_t s = state_.load(std::memory_order_acquire);
        if ((s & kActiveBit) == 0ull || (s & kUidMask) != static_cast<uint64_t>(uid))
            return false;
        const uint64_t nowMs = static_cast<uint64_t>(clockFn());
        const int64_t rem = diff36(s >> 28, nowMs);
        if (rem > 0 && rem <= kLeaseMs + kSlackMs)
        {
            blocked_.fetch_add(1u, std::memory_order_relaxed);
            return true;
        }
        return false;
    }

    bool blocks(uint32_t uid) noexcept
    {
        return blocks_with_clock(uid, clock_ms);
    }

    bool blocks_at(uint32_t uid, uint64_t nowMs) noexcept
    {
        return blocks_with_clock(uid, [nowMs]() noexcept { return nowMs; });
    }

    uint32_t blocked_count() const noexcept
    {
        return blocked_.load(std::memory_order_relaxed);
    }

    void reset_for_test() noexcept
    {
        state_.store(0ull, std::memory_order_release);
        blocked_.store(0u, std::memory_order_relaxed);
    }
};

inline Shield g_shield;
} // namespace s2m::hitshield
