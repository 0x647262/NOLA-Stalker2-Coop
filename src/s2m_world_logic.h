#pragma once
// Pure decisions behind the world module's wandering-actor mirror and hunt target choice. No engine, no Env:
// everything here is a function of its arguments so the offline suite can drive it directly.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace s2m::wl
{

// ---- Roaming detection -------------------------------------------------------------------------------------------
// One observation of an actor root per scan. An actor is a wanderer once its root made `kRoamSteps` consecutive
// bounded steps: each step longer than `thresholdCm` and no longer than a plausible walk over the elapsed time. A
// larger jump (streaming, a pool, a spawner placing the actor) or a scan with no movement starts the run over.
inline constexpr int kRoamSteps = 3;
struct RootObs
{
    double x = 0, y = 0, z = 0;
    double t = 0;  // when the position was sampled
    int steps = 0; // consecutive bounded steps ending at this observation
};

inline double dist3(double ax, double ay, double az, double bx, double by, double bz)
{
    const double dx = ax - bx, dy = ay - by, dz = az - bz;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// Folds a new root sample into `next` and returns true when the actor now counts as roaming. A sample less than a
// second after the previous one is too soon to judge and leaves the baseline untouched.
inline bool roam_observe(const RootObs *prev, double x, double y, double z, double now, double thresholdCm,
                         double maxCmPerSec, RootObs &next)
{
    next = RootObs{x, y, z, now, 0};
    if (!prev)
        return false;
    const double dt = now - prev->t;
    if (dt < 1.0)
    {
        next = *prev;
        return prev->steps >= kRoamSteps;
    }
    const double d = dist3(prev->x, prev->y, prev->z, x, y, z);
    if (d > thresholdCm && d <= maxCmPerSec * dt)
        next.steps = prev->steps + 1;
    return next.steps >= kRoamSteps;
}

// ---- Pose-stream tracks ------------------------------------------------------------------------------------------
// The follower keeps one track per host actor, identified by continuity of the pose stream: a new pose belongs to the
// track whose dead-reckoned position is closest, within a gate that grows with the time since its last pose.
struct TrackPose
{
    double x = 0, y = 0, z = 0;    // last host pose
    double vx = 0, vy = 0, vz = 0; // estimated velocity, cm/s
    double age = 0;                // seconds since that pose
};

inline double track_gate(double age, double baseCm, double perSecCm, double maxAge)
{
    return baseCm + perSecCm * std::min(std::max(age, 0.0), maxAge);
}

inline double track_distance(const TrackPose &t, double x, double y, double z, double maxAge)
{
    const double a = std::min(std::max(t.age, 0.0), maxAge);
    return dist3(t.x + t.vx * a, t.y + t.vy * a, t.z + t.vz * a, x, y, z);
}

// Index of the closest track whose distance is inside its gate; -1 when none matches.
inline int track_pick(const std::vector<TrackPose> &tracks, double x, double y, double z, double baseCm,
                      double perSecCm, double maxAge)
{
    int best = -1;
    double bd = 0;
    for (size_t i = 0; i < tracks.size(); ++i)
    {
        const double d = track_distance(tracks[i], x, y, z, maxAge);
        if (d > track_gate(tracks[i].age, baseCm, perSecCm, maxAge))
            continue;
        if (best < 0 || d < bd)
        {
            best = (int)i;
            bd = d;
        }
    }
    return best;
}

// ---- Hunt target ---------------------------------------------------------------------------------------------------
// A wandering anomaly whose prototype hunts slotted artifacts picks, among the players within hunt range, the one with
// the best artifact setup. Tiers come from the artifact prototypes (rank of the rarity). A player without a slotted
// artifact is never a target, as in the native scan.
struct HuntCand
{
    int64_t id = 0;
    double dist = 0;        // cm from the anomaly
    bool local = false;     // the host's own pawn (the native scan already considers it)
    std::vector<int> tiers; // one per slotted artifact
};

struct HuntPick
{
    int idx = -1;  // index into the candidate list, -1 when nobody qualifies
    int score = 0; // sum of the winner's tiers plus its artifact count, for logs
    int tied = 1;  // how many candidates shared the winning setup
};

// Descending tiers; the better setup has the larger best tier, then the larger second, and so on; with equal prefixes
// the longer list wins.
inline std::vector<int> hunt_setup(std::vector<int> tiers)
{
    std::sort(tiers.begin(), tiers.end(), [](int a, int b) { return a > b; });
    return tiers;
}

inline int hunt_setup_cmp(const std::vector<int> &a, const std::vector<int> &b)
{
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        if (a[i] != b[i])
            return a[i] > b[i] ? 1 : -1;
    if (a.size() != b.size())
        return a.size() > b.size() ? 1 : -1;
    return 0;
}

inline uint64_t hunt_hash(const std::string &ballKey, int64_t id)
{
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : ballKey)
        h = (h ^ c) * 1099511628211ULL;
    for (int i = 0; i < 8; ++i)
        h = (h ^ (uint64_t)(((uint64_t)id >> (i * 8)) & 0xFF)) * 1099511628211ULL;
    return h;
}

// `onlySlots` mirrors OnlyDetectSlotsArtifacts: when false the native scan also sees loose artifacts, which this
// rule does not model, so nobody is picked and the native behaviour stands. Equal setups are broken by a hash of the
// ball key and the player id: stable for as long as the same players tie, and independent of the list order.
inline HuntPick hunt_pick(const std::vector<HuntCand> &cands, double huntCm, bool onlySlots, const std::string &ballKey)
{
    HuntPick out;
    if (!onlySlots)
        return out;
    std::vector<int> pool;
    std::vector<std::vector<int>> setups(cands.size());
    for (size_t i = 0; i < cands.size(); ++i)
    {
        if (cands[i].tiers.empty() || cands[i].dist > huntCm)
            continue;
        setups[i] = hunt_setup(cands[i].tiers);
        if (pool.empty())
        {
            pool.push_back((int)i);
            continue;
        }
        const int c = hunt_setup_cmp(setups[i], setups[(size_t)pool[0]]);
        if (c > 0)
        {
            pool.clear();
            pool.push_back((int)i);
        }
        else if (c == 0)
        {
            pool.push_back((int)i);
        }
    }
    if (pool.empty())
        return out;
    int pick = pool[0];
    uint64_t bh = hunt_hash(ballKey, cands[(size_t)pick].id);
    for (int i : pool)
    {
        const uint64_t h = hunt_hash(ballKey, cands[(size_t)i].id);
        if (h < bh || (h == bh && cands[(size_t)i].id < cands[(size_t)pick].id))
        {
            bh = h;
            pick = i;
        }
    }
    out.idx = pick;
    out.tied = (int)pool.size();
    out.score = (int)setups[(size_t)pick].size();
    for (int t : setups[(size_t)pick])
        out.score += t;
    return out;
}

} // namespace s2m::wl
