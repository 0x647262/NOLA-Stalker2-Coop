#pragma once
// Pre-save artifact flush gate: one burst of save calls flushes once.
// A flush is skipped only while it is still fresh (inside the grace window) and no park activity
// has happened since; park activity or a clock that moved backwards makes the next flush due again.

namespace s2m_items
{
namespace saveflush
{
constexpr double kGraceS = 1.0;

struct Gate
{
    bool valid = false;
    double at = 0.0;

    bool due(double now, double grace = kGraceS) const
    {
        if (!valid || now < at)
            return true;
        return now - at >= grace;
    }
    void done(double now)
    {
        valid = true;
        at = now;
    }
    void invalidate()
    {
        valid = false;
    }
};
} // namespace saveflush
} // namespace s2m_items
