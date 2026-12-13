#include "nola_fmt.h"
#include "nola_loglevel.h"
#include "s2x_log_sink.h"

#include <Windows.h>
#include <algorithm>
#include <cassert>
#include <ctime>
#include <cstdio>
#include <filesystem>
#include <atomic>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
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
    std::mutex evMu;
    std::vector<nola::log::ReportEvent> events;
    {
        nola::log::AsyncLogSink sink;
        nola::log::SinkCallbacks cbs;
        cbs.ue4ss_out = [&](nola::LogLevel, const std::string &line) { mirrored.push_back(line); };
        cbs.async_enabled = []() { return true; };
        cbs.on_report = [&](const nola::log::ReportEvent &ev) {
            std::lock_guard<std::mutex> lk(evMu);
            events.push_back(ev);
        };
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

        // 2. The first report file lands as soon as the lines queued before the request are on disk, carrying them
        // (including the request marker); the same path is rewritten once the delay passes.
        sink.add_secret("LateSecretPersona");
        sink.enqueue(nola::LogLevel::Warn, "[NOLA:host] [WARN] log.report_queued trigger=test");
        sink.request_report("# Report\nuser=Al ip=203.0.113.77\n", 1.5);
        for (int i = 0; i < 200 && sink.last_report_wpath().empty(); ++i)
            Sleep(25);
        report1 = sink.last_report_wpath();
        assert(!report1.empty() && fs::exists(report1));
        assert(sink.pending_reports() == 1);
        std::string r1 = read_all(report1);
        assert(r1.find("# Report") != std::string::npos);
        assert(r1.find("log.report_queued trigger=test") != std::string::npos);
        assert(r1.find("user=<name> ip=<pub_ip>") != std::string::npos);
        assert(r1.find("203.0.113.77") == std::string::npos);
        assert(r1.find("LateSecretPersona") == std::string::npos);
        assert(r1.find("Alice Smith") == std::string::npos);
        assert(r1.find("after.press") == std::string::npos);

        sink.enqueue(nola::LogLevel::Info, "[NOLA:host] after.press k=1");
        for (int i = 0; i < 400 && sink.pending_reports() != 0; ++i)
            Sleep(25);
        assert(sink.pending_reports() == 0);
        assert(sink.last_report_wpath() == report1);
        std::string r1b = read_all(report1);
        assert(r1b.find("after.press k=1") != std::string::npos);
        assert(r1b.find("log.report_queued trigger=test") != std::string::npos);
        assert(r1b.find("user=<name> ip=<pub_ip>") != std::string::npos);
        int repsNow = 0;
        for (auto &ent : fs::directory_iterator(dir))
            repsNow += ent.path().filename().wstring().rfind(L"nola_report_", 0) == 0 ? 1 : 0;
        assert(repsNow == 1);
        {
            std::lock_guard<std::mutex> lk(evMu);
            assert(events.size() == 2);
            assert(events[0].first && !events[0].last && events[0].ok && events[0].newly_saved);
            assert(!events[1].first && events[1].last && events[1].ok && !events[1].newly_saved);
            assert(events[0].path == report1 && events[1].path == report1);
        }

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
        assert(sink.pending_reports() == 0);
        {
            std::lock_guard<std::mutex> lk(evMu);
            assert(events.back().path == report2 && events.back().ok && events.back().last && events.back().shutdown);
        }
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

static int count_reports(const fs::path &dir)
{
    int n = 0;
    for (auto &ent : fs::directory_iterator(dir))
    {
        auto nm = ent.path().filename().wstring();
        if (nm.rfind(L"nola_report_", 0) == 0 && ent.path().extension() == L".txt" && ent.is_regular_file())
            ++n;
    }
    return n;
}

static void reset_log_env(const fs::path &dir)
{
    SetEnvironmentVariableW(L"NOLA_LOG_DIR", dir.c_str());
    SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ID", nullptr);
}

// The first file must not wait for the queue to run dry: a producer keeps the queue full while the request is made.
static void test_report_first_file_while_queue_refills(const fs::path &root)
{
    fs::path dir = root / L"report_busy";
    fs::create_directories(dir);
    reset_log_env(dir);

    nola::log::AsyncLogSink sink;
    nola::log::SinkCallbacks cbs;
    cbs.async_enabled = []() { return true; };
    cbs.on_sent = [](uint64_t, uint64_t) { Sleep(10); }; // slow disk: each 256-line batch takes >= 10 ms
    sink.set_callbacks(std::move(cbs));
    nola::log::LogConfig cfg;
    assert(sink.start(cfg));

    sink.enqueue(nola::LogLevel::Info, "[NOLA:host] pre.press marker=early");
    std::atomic<bool> stop{false};
    std::thread producer([&] {
        unsigned n = 0;
        while (!stop.load())
            sink.enqueue(nola::LogLevel::Info, "[NOLA:host] filler n=" + std::to_string(++n));
    });
    Sleep(150);
    // Warn lines survive the soft cap, so the marker is queued however full the queue is.
    sink.enqueue(nola::LogLevel::Warn, "[NOLA:host] [WARN] log.report_queued trigger=busy");
    assert(sink.request_report("# Busy Report\n", 60.0));
    for (int i = 0; i < 200 && sink.last_report_wpath().empty(); ++i)
        Sleep(25);
    const std::wstring path = sink.last_report_wpath();
    stop.store(true);
    producer.join();
    assert(!path.empty() && fs::exists(path));
    std::string body = read_all(path);
    assert(body.find("# Busy Report") != std::string::npos);
    assert(body.find("pre.press marker=early") != std::string::npos);
    assert(body.find("log.report_queued trigger=busy") != std::string::npos);
    assert(sink.pending_reports() == 1); // the 60 s rewrite is still waiting

    // Shutdown rewrites the same file with what was logged since, with no worker thread left to do it.
    sink.enqueue(nola::LogLevel::Info, "[NOLA:host] late.line k=9");
    sink.stop_and_flush("test");
    assert(sink.pending_reports() == 0);
    assert(sink.last_report_wpath() == path);
    assert(read_all(path).find("late.line k=9") != std::string::npos);
    assert(count_reports(dir) == 1);
    assert(!sink.request_report("# After stop\n", 0.0));
}

// Only the first failure and the first success are news; a rewrite that fails once the file exists is not.
static void test_report_failure_events(const fs::path &root)
{
    {
        fs::path dir = root / L"report_fail_first";
        fs::create_directories(dir);
        reset_log_env(dir);
        // A directory squatting on the minted name makes the write fail.
        const auto now = static_cast<long long>(std::time(nullptr));
        for (long long e = now - 2; e <= now + 4; ++e)
            fs::create_directories(dir / (L"nola_report_" + std::to_wstring(e) + L".txt"));

        std::mutex mu;
        std::vector<nola::log::ReportEvent> events;
        nola::log::AsyncLogSink sink;
        nola::log::SinkCallbacks cbs;
        cbs.async_enabled = []() { return true; };
        cbs.on_report = [&](const nola::log::ReportEvent &ev) {
            std::lock_guard<std::mutex> lk(mu);
            events.push_back(ev);
        };
        sink.set_callbacks(std::move(cbs));
        assert(sink.start());
        assert(sink.request_report("# Fail\n", 0.0));
        for (int i = 0; i < 200 && sink.pending_reports() != 0; ++i)
            Sleep(25);
        sink.stop_and_flush("test");
        std::lock_guard<std::mutex> lk(mu);
        assert(events.size() == 1);
        assert(events[0].first && events[0].last && !events[0].ok && !events[0].newly_saved);
        assert(sink.last_report_wpath().empty());
    }
    {
        fs::path dir = root / L"report_fail_rewrite";
        fs::create_directories(dir);
        reset_log_env(dir);
        std::mutex mu;
        std::vector<nola::log::ReportEvent> events;
        nola::log::AsyncLogSink sink;
        nola::log::SinkCallbacks cbs;
        cbs.async_enabled = []() { return true; };
        cbs.on_report = [&](const nola::log::ReportEvent &ev) {
            std::lock_guard<std::mutex> lk(mu);
            events.push_back(ev);
        };
        sink.set_callbacks(std::move(cbs));
        assert(sink.start());
        assert(sink.request_report("# Rewrite\n", 60.0));
        for (int i = 0; i < 200 && sink.last_report_wpath().empty(); ++i)
            Sleep(25);
        const std::wstring path = sink.last_report_wpath();
        assert(!path.empty());
        // Break the target between the two passes.
        std::error_code ec;
        fs::remove(path, ec);
        fs::create_directories(path);
        sink.stop_and_flush("test");
        std::lock_guard<std::mutex> lk(mu);
        assert(events.size() == 2);
        assert(events[0].first && events[0].ok && events[0].newly_saved);
        assert(!events[1].first && events[1].last && !events[1].ok && !events[1].newly_saved);
    }
}

// Many presses in a row: every press gets its own file, and pruning keeps the folder at the report limit.
static void test_report_burst_stays_bounded(const fs::path &root)
{
    fs::path dir = root / L"report_burst";
    fs::create_directories(dir);
    reset_log_env(dir);
    std::mutex mu;
    std::vector<std::wstring> paths;
    nola::log::AsyncLogSink sink;
    nola::log::SinkCallbacks cbs;
    cbs.async_enabled = []() { return true; };
    cbs.on_report = [&](const nola::log::ReportEvent &ev) {
        std::lock_guard<std::mutex> lk(mu);
        if (ev.ok)
            paths.push_back(ev.path);
    };
    sink.set_callbacks(std::move(cbs));
    assert(sink.start());
    for (int i = 0; i < 30; ++i)
    {
        assert(sink.request_report("# Burst " + std::to_string(i) + "\n", 0.0));
        for (int w = 0; w < 400 && sink.pending_reports() != 0; ++w)
            Sleep(5);
        assert(sink.pending_reports() == 0);
    }
    sink.stop_and_flush("test");
    std::sort(paths.begin(), paths.end());
    assert(paths.size() == 30);
    assert(std::adjacent_find(paths.begin(), paths.end()) == paths.end());
    assert(count_reports(dir) == nola::log::AsyncLogSink::kKeepReports);
}

// Presses that arrive before the earlier one has produced its first file replace it instead of piling up.
static void test_report_coalesces_before_first_file(const fs::path &root)
{
    fs::path dir = root / L"report_coalesce";
    fs::create_directories(dir);
    reset_log_env(dir);
    nola::log::AsyncLogSink sink;
    nola::log::SinkCallbacks cbs;
    cbs.async_enabled = []() { return true; };
    std::atomic<bool> hold{true};
    cbs.ue4ss_out = [&](nola::LogLevel, const std::string &) {
        while (hold.load())
            Sleep(1);
    };
    sink.set_callbacks(std::move(cbs));
    assert(sink.start());
    // The worker blocks inside the mirror callback, so the requests below land before any report pass can run.
    sink.enqueue(nola::LogLevel::Warn, "[NOLA:host] [WARN] stuck.line k=1");
    Sleep(100);
    assert(sink.request_report("# First\n", 60.0));
    assert(sink.request_report("# Second\n", 60.0));
    assert(sink.pending_reports() == 1);
    hold.store(false);
    for (int i = 0; i < 200 && sink.last_report_wpath().empty(); ++i)
        Sleep(25);
    const std::wstring path = sink.last_report_wpath();
    assert(!path.empty());
    std::string body = read_all(path);
    assert(body.find("# Second") != std::string::npos);
    assert(body.find("# First") == std::string::npos);
    sink.stop_and_flush("test");
    assert(count_reports(dir) == 1);
}

// Redaction table tiers: reserved trusted names, a bounded LAN tier, stop-words, bare peer hosts.
static void test_secret_tiers(const fs::path &root)
{
    using nola::log::SecretTable;
    using nola::log::SecretTier;

    assert(SecretTable::peer_host_name("my-ddns.example.net:7779") == "my-ddns.example.net");
    assert(SecretTable::peer_host_name("  Friend.DynDNS.org ") == "friend.dyndns.org");
    assert(SecretTable::peer_host_name("[box.example.org]:7779") == "box.example.org");
    assert(SecretTable::peer_host_name("192.168.1.5:7779").empty());
    assert(SecretTable::peer_host_name("203.0.113.9").empty());
    assert(SecretTable::peer_host_name("[::1]:7779").empty());
    assert(SecretTable::peer_host_name("fe80::1a2b:3c4d").empty());
    assert(SecretTable::peer_host_name("localhost:7779").empty());
    assert(SecretTable::peer_host_name("lan").empty()); // too short to register

    fs::path dir = root / L"secrets";
    fs::create_directories(dir);
    reset_log_env(dir);
    nola::log::AsyncLogSink sink;
    nola::log::SinkCallbacks cbs;
    cbs.async_enabled = []() { return true; };
    sink.set_callbacks(std::move(cbs));
    assert(sink.start());

    // LAN names (discovery replies) in a scan list and a wire-mismatch line.
    sink.add_secret("DESKTOP-TEST99", SecretTier::Lan);
    // Configured DDNS peer, registered as host:port.
    sink.add_peer_secret("my-ddns.example.net:7779");
    sink.add_peer_secret("192.168.1.5:7779");
    // Generic words from the LAN would blank ordinary log text.
    sink.add_secret("Server", SecretTier::Lan);
    sink.add_secret("Client", SecretTier::Lan);
    sink.add_secret("host", SecretTier::Lan);

    sink.enqueue(nola::LogLevel::Info,
                 "[NOLA:client] menu.scan port=7779 hosts=1 list=\"DESKTOP-TEST99@192.168.1.5:7779(1/5,37ms)\" "
                 "err=none");
    sink.enqueue(nola::LogLevel::Warn,
                 "[NOLA:client] [WARN] menu.wire_mismatch via=lan local=aa peer=bb host=\"DESKTOP-TEST99\"");
    sink.enqueue(nola::LogLevel::Info, "[NOLA:client] net.session act=start mode=client peer=my-ddns.example.net:7779");
    sink.enqueue(nola::LogLevel::Info, "[NOLA:client] net.retarget from=My-DDNS.example.net to=other-box.example.org");
    sink.enqueue(nola::LogLevel::Info, "[NOLA:client] net.role msg=\"the server asks the client about the host\"");
    sink.flush("test");
    std::string body = read_all(sink.active_wpath());
    assert(body.find("DESKTOP-TEST99") == std::string::npos);
    assert(body.find("list=\"<name>@<lan_ip>:7779(1/5,37ms)\"") != std::string::npos);
    assert(body.find("my-ddns.example.net") == std::string::npos);
    assert(body.find("My-DDNS") == std::string::npos);
    assert(body.find("from=<name> to=other-box.example.org") != std::string::npos);
    assert(body.find("msg=\"the server asks the client about the host\"") != std::string::npos);

    // A hostile LAN registering a thousand names cannot starve names that arrive later in the trusted tier, and
    // cannot grow the LAN tier past its bound (the oldest names fall out).
    for (int i = 0; i < 1000; ++i)
        sink.add_secret("lanbox-" + std::to_string(1000 + i), SecretTier::Lan);
    sink.add_secret("LateSteamPersona");
    sink.add_peer_secret("later-ddns.example.net:7779");
    sink.enqueue(nola::LogLevel::Info, "[NOLA:client] steam.peer name=LateSteamPersona via=later-ddns.example.net");
    sink.enqueue(nola::LogLevel::Info, "[NOLA:client] menu.scan list=lanbox-1999,lanbox-1000");
    sink.flush("test");
    body = read_all(sink.active_wpath());
    assert(body.find("LateSteamPersona") == std::string::npos);
    assert(body.find("later-ddns.example.net") == std::string::npos);
    assert(body.find("lanbox-1999") == std::string::npos);
    assert(body.find("lanbox-1000") != std::string::npos);
    sink.stop_and_flush("test");

    // A name first seen on the LAN and later configured as a trusted name stays redacted and moves tiers.
    fs::path dir2 = root / L"secrets_move";
    fs::create_directories(dir2);
    reset_log_env(dir2);
    nola::log::AsyncLogSink sink2;
    nola::log::SinkCallbacks cbs2;
    cbs2.async_enabled = []() { return true; };
    sink2.set_callbacks(std::move(cbs2));
    assert(sink2.start());
    sink2.add_secret("SharedBox01", SecretTier::Lan);
    sink2.add_secret("SharedBox01");
    for (int i = 0; i < 200; ++i)
        sink2.add_secret("floodname-" + std::to_string(1000 + i), SecretTier::Lan);
    sink2.enqueue(nola::LogLevel::Info, "[NOLA:client] menu.join name=SharedBox01");
    sink2.stop_and_flush("test");
    assert(read_all(sink2.active_wpath()).find("SharedBox01") == std::string::npos);
}

static void test_lf_q_table()
{
    using nola::lf_q;
    struct Row
    {
        std::string in, want;
    };
    const Row rows[] = {
        {"", "\"\""},
        {"abc", "abc"},
        {"p/x.y-z_1:2,3", "p/x.y-z_1:2,3"},
        {"a b", "\"a b\""},
        {" ", "\" \""},
        {"a=b", "\"a=b\""},
        {"=", "\"=\""},
        {"a\"b", "\"a\\\"b\""},
        {"a\\b", "\"a\\\\b\""},
        {"a\nb", "\"a\\nb\""},
        {"a\rb", "\"a\\rb\""},
        {"a\tb", "\"a\\tb\""},
        {std::string("a\x01"
                     "b"),
         "\"a\\x01b\""},
        {std::string("a\x1f"
                     "b"),
         "\"a\\x1fb\""},
        {std::string("a\x7f"
                     "b"),
         "\"a\\x7fb\""},
        {"caf\xc3\xa9", "\"caf\xc3\xa9\""},
        {"\xff", "\"\xff\""},
        {std::string("a\0b", 3), "\"a\\x00b\""},
        {"say \"hi\" = x\\y", "\"say \\\"hi\\\" = x\\\\y\""},
    };
    for (const Row &r : rows)
    {
        const std::string got = lf_q(r.in);
        if (got != r.want)
        {
            std::fprintf(stderr, "lf_q mismatch for %zu-byte input: got %zu bytes, want %zu bytes\n", r.in.size(),
                         got.size(), r.want.size());
            std::abort();
        }
    }
}

static std::string via_vfmt(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    std::string out = nola::vfmt(f, ap);
    va_end(ap);
    return out;
}

static void test_fmt()
{
    assert(nola::fmt("").empty());
    assert(nola::fmt("%%") == "%");
    assert(nola::fmt("a=%d b=%s c=%.2f", 7, "x", 1.5) == "a=7 b=x c=1.50");
    for (size_t len : {size_t(1023), size_t(1024), size_t(1025), size_t(5000), size_t(70000)})
    {
        const std::string big(len, 'q');
        const std::string got = nola::fmt("<%s|%d>", big.c_str(), 42);
        assert(got.size() == len + 5);
        assert(got == "<" + big + "|42>");
        assert(via_vfmt("<%s|%d>", big.c_str(), 42) == got);
    }
    assert(via_vfmt("").empty());

    // The second pass of a long format: a failed one leaves nothing, a shorter one cuts the string, an equal or
    // longer one keeps the measured length.
    {
        std::string s(8, 'x');
        nola::fmt_detail::settle_second_pass(s, 8, -1);
        assert(s.empty());
        s.assign(8, 'x');
        nola::fmt_detail::settle_second_pass(s, 8, 3);
        assert(s == "xxx");
        s.assign(8, 'x');
        nola::fmt_detail::settle_second_pass(s, 8, 8);
        assert(s.size() == 8);
        nola::fmt_detail::settle_second_pass(s, 8, 20);
        assert(s.size() == 8);
        nola::fmt_detail::settle_second_pass(s, 8, 0);
        assert(s.empty());
    }
}

int main()
{
    fs::path tmp = fs::temp_directory_path() / L"nola_log_test_tmp";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp);

    test_lf_q_table();
    test_fmt();
    test_boot_flags_parser();
    test_sink_lifecycle_and_hot_reattach(tmp);
    test_logkeep_pruning(tmp);
    test_fallback_dir(tmp);
    test_pii_scrubber_corpus();
    test_dual_pipe_scrub_and_reports(tmp);
    test_report_first_file_while_queue_refills(tmp);
    test_report_failure_events(tmp);
    test_report_burst_stays_bounded(tmp);
    test_report_coalesces_before_first_file(tmp);
    test_secret_tiers(tmp);

    SetEnvironmentVariableW(L"NOLA_LOG_DIR", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ID", nullptr);
    fs::remove_all(tmp, ec);
    std::puts("LOG TEST OK");
    return 0;
}
