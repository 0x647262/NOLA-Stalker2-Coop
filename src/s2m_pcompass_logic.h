#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace pcomp
{
constexpr uint8_t kDeadBody = 14;
constexpr uint8_t kPartyLeader = 29;
constexpr uint8_t kHubLeader = 30;
constexpr int kViews = 4;
constexpr int kMaxDead = 64;
constexpr uint8_t kExplored = 3;
constexpr uint32_t kUidBase = 0x0BB00000u;
constexpr uint32_t kDeadUidBase = 0x0BB10000u;
constexpr uint32_t kMapUidBase = 0x0BB20000u;
constexpr uint32_t kUidNoObject = 0x8000000u;
constexpr uint32_t kUidReserved = 0xfffffff0u;
constexpr double kDeadNativeDedupeCm = 200.0;
constexpr double kDeadMoveCm = 100.0;
constexpr int kGridSide = 0x50;
constexpr int kGridCells = kGridSide * kGridSide;
constexpr double kGridCell = 10150.0;
constexpr uint32_t kNoCell = 0xffffffffu;
constexpr uint8_t kFadeMaskStock = 0x08;
constexpr uint8_t kFadeMaskPatched = 0x28;

inline uint8_t start_state(uint8_t st, bool on)
{
    return (on && st < kExplored) ? kExplored : st;
}

inline int32_t uid_for(int view)
{
    return static_cast<int32_t>(kUidBase + static_cast<uint32_t>(view));
}

inline bool synthetic(int32_t uid)
{
    uint32_t u = static_cast<uint32_t>(uid);
    return u >= kUidBase && u < kUidBase + kViews;
}

inline int view_of(int32_t uid)
{
    return synthetic(uid) ? static_cast<int>(static_cast<uint32_t>(uid) - kUidBase) : -1;
}

inline int32_t dead_uid_for(int slot)
{
    return static_cast<int32_t>(kDeadUidBase + static_cast<uint32_t>(slot));
}

inline bool is_dead_synthetic(int32_t uid)
{
    uint32_t u = static_cast<uint32_t>(uid);
    return u >= kDeadUidBase && u < kDeadUidBase + static_cast<uint32_t>(kMaxDead);
}

inline int dead_slot_of(int32_t uid)
{
    return is_dead_synthetic(uid) ? static_cast<int>(static_cast<uint32_t>(uid) - kDeadUidBase) : -1;
}

inline int32_t map_uid_for(int view)
{
    return static_cast<int32_t>(kMapUidBase + static_cast<uint32_t>(view));
}

inline bool is_map_synthetic(uint32_t uid)
{
    return uid >= kMapUidBase && uid < kMapUidBase + static_cast<uint32_t>(kViews);
}

inline int map_view_of(int32_t uid)
{
    uint32_t u = static_cast<uint32_t>(uid);
    return is_map_synthetic(u) ? static_cast<int>(u - kMapUidBase) : -1;
}

inline int grid_axis(double v)
{
    int i = static_cast<int>(v / kGridCell);
    if (i < 1)
        return 0;
    return i > kGridSide - 2 ? kGridSide - 1 : i;
}

inline uint32_t cell(double x, double y)
{
    return static_cast<uint32_t>(grid_axis(x) + grid_axis(y) * kGridSide);
}

inline bool cell_valid(uint32_t c)
{
    return c < static_cast<uint32_t>(kGridCells);
}

inline uint8_t marker_type(int v)
{
    return (v >= 1 && v <= 35) ? static_cast<uint8_t>(v) : kPartyLeader;
}

inline uint8_t map_marker_type(int v)
{
    return (v >= 1 && v <= 35) ? static_cast<uint8_t>(v) : 0;
}

inline uint8_t fade_byte(bool on, uint8_t mark = kPartyLeader)
{
    if (!on || mark < 24 || mark > 31)
        return kFadeMaskStock;
    return static_cast<uint8_t>(kFadeMaskStock | (1u << (mark - 24)));
}
inline bool fade_byte_known(uint8_t b, uint8_t mark = kPartyLeader)
{
    return b == kFadeMaskStock || b == kFadeMaskPatched || b == fade_byte(true, kHubLeader) ||
           b == fade_byte(true, mark);
}

struct Op
{
    bool add;
    int view;
    bool fresh;
};

using Flags = std::array<bool, kViews>;

inline std::vector<Op> plan(const Flags &present, const Flags &want, bool on)
{
    std::vector<Op> ops;
    for (int v = 0; v < kViews; ++v)
    {
        bool w = on && want[v];
        if (w)
            ops.push_back({true, v, !present[v]});
        else if (present[v])
            ops.push_back({false, v, false});
    }
    return ops;
}
} // namespace pcomp
