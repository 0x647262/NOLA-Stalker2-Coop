#pragma once
#include <cstdint>
#include <vector>

namespace s2m_pcompass
{
struct DeadMark
{
    uint64_t key = 0;
    double x = 0, y = 0, z = 0;
    int32_t localUid = 0;
};

void set_dead_markers(const std::vector<DeadMark> &list);
void clear_dead_markers();
} // namespace s2m_pcompass

extern "C"
{
    void s2m_pcompass_before_save();
}
