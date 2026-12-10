#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace s2x_modbus
{
inline constexpr size_t kKvSentinelLen = 4; // "NKV\x01"
inline constexpr size_t kMaxIdLen = 32;
inline constexpr size_t kMaxValBytes = 256;
inline constexpr size_t kMaxScopeKeys = 64;
inline constexpr size_t kMaxScopeBytes = 16384;
inline constexpr size_t kRateLimitBps = 4096;

inline bool is_kv_populated(std::string_view blob) noexcept
{
    return blob.size() >= kKvSentinelLen && blob[0] == 'N' && blob[1] == 'K' && blob[2] == 'V' && blob[3] == '\x01';
}

struct ModEvent
{
    int sender_pid = 0;
    std::string mod_id;
    std::string key;
    std::string payload;
};

// Pure identifier validation ([A-Za-z0-9_.-]{1,32}).
bool valid_id(std::string_view s) noexcept;

// Binary NolaKv persistence hooks (used by s2m_vault.cpp).
std::string export_world_kv();                               // >=4B NolaKv sentinel, never ""
bool import_world_kv(std::string_view blob);                 // "" clears; false if non-empty blob corrupt
std::string export_player_kv(int owner_pid = -1);            // -1 = local x0::my_pid(); >=4B sentinel
bool import_player_kv(int owner_pid, std::string_view blob); // -1 = local; "" clears; false if corrupt
void on_host_rx_player_kv(std::function<void(int view, int sender_pid, std::string_view kv_blob)> cb);

// Runtime mod bus operations (thread-safe).
bool emit_event(std::string_view mod_id, std::string_view key, std::string_view payload);
bool set_player_state(std::string_view mod_id, std::string_view key, std::string_view val);
bool set_world_state(std::string_view mod_id, std::string_view key, std::string_view val); // Host only
bool get_player_state(int owner_pid, std::string_view mod_id, std::string_view key, std::string &out_val);
bool get_world_state(std::string_view mod_id, std::string_view key, std::string &out_val);
std::vector<ModEvent> poll_events(size_t max_count = 64);

// Lifecycle.
void init();
void reset_session_for_test();
} // namespace s2x_modbus
