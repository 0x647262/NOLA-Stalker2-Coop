#include "s2x.h"
#include "s2m_quest.h"
#include "s2m_session.h"
#include "nola_diag.h"
#include "s2m_console_logic.h"

#ifndef S2M_CONSOLE_PURE
#include "s2m_lshold_api.h"
#include "s2m_menu_logic.h"
#include "s2m_travel.h"
#include "s2m_vault.h"
#include "s2r_eos.h"
#include "s2r_net.h"
#include "s2r_steam.h"
#include "s2r_x0.h"
#include "s2x_extern.h"
#include "s2x_modbus.h"
namespace x0::in
{
void sync_log_flags();
std::string w2u(std::wstring_view w);
} // namespace x0::in
namespace s2m_menu
{
std::vector<s2r::disc::Host> ip_scan_snaps();
std::string console(std::string_view full);
} // namespace s2m_menu
namespace s2r
{
std::string x0_wire_ver();
void steam_restart();
bool eos_restart();
uint32_t x0_hot_epoch();
} // namespace s2r
namespace s2m_session
{
std::string mod_status();
} // namespace s2m_session
namespace s2m_console
{
std::string config_command(std::string_view full);
std::string peers_command(const std::vector<std::string> &parts);
std::string debug_command(const std::vector<std::string> &parts);
std::string rearm_command(const std::vector<std::string> &parts);
std::string status_command(const std::vector<std::string> &parts);
std::string perf_command(std::string_view action);
void log_console_cmd(const char *canonicalSub, std::string_view full);
} // namespace s2m_console
#endif

#include <string>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace s2m_console
{
bool handle(std::string_view full, std::string *reply = nullptr)
{
    auto toks = tokenize(full);
    if (toks.empty())
        return false;
    const std::string cmd = lower(toks[0].text);
    auto say = [&](std::string s) {
        if (reply)
            *reply = std::move(s);
    };
    if (reply)
        reply->clear();
    if (cmd == "s2q")
    {
        try
        {
            s2m_quest::console(full);
        }
        catch (...)
        {
        }
        return true;
    }
    if (cmd == "nola_mod_emit" || cmd == "nola_mod_state" || cmd == "nola_mod_world_state")
    {
        if (toks.size() < 3)
        {
            say("Usage: " + cmd + " <mod_id> <key> [value]");
            return true;
        }
        const std::string &modId = toks[1].text;
        const std::string &key = toks[2].text;
        const std::string val = raw_remainder_after(full, 3);
#ifndef S2M_CONSOLE_PURE
        if (cmd == "nola_mod_emit")
        {
            if (!s2x_modbus::emit_event(modId, key, val))
                say("NOLA: mod_emit failed (invalid id/size or rate-limited)");
        }
        else if (cmd == "nola_mod_state")
        {
            if (!s2x_modbus::set_player_state(modId, key, val))
                say("NOLA: mod_state failed (invalid id/size, quota, or rate-limited)");
        }
        else if (x0::is_host() && !s2x_modbus::set_world_state(modId, key, val))
        {
            say("NOLA: mod_world_state failed (invalid id/size, quota, or rate-limited)");
        }
#else
        (void)modId;
        (void)key;
        (void)val;
#endif
        return true;
    }
    if (cmd != "nola")
        return false;
    if (toks.size() < 2)
    {
#ifndef S2M_CONSOLE_PURE
        log_console_cmd("help", full);
#endif
        say(nola_help(""));
        return true;
    }

    Verb verb = Verb::help;
    const char *canonicalSub = "unknown";
    if (!resolve_verb(toks[1].text, verb, canonicalSub))
    {
#ifndef S2M_CONSOLE_PURE
        log_console_cmd("unknown", full);
#endif
        const std::string sug = suggest_verb(toks[1].text);
        say("NOLA: unknown subcommand '" + toks[1].text + "'" +
            (sug.empty() ? std::string() : " (did you mean '" + sug + "'?)") + "\n" + nola_help(""));
        return true;
    }

#ifndef S2M_CONSOLE_PURE
    log_console_cmd(canonicalSub, full);
#endif

    std::vector<std::string> parts;
    parts.reserve(toks.size());
    for (const auto &t : toks)
        parts.push_back(t.text);

    if (verb == Verb::help)
    {
        say(nola_help(parts.size() >= 3 ? parts[2] : ""));
        return true;
    }
    if (verb == Verb::log)
    {
        const std::string action = parts.size() >= 3 ? lower(parts[2]) : "";
        auto curLevelName = []() -> const char * {
#ifndef S2M_CONSOLE_PURE
            return nola::log_level_name(x0::log_level());
#else
            return nola::diag::enabled() ? "debug" : "info";
#endif
        };
        auto curLogPath = []() -> std::string {
#ifndef S2M_CONSOLE_PURE
            std::string p = x0::log_file_path();
            return p.empty() ? std::string("ue4ss/logs/nola.log") : p;
#else
            return "ue4ss/logs/nola.log";
#endif
        };
        auto curSessId = []() -> std::string {
#ifndef S2M_CONSOLE_PURE
            return x0::log_session_id();
#else
            return {};
#endif
        };
        if (action.empty() || action == "status")
        {
            const std::string logOut = curLogPath();
            const std::string sid = curSessId();
            say(std::string("NOLA diagnostics:\n  level: ") + curLevelName() +
                "\n  state: " + (nola::diag::enabled() ? "ON" : "OFF") + "\n  output: " + logOut +
                (sid.empty() ? std::string() : " (session=" + sid + ")") +
                " (warn/err -> UE4SS.log)\n  clear: nola log off");
            return true;
        }
        if (action == "help")
        {
            say(nola_help("log"));
            return true;
        }
        if (action == "dump")
        {
            if (!nola::diag::enabled())
            {
                say("NOLA diagnostics:\n  state: OFF\n  dump: nothing (enable: nola log debug)");
                return true;
            }
            if (nola::diag::empty())
            {
                say("NOLA diagnostics:\n  state: ON\n  dump: no keys logged yet");
                return true;
            }
            nola::diag::summary();
            const std::string sid = curSessId();
            say("NOLA diagnostics:\n  dump: " + curLogPath() +
                (sid.empty() ? std::string() : " (session=" + sid + ")"));
            return true;
        }
        if (action == "debug" || action == "on" || action == "1")
        {
            nola::diag::set_enabled(true);
            std::string saved = "test build (not persisted)";
#ifndef S2M_CONSOLE_PURE
            x0::set_log_level(x0::LogLevel::Debug);
            std::string out = config_command("nola config set nlogdebug 1");
            saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
            say("NOLA diagnostics:\n  level: debug\n  state: ON\n  output: " + curLogPath() +
                "\n  persistent: " + saved + "\n  disable: nola log off");
            return true;
        }
        if (action == "off" || action == "0")
        {
            bool was = nola::diag::enabled();
            bool had = was && !nola::diag::empty();
            if (was)
                nola::diag::summary();
            nola::diag::set_enabled(false);
            std::string saved = "test build (not persisted)";
#ifndef S2M_CONSOLE_PURE
            std::string out = config_command("nola config set nlogdebug 0");
            nola::LogLevel cfgLvl = nola::LogLevel::Info;
            if (nola::parse_log_level(x0::fs("nloglvl", "info"), cfgLvl) && cfgLvl == nola::LogLevel::Debug)
                out = config_command("nola config set nloglvl info");
            x0::in::sync_log_flags();
            saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
            const std::string logOut = curLogPath();
            say(had ? std::string("NOLA diagnostics:\n  level: ") + curLevelName() +
                          "\n  state: OFF\n  dumped: keyed totals to " + logOut + "\n  persistent: " + saved +
                          "\n  enable: nola log debug"
                    : std::string("NOLA diagnostics:\n  level: ") + curLevelName() +
                          "\n  state: OFF\n  persistent: " + saved + "\n  enable: nola log debug");
            return true;
        }
        std::string modeArg = (action == "level" && parts.size() >= 4) ? lower(parts[3]) : action;
        nola::LogLevel targetLvl = nola::LogLevel::Info;
        if ((action == "level" && parts.size() >= 4 && nola::parse_log_level(modeArg, targetLvl)) ||
            (action != "level" && action != "off" && nola::parse_log_level(modeArg, targetLvl)))
        {
            const char *cname = nola::log_level_name(targetLvl);
            if (targetLvl == nola::LogLevel::Debug)
            {
                nola::diag::set_enabled(true);
                std::string saved = "test build (not persisted)";
#ifndef S2M_CONSOLE_PURE
                x0::set_log_level(x0::LogLevel::Debug);
                std::string out = config_command("nola config set nloglvl debug");
                saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
                say("NOLA diagnostics:\n  level: debug\n  state: ON\n  output: " + curLogPath() +
                    "\n  persistent: " + saved + "\n  disable: nola log off");
                return true;
            }
            bool was = nola::diag::enabled();
            if (was && !nola::diag::empty())
                nola::diag::summary();
            nola::diag::set_enabled(false);
            std::string saved = "test build (not persisted)";
#ifndef S2M_CONSOLE_PURE
            if (x0::fi("nlogdebug", 0) != 0)
                config_command("nola config set nlogdebug 0");
            std::string out = config_command(std::string("nola config set nloglvl ") + cname);
            x0::in::sync_log_flags();
            saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
            say(std::string("NOLA diagnostics:\n  level: ") + cname + "\n  state: OFF\n  output: " + curLogPath() +
                "\n  persistent: " + saved);
            return true;
        }
        say(nola_help("log"));
        return true;
    }
#ifndef S2M_CONSOLE_PURE
    switch (verb)
    {
    case Verb::status:
        if (parts.size() >= 3 && lower(parts[2]) == "help")
            say(nola_help("status"));
        else
            say(s2m_console::status_command(parts));
        return true;
    case Verb::mods:
        say(s2m_console::status_command({"nola", "status", "mods"}));
        return true;
    case Verb::host:
        if (parts.size() >= 3 && lower(parts[2]) == "help")
        {
            say(nola_help("host"));
            return true;
        }
        if (parts.size() >= 3 && lower(parts[2]) == "eos")
        {
            std::string menuOut = s2m_menu::console("nola host");
            s2r::Config c = s2r::x0_config();
            s2r::eos_host_open(c.maxclients + 1, c.maxclients > 1, c.listen);
            std::string code = s2r::eos_join_code();
            say(menuOut + "\n" +
                (code.empty() ? std::string("NOLA eos: starting host lobby...")
                              : ("NOLA eos: code=" + code + " puid=" + s2r::eos_puid())));
            return true;
        }
        say(s2m_menu::console("nola host"));
        return true;
    case Verb::join:
        if (parts.size() >= 3 && lower(parts[2]) == "help")
        {
            say(nola_help("join"));
            return true;
        }
        if (parts.size() >= 3)
        {
            std::vector<std::string> fwd = {"nola", "peer", "join"};
            fwd.insert(fwd.end(), parts.begin() + 2, parts.end());
            say(s2m_console::peers_command(fwd));
            return true;
        }
        say(s2m_menu::console("nola join"));
        return true;
    case Verb::leave:
        if (parts.size() >= 3 && lower(parts[2]) == "help")
        {
            say(nola_help("leave"));
            return true;
        }
        say(s2m_menu::console("nola off"));
        return true;
    case Verb::peer:
        say(s2m_console::peers_command(parts));
        return true;
    case Verb::scan: {
        std::vector<std::string> fwd = {"nola", "peer", "scan"};
        fwd.insert(fwd.end(), parts.begin() + 2, parts.end());
        say(s2m_console::peers_command(fwd));
        return true;
    }
    case Verb::name: {
        const bool singleUnquoted = (toks.size() == 3 && !toks[2].quoted);
        const std::string lowTok = singleUnquoted ? lower(toks[2].text) : std::string();
        const std::wstring path = x0::bridge_file(L"nola_name.txt");
        const std::string pathU8 = x0::in::w2u(path);
        if (singleUnquoted && lowTok == "help")
        {
            say(nola_help("name"));
            return true;
        }
        if (toks.size() < 3 || (singleUnquoted && lowTok == "show"))
        {
            const std::string active = s2m_session::local_name();
            const std::string src = s2m_session::local_name_source();
            const std::string custom = s2m_session::custom_name();
            say("NOLA name:\n  active: " + active + " (" + src +
                ")\n  custom: " + (custom.empty() ? "(none)" : custom) + "\n  file: " + pathU8);
            return true;
        }
        if (singleUnquoted && lowTok == "clear")
        {
            if (x0::file_exists(path) && !x0::remove_file(path))
            {
                say("NOLA name:\n  error: remove failed, win32=" + std::to_string(x0::last_io_error()));
                return true;
            }
            s2m_session::reload_custom_name();
            const std::string active = s2m_session::local_name();
            const std::string src = s2m_session::local_name_source();
            x0::logf("console.name act=clear active=%s src=%s", nola::lf_q(active).c_str(), src.c_str());
            say("NOLA name:\n  cleared custom name\n  active: " + active + " (" + src + ")\n  file: " + pathU8);
            return true;
        }
        const std::string rawArg = (toks.size() == 3 && toks[2].quoted) ? toks[2].text : raw_remainder_after(full, 2);
        const std::string clean = s2m::sanitize_player_name(rawArg, 48);
        if (clean.empty())
        {
            say("NOLA name: invalid or empty name (use 'nola name clear' to reset)");
            return true;
        }
        if (!x0::write_text(path, clean + "\n", true))
        {
            say("NOLA name:\n  error: write failed, win32=" + std::to_string(x0::last_io_error()));
            return true;
        }
        s2m_session::reload_custom_name();
        x0::logf("console.name act=set name=%s", nola::lf_q(clean).c_str());
        say("NOLA name:\n  active: " + s2m_session::local_name() + " (" + s2m_session::local_name_source() +
            ")\n  saved: " + pathU8);
        return true;
    }
    case Verb::config:
        say(s2m_console::config_command(full));
        return true;
    case Verb::difficulty:
        if (parts.size() < 3)
            say(s2m_console::config_command("nola config get difficulty"));
        else if (lower(parts[2]) == "help")
            say(nola_help("difficulty"));
        else
            say(s2m_console::config_command("nola config set difficulty " + parts[2]));
        return true;
    case Verb::perf: {
        const std::string action = parts.size() >= 3 ? lower(parts[2]) : "top";
        if (action == "help")
        {
            say(nola_help("perf"));
            return true;
        }
        say(s2m_console::perf_command(action));
        return true;
    }
    case Verb::debug:
        say(s2m_console::debug_command(parts));
        return true;
    case Verb::clock:
        say(s2m_console::debug_command({"nola", "debug", "clock"}));
        return true;
    case Verb::emresume:
        say(s2m_console::debug_command({"nola", "debug", "unstick", "emission"}));
        return true;
    case Verb::rearm:
        say(s2m_console::rearm_command(parts));
        return true;
    case Verb::help:
    case Verb::log:
        break;
    }
#else
    say("NOLA: '" + parts[1] + "' requires full build");
    return true;
#endif
    return true;
}
} // namespace s2m_console

