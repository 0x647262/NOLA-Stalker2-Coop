#include "s2x.h"
#include "s2m_quest.h"
#include "nola_diag.h"

#ifndef S2M_CONSOLE_PURE
namespace s2m_menu { std::string console(std::string_view full); }
namespace s2m_console { std::string config_command(std::string_view full); }
extern "C" void s2m_session_clock_ping();
extern "C" void s2m_session_clock_state(char* out, int n);
extern "C" bool s2m_session_hc_adopted(const char* key);
#endif

#include <string>
#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>
#include <vector>

namespace s2m_console
{
    std::vector<std::string> words(std::string_view full)
    {
        std::vector<std::string> parts;
        std::string cur;
        for (char c : full)
        {
            if (c == ' ' || c == '\t')
            {
                if (!cur.empty()) parts.push_back(cur);
                cur.clear();
                continue;
            }
            cur.push_back(c);
        }
        if (!cur.empty()) parts.push_back(cur);
        return parts;
    }

    std::string lower(std::string s)
    {
        for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        return s;
    }

    std::string cmd_name(std::string_view full)
    {
        auto parts = words(full);
        if (parts.size() > 1) return parts[0];
        return std::string(full);
    }

    std::string nola_help(std::string_view topic)
    {
        const std::string t = lower(std::string(topic));
        if (t.empty() || t == "help" || t == "all")
        {
            return "NOLA console commands:\n"
                   "  nola help [command]     show this help or help for one command\n"
                   "  nola logging <action>   diagnostics: debug, off, status\n"
                   "  nola host               same as the Host co-op menu entry\n"
                   "  nola join [filter]      same as Join co-op; optional host filter\n"
                   "  nola off                end co-op and return to solo\n"
                   "  nola scan [filter]      run a join scan without joining\n"
                   "  nola status             show co-op mode, role and peer\n"
                   "  nola clock               sample the peer clock now and print sentinel state\n"
                   "  nola difficulty <name>  host Easy|Normal|Hard|Stalker (Normal=Medium)\n"
                   "  nola config <action>    list/get/set/reload/file/cli for flags.txt\n"
                   "Use nola help <command> for details.";
        }
        if (t == "logging")
        {
            return "NOLA logging:\n"
                   "  nola logging debug      enable keyed diagnostics and persist it\n"
                   "  nola logging off        disable diagnostics, dump totals and persist off\n"
                   "  nola logging status     show whether diagnostics are ON or OFF\n"
                   "  nola logging dump       write current keyed totals to UE4SS.log\n"
                   "Diagnostics persist in flags.txt as nlogdebug and go to UE4SS.log.";
        }
        if (t == "difficulty")
        {
            return "NOLA difficulty:\n"
                   "  nola difficulty <name>  set host difficulty (clients adopt it)\n"
                   "  names: Easy, Normal (Medium), Hard, Stalker\n"
                   "  default: Normal/Medium\n"
                   "  Host-only; clients adopt the host value via hostcfg.";
        }
        if (t == "host")
        {
            return "NOLA host:\n"
                   "  nola host\n"
                   "Selects host co-op at the main menu, exactly like the Host co-op\n"
                   "menu entry: sets host role and the co-op save store. Then load or\n"
                   "continue a world. Options: none.";
        }
        if (t == "join")
        {
            return "NOLA join:\n"
                   "  nola join [filter]\n"
                   "Starts the same join flow as the Join co-op menu entry. The optional\n"
                   "filter is passed to the host scan (name or address). With no filter,\n"
                   "Steam is tried first, then a LAN scan. Use nola off to cancel.";
        }
        if (t == "off")
        {
            return "NOLA off:\n"
                   "  nola off\n"
                   "Ends the current co-op session and returns to a solo game.\n"
                   "Options: none.";
        }
        if (t == "scan")
        {
            return "NOLA scan:\n"
                   "  nola scan [filter]\n"
                   "Runs a join scan without joining. The optional filter narrows the\n"
                   "host name/address search. Results are written to the UE4SS log.";
        }
        if (t == "clock")
        {
            return "NOLA clock:\n"
                   "  nola clock\n"
                   "Samples the peer clock (#CK/#CR) now and prints rtt_ms, offset_ms,\n"
                   "wall skew and the current sentinel. The exchange also runs at session\n"
                   "start and every 30 s. No raw wall deltas are used.";
        }
        if (t == "status")
        {
            return "NOLA status:\n"
                   "  nola status\n"
                   "Prints the current co-op mode, role, world/relay state and peer.\n"
                   "For diagnostics state use: nola logging status";
        }
        if (t == "config" || t == "cfg")
        {
            return "NOLA config:\n"
                   "  nola config list [prefix]       list current options\n"
                   "  nola config get <key>           show one option and its default\n"
                   "  nola config set <key> <value>   set live and append/update flags.txt\n"
                   "  nola config reload              re-read flags.txt now\n"
                   "  nola config file                show the flags.txt path\n"
                   "  nola config cli                 show startup-only command-line options\n"
                   "Only options present in flags.txt can be changed live; dev-locked\n"
                   "options are rejected. Host-config adoption may override a value\n"
                   "until the host stops sending it.";
        }
        return "NOLA: unknown help topic '" + std::string(topic) + "'\n" + nola_help("");
    }

