#pragma once
// Re-assert schedule and loss monitor for the unkillable flag a held god mode relies on.
//
// A single XSetEntityUnkillableByUID right after a load can fail to hold. The flag is re-set on a schedule and read
// back through a raw field. Only a read of "clear" counts as a loss; an unreadable field never disables the schedule,
// it only stops the reads once it stays unreadable on a settled pawn.
namespace s2m::damage
{
struct GodKeep
{
    static constexpr double kFastEvery = 1.0; // set cadence for the window after a new hold, pawn or load
    static constexpr double kFastWindow = 30.0;
    static constexpr double kReadEvery = 5.0;  // read cadence outside the window
    static constexpr double kSlowSet = 30.0;   // unconditional set cadence once the flag reads as held or unreadable
    static constexpr double kSettle = 10.0;    // no raw reads before this long after a new hold, pawn or load
    static constexpr int kBreakReads = 6;      // consecutive unreadable reads on a settled pawn before reads stop
    static constexpr double kBreakSpan = 20.0; // ... spread over at least this long
    static constexpr int kNotRead = 2;         // `was` value for "this tick did not read"

    bool on = false;
    bool pollOff = false;
    double nextAt = 0;
    double fastUntil = 0;
    double settledAt = 0;
    double lastSetAt = -1e9;
    double unreadSince = 0;
    int unread = 0;
    int lost = 0;

    // New hold, pawn, uid, load or world epoch: restart the window and re-enable reads.
    void begin(double now)
    {
        const int keepLost = lost;
        *this = GodKeep{};
        lost = keepLost;
        on = true;
        nextAt = now + kFastEvery;
        fastUntil = now + kFastWindow;
        settledAt = now + kSettle;
        lastSetAt = now;
    }
    bool due(double now) const
    {
        return on && now >= nextAt;
    }
    bool should_read(double now) const
    {
        return on && !pollOff && now >= settledAt;
    }
    // Account for one due tick. `was`: 1 flag reads set, 0 reads clear, -1 unreadable, kNotRead no read was made.
    // Returns true when the caller must set the flag now.
    bool judge(double now, int was)
    {
        const bool fast = now < fastUntil;
        nextAt = now + (fast ? kFastEvery : kReadEvery);
        bool set = false;
        if (was == 0)
        {
            ++lost;
            unread = 0;
            // Check again soon: a set that did not stick shows up on the next read.
            nextAt = now + kFastEvery;
            set = true;
        }
        else
        {
            if (was < 0 && was != kNotRead)
            {
                if (unread++ == 0)
                    unreadSince = now;
                if (unread >= kBreakReads && now - unreadSince >= kBreakSpan)
                    pollOff = true;
            }
            else if (was == 1)
                unread = 0;
            set = fast || now - lastSetAt >= kSlowSet;
        }
        if (set)
            lastSetAt = now;
        return set;
    }
};
} // namespace s2m::damage
