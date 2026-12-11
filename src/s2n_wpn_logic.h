#pragma once

// Main-hand equip agreement between a copied NPC and its host record.
//
// The host samples the NPC main-hand slot while it plays contextual idles
// (leaning, talking, typing) and reports the slot alternating between unarmed
// and a drawn weapon every few hundred milliseconds. The copy has two writers
// for the same slot - the native equip path and ChangeMainHandWeapon - so
// acting on every sample lets them take turns re-equipping one NPC, which
// leaves a rigid weapon mesh clipping through an unarmed idle. A reported value
// therefore only counts once it has held for a settle window, one uid gets at
// most one hand change per cool window, and an unarmed report wins while a
// sample is still settling.

namespace s2nwpn
{
struct EqGate
{
    int seen = -2;   // most recent host slot
    int stable = -2; // slot that held for a settle window
    double since = -100.0;
    double at = -1000.0;
};

// Slot the copy still needs, or -1 when it already agrees with the host.
inline int eq_need(int hostEq, int copyEq)
{
    if (hostEq < 0 || hostEq > 3)
        return -1;
    return copyEq == hostEq ? -1 : hostEq;
}

struct EqPick
{
    int eq = -1;
    bool act = false;
    bool draw = false;
};

inline EqPick eq_pick(EqGate &g, int hostEq, int copyEq, bool animHasW, bool hostHasW, double now, double settle = 1.2,
                      double cool = 2.5)
{
    EqPick r;
    if (hostEq < 0 || hostEq > 3 || copyEq < 0)
        return r;
    if (g.seen != hostEq)
    {
        g.seen = hostEq;
        g.since = now;
    }
    const bool held = now - g.since >= settle;
    if (held)
        g.stable = hostEq;
    // While a sample settles the copy keeps the last settled slot. An unarmed
    // report is applied at once: a weapon only has to wait for confirmation,
    // never the holster.
    const int want = (held || hostEq == 0) ? hostEq : g.stable;
    if (want < 0 || want > 3)
        return r;
    // A slot change is needed when the copy disagrees; a matching drawn slot
    // with no weapon on the anim graph is a draw the idle montage has not
    // finished yet.
    const bool draw = want >= 1 && copyEq == want && hostHasW && !animHasW;
    if (eq_need(want, copyEq) < 0 && !draw)
        return r;
    if (now - g.at < cool)
        return r;
    g.at = now;
    r.eq = want;
    r.draw = draw;
    r.act = true;
    return r;
}

// Whether the copy still owns a hand weapon when it dies. Only the weapon sync
// ever gives a spawned copy an item to hold, so a copy the sync never equipped
// has nothing to holster. Mutants have no main-hand slot at all, and a copy
// killed in the same frame it appeared had no time to receive its item; asking
// the engine to holster either one only produces a failed native call.
struct StripGate
{
    bool spawned = false;
    bool mutant = false;
    double age = 0.0;
    bool equipped = false;
};

inline bool strip_needed(const StripGate &g, double freshAge = 0.25)
{
    if (!g.spawned || g.mutant)
        return false;
    if (g.age < freshAge)
        return false;
    return g.equipped;
}
} // namespace s2nwpn
