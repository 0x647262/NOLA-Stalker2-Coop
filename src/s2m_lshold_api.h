#pragma once
#include <cstdint>
#include <string>

extern "C"
{
    bool s2m_lshold_busy();
    void s2m_lshold_rearm();
    void s2m_lshold_prefetch();
}

namespace s2m_lshold
{
inline void prefetch()
{
    s2m_lshold_prefetch();
}
} // namespace s2m_lshold
