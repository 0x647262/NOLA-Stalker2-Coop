#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <bcrypt.h>

#include "s2r_eos.h"
#include "s2r_eos_abi.h"
#include "s2r_sock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace s2r::eos
{

namespace
{
using namespace s2r::eos::abi;

double now_s()
{
    using clk = std::chrono::steady_clock;
    static auto t0 = clk::now();
    return std::chrono::duration<double>(clk::now() - t0).count();
}

std::string fmt(const char *f, ...)
{
    char b[1024];
    va_list a;
    va_start(a, f);
    std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    return std::string(b);
}

std::string lf_quote(std::string_view s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
    {
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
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
            o.push_back(static_cast<char>(c));
        }
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else
            o.push_back(static_cast<char>(c));
    }
    o.push_back('"');
    return o;
}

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
    if (bind(t.get(), reinterpret_cast<const sockaddr *>(&a), sizeof(a)) == SOCKET_ERROR ||
        getsockname(t.get(), reinterpret_cast<sockaddr *>(&a), &al) == SOCKET_ERROR)
    {
        err = fmt("loop_sock_wsa_%d", WSAGetLastError());
        return false;
    }
    s2r::sock::configure_udp(t.get(), true, 256 * 1024, 256 * 1024);
    port = ntohs(a.sin_port);
    out = t.release();
    return true;
}

std::wstring get_env_w(const wchar_t *k)
{
    wchar_t b[512] = {};
    DWORD n = GetEnvironmentVariableW(k, b, static_cast<DWORD>(std::size(b)));
    if (n == 0 || n >= std::size(b))
        return {};
    return std::wstring(b, n);
}

std::string get_env_u8(const char *k)
{
    char b[512] = {};
    DWORD n = GetEnvironmentVariableA(k, b, static_cast<DWORD>(std::size(b)));
    if (n == 0 || n >= std::size(b))
        return {};
    return std::string(b, n);
}

std::wstring dir_of(const std::wstring &p)
{
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? std::wstring{} : p.substr(0, i);
}

