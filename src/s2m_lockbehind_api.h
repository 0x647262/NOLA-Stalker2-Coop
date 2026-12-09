#pragma once
#include <cstdint>
#include <string>

extern "C"
{
    void s2m_lockbehind_tick();
    bool s2m_lockbehind_on();
    void s2m_lockbehind_before_save();
    void s2m_lockbehind_world_exit();
    bool s2m_lockbehind_hold(const wchar_t *nodeLower);
}
