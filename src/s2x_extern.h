#pragma once
#include <cstdint>
#include <string>

extern "C"
{
    uint64_t s2x_load_asset(const wchar_t *path);
    uint64_t s2x_spawn_actor(const wchar_t *cls, double x, double y, double z, double pitch, double yaw, double roll);
    bool s2x_isn_hand_suppressed(uint64_t pawn, const char *handSid);
    bool s2n_nat_is_own(uint64_t a);
    bool s2n_nat_is_listed_addr(uint64_t a);
    bool s2n_nat_is_listed_uid(int32_t uid);
    bool s2n_nat_inert(uint64_t a, long long uid, int on);
    bool s2n_nat_park_twin(uint64_t a, long long uid);
    bool s2n_nat_redress(uint64_t actorAddr, const char *meshGenSid);
    bool s2m_story_npc(uint64_t addr, char *guid_out, int cap);
    bool s2m_trace_line(double ax, double ay, double az, double bx, double by, double bz, bool *hit, double *impactZ);
    bool s2m_session_em_nosave();
    void s2m_session_em_save_begin(const char *why);
    void s2m_session_em_save_end(const char *why);
    bool s2m_session_em_god();
    bool s2m_save_join_busy();
    bool s2m_ls_before_load();
    void s2m_pop_unmute_audio(uint64_t p);
}
