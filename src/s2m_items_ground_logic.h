#pragma once

// Ground loot rolled per peer. A static loot spawn point rolls its item
// independently on every peer, so a peer can take an item whose mesh the other
// peer never rolled at that spot. The same spawn point puts every roll at the
// same coordinate, so a taken key may bind to a visible item of another mesh
// when exactly one such item sits within the match radius.
//
// The static loot spawn points of the game data (s2u_lootsp.tsv) give both peers
// the same anchor: a take binds to the item the other peer rolled at the same
// spawn point, whatever its mesh and wherever it settled within a metre.

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>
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

// A point belongs to a spawn point when that row is the nearest one within the radius and the next
// nearest is at least the margin farther away. An item resting on its spawn point (within the snap
// distance) only needs a small gap, so two spawn points a few centimetres apart each keep their own
// item; a point between them stays unresolved rather than guessed.
inline constexpr double kSpRadius = 100.0;
inline constexpr double kSpMargin = 10.0;
inline constexpr double kSpSnap = 3.0;
inline constexpr double kSpSnapGap = 3.0;
inline constexpr double kSpCell = 200.0;

struct SpRow
{
    std::string sid;
    char kind = 'P'; // P: pack of items, D: items dropped by a destructible
    double x = 0, y = 0, z = 0;
};

class SpTable
{
  public:
    // Rows are `sid kind x y z gen`, tab separated; malformed lines are skipped. Parsed in place: the only
    // allocations are the row vector, one string per row and the grid.
    void parse(std::string_view text)
    {
        rows_.clear();
        grid_.clear();
        rows_.reserve((size_t)std::count(text.begin(), text.end(), '\n') + 1);
        while (!text.empty())
        {
            const size_t end = text.find('\n');
            addLine(text.substr(0, end));
            text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        }
        grid_.reserve(rows_.size());
        for (size_t i = 0; i < rows_.size(); ++i)
            grid_[cellKey(cell(rows_[i].x), cell(rows_[i].y))].push_back((int)i);
    }
    size_t size() const
    {
        return rows_.size();
    }
    const SpRow &row(int i) const
    {
        return rows_[(size_t)i];
    }
    int resolve(double x, double y, double z) const
    {
        if (rows_.empty() || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return -1;
        int best = -1;
        double first = 1e30, second = 1e30;
        const int64_t cx = cell(x), cy = cell(y);
        for (int64_t i = cx - 1; i <= cx + 1; ++i)
            for (int64_t j = cy - 1; j <= cy + 1; ++j)
            {
                auto g = grid_.find(cellKey(i, j));
                if (g == grid_.end())
                    continue;
                for (int idx : g->second)
                {
                    const SpRow &r = rows_[(size_t)idx];
                    const double d = std::sqrt((r.x - x) * (r.x - x) + (r.y - y) * (r.y - y) + (r.z - z) * (r.z - z));
                    if (d < first)
                    {
                        second = first;
                        first = d;
                        best = idx;
                    }
                    else if (d < second)
                        second = d;
                }
            }
        if (best < 0 || first > kSpRadius)
            return -1;
        const double gap = second - first;
        return gap >= kSpMargin || (first <= kSpSnap && gap >= kSpSnapGap) ? best : -1;
    }

  private:
    static int64_t cell(double v)
    {
        return (int64_t)std::floor(v / kSpCell);
    }
    static uint64_t cellKey(int64_t cx, int64_t cy)
    {
        return ((uint64_t)(uint32_t)cx << 32) | (uint32_t)cy;
    }
    void addLine(std::string_view line)
    {
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        std::string_view f[5];
        for (std::string_view &field : f)
        {
            const size_t tab = line.find('\t');
            field = line.substr(0, tab);
            if (tab == std::string_view::npos)
            {
                // The last field of a short line: fewer than five fields is malformed.
                if (&field != &f[4])
                    return;
                break;
            }
            line.remove_prefix(tab + 1);
        }
        if (f[0].size() != 32 || f[1].size() != 1 || (f[1][0] != 'P' && f[1][0] != 'D'))
            return;
        double v[3];
        for (int i = 0; i < 3; ++i)
        {
            const std::string_view n = f[(size_t)i + 2];
            const auto r = std::from_chars(n.data(), n.data() + n.size(), v[i]);
            if (r.ec != std::errc() || r.ptr != n.data() + n.size() || !std::isfinite(v[i]))
                return;
        }
        SpRow r;
        r.sid.assign(f[0]);
        r.kind = f[1][0];
        r.x = v[0];
        r.y = v[1];
        r.z = v[2];
        rows_.push_back(std::move(r));
    }
    std::vector<SpRow> rows_;
    std::unordered_map<uint64_t, std::vector<int>> grid_;
};

struct SpCand
{
    double x = 0, y = 0, z = 0;
    int sp = -1;
    bool hidden = false;
    bool bound = false;
    bool sameMesh = false; // carries the mesh of the taken key
};

// The visible, unbound item that belongs to the taken key's spawn point: the one with the key's own
// mesh first, then the nearest. Several items can share a spawn point (a crate drops a few), and each
// take retires one of them.
inline int sp_pick(const std::vector<SpCand> &cands, int keySp, double x, double y, double z)
{
    int best = -1;
    for (size_t i = 0; i < cands.size(); ++i)
    {
        const SpCand &c = cands[i];
        if (keySp < 0 || c.sp != keySp || c.hidden || c.bound)
            continue;
        if (best < 0)
        {
            best = (int)i;
            continue;
        }
        const SpCand &b = cands[(size_t)best];
        if (c.sameMesh != b.sameMesh)
        {
            if (c.sameMesh)
                best = (int)i;
            continue;
        }
        const double dc = (c.x - x) * (c.x - x) + (c.y - y) * (c.y - y) + (c.z - z) * (c.z - z);
        const double db = (b.x - x) * (b.x - x) + (b.y - y) * (b.y - y) + (b.z - z) * (b.z - z);
        if (dc < db)
            best = (int)i;
    }
    return best;
}
} // namespace ground
} // namespace s2m_items
