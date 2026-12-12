#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace s2n_cli
{
// Self-verifying guard for native AActor spawn-ready bit filtering.
// Fails open automatically if the live local pawn disagrees with the bit offset,
// if the reflected bHidden canary is missing, or if 3 consecutive scans (>= 8 pawns) skip every actor.
struct SpawnWaitGuard
{
    static constexpr int kMinScanFailOpen = 8;
    static constexpr int kStreakFailOpen = 3;

    bool disabled = false;
    bool canaryChecked = false;
    int allSkipStreak = 0;

    void reset() noexcept
    {
        disabled = false;
        canaryChecked = false;
        allSkipStreak = 0;
    }

    bool active(bool flagOn) const noexcept
    {
        return flagOn && !disabled;
    }

    bool should_skip(bool flagOn, bool spawnReadyBit) const noexcept
    {
        return flagOn && !disabled && !spawnReadyBit;
    }

    // Returns true on transition to disabled (caller emits warning once).
    bool check_local_pawn(bool flagOn, bool localPawnSpawnReady) noexcept
    {
        if (!flagOn || disabled)
            return false;
        if (!localPawnSpawnReady)
        {
            disabled = true;
            return true;
        }
        return false;
    }

    // Boot canary on reflected AActor::bHidden offset. Returns true on transition to disabled.
    bool check_bhidden_canary(bool flagOn, int bHiddenOff) noexcept
    {
        if (!flagOn || disabled || canaryChecked)
            return false;
        canaryChecked = true;
        if (bHiddenOff < 0)
        {
            disabled = true;
            return true;
        }
        return false;
    }

    // Returns true on transition to disabled when 3 consecutive scans skip every candidate.
    bool note_scan(bool flagOn, int scanned, int skipped) noexcept
    {
        if (!flagOn || disabled)
            return false;
        if (scanned >= kMinScanFailOpen && skipped == scanned)
        {
            if (++allSkipStreak >= kStreakFailOpen)
            {
                disabled = true;
                return true;
            }
            return false;
        }
        allSkipStreak = 0;
        return false;
    }
};

// Tier-2 NPC clock fallback when two-way #CK/#CR clock sync is unavailable:
// 2 s / 16-sample sliding-window 2nd-minimum (outlier-resistant) with immediate 3-packet
// step-reset when raw - base > 1.5 s (eliminating pause/alt-tab stalls).
struct ClockFallback
{
    static constexpr int kCap = 16;
    static constexpr double kWinS = 2.0;
    static constexpr double kStepThreshS = 1.5;
    static constexpr int kStepNeed = 3;

    struct Sample
    {
        double at = 0.0;
        double raw = 0.0;
    };

    Sample buf[kCap]{};
    int n = 0;
    Sample stepBuf[kStepNeed]{};
    int stepStreak = 0;

    void reset() noexcept
    {
        n = 0;
        stepStreak = 0;
    }

    double base_now() const noexcept
    {
        if (n <= 0)
            return 0.0;
        if (n == 1)
            return buf[0].raw;
        double m1 = 1e300;
        double m2 = 1e300;
        for (int i = 0; i < n; ++i)
        {
            const double v = buf[i].raw;
            if (v < m1)
            {
                m2 = m1;
                m1 = v;
            }
            else if (v < m2)
            {
                m2 = v;
            }
        }
        return m2;
    }

    double push_and_age(double now, double raw) noexcept
    {
        int w = 0;
        for (int i = 0; i < n; ++i)
        {
            if (now >= buf[i].at - 1.0 && (now - buf[i].at) <= kWinS)
                buf[w++] = buf[i];
        }
        n = w;

        if (n > 0)
        {
            const double base = base_now();
            if (raw - base > kStepThreshS)
            {
                stepBuf[stepStreak++] = {now, raw};
                if (stepStreak >= kStepNeed)
                {
                    for (int i = 0; i < kStepNeed; ++i)
                        buf[i] = stepBuf[i];
                    n = kStepNeed;
                    stepStreak = 0;
                    const double newBase = base_now();
                    return std::clamp(raw - newBase + 0.03, 0.0, 3.0);
                }
                return std::clamp(raw - base + 0.03, 0.0, 3.0);
            }
            stepStreak = 0;
        }
        else
        {
            stepStreak = 0;
        }

        if (n >= kCap)
        {
            std::memmove(buf, buf + 1, static_cast<size_t>(kCap - 1) * sizeof(Sample));
            n = kCap - 1;
        }
        buf[n++] = {now, raw};
        const double base = base_now();
        return std::clamp(raw - base + 0.03, 0.0, 3.0);
    }
};

// 64-bit FNV-1a hashed into [-2147483647, -1] (never 0, never INT32_MIN, zero signed overflow).
inline uint64_t fnv1a_64(std::string_view s) noexcept
{
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s)
    {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

inline int32_t syn_uid_from_name(std::string_view nm) noexcept
{
    const uint64_t h = fnv1a_64(nm);
    const uint32_t mag = static_cast<uint32_t>(h % 0x7FFFFFFEu) + 1u;
    return -static_cast<int32_t>(mag);
}

// 3D cover proximity gate: 2.5x Schmitt hysteresis (enter <= enterCm, exit > 2.5*enterCm),
// vertical bound |dz| <= 120 cm, and 0.25 s mode-switch cooldown.
struct CoverNearGate
{
    static constexpr double kExitRatio = 2.5;
    static constexpr double kMaxDzCm = 120.0;
    static constexpr double kCooldownS = 0.25;

    bool active = false;
    double switchAt = -100.0;

    void reset() noexcept
    {
        active = false;
        switchAt = -100.0;
    }

    bool step(bool wantCov, double dxyCm, double absDzCm, double now, double enterCm) noexcept
    {
        if (!wantCov)
        {
            if (active)
            {
                active = false;
                switchAt = now;
            }
            return false;
        }
        if (enterCm <= 0.0)
        {
            active = true;
            return true;
        }
        if (absDzCm > kMaxDzCm)
        {
            if (active)
            {
                active = false;
                switchAt = now;
            }
            return false;
        }
        const double exitCm = enterCm * kExitRatio;
        const bool cdReady = (now - switchAt) >= kCooldownS;
        if (!active)
        {
            if (dxyCm <= enterCm && cdReady)
            {
                active = true;
                switchAt = now;
            }
        }
        else if (dxyCm > exitCm && cdReady)
        {
            active = false;
            switchAt = now;
        }
        return active;
    }
};

// Debounced 2-state vendor authority handoff (follow vs. talking) plus bounded
// soft-hold while a local trade/vendor UI is open.
struct VendHandState
{
    static constexpr double kReleaseDebounceS = 0.5;
    static constexpr double kMaxDistCm = 600.0;
    static constexpr double kTradeHoldCapS = 60.0;

    bool talking = false;
    double untalkSince = -1.0;
    double holdSince = -1.0;

    void reset() noexcept
    {
        talking = false;
        untalkSince = -1.0;
        holdSince = -1.0;
    }

    bool step(bool rawTalking, bool actorAlive, bool meAlive, double dist2dCm, double now) noexcept
    {
        const bool within = actorAlive && meAlive && dist2dCm <= kMaxDistCm;
        if (rawTalking && within)
        {
            talking = true;
            untalkSince = -1.0;
            return true;
        }
        if (!talking)
        {
            untalkSince = -1.0;
            return false;
        }
        if (!within)
        {
            talking = false;
            untalkSince = -1.0;
            holdSince = -1.0;
            return false;
        }
        if (untalkSince < 0.0)
            untalkSince = now;
        else if (now - untalkSince >= kReleaseDebounceS)
        {
            talking = false;
            untalkSince = -1.0;
            holdSince = -1.0;
        }
        return talking;
    }

    bool should_hold_lost(bool isVend, bool tradeOrVendOpen, bool actorAlive, bool meAlive, double dist2dCm,
                          double now) noexcept
    {
        if (!isVend || !talking || !tradeOrVendOpen || !actorAlive || !meAlive || dist2dCm > kMaxDistCm)
        {
            holdSince = -1.0;
            return false;
        }
        if (holdSince < 0.0)
            holdSince = now;
        return (now - holdSince) <= kTradeHoldCapS;
    }
};

// Bit-masked read-modify-write for a single reflected FBoolProperty field inside a struct byte.
inline uint8_t seat_rmw_byte(uint8_t cur, uint8_t readMask, uint8_t writeBit, bool on) noexcept
{
    return static_cast<uint8_t>((cur & static_cast<uint8_t>(~readMask)) | (on ? writeBit : 0u));
}

// Relax cls_cut HP cap for immortal vendor/trader pawns spawned via natvendnpc.
inline bool vend_hp_accept(float maxHp, float clsCut, bool isVendNpc) noexcept
{
    return maxHp > 0.f && (isVendNpc || maxHp < clsCut);
}

enum class VendSpawnAction : uint8_t
{
    kWait = 0,
    kSpawnProto = 1,
    kSpawnFallbackCopy = 2,
    kGiveUp = 3
};

// Decide whether a fixed/vendor NPC row may proceed to spawn_sid, wait for native streaming,
// or fall back to Nola_NpcCopy after bounded proto-SID failures.
inline VendSpawnAction vend_spawn_policy(bool natvendnpc, bool natfixcreate, bool isVend, bool isFixed, double waitAgeS,
                                         double natfixwaitS, bool sidHere, bool hasNsid, int vendTries, bool protoBad,
                                         bool copyFallbackOk) noexcept
{
    if (!isVend && !isFixed)
        return VendSpawnAction::kSpawnProto;
    if (isVend && natvendnpc && hasNsid)
    {
        if (!natfixcreate)
            return VendSpawnAction::kWait;
        const double needWait = sidHere ? std::max(natfixwaitS, 30.0) : natfixwaitS;
        if (waitAgeS < needWait)
            return VendSpawnAction::kWait;
        if (!protoBad && vendTries < 2)
            return VendSpawnAction::kSpawnProto;
        return copyFallbackOk ? VendSpawnAction::kSpawnFallbackCopy : VendSpawnAction::kGiveUp;
    }
    if (!natfixcreate)
        return VendSpawnAction::kWait;
    const double needWait = sidHere ? std::max(natfixwaitS, 30.0) : natfixwaitS;
    if (waitAgeS < needWait)
        return VendSpawnAction::kWait;
    if (!protoBad)
        return VendSpawnAction::kSpawnProto;
    return copyFallbackOk ? VendSpawnAction::kSpawnFallbackCopy : VendSpawnAction::kGiveUp;
}
} // namespace s2n_cli
