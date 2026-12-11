#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <string>
#include <thread>
#include <Windows.h>
#include <Mod/CppUserModBase.hpp>
#include <DynamicOutput/DynamicOutput.hpp>
#include <LuaMadeSimple/LuaMadeSimple.hpp>
#include "s2r_x0.h"
#include "s2x.h"
#include "s2x_buildchk.h"
#include "s2x_hot_reg.h"
#include "s2m_damage.h"
#include "nola_utf.h"

using namespace RC;

namespace x0
{
namespace in
{
void sink_init();
void stop_ue4ss_log_sink(const char *reason);
} // namespace in
void dll_register_lua(void *lua_state_wrapper);
void dll_unregister_lua(void *lua_state_wrapper);
void dll_unreal_init();
void dll_lua_mod_started(const wchar_t *mod_name);
} // namespace x0

class NolaNative : public RC::CppUserModBase
{
  public:
    NolaNative() : CppUserModBase()
    {
        ModName = STR("NolaNative");
        ModVersion = STR("0.1");
        ModDescription = STR("NOLA co-op mod (No One Left Alone)");
        ModAuthors = STR("NOLA");
        x0::log(x0::LogLevel::Debug, "boot.loaded mod=NolaNative");
    }
    ~NolaNative() override
    {
        s2m_downview_unload();
        s2r::x0_stop();
        x0::in::stop_ue4ss_log_sink("shutdown");
    }

    static void reg(LuaMadeSimple::Lua &l)
    {
        x0::dll_register_lua(&l);
    }

    auto on_unreal_init() -> void override
    {
        x0::dll_unreal_init();
    }

    auto on_lua_start(StringViewType mod_name, LuaMadeSimple::Lua &lua, LuaMadeSimple::Lua &main_lua,
                      LuaMadeSimple::Lua &async_lua, LuaMadeSimple::Lua *hook_lua) -> void override
    {
        reg(lua);
        reg(main_lua);
        reg(async_lua);
        if (hook_lua)
            reg(*hook_lua);
        x0::dll_lua_mod_started(std::wstring(mod_name).c_str());
        x0::log(x0::LogLevel::Debug, "boot.lua_bridge mod=" + nola::lf_q(nola::utf::w2u(std::wstring_view(mod_name))));
    }

    auto on_lua_stop(StringViewType, LuaMadeSimple::Lua &lua, LuaMadeSimple::Lua &main_lua,
                     LuaMadeSimple::Lua &async_lua, LuaMadeSimple::Lua *hook_lua) -> void override
    {
        x0::dll_unregister_lua(&lua);
        x0::dll_unregister_lua(&main_lua);
        x0::dll_unregister_lua(&async_lua);
        if (hook_lua)
            x0::dll_unregister_lua(hook_lua);
    }
};

class NolaOff : public RC::CppUserModBase
{
  public:
    NolaOff() : CppUserModBase()
    {
        ModName = STR("NolaNative");
        ModVersion = STR("0.1");
        ModDescription = STR("NOLA is off: unsupported game build");
        ModAuthors = STR("NOLA");
    }
    ~NolaOff() override
    {
        x0::in::stop_ue4ss_log_sink("shutdown");
    }
};

static auto buildchk_pass() -> bool
{
    std::string flags;
    if (x0::read_text(x0::bridge_file(L"flags.txt"), flags) && !bchk::enabled(flags))
    {
        x0::log(x0::LogLevel::Warn, "boot.buildchk ok=1 act=skipped why=flag_disabled");
        return true;
    }
    const bchk::Expect &e = bchk::table();
    bchk::Result r = bchk::run_check(bchk::MemImage(GetModuleHandleW(nullptr)), e);
    std::string line = bchk::log_line(r, e);
    if (r.ok)
    {
        x0::log(line);
        return true;
    }
    x0::log(x0::LogLevel::Error, line);
    std::wstring msg = bchk::message(r, e);
    try
    {
        std::thread([msg] {
            MessageBoxW(nullptr, msg.c_str(), L"NOLA", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
        }).detach();
    }
    catch (...)
    {
    }
    return false;
}

static auto make_mod() -> RC::CppUserModBase *
{
    x0::in::sink_init();
    if (!buildchk_pass())
        return new NolaOff();
    return new NolaNative();
}

extern "C"
{
    __declspec(dllexport) RC::CppUserModBase *start_mod()
    {
        return x0::hot::wrap(make_mod());
    }
    __declspec(dllexport) RC::CppUserModBase *nola_hot_start()
    {
        return make_mod();
    }
    __declspec(dllexport) void uninstall_mod(RC::CppUserModBase *mod)
    {
        delete mod;
    }
}
