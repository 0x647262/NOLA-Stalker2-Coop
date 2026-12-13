#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "s2r_steam.h"

namespace s2r
{

/// Discovered/saved EOS peer entry returned to `nola peer` CLI.
struct EosPeerSnap
{
    std::string puid;
    std::string alias;
    std::string host_name;
    std::string join_code;
    std::string lobby_id;
    bool in_lobby = false;
    bool hosting = false;
    bool stale = false;
    int members = 0;
    int max_members = 0;
    double updated_s = 0;
};

void eos_menu(SteamNoteFn fn);
bool eos_start_if_ready(bool as_default);
bool eos_ensure_started();
bool eos_running();
bool eos_ready();
bool eos_hosting();
std::string eos_puid();
std::string eos_join_code();
void eos_set_wire(const std::string &wire, int wire_chk = 1);
void eos_host_open(int members, bool multi, int relay_port = 0);
void eos_host_close();
bool eos_join_code_or_puid(std::string_view target);
void eos_leave();
void eos_scan(const std::vector<std::pair<std::string, std::string>> &saved_peers);
bool eos_probe_code(std::string_view code);
std::vector<EosPeerSnap> eos_peer_snaps();
bool eos_scan_pending();
void eos_set_relay_port(int port);
void eos_set_relay_mode(int mode);
bool eos_host_peer(std::string &host, int &port);
std::string eos_status();
void eos_pump_frame();
void eos_stop();
void eos_stop_exit();
bool eos_restart();
bool eos_proxy_active();
bool eos_copy_code_toast();
bool eos_looks_like_join_code(std::string_view s, std::string *normalized = nullptr);
bool eos_looks_like_puid(std::string_view s, std::string *normalized = nullptr);

} // namespace s2r

namespace s2r::eos
{

constexpr const char *SOCKET_NAME = "NOLA2";
constexpr const char *KEY_NOLA = "nola";
constexpr const char *VAL_NOLA = "2";
constexpr const char *KEY_HOST = "host";
constexpr const char *KEY_NAME = "name";
constexpr const char *KEY_CODE = "code";
constexpr const char *KEY_WIRE = "nola_wire";
constexpr uint64_t P2P_QUEUE_BYTES = 4ULL * 1024ULL * 1024ULL;
constexpr size_t CODE_LEN = 6;
constexpr const char *CODE_ALPHABET = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";

struct Creds
{
    std::string product_id;
    std::string sandbox_id;
    std::string deployment_id;
    std::string client_id;
    std::string client_secret;
    std::string product_name = "NOLA";
    std::string product_version = "2";
    bool dev_auth = false;
    std::string dev_auth_host = "localhost:6547";
    std::string dev_auth_id = "Host1";

    bool valid() const
    {
        return !product_id.empty() && !sandbox_id.empty() && !deployment_id.empty() && !client_id.empty() &&
               !client_secret.empty();
    }
};

struct Config
{
    std::string role = "host";
    std::string display_name = "Stalker";
    int net_port = 0;
    int relay_mode = 1; // 1 = AllowRelays, 2 = ForceRelays
    double wait_s = 30.0;
    double linger_s = 2.0;
    int channel = 0;
    void *module = nullptr; // optional override (e.g. fake_eos_sdk.dll in offline tests)
    std::wstring dll_dir_hint;
    Creds creds;
};

struct HostOpts
{
    int members = 2;
    bool multi = false;
    int relay_port = 0;
    std::string code;
};

enum class State : uint8_t
{
    off = 0,
    initializing,
    logging_in,
    ready,
    creating,
    hosting,
    searching,
    joining,
    joined,
    failed,
};
const char *state_name(State s);

/// Normalize and validate a 6-char unambiguous EOS join code (`[2-9A-HJ-NP-Z]{6}`, containing >= 1 digit).
bool normalize_join_code(std::string_view raw, std::string &out);

/// Generate a cryptographic 6-char EOS join code using BCryptGenRandom containing >= 1 digit (`2-9`).
std::string generate_join_code();

/// Normalize and validate a 32-hex-char EOS ProductUserId string (lowercase canonical hex).
bool normalize_puid(std::string_view raw, std::string &out);

/// Truncate UTF-8 display name cleanly to 1..32 bytes without splitting multi-byte codepoints.
std::string clamp_utf8_display_name(std::string_view raw, size_t max_bytes = 32);

/// Resolve EOS credentials from runtime overrides (`NOLA_EOS_*` env, `eos.ini`) and compile-time defaults.
Creds resolve_creds(const std::wstring &ini_primary = {}, const std::wstring &ini_secondary = {});

/// Deterministic non-zero 64-bit hash of a string LobbyId for SteamNote::lobby equality checks.
uint64_t hash_lobby_id(std::string_view lobby_id);

/// Clean-room GameThread-pumped EOS link (zero internal background threads).
class Link
{
  public:
    Link();
    ~Link();
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;

    using LogFn = std::function<void(uint8_t lvl, const std::string &)>;
    using EventFn = std::function<void(const steam::Event &)>;

    bool start(const Config &cfg, LogFn log, EventFn on_ev);
    void stop();
    void pump(); // MUST be called only on the single owner thread (UE5 GameThread or single-threaded test loop)

    void set_wire(const std::string &wire, int wire_chk = 1);
    void set_relay_port(int p);
    void set_relay_mode(int mode);
    void set_display_name(const std::string &name);
    void host_open(const HostOpts &o);
    void host_close();
    void join_code(std::string_view code);
    void join_puid(std::string_view puid);
    void leave();
    void scan_puids(const std::vector<std::pair<std::string, std::string>> &peers);
    void probe_code(std::string_view code);

    bool running() const;
    bool ready() const;
    bool hosting() const;
    bool multi() const;
    State state() const;
    int port() const;
    std::string self_puid() const;
    std::string lobby_id() const;
    std::string join_code() const;
    std::string peer_puid() const;
    int member_port(const std::string &puid) const;
    std::vector<std::string> members() const;
    std::vector<EosPeerSnap> peer_snaps() const;
    bool scan_pending() const;
    std::string status() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

} // namespace s2r::eos

// Defined in s2r_eos_x0.cpp: C entry points the Steam link calls when the EOS module is present.
extern "C"
{
    int nola_eos_c_auto_start();
    void nola_eos_c_stop();
    int nola_eos_c_invite_copy();
    void nola_eos_c_set_wire(const char *w, int chk);
    int nola_eos_c_host_peer(int *port_out);
    void nola_eos_c_session(int mode, int listen_port);
    void nola_eos_c_status(char *buf, int cap);
    int nola_eos_c_proxy_active();
}
