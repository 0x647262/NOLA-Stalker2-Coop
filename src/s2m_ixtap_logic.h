#pragma once
#include <array>
#include <atomic>
#include <cstddef>

#include "s2m_ixtap.h"

namespace s2m_ixtap
{
// Fixed list of interact gates. A press is blocked when any registered gate says so. Registration is idempotent (a
// module may re-register every tick without taking a second slot) and lock-free, so the input detour can read it on
// any thread while modules add gates.
class GateList
{
  public:
    static constexpr size_t kMax = 4;

    bool add(Gate g)
    {
        if (!g)
            return false;
        for (auto &s : slots_)
        {
            Gate cur = s.load(std::memory_order_acquire);
            if (cur == g)
                return true;
            if (!cur)
            {
                Gate expected = nullptr;
                if (s.compare_exchange_strong(expected, g, std::memory_order_acq_rel))
                    return true;
                if (expected == g)
                    return true;
            }
        }
        return false;
    }

    bool any() const
    {
        for (const auto &s : slots_)
        {
            Gate g = s.load(std::memory_order_acquire);
            if (g && g())
                return true;
        }
        return false;
    }

    size_t size() const
    {
        size_t n = 0;
        for (const auto &s : slots_)
            n += s.load(std::memory_order_acquire) ? 1 : 0;
        return n;
    }

  private:
    std::array<std::atomic<Gate>, kMax> slots_{};
};
} // namespace s2m_ixtap
