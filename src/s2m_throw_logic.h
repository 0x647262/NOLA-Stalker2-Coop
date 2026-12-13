#pragma once
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace s2m_throw::lg
{
// Entry kinds on the wire: 'b' bolt, 'g' grenade thrown by the sending player, 'n' grenade thrown by an NPC on the
// sending (host) side. A previous-build receiver accepts only 'b' and 'g', so it drops an 'n' entry whole; the entry
// keeps the same ten fields otherwise. A bolt is always the player's.
inline bool is_grenade(char k)
{
    return k == 'g' || k == 'n';
}
inline bool is_npc(char k)
{
    return k == 'n';
}
inline const char *kind_name(char k)
{
    return k == 'b' ? "bolt" : k == 'n' ? "npc_grenade" : "grenade";
}

struct Ent
{
    int seq = 0;
    char k = 0;
    char st = 0;
    double x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0;
    std::string path;
    // Seconds since the throw ended ('r' landed, 'x' exploded); negative when unknown. Only ended entries
    // carry it, in the otherwise unused vertical velocity (see wire_vz), so peers on the previous build
    // read the same ten fields and ignore it.
    double age = -1;
};

// An ended entry has no velocity, so its vz slot carries the age as -(tenths of a second) - 1: always <= -1,
// which a previous-build host (always 0 there) never sends and a previous-build receiver never reads.
inline double wire_vz(const Ent &e)
{
    if (e.st == 'f' || e.age < 0)
        return e.vz;
    return -1.0 - std::round(std::min(e.age, 600.0) * 10.0);
}

inline std::string fmt_line(const char *f, ...)
{
    char b[1024];
    va_list a, a2;
    va_start(a, f);
    va_copy(a2, a);
    int n = std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    if (n < 0)
    {
        va_end(a2);
        return std::string();
    }
    if (static_cast<size_t>(n) < sizeof b)
    {
        va_end(a2);
        return std::string(b, static_cast<size_t>(n));
    }
    std::string out(static_cast<size_t>(n), '\0');
    int n2 = std::vsnprintf(out.data(), out.size() + 1, f, a2);
    va_end(a2);
    if (n2 < 0)
        return std::string();
    out.resize(static_cast<size_t>(std::min(n2, n)));
    return out;
}

inline bool path_ok(const std::string &p)
{
    if (p.size() > 200)
        return false;
    for (char c : p)
    {
        bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '/' ||
                  c == '.' || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

inline std::string ent_str(const Ent &e)
{
    char b[200];
    std::snprintf(b, sizeof b, "%d,%c,%c,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,", e.seq, e.k, e.st, e.x, e.y, e.z, e.vx, e.vy,
                  wire_vz(e));
    return std::string(b) + (path_ok(e.path) ? e.path : std::string());
}

inline std::string tag_str(const std::vector<Ent> &v)
{
    std::string s;
    for (size_t i = 0; i < v.size(); ++i)
        s += (i ? ";" : "") + ent_str(v[i]);
    return s;
}

inline bool num_ok(const std::string &s, double &out)
{
    if (s.empty() || s.size() > 24)
        return false;
    char *e = nullptr;
    out = std::strtod(s.c_str(), &e);
    return e && *e == 0 && std::isfinite(out);
}

inline std::vector<std::string> cut(const std::string &s, char sep)
{
    std::vector<std::string> o;
    size_t a = 0;
    while (true)
    {
        size_t b = s.find(sep, a);
        o.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos)
            break;
        a = b + 1;
    }
    return o;
}

inline std::vector<Ent> parse(const std::string &s)
{
    std::vector<Ent> out;
    if (s.empty() || s.size() > 4000)
        return out;
    for (const std::string &part : cut(s, ';'))
    {
        auto f = cut(part, ',');
        if (f.size() != 10 || f[1].size() != 1 || f[2].size() != 1)
            continue;
        Ent e;
        double sq = 0;
        if (!num_ok(f[0], sq) || sq < 1 || sq > 9999)
            continue;
        e.seq = (int)sq;
        e.k = f[1][0];
        e.st = f[2][0];
        if (e.k != 'b' && e.k != 'g' && e.k != 'n')
            continue;
        if (e.st != 'f' && e.st != 'r' && e.st != 'x')
            continue;
        double *d[6] = {&e.x, &e.y, &e.z, &e.vx, &e.vy, &e.vz};
        bool ok = true;
        for (int i = 0; i < 6 && ok; ++i)
            ok = num_ok(f[3 + i], *d[i]);
        if (!ok || !path_ok(f[9]))
            continue;
        if (e.st != 'f' && e.vz <= -1)
        {
            e.age = (-e.vz - 1.0) / 10.0;
            e.vz = 0;
        }
        e.path = f[9];
        out.push_back(e);
        if (out.size() >= 8)
            break;
    }
    return out;
}

inline void fly(const Ent &e, double dt, double maxDt, double &x, double &y, double &z)
{
    if (dt < 0)
        dt = 0;
    if (dt > maxDt)
        dt = maxDt;
    // A copy that is not moving (an ended throw, or a flying entry that stopped before its landing arrived)
    // must not be extrapolated: the last sample is old, and gravity alone would sink it through the floor.
    if (e.st != 'f' || std::sqrt(e.vx * e.vx + e.vy * e.vy + e.vz * e.vz) < 1.0)
        dt = 0;
    x = e.x + e.vx * dt;
    y = e.y + e.vy * dt;
    z = e.z + e.vz * dt - 0.5 * 980.0 * dt * dt;
}

inline bool tx_ready(const Ent &e, bool on)
{
    return !on || e.st != 'f' || std::fabs(e.vx) + std::fabs(e.vy) + std::fabs(e.vz) >= 1;
}

inline bool mine(double px, double py, double pz, double ax, double ay, double az, double nearR)
{
    double dx = ax - px, dy = ay - py, dz = az - pz;
    return dx * dx + dy * dy + dz * dz <= nearR * nearR;
}

inline bool own_ok(int ownerMatch, double now, double lastThAt, double win)
{
    if (ownerMatch == 1)
        return true;
    if (ownerMatch == 0)
        return false;
    return now - lastThAt < win;
}

// Short bounded retry window for a static mesh that is not resident yet (unloaded/GC'd
// during an idle gap). The first asset resolve after an idle gap can come back empty
// while the package streams in; dropping the throw there loses the remote bolt.
struct MeshWait
{
    static constexpr double step = 0.20;
    static constexpr double maxAge = 2.00;
    double t0 = -1, at = 0;
    int tries = 0;

    bool arm(double now)
    {
        if (t0 >= 0)
            return false;
        t0 = now;
        at = now + step;
        tries = 1;
        return true;
    }
    bool due(double now) const
    {
        return t0 >= 0 && now >= at;
    }
    bool expired(double now) const
    {
        return t0 >= 0 && now - t0 >= maxAge;
    }
    void next(double now)
    {
        at = now + step;
        ++tries;
    }
    double age_ms(double now) const
    {
        return t0 < 0 ? 0.0 : (now - t0) * 1000.0;
    }
};

struct RxCopy
{
    Ent e;
    double rxAt = 0, endAt = -1;
    bool fx = false;
};
struct RxView
{
    std::map<int, RxCopy> cm;
    std::set<int> done;
    int maxSeq = 0;
    double emptySince = -1;
};
struct RxOut
{
    std::vector<int> spawn, boom, land, despawn;
};

// `fresh` > 0 lets a throw that ended no more than that many seconds ago (as the sender reports its age) play its
// ending even though no flight was seen: a landed throw spawns its resting copy, an explosion plays once. A
// longer-dead or unaged entry stays dropped, as before.
inline RxOut rx_step(RxView &V, const std::vector<Ent> &in, double now, double keep, double resetEmpty,
                     double fresh = 0)
{
    RxOut o;
    if (in.empty())
    {
        if (V.emptySince < 0)
            V.emptySince = now;
        if (now - V.emptySince >= resetEmpty && V.cm.empty() && (!V.done.empty() || V.maxSeq))
        {
            V.done.clear();
            V.maxSeq = 0;
        }
    }
    else
        V.emptySince = -1;
    for (const Ent &e : in)
    {
        auto it = V.cm.find(e.seq);
        if (it == V.cm.end())
        {
            if (V.maxSeq - e.seq > 500)
            {
                V.done.clear();
                V.maxSeq = 0;
            }
            if (V.done.count(e.seq))
                continue;
            if (e.seq < V.maxSeq)
            {
                V.done.clear();
                V.maxSeq = 0;
            }
            if (e.seq > V.maxSeq)
                V.maxSeq = e.seq;
            if (e.st != 'f')
            {
                V.done.insert(e.seq);
                if (fresh > 0 && e.age >= 0 && e.age <= fresh)
                {
                    RxCopy c;
                    c.e = e;
                    c.rxAt = now;
                    c.endAt = now;
                    if (e.st == 'x')
                    {
                        c.fx = true;
                        o.boom.push_back(e.seq);
                    }
                    else
                    {
                        o.spawn.push_back(e.seq);
                        o.land.push_back(e.seq);
                    }
                    V.cm.emplace(e.seq, c);
                }
                continue;
            }
            RxCopy c;
            c.e = e;
            c.rxAt = now;
            V.cm.emplace(e.seq, c);
            o.spawn.push_back(e.seq);
            continue;
        }
        RxCopy &c = it->second;
        if (c.endAt >= 0)
            continue;
        bool moved = e.x != c.e.x || e.y != c.e.y || e.z != c.e.z || e.st != c.e.st;
        if (!moved)
            continue;
        std::string keepPath = c.e.path;
        c.e = e;
        if (e.st == 'f')
            c.e.path = keepPath;
        c.rxAt = now;
        if (e.st == 'x')
        {
            c.endAt = now;
            if (!c.fx)
            {
                c.fx = true;
                o.boom.push_back(e.seq);
            }
        }
        else if (e.st == 'r')
        {
            c.endAt = now;
            o.land.push_back(e.seq);
        }
    }
    for (auto it = V.cm.begin(); it != V.cm.end();)
    {
        const RxCopy &c = it->second;
        bool old = (c.endAt >= 0 && now - c.endAt > keep) || now - c.rxAt > 12;
        if (old)
        {
            o.despawn.push_back(it->first);
            V.done.insert(it->first);
            it = V.cm.erase(it);
        }
        else
            ++it;
    }
    if (V.done.size() > 200)
        V.done.clear();
    return o;
}

// Who a candidate projectile belongs to, from the sender's point of view. `player` = the local player's own throw
// (existing relay), `npc` = a grenade nobody on this peer owns (an NPC's, or one with no owner and no recent local
// throw), `skip` = not relayed. `ownerFilter` is the thrown flag; `ownOkNow` is own_ok() for this actor; `nearLocal`
// is the local-pawn range test; `npcOn` is the NPC relay switch; `inJoinerRange` is npc_gate() for this actor.
enum class Src : char
{
    skip,
    player,
    npc
};
inline Src classify(char kind, int ownerMatch, bool ownerFilter, bool ownOkNow, bool nearLocal, bool npcOn,
                    bool inJoinerRange)
{
    const bool playerOk = !ownerFilter || (kind == 'b' && ownerMatch != 0) || ownOkNow;
    if (nearLocal && playerOk)
        return Src::player;
    if (kind == 'g' && npcOn && inJoinerRange && !playerOk)
        return Src::npc;
    return Src::skip;
}

struct Pos
{
    double x = 0, y = 0, z = 0;
};
// True when the point is within `range` cm of any listed player position; `dist` gets the nearest distance.
inline bool npc_gate(const std::vector<Pos> &players, double x, double y, double z, double range,
                     double *dist = nullptr)
{
    if (!(range > 0))
        return false;
    bool in = false;
    double best = -1;
    for (const Pos &p : players)
    {
        const double dx = x - p.x, dy = y - p.y, dz = z - p.z;
        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (best < 0 || d < best)
            best = d;
        if (d <= range)
            in = true;
    }
    if (dist)
        *dist = best;
    return in;
}

// Seconds between NPC grenade sweeps on a host. Each sweep is one class lookup, so the two grenade class names are
// alternated and each is looked up every 2 * kNpcScanInt. A grenade that explodes sooner than that after it was
// thrown can go unseen.
constexpr double kNpcScanInt = 0.5;
// The cold rotation visits bolt, bolt, grenade, grenade classes (idx 0..3). Its grenade passes are redundant while
// the NPC sweep covers those classes.
inline bool cold_pass_needed(size_t idx, bool npcCovers)
{
    return !(idx >= 2 && npcCovers);
}

// Entries one TH part carries: the receiver reads at most this many.
constexpr size_t kWireMax = 8;
// Of those, at most this many are NPC throws, so a grenade barrage never crowds out the player's own throws.
constexpr size_t kWireNpcMax = 3;
// Player entries first (in order), then NPC entries up to kWireNpcMax, all within kWireMax.
inline std::vector<Ent> wire_pick(const std::vector<Ent> &all)
{
    std::vector<Ent> out;
    for (const Ent &e : all)
        if (!is_npc(e.k) && out.size() < kWireMax)
            out.push_back(e);
    size_t npc = 0;
    for (const Ent &e : all)
        if (is_npc(e.k) && npc < kWireNpcMax && out.size() < kWireMax)
        {
            out.push_back(e);
            ++npc;
        }
    return out;
}

// The receiver's copy of any entry is an inert static-mesh actor (no explosion component, no collision), never the
// grenade class: a copy cannot deal damage, so the host's own damage path stays the only one.
inline const char *rx_actor_class(char)
{
    return "/Script/Engine.StaticMeshActor";
}

inline std::string asset_path(const std::string &fullName)
{
    size_t sp = fullName.find(' ');
    std::string p = sp == std::string::npos ? fullName : fullName.substr(sp + 1);
    return p.empty() || p[0] != '/' ? std::string() : p;
}
} // namespace s2m_throw::lg
