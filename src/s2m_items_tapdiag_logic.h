#pragma once
// Pure parts of the corpse tap diagnostic (`loot.tap_diag`): one line per interact tap on a corpse that says which
// interaction components the corpse carried, which of them the game reaches first, and what the tap actually did.
#include <cstdio>
#include <string>
#include <vector>

#include "nola_loglevel.h"

namespace s2m_items
{
namespace tapdiag
{
// One interaction component of the tapped corpse, in the order the game walks them.
struct Comp
{
    std::string cls;
    std::string role; // search, drag, npc or other
    bool active = false;
    // What the game's own check of this component says about the tapping pawn: how many of its conditions it
    // carries and which of them refuse. condN < 0: not read.
    int condN = -1;
    int condBad = 0;  // how many of them refuse
    std::string bad;  // classes of the refusing conditions joined with '+'
    int blocked = -1; // 1 when the pawn state gate refuses, 0 when it passes, -1 when not read
};

enum class Fired
{
    Unknown,
    Search,
    Hold,
    Other,
};

constexpr const char *firedName(Fired f)
{
    switch (f)
    {
    case Fired::Search:
        return "search";
    case Fired::Hold:
        return "hold";
    case Fired::Other:
        return "other";
    case Fired::Unknown:
        break;
    }
    return "unknown";
}

// Fired value for a component role name; npc and any role that is not search or drag count as other.
inline Fired firedOfRole(const std::string &role)
{
    if (role == "search")
        return Fired::Search;
    if (role == "drag")
        return Fired::Hold;
    return Fired::Other;
}

// `:cond=<passing>/<total>[:bad=<classes>][:gate=<0|1>]` once the component's conditions were read, empty before.
inline std::string condText(const Comp &c)
{
    if (c.condN < 0)
        return std::string();
    std::string s = ":cond=" + std::to_string(c.condN - c.condBad) + "/" + std::to_string(c.condN);
    if (!c.bad.empty())
        s += ":bad=" + c.bad;
    if (c.blocked >= 0)
        s += std::string(":gate=") + (c.blocked ? "1" : "0");
    return s;
}

// `class:role:active:index` for every component, in order; "-" for a corpse without any.
inline std::string describe(const std::vector<Comp> &comps)
{
    if (comps.empty())
        return "-";
    std::string out;
    for (size_t i = 0; i < comps.size(); ++i)
    {
        if (i)
            out += ",";
        out += comps[i].cls.empty() ? std::string("-") : comps[i].cls;
        out += ":";
        out += comps[i].role.empty() ? std::string("other") : comps[i].role;
        out += comps[i].active ? ":1:" : ":0:";
        out += std::to_string(i);
        out += condText(comps[i]);
    }
    return out;
}

// Index of the first active component in the order the game walks them, -1 when none is active.
inline int firstActive(const std::vector<Comp> &comps)
{
    for (size_t i = 0; i < comps.size(); ++i)
        if (comps[i].active)
            return static_cast<int>(i);
    return -1;
}

inline std::string firstName(const std::vector<Comp> &comps)
{
    const int i = firstActive(comps);
    if (i < 0)
        return "-";
    return comps[i].cls.empty() ? std::string("-") : comps[i].cls;
}

// What can be observed about a tap's result.
struct Evidence
{
    bool dragging = false;             // the pawn is dragging this corpse (it was picked up)
    bool windowOpen = false;           // the loot window is open on this corpse
    Fired interacted = Fired::Unknown; // role of the pawn's interacted component right after the tap
};

struct Verdict
{
    Fired fired = Fired::Unknown;
    const char *src = "none"; // the signal that decided it
};

// An outcome signal that no later state can contradict: the poll can stop at once.
inline bool conclusive(const Evidence &e)
{
    return e.dragging || e.windowOpen;
}

// The outcome of the tap. A picked-up body and an open loot window are the results themselves. The interacted
// component read right after the tap is the weaker signal: it may only name the prompt that was selected, so it
// decides only when no outcome was seen.
inline Verdict classify(const Evidence &e)
{
    if (e.dragging)
        return {Fired::Hold, "carry"};
    if (e.windowOpen)
        return {Fired::Search, "window"};
    if (e.interacted != Fired::Unknown)
        return {e.interacted, "ic"};
    return {Fired::Unknown, "none"};
}

struct Report
{
    std::string actor;
    std::vector<Comp> comps;
    double touchS = -1.0; // seconds since the mod last changed this body's interactions, <0 when it never did
    bool forcedOrder = false;
    Verdict verdict;
    bool holdPress = false; // the game's hold input unit took a press around the tap
    std::string ic;         // class of the pawn's interacted component right after the tap, empty when unreadable
};

inline std::string line(const Report &r)
{
    char touch[32];
    std::snprintf(touch, sizeof touch, "%.1f", r.touchS < 0.0 ? -1.0 : r.touchS);
    std::string s = "loot.tap_diag actor=" + nola::lf_q(r.actor) + " comps=" + nola::lf_q(describe(r.comps));
    s += " first=" + nola::lf_q(firstName(r.comps));
    s += std::string(" fired=") + firedName(r.verdict.fired);
    s += std::string(" nola_touch_s=") + touch;
    s += std::string(" forced_order=") + (r.forcedOrder ? "1" : "0");
    s += std::string(" src=") + r.verdict.src;
    s += std::string(" hold_press=") + (r.holdPress ? "1" : "0");
    s += " ic=" + nola::lf_q(r.ic.empty() ? std::string("-") : r.ic);
    return s;
}
} // namespace tapdiag
} // namespace s2m_items
