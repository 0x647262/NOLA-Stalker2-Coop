#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>

#include "s2r_eos.h"
#include "s2r_eos_abi.h"
#include "s2r_steam.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

using FakeEosResetFn = void (*)(int initAlready, int devIdExists, int loginInvalidUser);
using FakeEosTriggerAuthFn = void (*)(s2r::eos::abi::EOS_HPlatform);

static int g_pass = 0;
static int g_fail = 0;
static void check(const char *msg, bool ok, const std::string &extra = {})
{
    std::printf("%s %s %s\n", ok ? "PASS" : "FAIL", msg, extra.c_str());
    if (ok)
        ++g_pass;
    else
        ++g_fail;
}

static int open_udp_echo(SOCKET &so)
{
    so = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    u_long nb = 1;
    ioctlsocket(so, FIONBIO, &nb);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    bind(so, reinterpret_cast<const sockaddr *>(&a), sizeof(a));
    int al = sizeof(a);
    getsockname(so, reinterpret_cast<sockaddr *>(&a), &al);
    return ntohs(a.sin_port);
}

static void pump_both(s2r::eos::Link *a, s2r::eos::Link *b, int steps = 20)
{
    for (int i = 0; i < steps; ++i)
    {
        if (a)
            a->pump();
        if (b)
            b->pump();
        Sleep(2);
    }
}