    bool handle(std::string_view full, std::string* reply = nullptr)
    {
        auto parts = words(full);
        if (parts.empty()) return false;
        const std::string cmd = lower(parts[0]);
        auto say = [&](std::string s) { if (reply) *reply = std::move(s); };
        if (cmd == "s2q")
        {
            try { s2m_quest::console(full); }
            catch (...) {}
            return true;
        }
        if (cmd != "nola")
        {
            return false;
        }
        if (parts.size() < 2)
        {
            say(nola_help(""));
            return true;
        }
        const std::string sub = lower(parts[1]);
        if (sub == "help")
        {
            say(nola_help(parts.size() >= 3 ? parts[2] : ""));
            return true;
        }
        if (sub == "logging")
        {
            const std::string action = parts.size() >= 3 ? lower(parts[2]) : "";
            if (action.empty() || action == "status")
            {
                say(std::string("NOLA diagnostics:\n  state: ") + (nola::diag::enabled() ? "ON" : "OFF") + "\n  output: UE4SS.log\n  clear: nola logging off");
                return true;
            }
            if (action == "help")
            {
                say(nola_help("logging"));
                return true;
            }
            if (action == "dump")
            {
                if (!nola::diag::enabled())
                {
                    say("NOLA diagnostics:\n  state: OFF\n  dump: nothing (enable: nola logging debug)");
                    return true;
                }
                if (nola::diag::empty())
                {
                    say("NOLA diagnostics:\n  state: ON\n  dump: no keys logged yet");
                    return true;
                }
                nola::diag::summary();
                say("NOLA diagnostics:\n  dump: UE4SS.log");
                return true;
            }
            if (action == "debug" || action == "on" || action == "1")
            {
                nola::diag::set_enabled(true);
                std::string saved = "test build (not persisted)";
#ifndef S2M_CONSOLE_PURE
                std::string out = config_command("nola config set nlogdebug 1");
                saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
                say("NOLA diagnostics:\n  state: ON\n  output: UE4SS.log\n  persistent: " + saved + "\n  disable: nola logging off");
                return true;
            }
            if (action == "off" || action == "0")
            {
                bool was = nola::diag::enabled();
                bool had = was && !nola::diag::empty();
                if (was) nola::diag::summary();
                nola::diag::set_enabled(false);
                std::string saved = "test build (not persisted)";
#ifndef S2M_CONSOLE_PURE
                std::string out = config_command("nola config set nlogdebug 0");
                saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
                say(had ? "NOLA diagnostics:\n  state: OFF\n  dumped: keyed totals to UE4SS.log\n  persistent: " + saved + "\n  enable: nola logging debug"
                        : "NOLA diagnostics:\n  state: OFF\n  persistent: " + saved + "\n  enable: nola logging debug");
                return true;
            }
            say(nola_help("logging"));
            return true;
        }
#ifndef S2M_CONSOLE_PURE
        if (sub == "clock")
        {
            s2m_session_clock_ping();
            char b[512] = {};
            s2m_session_clock_state(b, (int)sizeof b);
            say(std::string("NOLA clock:\n  ") + b);
            return true;
        }
        if (sub == "difficulty")
        {
            if (parts.size() < 3)
            {
                say("NOLA difficulty: usage: nola difficulty Easy|Normal|Hard|Stalker");
                return true;
            }
            if (x0::is_client())
            {
                say("NOLA difficulty: host controls difficulty; clients adopt the host value via hostcfg");
                return true;
            }
            std::string d = lower(parts[2]);
            std::string canonical;
            if (d == "easy") canonical = "Easy";
            else if (d == "normal" || d == "medium") canonical = "Medium";
            else if (d == "hard") canonical = "Hard";
            else if (d == "stalker" || d == "master") canonical = "Stalker";
            else { say("NOLA difficulty: error: use Easy|Normal|Hard|Stalker"); return true; }
            say(s2m_console::config_command("nola config set difficulty " + canonical) +
                "\n  scope: host-shared; clients adopt the host value via hostcfg");
            return true;
        }
        if (sub == "config" || sub == "cfg")
        {
            say(s2m_console::config_command(full));
            return true;
        }
        // Reuse the menu entry commands: same mode switch, role, save store and
        // join scan as clicking Host co-op / Join co-op.
        if (sub == "host" || sub == "join" || sub == "scan" || sub == "off" || sub == "status")
        {
            say(s2m_menu::console(full));
            return true;
        }
#endif
        say("NOLA: unknown subcommand '" + parts[1] + "'\n" + nola_help(""));
        return true;

    }
}

