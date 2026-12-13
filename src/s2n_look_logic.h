#pragma once

// Accounting for dressing a spawned NPC copy from the host's look: what the generator look still
// lacks on the copy, whether that is a failure, and how many parts really had to be made. Pure
// helpers, no engine types.

#include <cstdint>
#include <string>
#include <unordered_map>

namespace s2nlg
{
// Why the host's generator look is not on the copy. `none` also covers "the host sent no generator".
enum class Miss
{
    none,
    gen_off,        // generator redress is not installed
    no_gen_obj,     // the copy has no generator object (yet)
    bad_look,       // the look's generator entry is malformed
    redress_failed, // the redress ran and the picks are not the host's
    picks_differ,   // the redress said ok but the copy's picks differ from the host's
    unmade          // the generator look is on, but parts the host shows could not be made
};

inline const char *miss_name(Miss m)
{
    switch (m)
    {
    case Miss::gen_off:
        return "gen_off";
    case Miss::no_gen_obj:
        return "no_gen_obj";
    case Miss::bad_look:
        return "bad_look";
    case Miss::redress_failed:
        return "redress_failed";
    case Miss::picks_differ:
        return "picks_differ";
    case Miss::unmade:
        return "unmade";
    default:
        return "none";
    }
}

// Host parts that had to be made on the copy in one pass, and what became of them.
struct Make
{
    int need = 0;     // host parts that had no matching component and so had to be made
    int made = 0;     // of those, made now
    int failed = 0;   // make_part returned nothing
    int capped = 0;   // not tried: the per-pass cap was reached
    int noroom = 0;   // not tried: the actor is at its component limit
    int own_face = 0; // not tried: the copy renders its own animated face, which is not the host's face part
    int unmade() const
    {
        return failed + capped + noroom + own_face;
    }
};

// Where the make loop stops for one more part.
enum class Stop
{
    go,
    capped,
    noroom
};
inline Stop make_stop(int made, int cap, bool room)
{
    if (made >= cap)
        return Stop::capped;
    return room ? Stop::go : Stop::noroom;
}

// How one host part relates to the copy's components.
enum class Need
{
    keep,   // not a generator part (prop, body root): left to the caller
    native, // the copy's own component already carries the mesh
    reuse,  // a part made on an earlier pass carries the mesh
    make,   // visible with a mesh, nothing carries it: it has to be made
    lost,   // visible with a mesh, nothing carries it and parts are not made: a missing part
    drop    // nothing to show
};
// `first_match`: -1 no component carries the mesh, 0 a native one does, 1 a made one does.
inline Need host_part_need(bool prop_or_root, int first_match, bool vis, bool has_mesh, bool can_make)
{
    if (prop_or_root)
        return Need::keep;
    if (first_match == 0)
        return Need::native;
    if (first_match == 1)
        return Need::reuse;
    if (vis && has_mesh)
        return can_make ? Need::make : Need::lost;
    return Need::drop;
}

// Outcome of one apply pass for a look that carries a generator.
inline Miss classify(bool host_gen, bool gen_applied, Miss apply_why, bool same_picks, const Make &mk)
{
    if (!host_gen)
        return Miss::none;
    if (!gen_applied)
        return apply_why == Miss::none ? Miss::redress_failed : apply_why;
    if (!same_picks)
        return Miss::picks_differ;
    return mk.unmade() > 0 ? Miss::unmade : Miss::none;
}

// Mismatches a miss adds to the pass. Any miss keeps the look open, so the caller applies it again
// (its retry cadence) instead of calling the copy done. Unmade parts are already counted as missing
// parts by the part-by-part comparison, so they add nothing here.
inline int mism_add(Miss m)
{
    return m == Miss::none || m == Miss::unmade ? 0 : 1;
}

// A copy that cannot take the host's generator look (a pick its table does not know, say) must not be
// redressed for life: after `kMissRetryMax` consecutive misses of the same host look the pass stops
// keeping the look open. One more `miss_open` call reports the give-up once.
constexpr int kMissRetryMax = 3;
struct MissBudget
{
    std::string gen;
    int n = 0;
    bool gave_up = false;
};
// True while a miss may keep the look open. `first_giveup` is set on the pass that gives up.
inline bool miss_open(MissBudget &b, const std::string &gen, Miss m, bool &first_giveup)
{
    first_giveup = false;
    if (m == Miss::none)
    {
        b = MissBudget{};
        return true;
    }
    if (m != Miss::redress_failed)
        return true; // data that may still arrive (no generator object yet) or picks that may still take
    if (b.gen != gen)
        b = MissBudget{gen, 0, false};
    if (++b.n <= kMissRetryMax)
        return true;
    first_giveup = !b.gave_up;
    b.gave_up = true;
    return false;
}

// Budgets per copy, keyed by actor address. A released copy goes back to the pool and its address is
// reused, so `forget` is called on release.
struct MissBook
{
    std::unordered_map<uintptr_t, MissBudget> b;
    bool open(uintptr_t key, const std::string &gen, Miss m, bool &first_giveup)
    {
        if (b.size() > 256)
            b.clear();
        const bool o = miss_open(b[key], gen, m, first_giveup);
        if (m == Miss::none)
            b.erase(key);
        return o;
    }
    bool gave_up(uintptr_t key, const std::string &gen) const
    {
        const auto it = b.find(key);
        return it != b.end() && it->second.gave_up && it->second.gen == gen;
    }
    void forget(uintptr_t key)
    {
        b.erase(key);
    }
};

// A miss is logged when it first appears and when its reason changes, not on every pass.
inline bool miss_is_new(std::string &last, Miss m)
{
    const std::string now = miss_name(m);
    if (m == Miss::none)
    {
        last.clear();
        return false;
    }
    if (last == now)
        return false;
    last = now;
    return true;
}
} // namespace s2nlg
