#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <chrono>
#include "s2x_int.h"
#include "s2x_fr.h"
#include "s2x_hot.h"
#include "nola_watchdog.h"
#include "s2r_x0.h"
#include "s2r_steam.h"

extern "C" bool s2m_lshold_busy();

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
    }

    void sink_init()
    {
        if (g_sinkOn) return;
        g_sinkOn = true;
        auto& s = log_sink();
        s.out = [](const std::string& line) { Output::send<RC::LogLevel::Default>(STR("{}\n"), u2w(line)); };
        s.out_lvl = [](x0::LogLevel lvl, const std::string& line) {
            std::wstring w = u2w(line);
            switch (lvl)
            {
            case x0::LogLevel::Debug: Output::send<RC::LogLevel::Verbose>(STR("{}\n"), w); break;
            case x0::LogLevel::Warn: Output::send<RC::LogLevel::Warning>(STR("{}\n"), w); break;
            case x0::LogLevel::Error: Output::send<RC::LogLevel::Error>(STR("{}\n"), w); break;
            default: Output::send<RC::LogLevel::Default>(STR("{}\n"), w); break;
            }
        };
    }

    namespace
    {

        int lua_port(const LuaMadeSimple::Lua& lua)
        {
            bool r = false;
            if (lua.is_string())
            {
                std::string_view n = lua.get_string();
                Mod m;
                if (n == "io") r = port(Mod::x0);
                else if (mod_from_name(n, m) && m != Mod::x0) r = port(m);
            }
            lua.set_bool(r);
            return 1;
        }

        int lua_status(const LuaMadeSimple::Lua& lua)
        {
            std::string s;
            if (lua.is_string()) s = status_text(lua.get_string());
            else s = status_text("");
            lua.set_string(s);
            return 1;
        }

        int lua_difficulty(const LuaMadeSimple::Lua& lua)
        {
            lua.set_string(x0::flag("difficulty").str());
            return 1;
        }

        std::string lf_q(std::string_view s)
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

        template <int (*F)(const LuaMadeSimple::Lua&)>
        int guarded(const LuaMadeSimple::Lua& lua)
        {
            try { return F(lua); }
            catch (const std::exception& e) { log(LogLevel::Error, "lua.seam_err err=" + lf_q(e.what())); lua.set_nil(); return 1; }
            catch (...) { log(LogLevel::Error, "lua.seam_err err=unknown_exception"); lua.set_nil(); return 1; }
        }
    }
}

namespace x0::in
{
    bool coop_lua_seen() { return g_coopLua; }
}

namespace x0
{
    void dll_register_lua(void* w)
    {
        in::sink_init();
        auto& l = *static_cast<LuaMadeSimple::Lua*>(w);
        l.register_function("s2n_port", in::guarded<in::lua_port>);
        l.register_function("s2x_status", in::guarded<in::lua_status>);
        l.register_function("s2n_difficulty", in::guarded<in::lua_difficulty>);
    }

    void dll_unreal_init()
    {
        in::sink_init();
        if (in::g_tickOn) return;
        in::g_tickOn = true;
        in::net_status_fn() = []() -> std::string { return s2r::x0_status(); };
        in::steam_status_fn() = []() -> std::string { return s2r::steam_status(); };
        in::detour_status_fn() = []() -> std::string { return x0::hot::detour_summary(); };
        x0::hot::on_shutdown([] { nola::watchdog::Watchdog::get().stop(); });
        x0::on_role(Mod::x0, [](const std::string&, const std::string& to) { nola::watchdog::Watchdog::get().set_role(to); });
        x0::hot::cb(Unreal::Hook::RegisterEngineTickPreCallback(
            [](Unreal::Hook::TCallbackIterationData<void>&, Unreal::UEngine*, float, bool) {
                try
                {
                    static bool wdOn = false;
                    if (!wdOn)
                    {
                        wdOn = true;
                        nola::watchdog::Watchdog::get().start(
                            bridge_dir(), role(), GetCurrentThreadId(),
                            []() -> bool { return s2m_lshold_busy(); },
                            [](const char* why) { x0::fr_trigger(why ? why : "hang"); });
                    }
                    in::x0_tick_frame();
                    nola::watchdog::Watchdog::get().set_phase("hooks");
                    auto h0 = std::chrono::steady_clock::now();
                    in::hooks_tick();
                    in::record_phase("x0/hooks", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - h0).count());
                    in::x0_tick_end();
                }
                catch (...)
                {
                    static int n = 0;
                    if (++n <= 5) log(LogLevel::Error, "lua.tick_err err=exception");
                }
            },
            {false, false, STR("NolaNative"), STR("x0tick")}));
        logf("lua.ready role=%s bridge=%s", role().c_str(), in::lf_q(in::w2u(bridge_dir())).c_str());
    }

    void dll_lua_mod_started(const wchar_t* mod_name)
    {
        if (mod_name && std::wstring_view(mod_name) == L"NolaAlife") in::g_coopLua = true;
        static bool once = false;
        if (once) return;
        once = true;
        logf("lua.seam_registered first_mod=%s", in::lf_q(in::w2u(mod_name ? mod_name : L"?")).c_str());
    }
}
