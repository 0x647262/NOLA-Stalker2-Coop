#include "s2x_log_sink.h"

#include <Windows.h>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::string read_all(const fs::path &p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static bool same_ntfs_file(const fs::path &a, const fs::path &b)
{
    HANDLE ha = CreateFileW(a.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE hb = CreateFileW(b.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (ha == INVALID_HANDLE_VALUE || hb == INVALID_HANDLE_VALUE)
    {
        if (ha != INVALID_HANDLE_VALUE)
            CloseHandle(ha);
        if (hb != INVALID_HANDLE_VALUE)
            CloseHandle(hb);
        return false;
    }
    BY_HANDLE_FILE_INFORMATION ia{}, ib{};
    BOOL oa = GetFileInformationByHandle(ha, &ia);
    BOOL ob = GetFileInformationByHandle(hb, &ib);
    CloseHandle(ha);
    CloseHandle(hb);
    return oa && ob && ia.dwVolumeSerialNumber == ib.dwVolumeSerialNumber && ia.nFileIndexHigh == ib.nFileIndexHigh &&
           ia.nFileIndexLow == ib.nFileIndexLow;
}

static void test_boot_flags_parser()
{
    const char *txt = "# comment\nlogkeep = 7\nlogue4ssall=1 # inline\nlogasync=0\nlogscrub=0\nother=123\n";
    auto f = nola::log::parse_boot_log_flags(txt);
    assert(f.keep == 7);
    assert(f.ue4ss_all == 1);
    assert(f.async == 0);
    assert(f.scrub == 0);
    auto def = nola::log::parse_boot_log_flags("");
    assert(def.scrub == 1);
}

static void test_sink_lifecycle_and_hot_reattach(const fs::path &root)
{
    fs::path dir = root / L"session";
    fs::create_directories(dir);
    SetEnvironmentVariableW(L"NOLA_LOG_DIR", dir.c_str());
    SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ID", nullptr);

    std::vector<std::pair<nola::LogLevel, std::string>> mirrored;
    bool ue4ssAll = false;

    std::wstring activePath;
    std::string sid;
    {
        nola::log::AsyncLogSink sink;
        nola::log::SinkCallbacks cbs;
        cbs.ue4ss_out = [&](nola::LogLevel lvl, const std::string &line) { mirrored.emplace_back(lvl, line); };
        cbs.ue4ss_all_enabled = [&]() { return ue4ssAll; };
        cbs.async_enabled = []() { return true; };
        sink.set_callbacks(std::move(cbs));

        nola::log::LogConfig cfg;
        cfg.keep = 20;
        assert(sink.start(cfg));
        assert(!sink.reattached());
        assert(sink.hardlink_ok());
        activePath = sink.active_wpath();
        sid = sink.session_id();
        assert(!activePath.empty());
        assert(sid.size() == 16);
        assert(same_ntfs_file(activePath, dir / L"nola.log"));

        sink.enqueue(nola::LogLevel::Info, "[NOLA:host] boot.log_file path=\"x\" id=" + sid, true);
        sink.enqueue(nola::LogLevel::Info, "[NOLA:host] info.only k=1");
        sink.enqueue(nola::LogLevel::Warn, "[NOLA:host] [WARN] warn.mirrored k=2");
        sink.enqueue(nola::LogLevel::Error, "[NOLA:host] [ERR] err.mirrored k=3");
        sink.flush("test");

        assert(mirrored.size() == 3);
        assert(mirrored[0].second.find("boot.log_file") != std::string::npos);
        assert(mirrored[1].second.find("warn.mirrored") != std::string::npos);
        assert(mirrored[2].second.find("err.mirrored") != std::string::npos);

        ue4ssAll = true;
        sink.enqueue(nola::LogLevel::Info, "[NOLA:host] info.all k=4");
        sink.stop_and_flush("shutdown");
        assert(mirrored.size() == 4);

        // Post-shutdown write (simulating gen0 Stub::say after stop_and_flush)
        sink.enqueue(nola::LogLevel::Info, "[NOLA:host] hot.reload ok=1", false);
    }

    // Gen 1 reattach via NOLA_LOG_ACTIVE_PATH + NOLA_LOG_ID
    {
        nola::log::AsyncLogSink sink2;
        assert(sink2.start());
        assert(sink2.reattached());
        assert(sink2.active_wpath() == activePath);
        assert(sink2.session_id() == sid);
        sink2.enqueue(nola::LogLevel::Info, "[NOLA:host] boot.hot_log id=" + sid, true);
        sink2.stop_and_flush("shutdown2");
    }

    std::string body = read_all(activePath);
    assert(body.find("[NOLA:host] info.only k=1") != std::string::npos);
    assert(body.find("[NOLA:host] hot.reload ok=1") != std::string::npos);
    assert(body.find("[NOLA:host] boot.hot_log id=" + sid) != std::string::npos);
    // Verify timestamp prefix on first line
    assert(body.size() > 25 && body[0] == '[' && body[5] == '-' && body[20] == '.');
}

static void test_logkeep_pruning(const fs::path &root)
{
    fs::path dir = root / L"prune";
    fs::create_directories(dir);
    for (int i = 1; i <= 5; ++i)
    {
        fs::path p =
            dir / (L"nola-100000000" + std::to_wstring(i) + L"-abcdef012345678" + std::to_wstring(i) + L".log");
        std::ofstream out(p, std::ios::binary);
        out << "old " << i << "\n";
        out.close();
        FILETIME ft{};
        ULARGE_INTEGER u{};
        u.QuadPart = 133000000000000000ULL + static_cast<uint64_t>(i) * 10000000ULL;
        ft.dwLowDateTime = u.LowPart;
        ft.dwHighDateTime = u.HighPart;
        HANDLE h = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE)
        {
            SetFileTime(h, nullptr, nullptr, &ft);
            CloseHandle(h);
        }
    }

    SetEnvironmentVariableW(L"NOLA_LOG_DIR", dir.c_str());
    SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ID", nullptr);

    nola::log::AsyncLogSink sink;
    nola::log::LogConfig cfg;
    cfg.keep = 3;
    assert(sink.start(cfg));
    sink.stop_and_flush("done");

    int countSession = 0;
    bool has5 = false;
    bool has1 = false;
    for (auto &ent : fs::directory_iterator(dir))
    {
        auto nm = ent.path().filename().wstring();
        if (nm.rfind(L"nola-", 0) == 0 && ent.path().extension() == L".log")
        {
            ++countSession;
            if (nm.find(L"1000000005") != std::wstring::npos)
                has5 = true;
            if (nm.find(L"1000000001") != std::wstring::npos)
                has1 = true;
        }
    }
    assert(countSession == 3);
    assert(has5);
    assert(!has1);
    assert(fs::exists(dir / L"nola.log"));
}

static void test_fallback_dir(const fs::path &root)
{
    fs::path fb = root / L"fallback";
    SetEnvironmentVariableW(L"NOLA_LOG_DIR", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ID", nullptr);

    nola::log::AsyncLogSink sink;
    nola::log::LogConfig cfg;
    cfg.primary_dir = L"\\\\?\\Z:\\nola_nonexistent_invalid_root_987654\\logs\\";
    cfg.fallback_dir = fb.wstring();
    cfg.respect_env_override = false;
    assert(sink.start(cfg));
    assert(sink.used_fallback());
    assert(sink.active_wpath().find(fb.wstring()) == 0);
    sink.stop_and_flush("done");
}

static void test_pii_scrubber_corpus()
{
    nola::log::SecretTable st;
    st.rebuild({"StalkerBob", "WORKSTATION-99", "Cool Stalker", "Al", "Jxy"});

    auto run = [&](std::string_view in) { return nola::log::scrub_line(in, st); };

    // 1. Short 1-3 char usernames in Tier-1 keys + user profile paths
    {
        std::string s = run("[NOLA:host] steam.ready user=Al name=\"Jxy\" nick=Bo host_name=PC disc_name=\"Xy\"");
        assert(s.find("user=<name>") != std::string::npos);
        assert(s.find("name=\"<name>\"") != std::string::npos);
        assert(s.find("nick=<name>") != std::string::npos);
        assert(s.find("host_name=<name>") != std::string::npos);
        assert(s.find("disc_name=\"<name>\"") != std::string::npos);
        assert(s.find("Al") == std::string::npos);
        assert(s.find("Jxy") == std::string::npos);
    }

    // 2. Spaced Windows/POSIX user profile paths, escaped logfmt paths, OneDrive, and UNC
    {
        std::string s1 =
            run("[NOLA:host] boot.log_file path=\"C:\\\\Users\\\\Alice Smith\\\\AppData\\\\Local\\\\nola.log\"");
        assert(s1.find("Alice Smith") == std::string::npos);
        assert(s1.find("\\\\Users\\\\<user>\\\\AppData") != std::string::npos);

        std::string s2 = run("[NOLA:host] fs.open p=C:/Users/Alice Smith/Documents/save.dat");
        assert(s2.find("Alice Smith") == std::string::npos);
        assert(s2.find("/Users/<user>/Documents") != std::string::npos);

        std::string s2b = run("[NOLA:host] fs.open p=C:\\\\Users\\\\Alice Smith\\\\Docs\\\\save.dat");
        assert(s2b.find("Alice") == std::string::npos);
        assert(s2b.find("Smith") == std::string::npos);
        assert(s2b.find("\\\\Users\\\\<user>\\\\Docs") != std::string::npos);

        std::string s3 = run("[NOLA:host] fs.sync dir=\"C:\\\\Users\\\\Jxy\\\\OneDrive - Acme Corp\\\\Saves\"");
        assert(s3.find("Jxy") == std::string::npos);
        assert(s3.find("Acme Corp") == std::string::npos);
        assert(s3.find("OneDrive - <org>") != std::string::npos);

        std::string s4 = run("[NOLA:host] fs.unc a=\\\\WORKSTATION-99\\share\\file b=//FILESRV-01/drop/x");
        assert(s4.find("WORKSTATION-99") == std::string::npos);
        assert(s4.find("FILESRV-01") == std::string::npos);
        assert(s4.find("\\\\<host>\\share\\file") != std::string::npos);
        assert(s4.find("//<host>/drop/x") != std::string::npos);
    }

    // 3. SteamID64, SteamID3, LobbyID, EOS hex PUID, emails, Bearer/JWT tokens, private flag keys
    {
        std::string s = run("[NOLA:host] net.peer id=76561198012345678 s3=[U:1:123456] lobby=109775241234567890 "
                            "puid=0002a1b2c3d4e5f60123456789abcdef mail=stalker.one@example.com "
                            "token=\"Bearer eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0In0.sigval1234\" "
                            "auth=\"Bearer secret_tok_987654321\" netpeer=203.0.113.5:7777 steamtag=myprivtag");
        assert(s.find("76561198012345678") == std::string::npos);
        assert(s.find("123456") == std::string::npos);
        assert(s.find("109775241234567890") == std::string::npos);
        assert(s.find("0002a1b2c3d4e5f60123456789abcdef") == std::string::npos);
        assert(s.find("stalker.one@example.com") == std::string::npos);
        assert(s.find("eyJhbGciOi") == std::string::npos);
        assert(s.find("secret_tok_987654321") == std::string::npos);
        assert(s.find("myprivtag") == std::string::npos);
        assert(s.find("id=<steamid>") != std::string::npos);
        assert(s.find("s3=<steamid>") != std::string::npos);
        assert(s.find("lobby=<lobby>") != std::string::npos);
        assert(s.find("puid=<puid>") != std::string::npos);
        assert(s.find("mail=<email>") != std::string::npos);
        assert(s.find("token=\"<token>\"") != std::string::npos);
        assert(s.find("auth=\"Bearer <token>\"") != std::string::npos);
        assert(s.find("netpeer=<redacted>") != std::string::npos);
        assert(s.find("steamtag=<redacted>") != std::string::npos);

        // Diagnostic 32-hex IDs (cid/guid/md5) stay verbatim; EOS 0002... PUIDs redact
        std::string sHex =
            run("[NOLA:host] vault.sync cid=a1b2c3d4e5f60123456789abcdef0123 guid=deadbeef0123456789abcdef01234567 "
                "host_cid=0002c3d4e5f60123456789abcdef0123 remote=0002a1b2c3d4e5f60123456789abcdef");
        assert(sHex.find("cid=a1b2c3d4e5f60123456789abcdef0123") != std::string::npos);
        assert(sHex.find("guid=deadbeef0123456789abcdef01234567") != std::string::npos);
        assert(sHex.find("host_cid=0002c3d4e5f60123456789abcdef0123") != std::string::npos);
        assert(sHex.find("remote=<puid>") != std::string::npos);
        assert(sHex.find("0002a1b2c3d4e5f60123456789abcdef") == std::string::npos);
    }

    // 4. IPv4 (pub vs lan vs preserved loopback/zero/bcast/versions) and IPv6 (redacted vs preserved ::1)
    {
        std::string s =
            run("[NOLA:host] net.addr pub=203.0.113.42:7777 lan1=192.168.1.5:7777 lan2=10.0.0.8 lan3=172.16.5.4 "
                "cgnat=100.64.1.2 ll=169.254.10.20 loop=127.0.0.1:7777 zero=0.0.0.0 bcast=255.255.255.255 "
                "ver=1.2.3.4 build=v2.3.4.5 v6=2001:db8::1 v6b=[fe80::1a2b:3c4d]:7777 v6l=::1 v6lb=[::1]:7777");
        assert(s.find("pub=<pub_ip>:7777") != std::string::npos);
        assert(s.find("lan1=<lan_ip>:7777") != std::string::npos);
        assert(s.find("lan2=<lan_ip>") != std::string::npos);
        assert(s.find("lan3=<lan_ip>") != std::string::npos);
        assert(s.find("cgnat=<lan_ip>") != std::string::npos);
        assert(s.find("ll=<lan_ip>") != std::string::npos);
        assert(s.find("loop=127.0.0.1:7777") != std::string::npos);
        assert(s.find("zero=0.0.0.0") != std::string::npos);
        assert(s.find("bcast=255.255.255.255") != std::string::npos);
        assert(s.find("ver=1.2.3.4") != std::string::npos);
        assert(s.find("build=v2.3.4.5") != std::string::npos);
        assert(s.find("v6=<ipv6>") != std::string::npos);
        assert(s.find("v6b=[<ipv6>]:7777") != std::string::npos);
        assert(s.find("v6l=::1") != std::string::npos);
        assert(s.find("v6lb=[::1]:7777") != std::string::npos);
        assert(s.find("203.0.113.42") == std::string::npos);
        assert(s.find("192.168.1.5") == std::string::npos);
        assert(s.find("2001:db8::1") == std::string::npos);
    }

    // 5. Logfmt keys preserved verbatim + runtime SecretTable matching (>= 4 chars, case-insensitive, multi-word)
    {
        std::string s = run(
            "[2026-12-11 22:00:00.123] [NOLA:host] [WARN] combat.hit max=4 net=steam pos=1.2,3.4,5.6 uid=123 dmg=45 "
            "msg=\"stalkerbob on workstation-99 met Cool Stalker\"");
        assert(s.find("[2026-12-11 22:00:00.123] [NOLA:host] [WARN] combat.hit") == 0);
        assert(s.find("max=4 net=steam pos=1.2,3.4,5.6 uid=123 dmg=45") != std::string::npos);
        assert(s.find("stalkerbob") == std::string::npos);
        assert(s.find("workstation-99") == std::string::npos);
        assert(s.find("Cool Stalker") == std::string::npos);
        assert(s.find("msg=\"<name> on <name> met <name>\"") != std::string::npos);
    }
}

static void test_dual_pipe_scrub_and_reports(const fs::path &root)
{
    fs::path dir = root / L"reports";
    fs::create_directories(dir);
    SetEnvironmentVariableW(L"NOLA_LOG_DIR", dir.c_str());
    SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ID", nullptr);

    std::vector<std::string> mirrored;
    std::wstring report1, report2;
    {
        nola::log::AsyncLogSink sink;
        nola::log::SinkCallbacks cbs;
        cbs.ue4ss_out = [&](nola::LogLevel, const std::string &line) { mirrored.push_back(line); };
        cbs.async_enabled = []() { return true; };
        sink.set_callbacks(std::move(cbs));
        sink.add_secret("StalkerBob");

        nola::log::LogConfig cfg;
        cfg.keep = 20;
        assert(sink.start(cfg));

        // 1. Verify BOTH file AND UE4SS dual-pipe mirror receive scrubbed lines
        sink.enqueue(nola::LogLevel::Warn,
                     "[NOLA:host] [WARN] boot.path path=\"C:\\\\Users\\\\Alice Smith\\\\nola.log\" "
                     "peer=203.0.113.99:7777 msg=\"StalkerBob joined\"",
                     true);
        // Also write a line with a persona registered AFTER the line was written (re-scrubbed on report!)
        sink.enqueue(nola::LogLevel::Info, "[NOLA:host] chat.say msg=\"LateSecretPersona waved\"");
        sink.flush("dual_pipe");

        assert(!mirrored.empty());
        assert(mirrored[0].find("Alice Smith") == std::string::npos);
        assert(mirrored[0].find("203.0.113.99") == std::string::npos);
        assert(mirrored[0].find("StalkerBob") == std::string::npos);
        assert(mirrored[0].find("<user>") != std::string::npos);
        assert(mirrored[0].find("<pub_ip>:7777") != std::string::npos);

        // 2. Register late secret and request phase-2 report with short 0.05s timer (re-trigger coalesces)
        sink.add_secret("LateSecretPersona");
        sink.request_report("# Report\nuser=Al ip=203.0.113.77\n", 0.25);
        sink.request_report("# Report Updated\nuser=Jxy ip=203.0.113.88\n", 0.05);
        for (int i = 0; i < 60 && sink.last_report_wpath().empty(); ++i)
            Sleep(25);
        report1 = sink.last_report_wpath();
        assert(!report1.empty() && fs::exists(report1));
        std::string r1 = read_all(report1);
        assert(r1.find("# Report Updated") != std::string::npos);
        assert(r1.find("user=<name> ip=<pub_ip>") != std::string::npos);
        assert(r1.find("203.0.113.88") == std::string::npos);
        assert(r1.find("LateSecretPersona") == std::string::npos);
        assert(r1.find("Alice Smith") == std::string::npos);

        // 3. Pre-create 21 older report files to test 20-report pruning + stop_and_flush finalization of pending report
        for (int i = 1; i <= 21; ++i)
        {
            fs::path oldp = dir / (L"nola_report_100000" + std::to_wstring(10 + i) + L".txt");
            std::ofstream o(oldp, std::ios::binary);
            o << "old report " << i << "\n";
            o.close();
            FILETIME ft{};
            ULARGE_INTEGER u{};
            u.QuadPart = 133000000000000000ULL + static_cast<uint64_t>(i) * 10000000ULL;
            ft.dwLowDateTime = u.LowPart;
            ft.dwHighDateTime = u.HighPart;
            HANDLE h = CreateFileW(oldp.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                SetFileTime(h, nullptr, nullptr, &ft);
                CloseHandle(h);
            }
        }
        // Queue a 60s report and immediately call stop_and_flush -> must finalize before closing handle!
        sink.request_report("# Shutdown Report\npeer=198.51.100.9\n", 60.0);
        sink.stop_and_flush("shutdown_with_pending_report");
        report2 = sink.last_report_wpath();
        assert(!report2.empty() && report2 != report1 && fs::exists(report2));
        std::string r2 = read_all(report2);
        assert(r2.find("# Shutdown Report") != std::string::npos);
        assert(r2.find("peer=<pub_ip>") != std::string::npos);
        assert(r2.find("198.51.100.9") == std::string::npos);

        int repCount = 0;
        for (auto &ent : fs::directory_iterator(dir))
        {
            auto nm = ent.path().filename().wstring();
            if (nm.rfind(L"nola_report_", 0) == 0 && ent.path().extension() == L".txt")
                ++repCount;
        }
        assert(repCount == 20);
    }
}

int main()
{
    fs::path tmp = fs::temp_directory_path() / L"nola_log_test_tmp";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp);

    test_boot_flags_parser();
    test_sink_lifecycle_and_hot_reattach(tmp);
    test_logkeep_pruning(tmp);
    test_fallback_dir(tmp);
    test_pii_scrubber_corpus();
    test_dual_pipe_scrub_and_reports(tmp);

    SetEnvironmentVariableW(L"NOLA_LOG_DIR", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ID", nullptr);
    fs::remove_all(tmp, ec);
    std::puts("LOG TEST OK");
    return 0;
}
