#include "s2r_sock.h"
#include "s2r_steam.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace s2r::steam
{
namespace
{
std::string fmt(const char *f, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    int n = std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    if (n <= 0)
        return {};
    if (n < (int)sizeof buf)
        return std::string(buf, (size_t)n);
    std::string big((size_t)n + 1, '\0');
    va_start(ap, f);
    std::vsnprintf(big.data(), big.size(), f, ap);
    va_end(ap);
    big.resize((size_t)n);
    return big;
}

std::string lf_quote(std::string_view s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return std::string(s);
    std::string o;
    o.reserve(s.size() + 2);
    o.push_back('"');
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            o.push_back('\\');
            o.push_back((char)c);
        }
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else
            o.push_back((char)c);
    }
    o.push_back('"');
    return o;
}

constexpr int ENTER_BANNED = 6;
constexpr int ENTER_CLAN_DISABLED = 8;
constexpr int ENTER_COMMUNITY_BAN = 9;
constexpr int ENTER_MEMBER_BLOCKED_YOU = 10;
constexpr int ENTER_YOU_BLOCKED_MEMBER = 11;

const char *sdr_state_name(int s)
{
    switch (s)
    {
    case 0:
        return "none";
    case 1:
        return "connecting";
    case 2:
        return "finding_route";
    case 3:
        return "connected";
    case 4:
        return "closed_peer";
    case 5:
        return "problem_local";
    }
    return "unknown";
}

double now_s()
{
    return s2r::sock::clock_s();
}

template <class T> bool get(HMODULE m, const char *name, T &out, std::string &missing)
{
    out = reinterpret_cast<T>(GetProcAddress(m, name));
    if (out)
        return true;
    if (!missing.empty())
        missing += ",";
    missing += name;
    return false;
}

struct Hook
{
    std::atomic<void *> link{nullptr};
    std::atomic<void (*)(void *)> pre{nullptr};
    std::atomic<void (*)()> real{nullptr};
    std::atomic<int> inflight{0};
};
constexpr int kHooks = 8;
Hook g_hooks[kHooks];

template <int I> void tramp()
{
    Hook &h = g_hooks[I];
    h.inflight.fetch_add(1);
    void *l = h.link.load();
    auto pre = h.pre.load();
    if (l && pre)
        pre(l);
    auto r = h.real.load();
    if (r)
        r();
    h.inflight.fetch_sub(1);
}
void (*const kTramps[kHooks])() = {&tramp<0>, &tramp<1>, &tramp<2>, &tramp<3>,
                                   &tramp<4>, &tramp<5>, &tramp<6>, &tramp<7>};

bool write_slot(void **slot, void *v)
{
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old))
        return false;
    InterlockedExchangePointer(slot, v);
    DWORD tmp = 0;
    VirtualProtect(slot, sizeof(void *), old, &tmp);
    return true;
}

bool restore_slot(void **slot, void *expect, void *v)
{
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old))
        return false;
    void *prev = InterlockedCompareExchangePointer(slot, v, expect);
    DWORD tmp = 0;
    VirtualProtect(slot, sizeof(void *), old, &tmp);
    return prev == expect;
}

const IMAGE_NT_HEADERS64 *nt_of(const uint8_t *base)
{
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return nullptr;
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return nullptr;
    return nt;
}

void **walk_thunks(uint8_t *base, DWORD int_rva, DWORD iat_rva, const char *fn)
{
    if (!int_rva || !iat_rva)
        return nullptr;
    auto names = reinterpret_cast<const IMAGE_THUNK_DATA64 *>(base + int_rva);
    for (size_t i = 0; names[i].u1.AddressOfData; ++i)
    {
        if (IMAGE_SNAP_BY_ORDINAL64(names[i].u1.Ordinal))
            continue;
        auto ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + names[i].u1.AddressOfData);
        if (std::strcmp(reinterpret_cast<const char *>(ibn->Name), fn) == 0)
            return reinterpret_cast<void **>(base + iat_rva) + i;
    }
    return nullptr;
}

