#pragma once

// Corpse loot on the client: tick cadence and the compass marker of a corpse whose loot changed.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace s2m_items
{
namespace cl
{
// Seconds between loot ticks and between the heavier body scans. A bad flag value falls back to the
// default rather than stalling the tick.
inline constexpr double kLightDefault = 0.1;
inline constexpr double kHeavyDefault = 0.5;

inline double light_period(double v)
{
    return std::isfinite(v) ? std::clamp(v, 0.05, 1.0) : kLightDefault;
}

inline double heavy_period(double v)
{
    return std::isfinite(v) ? std::clamp(v, 0.2, 2.0) : kHeavyDefault;
}

// The compass ignores a dead-mark key of 0, so a hash of 0 maps to 1.
inline constexpr uint64_t dead_mark_key(uint64_t hash)
{
    return hash ? hash : 1;
}

// A unit whose flag byte has this bit set already has no marker to refresh. The game's own corpse
// code calls the marker function only while the bit is clear.
inline constexpr uint8_t kMarkSkipBit = 0x02;

enum class MarkRead
{
    Fault, // the unit flags could not be read
    Skip,  // bit set: the game does not refresh the marker
    Call,  // bit clear: refresh the marker
};

inline MarkRead mark_read(bool readable, uint8_t flags)
{
    if (!readable)
        return MarkRead::Fault;
    return (flags & kMarkSkipBit) ? MarkRead::Skip : MarkRead::Call;
}

// After a few consecutive faults (a game update moved the flag byte, or the marker function is gone)
// the marker refresh stays off for the session.
struct MarkLatch
{
    static constexpr int kLimit = 3;
    int faults = 0;
    bool off = false;

    // True when this fault switched the refresh off.
    bool fault()
    {
        if (off)
            return false;
        if (++faults < kLimit)
            return false;
        off = true;
        return true;
    }
    void ok()
    {
        faults = 0;
    }
};
} // namespace cl
} // namespace s2m_items
