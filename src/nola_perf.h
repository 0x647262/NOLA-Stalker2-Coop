#pragma once
// Opt-in subsystem micro-profiler (nola::perf::Scope) and phase waterfall
// (nola::perf::Waterfall) for join/load/travel transitions.
//
// Scope has zero overhead when nola::diag::enabled() is false (one relaxed atomic load).
#include "nola_diag.h"
#include "nola_strmap.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nola::perf
{
    struct Row
    {
        int64_t n = 0;
        double ms = 0, mx = 0;
    };

    class Registry
    {
      public:
        static Registry& get()
        {
            static Registry r;
            return r;
        }

        void add(std::string_view name, double ms)
        {
            std::lock_guard<std::mutex> g(mu_);
            auto it = m_.find(name);
            if (it == m_.end()) it = m_.emplace(std::string(name), Row{}).first;
            auto& r = it->second;
            ++r.n;
            r.ms += ms;
            if (ms > r.mx) r.mx = ms;
        }

        std::vector<std::pair<std::string, Row>> snapshot(bool reset)
        {
            std::vector<std::pair<std::string, Row>> out;
            std::lock_guard<std::mutex> g(mu_);
            out.reserve(m_.size());
            for (auto& kv : m_) out.push_back(kv);
            if (reset) m_.clear();
            std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
            return out;
        }

      private:
        std::mutex mu_;
        nola::StrMap<Row> m_;
    };

    class Scope
    {
      public:
        explicit Scope(const char* name) : name_(nola::diag::enabled() ? name : nullptr)
        {
            if (name_) t0_ = std::chrono::steady_clock::now();
        }
        ~Scope()
        {
            if (!name_) return;
            double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0_).count();
            Registry::get().add(name_, ms);
        }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

      private:
        const char* name_;
        std::chrono::steady_clock::time_point t0_{};
    };

    class Waterfall
    {
      public:
        void begin(const char* kind)
        {
            active_ = true;
            kind_ = kind ? kind : "op";
            t0_ = prev_ = std::chrono::steady_clock::now();
            steps_.clear();
        }
        void mark(const char* phase)
        {
            if (!active_) return;
            auto now = std::chrono::steady_clock::now();
            double dms = std::chrono::duration<double, std::milli>(now - prev_).count();
            prev_ = now;
            steps_.push_back({phase ? phase : "?", dms});
        }
        std::string finish(const char* why)
        {
            if (!active_) return {};
            mark(why ? why : "done");
            double tot = std::chrono::duration<double, std::milli>(prev_ - t0_).count();
            active_ = false;
            char hdr[128];
            std::snprintf(hdr, sizeof hdr, "perf.waterfall kind=%s total_ms=%.0f", kind_.c_str(), tot);
            std::string out(hdr);
            if (!steps_.empty())
            {
                out += " steps=\"";
                for (size_t i = 0; i < steps_.size(); ++i)
                {
                    char sb[96];
                    std::snprintf(sb, sizeof sb, "%s%s=%.0fms", i ? "->" : "", steps_[i].first.c_str(), steps_[i].second);
                    out += sb;
                }
                out += "\"";
            }
            steps_.clear();
            return out;
        }
        bool active() const { return active_; }

      private:
        bool active_ = false;
        std::string kind_;
        std::chrono::steady_clock::time_point t0_{}, prev_{};
        std::vector<std::pair<std::string, double>> steps_;
    };
}
