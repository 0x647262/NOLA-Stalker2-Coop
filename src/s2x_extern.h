#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

extern "C"
{
    uint64_t s2x_load_asset(const wchar_t *path);
    uint64_t s2x_spawn_actor(const wchar_t *cls, double x, double y, double z, double pitch, double yaw, double roll);
    bool s2x_isn_hand_suppressed(uint64_t pawn, const char *handSid);
    bool s2x_nd_send_ok_view(int v);
    bool s2x_nd_apply_ok();
    void s2x_nd_sent(double amount);
    void s2m_damage_nd_hit(int view, uint32_t atk, double dmg, const char *bone);
    void s2x_nd_applied(double amount, double hp0, double hp1);
    bool s2n_nat_is_own(uint64_t a);
    bool s2n_nat_is_own_non_vendor_spawn(uint64_t a);
    bool s2n_nat_is_vend_addr(uint64_t a);
    bool s2n_nat_vend_released(uint64_t a);
    bool s2n_nat_is_listed_addr(uint64_t a);
    bool s2n_nat_is_listed_uid(int32_t uid);
    bool s2n_nat_is_vend_uid(int32_t uid);
    bool s2n_nat_inert(uint64_t a, long long uid, int on);
    bool s2n_nat_park_twin(uint64_t a, long long uid);
    void s2n_nat_host_view_reset(int view);
    bool s2n_nat_redress(uint64_t actorAddr, const char *meshGenSid);
    bool s2n_nat_redress_ex(uint64_t actorAddr, const char *meshGenSid, const char *helmetMeshSid, bool force,
                            char *picksOut, int picksCap, int *noopOut, const char *picksList);
    bool s2n_nat_body_picks(uint64_t actorAddr, char *out, int cap);
    bool s2m_alife_disarm_unit(void *unit, const char *site);
    bool s2m_alife_unit_bad98(void *unit, const char *site);
    bool s2m_items_open_stash(uintptr_t *outCtr, uint64_t *outWidget);
    bool s2m_items_refresh_widget(uint64_t widgetAddr);
    bool s2m_lock_dialog_shown();
    uint64_t s2m_lock_dialog_view();
    bool s2m_lock_in_vendor();
    bool s2m_lock_vend_trade_open();
    bool s2m_story_npc(uint64_t addr, char *guid_out, int cap);
    bool s2m_trace_line(double ax, double ay, double az, double bx, double by, double bz, bool *hit, double *impactZ);
    uint64_t s2m_travel_spawn_source(double x, double y, double z);
    bool s2m_session_em_nosave();
    void s2m_session_em_save_begin(const char *why);
    void s2m_session_em_save_end(const char *why);
    void s2m_damage_before_save();
    void s2m_damage_on_save_enqueue(const char *guid, const wchar_t *dir);
    void s2m_damage_on_world_load(const char *guid, const wchar_t *dir);
    bool s2m_session_em_god();
    bool s2m_session_em_resume_manual();
    void s2m_session_clock_ping();
    void s2m_session_clock_state(char *out, int n);
    bool s2m_session_hc_adopted(const char *key);
    bool s2m_save_join_busy();
    bool s2m_ls_before_load();
    bool s2m_ls_host_up();
    void s2m_save_host_session_end();
    void s2m_pop_unmute_audio(uint64_t p);
    void s2m_pop_unpause_anims(uint64_t p);
    void s2m_menu_shutdown();
    void s2x_bridge_set_net_probe(bool (*fn)(int view, double *last_rx_age, bool *sx_busy));
    void s2x_bridge_set_lanes_probe(bool (*fn)(int view));
    void s2x_bridge_set_iw_probe(bool (*fn)(int view, bool *loading));
    void s2m_damage_set_link_rtt(double (*fn)());
    void s2m_wshot_unroot_all();
    bool s2n_nat_bullet_on();
    bool s2n_nat_bullet_covered(uint64_t actorAddr);
    void s2m_wshot_nat_bullet(uint64_t copyAddr, double sx, double sy, double sz, double dx, double dy, double dz);
    void s2m_items_hot_flush();
    void s2m_quest_hot_flush();
    void s2x_io_set_oodle_dec(bool (*fn)(const void *src, size_t srcLen, void *dst, size_t rawLen));
    bool s2n_nat_story_addr(uint64_t a);
    bool s2n_nat_story_guid(uint64_t a, char *buf, int cap);
    void s2m_cgcmc_set_block_uids(const uint32_t *uids, size_t n);
    void s2m_items_before_save();
    // Defined in s2m_solo.cpp: the client keeps its video scene take open while the host still reports the Bink
    // video as alive. Travel must not release the remote cinematic before that.
    bool s2m_solo_scene_video_hold();
    // Defined in s2m_quest_host.cpp: when the host quest layer last logged a quest event, on the x0::now() clock.
    double s2m_quest_host_last_event_at();
    void s2m_loadscreen_reanchor_dose();
    // Optional vault cloud hooks. When the vault module is absent the linker aliases these to the no-op stubs
    // defined by the module that owns the item state.
    void s2m_vault_cloud_mirror_file(const char *rel);
    void s2m_vault_cloud_ensure_restored();
}

namespace nola::threads
{
enum class ManifestStateKind : uint8_t
{
    idle = 0,
    run = 1,
    done = 2,
    abort = 3
};

inline const char *manifest_name(uint8_t s) noexcept
{
    switch (static_cast<ManifestStateKind>(s))
    {
    case ManifestStateKind::run:
        return "run";
    case ManifestStateKind::done:
        return "done";
    case ManifestStateKind::abort:
        return "abort";
    default:
        return "idle";
    }
}

struct Stats
{
    std::atomic<uint64_t> net_splice_n{0};
    std::atomic<uint64_t> net_splice_max_us{0};
    std::atomic<uint64_t> net_idle_skip{0};
    std::atomic<uint64_t> mi_hold_max_us{0};
    std::atomic<uint64_t> flag_dyn{0};
    std::atomic<uint64_t> flag_epoch_rebind{0};
    std::atomic<uint32_t> vault_q{0};
    std::atomic<uint32_t> vault_hwm{0};
    std::atomic<uint64_t> vault_writes{0};
    std::atomic<uint64_t> vault_mem_hits{0};
    std::atomic<uint64_t> vault_max_us{0};
    std::atomic<uint32_t> log_q{0};
    std::atomic<uint32_t> log_hwm{0};
    std::atomic<uint64_t> log_sent{0};
    std::atomic<uint64_t> log_drop{0};
    std::atomic<uint64_t> log_max_us{0};
    std::atomic<uint8_t> manifest{0};
};

inline Stats &stats() noexcept
{
    static Stats s;
    return s;
}

template <typename T> inline void atomic_max(std::atomic<T> &dst, T v) noexcept
{
    T cur = dst.load(std::memory_order_relaxed);
    while (v > cur && !dst.compare_exchange_weak(cur, v, std::memory_order_relaxed))
    {
    }
}
} // namespace nola::threads
