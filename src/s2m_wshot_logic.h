#pragma once
// Pure decision logic for the shooting-audio module: per-frame flush gating,
// bounded per-epoch preload queueing and the idle gate that keeps the
// per-frame tick off the hot path when nothing changed.
//
// No engine types and no <Unreal/...>: the translation unit supplies the
// reflected work (asset lookup, root-set pinning, Wwise/Niagara warm-up).
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace s2m_wshot::wlogic
{
// ---- flush -------------------------------------------------------------
// Shared gate for batched NPC shot lines. Player shots bypass it: the
// priority-zero lane behind io_urgent_p0 is itself throttled at 16 ms.
constexpr double kFlushGap = 0.03;

// `PLY` or `PLY<n>` names a human player; anything else is an NPC.
bool is_ply_name(std::string_view nm);

// Queue keys are "<name>,s,<weapon>" (or "<name>,s,<weapon>" with a comma
// separated name field), so only the leading name decides ownership.
bool pend_key_ply(std::string_view key);

struct FlushPlan
{
    bool emit = false;
    bool ply = false;
};

// An empty tick never emits and must never advance the gate timestamp.
FlushPlan flush_plan(double now, double flushAt, bool hasPend, bool hasPlyPend, double gap = kFlushGap);

// ---- preload queue -----------------------------------------------------
constexpr std::size_t kPreloadCap = 16;
constexpr std::size_t kRootReserve = 32;
constexpr double kPreloadGap = 0.1;
constexpr int kPreloadPerStep = 2;

// Shared Wwise switches warm-up used by suppressed shots.
constexpr const char *kSilSwitch =
    "/Game/_STALKER2/Audio/WwiseAudio/Switches/Weapons/Silencer/Silencer-True.Silencer-True";
constexpr const char *kSilTail = "/Game/_STALKER2/Audio/WwiseAudio/Switches/Weapons/TailType/TailType-"
                                 "Tail_Silenced.TailType-Tail_Silenced";
constexpr const char *kSilRtpc = "/Game/_STALKER2/Audio/WwiseAudio/Game_Parameters/Weapons/SilencerRTPC.SilencerRTPC";

// Weapon family Niagara systems: the muzzle flash, the suppressed variant and
// the flying tracer projectile.
constexpr const char *kMuzzlePfx = "/Game/_Stalker_2/VFX/Weapons/MuzzleTP/";
constexpr const char *kSilFlashSmall = "/Game/_Stalker_2/VFX/Weapons/silencer/NS_MuzzleFlash_Silencer_Small."
                                       "NS_MuzzleFlash_Silencer_Small";
constexpr const char *kSilFlashMedium = "/Game/_Stalker_2/VFX/Weapons/silencer/NS_MuzzleFlash_Silencer_Medium."
                                        "NS_MuzzleFlash_Silencer_Medium";
constexpr const char *kTracePfx = "/Game/_Stalker_2/VFX/Weapons/a_Trace/";

std::string muzzle_path(std::string_view fam);
std::string trace_path(std::string_view fam);
std::string object_path(std::string_view pfx, std::string_view name);
bool sil_flash_small(std::string_view fam);

// `sk` is the weapon skeleton the path was queued for (empty for the shared
// switch warm-up), so a step can report which weapon it actually served.
struct PreloadItem
{
    std::string path;
    bool niagara = false;
    std::string sk;
};

// Bounded, order preserving and deduplicated per world epoch. A dropped item
// leaves its dedupe mark clear so a later poll can retry it after the queue
// drains.
struct PreloadQueue
{
    std::vector<PreloadItem> q;
    std::set<std::string> seen;
    std::uint64_t epoch = 0;

    bool add(std::string_view path, bool niagara = false, std::string_view sk = {});
    bool pop(PreloadItem &out);
    void forget(std::string_view path);
    void reset();
    bool epoch_begin(std::uint64_t ep);
    std::size_t size() const
    {
        return q.size();
    }
    bool known(std::string_view path) const
    {
        return seen.find(std::string(path)) != seen.end();
    }
};

// Preloading must never starve live shot pinning of root-set slots.
bool preload_headroom(std::size_t rooted, std::size_t maxRooted, std::size_t reserve = kRootReserve);
bool preload_due(double now, double nextAt);

// ---- asset miss cooldown ----------------------------------------------
// A lookup that failed while the AssetRegistry or the IoStore was still
// warming must not mute that asset for the rest of the world epoch: remember
// the attempt for a bounded window and retry it afterwards.
constexpr double kEvMissTtl = 10.0;
// A live shot retries earlier than the preload pass, so a miss recorded during
// the first preload steps cannot silence the session's opening shots.
constexpr double kEvMissLiveAge = 2.0;
constexpr std::size_t kEvMissCap = 256;

// Bounded path -> last-miss map. `sk` records the weapon skeleton the path was
// queued for so a fresh skeleton observation can invalidate exactly its own
// misses. Eviction is oldest-first so a flood of one-off paths cannot push a
// live weapon's cooldown out of the table.
struct MissCache
{
    struct Ent
    {
        double at = 0.0;
        std::uint64_t seq = 0;
        std::string sk;
    };
    std::map<std::string, Ent, std::less<>> m;
    std::uint64_t next = 1;

    bool is_cooling(std::string_view path, double now, double minAge = kEvMissTtl) const
    {
        auto it = m.find(path);
        return it != m.end() && now - it->second.at < minAge;
    }
    void record(std::string_view path, double now, std::string_view sk = {})
    {
        if (m.find(path) == m.end() && m.size() >= kEvMissCap)
        {
            auto old = m.begin();
            for (auto it = m.begin(); it != m.end(); ++it)
                if (it->second.seq < old->second.seq)
                    old = it;
            m.erase(old);
        }
        Ent &e = m[std::string(path)];
        e.at = now;
        e.seq = next++;
        e.sk.assign(sk);
    }
    void erase(std::string_view path)
    {
        m.erase(std::string(path));
    }
    // Drop every miss older than `ttl` and hand each expired path to the
    // caller, which owns the matching retry suppression (the preload queue's
    // dedupe set). The key is copied out before the erase so the callback may
    // touch this table. Returns the number of expired entries.
    template <typename Fn> std::size_t sweep_expired(double now, Fn &&onExpire, double ttl = kEvMissTtl)
    {
        std::size_t n = 0;
        for (auto it = m.begin(); it != m.end();)
        {
            if (now - it->second.at < ttl)
            {
                ++it;
                continue;
            }
            const std::string path = it->first;
            it = m.erase(it);
            ++n;
            onExpire(path);
        }
        return n;
    }
    void erase_sk(std::string_view sk)
    {
        if (sk.empty())
            return;
        for (auto it = m.begin(); it != m.end();)
        {
            if (it->second.sk == sk)
                it = m.erase(it);
            else
                ++it;
        }
    }
    void clear()
    {
        m.clear();
    }
    std::size_t size() const
    {
        return m.size();
    }
    bool empty() const
    {
        return m.empty();
    }
};

// ---- per-frame idle gate ----------------------------------------------
struct ViewState
{
    std::uint64_t snap = 0;
    int sess = 0;
};

// True when the per-frame receive pass has nothing to do: no queued FX retry,
// no world epoch change and no view whose snapshot sequence or session moved.
// A zero sequence means "no snapshot yet" and always runs the pass.
bool idle_skip(bool retryPending, bool epochChanged, const ViewState *cur, const ViewState *last, int nv);

// ---- inline implementations -------------------------------------------
inline bool is_ply_name(std::string_view nm)
{
    if (nm.size() < 3 || nm.size() >= 8)
        return false;
    if (nm.compare(0, 3, "PLY") != 0)
        return false;
    for (std::size_t i = 3; i < nm.size(); ++i)
        if (nm[i] < '0' || nm[i] > '9')
            return false;
    return true;
}

inline bool pend_key_ply(std::string_view key)
{
    const std::size_t comma = key.find(',');
    return is_ply_name(comma == std::string_view::npos ? key : key.substr(0, comma));
}

inline FlushPlan flush_plan(double now, double flushAt, bool hasPend, bool hasPlyPend, double gap)
{
    FlushPlan p;
    if (!hasPend)
        return p;
    if (hasPlyPend)
    {
        p.emit = true;
        p.ply = true;
        return p;
    }
    p.emit = now - flushAt >= gap;
    return p;
}

inline std::string object_path(std::string_view pfx, std::string_view obj)
{
    std::string s(pfx);
    s.append(obj);
    s.push_back('.');
    s.append(obj);
    return s;
}

inline std::string muzzle_path(std::string_view fam)
{
    std::string n = "NS_MuzzleTP_";
    n.append(fam);
    return object_path(kMuzzlePfx, n);
}

inline std::string trace_path(std::string_view fam)
{
    std::string n = "NS_Projectile_NPC_";
    n.append(fam);
    return object_path(kTracePfx, n);
}

inline bool sil_flash_small(std::string_view fam)
{
    return fam == "H" || fam == "P";
}

inline bool PreloadQueue::add(std::string_view path, bool niagara, std::string_view sk)
{
    if (path.empty())
        return false;
    std::string key(path);
    if (seen.find(key) != seen.end())
        return false;
    if (q.size() >= kPreloadCap)
        return false;
    seen.insert(std::move(key));
    q.push_back(PreloadItem{std::string(path), niagara, std::string(sk)});
    return true;
}

inline bool PreloadQueue::pop(PreloadItem &out)
{
    if (q.empty())
        return false;
    out = std::move(q.front());
    q.erase(q.begin());
    return true;
}

inline void PreloadQueue::forget(std::string_view path)
{
    seen.erase(std::string(path));
}

inline void PreloadQueue::reset()
{
    q.clear();
    seen.clear();
    epoch = 0;
}

inline bool PreloadQueue::epoch_begin(std::uint64_t ep)
{
    if (ep == epoch)
        return false;
    epoch = ep;
    q.clear();
    seen.clear();
    return true;
}

inline bool preload_headroom(std::size_t rooted, std::size_t maxRooted, std::size_t reserve)
{
    return rooted + reserve < maxRooted;
}

inline bool preload_due(double now, double nextAt)
{
    return now >= nextAt;
}

inline bool idle_skip(bool retryPending, bool epochChanged, const ViewState *cur, const ViewState *last, int nv)
{
    if (retryPending || epochChanged)
        return false;
    for (int v = 0; v < nv; ++v)
    {
        if (cur[v].snap == 0 || cur[v].snap != last[v].snap || cur[v].sess != last[v].sess)
            return false;
    }
    return true;
}
} // namespace s2m_wshot::wlogic
