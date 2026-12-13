#pragma once
// Pure decision logic of the NPC ability relay and of the generic summon
// templates. No engine types: the DLL and tests/nat/test_nat_abil.cpp both
// include this file.
//
// An ability cast has no hook of its own; the host sees the caster's montage
// start. data/nat_abilities.tsv maps a montage to the abilities that play it.
// A montage can be shared by several abilities with different effects, so a
// lookup returns a candidate list and only what every candidate agrees on is
// applied.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "s2n_mab.h"

namespace s2n_abil
{
// Client range when no candidate gives one (cm).
constexpr double kDefaultRangeCm = 6000.0;
// One relayed cast per caster and montage at most this often (host), unless the
// ability's own cooldown is longer (capped by kMaxGapS).
constexpr double kRateGapS = 1.0;
constexpr double kMaxGapS = 30.0;
// nabil bits: 1 = non-damage effects, 2 = damage effects too (2 implies 1, so 2 and 3 are the same).
constexpr int kFxPlain = 1;
constexpr int kFxDamage = 2;
// A queued cast is re-sent on every tick for this long (the lane is lossy).
constexpr double kKeepS = 0.6;
constexpr size_t kQueueCap = 8;
// The receiver remembers an applied sequence number this long.
constexpr double kSeenKeepS = 5.0;

struct Fx
{
    std::string sid;
    std::string type; // EEffectType name
    double chance = 1;
};

// Damage effects reach the joiner through the damage relay already (the stand-in
// takes the hit on the host), so they are only relayed when nabil has bit 2.
inline bool damage_fx(const Fx &f)
{
    return f.type == "Damage";
}

struct Ability
{
    std::string sid;
    std::string type;
    std::vector<Fx> fx;
    double dmaxCm = 0; // 0: the ability gives no range
    double cdS = 0;    // the ability's own cooldown, 0: none
    bool los = false;  // the cast needs a line of sight to the player
};

inline std::vector<std::string> split_csv(std::string_view v)
{
    std::vector<std::string> out;
    size_t b = 0;
    while (b <= v.size())
    {
        size_t e = v.find(',', b);
        std::string_view p = v.substr(b, e == std::string_view::npos ? std::string_view::npos : e - b);
        out.emplace_back(p);
        if (e == std::string_view::npos)
            break;
        b = e + 1;
    }
    return out;
}

class Table
{
  public:
    // One data row. montage is "summon" for the template rows (ability = template sid,
    // field "ab", v = comma separated summon ability sids).
    void add(std::string_view montage, std::string_view ability, std::string_view field, std::string_view v)
    {
        if (montage == "summon")
        {
            if (field == "ab")
                tmpl_.emplace(ability);
            return;
        }
        std::vector<Ability> &c = by_[s2nmab::pack_path(std::string(montage))];
        auto it = std::find_if(c.begin(), c.end(), [&](const Ability &a) { return a.sid == ability; });
        if (it == c.end())
        {
            c.emplace_back();
            it = std::prev(c.end());
            it->sid = std::string(ability);
        }
        if (field == "type")
            it->type = std::string(v);
        else if (field == "fx" || field == "ft" || field == "fc")
        {
            // Parallel lists: effect sid, EEffectType and chance, in the same order.
            const std::vector<std::string> l = split_csv(v);
            if (it->fx.size() < l.size())
                it->fx.resize(l.size());
            for (size_t k = 0; k < l.size(); ++k)
            {
                if (field == "fx")
                    it->fx[k].sid = l[k];
                else if (field == "ft")
                    it->fx[k].type = l[k];
                else
                    it->fx[k].chance = std::atof(l[k].c_str());
            }
        }
        else if (field == "dmax")
            it->dmaxCm = std::atof(std::string(v).c_str());
        else if (field == "cd")
            it->cdS = std::atof(std::string(v).c_str());
        else if (field == "los")
            it->los = v == "1";
    }
    // path is the packed montage path the host puts on the wire.
    const std::vector<Ability> *find(const std::string &packed) const
    {
        auto it = by_.find(packed);
        return it == by_.end() ? nullptr : &it->second;
    }
    const std::unordered_set<std::string> &templates() const
    {
        return tmpl_;
    }
    size_t montages() const
    {
        return by_.size();
    }
    void clear()
    {
        by_.clear();
        tmpl_.clear();
    }

