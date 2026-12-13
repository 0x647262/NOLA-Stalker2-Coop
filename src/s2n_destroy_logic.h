#pragma once

// Deferred, guarded model destroy for NPC copies.
//
// The game's destroy-by-id call (XDestroyModel) tears the actor down inside the
// call and addresses the unit by a bare 32-bit id: 5 type bits and a 27-bit
// slot index, no generation. A slot is handed to the next unit as soon as the
// old one is gone, so an id kept by a copy record can name a different unit by
// the time it is used (the same id was seen on different host NPCs a few
// seconds apart), and a destroy issued while the engine is still walking its
// per-unit AI state in the same frame is a use-after-free in that walk.
//
// Destroys therefore go through a queue instead of running where they are
// decided:
//  - a destroy needs the copy's actor: with none, the game already dropped the
//    unit and an id-only destroy would hit whoever holds the slot now;
//  - it runs no earlier than the next tick, at most kPerTick per tick, so a
//    teleport that releases many copies tears them down over several frames;
//  - when it runs, the actor must still resolve and still carry the id;
//  - one copy is destroyed once, however many paths ask.

#include <algorithm>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace s2ndestroy
{
inline constexpr int kPerTick = 2;
inline constexpr double kMinAgeS = 0.2;
inline constexpr double kMaxAgeS = 15.0;
inline constexpr double kRecentS = 60.0;

enum class Skip : uint8_t
{
    None,      // the destroy was issued
    NoActor,   // no actor to identify the unit by
    Duplicate, // already queued or issued for this copy
    Expired,   // waited longer than kMaxAgeS
    ActorGone, // the actor no longer resolves
    StaleId,   // the actor now carries a different id
};

inline const char *skip_name(Skip s)
{
    switch (s)
    {
    case Skip::None:
        return "issued";
    case Skip::NoActor:
        return "no_actor";
    case Skip::Duplicate:
        return "duplicate";
    case Skip::Expired:
        return "expired";
    case Skip::ActorGone:
        return "actor_gone";
    case Skip::StaleId:
        return "stale_id";
    }
    return "?";
}

// What the drain decides once the actor has been looked up again.
inline Skip resolve_verdict(bool actorResolves, int32_t actorId, int32_t luid)
{
    if (!actorResolves)
        return Skip::ActorGone;
    if (actorId != luid)
        return Skip::StaleId;
    return Skip::None;
}

template <class Payload> struct Item
{
    int32_t luid = 0;
    uint64_t actor = 0; // identity of the actor the copy was spawned with
    uint32_t gen = 0;   // generation of the copy record that owned it
    double at = 0;
    Payload data{};
};

template <class Payload> class Queue
{
  public:
    // Skip::None when queued.
    // A request is a duplicate only when both the actor address and the copy
    // generation match: an address the allocator hands out again for a new
    // copy is a different request.
    Skip push(int32_t luid, uint64_t actor, uint32_t gen, bool haveActor, const Payload &data, double now)
    {
        if (!haveActor || actor == 0)
            return Skip::NoActor;
        prune(now);
        for (const Item<Payload> &i : q_)
            if (i.actor == actor && i.gen == gen)
                return Skip::Duplicate;
        for (const auto &r : done_)
            if (r.luid == luid && r.actor == actor && r.gen == gen)
                return Skip::Duplicate;
        Item<Payload> it;
        it.luid = luid;
        it.actor = actor;
        it.gen = gen;
        it.at = now;
        it.data = data;
        q_.push_back(std::move(it));
        return Skip::None;
    }

    // Runs due items in arrival order. `fn(item)` re-checks the unit and
    // returns Skip::None when it issued the destroy; `onSkip(item, why)` hears
    // every item that was dropped instead. At most kPerTick destroys are
    // issued per call. Returns the number issued.
    template <class Fn, class OnSkip> int drain(double now, Fn &&fn, OnSkip &&onSkip, int maxIssue = kPerTick)
    {
        int issued = 0;
        while (!q_.empty() && issued < maxIssue)
        {
            Item<Payload> &front = q_.front();
            const double age = now - front.at;
            if (age < kMinAgeS)
                break;
            Item<Payload> it = std::move(front);
            q_.pop_front();
            if (age > kMaxAgeS)
            {
                onSkip(it, Skip::Expired);
                continue;
            }
            const Skip s = fn(it);
            if (s == Skip::None)
            {
                ++issued;
                done_.push_back({it.luid, it.actor, it.gen, now});
            }
            else
                onSkip(it, s);
        }
        return issued;
    }

    size_t pending() const
    {
        return q_.size();
    }
    void clear()
    {
        q_.clear();
        done_.clear();
    }

  private:
    struct Done
    {
        int32_t luid;
        uint64_t actor;
        uint32_t gen;
        double at;
    };
    void prune(double now)
    {
        done_.erase(std::remove_if(done_.begin(), done_.end(), [&](const Done &d) { return now - d.at > kRecentS; }),
                    done_.end());
    }
    std::deque<Item<Payload>> q_;
    std::vector<Done> done_;
};

// Ids of copies that were lost with no actor to destroy. The game may still
// hold the unit; if an actor of the copy prototype that no copy owns turns up
// carrying one of these ids within kLostTtlS, it is that leftover and is
// destroyed through the queue. Bounded, oldest dropped first.
inline constexpr double kLostTtlS = 120.0;
inline constexpr size_t kLostMax = 64;

class LostIds
{
  public:
    void note(int32_t luid, double now)
    {
        if (luid == 0)
            return;
        prune(now);
        for (auto &e : v_)
            if (e.first == luid)
            {
                e.second = now;
                return;
            }
        if (v_.size() >= kLostMax)
            v_.erase(v_.begin());
        v_.emplace_back(luid, now);
    }
    // True once per noted id while it is still fresh; the id is forgotten.
    bool take(int32_t luid, double now)
    {
        for (size_t i = 0; i < v_.size(); ++i)
            if (v_[i].first == luid)
            {
                const bool fresh = now - v_[i].second <= kLostTtlS;
                v_.erase(v_.begin() + static_cast<std::ptrdiff_t>(i));
                return fresh;
            }
        return false;
    }
    bool empty() const
    {
        return v_.empty();
    }
    size_t size() const
    {
        return v_.size();
    }
    bool has(int32_t luid) const
    {
        for (const auto &e : v_)
            if (e.first == luid)
                return true;
        return false;
    }

  private:
    void prune(double now)
    {
        v_.erase(std::remove_if(v_.begin(), v_.end(),
                                [&](const std::pair<int32_t, double> &e) { return now - e.second > kLostTtlS; }),
                 v_.end());
    }
    std::vector<std::pair<int32_t, double>> v_;
};
} // namespace s2ndestroy
