#pragma once
// Always-on 4 KB single-page mmap breadcrumb + suspend-safe 1 Hz hang watchdog.
//
// The single-page file (<bridge>/nola_bread.bin) is updated in place via lock-free
// writes and survives hard crashes without needing SetUnhandledExceptionFilter
// (which UE5 GuardedMain intercepts on Windows).
//
// The hang watchdog suspends the game thread ONLY long enough to capture RIP/RSP
// into stack locals and immediately resumes it — ZERO heap allocations, logging,
// or Win32 loader calls occur while the game thread is suspended.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace nola::watchdog
{
    struct BreadPage
    {
        char magic[8];        // "NOLA_BRD"
        uint32_t version;     // 1
        uint32_t pid;
        uint64_t qpc_freq;
        int64_t boot_wall_us;
        std::atomic<uint64_t> seq;
        std::atomic<uint64_t> last_tick_qpc;
        std::atomic<uint64_t> world_epoch;
        std::atomic<uint32_t> in_tick;
        std::atomic<uint32_t> hang_count;
        char role[16];
        char build[32];
        char phase[64];
        char row[64];
        char tag[48];
    };
    static_assert(sizeof(BreadPage) <= 4096, "BreadPage must fit in a single 4 KB page");

    using LoadingFn = bool (*)();
    using TriggerFn = void (*)(const char* reason);

    class Watchdog
    {
      public:
        static Watchdog& get()
        {
            static Watchdog w;
            return w;
        }

        void start(const std::wstring& bridgeDir, const std::string& role, DWORD gameTid, LoadingFn loadingFn, TriggerFn triggerFn)
        {
            bool expected = false;
            if (!started_.compare_exchange_strong(expected, true)) return;
            dir_ = bridgeDir;
            gameTid_ = gameTid;
            loadingFn_ = loadingFn;
            triggerFn_ = triggerFn;
            LARGE_INTEGER fq{};
            QueryPerformanceFrequency(&fq);
            freq_ = (uint64_t)(fq.QuadPart > 0 ? fq.QuadPart : 1);

            open_page(role);
            hGame_ = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, gameTid_);
            stop_.store(false, std::memory_order_release);
            th_ = std::thread([this] { run(); });
        }

        void stop()
        {
            if (!started_.exchange(false)) return;
            stop_.store(true, std::memory_order_release);
            if (th_.joinable()) th_.join();
            if (hGame_) { CloseHandle(hGame_); hGame_ = nullptr; }
            close_page();
        }

        void set_role(const std::string& role)
        {
            if (page_) copy_cstr(page_->role, sizeof page_->role, role.c_str());
        }

        void beat(uint64_t worldEpoch)
        {
            uint64_t q = qpc();
            lastTickQpc_.store(q, std::memory_order_release);
            worldEpoch_.store(worldEpoch, std::memory_order_relaxed);
            inTick_.store(1, std::memory_order_relaxed);
            if (page_)
            {
                page_->last_tick_qpc.store(q, std::memory_order_relaxed);
                page_->world_epoch.store(worldEpoch, std::memory_order_relaxed);
                page_->in_tick.store(1, std::memory_order_relaxed);
                page_->seq.fetch_add(1, std::memory_order_relaxed);
            }
        }

        void end_tick()
        {
            inTick_.store(0, std::memory_order_relaxed);
            curPhase_.store("engine", std::memory_order_relaxed);
            curRow_.store("-", std::memory_order_relaxed);
            if (page_)
            {
                page_->in_tick.store(0, std::memory_order_relaxed);
                copy_cstr(page_->phase, sizeof page_->phase, "engine");
                copy_cstr(page_->row, sizeof page_->row, "-");
            }
        }

        void set_phase(const char* phase)
        {
            const char* p = phase ? phase : "-";
            curPhase_.store(p, std::memory_order_relaxed);
            if (page_) copy_cstr(page_->phase, sizeof page_->phase, p);
        }

        void set_row(const char* row)
        {
            const char* r = row ? row : "-";
            curRow_.store(r, std::memory_order_relaxed);
            if (page_) copy_cstr(page_->row, sizeof page_->row, r);
        }

        void set_tag(const char* tag)
        {
            const char* t = tag ? tag : "-";
            curTag_.store(t, std::memory_order_relaxed);
            if (page_) copy_cstr(page_->tag, sizeof page_->tag, t);
        }

        uint32_t hang_count() const { return hangs_.load(std::memory_order_relaxed); }

      private:
        static uint64_t qpc()
        {
            LARGE_INTEGER v{};
            QueryPerformanceCounter(&v);
            return (uint64_t)v.QuadPart;
        }

        static int64_t wall_us()
        {
            FILETIME ft{};
            GetSystemTimePreciseAsFileTime(&ft);
            ULARGE_INTEGER u{};
            u.LowPart = ft.dwLowDateTime;
            u.HighPart = ft.dwHighDateTime;
            return (int64_t)((u.QuadPart - 116444736000000000ULL) / 10ULL);
        }

        static void copy_cstr(char* dst, size_t cap, const char* src)
        {
            if (!dst || cap == 0) return;
            if (!src) { dst[0] = '\0'; return; }
            size_t n = 0;
            while (n + 1 < cap && src[n]) { dst[n] = src[n]; ++n; }
            dst[n] = '\0';
        }

        void open_page(const std::string& role)
        {
            std::wstring path = dir_ + L"nola_bread.bin";
            hFile_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile_ == INVALID_HANDLE_VALUE) return;
            hMap_ = CreateFileMappingW(hFile_, nullptr, PAGE_READWRITE, 0, 4096, nullptr);
            if (!hMap_) { close_page(); return; }
            void* v = MapViewOfFile(hMap_, FILE_MAP_ALL_ACCESS, 0, 0, 4096);
            if (!v) { close_page(); return; }
            std::memset(v, 0, 4096);
            page_ = reinterpret_cast<BreadPage*>(v);
            std::memcpy(page_->magic, "NOLA_BRD", 8);
            page_->version = 1;
            page_->pid = GetCurrentProcessId();
            page_->qpc_freq = freq_;
            page_->boot_wall_us = wall_us();
            copy_cstr(page_->role, sizeof page_->role, role.c_str());
            copy_cstr(page_->build, sizeof page_->build, __DATE__ " " __TIME__);
            copy_cstr(page_->phase, sizeof page_->phase, "boot");
            copy_cstr(page_->row, sizeof page_->row, "-");
            copy_cstr(page_->tag, sizeof page_->tag, "-");
        }

        void close_page()
        {
            if (page_) { UnmapViewOfFile(page_); page_ = nullptr; }
            if (hMap_) { CloseHandle(hMap_); hMap_ = nullptr; }
            if (hFile_ != INVALID_HANDLE_VALUE) { CloseHandle(hFile_); hFile_ = INVALID_HANDLE_VALUE; }
        }

        static bool process_minimized()
        {
            HWND w = GetForegroundWindow();
            if (!w) return false;
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            return pid == GetCurrentProcessId() && IsIconic(w) != 0;
        }

        // Capture RIP/RSP without allocating, logging, or calling Win32 loader APIs while suspended.
        bool sample_game_rip(uint64_t& ripOut, uint64_t& rspOut)
        {
            ripOut = 0;
            rspOut = 0;
            if (!hGame_) return false;
            CONTEXT ctx{};
            ctx.ContextFlags = CONTEXT_CONTROL;
            DWORD prev = SuspendThread(hGame_);
            if (prev == (DWORD)-1) return false;
            BOOL ok = GetThreadContext(hGame_, &ctx);
            ResumeThread(hGame_);
            if (!ok) return false;
            ripOut = (uint64_t)ctx.Rip;
            rspOut = (uint64_t)ctx.Rsp;
            return true;
        }

        static void resolve_mod_rva(uint64_t addr, char* out, size_t cap)
        {
            if (!addr) { copy_cstr(out, cap, "0x0"); return; }
            HMODULE hm = nullptr;
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(addr), &hm) && hm)
            {
                wchar_t wpath[MAX_PATH] = {};
                DWORD n = GetModuleFileNameW(hm, wpath, MAX_PATH);
                const wchar_t* base = wpath;
                for (DWORD i = 0; i < n; ++i)
                    if (wpath[i] == L'\\' || wpath[i] == L'/') base = wpath + i + 1;
                char name[128] = {};
                int k = 0;
                while (base[k] && k < 120) { name[k] = base[k] < 128 ? (char)base[k] : '?'; ++k; }
                name[k] = '\0';
                uint64_t rva = addr - reinterpret_cast<uint64_t>(hm);
                std::snprintf(out, cap, "%s+0x%llx", name, (unsigned long long)rva);
                return;
            }
            std::snprintf(out, cap, "0x%llx", (unsigned long long)addr);
        }

        void write_hang_file(double stallSec, int stage, const char* phase, const char* row, const char* tag,
                             uint64_t epoch, uint32_t inTick, uint64_t rip, uint64_t rsp)
        {
            char loc[192] = {};
            resolve_mod_rva(rip, loc, sizeof loc);
            SYSTEMTIME st{};
            GetLocalTime(&st);
            char buf[1024] = {};
            int len = std::snprintf(
                buf, sizeof buf,
                "NOLA hang detected (stage=%ds)\r\n"
                "time=%04u-%02u-%02u %02u:%02u:%02u pid=%lu stall_s=%.1f\r\n"
                "in_tick=%u world_epoch=%llu phase=%s row=%s tag=%s\r\n"
                "game_rip=%s rsp=0x%llx\r\n",
                stage, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                (unsigned long)GetCurrentProcessId(), stallSec,
                inTick, (unsigned long long)epoch, phase, row, tag, loc, (unsigned long long)rsp);
            if (len <= 0) return;
            std::wstring path = dir_ + L"nola_hang.txt";
            HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD wr = 0;
                WriteFile(h, buf, (DWORD)len, &wr, nullptr);
                FlushFileBuffers(h);
                CloseHandle(h);
            }
        }

        void run()
        {
            uint64_t lastSeenQpc = 0;
            int reportedStage = 0;
            while (!stop_.load(std::memory_order_acquire))
            {
                for (int i = 0; i < 10 && !stop_.load(std::memory_order_acquire); ++i) Sleep(100);
                if (stop_.load(std::memory_order_acquire)) break;
                uint64_t beatQ = lastTickQpc_.load(std::memory_order_acquire);
                if (beatQ == 0) continue;
                if (beatQ != lastSeenQpc)
                {
                    lastSeenQpc = beatQ;
                    reportedStage = 0;
                    continue;
                }
                if ((loadingFn_ && loadingFn_()) || process_minimized()) continue;
                uint64_t nowQ = qpc();
                if (nowQ <= beatQ) continue;
                double stallSec = (double)(nowQ - beatQ) / (double)freq_;
                int wantStage = stallSec >= 30.0 ? 30 : (stallSec >= 5.0 ? 5 : 0);
                if (wantStage <= reportedStage) continue;
                reportedStage = wantStage;
                hangs_.fetch_add(1, std::memory_order_relaxed);
                if (page_) page_->hang_count.fetch_add(1, std::memory_order_relaxed);

                // Copy breadcrumbs BEFORE suspending game thread.
                char phase[64], row[64], tag[48];
                copy_cstr(phase, sizeof phase, curPhase_.load(std::memory_order_relaxed));
                copy_cstr(row, sizeof row, curRow_.load(std::memory_order_relaxed));
                copy_cstr(tag, sizeof tag, curTag_.load(std::memory_order_relaxed));
                uint64_t epoch = worldEpoch_.load(std::memory_order_relaxed);
                uint32_t inTick = inTick_.load(std::memory_order_relaxed);

                uint64_t rip = 0, rsp = 0;
                sample_game_rip(rip, rsp);
                write_hang_file(stallSec, wantStage, phase, row, tag, epoch, inTick, rip, rsp);
                if (wantStage == 30 && triggerFn_) triggerFn_("hang_30s");
            }
        }

        std::atomic<bool> started_{false};
        std::atomic<bool> stop_{false};
        std::atomic<uint64_t> lastTickQpc_{0};
        std::atomic<uint64_t> worldEpoch_{0};
        std::atomic<uint32_t> inTick_{0};
        std::atomic<uint32_t> hangs_{0};
        std::atomic<const char*> curPhase_{"boot"};
        std::atomic<const char*> curRow_{"-"};
        std::atomic<const char*> curTag_{"-"};
        uint64_t freq_ = 1;
        DWORD gameTid_ = 0;
        HANDLE hGame_ = nullptr;
        HANDLE hFile_ = INVALID_HANDLE_VALUE;
        HANDLE hMap_ = nullptr;
        BreadPage* page_ = nullptr;
        LoadingFn loadingFn_ = nullptr;
        TriggerFn triggerFn_ = nullptr;
        std::wstring dir_;
        std::thread th_;
    };
}
