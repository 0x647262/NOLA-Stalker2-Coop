#pragma once

// Ground loot rolled per peer. A static loot spawn point rolls its item
// independently on every peer, so a peer can take an item whose mesh the other
// peer never rolled at that spot. The same spawn point puts every roll at the
// same coordinate, so a taken key may bind to a visible item of another mesh
// when exactly one such item sits within the match radius.

#include <cmath>
#include <vector>

namespace s2m_items
{
namespace ground
{
inline constexpr double kXmeshRadius = 15.0;
inline constexpr double kXmeshMargin = 3.0;
// How long a pending take must have gone unmatched before another mesh is
// accepted: the same-mesh item may simply not have streamed in yet.
inline constexpr double kXmeshGrace = 8.0;

struct XCand
{
    double x = 0, y = 0, z = 0;
    bool hidden = false; // already hidden by the game or by us
    bool bound = false;  // already stands for another taken key
};

inline double xdist(const XCand &c, double x, double y, double z)
{
    return std::sqrt((c.x - x) * (c.x - x) + (c.y - y) * (c.y - y) + (c.z - z) * (c.z - z));
}

// Index of the one visible, unbound candidate within the radius of the key, or
// -1 when there is none or a second one lies within the margin of the nearest.
inline int xmesh_pick(const std::vector<XCand> &cands, double x, double y, double z)
{
    int best = -1;
    double first = kXmeshRadius + kXmeshMargin + 1.0;
    for (size_t i = 0; i < cands.size(); ++i)
    {
        if (cands[i].hidden || cands[i].bound)
            continue;
        const double d = xdist(cands[i], x, y, z);
        if (d < first)
        {
            first = d;
            best = (int)i;
        }
    }
    if (best < 0 || first > kXmeshRadius)
        return -1;
    for (size_t i = 0; i < cands.size(); ++i)
    {
        if ((int)i == best || cands[i].hidden || cands[i].bound)
            continue;
        if (xdist(cands[i], x, y, z) - first <= kXmeshMargin)
            return -1;
    }
    return best;
}

inline bool xmesh_due(double pendAge)
{
    return pendAge >= kXmeshGrace;
}
} // namespace ground
} // namespace s2m_items
