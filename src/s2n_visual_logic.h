#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace s2n_vis
{

inline constexpr size_t kMaxHeldProps = 4;
inline constexpr double kPropsRefreshS = 0.25;

inline bool is_item_socket(std::string_view name) noexcept
{
    constexpr std::string_view kTarget = "jnt_item";
    if (name.size() != kTarget.size())
        return false;
    for (size_t i = 0; i < kTarget.size(); ++i)
    {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (static_cast<char>(std::tolower(c)) != kTarget[i])
            return false;
    }
    return true;
}

inline bool props_refresh_due(double now, double lastAt) noexcept
{
    return now < lastAt || (now - lastAt) + 1e-6 >= kPropsRefreshS;
}

inline bool props_frame_should_run(bool natprops, uint8_t heldCount) noexcept
{
    return natprops && heldCount > 0u;
}

template <class SlotT, class ResolveFn>
inline uint8_t compact_held_props(SlotT *slots, uint8_t count, ResolveFn &&isAlive) noexcept
{
    if (!slots || count == 0u)
        return 0u;
    const uint8_t lim = count > kMaxHeldProps ? static_cast<uint8_t>(kMaxHeldProps) : count;
    uint8_t out = 0u;
    for (uint8_t i = 0u; i < lim; ++i)
    {
        if (isAlive(slots[i]))
        {
            if (out != i)
                slots[out] = slots[i];
            ++out;
        }
    }
    for (uint8_t i = out; i < lim; ++i)
        slots[i] = SlotT{};
    return out;
}

inline constexpr float kShortMontMaxLenS = 0.25f;
inline constexpr double kShortMontCadenceS = 0.25;

struct ShortMontStep
{
    bool bumpSeq = false;
    bool loopHold = false;
};

inline ShortMontStep host_mont_step(bool natmshort, bool sameMontage, float prevPos, float curPos, bool secChanged,
                                    float seqLen, bool prevLoopHold, double now, double lastEmitAt) noexcept
{
    if (!sameMontage || secChanged)
        return {true, false};
    const bool isShort = natmshort && seqLen > 0.0f && seqLen < kShortMontMaxLenS;
    const bool wrapped = curPos + 0.05f < prevPos;
    if (!wrapped)
        return {false, isShort ? prevLoopHold : false};
    if (!isShort)
        return {true, false};
    const bool due = now < lastEmitAt || (now - lastEmitAt) + 1e-6 >= kShortMontCadenceS;
    return {due, true};
}

enum class ClientMontOp : uint8_t
{
    kPlay = 0,
    kSetPos = 1
};

struct ClientMontDecision
{
    ClientMontOp op = ClientMontOp::kPlay;
    float pos = 0.0f;
};

inline ClientMontDecision client_mont_action(bool natmshort, bool loopHold, bool isPlaying, bool isCur, bool canSync,
                                             double at) noexcept
{
    const float clampedAt = at > 0.0 ? static_cast<float>(at) : 0.0f;
    if (natmshort && isPlaying)
        return {ClientMontOp::kSetPos, loopHold ? 0.0f : clampedAt};
    if (canSync && isCur)
        return {ClientMontOp::kSetPos, clampedAt};
    return {ClientMontOp::kPlay, clampedAt};
}

inline constexpr int32_t kHitArrayMaxCap = 64;
inline constexpr size_t kHitElemMaxStride = 256;

struct HitRingResult
{
    bool ok = false;
    bool evicted = false;
    int32_t slot = -1;
};

// Zero-allocation / zero-Realloc fixed-capacity ring append for engine Hits TArray.
// When num >= max, evicts slot 0 in place so we never invoke GMalloc->Realloc on an engine array.
inline HitRingResult hit_ring_write(uint8_t *data, int32_t &num, int32_t max, size_t stride,
                                    const uint8_t *elem) noexcept
{
    if (!data || !elem || max <= 0 || max > kHitArrayMaxCap || num < 0 || num > max || stride == 0 ||
        stride > kHitElemMaxStride)
        return {};
    if (num < max)
    {
        const int32_t slot = num;
        std::memcpy(data + static_cast<size_t>(slot) * stride, elem, stride);
        ++num;
        return {true, false, slot};
    }
    if (max > 1)
        std::memmove(data, data + stride, static_cast<size_t>(max - 1) * stride);
    const int32_t slot = max - 1;
    std::memcpy(data + static_cast<size_t>(slot) * stride, elem, stride);
    return {true, true, slot};
}

inline bool hit_seq_accept(uint16_t rxSeq, bool &hasDone, uint16_t &doneSeq) noexcept
{
    if (rxSeq == 0u)
        return false;
    if (hasDone && rxSeq == doneSeq)
        return false;
    hasDone = true;
    doneSeq = rxSeq;
    return true;
}

enum class DdGateAction : uint8_t
{
    kAllow = 0,
    kKillBypass = 1,
    kBlockShield = 2,
    kBlockStimm = 3
};

inline DdGateAction dd_detour_gate(bool killBypass, bool shieldBlocks, bool isLocalPlayer, bool stimmBlocks) noexcept
{
    if (killBypass)
        return DdGateAction::kKillBypass;
    if (shieldBlocks)
        return DdGateAction::kBlockShield;
    if (isLocalPlayer && stimmBlocks)
        return DdGateAction::kBlockStimm;
    return DdGateAction::kAllow;
}

inline bool dd_apply_should_block(bool shieldBlocks) noexcept
{
    return shieldBlocks;
}

} // namespace s2n_vis
