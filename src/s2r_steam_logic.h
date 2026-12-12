#pragma once
// Key-handler decisions of the Steam module, free of the game and the net layer so the core test suite can run them.
#include <functional>

namespace s2r
{
// Home also opens the downed player's own UI, so the invite stays shut while the local player is downed: the Steam
// overlay must not open over a player who is bleeding out. `localDowned` is unset until the damage module
// registers it. Returns true when the invite was started.
inline bool home_pressed(const std::function<bool()> &localDowned, const std::function<void()> &invite,
                         const std::function<void(const char *)> &log)
{
    if (localDowned && localDowned())
    {
        log("steam.invite ok=0 why=downed");
        return false;
    }
    invite();
    return true;
}
} // namespace s2r
