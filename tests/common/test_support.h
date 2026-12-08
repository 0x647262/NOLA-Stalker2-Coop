#pragma once

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace test_support
{
    inline int& pass_count()
    {
        static int n = 0;
        return n;
    }

    inline int& fail_count()
    {
        static int n = 0;
        return n;
    }

    inline void reset_counts()
    {
        pass_count() = 0;
        fail_count() = 0;
    }

    inline bool check(const char* name, bool ok, std::string_view detail = {})
    {
        if (ok)
        {
            ++pass_count();
            if (detail.empty()) std::printf("PASS %s\n", name);
            else std::printf("PASS %s (%.*s)\n", name, (int)detail.size(), detail.data());
        }
        else
        {
            ++fail_count();
            if (detail.empty()) std::printf("FAIL %s\n", name);
            else std::printf("FAIL %s: %.*s\n", name, (int)detail.size(), detail.data());
        }
        std::fflush(stdout);
        return ok;
    }

    inline int summary(const char* suite = nullptr)
    {
        const int p = pass_count();
        const int f = fail_count();
        if (suite && *suite) std::printf("%s: %d passed, %d failed\n", suite, p, f);
        else std::printf("%d passed, %d failed\n", p, f);
        std::fflush(stdout);
        return f ? 1 : 0;
    }

    inline std::string slurp(const std::filesystem::path& path)
    {
        std::ifstream f(path, std::ios::binary);
        if (!f) return {};
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }

    inline bool write_file(const std::filesystem::path& path, std::string_view data)
    {
        if (path.has_parent_path())
        {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
        return static_cast<bool>(f);
    }

    class TempDir
    {
        std::filesystem::path dir_;
        bool keep_ = false;

      public:
        explicit TempDir(std::string_view prefix = "nola_test", bool keep = false) : keep_(keep)
        {
            static std::atomic<unsigned long long> seq{0};
#ifdef _WIN32
            const unsigned long pid = static_cast<unsigned long>(_getpid());
#else
            const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
            const auto id = ++seq;
            dir_ = std::filesystem::temp_directory_path() /
                   (std::string(prefix) + "_" + std::to_string(pid) + "_" + std::to_string(id));
            std::error_code ec;
            std::filesystem::remove_all(dir_, ec);
            std::filesystem::create_directories(dir_, ec);
        }

        ~TempDir()
        {
            if (!keep_ && !dir_.empty())
            {
                std::error_code ec;
                std::filesystem::remove_all(dir_, ec);
            }
        }

        TempDir(const TempDir&) = delete;
        TempDir& operator=(const TempDir&) = delete;

        const std::filesystem::path& path() const { return dir_; }
        std::filesystem::path child(const std::filesystem::path& rel) const { return dir_ / rel; }
        std::wstring wstring() const { return dir_.wstring(); }
        std::string string() const { return dir_.string(); }
        void keep(bool v = true) { keep_ = v; }
    };
}
