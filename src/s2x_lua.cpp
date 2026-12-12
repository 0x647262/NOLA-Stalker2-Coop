#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <unordered_set>
#include "nola_loglevel.h"
#include "s2x_int.h"
#include "s2x_extern.h"
#include "s2x_fr.h"
#include "s2x_hot_reg.h"
#include "s2x_log_sink.h"
#include "s2x_log_secret.h"
#include "s2x_modbus.h"
#include "s2m_text.h"
#include "nola_watchdog.h"
#include "s2r_x0.h"
#include "s2r_steam.h"
#include "s2r_eos.h"
#include "s2m_lshold_api.h"

#include <DynamicOutput/DynamicOutput.hpp>
#include <LuaMadeSimple/LuaMadeSimple.hpp>
#include <Unreal/Hooks/Hooks.hpp>
#include <Unreal/UObjectGlobals.hpp>

using namespace RC;
using namespace RC::Unreal;

namespace x0::in
{
namespace
{
bool g_tickOn = false;
bool g_coopLua = false;
bool g_sinkOn = false;
std::atomic<bool> g_logAsync{true};
std::atomic<bool> g_logUe4ssAll{false};
nola::log::AsyncLogSink g_nolaLogSink;
constexpr double kReportDelayS = 20.0;

void send_to_ue4ss(x0::LogLevel lvl, const std::string &line)
{
    std::wstring w = u2w(line);
    switch (lvl)
    {
    case x0::LogLevel::Debug:
        Output::send<RC::LogLevel::Verbose>(STR("{}\n"), w);
        break;
    case x0::LogLevel::Warn:
        Output::send<RC::LogLevel::Warning>(STR("{}\n"), w);
        break;
    case x0::LogLevel::Error:
        Output::send<RC::LogLevel::Error>(STR("{}\n"), w);
        break;
    default:
        Output::send<RC::LogLevel::Default>(STR("{}\n"), w);
        break;
    }
}

void refresh_sink_flags()
{
    static uint32_t ctr = 0;
    if ((ctr++ & 31u) != 0u)
        return;
    g_logAsync.store(x0::fi("logasync", 1) == 1, std::memory_order_relaxed);
    g_logUe4ssAll.store(x0::fi("logue4ssall", 0) == 1, std::memory_order_relaxed);
    g_nolaLogSink.set_scrub_enabled(x0::fi("logscrub", 1) != 0);
}

void register_os_log_secrets()
{
    auto reg_env = [](const wchar_t *name) {
        std::wstring v = nola::log::detail::get_env_w(name);
        if (!v.empty())
            g_nolaLogSink.add_secret(nola::utf::w2u(v));
    };
    reg_env(L"USERNAME");
    reg_env(L"COMPUTERNAME");
    wchar_t dns[256] = {};
    DWORD n = static_cast<DWORD>(std::size(dns));
    if (GetComputerNameExW(ComputerNameDnsHostname, dns, &n) && n > 0)
        g_nolaLogSink.add_secret(nola::utf::w2u(std::wstring_view(dns, n)));
}
} // namespace

void flush_ue4ss_log_sink(const char *reason)
{
    g_nolaLogSink.flush(reason);
}

bool try_flush_ue4ss_log_sink(const char *reason)
{
    return g_nolaLogSink.try_flush(reason);
}

void stop_ue4ss_log_sink(const char *reason)
{
    g_nolaLogSink.stop_and_flush(reason);
}

void sink_init()
{
    if (g_sinkOn)
        return;
    g_sinkOn = true;

    nola::log::BootLogFlags bf;
    std::string flagsTxt;
    if (x0::read_text(x0::bridge_file(L"flags.txt"), flagsTxt))
        bf = nola::log::parse_boot_log_flags(flagsTxt);

    g_logAsync.store(bf.async != 0, std::memory_order_relaxed);
    g_logUe4ssAll.store(bf.ue4ss_all != 0, std::memory_order_relaxed);
    g_nolaLogSink.set_scrub_enabled(bf.scrub != 0);
    register_os_log_secrets();

    nola::log::SinkCallbacks cbs;
    cbs.ue4ss_out = [](nola::LogLevel lvl, const std::string &line) { send_to_ue4ss(lvl, line); };
    cbs.async_enabled = []() { return g_logAsync.load(std::memory_order_relaxed); };
    cbs.ue4ss_all_enabled = []() { return g_logUe4ssAll.load(std::memory_order_relaxed); };
    cbs.on_q_depth = [](uint32_t sz) {
        auto &st = nola::threads::stats();
        st.log_q.store(sz, std::memory_order_relaxed);
        nola::threads::atomic_max(st.log_hwm, sz);
    };
    cbs.on_sent = [](uint64_t count, uint64_t us) {
        auto &st = nola::threads::stats();
        st.log_sent.fetch_add(count, std::memory_order_relaxed);
        nola::threads::atomic_max(st.log_max_us, us);
    };
    cbs.on_drop = []() { nola::threads::stats().log_drop.fetch_add(1, std::memory_order_relaxed); };
    cbs.role_fn = []() { return x0::role(); };
    cbs.on_report = [](const nola::log::ReportEvent &ev) {
        if (ev.shutdown)
            return;
        // Only the first successful write and the first failure are worth a toast: a rewrite that fails after the
        // file already exists must not tell the player the report is missing.
        const bool saved = ev.newly_saved;
        const bool failed = ev.first && !ev.ok;
        if (!saved && !failed)
            return;
        // The report lands in ue4ss\logs or, when that is not writable, in the NOLA folder's logs: show the file with
        // its two parent folders so the player can find it either way.
        std::wstring shown = ev.path;
        size_t cut = shown.size();
        for (int parts = 0; parts < 3 && cut != std::wstring::npos && cut > 0; ++parts)
            cut = shown.find_last_of(L"\\/", cut - 1);
        if (cut != std::wstring::npos && cut + 1 < shown.size())
            shown = shown.substr(cut + 1);
        const std::string name = nola::utf::w2u(shown);
        x0::post([saved, name] {
            const std::string msg =
                saved ? nola_text::fmt(nola_text::T::report_saved,
                                       {{"name", name}, {"secs", std::to_string(static_cast<int>(kReportDelayS))}})
                      : nola_text::tx(nola_text::T::report_failed);
            x0::ui_msg("nola_report", msg, 10.0);
        });
    };
    g_nolaLogSink.set_callbacks(std::move(cbs));

    nola::log::LogConfig cfg;
    cfg.fallback_dir = x0::bridge_dir() + L"logs\\";
    cfg.keep = bf.keep;
    cfg.respect_env_override = true;
    g_nolaLogSink.start(cfg);

    x0::hot::on_shutdown([] { stop_ue4ss_log_sink("shutdown"); });
    auto &s = log_sink();
    s.out = [](const std::string &line) { g_nolaLogSink.enqueue(x0::LogLevel::Info, line); };
    s.out_lvl = [](x0::LogLevel lvl, const std::string &line) { g_nolaLogSink.enqueue(lvl, line); };

    const std::string p = g_nolaLogSink.active_path();
    const std::string sid = g_nolaLogSink.session_id();
    if (!p.empty())
    {
        if (g_nolaLogSink.reattached())
        {
            g_nolaLogSink.enqueue(x0::LogLevel::Info,
                                  "[NOLA:" + x0::role() + "] boot.hot_log path=" + nola::lf_q(p) + " id=" + sid, true);
        }
        else
        {
            char buf[64];
            std::snprintf(buf, sizeof buf, " hardlink=%d fallback=%d keep=%lld", g_nolaLogSink.hardlink_ok() ? 1 : 0,
                          g_nolaLogSink.used_fallback() ? 1 : 0, static_cast<long long>(g_nolaLogSink.keep_limit()));
            g_nolaLogSink.enqueue(x0::LogLevel::Info,
                                  "[NOLA:" + x0::role() + "] boot.log_file path=" + nola::lf_q(p) + " id=" + sid + buf,
                                  true);
        }
    }
}

namespace
{

bool lua_arg_str(lua_State *L, int idx, std::string_view &out)
{
    if (!L || lua_gettop(L) < idx || lua_isnoneornil(L, idx) || lua_type(L, idx) != LUA_TSTRING)
        return false;
    size_t len = 0;
    const char *p = lua_tolstring(L, idx, &len);
    if (!p)
        return false;
    out = std::string_view(p, len);
    return true;
}

int lua_port(const LuaMadeSimple::Lua &lua)
{
    bool r = false;
    std::string_view n;
    if (lua_arg_str(lua.get_lua_state(), 1, n))
    {
        Mod m;
        if (n == "io")
            r = port(Mod::x0);
        else if (mod_from_name(n, m) && m != Mod::x0)
            r = port(m);
    }
    lua.set_bool(r);
    return 1;
}

int lua_status(const LuaMadeSimple::Lua &lua)
{
    std::string_view sub;
    std::string s = lua_arg_str(lua.get_lua_state(), 1, sub) ? status_text(sub) : status_text("");
    lua.set_string(s);
    return 1;
}

int lua_difficulty(const LuaMadeSimple::Lua &lua)
{
    lua.set_string(x0::flag("difficulty").str());
    return 1;
}

int lua_nola_coop(const LuaMadeSimple::Lua &lua)
{
    lua.set_bool(coop());
    return 1;
}

int lua_nola_is_host(const LuaMadeSimple::Lua &lua)
{
    lua.set_bool(is_host());
    return 1;
}

int lua_nola_pid(const LuaMadeSimple::Lua &lua)
{
    lua.set_integer(my_pid());
    return 1;
}

int lua_nola_mod_send(const LuaMadeSimple::Lua &lua)
{
    lua_State *L = lua.get_lua_state();
    std::string_view modId, key, payload;
    bool ok = false;
    if (lua_arg_str(L, 1, modId) && lua_arg_str(L, 2, key))
    {
        (void)lua_arg_str(L, 3, payload);
        ok = s2x_modbus::emit_event(modId, key, payload);
    }
    lua.set_bool(ok);
    return 1;
}

int lua_nola_mod_set_state(const LuaMadeSimple::Lua &lua)
{
    lua_State *L = lua.get_lua_state();
    std::string_view modId, key, val, scope = "player";
    bool ok = false;
    if (lua_arg_str(L, 1, modId) && lua_arg_str(L, 2, key))
    {
        (void)lua_arg_str(L, 3, val);
        (void)lua_arg_str(L, 4, scope);
        if (scope == "world")
            ok = s2x_modbus::set_world_state(modId, key, val);
        else if (scope == "player")
            ok = s2x_modbus::set_player_state(modId, key, val);
    }
    lua.set_bool(ok);
    return 1;
}

int lua_nola_mod_get_state(const LuaMadeSimple::Lua &lua)
{
    lua_State *L = lua.get_lua_state();
    std::string_view modId, key;
    if (!lua_arg_str(L, 1, modId) || !lua_arg_str(L, 2, key))
    {
        lua.set_nil();
        return 1;
    }
    std::string val;
    bool found = false;
    if (lua_gettop(L) >= 3 && !lua_isnoneornil(L, 3))
    {
        std::string_view scope;
        if (lua_arg_str(L, 3, scope))
        {
            if (scope == "world")
                found = s2x_modbus::get_world_state(modId, key, val);
            else if (scope == "player")
                found = s2x_modbus::get_player_state(-1, modId, key, val);
        }
        else if (lua_isinteger(L, 3))
        {
            found = s2x_modbus::get_player_state(static_cast<int>(lua_tointeger(L, 3)), modId, key, val);
        }
    }
    else
    {
        found = s2x_modbus::get_player_state(-1, modId, key, val);
    }
    if (!found)
    {
        lua.set_nil();
        return 1;
    }
    lua_pushlstring(L, val.data(), val.size());
    return 1;
}

int lua_nola_mod_poll(const LuaMadeSimple::Lua &lua)
{
    lua_State *L = lua.get_lua_state();
    auto evs = s2x_modbus::poll_events();
    lua_createtable(L, static_cast<int>(evs.size()), 0);
    for (size_t i = 0; i < evs.size(); ++i)
    {
        lua_createtable(L, 0, 4);
        lua_pushinteger(L, evs[i].sender_pid);
        lua_setfield(L, -2, "sender_pid");
        lua_pushlstring(L, evs[i].mod_id.data(), evs[i].mod_id.size());
        lua_setfield(L, -2, "mod_id");
        lua_pushlstring(L, evs[i].key.data(), evs[i].key.size());
        lua_setfield(L, -2, "key");
        lua_pushlstring(L, evs[i].payload.data(), evs[i].payload.size());
        lua_setfield(L, -2, "payload");
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

std::mutex g_luaRegMu;
std::unordered_set<lua_State *> g_luaRegStates;

using nola::lf_q;

template <int (*F)(const LuaMadeSimple::Lua &)> int guarded(const LuaMadeSimple::Lua &lua)
{
    try
    {
        return F(lua);
    }
    catch (const std::exception &e)
    {
        log(LogLevel::Error, "lua.seam_err err=" + lf_q(e.what()));
        lua.set_nil();
        return 1;
    }
    catch (...)
    {
        log(LogLevel::Error, "lua.seam_err err=unknown_exception");
        lua.set_nil();
        return 1;
    }
}
} // namespace
} // namespace x0::in

namespace x0::in
{
bool coop_lua_seen()
{
    return g_coopLua;
}
} // namespace x0::in

namespace x0
{
std::string log_file_path()
{
    return in::g_nolaLogSink.active_path();
}

std::wstring log_file_wpath()
{
    return in::g_nolaLogSink.active_wpath();
}

std::string log_session_id()
{
    return in::g_nolaLogSink.session_id();
}

void log_add_secret(std::string_view secret)
{
    in::g_nolaLogSink.add_secret(secret);
}

void log_add_peer_secret(std::string_view addr)
{
    in::g_nolaLogSink.add_peer_secret(addr);
}

void log_add_lan_secret(std::string_view name)
{
    in::g_nolaLogSink.add_secret(name, nola::log::SecretTier::Lan);
}

bool log_request_report(const std::string &header, double after_s)
{
    return in::g_nolaLogSink.request_report(header, after_s);
}

void dll_register_lua(void *w)
{
    in::sink_init();
    if (!w)
        return;
    auto &l = *static_cast<LuaMadeSimple::Lua *>(w);
    lua_State *L = l.get_lua_state();
    if (!L)
        return;
    {
        std::lock_guard<std::mutex> g(in::g_luaRegMu);
        if (!in::g_luaRegStates.insert(L).second)
            return;
    }
    l.register_function("s2n_port", in::guarded<in::lua_port>);
    l.register_function("s2x_status", in::guarded<in::lua_status>);
    l.register_function("s2n_difficulty", in::guarded<in::lua_difficulty>);
    l.register_function("nola_coop", in::guarded<in::lua_nola_coop>);
    l.register_function("nola_is_host", in::guarded<in::lua_nola_is_host>);
    l.register_function("nola_pid", in::guarded<in::lua_nola_pid>);
    l.register_function("nola_mod_send", in::guarded<in::lua_nola_mod_send>);
    l.register_function("nola_mod_set_state", in::guarded<in::lua_nola_mod_set_state>);
    l.register_function("nola_mod_get_state", in::guarded<in::lua_nola_mod_get_state>);
    l.register_function("nola_mod_poll", in::guarded<in::lua_nola_mod_poll>);
}

void dll_unregister_lua(void *w)
{
    if (!w)
        return;
    auto *l = static_cast<LuaMadeSimple::Lua *>(w);
    lua_State *L = l->get_lua_state();
    if (!L)
        return;
    std::lock_guard<std::mutex> g(in::g_luaRegMu);
    in::g_luaRegStates.erase(L);
}

void dll_unreal_init()
{
    in::sink_init();
    if (in::g_tickOn)
        return;
    in::g_tickOn = true;
    in::net_status_fn() = []() -> std::string { return s2r::x0_status(); };
    in::steam_status_fn() = []() -> std::string { return s2r::steam_status(); };
    in::eos_status_fn() = []() -> std::string { return s2r::eos_status(); };
    in::detour_status_fn() = []() -> std::string { return x0::hot::detour_summary(); };
    x0::hot::on_shutdown([] { nola::watchdog::Watchdog::get().stop(); });
    x0::on_role(Mod::x0,
                [](const std::string &, const std::string &to) { nola::watchdog::Watchdog::get().set_role(to); });
    x0::key(Mod::x0, VK_F10,
            [] {
                std::string hdr = "# NOLA Support Report\nrole=" + role() + " session=" + log_session_id() + "\n" +
                                  in::status_text("") + "\n";
                // Logged first so the marker is already queued when the immediate pass runs.
                log("log.report_queued trigger=hotkey delay_s=20");
                if (!log_request_report(hdr, in::kReportDelayS))
                    log(LogLevel::Warn, "log.report_failed why=sink_stopped");
            },
            {VK_CONTROL});
    x0::hot::cb(Unreal::Hook::RegisterEngineTickPreCallback(
        [](Unreal::Hook::TCallbackIterationData<void> &, Unreal::UEngine *, float, bool) {
            try
            {
                static bool wdOn = false;
                if (!wdOn)
                {
                    wdOn = true;
                    nola::watchdog::Watchdog::get().start(
                        bridge_dir(), role(), GetCurrentThreadId(), []() -> bool { return s2m_lshold_busy(); },
                        [](const char *why) {
                            in::try_flush_ue4ss_log_sink("watchdog");
                            x0::fr_trigger(why ? why : "hang");
                        });
                }
                in::refresh_sink_flags();
                in::x0_tick_frame();
                nola::watchdog::Watchdog::get().set_phase("hooks");
                auto h0 = std::chrono::steady_clock::now();
                in::hooks_tick();
                in::record_phase(
                    "x0/hooks",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - h0).count());
                in::x0_tick_end();
            }
            catch (...)
            {
                static int n = 0;
                if (++n <= 5)
                    log(LogLevel::Error, "lua.tick_err err=exception");
            }
        },
        {false, false, STR("NolaNative"), STR("x0tick")}));
    logf("lua.ready role=%s bridge=%s", role().c_str(), in::lf_q(in::w2u(bridge_dir())).c_str());
}

void dll_lua_mod_started(const wchar_t *mod_name)
{
    if (mod_name && std::wstring_view(mod_name) == L"NolaAlife")
        in::g_coopLua = true;
    static bool once = false;
    if (once)
        return;
    once = true;
    logf("lua.seam_registered first_mod=%s", in::lf_q(in::w2u(mod_name ? mod_name : L"?")).c_str());
}
} // namespace x0
