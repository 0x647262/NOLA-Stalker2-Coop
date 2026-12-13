#pragma once

// Where a copy was killed against where the host's corpse lies.
//
// The settled-body check compares the ragdoll's final position with the host
// corpse. A copy can pass through the host death spot and still end metres
// away (the ragdoll is thrown, the host corpse slides after the death record),
// and destroying a correctly placed corpse for that costs a visible
// disappear/respawn. The position the copy had at the kill is the evidence that
// separates the two cases: it is compared with the host corpse under a
// tolerance that grows with how fast the body was moving and how late the
// copy's view of the host is, instead of a flat distance.

#include <algorithm>
#include <cmath>

namespace s2ndead
{
// Seconds the host body keeps travelling after the death record was written
// (a body killed at speed slides before it settles).
inline constexpr double kHostSlideS = 0.25;
// Link latency assumed before any measurement exists, and the cap on a
// measurement so one stalled order cannot widen the window without bound.
inline constexpr double kLatDefaultS = 0.25;
inline constexpr double kLatMaxS = 1.0;
// A human corpse a whole floor from the kill spot is another place.
inline constexpr double kFloorDzCm = 150.0;

// The tolerance the settled body is held to: the same band the corpse check
// uses.
inline double base_tol_cm(bool mutant, double halfHeightCm)
{
    return mutant ? std::max(300.0, 3.0 * halfHeightCm) : 1.75 * halfHeightCm;
}

// How far the kill spot may lie from the host corpse: the settled-body band
// plus the distance the body covers during the link latency and the host slide.
inline double kill_spot_tol_cm(bool mutant, double halfHeightCm, double speedCmS, double latS)
{
    const double lat = latS > 0.0 ? std::min(latS, kLatMaxS) : kLatDefaultS;
    const double spd = speedCmS > 0.0 ? speedCmS : 0.0;
    return base_tol_cm(mutant, halfHeightCm) + spd * (lat + kHostSlideS);
}

// True when the copy stood at the host death spot when it was killed.
inline bool kill_spot_ok(bool mutant, double halfHeightCm, double speedCmS, double latS, double dxyCm, double dzCm)
{
    if (dxyCm < 0.0)
        return false;
    if (!mutant && std::fabs(dzCm) > kFloorDzCm)
        return false;
    return dxyCm <= kill_spot_tol_cm(mutant, halfHeightCm, speedCmS, latS);
}

enum class Act
{
    Keep,   // nothing to correct
    Move,   // put the existing body back on the host corpse
    Remake, // destroy and rebuild the copy
};

struct Verdict
{
    bool misplaced = false; // settled body beyond the corpse band, not a vertical-only offset
    bool upStill = false;   // upright and not ragdolling
    bool haveSpot = false;  // a kill-spot record exists for this body
    bool spotOk = false;    // the copy stood at the host death spot when it died
    bool moved = false;     // the body was already moved once
};

// A misplaced body whose kill spot was right is thrown, not misplaced: it is
// moved back, once. Anything else that needed correcting keeps the rebuild.
inline Act settle_act(const Verdict &v)
{
    if (!v.misplaced && !v.upStill)
        return Act::Keep;
    if (v.misplaced && !v.upStill && v.haveSpot && v.spotOk && !v.moved)
        return Act::Move;
    return Act::Remake;
}

// Where the measured point of a corpse that is moved back should end up. A body
// lying on the ground has its pelvis about 20 cm and its head about 25 cm above
// it; only a body measured at its actor origin (a standing capsule centre) uses
// the half-height. Aiming a lying pelvis at the half-height hung the corpse
// about 70 cm in the air.
enum class Measured
{
    Pelvis,
    Head,
    ActorOrigin,
};
inline constexpr double kLyingPelvisCm = 20.0;
inline constexpr double kLyingHeadCm = 25.0;
inline constexpr double kMoveDzMinCm = 40.0;

inline double lying_target_z(double groundZ, double halfHeightCm, Measured m)
{
    switch (m)
    {
    case Measured::Pelvis:
        return groundZ + kLyingPelvisCm;
    case Measured::Head:
        return groundZ + kLyingHeadCm;
    case Measured::ActorOrigin:
        break;
    }
    return groundZ + halfHeightCm;
}

// Vertical shift applied with the horizontal move: nothing while the body is
// already near its target height, the whole difference when it is not.
inline double move_dz_cm(double measuredZ, double targetZ)
{
    return std::fabs(measuredZ - targetZ) > kMoveDzMinCm ? targetZ - measuredZ : 0.0;
}

// Speed between two samples, cm/s; negative when the interval is too short to
// mean anything.
inline double sample_speed_cm_s(double distCm, double dtS)
{
    return dtS >= 0.02 ? distCm / dtS : -1.0;
}
} // namespace s2ndead
