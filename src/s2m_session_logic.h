#pragma once
// Pure clock helpers for the session module. No engine types so the offline session suite can use them.

#include <cmath>

namespace s2m
{

struct ClockSlew
{
    double target = 0; // time of day (seconds, 0..86400) to command
    bool slewed = false;
};

inline double tod_wrap(double s)
{
    const double r = std::fmod(s, 86400.0);
    return r < 0 ? r + 86400.0 : r;
}

// Moves `mine` toward the peer's time of day `want` along the shorter way round the clock. A gap larger
// than `cap` seconds is closed by at most `cap` per call, so the sky and the lighting run quickly through
// the gap instead of jumping across it. `cap <= 0` jumps straight to `want`.
inline ClockSlew clock_slew(double mine, double want, double cap)
{
    double d = tod_wrap(want - mine + 43200.0) - 43200.0;
    ClockSlew o;
    if (cap > 0 && std::fabs(d) > cap)
    {
        o.target = tod_wrap(mine + (d < 0 ? -cap : cap));
        o.slewed = true;
    }
    else
    {
        o.target = tod_wrap(want);
    }
    return o;
}

} // namespace s2m
