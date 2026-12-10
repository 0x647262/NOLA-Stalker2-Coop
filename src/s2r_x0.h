#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace s2r
{
struct Config;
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
bool x0_take_bye_view(int view, uint64_t &seen, std::string &sid, bool *real = nullptr);
bool x0_roster(Roster &r);
int x0_x1_budget(int view);
bool x0_session(int mode, const std::string &peer, int port, std::string &why);
void x0_stop_relay_keep_steam();
int x0_session_mode();
std::string x0_session_peer();
bool x0_dormant();
bool x0_stats(Stats &out);
void x0_world(const std::string &w);
void x0_set_netbin(bool on);
std::string x0_wire_ver();
void x0_set_link_metrics_port(uint16_t local_port, int ping_ms, float quality_min, bool proxy_active = true);
using SxBuildFn = std::function<bool(const std::string &wid, const std::string &base_hguid, std::string &out_buf)>;
using SxRecvFn = std::function<void(const std::string &wid, std::string data)>;
void x0_set_sx_ram_builder(SxBuildFn fn);
void x0_put_sx_pkg(std::string wid, std::string data, std::string base_hguid = {});
void x0_set_sx_raw_want(std::string wid, std::string base_hguid, SxRecvFn on_done);
void x0_clear_sx_raw_want();
} // namespace s2r
