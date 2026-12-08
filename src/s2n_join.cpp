#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "s2n_peframe.h"
#include "s2m_wpkg.h"
#include "s2m_savefile.h"
#include "s2x_fr.h"
#include "nola_diag.h"
#include "nola_loglevel.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <deque>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
extern "C" bool s2n_save_api_folder(std::wstring* out);
extern "C" void s2n_join_shutdown();
#ifndef S2N_JOIN_TEST
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include "s2m_oodle.h"
#include "s2m_wsplice.h"
#include "s2x_hot.h"
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include <DynamicOutput/DynamicOutput.hpp>
#include <LuaMadeSimple/LuaMadeSimple.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>
#include <Unreal/FField.hpp>
#include <Unreal/FMemory.hpp>
#include <Unreal/FString.hpp>
#include <Unreal/NameTypes.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectArray.hpp>
#include <Unreal/UObjectGlobals.hpp>
using namespace RC;
using namespace RC::Unreal;
namespace x0
{
    bool table_res(std::string_view name, std::string& out);
    int64_t fi(std::string_view key, int64_t def);
    void post(std::function<void()> fn);
    const std::string& role();
    void log(nola::LogLevel lvl, std::string_view text);
}
namespace s2m_quest
{
    const std::vector<std::string>& qi_list();
}
#endif

