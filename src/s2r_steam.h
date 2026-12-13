#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace s2r
{
struct SteamNote
{
    enum class Kind : uint8_t
    {
        hosting = 0,
        closed,
        member_in,
        member_out,
        joined,
        join_fail,
        none,
        host_left,
        unavailable,
        join_deferred,
        wire_mismatch
    };
    // Which link raised the note; picks the wording of the player-facing text.
    enum class Transport : uint8_t
    {
        steam = 0,
        eos
    };
    Kind kind = Kind::none;
    Transport transport = Transport::steam;
    uint64_t lobby = 0, id = 0;
    std::string name;
    int n = 0, max = 0, code = 0, port = 0;
    bool host_ready = true;
    std::string why;
    std::string join_code; // EOS lobby join code, set on `hosting`
};
using SteamNoteFn = std::function<void(const SteamNote &)>;

struct FriendSnap
{
    uint64_t id = 0;
    std::string name;
    std::string nick;
    int persona_state = 0;
    bool in_this_game = false;
    uint64_t lobby = 0;
    bool is_nola = false;
    int members = 0;
    int max_members = 0;
    double updated_s = 0;
};

void steam_menu(SteamNoteFn fn);
bool steam_find();
void steam_join(uint64_t lobby);
void steam_set_live_peer(bool v);
void steam_set_ready(bool v);
bool steam_peer_ready();
void steam_session(int mode, const std::string &peer, int port, int listen_port = 0);
bool steam_host_peer(std::string &host, int &port);
void steam_stop();
int steam_stop_exit();
int steam_stop_hot_keep_lobby();
void steam_set_wire(const std::string &wire, int wire_chk = 1);
void steam_set_hot_retry(bool on);
void steam_hot_restore(uint64_t lobby, bool hosting, const std::string &wire, uint32_t epoch, int wire_chk = 1);
void steam_invite();
bool steam_invite_user(uint64_t steam_id);
std::vector<FriendSnap> steam_friend_snaps();
void steam_refresh_friends();
uint64_t steam_lobby_id();
uint64_t steam_self_id();
bool steam_is_hosting();
std::string steam_status();
std::string steam_persona_name();
void steam_restart();
bool steam_proxy_active();
} // namespace s2r

