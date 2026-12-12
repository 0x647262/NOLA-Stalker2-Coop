#pragma once

// Quest pickups that only the host can collect. A scripted pickup (an item the quest graph waits for)
// fires its quest node from the host's own pickup. When a guest takes it first, hiding the host's actor
// or granting the host a console copy of the item would skip that native pickup and strand the quest.
//
// `s2u_qpick.tsv` lists three kinds of rows, tab separated and headerless:
//   native  <item sid>                                    the host must collect this item itself
//   ground  <class> <mesh> <x> <y> <z> <radius cm>         a static world item only the host takes
//   listen  <node sid> <item sid> <count>                  the item a pickup node waits for in the host's inventory

#include <charconv>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace s2m_quest_pickup
{
struct Ground
{
    std::string cls, mesh;
    double x = 0, y = 0, z = 0, radius = 0;
};
struct Listen
{
    std::string item;
    int count = 0;
};
struct Table
{
    std::unordered_set<std::string> native;
    std::vector<Ground> ground;
    std::unordered_map<std::string, Listen> listen;
    bool empty() const
    {
        return native.empty() && ground.empty() && listen.empty();
    }
};

namespace detail
{
inline bool number(std::string_view s, double &out)
{
    const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
    return r.ec == std::errc() && r.ptr == s.data() + s.size() && std::isfinite(out);
}
} // namespace detail

// Returns the number of rows read; malformed rows are skipped.
inline int parse(std::string_view text, Table &t)
{
    t = Table();
    int rows = 0;
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.empty() || line[0] == '#')
            continue;
        std::string_view f[7];
        size_t n = 0;
        while (n < 7 && !line.empty())
        {
            const size_t tab = line.find('\t');
            f[n++] = line.substr(0, tab);
            if (tab == std::string_view::npos)
                break;
            line.remove_prefix(tab + 1);
        }
        if (n == 2 && f[0] == "native" && !f[1].empty())
        {
            t.native.emplace(f[1]);
            ++rows;
        }
        else if (n == 7 && f[0] == "ground" && !f[1].empty() && !f[2].empty())
        {
            Ground g;
            if (!detail::number(f[3], g.x) || !detail::number(f[4], g.y) || !detail::number(f[5], g.z) ||
                !detail::number(f[6], g.radius) || g.radius < 0)
                continue;
            g.cls.assign(f[1]);
            g.mesh.assign(f[2]);
            t.ground.push_back(std::move(g));
            ++rows;
        }
        else if (n == 4 && f[0] == "listen" && !f[1].empty() && !f[2].empty())
        {
            double c = 0;
            if (!detail::number(f[3], c) || c < 1 || c > 1e6 || c != std::floor(c))
                continue;
            t.listen[std::string(f[1])] = Listen{std::string(f[2]), (int)c};
            ++rows;
        }
    }
    return rows;
}

inline bool native_inv(const Table &t, std::string_view sid)
{
    return !t.native.empty() && t.native.count(std::string(sid)) != 0;
}

// True when a static item of `cls` and `mesh` rests within a ground row's radius of (x, y, z). The mesh must
// match as well: the same mesh also lies around the world as ordinary loot.
inline bool host_ground(const Table &t, double x, double y, double z, std::string_view cls, std::string_view mesh)
{
    for (const Ground &g : t.ground)
    {
        if (g.cls != cls || g.mesh != mesh)
            continue;
        const double dx = x - g.x, dy = y - g.y, dz = z - g.z;
        if (dx * dx + dy * dy + dz * dz <= g.radius * g.radius)
            return true;
    }
    return false;
}

inline const Listen *listen(const Table &t, std::string_view node)
{
    if (t.listen.empty())
        return nullptr;
    auto f = t.listen.find(std::string(node));
    return f == t.listen.end() ? nullptr : &f->second;
}
} // namespace s2m_quest_pickup
