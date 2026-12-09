#pragma once
// Keyed burst gate for opt-in co-op diagnostics. Enabled from the UE4SS
// console with "nola logging debug".
//
// Every distinct key (a SID, UID, view, return code, error, ...) logs once; a
// change of `cause` for the same key is a transition and always logs; repeats of
// the same key+cause are suppressed, with a heartbeat every kHeartbeatSecs and a
// per-key summary at session end. The key map is capped at kMaxKeys: distinct
// keys past the cap share an "overflow" bucket, so the summary stays bounded.
// Thread-safe: game-thread items and relay-thread net items may both call it.
#include "nola_strmap.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nola::diag
{
    constexpr double kHeartbeatSecs = 10.0;
    constexpr size_t kMaxKeys = 4096;
    using Sink = std::function<void(const std::string&)>;

    inline double now()
    {
        static const auto t0 = std::chrono::steady_clock::now();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }

    class Gate
    {
      public:
        struct Entry
        {
            std::string cause;
            double first = 0, last = 0;
            uint64_t total = 0, logged = 0, suppressed = 0;
        };

        void set_sink(Sink sink)
        {
            std::lock_guard<std::mutex> lk(mu_);
            sink_ = std::move(sink);
        }
        void set_summary_sink(Sink sink)
        {
            std::lock_guard<std::mutex> lk(mu_);
            summary_sink_ = std::move(sink);
        }
        void set_enabled(bool on)
        {
            enabled_.store(on, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lk(mu_);
            if (!on) m_.clear();
        }
        bool enabled() const { return enabled_.load(std::memory_order_relaxed); }
        bool empty() const
        {
            std::lock_guard<std::mutex> lk(mu_);
            return m_.empty();
        }

        // First sighting and transitions always emit. Same key+cause emits at most once
        // per heartbeat window; the message builder runs only when a line is emitted.
        template <class F>
        void note(std::string_view key, std::string_view cause, double now, F&& msg)
        {
            if (!enabled_.load(std::memory_order_relaxed)) return;
            enum class Mode { None, First, Trans, Heartbeat };
            Mode mode = Mode::None;
            std::string was;
            uint64_t total = 0, sup = 0;
            double span = 0;
            Sink sink;
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (!enabled_.load(std::memory_order_relaxed)) return;
                std::string_view c = cause;
                auto it = m_.find(key);
                if (it == m_.end())
                {
                    if (m_.size() + 1 >= kMaxKeys)
                    {
                        c = "overflow";
                        it = m_.find(std::string_view("overflow"));
                        if (it == m_.end())
                            it = m_.emplace(std::string("overflow"), Entry{}).first;
                    }
                    else
                    {
                        it = m_.emplace(std::string(key), Entry{}).first;
                    }
                }
                Entry& e = it->second;
                ++e.total;
                if (e.total == 1)
                {
                    e.first = e.last = now;
                    e.cause.assign(c);
                    ++e.logged;
                    mode = Mode::First;
                    sink = sink_;
                }
                else if (e.cause != c)
                {
                    was = std::move(e.cause);
                    e.cause.assign(c);
                    e.last = now;
                    ++e.logged;
                    total = e.total;
                    mode = Mode::Trans;
                    sink = sink_;
                }
                else if (now - e.last >= kHeartbeatSecs)
                {
                    sup = e.suppressed;
                    span = now - e.last;
                    e.last = now;
                    e.suppressed = 0;
                    ++e.logged;
                    mode = Mode::Heartbeat;
                    sink = sink_;
                }
                else
                {
                    ++e.suppressed;
                }
            }
            if (mode == Mode::None || !sink) return;
            std::string line = msg();
            if (mode == Mode::Trans)
                line += " prev_cause=" + qv(was) + " total=" + std::to_string(total);
            else if (mode == Mode::Heartbeat)
            {
                char b[96];
                std::snprintf(b, sizeof b, " hb_suppressed=%llu hb_span_s=%.1f", (unsigned long long)sup, span);
                line += b;
            }
            sink(line);
        }

        // Per-key totals, then one aggregate line: logged/suppressed/unique/span.
        void summary()
        {
            if (!enabled_.load(std::memory_order_relaxed)) return;
            std::vector<std::string> lines;
            Sink sink;
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (m_.empty()) return;
                sink = summary_sink_ ? summary_sink_ : sink_;
                if (!sink) return;
                uint64_t total = 0, logged = 0, suppressed = 0, keys = 0;
                bool haveFirst = false;
                double first = 0, last = 0;
                for (auto& [key, e] : m_)
                {
                    total += e.total;
                    logged += e.logged;
                    suppressed += e.total - e.logged;
                    ++keys;
                    if (!haveFirst || e.first < first) { first = e.first; haveFirst = true; }
                    if (!haveFirst || e.last > last) last = e.last;
                    if (e.total > e.logged)
                    {
                        char sb[32];
                        std::snprintf(sb, sizeof sb, "%.1f", e.last - e.first);
                        lines.push_back("diag.key key=" + qv(key) + " total=" + std::to_string(e.total) + " logged=" + std::to_string(e.logged) +
                                        " suppressed=" + std::to_string(e.total - e.logged) + " span_s=" + sb + " cause=" + qv(e.cause));
                    }
                }
                char b[192];
                std::snprintf(b, sizeof b, "diag.summary unique=%llu total=%llu logged=%llu suppressed=%llu span_s=%.1f", (unsigned long long)keys, (unsigned long long)total,
                              (unsigned long long)logged, (unsigned long long)suppressed, haveFirst ? (last - first) : 0.0);
                lines.emplace_back(b);
            }
            for (const auto& line : lines) sink(line);
        }

        void reset()
        {
            std::lock_guard<std::mutex> lk(mu_);
            m_.clear();
        }

      private:
        static std::string qv(std::string_view s)
        {
            if (s.empty()) return "\"\"";
            bool need = false;
            for (unsigned char c : s)
                if (c <= ' ' || c == '"' || c == '\\') { need = true; break; }
            if (!need) return std::string(s);
            std::string o;
            o.reserve(s.size() + 2);
            o.push_back('"');
            for (unsigned char c : s)
            {
                if (c == '"' || c == '\\') { o.push_back('\\'); o.push_back((char)c); }
                else if (c == '\n') o += "\\n";
                else if (c == '\r') o += "\\r";
                else if (c == '\t') o += "\\t";
                else o.push_back((char)c);
            }
            o.push_back('"');
            return o;
        }

        mutable std::mutex mu_;
        Sink sink_;
        Sink summary_sink_;
        std::atomic<bool> enabled_{false};
        nola::StrMap<Entry> m_;
    };

    inline Gate& gate()
    {
        static Gate g;
        return g;
    }

    inline void set_log(Sink sink) { gate().set_sink(std::move(sink)); }
    inline void set_summary_log(Sink sink) { gate().set_summary_sink(std::move(sink)); }
    inline void set_enabled(bool on) { gate().set_enabled(on); }
    inline bool enabled() { return gate().enabled(); }
    inline bool empty() { return gate().empty(); }

    template <class F>
    inline void note(std::string_view key, std::string_view cause, double now, F&& msg)
    {
        gate().note(key, cause, now, std::forward<F>(msg));
    }

    inline void summary() { gate().summary(); }
    inline void reset() { gate().reset(); }
}