#ifndef S2M_CONSOLE_PURE
#include "s2x_int.h"
#include <Unreal/Hooks/Hooks.hpp>
#include <Unreal/FOutputDevice.hpp>
#include <DynamicOutput/DynamicOutput.hpp>
#include <windows.h>

using namespace RC;
#include "s2x_hot.h"

namespace s2m_console
{
    namespace
    {
        std::string cfg_path() { return x0::in::w2u(x0::bridge_file(L"flags.txt")); }

        std::string line_key(std::string_view line)
        {
            if (line.size() >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF)
                line.remove_prefix(3);
            size_t i = 0, n = line.size();
            while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
            size_t b = i;
            while (i < n && (std::isalnum((unsigned char)line[i]) || line[i] == '_')) ++i;
            size_t e = i;
            while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
            if (e == b || i >= n || line[i] != '=') return {};
            return std::string(line.substr(b, e - b));
        }

        bool persist_flag(const std::string& key, const x0::Val& v, std::string& err)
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
                if (!line.empty() && line.back() == '\r') line.pop_back();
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
                    if (has_nl) out += '\n';
                }
                if (!has_nl) break;
                pos = nl + 1;
            }
            if (!replaced)
            {
                if (!out.empty() && out.back() != '\n') out += '\n';
                out += key;
                out += '=';
                out += v.str();
                out += '\n';
            }
            if (!has && out.empty()) out = key + "=" + v.str() + "\n";
            if (!x0::write_text(path, out, true))
            {
                err = "write failed, win32=" + std::to_string(x0::last_io_error());
                return false;
            }
            return true;
        }
    }

    std::string config_command(std::string_view full)
    {
        auto a = words(full);
        const size_t base = (a.size() >= 2 && (lower(a[1]) == "config" || lower(a[1]) == "cfg")) ? 2 : 1;
        const std::string sub = a.size() > base ? lower(a[base]) : "";
        auto& F = x0::in::flags();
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
            const std::string prefix = a.size() > base + 1 ? lower(a[base + 1]) : "";
            std::vector<std::string> rows;
            for (auto& [k, e] : F.m)
                if (prefix.empty() || k.rfind(prefix, 0) == 0) rows.push_back("  " + k + "=" + e.v.str());
            std::sort(rows.begin(), rows.end());
            std::string out = "NOLA config:\n";
            if (rows.empty()) out += "  no matching options\n";
            else for (auto& r : rows) { out += r; out += '\n'; }
            out += "  file: " + file;
            return out;
        }
        if (sub == "get")
        {
            if (a.size() <= base + 1) return "NOLA config:\n  usage: nola config get <key>";
            const std::string key = lower(a[base + 1]);
            auto it = F.m.find(key);
            if (it == F.m.end()) return "NOLA config:\n  key: " + key + "\n  error: unknown option";
            const auto& e = it->second;
            const bool adopted = F.ad.count(key) != 0 || s2m_session_hc_adopted(key.c_str());
            const std::string def = e.has_def ? e.def.str() : "-";
            std::string out = "NOLA config:\n  key: " + key + "\n  value: " + e.v.str() +
                              "\n  default: " + def +
                              "\n  writable: " + (x0::in::dev_locked(key) ? "no (dev-locked)" : "yes") +
                              "\n  adopted: " + (adopted ? "yes" : "no") +
                              "\n  file: " + file;
            return out;
        }
        if (sub == "set")
        {
            if (a.size() <= base + 2) return "NOLA config:\n  usage: nola config set <key> <value>";
            const std::string key = lower(a[base + 1]);
            std::string raw;
            for (size_t i = base + 2; i < a.size(); ++i) { if (!raw.empty()) raw += ' '; raw += a[i]; }
            bool safe = !raw.empty();
            for (unsigned char c : raw)
                if (!(std::isalnum(c) || c == '_' || c == '.' || c == '-' || c == ',' || c == ':')) safe = false;
            if (!safe)
                return "NOLA config:\n  key: " + key + "\n  error: value contains characters flags.txt cannot store (letters, digits, _ . - , :)";
            auto it = F.m.find(key);
            if (it == F.m.end())
            {
                std::string out = "NOLA config:\n  key: " + key + "\n  error: unknown option";
                if (key == "saveddirsuffix" || key == "-saveddirsuffix" || key == "connect_lobby" || key == "+connect_lobby")
                    out += "\n  note: startup-only option; use nola config cli";
                return out;
            }
            if (x0::in::dev_locked(key)) return "NOLA config:\n  key: " + key + "\n  error: dev-locked in this build";
            if (key == "difficulty")
            {
                if (x0::is_client())
                    return "NOLA config:\n  key: difficulty\n  error: host controls difficulty; clients adopt the host value via hostcfg";
                std::string d = lower(raw);
                if (d == "easy") raw = "Easy";
                else if (d == "normal" || d == "medium") raw = "Medium";
                else if (d == "hard") raw = "Hard";
                else if (d == "stalker" || d == "master") raw = "Stalker";
                else return "NOLA config:\n  key: difficulty\n  error: use Easy|Normal|Hard|Stalker";
            }
            x0::Val v;
            const auto expectKind = it->second.has_def ? it->second.def.k : it->second.v.k;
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
            const bool adopted = F.ad.count(key) != 0 || s2m_session_hc_adopted(key.c_str());
            std::string err, out = "NOLA config:\n  key: " + key + "\n  previous: " + before.str() +
                                   "\n  requested: " + v.str() + "\n  effective: " + after.str();
            if (persist_flag(key, v, err)) out += "\n  saved: " + file;
            else out += "\n  save error: " + err;
            if (adopted) out += "\n  note: hostcfg currently overrides this option";
            nola::diag::note("C6|cfg|set|" + key, "requested=" + v.str(), x0::now(), [&] {
                return "NOLA C6 config set " + key + " requested=" + v.str() + " effective=" + after.str() + " adopted=" + (adopted ? "1" : "0");
            });
            return out;
        }
        return "NOLA config:\n  unknown action '" + sub + "'\n" + nola_help("config");
    }

}