#ifndef S2M_CONSOLE_PURE
#include "s2x_int.h"
#include <Unreal/Hooks/Hooks.hpp>
#include <Unreal/FOutputDevice.hpp>
#include <DynamicOutput/DynamicOutput.hpp>
#include <windows.h>
#include "nola_seh.h"
#include "nola_utf.h"

using namespace RC;
#include "s2x_hot_reg.h"

namespace s2m_console
{
std::string perf_command(std::string_view action)
{
    return x0::in::perf_report(action);
}

void log_console_cmd(const char *canonicalSub, std::string_view full)
{
    const std::string clean = sanitize_cmd_raw(full, 160);
    x0::logf("console.cmd sub=%s raw=%s", canonicalSub ? canonicalSub : "unknown", nola::lf_q(clean).c_str());
}

using nola::lf_q;

namespace
{
std::string cfg_path()
{
    return x0::in::w2u(x0::bridge_file(L"flags.txt"));
}

std::string line_key(std::string_view line)
{
    if (line.size() >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB &&
        (unsigned char)line[2] == 0xBF)
        line.remove_prefix(3);
    size_t i = 0, n = line.size();
    while (i < n && (line[i] == ' ' || line[i] == '\t'))
        ++i;
    size_t b = i;
    while (i < n && (std::isalnum((unsigned char)line[i]) || line[i] == '_'))
        ++i;
    size_t e = i;
    while (i < n && (line[i] == ' ' || line[i] == '\t'))
        ++i;
    if (e == b || i >= n || line[i] != '=')
        return {};
    return std::string(line.substr(b, e - b));
}

bool persist_flag(const std::string &key, const x0::Val &v, std::string &err)
{
    const std::wstring path = x0::bridge_file(L"flags.txt");
    std::string text;
    const bool has = x0::read_text(path, text);
    if (!has)
    {
        int rerr = x0::last_io_error();
        if (rerr != 0 && rerr != ERROR_FILE_NOT_FOUND && rerr != ERROR_PATH_NOT_FOUND)
        {
            err = "read failed, win32=" + std::to_string(rerr);
            return false;
        }
    }
    std::string out;
    bool replaced = false;
    size_t pos = 0;
    while (pos < text.size())
    {
        const size_t nl = text.find('\n', pos);
        const bool has_nl = nl != std::string::npos;
        std::string line = text.substr(pos, has_nl ? nl - pos : std::string::npos);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line_key(line) == key)
        {
            if (!replaced)
            {
                out += key;
                out += '=';
                out += v.str();
                out += '\n';
                replaced = true;
            }
        }
        else
        {
            out += line;
            if (has_nl)
                out += '\n';
        }
        if (!has_nl)
            break;
        pos = nl + 1;
    }
    if (!replaced)
    {
        if (!out.empty() && out.back() != '\n')
            out += '\n';
        out += key;
        out += '=';
        out += v.str();
        out += '\n';
    }
    if (!has && out.empty())
        out = key + "=" + v.str() + "\n";
    if (!x0::write_text(path, out, true))
    {
        err = "write failed, win32=" + std::to_string(x0::last_io_error());
        return false;
    }
    return true;
}

bool remove_flag_line(const std::string &key, std::string &err)
{
    const std::wstring path = x0::bridge_file(L"flags.txt");
    std::string text;
    if (!x0::read_text(path, text))
    {
        int rerr = x0::last_io_error();
        if (rerr == 0 || rerr == ERROR_FILE_NOT_FOUND || rerr == ERROR_PATH_NOT_FOUND)
            return true;
        err = "read failed, win32=" + std::to_string(rerr);
        return false;
    }
    std::string out;
    bool removed = false;
    size_t pos = 0;
    while (pos < text.size())
    {
        const size_t nl = text.find('\n', pos);
        const bool has_nl = nl != std::string::npos;
        std::string line = text.substr(pos, has_nl ? nl - pos : std::string::npos);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line_key(line) == key)
        {
            removed = true;
        }
        else
        {
            out += line;
            if (has_nl)
                out += '\n';
        }
        if (!has_nl)
            break;
        pos = nl + 1;
    }
    if (!removed)
        return true;
    if (!x0::write_text(path, out, true))
    {
        err = "write failed, win32=" + std::to_string(x0::last_io_error());
        return false;
    }
    return true;
}

bool valid_peer_addr(const std::string &s)
{
    if (s.empty() || s.size() > 128)
        return false;
    for (unsigned char c : s)
        if (!(std::isalnum(c) || c == '.' || c == '-' || c == '_' || c == ':'))
            return false;
    return true;
}

std::string format_peer_list(const std::vector<std::string> &ps)
{
    if (ps.empty())
        return "NOLA peers: none configured (add with: nola peers add <addr>)";
    std::string out;
    for (size_t i = 0; i < ps.size(); ++i)
    {
        if (i)
            out += '\n';
        out += "[" + std::to_string(i + 1) + "]: " + ps[i];
    }
    return out;
}

std::string join_peers_csv(const std::vector<std::string> &ps)
{
    std::string csv;
    for (size_t i = 0; i < ps.size(); ++i)
    {
        if (i)
            csv += ',';
        csv += ps[i];
    }
    return csv;
}

constexpr size_t kDbgDcMax = 512;
constexpr size_t kDbgDaMax = 480;
constexpr double kDbgPubSecs = 2.5;
constexpr double kDbgTimeoutSecs = 5.0;

bool read_tarray_num(const x0::Ref &obj, const char *propName, int32_t &outNum)
{
    int64_t off = x0::prop_off(obj, propName);
    if (off < 0)
        return false;
    uint64_t addr = obj.address();
    if (addr < 0x10000)
        return false;
    struct RawArr
    {
        uint64_t data;
        int32_t num;
        int32_t max;
    } arr{};
    if (!rd_seh(reinterpret_cast<const void *>(addr + (uint64_t)off), &arr, sizeof arr))
        return false;
    if (arr.num < 0 || arr.num > arr.max || arr.max > 1000000)
        return false;
    if (arr.num > 0 && arr.data < 0x10000)
        return false;
    outNum = arr.num;
    return true;
}

x0::Ref local_pawn_ref()
{
    x0::Ref pc = x0::first_of(L"PC");
    if (!pc)
        pc = x0::first_of(L"PlayerController");
    x0::Ref pw;
    if (pc && x0::prop<x0::Ref>(pc, "Pawn", pw) && pw.valid())
        return pw;
    pw = x0::first_of(L"BP_Stalker2Character_C");
    return pw.valid() ? pw : x0::Ref{};
}

using s2m::pct_decode;
using s2m::pct_encode;

bool parse_u32_strict(std::string_view s, uint32_t &out)
{
    if (s.empty() || s.size() > 10)
        return false;
    uint64_t acc = 0;
    for (char c : s)
    {
        if (c < '0' || c > '9')
            return false;
        acc = acc * 10u + (uint64_t)(c - '0');
        if (acc > 0xFFFFFFFFull)
            return false;
    }
    out = (uint32_t)acc;
    return true;
}

bool parse_double_strict(std::string_view s, double &out)
{
    if (s.empty() || s.size() > 64)
        return false;
    if (std::isspace((unsigned char)s.front()) || std::isspace((unsigned char)s.back()))
        return false;
    std::string tmp(s);
    char *end = nullptr;
    double v = std::strtod(tmp.c_str(), &end);
    if (!end || end != tmp.c_str() + tmp.size())
        return false;
    out = v;
    return true;
}

struct DbgCliState
{
    uint32_t seq = 0;
    bool pending = false;
    uint32_t pendingSeq = 0;
    double sentAt = 0.0;
    double sendUntil = 0.0;
    double timeoutAt = 0.0;
    std::string payload;
};

struct DbgHostSlot
{
    std::string peerId;
    uint32_t lastSeq = 0;
    std::string ackPayload;
    double ackUntil = 0.0;
};

DbgCliState g_dbgCli;
DbgHostSlot g_dbgHost[x0::kMaxClients];

void dbg_reset()
{
    g_dbgCli.pending = false;
    g_dbgCli.pendingSeq = 0;
    g_dbgCli.sentAt = 0.0;
    g_dbgCli.sendUntil = 0.0;
    g_dbgCli.timeoutAt = 0.0;
    g_dbgCli.payload.clear();
    for (auto &slot : g_dbgHost)
        slot = DbgHostSlot{};
}

std::string dbg_client_out()
{
    if (!x0::is_client() || !g_dbgCli.pending || g_dbgCli.payload.empty())
        return {};
    if (x0::now() > g_dbgCli.sendUntil)
        return {};
    return g_dbgCli.payload;
}

std::string dbg_host_out(int v)
{
    if (!x0::is_host() || v < 0 || v >= x0::kMaxClients)
        return {};
    const DbgHostSlot &slot = g_dbgHost[v];
    if (slot.ackPayload.empty() || x0::now() > slot.ackUntil)
        return {};
    const x0::Peer &p = x0::peer(v);
    if (p.loopback || !p.live || p.state != x0::Peer::up || p.id.empty() || p.id != slot.peerId)
        return {};
    return slot.ackPayload;
}

void dbg_client_rx(std::string_view val)
{
    if (!x0::is_client() || val.empty() || val.size() > kDbgDaMax - 4)
        return;
    const size_t p1 = val.find('|');
    if (p1 == std::string_view::npos)
        return;
    const size_t p2 = val.find('|', p1 + 1);
    if (p2 == std::string_view::npos)
        return;
    uint32_t seq = 0;
    if (!parse_u32_strict(val.substr(0, p1), seq) || seq == 0)
        return;
    const std::string_view status = val.substr(p1 + 1, p2 - p1 - 1);
    if (status != "ok" && status != "err")
        return;
    if (!g_dbgCli.pending || seq != g_dbgCli.pendingSeq)
        return;
    const std::string msg = pct_decode(val.substr(p2 + 1));
    const double dt = x0::now() - g_dbgCli.sentAt;
    g_dbgCli.pending = false;
    g_dbgCli.sendUntil = 0.0;
    g_dbgCli.timeoutAt = 0.0;
    g_dbgCli.payload.clear();
    x0::logf("console.dbg_ack seq=%u ok=%d rtt_s=%.2f msg=%s", seq, status == "ok" ? 1 : 0, dt, lf_q(msg).c_str());
}

