#pragma once
#include <cstdint>
#include <string>

extern "C"
{
    bool s2m_lshold_busy();
    void s2m_lshold_rearm();
}