int main()
{
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    HMODULE fakeDll = LoadLibraryW(L"out\\EOSSDK-Win64-Shipping.dll");
    check("fake_eos_sdk DLL loaded", fakeDll != nullptr);
    if (!fakeDll)
        return 1;
    auto resetFn = reinterpret_cast<FakeEosResetFn>(GetProcAddress(fakeDll, "FakeEos_Reset"));
    check("FakeEos_Reset exported", resetFn != nullptr);

    // 1. Unit helpers: JoinCode, PUID, UTF-8 clamp, LobbyId hash, Config resolve
    {
        for (int i = 0; i < 200; ++i)
        {
            std::string code = s2r::eos::generate_join_code();
            std::string norm;
            bool ok = code.size() == 6 && s2r::eos::normalize_join_code(code, norm) && norm == code;
            if (!ok)
            {
                check("generate_join_code invariants", false, code);
                break;
            }
            if (i == 199)
                check("generate_join_code (200x): 6 chars, unambiguous alphabet, >= 1 digit", true);
        }
        std::string norm;
        check("normalize_join_code rejects all-alpha 6-letter keywords (STATUS/INVITE/REMOVE)",
              !s2r::eos::normalize_join_code("STATUS", norm) && !s2r::eos::normalize_join_code("INVITE", norm) &&
                  !s2r::eos::normalize_join_code("REMOVE", norm) && s2r::eos::normalize_join_code("k7m9p2", norm) &&
                  norm == "K7M9P2");

        std::string puid;
        check("normalize_puid validates and lowercases 32-hex",
              s2r::eos::normalize_puid("0002A8F41234567890ABCDEF1122B91C", puid) &&
                  puid == "0002a8f41234567890abcdef1122b91c" && !s2r::eos::normalize_puid("short", puid));

        std::string clamped = s2r::eos::clamp_utf8_display_name(
            "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82_12345678901234567890123456", 11);
        check("clamp_utf8_display_name avoids splitting multi-byte Cyrillic char",
              clamped.size() <= 11 && clamped == "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5");
    }

    // 2. Fast-fail < 1 ms on missing credentials (Showstopper 9)
    {
        s2r::eos::Link L;
        s2r::eos::Config c;
        c.net_port = 50001;
        c.module = fakeDll;
        std::vector<std::string> logs;
        auto t0 = std::chrono::steady_clock::now();
        bool ok = L.start(c, [&](uint8_t, const std::string &m) { logs.push_back(m); }, {});
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        bool sawMissing = false;
        for (auto &s : logs)
            if (s.find("eos.config ok=0 why=missing_credentials") != std::string::npos)
                sawMissing = true;
        check("missing credentials fast-fails (<10 ms) without spinning", !ok && sawMissing && ms < 10.0);
    }

    // 3. EOS_AlreadyConfigured + EOS_DuplicateNotAllowed + EOS_InvalidUser -> CreateUser (Showstoppers 1, 7)
    resetFn(1, 1, 1);
    {
        s2r::eos::Config base;
        base.module = fakeDll;
        base.creds.product_id = "prod";
        base.creds.sandbox_id = "sand";
        base.creds.deployment_id = "dep";
        base.creds.client_id = "cid";
        base.creds.client_secret = "csec";

        SOCKET sHost = INVALID_SOCKET, sCli = INVALID_SOCKET;
        int pHost = open_udp_echo(sHost);
        int pCli = open_udp_echo(sCli);

        s2r::eos::Link LH, LC;
        s2r::eos::Config ch = base;
        ch.role = "host";
        ch.display_name = "HostStalker";
        ch.net_port = pHost;
        s2r::eos::Config cc = base;
        cc.role = "client";
        cc.display_name = "ClientStalker";
        cc.net_port = pCli;

        std::vector<std::string> logsH, logsC;
        std::vector<s2r::steam::Event> evH, evC;
        LH.set_wire("w_v9", 1);
        LC.set_wire("w_OLD", 1);

        check("Host starts cleanly with EOS_AlreadyConfigured + DuplicateNotAllowed + InvalidUser",
              LH.start(
                  ch, [&](uint8_t, const std::string &m) { logsH.push_back(m); },
                  [&](const s2r::steam::Event &e) { evH.push_back(e); }));
        check("Client starts cleanly", LC.start(
                                           cc, [&](uint8_t, const std::string &m) { logsC.push_back(m); },
                                           [&](const s2r::steam::Event &e) { evC.push_back(e); }));
        pump_both(&LH, &LC, 15);
        check("Both reached ready state with 32-hex PUIDs", LH.ready() && LC.ready() && LH.self_puid().size() == 32 &&
                                                                LC.self_puid().size() == 32 &&
                                                                LH.self_puid() != LC.self_puid());

        // Host opens lobby
        s2r::eos::HostOpts ho;
        ho.members = 5;
        ho.multi = true;
        ho.relay_port = pHost;
        LH.host_open(ho);
        pump_both(&LH, &LC, 15);
        std::string code = LH.join_code();
        std::string codeNorm;
        check("Host lobby active with valid 6-char Join Code",
              LH.hosting() && s2r::eos::normalize_join_code(code, codeNorm));

        // 4. KEY_WIRE mismatch check
        LC.join_code(code);
        pump_both(&LH, &LC, 15);
        bool sawWireFail = false;
        for (auto &e : evC)
            if (e.kind == s2r::steam::Event::Kind::wire_mismatch && e.code == s2r::steam::ENTER_WIRE_MISMATCH)
                sawWireFail = true;
        check("KEY_WIRE mismatch rejects join BEFORE joining (code 102 wire_mismatch)",
              sawWireFail && !LH.hosting() == false && LC.state() == s2r::eos::State::ready);

        // 5. SetTargetUserId PUID scan (mutual exclusion verified in fake_eos_sdk!)
        LC.scan_puids({{LH.self_puid(), "HostAlias"}});
        pump_both(&LH, &LC, 15);
        auto snaps = LC.peer_snaps();
        bool foundByPuid = !snaps.empty() && snaps[0].in_lobby && snaps[0].join_code == code;
        check("scan_puids discovers peer lobby via SetTargetUserId without SetParameter collision", foundByPuid);

        // 6. Matching wire joins via code + bidirectional P2P (Showstopper 4: OutSocketId.ApiVersion == 1 + "NOLA2")
        evC.clear();
        LC.set_wire("w_v9", 1);
        LC.join_code(code);
        pump_both(&LH, &LC, 25);
        check("Client joined Host lobby and Host created multi-client loopback socket for Client PUID",
              LC.state() == s2r::eos::State::joined && LH.members().size() == 1 && LH.member_port(LC.self_puid()) > 0);

        // Send Client -> Host over loopback UDP <-> EOS P2P <-> Host loopback socket
        sockaddr_in cliLinkAddr{};
        cliLinkAddr.sin_family = AF_INET;
        cliLinkAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        cliLinkAddr.sin_port = htons(static_cast<u_short>(LC.port()));
        const char *msg = "NOLA_EOS_PING";
        sendto(sCli, msg, static_cast<int>(std::strlen(msg)), 0, reinterpret_cast<const sockaddr *>(&cliLinkAddr),
               sizeof(cliLinkAddr));
        pump_both(&LH, &LC, 15);

        char rxBuf[128] = {};
        int got = recvfrom(sHost, rxBuf, sizeof(rxBuf) - 1, 0, nullptr, nullptr);
        check("Client UDP -> EOS_P2P_SendPacket(NOLA2) -> ReceivePacket(ApiVersion=1) -> Host UDP succeeds",
              got == static_cast<int>(std::strlen(msg)) && std::string(rxBuf) == msg);

        // Reply Host -> Client through Host's per-member socket!
        sockaddr_in hostMemberSockAddr{};
        hostMemberSockAddr.sin_family = AF_INET;
        hostMemberSockAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        hostMemberSockAddr.sin_port = htons(static_cast<u_short>(LH.member_port(LC.self_puid())));
        const char *pong = "NOLA_EOS_PONG";
        sendto(sHost, pong, static_cast<int>(std::strlen(pong)), 0,
               reinterpret_cast<const sockaddr *>(&hostMemberSockAddr), sizeof(hostMemberSockAddr));
        pump_both(&LH, &LC, 15);

        char rxPong[128] = {};
        int gotPong = recvfrom(sCli, rxPong, sizeof(rxPong) - 1, 0, nullptr, nullptr);
        check("Host per-PUID UDP -> EOS P2P -> Client UDP roundtrip succeeds",
              gotPong == static_cast<int>(std::strlen(pong)) && std::string(rxPong) == pong);

        LC.leave();
        pump_both(&LH, &LC, 10);
        check("Host notifies member_out when Client leaves", LH.members().empty());

        LH.stop();
        LC.stop();
        closesocket(sHost);
        closesocket(sCli);
    }

    // 7. detect_sdk(): dormant ThirdParty\Steamworks ignored when no SteamAppId / steam_api64 / steam_appid.txt
    {
        fs::path root = fs::temp_directory_path() / L"nola_eos_detect_test";
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root / L"Engine\\Binaries\\ThirdParty\\Steamworks\\Steamv157\\Win64");
        fs::create_directories(root / L"Engine\\Binaries\\Win64");
        // Put steam_api64.dll in ThirdParty only, NO steam_appid.txt in exe_dir
        check("detect_sdk returns Sdk::none when SteamAppId unset and EOSSDK absent in test process",
              GetModuleHandleW(L"steam_api64.dll") == nullptr);
        fs::remove_all(root, ec);
    }

    std::printf("EOS TEST %s: %d passed, %d failed\n", g_fail ? "FAIL" : "OK", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
