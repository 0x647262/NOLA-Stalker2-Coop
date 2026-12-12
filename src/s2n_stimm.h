#pragma once
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <vector>

namespace s2n_stimm
{
inline constexpr size_t kSrcCap = 256;
inline constexpr size_t kTyCap = 64;

inline int64_t clock_ms() noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

inline bool parse_u32_exact(std::string_view tok, uint32_t &out) noexcept
{
    if (tok.empty())
        return false;
    uint32_t v = 0;
    const char *first = tok.data();
    const char *last = first + tok.size();
    const auto res = std::from_chars(first, last, v);
    if (res.ec != std::errc{} || res.ptr != last)
        return false;
    out = v;
    return true;
}

struct Gate
{
    std::array<uint64_t, kSrcCap> mask_{};
    std::atomic<int64_t> expireMs_{0};
    std::atomic<bool> loaded_{false};
    std::atomic<uint32_t> blocked_{0};
    std::atomic<uint32_t> passed_{0};
    std::atomic<uint32_t> lastSrcTy_{0};

    template <class RowT> size_t load_tsv(const std::vector<RowT> &rows) noexcept
    {
        if (loaded_.load(std::memory_order_acquire) || expireMs_.load(std::memory_order_acquire) != 0)
            return 0;
        mask_.fill(0ull);
        size_t applied = 0;
        for (const auto &r : rows)
        {
            if (r.key.size() != 2)
                continue;
            uint32_t src = 0;
            uint32_t ty = 0;
            uint32_t on = 0;
            if (!parse_u32_exact(r.key[0], src) || !parse_u32_exact(r.key[1], ty) || !parse_u32_exact(r.v, on))
                continue;
            if (src >= kSrcCap || ty >= kTyCap || on > 1u)
                continue;
            if (on == 1u)
                mask_[src] |= (1ull << ty);
            else
                mask_[src] &= ~(1ull << ty);
            ++applied;
        }
        loaded_.store(true, std::memory_order_release);
        return applied;
    }

    bool arm_until(int64_t expireMs) noexcept
    {
        if (expireMs <= 0)
            return false;
        expireMs_.store(expireMs, std::memory_order_release);
        return true;
    }

    bool arm_for(int64_t durationMs, int64_t nowMs) noexcept
    {
        if (durationMs <= 0 || nowMs < 0)
            return false;
        return arm_until(nowMs + durationMs);
    }

    bool arm_for_now(int64_t durationMs) noexcept
    {
        return arm_for(durationMs, clock_ms());
    }

    void disarm() noexcept
    {
        expireMs_.store(0, std::memory_order_release);
    }

    bool blocks(uint8_t src, uint8_t ty, int64_t nowMs) noexcept
    {
        const int64_t exp = expireMs_.load(std::memory_order_acquire);
        if (exp <= 0 || nowMs >= exp)
            return false;
        if (ty >= kTyCap)
        {
            passed_.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
        if ((mask_[src] & (1ull << ty)) != 0ull)
        {
            blocked_.fetch_add(1u, std::memory_order_relaxed);
            lastSrcTy_.store((static_cast<uint32_t>(src) << 8) | static_cast<uint32_t>(ty), std::memory_order_relaxed);
            return true;
        }
        passed_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    bool blocks_now(uint8_t src, uint8_t ty) noexcept
    {
        const int64_t exp = expireMs_.load(std::memory_order_acquire);
        if (exp <= 0)
            return false;
        return blocks(src, ty, clock_ms());
    }

    bool is_loaded() const noexcept
    {
        return loaded_.load(std::memory_order_acquire);
    }

    uint32_t blocked_count() const noexcept
    {
        return blocked_.load(std::memory_order_relaxed);
    }

    uint32_t passed_count() const noexcept
    {
        return passed_.load(std::memory_order_relaxed);
    }

    uint32_t last_src_ty() const noexcept
    {
        return lastSrcTy_.load(std::memory_order_relaxed);
    }

    void reset_for_test() noexcept
    {
        expireMs_.store(0, std::memory_order_release);
        loaded_.store(false, std::memory_order_release);
        mask_.fill(0ull);
        blocked_.store(0u, std::memory_order_relaxed);
        passed_.store(0u, std::memory_order_relaxed);
        lastSrcTy_.store(0u, std::memory_order_relaxed);
    }
};

inline Gate g_gate;
} // namespace s2n_stimm
