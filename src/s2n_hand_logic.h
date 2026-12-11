#pragma once

// Hand/glove slot selection for a canonicalized armor generator pick.
//
// A generator can roll a faction-specific hand SID (SIRCAA, Ward, scientists)
// that must survive canonicalization. Collapsing every unknown pick into the
// generic gloves loses the slot outright whenever that generic SID is absent
// from the generator's table, and an NPC without a hand entry is rendered
// handless. The canonical SID is therefore only the first candidate; the rolled
// pick remains the fallback.

#include <cstdint>
#include <string>

namespace s2nhand
{
inline bool is_hand_sid(const std::string &s)
{
    return s.rfind("Han_", 0) == 0 || s.rfind("Glo_", 0) == 0;
}

// Known factions are remapped to the gloves their canonical suit uses; any
// other valid Han_*/Glo_* pick is kept as rolled.
inline std::string canonical(const std::string &rolled)
{
    if (!is_hand_sid(rolled))
        return {};
    if (rolled == "Glo_gen_01_g")
        return "Glo_gen_01_g";
    if (rolled.rfind("Glo_sci_01_", 0) == 0 || rolled == "Han_02_b")
        return "Glo_sci_01_a";
    if (rolled.rfind("Glo_tec_01_", 0) == 0)
        return "Glo_tec_01_a";
    return rolled;
}

struct Pick
{
    std::string first;    // canonical SID to try first
    std::string fallback; // rolled pick when the canonical SID is unknown
};

inline Pick pick(const std::string &rolled)
{
    Pick p;
    p.first = canonical(rolled);
    if (!p.first.empty() && p.first != rolled)
        p.fallback = rolled;
    return p;
}

// Resolves the slot through the generator table: canonical first, rolled pick
// second, nothing last. `lookup` returns 0 for an unknown SID.
template <class Lookup> inline uint32_t resolve(const std::string &rolled, Lookup lookup)
{
    const Pick p = pick(rolled);
    if (p.first.empty())
        return 0;
    if (uint32_t id = static_cast<uint32_t>(lookup(p.first)))
        return id;
    if (!p.fallback.empty())
        return static_cast<uint32_t>(lookup(p.fallback));
    return 0;
}
} // namespace s2nhand
