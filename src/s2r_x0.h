#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include "s2r_link_logic.h"

namespace s2r
{
struct Config;
struct PoseStamp;
struct Roster;
struct Stats;
Config x0_config();
Config x0_config_role(bool host);
void x0_init();
bool x0_start();
void x0_stop();
bool x0_active();
bool x0_mailbox();
void x0_out(std::string text);
bool x0_in(std::string &text);
std::string x0_status();
bool x0_bye(int wait_ms);
void x0_pre_exit();
bool x0_take_bye(uint64_t &seen, std::string &sid, bool *real = nullptr);
bool x0_in_view(int view, std::string &text);
size_t x0_drain_poses(int view, PoseStamp *out, size_t max_out);
bool x0_take_bye_view(int view, uint64_t &seen, std::string &sid, bool *real = nullptr);
bool x0_roster(Roster &r);
int x0_x1_budget(int view);
bool x0_session(int mode, const std::string &peer, int port, std::string &why);
void x0_stop_relay_keep_steam();
int x0_session_mode();
std::string x0_session_peer();
uint64_t x0_active_lobby();
bool x0_repoint_peer(const std::string &host, int port, uint64_t lobby);
bool x0_dormant();
bool x0_stats(Stats &out);
void x0_world(const std::string &w);
void x0_set_netbin(bool on);
std::string x0_wire_ver();
// This process as told to peers: proc/log ids, hot generation, wire build, host world and kh.
link::Ident x0_link_self();
// What the peer on `view` said in T_HELLO; false when no net is running.
bool x0_peer_link(int view, link::PeerLink &out);
// Host's loaded save (first 8 chars of its guid) and timeline kh, for the hello. kh < 0 clears it.
void x0_link_world_save(const std::string &guid);
void x0_link_world_kh(int kh);
void x0_set_link_metrics_port(uint16_t local_port, int ping_ms, float quality_min, bool proxy_active = true);
using SxBuildFn = std::function<bool(const std::string &wid, const std::string &base_hguid, std::string &out_buf)>;
using SxRecvFn = std::function<void(const std::string &wid, std::string data)>;
void x0_set_sx_ram_builder(SxBuildFn fn);
void x0_put_sx_pkg(std::string wid, std::string data, std::string base_hguid = {});
void x0_set_sx_raw_want(std::string wid, std::string base_hguid, SxRecvFn on_done);
void x0_clear_sx_raw_want();

// A Steam relay binds a fresh ephemeral loopback socket on every link start, so a hot-restored
// client has to follow the new port. The routing decision stays pure so it can be exercised
// without a game process.
enum class JoinRoute : uint8_t
{
    connect = 0,
    repoint,
    park
};

inline JoinRoute join_route(int session_mode, uint64_t active_lobby, uint64_t note_lobby, bool world, bool save_valid)
{
    constexpr int kSessionClient = 2;
    if (world && session_mode == kSessionClient && note_lobby != 0 && note_lobby == active_lobby)
        return JoinRoute::repoint;
    if (world || !save_valid)
        return JoinRoute::park;
    return JoinRoute::connect;
}

// A left lobby can never be reached again through its old loopback port.
inline bool stale_join_target(uint64_t target_lobby, uint64_t note_lobby, bool left)
{
    return left && (note_lobby == 0 || note_lobby == target_lobby);
}
} // namespace s2r