namespace
{
    std::string utf8(const wchar_t* w)
    {
        if (!w || !*w) return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 1) return {};
        std::string s((size_t)n - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
        return s;
    }

    void console_init()
    {
        bool ok = true;
        std::string err;
        nola::diag::set_enabled(x0::Flag{"nlogdebug"}.i() != 0);
        x0::on_flag(x0::Mod::x0, "nlogdebug", [](const std::string&, const x0::Val&, const x0::Val& after) {
            nola::diag::set_enabled(after.integer() != 0);
        });
        try
        {
            x0::hot::cb(RC::Unreal::Hook::RegisterProcessConsoleExecCallback(
                [](auto& info, RC::Unreal::UObject*, const RC::Unreal::TCHAR* cmd, RC::Unreal::FOutputDevice& ar, RC::Unreal::UObject*) {
                    std::string text = utf8(reinterpret_cast<const wchar_t*>(cmd));
                    auto wds = s2m_console::words(text);
                    if (!wds.empty() && s2m_console::lower(wds[0]) == "s2q" && !x0::port(x0::Mod::quest)) return;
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
                                if (nl == std::string::npos) break;
                                at = nl + 1;
                            }
                        }
                    }
                },
                {false, false, STR("NolaNative"), STR("s2q+nola")}));
        }
        catch (const std::exception& e)
        {
            ok = false;
            err = e.what();
        }
        x0::log(std::string("NOLA console: RegisterConsoleCommandHandler s2q+nola ok=") + (ok ? "true" : "false") + " " + err);
    }
    ::x0::ModReg g_console_reg(::x0::Mod::x0, "console", &console_init);
}
#endif