void dbg_host_rx(int v, std::string_view val)
{
    if (v < 0 || v >= x0::kMaxClients)
        return;
    const x0::Peer &p = x0::peer(v);
    if (!x0::is_host() || p.loopback || !p.live || p.state != x0::Peer::up || p.id.empty())
        return;
    if (val.empty() || val.size() > kDbgDcMax - 4)
        return;

    DbgHostSlot &slot = g_dbgHost[v];
    if (slot.peerId != p.id)
    {
        slot = DbgHostSlot{};
        slot.peerId = p.id;
    }

    const size_t p1 = val.find('|');
    if (p1 == std::string_view::npos)
        return;
    const size_t p2 = val.find('|', p1 + 1);
    if (p2 == std::string_view::npos)
        return;
    uint32_t seq = 0;
    if (!parse_u32_strict(val.substr(0, p1), seq) || seq == 0)
        return;

    const double now = x0::now();
    if (seq < slot.lastSeq)
        return;
    if (seq == slot.lastSeq)
    {
        if (!slot.ackPayload.empty() && now > slot.ackUntil)
        {
            slot.ackUntil = now + kDbgPubSecs;
            x0::io_urgent("dbg_ack");
        }
        return;
    }

    slot.lastSeq = seq;
    auto reply_da = [&](bool ok, std::string_view msg) {
        std::string prefix = std::to_string(seq) + (ok ? "|ok|" : "|err|");
        const size_t overhead = 4 + prefix.size(); // "#DA:" + prefix
        const size_t maxMsg = kDbgDaMax > overhead ? (kDbgDaMax - overhead) : 0;
        slot.ackPayload = prefix + pct_encode(msg, maxMsg);
        slot.ackUntil = x0::now() + kDbgPubSecs;
        x0::io_urgent("dbg_ack");
    };

    const std::string_view op = val.substr(p1 + 1, p2 - p1 - 1);
    const std::string_view args = val.substr(p2 + 1);
    if (op != "TP")
    {
        x0::logf(x0::LogLevel::Warn, "console.dbg_rx ok=0 why=unknown_op view=%d peer=%s seq=%u op=%s", v,
                 lf_q(p.id).c_str(), seq, lf_q(op).c_str());
        reply_da(false, "unknown_op");
        return;
    }

    auto f = x0::split(args, ',', true);
    double x = 0.0, y = 0.0, z = 0.0, yaw = 0.0;
    if (f.size() != 4 || !parse_double_strict(f[0], x) || !parse_double_strict(f[1], y) ||
        !parse_double_strict(f[2], z) || !parse_double_strict(f[3], yaw))
    {
        x0::logf(x0::LogLevel::Warn, "console.dbg_rx ok=0 why=bad_args view=%d peer=%s seq=%u op=tp", v,
                 lf_q(p.id).c_str(), seq);
        reply_da(false, "bad_args");
        return;
    }

    x0::logf("console.dbg_rx act=tp view=%d peer=%s seq=%u x=%.0f y=%.0f z=%.0f yaw=%.0f", v, lf_q(p.id).c_str(), seq,
             x, y, z, yaw);

    if (x0::fi("tphost", 0) != 1)
    {
        x0::logf("console.dbg_tp ok=0 why=disabled_by_tphost seq=%u", seq);
        reply_da(false, "disabled_by_tphost");
        return;
    }
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(yaw))
    {
        x0::logf("console.dbg_tp ok=0 why=non_finite_coords seq=%u", seq);
        reply_da(false, "non_finite_coords");
        return;
    }
    if (!x0::in_world(x, y, z))
    {
        x0::logf("console.dbg_tp ok=0 why=out_of_world_bounds seq=%u", seq);
        reply_da(false, "out_of_world_bounds");
        return;
    }
    if (s2m_lshold_busy())
    {
        x0::logf("console.dbg_tp ok=0 why=lshold_busy seq=%u", seq);
        reply_da(false, "lshold_busy");
        return;
    }
    const std::string ftl = s2m_travel_ft_lock();
    if (!ftl.empty())
    {
        x0::logf("console.dbg_tp ok=0 why=ft_lock seq=%u lock=%s", seq, lf_q(ftl).c_str());
        reply_da(false, "ft_lock:" + ftl);
        return;
    }
    x0::Ref pw = local_pawn_ref();
    if (!pw.valid())
    {
        x0::logf("console.dbg_tp ok=0 why=no_host_pawn seq=%u", seq);
        reply_da(false, "no_host_pawn");
        return;
    }
    if (x0::call_b(pw, L"IsSleeping", false))
    {
        x0::logf("console.dbg_tp ok=0 why=host_sleeping seq=%u", seq);
        reply_da(false, "host_sleeping");
        return;
    }
    x0::Vec3 oldPos{};
    if (!x0::call_v(pw, L"K2_GetActorLocation", oldPos))
    {
        x0::logf("console.dbg_tp ok=0 why=host_pos_failed seq=%u", seq);
        reply_da(false, "host_pos_failed");
        return;
    }

    const double dx = x - oldPos.x, dy = y - oldPos.y, dz = z - oldPos.z;
    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    const bool longDist = dist > 20000.0;
    if (longDist && !(x0::port(x0::Mod::travel) && x0::fi("tpfloor", 0) == 1 && s2m_travel_ready()))
    {
        x0::logf("console.dbg_tp ok=0 why=long_dist_disabled seq=%u dist_cm=%.0f", seq, dist);
        reply_da(false, "tpfloor/travel disabled for dist>200m");
        return;
    }

    s2m_travel_suppress_ft(10.0);
    x0::Ref cm;
    if (x0::prop<x0::Ref>(pw, "CharacterMovement", cm) && cm.valid())
        x0::call0(cm, L"StopMovementImmediately");

    bool ok = false;
    const char *method = longDist ? "pull_now" : "K2_TeleportTo";
    if (longDist)
    {
        ok = s2m_travel_pull_now(x, y, z, yaw, "nola dbgrem tphosttome");
    }
    else
    {
        x0::Call c(pw, L"K2_TeleportTo");
        c.v(L"DestLocation", x0::Vec3{x, y, z + 60.0}).r(L"DestRotation", x0::Rot{0.0, yaw, 0.0});
        ok = c.run() && c.rb();
    }

    x0::Vec3 newPos = oldPos;
    x0::call_v(pw, L"K2_GetActorLocation", newPos);
    x0::logf(
        "console.dbg_tp ok=%d method=%s seq=%u dist_cm=%.0f old=%.0f,%.0f,%.0f dst=%.0f,%.0f,%.0f new=%.0f,%.0f,%.0f",
        ok ? 1 : 0, method, seq, dist, oldPos.x, oldPos.y, oldPos.z, x, y, z, newPos.x, newPos.y, newPos.z);

    char msg[240];
    std::snprintf(msg, sizeof msg, "method=%s dist=%.0fm pos=%.0f,%.0f,%.0f", method, dist / 100.0, newPos.x, newPos.y,
                  newPos.z);
    reply_da(ok, msg);
}

void dbg_tick()
{
    if (!x0::is_client())
        return;
    if (g_dbgCli.pending && x0::now() >= g_dbgCli.timeoutAt)
    {
        x0::logf(x0::LogLevel::Warn, "console.dbg_timeout seq=%u wait_s=%.1f", g_dbgCli.pendingSeq, kDbgTimeoutSecs);
        g_dbgCli.pending = false;
        g_dbgCli.sendUntil = 0.0;
        g_dbgCli.timeoutAt = 0.0;
        g_dbgCli.payload.clear();
    }
}
} // namespace

std::string config_command(std::string_view full)
{
    auto a = words(full);
    const size_t base = (a.size() >= 2 && (lower(a[1]) == "config" || lower(a[1]) == "cfg")) ? 2 : 1;
    const std::string sub = a.size() > base ? lower(a[base]) : "";
    auto &F = x0::in::flags();
    const std::string file = cfg_path();
    if (sub.empty() || sub == "help" || sub == "config" || sub == "cfg")
    {
        return nola_help("config");
    }
    if (sub == "file")
    {
        return "NOLA config file:\n  " + file;
    }
    if (sub == "cli")
    {
        return "NOLA config startup-only options:\n"
               "  -saveddirsuffix=<name>  use the Saved_<name> folder (restart required)\n"
               "  +connect_lobby=<id>     Steam lobby join (restart required)\n"
               "These are read from the process command line and cannot be changed live.";
    }
    if (sub == "reload")
    {
        x0::in::flags_poll(x0::now(), true);
        return "NOLA config:\n  reloaded: " + file;
    }
    if (sub == "list")
    {
        const std::string arg = a.size() > base + 1 ? lower(a[base + 1]) : "";
        if (arg == "changed")
            return config_command("nola config diff");
        const bool showAll = (arg == "all");
        const bool userOnly = arg.empty();
        const std::string prefix = (showAll || userOnly) ? "" : arg;
        std::vector<std::string> rows;
        {
            std::lock_guard<std::recursive_mutex> flk(x0::in::g_flags_mu);
            for (auto &[k, e] : F.m)
            {
                if (userOnly && e.scope != "user")
                    continue;
                if (!prefix.empty() && k.rfind(prefix, 0) != 0)
                    continue;
                rows.push_back("  " + k + "=" + e.v.str() + (e.hc ? " [host-controlled]" : ""));
            }
        }
        std::sort(rows.begin(), rows.end());
        std::string out = userOnly ? "NOLA config (user options):\n" : "NOLA config:\n";
        if (rows.empty())
            out += "  no matching options\n";
        else
            for (auto &r : rows)
            {
                out += r;
                out += '\n';
            }
        if (userOnly)
            out += "  (use 'nola config list all' or 'nola config list <prefix>' to see all options)\n";
        out += "  file: " + file;
        return out;
    }
    if (sub == "diff")
    {
        std::vector<std::string> rows;
        {
            std::lock_guard<std::recursive_mutex> flk(x0::in::g_flags_mu);
            for (auto &[k, e] : F.m)
            {
                const bool adopted = F.ad.count(k) != 0 || s2m_session_hc_adopted(k.c_str());
                const bool changed = e.has_def && e.v != e.def;
                if (!changed && !adopted)
                    continue;
                const std::string def = e.has_def ? e.def.str() : "-";
                rows.push_back("  " + k + "=" + e.v.str() + " (def=" + def + (adopted ? ", hostcfg" : "") + ")" +
                               (e.hc ? " [host-controlled]" : ""));
            }
        }
        std::sort(rows.begin(), rows.end());
        if (rows.empty())
            return "NOLA config diff: all options match defaults";
        std::string out = "NOLA config diff (" + std::to_string(rows.size()) + "):";
        const size_t lim = std::min<size_t>(rows.size(), 12);
        for (size_t i = 0; i < lim; ++i)
            out += "\n" + rows[i];
        if (rows.size() > lim)
            out += "\n  ... (" + std::to_string(rows.size() - lim) + " more)";
        return out;
    }
    if (sub == "reset" || sub == "unset")
    {
        if (a.size() <= base + 1)
            return "NOLA config:\n  usage: nola config reset <key>";
        const std::string key = lower(a[base + 1]);
        bool hostCtl = false;
        {
            std::lock_guard<std::recursive_mutex> flk(x0::in::g_flags_mu);
            auto hit = F.m.find(key);
            if (hit == F.m.end())
                return "NOLA config:\n  key: " + key + "\n  error: unknown option";
            hostCtl = hit->second.hc;
        }
        if (x0::in::dev_locked(key))
            return "NOLA config:\n  key: " + key + "\n  error: dev-locked in this build";
        const x0::Val before = x0::flag(key);
        x0::freset(key, "console");
        const x0::Val after = x0::flag(key);
        bool adopted = s2m_session_hc_adopted(key.c_str());
        {
            std::lock_guard<std::recursive_mutex> flk(x0::in::g_flags_mu);
            adopted = F.ad.count(key) != 0 || adopted;
        }
        std::string err;
        const bool rmOk = remove_flag_line(key, err);
        std::string out = "NOLA config:\n  key: " + key + "\n  previous: " + before.str() +
                          "\n  effective: " + after.str() +
                          (rmOk ? ("\n  saved: removed from " + file) : ("\n  save error: " + err));
        if (adopted)
            out += "\n  note: hostcfg currently overrides this option";
        if (hostCtl && x0::is_client())
            out += "\n  [host-controlled] the host's value replaces this one while connected";
        return out;
    }
    if (sub == "get")
    {
        if (a.size() <= base + 1)
            return "NOLA config:\n  usage: nola config get <key>";
        const std::string key = lower(a[base + 1]);
        std::string valStr, defStr;
        bool hc = false;
        bool adopted = s2m_session_hc_adopted(key.c_str());
        {
            std::lock_guard<std::recursive_mutex> flk(x0::in::g_flags_mu);
            auto it = F.m.find(key);
            if (it == F.m.end())
                return "NOLA config:\n  key: " + key + "\n  error: unknown option";
            const auto &e = it->second;
            adopted = F.ad.count(key) != 0 || adopted;
            defStr = e.has_def ? e.def.str() : "-";
            valStr = e.v.str();
            hc = e.hc;
        }
        std::string out = "NOLA config:\n  key: " + key + "\n  value: " + valStr + (hc ? " [host-controlled]" : "") +
                          "\n  default: " + defStr +
                          "\n  writable: " + (x0::in::dev_locked(key) ? "no (dev-locked)" : "yes") +
                          "\n  adopted: " + (adopted ? "yes" : "no") + "\n  file: " + file;
        return out;
    }
    if (sub == "set")
    {
        if (a.size() <= base + 2)
            return "NOLA config:\n  usage: nola config set <key> <value>";
        const std::string key = lower(a[base + 1]);
        std::string raw;
        for (size_t i = base + 2; i < a.size(); ++i)
        {
            if (!raw.empty())
                raw += ' ';
            raw += a[i];
        }
        bool safe = !raw.empty();
        for (unsigned char c : raw)
            if (!(std::isalnum(c) || c == '_' || c == '.' || c == '-' || c == ',' || c == ':'))
                safe = false;
        if (!safe)
            return "NOLA config:\n  key: " + key +
                   "\n  error: value contains characters flags.txt cannot store (letters, digits, _ . - , :)";
        x0::Val::Kind expectKind = x0::Val::nil;
        bool hostCtl = false;
        {
            std::lock_guard<std::recursive_mutex> flk(x0::in::g_flags_mu);
            auto it = F.m.find(key);
            if (it == F.m.end())
            {
                std::string out = "NOLA config:\n  key: " + key + "\n  error: unknown option";
                if (key == "saveddirsuffix" || key == "-saveddirsuffix" || key == "connect_lobby" ||
                    key == "+connect_lobby")
                    out += "\n  note: startup-only option; use nola config cli";
                return out;
            }
            expectKind = it->second.has_def ? it->second.def.k : it->second.v.k;
            hostCtl = it->second.hc;
        }
        if (x0::in::dev_locked(key))
            return "NOLA config:\n  key: " + key + "\n  error: dev-locked in this build";
        if (key == "difficulty")
        {
            if (x0::is_client())
                return "NOLA config:\n  key: difficulty\n  error: host controls difficulty; clients adopt the host "
                       "value via hostcfg";
            std::string d = lower(raw);
            if (d == "easy")
                raw = "Easy";
            else if (d == "normal" || d == "medium")
                raw = "Medium";
            else if (d == "hard")
                raw = "Hard";
            else if (d == "stalker" || d == "master")
                raw = "Stalker";
            else
                return "NOLA config:\n  key: difficulty\n  error: use Easy|Normal|Hard|Stalker";
        }
        x0::Val v;
        if (expectKind == x0::Val::s)
        {
            v = x0::Val::S(raw);
        }
        else if (expectKind == x0::Val::i || expectKind == x0::Val::f)
        {
            if (!x0::in::lua_tonumber(raw, v))
                return "NOLA config:\n  key: " + key + "\n  error: expected a number for this option";
        }
        else if (!x0::in::lua_tonumber(raw, v))
        {
            v = x0::Val::S(raw);
        }
        const x0::Val before = x0::flag(key);
        x0::fset(key, v, "console");
        const x0::Val after = x0::flag(key);
        bool adopted = s2m_session_hc_adopted(key.c_str());
        {
            std::lock_guard<std::recursive_mutex> flk(x0::in::g_flags_mu);
            adopted = F.ad.count(key) != 0 || adopted;
        }
        std::string err, out = "NOLA config:\n  key: " + key + "\n  previous: " + before.str() +
                               "\n  requested: " + v.str() + "\n  effective: " + after.str();
        if (persist_flag(key, v, err))
            out += "\n  saved: " + file;
        else
            out += "\n  save error: " + err;
        if (adopted)
            out += "\n  note: hostcfg currently overrides this option";
        if (hostCtl && x0::is_client())
            out += "\n  [host-controlled] the host's value replaces this one while connected";
        const std::string reqLog = x0::redact_flag_val(key, v.str());
        const std::string effLog = x0::redact_flag_val(key, after.str());
        nola::diag::note("C6|cfg|set|" + key, "requested=" + reqLog, x0::now(), [&] {
            return "console.cfg_set key=" + key + " req=" + lf_q(reqLog) + " eff=" + lf_q(effLog) +
                   " adopted=" + (adopted ? "1" : "0");
        });
        return out;
    }
    return "NOLA config:\n  unknown action '" + sub + "'\n" + nola_help("config");
}

