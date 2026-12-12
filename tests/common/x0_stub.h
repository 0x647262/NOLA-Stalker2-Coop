#pragma once

// Reusable lightweight leveled `namespace x0` stub matching the LogLevel API in src/s2x.h.
// Include in one test translation unit so linked production TUs resolve x0::* symbols cleanly.

#if __has_include("s2x.h")
#include "s2x.h"
#else
#include "../../src/s2x.h"
#endif

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace x0_stub
{
struct LogEntry
{
    x0::LogLevel level = x0::LogLevel::Info;
    std::string text;
};

struct State
{
    std::string role = "host";
    std::string boot_role = "host";
    std::wstring bridge_dir;
    double now_s = 0.0;
    int64_t wall_ms = 1700000000000LL;
    bool game_thread = true;
    x0::LogLevel level = x0::LogLevel::Debug;
    bool echo_stdout = false;
    std::map<std::string, x0::Val> flags;
    std::map<std::string, std::vector<x0::FlagCb>> flag_cbs;
    std::vector<x0::RoleCb> role_cbs;
    std::vector<void (*)()> inits;
    std::vector<std::function<std::string()>> status_fns;
    std::map<std::string, x0::CmdFn> cmds;
    std::map<int, std::function<void()>> keys;
    std::mutex mu;
    std::vector<LogEntry> logs;
    std::vector<std::function<void()>> posted;
    std::map<std::string, std::string> tables;
    std::vector<std::function<void(int, const x0::Peer &)>> view_session_cbs;

    void reset()
    {
        std::lock_guard<std::mutex> g(mu);
        role = "host";
        boot_role = "host";
        bridge_dir.clear();
        now_s = 0.0;
        wall_ms = 1700000000000LL;
        game_thread = true;
        level = x0::LogLevel::Debug;
        echo_stdout = false;
        flags.clear();
        flag_cbs.clear();
        role_cbs.clear();
        status_fns.clear();
        cmds.clear();
        keys.clear();
        logs.clear();
        posted.clear();
        tables.clear();
        view_session_cbs.clear();
    }
};

inline State &state()
{
    static State s;
    return s;
}

inline std::string vfmt(const char *fmt, va_list ap)
{
    char buf[1024];
    va_list copy;
    va_copy(copy, ap);
    int n = std::vsnprintf(buf, sizeof(buf), fmt, copy);
    va_end(copy);
    if (n <= 0)
        return {};
    if (n < (int)sizeof(buf))
        return std::string(buf, (size_t)n);
    std::string big((size_t)n + 1, '\0');
    std::vsnprintf(big.data(), big.size(), fmt, ap);
    big.resize((size_t)n);
    return big;
}

inline void pump_posted()
{
    std::vector<std::function<void()>> q;
    {
        std::lock_guard<std::mutex> g(state().mu);
        q.swap(state().posted);
    }
    for (auto &fn : q)
        if (fn)
            fn();
}

inline void fire_view_session(int view, const x0::Peer &p)
{
    for (auto &cb : state().view_session_cbs)
        if (cb)
            cb(view, p);
}
} // namespace x0_stub

