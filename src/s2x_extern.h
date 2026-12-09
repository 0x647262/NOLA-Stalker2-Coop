#pragma once
#include <cstdint>
#include <string>

extern "C"
{
    uint64_t s2x_load_asset(const wchar_t *path);
    uint64_t s2x_spawn_actor(const wchar_t *cls, double x, double y, double z, double pitch, double yaw, double roll);
    bool s2x_isn_hand_suppressed(uint64_t pawn, const char *handSid);
    bool s2x_nd_send_ok();
    bool s2x_nd_apply_ok();
    void s2x_nd_sent(double amount);
    void s2x_nd_applied(double amount, double hp0, double hp1);
    bool s2n_nat_is_own(uint64_t a);
    bool s2n_nat_is_listed_addr(uint64_t a);
    bool s2n_nat_is_listed_uid(int32_t uid);
    bool s2n_nat_inert(uint64_t a, long long uid, int on);
    bool s2n_nat_park_twin(uint64_t a, long long uid);
    void s2n_nat_host_view_reset(int view);
    bool s2n_nat_redress(uint64_t actorAddr, const char *meshGenSid);
    bool s2n_nat_redress_ex(uint64_t actorAddr, const char *meshGenSid, const char *helmetMeshSid, bool force,
                            char *picksOut, int picksCap, int *noopOut);
    bool s2m_alife_disarm_unit(void *unit, const char *site);
    bool s2m_alife_unit_bad98(void *unit, const char *site);
    bool s2m_items_open_stash(uintptr_t *outCtr, uint64_t *outWidget);
    bool s2m_items_refresh_widget(uint64_t widgetAddr);
    bool s2m_lock_dialog_shown();
    uint64_t s2m_lock_dialog_view();
    bool s2m_lock_in_vendor();
    bool s2m_story_npc(uint64_t addr, char *guid_out, int cap);
    bool s2m_trace_line(double ax, double ay, double az, double bx, double by, double bz, bool *hit, double *impactZ);
    uint64_t s2m_travel_spawn_source(double x, double y, double z);
    bool s2m_session_em_nosave();
    void s2m_session_em_save_begin(const char *why);
    void s2m_session_em_save_end(const char *why);
    bool s2m_session_em_god();
    bool s2m_session_em_resume_manual();
    void s2m_session_clock_ping();
    void s2m_session_clock_state(char *out, int n);
    bool s2m_session_hc_adopted(const char *key);
    bool s2m_save_join_busy();
    bool s2m_ls_before_load();
    void s2m_pop_unmute_audio(uint64_t p);
    void s2m_wshot_unroot_all();
}