namespace s2n_join
{
    static auto narrow(const std::wstring& w) -> std::string
    {
        if (w.empty()) return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        std::string s(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
        return s;
    }
    static auto widen(const std::string& s) -> std::wstring
    {
        if (s.empty()) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
        return w;
    }
    static std::mutex g_lastMu;
    static std::string g_last;
    static std::atomic<bool> g_workerStopping{false};
    static auto note_lvl(nola::LogLevel lvl, const std::string& s) -> void
    {
        {
            std::lock_guard<std::mutex> lk(g_lastMu);
            g_last = s;
        }
#ifndef S2N_JOIN_TEST
        x0::log(lvl, "S2SX: " + s);
#else
        (void)lvl;
        S2FR(x0::fr::on_log("S2SX " + s));
        std::printf("S2SX: %s\n", s.c_str());
#endif
    }
    static auto note(const std::string& s) -> void { note_lvl(nola::LogLevel::Info, s); }
    static auto note_async(std::string s) -> void
    {
#ifndef S2N_JOIN_TEST
        if (g_workerStopping.load(std::memory_order_acquire)) return;
        x0::post([msg = std::move(s)] { note(msg); });
#else
        note(s);
#endif
    }
    static auto read_file(const std::wstring& p, std::string& out, size_t maxBytes = 0) -> bool
    {
        out.clear();
        HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz{};
        if (!GetFileSizeEx(h, &sz) || sz.QuadPart > (1LL << 30)) { CloseHandle(h); return false; }
        size_t n = (size_t)sz.QuadPart;
        if (maxBytes && n > maxBytes) n = maxBytes;
        out.resize(n);
        size_t got = 0;
        while (got < n)
        {
            DWORD r = 0;
            DWORD want = (DWORD)std::min<size_t>(n - got, 1 << 24);
            if (!ReadFile(h, out.data() + got, want, &r, nullptr) || r == 0) break;
            got += r;
        }
        CloseHandle(h);
        out.resize(got);
        return got == n;
    }
    using s2m_wpkg::fnv64;
    using s2m_wpkg::hex16;
    static std::atomic<uint64_t> g_tmpSeq{0};
    static auto make_tmp_path(const std::wstring& p) -> std::wstring
    {
        wchar_t suf[80];
        std::swprintf(suf, 80, L".tmp.%lu.%lu.%llu",
                      (unsigned long)GetCurrentProcessId(),
                      (unsigned long)GetCurrentThreadId(),
                      (unsigned long long)g_tmpSeq.fetch_add(1, std::memory_order_relaxed));
        return p + suf;
    }
    static auto replace_file_retry(const std::wstring& tmp, const std::wstring& dst, DWORD moveFlags) -> bool
    {
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            if (MoveFileExW(tmp.c_str(), dst.c_str(), moveFlags)) return true;
            DWORD err = GetLastError();
            if (err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION)
            {
                if (ReplaceFileW(dst.c_str(), tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr, nullptr))
                    return true;
                Sleep(attempt < 3 ? 2 : 5);
                continue;
            }
            return false;
        }
        return false;
    }
    // Fast atomic replace for replaceable bridge cache files (no FlushFileBuffers, no WRITE_THROUGH, no readback).
    static auto write_cache_atomic(const std::wstring& p, const std::string& data) -> bool
    {
        std::wstring t = make_tmp_path(p);
        HANDLE h = CreateFileW(t.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        size_t put = 0;
        bool ok = true;
        while (put < data.size())
        {
            DWORD w = 0;
            DWORD want = (DWORD)std::min<size_t>(data.size() - put, 1 << 24);
            if (!WriteFile(h, data.data() + put, want, &w, nullptr) || w == 0) { ok = false; break; }
            put += w;
        }
        CloseHandle(h);
        if (!ok || !replace_file_retry(t, p, MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(t.c_str()); return false; }
        return true;
    }
    // Durable atomic replace with flush + readback verification for real save files and backups.
    static auto write_atomic(const std::wstring& p, const std::string& data) -> bool
    {
        std::wstring t = make_tmp_path(p);
        HANDLE h = CreateFileW(t.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        size_t put = 0;
        bool ok = true;
        while (put < data.size())
        {
            DWORD w = 0;
            DWORD want = (DWORD)std::min<size_t>(data.size() - put, 1 << 24);
            if (!WriteFile(h, data.data() + put, want, &w, nullptr) || w == 0) { ok = false; break; }
            put += w;
        }
        if (ok) FlushFileBuffers(h);
        CloseHandle(h);
        if (!ok || !replace_file_retry(t, p, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileW(t.c_str()); return false; }
        std::string back;
        return read_file(p, back) && back.size() == data.size() && fnv64(back.data(), back.size()) == fnv64(data.data(), data.size());
    }
    // Zero-copy save CRC32 verification (avoids .substr() copy of a 6+ MB save buffer).
    static auto file_verify_crc(const std::string& file, std::string& err) -> bool
    {
        if (file.size() < 12) { err = "file too short"; return false; }
        uint32_t stored = s2m_savefile::u32at(file, file.size() - 4);
        uint32_t c = s2m_savefile::crc32(file.data(), file.size() - 4);
        if (stored != c)
        {
            char b[96];
            std::snprintf(b, sizeof b, "crc mismatch stored %08x computed %08x", stored, c);
            err = b;
            return false;
        }
        return true;
    }
    static auto trim(std::string s) -> std::string
    {
        while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
        size_t i = 0;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        return s.substr(i);
    }
    static auto first_line(const std::wstring& p) -> std::string
    {
        std::string d;
        if (!read_file(p, d, 4096)) return {};
        size_t e = d.find('\n');
        return trim(e == std::string::npos ? d : d.substr(0, e));
    }
    static auto wall_ms() -> int64_t
    {
        FILETIME ft;
        GetSystemTimePreciseAsFileTime(&ft);
        ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
        return (int64_t)(u.QuadPart / 10000ULL);
    }
    static auto tok_ok(const std::string& s) -> bool
    {
        if (s.empty() || s.size() > 64) return false;
        for (char c : s) if (!(isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.')) return false;
        return true;
    }

    static auto suffix() -> std::wstring
    {
        std::wstring cl = GetCommandLineW() ? GetCommandLineW() : L"";
        std::wstring lo = cl;
        for (auto& c : lo) c = (wchar_t)std::towlower(c);
        const std::wstring key = L"-saveddirsuffix=";
        size_t p = lo.find(key);
        if (p == std::wstring::npos) return {};
        p += key.size();
        bool q = p < cl.size() && cl[p] == L'"';
        if (q) ++p;
        size_t e = p;
        while (e < cl.size() && (q ? cl[e] != L'"' : (cl[e] != L' ' && cl[e] != L'\t'))) ++e;
        return cl.substr(p, e - p);
    }
    static std::wstring g_testDir;
    static auto saved_dir() -> std::wstring
    {
        if (!g_testDir.empty()) return g_testDir;
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
        if (n == 0 || n >= sizeof(buf) / sizeof(buf[0])) return {};
        std::wstring d = std::wstring(buf, n) + L"\\Stalker2\\Saved";
        std::wstring s = suffix();
        if (!s.empty()) d += L"_" + s;
        return d + L"\\";
    }
    static auto mtime(const std::wstring& p, ULONGLONG& mt) -> bool
    {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) return false;
        mt = ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
        return true;
    }
    static auto data_dir() -> std::wstring
    {
        std::wstring dir = saved_dir();
        if (dir.empty()) return {};
        const wchar_t* plats[] = {L"STEAM", L"NULL"};
        std::wstring best, fo;
        if (!s2n_save_api_folder(&fo) || fo.empty()) fo = L"SaveGames";
        ULONGLONG bm = 0;
        for (auto* pl : plats)
        {
            ULONGLONG mt = 0;
            if (mtime(dir + pl + L"\\" + fo + L"\\CampaignsSave.sav", mt) && (best.empty() || mt > bm)) { best = pl; bm = mt; }
        }
        return best.empty() ? std::wstring() : dir + best + L"\\" + fo + L"\\Data\\";
    }
    static auto newest_guid(const std::wstring& ddir) -> std::string
    {
        if (ddir.empty()) return {};
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((ddir + L"*.sav").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return {};
        std::wstring best;
        ULONGLONG bm = 0;
        do
        {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring nm = fd.cFileName;
            if (nm.size() != 36) continue;
            ULONGLONG mt = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            if (best.empty() || mt > bm) { best = nm.substr(0, 32); bm = mt; }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        return narrow(best);
    }

    using Pkg = s2m_wpkg::Pkg;
    using s2m_wpkg::field;
    using s2m_wpkg::build_ap;

    static std::string g_packed;
    static std::string g_refused;
    static double g_hostAt = -10.0;
    static std::string g_hostSt = "sem pedido";
    static auto host_do(const std::wstring& br, int kh) -> std::string;
    static auto wp_freeze_do(const std::wstring& br, int hs, int kh, const std::string& wantGuid, std::string& guid, std::string& err) -> bool;

#ifndef S2N_JOIN_TEST
    struct HostWorker
    {
        struct Job
        {
            enum Kind : uint8_t { HostDo = 0, WpFreeze = 1 } kind = HostDo;
            std::wstring br;
            int hs = 0;
            int kh = -1;
            std::string wantGuid;
            uint64_t seq = 0;
        };
        struct WpDone
        {
            bool ok = false;
            std::string guid;
            std::string err;
            double ms = 0;
            size_t qDepth = 0;
        };
        std::mutex mu;
        std::condition_variable cv;
        std::deque<Job> q;
        std::thread th;
        bool started = false;
        bool stopping = false;
        bool shutdownRegistered = false;
        bool hostQueued = false;
        int lastHostKh = -999999;
        std::string hostSt = "sem pedido";
        uint64_t wpNextSeq = 0;
        uint64_t wpEvictedSeq = 0;
        std::unordered_map<uint64_t, WpDone> wpDone;
        std::deque<uint64_t> wpDoneOrder;
        uint64_t hostRuns = 0;
        uint64_t wpRuns = 0;
        double hostLastMs = 0;
        double hostMaxMs = 0;
        double wpLastMs = 0;
        double wpMaxMs = 0;
        size_t maxQDepth = 0;
        bool diagDirty = false;
    };

    static auto worker() -> HostWorker&
    {
        static HostWorker* w = new HostWorker();
        return *w;
    }

    static auto worker_loop() -> void
    {
        HostWorker& w = worker();
        for (;;)
        {
            HostWorker::Job j;
            size_t qDepthAtPop = 0;
            {
                std::unique_lock<std::mutex> lk(w.mu);
                w.cv.wait(lk, [&] { return w.stopping || !w.q.empty(); });
                if (w.stopping) break;
                qDepthAtPop = w.q.size();
                j = std::move(w.q.front());
                w.q.pop_front();
            }
            const auto t0 = std::chrono::steady_clock::now();
            if (j.kind == HostWorker::Job::HostDo)
            {
                std::string st;
                try { st = host_do(j.br, j.kh); }
                catch (...) { st = "excecao"; }
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                std::lock_guard<std::mutex> lk(w.mu);
                w.hostSt = std::move(st);
                w.hostQueued = false;
                ++w.hostRuns;
                w.hostLastMs = ms;
                if (ms > w.hostMaxMs) w.hostMaxMs = ms;
                if (qDepthAtPop > w.maxQDepth) w.maxQDepth = qDepthAtPop;
                w.diagDirty = true;
            }
            else
            {
                std::string guid, err;
                bool ok = false;
                try { ok = wp_freeze_do(j.br, j.hs, j.kh, j.wantGuid, guid, err); }
                catch (...) { ok = false; err = "exception"; }
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                std::lock_guard<std::mutex> lk(w.mu);
                w.wpDone[j.seq] = HostWorker::WpDone{ok, std::move(guid), std::move(err), ms, qDepthAtPop};
                w.wpDoneOrder.push_back(j.seq);
                while (w.wpDoneOrder.size() > 64)
                {
                    uint64_t old = w.wpDoneOrder.front();
                    w.wpDoneOrder.pop_front();
                    if (old > w.wpEvictedSeq) w.wpEvictedSeq = old;
                    w.wpDone.erase(old);
                }
                ++w.wpRuns;
                w.wpLastMs = ms;
                if (ms > w.wpMaxMs) w.wpMaxMs = ms;
                if (qDepthAtPop > w.maxQDepth) w.maxQDepth = qDepthAtPop;
                w.diagDirty = true;
            }
        }
    }

    static auto worker_diag_flush_gt() -> void
    {
        if (!nola::diag::enabled()) return;
        HostWorker& w = worker();
        uint64_t hr = 0, wr = 0;
        double hl = 0, hm = 0, wl = 0, wm = 0;
        size_t mq = 0, cq = 0;
        {
            std::lock_guard<std::mutex> lk(w.mu);
            if (!w.diagDirty) return;
            w.diagDirty = false;
            hr = w.hostRuns; wr = w.wpRuns;
            hl = w.hostLastMs; hm = w.hostMaxMs;
            wl = w.wpLastMs; wm = w.wpMaxMs;
            mq = w.maxQDepth; cq = w.q.size();
        }
        nola::diag::note("P1|save|worker", "async_io", nola::diag::now(), [&] {
            char b[256];
            std::snprintf(b, sizeof b,
                          "NOLA P1 join worker: host_do=%llu (last=%.1fms max=%.1fms) wpFreeze=%llu (last=%.1fms max=%.1fms) q=%zu max_q=%zu",
                          (unsigned long long)hr, hl, hm, (unsigned long long)wr, wl, wm, cq, mq);
            return std::string(b);
        });
    }
#endif

    static auto host_tick(const std::wstring& br, int kh, double nowS) -> std::string
    {
#ifdef S2N_JOIN_TEST
        if (nowS < g_hostAt + 1.0) return g_hostSt;
        g_hostAt = nowS;
        g_hostSt = host_do(br, kh);
        return g_hostSt;
#else
        HostWorker& w = worker();
        std::string cur;
        bool enqueue = false;
        bool regShutdown = false;
        {
            std::lock_guard<std::mutex> lk(w.mu);
            cur = w.hostSt;
            if (!w.stopping && !w.hostQueued && (nowS >= g_hostAt + 1.0 || kh != w.lastHostKh))
            {
                g_hostAt = nowS;
                w.lastHostKh = kh;
                w.hostQueued = true;
                HostWorker::Job j;
                j.kind = HostWorker::Job::HostDo;
                j.br = br;
                j.kh = kh;
                w.q.push_back(std::move(j));
                if (w.q.size() > w.maxQDepth) w.maxQDepth = w.q.size();
                if (!w.started)
                {
                    w.started = true;
                    w.th = std::thread(worker_loop);
                }
                if (!w.shutdownRegistered)
                {
                    w.shutdownRegistered = true;
                    regShutdown = true;
                }
                enqueue = true;
            }
        }
        if (regShutdown) x0::hot::on_shutdown([] { s2n_join_shutdown(); });
        if (enqueue) w.cv.notify_one();
        worker_diag_flush_gt();
        return cur;
#endif
    }
    static int64_t g_bootMs = -1;
    static std::unordered_set<std::wstring> g_bootDone;
    static auto ft_ms(const FILETIME& ft) -> int64_t
    {
        ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
        return (int64_t)(u.QuadPart / 10000ULL);
    }
    static auto boot_ms() -> int64_t
    {
        if (g_bootMs >= 0) return g_bootMs;
        FILETIME c, e, k, u;
        if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return -1;
        return ft_ms(c);
    }
    static auto drop_old_request(const std::wstring& br) -> void
    {
        if (!g_bootDone.insert(br).second) return;
        std::wstring p = br + L"sx_req.txt";
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) return;
        int64_t b = boot_ms();
        if (b < 0 || ft_ms(a.ftLastWriteTime) >= b) return;
        std::string req = first_line(p);
        if (DeleteFileW(p.c_str())) note_async("request " + req + " in sx_req.txt was written before this game started (an earlier run): removed, not served");
    }
    static auto host_do(const std::wstring& br, int kh) -> std::string
    {
        drop_old_request(br);
        std::string req = first_line(br + L"sx_req.txt");
        if (req.empty()) return "sem pedido";
        if (!tok_ok(req)) return "pedido invalido";
        if (req == g_packed) return "servido " + req;
        if (s2m_wpkg::is_world_id(req))
        {
            if (kh < 0)
            {
                std::string r = req + "/kh";
                if (g_refused != r) { g_refused = r; note_async("world request " + req + ": the host loaded a save and has not saved since, so the frozen world may be of another save: refused until the host saves"); }
                return "recusado: o host precisa salvar";
            }
            std::string log, out, err;
            s2m_wpkg::Frozen f;
            read_file(br + L"quest_log.txt", log);
            if (!s2m_wpkg::pack_world(br, req, log, std::string(), out, f, err))
            {
                if (g_refused != req) { g_refused = req; note_async("world request " + req + ": " + err); }
                return "world refused: " + err;
            }
            if (!write_cache_atomic(br + L"sx_out.pkg", out)) { note_async("world request " + req + ": sx_out.pkg not written"); return "write error"; }
            g_packed = req;
            note_async("host world save " + f.guid.substr(0, 8) + " (save #" + std::to_string(f.hs) + ", kh=" + std::to_string(f.kh) + ", campaign " + f.cid + ", " +
                 std::to_string(f.size) + " B) packed for world request " + req + " -> sx_out.pkg");
            return "packed world " + req;
        }
        if (kh < 0)
        {
            std::string r = req + "/kh";
            if (g_refused != r) { g_refused = r; note_async("o cliente pediu o save do host (" + req + "), mas o host carregou um save e nao salvou depois: SALVE UMA VEZ (quick save) para o cliente entrar"); }
            return "recusado: o host precisa salvar";
        }
        Pkg k;
        k.id = req;
        k.kh = kh;
        k.cid = first_line(br + L"quest_log.id");
        if (!tok_ok(k.cid)) k.cid.clear();
        std::wstring dd = data_dir();
        k.guid = newest_guid(dd);
        std::string log;
        int have = 0;
        if (k.guid.empty() || !read_file(dd + widen(k.guid) + L".sav", k.data) || k.data.size() < 1024)
        {
            if (g_refused != req) { g_refused = req; note_async("pedido " + req + ": nenhum save do host legivel em " + narrow(dd)); }
            return "sem save do host";
        }
        read_file(br + L"quest_log.txt", log);
        k.ap = build_ap(log, kh, k.cid, have);
        if (have < kh)
        {
            if (g_refused != req + "/log") { g_refused = req + "/log"; note_async("pedido " + req + ": quest_log.txt tem " + std::to_string(have) + " eventos e kh=" + std::to_string(kh)); }
            return "log curto";
        }
        if (!write_cache_atomic(br + L"sx_out.pkg", s2m_wpkg::pack(k))) { note_async("pedido " + req + ": sx_out.pkg nao gravou"); return "erro de escrita"; }
        g_packed = req;
        note_async("save do host " + k.guid.substr(0, 8) + " (" + std::to_string(k.data.size()) + " B, kh=" + std::to_string(kh) + ", campanha " + k.cid +
             ") empacotado para o pedido " + req + " -> sx_out.pkg");
        return "empacotado " + req;
    }

    static auto wp_freeze_do(const std::wstring& br, int hs, int kh, const std::string& wantGuid, std::string& guid, std::string& err) -> bool
    {
        if (br.empty()) { err = "no bridge folder"; return false; }
        std::wstring brs = br;
        if (brs.back() != L'\\' && brs.back() != L'/') brs += L"\\";
        std::wstring dd = data_dir();
        std::string g;
        if (wantGuid.size() == 32 && tok_ok(wantGuid))
        {
            WIN32_FILE_ATTRIBUTE_DATA a{};
            if (GetFileAttributesExW((dd + widen(wantGuid) + L".sav").c_str(), GetFileExInfoStandard, &a)) g = wantGuid;
        }
        if (g.empty()) g = newest_guid(dd);
        guid = g;
        if (guid.empty()) { err = "no host save in " + narrow(dd); return false; }
        if (guid.size() != 32 || !tok_ok(guid)) { err = "bad guid"; return false; }
        if (kh < 0 || hs < 0) { err = "no kh/hs"; return false; }
        std::string cid = first_line(brs + L"quest_log.id");
        if (!tok_ok(cid)) cid.clear();
        std::string d;
        if (!read_file(dd + widen(guid) + L".sav", d) || d.size() < 1024)
        {
            err = "save " + guid.substr(0, 8) + " unreadable";
            return false;
        }
        std::string ce;
        if (!file_verify_crc(d, ce))
        {
            err = "save " + guid.substr(0, 8) + ": " + ce;
            return false;
        }
        uint64_t h = fnv64(d.data(), d.size());
        if (!write_cache_atomic(brs + L"wp_host.sav", d)) { err = "wp_host.sav not written"; return false; }
        char hd[400];
        std::snprintf(hd, sizeof hd, "#S2WP 1 guid=%s kh=%d hs=%d cid=%s size=%lld hash=%s\n",
                      guid.c_str(), kh, hs, cid.empty() ? "-" : cid.c_str(), (long long)d.size(), hex16(h).c_str());
        if (!write_cache_atomic(brs + L"wp_host.txt", hd)) { err = "wp_host.txt not written"; return false; }
        return true;
    }

    static auto in_state(const std::wstring& br, const std::string& id, std::string& detail) -> std::string
    {
        std::string h = first_line(br + L"sx_in.pkg");
        if (!h.empty())
        {
            if (field(h, "id") != id) { detail = field(h, "id"); return "other"; }
            detail = "kh=" + field(h, "kh") + " cid=" + field(h, "cid") + " guid=" + field(h, "guid") + " size=" + field(h, "size");
            return "ready";
        }
        std::string pr = first_line(br + L"sx_in.prog");
        if (!pr.empty() && pr.find(id) != std::string::npos) { detail = pr; return "part"; }
        detail.clear();
        return "none";
    }
    static auto install(const std::wstring& br, const std::string& id, std::string& guid, int& kh, std::string& cid, std::string& err) -> bool
    {
        std::string blob;
        if (!read_file(br + L"sx_in.pkg", blob)) { err = "sx_in.pkg ausente"; return false; }
        Pkg k;
        if (!s2m_wpkg::parse(blob, k, err)) return false;
        if (k.id != id) { err = "pacote de outro pedido (" + k.id + ")"; return false; }
        std::wstring dd = data_dir();
        guid = newest_guid(dd);
        if (guid.empty()) { err = "nenhum save do cliente em " + narrow(dd); return false; }
        std::wstring tgt = dd + widen(guid) + L".sav", bak = br + L"sx_backup_" + widen(guid) + L".sav";
        std::string old;
        if (!read_file(tgt, old) || old.size() < 1024) { err = "save do cliente " + guid + " ilegivel"; return false; }
        if (!write_atomic(bak, old)) { err = "backup nao gravou"; return false; }
        if (!write_atomic(tgt, k.data))
        {
            bool rb = write_atomic(tgt, old);
            err = rb ? ("copia por cima de " + guid + " nao conferiu (original devolvido)")
                     : ("copia por cima de " + guid + " nao conferiu e rollback falhou (backup em sx_backup_" + guid + ".sav)");
            return false;
        }
        std::string info = guid + ".sav <- save do host " + k.guid + " (pedido " + id + ", kh=" + std::to_string(k.kh) + ", campanha " + k.cid + "); original em sx_backup_" + guid + ".sav\n";
        write_cache_atomic(br + L"sx_backup.txt", info);
        if (!write_atomic(br + L"client_applied.txt", k.ap) || !write_atomic(br + L"n7ap_" + widen(guid) + L".txt", k.ap))
        {
            bool rb = write_atomic(tgt, old);
            err = rb ? "client_applied.txt nao gravou (original devolvido)"
                     : ("client_applied.txt nao gravou e rollback falhou (backup em sx_backup_" + guid + ".sav)");
            return false;
        }
        kh = k.kh;
        cid = k.cid;
        note("save do host " + k.guid.substr(0, 8) + " instalado sobre o save novo do cliente " + guid.substr(0, 8) + " (" + std::to_string(k.data.size()) + " B, kh=" +
             std::to_string(kh) + ", campanha " + cid + ")");
        return true;
    }
    static auto undo(const std::wstring& br, const std::string& guid) -> bool
    {
        if (guid.size() != 32 || !tok_ok(guid)) return false;
        std::string old;
        if (!read_file(br + L"sx_backup_" + widen(guid) + L".sav", old) || old.size() < 1024) return false;
        bool ok = write_atomic(data_dir() + widen(guid) + L".sav", old);
        note(std::string("backup devolvido sobre ") + guid.substr(0, 8) + ": " + (ok ? "ok" : "FALHOU"));
        return ok;
    }

    struct Snap
    {
        std::string state, id, hand, w;
        double money = 0;
        int ammo = 0;
        std::vector<std::pair<std::string, int>> items;
        bool hasWorn = false;
        std::vector<std::pair<int, std::string>> worn;
    };
    static auto snap_read(const std::wstring& br, Snap& s) -> bool
    {
        std::string d;
        if (!read_file(br + L"sx_snap.txt", d) || d.compare(0, 13, "#S2SX snap 1\n") != 0) return false;
        size_t p = 13;
        while (p < d.size())
        {
            size_t e = d.find('\n', p);
            std::string ln = trim(d.substr(p, e == std::string::npos ? std::string::npos : e - p));
            p = e == std::string::npos ? d.size() : e + 1;
            std::vector<std::string> t;
            size_t q = 0;
            while (true) { size_t x = ln.find('\t', q); t.push_back(ln.substr(q, x == std::string::npos ? std::string::npos : x - q)); if (x == std::string::npos) break; q = x + 1; }
            if (t[0] == "state" && t.size() > 1) s.state = t[1];
            else if (t[0] == "id" && t.size() > 1) s.id = t[1];
            else if (t[0] == "w" && t.size() > 1 && tok_ok(t[1])) s.w = t[1];
            else if (t[0] == "money" && t.size() > 1) s.money = atof(t[1].c_str());
            else if (t[0] == "hand" && t.size() > 2) { s.hand = t[1]; s.ammo = atoi(t[2].c_str()); }
            else if (t[0] == "I" && t.size() > 2 && tok_ok(t[1])) s.items.push_back({t[1], atoi(t[2].c_str())});
            else if (t[0] == "wv") s.hasWorn = true;
            else if (t[0] == "W" && t.size() > 2 && tok_ok(t[2])) s.worn.push_back({atoi(t[1].c_str()), t[2]});
        }
        return !s.id.empty();
    }
    static auto snap_write(const std::wstring& br, const Snap& s) -> bool
    {
        char m[64];
        std::snprintf(m, sizeof m, "%.0f", s.money);
        std::string o = "#S2SX snap 1\nid\t" + s.id + "\nstate\t" + s.state + (s.w.empty() ? std::string() : "\nw\t" + s.w) + "\nmoney\t" + m + "\nhand\t" + (s.hand.empty() ? "-" : s.hand) + "\t" + std::to_string(s.ammo) + "\n";
        for (auto& it : s.items) o += "I\t" + it.first + "\t" + std::to_string(it.second) + "\n";
        if (s.hasWorn) o += "wv\t1\n";
        for (auto& it : s.worn) o += "W\t" + std::to_string(it.first) + "\t" + it.second + "\n";
        return write_cache_atomic(br + L"sx_snap.txt", o);
    }
    static auto quest_set(const std::wstring& br) -> std::unordered_set<std::string>
    {
        std::unordered_set<std::string> q;
        std::string d;
#ifdef S2N_JOIN_TEST
        if (!read_file(br + L"s2u_questitems.txt", d)) return q;
#else
        if (!read_file(br + L"s2u_questitems.txt", d) && !x0::table_res("s2u_questitems.txt", d)) return q;
#endif
        size_t p = 0;
        while (p < d.size())
        {
            size_t e = d.find('\n', p);
            std::string ln = trim(d.substr(p, e == std::string::npos ? std::string::npos : e - p));
            p = e == std::string::npos ? d.size() : e + 1;
            if (tok_ok(ln)) q.insert(ln);
        }
        return q;
    }
    static auto split_csv(const std::string& s) -> std::vector<std::string>
    {
        std::vector<std::string> r;
        size_t p = 0;
        while (p <= s.size())
        {
            size_t e = s.find(',', p);
            std::string x = trim(s.substr(p, e == std::string::npos ? std::string::npos : e - p));
            if (tok_ok(x)) r.push_back(x);
            if (e == std::string::npos) break;
            p = e + 1;
        }
        return r;
    }

#ifndef S2N_JOIN_TEST
    static auto pe_seh(UObject* o, UFunction* f, void* p) -> bool
    {
        uintptr_t pf0 = s2n_pf::save();
        __try { o->ProcessEvent(f, p); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { s2n_pf::fix(pf0); return false; }
    }
    struct Call
    {
        UObject* o = nullptr;
        UFunction* f = nullptr;
        bool bad = false;
        std::vector<uint8_t*> strs;
        alignas(16) uint8_t b[0x200];
        Call(UObject* obj, const wchar_t* name) : o(obj)
        {
            std::memset(b, 0, sizeof b);
            if (!o) { bad = true; return; }
            f = o->GetFunctionByNameInChain(name);
            if (!f || f->GetPropertiesSize() > (int32_t)sizeof b) { f = nullptr; bad = true; }
        }
        ~Call() { for (auto* d : strs) reinterpret_cast<FString*>(d)->~FString(); }
        Call(const Call&) = delete;
        Call& operator=(const Call&) = delete;
        auto P(const wchar_t* n) -> FProperty* { return f ? f->FindProperty(FName(n, FNAME_Add)) : nullptr; }
        auto ob(const wchar_t* n, UObject* v) -> Call&
        {
            FProperty* p = P(n);
            if (!p || p->GetSize() != 8) { bad = true; return *this; }
            *reinterpret_cast<UObject**>(b + p->GetOffset_Internal()) = v;
            return *this;
        }
        auto str(const wchar_t* n, const std::wstring& s) -> Call&
        {
            FProperty* p = P(n);
            if (!p || p->GetSize() != (int32_t)sizeof(FString)) { bad = true; return *this; }
            uint8_t* d = b + p->GetOffset_Internal();
            new (d) FString(s.c_str());
            strs.push_back(d);
            return *this;
        }
        auto run() -> bool { return !bad && f && pe_seh(o, f, b); }
        auto off(const wchar_t* n = STR("ReturnValue")) -> int32_t { FProperty* p = P(n); return p ? p->GetOffset_Internal() : -1; }
        auto ri() -> int32_t { FProperty* p = P(STR("ReturnValue")); return (p && p->GetSize() == 4) ? *reinterpret_cast<int32_t*>(b + p->GetOffset_Internal()) : 0; }
        auto rf() -> float { FProperty* p = P(STR("ReturnValue")); return (p && p->GetSize() == 4) ? *reinterpret_cast<float*>(b + p->GetOffset_Internal()) : 0.f; }
        auto rb() -> bool { FProperty* p = P(STR("ReturnValue")); return (p && p->GetSize() == 1) ? (*reinterpret_cast<const uint8_t*>(b + p->GetOffset_Internal()) != 0) : false; }
        auto take_str(int32_t at) -> std::wstring
        {
            if (at < 0 || at + 16 > (int32_t)sizeof b) return {};
            auto** data = reinterpret_cast<wchar_t**>(b + at);
            int32_t num = *reinterpret_cast<int32_t*>(b + at + 8);
            std::wstring r;
            if (*data && num > 1 && num < 512) r.assign(*data, (size_t)(num - 1));
            if (*data) (*GMalloc)->Free(*data);
            *data = nullptr;
            return r;
        }
    };
    static auto live_pawn_ptr(uintptr_t p) -> UObject*
    {
        if (p < 0x10000) return nullptr;
        __try
        {
            auto* o = reinterpret_cast<UObject*>(p);
            int32_t idx = o->GetInternalIndex();
            if (idx < 0) return nullptr;
            FUObjectItem* it = FUObjectArray::IndexToObject(idx);
            if (!it || it->GetUObject() != o) return nullptr;
            if (it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21)))) return nullptr;
            return o;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    }
    static auto live_pawn(double a) -> UObject*
    {
        return live_pawn_ptr(static_cast<uintptr_t>(a));
    }
    using EqRecFn = uint8_t* (*)(void*, uint32_t);
    using EqOffFn = uint32_t* (*)(void*, uint32_t*, uint32_t);
    using EqOnFn = void (*)(void*, uint32_t, uint32_t, uint32_t);
    static uint8_t* g_eqBase = nullptr;
    static int g_eqInit = 0;
    static auto eq_mem(const uint8_t* p, const uint8_t* b, size_t n) -> bool
    {
        __try { return std::memcmp(p, b, n) == 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static auto eq_ready() -> bool
    {
        if (g_eqInit) return g_eqInit > 0;
        static const uint8_t kOff[] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x38, 0x48, 0x89, 0xd6, 0x41, 0x8d, 0x40, 0xff};
        static const uint8_t kOn[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x40, 0x44, 0x89};
        static const uint8_t kRc[] = {0x56, 0x48, 0x83, 0xec, 0x20, 0x89, 0xd6, 0x8b, 0x05};
        auto* b = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
        if (!b || !eq_mem(b + 0x84a8d8, kOff, sizeof kOff) || !eq_mem(b + 0x340692a, kOn, sizeof kOn) || !eq_mem(b + 0x25f9944, kRc, sizeof kRc))
        {
            g_eqInit = -1;
            note("slots: bytes diferentes (exe novo?): slots desligados");
            return false;
        }
        g_eqBase = b;
        g_eqInit = 1;
        return true;
    }
    static auto eq_obj_raw(const uint8_t* pw) -> uint8_t*
    {
        __try
        {
            const uint8_t* core = *reinterpret_cast<const uint8_t* const*>(pw + 0x650);
            if (reinterpret_cast<uintptr_t>(core) < 0x10000) return nullptr;
            uint8_t* obj = *reinterpret_cast<uint8_t* const*>(core + 0x678);
            return reinterpret_cast<uintptr_t>(obj) < 0x10000 ? nullptr : obj;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    }
    static auto eq_sid_raw(uint32_t uid, char* out, int cap) -> int
    {
        out[0] = 0;
        __try
        {
            const uint8_t* rec = reinterpret_cast<EqRecFn>(g_eqBase + 0x25f9944)(nullptr, uid);
            if (reinterpret_cast<uintptr_t>(rec) < 0x10000) return -1;
            int32_t idx = *reinterpret_cast<const int32_t*>(rec + 0x38);
            if (idx == 0) return -1;
            const uint8_t* tab = g_eqBase + 0xb10f588 + (idx < 0 ? 0x20090 : 0);
            int32_t u = (idx >> 31) ^ idx;
            int32_t cnt = *reinterpret_cast<const int32_t*>(tab + 0x20008);
            if (u <= 0 || u >= cnt) return -1;
            const uint8_t* ch = reinterpret_cast<const uint8_t* const*>(tab)[u >> 10];
            if (reinterpret_cast<uintptr_t>(ch) < 0x10000) return -1;
            const uint8_t* en = ch + (size_t)(u & 0x3ff) * 0x20;
            const wchar_t* s = *reinterpret_cast<const wchar_t* const*>(en);
            int32_t len = *reinterpret_cast<const int32_t*>(en + 8);
            if (!s || len <= 0 || len > 256) return -1;
            int k = 0;
            for (int i = 0; i < len && s[i]; ++i)
            {
                wchar_t c = s[i];
                bool ok = (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_' || c == L'-' || c == L'.';
                if (k >= cap - 1 || !ok) { out[0] = 0; return -2; }
                out[k++] = (char)c;
            }
            out[k] = 0;
            return k > 0 ? k : -1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return -1; }
    }
    static auto eq_ids_raw(const uint8_t* obj, uint32_t* ids) -> bool
    {
        __try
        {
            for (int s = 1; s <= 16; ++s) ids[s] = *reinterpret_cast<const uint32_t*>(obj + 0x1d8 + (size_t)s * 0x18);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static auto eq_pack_raw(const uint8_t* obj, uint32_t* ids, int cap) -> int
    {
        __try
        {
            const uint8_t* c = *reinterpret_cast<const uint8_t* const*>(obj + 0x1c0);
            if (reinterpret_cast<uintptr_t>(c) < 0x10000) return -1;
            const uint8_t* l = *reinterpret_cast<const uint8_t* const*>(c + 0x110);
            int32_t n = *reinterpret_cast<const int32_t*>(c + 0x118);
            if (n < 0 || n > 4096 || (n > 0 && reinterpret_cast<uintptr_t>(l) < 0x10000)) return -1;
            int k = 0;
            for (int i = 0; i < n && k < cap; ++i) ids[k++] = *reinterpret_cast<const uint32_t*>(l + (size_t)i * 16);
            return k;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }
    static auto eq_off_raw(uint8_t* obj, uint32_t slot, uint32_t* out) -> bool
    {
        uintptr_t pf0 = s2n_pf::save();
        __try
        {
            reinterpret_cast<EqOffFn>(g_eqBase + 0x84a8d8)(obj, out, slot);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { s2n_pf::fix(pf0); return false; }
    }
    static auto eq_on_raw(uint32_t id, uint32_t slot) -> bool
    {
        uintptr_t pf0 = s2n_pf::save();
        __try
        {
            void* mgr = *reinterpret_cast<void* const*>(g_eqBase + 0xa2c85f8);
            if (!mgr) return false;
            reinterpret_cast<EqOnFn>(g_eqBase + 0x340692a)(mgr, id, slot, 0);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { s2n_pf::fix(pf0); return false; }
    }
    static auto eq_sid(uint32_t id) -> std::string
    {
        char b[96];
        return eq_sid_raw(id, b, (int)sizeof b) > 0 ? std::string(b) : std::string();
    }
    static auto worn_read_filtered(UObject* pw, bool skipInPack, std::vector<std::pair<int, std::string>>& out) -> bool
    {
        out.clear();
        if (!pw || !eq_ready()) return false;
        uint8_t* obj = eq_obj_raw(reinterpret_cast<const uint8_t*>(pw));
        uint32_t ids[17] = {0};
        if (!obj || !eq_ids_raw(obj, ids)) return false;
        std::vector<uint32_t> pack;
        int np = 0;
        if (skipInPack)
        {
            pack.resize(4096);
            np = eq_pack_raw(obj, pack.data(), (int)pack.size());
            if (np < 0) return false;
        }
        for (int s = 1; s <= 16; ++s)
        {
            if (ids[s] >= 0xfffffff0u) continue;
            if (skipInPack)
            {
                bool dup = false;
                for (int i = 0; i < np; ++i)
                    if (pack[(size_t)i] == ids[s]) { dup = true; break; }
                if (dup) continue;
            }
            std::string sid = eq_sid(ids[s]);
            if (!tok_ok(sid))
            {
                out.clear();
                return false;
            }
            out.push_back({s, sid});
        }
        return true;
    }
    static auto worn_read(UObject* pw, std::vector<std::pair<int, std::string>>& out) -> bool
    {
        return worn_read_filtered(pw, false, out);
    }
    static auto take_snapshot(const std::wstring& br, UObject* pw, const std::string& sids, const std::string& wc, Snap& s, std::string& err) -> bool
    {
        UObject* med = UObjectGlobals::StaticFindObject<UObject*>(nullptr, nullptr, STR("/Script/Stalker2.Default__CppMediator"));
        if (!med) { err = "CppMediator ausente"; return false; }
        auto Q = quest_set(br);
        auto list = split_csv(sids);
        if (list.empty()) { err = "lista de SIDs vazia"; return false; }
        int fails = 0, skipped = 0;
        std::unordered_map<std::string, int> have;
        for (auto& sid : list)
        {
            if (Q.count(sid)) { ++skipped; continue; }
            Call c(med, STR("GetItemsCountInInventory"));
            c.ob(STR("Obj"), pw).str(STR("ItemName"), widen(sid));
            if (!c.run()) { ++fails; continue; }
            int n = c.ri();
            if (n > 0) { s.items.push_back({sid, n}); have[sid] = n; }
        }
        if (fails > 0 && s.items.empty()) { err = std::to_string(fails) + " chamadas GetItemsCountInInventory falharam"; return false; }
        {
            std::vector<std::pair<int, std::string>> wv;
            if (worn_read(pw, wv))
            {
                s.hasWorn = true;
                for (auto& [slot, sid] : wv)
                {
                    if (Q.count(sid)) continue;
                    s.worn.push_back({slot, sid});
                    auto it = std::find_if(s.items.begin(), s.items.end(), [&](const std::pair<std::string, int>& x) { return x.first == sid; });
                    if (it != s.items.end()) it->second += 1;
                    else s.items.push_back({sid, 1});
                    have[sid] += 1;
                }
            }
        }
        { Call c(pw, STR("GetMoney")); if (c.run()) s.money = c.rf(); }
        {
            Call c(med, STR("GetPlayerItemInHandsData"));
            if (c.run())
            {
                int32_t base = c.off();
                std::wstring m = c.take_str(base + 8), sup = c.take_str(base + 0x18);
                s.hand = narrow(m);
                if (!tok_ok(s.hand) || Q.count(s.hand)) s.hand.clear();
            }
        }
        { Call c(pw, STR("GetAmmoCountInWeapon")); if (c.run()) s.ammo = c.ri(); }
        if (!s.hand.empty() && !have.count(s.hand)) s.items.push_back({s.hand, 1});
        s.state = "taken";
        s.w = tok_ok(wc) ? wc : std::string();
        s.id = std::to_string(wall_ms());
        if (!snap_write(br, s)) { err = "sx_snap.txt nao gravou"; return false; }
        int tot = 0;
        for (auto& it : s.items) tot += it.second;
        char m[64];
        std::snprintf(m, sizeof m, "%.0f", s.money);
        note("retrato do cliente " + s.id + ": " + std::to_string(s.items.size()) + " tipos / " + std::to_string(tot) + " itens, dinheiro " + m + ", na mao " +
             (s.hand.empty() ? "-" : s.hand) + " (" + std::to_string(s.ammo) + " no pente); " + std::to_string(skipped) + " SIDs de missao pulados" +
             (fails ? (", " + std::to_string(fails) + " chamadas falharam") : "") + (s.hasWorn ? ", " + std::to_string(s.worn.size()) + " itens nos slots" : std::string(", slots ilegiveis")));
        return true;
    }

    static auto now_s() -> double
    {
        static const auto t0 = std::chrono::steady_clock::now();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
    static auto br_of(const LuaMadeSimple::Lua& lua) -> std::wstring
    {
        if (!lua.is_string()) return {};
        std::wstring b = widen(std::string(lua.get_string()));
        if (!b.empty() && b.back() != L'\\' && b.back() != L'/') b += L"\\";
        return b;
    }
    static auto str_arg(const LuaMadeSimple::Lua& lua) -> std::string { return lua.is_string() ? std::string(lua.get_string()) : std::string(); }
    static auto num_arg(const LuaMadeSimple::Lua& lua, double def) -> double { return lua.is_number() ? lua.get_number() : def; }

    static auto lua_host(const LuaMadeSimple::Lua& lua) -> int
    {
        std::wstring br = br_of(lua);
        int kh = (int)num_arg(lua, -1);
        lua.set_string(br.empty() ? std::string("sem bridge") : host_tick(br, kh, now_s()));
        return 1;
    }
    static auto lua_snap(const LuaMadeSimple::Lua& lua) -> int
    {
        std::wstring br = br_of(lua);
        double addr = num_arg(lua, 0);
        std::string sids = str_arg(lua);
        Snap old;
        if (snap_read(br, old) && old.state == "installed")
        {
            int tot = 0;
            for (auto& it : old.items) tot += it.second;
            lua.set_string(old.id); lua.set_number(tot); lua.set_number(old.money); lua.set_string(old.hand); lua.set_bool(true);
            return 5;
        }
        UObject* pw = live_pawn(addr);
        if (!pw) { lua.set_nil(); lua.set_string("pawn invalido"); return 2; }
        Snap s;
        std::string err;
        if (!take_snapshot(br, pw, sids, std::string(), s, err)) { note("retrato falhou: " + err); lua.set_nil(); lua.set_string(err); return 2; }
        int tot = 0;
        for (auto& it : s.items) tot += it.second;
        lua.set_string(s.id); lua.set_number(tot); lua.set_number(s.money); lua.set_string(s.hand); lua.set_bool(false);
        return 5;
    }
#endif
    static auto get_text(const Snap& s, std::string& items) -> void
    {
        items.clear();
        for (auto& it : s.items) { if (!items.empty()) items += ","; items += it.first + "=" + std::to_string(it.second); }
    }
    static auto mark(const std::wstring& br, const std::string& id, const std::string& st) -> bool
    {
        Snap s;
        if (!snap_read(br, s) || s.id != id || !(st == "installed" || st == "applied" || st == "dropped")) return false;
        s.state = st;
        bool ok = snap_write(br, s);
        note("retrato " + id + " -> " + st + (ok ? "" : " (NAO gravou)"));
        return ok;
    }
#ifndef S2N_JOIN_TEST
    static auto lua_get(const LuaMadeSimple::Lua& lua) -> int
    {
        std::wstring br = br_of(lua);
        Snap s;
        if (!snap_read(br, s)) { lua.set_string("none"); return 1; }
        std::string items, qs;
        get_text(s, items);
        for (auto& q : quest_set(br)) { if (!qs.empty()) qs += ","; qs += q; }
        lua.set_string(s.state); lua.set_string(s.id); lua.set_number(s.money); lua.set_string(items); lua.set_string(qs); lua.set_string(s.hand);
        return 6;
    }
    static auto lua_mark(const LuaMadeSimple::Lua& lua) -> int
    {
        std::wstring br = br_of(lua);
        std::string id = str_arg(lua), st = str_arg(lua);
        lua.set_bool(mark(br, id, st));
        return 1;
    }
    static auto lua_want(const LuaMadeSimple::Lua& lua) -> int
    {
        std::wstring br = br_of(lua);
        std::string id = str_arg(lua);
        if (br.empty()) { lua.set_bool(false); return 1; }
        if (id.empty()) { DeleteFileW((br + L"sx_want.txt").c_str()); lua.set_bool(true); return 1; }
        if (!tok_ok(id)) { lua.set_bool(false); return 1; }
        DeleteFileW((br + L"sx_in.pkg").c_str());
        lua.set_bool(write_cache_atomic(br + L"sx_want.txt", id + "\n"));
        return 1;
    }
    static auto lua_in(const LuaMadeSimple::Lua& lua) -> int
    {
        std::wstring br = br_of(lua);
        std::string id = str_arg(lua), d;
        lua.set_string(in_state(br, id, d));
        lua.set_string(d);
        return 2;
    }
    static auto lua_install(const LuaMadeSimple::Lua& lua) -> int
    {
        std::wstring br = br_of(lua);
        std::string id = str_arg(lua), guid, cid, err;
        int kh = -1;
        if (!install(br, id, guid, kh, cid, err)) { note("instalacao recusada: " + err); lua.set_bool(false); lua.set_string(err); return 2; }
        lua.set_bool(true); lua.set_string(guid); lua.set_number(kh); lua.set_string(cid);
        return 4;
    }
    static auto lua_undo(const LuaMadeSimple::Lua& lua) -> int
    {
        std::wstring br = br_of(lua);
        std::string g = str_arg(lua);
        lua.set_bool(undo(br, g));
        return 1;
    }
    static auto lua_status(const LuaMadeSimple::Lua& lua) -> int
    {
        std::string last;
        { std::lock_guard<std::mutex> lk(g_lastMu); last = g_last; }
        lua.set_string("s2n_join b167: " + last);
        return 1;
    }

    template <int (*F)(const LuaMadeSimple::Lua&)>
    auto guarded(const LuaMadeSimple::Lua& lua) -> int
    {
        try { return F(lua); }
        catch (const std::exception& ex) { { std::lock_guard<std::mutex> lk(g_lastMu); g_last = std::string("excecao: ") + ex.what(); } lua.set_nil(); return 1; }
        catch (...) { { std::lock_guard<std::mutex> lk(g_lastMu); g_last = "excecao"; } lua.set_nil(); return 1; }
    }
#endif
}

extern "C" bool s2n_join_api_host(const std::wstring* br, int kh, double nowS, std::string* out)
{
    try { *out = br->empty() ? std::string("sem bridge") : s2n_join::host_tick(*br, kh, nowS); return true; }
    catch (...) { *out = "excecao"; return false; }
}

extern "C" bool s2n_join_api_get(const std::wstring* br, std::string* state, std::string* id, double* money, std::string* items, std::string* qs, std::string* hand, std::string* w)
{
    try
    {
        s2n_join::Snap s;
        w->clear();
        if (!s2n_join::snap_read(*br, s)) { *state = "none"; id->clear(); *money = 0; items->clear(); qs->clear(); hand->clear(); return true; }
        s2n_join::get_text(s, *items);
        qs->clear();
        for (auto& q : s2n_join::quest_set(*br)) { if (!qs->empty()) *qs += ","; *qs += q; }
        *state = s.state;
        *id = s.id;
        *money = s.money;
        *hand = s.hand;
        *w = s.w;
        return true;
    }
    catch (...) { *state = "none"; return false; }
}

extern "C" bool s2n_join_api_mark(const std::wstring* br, const std::string* id, const std::string* st)
{
    try { return s2n_join::mark(*br, *id, *st); }
    catch (...) { return false; }
}

extern "C" bool s2n_join_api_want(const std::wstring* br, const std::string* id)
{
    try
    {
        if (br->empty()) return false;
        if (id->empty()) { DeleteFileW((*br + L"sx_want.txt").c_str()); return true; }
        if (!s2n_join::tok_ok(*id)) return false;
        DeleteFileW((*br + L"sx_in.pkg").c_str());
        return s2n_join::write_cache_atomic(*br + L"sx_want.txt", *id + "\n");
    }
    catch (...) { return false; }
}

extern "C" bool s2n_join_api_in(const std::wstring* br, const std::string* id, std::string* state, std::string* detail)
{
    try { *state = s2n_join::in_state(*br, *id, *detail); return true; }
    catch (...) { *state = "none"; return false; }
}

extern "C" bool s2n_join_api_install(const std::wstring* br, const std::string* id, std::string* guid, int* kh, std::string* cid, std::string* err)
{
    try
    {
        *kh = -1;
        if (!s2n_join::install(*br, *id, *guid, *kh, *cid, *err)) { s2n_join::note("instalacao recusada: " + *err); return false; }
        return true;
    }
    catch (...) { *err = "excecao"; return false; }
}

extern "C" bool s2n_join_api_undo(const std::wstring* br, const std::string* guid)
{
    try { return s2n_join::undo(*br, *guid); }
    catch (...) { return false; }
}

extern "C" bool s2n_join_api_wpfreeze_guid(const std::wstring* br, int hs, int kh, const std::string* wantGuid, std::string* guid, std::string* err)
{
    try
    {
        return s2n_join::wp_freeze_do(*br, hs, kh, wantGuid ? *wantGuid : std::string(), *guid, *err);
    }
    catch (...) { *err = "exception"; return false; }
}

extern "C" bool s2n_join_api_wpfreeze(const std::wstring* br, int hs, int kh, std::string* guid, std::string* err)
{
    return s2n_join_api_wpfreeze_guid(br, hs, kh, nullptr, guid, err);
}

extern "C" bool s2n_join_api_wpfreeze_start(const std::wstring* br, int hs, int kh, const std::string* wantGuid, uint64_t* seq, std::string* guid, std::string* err)
{
    try
    {
        if (seq) *seq = 0;
        if (guid) guid->clear();
        if (err) err->clear();
        if (!br || br->empty()) { if (err) *err = "no bridge folder"; return false; }
#ifdef S2N_JOIN_TEST
        std::string g, e;
        bool ok = s2n_join::wp_freeze_do(*br, hs, kh, wantGuid ? *wantGuid : std::string(), g, e);
        if (guid) *guid = std::move(g);
        if (err) *err = std::move(e);
        return ok;
#else
        s2n_join::HostWorker& w = s2n_join::worker();
        uint64_t mySeq = 0;
        bool regShutdown = false;
        {
            std::lock_guard<std::mutex> lk(w.mu);
            if (w.stopping) { if (err) *err = "shutting down"; return false; }
            mySeq = ++w.wpNextSeq;
            s2n_join::HostWorker::Job j;
            j.kind = s2n_join::HostWorker::Job::WpFreeze;
            j.br = *br;
            j.hs = hs;
            j.kh = kh;
            if (wantGuid) j.wantGuid = *wantGuid;
            j.seq = mySeq;
            w.q.push_back(std::move(j));
            if (w.q.size() > w.maxQDepth) w.maxQDepth = w.q.size();
            if (!w.started)
            {
                w.started = true;
                w.th = std::thread(s2n_join::worker_loop);
            }
            if (!w.shutdownRegistered)
            {
                w.shutdownRegistered = true;
                regShutdown = true;
            }
        }
        if (regShutdown) x0::hot::on_shutdown([] { s2n_join_shutdown(); });
        w.cv.notify_one();
        if (seq) *seq = mySeq;
        return true;
#endif
    }
    catch (...) { if (err) *err = "exception"; return false; }
}

extern "C" bool s2n_join_api_wpfreeze_poll(uint64_t seq, bool* done, bool* ok, std::string* guid, std::string* err)
{
    try
    {
        if (done) *done = false;
        if (ok) *ok = false;
        if (guid) guid->clear();
        if (err) err->clear();
#ifdef S2N_JOIN_TEST
        (void)seq;
        return false;
#else
        if (seq == 0) return false;
        s2n_join::HostWorker& w = s2n_join::worker();
        bool found = false;
        bool stillPending = false;
        s2n_join::HostWorker::WpDone res;
        {
            std::lock_guard<std::mutex> lk(w.mu);
            auto it = w.wpDone.find(seq);
            if (it != w.wpDone.end())
            {
                res = std::move(it->second);
                w.wpDone.erase(it);
                found = true;
            }
            else if (!w.stopping && seq > w.wpEvictedSeq && seq <= w.wpNextSeq)
            {
                stillPending = true;
            }
        }
        s2n_join::worker_diag_flush_gt();
        if (found)
        {
            if (done) *done = true;
            if (ok) *ok = res.ok;
            if (guid) *guid = std::move(res.guid);
            if (err) *err = std::move(res.err);
            return true;
        }
        return stillPending;
#endif
    }
    catch (...) { return false; }
}

extern "C" void s2n_join_shutdown()
{
    s2n_join::g_workerStopping.store(true, std::memory_order_release);
#ifndef S2N_JOIN_TEST
    s2n_join::HostWorker& w = s2n_join::worker();
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lk(w.mu);
        w.stopping = true;
        w.q.clear();
        w.hostQueued = false;
        toJoin = std::move(w.th);
    }
    w.cv.notify_all();
    if (toJoin.joinable() && toJoin.get_id() != std::this_thread::get_id())
        toJoin.join();
#endif
}

extern "C" bool s2n_join_api_wptake(const std::wstring* br, const std::string* id, int* kh, int* hs, std::string* cid, long long* size, std::string* err)
{
    try
    {
        std::string blob;
        if (!s2n_join::read_file(*br + L"sx_in.pkg", blob)) { *err = "sx_in.pkg missing"; return false; }
        std::string got = s2m_wpkg::field(blob.substr(0, std::min<size_t>(blob.find('\n'), 600)), "id");
        if (got != *id) { *err = "package of another request (" + got + ")"; return false; }
        s2m_wpkg::Stored s;
        if (!s2m_wpkg::store(*br, blob, 2, s, *err)) return false;
        DeleteFileW((*br + L"sx_in.pkg").c_str());
        *kh = s.kh; *hs = s.hs; *cid = s.cid; *size = s.size;
        s2n_join::note("host world package " + s.id + " stored: wp_in\\" + s.file + " (save #" + std::to_string(s.hs) + ", kh=" + std::to_string(s.kh) + ", " + std::to_string(s.size) + " B)");
        return true;
    }
    catch (...) { *err = "exception"; return false; }
}

extern "C" bool s2n_join_api_wplast(const std::wstring* br, std::string* file, std::string* cid, int* kh, int* hs)
{
    try
    {
        s2m_wpkg::Stored s;
        if (!s2m_wpkg::last(*br, s)) return false;
        *file = s.file; *cid = s.cid; *kh = s.kh; *hs = s.hs;
        return true;
    }
    catch (...) { return false; }
}

#ifndef S2N_JOIN_TEST
namespace s2n_join_wsp
{
    struct Job
    {
        std::mutex m;
        std::mutex commitM;
        uint64_t gen = 0;
        std::atomic<uint64_t> cancelGen{0};
        std::string state = "none";
        std::string detail;
        std::thread th;
        bool shutdownReg = false;
    };

    Job& job()
    {
        static Job j;
        return j;
    }

    bool cancelled(uint64_t myGen)
    {
        return myGen <= job().cancelGen.load(std::memory_order_acquire);
    }

    void set(uint64_t myGen, const std::string& st, const std::string& d)
    {
        std::lock_guard<std::mutex> l(job().m);
        if (myGen != job().gen) return;
        job().state = st;
        job().detail = d;
    }

    void work(uint64_t myGen, std::wstring br, std::wstring dir, std::string guid, std::string file, bool own, bool strip, bool keepHostQ, std::set<std::string> qSids)
    {
        try
        {
            if (cancelled(myGen)) return;
            auto t0 = std::chrono::steady_clock::now();
            std::wstring sav = dir + s2n_join::widen(guid) + L".sav";
            std::string cf, blob, e;
            if (!s2n_join::read_file(sav, cf)) { set(myGen, "fail", "client save " + guid + ".sav unreadable"); return; }
            if (!s2n_join::read_file(br + L"wp_in\\" + s2n_join::widen(file), blob)) { set(myGen, "fail", "world package " + file + " unreadable"); return; }
            s2m_wpkg::Pkg k;
            if (!s2m_wpkg::parse(blob, k, e)) { set(myGen, "fail", "world package: " + e); return; }
            if (cancelled(myGen)) return;
            s2m_savefile::Opt o;
            o.keepPos = !own;
            o.vitals = true;
            o.strip = strip;
            o.keepHostQuestItems = keepHostQ && !qSids.empty();
            o.questSids = std::move(qSids);
            s2m_wsplice::Out out;
            if (!s2m_wsplice::run(cf, k.data, s2m_oodle::codec(), o, out, e)) { set(myGen, "fail", e); return; }
            std::string failMsg;
            bool aborted = false;
            {
                std::lock_guard<std::mutex> cl(job().commitM);
                if (cancelled(myGen))
                {
                    aborted = true;
                }
                else
                {
                    std::string now;
                    if (!s2n_join::read_file(sav, now) || now != cf)
                        failMsg = "the game wrote this client save again during the splice";
                    else if (!s2m_wpkg::write_atomic(br + L"wsp_backup.sav", cf))
                        failMsg = "backup wsp_backup.sav not written";
                    else
                    {
                        std::string info = guid + ".sav before the splice with " + file + "\n";
                        s2m_wpkg::write_atomic(br + L"wsp_backup.txt", info);
                        if (!s2m_wpkg::write_atomic(sav, out.file))
                        {
                            bool rb = s2m_wpkg::write_atomic(sav, cf);
                            failMsg = rb ? "spliced save not written or read back wrong: original put back"
                                         : "spliced save not written and rollback failed (backup in wsp_backup.sav)";
                        }
                    }
                }
            }
            if (aborted) return;
            if (!failMsg.empty()) { set(myGen, "fail", failMsg); return; }
            long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            char d[700];
            std::snprintf(d, sizeof d,
                          "world %zu B + own character %zu items (host had %zu), money host %u client %u -> spliced %u, %zu B raw, %zu B file, %zu names added, remap_miss %zu untracked %zu, %s position, %s, %lld ms",
                          out.worldRaw, out.items, out.hostItems, out.hostMoney, out.clientMoney, out.money, out.outRaw, out.file.size(), out.rep.namesAdded.size(), out.remapMiss,
                          out.remapUntracked, own ? "own" : "host", out.strip.empty() ? "not stripped" : out.strip.c_str(), ms);
            std::string det = d;
            if (!out.hostInv.empty()) det += " host_inv=[" + out.hostInv + "]";
            if (!out.clientInv.empty()) det += " client_inv=[" + out.clientInv + "]";
            set(myGen, "done", det);
        }
        catch (const std::exception& x) { set(myGen, "fail", std::string("exception: ") + x.what()); }
        catch (...) { set(myGen, "fail", "exception"); }
    }
}

extern "C" void s2n_join_api_wspcancel();

extern "C" bool s2n_join_api_wspstart(const std::wstring* br, const std::string* dir, const std::string* guid, const std::string* file, bool own, bool strip, std::string* err)
{
    uint64_t myGen = 0;
    try
    {
        if (!s2m_oodle::ready(*err)) return false;
        if (guid->size() != 32 || file->empty() || file->find_first_of("\\/:") != std::string::npos) { *err = "bad save or package name"; return false; }
        std::thread oldTh;
        bool regShutdown = false;
        {
            std::lock_guard<std::mutex> l(s2n_join_wsp::job().m);
            if (s2n_join_wsp::job().state == "run") { *err = "a splice is already running"; return false; }
            oldTh = std::move(s2n_join_wsp::job().th);
            myGen = ++s2n_join_wsp::job().gen;
            s2n_join_wsp::job().state = "run";
            s2n_join_wsp::job().detail.clear();
            if (!s2n_join_wsp::job().shutdownReg) { s2n_join_wsp::job().shutdownReg = true; regShutdown = true; }
        }
        if (oldTh.joinable()) oldTh.join();
#ifndef S2N_JOIN_TEST
        if (regShutdown)
            x0::hot::on_shutdown([] {
                s2n_join_api_wspcancel();
                std::thread t;
                {
                    std::lock_guard<std::mutex> l(s2n_join_wsp::job().m);
                    t = std::move(s2n_join_wsp::job().th);
                }
                if (t.joinable()) t.join();
            });
#else
        (void)regShutdown;
#endif
        bool keepHostQ = x0::fi("wskeepqi", 1) == 1;
        std::set<std::string> qSids;
        if (keepHostQ)
        {
            const auto& ql = s2m_quest::qi_list();
            qSids.insert(ql.begin(), ql.end());
        }
        std::thread nw(s2n_join_wsp::work, myGen, *br, s2n_join::widen(*dir), *guid, *file, own, strip, keepHostQ, std::move(qSids));
        {
            std::lock_guard<std::mutex> l(s2n_join_wsp::job().m);
            s2n_join_wsp::job().th = std::move(nw);
        }
        return true;
    }
    catch (...)
    {
        *err = "exception";
        if (myGen) s2n_join_wsp::set(myGen, "fail", "start exception");
        return false;
    }
}

extern "C" bool s2n_join_api_wsppoll(std::string* state, std::string* detail)
{
    std::lock_guard<std::mutex> l(s2n_join_wsp::job().m);
    *state = s2n_join_wsp::job().state;
    *detail = s2n_join_wsp::job().detail;
    return true;
}

extern "C" void s2n_join_api_wspcancel()
{
    {
        std::lock_guard<std::mutex> l(s2n_join_wsp::job().m);
        uint64_t g = s2n_join_wsp::job().gen;
        uint64_t prev = s2n_join_wsp::job().cancelGen.load(std::memory_order_relaxed);
        if (g > prev) s2n_join_wsp::job().cancelGen.store(g, std::memory_order_release);
        if (s2n_join_wsp::job().state == "run")
        {
            s2n_join_wsp::job().state = "none";
            s2n_join_wsp::job().detail.clear();
        }
    }
    std::lock_guard<std::mutex> cl(s2n_join_wsp::job().commitM);
}


extern "C" bool s2n_join_api_snap(const std::wstring* br, uint64_t addr, const std::string* sids, const std::string* wc, std::string* id, int* n, double* money, std::string* hand, bool* reused, std::string* err)
{
    try
    {
        s2n_join::Snap old;
        if (s2n_join::snap_read(*br, old) && old.state == "installed" && (wc->empty() || old.w == *wc))
        {
            int tot = 0;
            for (auto& it : old.items) tot += it.second;
            *id = old.id; *n = tot; *money = old.money; *hand = old.hand; *reused = true;
            return true;
        }
        UObject* pw = s2n_join::live_pawn((double)addr);
        if (!pw) { *err = "pawn invalido"; return false; }
        s2n_join::Snap s;
        std::string e;
        if (!s2n_join::take_snapshot(*br, pw, *sids, *wc, s, e)) { s2n_join::note("retrato falhou: " + e); *err = e; return false; }
        int tot = 0;
        for (auto& it : s.items) tot += it.second;
        *id = s.id; *n = tot; *money = s.money; *hand = s.hand; *reused = false;
        return true;
    }
    catch (...) { *err = "excecao"; return false; }
}

extern "C" bool s2n_join_api_snapworn(const std::wstring* br, std::string* out)
{
    try
    {
        out->clear();
        s2n_join::Snap s;
        if (!s2n_join::snap_read(*br, s) || !s.hasWorn) return false;
        for (auto& [slot, sid] : s.worn) { if (!out->empty()) *out += ","; *out += std::to_string(slot) + "=" + sid; }
        return true;
    }
    catch (...) { return false; }
}

extern "C" bool s2n_join_api_worn(uint64_t pawn, std::string* out)
{
    try
    {
        out->clear();
        std::vector<std::pair<int, std::string>> wv;
        if (!s2n_join::worn_read(s2n_join::live_pawn_ptr(static_cast<uintptr_t>(pawn)), wv)) return false;
        for (auto& [slot, sid] : wv) { if (!out->empty()) *out += ","; *out += std::to_string(slot) + "=" + sid; }
        return true;
    }
    catch (...) { return false; }
}

extern "C" bool s2n_join_api_worn_extra(uint64_t pawn, std::string* out)
{
    try
    {
        out->clear();
        std::vector<std::pair<int, std::string>> wv;
        if (!s2n_join::worn_read_filtered(s2n_join::live_pawn_ptr(static_cast<uintptr_t>(pawn)), true, wv)) return false;
        for (auto& [slot, sid] : wv) { if (!out->empty()) *out += ","; *out += std::to_string(slot) + "=" + sid; }
        return true;
    }
    catch (...) { return false; }
}

extern "C" bool s2n_join_api_unequip(uint64_t pawn, int slot, std::string* err)
{
    try
    {
        UObject* pw = s2n_join::live_pawn_ptr(static_cast<uintptr_t>(pawn));
        if (!pw || slot < 1 || slot > 16 || !s2n_join::eq_ready()) { *err = "pawn, slot ou api"; return false; }
        {
            s2n_join::Call pc(pw, STR("IsPlayerControlled"));
            if (!pc.run() || !pc.rb()) { *err = "nao e jogador local"; return false; }
        }
        uint8_t* obj = s2n_join::eq_obj_raw(reinterpret_cast<const uint8_t*>(pw));
        uint32_t out = 0xffffffffu;
        if (!obj || !s2n_join::eq_off_raw(obj, (uint32_t)slot, &out)) { *err = "excecao"; return false; }
        uint32_t ids[17] = {0};
        if (!s2n_join::eq_ids_raw(obj, ids) || ids[slot] < 0xfffffff0u) { *err = "o slot continua ocupado"; return false; }
        return true;
    }
    catch (...) { *err = "excecao"; return false; }
}

extern "C" bool s2n_join_api_equip_uid(uint64_t pawn, uint32_t uid, int slot, std::string* err)
{
    try
    {
        UObject* pw = s2n_join::live_pawn_ptr(static_cast<uintptr_t>(pawn));
        if (!pw || uid == 0 || uid >= 0xfffffff0u || slot < 1 || slot > 16 || !s2n_join::eq_ready()) { *err = "pawn, uid, slot ou api"; return false; }
        {
            s2n_join::Call pc(pw, STR("IsPlayerControlled"));
            if (!pc.run() || !pc.rb()) { *err = "nao e jogador local"; return false; }
        }
        uint8_t* obj = s2n_join::eq_obj_raw(reinterpret_cast<const uint8_t*>(pw));
        if (!obj) { *err = "sem inventario"; return false; }
        if (!s2n_join::eq_on_raw(uid, (uint32_t)slot)) { *err = "excecao"; return false; }
        uint32_t ids[17] = {0};
        if (s2n_join::eq_ids_raw(obj, ids) && ids[slot] == uid) return true;
        *err = "o jogo nao vestiu";
        return false;
    }
    catch (...) { *err = "excecao"; return false; }
}

extern "C" bool s2n_join_api_equip(uint64_t pawn, const std::string* sid, int slot, std::string* err)
{
    try
    {
        UObject* pw = s2n_join::live_pawn_ptr(static_cast<uintptr_t>(pawn));
        if (!pw || slot < 1 || slot > 16 || !s2n_join::eq_ready()) { *err = "pawn, slot ou api"; return false; }
        {
            s2n_join::Call pc(pw, STR("IsPlayerControlled"));
            if (!pc.run() || !pc.rb()) { *err = "nao e jogador local"; return false; }
        }
        uint8_t* obj = s2n_join::eq_obj_raw(reinterpret_cast<const uint8_t*>(pw));
        if (!obj) { *err = "sem inventario"; return false; }
        std::vector<uint32_t> pack(1024);
        int n = s2n_join::eq_pack_raw(obj, pack.data(), (int)pack.size());
        if (n < 0) { *err = "mochila ilegivel"; return false; }
        for (int i = 0; i < n; ++i)
        {
            if (pack[i] >= 0xfffffff0u || s2n_join::eq_sid(pack[i]) != *sid) continue;
            if (!s2n_join::eq_on_raw(pack[i], (uint32_t)slot)) { *err = "excecao"; return false; }
            uint32_t ids[17] = {0};
            if (s2n_join::eq_ids_raw(obj, ids) && ids[slot] == pack[i]) return true;
            *err = "o jogo nao vestiu";
            return false;
        }
        *err = "nao esta na mochila";
        return false;
    }
    catch (...) { *err = "excecao"; return false; }
}
extern "C" bool s2n_hand_sid(char* out, int cap)
{
    if (!out || cap < 2) return false;
    out[0] = 0;
    try
    {
        UObject* med = UObjectGlobals::StaticFindObject<UObject*>(nullptr, nullptr, STR("/Script/Stalker2.Default__CppMediator"));
        if (!med) return false;
        s2n_join::Call c(med, STR("GetPlayerItemInHandsData"));
        if (!c.run()) return false;
        int32_t base = c.off();
        std::wstring m = c.take_str(base + 8);
        std::wstring sup = c.take_str(base + 0x18);
        (void)sup;
        std::string s = s2n_join::narrow(m);
        if (!s2n_join::tok_ok(s) || (int)s.size() >= cap) return false;
        std::memcpy(out, s.c_str(), s.size() + 1);
        return true;
    }
    catch (...) { out[0] = 0; return false; }
}
#else
extern "C" void s2n_join_api_test_dir(const std::wstring* d) { s2n_join::g_testDir = *d; }
extern "C" void s2n_join_api_test_boot(long long ms)
{
    s2n_join::g_bootMs = ms;
    s2n_join::g_bootDone.clear();
}
#endif

#ifndef S2N_JOIN_TEST
void s2n_join_register(RC::LuaMadeSimple::Lua& l)
{
    using namespace s2n_join;
    l.register_function("s2n_sx_host", guarded<lua_host>);
    l.register_function("s2n_sx_snap", guarded<lua_snap>);
    l.register_function("s2n_sx_get", guarded<lua_get>);
    l.register_function("s2n_sx_mark", guarded<lua_mark>);
    l.register_function("s2n_sx_want", guarded<lua_want>);
    l.register_function("s2n_sx_in", guarded<lua_in>);
    l.register_function("s2n_sx_install", guarded<lua_install>);
    l.register_function("s2n_sx_undo", guarded<lua_undo>);
    l.register_function("s2n_sx_status", guarded<lua_status>);
}
#endif
