#pragma once
// Relation mirror for a joined player's stand-in on the host. The stand-in is a different entity from the host's pawn,
// so an NPC can hold a different relation toward it. The mirror copies relations between the two, but a copy that
// turns an NPC hostile toward the host must only follow real provocation: otherwise an NPC the host holds friendly
// through a quest or script (the stand-in never receives that) would be turned hostile by the mirror.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace s2m::damage::relmir
{
// A hit dealt by the joiner counts as provocation this long.
constexpr double kProvokeSec = 30.0;
// A downed-player hold that just let go of an NPC leaves it alone this long: the restored relation is not a new
// opinion of the NPC and must not be mirrored.
constexpr double kSettleSec = 6.0;
constexpr size_t kMaxStamps = 256;
// Relation level (index of the game's RelationLevelRanges) above which the host counts an NPC as friendly.
constexpr int kNeutralLevel = 2;

// Last time something happened to a (slot, npc) pair; the oldest entry is dropped at the cap.
struct Stamps
{
    struct E
    {
        int slot;
        uint32_t npc;
        double at;
    };
    std::vector<E> v;

    void note(int slot, uint32_t npc, double now)
    {
        for (E &e : v)
            if (e.slot == slot && e.npc == npc)
            {
                e.at = now;
                return;
            }
        if (v.size() >= kMaxStamps)
        {
            auto old = std::min_element(v.begin(), v.end(), [](const E &a, const E &b) { return a.at < b.at; });
            *old = E{slot, npc, now};
            return;
        }
        v.push_back(E{slot, npc, now});
    }
    // True when the pair was noted within `windowSec` before `now` (and not in the future of `now`).
    bool recent(int slot, uint32_t npc, double now, double windowSec) const
    {
        for (const E &e : v)
            if (e.slot == slot && e.npc == npc)
                return now - e.at <= windowSec && now >= e.at;
        return false;
    }
    // True when any slot noted the npc within the window.
    bool recent_any(uint32_t npc, double now, double windowSec) const
    {
        for (const E &e : v)
            if (e.npc == npc && now - e.at <= windowSec && now >= e.at)
                return true;
        return false;
    }
    void prune(double now, double windowSec)
    {
        v.erase(std::remove_if(v.begin(), v.end(), [&](const E &e) { return now - e.at > windowSec || now < e.at; }),
                v.end());
    }
    void clear()
    {
        v.clear();
    }
};

enum class Copy
{
    none,
    to_host, // the NPC's relation toward the host takes the stand-in's value
    to_cli   // the NPC's relation toward the stand-in takes the host's value
};

// Why a copy to the host was allowed.
enum class Why
{
    none,
    damage, // the joiner hurt the NPC recently
    focus   // the NPC itself is going after the stand-in
};

// Provocation: damage always counts. The NPC attacking the stand-in counts only while the host does not hold it
// friendly: an NPC friendly to the host through a quest attacks the stand-in because the stand-in lacks that
// relation, which says nothing about the joiner having done anything to it.
inline Why provocation(bool damaged, bool focusedOnStandIn, int hostLevel)
{
    if (damaged)
        return Why::damage;
    if (focusedOnStandIn && hostLevel <= kNeutralLevel)
        return Why::focus;
    return Why::none;
}

// `vs`: NPC toward host, `vd`: NPC toward stand-in, `ld`: level of `vd`. A hostile stand-in relation is copied to
// the host only on provocation; the other direction is unchanged. `why` is evaluated lazily, only for a pair that
// would otherwise be copied to the host.
template <class WhyFn> inline Copy decide(int ld, int32_t vs, int32_t vd, int64_t tol, WhyFn &&why, Why &outWhy)
{
    outWhy = Why::none;
    const int64_t diff = static_cast<int64_t>(vs) - static_cast<int64_t>(vd);
    const int64_t dd = diff >= 0 ? diff : -diff;
    if (ld == 0 && diff > tol)
    {
        outWhy = why();
        return outWhy == Why::none ? Copy::none : Copy::to_host;
    }
    if (dd > tol && (ld != 0 || vs < vd))
        return Copy::to_cli;
    return Copy::none;
}
} // namespace s2m::damage::relmir
