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
    const char *txt = "# comment\nlogkeep = 7\nlogue4ssall=1 # inline\nlogasync=0\nother=123\n";
    auto f = nola::log::parse_boot_log_flags(txt);
    assert(f.keep == 7);
    assert(f.ue4ss_all == 1);
    assert(f.async == 0);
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

    SetEnvironmentVariableW(L"NOLA_LOG_DIR", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ACTIVE_PATH", nullptr);
    SetEnvironmentVariableW(L"NOLA_LOG_ID", nullptr);
    fs::remove_all(tmp, ec);
    std::puts("LOG TEST OK");
    return 0;
}
