#pragma once
#include <cstdint>
#include <string>

extern "C"
{
    bool s2m_solo_quest_muted(const char *quest);
    bool s2m_solo_quest_hostonly(const char *quest);
    bool s2m_solo_scene_take();
    bool s2m_solo_host_scene_open();
    bool s2m_solo_join_pass(int on, int *asked, int *allowed, unsigned *mask);
    void s2m_solo_allow_radio(const char *sid);
    int64_t s2m_solo_scene_end_ms();
}

double s2m_solo_scene_start_at();
std::string s2m_solo_scene_node();
