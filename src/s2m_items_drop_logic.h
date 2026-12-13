#pragma once
// Dropped-item motion policy: restore a drop that fell through the map, rate-cap a drop that keeps sliding, and
// decide when a moved drop's position is published again in the #IDS registry snapshot. Plain data and pure
// functions; the drop module owns the engine calls.

#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace s2m_items
{
namespace dropmot
{
// A drop counts as at rest after it has not moved for this long.
constexpr double kStillSec = 1.0;
// Movement with a gap shorter than this belongs to the same episode.
constexpr double kEpisodeGapSec = 1.0;
// Settled positions reach the registry snapshot at most this often, and every moved drop at least this often.
constexpr double kSettleScanSec = 1.0;
constexpr double kKeyframeSec = 5.0;
// Host-sent #IDM rows: one repeat after this delay covers a lost datagram; per call row limit.
constexpr double kEmitRepeatSec = 0.25;
constexpr size_t kEmitRowMax = 24;

// Per locally simulated drop.
struct Motion
{
    double bindAt = -1e9; // identity of the bound actor; a new bind starts a new history
    bool hasRest = false;
    double restX = 0, restY = 0, restZ = 0;
    double stillSince = -1.0; // < 0 while moving
    double episodeAt = -1e9;  // start of the current uninterrupted movement
    double lastSendAt = -1e9;
    int restores = 0;
};

inline void bind(Motion &m, double bindAt, double x, double y, double z)
{
    if (m.bindAt == bindAt)
        return;
    m = Motion{};
    m.bindAt = bindAt;
    m.hasRest = true;
    m.restX = x;
    m.restY = y;
    m.restZ = z;
}
inline void setRest(Motion &m, double x, double y, double z)
{
    m.hasRest = true;
    m.restX = x;
    m.restY = y;
    m.restZ = z;
}
// An item that is still for kStillSec becomes the rest point a fall is measured from.
inline void noteStill(Motion &m, double now, double x, double y, double z)
{
    if (m.stillSince < 0.0)
        m.stillSince = now;
    if (now - m.stillSince >= kStillSec)
        setRest(m, x, y, z);
}
inline void noteMoving(Motion &m)
{
    m.stillSince = -1.0;
}
// More than fallCm below the rest height (fallCm <= 0: guard off).
inline bool fell(const Motion &m, double z, double fallCm)
{
    return fallCm > 0.0 && m.hasRest && z < m.restZ - fallCm;
}
// Minimum seconds between two position updates: baseGap, or at least slideGap once the drop has been moving for
// more than slideAfter seconds without a pause (it is sliding or jittering). slideAfter <= 0: no cap.
inline double sendGap(const Motion &m, double now, double baseGap, double slideAfter, double slideGap)
{
    if (slideAfter > 0.0 && now - m.episodeAt > slideAfter)
        return std::max(baseGap, slideGap);
    return baseGap;
}
inline void noteSend(Motion &m, double now)
{
    if (now - m.lastSendAt > kEpisodeGapSec)
        m.episodeAt = now;
    m.lastSendAt = now;
}

// Published position of one registry entry (what the last #IDS body carried).
struct PubRow
{
    long long entSeq = -1;
    std::string sid;
    double x = 0, y = 0, z = 0, pitch = 0, yaw = 0, roll = 0;
    bool hasRot = false;
    long long posSeq = 0;
    int movePid = -1;
    long long seenSeq = 0;
    double seenAt = 0;
};
// True when the entry's live position must replace the published one: it moved, then stayed still for
// kStillSec (checked once per kSettleScanSec), or the keyframe is due.
inline bool pubStale(PubRow &p, long long livePosSeq, double now, bool settleTick, bool keyTick)
{
    if (livePosSeq != p.seenSeq)
    {
        p.seenSeq = livePosSeq;
        p.seenAt = now;
    }
    if (p.seenSeq == p.posSeq)
        return false;
    return keyTick || (settleTick && now - p.seenAt >= kStillSec);
}

// Last #IDM row sent for one entry.
struct EmitRow
{
    long long seq = 0;
    double at = 0;
    bool repeated = true;
};

struct State
{
    std::map<std::string, Motion> loc;
    std::map<std::string, PubRow> pub;
    std::map<std::string, EmitRow> em;
    double pubAt = -1e9, scanAt = -1e9;
    void clear()
    {
        *this = State{};
    }
};
} // namespace dropmot
} // namespace s2m_items
