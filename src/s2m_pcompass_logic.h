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
constexpr int kWpMaxPerPeer = 16;
constexpr int kWpMaxSlots = kViews * kWpMaxPerPeer; // 64 slots x 2 parities = 128 UIDs (0x0BB30000..0x0BB3007F)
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

inline int32_t wp_slot_uid(int slot, int parity)
{
    return mark_uid(static_cast<int32_t>(kWpUidBase), slot, parity);
}

inline bool is_wp_synthetic(uint32_t uid)
{
    return mark_synthetic(static_cast<int32_t>(uid), static_cast<int32_t>(kWpUidBase), kWpMaxSlots);
}

inline int wp_slot_of(int32_t uid)
{
    return mark_view_of(uid, static_cast<int32_t>(kWpUidBase), kWpMaxSlots);
}

inline int wp_parity_of(int32_t uid)
{
    return mark_parity_of(uid, static_cast<int32_t>(kWpUidBase), kWpMaxSlots);
}

inline int32_t wp_uid_for(int view)
{
    return wp_slot_uid(view, 0);
}

inline int wp_view_of(int32_t uid)
{
    int sl = wp_slot_of(uid);
    return (sl >= 0 && sl < kViews) ? sl : -1;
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

// Multi-pin waypoint sync (up to 16 pins/peer, 64 slots total, keyed by (pid, remote_uid)).
struct WpPin
{
    int32_t uid = 0;
    uint8_t mark = kFollowLandmark;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct WpPeerWant
{
    int pid = -1;
    std::vector<WpPin> pins;
};

struct WpSlot
{
    bool used = false;
    int pid = -1;
    int32_t remote_uid = 0;
    uint8_t mark = kFollowLandmark;
    uint8_t parity = 0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

using WpSlotTable = std::array<WpSlot, kWpMaxSlots>;
using WpSlotFlags = std::array<bool, kWpMaxSlots>;

enum class WpSlotAction : uint8_t
{
    Create = 0,
    MoveInPlace,
    Recreate,
    Remove
};

struct WpSlotOp
{
    WpSlotAction action = WpSlotAction::Remove;
    int slot = 0;
    int32_t oldUid = 0;
    int32_t newUid = 0;
    int pid = -1;
    int32_t remote_uid = 0;
    uint8_t mark = kFollowLandmark;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

namespace detail
{
inline bool parse_wp_i32(std::string_view tok, int32_t &out)
{
    if (tok.empty() || tok.size() > 11)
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
    uint64_t v = 0;
    for (; i < tok.size(); ++i)
    {
        if (tok[i] < '0' || tok[i] > '9')
            return false;
        v = v * 10u + static_cast<uint64_t>(tok[i] - '0');
        if (v > 0x80000000ULL)
            return false;
    }
    if (neg)
    {
        if (v > 0x80000000ULL)
            return false;
        out = static_cast<int32_t>(0 - v);
    }
    else
    {
        if (v > 0x7FFFFFFFULL)
            return false;
        out = static_cast<int32_t>(v);
    }
    return true;
}
} // namespace detail

inline bool wp_pin_valid(const WpPin &p)
{
    return is_player_landmark(p.mark) && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
           std::fabs(p.x) <= kWpMaxCoordCm && std::fabs(p.y) <= kWpMaxCoordCm && std::fabs(p.z) <= kWpMaxCoordCm;
}

inline std::string format_wp_list(const std::vector<WpPin> &pins)
{
    std::vector<WpPin> clean;
    clean.reserve(pins.size());
    for (const auto &p : pins)
    {
        if (!wp_pin_valid(p))
            continue;
        bool dup = false;
        for (const auto &e : clean)
        {
            if (e.uid == p.uid)
            {
                dup = true;
                break;
            }
        }
        if (!dup)
            clean.push_back(p);
    }
    if (clean.empty())
        return {};
    // Stable sort by uid so unchanged pins never churn the wire payload.
    for (size_t i = 1; i < clean.size(); ++i)
    {
        WpPin key = clean[i];
        size_t j = i;
        while (j > 0 && clean[j - 1].uid > key.uid)
        {
            clean[j] = clean[j - 1];
            --j;
        }
        clean[j] = key;
    }
    if (clean.size() > static_cast<size_t>(kWpMaxPerPeer))
        clean.resize(static_cast<size_t>(kWpMaxPerPeer));
    std::string out;
    out.reserve(clean.size() * 36);
    for (size_t i = 0; i < clean.size(); ++i)
    {
        if (i > 0)
            out.push_back(';');
        char buf[80];
        long long ix = std::llround(clean[i].x);
        long long iy = std::llround(clean[i].y);
        long long iz = std::llround(clean[i].z);
        int n = std::snprintf(buf, sizeof buf, "%d,%u,%lld,%lld,%lld", static_cast<int>(clean[i].uid),
                              static_cast<unsigned>(clean[i].mark), ix, iy, iz);
        if (n <= 0 || static_cast<size_t>(n) >= sizeof buf)
            return {};
        out.append(buf, static_cast<size_t>(n));
    }
    return out;
}

inline bool parse_wp_list(std::string_view s, std::vector<WpPin> &out)
{
    out.clear();
    if (s.empty() || s == "0")
        return true;
    // Backward-compatible 1-pin format: "mark,x,y,z" (no ';' and 3 commas).
    if (s.find(';') == std::string_view::npos)
    {
        int commas = 0;
        for (char c : s)
            if (c == ',')
                ++commas;
        if (commas == 3)
        {
            WpState single{};
            if (!parse_wp(s, single))
                return false;
            if (single.on)
                out.push_back({0, single.mark, single.x, single.y, single.z});
            return true;
        }
    }
    size_t pos = 0;
    while (pos <= s.size())
    {
        size_t semi = s.find(';', pos);
        const bool last = (semi == std::string_view::npos);
        std::string_view item = s.substr(pos, last ? std::string_view::npos : semi - pos);
        if (item.empty())
        {
            out.clear();
            return false;
        }
        size_t c0 = item.find(',');
        size_t c1 = (c0 == std::string_view::npos) ? std::string_view::npos : item.find(',', c0 + 1);
        size_t c2 = (c1 == std::string_view::npos) ? std::string_view::npos : item.find(',', c1 + 1);
        size_t c3 = (c2 == std::string_view::npos) ? std::string_view::npos : item.find(',', c2 + 1);
        if (c3 == std::string_view::npos || item.find(',', c3 + 1) != std::string_view::npos)
        {
            out.clear();
            return false;
        }
        WpPin p{};
        if (!detail::parse_wp_i32(item.substr(0, c0), p.uid) ||
            !detail::parse_wp_u8(item.substr(c0 + 1, c1 - c0 - 1), p.mark) || !is_player_landmark(p.mark) ||
            !detail::parse_wp_coord(item.substr(c1 + 1, c2 - c1 - 1), p.x) ||
            !detail::parse_wp_coord(item.substr(c2 + 1, c3 - c2 - 1), p.y) ||
            !detail::parse_wp_coord(item.substr(c3 + 1), p.z))
        {
            out.clear();
            return false;
        }
        bool dup = false;
        for (const auto &e : out)
        {
            if (e.uid == p.uid)
            {
                dup = true;
                break;
            }
        }
        if (!dup && out.size() < static_cast<size_t>(kWpMaxPerPeer))
            out.push_back(p);
        if (last)
            break;
        pos = semi + 1;
    }
    return true;
}

inline std::vector<WpSlotOp> plan_wp_slots(WpSlotTable &slots, const WpSlotFlags &liveRec,
                                           const std::vector<WpPeerWant> &peers, bool on, double moveCm = kWpMoveCm)
{
    struct WantItem
    {
        int pid = -1;
        WpPin pin{};
    };
    std::vector<WantItem> wanted;
    if (on)
    {
        for (const auto &peer : peers)
        {
            if (peer.pid < 0)
                continue;
            int perPeer = 0;
            for (const auto &pin : peer.pins)
            {
                if (perPeer >= kWpMaxPerPeer || static_cast<int>(wanted.size()) >= kWpMaxSlots)
                    break;
                if (!wp_pin_valid(pin))
                    continue;
                bool dup = false;
                for (const auto &w : wanted)
                {
                    if (w.pid == peer.pid && w.pin.uid == pin.uid)
                    {
                        dup = true;
                        break;
                    }
                }
                if (dup)
                    continue;
                wanted.push_back({peer.pid, pin});
                ++perPeer;
            }
        }
    }

    auto want_index = [&](int pid, int32_t ruid) -> int {
        for (size_t i = 0; i < wanted.size(); ++i)
        {
            if (wanted[i].pid == pid && wanted[i].pin.uid == ruid)
                return static_cast<int>(i);
        }
        return -1;
    };

    std::vector<WpSlotOp> ops;

    // Pass 1: remove stale, cleared, or ghost records. Preserve slot.parity so immediate reuse allocates a new UID.
    for (int s = 0; s < kWpMaxSlots; ++s)
    {
        WpSlot &sl = slots[static_cast<size_t>(s)];
        const bool isLive = liveRec[static_cast<size_t>(s)];
        const bool stillWanted = on && sl.used && (want_index(sl.pid, sl.remote_uid) >= 0);
        if (!stillWanted)
        {
            if (isLive)
                ops.push_back({WpSlotAction::Remove, s, wp_slot_uid(s, sl.parity), 0, sl.pid, sl.remote_uid, sl.mark,
                               sl.x, sl.y, sl.z});
            const uint8_t keepParity = sl.parity;
            sl = WpSlot{};
            sl.parity = keepParity;
        }
    }

    // Pass 2: update existing slots (in-place move or parity-rotated recreate) and allocate fresh slots.
    const double move2 = moveCm * moveCm;
    for (const auto &w : wanted)
    {
        int found = -1;
        for (int s = 0; s < kWpMaxSlots; ++s)
        {
            const WpSlot &sl = slots[static_cast<size_t>(s)];
            if (sl.used && sl.pid == w.pid && sl.remote_uid == w.pin.uid)
            {
                found = s;
                break;
            }
        }
        if (found >= 0 && liveRec[static_cast<size_t>(found)])
        {
            WpSlot &sl = slots[static_cast<size_t>(found)];
            const double dx = sl.x - w.pin.x;
            const double dy = sl.y - w.pin.y;
            const double dz = sl.z - w.pin.z;
            const bool moved = (dx * dx + dy * dy + dz * dz) > move2;
            const bool markChanged = (sl.mark != w.pin.mark);
            const bool cellChanged = (cell(sl.x, sl.y) != cell(w.pin.x, w.pin.y));
            if (markChanged || (moved && cellChanged))
            {
                const int32_t oldUid = wp_slot_uid(found, sl.parity);
                sl.parity = static_cast<uint8_t>(mark_parity_next(sl.parity));
                const int32_t newUid = wp_slot_uid(found, sl.parity);
                sl.mark = w.pin.mark;
                sl.x = w.pin.x;
                sl.y = w.pin.y;
                sl.z = w.pin.z;
                ops.push_back({WpSlotAction::Recreate, found, oldUid, newUid, w.pid, w.pin.uid, w.pin.mark, w.pin.x,
                               w.pin.y, w.pin.z});
            }
            else if (moved)
            {
                const int32_t curUid = wp_slot_uid(found, sl.parity);
                sl.x = w.pin.x;
                sl.y = w.pin.y;
                sl.z = w.pin.z;
                ops.push_back({WpSlotAction::MoveInPlace, found, curUid, curUid, w.pid, w.pin.uid, w.pin.mark, w.pin.x,
                               w.pin.y, w.pin.z});
            }
            continue;
        }
        int targetSlot = found;
        if (targetSlot < 0)
        {
            for (int s = 0; s < kWpMaxSlots; ++s)
            {
                if (!slots[static_cast<size_t>(s)].used && !liveRec[static_cast<size_t>(s)])
                {
                    targetSlot = s;
                    break;
                }
            }
            if (targetSlot < 0)
            {
                for (int s = 0; s < kWpMaxSlots; ++s)
                {
                    if (!slots[static_cast<size_t>(s)].used)
                    {
                        targetSlot = s;
                        break;
                    }
                }
            }
        }
        if (targetSlot < 0)
            break;
        WpSlot &sl = slots[static_cast<size_t>(targetSlot)];
        sl.parity = static_cast<uint8_t>(mark_parity_next(sl.parity));
        const int32_t newUid = wp_slot_uid(targetSlot, sl.parity);
        sl.used = true;
        sl.pid = w.pid;
        sl.remote_uid = w.pin.uid;
        sl.mark = w.pin.mark;
        sl.x = w.pin.x;
        sl.y = w.pin.y;
        sl.z = w.pin.z;
        ops.push_back(
            {WpSlotAction::Create, targetSlot, 0, newUid, w.pid, w.pin.uid, w.pin.mark, w.pin.x, w.pin.y, w.pin.z});
    }
    return ops;
}
} // namespace pcomp
