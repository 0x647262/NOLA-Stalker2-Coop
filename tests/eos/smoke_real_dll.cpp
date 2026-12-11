#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "s2r_eos_abi.h"

#include <cstdio>
#include <cstring>
#include <string>

using namespace s2r::eos::abi;

int main()
{
    const wchar_t *kDefaultPath = L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\S.T.A.L.K.E.R. 2 Heart of "
                                  L"Chornobyl\\Engine\\Binaries\\Win64\\EOSSDK-Win64-Shipping.dll";
    if (GetFileAttributesW(kDefaultPath) == INVALID_FILE_ATTRIBUTES)
    {
        std::puts("SMOKE_REAL_DLL SKIP: STALKER 2 EOSSDK-Win64-Shipping.dll not present on this machine");
        return 0;
    }
    HMODULE m = LoadLibraryW(kDefaultPath);
    if (!m)
    {
        std::printf("SMOKE_REAL_DLL FAIL: LoadLibraryW err=%lu\n", GetLastError());
        return 1;
    }

    auto getVer = reinterpret_cast<const char *(NOLA_EOS_CALL *)()>(GetProcAddress(m, "EOS_GetVersion"));
    auto eosInit = reinterpret_cast<EOS_EResult(NOLA_EOS_CALL *)(const EOS_InitializeOptions *)>(
        GetProcAddress(m, "EOS_Initialize"));
    auto platCreate = reinterpret_cast<EOS_HPlatform(NOLA_EOS_CALL *)(const EOS_Platform_Options *)>(
        GetProcAddress(m, "EOS_Platform_Create"));
    auto platTick = reinterpret_cast<void(NOLA_EOS_CALL *)(EOS_HPlatform)>(GetProcAddress(m, "EOS_Platform_Tick"));
    auto platRel = reinterpret_cast<void(NOLA_EOS_CALL *)(EOS_HPlatform)>(GetProcAddress(m, "EOS_Platform_Release"));
    auto getP2P =
        reinterpret_cast<EOS_HP2P(NOLA_EOS_CALL *)(EOS_HPlatform)>(GetProcAddress(m, "EOS_Platform_GetP2PInterface"));
    auto setQ = reinterpret_cast<EOS_EResult(NOLA_EOS_CALL *)(EOS_HP2P, const EOS_P2P_SetPacketQueueSizeOptions *)>(
        GetProcAddress(m, "EOS_P2P_SetPacketQueueSize"));
    auto setRelay = reinterpret_cast<EOS_EResult(NOLA_EOS_CALL *)(EOS_HP2P, const EOS_P2P_SetRelayControlOptions *)>(
        GetProcAddress(m, "EOS_P2P_SetRelayControl"));

    const char *required[] = {
        "EOS_GetVersion",
        "EOS_EResult_ToString",
        "EOS_ProductUserId_IsValid",
        "EOS_ProductUserId_ToString",
        "EOS_ProductUserId_FromString",
        "EOS_Initialize",
        "EOS_Platform_Create",
        "EOS_Platform_Release",
        "EOS_Platform_Tick",
        "EOS_Platform_GetConnectInterface",
        "EOS_Platform_GetLobbyInterface",
        "EOS_Platform_GetP2PInterface",
        "EOS_Connect_CreateDeviceId",
        "EOS_Connect_Login",
        "EOS_Connect_CreateUser",
        "EOS_Connect_AddNotifyAuthExpiration",
        "EOS_Lobby_CreateLobby",
        "EOS_Lobby_JoinLobby",
        "EOS_Lobby_LeaveLobby",
        "EOS_Lobby_DestroyLobby",
        "EOS_Lobby_UpdateLobbyModification",
        "EOS_Lobby_UpdateLobby",
        "EOS_LobbySearch_SetParameter",
        "EOS_LobbySearch_SetTargetUserId",
        "EOS_LobbySearch_Find",
        "EOS_P2P_SetPacketQueueSize",
        "EOS_P2P_SetRelayControl",
        "EOS_P2P_SendPacket",
        "EOS_P2P_ReceivePacket",
        "EOS_P2P_AcceptConnection",
        "EOS_P2P_CloseConnections",
    };
    for (const char *sym : required)
    {
        if (!GetProcAddress(m, sym))
        {
            std::printf("SMOKE_REAL_DLL FAIL: missing export %s\n", sym);
            return 1;
        }
    }

    const char *ver = getVer ? getVer() : "?";
    std::printf("EOSSDK Version: %s\n", ver);
    if (!ver || std::strncmp(ver, "1.17.", 5) != 0)
    {
        std::printf("SMOKE_REAL_DLL FAIL: unexpected version %s\n", ver ? ver : "null");
        return 1;
    }

    EOS_InitializeOptions iopt{};
    iopt.ApiVersion = EOS_INITIALIZE_API_LATEST;
    iopt.ProductName = "NOLA_SmokeTest";
    iopt.ProductVersion = "2";
    EOS_EResult irc = eosInit(&iopt);
    if (irc != EOS_EResult::EOS_Success && irc != EOS_EResult::EOS_AlreadyConfigured)
    {
        std::printf("SMOKE_REAL_DLL FAIL: EOS_Initialize rc=%d\n", static_cast<int>(irc));
        return 1;
    }

    EOS_Platform_Options popt{};
    popt.ApiVersion = EOS_PLATFORM_OPTIONS_API_12;
    popt.ProductId = "00000000000000000000000000000000";
    popt.SandboxId = "00000000000000000000000000000000";
    popt.DeploymentId = "00000000000000000000000000000000";
    popt.ClientCredentials.ClientId = "xyz";
    popt.ClientCredentials.ClientSecret = "secret";
    popt.Flags = EOS_PF_DISABLE_OVERLAY | EOS_PF_DISABLE_SOCIAL_OVERLAY;
    EOS_HPlatform plat = platCreate(&popt);
    if (!plat)
    {
        std::puts("SMOKE_REAL_DLL FAIL: EOS_Platform_Create returned null");
        return 1;
    }
    EOS_HP2P p2p = getP2P(plat);
    if (!p2p)
    {
        std::puts("SMOKE_REAL_DLL FAIL: EOS_Platform_GetP2PInterface returned null");
        return 1;
    }
    EOS_P2P_SetPacketQueueSizeOptions qopt{EOS_P2P_SETPACKETQUEUESIZE_API_LATEST, 4ULL * 1024ULL * 1024ULL,
                                           4ULL * 1024ULL * 1024ULL};
    if (setQ(p2p, &qopt) != EOS_EResult::EOS_Success)
    {
        std::puts("SMOKE_REAL_DLL FAIL: EOS_P2P_SetPacketQueueSize failed");
        return 1;
    }
    EOS_P2P_SetRelayControlOptions ropt{EOS_P2P_SETRELAYCONTROL_API_LATEST, EOS_ERelayControl::EOS_ERC_AllowRelays};
    if (setRelay(p2p, &ropt) != EOS_EResult::EOS_Success)
    {
        std::puts("SMOKE_REAL_DLL FAIL: EOS_P2P_SetRelayControl failed");
        return 1;
    }
    platTick(plat);
    platRel(plat);
    std::puts("SMOKE_REAL_DLL PASS");
    return 0;
}
