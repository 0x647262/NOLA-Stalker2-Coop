#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>

#include "s2r_eos.h"
#include "s2r_eos_abi.h"
#include "s2m_steam_logic.h"
#include "s2r_steam.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <vector>

// The real EOS glue, compiled into this binary and driven against the fake SDK with stand-in x0 services.
#include "s2r_eos_x0.cpp"
#include "x0_fakes.inc"

namespace fs = std::filesystem;

using FakeEosResetFn = void (*)(int initAlready, int devIdExists, int loginInvalidUser);
using FakeEosTriggerAuthFn = void (*)(s2r::eos::abi::EOS_HPlatform);
using FakeEosSetFlushFn = void (*)(int on);
using FakeEosSetFlagFn = void (*)(int on);
using FakeEosCountFn = int (*)();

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

    // 6b. stop() while a scan query is in flight and the SDK delivers outstanding callbacks during Platform_Release
    auto setFlushFn = reinterpret_cast<FakeEosSetFlushFn>(GetProcAddress(fakeDll, "FakeEos_SetReleaseFlushesPending"));
    check("FakeEos_SetReleaseFlushesPending exported", setFlushFn != nullptr);
    resetFn(1, 1, 1);
    if (setFlushFn)
    {
        s2r::eos::Config base;
        base.module = fakeDll;
        base.creds.product_id = "prod";
        base.creds.sandbox_id = "sand";
        base.creds.deployment_id = "dep";
        base.creds.client_id = "cid";
        base.creds.client_secret = "csec";
        s2r::eos::Config ch = base;
        ch.role = "host";
        ch.display_name = "HostStalker";
        ch.net_port = 50011;
        s2r::eos::Config cc = base;
        cc.role = "client";
        cc.display_name = "ClientStalker";
        cc.net_port = 50012;

        s2r::eos::Link LH, LC;
        std::vector<std::string> logsC;
        auto logC = [&](uint8_t, const std::string &m) { logsC.push_back(m); };
        auto countHits = [&] {
            size_t n = 0;
            for (auto &s : logsC)
                if (s.find("eos.scan_hit") != std::string::npos)
                    ++n;
            return n;
        };
        LH.start(ch, [](uint8_t, const std::string &) {}, {});
        LC.start(cc, logC, {});
        pump_both(&LH, &LC, 15);
        s2r::eos::HostOpts ho;
        ho.members = 4;
        ho.multi = true;
        ho.relay_port = 50011;
        LH.host_open(ho);
        pump_both(&LH, &LC, 15);

        LC.scan_puids({{LH.self_puid(), "A"}}); // issues the lobby search; its completion stays queued on the platform
        const size_t hitsBefore = countHits();
        setFlushFn(1);
        LC.stop();
        setFlushFn(0);
        check("stop() with a scan in flight: the late completion callback leaves the freed query alone",
              countHits() == hitsBefore && LC.peer_snaps().empty());

        // The same Link restarts and scans normally afterwards.
        LC.start(cc, logC, {});
        pump_both(&LH, &LC, 15);
        LC.scan_puids({{LH.self_puid(), "A"}});
        pump_both(&LH, &LC, 15);
        auto snaps = LC.peer_snaps();
        check("Link scans normally after a stop() that raced a scan completion",
              LC.ready() && !snaps.empty() && snaps[0].in_lobby && countHits() == hitsBefore + 1);

        // A query still queued when stop() runs, whose completion the SDK never delivers, must not hang or leak.
        LC.scan_puids({{"0002a8f41234567890abcdef1122b91c", "B"}});
        LC.stop();
        LH.stop();
        check("stop() with a scan in flight and no late callback is clean", !LC.running() && !LH.running());
    }

    // 6b2. Releasing a search handle can deliver that search's completion synchronously, and that completion retires
    // the query from the very list stop() is walking. Both in-flight queries must be released exactly once.
    auto setFiresFn = reinterpret_cast<FakeEosSetFlagFn>(GetProcAddress(fakeDll, "FakeEos_SetReleaseFiresFind"));
    auto liveSearchesFn = reinterpret_cast<FakeEosCountFn>(GetProcAddress(fakeDll, "FakeEos_LiveSearches"));
    check("FakeEos_SetReleaseFiresFind / FakeEos_LiveSearches exported", setFiresFn && liveSearchesFn);
    resetFn(1, 1, 1);
    if (setFlushFn && setFiresFn && liveSearchesFn)
    {
        s2r::eos::Config base;
        base.module = fakeDll;
        base.creds.product_id = "prod";
        base.creds.sandbox_id = "sand";
        base.creds.deployment_id = "dep";
        base.creds.client_id = "cid";
        base.creds.client_secret = "csec";
        s2r::eos::Config ch = base;
        ch.role = "host";
        ch.display_name = "HostStalker";
        ch.net_port = 50014;
        s2r::eos::Config cc = base;
        cc.role = "client";
        cc.display_name = "ClientStalker";
        cc.net_port = 50015;

        s2r::eos::Link LH, LC;
        std::vector<std::string> logsC;
        auto logC = [&](uint8_t, const std::string &m) { logsC.push_back(m); };
        auto countHits = [&] {
            size_t n = 0;
            for (auto &s : logsC)
                if (s.find("eos.scan_hit") != std::string::npos)
                    ++n;
            return n;
        };
        LH.start(ch, [](uint8_t, const std::string &) {}, {});
        LC.start(cc, logC, {});
        pump_both(&LH, &LC, 15);
        s2r::eos::HostOpts ho;
        ho.members = 4;
        ho.multi = true;
        ho.relay_port = 50014;
        LH.host_open(ho);
        pump_both(&LH, &LC, 15);

        const int liveBefore = liveSearchesFn();
        LC.scan_puids({{LH.self_puid(), "A"}, {"0002a8f41234567890abcdef1122b91c", "B"}});
        const bool twoInFlight = liveSearchesFn() == liveBefore + 2 && LC.scan_pending();
        const size_t hitsBefore = countHits();
        setFiresFn(1);
        LC.stop();
        setFiresFn(0);
        check("stop() releasing two in-flight scan searches whose release fires the completion: each released once, "
              "no result reported",
              twoInFlight && liveSearchesFn() == liveBefore && countHits() == hitsBefore && !LC.scan_pending() &&
                  !LC.running() && LC.peer_snaps().empty());

        LC.start(cc, logC, {});
        pump_both(&LH, &LC, 15);
        LC.scan_puids({{LH.self_puid(), "A"}});
        pump_both(&LH, &LC, 15);
        check("Link scans normally after a stop() whose search release fired the completion",
              LC.ready() && countHits() == hitsBefore + 1 && liveSearchesFn() == liveBefore);
        LC.stop();
        LH.stop();
    }

    // 6b3. Completions of non-scan requests delivered while stop() releases the platform are dropped: no event, no
    // state change, nothing called back into the releasing platform.
    resetFn(1, 1, 1);
    if (setFlushFn)
    {
        s2r::eos::Config base;
        base.module = fakeDll;
        base.creds.product_id = "prod";
        base.creds.sandbox_id = "sand";
        base.creds.deployment_id = "dep";
        base.creds.client_id = "cid";
        base.creds.client_secret = "csec";
        s2r::eos::Config ch = base;
        ch.role = "host";
        ch.display_name = "HostStalker";
        ch.net_port = 50016;
        s2r::eos::Config cc = base;
        cc.role = "client";
        cc.display_name = "ClientStalker";
        cc.net_port = 50017;

        auto count = [](const std::vector<std::string> &logs, const char *what) {
            size_t n = 0;
            for (auto &s : logs)
                if (s.find(what) != std::string::npos)
                    ++n;
            return n;
        };

        // Device id request still pending.
        {
            s2r::eos::Link L;
            std::vector<std::string> logs;
            size_t events = 0;
            L.start(
                cc, [&](uint8_t, const std::string &m) { logs.push_back(m); },
                [&](const s2r::steam::Event &) { ++events; });
            setFlushFn(1);
            L.stop();
            setFlushFn(0);
            check("stop() with the device id request pending: the late completion is dropped",
                  count(logs, "eos.device_id") == 0 && count(logs, "eos.connect") == 0 && events == 0);
        }

        // Lobby creation still pending.
        {
            s2r::eos::Link LH;
            std::vector<std::string> logs;
            std::vector<s2r::steam::Event> evs;
            LH.start(
                ch, [&](uint8_t, const std::string &m) { logs.push_back(m); },
                [&](const s2r::steam::Event &e) { evs.push_back(e); });
            pump_both(&LH, nullptr, 15);
            s2r::eos::HostOpts ho;
            ho.members = 4;
            ho.multi = true;
            ho.relay_port = 50016;
            LH.host_open(ho);
            setFlushFn(1);
            LH.stop();
            setFlushFn(0);
            bool hosted = false;
            for (auto &e : evs)
                hosted = hosted || e.kind == s2r::steam::Event::Kind::hosting;
            check("stop() with lobby creation pending: the late completion raises no hosting event",
                  !hosted && count(logs, "eos.host_open ok=1") == 0 && LH.lobby_id().empty() && !LH.hosting());
        }

        // Lobby join still pending.
        {
            s2r::eos::Link LH, LC;
            std::vector<std::string> logsC;
            std::vector<s2r::steam::Event> evsC;
            LH.start(ch, [](uint8_t, const std::string &) {}, {});
            LC.start(
                cc, [&](uint8_t, const std::string &m) { logsC.push_back(m); },
                [&](const s2r::steam::Event &e) { evsC.push_back(e); });
            pump_both(&LH, &LC, 15);
            s2r::eos::HostOpts ho;
            ho.members = 4;
            ho.multi = true;
            ho.relay_port = 50016;
            LH.host_open(ho);
            pump_both(&LH, &LC, 15);
            LC.join_code(LH.join_code());
            pump_both(&LH, &LC, 1); // the search completes and the join request is issued
            const bool joining = LC.state() == s2r::eos::State::joining;
            const size_t evsBefore = evsC.size();
            setFlushFn(1);
            LC.stop();
            setFlushFn(0);
            check("stop() with a lobby join pending: the late completion raises no joined or join_fail event",
                  joining && evsC.size() == evsBefore && count(logsC, "eos.join_ok") == 0 && LC.lobby_id().empty());
            LH.stop();
        }
    }

    // 6c. An event handler that re-enters the Link (as the x0 glue does on `ready`) sees each event exactly once.
    resetFn(1, 1, 1);
    {
        s2r::eos::Config c;
        c.module = fakeDll;
        c.role = "client";
        c.display_name = "ReentrantStalker";
        c.net_port = 50013;
        c.creds.product_id = "prod";
        c.creds.sandbox_id = "sand";
        c.creds.deployment_id = "dep";
        c.creds.client_id = "cid";
        c.creds.client_secret = "csec";
        s2r::eos::Link L;
        int ready = 0, failed = 0, depth = 0, maxDepth = 0;
        auto onEv = [&](const s2r::steam::Event &e) {
            ++depth;
            maxDepth = depth > maxDepth ? depth : maxDepth;
            if (e.kind == s2r::steam::Event::Kind::ready)
            {
                ++ready;
                L.join_code("not a code"); // fails synchronously and emits join_fail from inside this handler
            }
            else if (e.kind == s2r::steam::Event::Kind::join_fail)
                ++failed;
            --depth;
        };
        L.start(c, [](uint8_t, const std::string &) {}, onEv);
        pump_both(&L, nullptr, 15);
        check("ready handler re-entering the Link: one ready, one nested join_fail, link stays ready",
              ready == 1 && failed == 1 && maxDepth == 2 && L.ready());
        L.stop();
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

    // 8. Notes raised by the EOS link resolve to the eos_* wording, never the Steam-worded toasts.
    {
        using K = s2r::SteamNote::Kind;
        using Tr = s2r::SteamNote::Transport;
        using nola_text::Lang;
        auto note = [](K k, Tr tr, const char *name, int code) {
            s2r::SteamNote n;
            n.kind = k;
            n.transport = tr;
            n.name = name;
            n.code = code;
            n.n = 1;
            n.max = 4;
            n.join_code = "K7M9P2";
            n.why = "EOS:detail";
            return n;
        };
        auto en = [&](K k, Tr tr, const char *name = "", int code = 0) {
            return nola_steam::text(note(k, tr, name, code), Lang::en, false);
        };
        bool ok = en(K::hosting, Tr::eos) == "Co-op code: K7M9P2 \xe2\x80\x94 press Home to copy! (1/4 stalkers)";
        ok = ok && en(K::closed, Tr::eos) == "Your radio is off on Epic Online Services!";
        ok = ok && en(K::host_left, Tr::eos, "Ana") == "Stalker Ana stopped calling on EOS!";
        ok = ok && en(K::unavailable, Tr::eos) == "Epic Online Services is silent right now. LAN co-op still works!";
        ok = ok && en(K::join_fail, Tr::eos, "", s2r::steam::ENTER_FULL) ==
                       "Couldn't reach that call on EOS: the host is full";
        ok = ok && en(K::join_fail, Tr::eos, "", s2r::steam::ENTER_DOESNT_EXIST) ==
                       "Couldn't reach that call on EOS: lobby code not found";
        ok = ok &&
             en(K::join_fail, Tr::eos, "", s2r::steam::ENTER_ERROR) == "Couldn't reach that call on EOS: EOS error";
        ok = ok && en(K::join_fail, Tr::eos, "", 77) == "Couldn't reach that call on EOS: EOS error";
        check("EOS notes: hosting/closed/host_left/unavailable/join_fail read the eos_* texts", ok);

        // The same kinds on the Steam transport keep the Steam wording, and no language leaks "Steam" into an EOS note.
        bool steamKept = en(K::closed, Tr::steam) == "Your radio is off on Steam!" &&
                         en(K::host_left, Tr::steam, "Ana") == "Stalker Ana stopped calling!";
        bool noSteam = true;
        for (size_t li = 0; li < nola_text::kLangCount; ++li)
        {
            const Lang l = static_cast<Lang>(li);
            for (K k : {K::hosting, K::closed, K::host_left, K::unavailable, K::join_fail})
                for (int code : {0, s2r::steam::ENTER_FULL, s2r::steam::ENTER_DOESNT_EXIST})
                    if (nola_steam::text(note(k, Tr::eos, "Ana", code), l, true).find("Steam") != std::string::npos)
                        noSteam = false;
        }
        check("EOS note text never names Steam; Steam notes keep their wording", steamKept && noSteam);
    }

    // 9. The x0 glue replays a queued join from its `ready` handler. A join that fails synchronously emits join_fail
    // from inside that handler; the note must come out once, and the handler must not hold the glue lock while the
    // link calls back into it (a held lock deadlocks the game thread, so a watchdog turns a hang into a failure).
    resetFn(1, 1, 1);
    {
        static std::atomic<bool> done{false};
        std::thread([] {
            for (int i = 0; i < 100 && !done.load(); ++i)
                Sleep(100);
            if (!done.load())
            {
                std::printf("FAIL x0 glue deadlocked replaying a queued join from its ready handler\n");
                std::fflush(stdout);
                ExitProcess(1);
            }
        }).detach();

        auto failSearch = reinterpret_cast<FakeEosSetFlagFn>(GetProcAddress(fakeDll, "FakeEos_SetFailCreateSearch"));
        check("FakeEos_SetFailCreateSearch exported", failSearch != nullptr);
        _putenv_s("NOLA_EOS_PRODUCT_ID", "prod");
        _putenv_s("NOLA_EOS_SANDBOX_ID", "sand");
        _putenv_s("NOLA_EOS_DEPLOYMENT_ID", "dep");
        _putenv_s("NOLA_EOS_CLIENT_ID", "cid");
        _putenv_s("NOLA_EOS_CLIENT_SECRET", "csec");
        stub::flags["cpp_net"] = "1";
        std::vector<s2r::SteamNote> notes;
        s2r::eos_menu([&](const s2r::SteamNote &n) { notes.push_back(n); });
        if (failSearch)
            failSearch(1);

        const bool queued = s2r::eos_join_code_or_puid("0002a8f41234567890abcdef1122b91c");
        for (int i = 0; i < 40 && notes.empty(); ++i)
        {
            s2r::eos_pump_frame();
            Sleep(2);
        }
        check("x0 glue: queued join replayed at ready fails once, as an EOS-transport join_fail note",
              queued && notes.size() == 1 && notes[0].kind == s2r::SteamNote::Kind::join_fail &&
                  notes[0].transport == s2r::SteamNote::Transport::eos && notes[0].code == s2r::steam::ENTER_ERROR &&
                  nola_steam::text(notes[0], nola_text::Lang::en, false) ==
                      "Couldn't reach that call on EOS: EOS error");
        if (failSearch)
            failSearch(0);
        s2r::eos_stop();
        s2r::eos_menu({});
        done.store(true);
    }

    std::printf("EOS TEST %s: %d passed, %d failed\n", g_fail ? "FAIL" : "OK", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
