#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace pcomp
{
constexpr uint8_t kFollowLandmark = 5;
constexpr uint8_t kPlayerLandmarkDanger = 6;
constexpr uint8_t kPlayerLandmarkRadiation = 7;
constexpr uint8_t kPlayerLandmarkLoot = 8;
constexpr uint8_t kPlayerLandmarkAnomaly = 9;
constexpr uint8_t kPlayerLandmarkMin = kFollowLandmark;
constexpr uint8_t kPlayerLandmarkMax = kPlayerLandmarkAnomaly;
constexpr uint8_t kDeadBody = 14;
constexpr uint8_t kPartyLeader = 29;
constexpr uint8_t kHubLeader = 30;
constexpr int kViews = 4;
constexpr int kMaxDead = 64;
constexpr uint8_t kExplored = 3;
constexpr uint32_t kUidBase = 0x0BB00000u;
constexpr uint32_t kDeadUidBase = 0x0BB10000u;
constexpr uint32_t kMapUidBase = 0x0BB20000u;
constexpr uint32_t kWpUidBase = 0x0BB30000u;
constexpr uint32_t kUidNoObject = 0x8000000u;
constexpr uint32_t kUidReserved = 0xfffffff0u;
constexpr double kDeadNativeDedupeCm = 450.0;
constexpr double kCellHystCm = 300.0;
constexpr double kDeadMoveCm = 100.0;
constexpr double kWpMoveCm = 100.0;
constexpr double kWpMaxCoordCm = 1e7;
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

inline int32_t wp_uid_for(int view)
{
    return static_cast<int32_t>(kWpUidBase + static_cast<uint32_t>(view));
}

inline bool is_wp_synthetic(uint32_t uid)
{
    return uid >= kWpUidBase && uid < kWpUidBase + static_cast<uint32_t>(kViews);
}

inline int wp_view_of(int32_t uid)
{
    uint32_t u = static_cast<uint32_t>(uid);
    return is_wp_synthetic(u) ? static_cast<int>(u - kWpUidBase) : -1;
}

// The compass HUD binds each marker widget to its UID for a whole UI tick, so removing and re-adding
// the same UID inside one frame can leave the widget drawing the pre-rebucket position. Every view
// therefore owns two UIDs and each recreate alternates them, which guarantees the add never aliases
// the delete that just happened in that same tick.
constexpr int kMarkParities = 2;

inline int32_t mark_uid(int32_t base, int view, int parity)
{
    return static_cast<int32_t>(static_cast<uint32_t>(base) +
                                static_cast<uint32_t>(view * kMarkParities + (parity & 1)));
}

inline bool mark_synthetic(int32_t uid, int32_t base, int views)
{
    uint32_t d = static_cast<uint32_t>(uid) - static_cast<uint32_t>(base);
    return d < static_cast<uint32_t>(views * kMarkParities);
}

inline int mark_view_of(int32_t uid, int32_t base, int views)
{
    if (!mark_synthetic(uid, base, views))
        return -1;
    return static_cast<int>((static_cast<uint32_t>(uid) - static_cast<uint32_t>(base)) / kMarkParities);
}

inline int mark_parity_of(int32_t uid, int32_t base, int views)
{
    if (!mark_synthetic(uid, base, views))
        return -1;
    return static_cast<int>((static_cast<uint32_t>(uid) - static_cast<uint32_t>(base)) % kMarkParities);
}

inline int mark_parity_next(int parity)
{
    return parity ^ 1;
}

inline bool is_any_synthetic(uint32_t uid)
{
    int32_t s = static_cast<int32_t>(uid);
    return synthetic(s) || mark_synthetic(s, static_cast<int32_t>(kUidBase), kViews) || is_dead_synthetic(s) ||
           is_map_synthetic(uid) || is_wp_synthetic(uid);
}

inline bool is_player_landmark(uint8_t mark)
{
    return mark >= kPlayerLandmarkMin && mark <= kPlayerLandmarkMax;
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

inline bool cell_crossed_hyst(uint32_t curCell, double x, double y, double hystCm = kCellHystCm)
{
    if (!cell_valid(curCell))
        return true;
    int cx = static_cast<int>(curCell % static_cast<uint32_t>(kGridSide));
    int cy = static_cast<int>(curCell / static_cast<uint32_t>(kGridSide));
    int nx = grid_axis(x);
    int ny = grid_axis(y);
    if (nx == cx && ny == cy)
        return false;
    if (std::abs(nx - cx) > 1 || std::abs(ny - cy) > 1)
        return true;
    auto axis_past = [hystCm](int c, double v) {
        double lo = (c <= 0) ? -1e18 : static_cast<double>(c) * kGridCell;
        double hi = (c >= kGridSide - 1) ? 1e18 : static_cast<double>(c + 1) * kGridCell;
        return v <= lo - hystCm || v >= hi + hystCm;
    };
    return (nx != cx && axis_past(cx, x)) || (ny != cy && axis_past(cy, y));
}

// While the World Map page is open the game tears down the removed marker widget immediately but does
// not spawn a widget for the recreated UID until the page is closed and reopened, so the peer icon
// vanishes from the open map. A needed recreate is parked (`pend`) and flushed on the first tick after
// the page closes, bypassing the one-second rebuild wait so the icon reappears promptly.
struct RebucketGate
{
    bool pend = false;
    bool run = false;
};

inline RebucketGate rebucket_gate(bool mapOpen, bool needRecreate, bool pend, bool waited)
{
    if (mapOpen)
        return {needRecreate, false};
    return {false, needRecreate && (pend || waited)};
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

struct WpState
{
    bool on = false;
    uint8_t mark = kFollowLandmark;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

using WpStates = std::array<WpState, kViews>;

namespace detail
{
inline bool parse_wp_u8(std::string_view tok, uint8_t &out)
{
    if (tok.empty() || tok.size() > 3)
        return false;
    unsigned v = 0;
    for (char c : tok)
    {
        if (c < '0' || c > '9')
            return false;
        v = v * 10u + static_cast<unsigned>(c - '0');
    }
    if (v > 255u)
        return false;
    out = static_cast<uint8_t>(v);
    return true;
}

inline bool parse_wp_coord(std::string_view tok, double &out)
{
    if (tok.empty() || tok.size() > 24)
        return false;
    size_t i = 0;
    bool neg = false;
    if (tok[i] == '-')
    {
        neg = true;
        ++i;
    }
    else if (tok[i] == '+')
    {
        ++i;
    }
    if (i >= tok.size())
        return false;
    double val = 0.0;
    bool anyDigit = false;
    while (i < tok.size() && tok[i] >= '0' && tok[i] <= '9')
    {
        anyDigit = true;
        val = val * 10.0 + static_cast<double>(tok[i] - '0');
        if (val > kWpMaxCoordCm * 2.0)
            return false;
        ++i;
    }
    if (i < tok.size() && tok[i] == '.')
    {
        ++i;
        bool fracDigit = false;
        double scale = 0.1;
        while (i < tok.size() && tok[i] >= '0' && tok[i] <= '9')
        {
            fracDigit = true;
            val += static_cast<double>(tok[i] - '0') * scale;
            scale *= 0.1;
            ++i;
        }
        if (!fracDigit)
            return false;
    }
    if (!anyDigit || i != tok.size())
        return false;
    if (neg)
        val = -val;
    if (!std::isfinite(val) || std::fabs(val) > kWpMaxCoordCm)
        return false;
    out = val;
    return true;
}
} // namespace detail

inline std::string format_wp(bool on, double x, double y, double z, uint8_t mark = kFollowLandmark)
{
    if (!on || !is_player_landmark(mark))
        return {};
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
        return {};
    if (std::fabs(x) > kWpMaxCoordCm || std::fabs(y) > kWpMaxCoordCm || std::fabs(z) > kWpMaxCoordCm)
        return {};
    char buf[64];
    long long ix = std::llround(x);
    long long iy = std::llround(y);
    long long iz = std::llround(z);
    int n = std::snprintf(buf, sizeof(buf), "%u,%lld,%lld,%lld", static_cast<unsigned>(mark), ix, iy, iz);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(buf))
        return {};
    return std::string(buf, static_cast<size_t>(n));
}

inline bool parse_wp(std::string_view s, WpState &out)
{
    out = WpState{};
    if (s.empty() || s == "0")
        return true;
    size_t c0 = s.find(',');
    if (c0 == std::string_view::npos)
        return false;
    size_t c1 = s.find(',', c0 + 1);
    if (c1 == std::string_view::npos)
        return false;
    size_t c2 = s.find(',', c1 + 1);
    if (c2 == std::string_view::npos)
        return false;
    if (s.find(',', c2 + 1) != std::string_view::npos)
        return false;
    uint8_t mark = 0;
    double x = 0.0, y = 0.0, z = 0.0;
    if (!detail::parse_wp_u8(s.substr(0, c0), mark) || !is_player_landmark(mark))
        return false;
    if (!detail::parse_wp_coord(s.substr(c0 + 1, c1 - c0 - 1), x) ||
        !detail::parse_wp_coord(s.substr(c1 + 1, c2 - c1 - 1), y) || !detail::parse_wp_coord(s.substr(c2 + 1), z))
        return false;
    out.on = true;
    out.mark = mark;
    out.x = x;
    out.y = y;
    out.z = z;
    return true;
}

enum class WpAction : uint8_t
{
    Create = 0,
    Move,
    Remove
};

struct WpOp
{
    WpAction action = WpAction::Remove;
    int view = 0;
    uint8_t mark = kFollowLandmark;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

inline bool wp_moved(const WpState &a, const WpState &b, double threshCm = kWpMoveCm)
{
    double dx = a.x - b.x;
    double dy = a.y - b.y;
    double dz = a.z - b.z;
    return (dx * dx + dy * dy + dz * dz) > (threshCm * threshCm);
}

inline std::vector<WpOp> plan_wp(const WpStates &present, const WpStates &want, bool on, double moveCm = kWpMoveCm)
{
    std::vector<WpOp> ops;
    for (int v = 0; v < kViews; ++v)
    {
        const WpState &p = present[v];
        const WpState &w = want[v];
        bool wantOn =
            on && w.on && is_player_landmark(w.mark) && std::isfinite(w.x) && std::isfinite(w.y) && std::isfinite(w.z);
        if (!wantOn)
        {
            if (p.on)
                ops.push_back({WpAction::Remove, v, p.mark, p.x, p.y, p.z});
            continue;
        }
        if (!p.on)
            ops.push_back({WpAction::Create, v, w.mark, w.x, w.y, w.z});
        else if (p.mark != w.mark || wp_moved(p, w, moveCm))
            ops.push_back({WpAction::Move, v, w.mark, w.x, w.y, w.z});
    }
    return ops;
}
} // namespace pcomp