std::wstring module_dir_w(HMODULE m)
{
    wchar_t b[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(m, b, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return {};
    return dir_of(std::wstring(b, n));
}

bool file_exists(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring find_eos_dll(const std::wstring &hintDir)
{
    auto chk = [&](const std::wstring &dir) -> std::wstring {
        if (dir.empty())
            return {};
        std::wstring c = dir + L"\\EOSSDK-Win64-Shipping.dll";
        return file_exists(c) ? c : std::wstring{};
    };
    if (auto s = chk(hintDir); !s.empty())
        return s;
    HMODULE selfMod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&find_eos_dll), &selfMod);
    std::wstring dllDir = selfMod ? module_dir_w(selfMod) : std::wstring{};
    if (auto s = chk(dllDir); !s.empty())
        return s;
    if (auto s = chk(dir_of(dllDir)); !s.empty())
        return s;
    std::wstring exeDir = module_dir_w(nullptr);
    if (auto s = chk(exeDir); !s.empty())
        return s;
    std::wstring gameRoot = exeDir.empty() ? std::wstring{} : dir_of(dir_of(dir_of(exeDir)));
    if (!gameRoot.empty())
    {
        if (auto s = chk(gameRoot + L"\\Engine\\Binaries\\Win64"); !s.empty())
            return s;
        std::wstring tp = gameRoot + L"\\Engine\\Binaries\\ThirdParty\\EOSSDK";
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((tp + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.')
                    continue;
                std::wstring sub = tp + L"\\" + fd.cFileName;
                if (auto s = chk(sub + L"\\Win64"); !s.empty())
                {
                    FindClose(h);
                    return s;
                }
                if (auto s = chk(sub + L"\\Bin"); !s.empty())
                {
                    FindClose(h);
                    return s;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    return {};
}

void parse_eos_ini(const std::wstring &path, Creds &c)
{
    if (path.empty())
        return;
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return;
    std::string line;
    while (std::getline(in, line))
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
        size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos)
            continue;
        std::string_view sv(line.data() + start, line.size() - start);
        if (sv.front() == '#' || sv.front() == ';' || sv.front() == '[')
            continue;
        size_t eq = sv.find('=');
        if (eq == std::string_view::npos)
            continue;
        std::string_view k = sv.substr(0, eq);
        std::string_view v = sv.substr(eq + 1);
        auto trim = [](std::string_view &x) {
            while (!x.empty() && (x.front() == ' ' || x.front() == '\t'))
                x.remove_prefix(1);
            while (!x.empty() && (x.back() == ' ' || x.back() == '\t'))
                x.remove_suffix(1);
        };
        trim(k);
        trim(v);
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
            v = v.substr(1, v.size() - 2);
        auto assign_if = [&](const char *key, std::string &dst) {
            if (k == key && !v.empty())
                dst.assign(v);
        };
        assign_if("ProductId", c.product_id);
        assign_if("SandboxId", c.sandbox_id);
        assign_if("DeploymentId", c.deployment_id);
        assign_if("ClientId", c.client_id);
        assign_if("ClientSecret", c.client_secret);
        assign_if("ProductName", c.product_name);
        assign_if("ProductVersion", c.product_version);
        assign_if("DevAuthHost", c.dev_auth_host);
        assign_if("DevAuthId", c.dev_auth_id);
        if (k == "DevAuth" && (v == "1" || v == "true"))
            c.dev_auth = true;
    }
}

struct EosApi
{
    void *mod = nullptr;

    const char *(NOLA_EOS_CALL *GetVersion)() = nullptr;
    const char *(NOLA_EOS_CALL *EResult_ToString)(EOS_EResult) = nullptr;
    EOS_Bool(NOLA_EOS_CALL *ProductUserId_IsValid)(EOS_ProductUserId) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *ProductUserId_ToString)(EOS_ProductUserId, char *, int32_t *) = nullptr;
    EOS_ProductUserId(NOLA_EOS_CALL *ProductUserId_FromString)(const char *) = nullptr;

    EOS_EResult(NOLA_EOS_CALL *Initialize)(const EOS_InitializeOptions *) = nullptr;
    EOS_HPlatform(NOLA_EOS_CALL *Platform_Create)(const EOS_Platform_Options *) = nullptr;
    void(NOLA_EOS_CALL *Platform_Release)(EOS_HPlatform) = nullptr;
    void(NOLA_EOS_CALL *Platform_Tick)(EOS_HPlatform) = nullptr;
    EOS_HConnect(NOLA_EOS_CALL *Platform_GetConnectInterface)(EOS_HPlatform) = nullptr;
    EOS_HLobby(NOLA_EOS_CALL *Platform_GetLobbyInterface)(EOS_HPlatform) = nullptr;
    EOS_HP2P(NOLA_EOS_CALL *Platform_GetP2PInterface)(EOS_HPlatform) = nullptr;

    void(NOLA_EOS_CALL *Connect_CreateDeviceId)(EOS_HConnect, const EOS_Connect_CreateDeviceIdOptions *, void *,
                                                void(NOLA_EOS_CALL *)(const EOS_Connect_CreateDeviceIdCallbackInfo *)) =
        nullptr;
    void(NOLA_EOS_CALL *Connect_Login)(EOS_HConnect, const EOS_Connect_LoginOptions *, void *,
                                       void(NOLA_EOS_CALL *)(const EOS_Connect_LoginCallbackInfo *)) = nullptr;
    void(NOLA_EOS_CALL *Connect_CreateUser)(EOS_HConnect, const EOS_Connect_CreateUserOptions *, void *,
                                            void(NOLA_EOS_CALL *)(const EOS_Connect_CreateUserCallbackInfo *)) =
        nullptr;
    EOS_NotificationId(NOLA_EOS_CALL *Connect_AddNotifyAuthExpiration)(
        EOS_HConnect, const EOS_Connect_AddNotifyAuthExpirationOptions *, void *,
        void(NOLA_EOS_CALL *)(const EOS_Connect_AuthExpirationCallbackInfo *)) = nullptr;
    void(NOLA_EOS_CALL *Connect_RemoveNotifyAuthExpiration)(EOS_HConnect, EOS_NotificationId) = nullptr;

    void(NOLA_EOS_CALL *Lobby_CreateLobby)(EOS_HLobby, const EOS_Lobby_CreateLobbyOptions *, void *,
                                           void(NOLA_EOS_CALL *)(const EOS_Lobby_CreateLobbyCallbackInfo *)) = nullptr;
    void(NOLA_EOS_CALL *Lobby_JoinLobby)(EOS_HLobby, const EOS_Lobby_JoinLobbyOptions *, void *,
                                         void(NOLA_EOS_CALL *)(const EOS_Lobby_JoinLobbyCallbackInfo *)) = nullptr;
    void(NOLA_EOS_CALL *Lobby_LeaveLobby)(EOS_HLobby, const EOS_Lobby_LeaveLobbyOptions *, void *,
                                          void(NOLA_EOS_CALL *)(const EOS_Lobby_LeaveLobbyCallbackInfo *)) = nullptr;
    void(NOLA_EOS_CALL *Lobby_DestroyLobby)(EOS_HLobby, const EOS_Lobby_DestroyLobbyOptions *, void *,
                                            void(NOLA_EOS_CALL *)(const EOS_Lobby_DestroyLobbyCallbackInfo *)) =
        nullptr;
    EOS_EResult(NOLA_EOS_CALL *Lobby_UpdateLobbyModification)(EOS_HLobby,
                                                              const EOS_Lobby_UpdateLobbyModificationOptions *,
                                                              EOS_HLobbyModification *) = nullptr;
    void(NOLA_EOS_CALL *Lobby_UpdateLobby)(EOS_HLobby, const EOS_Lobby_UpdateLobbyOptions *, void *,
                                           void(NOLA_EOS_CALL *)(const EOS_Lobby_UpdateLobbyCallbackInfo *)) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *LobbyModification_AddAttribute)(
        EOS_HLobbyModification, const EOS_LobbyModification_AddAttributeOptions *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *LobbyModification_SetMaxMembers)(
        EOS_HLobbyModification, const EOS_LobbyModification_SetMaxMembersOptions *) = nullptr;
    void(NOLA_EOS_CALL *LobbyModification_Release)(EOS_HLobbyModification) = nullptr;

    EOS_EResult(NOLA_EOS_CALL *Lobby_CreateLobbySearch)(EOS_HLobby, const EOS_Lobby_CreateLobbySearchOptions *,
                                                        EOS_HLobbySearch *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *LobbySearch_SetParameter)(EOS_HLobbySearch,
                                                         const EOS_LobbySearch_SetParameterOptions *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *LobbySearch_SetTargetUserId)(EOS_HLobbySearch,
                                                            const EOS_LobbySearch_SetTargetUserIdOptions *) = nullptr;
    void(NOLA_EOS_CALL *LobbySearch_Find)(EOS_HLobbySearch, const EOS_LobbySearch_FindOptions *, void *,
                                          void(NOLA_EOS_CALL *)(const EOS_LobbySearch_FindCallbackInfo *)) = nullptr;
    uint32_t(NOLA_EOS_CALL *LobbySearch_GetSearchResultCount)(
        EOS_HLobbySearch, const EOS_LobbySearch_GetSearchResultCountOptions *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *LobbySearch_CopySearchResultByIndex)(
        EOS_HLobbySearch, const EOS_LobbySearch_CopySearchResultByIndexOptions *, EOS_HLobbyDetails *) = nullptr;
    void(NOLA_EOS_CALL *LobbySearch_Release)(EOS_HLobbySearch) = nullptr;

    EOS_EResult(NOLA_EOS_CALL *Lobby_CopyLobbyDetailsHandle)(EOS_HLobby,
                                                             const EOS_Lobby_CopyLobbyDetailsHandleOptions *,
                                                             EOS_HLobbyDetails *) = nullptr;
    EOS_ProductUserId(NOLA_EOS_CALL *LobbyDetails_GetLobbyOwner)(
        EOS_HLobbyDetails, const EOS_LobbyDetails_GetLobbyOwnerOptions *) = nullptr;
    uint32_t(NOLA_EOS_CALL *LobbyDetails_GetMemberCount)(EOS_HLobbyDetails,
                                                         const EOS_LobbyDetails_GetMemberCountOptions *) = nullptr;
    EOS_ProductUserId(NOLA_EOS_CALL *LobbyDetails_GetMemberByIndex)(
        EOS_HLobbyDetails, const EOS_LobbyDetails_GetMemberByIndexOptions *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *LobbyDetails_CopyInfo)(EOS_HLobbyDetails, const EOS_LobbyDetails_CopyInfoOptions *,
                                                      EOS_LobbyDetails_Info **) = nullptr;
    void(NOLA_EOS_CALL *LobbyDetails_Info_Release)(EOS_LobbyDetails_Info *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *LobbyDetails_CopyAttributeByKey)(EOS_HLobbyDetails,
                                                                const EOS_LobbyDetails_CopyAttributeByKeyOptions *,
                                                                EOS_Lobby_Attribute **) = nullptr;
    void(NOLA_EOS_CALL *Lobby_Attribute_Release)(EOS_Lobby_Attribute *) = nullptr;
    void(NOLA_EOS_CALL *LobbyDetails_Release)(EOS_HLobbyDetails) = nullptr;

    EOS_NotificationId(NOLA_EOS_CALL *Lobby_AddNotifyLobbyUpdateReceived)(
        EOS_HLobby, const EOS_Lobby_AddNotifyLobbyUpdateReceivedOptions *, void *,
        void(NOLA_EOS_CALL *)(const EOS_Lobby_LobbyUpdateReceivedCallbackInfo *)) = nullptr;
    void(NOLA_EOS_CALL *Lobby_RemoveNotifyLobbyUpdateReceived)(EOS_HLobby, EOS_NotificationId) = nullptr;
    EOS_NotificationId(NOLA_EOS_CALL *Lobby_AddNotifyLobbyMemberUpdateReceived)(
        EOS_HLobby, const EOS_Lobby_AddNotifyLobbyMemberUpdateReceivedOptions *, void *,
        void(NOLA_EOS_CALL *)(const EOS_Lobby_LobbyMemberUpdateReceivedCallbackInfo *)) = nullptr;
    void(NOLA_EOS_CALL *Lobby_RemoveNotifyLobbyMemberUpdateReceived)(EOS_HLobby, EOS_NotificationId) = nullptr;
    EOS_NotificationId(NOLA_EOS_CALL *Lobby_AddNotifyLobbyMemberStatusReceived)(
        EOS_HLobby, const EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions *, void *,
        void(NOLA_EOS_CALL *)(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo *)) = nullptr;
    void(NOLA_EOS_CALL *Lobby_RemoveNotifyLobbyMemberStatusReceived)(EOS_HLobby, EOS_NotificationId) = nullptr;

    EOS_EResult(NOLA_EOS_CALL *P2P_SetPacketQueueSize)(EOS_HP2P, const EOS_P2P_SetPacketQueueSizeOptions *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *P2P_SetRelayControl)(EOS_HP2P, const EOS_P2P_SetRelayControlOptions *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *P2P_SendPacket)(EOS_HP2P, const EOS_P2P_SendPacketOptions *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *P2P_ReceivePacket)(EOS_HP2P, const EOS_P2P_ReceivePacketOptions *,
                                                  EOS_ProductUserId *OutPeerId, EOS_P2P_SocketId *OutSocketId,
                                                  uint8_t *OutChannel, void *OutData,
                                                  uint32_t *OutBytesWritten) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *P2P_AcceptConnection)(EOS_HP2P, const EOS_P2P_AcceptConnectionOptions *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *P2P_CloseConnection)(EOS_HP2P, const EOS_P2P_CloseConnectionOptions *) = nullptr;
    EOS_EResult(NOLA_EOS_CALL *P2P_CloseConnections)(EOS_HP2P, const EOS_P2P_CloseConnectionsOptions *) = nullptr;
    EOS_NotificationId(NOLA_EOS_CALL *P2P_AddNotifyPeerConnectionRequest)(
        EOS_HP2P, const EOS_P2P_AddNotifyPeerConnectionRequestOptions *, void *,
        void(NOLA_EOS_CALL *)(const EOS_P2P_OnIncomingConnectionRequestInfo *)) = nullptr;
    void(NOLA_EOS_CALL *P2P_RemoveNotifyPeerConnectionRequest)(EOS_HP2P, EOS_NotificationId) = nullptr;
    EOS_NotificationId(NOLA_EOS_CALL *P2P_AddNotifyPeerConnectionEstablished)(
        EOS_HP2P, const EOS_P2P_AddNotifyPeerConnectionEstablishedOptions *, void *,
        void(NOLA_EOS_CALL *)(const EOS_P2P_OnPeerConnectionEstablishedInfo *)) = nullptr;
    void(NOLA_EOS_CALL *P2P_RemoveNotifyPeerConnectionEstablished)(EOS_HP2P, EOS_NotificationId) = nullptr;
    EOS_NotificationId(NOLA_EOS_CALL *P2P_AddNotifyPeerConnectionInterrupted)(
        EOS_HP2P, const EOS_P2P_AddNotifyPeerConnectionInterruptedOptions *, void *,
        void(NOLA_EOS_CALL *)(const EOS_P2P_OnPeerConnectionInterruptedInfo *)) = nullptr;
    void(NOLA_EOS_CALL *P2P_RemoveNotifyPeerConnectionInterrupted)(EOS_HP2P, EOS_NotificationId) = nullptr;
    EOS_NotificationId(NOLA_EOS_CALL *P2P_AddNotifyPeerConnectionClosed)(
        EOS_HP2P, const EOS_P2P_AddNotifyPeerConnectionClosedOptions *, void *,
        void(NOLA_EOS_CALL *)(const EOS_P2P_OnRemoteConnectionClosedInfo *)) = nullptr;
    void(NOLA_EOS_CALL *P2P_RemoveNotifyPeerConnectionClosed)(EOS_HP2P, EOS_NotificationId) = nullptr;
    EOS_NotificationId(NOLA_EOS_CALL *P2P_AddNotifyIncomingPacketQueueFull)(
        EOS_HP2P, const EOS_P2P_AddNotifyIncomingPacketQueueFullOptions *, void *,
        void(NOLA_EOS_CALL *)(const EOS_P2P_OnIncomingPacketQueueFullInfo *)) = nullptr;
    void(NOLA_EOS_CALL *P2P_RemoveNotifyIncomingPacketQueueFull)(EOS_HP2P, EOS_NotificationId) = nullptr;

    template <typename T> static bool bind(HMODULE m, const char *name, T &out, std::string &missing)
    {
        out = reinterpret_cast<T>(GetProcAddress(m, name));
        if (!out)
        {
            if (!missing.empty())
                missing += ',';
            missing += name;
            return false;
        }
        return true;
    }

    bool load(void *module, std::string &missing)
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
        ok &= bind(m, "EOS_GetVersion", GetVersion, missing);
        ok &= bind(m, "EOS_EResult_ToString", EResult_ToString, missing);
        ok &= bind(m, "EOS_ProductUserId_IsValid", ProductUserId_IsValid, missing);
        ok &= bind(m, "EOS_ProductUserId_ToString", ProductUserId_ToString, missing);
        ok &= bind(m, "EOS_ProductUserId_FromString", ProductUserId_FromString, missing);
        ok &= bind(m, "EOS_Initialize", Initialize, missing);
        ok &= bind(m, "EOS_Platform_Create", Platform_Create, missing);
        ok &= bind(m, "EOS_Platform_Release", Platform_Release, missing);
        ok &= bind(m, "EOS_Platform_Tick", Platform_Tick, missing);
        ok &= bind(m, "EOS_Platform_GetConnectInterface", Platform_GetConnectInterface, missing);
        ok &= bind(m, "EOS_Platform_GetLobbyInterface", Platform_GetLobbyInterface, missing);
        ok &= bind(m, "EOS_Platform_GetP2PInterface", Platform_GetP2PInterface, missing);
        ok &= bind(m, "EOS_Connect_CreateDeviceId", Connect_CreateDeviceId, missing);
        ok &= bind(m, "EOS_Connect_Login", Connect_Login, missing);
        ok &= bind(m, "EOS_Connect_CreateUser", Connect_CreateUser, missing);
        ok &= bind(m, "EOS_Connect_AddNotifyAuthExpiration", Connect_AddNotifyAuthExpiration, missing);
        ok &= bind(m, "EOS_Connect_RemoveNotifyAuthExpiration", Connect_RemoveNotifyAuthExpiration, missing);
        ok &= bind(m, "EOS_Lobby_CreateLobby", Lobby_CreateLobby, missing);
        ok &= bind(m, "EOS_Lobby_JoinLobby", Lobby_JoinLobby, missing);
        ok &= bind(m, "EOS_Lobby_LeaveLobby", Lobby_LeaveLobby, missing);
        ok &= bind(m, "EOS_Lobby_DestroyLobby", Lobby_DestroyLobby, missing);
        ok &= bind(m, "EOS_Lobby_UpdateLobbyModification", Lobby_UpdateLobbyModification, missing);
        ok &= bind(m, "EOS_Lobby_UpdateLobby", Lobby_UpdateLobby, missing);
        ok &= bind(m, "EOS_LobbyModification_AddAttribute", LobbyModification_AddAttribute, missing);
        LobbyModification_SetMaxMembers = reinterpret_cast<decltype(LobbyModification_SetMaxMembers)>(
            GetProcAddress(m, "EOS_LobbyModification_SetMaxMembers"));
        ok &= bind(m, "EOS_LobbyModification_Release", LobbyModification_Release, missing);
        ok &= bind(m, "EOS_Lobby_CreateLobbySearch", Lobby_CreateLobbySearch, missing);
        ok &= bind(m, "EOS_LobbySearch_SetParameter", LobbySearch_SetParameter, missing);
        ok &= bind(m, "EOS_LobbySearch_SetTargetUserId", LobbySearch_SetTargetUserId, missing);
        ok &= bind(m, "EOS_LobbySearch_Find", LobbySearch_Find, missing);
        ok &= bind(m, "EOS_LobbySearch_GetSearchResultCount", LobbySearch_GetSearchResultCount, missing);
        ok &= bind(m, "EOS_LobbySearch_CopySearchResultByIndex", LobbySearch_CopySearchResultByIndex, missing);
        ok &= bind(m, "EOS_LobbySearch_Release", LobbySearch_Release, missing);
        ok &= bind(m, "EOS_Lobby_CopyLobbyDetailsHandle", Lobby_CopyLobbyDetailsHandle, missing);
        ok &= bind(m, "EOS_LobbyDetails_GetLobbyOwner", LobbyDetails_GetLobbyOwner, missing);
        ok &= bind(m, "EOS_LobbyDetails_GetMemberCount", LobbyDetails_GetMemberCount, missing);
        ok &= bind(m, "EOS_LobbyDetails_GetMemberByIndex", LobbyDetails_GetMemberByIndex, missing);
        ok &= bind(m, "EOS_LobbyDetails_CopyInfo", LobbyDetails_CopyInfo, missing);
        ok &= bind(m, "EOS_LobbyDetails_Info_Release", LobbyDetails_Info_Release, missing);
        ok &= bind(m, "EOS_LobbyDetails_CopyAttributeByKey", LobbyDetails_CopyAttributeByKey, missing);
        ok &= bind(m, "EOS_Lobby_Attribute_Release", Lobby_Attribute_Release, missing);
        ok &= bind(m, "EOS_LobbyDetails_Release", LobbyDetails_Release, missing);
        ok &= bind(m, "EOS_Lobby_AddNotifyLobbyUpdateReceived", Lobby_AddNotifyLobbyUpdateReceived, missing);
        ok &= bind(m, "EOS_Lobby_RemoveNotifyLobbyUpdateReceived", Lobby_RemoveNotifyLobbyUpdateReceived, missing);
        ok &=
            bind(m, "EOS_Lobby_AddNotifyLobbyMemberUpdateReceived", Lobby_AddNotifyLobbyMemberUpdateReceived, missing);
        ok &= bind(m, "EOS_Lobby_RemoveNotifyLobbyMemberUpdateReceived", Lobby_RemoveNotifyLobbyMemberUpdateReceived,
                   missing);
        ok &=
            bind(m, "EOS_Lobby_AddNotifyLobbyMemberStatusReceived", Lobby_AddNotifyLobbyMemberStatusReceived, missing);
        ok &= bind(m, "EOS_Lobby_RemoveNotifyLobbyMemberStatusReceived", Lobby_RemoveNotifyLobbyMemberStatusReceived,
                   missing);
        ok &= bind(m, "EOS_P2P_SetPacketQueueSize", P2P_SetPacketQueueSize, missing);
        ok &= bind(m, "EOS_P2P_SetRelayControl", P2P_SetRelayControl, missing);
        ok &= bind(m, "EOS_P2P_SendPacket", P2P_SendPacket, missing);
        ok &= bind(m, "EOS_P2P_ReceivePacket", P2P_ReceivePacket, missing);
        ok &= bind(m, "EOS_P2P_AcceptConnection", P2P_AcceptConnection, missing);
        ok &= bind(m, "EOS_P2P_CloseConnection", P2P_CloseConnection, missing);
        ok &= bind(m, "EOS_P2P_CloseConnections", P2P_CloseConnections, missing);
        ok &= bind(m, "EOS_P2P_AddNotifyPeerConnectionRequest", P2P_AddNotifyPeerConnectionRequest, missing);
        ok &= bind(m, "EOS_P2P_RemoveNotifyPeerConnectionRequest", P2P_RemoveNotifyPeerConnectionRequest, missing);
        ok &= bind(m, "EOS_P2P_AddNotifyPeerConnectionEstablished", P2P_AddNotifyPeerConnectionEstablished, missing);
        ok &= bind(m, "EOS_P2P_RemoveNotifyPeerConnectionEstablished", P2P_RemoveNotifyPeerConnectionEstablished,
                   missing);
        ok &= bind(m, "EOS_P2P_AddNotifyPeerConnectionInterrupted", P2P_AddNotifyPeerConnectionInterrupted, missing);
        ok &= bind(m, "EOS_P2P_RemoveNotifyPeerConnectionInterrupted", P2P_RemoveNotifyPeerConnectionInterrupted,
                   missing);
        ok &= bind(m, "EOS_P2P_AddNotifyPeerConnectionClosed", P2P_AddNotifyPeerConnectionClosed, missing);
        ok &= bind(m, "EOS_P2P_RemoveNotifyPeerConnectionClosed", P2P_RemoveNotifyPeerConnectionClosed, missing);
        ok &= bind(m, "EOS_P2P_AddNotifyIncomingPacketQueueFull", P2P_AddNotifyIncomingPacketQueueFull, missing);
        ok &= bind(m, "EOS_P2P_RemoveNotifyIncomingPacketQueueFull", P2P_RemoveNotifyIncomingPacketQueueFull, missing);
        return ok;
    }
};
} // namespace