namespace s2r::steam
{
constexpr int CB_LOBBY_JOIN_REQ = 333;
constexpr int CB_LOBBY_ENTER = 504;
constexpr int CB_LOBBY_MATCH_LIST = 510;
constexpr int CB_LOBBY_CREATED = 513;
constexpr int CB_SESSION_REQ = 1251;
constexpr int SIZE_LOBBY_JOIN_REQ = 16;
constexpr int SIZE_LOBBY_ENTER = 24;
constexpr int SIZE_LOBBY_MATCH_LIST = 4;
constexpr int SIZE_LOBBY_CREATED = 16;
constexpr int SIZE_IDENTITY = 136;
constexpr int SIZE_FRIEND_GAME = 24;
constexpr int SEND_UNRELIABLE_NO_NAGLE_AUTORESTART = 33;
constexpr int LOBBY_FRIENDS_ONLY = 1;
constexpr int LOBBY_PUBLIC = 2;
constexpr int RESULT_OK = 1;
constexpr int ENTER_SUCCESS = 1;
constexpr int ENTER_DOESNT_EXIST = 2;
constexpr int ENTER_NOT_ALLOWED = 3;
constexpr int ENTER_FULL = 4;
constexpr int ENTER_ERROR = 5;
constexpr int ENTER_LIMITED = 7;
constexpr int ENTER_NOT_NOLA = 100;
constexpr int ENTER_NO_HOST = 101;
constexpr int ENTER_WIRE_MISMATCH = 102;
constexpr int FRIEND_FLAG_IMMEDIATE = 4;
constexpr int LOBBY_CMP_EQUAL = 0;
constexpr int LOBBY_DIST_WORLDWIDE = 3;
constexpr int NET_CFG_SEND_BUFFER_SIZE = 9;
constexpr int NET_CFG_SEND_RATE_MIN = 10;
constexpr int NET_CFG_SEND_RATE_MAX = 11;
constexpr int NET_CFG_P2P_ICE_ENABLE = 104;
constexpr int NET_CFG_SCOPE_GLOBAL = 1;
constexpr int NET_CFG_TYPE_INT32 = 1;
constexpr int32_t SDR_SEND_RATE_MIN_BPS = 1 * 1024 * 1024;
constexpr int32_t SDR_SEND_RATE_MAX_BPS = 4 * 1024 * 1024;
constexpr int32_t SDR_SEND_BUFFER_SIZE_B = 2 * 1024 * 1024;
constexpr int32_t ICE_ENABLE_DEFAULT = 2; // ICE_Enable_Private: direct LAN + Valve SDR relay on WAN
constexpr size_t SDR_INFO_POP_RELAY_OFF = 0xB0;
constexpr size_t SDR_INFO_STATE_OFF = 0xB4;
static_assert(SDR_SEND_RATE_MIN_BPS <= SDR_SEND_RATE_MAX_BPS);
constexpr const char *LOBBY_KEY = "nola";
constexpr const char *LOBBY_VAL = "2";
constexpr const char *KEY_HOST = "host";
constexpr const char *KEY_MAX = "max";
constexpr const char *KEY_NAME = "name";
constexpr const char *KEY_DEV = "nola_dev";
constexpr const char *KEY_READY = "ready";
constexpr const char *KEY_WIRE = "nola_wire";
constexpr const char *KEY_EPOCH = "nola_hot_epoch";

class CbBase
{
  public:
    virtual void Run(void *param) = 0;
    virtual void Run(void *param, bool io_failure, uint64_t call) = 0;
    virtual int GetCallbackSizeBytes() = 0;
    uint8_t flags = 0;
    int id = 0;
};

struct Identity
{
    alignas(8) uint8_t b[SIZE_IDENTITY] = {};
};

struct Message
{
    void *data;
    int size;
    uint32_t conn;
    Identity peer;
};
static_assert(offsetof(Message, size) == 8);
static_assert(offsetof(Message, peer) == 16);

struct FriendGame
{
    uint64_t game;
    uint32_t ip;
    uint16_t port;
    uint16_t query;
    uint64_t lobby;
};
static_assert(sizeof(FriendGame) == SIZE_FRIEND_GAME);
static_assert(offsetof(FriendGame, lobby) == 16);

struct Api
{
    void *mod = nullptr;
    int32_t (*GetHSteamUser)() = nullptr;
    void (*RunCallbacks)() = nullptr;
    void (*RegisterCallback)(CbBase *, int) = nullptr;
    void (*UnregisterCallback)(CbBase *) = nullptr;
    void (*RegisterCallResult)(CbBase *, uint64_t) = nullptr;
    void (*UnregisterCallResult)(CbBase *, uint64_t) = nullptr;
    void *(*User)() = nullptr;
    bool (*BLoggedOn)(void *) = nullptr;
    uint64_t (*GetSteamID)(void *) = nullptr;
    void *(*Friends)() = nullptr;
    void (*InviteDialog)(void *, uint64_t) = nullptr;
    const char *(*PersonaName)(void *) = nullptr;
    const char *(*FriendPersonaName)(void *, uint64_t) = nullptr;
    int (*FriendPersonaState)(void *, uint64_t) = nullptr;
    const char *(*PlayerNickname)(void *, uint64_t) = nullptr;
    int (*FriendCount)(void *, int) = nullptr;
    uint64_t (*FriendByIndex)(void *, int, int) = nullptr;
    bool (*FriendGamePlayed)(void *, uint64_t, FriendGame *) = nullptr;
    void *(*Matchmaking)() = nullptr;
    uint64_t (*CreateLobby)(void *, int, int) = nullptr;
    uint64_t (*JoinLobby)(void *, uint64_t) = nullptr;
    void (*LeaveLobby)(void *, uint64_t) = nullptr;
    int (*NumMembers)(void *, uint64_t) = nullptr;
    uint64_t (*MemberByIndex)(void *, uint64_t, int) = nullptr;
    bool (*SetLobbyData)(void *, uint64_t, const char *, const char *) = nullptr;
    const char *(*GetLobbyData)(void *, uint64_t, const char *) = nullptr;
    bool (*RequestLobbyData)(void *, uint64_t) = nullptr;
    bool (*InviteUserToLobby)(void *, uint64_t, uint64_t) = nullptr;
    uint64_t (*LobbyOwner)(void *, uint64_t) = nullptr;
    bool (*SetMemberLimit)(void *, uint64_t, int) = nullptr;
    int (*GetMemberLimit)(void *, uint64_t) = nullptr;
    uint64_t (*RequestLobbyList)(void *) = nullptr;
    void (*ListStringFilter)(void *, const char *, const char *, int) = nullptr;
    void (*ListDistanceFilter)(void *, int) = nullptr;
    uint64_t (*LobbyByIndex)(void *, int) = nullptr;
    void *(*Utils)() = nullptr;
    uint32_t (*AppID)(void *) = nullptr;
    bool (*OverlayEnabled)(void *) = nullptr;
    void *(*Messages)() = nullptr;
    int (*SendToUser)(void *, const Identity *, const void *, uint32_t, int, int) = nullptr;
    int (*Receive)(void *, int, Message **, int) = nullptr;
    bool (*Accept)(void *, const Identity *) = nullptr;
    bool (*Close)(void *, const Identity *) = nullptr;
    int (*GetSessionConnectionInfo)(void *, const Identity *, void *, void *) = nullptr;
    void (*Release)(Message *) = nullptr;
    void (*IdSet)(Identity *, uint64_t) = nullptr;
    uint64_t (*IdGet)(const Identity *) = nullptr;
    void (*IdClear)(Identity *) = nullptr;
    void *(*NetUtils)() = nullptr;
    void (*InitRelay)(void *) = nullptr;
    bool (*SetConfigValue)(void *, int, int, intptr_t, int, const void *) = nullptr;
    bool load(void *module, std::string &missing);
};

enum class Net : uint8_t
{
    steam = 0,
    ip,
    auto_net,
    eos
};
enum class Sdk : uint8_t
{
    none = 0,
    steam,
    eos
};
using SdkDetectFn = std::function<Sdk(std::string *)>;
bool parse_net(std::string_view v, Net &out);
Sdk detect_sdk(std::string *why = nullptr);
void set_sdk_detector_for_test(SdkDetectFn fn);
Net resolve_net(Net wanted, Sdk detected);
bool parse_connect_lobby(std::wstring_view cmdline, uint64_t &lobby);
void **find_import_slot(void *module, const char *dll, const char *fn);
const char *enter_text(int code);

enum class State : uint8_t
{
    off = 0,
    waiting,
    ready,
    creating,
    hosting,
    finding,
    joining,
    joined,
    failed
};
const char *state_name(State s);

struct IcePolicy
{
    bool apply = false;
    int32_t value = ICE_ENABLE_DEFAULT;
    bool public_ip = false;
    bool rejected = false;
    const char *why = "private_lan_sdr";
};
IcePolicy eval_ice_policy(int wanted);
std::string format_sdr_route(int rc, const uint8_t *info, size_t info_len);

struct Config
{
    std::string role;
    int net_port = 0;
    double wait_s = 60;
    std::wstring cmdline;
    void *module = nullptr;
    void **pump_slot = nullptr;
    int hook = 0;
    int channel = 0;
    int loop_ms = 2;
    double poll_s = 0.5;
    double retry_s = 10;
    double unhook_wait_s = 2;
    int join_ms = 1000;
    double linger_s = 2;
    int ice_enable = ICE_ENABLE_DEFAULT;
};

struct HostOpts
{
    int members = 2;
    bool multi = false;
    bool open = false;
    std::string tag;
    int relay_port = 0;
    bool ready = true;
};

struct FindOpts
{
    bool friends = true;
    bool search = false;
    std::string tag;
};

struct Event
{
    enum class Kind : uint8_t
    {
        ready = 0,
        hosting,
        closed,
        member_in,
        member_out,
        joined,
        join_fail,
        found,
        host_left,
        join_deferred,
        wire_mismatch
    };
    Kind kind = Kind::ready;
    uint64_t lobby = 0, id = 0;
    std::string name;
    int n = 0, max = 0, code = 0;
    bool host_ready = true;
    std::string why;
};

struct Stats
{
    uint64_t sent = 0, sent_bytes = 0, recv = 0, recv_bytes = 0, foreign = 0, local_foreign = 0, nopeer = 0,
             send_err = 0;
    uint64_t sess_ok = 0, sess_rej = 0, pumps = 0, invites = 0, joins = 0;
    int last_err = 0;
    int socks = 0;
    int sdr_state = 0;
    int sdr_ping = -1;
    float sdr_qloc = -1.f;
    float sdr_qrem = -1.f;
    char sdr_route[24] = "unknown";
};

using LogFn = std::function<void(const std::string &)>;
using LogLvlFn = std::function<void(uint8_t, const std::string &)>;
using FailFn = std::function<void()>;
using EventFn = std::function<void(const Event &)>;
using SdrMetricFn = std::function<void(uint16_t local_port, int ping_ms, float quality_min)>;

class Link
{
  public:
    Link();
    ~Link();
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;
    void set_log_lvl(LogLvlFn fn);
    void set_sdr_metric_fn(SdrMetricFn fn);
    bool start(const Config &c, LogFn log, FailFn on_fail, EventFn on_event = {});
    void stop();
    bool stop_bounded();
    bool stop_hot_keep_lobby();
    void set_wire(const std::string &wire, int wire_chk = 1);
    void set_hot_retry(bool on);
    void hot_restore(uint64_t lobby, bool hosting, const std::string &wire, uint32_t epoch, int wire_chk = 1);
    bool running() const;
    bool ready() const;
    int port() const;
    int net_port() const;
    void set_relay_port(int p);
    void set_live_peer(bool v);
    void host_open(const HostOpts &o);
    void host_close();
    void host_limit(int members, bool multi);
    void set_ready(bool v);
    bool peer_host_ready() const;
    void find(const FindOpts &o);
    void refresh_friends();
    std::vector<FriendSnap> friend_snaps() const;
    void invite();
    void invite_user(uint64_t steam_id);
    void join(uint64_t lobby);
    void leave();
    State state() const;
    bool hosting() const;
    bool multi() const;
    uint64_t self() const;
    uint64_t lobby() const;
    uint64_t peer() const;
    std::vector<uint64_t> members() const;
    int member_port(uint64_t id) const;
    Stats stats() const;
    std::string status() const;

  private:
    bool halt(bool bounded);
    struct Impl;
    std::unique_ptr<Impl> p_;
};
} // namespace s2r::steam

// Defined in s2r_steam_x0.cpp: forwards a `SteamNote` (passed as `const SteamNote *`) to the shared note sink.
extern "C" void nola_steam_c_emit_note(const void *p);
