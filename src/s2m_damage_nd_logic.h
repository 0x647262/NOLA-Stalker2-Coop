#pragma once
// Hand-off from the host's #ND emitter to the game-thread flinch tick.
//
// The emitter re-sends every retained hit on each drain, but reports each hit as new exactly once. The callback for a
// new hit latches one record per view here; the damage tick takes it and plays the flinch. Nothing in this file calls
// into the game, so it is safe on the emitter's thread.
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace s2m::damage
{
struct NdFlinchHit
{
    uint32_t atk = 0;
    double dmg = 0;
    char bone[48] = {};
};

class NdFlinchLatch
{
  public:
    static constexpr int kViews = 4;

    // Latch a new hit for `view`. While one is still pending the larger hit wins; an equal one replaces it.
    void note(int view, uint32_t atk, double dmg, const char *bone)
    {
        if (view < 0 || view >= kViews)
            return;
        std::lock_guard<std::mutex> g(mu_);
        Slot &s = slot_[view];
        if (s.pending && dmg < s.hit.dmg)
            return;
        s.pending = true;
        s.hit.atk = atk;
        s.hit.dmg = dmg;
        size_t n = 0;
        if (bone)
            for (; n + 1 < sizeof s.hit.bone && bone[n]; ++n)
                s.hit.bone[n] = bone[n];
        s.hit.bone[n] = 0;
    }
    // Take and clear the pending hit for `view`.
    bool take(int view, NdFlinchHit &out)
    {
        if (view < 0 || view >= kViews)
            return false;
        std::lock_guard<std::mutex> g(mu_);
        Slot &s = slot_[view];
        if (!s.pending)
            return false;
        out = s.hit;
        s.pending = false;
        return true;
    }
    void clear()
    {
        std::lock_guard<std::mutex> g(mu_);
        for (Slot &s : slot_)
            s = Slot{};
    }

  private:
    struct Slot
    {
        NdFlinchHit hit;
        bool pending = false;
    };
    std::mutex mu_;
    Slot slot_[kViews];
};
} // namespace s2m::damage