  private:
    std::unordered_map<std::string, std::vector<Ability>> by_;
    std::unordered_set<std::string> tmpl_;
};

inline Table &table()
{
    static Table t;
    return t;
}

// Ability types whose effects land on the player at the cast itself. Melee
// attacks, charges and throws apply theirs on a confirmed hit, which the
// damage relay carries; relaying them at the montage start would apply a
// knock-down at the full range of an attack that may miss.
inline bool relay_type(const std::string &t)
{
    return t == "PSYStrike" || t == "Roar";
}

enum class Why : uint8_t
{
    ok,
    off,
    no_montage,
    not_aimed,
    type,
    no_fx,
    ambig,
    unknown_caster,
    no_player,
    out_of_range,
    occluded,
    gate,
    damage_only,
    rate,
    dup,
};
inline const char *why_name(Why w)
{
    switch (w)
    {
    case Why::ok:
        return "ok";
    case Why::off:
        return "off";
    case Why::no_montage:
        return "no_montage";
    case Why::not_aimed:
        return "not_aimed";
    case Why::type:
        return "type";
    case Why::no_fx:
        return "no_fx";
    case Why::ambig:
        return "ambig";
    case Why::unknown_caster:
        return "unknown_caster";
    case Why::no_player:
        return "no_player";
    case Why::out_of_range:
        return "far";
    case Why::occluded:
        return "occluded";
    case Why::gate:
        return "gate";
    case Why::damage_only:
        return "damage_only";
    case Why::rate:
        return "rate";
    case Why::dup:
        return "dup";
    }
    return "?";
}

struct Resolved
{
    Why why = Why::no_montage;
    size_t cand = 0;
    std::vector<Fx> fx;    // effects every candidate carries, damage ones only when nabil allows them
    size_t dmgSkipped = 0; // damage effects left out because nabil bit 2 is off
    double dmaxCm = kDefaultRangeCm;
    double gapS = kRateGapS; // host: minimum time between two casts of this montage by one caster
    bool los = false;        // the joiner has to be visible from the caster
    std::string ab;          // first candidate sid (diagnostics)
};

// A cast starts when the caster's current montage object is a new one. The play
// sequence also bumps on a section change, a play-rate change, a loop wrap and an
// overlay change of the same montage, and those are not casts.
inline bool montage_started(const void *before, const void *after)
{
    return after != nullptr && after != before;
}

// A chance roll: u in [0,1).
inline bool chance_hit(double chance, double u)
{
    return chance >= 1.0 || u < chance;
}

// What a montage start means: the effects shared by every candidate ability, the
// smallest range any of them gives and the cooldown gap. mask is nabil.
inline Resolved resolve(const Table &t, const std::string &packed, int mask = kFxPlain)
{
    Resolved r;
    if (mask & kFxDamage)
        mask |= kFxPlain;
    const std::vector<Ability> *c = t.find(packed);
    if (!c || c->empty())
        return r;
    r.cand = c->size();
    r.ab = c->front().sid;
    for (const Ability &a : *c)
    {
        if (!relay_type(a.type))
        {
            r.why = Why::type;
            return r;
        }
        r.los = r.los || a.los;
    }
    std::vector<Fx> fx = c->front().fx;
    double dmax = 0, gap = 0;
    bool first = true;
    for (const Ability &a : *c)
    {
        auto in = [&](const Fx &e) {
            return std::find_if(a.fx.begin(), a.fx.end(), [&](const Fx &o) { return o.sid == e.sid; });
        };
        fx.erase(std::remove_if(fx.begin(), fx.end(), [&](const Fx &e) { return in(e) == a.fx.end(); }), fx.end());
        for (Fx &e : fx)
            e.chance = std::min(e.chance, in(e)->chance);
        if (a.dmaxCm > 0)
            dmax = dmax > 0 ? std::min(dmax, a.dmaxCm) : a.dmaxCm;
        gap = first ? a.cdS : std::min(gap, a.cdS);
        first = false;
    }
    for (const Fx &e : fx)
    {
        const bool dmg = damage_fx(e);
        if (dmg && !(mask & kFxDamage))
            ++r.dmgSkipped;
        else if (dmg || (mask & kFxPlain))
            r.fx.push_back(e);
    }
    if (dmax > 0)
        r.dmaxCm = dmax;
    r.gapS = std::clamp(gap, kRateGapS, kMaxGapS);
    if (r.fx.empty())
        r.why = r.dmgSkipped > 0 ? Why::damage_only : (r.cand > 1 ? Why::ambig : Why::no_fx);
    else
        r.why = Why::ok;
    return r;
}

// Host gate for one montage start: nabil, a montage with a cast-time effect, and
// a caster aimed at a remote player's stand-in.
inline Why host_gate(bool on, const Resolved &r, bool aimedAtPeer)
{
    if (!on)
        return Why::off;
    if (r.why != Why::ok)
        return r.why;
    return aimedAtPeer ? Why::ok : Why::not_aimed;
}

// Client gate once the montage has resolved. applyOk is the damage relay's own
// apply gate (damage-in switch, death hold, spawn protection, downed). distCm < 0
// means this client has no pawn to measure from. occluded is a failed line of
// sight to the caster; it is only looked at when the cast needs one (r.los).
inline Why client_gate(bool on, bool applyOk, const Resolved &r, bool casterKnown, double distCm, bool occluded)
{
    if (!on)
        return Why::off;
    if (r.why != Why::ok)
        return r.why;
    if (!applyOk)
        return Why::gate;
    if (distCm < 0)
        return Why::no_player;
    if (!casterKnown)
        return Why::unknown_caster;
    if (distCm > r.dmaxCm)
        return Why::out_of_range;
    if (r.los && occluded)
        return Why::occluded;
    return Why::ok;
}

// Host: one relayed cast per caster and montage per Resolved::gapS.
class RateGate
{
  public:
    bool allow(int32_t uid, const std::string &packed, double now, double gap = kRateGapS)
    {
        if (now - prunedAt_ > 10.0)
        {
            prunedAt_ = now;
            for (auto it = last_.begin(); it != last_.end();)
                it = now - it->second > kMaxGapS ? last_.erase(it) : std::next(it);
        }
        std::string k = std::to_string(uid);
        k += '|';
        k += packed;
        auto it = last_.find(k);
        if (it != last_.end() && now - it->second < gap)
            return false;
        last_[k] = now;
        return true;
    }
    void clear()
    {
        last_.clear();
    }