namespace
{
struct PeerRowEntry
{
    int index = 0;
    std::string transport; // "steam" | "eos" | "ip"
    std::string name;
    std::string id; // SteamID64, PUID, or IP[:port]
    std::string status;
    std::string source;
    uint64_t steam_id = 0;
    uint64_t steam_lobby = 0;
    std::string eos_code;
};

struct SavedIdAlias
{
    std::string id;
    std::string alias;
};

std::mutex g_peerTblMu;
std::vector<PeerRowEntry> g_lastPeerTable;
std::string g_lastJoinTransport;
std::string g_lastJoinTarget;
std::atomic<uint64_t> g_reconnectGen{0};

SessionDecision probe_session_state(uint64_t *steamLobbyOut = nullptr)
{
    const x0::CoopMode cm = x0::coop_mode();
    const uint64_t steamLobby = s2r::steam_lobby_id();
    if (steamLobbyOut)
        *steamLobbyOut = steamLobby;
    SessionProbe sp;
    sp.coop_mode = (cm == x0::CoopMode::host) ? 1 : (cm == x0::CoopMode::join ? 2 : 0);
    sp.x0_session_mode = s2r::x0_session_mode();
    sp.steam_hosting = s2r::steam_is_hosting();
    sp.eos_hosting = s2r::eos_hosting();
    sp.has_steam_lobby = (steamLobby != 0);
    sp.raw_ip_live = (x0::fi("joinmenu", 1) == 0 && s2r::x0_active());
    sp.boot_host = x0::is_host();
    sp.boot_client = x0::is_client();
    return classify_session(sp);
}

bool is_reserved_peer_kw(std::string_view low)
{
    static const char *const kKw[] = {
        "status", "remove", "rm",   "del",   "delete", "invite",  "clear",     "list",
        "ls",     "scan",   "join", "add",   "code",   "id",      "eos",       "steam",
        "ip",     "all",    "host", "leave", "help",   "restart", "reconnect", "force",
    };
    for (const char *k : kKw)
        if (low == k)
            return true;
    return false;
}

bool is_all_digits(std::string_view s)
{
    if (s.empty())
        return false;
    for (unsigned char c : s)
        if (!std::isdigit(c))
            return false;
    return true;
}

bool is_steam_id64(std::string_view s)
{
    return s.size() == 17 && is_all_digits(s) && s[0] == '7';
}

std::vector<SavedIdAlias> parse_id_alias_csv(std::string_view raw)
{
    std::vector<SavedIdAlias> out;
    size_t i = 0;
    while (i < raw.size())
    {
        size_t comma = raw.find(',', i);
        if (comma == std::string_view::npos)
            comma = raw.size();
        std::string_view tok = raw.substr(i, comma - i);
        while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t'))
            tok.remove_prefix(1);
        while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t'))
            tok.remove_suffix(1);
        if (!tok.empty())
        {
            size_t colon = tok.find(':');
            if (colon != std::string_view::npos)
                out.push_back({std::string(tok.substr(0, colon)), std::string(tok.substr(colon + 1))});
            else
                out.push_back({std::string(tok), {}});
        }
        i = comma + 1;
    }
    return out;
}

std::string join_id_alias_csv(const std::vector<SavedIdAlias> &v)
{
    std::string out;
    for (const auto &e : v)
    {
        if (!out.empty())
            out.push_back(',');
        out += e.id;
        if (!e.alias.empty())
        {
            out.push_back(':');
            out += e.alias;
        }
    }
    return out;
}

bool valid_alias_text(std::string_view s)
{
    if (s.empty() || s.size() > 32)
        return false;
    if (is_reserved_peer_kw(lower(std::string(s))))
        return false;
    for (unsigned char c : s)
        if (!std::isalnum(c) && c != '_' && c != '-' && c != '.')
            return false;
    return true;
}

std::string sanitize_alias_text(std::string_view raw)
{
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 32));
    for (unsigned char c : raw)
    {
        if (out.size() >= 32)
            break;
        if (std::isalnum(c) || c == '_' || c == '-' || c == '.')
            out.push_back(static_cast<char>(c));
        else if (std::isspace(c) && !out.empty() && out.back() != '_')
            out.push_back('_');
    }
    while (!out.empty() && out.back() == '_')
        out.pop_back();
    if (!valid_alias_text(out))
        return {};
    return out;
}

bool copy_clip_text(std::string_view u8)
{
    std::wstring w = x0::in::u2w(u8);
    if (w.empty() || !OpenClipboard(nullptr))
        return false;
    EmptyClipboard();
    size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hg)
    {
        CloseClipboard();
        return false;
    }
    void *p = GlobalLock(hg);
    if (!p)
    {
        GlobalFree(hg);
        CloseClipboard();
        return false;
    }
    std::memcpy(p, w.c_str(), bytes);
    GlobalUnlock(hg);
    SetClipboardData(CF_UNICODETEXT, hg);
    CloseClipboard();
    return true;
}
} // namespace

