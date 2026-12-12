#pragma once
// Pure decision helpers for the travel module's cutscene/dialogue signal. No Unreal types here so the
// offline travel suite compiles them standalone.

namespace s2t
{

// One host tick of scene evidence.
//  camera: the player controller reports a camera-takeover lock (or the pawn is sleeping)
//  dialog: a dialogue widget or an active quest dialogue is on screen right now
//  scene:  the quest scene tracker holds a host scene open (it has its own close hysteresis)
struct SceneSig
{
    bool camera = false;
    bool dialog = false;
    bool scene = false;
};

struct SceneHold
{
    double lastDialogAt = -1e9;
    bool prevScene = false;
    bool capped = false;
};

struct SceneState
{
    bool on = false;     // full signal, including the quest scene tracker
    bool signal = false; // the same without the scene term: safe input for the scene tracker itself
};

// The dialogue widget is only up for part of a conversation (reply choices, a skipped line), so its raw
// visibility flickers for 0.2-1.3 s inside one scene. A dialogue signal that just dropped stays on for
// `offHold` seconds, except that a closed quest scene ends the hold at once so a skipped dialogue never
// keeps the peer frozen. A camera lock and an open scene tracker are used as they are: the camera lock
// does not flicker, and the tracker debounces itself.
inline SceneState scene_step(SceneHold &h, const SceneSig &s, double now, double offHold)
{
    if (h.prevScene && !s.scene)
        h.capped = true;
    h.prevScene = s.scene;
    if (s.dialog)
        h.lastDialogAt = now;
    else if (h.capped && !s.scene)
        h.lastDialogAt = -1e9;
    if (!s.dialog && !s.scene)
        h.capped = false;
    const bool held = !s.dialog && now - h.lastDialogAt < offHold;
    SceneState o;
    o.signal = s.camera || s.dialog || held;
    o.on = o.signal || s.scene;
    return o;
}

// A dialogue scene teleports the follower once. A widget that drops and returns inside one scene
// re-raises the remote cinematic edge; that must not be taken as a new scene until the signal has been
// off for `rearm` seconds.
inline bool scene_rearmed(double now, double offAt, double rearm)
{
    return now - offAt >= rearm;
}

} // namespace s2t
