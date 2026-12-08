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
#include "s2x_hot.h"
#include "s2m_damage.h"

using namespace RC;

static auto utf8_to_wide(std::string_view s) -> std::wstring
{
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

namespace x0
{
    namespace in { void sink_init(); }
    void dll_register_lua(void* lua_state_wrapper);
    void dll_unreal_init();
    void dll_lua_mod_started(const wchar_t* mod_name);
}

class NolaNative : public RC::CppUserModBase
{
  public:
    NolaNative() : CppUserModBase()
    {
        ModName = STR("NolaNative");
        ModVersion = STR("0.1");
        ModDescription = STR("NOLA co-op mod (No One Left Alone)");
        ModAuthors = STR("NOLA");
        Output::send<LogLevel::Verbose>(STR("[NolaNative] loaded\n"));
    }
    ~NolaNative() override
    {
        s2m_downview_unload();
        s2r::x0_stop();
    }

    static void reg(LuaMadeSimple::Lua& l)
    {
        x0::dll_register_lua(&l);
    }

    auto on_unreal_init() -> void override { x0::dll_unreal_init(); }

    auto on_lua_start(StringViewType mod_name, LuaMadeSimple::Lua& lua, LuaMadeSimple::Lua& main_lua, LuaMadeSimple::Lua& async_lua, std::vector<LuaMadeSimple::Lua*>& hook_luas) -> void override
    {
        reg(lua);
        reg(main_lua);
        reg(async_lua);
        for (auto* h : hook_luas) reg(*h);
        x0::dll_lua_mod_started(std::wstring(mod_name).c_str());
        Output::send<LogLevel::Verbose>(STR("[NolaNative] bridge registered for Lua mod {}\n"), mod_name);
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
};

static auto buildchk_pass() -> bool
{
    std::string flags;
    if (x0::read_text(x0::bridge_file(L"flags.txt"), flags) && !bchk::enabled(flags))
    {
        Output::send<LogLevel::Warning>(STR("NOLA buildchk: skipped (buildchk=0 in flags.txt)\n"));
        return true;
    }
    const bchk::Expect& e = bchk::table();
    bchk::Result r = bchk::run_check(bchk::MemImage(GetModuleHandleW(nullptr)), e);
    std::wstring line = utf8_to_wide(bchk::log_line(r, e));
    if (r.ok)
    {
        Output::send<LogLevel::Normal>(STR("{}\n"), line);
        return true;
    }
    Output::send<LogLevel::Error>(STR("{}\n"), line);
    std::wstring msg = bchk::message(r, e);
    try
    {
        std::thread([msg] { MessageBoxW(nullptr, msg.c_str(), L"NOLA", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND); }).detach();
    }
    catch (...)
    {
    }
    return false;
}

static auto make_mod() -> RC::CppUserModBase*
{
    x0::in::sink_init();
    if (!buildchk_pass()) return new NolaOff();
    return new NolaNative();
}

extern "C"
{
    __declspec(dllexport) RC::CppUserModBase* start_mod() { return x0::hot::wrap(make_mod()); }
    __declspec(dllexport) RC::CppUserModBase* nola_hot_start() { return make_mod(); }
    __declspec(dllexport) void uninstall_mod(RC::CppUserModBase* mod) { delete mod; }
}