std::string peers_command(const std::vector<std::string> &parts)
{
    auto format_connected_peers = []() -> std::string {
        int n = x0::hub() ? x0::views() : 1;
        std::string out;
        for (int v = 0; v < n; ++v)
        {
            const x0::Peer &p = x0::peer(v);
            const x0::Snap &s = x0::remote(v);
            if (p.state == x0::Peer::none && !s.ok)
                continue;
            int pid = x0::view_pid(v);
            if (pid < 0)
                pid = p.pid;
            const char *st = p.state == x0::Peer::up ? "up" : (p.state == x0::Peer::silent ? "silent" : "none");
            const std::string role = p.role.empty() ? (pid == 0 ? "host" : "client") : p.role;
            const std::string pnm = s2m_session::peer_name(v);
            char b[280];
            std::snprintf(b, sizeof b, "\n  connected: pid=%d view=%d role=%s name=%s state=%s sid=%s", pid, v,
                          role.c_str(), pnm.empty() ? "-" : lf_q(pnm).c_str(), st, p.sid.empty() ? "-" : p.sid.c_str());
            out += b;
        }
        return out;
    };

    auto save_flag_list = [&](const char *key, const std::string &csv, std::string &errOut) -> bool {
        x0::fset(key, x0::Val::S(csv), "console");
        return csv.empty() ? remove_flag_line(key, errOut) : persist_flag(key, x0::Val::S(csv), errOut);
    };

    auto build_rows = [&](std::string_view scope) -> std::vector<PeerRowEntry> {
        std::vector<PeerRowEntry> rows;
        const bool wantSteam = scope.empty() || scope == "all" || scope == "steam";
        const bool wantEos = scope.empty() || scope == "all" || scope == "eos";
        const bool wantIp = scope.empty() || scope == "all" || scope == "ip";

        if (wantSteam)
        {
            auto savedSteam = parse_id_alias_csv(x0::fs("steampeers", ""));
            auto snaps = s2r::steam_friend_snaps();
            auto find_snap = [&](uint64_t sid) -> const s2r::FriendSnap * {
                for (const auto &fs : snaps)
                    if (fs.id == sid)
                        return &fs;
                return nullptr;
            };
            auto steam_status_of = [](const s2r::FriendSnap &fs) -> std::string {
                if (fs.lobby && fs.is_nola)
                    return "HOSTING (" + std::to_string(fs.members) + "/" + std::to_string(fs.max_members) + ")";
                if (fs.in_this_game)
                    return "in STALKER 2 (solo)";
                if (fs.persona_state == 0)
                    return "offline";
                return "online";
            };
            std::vector<uint64_t> seenSteam;
            for (const auto &sp : savedSteam)
            {
                uint64_t sid = std::strtoull(sp.id.c_str(), nullptr, 10);
                seenSteam.push_back(sid);
                const s2r::FriendSnap *fs = find_snap(sid);
                PeerRowEntry row;
                row.transport = "steam";
                row.id = sp.id;
                row.steam_id = sid;
                row.name = !sp.alias.empty() ? sp.alias : (fs && !fs->name.empty() ? fs->name : sp.id);
                row.status = fs ? steam_status_of(*fs) : "saved";
                row.steam_lobby = fs ? fs->lobby : 0;
                row.source = fs ? "friend+pinned" : "saved";
                rows.push_back(std::move(row));
            }
            for (const auto &fs : snaps)
            {
                if (std::find(seenSteam.begin(), seenSteam.end(), fs.id) != seenSteam.end())
                    continue;
                if (!fs.in_this_game && fs.persona_state == 0)
                    continue;
                PeerRowEntry row;
                row.transport = "steam";
                row.id = std::to_string(static_cast<unsigned long long>(fs.id));
                row.steam_id = fs.id;
                row.name = !fs.nick.empty() ? fs.nick : (!fs.name.empty() ? fs.name : row.id);
                row.status = steam_status_of(fs);
                row.steam_lobby = fs.lobby;
                row.source = "friend";
                rows.push_back(std::move(row));
            }
        }

        if (wantEos)
        {
            auto savedEos = parse_id_alias_csv(x0::fs("eospeers", ""));
            auto snaps = s2r::eos_peer_snaps();
            const bool pending = s2r::eos_scan_pending();
            auto find_snap = [&](const std::string &puid) -> const s2r::EosPeerSnap * {
                for (const auto &es : snaps)
                    if (es.puid == puid)
                        return &es;
                return nullptr;
            };
            std::vector<std::string> seenEos;
            for (const auto &ep : savedEos)
            {
                std::string norm;
                s2r::eos_looks_like_puid(ep.id, &norm);
                std::string key = norm.empty() ? ep.id : norm;
                seenEos.push_back(key);
                const s2r::EosPeerSnap *es = find_snap(key);
                PeerRowEntry row;
                row.transport = "eos";
                row.id = key;
                row.name =
                    !ep.alias.empty() ? ep.alias : (es && !es->host_name.empty() ? es->host_name : key.substr(0, 8));
                if (es && es->in_lobby)
                {
                    row.status = "HOSTING \"" + es->host_name + "\" (" + std::to_string(es->members) + "/" +
                                 std::to_string(es->max_members) +
                                 (es->join_code.empty() ? ")" : (", code " + es->join_code + ")"));
                    row.eos_code = es->join_code;
                }
                else if (pending && !es)
                    row.status = "scanning...";
                else if (es)
                    row.status = "offline / solo";
                else
                    row.status = "saved (run nola peer scan)";
                row.source = "saved";
                rows.push_back(std::move(row));
            }
            for (const auto &es : snaps)
            {
                if (!es.in_lobby || std::find(seenEos.begin(), seenEos.end(), es.puid) != seenEos.end())
                    continue;
                PeerRowEntry row;
                row.transport = "eos";
                row.id = es.puid;
                row.name = !es.host_name.empty() ? es.host_name : es.join_code;
                row.eos_code = es.join_code;
                row.status = "HOSTING \"" + es.host_name + "\" (" + std::to_string(es.members) + "/" +
                             std::to_string(es.max_members) +
                             (es.join_code.empty() ? ")" : (", code " + es.join_code + ")"));
                row.source = "probe";
                rows.push_back(std::move(row));
            }
        }

        if (wantIp)
        {
            std::vector<std::string> ips = nola::peers(x0::fs("netpeer", ""));
            auto lanSnaps = s2m_menu::ip_scan_snaps();
            auto find_lan = [&](const std::string &ip) -> const s2r::disc::Host * {
                for (const auto &h : lanSnaps)
                {
                    if (h.addr() == ip || (ip.find(':') == std::string::npos && h.ip == ip))
                        return &h;
                }
                return nullptr;
            };
            std::vector<std::string> seenAddr;
            for (const auto &ip : ips)
            {
                const s2r::disc::Host *lh = find_lan(ip);
                PeerRowEntry row;
                row.transport = "ip";
                row.id = lh ? lh->addr() : ip;
                row.name = lh && !lh->name.empty() ? lh->name : ip;
                if (lh)
                {
                    row.status = "HOSTING \"" + lh->name + "\" (" + std::to_string(lh->n) + "/" +
                                 std::to_string(lh->max) + ", " + std::to_string(static_cast<int>(lh->ms)) + "ms)";
                    row.source = "saved+lan";
                    seenAddr.push_back(lh->addr());
                }
                else
                {
                    row.status = "direct";
                    row.source = "saved";
                }
                rows.push_back(std::move(row));
            }
            for (const auto &lh : lanSnaps)
            {
                const std::string addr = lh.addr();
                if (std::find(seenAddr.begin(), seenAddr.end(), addr) != seenAddr.end())
                    continue;
                PeerRowEntry row;
                row.transport = "ip";
                row.name = !lh.name.empty() ? lh.name : lh.ip;
                row.id = addr;
                row.status = "HOSTING \"" + lh.name + "\" (" + std::to_string(lh.n) + "/" + std::to_string(lh.max) +
                             ", " + std::to_string(static_cast<int>(lh.ms)) + "ms)";
                row.source = "lan";
                rows.push_back(std::move(row));
            }
        }

        for (size_t i = 0; i < rows.size(); ++i)
            rows[i].index = static_cast<int>(i + 1);
        return rows;
    };

    auto render_rows = [&](const std::vector<PeerRowEntry> &rows, std::string_view scope) -> std::string {
        {
            std::lock_guard<std::mutex> g(g_peerTblMu);
            g_lastPeerTable = rows;
        }
        uint64_t sid = s2r::steam_self_id();
        std::string ep = s2r::eos_puid();
        std::string ecode = s2r::eos_join_code();
        std::string hdr = "NOLA peers (self:";
        if (sid)
            hdr += " steam=" + std::to_string(static_cast<unsigned long long>(sid));
        if (!ep.empty())
            hdr += " eos=" + ep;
        if (!ecode.empty())
            hdr += " eos_code=" + ecode;
        if (!sid && ep.empty())
            hdr += " ip=" + x0::fs("netpeer", "");
        hdr += "):";
        if (rows.empty())
        {
            std::string sc = scope.empty() ? "all" : std::string(scope);
            return hdr + "\n  (none for scope=" + sc + ")" + format_connected_peers();
        }
        std::string out = hdr;
        for (const auto &r : rows)
        {
            out += '\n';
            out += format_peer_row(r.index, r.transport, r.name, r.id, r.status, r.source);
        }
        out += format_connected_peers();
        return out;
    };

    // Parse optional transport prefix: `nola peer <eos|steam|ip> <action...>`
    std::string scope;
    size_t idxArg = 2;
    if (idxArg < parts.size())
    {
        std::string first = lower(parts[idxArg]);
        if (first == "eos" || first == "steam" || first == "ip")
        {
            scope = first;
            ++idxArg;
        }
    }

    std::string act = idxArg < parts.size() ? lower(parts[idxArg]) : "list";
    // Support `nola peer eos <code|puid>` shorthand
    std::string codeTmp, puidTmp;
    if (!scope.empty() && act != "list" && act != "ls" && act != "scan" && act != "join" && act != "add" &&
        act != "remove" && act != "rm" && act != "del" && act != "delete" && act != "clear" && act != "invite" &&
        act != "code" && act != "id" && act != "host" && act != "leave" && act != "status" && act != "restart" &&
        act != "reconnect" && act != "help")
    {
        if (scope == "eos" && (s2r::eos_looks_like_join_code(parts[idxArg], &codeTmp) ||
                               s2r::eos_looks_like_puid(parts[idxArg], &puidTmp)))
        {
            if (s2r::eos_join_code_or_puid(parts[idxArg]))
            {
                std::lock_guard<std::mutex> g(g_peerTblMu);
                g_lastJoinTransport = "eos";
                g_lastJoinTarget = parts[idxArg];
                return "NOLA peer: joining eos " + parts[idxArg];
            }
            return "NOLA peer: EOS not ready or invalid target";
        }
        if (scope == "steam" && is_steam_id64(parts[idxArg]))
        {
            act = "join";
            --idxArg; // so parts[idxArg + 1] points to target
        }
        if (scope == "ip")
        {
            act = "join";
            --idxArg;
        }
    }

    if (act == "help")
        return nola_help("peer");

    if (act == "list" || act == "ls")
    {
        if (idxArg + 1 < parts.size() && scope.empty())
        {
            std::string s2 = lower(parts[idxArg + 1]);
            if (s2 == "eos" || s2 == "steam" || s2 == "ip" || s2 == "all")
                scope = s2;
        }
        return render_rows(build_rows(scope), scope);
    }

    if (act == "status")
    {
        if (scope == "eos")
            return s2r::eos_status();
        if (scope == "steam")
            return s2r::steam_status();
        return s2m_menu::console("nola status");
    }

    if (act == "host")
    {
        if (scope == "eos")
        {
            s2r::Config c = s2r::x0_config();
            s2r::eos_host_open(c.maxclients + 1, c.maxclients > 1, c.listen);
            std::string code = s2r::eos_join_code();
            return code.empty() ? "NOLA peer: starting EOS host lobby..."
                                : ("NOLA peer: EOS hosting code=" + code + " puid=" + s2r::eos_puid());
        }
        return s2m_menu::console("nola host");
    }

    if (act == "leave")
    {
        if (scope == "eos")
        {
            s2r::eos_leave();
            return "NOLA peer: left EOS lobby";
        }
        return s2m_menu::console("nola off");
    }

    if (act == "scan")
    {
        std::string target = idxArg + 1 < parts.size() ? parts[idxArg + 1] : "";
        std::string tLow = lower(target);
        if (scope.empty() && (tLow == "eos" || tLow == "steam" || tLow == "ip" || tLow == "all"))
        {
            scope = tLow;
            target.clear();
        }
        std::string probedCode;
        if (s2r::eos_looks_like_join_code(target, &probedCode))
        {
            bool ok = s2r::eos_probe_code(probedCode);
            return ok ? ("NOLA peer scan started (eos code=" + probedCode +
                         "); run 'nola peer list' in ~1s to view results.")
                      : "NOLA peer scan: failed to start EOS probe (missing credentials?)";
        }
        const bool doSteam = scope.empty() || scope == "all" || scope == "steam";
        const bool doEos = scope.empty() || scope == "all" || scope == "eos";
        const bool doIp = scope.empty() || scope == "all" || scope == "ip";
        if (doSteam)
            s2r::steam_refresh_friends();
        if (doEos)
        {
            auto eosSaved = parse_id_alias_csv(x0::fs("eospeers", ""));
            std::vector<std::pair<std::string, std::string>> pairs;
            if (!target.empty() && s2r::eos_looks_like_puid(target, &puidTmp))
                pairs.emplace_back(puidTmp, "");
            for (const auto &sp : eosSaved)
                pairs.emplace_back(sp.id, sp.alias);
            if (!pairs.empty())
                s2r::eos_scan(pairs);
        }
        if (doIp)
            s2m_menu::console(target.empty() ? "nola scan" : ("nola scan " + target));
        return "NOLA peer scan started (" + (scope.empty() ? std::string("all") : scope) +
               "); run 'nola peer list' in ~1s to view results.";
    }

    if (act == "code")
    {
        bool copy = idxArg + 1 < parts.size() && lower(parts[idxArg + 1]) == "copy";
        if (!s2r::eos_hosting())
        {
            s2r::Config c = s2r::x0_config();
            s2r::eos_host_open(c.maxclients + 1, c.maxclients > 1, c.listen);
        }
        std::string code = s2r::eos_join_code();
        if (code.empty())
            return "NOLA peer code: starting EOS host lobby (check 'nola peer code' in ~1s or ensure eos.ini "
                   "credentials exist)";
        if (copy)
            copy_clip_text(code);
        return "NOLA eos code=" + code + (copy ? " (copied)" : "");
    }

    if (act == "id")
    {
        bool copy = false;
        std::string which = scope;
        for (size_t i = idxArg + 1; i < parts.size(); ++i)
        {
            std::string a = lower(parts[i]);
            if (a == "copy")
                copy = true;
            else if (a == "eos" || a == "steam")
                which = a;
        }
        uint64_t sid = s2r::steam_self_id();
        std::string ep = s2r::eos_puid();
        if (which == "eos" && ep.empty())
        {
            s2r::eos_ensure_started();
            ep = s2r::eos_puid();
        }
        std::string out = "NOLA id:";
        if (which != "eos")
            out += " steam=" + (sid ? std::to_string(static_cast<unsigned long long>(sid)) : "off");
        if (which != "steam")
            out += " eos=" + (ep.empty() ? "off" : ep);
        if (copy)
        {
            std::string cval =
                (which == "eos" || (!sid && !ep.empty())) ? ep : std::to_string(static_cast<unsigned long long>(sid));
            if (!cval.empty() && copy_clip_text(cval))
                out += " (copied)";
        }
        return out;
    }

    if (act == "invite")
    {
        std::string target = idxArg + 1 < parts.size() ? parts[idxArg + 1] : "";
        if (target.empty())
        {
            if (scope == "eos" || (!s2r::steam_is_hosting() && s2r::eos_hosting()))
            {
                s2r::eos_copy_code_toast();
                std::string c = s2r::eos_join_code();
                return c.empty() ? "NOLA peer invite: no active EOS lobby" : ("NOLA peer invite: copied EOS code " + c);
            }
            s2r::steam_invite();
            return "NOLA peer invite: overlay dialog queued";
        }
        uint64_t targetSid = 0;
        if (is_all_digits(target) && !is_steam_id64(target))
        {
            long long n = std::atoll(target.c_str());
            std::lock_guard<std::mutex> g(g_peerTblMu);
            if (n >= 1 && static_cast<size_t>(n) <= g_lastPeerTable.size())
                targetSid = g_lastPeerTable[static_cast<size_t>(n - 1)].steam_id;
        }
        else if (is_steam_id64(target))
        {
            targetSid = std::strtoull(target.c_str(), nullptr, 10);
        }
        else
        {
            std::string tl = lower(target);
            for (const auto &fs : s2r::steam_friend_snaps())
            {
                if (lower(fs.name) == tl || lower(fs.nick) == tl)
                {
                    targetSid = fs.id;
                    break;
                }
            }
            if (!targetSid)
            {
                for (const auto &sp : parse_id_alias_csv(x0::fs("steampeers", "")))
                    if (lower(sp.alias) == tl)
                        targetSid = std::strtoull(sp.id.c_str(), nullptr, 10);
            }
        }
        if (!targetSid)
            return "NOLA peer invite: Steam friend '" + target + "' not found";
        return s2r::steam_invite_user(targetSid) ? ("NOLA peer invite: sent Steam invite to " +
                                                    std::to_string(static_cast<unsigned long long>(targetSid)))
                                                 : "NOLA peer invite: not currently hosting on Steam";
    }

    if (act == "add")
    {
        if (idxArg + 1 >= parts.size())
            return "NOLA peer: usage: nola peer add [eos|steam|ip] <id|ip|@slot> [alias]";
        size_t aIdx = idxArg + 1;
        std::string tr = scope;
        if (tr.empty())
        {
            std::string firstLow = lower(parts[aIdx]);
            if ((firstLow == "eos" || firstLow == "steam" || firstLow == "ip") && aIdx + 1 < parts.size())
            {
                tr = firstLow;
                ++aIdx;
            }
        }
        std::string target = parts[aIdx];
        std::string alias = (aIdx + 1 < parts.size()) ? parts[aIdx + 1] : "";
        if (!alias.empty() && !valid_alias_text(alias))
            return "NOLA peer add: invalid or reserved alias '" + alias + "'";

        const bool isSlotRef =
            (target.size() >= 2 && (target[0] == '@' || target[0] == '#') && is_all_digits(target.substr(1))) ||
            (is_all_digits(target) && !is_steam_id64(target));
        if (isSlotRef)
        {
            const std::string numStr = (target[0] == '@' || target[0] == '#') ? target.substr(1) : target;
            long long slot = std::atoll(numStr.c_str());
            PeerRowEntry picked;
            bool ok = false;
            {
                std::lock_guard<std::mutex> g(g_peerTblMu);
                if (slot >= 1 && static_cast<size_t>(slot) <= g_lastPeerTable.size())
                {
                    picked = g_lastPeerTable[static_cast<size_t>(slot - 1)];
                    ok = true;
                }
            }
            if (!ok)
                return "NOLA peer add: slot " + target + " not found (run 'nola peer list' first)";
            tr = picked.transport;
            target = picked.id;
            if (tr == "ip" && !alias.empty())
                return "NOLA peer add: aliases are not supported for ip rows";
            if (tr != "ip" && alias.empty())
                alias = sanitize_alias_text(picked.name);
        }

        std::string normPuid;
        if (tr.empty())
        {
            if (s2r::eos_looks_like_puid(target, &normPuid))
                tr = "eos";
            else if (is_steam_id64(target))
                tr = "steam";
            else
                tr = "ip";
        }
        if (tr == "ip" && !alias.empty())
            return "NOLA peer add: aliases are not supported for ip rows";
        if (tr == "eos")
        {
            if (!s2r::eos_looks_like_puid(target, &normPuid))
                return "NOLA peer add: expected 32-hex EOS ProductUserId";
            auto cur = parse_id_alias_csv(x0::fs("eospeers", ""));
            bool updated = false;
            for (auto &e : cur)
            {
                if (lower(e.id) == normPuid)
                {
                    e.alias = alias;
                    updated = true;
                }
            }
            if (!updated)
                cur.push_back({normPuid, alias});
            std::string err;
            bool ok = save_flag_list("eospeers", join_id_alias_csv(cur), err);
            return (ok ? "NOLA peer: saved eos " + normPuid : "save error: " + err) + "\n" +
                   render_rows(build_rows(""), "");
        }
        if (tr == "steam")
        {
            if (!is_steam_id64(target))
                return "NOLA peer add: expected 17-digit SteamID64";
            auto cur = parse_id_alias_csv(x0::fs("steampeers", ""));
            bool updated = false;
            for (auto &e : cur)
            {
                if (e.id == target)
                {
                    e.alias = alias;
                    updated = true;
                }
            }
            if (!updated)
                cur.push_back({target, alias});
            std::string err;
            bool ok = save_flag_list("steampeers", join_id_alias_csv(cur), err);
            return (ok ? "NOLA peer: saved steam " + target : "save error: " + err) + "\n" +
                   render_rows(build_rows(""), "");
        }
        // Direct IP peer (`netpeer`)
        if (!valid_peer_addr(target))
            return "NOLA peer: invalid IP/host '" + target + "'";
        auto cur = nola::peers(x0::fs("netpeer", ""));
        if (cur.size() == 1 && cur[0] == "127.0.0.1" && target != "127.0.0.1")
            cur.clear();
        if (std::find(cur.begin(), cur.end(), target) == cur.end())
            cur.push_back(target);
        std::string err;
        bool ok = save_flag_list("netpeer", join_peers_csv(cur), err);
        return (ok ? "NOLA peer: saved ip " + target : "save error: " + err) + "\n" + render_rows(build_rows(""), "");
    }

    if (act == "remove" || act == "rm" || act == "del" || act == "delete")
    {
        if (idxArg + 1 >= parts.size())
            return "NOLA peer: usage: nola peer remove <#|alias|id|ip>";
        const std::string &arg = parts[idxArg + 1];
        std::string matchTr = scope, matchId = arg;
        if (is_all_digits(arg) && !is_steam_id64(arg))
        {
            long long n = std::atoll(arg.c_str());
            std::lock_guard<std::mutex> g(g_peerTblMu);
            if (n >= 1 && static_cast<size_t>(n) <= g_lastPeerTable.size())
            {
                matchTr = g_lastPeerTable[static_cast<size_t>(n - 1)].transport;
                matchId = g_lastPeerTable[static_cast<size_t>(n - 1)].id;
            }
            else
            {
                auto ips = nola::peers(x0::fs("netpeer", ""));
                if (n >= 1 && static_cast<size_t>(n) <= ips.size())
                {
                    matchTr = "ip";
                    matchId = ips[static_cast<size_t>(n - 1)];
                }
                else
                    return "NOLA peer remove: index " + arg + " out of range";
            }
        }
        std::string ml = lower(matchId);
        bool removed = false;
        std::string err;
        if (matchTr.empty() || matchTr == "eos")
        {
            auto cur = parse_id_alias_csv(x0::fs("eospeers", ""));
            size_t before = cur.size();
            cur.erase(std::remove_if(cur.begin(), cur.end(),
                                     [&](const SavedIdAlias &e) { return lower(e.id) == ml || lower(e.alias) == ml; }),
                      cur.end());
            if (cur.size() != before)
            {
                save_flag_list("eospeers", join_id_alias_csv(cur), err);
                removed = true;
            }
        }
        if (matchTr.empty() || matchTr == "steam")
        {
            auto cur = parse_id_alias_csv(x0::fs("steampeers", ""));
            size_t before = cur.size();
            cur.erase(std::remove_if(cur.begin(), cur.end(),
                                     [&](const SavedIdAlias &e) { return e.id == matchId || lower(e.alias) == ml; }),
                      cur.end());
            if (cur.size() != before)
            {
                save_flag_list("steampeers", join_id_alias_csv(cur), err);
                removed = true;
            }
        }
        if (matchTr.empty() || matchTr == "ip")
        {
            auto cur = nola::peers(x0::fs("netpeer", ""));
            size_t before = cur.size();
            cur.erase(std::remove(cur.begin(), cur.end(), matchId), cur.end());
            if (cur.size() != before)
            {
                save_flag_list("netpeer", join_peers_csv(cur), err);
                removed = true;
            }
        }
        if (!removed)
            return "NOLA peer remove: '" + arg + "' not found";
        return "NOLA peer: removed " + matchId + "\n" + render_rows(build_rows(scope), scope);
    }

    if (act == "clear")
    {
        std::string which = !scope.empty() ? scope : (idxArg + 1 < parts.size() ? lower(parts[idxArg + 1]) : "");
        if (which != "eos" && which != "steam" && which != "ip" && which != "all")
            return "NOLA peer clear: specify scope <eos|steam|ip|all>";
        std::string err;
        if (which == "eos" || which == "all")
            save_flag_list("eospeers", "", err);
        if (which == "steam" || which == "all")
            save_flag_list("steampeers", "", err);
        if (which == "ip" || which == "all")
            save_flag_list("netpeer", "", err);
        return "NOLA peer: cleared " + which + "\n" + render_rows(build_rows(""), "");
    }

    if (act == "join")
    {
        if (idxArg + 1 >= parts.size())
            return s2m_menu::console("nola join");
        const std::string &target = parts[idxArg + 1];
        // 1. Latched [#] index (fallback to netpeer 1-based index if table empty)
        if (is_all_digits(target) && !is_steam_id64(target))
        {
            long long n = std::atoll(target.c_str());
            PeerRowEntry picked;
            bool ok = false;
            {
                std::lock_guard<std::mutex> g(g_peerTblMu);
                if (n >= 1 && static_cast<size_t>(n) <= g_lastPeerTable.size())
                {
                    picked = g_lastPeerTable[static_cast<size_t>(n - 1)];
                    ok = true;
                }
            }
            if (!ok)
            {
                auto ips = nola::peers(x0::fs("netpeer", ""));
                if (n >= 1 && static_cast<size_t>(n) <= ips.size())
                {
                    picked.index = static_cast<int>(n);
                    picked.transport = "ip";
                    picked.id = ips[static_cast<size_t>(n - 1)];
                    picked.name = picked.id;
                    ok = true;
                }
            }
            if (!ok)
                return "NOLA peer join: index " + target + " out of range (run nola peer list)";
            if (picked.transport == "eos")
            {
                std::string t = !picked.eos_code.empty() ? picked.eos_code : picked.id;
                if (s2r::eos_join_code_or_puid(t))
                {
                    std::lock_guard<std::mutex> g(g_peerTblMu);
                    g_lastJoinTransport = "eos";
                    g_lastJoinTarget = t;
                    return "joining [" + std::to_string(picked.index) + "] eos " + picked.name + " (" + t + ")";
                }
                return "NOLA peer join: failed to join EOS peer";
            }
            if (picked.transport == "steam")
            {
                if (picked.steam_lobby)
                {
                    {
                        std::lock_guard<std::mutex> g(g_peerTblMu);
                        g_lastJoinTransport = "steam";
                        g_lastJoinTarget = std::to_string(static_cast<unsigned long long>(picked.steam_lobby));
                    }
                    s2r::steam_join(picked.steam_lobby);
                    return "joining [" + std::to_string(picked.index) + "] steam " + picked.name;
                }
                return "NOLA peer join: [" + std::to_string(picked.index) + "] steam " + picked.name +
                       " is not currently hosting";
            }
            {
                std::lock_guard<std::mutex> g(g_peerTblMu);
                g_lastJoinTransport = "ip";
                g_lastJoinTarget = picked.id;
            }
            return "joining [" + std::to_string(picked.index) + "] ip " + picked.id + "\n" +
                   s2m_menu::console("nola join " + picked.id);
        }
        // 2. 6-char EOS Join Code or 32-hex EOS PUID
        if (s2r::eos_looks_like_join_code(target, &codeTmp) || s2r::eos_looks_like_puid(target, &puidTmp))
        {
            if (s2r::eos_join_code_or_puid(target))
            {
                std::lock_guard<std::mutex> g(g_peerTblMu);
                g_lastJoinTransport = "eos";
                g_lastJoinTarget = target;
                return "NOLA peer: joining eos " + target;
            }
            return "NOLA peer: EOS not ready or invalid target";
        }
        // 3. 17-digit SteamID64
        if (is_steam_id64(target))
        {
            uint64_t sid = std::strtoull(target.c_str(), nullptr, 10);
            for (const auto &fs : s2r::steam_friend_snaps())
            {
                if (fs.id == sid && fs.lobby)
                {
                    {
                        std::lock_guard<std::mutex> g(g_peerTblMu);
                        g_lastJoinTransport = "steam";
                        g_lastJoinTarget = std::to_string(static_cast<unsigned long long>(fs.lobby));
                    }
                    s2r::steam_join(fs.lobby);
                    return "NOLA peer: joining steam " + fs.name;
                }
            }
            return "NOLA peer: Steam user " + target + " is not in an active NOLA lobby";
        }
        // 4. Saved alias or friend name match across eos/steam
        std::string tl = lower(target);
        for (const auto &ep : parse_id_alias_csv(x0::fs("eospeers", "")))
        {
            if (lower(ep.alias) == tl)
            {
                if (s2r::eos_join_code_or_puid(ep.id))
                {
                    std::lock_guard<std::mutex> g(g_peerTblMu);
                    g_lastJoinTransport = "eos";
                    g_lastJoinTarget = ep.id;
                    return "NOLA peer: joining eos " + ep.alias;
                }
                return "NOLA peer: EOS not ready";
            }
        }
        for (const auto &fs : s2r::steam_friend_snaps())
        {
            if ((lower(fs.name) == tl || lower(fs.nick) == tl) && fs.lobby)
            {
                {
                    std::lock_guard<std::mutex> g(g_peerTblMu);
                    g_lastJoinTransport = "steam";
                    g_lastJoinTarget = std::to_string(static_cast<unsigned long long>(fs.lobby));
                }
                s2r::steam_join(fs.lobby);
                return "NOLA peer: joining steam " + fs.name;
            }
        }
        {
            std::lock_guard<std::mutex> g(g_peerTblMu);
            g_lastJoinTransport = "ip";
            g_lastJoinTarget = target;
        }
        return s2m_menu::console("nola join " + target);
    }

    if (act == "restart")
    {
        std::string which = scope;
        bool force = false;
        for (size_t i = idxArg + 1; i < parts.size(); ++i)
        {
            std::string a = lower(parts[i]);
            if (a == "force")
                force = true;
            else if (a == "steam" || a == "eos" || a == "all")
                which = a;
            else
                return "NOLA peer restart: usage: nola peer restart [steam|eos] [force]";
        }
        const bool inSession = probe_session_state().in_session;
        if (inSession && !force)
            return "NOLA peer restart: active co-op session; run 'nola leave' first (or pass 'force')";
        if (inSession && force)
        {
            s2m_menu::console("nola off");
            if (s2r::eos_running())
                s2r::eos_leave();
        }
        if (which.empty())
            which = (s2r::eos_running() && s2r::steam_self_id() == 0) ? "eos" : "steam";
        std::string out = "NOLA peer restart (" + which + "):";
        if (which == "steam" || which == "all")
        {
            s2r::steam_restart();
            out += "\n  steam: " + s2r::steam_status();
        }
        if (which == "eos" || which == "all")
        {
            bool ok = s2r::eos_restart();
            out += "\n  eos: " + std::string(ok ? "ok " : "err ") + s2r::eos_status();
        }
        return out;
    }

    if (act == "reconnect")
    {
        uint64_t steamLobby = 0;
        const SessionDecision sd = probe_session_state(&steamLobby);
        const bool isHost = sd.is_host;
        const bool isJoin = sd.is_join;
        if (!sd.in_session || (!isHost && !isJoin))
            return "NOLA peer reconnect: not currently in a co-op session";

        const bool wasSteamHost = isHost && s2r::steam_is_hosting();
        const bool wasEosHost = isHost && s2r::eos_hosting();
        const std::string ipPeer = s2r::x0_session_peer();
        std::string lastTr, lastTarget;
        {
            std::lock_guard<std::mutex> g(g_peerTblMu);
            lastTr = g_lastJoinTransport;
            lastTarget = g_lastJoinTarget;
        }
        const bool wasSteamJoin = isJoin && (steamLobby != 0 || lastTr == "steam");
        const bool wasEosJoin = isJoin && !wasSteamJoin && (lastTr == "eos" && !lastTarget.empty());
        const char *trName = (wasEosHost || wasEosJoin) ? "eos" : ((wasSteamHost || wasSteamJoin) ? "steam" : "ip");

        s2m_menu::console("nola off");
        if (wasEosHost || wasEosJoin)
            s2r::eos_leave();
        if (wasSteamHost || wasSteamJoin)
            s2r::steam_restart();
        else if (wasEosHost || wasEosJoin)
            s2r::eos_restart();

        const uint64_t gen = g_reconnectGen.fetch_add(1, std::memory_order_relaxed) + 1;
        x0::after(x0::Mod::session, 0.25,
                  [gen, isHost, wasEosHost, wasSteamJoin, wasEosJoin, steamLobby, ipPeer, lastTarget] {
                      if (g_reconnectGen.load(std::memory_order_relaxed) != gen)
                          return;
                      if (isHost)
                      {
                          s2m_menu::console("nola host");
                          if (wasEosHost)
                          {
                              s2r::Config c = s2r::x0_config();
                              s2r::eos_host_open(c.maxclients + 1, c.maxclients > 1, c.listen);
                          }
                          return;
                      }
                      if (wasSteamJoin && steamLobby != 0)
                          s2r::steam_join(steamLobby);
                      else if (wasEosJoin && !lastTarget.empty())
                          s2r::eos_join_code_or_puid(lastTarget);
                      else if (!ipPeer.empty() && ipPeer.rfind("127.0.0.1:", 0) != 0)
                          s2m_menu::console("nola join " + ipPeer);
                      else if (!lastTarget.empty())
                          peers_command({"nola", "peer", "join", lastTarget});
                      else
                          s2m_menu::console("nola join");
                  });
        return std::string("NOLA peer reconnect: captured ") + (isHost ? "host" : "client") + " (" + trName +
               "); leaving, restarting transport, and reconnecting...";
    }

    return "NOLA peer: unknown action '" + parts[idxArg] + "'\n" + nola_help("peer");
}

