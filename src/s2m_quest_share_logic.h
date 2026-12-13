#pragma once

// Shared quest pickups and the quest-item mirror. The shared-pickup ledger grants a peer its own copy of a quest
// item another peer picked up. The mirror reconciles a peer's quest items to the count the other side reports,
// and that count knows nothing about the grant: a host that spends its own copy (a key on a door, a note it turns
// in) reports zero and the mirror would take the guest's copy with it. The grant is therefore pinned: the mirror
// never lowers a peer's count below the copies the ledger gave it that the peer still holds. The peer's own
// consumption (it used the item, turned it in, put it away) releases the pin, so a real use still removes the item.

#include <algorithm>
#include <map>
#include <string>

namespace s2m_quest_share
{
struct Pins
{
    std::map<std::string, long long> n;

    // The ledger created `k` more copies of `sid` for this peer.
    void grant(const std::string &sid, long long k)
    {
        if (k > 0)
            n[sid] += k;
    }
    // The peer's own count of `sid` is now `have`. A pin never outlives the copies the peer holds.
    void follow(const std::string &sid, long long have)
    {
        auto it = n.find(sid);
        if (it == n.end())
            return;
        if (have <= 0)
            n.erase(it);
        else if (it->second > have)
            it->second = have;
    }
    // The peer's inventory was re-read from scratch (new pawn, load wait over): anything it used meanwhile is gone,
    // so every pin follows the fresh counts and a later re-give cannot revive it.
    template <class Counts> void rebase(const Counts &have)
    {
        for (auto it = n.begin(); it != n.end();)
        {
            auto h = have.find(it->first);
            const long long now = h == have.end() ? 0 : static_cast<long long>(h->second);
            if (now <= 0)
                it = n.erase(it);
            else
            {
                it->second = std::min(it->second, now);
                ++it;
            }
        }
    }
    // Copies of `sid` the mirror must leave alone while the peer holds `have`.
    long long held(const std::string &sid, long long have) const
    {
        auto it = n.find(sid);
        return it == n.end() ? 0 : std::max<long long>(0, std::min(it->second, have));
    }
    void clear()
    {
        n.clear();
    }
};

// What a peer claims to the host when it holds `n` and `hostKnown` is the host's own count. Pinned copies the host
// does not hold (it spent its own) are not a pickup to give back; any copy beyond them is.
inline int claim_count(int n, int held, int hostKnown)
{
    return std::max(0, n - std::max(0, held - hostKnown));
}

// The count the mirror may drive a peer to: the other side's target, never below the pinned copies.
inline int mirror_target(int target, long long held)
{
    return static_cast<int>(std::max<long long>(target, held));
}
} // namespace s2m_quest_share