  private:
    std::unordered_map<std::string, double> last_;
    double prunedAt_ = 0;
};

struct Cast
{
    uint32_t seq = 0;
    int32_t uid = 0;
    int x = 0, y = 0, z = 0;
    std::string montage;
};

// Host: casts queued for one peer. emit() is called on every tick and repeats a
// cast for kKeepS; the receiver drops repeats by sequence number.
class Outbox
{
  public:
    // False when the montage cannot ride the wire.
    bool push(double now, int32_t uid, const std::string &packed, double x, double y, double z)
    {
        if (packed.empty() || packed.find_first_of(",;") != std::string::npos)
            return false;
        if (q_.size() >= kQueueCap)
            q_.erase(q_.begin());
        Cast c;
        c.seq = ++seq_;
        c.uid = uid;
        c.x = static_cast<int>(std::lround(x));
        c.y = static_cast<int>(std::lround(y));
        c.z = static_cast<int>(std::lround(z));
        c.montage = packed;
        q_.push_back({now, std::move(c)});
        return true;
    }
    std::string emit(double now)
    {
        q_.erase(std::remove_if(q_.begin(), q_.end(), [&](const Item &i) { return now - i.at > kKeepS; }), q_.end());
        std::string out;
        for (const Item &i : q_)
        {
            if (!out.empty())
                out += ';';
            out += std::to_string(i.c.seq) + ',' + std::to_string(i.c.uid) + ',' + std::to_string(i.c.x) + ',' +
                   std::to_string(i.c.y) + ',' + std::to_string(i.c.z) + ',' + i.c.montage;
        }
        return out;
    }
    // The sequence keeps counting: a joiner that stays connected keeps the
    // numbers it applied, and a restarted count would be dropped as repeats.
    void clear()
    {
        q_.clear();
    }

