#pragma once
// Dropped-item motion policy: restore a drop that fell through the map, rate-cap a drop that keeps sliding, and
// decide when a moved drop's position is published again in the #IDS registry snapshot. Plain data and pure
// functions; the drop module owns the engine calls.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace s2m_items
{
// Retired-drop tombstones. A local drop that is retired because another player took it leaves a short-lived marker.
// While it lives, a ground container that shows up at the same place with the same item (the retired actor coming
// back, or a replacement spawned by the game) is the item that was taken, so it is retired as well. Plain data and
// pure functions; the drop module owns the engine calls and the matching of meshes and sids.
namespace droptomb
{
constexpr double kTtlSec = 120.0;
constexpr double kRadiusCm = 300.0;
// How often the world is searched for a returning actor while a tombstone lives.
constexpr double kScanSec = 1.0;
// A replacement actor must have been in view this long before it is retired, so a drop the local player just made
// (not yet registered) is never taken for a ghost. The retired actor itself is retired at once.
constexpr double kSettleSec = 1.5;
constexpr size_t kMax = 16;
constexpr size_t kMaxSeen = 64;
// Containers already lying within the radius when a tombstone is made (world loot) are never its ghosts.
constexpr size_t kMaxPre = 32;
// One retired drop leaves one leftover copy at most. A tombstone retires this many replacement actors; a replacement
// that keeps coming back after that is something the engine recreates on its own, and retiring it again would only
// start a loop.
constexpr int kMaxReplacements = 1;

struct Tomb
{
    std::string sid, mesh;
    double x = 0, y = 0, z = 0;
    double at = 0;
    uint64_t obj = 0;       // the actor that was retired
    std::string actor;      // and its name
    std::set<uint64_t> pre; // addresses of the other containers within kRadiusCm at that moment
    int replaced = 0;       // replacement actors retired so far
    bool loopLogged = false;
};

struct Set
{
    std::vector<Tomb> t;
    std::map<uint64_t, double> seen; // first sighting of a replacement candidate, by actor handle
    std::set<std::string> logged;    // actors already reported
    double scanAt = -1e9;
};

inline void expire(Set &s, double now)
{
    s.t.erase(std::remove_if(s.t.begin(), s.t.end(), [&](const Tomb &t) { return now - t.at > kTtlSec; }), s.t.end());
    if (s.t.empty())
    {
        s.seen.clear();
        s.logged.clear();
    }
}
// Newest kMax tombstones are kept.
inline void add(Set &s, Tomb t, double now)
{
    expire(s, now);
    t.at = now;
    if (s.t.size() >= kMax)
        s.t.erase(s.t.begin());
    s.t.push_back(std::move(t));
}
// The retired actor itself coming back is always retired. A replacement only while the tombstone has budget left.
inline bool mayRetire(const Tomb &t, bool same)
{
    return same || t.replaced < kMaxReplacements;
}
inline double dist(const Tomb &t, double x, double y, double z)
{
    return std::sqrt((x - t.x) * (x - t.x) + (y - t.y) * (y - t.y) + (z - t.z) * (z - t.z));
}
// True once `obj` has been in view for kSettleSec; the first call starts the clock.
inline bool settled(Set &s, uint64_t obj, double now)
{
    if (s.seen.size() >= kMaxSeen && !s.seen.count(obj))
        s.seen.clear();
    const double first = s.seen.emplace(obj, now).first->second;
    return now - first >= kSettleSec;
}
inline bool firstReport(Set &s, const std::string &actor)
{
    if (s.logged.size() >= kMaxSeen)
        s.logged.clear();
    return s.logged.insert(actor).second;
}
} // namespace droptomb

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
    droptomb::Set tomb;
    double pubAt = -1e9, scanAt = -1e9;
    void clear()
    {
        *this = State{};
    }
};
} // namespace dropmot
} // namespace s2m_items