bool file_exists(const std::wstring &path)
{
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring parent_dir(const std::wstring &path)
{
    size_t end = path.size();
    while (end > 0 && (path[end - 1] == L'\\' || path[end - 1] == L'/'))
        --end;
    if (end == 0)
        return {};
    size_t pos = path.find_last_of(L"\\/", end - 1);
    if (pos == std::wstring::npos)
        return {};
    return path.substr(0, pos);
}

std::wstring module_dir(HMODULE mod)
{
    std::wstring buf(MAX_PATH, L'\0');
    for (;;)
    {
        DWORD n = GetModuleFileNameW(mod, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0)
            return {};
        if (n < buf.size())
        {
            buf.resize(n);
            return parent_dir(buf);
        }
        if (buf.size() >= 32768)
            return {};
        buf.resize(buf.size() * 2);
    }
}

bool find_in_subdirs(const std::wstring &dir, const wchar_t *suffix)
{
    if (dir.empty())
        return false;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    bool found = false;
    do
    {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
            continue;
        if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0)
            continue;
        if (file_exists(dir + L"\\" + fd.cFileName + suffix))
        {
            found = true;
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}
} // namespace

bool Api::load(void *module, std::string &missing)
{
    missing.clear();
    mod = module;
    HMODULE m = static_cast<HMODULE>(module);
    if (!m)
    {
        missing = "module";
        return false;
    }
    bool ok = true;
    ok &= get(m, "SteamAPI_GetHSteamUser", GetHSteamUser, missing);
    ok &= get(m, "SteamAPI_RunCallbacks", RunCallbacks, missing);
    ok &= get(m, "SteamAPI_RegisterCallback", RegisterCallback, missing);
    ok &= get(m, "SteamAPI_UnregisterCallback", UnregisterCallback, missing);
    ok &= get(m, "SteamAPI_RegisterCallResult", RegisterCallResult, missing);
    ok &= get(m, "SteamAPI_UnregisterCallResult", UnregisterCallResult, missing);
    ok &= get(m, "SteamAPI_SteamUser_v021", User, missing);
    ok &= get(m, "SteamAPI_ISteamUser_BLoggedOn", BLoggedOn, missing);
    ok &= get(m, "SteamAPI_ISteamUser_GetSteamID", GetSteamID, missing);
    ok &= get(m, "SteamAPI_SteamFriends_v017", Friends, missing);
    ok &= get(m, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog", InviteDialog, missing);
    ok &= get(m, "SteamAPI_ISteamFriends_GetPersonaName", PersonaName, missing);
    ok &= get(m, "SteamAPI_ISteamFriends_GetFriendPersonaName", FriendPersonaName, missing);
    FriendPersonaState = reinterpret_cast<decltype(FriendPersonaState)>(
        GetProcAddress(m, "SteamAPI_ISteamFriends_GetFriendPersonaState"));
    PlayerNickname =
        reinterpret_cast<decltype(PlayerNickname)>(GetProcAddress(m, "SteamAPI_ISteamFriends_GetPlayerNickname"));
    ok &= get(m, "SteamAPI_ISteamFriends_GetFriendCount", FriendCount, missing);
    ok &= get(m, "SteamAPI_ISteamFriends_GetFriendByIndex", FriendByIndex, missing);
    ok &= get(m, "SteamAPI_ISteamFriends_GetFriendGamePlayed", FriendGamePlayed, missing);
    ok &= get(m, "SteamAPI_SteamMatchmaking_v009", Matchmaking, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_SetLobbyMemberLimit", SetMemberLimit, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit", GetMemberLimit, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_RequestLobbyList", RequestLobbyList, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter", ListStringFilter, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter", ListDistanceFilter, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_GetLobbyByIndex", LobbyByIndex, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_CreateLobby", CreateLobby, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_JoinLobby", JoinLobby, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_LeaveLobby", LeaveLobby, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", NumMembers, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", MemberByIndex, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_SetLobbyData", SetLobbyData, missing);
    ok &= get(m, "SteamAPI_ISteamMatchmaking_GetLobbyData", GetLobbyData, missing);
    RequestLobbyData =
        reinterpret_cast<decltype(RequestLobbyData)>(GetProcAddress(m, "SteamAPI_ISteamMatchmaking_RequestLobbyData"));
    InviteUserToLobby = reinterpret_cast<decltype(InviteUserToLobby)>(
        GetProcAddress(m, "SteamAPI_ISteamMatchmaking_InviteUserToLobby"));
    ok &= get(m, "SteamAPI_ISteamMatchmaking_GetLobbyOwner", LobbyOwner, missing);
    ok &= get(m, "SteamAPI_SteamUtils_v010", Utils, missing);
    ok &= get(m, "SteamAPI_ISteamUtils_GetAppID", AppID, missing);
    ok &= get(m, "SteamAPI_ISteamUtils_IsOverlayEnabled", OverlayEnabled, missing);
    ok &= get(m, "SteamAPI_SteamNetworkingMessages_SteamAPI_v002", Messages, missing);
    ok &= get(m, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser", SendToUser, missing);
    ok &= get(m, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel", Receive, missing);
    ok &= get(m, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser", Accept, missing);
    ok &= get(m, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser", Close, missing);
    GetSessionConnectionInfo = reinterpret_cast<decltype(GetSessionConnectionInfo)>(
        GetProcAddress(m, "SteamAPI_ISteamNetworkingMessages_GetSessionConnectionInfo"));
    ok &= get(m, "SteamAPI_SteamNetworkingMessage_t_Release", Release, missing);
    ok &= get(m, "SteamAPI_SteamNetworkingIdentity_SetSteamID64", IdSet, missing);
    ok &= get(m, "SteamAPI_SteamNetworkingIdentity_GetSteamID64", IdGet, missing);
    ok &= get(m, "SteamAPI_SteamNetworkingIdentity_Clear", IdClear, missing);
    ok &= get(m, "SteamAPI_SteamNetworkingUtils_SteamAPI_v004", NetUtils, missing);
    ok &= get(m, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess", InitRelay, missing);
    SetConfigValue =
        reinterpret_cast<decltype(SetConfigValue)>(GetProcAddress(m, "SteamAPI_ISteamNetworkingUtils_SetConfigValue"));
    return ok;
}

bool parse_net(std::string_view v, Net &out)
{
    if (v == "auto")
    {
        out = Net::auto_net;
        return true;
    }
    if (v == "steam")
    {
        out = Net::steam;
        return true;
    }
    if (v == "eos")
    {
        out = Net::eos;
        return true;
    }
    if (v == "ip")
    {
        out = Net::ip;
        return true;
    }
    return false;
}

namespace
{
std::mutex g_sdkDetMu;
SdkDetectFn g_sdkDetTest;
} // namespace

void set_sdk_detector_for_test(SdkDetectFn fn)
{
    std::lock_guard<std::mutex> g(g_sdkDetMu);
    g_sdkDetTest = std::move(fn);
}

Sdk detect_sdk(std::string *why)
{
    SdkDetectFn ov;
    {
        std::lock_guard<std::mutex> g(g_sdkDetMu);
        ov = g_sdkDetTest;
    }
    if (ov)
        return ov(why);
    auto set = [&](const char *msg, Sdk r) {
        if (why)
            *why = msg;
        return r;
    };
    auto env_nonempty = [](const wchar_t *name) {
        wchar_t buf[64] = {};
        DWORD n = GetEnvironmentVariableW(name, buf, (DWORD)std::size(buf));
        return n > 0 && n < std::size(buf) && buf[0] != L'\0';
    };

    std::wstring exe_dir = module_dir(nullptr);
    std::wstring game_root = exe_dir.empty() ? std::wstring{} : parent_dir(parent_dir(parent_dir(exe_dir)));

    // Run ALL active Steam checks BEFORE checking EOSSDK-Win64-Shipping.dll;
    // ignore dormant Engine\Binaries\ThirdParty\Steamworks on Epic/GOG installs.
    if (GetModuleHandleW(L"steam_api64.dll"))
        return set("steam_api64.dll loaded", Sdk::steam);
    if (env_nonempty(L"SteamAppId") || env_nonempty(L"SteamGameId"))
        return set("SteamAppId env set", Sdk::steam);
    if (!exe_dir.empty() &&
        (file_exists(exe_dir + L"\\steam_appid.txt") || file_exists(exe_dir + L"\\steam_api64.dll")))
    {
        return set("steam_api64.dll or steam_appid.txt in exe_dir", Sdk::steam);
    }
    if (!exe_dir.empty())
    {
        std::wstring low = exe_dir;
        for (wchar_t &ch : low)
            if (ch >= L'A' && ch <= L'Z')
                ch = static_cast<wchar_t>(ch - L'A' + L'a');
        if (low.find(L"\\steamapps\\common\\") != std::wstring::npos)
            return set("steamapps\\common install path", Sdk::steam);
    }

    if (GetModuleHandleW(L"EOSSDK-Win64-Shipping.dll"))
        return set("EOSSDK-Win64-Shipping.dll loaded", Sdk::eos);

    HMODULE selfMod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&detect_sdk), &selfMod);
    std::wstring dll_dir = selfMod ? module_dir(selfMod) : std::wstring{};
    std::wstring dll_parent = dll_dir.empty() ? std::wstring{} : parent_dir(dll_dir);

    if ((!dll_dir.empty() && file_exists(dll_dir + L"\\EOSSDK-Win64-Shipping.dll")) ||
        (!dll_parent.empty() && file_exists(dll_parent + L"\\EOSSDK-Win64-Shipping.dll")) ||
        (!exe_dir.empty() && file_exists(exe_dir + L"\\EOSSDK-Win64-Shipping.dll")) ||
        (!game_root.empty() &&
         (file_exists(game_root + L"\\Engine\\Binaries\\Win64\\EOSSDK-Win64-Shipping.dll") ||
          find_in_subdirs(game_root + L"\\Engine\\Binaries\\ThirdParty\\EOSSDK",
                          L"\\Win64\\EOSSDK-Win64-Shipping.dll") ||
          find_in_subdirs(game_root + L"\\Engine\\Binaries\\ThirdParty\\EOSSDK", L"\\Bin\\EOSSDK-Win64-Shipping.dll"))))
    {
        return set("EOSSDK-Win64-Shipping.dll present", Sdk::eos);
    }

    return set("no Steam or EOS SDK DLL detected", Sdk::none);
}

Net resolve_net(Net wanted, Sdk detected)
{
    if (wanted != Net::auto_net)
        return wanted;
    if (detected == Sdk::steam)
        return Net::steam;
    if (detected == Sdk::eos)
        return Net::eos;
    return Net::ip;
}

bool parse_connect_lobby(std::wstring_view cmd, uint64_t &lobby)
{
    static const wchar_t *keys[] = {L"+connect_lobby", L"-connect_lobby"};
    for (const wchar_t *k : keys)
    {
        size_t kl = std::wcslen(k);
        size_t pos = 0;
        while ((pos = cmd.find(k, pos)) != std::wstring_view::npos)
        {
            size_t i = pos + kl;
            bool sep = false;
            while (i < cmd.size() && (cmd[i] == L' ' || cmd[i] == L'\t' || cmd[i] == L'=' || cmd[i] == L'"'))
            {
                sep = true;
                ++i;
            }
            uint64_t v = 0;
            size_t digits = 0;
            while (i < cmd.size() && cmd[i] >= L'0' && cmd[i] <= L'9' && digits < 20)
            {
                v = v * 10 + (uint64_t)(cmd[i] - L'0');
                ++i;
                ++digits;
            }
            bool end = i >= cmd.size() || cmd[i] == L' ' || cmd[i] == L'\t' || cmd[i] == L'"';
            if (sep && digits > 0 && end && v != 0)
            {
                lobby = v;
                return true;
            }
            pos += kl;
        }
    }
    return false;
}

void **find_import_slot(void *module, const char *dll, const char *fn)
{
    auto base = static_cast<uint8_t *>(module);
    if (!base)
        return nullptr;
    auto nt = nt_of(base);
    if (!nt)
        return nullptr;
    const auto &dd = nt->OptionalHeader.DataDirectory;
    const auto &dl = dd[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (dl.VirtualAddress && dl.Size)
    {
        auto d = reinterpret_cast<const IMAGE_DELAYLOAD_DESCRIPTOR *>(base + dl.VirtualAddress);
        for (; d->DllNameRVA; ++d)
        {
            if (!d->Attributes.RvaBased)
                continue;
            if (_stricmp(reinterpret_cast<const char *>(base + d->DllNameRVA), dll) != 0)
                continue;
            if (void **s = walk_thunks(base, d->ImportNameTableRVA, d->ImportAddressTableRVA, fn))
                return s;
        }
    }
    const auto &im = dd[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (im.VirtualAddress && im.Size)
    {
        auto d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + im.VirtualAddress);
        for (; d->Name; ++d)
        {
            if (_stricmp(reinterpret_cast<const char *>(base + d->Name), dll) != 0)
                continue;
            if (void **s = walk_thunks(base, d->OriginalFirstThunk, d->FirstThunk, fn))
                return s;
        }
    }
    return nullptr;
}

const char *state_name(State s)
{
    switch (s)
    {
    case State::off:
        return "off";
    case State::waiting:
        return "waiting_for_steam";
    case State::ready:
        return "ready";
    case State::creating:
        return "creating_lobby";
    case State::hosting:
        return "hosting";
    case State::finding:
        return "finding";
    case State::joining:
        return "joining";
    case State::joined:
        return "joined";
    case State::failed:
        return "failed";
    }
    return "?";
}

const char *enter_text(int code)
{
    switch (code)
    {
    case ENTER_SUCCESS:
        return "ok";
    case ENTER_DOESNT_EXIST:
        return "the lobby no longer exists";
    case ENTER_NOT_ALLOWED:
        return "not allowed (friends-only lobby, or Steam privacy settings)";
    case ENTER_FULL:
        return "the lobby is full";
    case ENTER_ERROR:
        return "Steam error";
    case ENTER_BANNED:
        return "banned from the lobby";
    case ENTER_LIMITED:
        return "this Steam account is limited and cannot join lobbies";
    case ENTER_CLAN_DISABLED:
        return "clan disabled";
    case ENTER_COMMUNITY_BAN:
        return "community ban";
    case ENTER_MEMBER_BLOCKED_YOU:
        return "a lobby member blocked you";
    case ENTER_YOU_BLOCKED_MEMBER:
        return "you blocked a lobby member";
    case ENTER_NOT_NOLA:
        return "not a NOLA co-op lobby";
    case ENTER_NO_HOST:
        return "the host is not in the lobby";
    case ENTER_WIRE_MISMATCH:
        return "NOLA version mismatch! Cannot join peer";
    }
    return "unknown Steam response";
}

IcePolicy eval_ice_policy(int wanted)
{
    if (wanted == -2)
        return {false, -2, false, false, "skip_steam_default"};
    if (wanted == 0)
        return {true, 0, false, false, "sdr_only"};
    if (wanted == 2)
        return {true, 2, false, false, "private_lan_sdr"};
    if (wanted == 4 || wanted == 6)
        return {true, wanted, true, false, "public_ip_exposed"};
    return {true, ICE_ENABLE_DEFAULT, false, true, "invalid_or_turn_fallback"};
}

std::string format_sdr_route(int rc, const uint8_t *info, size_t info_len)
{
    if (!info || info_len < SDR_INFO_STATE_OFF + sizeof(int32_t))
        return "unknown";
    int32_t ist = 0;
    std::memcpy(&ist, info + SDR_INFO_STATE_OFF, sizeof ist);
    if (ist != rc)
        return "unknown";
    uint32_t pop = 0;
    std::memcpy(&pop, info + SDR_INFO_POP_RELAY_OFF, sizeof pop);
    if (pop == 0)
        return rc == 3 ? "direct" : "unknown";
    char c[4] = {
        static_cast<char>((pop >> 24) & 0xFFu),
        static_cast<char>((pop >> 16) & 0xFFu),
        static_cast<char>((pop >> 8) & 0xFFu),
        static_cast<char>(pop & 0xFFu),
    };
    auto is_pop_ch = [](char ch) {
        const unsigned char u = static_cast<unsigned char>(ch);
        return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9');
    };
    if (!is_pop_ch(c[0]) || !is_pop_ch(c[1]) || !is_pop_ch(c[2]) || (c[3] != '\0' && !is_pop_ch(c[3])))
        return "sdr:unknown";
    std::string out = "sdr:";
    out.append(c, c[3] == '\0' ? 3u : 4u);
    return out;
}

namespace
{
bool open_loop_sock(SOCKET &out, int &port, std::string &err)
{
    s2r::sock::UdpSock t(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (!t)
    {
        err = fmt("loop_sock_wsa_%d", WSAGetLastError());
        return false;
    }
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = 0;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int al = sizeof(a);
    if (bind(t.get(), reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0 ||
        getsockname(t.get(), reinterpret_cast<sockaddr *>(&a), &al) != 0)
    {
        err = fmt("loop_bind_wsa_%d", WSAGetLastError());
        return false;
    }
    t.configure(true, 1 << 20, 0);
    out = t.release();
    port = ntohs(a.sin_port);
    return true;
}

bool has(const std::vector<uint64_t> &v, uint64_t x)
{
    for (uint64_t y : v)
        if (y == x)
            return true;
    return false;
}
} // namespace

struct Link::Impl
{
    struct Cb final : CbBase
    {
        std::atomic<Impl *> p{nullptr};
        void (*fn)(Impl *, void *, bool, uint64_t) = nullptr;
        int size = 0;
        void Run(void *d) override
        {
            if (Impl *o = p.load())
                fn(o, d, false, 0);
        }
        void Run(void *d, bool io, uint64_t h) override
        {
            if (Impl *o = p.load())
                fn(o, d, io, h);
        }
        int GetCallbackSizeBytes() override
        {
            return size;
        }
    };
    struct Cbs
    {
        Cb join_req, sess_req, created, enter, listed;
    };
    enum Cmd : int
    {
        c_invite = 1,
        c_join,
        c_leave,
        c_host_open,
        c_host_close,
        c_host_limit,
        c_host_ready,
        c_find,
        c_set_wire,
        c_hot_retry,
        c_hot_restore,
        c_refresh_friends,
        c_invite_user
    };
    struct RestoreReq
    {
        bool active = false;
        uint64_t lobby = 0;
        bool hosting = false;
        std::string wire;
        uint32_t epoch = 0;
        int wire_chk = 1;
    };
    struct Q
    {
        int c = 0;
        uint64_t v = 0;
        HostOpts h;
        FindOpts f;
        RestoreReq r;
        bool on = false;
    };

    Config cfg;
    LogFn log;
    LogLvlFn log_lvl;
    FailFn on_fail;
    EventFn on_ev;
    SdrMetricFn sdr_metric_fn;
    Api api;
    std::thread th;
    std::atomic<bool> alive{false};
    std::atomic<bool> looping{false};
    std::atomic<bool> stop_req{false};
    std::atomic<bool> detached{false};
    HANDLE wake = nullptr;
    SOCKET s = INVALID_SOCKET;
    int port = 0;
    s2r::sock::WsaScope wsa;
    double t0 = 0;
    void **slot = nullptr;
    std::atomic<bool> hooked{false};
    bool bind_said = false;
    std::atomic<State> st{State::off};
    std::atomic<uint64_t> self_id{0}, lobby_id{0}, peer_id{0};
    std::atomic<void *> msgs{nullptr};
    std::atomic<bool> ready{false}, unhook_req{false}, unhook_done{false}, failed{false};
    std::atomic<bool> preserve_lobby_on_exit{false};
    std::atomic<bool> hot_restore_queued{false};
    std::atomic<bool> host_on{false}, multi_on{false}, live_peer{false}, peer_host_ready{true};
    mutable std::mutex wmu;
    std::string wire_ver;
    int wire_chk = 1;
    uint32_t hot_epoch = 0;
    std::atomic<bool> hot_retry_on{false};
    uint64_t hot_retry_lobby = 0;
    double hot_retry_deadline = 0;
    double hot_retry_next = 0;
    double next_friend_poll = 0;
    std::map<uint64_t, double> lobby_req_at;
    mutable std::mutex fmu;
    std::vector<FriendSnap> friend_snaps;
    std::atomic<int> relay_port{0}, lmax{0};
    std::atomic<int> ice_eff{ICE_ENABLE_DEFAULT};
    std::atomic<bool> ice_pub_warn{false};
    std::atomic<uint64_t> pumps{0};
    std::atomic<DWORD> pump_tid{0};
    std::unique_ptr<Cbs> cbs;
    void *user = nullptr;
    void *fr = nullptr;
    void *mm = nullptr;
    void *ut = nullptr;
    bool cb_reg = false;
    bool creating = false, joining = false, listing = false;
    uint64_t create_h = 0, join_h = 0, list_h = 0, joining_id = 0;
    std::string joining_via;
    bool want_host = false;
    HostOpts hopt;
    std::vector<uint64_t> cur_mem;
    std::vector<uint64_t> cands;
    size_t cand_i = 0;
    bool find_mode = false;
    int full_seen = 0;
    int last_code = 0;
    std::string last_why;
    double next_poll = 0, retry_at = 0;
    double sdr_poll_at = -1e9, sdr_log_at = -1e9;
    std::mutex qmu;
    std::vector<Q> q;
    std::mutex smu;
    std::vector<uint64_t> sreq;
    mutable std::mutex pmu;
    Stats pub;
    std::string peer_name;
    mutable std::mutex mmu;
    std::vector<uint64_t> mem;
    std::map<uint64_t, int> mports;
    std::atomic<uint64_t> mem_ver{0};
    std::atomic<uint64_t> invites{0}, joins{0};
    s2r::sock::WarnThrottle last_warn{5.0};

    void emit_log(uint8_t lv, const std::string &m)
    {
        if (log_lvl)
            log_lvl(lv, m);
        else if (log)
            log(m);
    }
    void say(const std::string &m)
    {
        emit_log(1, m);
    }
    void warn(const char *key, const std::string &m)
    {
        if (!last_warn.allow(key))
            return;
        emit_log(2, m);
    }
    void emit(Event e)
    {
        if (on_ev)
            on_ev(e);
    }
    std::string name_of(uint64_t id)
    {
        if (!fr || !id)
            return "?";
        const char *n = api.FriendPersonaName(fr, id);
        return n && *n ? n : "?";
    }
    void set_peer(uint64_t id, const std::string &name)
    {
        peer_id.store(id);
        {
            std::lock_guard<std::mutex> g(pmu);
            peer_name = name;
        }
        if (wake)
            SetEvent(wake);
    }
    void publish_mem(const std::vector<uint64_t> &v)
    {
        {
            std::lock_guard<std::mutex> g(mmu);
            mem = v;
        }
        mem_ver.fetch_add(1);
        if (wake)
            SetEvent(wake);
    }
    std::vector<uint64_t> lobby_members(uint64_t lb)
    {
        std::vector<uint64_t> v;
        int n = api.NumMembers(mm, lb);
        for (int i = 0; i < n; ++i)
            if (uint64_t mb = api.MemberByIndex(mm, lb, i))
                v.push_back(mb);
        return v;
    }

    static void pre_thunk(void *self)
    {
        static_cast<Impl *>(self)->pre_pump();
    }
    static void on_join_req_s(Impl *p, void *d, bool, uint64_t)
    {
        p->on_join_req(d);
    }
    static void on_sess_req_s(Impl *p, void *d, bool, uint64_t)
    {
        p->on_sess_req(d);
    }
    static void on_created_s(Impl *p, void *d, bool io, uint64_t h)
    {
        p->on_created(d, io, h);
    }
    static void on_enter_s(Impl *p, void *d, bool io, uint64_t h)
    {
        p->on_enter(d, io, h);
    }
    static void on_listed_s(Impl *p, void *d, bool io, uint64_t h)
    {
        p->on_listed(d, io, h);
    }

    void make_cbs()
    {
        cbs = std::make_unique<Cbs>();
        auto init = [&](Cb &c, void (*fn)(Impl *, void *, bool, uint64_t), int id, int size) {
            c.fn = fn;
            c.id = id;
            c.size = size;
            c.p.store(this);
        };
        init(cbs->join_req, &on_join_req_s, CB_LOBBY_JOIN_REQ, SIZE_LOBBY_JOIN_REQ);
        init(cbs->sess_req, &on_sess_req_s, CB_SESSION_REQ, SIZE_IDENTITY);
        init(cbs->created, &on_created_s, CB_LOBBY_CREATED, SIZE_LOBBY_CREATED);
        init(cbs->enter, &on_enter_s, CB_LOBBY_ENTER, SIZE_LOBBY_ENTER);
        init(cbs->listed, &on_listed_s, CB_LOBBY_MATCH_LIST, SIZE_LOBBY_MATCH_LIST);
    }

    void push(Q x)
    {
        {
            std::lock_guard<std::mutex> g(qmu);
            q.push_back(std::move(x));
        }
    }

    void pre_pump()
    {
        pump_tid.store(GetCurrentThreadId());
        pumps.fetch_add(1);
        try
        {
            if (unhook_req.load())
            {
                if (!unhook_done.load())
                    do_unhook();
                return;
            }
            if (failed.load())
                return;
            double t = now_s();
            if (!ready.load())
            {
                try_ready();
                if (!ready.load())
                    return;
            }
            std::vector<Q> cmds;
            {
                std::lock_guard<std::mutex> g(qmu);
                cmds.swap(q);
            }
            for (auto &c : cmds)
            {
                if (c.c == c_invite)
                    do_invite();
                else if (c.c == c_join)
                {
                    cancel_find();
                    do_join(c.v, 0, "command");
                }
                else if (c.c == c_leave)
                    do_leave("command");
                else if (c.c == c_host_open)
                    do_host_open(c.h);
                else if (c.c == c_host_close)
                    do_host_close("game_close");
                else if (c.c == c_host_limit)
                    do_host_limit(c.h.members, c.h.multi);
                else if (c.c == c_host_ready)
                    do_host_ready(c.h.ready);
                else if (c.c == c_find)
                    do_find(c.f);
                else if (c.c == c_set_wire)
                {
                    std::string wv;
                    int wc = 1;
                    {
                        std::lock_guard<std::mutex> g(wmu);
                        wire_ver = c.r.wire;
                        wire_chk = c.r.wire_chk;
                        wv = wire_ver;
                        wc = wire_chk;
                    }
                    uint64_t lb = lobby_id.load();
                    if (want_host && lb && !wv.empty())
                        api.SetLobbyData(mm, lb, KEY_WIRE, wv.c_str());
                    (void)wc;
                }
                else if (c.c == c_hot_retry)
                {
                    hot_retry_on.store(c.on);
                    if (!c.on)
                    {
                        hot_retry_lobby = 0;
                        hot_retry_deadline = 0;
                        hot_retry_next = 0;
                    }
                }
                else if (c.c == c_hot_restore)
                    do_hot_restore(c.r);
                else if (c.c == c_refresh_friends)
                    refresh_friends_locked(t);
                else if (c.c == c_invite_user)
                    do_invite_user(c.v);
            }
            if (t >= next_poll)
            {
                next_poll = t + cfg.poll_s;
                poll(t);
            }
        }
        catch (...)
        {
            static std::atomic<int> s_loopErrs{0};
            int n = ++s_loopErrs;
            warn("steam_loop", fmt("steam.err act=pump_exc n=%d", n));
        }
    }

    void try_ready()
    {
        if (api.GetHSteamUser() == 0)
            return;
        void *u = api.User();
        void *f = api.Friends();
        void *m = api.Matchmaking();
        void *tl = api.Utils();
        void *ms = api.Messages();
        if (!u || !f || !m || !tl || !ms)
            return;
        if (!api.BLoggedOn(u))
            return;
        user = u;
        fr = f;
        mm = m;
        ut = tl;
        uint64_t me = api.GetSteamID(u);
        if (!me)
            return;
        self_id.store(me);
        api.RegisterCallback(&cbs->join_req, CB_LOBBY_JOIN_REQ);
        api.RegisterCallback(&cbs->sess_req, CB_SESSION_REQ);
        cb_reg = true;
        if (void *nu = api.NetUtils())
        {
            const IcePolicy ip = eval_ice_policy(cfg.ice_enable);
            ice_eff.store(ip.value);
            ice_pub_warn.store(ip.public_ip);
            if (ip.rejected)
                emit_log(2, fmt("steam.ice_warn wanted=%d fallback=%d why=%s", cfg.ice_enable, ip.value, ip.why));
            else if (ip.public_ip)
                emit_log(2, fmt("steam.ice_warn ice=%d public_ip_exposed=1 why=%s", ip.value, ip.why));
            if (api.SetConfigValue)
            {
                int32_t rate_min = SDR_SEND_RATE_MIN_BPS;
                int32_t rate_max = SDR_SEND_RATE_MAX_BPS;
                int32_t buf_sz = SDR_SEND_BUFFER_SIZE_B;
                bool ok_min = api.SetConfigValue(nu, NET_CFG_SEND_RATE_MIN, NET_CFG_SCOPE_GLOBAL, 0, NET_CFG_TYPE_INT32,
                                                 &rate_min);
                bool ok_rate = api.SetConfigValue(nu, NET_CFG_SEND_RATE_MAX, NET_CFG_SCOPE_GLOBAL, 0,
                                                  NET_CFG_TYPE_INT32, &rate_max);
                bool ok_buf = api.SetConfigValue(nu, NET_CFG_SEND_BUFFER_SIZE, NET_CFG_SCOPE_GLOBAL, 0,
                                                 NET_CFG_TYPE_INT32, &buf_sz);
                bool ok_ice = true;
                if (ip.apply)
                {
                    int32_t ice_v = ip.value;
                    ok_ice = api.SetConfigValue(nu, NET_CFG_P2P_ICE_ENABLE, NET_CFG_SCOPE_GLOBAL, 0, NET_CFG_TYPE_INT32,
                                                &ice_v);
                }
                say(fmt("steam.net_cfg send_rate_min=%d send_rate_max=%d send_buf=%d ok=%d ice=%d ice_apply=%d",
                        rate_min, rate_max, buf_sz, (ok_min && ok_rate && ok_buf && ok_ice) ? 1 : 0, ip.value,
                        ip.apply ? 1 : 0));
            }
            api.InitRelay(nu);
        }
        msgs.store(ms);
        const char *pn = api.PersonaName(f);
        say(fmt("steam.ready user=%s id=%llu app=%u role=%s overlay=%d", lf_quote(pn && *pn ? pn : "?").c_str(),
                (unsigned long long)me, api.AppID(tl), cfg.role.c_str(), api.OverlayEnabled(tl) ? 1 : 0));
        ready.store(true);
        st.store(State::ready);
        Event e;
        e.kind = Event::Kind::ready;
        e.id = me;
        e.name = pn ? pn : "";
        emit(e);
        if (hot_restore_queued.load())
            return;
        uint64_t l = 0;
        if (parse_connect_lobby(cfg.cmdline, l))
        {
            say(fmt("steam.join_cmd lobby=%llu via=connect_lobby", (unsigned long long)l));
            do_join(l, 0, "+connect_lobby");
        }
    }

    void refresh_friends_locked(double t)
    {
        if (!fr || !mm || !ut)
            return;
        next_friend_poll = t + 2.0;
        uint32_t app = api.AppID(ut);
        int n = api.FriendCount(fr, FRIEND_FLAG_IMMEDIATE);
        std::vector<FriendSnap> out;
        out.reserve((size_t)(n > 0 ? std::min(n, 2000) : 0));
        for (int i = 0; i < n && i < 2000; ++i)
        {
            uint64_t id = api.FriendByIndex(fr, i, FRIEND_FLAG_IMMEDIATE);
            if (!id)
                continue;
            FriendSnap fs;
            fs.id = id;
            const char *pn = api.FriendPersonaName(fr, id);
            fs.name = (pn && *pn) ? pn : "?";
            if (api.PlayerNickname)
            {
                const char *nk = api.PlayerNickname(fr, id);
                if (nk && *nk)
                    fs.nick = nk;
            }
            if (api.FriendPersonaState)
                fs.persona_state = api.FriendPersonaState(fr, id);
            FriendGame g{};
            if (api.FriendGamePlayed(fr, id, &g))
            {
                fs.in_this_game = ((uint32_t)(g.game & 0xffffff) == app);
                if (fs.in_this_game && g.lobby)
                {
                    fs.lobby = g.lobby;
                    if (api.RequestLobbyData)
                    {
                        double lastReq = lobby_req_at[g.lobby];
                        if (lastReq <= 0 || t - lastReq >= 10.0)
                        {
                            lobby_req_at[g.lobby] = t;
                            api.RequestLobbyData(mm, g.lobby);
                        }
                    }
                    const char *v = api.GetLobbyData(mm, g.lobby, LOBBY_KEY);
                    fs.is_nola = (v && std::strcmp(v, LOBBY_VAL) == 0);
                    if (fs.is_nola)
                    {
                        fs.members = api.NumMembers(mm, g.lobby);
                        fs.max_members = api.GetMemberLimit(mm, g.lobby);
                    }
                }
            }
            fs.updated_s = t;
            out.push_back(std::move(fs));
        }
        std::lock_guard<std::mutex> g(fmu);
        friend_snaps = std::move(out);
    }

    void poll(double t)
    {
        if (t >= next_friend_poll)
            refresh_friends_locked(t);
        if (hot_retry_on.load() && hot_retry_lobby && !joining && st.load() != State::joined)
        {
            if (t <= hot_retry_deadline)
            {
                if (t >= hot_retry_next)
                {
                    hot_retry_next = t + 2.0;
                    do_join(hot_retry_lobby, 0, "hot_retry");
                }
            }
            else
            {
                uint64_t rlb = hot_retry_lobby;
                hot_retry_on.store(false);
                hot_retry_lobby = 0;
                hot_retry_deadline = 0;
                hot_retry_next = 0;
                emit_log(2, fmt("steam.join_fail ok=0 why=hot_retry_timeout lobby=%llu", (unsigned long long)rlb));
                Event e;
                e.kind = Event::Kind::wire_mismatch;
                e.lobby = rlb;
                e.code = ENTER_WIRE_MISMATCH;
                e.why = enter_text(ENTER_WIRE_MISMATCH);
                emit(e);
            }
        }
        if (want_host)
        {
            host_poll(t);
            return;
        }
        if (st.load() == State::joined)
            client_poll();
    }

    void create_lobby(double t)
    {
        int type = hopt.open ? LOBBY_PUBLIC : LOBBY_FRIENDS_ONLY;
        uint64_t h = api.CreateLobby(mm, type, hopt.members);
        if (!h)
        {
            retry_at = t + cfg.retry_s;
            emit_log(2, fmt("steam.host_open ok=0 why=no_call_handle retry_s=%.0f", cfg.retry_s));
            return;
        }
        create_h = h;
        creating = true;
        st.store(State::creating);
        api.RegisterCallResult(&cbs->created, h);
    }

    void host_poll(double t)
    {
        uint64_t lb = lobby_id.load();
        if (!lb)
        {
            if (!creating && t >= retry_at)
                create_lobby(t);
            return;
        }
        uint64_t me = self_id.load();
        std::vector<uint64_t> now;
        for (uint64_t mb : lobby_members(lb))
            if (mb != me && !has(now, mb))
                now.push_back(mb);
        if (now == cur_mem)
            return;
        std::vector<uint64_t> gone, came;
        for (uint64_t x : cur_mem)
            if (!has(now, x))
                gone.push_back(x);
        for (uint64_t x : now)
            if (!has(cur_mem, x))
                came.push_back(x);
        cur_mem = now;
        publish_mem(cur_mem);
        uint64_t first = cur_mem.empty() ? 0 : cur_mem.front();
        if (!multi_on.load())
            set_peer(first, first ? name_of(first) : std::string());
        else
            set_peer(0, std::string());
        int n = (int)cur_mem.size() + 1 + (int)gone.size() - (int)came.size();
        for (uint64_t x : gone)
        {
            --n;
            std::string nm = name_of(x);
            say(fmt("steam.member_out peer=%llu name=%s n=%d max=%d", (unsigned long long)x, lf_quote(nm).c_str(), n,
                    hopt.members));
            Event e;
            e.kind = Event::Kind::member_out;
            e.lobby = lb;
            e.id = x;
            e.name = nm;
            e.n = n;
            e.max = hopt.members;
            emit(e);
        }
        for (uint64_t x : came)
        {
            ++n;
            std::string nm = name_of(x);
            say(fmt("steam.member_in peer=%llu name=%s n=%d max=%d", (unsigned long long)x, lf_quote(nm).c_str(), n,
                    hopt.members));
            Event e;
            e.kind = Event::Kind::member_in;
            e.lobby = lb;
            e.id = x;
            e.name = nm;
            e.n = n;
            e.max = hopt.members;
            emit(e);
        }
    }

    bool host_present(uint64_t lb, uint64_t host)
    {
        for (uint64_t mb : lobby_members(lb))
            if (mb == host)
                return true;
        return false;
    }

    void client_poll()
    {
        uint64_t lb = lobby_id.load(), host = peer_id.load();
        if (!lb)
            return;
        if (host && host_present(lb, host))
        {
            const char *rd = api.GetLobbyData(mm, lb, KEY_READY);
            peer_host_ready.store(!(rd && std::strcmp(rd, "0") == 0));
            return;
        }
        std::string nm;
        {
            std::lock_guard<std::mutex> g(pmu);
            nm = peer_name;
        }
        do_leave("host_left");
        Event e;
        e.kind = Event::Kind::host_left;
        e.lobby = lb;
        e.id = host;
        e.name = nm;
        emit(e);
    }

    void do_invite()
    {
        invites.fetch_add(1);
        uint64_t lb = lobby_id.load();
        if (!want_host)
        {
            say("steam.invite ok=0 why=not_hosting");
            return;
        }
        if (!lb)
        {
            say("steam.invite ok=0 why=lobby_not_ready");
            return;
        }
        if (!api.OverlayEnabled(ut))
            say("steam.invite act=overlay_off");
        api.InviteDialog(fr, lb);
        say(fmt("steam.invite ok=1 lobby=%llu", (unsigned long long)lb));
    }

    void do_invite_user(uint64_t steam_id)
    {
        if (!steam_id)
            return;
        invites.fetch_add(1);
        uint64_t lb = lobby_id.load();
        if (!want_host || !lb)
        {
            say(fmt("steam.invite ok=0 why=%s target=%llu", !want_host ? "not_hosting" : "lobby_not_ready",
                    (unsigned long long)steam_id));
            return;
        }
        if (api.InviteUserToLobby)
        {
            bool ok = api.InviteUserToLobby(mm, lb, steam_id);
            say(fmt("steam.invite ok=%d direct=1 lobby=%llu target=%llu", ok ? 1 : 0, (unsigned long long)lb,
                    (unsigned long long)steam_id));
            if (ok)
                return;
        }
        do_invite();
    }

    void do_hot_restore(const RestoreReq &r)
    {
        std::string wv;
        int wc = 1;
        {
            std::lock_guard<std::mutex> g(wmu);
            wire_ver = r.wire;
            wire_chk = r.wire_chk;
            wv = wire_ver;
            wc = wire_chk;
        }
        hot_epoch = r.epoch;
        if (!r.lobby)
            return;
        int memCnt = api.NumMembers(mm, r.lobby);
        if (memCnt <= 0)
        {
            say(fmt("steam.hot_attach ok=0 why=lobby_gone fallback=%s lobby=%llu hosting=%d",
                    r.hosting ? "reopen" : "rejoin", (unsigned long long)r.lobby, r.hosting ? 1 : 0));
            if (r.hosting)
            {
                want_host = true;
                host_on.store(true);
                multi_on.store(hopt.multi);
                create_lobby(now_s());
            }
            else
            {
                do_join(r.lobby, 0, "hot_restore_rejoin");
            }
            return;
        }
        lobby_id.store(r.lobby);
        want_host = r.hosting;
        host_on.store(r.hosting);
        st.store(r.hosting ? State::hosting : State::joined);
        uint64_t me = self_id.load();
        cur_mem.clear();
        for (uint64_t mb : lobby_members(r.lobby))
            if (mb != me && !has(cur_mem, mb))
                cur_mem.push_back(mb);
        publish_mem(cur_mem);
        void *ms = msgs.load();
        if (ms)
        {
            for (uint64_t mb : cur_mem)
            {
                Identity o{};
                api.IdClear(&o);
                api.IdSet(&o, mb);
                api.Accept(ms, &o);
            }
        }
        int mx = api.GetMemberLimit(mm, r.lobby);
        if (mx > 0)
            lmax.store(mx);
        if (r.hosting)
        {
            multi_on.store(hopt.multi || mx > 2);
            if (!wv.empty())
                api.SetLobbyData(mm, r.lobby, KEY_WIRE, wv.c_str());
            if (hot_epoch > 0)
                api.SetLobbyData(mm, r.lobby, KEY_EPOCH, std::to_string(hot_epoch).c_str());
            uint64_t first = cur_mem.empty() ? 0 : cur_mem.front();
            if (!multi_on.load())
                set_peer(first, first ? name_of(first) : std::string());
            else
                set_peer(0, std::string());
            say(fmt("steam.hot_attach ok=1 lobby=%llu hosting=1 epoch=%u members=%d", (unsigned long long)r.lobby,
                    hot_epoch, memCnt));
            const char *pn = api.PersonaName(fr);
            Event e;
            e.kind = Event::Kind::hosting;
            e.lobby = r.lobby;
            e.id = me;
            e.name = pn ? pn : "";
            e.n = memCnt;
            e.max = mx > 0 ? mx : hopt.members;
            emit(e);
            return;
        }
        if (wc == 1 && !wv.empty())
        {
            const char *pw = api.GetLobbyData(mm, r.lobby, KEY_WIRE);
            if (!pw || wv != pw)
            {
                api.LeaveLobby(mm, r.lobby);
                lobby_id.store(0);
                say(fmt("steam.hot_attach ok=0 why=wire_mismatch lobby=%llu local_wire=%s peer_wire=%s",
                        (unsigned long long)r.lobby, lf_quote(wv).c_str(), lf_quote(pw ? pw : "").c_str()));
                if (hot_retry_on.load())
                {
                    double now = now_s();
                    if (hot_retry_deadline == 0 || hot_retry_lobby != r.lobby)
                    {
                        hot_retry_lobby = r.lobby;
                        hot_retry_deadline = now + 120.0;
                    }
                    if (now <= hot_retry_deadline)
                    {
                        hot_retry_next = now + 2.0;
                        st.store(State::ready);
                        return;
                    }
                    hot_retry_on.store(false);
                    hot_retry_lobby = 0;
                    hot_retry_deadline = 0;
                    hot_retry_next = 0;
                }
                st.store(State::ready);
                Event e;
                e.kind = Event::Kind::wire_mismatch;
                e.lobby = r.lobby;
                e.code = ENTER_WIRE_MISMATCH;
                e.why = enter_text(ENTER_WIRE_MISMATCH);
                emit(e);
                return;
            }
        }
        const char *hs = api.GetLobbyData(mm, r.lobby, KEY_HOST);
        uint64_t host = hs && *hs ? std::strtoull(hs, nullptr, 10) : 0;
        if (!host)
            host = api.LobbyOwner(mm, r.lobby);
        std::string nm = host ? name_of(host) : "?";
        if (nm == "?")
        {
            const char *ln = api.GetLobbyData(mm, r.lobby, KEY_NAME);
            if (ln && *ln)
                nm = ln;
        }
        set_peer(host, nm);
        const char *rd = api.GetLobbyData(mm, r.lobby, KEY_READY);
        const bool hr = !(rd && std::strcmp(rd, "0") == 0);
        peer_host_ready.store(hr);
        say(fmt("steam.hot_attach ok=1 lobby=%llu hosting=0 epoch=%u peer=%llu", (unsigned long long)r.lobby, hot_epoch,
                (unsigned long long)host));
        Event e;
        e.kind = Event::Kind::joined;
        e.lobby = r.lobby;
        e.id = host;
        e.name = nm;
        e.n = memCnt;
        e.max = mx > 0 ? mx : 2;
        e.host_ready = hr;
        e.why = "hot_attach";
        emit(e);
    }

    void cancel_find()
    {
        if (listing)
        {
            api.UnregisterCallResult(&cbs->listed, list_h);
            listing = false;
            list_h = 0;
        }
        cands.clear();
        cand_i = 0;
        find_mode = false;
    }

    void do_host_open(const HostOpts &o)
    {
        cancel_find();
        if (lobby_id.load() && !want_host)
            do_leave("hosting_instead");
        if (joining)
        {
            api.UnregisterCallResult(&cbs->enter, join_h);
            joining = false;
        }
        bool had = want_host && lobby_id.load();
        HostOpts old = hopt;
        hopt = o;
        if (hopt.members < 2)
            hopt.members = 2;
        want_host = true;
        host_on.store(true);
        multi_on.store(hopt.multi);
        if (hopt.relay_port > 0)
            relay_port.store(hopt.relay_port);
        if (had && old.open == hopt.open && old.tag == hopt.tag)
        {
            do_host_limit(hopt.members, hopt.multi);
            if (old.ready != hopt.ready)
            {
                hopt.ready = old.ready;
                do_host_ready(o.ready);
            }
            return;
        }
        if (had || creating)
            do_host_close("lobby_type_changed", true);
        retry_at = 0;
        next_poll = 0;
        st.store(State::creating);
        say(fmt("steam.host_open state=creating type=%s max=%d multi=%d", hopt.open ? "public" : "friends_only",
                hopt.members, hopt.multi ? 1 : 0));
    }

    void do_host_close(const char *why, bool reopen = false, bool silent = false)
    {
        if (!want_host)
            return;
        if (creating)
        {
            api.UnregisterCallResult(&cbs->created, create_h);
            creating = false;
        }
        uint64_t lb = lobby_id.exchange(0);
        if (lb)
            api.LeaveLobby(mm, lb);
        cur_mem.clear();
        publish_mem(cur_mem);
        set_peer(0, std::string());
        lmax.store(0);
        if (reopen)
            return;
        want_host = false;
        host_on.store(false);
        multi_on.store(false);
        st.store(State::ready);
        say(fmt("steam.host_close why=%s lobby=%llu", why, (unsigned long long)lb));
        if (silent)
            return;
        Event e;
        e.kind = Event::Kind::closed;
        e.lobby = lb;
        emit(e);
    }

    void do_host_limit(int members, bool multi)
    {
        if (!want_host)
            return;
        if (members < 2)
            members = 2;
        hopt.members = members;
        hopt.multi = multi;
        multi_on.store(multi);
        uint64_t lb = lobby_id.load();
        if (lb)
        {
            bool ok = api.SetMemberLimit(mm, lb, members);
            api.SetLobbyData(mm, lb, KEY_MAX, std::to_string(members).c_str());
            lmax.store(members);
            emit_log(ok ? 1 : 2, fmt("steam.limit ok=%d lobby=%llu max=%d multi=%d", ok ? 1 : 0, (unsigned long long)lb,
                                     members, multi ? 1 : 0));
        }
        uint64_t first = cur_mem.empty() ? 0 : cur_mem.front();
        if (!multi)
            set_peer(first, first ? name_of(first) : std::string());
        else
            set_peer(0, std::string());
        publish_mem(cur_mem);
    }

    void do_host_ready(bool v)
    {
        hopt.ready = v;
        if (!want_host)
            return;
        uint64_t lb = lobby_id.load();
        if (lb)
            api.SetLobbyData(mm, lb, KEY_READY, v ? "1" : "0");
    }

    void join_failed(uint64_t lb, int code, const std::string &why)
    {
        last_code = code;
        last_why = why;
        st.store(State::ready);
        if (cand_i < cands.size())
        {
            try_next();
            return;
        }
        cands.clear();
        cand_i = 0;
        Event e;
        e.kind = Event::Kind::join_fail;
        e.lobby = lb;
        e.code = code;
        e.why = why;
        e.n = find_mode ? 1 : 0;
        find_mode = false;
        emit(e);
    }

    void do_join(uint64_t lb, uint64_t from, const char *via)
    {
        if (!lb)
            return;
        if (want_host)
        {
            if (lb == lobby_id.load())
            {
                say(fmt("steam.join_ignore why=hosting_active lobby=%llu", (unsigned long long)lb));
                return;
            }
            if (!cur_mem.empty() || live_peer.load())
            {
                say(fmt("steam.join_ignore why=hosting_active act=defer lobby=%llu", (unsigned long long)lb));
                Event e;
                e.kind = Event::Kind::join_deferred;
                e.lobby = lb;
                e.id = from;
                e.name = from ? name_of(from) : std::string();
                e.why = via ? via : "";
                emit(e);
                return;
            }
            do_host_close("joining_other", false, true);
        }
        if (lb == lobby_id.load() && st.load() == State::joined)
        {
            say(fmt("steam.join_ok state=already_in lobby=%llu", (unsigned long long)lb));
            Event e;
            e.kind = Event::Kind::joined;
            e.lobby = lb;
            e.id = peer_id.load();
            {
                std::lock_guard<std::mutex> g(pmu);
                e.name = peer_name;
            }
            e.n = api.NumMembers(mm, lb);
            e.max = api.GetMemberLimit(mm, lb);
            const char *rd = api.GetLobbyData(mm, lb, KEY_READY);
            e.host_ready = !(rd && std::strcmp(rd, "0") == 0);
            peer_host_ready.store(e.host_ready);
            emit(e);
            return;
        }
        if (joining)
        {
            api.UnregisterCallResult(&cbs->enter, join_h);
            joining = false;
        }
        if (lobby_id.load())
            do_leave("switching_lobby");
        uint64_t h = api.JoinLobby(mm, lb);
        if (!h)
        {
            emit_log(2, fmt("steam.join_fail ok=0 why=no_call_handle lobby=%llu", (unsigned long long)lb));
            join_failed(lb, ENTER_ERROR, "JoinLobby returned no call handle");
            return;
        }
        joins.fetch_add(1);
        join_h = h;
        joining = true;
        joining_id = lb;
        joining_via = via ? via : "";
        st.store(State::joining);
        api.RegisterCallResult(&cbs->enter, h);
        if (from)
            say(fmt("steam.join_start lobby=%llu peer=%llu name=%s via=%s", (unsigned long long)lb,
                    (unsigned long long)from, lf_quote(name_of(from)).c_str(), lf_quote(joining_via).c_str()));
        else
            say(fmt("steam.join_start lobby=%llu via=%s", (unsigned long long)lb, lf_quote(joining_via).c_str()));
    }

    void do_leave(const char *why)
    {
        cancel_find();
        if (joining)
        {
            api.UnregisterCallResult(&cbs->enter, join_h);
            joining = false;
        }
        uint64_t lb = want_host ? 0 : lobby_id.exchange(0);
        if (lb)
            api.LeaveLobby(mm, lb);
        if (!want_host)
        {
            set_peer(0, std::string());
            peer_host_ready.store(true);
            st.store(State::ready);
        }
        if (lb)
        {
            say(fmt("steam.leave why=%s lobby=%llu", why, (unsigned long long)lb));
            Event e;
            e.kind = Event::Kind::closed;
            e.lobby = lb;
            e.why = why;
            emit(e);
        }
    }

    void do_find(const FindOpts &o)
    {
        uint64_t self_lb = want_host ? lobby_id.load() : 0;
        if (want_host)
            do_host_close("find_hosts", false, true);
        if (st.load() == State::joined && lobby_id.load())
        {
            do_join(lobby_id.load(), 0, "find");
            return;
        }
        if (listing)
        {
            api.UnregisterCallResult(&cbs->listed, list_h);
            listing = false;
        }
        cands.clear();
        cand_i = 0;
        full_seen = 0;
        last_code = 0;
        last_why.clear();
        find_mode = true;
        if (o.friends)
        {
            uint32_t app = api.AppID(ut);
            int n = api.FriendCount(fr, FRIEND_FLAG_IMMEDIATE);
            int playing = 0;
            for (int i = 0; i < n && i < 2000; ++i)
            {
                uint64_t id = api.FriendByIndex(fr, i, FRIEND_FLAG_IMMEDIATE);
                FriendGame g{};
                if (!id || !api.FriendGamePlayed(fr, id, &g))
                    continue;
                if ((uint32_t)(g.game & 0xffffff) != app)
                    continue;
                ++playing;
                if (!g.lobby || g.lobby == self_lb || g.lobby == lobby_id.load() || has(cands, g.lobby))
                    continue;
                cands.push_back(g.lobby);
                say(fmt("steam.find_friend peer=%llu name=%s lobby=%llu", (unsigned long long)id,
                        lf_quote(name_of(id)).c_str(), (unsigned long long)g.lobby));
            }
            say(fmt("steam.find_friends friends=%d playing=%d lobbies=%d", n, playing, (int)cands.size()));
        }
        if (o.search)
        {
            api.ListStringFilter(mm, LOBBY_KEY, LOBBY_VAL, LOBBY_CMP_EQUAL);
            if (!o.tag.empty())
                api.ListStringFilter(mm, KEY_DEV, o.tag.c_str(), LOBBY_CMP_EQUAL);
            api.ListDistanceFilter(mm, LOBBY_DIST_WORLDWIDE);
            uint64_t h = api.RequestLobbyList(mm);
            if (h)
            {
                list_h = h;
                listing = true;
                st.store(State::finding);
                api.RegisterCallResult(&cbs->listed, h);
                say(fmt("steam.find_search key=%s val=%s tag=%s", LOBBY_KEY, LOBBY_VAL,
                        o.tag.empty() ? "-" : lf_quote(o.tag).c_str()));
                return;
            }
            emit_log(2, "steam.find_search ok=0 why=no_call_handle");
        }
        finish_find();
    }

    void on_listed(void *d, bool io, uint64_t h)
    {
        if (!listing || h != list_h)
            return;
        listing = false;
        uint32_t n = 0;
        if (!io && d)
            std::memcpy(&n, d, 4);
        uint64_t me = self_id.load();
        for (uint32_t i = 0; i < n && i < 200; ++i)
        {
            uint64_t lb = api.LobbyByIndex(mm, (int)i);
            if (!lb || has(cands, lb))
                continue;
            const char *v = api.GetLobbyData(mm, lb, LOBBY_KEY);
            if (!v || std::strcmp(v, LOBBY_VAL) != 0)
                continue;
            const char *hs = api.GetLobbyData(mm, lb, KEY_HOST);
            uint64_t host = hs ? std::strtoull(hs, nullptr, 10) : 0;
            if (host && host == me)
                continue;
            const char *nm = api.GetLobbyData(mm, lb, KEY_NAME);
            int nmem = api.NumMembers(mm, lb), lim = api.GetMemberLimit(mm, lb);
            if (lim > 0 && nmem >= lim)
            {
                ++full_seen;
                say(fmt("steam.find_skip why=full lobby=%llu name=%s n=%d max=%d", (unsigned long long)lb,
                        lf_quote(nm && *nm ? nm : "?").c_str(), nmem, lim));
                continue;
            }
            cands.push_back(lb);
            say(fmt("steam.find_hit lobby=%llu name=%s n=%d max=%d", (unsigned long long)lb,
                    lf_quote(nm && *nm ? nm : "?").c_str(), nmem, lim));
        }
        say(fmt("steam.find_done ok=%d count=%u", io ? 0 : 1, n));
        finish_find();
    }

    void finish_find()
    {
        st.store(State::ready);
        Event e;
        e.kind = Event::Kind::found;
        e.n = (int)cands.size();
        e.code = full_seen;
        emit(e);
        if (!cands.empty())
        {
            try_next();
            return;
        }
        if (full_seen > 0)
            join_failed(0, ENTER_FULL, "every Steam co-op host found is full");
        else
            find_mode = false;
    }

    void try_next()
    {
        if (cand_i >= cands.size())
            return;
        uint64_t lb = cands[cand_i++];
        do_join(lb, 0, "find");
    }

    void on_join_req(void *d)
    {
        uint64_t lb = 0, from = 0;
        std::memcpy(&lb, d, 8);
        std::memcpy(&from, static_cast<uint8_t *>(d) + 8, 8);
        cancel_find();
        do_join(lb, from, "Steam invite or Join Game");
    }

    void on_sess_req(void *d)
    {
        uint64_t id = api.IdGet(static_cast<const Identity *>(d));
        {
            std::lock_guard<std::mutex> g(smu);
            sreq.push_back(id);
        }
        if (wake)
            SetEvent(wake);
    }

    void on_created(void *d, bool io, uint64_t h)
    {
        if (!creating || h != create_h)
            return;
        creating = false;
        int32_t res = 0;
        uint64_t lb = 0;
        if (!io && d)
        {
            std::memcpy(&res, d, 4);
            std::memcpy(&lb, static_cast<uint8_t *>(d) + 8, 8);
        }
        if (io || res != RESULT_OK || !lb)
        {
            retry_at = now_s() + cfg.retry_s;
            emit_log(
                2, fmt("steam.host_open ok=0 why=create_failed io=%d res=%d retry_s=%.0f", (int)io, res, cfg.retry_s));
            return;
        }
        if (!want_host)
        {
            api.LeaveLobby(mm, lb);
            return;
        }
        uint64_t me = self_id.load();
        const char *pn = api.PersonaName(fr);
        api.SetLobbyData(mm, lb, LOBBY_KEY, LOBBY_VAL);
        api.SetLobbyData(mm, lb, KEY_HOST, std::to_string(me).c_str());
        api.SetLobbyData(mm, lb, KEY_MAX, std::to_string(hopt.members).c_str());
        api.SetLobbyData(mm, lb, KEY_NAME, pn && *pn ? pn : "host");
        api.SetLobbyData(mm, lb, KEY_READY, hopt.ready ? "1" : "0");
        {
            std::lock_guard<std::mutex> g(wmu);
            if (!wire_ver.empty())
                api.SetLobbyData(mm, lb, KEY_WIRE, wire_ver.c_str());
        }
        if (hot_epoch > 0)
            api.SetLobbyData(mm, lb, KEY_EPOCH, std::to_string(hot_epoch).c_str());
        if (hopt.open)
            api.SetLobbyData(mm, lb, KEY_DEV, hopt.tag.c_str());
        lobby_id.store(lb);
        lmax.store(hopt.members);
        cur_mem.clear();
        st.store(State::hosting);
        say(fmt("steam.host_open ok=1 lobby=%llu type=%s max=%d tag=%s", (unsigned long long)lb,
                hopt.open ? "public" : "friends_only", hopt.members, hopt.open ? lf_quote(hopt.tag).c_str() : "-"));
        Event e;
        e.kind = Event::Kind::hosting;
        e.lobby = lb;
        e.id = me;
        e.name = pn ? pn : "";
        e.n = 1;
        e.max = hopt.members;
        emit(e);
    }

    void on_enter(void *d, bool io, uint64_t h)
    {
        if (!joining || h != join_h)
            return;
        joining = false;
        uint64_t lb = 0;
        uint32_t resp = 0;
        if (!io && d)
        {
            std::memcpy(&lb, d, 8);
            std::memcpy(&resp, static_cast<uint8_t *>(d) + 16, 4);
        }
        if (io || resp != ENTER_SUCCESS || !lb)
        {
            int code = io ? ENTER_ERROR : (int)resp;
            std::string why = io ? std::string("Steam io failure") : enter_text(code);
            if (hot_retry_on.load() && joining_id != 0 && (code == ENTER_DOESNT_EXIST || code == ENTER_ERROR))
            {
                double now = now_s();
                if (hot_retry_deadline == 0 || hot_retry_lobby != joining_id)
                {
                    hot_retry_lobby = joining_id;
                    hot_retry_deadline = now + 120.0;
                }
                if (now <= hot_retry_deadline)
                {
                    hot_retry_next = now + 2.0;
                    st.store(State::ready);
                    say(fmt("steam.join_retry lobby=%llu code=%d rem_s=%.0f", (unsigned long long)joining_id, code,
                            hot_retry_deadline - now));
                    return;
                }
                hot_retry_on.store(false);
                hot_retry_lobby = 0;
                hot_retry_deadline = 0;
                hot_retry_next = 0;
            }
            emit_log(2, fmt("steam.join_fail ok=0 lobby=%llu code=%d io=%d why=%s", (unsigned long long)joining_id,
                            code, (int)io, lf_quote(why).c_str()));
            join_failed(joining_id, code, why);
            return;
        }
        const char *v = api.GetLobbyData(mm, lb, LOBBY_KEY);
        uint64_t me = self_id.load();
        if (!v || std::strcmp(v, LOBBY_VAL) != 0)
        {
            api.LeaveLobby(mm, lb);
            say(fmt("steam.join_fail ok=0 why=not_nola lobby=%llu val=%s", (unsigned long long)lb,
                    lf_quote(v ? v : "").c_str()));
            join_failed(lb, ENTER_NOT_NOLA, "not a NOLA co-op lobby");
            return;
        }
        std::string wv;
        int wc = 1;
        {
            std::lock_guard<std::mutex> g(wmu);
            wv = wire_ver;
            wc = wire_chk;
        }
        if (wc == 1 && !wv.empty())
        {
            const char *pw = api.GetLobbyData(mm, lb, KEY_WIRE);
            if (!pw || wv != pw)
            {
                api.LeaveLobby(mm, lb);
                emit_log(2, fmt("steam.join_fail ok=0 why=wire_mismatch lobby=%llu local_wire=%s peer_wire=%s",
                                (unsigned long long)lb, lf_quote(wv).c_str(), lf_quote(pw ? pw : "").c_str()));
                if (hot_retry_on.load())
                {
                    double now = now_s();
                    if (hot_retry_deadline == 0 || hot_retry_lobby != lb)
                    {
                        hot_retry_lobby = lb;
                        hot_retry_deadline = now + 120.0;
                    }
                    if (now <= hot_retry_deadline)
                    {
                        hot_retry_next = now + 2.0;
                        st.store(State::ready);
                        return;
                    }
                    hot_retry_on.store(false);
                    hot_retry_lobby = 0;
                    hot_retry_deadline = 0;
                    hot_retry_next = 0;
                }
                st.store(State::ready);
                cands.clear();
                cand_i = 0;
                find_mode = false;
                Event e;
                e.kind = Event::Kind::wire_mismatch;
                e.lobby = lb;
                e.code = ENTER_WIRE_MISMATCH;
                e.why = enter_text(ENTER_WIRE_MISMATCH);
                emit(e);
                return;
            }
        }
        hot_retry_on.store(false);
        hot_retry_lobby = 0;
        hot_retry_deadline = 0;
        hot_retry_next = 0;
        const char *hs = api.GetLobbyData(mm, lb, KEY_HOST);
        uint64_t host = hs && *hs ? std::strtoull(hs, nullptr, 10) : 0;
        if (!host)
            host = api.LobbyOwner(mm, lb);
        if (!host || host == me || !host_present(lb, host))
        {
            api.LeaveLobby(mm, lb);
            say(fmt("steam.join_fail ok=0 why=no_host lobby=%llu", (unsigned long long)lb));
            join_failed(lb, ENTER_NO_HOST, "the host is not in the lobby");
            return;
        }
        lobby_id.store(lb);
        std::string nm = name_of(host);
        if (nm == "?")
        {
            const char *ln = api.GetLobbyData(mm, lb, KEY_NAME);
            if (ln && *ln)
                nm = ln;
        }
        set_peer(host, nm);
        st.store(State::joined);
        cands.clear();
        cand_i = 0;
        find_mode = false;
        int n = api.NumMembers(mm, lb), mx = api.GetMemberLimit(mm, lb);
        const char *rd = api.GetLobbyData(mm, lb, KEY_READY);
        const bool hr = !(rd && std::strcmp(rd, "0") == 0);
        peer_host_ready.store(hr);
        say(fmt("steam.join_ok ok=1 lobby=%llu peer=%llu name=%s n=%d max=%d via=%s ready=%d", (unsigned long long)lb,
                (unsigned long long)host, lf_quote(nm).c_str(), n, mx, lf_quote(joining_via).c_str(), hr ? 1 : 0));
        Event e;
        e.kind = Event::Kind::joined;
        e.lobby = lb;
        e.id = host;
        e.name = nm;
        e.n = n;
        e.max = mx;
        e.host_ready = hr;
        e.why = joining_via;
        emit(e);
    }

    void do_unhook()
    {
        if (cb_reg)
        {
            api.UnregisterCallback(&cbs->join_req);
            api.UnregisterCallback(&cbs->sess_req);
            cb_reg = false;
        }
        if (creating)
        {
            api.UnregisterCallResult(&cbs->created, create_h);
            creating = false;
        }
        if (joining)
        {
            api.UnregisterCallResult(&cbs->enter, join_h);
            joining = false;
        }
        if (listing)
        {
            api.UnregisterCallResult(&cbs->listed, list_h);
            listing = false;
        }
        uint64_t lb = lobby_id.exchange(0);
        if (lb && mm && !preserve_lobby_on_exit.load())
            api.LeaveLobby(mm, lb);
        unhook_done.store(true);
    }

    void try_hook()
    {
        if (!slot || stop_req.load())
            return;
        if (!api.mod)
        {
            HMODULE m = GetModuleHandleW(L"steam_api64.dll");
            if (!m)
                return;
            std::string missing;
            if (!api.load(m, missing))
            {
                fail("missing_exports", "missing=" + lf_quote(missing));
                return;
            }
            say("steam.dll state=loaded");
        }
        void *cur = *const_cast<void *volatile *>(slot);
        if (cur != (void *)api.RunCallbacks)
        {
            if (!bind_said)
                say(fmt("steam.hook state=waiting_bind slot=%p target=%p", cur, (void *)api.RunCallbacks));
            bind_said = true;
            return;
        }
        Hook &h = g_hooks[cfg.hook];
        h.real.store(api.RunCallbacks);
        h.pre.store(&Impl::pre_thunk);
        h.link.store(this);
        if (!write_slot(slot, (void *)kTramps[cfg.hook]))
        {
            h.link.store(nullptr);
            fail("slot_write_failed");
            return;
        }
        hooked.store(true);
        say("steam.hook ok=1");
    }

    void fail(const std::string &why, const std::string &extra = {})
    {
        if (failed.exchange(true))
            return;
        st.store(State::failed);
        emit_log(2, "steam.fail ok=0 why=" + why + (extra.empty() ? "" : " " + extra));
        if (on_fail)
            on_fail();
    }

    void publish(const Stats &x)
    {
        std::lock_guard<std::mutex> g(pmu);
        pub = x;
        pub.pumps = pumps.load();
        pub.invites = invites.load();
        pub.joins = joins.load();
    }

    struct Ms
    {
        SOCKET s = INVALID_SOCKET;
        int port = 0;
        double close_at = 0;
        Identity id{};
    };

    void run()
    {
        Stats stt;
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        WSAEVENT ev = WSACreateEvent();
        if (ev != WSA_INVALID_EVENT)
            WSAEventSelect(s, ev, FD_READ);
        s2r::sock::WaitTimer tmr;
        std::vector<char> buf(65536);
        std::map<uint64_t, double> pending;
        std::map<uint64_t, Ms> socks;
        uint64_t seen_ver = ~0ull;
        bool was_multi = false;
        uint64_t last_peer = 0;
        Identity pid{};
        Message *arr[32];
        Stats last_pub{};
        bool has_pub = false;
        double last_pub_at = -1e9;
        auto stats_same = [](const Stats &a, const Stats &b) {
            return a.sent == b.sent && a.sent_bytes == b.sent_bytes && a.recv == b.recv &&
                   a.recv_bytes == b.recv_bytes && a.foreign == b.foreign && a.local_foreign == b.local_foreign &&
                   a.nopeer == b.nopeer && a.send_err == b.send_err && a.sess_ok == b.sess_ok &&
                   a.sess_rej == b.sess_rej && a.last_err == b.last_err && a.socks == b.socks &&
                   a.sdr_state == b.sdr_state && a.sdr_ping == b.sdr_ping && std::strcmp(a.sdr_route, b.sdr_route) == 0;
        };
        auto close_sess = [&](void *ms, uint64_t id) {
            if (!ms || !id)
                return;
            Identity o{};
            api.IdClear(&o);
            api.IdSet(&o, id);
            api.Close(ms, &o);
        };
        auto pub_ports = [&] {
            std::lock_guard<std::mutex> g(mmu);
            mports.clear();
            for (auto &[id, m] : socks)
                if (m.close_at == 0)
                    mports[id] = m.port;
        };
        auto pump_sock = [&](SOCKET so, void *ms, const Identity &to, bool ok_to) {
            while (true)
            {
                sockaddr_in from{};
                int fl = sizeof(from);
                int r = recvfrom(so, buf.data(), (int)buf.size(), 0, reinterpret_cast<sockaddr *>(&from), &fl);
                if (r == SOCKET_ERROR)
                {
                    int e = WSAGetLastError();
                    if (e == WSAEWOULDBLOCK || e == WSAECONNRESET)
                        break;
                    if (e == WSAEMSGSIZE)
                        continue;
                    warn("lrecv", fmt("steam.err act=loop_recv wsa=%d", e));
                    break;
                }
                if (from.sin_addr.s_addr != dst.sin_addr.s_addr || from.sin_port != dst.sin_port)
                {
                    stt.local_foreign++;
                    continue;
                }
                if (!ms || !ok_to)
                {
                    stt.nopeer++;
                    continue;
                }
                int res =
                    api.SendToUser(ms, &to, buf.data(), (uint32_t)r, SEND_UNRELIABLE_NO_NAGLE_AUTORESTART, cfg.channel);
                if (res == RESULT_OK)
                {
                    stt.sent++;
                    stt.sent_bytes += (uint64_t)r;
                }
                else
                {
                    stt.send_err++;
                    stt.last_err = res;
                    warn("send", fmt("steam.err act=send eresult=%d size_b=%d", res, r));
                }
            }
        };
        while (!stop_req.load())
        {
            double t = now_s();
            if (!hooked.load() && !failed.load())
                try_hook();
            if (!ready.load() && !failed.load() && t - t0 > cfg.wait_s)
            {
                uint64_t pc = pumps.load();
                if (!api.mod)
                    fail("dll_not_loaded", fmt("wait_s=%.0f", cfg.wait_s));
                else if (!hooked.load())
                    fail("runcallbacks_not_called", fmt("wait_s=%.0f", cfg.wait_s));
                else if (pc == 0)
                    fail("no_pumps", fmt("wait_s=%.0f", cfg.wait_s));
                else
                    fail("user_not_ready", fmt("wait_s=%.0f pumps=%llu", cfg.wait_s, (unsigned long long)pc));
            }
            dst.sin_port = htons((u_short)relay_port.load());
            void *ms = msgs.load();
            uint64_t pr = peer_id.load();
            bool mul = host_on.load() && multi_on.load();
            if (pr != last_peer)
            {
                if (last_peer)
                {
                    if (ms)
                        pump_sock(s, ms, pid, true);
                    if (!(socks.count(last_peer) && socks[last_peer].close_at == 0))
                        close_sess(ms, last_peer);
                }
                last_peer = pr;
                api.IdClear(&pid);
                if (pr)
                    api.IdSet(&pid, pr);
            }
            uint64_t ver = mem_ver.load();
            if (ver != seen_ver || mul != was_multi)
            {
                seen_ver = ver;
                was_multi = mul;
                std::vector<uint64_t> cur;
                if (mul)
                {
                    std::lock_guard<std::mutex> g(mmu);
                    cur = mem;
                }
                bool changed = false;
                for (uint64_t id : cur)
                {
                    auto it = socks.find(id);
                    if (it != socks.end())
                    {
                        if (it->second.close_at != 0)
                        {
                            it->second.close_at = 0;
                            changed = true;
                        }
                        continue;
                    }
                    Ms m;
                    std::string err;
                    if (!open_loop_sock(m.s, m.port, err))
                    {
                        warn("msock", "steam.err act=member_sock err=" + lf_quote(err));
                        continue;
                    }
                    if (ev != WSA_INVALID_EVENT)
                        WSAEventSelect(m.s, ev, FD_READ);
                    api.IdClear(&m.id);
                    api.IdSet(&m.id, id);
                    say(fmt("steam.member_sock act=open peer=%llu port=%d relay_port=%d", (unsigned long long)id,
                            m.port, relay_port.load()));
                    socks[id] = m;
                    changed = true;
                }
                for (auto &[id, m] : socks)
                    if (m.close_at == 0 && !has(cur, id))
                    {
                        m.close_at = t + cfg.linger_s;
                        changed = true;
                    }
                if (changed)
                    pub_ports();
            }
            for (auto it = socks.begin(); it != socks.end();)
            {
                if (it->second.close_at != 0 && t >= it->second.close_at)
                {
                    if (it->first != pr)
                        close_sess(ms, it->first);
                    closesocket(it->second.s);
                    say(fmt("steam.member_sock act=close peer=%llu port=%d", (unsigned long long)it->first,
                            it->second.port));
                    it = socks.erase(it);
                }
                else
                    ++it;
            }
            auto allowed = [&](uint64_t id) {
                if (pr && id == pr)
                    return true;
                auto it = socks.find(id);
                return mul && it != socks.end() && it->second.close_at == 0;
            };
            std::vector<uint64_t> reqs;
            {
                std::lock_guard<std::mutex> g(smu);
                reqs.swap(sreq);
            }
            for (uint64_t id : reqs)
            {
                if (pending.count(id))
                    continue;
                pending[id] = t;
                if (!allowed(id))
                {
                    stt.sess_rej++;
                    say(fmt("steam.session ok=0 why=%s peer=%llu", host_on.load() ? "not_member" : "not_host",
                            (unsigned long long)id));
                }
            }
            for (auto it = pending.begin(); it != pending.end();)
            {
                if (ms && allowed(it->first))
                {
                    Identity o{};
                    api.IdClear(&o);
                    api.IdSet(&o, it->first);
                    api.Accept(ms, &o);
                    stt.sess_ok++;
                    say(fmt("steam.session ok=1 peer=%llu", (unsigned long long)it->first));
                    it = pending.erase(it);
                }
                else if (t - it->second > 30)
                    it = pending.erase(it);
                else
                    ++it;
            }
            if (ev != WSA_INVALID_EVENT)
                WSAResetEvent(ev);
            pump_sock(s, ms, pid, pr != 0);
            for (auto &[id, m] : socks)
                pump_sock(m.s, ms, m.id, true);
            while (ms)
            {
                int n = api.Receive(ms, cfg.channel, arr, 32);
                if (n <= 0)
                    break;
                for (int i = 0; i < n; ++i)
                {
                    Message *m = arr[i];
                    if (!m)
                        continue;
                    uint64_t from = api.IdGet(&m->peer);
                    SOCKET out = INVALID_SOCKET;
                    auto it = mul ? socks.find(from) : socks.end();
                    if (it != socks.end())
                        out = it->second.s;
                    else if (pr && from == pr)
                        out = s;
                    if (out != INVALID_SOCKET && m->size >= 0)
                    {
                        sendto(out, static_cast<const char *>(m->data), m->size, 0, reinterpret_cast<sockaddr *>(&dst),
                               sizeof(dst));
                        stt.recv++;
                        stt.recv_bytes += (uint64_t)m->size;
                    }
                    else
                        stt.foreign++;
                    api.Release(m);
                }
                if (n < 32)
                    break;
            }
            stt.socks = (int)socks.size();
            if (ms && api.GetSessionConnectionInfo && t - sdr_poll_at >= 2.5)
            {
                sdr_poll_at = t;
                std::vector<std::pair<uint64_t, uint16_t>> qpeers;
                for (const auto &sk : socks)
                    if (sk.second.close_at == 0 && sk.first != 0)
                        qpeers.emplace_back(sk.first, static_cast<uint16_t>(sk.second.port));
                if (pr != 0 && socks.find(pr) == socks.end())
                    qpeers.emplace_back(pr, static_cast<uint16_t>(0));
                if (!qpeers.empty())
                {
                    bool first = true;
                    for (const auto &[qid, qport] : qpeers)
                    {
                        Identity o{};
                        api.IdClear(&o);
                        api.IdSet(&o, qid);
                        // Oversized zeroed buffers for ABI safety across Steamworks SDK versions; read only stable
                        // leading fields (and validate SteamNetConnectionInfo_t::m_eState == rc before reading POP).
                        alignas(8) uint8_t info[1024] = {};
                        alignas(8) uint8_t rts[512] = {};
                        int rc = api.GetSessionConnectionInfo(ms, &o, info, rts);
                        const std::string route = format_sdr_route(rc, info, sizeof info);
                        int32_t stv = 0, ping = -1;
                        float qloc = -1.f, qrem = -1.f;
                        std::memcpy(&stv, rts + 0, sizeof stv);
                        std::memcpy(&ping, rts + 4, sizeof ping);
                        std::memcpy(&qloc, rts + 8, sizeof qloc);
                        std::memcpy(&qrem, rts + 12, sizeof qrem);
                        if (rc >= 0 && rc <= 5)
                            stv = rc;
                        if (stv < 0 || stv > 5)
                            stv = 0;
                        if (ping < -1 || ping > 60000)
                            ping = -1;
                        if (!(qloc >= -1.f && qloc <= 1.01f))
                            qloc = -1.f;
                        if (!(qrem >= -1.f && qrem <= 1.01f))
                            qrem = -1.f;
                        if (first)
                        {
                            stt.sdr_state = stv;
                            stt.sdr_ping = ping;
                            stt.sdr_qloc = qloc;
                            stt.sdr_qrem = qrem;
                            std::snprintf(stt.sdr_route, sizeof stt.sdr_route, "%s", route.c_str());
                            first = false;
                        }
                        if (stv == 3)
                        {
                            const float qmin =
                                (qloc >= 0.f && qrem >= 0.f) ? (std::min)(qloc, qrem) : (std::max)(qloc, qrem);
                            if (sdr_metric_fn)
                                sdr_metric_fn(qport, ping, qmin);
                            if (t - sdr_log_at >= 30.0)
                            {
                                sdr_log_at = t;
                                say(fmt("net.sdr30 ping_ms=%d quality_local=%.2f quality_remote=%.2f state=%s route=%s "
                                        "peer=%llu",
                                        ping, qloc, qrem, sdr_state_name(stv), route.c_str(), (unsigned long long)qid));
                            }
                        }
                    }
                }
                else
                {
                    stt.sdr_state = 0;
                    stt.sdr_ping = -1;
                    stt.sdr_qloc = -1.f;
                    stt.sdr_qrem = -1.f;
                    std::snprintf(stt.sdr_route, sizeof stt.sdr_route, "%s", "unknown");
                }
            }
            if (!has_pub || !stats_same(stt, last_pub) || t - last_pub_at >= 0.1)
            {
                publish(stt);
                last_pub = stt;
                has_pub = true;
                last_pub_at = t;
            }
            const bool idle = ready.load() && pr == 0 && socks.empty() && pending.empty();
            const int wait_ms = idle ? std::max(cfg.loop_ms, 20) : cfg.loop_ms;
            if (tmr.arm_ms((double)wait_ms))
            {
                HANDLE hs[3] = {wake, tmr.handle(), ev};
                DWORD cnt = ev != WSA_INVALID_EVENT ? 3 : 2;
                WaitForMultipleObjects(cnt, hs, FALSE, (DWORD)wait_ms + 50);
            }
            else
                WaitForSingleObject(wake, (DWORD)wait_ms);
        }
        void *ms = msgs.load();
        if (ms)
        {
            dst.sin_port = htons((u_short)relay_port.load());
            if (last_peer)
                pump_sock(s, ms, pid, true);
            for (auto &[id, m] : socks)
                pump_sock(m.s, ms, m.id, true);
        }
        if (ms && !preserve_lobby_on_exit.load())
        {
            if (last_peer)
                close_sess(ms, last_peer);
            for (auto &[id, m] : socks)
            {
                if (id != last_peer)
                    close_sess(ms, id);
            }
        }
        for (auto &[id, m] : socks)
            closesocket(m.s);
        socks.clear();
        stt.socks = 0;
        publish(stt);
        pub_ports();
        if (ev != WSA_INVALID_EVENT)
            WSACloseEvent(ev);
        if (detached.load() && s != INVALID_SOCKET)
        {
            closesocket(s);
            s = INVALID_SOCKET;
        }
    }
};

Link::Link() : p_(std::make_unique<Impl>())
{
    p_->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

Link::~Link()
{
    if (halt(true))
    {
        if (p_ && p_->wake)
            CloseHandle(p_->wake);
    }
    else
    {
        auto *leaked = p_.release();
        (void)leaked;
    }
}

void Link::set_log_lvl(LogLvlFn fn)
{
    p_->log_lvl = std::move(fn);
}

void Link::set_sdr_metric_fn(SdrMetricFn fn)
{
    p_->sdr_metric_fn = std::move(fn);
}

bool Link::start(const Config &c, LogFn log, FailFn on_fail, EventFn on_event)
{
    stop();
    Impl &I = *p_;
    if (I.looping.load())
    {
        I.emit_log(2, "steam.start ok=0 why=prev_thread_running");
        return false;
    }
    I.cfg = c;
    if (I.cfg.loop_ms < 1)
        I.cfg.loop_ms = 1;
    if (I.cfg.hook < 0 || I.cfg.hook >= kHooks)
        I.cfg.hook = 0;
    if (I.cfg.linger_s < 0)
        I.cfg.linger_s = 0;
    I.log = std::move(log);
    I.on_fail = std::move(on_fail);
    I.on_ev = std::move(on_event);
    I.stop_req = false;
    I.detached = false;
    I.ready = false;
    I.unhook_req = false;
    I.unhook_done = false;
    I.preserve_lobby_on_exit = false;
    I.hot_restore_queued = false;
    I.failed = false;
    I.pumps = 0;
    I.invites = 0;
    I.joins = 0;
    I.self_id = 0;
    I.lobby_id = 0;
    I.peer_id = 0;
    I.host_on = false;
    I.multi_on = false;
    I.live_peer = false;
    I.relay_port = c.net_port;
    I.lmax = 0;
    I.msgs = nullptr;
    I.user = I.fr = I.mm = I.ut = nullptr;
    I.cb_reg = I.creating = I.joining = I.listing = false;
    I.want_host = false;
    I.hopt = HostOpts{};
    I.cur_mem.clear();
    I.cands.clear();
    I.cand_i = 0;
    I.find_mode = false;
    I.full_seen = 0;
    I.last_code = 0;
    I.last_why.clear();
    I.next_poll = I.retry_at = 0;
    I.next_friend_poll = 0;
    I.lobby_req_at.clear();
    {
        std::lock_guard<std::mutex> g(I.fmu);
        I.friend_snaps.clear();
    }
    I.last_warn.clear();
    {
        std::lock_guard<std::mutex> g(I.qmu);
        I.q.clear();
    }
    {
        std::lock_guard<std::mutex> g(I.smu);
        I.sreq.clear();
    }
    {
        std::lock_guard<std::mutex> g(I.mmu);
        I.mem.clear();
        I.mports.clear();
    }
    I.publish(Stats{});
    I.set_peer(0, std::string());
    I.st = State::off;
    if (c.net_port <= 0 || c.net_port > 65535)
    {
        I.emit_log(2, fmt("steam.start ok=0 why=bad_relay_port port=%d", c.net_port));
        return false;
    }
    I.api = Api{};
    if (c.module)
    {
        std::string missing;
        if (!I.api.load(c.module, missing))
        {
            I.emit_log(2, "steam.start ok=0 why=missing_exports missing=" + lf_quote(missing));
            return false;
        }
    }
    void **slot = c.pump_slot ? c.pump_slot
                              : find_import_slot(GetModuleHandleW(nullptr), "steam_api64.dll", "SteamAPI_RunCallbacks");
    if (!slot)
    {
        I.emit_log(2, "steam.start ok=0 why=no_runcallbacks_import");
        return false;
    }
    if (!I.wsa.init())
    {
        I.emit_log(3, "steam.start ok=0 why=wsastartup_failed");
        return false;
    }
    SOCKET t = INVALID_SOCKET;
    int tp = 0;
    std::string err;
    if (!open_loop_sock(t, tp, err))
    {
        I.emit_log(2, "steam.start ok=0 why=" + lf_quote(err));
        return false;
    }
    I.s = t;
    I.port = tp;
    I.make_cbs();
    I.slot = slot;
    I.hooked = false;
    I.bind_said = false;
    I.t0 = now_s();
    I.st = State::waiting;
    I.alive = true;
    I.say(fmt("steam.start ok=1 role=%s relay_port=%d port=%d wait_s=%.0f", I.cfg.role.c_str(), I.cfg.net_port, I.port,
              I.cfg.wait_s));
    I.looping = true;
    I.th = std::thread([&I] {
        I.run();
        I.looping = false;
    });
    return true;
}

void Link::stop()
{
    halt(false);
}

bool Link::stop_bounded()
{
    return halt(true);
}

bool Link::stop_hot_keep_lobby()
{
    if (p_)
        p_->preserve_lobby_on_exit.store(true);
    return halt(true);
}

void Link::set_wire(const std::string &wire, int wire_chk)
{
    {
        std::lock_guard<std::mutex> g(p_->wmu);
        p_->wire_ver = wire;
        p_->wire_chk = wire_chk;
    }
    Impl::Q x;
    x.c = Impl::c_set_wire;
    x.r.wire = wire;
    x.r.wire_chk = wire_chk;
    p_->push(std::move(x));
}

void Link::set_hot_retry(bool on)
{
    p_->hot_retry_on.store(on);
    Impl::Q x;
    x.c = Impl::c_hot_retry;
    x.on = on;
    p_->push(std::move(x));
}

void Link::hot_restore(uint64_t lobby, bool hosting, const std::string &wire, uint32_t epoch, int wire_chk)
{
    Impl::Q x;
    x.c = Impl::c_hot_restore;
    x.r.active = true;
    x.r.lobby = lobby;
    x.r.hosting = hosting;
    x.r.wire = wire;
    x.r.epoch = epoch;
    x.r.wire_chk = wire_chk;
    p_->hot_restore_queued.store(true);
    p_->push(std::move(x));
}

bool Link::halt(bool bounded)
{
    if (!p_)
        return true;
    Impl &I = *p_;
    bool joined = true;
    if (I.th.joinable())
    {
        I.stop_req = true;
        SetEvent(I.wake);
        if (!bounded ||
            WaitForSingleObject(I.th.native_handle(), (DWORD)(I.cfg.join_ms > 0 ? I.cfg.join_ms : 0)) == WAIT_OBJECT_0)
            I.th.join();
        else
        {
            I.detached = true;
            I.th.detach();
            joined = false;
            I.emit_log(2, fmt("steam.stop ok=0 why=join_timeout join_ms=%d", I.cfg.join_ms));
        }
    }
    if (I.hooked)
    {
        Hook &h = g_hooks[I.cfg.hook];
        bool on_pump = I.pump_tid.load() == GetCurrentThreadId();
        I.unhook_req = true;
        if (on_pump)
            I.do_unhook();
        double t = now_s();
        while (!I.unhook_done.load() && now_s() - t < I.cfg.unhook_wait_s)
            Sleep(5);
        bool done = I.unhook_done.load();
        restore_slot(I.slot, (void *)kTramps[I.cfg.hook], (void *)I.api.RunCallbacks);
        h.link.store(nullptr);
        t = now_s();
        while (!on_pump && h.inflight.load() > 0 && now_s() - t < I.cfg.unhook_wait_s)
            Sleep(1);
        if (!done && (I.cb_reg || I.creating || I.joining || I.listing))
        {
            I.cbs->join_req.p.store(nullptr);
            I.cbs->sess_req.p.store(nullptr);
            I.cbs->created.p.store(nullptr);
            I.cbs->enter.p.store(nullptr);
            I.cbs->listed.p.store(nullptr);
            auto *leaked = I.cbs.release();
            (void)leaked;
            I.emit_log(2, "steam.stop act=callbacks_inert why=no_pump_on_stop");
        }
        if (joined)
            I.hooked = false;
    }
    if (joined)
    {
        I.slot = nullptr;
        if (I.s != INVALID_SOCKET)
        {
            closesocket(I.s);
            I.s = INVALID_SOCKET;
        }
    }
    if (I.alive.exchange(false))
        I.say("steam.stop ok=1");
    I.st = State::off;
    I.ready = false;
    if (joined)
    {
        I.msgs = nullptr;
        I.peer_id = 0;
        I.lobby_id = 0;
        I.host_on = false;
        I.multi_on = false;
        I.live_peer = false;
        I.peer_host_ready = true;
        I.want_host = false;
    }
    return joined;
}

bool Link::running() const
{
    return p_->alive.load();
}
bool Link::ready() const
{
    return p_->alive.load() && p_->ready.load() && !p_->failed.load();
}
int Link::port() const
{
    return p_->port;
}
int Link::net_port() const
{
    return p_->cfg.net_port;
}
void Link::set_relay_port(int port)
{
    if (port > 0 && port <= 65535)
        p_->relay_port.store(port);
}

void Link::set_live_peer(bool v)
{
    p_->live_peer.store(v);
}

void Link::host_open(const HostOpts &o)
{
    Impl::Q x;
    x.c = Impl::c_host_open;
    x.h = o;
    p_->push(std::move(x));
}

void Link::host_close()
{
    Impl::Q x;
    x.c = Impl::c_host_close;
    p_->push(std::move(x));
}

void Link::host_limit(int members, bool multi)
{
    Impl::Q x;
    x.c = Impl::c_host_limit;
    x.h.members = members;
    x.h.multi = multi;
    p_->push(std::move(x));
}

void Link::set_ready(bool v)
{
    Impl::Q x;
    x.c = Impl::c_host_ready;
    x.h.ready = v;
    p_->push(std::move(x));
}

bool Link::peer_host_ready() const
{
    return p_->peer_host_ready.load();
}

void Link::find(const FindOpts &o)
{
    Impl::Q x;
    x.c = Impl::c_find;
    x.f = o;
    p_->push(std::move(x));
}

void Link::refresh_friends()
{
    Impl::Q x;
    x.c = Impl::c_refresh_friends;
    p_->push(std::move(x));
}

std::vector<FriendSnap> Link::friend_snaps() const
{
    std::lock_guard<std::mutex> g(p_->fmu);
    return p_->friend_snaps;
}

void Link::invite()
{
    Impl::Q x;
    x.c = Impl::c_invite;
    p_->push(std::move(x));
}

void Link::invite_user(uint64_t steam_id)
{
    Impl::Q x;
    x.c = Impl::c_invite_user;
    x.v = steam_id;
    p_->push(std::move(x));
}

void Link::join(uint64_t lobby)
{
    Impl::Q x;
    x.c = Impl::c_join;
    x.v = lobby;
    p_->push(std::move(x));
}

void Link::leave()
{
    Impl::Q x;
    x.c = Impl::c_leave;
    p_->push(std::move(x));
}

State Link::state() const
{
    return p_->st.load();
}
bool Link::hosting() const
{
    return p_->host_on.load();
}
bool Link::multi() const
{
    return p_->host_on.load() && p_->multi_on.load();
}
uint64_t Link::self() const
{
    return p_->self_id.load();
}
uint64_t Link::lobby() const
{
    return p_->lobby_id.load();
}
uint64_t Link::peer() const
{
    return p_->peer_id.load();
}

std::vector<uint64_t> Link::members() const
{
    std::lock_guard<std::mutex> g(p_->mmu);
    return p_->mem;
}

int Link::member_port(uint64_t id) const
{
    std::lock_guard<std::mutex> g(p_->mmu);
    auto it = p_->mports.find(id);
    return it == p_->mports.end() ? 0 : it->second;
}

Stats Link::stats() const
{
    std::lock_guard<std::mutex> g(p_->pmu);
    Stats s = p_->pub;
    s.pumps = p_->pumps.load();
    return s;
}

std::string Link::status() const
{
    Stats s = stats();
    std::string pn;
    {
        std::lock_guard<std::mutex> g(p_->pmu);
        pn = p_->peer_name;
    }
    size_t nm = members().size();
    return fmt("steam %s self=%llu lobby=%llu peer=%llu(%s) members=%d max=%d multi=%d socks=%d port=%d relay=%d "
               "sent=%llu recv=%llu foreign=%llu nopeer=%llu send_err=%llu last_err=%d "
               "sess_ok=%llu sess_rej=%llu pumps=%llu sdr=%d(ping=%dms q=%.2f/%.2f route=%s) ice=%d%s",
               state_name(state()), (unsigned long long)self(), (unsigned long long)lobby(), (unsigned long long)peer(),
               pn.c_str(), (int)nm, p_->lmax.load(), (int)multi(), s.socks, p_->port, p_->relay_port.load(),
               (unsigned long long)s.sent, (unsigned long long)s.recv, (unsigned long long)s.foreign,
               (unsigned long long)s.nopeer, (unsigned long long)s.send_err, s.last_err, (unsigned long long)s.sess_ok,
               (unsigned long long)s.sess_rej, (unsigned long long)s.pumps, s.sdr_state, s.sdr_ping, s.sdr_qloc,
               s.sdr_qrem, s.sdr_route, p_->ice_eff.load(), p_->ice_pub_warn.load() ? " ice_warn=public_ip" : "");
}
} // namespace s2r::steam