const char *state_name(State s)
{
    switch (s)
    {
    case State::off:
        return "off";
    case State::initializing:
        return "initializing";
    case State::logging_in:
        return "logging_in";
    case State::ready:
        return "ready";
    case State::creating:
        return "creating_lobby";
    case State::hosting:
        return "hosting";
    case State::searching:
        return "searching";
    case State::joining:
        return "joining";
    case State::joined:
        return "joined";
    case State::failed:
        return "failed";
    }
    return "?";
}

bool normalize_join_code(std::string_view raw, std::string &out)
{
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
        raw.remove_prefix(1);
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
        raw.remove_suffix(1);
    if (raw.size() != CODE_LEN)
        return false;
    std::string tmp;
    tmp.reserve(CODE_LEN);
    bool hasDigit = false;
    for (unsigned char c : raw)
    {
        char up = static_cast<char>(c >= 'a' && c <= 'z' ? c - 32 : c);
        if (std::strchr(CODE_ALPHABET, up) == nullptr)
            return false;
        if (up >= '2' && up <= '9')
            hasDigit = true;
        tmp.push_back(up);
    }
    if (!hasDigit)
        return false;
    out = std::move(tmp);
    return true;
}

std::string generate_join_code()
{
    uint8_t rnd[8] = {};
    if (BCryptGenRandom(nullptr, rnd, sizeof(rnd), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
    {
        uint64_t x = GetTickCount64() ^ (static_cast<uint64_t>(GetCurrentProcessId()) << 16);
        std::memcpy(rnd, &x, sizeof(rnd));
    }
    const size_t alphaLen = std::strlen(CODE_ALPHABET);
    std::string code(CODE_LEN, '2');
    bool hasDigit = false;
    for (size_t i = 0; i < CODE_LEN; ++i)
    {
        char ch = CODE_ALPHABET[rnd[i] % alphaLen];
        if (ch >= '2' && ch <= '9')
            hasDigit = true;
        code[i] = ch;
    }
    if (!hasDigit)
    {
        // Guarantee at least one digit (2-9) so generated codes never collide with 6-letter keywords
        code[rnd[6] % CODE_LEN] = static_cast<char>('2' + (rnd[7] % 8));
    }
    return code;
}

bool normalize_puid(std::string_view raw, std::string &out)
{
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
        raw.remove_prefix(1);
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
        raw.remove_suffix(1);
    if (raw.size() != 32)
        return false;
    std::string tmp;
    tmp.reserve(32);
    for (unsigned char c : raw)
    {
        if (c >= '0' && c <= '9')
            tmp.push_back(static_cast<char>(c));
        else if (c >= 'a' && c <= 'f')
            tmp.push_back(static_cast<char>(c));
        else if (c >= 'A' && c <= 'F')
            tmp.push_back(static_cast<char>(c + 32));
        else
            return false;
    }
    out = std::move(tmp);
    return true;
}

std::string clamp_utf8_display_name(std::string_view raw, size_t max_bytes)
{
    if (max_bytes == 0)
        return "Stalker";
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
        raw.remove_prefix(1);
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
        raw.remove_suffix(1);
    if (raw.empty())
        return "Stalker";
    if (raw.size() <= max_bytes)
        return std::string(raw);
    size_t len = max_bytes;
    while (len > 0 && (static_cast<unsigned char>(raw[len]) & 0xC0u) == 0x80u)
        --len;
    if (len == 0)
        return "Stalker";
    return std::string(raw.substr(0, len));
}

Creds resolve_creds(const std::wstring &ini_primary, const std::wstring &ini_secondary)
{
    Creds c;
#ifdef NOLA_EOS_PRODUCT_ID
    c.product_id = NOLA_EOS_PRODUCT_ID;
#endif
#ifdef NOLA_EOS_SANDBOX_ID
    c.sandbox_id = NOLA_EOS_SANDBOX_ID;
#endif
#ifdef NOLA_EOS_DEPLOYMENT_ID
    c.deployment_id = NOLA_EOS_DEPLOYMENT_ID;
#endif
#ifdef NOLA_EOS_CLIENT_ID
    c.client_id = NOLA_EOS_CLIENT_ID;
#endif
#ifdef NOLA_EOS_CLIENT_SECRET
    c.client_secret = NOLA_EOS_CLIENT_SECRET;
#endif
    parse_eos_ini(ini_secondary, c);
    parse_eos_ini(ini_primary, c);
    auto env_or = [&](const char *k, std::string &dst) {
        std::string v = get_env_u8(k);
        if (!v.empty())
            dst = std::move(v);
    };
    env_or("NOLA_EOS_PRODUCT_ID", c.product_id);
    env_or("NOLA_EOS_SANDBOX_ID", c.sandbox_id);
    env_or("NOLA_EOS_DEPLOYMENT_ID", c.deployment_id);
    env_or("NOLA_EOS_CLIENT_ID", c.client_id);
    env_or("NOLA_EOS_CLIENT_SECRET", c.client_secret);
    std::string da = get_env_u8("NOLA_EOS_DEV_AUTH");
    if (!da.empty())
    {
        c.dev_auth = true;
        size_t comma = da.find(',');
        if (comma != std::string::npos)
        {
            c.dev_auth_host = da.substr(0, comma);
            c.dev_auth_id = da.substr(comma + 1);
        }
        else
            c.dev_auth_host = da;
    }
    env_or("NOLA_EOS_DEV_AUTH_ID", c.dev_auth_id);
    return c;
}

uint64_t hash_lobby_id(std::string_view lobby_id)
{
    if (lobby_id.empty())
        return 0;
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : lobby_id)
    {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h ? h : 1ULL;
}

struct Link::Impl
{
    struct MemberSock
    {
        SOCKET s = INVALID_SOCKET;
        int port = 0;
        EOS_ProductUserId handle = nullptr;
        double close_at = 0;
        bool established = false;
        double last_probe = -1e9;
    };

    struct ScanCtx;

    struct PeerQuery
    {
        std::string puid;
        std::string alias;
        EOS_HLobbySearch search = nullptr;
        bool in_flight = false;
        bool is_code_probe = false;
        std::string code;
        double started_at = 0;
        // Set by stop() while the SDK may still deliver the completion callback: the callback then only retires the
        // query and touches nothing else. `ctx` is the callback's ClientData, freed by whichever of the callback or
        // stop() runs last.
        bool dead = false;
        ScanCtx *ctx = nullptr;
    };

    struct ScanCtx
    {
        Impl *self;
        PeerQuery *pq;
    };

    Config cfg;
    LogFn log;
    EventFn on_ev;
    EosApi api;
    s2r::sock::WsaScope wsa;

    EOS_HPlatform platform = nullptr;
    EOS_HConnect connect = nullptr;
    EOS_HLobby lobby = nullptr;
    EOS_HP2P p2p = nullptr;
    EOS_P2P_SocketId sock_id{EOS_P2P_SOCKETID_API_LATEST, "NOLA2"};

    EOS_NotificationId nid_auth = EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId nid_lob_upd = EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId nid_mem_upd = EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId nid_mem_stat = EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId nid_p2p_req = EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId nid_p2p_est = EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId nid_p2p_int = EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId nid_p2p_cls = EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId nid_q_full = EOS_INVALID_NOTIFICATIONID;

    std::atomic<bool> alive{false};
    std::atomic<bool> ready_flag{false};
    std::atomic<bool> hosting_flag{false};
    std::atomic<bool> multi_flag{false};
    std::atomic<State> st{State::off};
    std::atomic<int> relay_port{0};

    SOCKET main_sock = INVALID_SOCKET;
    int main_port = 0;
    std::string self_puid_str;
    EOS_ProductUserId self_uid = nullptr;
    std::string wire_ver;
    int wire_chk = 1;

    std::string lobby_str;
    std::string join_code_str;
    HostOpts hopt;
    std::vector<std::string> cur_mem;
    std::string primary_peer;
    std::map<std::string, MemberSock> socks;

    double start_t = 0;
    double login_wait_t = 0;
    bool create_dev_id_sent = false;
    bool login_sent = false;
    bool create_lobby_sent = false;
    bool join_in_flight = false;
    bool lobby_update_pending = false;

    std::string target_code;
    std::string target_puid;
    EOS_HLobbySearch active_join_search = nullptr;
    std::string joining_expected_host;
    std::string joining_code;

    // Paced scan queue (`nola peer scan eos` -> max 8 PUIDs, <= 2 concurrent, 3s TTL)
    std::deque<PeerQuery> scan_queue;
    std::vector<std::unique_ptr<PeerQuery>> scan_active;
    std::map<std::string, EosPeerSnap> snap_cache;

    uint64_t tx_pkts = 0, tx_bytes = 0, rx_pkts = 0, rx_bytes = 0, send_err = 0, q_full_warns = 0, foreign_drop = 0;
    uint64_t oversize_drop = 0;
    EOS_EResult last_err = EOS_EResult::EOS_Success;
    s2r::sock::WarnThrottle warn_throttle{5.0};

    mutable std::mutex state_mu;

    void emit_log(uint8_t lv, const std::string &m)
    {
        if (log)
            log(lv, m);
    }
    void say(const std::string &m)
    {
        emit_log(1, m);
    }
    void warn(const char *k, const std::string &m)
    {
        if (warn_throttle.allow(k))
            emit_log(2, m);
    }
    void emit_ev(steam::Event e)
    {
        if (on_ev)
            on_ev(e);
    }

    const char *res_str(EOS_EResult r) const
    {
        return api.EResult_ToString ? api.EResult_ToString(r) : "?";
    }

    std::string puid_to_str(EOS_ProductUserId u) const
    {
        if (!u || !api.ProductUserId_IsValid || api.ProductUserId_IsValid(u) != EOS_TRUE)
            return {};
        char buf[64] = {};
        int32_t len = sizeof(buf);
        if (api.ProductUserId_ToString(u, buf, &len) != EOS_EResult::EOS_Success)
            return {};
        std::string norm;
        if (normalize_puid(buf, norm))
            return norm;
        return std::string(buf);
    }

    EOS_ProductUserId str_to_puid(const std::string &s) const
    {
        if (s.empty() || !api.ProductUserId_FromString)
            return nullptr;
        return api.ProductUserId_FromString(s.c_str());
    }

    std::string read_lobby_attr(EOS_HLobbyDetails det, const char *key) const
    {
        if (!det || !key)
            return {};
        EOS_LobbyDetails_CopyAttributeByKeyOptions opt{EOS_LOBBYDETAILS_COPYATTRIBUTEBYKEY_API_LATEST, key};
        EOS_Lobby_Attribute *attr = nullptr;
        if (api.LobbyDetails_CopyAttributeByKey(det, &opt, &attr) != EOS_EResult::EOS_Success || !attr)
            return {};
        std::string val;
        if (attr->Data && attr->Data->ValueType == EOS_EAttributeType::EOS_AT_STRING && attr->Data->Value.AsUtf8)
            val = attr->Data->Value.AsUtf8;
        api.Lobby_Attribute_Release(attr);
        return val;
    }

    void close_member_sock_now(const std::string &puid)
    {
        auto it = socks.find(puid);
        if (it == socks.end())
            return;
        if (p2p && self_uid && it->second.handle)
        {
            EOS_P2P_CloseConnectionOptions opt{EOS_P2P_CLOSECONNECTION_API_LATEST, self_uid, it->second.handle,
                                               &sock_id};
            api.P2P_CloseConnection(p2p, &opt);
        }
        if (it->second.s != INVALID_SOCKET)
            closesocket(it->second.s);
        say(fmt("eos.member_sock act=close puid=%s port=%d", puid.c_str(), it->second.port));
        socks.erase(it);
    }

    void close_all_member_socks()
    {
        for (auto it = socks.begin(); it != socks.end();)
        {
            if (it->second.s != INVALID_SOCKET)
                closesocket(it->second.s);
            it = socks.erase(it);
        }
        primary_peer.clear();
        cur_mem.clear();
    }

    void ensure_member_sock(const std::string &puid, EOS_ProductUserId handle)
    {
        if (puid.empty() || puid == self_puid_str)
            return;
        if (p2p && self_uid && handle)
        {
            EOS_P2P_AcceptConnectionOptions opt{EOS_P2P_ACCEPTCONNECTION_API_LATEST, self_uid, handle, &sock_id};
            api.P2P_AcceptConnection(p2p, &opt);
        }
        auto it = socks.find(puid);
        if (it != socks.end())
        {
            it->second.close_at = 0;
            if (handle)
                it->second.handle = handle;
            return;
        }
        MemberSock ms;
        ms.handle = handle ? handle : str_to_puid(puid);
        std::string err;
        if (!open_loop_sock(ms.s, ms.port, err))
        {
            warn("esock", "eos.err act=member_sock err=" + lf_quote(err));
            return;
        }
        say(fmt("eos.member_sock act=open puid=%s port=%d relay_port=%d", puid.c_str(), ms.port, relay_port.load()));
        std::lock_guard<std::mutex> g(state_mu);
        socks[puid] = ms;
    }

    void schedule_linger_or_close(const std::string &puid, double now)
    {
        std::lock_guard<std::mutex> g(state_mu);
        auto it = socks.find(puid);
        if (it != socks.end() && it->second.close_at == 0)
            it->second.close_at = now + cfg.linger_s;
    }

    static void NOLA_EOS_CALL cb_create_dev(const EOS_Connect_CreateDeviceIdCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_create_dev(d);
    }
    static void NOLA_EOS_CALL cb_login(const EOS_Connect_LoginCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_login(d);
    }
    static void NOLA_EOS_CALL cb_create_user(const EOS_Connect_CreateUserCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_create_user(d);
    }
    static void NOLA_EOS_CALL cb_auth_exp(const EOS_Connect_AuthExpirationCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_auth_exp(d);
    }
    static void NOLA_EOS_CALL cb_lobby_created(const EOS_Lobby_CreateLobbyCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_lobby_created(d);
    }
    static void NOLA_EOS_CALL cb_lobby_updated(const EOS_Lobby_UpdateLobbyCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_lobby_updated(d);
    }
    static void NOLA_EOS_CALL cb_lobby_joined(const EOS_Lobby_JoinLobbyCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_lobby_joined(d);
    }
    static void NOLA_EOS_CALL cb_search_join(const EOS_LobbySearch_FindCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_search_join(d);
    }
    static void NOLA_EOS_CALL cb_mem_stat(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_mem_stat(d);
    }
    static void NOLA_EOS_CALL cb_lob_upd(const EOS_Lobby_LobbyUpdateReceivedCallbackInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_lob_upd(d);
    }
    static void NOLA_EOS_CALL cb_mem_upd(const EOS_Lobby_LobbyMemberUpdateReceivedCallbackInfo *)
    {
    }
    static void NOLA_EOS_CALL cb_p2p_req(const EOS_P2P_OnIncomingConnectionRequestInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_p2p_req(d);
    }
    static void NOLA_EOS_CALL cb_p2p_est(const EOS_P2P_OnPeerConnectionEstablishedInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_p2p_est(d);
    }
    static void NOLA_EOS_CALL cb_p2p_int(const EOS_P2P_OnPeerConnectionInterruptedInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_p2p_int(d);
    }
    static void NOLA_EOS_CALL cb_p2p_cls(const EOS_P2P_OnRemoteConnectionClosedInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_p2p_cls(d);
    }
    static void NOLA_EOS_CALL cb_q_full(const EOS_P2P_OnIncomingPacketQueueFullInfo *d)
    {
        if (d && d->ClientData)
            static_cast<Impl *>(d->ClientData)->on_q_full(d);
    }

    void begin_login()
    {
        if (!connect || login_sent)
            return;
        login_sent = true;
        st.store(State::logging_in);
        std::string dn = clamp_utf8_display_name(cfg.display_name, 32);
        EOS_Connect_Credentials creds{};
        creds.ApiVersion = EOS_CONNECT_CREDENTIALS_API_LATEST;
        EOS_Connect_UserLoginInfo uli{};
        uli.ApiVersion = EOS_CONNECT_USERLOGININFO_API_LATEST;
        uli.DisplayName = dn.c_str();
        uli.NsaIdToken = nullptr;
        if (cfg.creds.dev_auth)
        {
            creds.Type = EOS_EExternalCredentialType::EOS_ECT_EPIC;
            creds.Token = nullptr; // In DevAuth tests using offline/fake or DevAuth token
            EOS_Connect_LoginOptions opt{EOS_CONNECT_LOGIN_API_LATEST, &creds, &uli};
            api.Connect_Login(connect, &opt, this, &cb_login);
        }
        else
        {
            creds.Type = EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN;
            creds.Token = nullptr;
            EOS_Connect_LoginOptions opt{EOS_CONNECT_LOGIN_API_LATEST, &creds, &uli};
            api.Connect_Login(connect, &opt, this, &cb_login);
        }
    }

    void on_create_dev(const EOS_Connect_CreateDeviceIdCallbackInfo *d)
    {
        if (d->ResultCode == EOS_EResult::EOS_Success || d->ResultCode == EOS_EResult::EOS_DuplicateNotAllowed)
        {
            say(fmt("eos.device_id ok=1 code=%d(%s)", static_cast<int>(d->ResultCode), res_str(d->ResultCode)));
            begin_login();
            return;
        }
        emit_log(2, fmt("eos.device_id ok=0 code=%d(%s)", static_cast<int>(d->ResultCode), res_str(d->ResultCode)));
        st.store(State::failed);
    }

    void on_login(const EOS_Connect_LoginCallbackInfo *d)
    {
        login_sent = false;
        if (d->ResultCode == EOS_EResult::EOS_InvalidUser && d->ContinuanceToken)
        {
            say("eos.connect act=create_user");
            EOS_Connect_CreateUserOptions opt{EOS_CONNECT_CREATEUSER_API_LATEST, d->ContinuanceToken};
            api.Connect_CreateUser(connect, &opt, this, &cb_create_user);
            return;
        }
        if (d->ResultCode != EOS_EResult::EOS_Success || !d->LocalUserId)
        {
            emit_log(2, fmt("eos.connect ok=0 code=%d(%s)", static_cast<int>(d->ResultCode), res_str(d->ResultCode)));
            st.store(State::failed);
            return;
        }
        finish_login(d->LocalUserId);
    }

    void on_create_user(const EOS_Connect_CreateUserCallbackInfo *d)
    {
        if (d->ResultCode != EOS_EResult::EOS_Success || !d->LocalUserId)
        {
            emit_log(2,
                     fmt("eos.create_user ok=0 code=%d(%s)", static_cast<int>(d->ResultCode), res_str(d->ResultCode)));
            st.store(State::failed);
            return;
        }
        finish_login(d->LocalUserId);
    }

    void finish_login(EOS_ProductUserId uid)
    {
        self_uid = uid;
        {
            std::lock_guard<std::mutex> g(state_mu);
            self_puid_str = puid_to_str(uid);
        }
        if (!ready_flag.exchange(true))
        {
            if (nid_p2p_req == EOS_INVALID_NOTIFICATIONID)
            {
                EOS_P2P_AddNotifyPeerConnectionRequestOptions ro{EOS_P2P_ADDNOTIFYPEERCONNECTIONREQUEST_API_LATEST,
                                                                 self_uid, &sock_id};
                nid_p2p_req = api.P2P_AddNotifyPeerConnectionRequest(p2p, &ro, this, &cb_p2p_req);
            }
            if (nid_p2p_est == EOS_INVALID_NOTIFICATIONID)
            {
                EOS_P2P_AddNotifyPeerConnectionEstablishedOptions eo{
                    EOS_P2P_ADDNOTIFYPEERCONNECTIONESTABLISHED_API_LATEST, self_uid, &sock_id};
                nid_p2p_est = api.P2P_AddNotifyPeerConnectionEstablished(p2p, &eo, this, &cb_p2p_est);
            }
            if (nid_p2p_int == EOS_INVALID_NOTIFICATIONID)
            {
                EOS_P2P_AddNotifyPeerConnectionInterruptedOptions io{
                    EOS_P2P_ADDNOTIFYPEERCONNECTIONINTERRUPTED_API_LATEST, self_uid, &sock_id};
                nid_p2p_int = api.P2P_AddNotifyPeerConnectionInterrupted(p2p, &io, this, &cb_p2p_int);
            }
            if (nid_p2p_cls == EOS_INVALID_NOTIFICATIONID)
            {
                EOS_P2P_AddNotifyPeerConnectionClosedOptions co{EOS_P2P_ADDNOTIFYPEERCONNECTIONCLOSED_API_LATEST,
                                                                self_uid, &sock_id};
                nid_p2p_cls = api.P2P_AddNotifyPeerConnectionClosed(p2p, &co, this, &cb_p2p_cls);
            }
            if (st.load() != State::hosting && st.load() != State::joined)
                st.store(State::ready);
            say(fmt("eos.ready ok=1 puid=%s", self_puid_str.c_str()));
            steam::Event ev;
            ev.kind = steam::Event::Kind::ready;
            ev.name = clamp_utf8_display_name(cfg.display_name, 32);
            ev.why = "EOS";
            emit_ev(ev);
        }
        else
        {
            say(fmt("eos.auth_refresh ok=1 puid=%s", self_puid_str.c_str()));
        }
    }

    void on_auth_exp(const EOS_Connect_AuthExpirationCallbackInfo *)
    {
        say("eos.auth_expiring act=refresh_login");
        login_sent = false;
        begin_login();
    }

    void publish_lobby_attrs()
    {
        if (!lobby || !self_uid || lobby_str.empty())
            return;
        EOS_Lobby_UpdateLobbyModificationOptions mopt{EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST, self_uid,
                                                      lobby_str.c_str()};
        EOS_HLobbyModification mod = nullptr;
        if (api.Lobby_UpdateLobbyModification(lobby, &mopt, &mod) != EOS_EResult::EOS_Success || !mod)
            return;
        auto add_str = [&](const char *k, const std::string &v) {
            EOS_Lobby_AttributeData ad{};
            ad.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
            ad.Key = k;
            ad.ValueType = EOS_EAttributeType::EOS_AT_STRING;
            ad.Value.AsUtf8 = v.c_str();
            EOS_LobbyModification_AddAttributeOptions ao{EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST, &ad,
                                                         EOS_ELobbyAttributeVisibility::EOS_LAV_PUBLIC};
            api.LobbyModification_AddAttribute(mod, &ao);
        };
        add_str(KEY_NOLA, VAL_NOLA);
        add_str(KEY_HOST, self_puid_str);
        add_str(KEY_NAME, clamp_utf8_display_name(cfg.display_name, 32));
        add_str(KEY_CODE, join_code_str);
        if (!wire_ver.empty())
            add_str(KEY_WIRE, wire_ver);
        if (api.LobbyModification_SetMaxMembers)
        {
            EOS_LobbyModification_SetMaxMembersOptions mo{EOS_LOBBYMODIFICATION_SETMAXMEMBERS_API_LATEST,
                                                          static_cast<uint32_t>(std::max(2, hopt.members))};
            api.LobbyModification_SetMaxMembers(mod, &mo);
        }
        EOS_Lobby_UpdateLobbyOptions uo{EOS_LOBBY_UPDATELOBBY_API_LATEST, mod};
        lobby_update_pending = true;
        api.Lobby_UpdateLobby(lobby, &uo, this, &cb_lobby_updated);
        api.LobbyModification_Release(mod);
    }

    void on_lobby_created(const EOS_Lobby_CreateLobbyCallbackInfo *d)
    {
        create_lobby_sent = false;
        if (d->ResultCode != EOS_EResult::EOS_Success || !d->LobbyId || !*d->LobbyId)
        {
            emit_log(2, fmt("eos.host_open ok=0 code=%d(%s)", static_cast<int>(d->ResultCode), res_str(d->ResultCode)));
            hosting_flag.store(false);
            st.store(State::ready);
            return;
        }
        {
            std::lock_guard<std::mutex> g(state_mu);
            lobby_str = d->LobbyId;
        }
        hosting_flag.store(true);
        multi_flag.store(hopt.multi);
        st.store(State::hosting);
        publish_lobby_attrs();
        say(fmt("eos.host_open ok=1 lobby=%s code=%s max=%d multi=%d", lobby_str.c_str(), join_code_str.c_str(),
                hopt.members, hopt.multi ? 1 : 0));
        steam::Event ev;
        ev.kind = steam::Event::Kind::hosting;
        ev.lobby = hash_lobby_id(lobby_str);
        ev.name = clamp_utf8_display_name(cfg.display_name, 32);
        ev.n = 1;
        ev.max = hopt.members;
        ev.why = "EOS:" + join_code_str;
        emit_ev(ev);
    }

    void on_lobby_updated(const EOS_Lobby_UpdateLobbyCallbackInfo *d)
    {
        lobby_update_pending = false;
        if (d->ResultCode != EOS_EResult::EOS_Success)
            warn("lobupd",
                 fmt("eos.lobby_update ok=0 code=%d(%s)", static_cast<int>(d->ResultCode), res_str(d->ResultCode)));
    }

    void sync_lobby_members()
    {
        if (!lobby || !self_uid || lobby_str.empty())
            return;
        EOS_Lobby_CopyLobbyDetailsHandleOptions dopt{EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST, lobby_str.c_str(),
                                                     self_uid};
        EOS_HLobbyDetails det = nullptr;
        if (api.Lobby_CopyLobbyDetailsHandle(lobby, &dopt, &det) != EOS_EResult::EOS_Success || !det)
            return;

        EOS_LobbyDetails_GetMemberCountOptions mc{EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST};
        uint32_t cnt = api.LobbyDetails_GetMemberCount(det, &mc);
        std::vector<std::string> next;
        for (uint32_t i = 0; i < cnt; ++i)
        {
            EOS_LobbyDetails_GetMemberByIndexOptions mi{EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST, i};
            EOS_ProductUserId mb = api.LobbyDetails_GetMemberByIndex(det, &mi);
            std::string ps = puid_to_str(mb);
            if (ps.empty() || ps == self_puid_str)
                continue;
            next.push_back(ps);
            ensure_member_sock(ps, mb);
        }
        EOS_LobbyDetails_GetLobbyOwnerOptions go{EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST};
        EOS_ProductUserId owner = api.LobbyDetails_GetLobbyOwner(det, &go);
        std::string ownerStr = puid_to_str(owner);
        api.LobbyDetails_Release(det);

        const double t = now_s();
        std::vector<std::string> came, gone;
        for (auto &x : next)
            if (std::find(cur_mem.begin(), cur_mem.end(), x) == cur_mem.end())
                came.push_back(x);
        for (auto &x : cur_mem)
            if (std::find(next.begin(), next.end(), x) == next.end())
                gone.push_back(x);
        cur_mem = next;
        if (!multi_flag.load())
        {
            std::lock_guard<std::mutex> g(state_mu);
            if (!hosting_flag.load())
                primary_peer = !ownerStr.empty() ? ownerStr : (cur_mem.empty() ? std::string{} : cur_mem.front());
            else
                primary_peer = cur_mem.empty() ? std::string{} : cur_mem.front();
        }
        for (auto &x : came)
        {
            say(fmt("eos.member_in puid=%s n=%zu max=%d", x.c_str(), cur_mem.size() + 1, hopt.members));
            steam::Event ev;
            ev.kind = steam::Event::Kind::member_in;
            ev.lobby = hash_lobby_id(lobby_str);
            ev.name = x;
            ev.n = static_cast<int>(cur_mem.size() + 1);
            ev.max = hopt.members;
            ev.why = "EOS";
            emit_ev(ev);
        }
        for (auto &x : gone)
        {
            schedule_linger_or_close(x, t);
            say(fmt("eos.member_out puid=%s n=%zu max=%d", x.c_str(), cur_mem.size() + 1, hopt.members));
            steam::Event ev;
            ev.kind = steam::Event::Kind::member_out;
            ev.lobby = hash_lobby_id(lobby_str);
            ev.name = x;
            ev.n = static_cast<int>(cur_mem.size() + 1);
            ev.max = hopt.members;
            ev.why = "EOS";
            emit_ev(ev);
        }
    }

    void on_lob_upd(const EOS_Lobby_LobbyUpdateReceivedCallbackInfo *d)
    {
        if (!d || !d->LobbyId || lobby_str != d->LobbyId)
            return;
        sync_lobby_members();
    }

    void on_mem_stat(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo *d)
    {
        if (!d || !d->LobbyId || lobby_str != d->LobbyId)
            return;
        std::string tp = puid_to_str(d->TargetUserId);
        if (!hosting_flag.load() && !joining_expected_host.empty() && tp == joining_expected_host &&
            (d->CurrentStatus == EOS_ELobbyMemberStatus::EOS_LMS_CLOSED ||
             d->CurrentStatus == EOS_ELobbyMemberStatus::EOS_LMS_LEFT ||
             d->CurrentStatus == EOS_ELobbyMemberStatus::EOS_LMS_DISCONNECTED))
        {
            say(fmt("eos.host_left lobby=%s host=%s status=%d", lobby_str.c_str(), tp.c_str(),
                    static_cast<int>(d->CurrentStatus)));
            std::string oldLob = lobby_str;
            leave_lobby_now("host_left");
            steam::Event ev;
            ev.kind = steam::Event::Kind::host_left;
            ev.lobby = hash_lobby_id(oldLob);
            ev.name = tp;
            ev.why = "EOS";
            emit_ev(ev);
            return;
        }
        sync_lobby_members();
    }

    void on_p2p_req(const EOS_P2P_OnIncomingConnectionRequestInfo *d)
    {
        if (!d || !d->RemoteUserId || !p2p || !self_uid)
            return;
        std::string rp = puid_to_str(d->RemoteUserId);
        EOS_P2P_AcceptConnectionOptions opt{EOS_P2P_ACCEPTCONNECTION_API_LATEST, self_uid, d->RemoteUserId, &sock_id};
        api.P2P_AcceptConnection(p2p, &opt);
        say(fmt("eos.p2p_req_accept peer=%s", rp.c_str()));
    }

    void on_p2p_est(const EOS_P2P_OnPeerConnectionEstablishedInfo *d)
    {
        if (!d || !d->RemoteUserId)
            return;
        std::string rp = puid_to_str(d->RemoteUserId);
        std::lock_guard<std::mutex> g(state_mu);
        auto it = socks.find(rp);
        if (it != socks.end())
            it->second.established = true;
        say(fmt("eos.p2p_established peer=%s conn_type=%d net_type=%d", rp.c_str(), d->ConnectionType, d->NetworkType));
    }

    void on_p2p_int(const EOS_P2P_OnPeerConnectionInterruptedInfo *d)
    {
        if (!d || !d->RemoteUserId)
            return;
        std::string rp = puid_to_str(d->RemoteUserId);
        std::lock_guard<std::mutex> g(state_mu);
        auto it = socks.find(rp);
        if (it != socks.end())
            it->second.established = false;
        say(fmt("eos.p2p_interrupted peer=%s", rp.c_str()));
    }

    void on_p2p_cls(const EOS_P2P_OnRemoteConnectionClosedInfo *d)
    {
        if (!d || !d->RemoteUserId)
            return;
        std::string rp = puid_to_str(d->RemoteUserId);
        std::lock_guard<std::mutex> g(state_mu);
        auto it = socks.find(rp);
        if (it != socks.end())
            it->second.established = false;
        say(fmt("eos.p2p_closed peer=%s reason=%d", rp.c_str(), d->Reason));
    }

    void on_q_full(const EOS_P2P_OnIncomingPacketQueueFullInfo *d)
    {
        if (!d)
            return;
        ++q_full_warns;
        warn("qfull", fmt("eos.queue_full max_b=%llu cur_b=%llu pkt_b=%u ch=%u",
                          static_cast<unsigned long long>(d->PacketQueueMaxSizeBytes),
                          static_cast<unsigned long long>(d->PacketQueueCurrentSizeBytes), d->OverflowPacketSizeBytes,
                          static_cast<unsigned>(d->OverflowPacketChannel)));
    }

    void fail_join(int code, const std::string &why, bool wireMismatch = false)
    {
        join_in_flight = false;
        st.store(State::ready);
        emit_log(2, fmt("eos.join_fail ok=0 code=%d why=%s", code, lf_quote(why).c_str()));
        steam::Event ev;
        ev.kind = wireMismatch ? steam::Event::Kind::wire_mismatch : steam::Event::Kind::join_fail;
        ev.code = code;
        ev.why = wireMismatch ? why : ("EOS:" + why);
        emit_ev(ev);
    }

    void on_search_join(const EOS_LobbySearch_FindCallbackInfo *d)
    {
        EOS_HLobbySearch sr = active_join_search;
        active_join_search = nullptr;
        if (!sr)
        {
            join_in_flight = false;
            return;
        }
        if (d->ResultCode != EOS_EResult::EOS_Success)
        {
            api.LobbySearch_Release(sr);
            fail_join(steam::ENTER_ERROR, res_str(d->ResultCode));
            return;
        }
        EOS_LobbySearch_GetSearchResultCountOptions co{EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST};
        uint32_t cnt = api.LobbySearch_GetSearchResultCount(sr, &co);
        EOS_HLobbyDetails picked = nullptr;
        std::string hostPuid, hostName, lobCode, lobWire;
        int maxMem = 2, curMemCnt = 1;
        bool fullSeen = false;
        bool wireBad = false;

        for (uint32_t i = 0; i < cnt; ++i)
        {
            EOS_LobbySearch_CopySearchResultByIndexOptions ro{EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST, i};
            EOS_HLobbyDetails det = nullptr;
            if (api.LobbySearch_CopySearchResultByIndex(sr, &ro, &det) != EOS_EResult::EOS_Success || !det)
                continue;
            std::string nv = read_lobby_attr(det, KEY_NOLA);
            EOS_LobbyDetails_GetLobbyOwnerOptions go{EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST};
            EOS_ProductUserId owner = api.LobbyDetails_GetLobbyOwner(det, &go);
            std::string ownerStr = puid_to_str(owner);
            if (nv != VAL_NOLA || ownerStr.empty() || ownerStr == self_puid_str)
            {
                api.LobbyDetails_Release(det);
                continue;
            }
            EOS_LobbyDetails_Info *info = nullptr;
            EOS_LobbyDetails_CopyInfoOptions io{EOS_LOBBYDETAILS_COPYINFO_API_LATEST};
            if (api.LobbyDetails_CopyInfo(det, &io, &info) == EOS_EResult::EOS_Success && info)
            {
                maxMem = static_cast<int>(info->MaxMembers);
                uint32_t avail = info->AvailableSlots;
                curMemCnt = std::max(1, maxMem - static_cast<int>(avail));
                api.LobbyDetails_Info_Release(info);
                if (avail == 0)
                {
                    fullSeen = true;
                    api.LobbyDetails_Release(det);
                    continue;
                }
            }
            lobWire = read_lobby_attr(det, KEY_WIRE);
            if (wire_chk == 1 && !wire_ver.empty() && lobWire != wire_ver)
            {
                wireBad = true;
                api.LobbyDetails_Release(det);
                continue;
            }
            hostPuid = read_lobby_attr(det, KEY_HOST);
            if (hostPuid.empty())
                hostPuid = ownerStr;
            hostName = read_lobby_attr(det, KEY_NAME);
            lobCode = read_lobby_attr(det, KEY_CODE);
            picked = det;
            break;
        }
        api.LobbySearch_Release(sr);

        if (!picked)
        {
            if (wireBad)
                fail_join(steam::ENTER_WIRE_MISMATCH, "NOLA version mismatch! Cannot join peer", true);
            else if (fullSeen)
                fail_join(steam::ENTER_FULL, "host full");
            else
                fail_join(steam::ENTER_DOESNT_EXIST, "lobby code not found");
            return;
        }

        joining_expected_host = hostPuid;
        joining_code = !lobCode.empty() ? lobCode : target_code;
        st.store(State::joining);
        EOS_Lobby_JoinLobbyOptions jo{EOS_LOBBY_JOINLOBBY_API_LATEST_NOEXPORT, picked, self_uid, EOS_FALSE, nullptr};
        api.Lobby_JoinLobby(lobby, &jo, this, &cb_lobby_joined);
        api.LobbyDetails_Release(picked);
        say(fmt("eos.join_start host=%s code=%s n=%d max=%d", hostPuid.c_str(), joining_code.c_str(), curMemCnt,
                maxMem));
    }
    static constexpr int32_t EOS_LOBBY_JOINLOBBY_API_LATEST_NOEXPORT = EOS_LOBBY_JOINLOBBY_API_3;

    void on_lobby_joined(const EOS_Lobby_JoinLobbyCallbackInfo *d)
    {
        join_in_flight = false;
        if (d->ResultCode != EOS_EResult::EOS_Success || !d->LobbyId || !*d->LobbyId)
        {
            fail_join(d->ResultCode == EOS_EResult::EOS_LimitExceeded ? steam::ENTER_FULL : steam::ENTER_ERROR,
                      res_str(d->ResultCode));
            return;
        }
        // Verify KEY_WIRE again post-join using LobbyDetails handle
        EOS_Lobby_CopyLobbyDetailsHandleOptions dopt{EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST, d->LobbyId, self_uid};
        EOS_HLobbyDetails det = nullptr;
        std::string hostPuid = joining_expected_host;
        std::string hostName;
        int n = 2, mx = 2;
        if (api.Lobby_CopyLobbyDetailsHandle(lobby, &dopt, &det) == EOS_EResult::EOS_Success && det)
        {
            if (wire_chk == 1 && !wire_ver.empty())
            {
                std::string pw = read_lobby_attr(det, KEY_WIRE);
                if (pw != wire_ver)
                {
                    api.LobbyDetails_Release(det);
                    EOS_Lobby_LeaveLobbyOptions lo{EOS_LOBBY_LEAVELOBBY_API_LATEST, self_uid, d->LobbyId};
                    api.Lobby_LeaveLobby(lobby, &lo, nullptr, nullptr);
                    fail_join(steam::ENTER_WIRE_MISMATCH, "NOLA version mismatch! Cannot join peer", true);
                    return;
                }
            }
            hostName = read_lobby_attr(det, KEY_NAME);
            std::string hAttr = read_lobby_attr(det, KEY_HOST);
            if (!hAttr.empty())
                hostPuid = hAttr;
            EOS_LobbyDetails_GetMemberCountOptions mc{EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST};
            n = static_cast<int>(api.LobbyDetails_GetMemberCount(det, &mc));
            EOS_LobbyDetails_Info *info = nullptr;
            EOS_LobbyDetails_CopyInfoOptions io{EOS_LOBBYDETAILS_COPYINFO_API_LATEST};
            if (api.LobbyDetails_CopyInfo(det, &io, &info) == EOS_EResult::EOS_Success && info)
            {
                mx = static_cast<int>(info->MaxMembers);
                api.LobbyDetails_Info_Release(info);
            }
            api.LobbyDetails_Release(det);
        }

        {
            std::lock_guard<std::mutex> g(state_mu);
            lobby_str = d->LobbyId;
            join_code_str = joining_code;
        }
        hosting_flag.store(false);
        st.store(State::joined);
        sync_lobby_members();
        say(fmt("eos.join_ok ok=1 lobby=%s code=%s host=%s n=%d max=%d", lobby_str.c_str(), join_code_str.c_str(),
                hostPuid.c_str(), n, mx));

        steam::Event ev;
        ev.kind = steam::Event::Kind::joined;
        ev.lobby = hash_lobby_id(lobby_str);
        ev.name = !hostName.empty() ? hostName : hostPuid;
        ev.n = n;
        ev.max = mx;
        ev.host_ready = true;
        ev.why = "EOS:" + hostPuid;
        emit_ev(ev);
    }

    static void NOLA_EOS_CALL cb_scan_one(const EOS_LobbySearch_FindCallbackInfo *d)
    {
        if (!d || !d->ClientData)
            return;
        auto *ctx = static_cast<ScanCtx *>(d->ClientData);
        Impl *self = ctx->self;
        const PeerQuery *key = ctx->pq;
        delete ctx;
        // `key` is only compared, never dereferenced, until it is found among the live queries: stop() may have
        // freed it already.
        auto it = std::find_if(self->scan_active.begin(), self->scan_active.end(),
                               [key](const std::unique_ptr<PeerQuery> &p) { return p.get() == key; });
        if (it == self->scan_active.end())
            return;
        std::unique_ptr<PeerQuery> pq = std::move(*it);
        self->scan_active.erase(it);
        pq->ctx = nullptr;
        if (pq->dead)
            return;
        self->finish_scan_query(*pq, d->ResultCode);
    }

    void finish_scan_query(PeerQuery &pq, EOS_EResult rc)
    {
        EosPeerSnap snap;
        snap.puid = pq.puid;
        snap.alias = pq.alias;
        snap.updated_s = now_s();
        if (rc == EOS_EResult::EOS_Success && pq.search)
        {
            EOS_LobbySearch_GetSearchResultCountOptions co{EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST};
            uint32_t cnt = api.LobbySearch_GetSearchResultCount(pq.search, &co);
            for (uint32_t i = 0; i < cnt; ++i)
            {
                EOS_LobbySearch_CopySearchResultByIndexOptions ro{EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST,
                                                                  i};
                EOS_HLobbyDetails det = nullptr;
                if (api.LobbySearch_CopySearchResultByIndex(pq.search, &ro, &det) != EOS_EResult::EOS_Success || !det)
                    continue;
                if (read_lobby_attr(det, KEY_NOLA) == VAL_NOLA)
                {
                    EOS_LobbyDetails_GetLobbyOwnerOptions go{EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST};
                    EOS_ProductUserId owner = api.LobbyDetails_GetLobbyOwner(det, &go);
                    std::string ownerStr = puid_to_str(owner);
                    if (ownerStr != self_puid_str)
                    {
                        snap.in_lobby = true;
                        snap.hosting = true;
                        snap.host_name = read_lobby_attr(det, KEY_NAME);
                        snap.join_code = read_lobby_attr(det, KEY_CODE);
                        EOS_LobbyDetails_Info *info = nullptr;
                        EOS_LobbyDetails_CopyInfoOptions io{EOS_LOBBYDETAILS_COPYINFO_API_LATEST};
                        if (api.LobbyDetails_CopyInfo(det, &io, &info) == EOS_EResult::EOS_Success && info)
                        {
                            snap.lobby_id = info->LobbyId ? info->LobbyId : "";
                            snap.max_members = static_cast<int>(info->MaxMembers);
                            snap.members = std::max(1, snap.max_members - static_cast<int>(info->AvailableSlots));
                            api.LobbyDetails_Info_Release(info);
                        }
                        if (snap.puid.empty())
                            snap.puid = ownerStr;
                        api.LobbyDetails_Release(det);
                        break;
                    }
                }
                api.LobbyDetails_Release(det);
            }
        }
        if (pq.search)
        {
            api.LobbySearch_Release(pq.search);
            pq.search = nullptr;
        }
        std::string key = !snap.puid.empty() ? snap.puid : ("code:" + pq.code);
        {
            std::lock_guard<std::mutex> g(state_mu);
            snap_cache[key] = snap;
        }
        say(fmt("eos.scan_hit key=%s in_lobby=%d code=%s", key.c_str(), snap.in_lobby ? 1 : 0, snap.join_code.c_str()));
    }

    void pump_scans(double t)
    {
        if (!lobby || !self_uid)
            return;
        while (scan_active.size() < 2 && !scan_queue.empty())
        {
            PeerQuery pq = std::move(scan_queue.front());
            scan_queue.pop_front();
            // 3.0 s TTL cache skip
            {
                std::string cacheKey = pq.is_code_probe ? ("code:" + pq.code) : pq.puid;
                std::lock_guard<std::mutex> g(state_mu);
                auto it = snap_cache.find(cacheKey);
                if (it != snap_cache.end() && t - it->second.updated_s < 3.0)
                    continue;
            }
            EOS_Lobby_CreateLobbySearchOptions so{EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST, 5};
            EOS_HLobbySearch sr = nullptr;
            if (api.Lobby_CreateLobbySearch(lobby, &so, &sr) != EOS_EResult::EOS_Success || !sr)
                continue;
            if (pq.is_code_probe)
            {
                std::string bucket = std::string("NOLA2:") + pq.code;
                EOS_Lobby_AttributeData ad{};
                ad.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
                ad.Key = "bucket";
                ad.ValueType = EOS_EAttributeType::EOS_AT_STRING;
                ad.Value.AsUtf8 = bucket.c_str();
                EOS_LobbySearch_SetParameterOptions po{EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST, &ad,
                                                       EOS_EComparisonOp::EOS_CO_EQUAL};
                api.LobbySearch_SetParameter(sr, &po);
            }
            else
            {
                // Mutual exclusion: SetTargetUserId MUST be set alone (no SetParameter / SetLobbyId!)
                EOS_ProductUserId target = str_to_puid(pq.puid);
                if (!target)
                {
                    api.LobbySearch_Release(sr);
                    continue;
                }
                EOS_LobbySearch_SetTargetUserIdOptions to{EOS_LOBBYSEARCH_SETTARGETUSERID_API_LATEST, target};
                api.LobbySearch_SetTargetUserId(sr, &to);
            }
            auto owned = std::make_unique<PeerQuery>(std::move(pq));
            PeerQuery *pqHeap = owned.get();
            pqHeap->search = sr;
            pqHeap->in_flight = true;
            pqHeap->started_at = t;
            auto *ctx = new ScanCtx{this, pqHeap};
            pqHeap->ctx = ctx;
            scan_active.push_back(std::move(owned));
            EOS_LobbySearch_FindOptions fo{EOS_LOBBYSEARCH_FIND_API_LATEST, self_uid};
            api.LobbySearch_Find(sr, &fo, ctx, &cb_scan_one);
        }
    }

    void leave_lobby_now(const char *why)
    {
        if (!lobby || !self_uid || lobby_str.empty())
            return;
        std::string lob = lobby_str;
        bool wasHost = hosting_flag.exchange(false);
        {
            std::lock_guard<std::mutex> g(state_mu);
            lobby_str.clear();
            join_code_str.clear();
        }
        multi_flag.store(false);
        if (wasHost)
        {
            EOS_Lobby_DestroyLobbyOptions opt{EOS_LOBBY_DESTROYLOBBY_API_LATEST, self_uid, lob.c_str()};
            api.Lobby_DestroyLobby(lobby, &opt, nullptr, nullptr);
        }
        else
        {
            EOS_Lobby_LeaveLobbyOptions opt{EOS_LOBBY_LEAVELOBBY_API_LATEST, self_uid, lob.c_str()};
            api.Lobby_LeaveLobby(lobby, &opt, nullptr, nullptr);
        }
        if (p2p && self_uid)
        {
            EOS_P2P_CloseConnectionsOptions co{EOS_P2P_CLOSECONNECTIONS_API_LATEST, self_uid, &sock_id};
            api.P2P_CloseConnections(p2p, &co);
        }
        {
            std::lock_guard<std::mutex> g(state_mu);
            close_all_member_socks();
        }
        st.store(ready_flag.load() ? State::ready : State::off);
        say(fmt("eos.leave why=%s lobby=%s", why, lob.c_str()));
    }

    void pump_network(double t)
    {
        if (!p2p || !self_uid)
            return;
        const int rp = relay_port.load();
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        dst.sin_port = htons(static_cast<u_short>(rp));

        char txBuf[2048];
        std::vector<std::string> expired;
        {
            std::lock_guard<std::mutex> g(state_mu);
            for (auto &[puid, ms] : socks)
            {
                if (ms.close_at > 0 && t >= ms.close_at)
                    expired.push_back(puid);
            }
        }
        for (auto &ep : expired)
        {
            std::lock_guard<std::mutex> g(state_mu);
            close_member_sock_now(ep);
        }

        // Loopback -> EOS_P2P_SendPacket
        std::vector<std::pair<std::string, SOCKET>> activeSocks;
        {
            std::lock_guard<std::mutex> g(state_mu);
            if (main_sock != INVALID_SOCKET && !primary_peer.empty())
                activeSocks.emplace_back(primary_peer, main_sock);
            for (auto &[puid, ms] : socks)
                if (ms.s != INVALID_SOCKET)
                    activeSocks.emplace_back(puid, ms.s);
        }
        for (auto &[puid, so] : activeSocks)
        {
            for (;;)
            {
                sockaddr_in from{};
                int fl = sizeof(from);
                int r = recvfrom(so, txBuf, sizeof(txBuf), 0, reinterpret_cast<sockaddr *>(&from), &fl);
                if (r == SOCKET_ERROR)
                {
                    if (WSAGetLastError() == WSAEMSGSIZE)
                    {
                        ++oversize_drop;
                        continue;
                    }
                    break;
                }
                // Accept only datagrams from the relay endpoint (loopback:relay_port). An unset relay port drops all.
                if (rp <= 0 || from.sin_addr.s_addr != dst.sin_addr.s_addr || from.sin_port != dst.sin_port)
                {
                    ++foreign_drop;
                    continue;
                }
                EOS_ProductUserId rem = str_to_puid(puid);
                bool est = false;
                bool allowProbe = false;
                {
                    std::lock_guard<std::mutex> g(state_mu);
                    auto it = socks.find(puid);
                    if (it != socks.end())
                    {
                        if (!rem)
                            rem = it->second.handle;
                        est = it->second.established;
                        if (!est && t - it->second.last_probe >= 0.25)
                        {
                            it->second.last_probe = t;
                            allowProbe = true;
                        }
                    }
                }
                if (!rem)
                    continue;
                if (!est && !allowProbe)
                    continue; // Showstopper 5: prevent queue bloat during ICE punch

                EOS_P2P_SendPacketOptions sp{};
                sp.ApiVersion = EOS_P2P_SENDPACKET_API_LATEST;
                sp.LocalUserId = self_uid;
                sp.RemoteUserId = rem;
                sp.SocketId = &sock_id;
                sp.Channel = static_cast<uint8_t>(cfg.channel);
                sp.DataLengthBytes = static_cast<uint32_t>(r);
                sp.Data = txBuf;
                sp.bAllowDelayedDelivery = est ? EOS_FALSE : EOS_TRUE;
                sp.Reliability = EOS_EPacketReliability::EOS_PR_UnreliableUnordered;
                sp.bDisableAutoAcceptConnection = EOS_FALSE;

                EOS_EResult rc = api.P2P_SendPacket(p2p, &sp);
                if (rc == EOS_EResult::EOS_Success)
                {
                    ++tx_pkts;
                    tx_bytes += static_cast<uint64_t>(r);
                }
                else
                {
                    ++send_err;
                    last_err = rc;
                    warn("p2psend",
                         fmt("eos.err act=send eresult=%d(%s) size_b=%d", static_cast<int>(rc), res_str(rc), r));
                }
            }
        }

        // EOS_P2P_ReceivePacket -> Loopback (Showstopper 4: ALWAYS initialize outSock.ApiVersion = 1)
        uint8_t rxBuf[1500];
        for (int n = 0; n < 128; ++n)
        {
            EOS_P2P_ReceivePacketOptions rpOpt{};
            rpOpt.ApiVersion = EOS_P2P_RECEIVEPACKET_API_LATEST;
            rpOpt.LocalUserId = self_uid;
            rpOpt.MaxDataSizeBytes = sizeof(rxBuf);
            rpOpt.RequestedChannel = nullptr;

            EOS_ProductUserId sender = nullptr;
            EOS_P2P_SocketId outSock{};
            outSock.ApiVersion = EOS_P2P_SOCKETID_API_LATEST; // MANDATORY Showstopper 4 fix!
            uint8_t ch = 0;
            uint32_t written = 0;
            EOS_EResult rc = api.P2P_ReceivePacket(p2p, &rpOpt, &sender, &outSock, &ch, rxBuf, &written);
            if (rc == EOS_EResult::EOS_NotFound)
                break;
            if (rc != EOS_EResult::EOS_Success)
            {
                warn("p2precv", fmt("eos.err act=recv eresult=%d(%s)", static_cast<int>(rc), res_str(rc)));
                break;
            }
            if (rp <= 0 || written == 0)
                continue;
            std::string fromStr = puid_to_str(sender);
            SOCKET outSo = INVALID_SOCKET;
            {
                std::lock_guard<std::mutex> g(state_mu);
                auto it = socks.find(fromStr);
                if (multi_flag.load() && it != socks.end() && it->second.s != INVALID_SOCKET)
                    outSo = it->second.s;
                else if (main_sock != INVALID_SOCKET && (primary_peer == fromStr || socks.count(fromStr)))
                    outSo = main_sock;
            }
            if (outSo != INVALID_SOCKET)
            {
                sendto(outSo, reinterpret_cast<const char *>(rxBuf), static_cast<int>(written), 0,
                       reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
                ++rx_pkts;
                rx_bytes += written;
            }
        }
    }
};

Link::Link() : p_(std::make_unique<Impl>())
{
}
Link::~Link()
{
    stop();
}

bool Link::start(const Config &cfg, LogFn log, EventFn on_ev)
{
    stop();
    Impl &I = *p_;
    I.cfg = cfg;
    I.log = std::move(log);
    I.on_ev = std::move(on_ev);
    I.relay_port.store(cfg.net_port);

    // Showstopper 9: fast-fail < 1 ms if credentials missing
    if (!cfg.creds.valid())
    {
        I.st.store(State::failed);
        I.emit_log(2, "eos.config ok=0 why=missing_credentials fallback=ip");
        return false;
    }
    if (!I.wsa.init())
    {
        I.st.store(State::failed);
        I.emit_log(3, "eos.start ok=0 why=wsastartup_failed");
        return false;
    }
    std::string sockErr;
    if (!open_loop_sock(I.main_sock, I.main_port, sockErr))
    {
        I.st.store(State::failed);
        I.emit_log(2, "eos.start ok=0 why=" + lf_quote(sockErr));
        return false;
    }

    HMODULE m = static_cast<HMODULE>(cfg.module);
    if (!m)
        m = GetModuleHandleW(L"EOSSDK-Win64-Shipping.dll");
    if (!m)
    {
        std::wstring path = find_eos_dll(cfg.dll_dir_hint);
        if (!path.empty())
            m = LoadLibraryW(path.c_str());
    }
    if (!m)
    {
        I.st.store(State::failed);
        I.emit_log(2, "eos.start ok=0 why=dll_not_found fallback=ip");
        closesocket(I.main_sock);
        I.main_sock = INVALID_SOCKET;
        return false;
    }
    std::string missing;
    if (!I.api.load(m, missing))
    {
        I.st.store(State::failed);
        I.emit_log(2, "eos.start ok=0 why=missing_exports missing=" + lf_quote(missing));
        closesocket(I.main_sock);
        I.main_sock = INVALID_SOCKET;
        return false;
    }

    EOS_InitializeOptions initOpt{};
    initOpt.ApiVersion = EOS_INITIALIZE_API_LATEST;
    initOpt.ProductName = cfg.creds.product_name.c_str();
    initOpt.ProductVersion = cfg.creds.product_version.c_str();
    EOS_EResult irc = I.api.Initialize(&initOpt);
    if (irc != EOS_EResult::EOS_Success && irc != EOS_EResult::EOS_AlreadyConfigured)
    {
        I.st.store(State::failed);
        I.emit_log(2, fmt("eos.init ok=0 code=%d(%s)", static_cast<int>(irc), I.res_str(irc)));
        closesocket(I.main_sock);
        I.main_sock = INVALID_SOCKET;
        return false;
    }
    const char *ver = I.api.GetVersion ? I.api.GetVersion() : "?";
    I.say(fmt("eos.init ok=1 already=%d ver=%s", irc == EOS_EResult::EOS_AlreadyConfigured ? 1 : 0, ver));

    EOS_Platform_Options popt{};
    popt.ApiVersion = EOS_PLATFORM_OPTIONS_API_12;
    popt.ProductId = cfg.creds.product_id.c_str();
    popt.SandboxId = cfg.creds.sandbox_id.c_str();
    popt.DeploymentId = cfg.creds.deployment_id.c_str();
    popt.ClientCredentials.ClientId = cfg.creds.client_id.c_str();
    popt.ClientCredentials.ClientSecret = cfg.creds.client_secret.c_str();
    popt.Flags = EOS_PF_DISABLE_OVERLAY | EOS_PF_DISABLE_SOCIAL_OVERLAY;

    I.platform = I.api.Platform_Create(&popt);
    if (!I.platform)
    {
        I.st.store(State::failed);
        I.emit_log(2, "eos.platform ok=0 why=create_failed");
        closesocket(I.main_sock);
        I.main_sock = INVALID_SOCKET;
        return false;
    }

    I.connect = I.api.Platform_GetConnectInterface(I.platform);
    I.lobby = I.api.Platform_GetLobbyInterface(I.platform);
    I.p2p = I.api.Platform_GetP2PInterface(I.platform);
    if (!I.connect || !I.lobby || !I.p2p)
    {
        I.st.store(State::failed);
        I.emit_log(2, "eos.platform ok=0 why=missing_interfaces");
        I.api.Platform_Release(I.platform);
        I.platform = nullptr;
        closesocket(I.main_sock);
        I.main_sock = INVALID_SOCKET;
        return false;
    }

    EOS_P2P_SetPacketQueueSizeOptions qopt{EOS_P2P_SETPACKETQUEUESIZE_API_LATEST, P2P_QUEUE_BYTES, P2P_QUEUE_BYTES};
    I.api.P2P_SetPacketQueueSize(I.p2p, &qopt);

    EOS_P2P_SetRelayControlOptions ropt{EOS_P2P_SETRELAYCONTROL_API_LATEST,
                                        cfg.relay_mode == 2 ? EOS_ERelayControl::EOS_ERC_ForceRelays
                                                            : EOS_ERelayControl::EOS_ERC_AllowRelays};
    I.api.P2P_SetRelayControl(I.p2p, &ropt);

    EOS_Connect_AddNotifyAuthExpirationOptions aeo{EOS_CONNECT_ADDNOTIFYAUTHEXPIRATION_API_LATEST};
    I.nid_auth = I.api.Connect_AddNotifyAuthExpiration(I.connect, &aeo, &I, &Impl::cb_auth_exp);

    EOS_Lobby_AddNotifyLobbyUpdateReceivedOptions luo{EOS_LOBBY_ADDNOTIFYLOBBYUPDATERECEIVED_API_LATEST};
    I.nid_lob_upd = I.api.Lobby_AddNotifyLobbyUpdateReceived(I.lobby, &luo, &I, &Impl::cb_lob_upd);

    EOS_Lobby_AddNotifyLobbyMemberUpdateReceivedOptions lmo{EOS_LOBBY_ADDNOTIFYLOBBYMEMBERUPDATERECEIVED_API_LATEST};
    I.nid_mem_upd = I.api.Lobby_AddNotifyLobbyMemberUpdateReceived(I.lobby, &lmo, &I, &Impl::cb_mem_upd);

    EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions lso{EOS_LOBBY_ADDNOTIFYLOBBYMEMBERSTATUSRECEIVED_API_LATEST};
    I.nid_mem_stat = I.api.Lobby_AddNotifyLobbyMemberStatusReceived(I.lobby, &lso, &I, &Impl::cb_mem_stat);

    EOS_P2P_AddNotifyIncomingPacketQueueFullOptions qfo{EOS_P2P_ADDNOTIFYINCOMINGPACKETQUEUEFULL_API_LATEST};
    I.nid_q_full = I.api.P2P_AddNotifyIncomingPacketQueueFull(I.p2p, &qfo, &I, &Impl::cb_q_full);

    I.start_t = now_s();
    I.alive.store(true);
    I.st.store(State::initializing);

    if (cfg.creds.dev_auth)
    {
        I.begin_login();
    }
    else
    {
        I.create_dev_id_sent = true;
        EOS_Connect_CreateDeviceIdOptions cdopt{EOS_CONNECT_CREATEDEVICEID_API_LATEST, "PC Windows"};
        I.api.Connect_CreateDeviceId(I.connect, &cdopt, &I, &Impl::cb_create_dev);
    }
    return true;
}

void Link::stop()
{
    if (!p_)
        return;
    Impl &I = *p_;
    if (!I.alive.exchange(false) && !I.platform)
        return;

    if (I.lobby && I.self_uid && !I.lobby_str.empty())
        I.leave_lobby_now("stop");
    if (I.p2p && I.self_uid)
    {
        EOS_P2P_CloseConnectionsOptions co{EOS_P2P_CLOSECONNECTIONS_API_LATEST, I.self_uid, &I.sock_id};
        I.api.P2P_CloseConnections(I.p2p, &co);
    }

    auto unsub = [&](auto fn, auto handle, EOS_NotificationId &nid) {
        if (fn && handle && nid != EOS_INVALID_NOTIFICATIONID)
        {
            fn(handle, nid);
            nid = EOS_INVALID_NOTIFICATIONID;
        }
    };
    unsub(I.api.Connect_RemoveNotifyAuthExpiration, I.connect, I.nid_auth);
    unsub(I.api.Lobby_RemoveNotifyLobbyUpdateReceived, I.lobby, I.nid_lob_upd);
    unsub(I.api.Lobby_RemoveNotifyLobbyMemberUpdateReceived, I.lobby, I.nid_mem_upd);
    unsub(I.api.Lobby_RemoveNotifyLobbyMemberStatusReceived, I.lobby, I.nid_mem_stat);
    unsub(I.api.P2P_RemoveNotifyPeerConnectionRequest, I.p2p, I.nid_p2p_req);
    unsub(I.api.P2P_RemoveNotifyPeerConnectionEstablished, I.p2p, I.nid_p2p_est);
    unsub(I.api.P2P_RemoveNotifyPeerConnectionInterrupted, I.p2p, I.nid_p2p_int);
    unsub(I.api.P2P_RemoveNotifyPeerConnectionClosed, I.p2p, I.nid_p2p_cls);
    unsub(I.api.P2P_RemoveNotifyIncomingPacketQueueFull, I.p2p, I.nid_q_full);

    if (I.active_join_search)
    {
        I.api.LobbySearch_Release(I.active_join_search);
        I.active_join_search = nullptr;
    }
    // Platform_Release may still deliver the completion callback of an in-flight query. Mark each one dead and keep
    // it alive across the release: the callback retires it, and whatever it did not reach is freed afterwards.
    for (auto &pq : I.scan_active)
    {
        pq->dead = true;
        if (pq->search)
            I.api.LobbySearch_Release(pq->search);
        pq->search = nullptr;
    }
    I.scan_queue.clear();

    if (I.platform)
    {
        I.api.Platform_Release(I.platform);
        I.platform = nullptr;
    }
    for (auto &pq : I.scan_active)
        delete pq->ctx;
    I.scan_active.clear();
    I.connect = nullptr;
    I.lobby = nullptr;
    I.p2p = nullptr;
    I.self_uid = nullptr;
    {
        std::lock_guard<std::mutex> g(I.state_mu);
        I.close_all_member_socks();
        if (I.main_sock != INVALID_SOCKET)
        {
            closesocket(I.main_sock);
            I.main_sock = INVALID_SOCKET;
            I.main_port = 0;
        }
        I.self_puid_str.clear();
        I.lobby_str.clear();
        I.join_code_str.clear();
    }
    I.ready_flag.store(false);
    I.hosting_flag.store(false);
    I.multi_flag.store(false);
    I.st.store(State::off);
    I.say("eos.stop ok=1");
}

void Link::pump()
{
    Impl &I = *p_;
    if (!I.alive.load() || !I.platform)
        return;
    const double t = now_s();
    I.api.Platform_Tick(I.platform);
    I.pump_scans(t);
    I.pump_network(t);
}

void Link::set_wire(const std::string &wire, int wire_chk)
{
    Impl &I = *p_;
    I.wire_ver = wire;
    I.wire_chk = wire_chk;
    if (I.hosting_flag.load() && !I.lobby_str.empty())
        I.publish_lobby_attrs();
}

void Link::set_relay_port(int p)
{
    if (p > 0 && p <= 65535)
        p_->relay_port.store(p);
}

void Link::set_relay_mode(int mode)
{
    Impl &I = *p_;
    I.cfg.relay_mode = mode;
    if (I.p2p)
    {
        EOS_P2P_SetRelayControlOptions ropt{EOS_P2P_SETRELAYCONTROL_API_LATEST,
                                            mode == 2 ? EOS_ERelayControl::EOS_ERC_ForceRelays
                                                      : EOS_ERelayControl::EOS_ERC_AllowRelays};
        I.api.P2P_SetRelayControl(I.p2p, &ropt);
    }
}

void Link::set_display_name(const std::string &name)
{
    Impl &I = *p_;
    I.cfg.display_name = name;
    if (I.hosting_flag.load() && !I.lobby_str.empty())
        I.publish_lobby_attrs();
}

void Link::host_open(const HostOpts &o)
{
    Impl &I = *p_;
    if (!I.lobby || !I.self_uid)
        return;
    if (!I.lobby_str.empty() && !I.hosting_flag.load())
        I.leave_lobby_now("hosting_instead");
    I.hopt = o;
    if (I.hopt.members < 2)
        I.hopt.members = 2;
    if (o.relay_port > 0)
        I.relay_port.store(o.relay_port);
    if (I.hosting_flag.load() && !I.lobby_str.empty())
    {
        I.multi_flag.store(I.hopt.multi);
        I.publish_lobby_attrs();
        return;
    }
    if (I.create_lobby_sent)
        return;
    std::string code;
    if (!normalize_join_code(o.code, code))
        code = generate_join_code();
    {
        std::lock_guard<std::mutex> g(I.state_mu);
        I.join_code_str = code;
    }
    std::string bucket = std::string("NOLA2:") + code;
    EOS_Lobby_CreateLobbyOptions copt{};
    copt.ApiVersion = EOS_LOBBY_CREATELOBBY_API_8;
    copt.LocalUserId = I.self_uid;
    copt.MaxLobbyMembers = static_cast<uint32_t>(I.hopt.members);
    copt.PermissionLevel = EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;
    copt.bPresenceEnabled = EOS_FALSE;
    copt.bAllowInvites = EOS_TRUE;
    copt.BucketId = bucket.c_str();
    copt.bDisableHostMigration = EOS_TRUE;
    copt.bEnableRTCRoom = EOS_FALSE;

    I.create_lobby_sent = true;
    I.st.store(State::creating);
    I.api.Lobby_CreateLobby(I.lobby, &copt, &I, &Impl::cb_lobby_created);
}

void Link::host_close()
{
    if (p_->hosting_flag.load() && !p_->lobby_str.empty())
        p_->leave_lobby_now("host_close");
}

void Link::join_code(std::string_view code)
{
    Impl &I = *p_;
    if (!I.lobby || !I.self_uid)
        return;
    std::string norm;
    if (!normalize_join_code(code, norm))
    {
        I.fail_join(steam::ENTER_DOESNT_EXIST, "invalid join code");
        return;
    }
    if (!I.lobby_str.empty())
        I.leave_lobby_now("joining_code");
    if (I.active_join_search)
    {
        I.api.LobbySearch_Release(I.active_join_search);
        I.active_join_search = nullptr;
    }
    I.target_code = norm;
    I.target_puid.clear();
    std::string bucket = std::string("NOLA2:") + norm;

    EOS_Lobby_CreateLobbySearchOptions so{EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST, 5};
    if (I.api.Lobby_CreateLobbySearch(I.lobby, &so, &I.active_join_search) != EOS_EResult::EOS_Success ||
        !I.active_join_search)
    {
        I.fail_join(steam::ENTER_ERROR, "create search failed");
        return;
    }
    EOS_Lobby_AttributeData ad{};
    ad.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
    ad.Key = "bucket";
    ad.ValueType = EOS_EAttributeType::EOS_AT_STRING;
    ad.Value.AsUtf8 = bucket.c_str();
    EOS_LobbySearch_SetParameterOptions po{EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST, &ad,
                                           EOS_EComparisonOp::EOS_CO_EQUAL};
    I.api.LobbySearch_SetParameter(I.active_join_search, &po);
    I.join_in_flight = true;
    I.st.store(State::searching);
    EOS_LobbySearch_FindOptions fo{EOS_LOBBYSEARCH_FIND_API_LATEST, I.self_uid};
    I.api.LobbySearch_Find(I.active_join_search, &fo, &I, &Impl::cb_search_join);
}

void Link::join_puid(std::string_view puid)
{
    Impl &I = *p_;
    if (!I.lobby || !I.self_uid)
        return;
    std::string norm;
    if (!normalize_puid(puid, norm))
    {
        I.fail_join(steam::ENTER_DOESNT_EXIST, "invalid PUID");
        return;
    }
    if (!I.lobby_str.empty())
        I.leave_lobby_now("joining_puid");
    if (I.active_join_search)
    {
        I.api.LobbySearch_Release(I.active_join_search);
        I.active_join_search = nullptr;
    }
    I.target_puid = norm;
    I.target_code.clear();

    EOS_ProductUserId target = I.str_to_puid(norm);
    if (!target)
    {
        I.fail_join(steam::ENTER_ERROR, "puid parse failed");
        return;
    }
    EOS_Lobby_CreateLobbySearchOptions so{EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST, 5};
    if (I.api.Lobby_CreateLobbySearch(I.lobby, &so, &I.active_join_search) != EOS_EResult::EOS_Success ||
        !I.active_join_search)
    {
        I.fail_join(steam::ENTER_ERROR, "create search failed");
        return;
    }
    // Mutual exclusion: SetTargetUserId MUST be set alone!
    EOS_LobbySearch_SetTargetUserIdOptions to{EOS_LOBBYSEARCH_SETTARGETUSERID_API_LATEST, target};
    I.api.LobbySearch_SetTargetUserId(I.active_join_search, &to);
    I.join_in_flight = true;
    I.st.store(State::searching);
    EOS_LobbySearch_FindOptions fo{EOS_LOBBYSEARCH_FIND_API_LATEST, I.self_uid};
    I.api.LobbySearch_Find(I.active_join_search, &fo, &I, &Impl::cb_search_join);
}

void Link::leave()
{
    if (!p_->lobby_str.empty())
        p_->leave_lobby_now("command");
}

void Link::scan_puids(const std::vector<std::pair<std::string, std::string>> &peers)
{
    Impl &I = *p_;
    size_t added = 0;
    for (auto &[id, alias] : peers)
    {
        if (added >= 8)
            break;
        std::string norm;
        if (!normalize_puid(id, norm))
            continue;
        Impl::PeerQuery pq;
        pq.puid = norm;
        pq.alias = alias;
        I.scan_queue.push_back(std::move(pq));
        ++added;
    }
    I.pump_scans(now_s());
}

void Link::probe_code(std::string_view code)
{
    Impl &I = *p_;
    std::string norm;
    if (!normalize_join_code(code, norm))
        return;
    Impl::PeerQuery pq;
    pq.is_code_probe = true;
    pq.code = norm;
    I.scan_queue.push_back(std::move(pq));
    I.pump_scans(now_s());
}

bool Link::running() const
{
    return p_->alive.load();
}
bool Link::ready() const
{
    return p_->alive.load() && p_->ready_flag.load();
}
bool Link::hosting() const
{
    return p_->hosting_flag.load();
}
bool Link::multi() const
{
    return p_->hosting_flag.load() && p_->multi_flag.load();
}
State Link::state() const
{
    return p_->st.load();
}
int Link::port() const
{
    std::lock_guard<std::mutex> g(p_->state_mu);
    return p_->main_port;
}
std::string Link::self_puid() const
{
    std::lock_guard<std::mutex> g(p_->state_mu);
    return p_->self_puid_str;
}
std::string Link::lobby_id() const
{
    std::lock_guard<std::mutex> g(p_->state_mu);
    return p_->lobby_str;
}
std::string Link::join_code() const
{
    std::lock_guard<std::mutex> g(p_->state_mu);
    return p_->join_code_str;
}
std::string Link::peer_puid() const
{
    std::lock_guard<std::mutex> g(p_->state_mu);
    return p_->primary_peer;
}
int Link::member_port(const std::string &puid) const
{
    std::lock_guard<std::mutex> g(p_->state_mu);
    auto it = p_->socks.find(puid);
    return it == p_->socks.end() ? 0 : it->second.port;
}
std::vector<std::string> Link::members() const
{
    std::lock_guard<std::mutex> g(p_->state_mu);
    return p_->cur_mem;
}
std::vector<EosPeerSnap> Link::peer_snaps() const
{
    std::lock_guard<std::mutex> g(p_->state_mu);
    std::vector<EosPeerSnap> out;
    out.reserve(p_->snap_cache.size());
    for (auto &[k, v] : p_->snap_cache)
        out.push_back(v);
    return out;
}
bool Link::scan_pending() const
{
    return !p_->scan_queue.empty() || !p_->scan_active.empty();
}
std::string Link::status() const
{
    std::lock_guard<std::mutex> g(p_->state_mu);
    return fmt(
        "eos %s puid=%s code=%s lobby=%s peer=%s members=%zu socks=%zu port=%d tx=%llu rx=%llu err=%llu foreign=%llu "
        "oversize=%llu",
        state_name(state()), p_->self_puid_str.c_str(), p_->join_code_str.c_str(), p_->lobby_str.c_str(),
        p_->primary_peer.c_str(), p_->cur_mem.size(), p_->socks.size(), p_->main_port,
        static_cast<unsigned long long>(p_->tx_pkts), static_cast<unsigned long long>(p_->rx_pkts),
        static_cast<unsigned long long>(p_->send_err), static_cast<unsigned long long>(p_->foreign_drop),
        static_cast<unsigned long long>(p_->oversize_drop));
}

} // namespace s2r::eos
