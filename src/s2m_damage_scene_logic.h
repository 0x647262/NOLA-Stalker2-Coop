#pragma once
// What the host refuses from a joiner's melee/bullet hits while a host scene (dialogue or cutscene) runs.
//
// A scene stages its cast: the NPC the host is talking to and the NPCs standing around them are scripted, and a hit
// that kills one mid-scene breaks the scene. A camera-locked cutscene stages everything in view and exposes no cast,
// so the whole world is refused there. A dialogue exposes its cast (the interacted NPC, the NPCs next to the host),
// so only those are refused; a hit on any other NPC, such as an enemy fighting the joiner far from the scene, applies
// as usual.

namespace s2m::damage::scene
{
// NPCs this close to the host while it is in a dialogue count as part of the scene.
constexpr double kHoldRadiusCm = 800.0;

enum class Mode
{
    off,    // no host scene: nothing is refused
    narrow, // dialogue: refuse the scene's cast only
    full,   // camera-locked cutscene: refuse every hit
};

inline Mode mode_of(bool sceneOn, bool cameraLocked)
{
    if (!sceneOn)
        return Mode::off;
    return cameraLocked ? Mode::full : Mode::narrow;
}

// distCm < 0 means the distance to the host is unknown.
inline bool refuses(Mode m, bool isPartner, double distCm)
{
    switch (m)
    {
    case Mode::off:
        return false;
    case Mode::full:
        return true;
    case Mode::narrow:
        return isPartner || (distCm >= 0.0 && distCm <= kHoldRadiusCm);
    }
    return false;
}

inline const char *name(Mode m)
{
    return m == Mode::full ? "full" : "narrow";
}

// Edge detector for the scene log: one start edge when a mode begins, one end edge (with that stretch's counts) when it
// ends. A switch between modes inside one scene ends the old stretch and starts the new one.
struct Tracker
{
    struct Step
    {
        Mode ended = Mode::off; // the mode that just ended, off when none
        int endedDropped = 0;
        int endedApplied = 0;
        Mode started = Mode::off; // the mode that just began, off when none
    };

    Mode mode = Mode::off;
    int dropped = 0;
    int applied = 0;

    Step step(Mode now)
    {
        Step s;
        if (now == mode)
            return s;
        if (mode != Mode::off)
        {
            s.ended = mode;
            s.endedDropped = dropped;
            s.endedApplied = applied;
        }
        mode = now;
        dropped = applied = 0;
        s.started = now;
        return s;
    }
};
} // namespace s2m::damage::scene