std::string status_command(const std::vector<std::string> &parts)
{
    const std::string sub = parts.size() >= 3 ? lower(parts[2]) : "";
    if (sub == "mods")
        return s2m_session::mod_status();
    if (sub == "net")
        return "NOLA status net:\n" + x0::in::perf_report("net") + "\n  x0: " + x0::in::status_text("x0");
    if (sub == "save")
    {
        std::string s = x0::in::status_text("save");
        return s.empty() ? "NOLA status save: (none)" : ("NOLA status save:\n  " + s);
    }
    if (!sub.empty() && sub != "all")
    {
        std::string s = x0::in::status_text(sub);
        return s.empty() ? ("NOLA status: unknown module '" + sub + "'") : ("NOLA status " + sub + ":\n" + s);
    }

    const std::string wire = s2r::x0_wire_ver();
    const char *sdk = s2r::steam_self_id() != 0 ? "steam" : (s2r::eos_running() ? "eos" : "ip");
    const uint32_t hotGen = s2r::x0_hot_epoch();
    const std::string pakSig = x0::in::overlay_pak_sig();
    const x0::CoopMode cm = x0::coop_mode();
    const char *modeStr = cm == x0::CoopMode::host ? "host" : (cm == x0::CoopMode::join ? "join" : "solo");
    const std::string name = s2m_session::local_name();
    const std::string diff = x0::fs("difficulty", "Medium");
    const char *storeStr = x0::save_store() == x0::SaveStore::coop ? "coop" : "normal";
    std::string saveLine = x0::in::status_text("save");
    if (saveLine.size() > 110)
        saveLine.resize(110);
    char clk[256] = {};
    s2m_session_clock_state(clk, static_cast<int>(sizeof clk));
    const std::string peerAddr = s2r::x0_session_peer();

    std::string out = "NOLA status: wire=" + (wire.empty() ? std::string("-") : wire) + " sdk=" + sdk +
                      " hot_gen=" + std::to_string(hotGen) +
                      " pak_sig=" + (pakSig.empty() ? std::string("none") : pakSig);
    out += "\n  mode=" + std::string(modeStr) + " role=" + x0::role() + " pid=" + std::to_string(x0::my_pid()) +
           " name=" + lf_q(name) + " diff=" + diff;
    out += "\n  pak: " + x0::in::nola_pak_status();
    out += "\n  save: store=" + std::string(storeStr) + (saveLine.empty() ? "" : (" " + saveLine));
    out += "\n  net: peer=" + (peerAddr.empty() ? std::string("-") : peerAddr) +
           (clk[0] ? (std::string(" clk=") + clk) : "");

    x0::Vec3 lp{};
    bool hasLp = false;
    if (x0::Ref pw = local_pawn_ref(); pw.valid() && x0::call_v(pw, L"K2_GetActorLocation", lp))
        hasLp = true;

    int n = x0::hub() ? x0::views() : 1;
    int shown = 0;
    for (int v = 0; v < n && shown < 4; ++v)
    {
        const x0::Peer &p = x0::peer(v);
        const x0::Snap &s = x0::remote(v);
        if (p.state == x0::Peer::none && !s.ok)
            continue;
        int pid = x0::view_pid(v);
        if (pid < 0)
            pid = p.pid;
        const char *st = p.state == x0::Peer::up ? "up" : (p.state == x0::Peer::silent ? "silent" : "none");
        const std::string pnm = s2m_session::peer_name(v);
        char distBuf[32] = "-";
        if (hasLp && s.ok && s.has_pos)
        {
            double dm =
                std::sqrt((s.x - lp.x) * (s.x - lp.x) + (s.y - lp.y) * (s.y - lp.y) + (s.z - lp.z) * (s.z - lp.z)) /
                100.0;
            std::snprintf(distBuf, sizeof distBuf, "%.1fm", dm);
        }
        char row[256];
        std::snprintf(row, sizeof row, "\n  peer[%d]: pid=%d role=%s name=%s state=%s dist=%s mod=%s", v, pid,
                      p.role.empty() ? (pid == 0 ? "host" : "client") : p.role.c_str(),
                      pnm.empty() ? "-" : lf_q(pnm).c_str(), st, distBuf, p.mod.empty() ? "-" : p.mod.c_str());
        out += row;
        ++shown;
    }
    if (shown == 0)
        out += "\n  peers: none";

    if (sub == "all")
    {
        std::string allMods = x0::in::status_text("");
        if (!allMods.empty())
            out += "\n--- modules ---\n" + allMods;
        out += "\n--- mods ---\n" + s2m_session::mod_status();
    }
    return out;
}

