// Minimal stand-ins for the x0 runtime, the session layer and the Steam helpers that src/s2r_eos_x0.cpp calls, so the
// real glue can be driven against the fake EOS SDK without the game. Included by eos_test.cpp after s2r_eos_x0.cpp.
// The glue's clipboard helper needs user32; the suite's link line does not list it.
#pragma comment(lib, "user32.lib")

namespace stub
{
std::map<std::string, std::string> flags;
std::string role = "client";
std::vector<std::string> logs;
std::vector<std::string> ui;
} // namespace stub

namespace x0
{
ModReg::ModReg(Mod, const char *, void (*)())
{
}
const std::string &role()
{
    return stub::role;
}
std::wstring bridge_file(std::wstring_view name)
{
    return std::wstring(name);
}
void log(std::string_view text)
{
    stub::logs.emplace_back(text);
}
void log(LogLevel, std::string_view text)
{
    log(text);
}
void logf(const char *fmt, ...)
{
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    log(b);
}
int64_t fi(std::string_view key, int64_t def)
{
    auto it = stub::flags.find(std::string(key));
    return it == stub::flags.end() ? def : std::atoll(it->second.c_str());
}
double fd(std::string_view key, double def)
{
    auto it = stub::flags.find(std::string(key));
    return it == stub::flags.end() ? def : std::atof(it->second.c_str());
}
bool fon(std::string_view key)
{
    return fi(key, 0) == 1;
}
void on_flag(Mod, std::string_view, FlagCb)
{
}
void status(Mod, std::function<std::string()>)
{
}
int every(Mod, const char *, Rate, std::function<void()>)
{
    return 0;
}
void ui_msg(std::string_view, std::string_view text, double)
{
    stub::ui.emplace_back(text);
}
void log_add_secret(std::string_view)
{
}
void assert_game_thread(const char *)
{
}
} // namespace x0

namespace s2r
{
int x0_session_mode()
{
    return 0;
}
Config x0_config()
{
    return Config{};
}
Config x0_config_role(bool)
{
    return Config{};
}
bool x0_start()
{
    return true;
}
std::string steam_persona_name()
{
    return "FakeStalker";
}
namespace steam
{
Sdk detect_sdk(std::string *)
{
    return Sdk::none;
}
} // namespace steam
} // namespace s2r