#ifndef X0_STUB_NO_IMPL
namespace x0
{
ModReg::ModReg(Mod, const char *, void (*init)())
{
    if (init)
        x0_stub::state().inits.push_back(init);
}

bool port(Mod)
{
    return true;
}
double now()
{
    return x0_stub::state().now_s;
}
int64_t wall_ms()
{
    return x0_stub::state().wall_ms;
}
bool on_game_thread()
{
    return x0_stub::state().game_thread;
}
void assert_game_thread(const char *)
{
}
const std::string &role()
{
    return x0_stub::state().role;
}
bool is_host()
{
    return x0_stub::state().role == "host";
}
bool is_client()
{
    return x0_stub::state().role == "client";
}
const std::string &boot_role()
{
    return x0_stub::state().boot_role;
}

bool set_session_role(std::string_view r, std::string_view)
{
    auto &st = x0_stub::state();
    std::string next = r.empty() ? st.boot_role : std::string(r);
    if (next == st.role)
        return false;
    std::string prev = st.role;
    st.role = next;
    for (auto &cb : st.role_cbs)
        if (cb)
            cb(prev, next);
    return true;
}

void on_role(Mod, RoleCb cb)
{
    if (cb)
        x0_stub::state().role_cbs.push_back(std::move(cb));
}

void on_view_session(Mod, std::function<void(int view, const Peer &p)> c)
{
    if (c)
        x0_stub::state().view_session_cbs.push_back(std::move(c));
}
bool peer_in_world(int)
{
    return true;
}
bool peer_loading(int)
{
    return false;
}
void set_local_in_world(bool)
{
}
void mark_npc_bin_dirty()
{
}

const std::wstring &bridge_dir()
{
    return x0_stub::state().bridge_dir;
}
std::wstring bridge_file(std::wstring_view name)
{
    return x0_stub::state().bridge_dir + std::wstring(name);
}

LogLevel log_level()
{
    return x0_stub::state().level;
}
void set_log_level(LogLevel lvl)
{
    x0_stub::state().level = lvl;
}
bool log_enabled(LogLevel lvl)
{
    auto cur = x0_stub::state().level;
    return cur != LogLevel::Off && static_cast<uint8_t>(lvl) >= static_cast<uint8_t>(cur);
}

void log(LogLevel lvl, std::string_view text)
{
    if (!log_enabled(lvl))
        return;
    auto &st = x0_stub::state();
    {
        std::lock_guard<std::mutex> g(st.mu);
        st.logs.push_back(x0_stub::LogEntry{lvl, std::string(text)});
    }
    if (st.echo_stdout)
    {
        std::printf("LOG [%s] %.*s\n", ::nola::log_level_name(lvl), (int)text.size(), text.data());
        std::fflush(stdout);
    }
}

void log(std::string_view text)
{
    log(LogLevel::Info, text);
}

void logf(const char *fmt, ...)
{
    if (!log_enabled(LogLevel::Info))
        return;
    va_list ap;
    va_start(ap, fmt);
    std::string s = x0_stub::vfmt(fmt, ap);
    va_end(ap);
    log(LogLevel::Info, s);
}

void logf(LogLevel lvl, const char *fmt, ...)
{
    if (!log_enabled(lvl))
        return;
    va_list ap;
    va_start(ap, fmt);
    std::string s = x0_stub::vfmt(fmt, ap);
    va_end(ap);
    log(lvl, s);
}

void log_every(std::string_view, double, std::string_view text)
{
    log(LogLevel::Info, text);
}
void log_every(LogLevel lvl, std::string_view, double, std::string_view text)
{
    log(lvl, text);
}

void log_everyf(LogLevel lvl, std::string_view, double, const char *fmt, ...)
{
    if (!log_enabled(lvl))
        return;
    va_list ap;
    va_start(ap, fmt);
    std::string s = x0_stub::vfmt(fmt, ap);
    va_end(ap);
    log(lvl, s);
}

bool log_n(int &counter, int max, std::string_view text)
{
    return log_n(LogLevel::Info, counter, max, text);
}

bool log_n(LogLevel lvl, int &counter, int max, std::string_view text)
{
    if (++counter > max)
        return false;
    log(lvl, text);
    return true;
}

Val Val::I(int64_t v)
{
    Val r;
    r.k = i;
    r.iv = v;
    return r;
}

Val Val::F(double v)
{
    Val r;
    r.k = f;
    r.fv = v;
    return r;
}

Val Val::S(std::string v)
{
    Val r;
    r.k = s;
    r.sv = std::move(v);
    return r;
}

double Val::num() const
{
    if (k == i)
        return static_cast<double>(iv);
    if (k == f)
        return fv;
    if (k == s)
        return std::atof(sv.c_str());
    return 0.0;
}

int64_t Val::integer() const
{
    if (k == i)
        return iv;
    if (k == f)
        return static_cast<int64_t>(fv);
    if (k == s)
        return std::atoll(sv.c_str());
    return 0;
}

std::string Val::str() const
{
    if (k == i)
        return std::to_string(iv);
    if (k == f)
    {
        char b[64];
        std::snprintf(b, sizeof(b), "%.14g", fv);
        std::string t = b;
        if (t.find_first_of(".eEn") == std::string::npos)
            t += ".0";
        return t;
    }
    if (k == s)
        return sv;
    return "nil";
}

bool Val::operator==(const Val &o) const
{
    if (k == nil || o.k == nil)
        return k == o.k;
    if (k == s || o.k == s)
        return k == o.k && sv == o.sv;
    if (k == i && o.k == i)
        return iv == o.iv;
    return num() == o.num();
}

Val flag(std::string_view key)
{
    auto &fs = x0_stub::state().flags;
    auto it = fs.find(std::string(key));
    return it == fs.end() ? Val{} : it->second;
}

int64_t fi(std::string_view key, int64_t def)
{
    Val v = flag(key);
    return v.k == Val::nil ? def : v.integer();
}

double fd(std::string_view key, double def)
{
    Val v = flag(key);
    return v.k == Val::nil ? def : v.num();
}

std::string fs(std::string_view key, std::string_view def)
{
    Val v = flag(key);
    return v.k == Val::nil ? std::string(def) : v.str();
}

inline bool fon(std::string_view key)
{
    return fi(key, 0) == 1;
}
inline const void *Flag::res() const
{
    return nullptr;
}
inline int64_t Flag::i() const
{
    return fi(key_, defI_);
}
inline double Flag::d() const
{
    return fd(key_, defD_);
}
inline std::string Flag::s() const
{
    return fs(key_, {});
}
inline bool Flag::on() const
{
    Val v = flag(key_);
    if (v.k == Val::nil)
        return defD_ == 1.0;
    return v.k != Val::s && v.num() == 1.0;
}

void fset(std::string_view key, const Val &v, std::string_view)
{
    auto &st = x0_stub::state();
    std::string k(key);
    Val before = flag(key);
    st.flags[k] = v;
    auto it = st.flag_cbs.find(k);
    if (it != st.flag_cbs.end())
    {
        for (auto &cb : it->second)
            if (cb)
                cb(k, before, v);
    }
}

void on_flag(Mod, std::string_view key, FlagCb cb)
{
    if (cb)
        x0_stub::state().flag_cbs[std::string(key)].push_back(std::move(cb));
}

void status(Mod, std::function<std::string()> line)
{
    if (line)
        x0_stub::state().status_fns.push_back(std::move(line));
}

void after(Mod, double, std::function<void()>)
{
}

void post(std::function<void()> fn)
{
    auto &st = x0_stub::state();
    std::lock_guard<std::mutex> g(st.mu);
    st.posted.push_back(std::move(fn));
}

int key(Mod, int vk, std::function<void()> on_press, std::initializer_list<int>, bool)
{
    x0_stub::state().keys[vk] = std::move(on_press);
    return vk;
}

void cmd(Mod, const char *name, CmdFn fn)
{
    if (name)
        x0_stub::state().cmds[name] = std::move(fn);
}

bool data(std::string_view name, std::string &out)
{
    auto &tbls = x0_stub::state().tables;
    auto it = tbls.find(std::string(name));
    if (it == tbls.end())
        return false;
    out = it->second;
    return true;
}
} // namespace x0
#endif
