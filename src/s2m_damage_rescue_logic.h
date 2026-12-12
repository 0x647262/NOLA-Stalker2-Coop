#pragma once
// Hold-to-rescue state for a downed player: hold a key for kHold seconds to be moved beside the nearest standing
// player. One instance per local pawn; the caller resets it when the pawn changes.
#include <cmath>

namespace s2m::damage
{
struct RescueHold
{
    static constexpr double kHold = 5.0;
    // A gap between samples longer than this is a stall, not a continuous hold, and restarts the count.
    static constexpr double kMaxGap = 0.5;
    static constexpr double kCooldown = 10.0;

    enum class Act
    {
        none,
        clear,    // drop the progress line
        progress, // show `remaining` seconds
        cooling,  // the hold started inside the cooldown
        fire      // the hold completed: move now, then report with moved()
    };
    struct Out
    {
        Act act = Act::none;
        int remaining = 0;
    };

    double began = -1, last = -1, next = 0;
    bool consumed = false;
    int shown = -1;

    void reset()
    {
        *this = RescueHold{};
    }
    // `held`: the key is down. `eligible`: the player may be moved right now.
    Out step(bool held, bool eligible, double now)
    {
        Out o;
        if (!held || !eligible)
        {
            o.act = shown >= 0 ? Act::clear : Act::none;
            shown = -1;
            began = last = -1;
            // A held key stays spent until it is released, so a blocked hold does not resume by itself.
            consumed = held;
            return o;
        }
        if (consumed)
            return o;
        if (now < next)
        {
            consumed = true;
            o.act = Act::cooling;
            return o;
        }
        if (began < 0 || now < last || now - last > kMaxGap)
            began = now;
        last = now;
        if (now - began < kHold)
        {
            const int rem = static_cast<int>(std::ceil(kHold - (now - began)));
            if (rem != shown)
            {
                shown = rem;
                o.act = Act::progress;
                o.remaining = rem;
            }
            return o;
        }
        consumed = true;
        o.act = Act::fire;
        shown = -1;
        return o;
    }
    // The move went through: start the cooldown.
    void moved(double now)
    {
        next = now + kCooldown;
    }
};
} // namespace s2m::damage