std::string rearm_command(const std::vector<std::string> &parts)
{
    const std::string mod = parts.size() >= 3 ? lower(parts[2]) : std::string();
    if (!mod.empty() && mod != "all")
    {
        x0::Mod m{};
        if (!x0::mod_from_name(mod, m))
            return "NOLA rearm: unknown module '" + mod + "'";
    }
    const int n = x0::rearm_all(mod.c_str());
    return "NOLA rearm: re-armed " + std::to_string(n) + " row(s)/callback(s)" + (mod.empty() ? "" : " for " + mod);
}

std::string debug_command(const std::vector<std::string> &parts)
{
    if (parts.size() < 3)
        return nola_help("debug");
    const std::string &rawAct = parts[2];
    const std::string act = lower(rawAct);
    if (act == "help")
        return nola_help("debug");
    if (act == "seh")
    {
        nola::seh::FaultRec recs[16];
        const size_t n = nola::seh::recent(recs, 16);
        char b[256];
        std::snprintf(b, sizeof b,
                      "NOLA debug seh: total=%llu shown=%zu dropped=%llu skipped=%llu exe_base=0x%llx "
                      "nola_base=0x%llx",
                      (unsigned long long)nola::seh::total_faults(), n, (unsigned long long)nola::seh::dropped_total(),
                      (unsigned long long)nola::seh::skipped_total(), (unsigned long long)nola::seh::exe_base(),
                      (unsigned long long)nola::seh::nola_base());
        std::string out = b;
        for (size_t i = 0; i < n; ++i)
        {
            const nola::seh::FaultRec &f = recs[i];
            const uint8_t callerWhere = nola::seh::classify(f.caller);
            std::snprintf(b, sizeof b,
                          "\n  seq=%llu site=%s code=0x%08lx where=%s rip=0x%llx rip_rva=0x%llx caller=0x%llx "
                          "caller_rva=0x%llx addr=0x%llx",
                          (unsigned long long)f.seq, f.site, (unsigned long)f.code, nola::seh::where_name(f.where),
                          (unsigned long long)f.rip, (unsigned long long)nola::seh::rva_of(f.rip, f.where),
                          (unsigned long long)f.caller, (unsigned long long)nola::seh::rva_of(f.caller, callerWhere),
                          (unsigned long long)f.addr);
            out += b;
        }
        return out;
    }

    if (act == "ref")
        return x0::ref_miss_report();
    if (act == "refdump")
        return x0::ref_dump_class(parts.size() > 3 ? parts[3].c_str() : "");

    auto local_pawn = []() -> x0::Ref { return local_pawn_ref(); };

    auto tp_to = [&](double x, double y, double z, double yaw, const std::string &label) -> std::string {
        x0::Ref pw = local_pawn();
        if (!pw)
            return "NOLA debug: local player pawn not found (not in world?)";
        if (!x0::in_world(x, y, z))
        {
            char b[160];
            std::snprintf(b, sizeof b, "NOLA debug: %s position %.0f,%.0f,%.0f is out of world bounds", label.c_str(),
                          x, y, z);
            return b;
        }
        bool ok = s2m_travel_pull_now(x, y, z, yaw, "nola debug " + label);
        const char *how = "tpfloor";
        if (!ok)
        {
            x0::Call c(pw, L"K2_TeleportTo");
            c.v(L"DestLocation", x0::Vec3{x, y, z + 60.0}).r(L"DestRotation", x0::Rot{0.0, yaw, 0.0});
            ok = c.run() && c.rb();
            how = "direct";
        }
        char b[240];
        std::snprintf(b, sizeof b, "NOLA debug: teleport to %s (%.0f,%.0f,%.0f) %s (%s)", label.c_str(), x, y, z,
                      ok ? "OK" : "FAILED", how);
        x0::logf("console.tp ok=%d how=%s dst=%s x=%.0f y=%.0f z=%.0f", ok ? 1 : 0, how, lf_q(label).c_str(), x, y, z);
        return b;
    };

    struct PeerRow
    {
        int view = -1;
        int pid = -1;
        std::string role, sid;
        x0::Peer::State state = x0::Peer::none;
        bool live = false;
        bool hasPos = false;
        double x = 0, y = 0, z = 0, yaw = 0;
    };
    auto list_peers = [&]() {
        std::vector<PeerRow> out;
        int n = x0::hub() ? x0::views() : 1;
        for (int v = 0; v < n; ++v)
        {
            const x0::Peer &p = x0::peer(v);
            const x0::Snap &s = x0::remote(v);
            if (p.state == x0::Peer::none && !s.ok)
                continue;
            PeerRow r;
            r.view = v;
            r.pid = x0::view_pid(v);
            if (r.pid < 0)
                r.pid = p.pid;
            r.role = p.role.empty() ? (r.pid == 0 ? "host" : "client") : p.role;
            r.sid = p.sid;
            r.state = p.state;
            r.live = p.live;
            r.hasPos = s.ok && s.has_pos;
            if (r.hasPos)
            {
                r.x = s.x;
                r.y = s.y;
                r.z = s.z;
                r.yaw = s.yaw;
            }
            out.push_back(std::move(r));
        }
        return out;
    };

    if (act == "pos")
    {
        x0::Ref pw = local_pawn();
        if (!pw)
            return "NOLA debug pos: local pawn not found";
        x0::Vec3 v{};
        x0::Rot rot{};
        if (!x0::call_v(pw, L"K2_GetActorLocation", v))
            return "NOLA debug pos: K2_GetActorLocation failed";
        x0::Call cr(pw, L"K2_GetActorRotation");
        if (cr.run())
            cr.rr(rot);
        char b[160];
        std::snprintf(b, sizeof b, "NOLA debug pos: role=%s pid=%d pos=%.0f,%.0f,%.0f yaw=%.1f", x0::role().c_str(),
                      x0::my_pid(), v.x, v.y, v.z, rot.yaw);
        return b;
    }

    if (act == "fr" || act == "census" || act == "inv" || act == "savestore" || act == "stashrestore")
    {
        std::vector<std::string> args = {act};
        args.insert(args.end(), parts.begin() + 3, parts.end());
        return x0::in::cmd_run_args(args);
    }

    if (act == "clock")
    {
        s2m_session_clock_ping();
        char b[1024] = {};
        s2m_session_clock_state(b, static_cast<int>(sizeof b));
        return std::string("NOLA clock:\n  ") + b;
    }

    if (act == "unstick")
    {
        const std::string what = parts.size() >= 4 ? lower(parts[3]) : "";
        if (what == "emission" || what == "em")
        {
            bool ok = s2m_session_em_resume_manual();
            return std::string("NOLA debug unstick emission: ok=") + (ok ? "true" : "false");
        }
        if (what == "vault")
        {
            if (!x0::is_client())
                return "NOLA debug unstick vault: client-only";
            s2m_vault::client_push_now("console");
            return "NOLA debug unstick vault: client inventory push queued";
        }
        return "NOLA debug unstick: usage: nola debug unstick <emission|vault>";
    }

    if (act == "peers")
        return status_command({"nola", "status"});

    if (act == "vault")
    {
        const std::string va = parts.size() >= 4 ? lower(parts[3]) : "";
        if (va == "push")
        {
            if (!x0::is_client())
                return "NOLA debug vault: push is client-only";
            s2m_vault::client_push_now("console");
            return "NOLA debug vault: client inventory push queued";
        }
        return "NOLA debug vault: usage: nola debug vault push";
    }

    if (act == "anoms")
    {
        double radius = 3000.0;
        if (parts.size() >= 4)
        {
            double parsed = 0.0;
            if (!parse_double_strict(parts[3], parsed) || !std::isfinite(parsed))
                return "NOLA debug anoms: usage: nola debug anoms [radius_cm] (100..25000, default 3000)";
            radius = std::clamp(parsed, 100.0, 25000.0);
        }
        x0::Ref pw = local_pawn();
        if (!pw)
            return "NOLA debug anoms: local pawn not found";
        x0::Vec3 lp{};
        if (!x0::call_v(pw, L"K2_GetActorLocation", lp))
            return "NOLA debug anoms: K2_GetActorLocation failed";

        struct AnomRow
        {
            double dist = 0.0;
            x0::Ref ref;
            x0::Vec3 pos{};
            std::string cls;
        };
        std::vector<x0::Ref> all = x0::all_of(L"Anomaly", 0.0);
        std::vector<AnomRow> hits;
        const double r2 = radius * radius;
        for (const x0::Ref &a : all)
        {
            if (!a.valid())
                continue;
            x0::Vec3 q{};
            if (!x0::call_v(a, L"K2_GetActorLocation", q))
                continue;
            const double dx = q.x - lp.x, dy = q.y - lp.y, dz = q.z - lp.z;
            const double d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > r2)
                continue;
            AnomRow row;
            row.dist = std::sqrt(d2);
            row.ref = a;
            row.pos = q;
            row.cls = x0::class_name(a);
            hits.push_back(std::move(row));
        }
        std::sort(hits.begin(), hits.end(), [](const AnomRow &a, const AnomRow &b) { return a.dist < b.dist; });
        const size_t show = std::min<size_t>(hits.size(), 25);

        char hdr[160];
        if (hits.empty())
        {
            std::snprintf(hdr, sizeof hdr, "NOLA debug anoms (r=%.0fcm, matched=0/%zu): none in range", radius,
                          all.size());
            return hdr;
        }
        std::snprintf(hdr, sizeof hdr, "NOLA debug anoms (r=%.0fcm, matched=%zu/%zu, showing=%zu):", radius,
                      hits.size(), all.size(), show);
        std::string out = hdr;
        for (size_t i = 0; i < show; ++i)
        {
            const AnomRow &h = hits[i];
            char b[256];
            std::snprintf(b, sizeof b, "\n  [%zu] %.0fcm %s pos=%.0f,%.0f,%.0f", i + 1, h.dist,
                          h.cls.empty() ? "?" : h.cls.c_str(), h.pos.x, h.pos.y, h.pos.z);
            out += b;
            bool bAct = false;
            if (x0::prop<bool>(h.ref, "bActive", bAct))
            {
                out += " bActive=";
                out += bAct ? "1" : "0";
            }
            int32_t actSt = 0;
            if (x0::prop<int32_t>(h.ref, "ActiveState", actSt))
            {
                out += " ActiveState=";
                out += std::to_string(actSt);
            }
            if (h.cls.find("Clicker") != std::string::npos || x0::is_a(h.ref, L"ClickerAnomaly"))
            {
                x0::Ref meshComp;
                if (x0::prop<x0::Ref>(h.ref, "CollisionMeshPtr", meshComp) && meshComp.valid())
                {
                    x0::Vec3 sc{};
                    if (x0::call_v(meshComp, L"K2_GetComponentScale", sc) ||
                        x0::prop<x0::Vec3>(meshComp, "RelativeScale3D", sc))
                    {
                        char sb[96];
                        std::snprintf(sb, sizeof sb, " scale=%.2f,%.2f,%.2f", sc.x, sc.y, sc.z);
                        out += sb;
                    }
                    else
                        out += " scale=?";
                }
                else
                    out += " scale=null";

                int32_t pNum = -1;
                if (read_tarray_num(h.ref, "Particles", pNum))
                {
                    out += " particles=";
                    out += std::to_string(pNum);
                }
                else
                    out += " particles=?";

                x0::Ref expFx, expSfx;
                out += " expFx=";
                if (x0::prop<x0::Ref>(h.ref, "ExplosionParticle", expFx))
                    out += expFx.valid() ? "1" : "0";
                else
                    out += "?";
                out += " expSfx=";
                if (x0::prop<x0::Ref>(h.ref, "ExplosionSoundEvent", expSfx))
                    out += expSfx.valid() ? "1" : "0";
                else
                    out += "?";
            }
        }
        return out;
    }

    if (act == "tp" || act == "tptohost")
    {
        const std::string tpArg = (act == "tp" && parts.size() >= 4) ? parts[3] : std::string();
        const std::string tpLow = lower(tpArg);
        if (act == "tptohost" || tpLow == "host")
        {
            if (x0::is_host())
                return "NOLA debug tp: you are the host";
            auto rows = list_peers();
            const PeerRow *host = nullptr;
            for (const auto &r : rows)
                if (r.pid == 0 || lower(r.role) == "host")
                {
                    host = &r;
                    break;
                }
            if (!host && !rows.empty())
                host = &rows[0];
            if (!host || host->state != x0::Peer::up)
                return "NOLA debug tp: host not connected";
            if (!host->hasPos)
                return "NOLA debug tp: host position not available yet";
            return tp_to(host->x, host->y, host->z, host->yaw, "host");
        }
        if (tpLow != "me")
        {
            std::vector<std::string> fwd = {"nola", "debug", "tpto"};
            if (!tpArg.empty())
                fwd.push_back(tpArg);
            return debug_command(fwd);
        }
        // tp me -> fall through to tphosttome logic below
    }

    if (act == "tphosttome" || (act == "tp" && parts.size() >= 4 && lower(parts[3]) == "me"))
    {
        if (!x0::is_client())
            return "NOLA debug tphosttome: tphosttome is client-only";
        const x0::Peer &hp = x0::peer(0);
        if (hp.state != x0::Peer::up)
            return "NOLA debug tphosttome: host not connected";
        x0::Ref pw = local_pawn();
        if (!pw)
            return "NOLA debug tphosttome: local pawn not found (not in world?)";
        x0::Vec3 loc{};
        x0::Rot rot{};
        if (!x0::call_v(pw, L"K2_GetActorLocation", loc))
            return "NOLA debug tphosttome: K2_GetActorLocation failed";
        x0::Call cr(pw, L"K2_GetActorRotation");
        if (cr.run())
            cr.rr(rot);
        if (!std::isfinite(loc.x) || !std::isfinite(loc.y) || !std::isfinite(loc.z) || !std::isfinite(rot.yaw))
            return "NOLA debug tphosttome: local pawn coordinates are not finite";

        uint32_t seq = ++g_dbgCli.seq;
        if (seq == 0)
            seq = ++g_dbgCli.seq;
        char pay[256];
        int n = std::snprintf(pay, sizeof pay, "%u|TP|%.1f,%.1f,%.1f,%.1f", seq, loc.x, loc.y, loc.z, rot.yaw);
        if (n <= 0 || (size_t)n >= sizeof pay || (size_t)n > kDbgDcMax - 4)
            return "NOLA debug tphosttome: failed to encode request";

        const double now = x0::now();
        g_dbgCli.pending = true;
        g_dbgCli.pendingSeq = seq;
        g_dbgCli.sentAt = now;
        g_dbgCli.sendUntil = now + kDbgPubSecs;
        g_dbgCli.timeoutAt = now + kDbgTimeoutSecs;
        g_dbgCli.payload.assign(pay, (size_t)n);
        x0::io_urgent("dbg_tp");

        char msg[240];
        std::snprintf(msg, sizeof msg,
                      "NOLA debug tphosttome: sent seq=%u to host (dst=%.1f,%.1f,%.1f yaw=%.1f); awaiting host ACK",
                      seq, loc.x, loc.y, loc.z, rot.yaw);
        x0::logf("console.dbg_tx act=tp seq=%u x=%.1f y=%.1f z=%.1f yaw=%.1f", seq, loc.x, loc.y, loc.z, rot.yaw);
        return msg;
    }

    if (act == "tpto" || act.rfind("tpto", 0) == 0)
    {
        std::string target;
        if (act == "tpto")
            target = parts.size() >= 4 ? parts[3] : "";
        else
            target = rawAct.substr(4);
        if (!target.empty() && target[0] == '$')
            target.erase(target.begin());
        const std::string tl = lower(target);

        auto rows = list_peers();
        if (rows.empty())
            return "NOLA debug tpto: no connected peers (check: nola status)";

        const PeerRow *pick = nullptr;
        if (tl.empty())
        {
            if (rows.size() == 1)
                pick = &rows[0];
            else
                return "NOLA debug tpto: multiple peers connected; specify pid or sid (see: nola status)";
        }
        else if (tl == "host")
        {
            if (x0::is_host())
                return "NOLA debug tpto: you are the host";
            for (const auto &r : rows)
                if (r.pid == 0 || lower(r.role) == "host")
                {
                    pick = &r;
                    break;
                }
        }
        else
        {
            // Strip optional "pid", "p", "client", "player" prefix to parse numeric pid
            std::string num = tl;
            if (num.rfind("client", 0) == 0)
                num = num.substr(6);
            else if (num.rfind("player", 0) == 0)
                num = num.substr(6);
            else if (num.rfind("pid", 0) == 0)
                num = num.substr(3);
            else if (num.size() > 1 && num[0] == 'p' && std::isdigit((unsigned char)num[1]))
                num = num.substr(1);
            if (!num.empty() && num[0] == '=')
                num.erase(num.begin());

            bool allDigits = !num.empty();
            for (char c : num)
                if (!std::isdigit((unsigned char)c))
                    allDigits = false;
            if (allDigits)
            {
                int wantPid = std::atoi(num.c_str());
                for (const auto &r : rows)
                    if (r.pid == wantPid)
                    {
                        pick = &r;
                        break;
                    }
            }
            if (!pick)
            {
                // Exact or prefix match on peer display name
                for (const auto &r : rows)
                {
                    const std::string pnm = lower(s2m_session::peer_name(r.view));
                    if (!pnm.empty() && pnm == tl)
                    {
                        pick = &r;
                        break;
                    }
                }
            }
            if (!pick)
            {
                for (const auto &r : rows)
                {
                    const std::string pnm = lower(s2m_session::peer_name(r.view));
                    if (!pnm.empty() && pnm.rfind(tl, 0) == 0)
                    {
                        pick = &r;
                        break;
                    }
                }
            }
            if (!pick)
            {
                // Exact or prefix match on peer SID
                for (const auto &r : rows)
                    if (!r.sid.empty() && lower(r.sid) == tl)
                    {
                        pick = &r;
                        break;
                    }
            }
            if (!pick)
            {
                for (const auto &r : rows)
                    if (!r.sid.empty() && lower(r.sid).rfind(tl, 0) == 0)
                    {
                        pick = &r;
                        break;
                    }
            }
        }

        if (!pick)
        {
            std::string avail;
            for (const auto &r : rows)
            {
                if (!avail.empty())
                    avail += ", ";
                avail += "pid=" + std::to_string(r.pid) + (r.sid.empty() ? "" : ("(" + r.sid + ")"));
            }
            return "NOLA debug tpto: peer '" + target + "' not found; connected: " + avail;
        }
        if (pick->state != x0::Peer::up)
            return "NOLA debug tpto: peer pid=" + std::to_string(pick->pid) + " is not up";
        if (!pick->hasPos)
            return "NOLA debug tpto: peer pid=" + std::to_string(pick->pid) + " has no position yet";
        std::string label = "pid=" + std::to_string(pick->pid) + (pick->sid.empty() ? "" : ("(" + pick->sid + ")"));
        return tp_to(pick->x, pick->y, pick->z, pick->yaw, label);
    }

    return "NOLA debug: unknown action '" + rawAct + "'\n" + nola_help("debug");
}

