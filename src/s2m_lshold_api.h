#pragma once
#include <cstdint>
#include <string>

extern "C"
{
    bool s2m_lshold_busy();
    void s2m_lshold_rearm();
    void s2m_lshold_prefetch();
    void s2m_lshold_adopt_prefetch(const std::string *reqId);
}

namespace s2m_lshold
{
inline void prefetch()
{
    s2m_lshold_prefetch();
}
inline void adopt_prefetch(const std::string &id)
{
    s2m_lshold_adopt_prefetch(&id);
}
} // namespace s2m_lshold
