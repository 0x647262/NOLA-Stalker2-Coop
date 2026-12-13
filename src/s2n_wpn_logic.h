#pragma once

// Main-hand equip agreement between a copied NPC and its host record.
//
// The host samples the NPC main-hand slot while it plays contextual idles
// (leaning, talking, typing) and reports the slot alternating between unarmed
// and a drawn weapon every few hundred milliseconds. The copy has two writers
// for the same slot - the native equip path and ChangeMainHandWeapon - so
// acting on every sample lets them take turns re-equipping one NPC, which
// leaves a rigid weapon mesh clipping through an unarmed idle. A reported value
// therefore only counts once it has held for a settle window, and one uid gets
// at most one hand change per cool window. A holster is confirmed by a shorter
// window than a draw, because the idle montage reads as unarmed for about a
// third of a second every couple of seconds while the NPC keeps its weapon.
// The death strip (strip_needed) does not go through this gate.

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
                      double cool = 2.5, double holster = 0.8)
{
    EqPick r;
    if (hostEq < 0 || hostEq > 3 || copyEq < 0)
        return r;
    if (g.seen != hostEq)
    {
        g.seen = hostEq;
        g.since = now;
    }
    // An unarmed report needs the shorter holster window; it must still outlast
    // the host idle-montage pulse, so a lone pulse never holsters the copy.
    const bool held = now - g.since >= (hostEq == 0 ? holster : settle);
    if (held)
        g.stable = hostEq;
    // While a sample settles the copy keeps the last settled slot.
    const int want = held ? hostEq : g.stable;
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

// Whether combat_tick should run the equip gate for this sample. A changed host
// slot always runs it; an unchanged one runs it at the idle cadence, or at the
// short settle cadence while the gate is still confirming that slot, so the
// holster/draw windows are not stretched to the idle cadence.
inline bool eq_poll_due(const EqGate &g, int hostEq, bool changed, double sincePoll, double settlePoll = 0.25,
                        double idlePoll = 2.0)
{
    if (changed)
        return true;
    const bool settling = g.seen == hostEq && g.stable != hostEq;
    return sincePoll >= (settling ? settlePoll : idlePoll);
}

// Host side of the same pulse: an armed NPC reads slot 0 for about a third of a
// second every couple of seconds while its idle montage owns the hand, and the
// raw read would publish that as a holster. A zero that has not held for the
// hold window is replaced by the last armed slot; a zero that does hold (a real
// holster) is published once it has, and an NPC that was never armed publishes
// 0 at once. An unreadable slot (-1) is passed through untouched.
inline constexpr double kHostEqZeroHold = 0.5;

struct HostEqFilter
{
    int stable = -1;         // last slot that held (> 0 armed, 0 unarmed)
    double zeroSince = -1.0; // start of the current zero run while armed
};

inline int host_eq_publish(HostEqFilter &f, int raw, double now, bool *held = nullptr)
{
    if (held)
        *held = false;
    if (raw != 0)
    {
        if (raw > 0)
            f.stable = raw;
        f.zeroSince = -1.0;
        return raw;
    }
    if (f.stable <= 0)
    {
        f.stable = 0;
        f.zeroSince = -1.0;
        return 0;
    }
    if (f.zeroSince < 0.0)
        f.zeroSince = now;
    if (now - f.zeroSince >= kHostEqZeroHold)
    {
        f.stable = 0;
        f.zeroSince = -1.0;
        return 0;
    }
    if (held)
        *held = true;
    return f.stable;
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

// Native weapon sync of one copy: create the wanted item, give the engine one
// tick to register it, equip, then confirm on every tick until the main hand
// holds the wanted SID or the attempt times out. All time is game seconds.
inline constexpr double kSyncCheck = 4.0;     // an unconfirmed equip fails after this
inline constexpr double kSyncGap = 5.0;       // pause between two equip attempts
inline constexpr double kSyncSplit = 0.1;     // create and equip never share a tick
inline constexpr double kSyncRecreate = 10.0; // a created item that never shows up is created again

enum class Settle
{
    Idle,    // nothing is pending
    Ok,      // the pending equip landed
    Timeout, // the pending equip never showed up in the hand
    Hold,    // still within the confirm window
};

inline Settle sync_settle(bool handMatches, bool pend, double at, double now)
{
    if (handMatches)
        return pend ? Settle::Ok : Settle::Idle;
    if (!pend)
        return Settle::Idle;
    return now - at >= kSyncCheck ? Settle::Timeout : Settle::Hold;
}

enum class Issue
{
    Gap,       // an attempt ran recently
    Create,    // the wanted item has not been created for this body yet
    WaitItem,  // the item was created within the last tick
    KeepDrawn, // another weapon is drawn and the wanted item is not confirmed in the inventory
    Equip,
};

struct IssueIn
{
    bool made = false;
    double madeAt = -100.0;
    double at = -100.0; // last equip attempt
    bool drawn = false; // the main hand already holds another weapon
    int itemN = -1;     // wanted item count in the copy's inventory, -1 when unknown
    double now = 0.0;
};

// An equip request for an item the copy does not own empties the hand, so a
// weapon that is already drawn is kept while the inventory reports the wanted
// item absent. An unreadable count (-1) equips as before: holding on it would
// keep the wrong weapon for good on a copy whose inventory cannot be queried.
inline Issue sync_issue(const IssueIn &in)
{
    if (in.now - in.at < kSyncGap)
        return Issue::Gap;
    if (!in.made)
        return Issue::Create;
    if (in.now - in.madeAt < kSyncSplit)
        return Issue::WaitItem;
    if (in.itemN == 0 && in.now - in.madeAt >= kSyncRecreate)
        return Issue::Create;
    if (in.drawn && in.itemN == 0)
        return Issue::KeepDrawn;
    return Issue::Equip;
}

// A held (KeepDrawn) stage that timed out leaves nothing to re-enter the
// sequence, so the per-tick driver asks again from the moment the created item
// is old enough to be created anew, and then at the attempt gap. The step
// itself decides what to do; this only says it is worth asking.
inline bool recreate_due(bool made, bool pend, double madeAt, double lastAsk, double now)
{
    return made && !pend && now - madeAt >= kSyncRecreate && now - lastAsk >= kSyncGap;
}

// The inventory query is only worth making when the answer can change the
// outcome: an item that was created at least one tick ago and no recent attempt.
inline bool issue_needs_count(const IssueIn &in)
{
    return in.made && in.now - in.at >= kSyncGap && in.now - in.madeAt >= kSyncSplit;
}

// How long and how often the per-tick driver re-enters the staged equip while
// it waits for the created item to register.
inline constexpr double kStageMax = 3.0;
inline constexpr double kStageRetry = 0.25;

// A freshly taken copy has no weapon mesh yet, so the arm probe only runs once
// the body has been observed for a settle window and, when an equip was
// attempted, that long after the attempt.
inline constexpr double kArmSettle = 2.0;

inline bool arm_due(bool tracked, bool pend, double equipAt, double firstSeen, double now)
{
    if (!tracked || pend)
        return false;
    const double since = equipAt > 0.0 ? equipAt : firstSeen;
    return now - since >= kArmSettle;
}

// A copy the host shows armed whose main-hand slot stays empty plays the armed
// idle with nothing in its hands. The sync above can stall without ever
// reaching a verdict (the native equip answers success but the slot stays
// empty, or the engine refuses the call), so the empty hand is also timed on
// its own: after kHoldReadd the item is created again and the equip repeated,
// and after kHoldUnarmed the copy is set unarmed so its pose matches its hands.
// The unarmed state is held for kHoldUnarmedFor, then the sequence starts over.
// A hand that holds any weapon never counts: a different SID is the sync's
// business. The hand SID is read from the item record in the hand slot, while
// the inventory count is a separate query that reports zero for a drawn
// weapon, so a count of zero says nothing about the hand.
inline constexpr double kHoldReadd = 8.0;
inline constexpr double kHoldUnarmed = 20.0;
inline constexpr double kHoldUnarmedFor = 60.0;
// wpn_apply result: the copy is deliberately unarmed; no hand writer may act.
inline constexpr int kApplyHeld = 3;

enum class Hold
{
    None,
    Readd,
    Unarmed,
};

// `since` is when the hand was first seen empty (negative when it is not);
// `stage` is 0 before any action, 1 after the readd.
inline Hold hold_step(double since, int stage, double now)
{
    if (since < 0.0)
        return Hold::None;
    const double lack = now - since;
    if (stage == 0 && lack >= kHoldReadd)
        return Hold::Readd;
    if (stage == 1 && lack >= kHoldUnarmed)
        return Hold::Unarmed;
    return Hold::None;
}

// Start of the current empty-hand run: kept while the hand stays empty and the
// copy is observed, restarted when the hand fills or observation lapses (the
// host holstered, so nothing is owed).
inline double hold_track(double since, bool handEmpty, bool observed, double now)
{
    if (!handEmpty || !observed)
        return -1.0;
    return since < 0.0 ? now : since;
}

inline bool hold_unarmed_active(int stage, double unarmedAt, double now)
{
    return stage == 2 && now - unarmedAt < kHoldUnarmedFor;
}
} // namespace s2nwpn
