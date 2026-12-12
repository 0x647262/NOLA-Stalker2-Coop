#pragma once
// Rising-edge notice for a peer that just went down, one slot per peer view.
//
// The slot lives in the view's life record, so it is dropped together with it when the peer's id or session changes.
namespace s2m::damage
{
struct PeerDownNotice
{
    // How long a down peer may wait for its name and position before the notice goes out with fallbacks.
    static constexpr double kReadyWait = 3.0;
    // Gap after a notice before the same peer can raise another one; a down/revive/down flap inside it stays silent.
    static constexpr double kCooldown = 10.0;

    bool down = false;
    bool done = false;
    double since = 0;
    double lastFire = -1e9;

    // Advance with one sample. `known`: the peer's state was read fresh this tick (an unknown sample changes
    // nothing). `isDown`: the peer is downed. `ready`: name and position are known. `shown`: another banner already
    // names this peer. Returns true when the notice should be raised now.
    bool step(bool known, bool isDown, bool ready, bool shown, double now)
    {
        if (!known)
            return false;
        if (!isDown)
        {
            down = false;
            done = false;
            return false;
        }
        if (!down)
        {
            down = true;
            done = false;
            since = now;
        }
        if (done)
            return false;
        if (!ready && now - since < kReadyWait)
            return false;
        done = true;
        if (shown || now - lastFire < kCooldown)
            return false;
        lastFire = now;
        return true;
    }
    void reset()
    {
        *this = PeerDownNotice{};
    }
};
} // namespace s2m::damage