  private:
    struct Item
    {
        double at = 0;
        Cast c;
    };
    std::vector<Item> q_;
    uint32_t seq_ = 0;
};

// Client: parses a tag value into casts. Malformed entries are skipped.
inline std::vector<Cast> parse(std::string_view s)
{
    std::vector<Cast> out;
    size_t b = 0;
    while (b < s.size())
    {
        size_t e = s.find(';', b);
        std::string_view ent = s.substr(b, e == std::string_view::npos ? std::string_view::npos : e - b);
        b = e == std::string_view::npos ? s.size() : e + 1;
        long long v[5] = {};
        size_t p = 0;
        bool ok = true;
        for (long long &n : v)
        {
            size_t c = ent.find(',', p);
            if (c == std::string_view::npos || c == p)
            {
                ok = false;
                break;
            }
            std::string num(ent.substr(p, c - p));
            char *end = nullptr;
            n = std::strtoll(num.c_str(), &end, 10);
            if (!end || *end)
            {
                ok = false;
                break;
            }
            p = c + 1;
        }
        if (!ok || p >= ent.size() || v[0] <= 0)
            continue;
        Cast c;
        c.seq = static_cast<uint32_t>(v[0]);
        c.uid = static_cast<int32_t>(v[1]);
        c.x = static_cast<int>(v[2]);
        c.y = static_cast<int>(v[3]);
        c.z = static_cast<int>(v[4]);
        c.montage = std::string(ent.substr(p));
        out.push_back(std::move(c));
    }
    return out;
}

// Client: a cast is applied once however often the host repeats it.
class Seen
{
  public:
    bool fresh(uint32_t seq, double now)
    {
        for (auto it = seen_.begin(); it != seen_.end();)
            it = now - it->second > kSeenKeepS ? seen_.erase(it) : std::next(it);
        return seen_.emplace(seq, now).second;
    }
    void clear()
    {
        seen_.clear();
    }

  private:
    std::unordered_map<uint32_t, double> seen_;
};

// What the joiner side needs from the engine. The DLL fills these in; the tests
// pass fakes, so the whole receive decision runs offline.
struct Ports
{
    std::function<bool()> applyOk;                                     // the damage relay's apply gate
    std::function<bool(int32_t uid)> casterKnown;                      // the caster's row exists on this client
    std::function<bool(double &, double &, double &)> player;          // this client's pawn position
    std::function<bool(const Cast &, double, double, double)> blocked; // visibility trace caster -> player failed
    std::function<bool(const std::string &)> applyFx;                  // XApplyEffectOnPlayer
    std::function<double()> roll;                                      // uniform in [0, 1)
};

struct Outcome
{
    Resolved r;
    Why why = Why::no_montage;
    double dist = -1;
    int occluded = -1; // -1: not tested
    int applied = 0, failed = 0, missed = 0;
};

// One received cast, from table lookup to applied effects.
inline Outcome process(const Table &t, const Ports &p, const Cast &c, int mask)
{
    Outcome o;
    o.r = resolve(t, c.montage, mask);
    const bool live = mask != 0 && o.r.why == Why::ok;
    const bool applyOk = !live || p.applyOk();
    double mx = 0, my = 0, mz = 0;
    if (live && applyOk && p.player(mx, my, mz))
        o.dist = std::sqrt((c.x - mx) * (c.x - mx) + (c.y - my) * (c.y - my) + (c.z - mz) * (c.z - mz));
    const bool known = !live || p.casterKnown(c.uid);
    o.why = client_gate(mask != 0, applyOk, o.r, known, o.dist, false);
    if (o.why == Why::ok && o.r.los)
    {
        o.occluded = p.blocked(c, mx, my, mz) ? 1 : 0;
        o.why = client_gate(mask != 0, applyOk, o.r, known, o.dist, o.occluded == 1);
    }
    if (o.why != Why::ok)
        return o;
    for (const Fx &fx : o.r.fx)
    {
        if (!chance_hit(fx.chance, p.roll()))
            ++o.missed;
        else
            (p.applyFx(fx.sid) ? o.applied : o.failed) += 1;
    }
    return o;
}
} // namespace s2n_abil