void dbg_init()
{
    x0::own_tag(x0::Mod::x0, "DC", [] { return dbg_client_out(); });
    x0::own_tag_view(x0::Mod::x0, "DA", [](int v) { return dbg_host_out(v); });
    x0::on_tag_view(x0::Mod::x0, "DC", [](std::string_view val, const x0::Snap &, int v) { dbg_host_rx(v, val); });
    x0::on_tag(x0::Mod::x0, "DA", [](std::string_view val, const x0::Snap &) { dbg_client_rx(val); });
    x0::every(x0::Mod::x0, "dbgremTick", x0::Rate::t250, [] { dbg_tick(); });
    x0::on_role(x0::Mod::x0, [](const std::string &, const std::string &) { dbg_reset(); });
}

} // namespace s2m_console

namespace
{
void console_init()
{
    bool ok = true;
    std::string err;
    x0::in::sync_log_flags();
    s2m_console::dbg_init();
    x0::in::console_handle_fn() = &s2m_console::handle;
    try
    {
        x0::hot::cb(RC::Unreal::Hook::RegisterProcessConsoleExecCallback(
            [](auto &info, RC::Unreal::UObject *, const RC::Unreal::TCHAR *cmd, RC::Unreal::FOutputDevice &ar,
               RC::Unreal::UObject *) {
                std::string text = nola::utf::w2u(reinterpret_cast<const wchar_t *>(cmd));
                auto wds = s2m_console::words(text);
                if (!wds.empty() && s2m_console::lower(wds[0]) == "s2q" && !x0::port(x0::Mod::quest))
                    return;
                std::string reply;
                if (s2m_console::handle(text, &reply))
                {
                    info.TrySetReturnValue(true);
                    if (!reply.empty())
                    {
                        size_t at = 0;
                        while (at < reply.size())
                        {
                            size_t nl = reply.find('\n', at);
                            std::string part = reply.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
                            std::wstring line = x0::in::u2w(part);
                            ar.Log(line.c_str());
                            Output::send<LogLevel::Normal>(STR("{}\n"), line);
                            if (nl == std::string::npos)
                                break;
                            at = nl + 1;
                        }
                    }
                }
            },
            {false, false, STR("NolaNative"), STR("s2q+nola")}));
    }
    catch (const std::exception &e)
    {
        ok = false;
        err = e.what();
    }
    x0::logf(ok ? x0::LogLevel::Info : x0::LogLevel::Error, "console.reg ok=%d cmds=s2q,nola err=%s", ok ? 1 : 0,
             err.empty() ? "none" : s2m_console::lf_q(err).c_str());
}
::x0::ModReg g_console_reg(::x0::Mod::x0, "console", &console_init);
} // namespace
#endif
