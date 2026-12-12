// Pure decision logic for mirrored NPC voice lines: the bounded per-NPC tables, the host's cut
// detection, and the receiver's stop and local-speech rules. No engine types, so the offline wshot
// test builds it directly.
#pragma once
#include <cstddef>
#include <list>
#include <map>
#include <string>
#include <string_view>
#include <utility>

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
