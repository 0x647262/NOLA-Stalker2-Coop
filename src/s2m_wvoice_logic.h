// Pure decision logic for mirrored NPC voice lines: the bounded per-NPC tables, the host's cut
// detection, and the receiver's stop and local-speech rules. No engine types, so the offline wshot
// test builds it directly.
#pragma once
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wvoice
{
// Host montage poll period; a cut is only called when the line still had more than two polls to run.
constexpr double kPoll = 0.2;
// A second mirrored line for the same NPC inside this window is dropped.
constexpr double kGap = 1.5;
// A mirrored voice component is forgotten after this long even if nothing stopped it.
constexpr double kCurTtl = 120.0;

// True when a montage that stopped at `pos` of `len` seconds ended early enough to be a real cut
// rather than its natural end (blend-out included).
inline bool cut(double pos, double len, double blend, double poll = kPoll)
{
    if (!(len > 0) || pos < 0)
        return false;
    return pos < len - (blend > 0 ? blend : 0) - 2 * poll;
}

// Last path segment without its `.Asset` suffix: the token a stop entry and the playing line share.
inline std::string leaf(std::string_view p)
{
    const size_t sl = p.rfind('/');
    const std::string_view t = sl == std::string_view::npos ? p : p.substr(sl + 1);
    const size_t d = t.find('.');
    return std::string(d == std::string_view::npos ? t : t.substr(0, d));
}

// Per-NPC rate gate. With stop handling on, a different line may replace the playing one at once.
inline bool gap_cap(bool hasLast, double sinceLast, bool stopOn, bool sameLeaf)
{
    return hasLast && sinceLast < kGap && !(stopOn && !sameLeaf);
}

// A mirrored line is muted when the receiver's own copy of the NPC is already speaking.
inline bool own_mute(bool ownOn, bool ownSpeaks)
{
    return ownOn && ownSpeaks;
}

// A local post of the mirrored line's own event this recently means the receiver's game already
// said it; the mirrored copy would be the second playback.
constexpr double kLocalDupWin = 1.5;

// `found`: the receiver's game posted the line's event; `age`: seconds since that post.
inline bool local_dup(bool found, double age)
{
    return found && age >= 0 && age <= kLocalDupWin;
}

// A local post of the line's event that starts after the mirrored component did, from some other
// game object, replaces the mirrored one. `postMs` and `startMs` share a coarse clock and `startMs`
// is taken once the mirrored post has returned, so a strictly later tick rules out NOLA's own post;
// `postObj` is the game object the local post went to and `compObj` the mirrored component's own.
inline bool local_replaces(bool live, bool found, uint64_t postMs, uint64_t startMs, uint64_t postObj, uint64_t compObj)
{
    return live && found && postMs > startMs && postObj != compObj;
}

// True for a Wwise event named like a spoken line (`VO_...`).
inline bool vo_name(std::string_view n)
{
    return n.size() > 3 && (n[0] == 'V' || n[0] == 'v') && (n[1] == 'O' || n[1] == 'o') && n[2] == '_';
}

// Wwise posts the receiver's own game made, newest last, kept for a few seconds so a mirrored line
// can be matched against what the receiver already played. Bounded in time and in count.
struct LocalPost
{
    uint32_t id = 0;
    uint64_t obj = 0, ms = 0;
};

class LocalPosts
{
  public:
    static constexpr uint64_t kKeepMs = 3000;
    static constexpr size_t kCap = 512;

    void add(const LocalPost &p, uint64_t nowMs)
    {
        prune(nowMs);
        if (v_.size() >= kCap)
            v_.erase(v_.begin());
        v_.push_back(p);
    }
    void prune(uint64_t nowMs)
    {
        size_t k = 0;
        while (k < v_.size() && nowMs > v_[k].ms && nowMs - v_[k].ms > kKeepMs)
            ++k;
        if (k)
            v_.erase(v_.begin(), v_.begin() + static_cast<std::ptrdiff_t>(k));
    }
    // Newest post of `id` at or after `sinceMs` that did not go to `exclObj` (0 excludes nothing).
    const LocalPost *latest(uint32_t id, uint64_t sinceMs = 0, uint64_t exclObj = 0) const
    {
        for (size_t i = v_.size(); i-- > 0;)
        {
            const LocalPost &p = v_[i];
            if (p.id == id && p.ms >= sinceMs && (exclObj == 0 || p.obj != exclObj))
                return &p;
        }
        return nullptr;
    }
    // Newest post of `id` at or after `sinceMs` for which `ok(post)` holds.
    template <class Pred> const LocalPost *latest_if(uint32_t id, uint64_t sinceMs, Pred &&ok) const
    {
        for (size_t i = v_.size(); i-- > 0;)
        {
            const LocalPost &p = v_[i];
            if (p.id == id && p.ms >= sinceMs && ok(p))
                return &p;
        }
        return nullptr;
    }
    size_t size() const
    {
        return v_.size();
    }

  private:
    std::vector<LocalPost> v_;
};

// A local post belongs to a mirrored line's NPC only when its game object resolves to an owner and that
// owner is the NPC's copy. An object that cannot be resolved is never tied, so it never dedupes.
inline bool tied(uint64_t ownerAddr, uint64_t actorAddr)
{
    return ownerAddr != 0 && ownerAddr == actorAddr;
}

// Insert-or-refresh map with a hard size cap. Going over the cap evicts the least recently used
// entry only, so one chatty NPC cannot wipe every other NPC's state. Pointers stay valid until the
// entry itself is evicted or erased.
template <class K, class V> class LruMap
{
  public:
    explicit LruMap(size_t cap) : cap_(cap ? cap : 1)
    {
    }

    V *find(const K &k)
    {
        auto it = idx_.find(k);
        if (it == idx_.end())
            return nullptr;
        items_.splice(items_.begin(), items_, it->second);
        return &it->second->second;
    }

    const V *peek(const K &k) const
    {
        auto it = idx_.find(k);
        return it == idx_.end() ? nullptr : &it->second->second;
    }

    V &put(const K &k, V v)
    {
        auto it = idx_.find(k);
        if (it != idx_.end())
        {
            it->second->second = std::move(v);
            items_.splice(items_.begin(), items_, it->second);
            return it->second->second;
        }
        items_.emplace_front(k, std::move(v));
        idx_[k] = items_.begin();
        while (items_.size() > cap_)
        {
            idx_.erase(items_.back().first);
            items_.pop_back();
        }
        return items_.front().second;
    }

    bool erase(const K &k)
    {
        auto it = idx_.find(k);
        if (it == idx_.end())
            return false;
        items_.erase(it->second);
        idx_.erase(it);
        return true;
    }

    size_t size() const
    {
        return items_.size();
    }
    bool empty() const
    {
        return items_.empty();
    }
    void clear()
    {
        items_.clear();
        idx_.clear();
    }

    // Visits entries oldest-use first; `fn(key, value)` returns true to drop the entry.
    template <class F> void prune(F &&fn)
    {
        for (auto it = items_.begin(); it != items_.end();)
        {
            if (fn(it->first, it->second))
            {
                idx_.erase(it->first);
                it = items_.erase(it);
            }
            else
                ++it;
        }
    }

  private:
    size_t cap_;
    std::list<std::pair<K, V>> items_;
    std::map<K, typename std::list<std::pair<K, V>>::iterator> idx_;
};

// The mirrored line an NPC is playing on this peer: the engine handle, its leaf token and start time.
template <class H> struct Playing
{
    H h{};
    std::string lf;
    double t = 0;
    // Wwise short id of the line's event, the start tick (ms) and the component's game object; zero when unknown.
    uint32_t id = 0;
    uint64_t ms = 0, obj = 0;
    // Address of the NPC copy the line plays on; zero when unknown.
    uint64_t actor = 0;
};

// Stops what `nm` is playing and forgets it. `alive(h)` is checked first because a finished
// auto-destroyed component is gone and must not be called. Returns true when a stop was issued.
template <class H, class Alive, class Stop>
bool stop_current(LruMap<std::string, Playing<H>> &cur, const std::string &nm, Alive &&alive, Stop &&stop)
{
    Playing<H> *p = cur.find(nm);
    if (!p)
        return false;
    const bool live = alive(p->h);
    if (live)
        stop(p->h);
    cur.erase(nm);
    return live;
}

// Host stop entry for line `lf`: it ends the NPC's playing line only if that is the same line.
// Entries of one batch arrive in key order, so a newer line's start can reach the receiver before
// the stop of the line it replaced; matching the leaf keeps that stop from cutting the newer line.
template <class H, class Alive, class Stop>
bool stop_if_leaf(LruMap<std::string, Playing<H>> &cur, const std::string &nm, const std::string &lf, Alive &&alive,
                  Stop &&stop)
{
    const Playing<H> *p = cur.peek(nm);
    if (!p || p->lf != lf)
        return false;
    return stop_current(cur, nm, alive, stop);
}
} // namespace wvoice
