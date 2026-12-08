#include "s2x.h"
#include "s2m_quest.h"
#include "nola_diag.h"

#ifndef S2M_CONSOLE_PURE
#include "s2m_menu_logic.h"
#include "s2m_travel.h"
#include "s2m_vault.h"
namespace x0::in { void sync_log_flags(); }
namespace s2m_menu { std::string console(std::string_view full); }
namespace s2m_console { std::string config_command(std::string_view full); std::string peers_command(const std::vector<std::string>& parts); std::string debug_command(const std::vector<std::string>& parts); std::string perf_command(std::string_view action); }
extern "C" void s2m_session_clock_ping();
extern "C" void s2m_session_clock_state(char* out, int n);
extern "C" bool s2m_session_hc_adopted(const char* key);
extern "C" bool s2m_session_em_resume_manual();
extern "C" bool s2m_lshold_busy();
#endif

#include <string>
#include <algorithm>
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
                   "  nola peers [action]     manage direct IP peers: list, add, remove, clear, join\n"
                   "  nola status             show co-op mode, role and peer\n"
                   "  nola perf [sub]         live perf dashboard: top, all, sys, net, reset\n"
                   "  nola clock               sample the peer clock now and print sentinel state\n"
                   "  nola emresume            resume scheduled emissions (unstick paused save)\n"
                   "  nola difficulty <name>  host Easy|Normal|Hard|Stalker (Normal=Medium)\n"
                   "  nola config <action>    list/get/set/reload/file/cli for flags.txt\n"
                   "  nola debug <action>     debug tools: tptohost, tphosttome, tpto <client>, peers, pos, anoms\n"
                   "Use nola help <command> for details.";
        }
        if (t == "logging")
        {
            return "NOLA logging:\n"
                   "  nola logging <mode>     set log level: debug | info | warn | error | silent\n"
                   "  nola logging level <m>  same as above (also accepts off/none for silent)\n"
                   "  nola logging debug      enable keyed diagnostics and persist it\n"
                   "  nola logging off        disable diagnostics, dump totals and persist off\n"
                   "  nola logging status     show active level and diagnostics state (ON/OFF)\n"
                   "  nola logging dump       write current keyed totals to UE4SS.log\n"
                   "Settings persist in flags.txt as nloglvl / nlogdebug and write to UE4SS.log.";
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
        if (t == "peers" || t == "peer")
        {
            return "NOLA peers:\n"
                   "  nola peers                      list configured direct IP peers ([1]: ...)\n"
                   "  nola peers add <addr...>        add one or more host IPs/names to netpeer\n"
                   "  nola peers remove <#|addr>      remove a peer by 1-based index or address (aliases: rm, del)\n"
                   "  nola peers clear                clear all configured direct peers\n"
                   "  nola peers join <#>             join direct peer by 1-based index\n"
                   "Changes update netpeer live and persist to flags.txt.";
        }
        if (t == "clock")
        {
            return "NOLA clock:\n"
                   "  nola clock\n"
                   "Samples the peer clock (#CK/#CR) now and prints rtt_ms, offset_ms,\n"
                   "wall skew and the current sentinel. The exchange also runs at session\n"
                   "start and every 30 s. No raw wall deltas are used.";
        }
        if (t == "emresume")
        {
            return "NOLA emresume:\n"
                   "  nola emresume\n"
                   "Calls XResumeScheduledEmission immediately to unstick scheduled\n"
                   "emissions if a save was previously saved while paused.";
        }
        if (t == "status")
        {
            return "NOLA status:\n"
                   "  nola status\n"
                   "Prints the current co-op mode, role, world/relay state and peer.\n"
                   "For diagnostics state use: nola logging status";
        }
        if (t == "perf")
        {
            return "NOLA perf:\n"
                   "  nola perf [top]   live FPS, frame buckets, top x0/nat rows, FindAllOf, sys, net\n"
                   "  nola perf all     all x0 rows, all 9 nat tick_cb steps, top 8 FindAllOf scans\n"
                   "  nola perf sys     process RAM, handles, UObjects, entity and map counts\n"
                   "  nola perf net     relay, Steam transport, and netrel queue counts\n"
                   "  nola perf reset   reset windowed performance counters";
        }
        if (t == "config" || t == "cfg")
        {
            return "NOLA config:\n"
                   "  nola config list [all|prefix]   list user options (or all / matching prefix)\n"
                   "  nola config get <key>           show one option and its default\n"
                   "  nola config set <key> <value>   set live and append/update flags.txt\n"
                   "  nola config reload              re-read flags.txt now\n"
                   "  nola config file                show the flags.txt path\n"
                   "  nola config cli                 show startup-only command-line options\n"
                   "All known options can be changed live and persist to flags.txt.\n"
                   "Host-config adoption may override a shared option while connected\n"
                   "to a host.";
        }
        if (t == "debug" || t == "dbg")
        {
            return "NOLA debug:\n"
                   "  nola debug tptohost          teleport local player to the host\n"
                   "  nola debug tphosttome        client: request the host to teleport to your position\n"
                   "  nola debug tpto [client]     teleport local player to a connected peer (pid or sid; omit if only 1)\n"
                   "  nola debug tpto<client>      shorthand for tpto <client> (e.g. nola debug tpto1)\n"
                   "  nola debug peers             list connected peers (pid, role, sid, state, pos, dist)\n"
                   "  nola debug pos               print local player position and yaw\n"
                   "  nola debug anoms [radius]    list nearby anomalies within radius cm (default 3000)\n"
                   "  nola debug vault push        client: push inventory snapshot to host vault now";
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
            auto curLevelName = []() -> const char* {
#ifndef S2M_CONSOLE_PURE
                return nola::log_level_name(x0::log_level());
#else
                return nola::diag::enabled() ? "debug" : "info";
#endif
            };
            if (action.empty() || action == "status")
            {
                say(std::string("NOLA diagnostics:\n  level: ") + curLevelName() + "\n  state: " + (nola::diag::enabled() ? "ON" : "OFF") + "\n  output: UE4SS.log\n  clear: nola logging off");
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
                x0::set_log_level(x0::LogLevel::Debug);
                std::string out = config_command("nola config set nlogdebug 1");
                saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
                say("NOLA diagnostics:\n  level: debug\n  state: ON\n  output: UE4SS.log\n  persistent: " + saved + "\n  disable: nola logging off");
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
                nola::LogLevel cfgLvl = nola::LogLevel::Info;
                if (nola::parse_log_level(x0::fs("nloglvl", "info"), cfgLvl) && cfgLvl == nola::LogLevel::Debug)
                    out = config_command("nola config set nloglvl info");
                x0::in::sync_log_flags();
                saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
                say(had ? std::string("NOLA diagnostics:\n  level: ") + curLevelName() + "\n  state: OFF\n  dumped: keyed totals to UE4SS.log\n  persistent: " + saved + "\n  enable: nola logging debug"
                        : std::string("NOLA diagnostics:\n  level: ") + curLevelName() + "\n  state: OFF\n  persistent: " + saved + "\n  enable: nola logging debug");
                return true;
            }
            std::string modeArg = (action == "level" && parts.size() >= 4) ? lower(parts[3]) : action;
            nola::LogLevel targetLvl = nola::LogLevel::Info;
            if ((action == "level" && parts.size() >= 4 && nola::parse_log_level(modeArg, targetLvl)) ||
                (action != "level" && action != "off" && nola::parse_log_level(modeArg, targetLvl)))
            {
                const char* cname = nola::log_level_name(targetLvl);
                if (targetLvl == nola::LogLevel::Debug)
                {
                    nola::diag::set_enabled(true);
                    std::string saved = "test build (not persisted)";
#ifndef S2M_CONSOLE_PURE
                    x0::set_log_level(x0::LogLevel::Debug);
                    std::string out = config_command("nola config set nloglvl debug");
                    saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
                    say("NOLA diagnostics:\n  level: debug\n  state: ON\n  output: UE4SS.log\n  persistent: " + saved + "\n  disable: nola logging off");
                    return true;
                }
                bool was = nola::diag::enabled();
                if (was && !nola::diag::empty()) nola::diag::summary();
                nola::diag::set_enabled(false);
                std::string saved = "test build (not persisted)";
#ifndef S2M_CONSOLE_PURE
                if (x0::fi("nlogdebug", 0) != 0) config_command("nola config set nlogdebug 0");
                std::string out = config_command(std::string("nola config set nloglvl ") + cname);
                x0::in::sync_log_flags();
                saved = out.find("saved:") != std::string::npos ? "saved" : "save failed";
#endif
                say(std::string("NOLA diagnostics:\n  level: ") + cname + "\n  state: OFF\n  output: UE4SS.log\n  persistent: " + saved);
                return true;
            }
            say(nola_help("logging"));
            return true;
        }
#ifndef S2M_CONSOLE_PURE
        if (sub == "clock")
        {
            s2m_session_clock_ping();
            char b[1024] = {};
            s2m_session_clock_state(b, (int)sizeof b);
            say(std::string("NOLA clock:\n  ") + b);
            return true;
        }
        if (sub == "perf")
        {
            const std::string action = parts.size() >= 3 ? lower(parts[2]) : "top";
            if (action == "help") { say(nola_help("perf")); return true; }
            say(s2m_console::perf_command(action));
            return true;
        }
        if (sub == "emresume")
        {
            bool ok = s2m_session_em_resume_manual();
            say(std::string("NOLA emresume: XResumeScheduledEmission ok=") + (ok ? "true" : "false"));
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
        if (sub == "peers" || sub == "peer")
        {
            say(s2m_console::peers_command(parts));
            return true;
        }
        if (sub == "debug" || sub == "dbg")
        {
            say(s2m_console::debug_command(parts));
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
#include "nola_seh.h"

using namespace RC;
#include "s2x_hot.h"

namespace s2m_console
{
    std::string perf_command(std::string_view action)
    {
        return x0::in::perf_report(action);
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

        bool remove_flag_line(const std::string& key, std::string& err)
        {
            const std::wstring path = x0::bridge_file(L"flags.txt");
            std::string text;
            if (!x0::read_text(path, text))
            {
                int rerr = x0::last_io_error();
                if (rerr == 0 || rerr == ERROR_FILE_NOT_FOUND || rerr == ERROR_PATH_NOT_FOUND) return true;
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
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line_key(line) == key)
                {
                    removed = true;
                }
                else
                {
                    out += line;
                    if (has_nl) out += '\n';
                }
                if (!has_nl) break;
                pos = nl + 1;
            }
            if (!removed) return true;
            if (!x0::write_text(path, out, true))
            {
                err = "write failed, win32=" + std::to_string(x0::last_io_error());
                return false;
            }
            return true;
        }

        bool valid_peer_addr(const std::string& s)
        {
            if (s.empty() || s.size() > 128) return false;
            for (unsigned char c : s)
                if (!(std::isalnum(c) || c == '.' || c == '-' || c == '_' || c == ':')) return false;
            return true;
        }

        std::string format_peer_list(const std::vector<std::string>& ps)
        {
            if (ps.empty()) return "NOLA peers: none configured (add with: nola peers add <addr>)";
            std::string out;
            for (size_t i = 0; i < ps.size(); ++i)
            {
                if (i) out += '\n';
                out += "[" + std::to_string(i + 1) + "]: " + ps[i];
            }
            return out;
        }

        std::string join_peers_csv(const std::vector<std::string>& ps)
        {
            std::string csv;
            for (size_t i = 0; i < ps.size(); ++i)
            {
                if (i) csv += ',';
                csv += ps[i];
            }
            return csv;
        }

        constexpr size_t kDbgDcMax = 512;
        constexpr size_t kDbgDaMax = 480;
        constexpr double kDbgPubSecs = 2.5;
        constexpr double kDbgTimeoutSecs = 5.0;

        bool read_tarray_num(const x0::Ref& obj, const char* propName, int32_t& outNum)
        {
            int64_t off = x0::prop_off(obj, propName);
            if (off < 0) return false;
            uint64_t addr = obj.address();
            if (addr < 0x10000) return false;
            struct RawArr
            {
                uint64_t data;
                int32_t num;
                int32_t max;
            } arr{};
            if (!rd_seh(reinterpret_cast<const void*>(addr + (uint64_t)off), &arr, sizeof arr)) return false;
            if (arr.num < 0 || arr.num > arr.max || arr.max > 1000000) return false;
            if (arr.num > 0 && arr.data < 0x10000) return false;
            outNum = arr.num;
            return true;
        }

        x0::Ref local_pawn_ref()
        {
            x0::Ref pc = x0::first_of(L"PC");
            if (!pc) pc = x0::first_of(L"PlayerController");
            x0::Ref pw;
            if (pc && x0::prop<x0::Ref>(pc, "Pawn", pw) && pw.valid()) return pw;
            pw = x0::first_of(L"BP_Stalker2Character_C");
            return pw.valid() ? pw : x0::Ref{};
        }

        bool da_safe_char(unsigned char c)
        {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == ' ' || c == '_' || c == '.' || c == ',' || c == ':' || c == '=' || c == '+' || c == '-';
        }

        std::string pct_encode(std::string_view s, size_t maxOut)
        {
            static constexpr char kHex[] = "0123456789ABCDEF";
            std::string out;
            out.reserve(std::min(s.size(), maxOut));
            for (unsigned char c : s)
            {
                if (da_safe_char(c))
                {
                    if (out.size() + 1 > maxOut) break;
                    out.push_back((char)c);
                }
                else
                {
                    if (out.size() + 3 > maxOut) break;
                    out.push_back('%');
                    out.push_back(kHex[(c >> 4) & 0xF]);
                    out.push_back(kHex[c & 0xF]);
                }
            }
            return out;
        }

        int hex_val(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            return -1;
        }

        std::string pct_decode(std::string_view s)
        {
            std::string out;
            out.reserve(s.size());
            for (size_t i = 0; i < s.size(); ++i)
            {
                if (s[i] == '%' && i + 2 < s.size())
                {
                    int hi = hex_val(s[i + 1]);
                    int lo = hex_val(s[i + 2]);
                    if (hi >= 0 && lo >= 0)
                    {
                        out.push_back((char)((hi << 4) | lo));
                        i += 2;
                        continue;
                    }
                }
                out.push_back(s[i]);
            }
            return out;
        }

        bool parse_u32_strict(std::string_view s, uint32_t& out)
        {
            if (s.empty() || s.size() > 10) return false;
            uint64_t acc = 0;
            for (char c : s)
            {
                if (c < '0' || c > '9') return false;
                acc = acc * 10u + (uint64_t)(c - '0');
                if (acc > 0xFFFFFFFFull) return false;
            }
            out = (uint32_t)acc;
            return true;
        }

        bool parse_double_strict(std::string_view s, double& out)
        {
            if (s.empty() || s.size() > 64) return false;
            if (std::isspace((unsigned char)s.front()) || std::isspace((unsigned char)s.back())) return false;
            std::string tmp(s);
            char* end = nullptr;
            double v = std::strtod(tmp.c_str(), &end);
            if (!end || end != tmp.c_str() + tmp.size()) return false;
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
            for (auto& slot : g_dbgHost) slot = DbgHostSlot{};
        }

        std::string dbg_client_out()
        {
            if (!x0::is_client() || !g_dbgCli.pending || g_dbgCli.payload.empty()) return {};
            if (x0::now() > g_dbgCli.sendUntil) return {};
            return g_dbgCli.payload;
        }

        std::string dbg_host_out(int v)
        {
            if (!x0::is_host() || v < 0 || v >= x0::kMaxClients) return {};
            const DbgHostSlot& slot = g_dbgHost[v];
            if (slot.ackPayload.empty() || x0::now() > slot.ackUntil) return {};
            const x0::Peer& p = x0::peer(v);
            if (p.loopback || !p.live || p.state != x0::Peer::up || p.id.empty() || p.id != slot.peerId) return {};
            return slot.ackPayload;
        }

        void dbg_client_rx(std::string_view val)
        {
            if (!x0::is_client() || val.empty() || val.size() > kDbgDaMax - 4) return;
            const size_t p1 = val.find('|');
            if (p1 == std::string_view::npos) return;
            const size_t p2 = val.find('|', p1 + 1);
            if (p2 == std::string_view::npos) return;
            uint32_t seq = 0;
            if (!parse_u32_strict(val.substr(0, p1), seq) || seq == 0) return;
            const std::string_view status = val.substr(p1 + 1, p2 - p1 - 1);
            if (status != "ok" && status != "err") return;
            if (!g_dbgCli.pending || seq != g_dbgCli.pendingSeq) return;
            const std::string msg = pct_decode(val.substr(p2 + 1));
            const double dt = x0::now() - g_dbgCli.sentAt;
            g_dbgCli.pending = false;
            g_dbgCli.sendUntil = 0.0;
            g_dbgCli.timeoutAt = 0.0;
            g_dbgCli.payload.clear();
            x0::logf("console.dbg_ack seq=%u ok=%d rtt_s=%.2f msg=%s",
                     seq, status == "ok" ? 1 : 0, dt, lf_q(msg).c_str());
        }

        void dbg_host_rx(int v, std::string_view val)
        {
            if (v < 0 || v >= x0::kMaxClients) return;
            const x0::Peer& p = x0::peer(v);
            if (!x0::is_host() || p.loopback || !p.live || p.state != x0::Peer::up || p.id.empty()) return;
            if (val.empty() || val.size() > kDbgDcMax - 4) return;

            DbgHostSlot& slot = g_dbgHost[v];
            if (slot.peerId != p.id)
            {
                slot = DbgHostSlot{};
                slot.peerId = p.id;
            }

            const size_t p1 = val.find('|');
            if (p1 == std::string_view::npos) return;
            const size_t p2 = val.find('|', p1 + 1);
            if (p2 == std::string_view::npos) return;
            uint32_t seq = 0;
            if (!parse_u32_strict(val.substr(0, p1), seq) || seq == 0) return;

            const double now = x0::now();
            if (seq < slot.lastSeq) return;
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
                x0::logf(x0::LogLevel::Warn, "console.dbg_rx ok=0 why=unknown_op view=%d peer=%s seq=%u op=%s",
                         v, lf_q(p.id).c_str(), seq, lf_q(op).c_str());
                reply_da(false, "unknown_op");
                return;
            }

            auto f = x0::split(args, ',', true);
            double x = 0.0, y = 0.0, z = 0.0, yaw = 0.0;
            if (f.size() != 4 || !parse_double_strict(f[0], x) || !parse_double_strict(f[1], y) ||
                !parse_double_strict(f[2], z) || !parse_double_strict(f[3], yaw))
            {
                x0::logf(x0::LogLevel::Warn, "console.dbg_rx ok=0 why=bad_args view=%d peer=%s seq=%u op=tp", v, lf_q(p.id).c_str(), seq);
                reply_da(false, "bad_args");
                return;
            }

            x0::logf("console.dbg_rx act=tp view=%d peer=%s seq=%u x=%.0f y=%.0f z=%.0f yaw=%.0f",
                     v, lf_q(p.id).c_str(), seq, x, y, z, yaw);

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
            const char* method = longDist ? "pull_now" : "K2_TeleportTo";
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
            x0::logf("console.dbg_tp ok=%d method=%s seq=%u dist_cm=%.0f old=%.0f,%.0f,%.0f dst=%.0f,%.0f,%.0f new=%.0f,%.0f,%.0f",
                     ok ? 1 : 0, method, seq, dist,
                     oldPos.x, oldPos.y, oldPos.z, x, y, z, newPos.x, newPos.y, newPos.z);

            char msg[240];
            std::snprintf(msg, sizeof msg, "method=%s dist=%.0fm pos=%.0f,%.0f,%.0f",
                          method, dist / 100.0, newPos.x, newPos.y, newPos.z);
            reply_da(ok, msg);
        }

        void dbg_tick()
        {
            if (!x0::is_client()) return;
            if (g_dbgCli.pending && x0::now() >= g_dbgCli.timeoutAt)
            {
                x0::logf(x0::LogLevel::Warn, "console.dbg_timeout seq=%u wait_s=%.1f",
                         g_dbgCli.pendingSeq, kDbgTimeoutSecs);
                g_dbgCli.pending = false;
                g_dbgCli.sendUntil = 0.0;
                g_dbgCli.timeoutAt = 0.0;
                g_dbgCli.payload.clear();
            }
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
            const std::string arg = a.size() > base + 1 ? lower(a[base + 1]) : "";
            const bool showAll = (arg == "all");
            const bool userOnly = arg.empty();
            const std::string prefix = (showAll || userOnly) ? "" : arg;
            std::vector<std::string> rows;
            for (auto& [k, e] : F.m)
            {
                if (userOnly && e.scope != "user") continue;
                if (!prefix.empty() && k.rfind(prefix, 0) != 0) continue;
                rows.push_back("  " + k + "=" + e.v.str());
            }
            std::sort(rows.begin(), rows.end());
            std::string out = userOnly ? "NOLA config (user options):\n" : "NOLA config:\n";
            if (rows.empty()) out += "  no matching options\n";
            else for (auto& r : rows) { out += r; out += '\n'; }
            if (userOnly) out += "  (use 'nola config list all' or 'nola config list <prefix>' to see all options)\n";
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
                return "console.cfg_set key=" + key + " req=" + lf_q(v.str()) + " eff=" + lf_q(after.str()) + " adopted=" + (adopted ? "1" : "0");
            });
            return out;
        }
        return "NOLA config:\n  unknown action '" + sub + "'\n" + nola_help("config");
    }

    std::string peers_command(const std::vector<std::string>& parts)
    {
        std::vector<std::string> ps = nola::peers(x0::fs("netpeer", ""));
        if (parts.size() < 3) return format_peer_list(ps);
        const std::string act = lower(parts[2]);
        if (act == "help") return nola_help("peers");
        if (act == "list" || act == "ls") return format_peer_list(ps);

        auto save_peers = [&](const std::vector<std::string>& next, const std::string& note) -> std::string {
            const std::string csv = join_peers_csv(next);
            x0::fset("netpeer", x0::Val::S(csv), "console");
            std::string err;
            bool ok = next.empty() ? remove_flag_line("netpeer", err) : persist_flag("netpeer", x0::Val::S(csv), err);
            std::string out = note + "\n" + format_peer_list(next);
            if (!ok) out += "\nsave error: " + err;
            return out;
        };

        if (act == "add")
        {
            if (parts.size() < 4) return "NOLA peers: usage: nola peers add <addr...>";
            std::vector<std::string> toAdd;
            for (size_t i = 3; i < parts.size(); ++i)
            {
                for (const auto& tok : nola::peers(parts[i]))
                {
                    if (!valid_peer_addr(tok))
                        return "NOLA peers: invalid address '" + tok + "' (use letters, digits, . - _ :)";
                    toAdd.push_back(tok);
                }
            }
            if (toAdd.empty()) return "NOLA peers: no valid addresses provided";
            // Replace untouched default loopback placeholder when adding a non-loopback peer.
            if (ps.size() == 1 && ps[0] == "127.0.0.1")
            {
                bool addingLoop = false;
                for (const auto& a : toAdd) if (a == "127.0.0.1") addingLoop = true;
                if (!addingLoop)
                {
                    std::string ftxt;
                    bool explicitInFile = false;
                    if (x0::read_text(x0::bridge_file(L"flags.txt"), ftxt))
                    {
                        size_t pos = 0;
                        while (pos < ftxt.size())
                        {
                            size_t nl = ftxt.find('\n', pos);
                            std::string ln = ftxt.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
                            if (line_key(ln) == "netpeer") { explicitInFile = true; break; }
                            if (nl == std::string::npos) break;
                            pos = nl + 1;
                        }
                    }
                    if (!explicitInFile) ps.clear();
                }
            }
            int added = 0;
            for (const auto& a : toAdd)
            {
                bool dup = false;
                for (const auto& x : ps) if (x == a) { dup = true; break; }
                if (!dup) { ps.push_back(a); ++added; }
            }
            if (added == 0) return "NOLA peers: already listed\n" + format_peer_list(ps);
            return save_peers(ps, "NOLA peers: added " + std::to_string(added));
        }

        if (act == "remove" || act == "rm" || act == "del" || act == "delete")
        {
            if (parts.size() < 4) return "NOLA peers: usage: nola peers remove <index|addr>";
            const std::string& arg = parts[3];
            bool allDigits = !arg.empty();
            for (unsigned char c : arg) if (!std::isdigit(c)) allDigits = false;
            size_t idx = std::string::npos;
            if (allDigits)
            {
                long long n = std::atoll(arg.c_str());
                if (n >= 1 && (size_t)n <= ps.size()) idx = (size_t)(n - 1);
                else return "NOLA peers: index " + arg + " out of range (1.." + std::to_string(ps.size()) + ")";
            }
            else
            {
                for (size_t i = 0; i < ps.size(); ++i)
                    if (ps[i] == arg) { idx = i; break; }
                if (idx == std::string::npos)
                    return "NOLA peers: '" + arg + "' not found\n" + format_peer_list(ps);
            }
            std::string gone = ps[idx];
            ps.erase(ps.begin() + (std::ptrdiff_t)idx);
            return save_peers(ps, "NOLA peers: removed " + gone);
        }

        if (act == "clear")
        {
            if (ps.empty()) return "NOLA peers: already empty";
            ps.clear();
            return save_peers(ps, "NOLA peers: cleared");
        }

        if (act == "join")
        {
            if (parts.size() < 4) return "NOLA peers: usage: nola peers join <index>";
            const std::string& arg = parts[3];
            bool allDigits = !arg.empty();
            for (unsigned char c : arg) if (!std::isdigit(c)) allDigits = false;
            if (!allDigits) return "NOLA peers: expected 1-based index (e.g. nola peers join 1)";
            long long n = std::atoll(arg.c_str());
            if (n < 1 || (size_t)n > ps.size())
                return "NOLA peers: index " + arg + " out of range (1.." + std::to_string(ps.size()) + ")";
            return s2m_menu::console("nola join " + ps[(size_t)(n - 1)]);
        }

        return "NOLA peers: unknown action '" + parts[2] + "'\n" + nola_help("peers");
    }

    std::string debug_command(const std::vector<std::string>& parts)
    {
        if (parts.size() < 3) return nola_help("debug");
        const std::string rawAct = parts[2];
        const std::string act = lower(rawAct);
        if (act == "help") return nola_help("debug");

        auto local_pawn = []() -> x0::Ref { return local_pawn_ref(); };

        auto tp_to = [&](double x, double y, double z, double yaw, const std::string& label) -> std::string {
            x0::Ref pw = local_pawn();
            if (!pw) return "NOLA debug: local player pawn not found (not in world?)";
            if (!x0::in_world(x, y, z))
            {
                char b[160];
                std::snprintf(b, sizeof b, "NOLA debug: %s position %.0f,%.0f,%.0f is out of world bounds", label.c_str(), x, y, z);
                return b;
            }
            bool ok = s2m_travel_pull_now(x, y, z, yaw, "nola debug " + label);
            const char* how = "tpfloor";
            if (!ok)
            {
                x0::Call c(pw, L"K2_TeleportTo");
                c.v(L"DestLocation", x0::Vec3{x, y, z + 60.0}).r(L"DestRotation", x0::Rot{0.0, yaw, 0.0});
                ok = c.run() && c.rb();
                how = "direct";
            }
            char b[240];
            std::snprintf(b, sizeof b, "NOLA debug: teleport to %s (%.0f,%.0f,%.0f) %s (%s)",
                          label.c_str(), x, y, z, ok ? "OK" : "FAILED", how);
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
                const x0::Peer& p = x0::peer(v);
                const x0::Snap& s = x0::remote(v);
                if (p.state == x0::Peer::none && !s.ok) continue;
                PeerRow r;
                r.view = v;
                r.pid = x0::view_pid(v);
                if (r.pid < 0) r.pid = p.pid;
                r.role = p.role.empty() ? (r.pid == 0 ? "host" : "client") : p.role;
                r.sid = p.sid;
                r.state = p.state;
                r.live = p.live;
                r.hasPos = s.ok && s.has_pos;
                if (r.hasPos) { r.x = s.x; r.y = s.y; r.z = s.z; r.yaw = s.yaw; }
                out.push_back(std::move(r));
            }
            return out;
        };

        if (act == "pos")
        {
            x0::Ref pw = local_pawn();
            if (!pw) return "NOLA debug pos: local pawn not found";
            x0::Vec3 v{};
            x0::Rot rot{};
            if (!x0::call_v(pw, L"K2_GetActorLocation", v)) return "NOLA debug pos: K2_GetActorLocation failed";
            x0::Call cr(pw, L"K2_GetActorRotation");
            if (cr.run()) cr.rr(rot);
            char b[160];
            std::snprintf(b, sizeof b, "NOLA debug pos: role=%s pid=%d pos=%.0f,%.0f,%.0f yaw=%.1f",
                          x0::role().c_str(), x0::my_pid(), v.x, v.y, v.z, rot.yaw);
            return b;
        }

        if (act == "peers")
        {
            auto rows = list_peers();
            if (rows.empty()) return "NOLA debug peers: none connected";
            x0::Vec3 lp{};
            bool hasLp = false;
            x0::Ref pw = local_pawn();
            if (pw && x0::call_v(pw, L"K2_GetActorLocation", lp)) hasLp = true;
            std::string out = "NOLA debug peers (" + std::to_string(rows.size()) + "):";
            for (const auto& r : rows)
            {
                const char* st = r.state == x0::Peer::up ? "up" : (r.state == x0::Peer::silent ? "silent" : "none");
                char b[280];
                if (r.hasPos && hasLp)
                {
                    double dm = std::sqrt((r.x - lp.x) * (r.x - lp.x) + (r.y - lp.y) * (r.y - lp.y) + (r.z - lp.z) * (r.z - lp.z)) / 100.0;
                    std::snprintf(b, sizeof b, "\n  pid=%d view=%d role=%s sid=%s state=%s live=%d pos=%.0f,%.0f,%.0f dist=%.1fm",
                                  r.pid, r.view, r.role.c_str(), r.sid.empty() ? "-" : r.sid.c_str(), st, r.live ? 1 : 0, r.x, r.y, r.z, dm);
                }
                else if (r.hasPos)
                    std::snprintf(b, sizeof b, "\n  pid=%d view=%d role=%s sid=%s state=%s live=%d pos=%.0f,%.0f,%.0f",
                                  r.pid, r.view, r.role.c_str(), r.sid.empty() ? "-" : r.sid.c_str(), st, r.live ? 1 : 0, r.x, r.y, r.z);
                else
                    std::snprintf(b, sizeof b, "\n  pid=%d view=%d role=%s sid=%s state=%s live=%d pos=-",
                                  r.pid, r.view, r.role.c_str(), r.sid.empty() ? "-" : r.sid.c_str(), st, r.live ? 1 : 0);
                out += b;
            }
            return out;
        }

        if (act == "vault")
        {
            const std::string va = parts.size() >= 4 ? lower(parts[3]) : "";
            if (va == "push")
            {
                if (!x0::is_client()) return "NOLA debug vault: push is client-only";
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
            if (!pw) return "NOLA debug anoms: local pawn not found";
            x0::Vec3 lp{};
            if (!x0::call_v(pw, L"K2_GetActorLocation", lp)) return "NOLA debug anoms: K2_GetActorLocation failed";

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
            for (const x0::Ref& a : all)
            {
                if (!a.valid()) continue;
                x0::Vec3 q{};
                if (!x0::call_v(a, L"K2_GetActorLocation", q)) continue;
                const double dx = q.x - lp.x, dy = q.y - lp.y, dz = q.z - lp.z;
                const double d2 = dx * dx + dy * dy + dz * dz;
                if (d2 > r2) continue;
                AnomRow row;
                row.dist = std::sqrt(d2);
                row.ref = a;
                row.pos = q;
                row.cls = x0::class_name(a);
                hits.push_back(std::move(row));
            }
            std::sort(hits.begin(), hits.end(), [](const AnomRow& a, const AnomRow& b) { return a.dist < b.dist; });
            const size_t show = std::min<size_t>(hits.size(), 25);

            char hdr[160];
            if (hits.empty())
            {
                std::snprintf(hdr, sizeof hdr, "NOLA debug anoms (r=%.0fcm, matched=0/%zu): none in range", radius, all.size());
                return hdr;
            }
            std::snprintf(hdr, sizeof hdr, "NOLA debug anoms (r=%.0fcm, matched=%zu/%zu, showing=%zu):", radius, hits.size(), all.size(), show);
            std::string out = hdr;
            for (size_t i = 0; i < show; ++i)
            {
                const AnomRow& h = hits[i];
                char b[256];
                std::snprintf(b, sizeof b, "\n  [%zu] %.0fcm %s pos=%.0f,%.0f,%.0f",
                              i + 1, h.dist, h.cls.empty() ? "?" : h.cls.c_str(), h.pos.x, h.pos.y, h.pos.z);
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
                        if (x0::call_v(meshComp, L"K2_GetComponentScale", sc) || x0::prop<x0::Vec3>(meshComp, "RelativeScale3D", sc))
                        {
                            char sb[96];
                            std::snprintf(sb, sizeof sb, " scale=%.2f,%.2f,%.2f", sc.x, sc.y, sc.z);
                            out += sb;
                        }
                        else out += " scale=?";
                    }
                    else out += " scale=null";

                    int32_t pNum = -1;
                    if (read_tarray_num(h.ref, "Particles", pNum))
                    {
                        out += " particles=";
                        out += std::to_string(pNum);
                    }
                    else out += " particles=?";

                    x0::Ref expFx, expSfx;
                    out += " expFx=";
                    if (x0::prop<x0::Ref>(h.ref, "ExplosionParticle", expFx)) out += expFx.valid() ? "1" : "0";
                    else out += "?";
                    out += " expSfx=";
                    if (x0::prop<x0::Ref>(h.ref, "ExplosionSoundEvent", expSfx)) out += expSfx.valid() ? "1" : "0";
                    else out += "?";
                }
            }
            return out;
        }

        if (act == "tptohost")
        {
            if (x0::is_host()) return "NOLA debug tptohost: you are the host";
            auto rows = list_peers();
            const PeerRow* host = nullptr;
            for (const auto& r : rows)
                if (r.pid == 0 || lower(r.role) == "host") { host = &r; break; }
            if (!host && !rows.empty()) host = &rows[0];
            if (!host || host->state != x0::Peer::up) return "NOLA debug tptohost: host not connected";
            if (!host->hasPos) return "NOLA debug tptohost: host position not available yet";
            return tp_to(host->x, host->y, host->z, host->yaw, "host");
        }

        if (act == "tphosttome")
        {
            if (!x0::is_client()) return "NOLA debug tphosttome: tphosttome is client-only";
            const x0::Peer& hp = x0::peer(0);
            if (hp.state != x0::Peer::up) return "NOLA debug tphosttome: host not connected";
            x0::Ref pw = local_pawn();
            if (!pw) return "NOLA debug tphosttome: local pawn not found (not in world?)";
            x0::Vec3 loc{};
            x0::Rot rot{};
            if (!x0::call_v(pw, L"K2_GetActorLocation", loc)) return "NOLA debug tphosttome: K2_GetActorLocation failed";
            x0::Call cr(pw, L"K2_GetActorRotation");
            if (cr.run()) cr.rr(rot);
            if (!std::isfinite(loc.x) || !std::isfinite(loc.y) || !std::isfinite(loc.z) || !std::isfinite(rot.yaw))
                return "NOLA debug tphosttome: local pawn coordinates are not finite";

            uint32_t seq = ++g_dbgCli.seq;
            if (seq == 0) seq = ++g_dbgCli.seq;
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
            std::snprintf(msg, sizeof msg, "NOLA debug tphosttome: sent seq=%u to host (dst=%.1f,%.1f,%.1f yaw=%.1f); awaiting host ACK",
                          seq, loc.x, loc.y, loc.z, rot.yaw);
            x0::logf("console.dbg_tx act=tp seq=%u x=%.1f y=%.1f z=%.1f yaw=%.1f", seq, loc.x, loc.y, loc.z, rot.yaw);
            return msg;
        }

        if (act == "tpto" || act.rfind("tpto", 0) == 0)
        {
            std::string target;
            if (act == "tpto") target = parts.size() >= 4 ? parts[3] : "";
            else target = rawAct.substr(4);
            if (!target.empty() && target[0] == '$') target.erase(target.begin());
            const std::string tl = lower(target);

            auto rows = list_peers();
            if (rows.empty()) return "NOLA debug tpto: no connected peers (check: nola status)";

            const PeerRow* pick = nullptr;
            if (tl.empty())
            {
                if (rows.size() == 1) pick = &rows[0];
                else return "NOLA debug tpto: multiple peers connected; specify pid or sid (see: nola status)";
            }
            else if (tl == "host")
            {
                if (x0::is_host()) return "NOLA debug tpto: you are the host";
                for (const auto& r : rows)
                    if (r.pid == 0 || lower(r.role) == "host") { pick = &r; break; }
            }
            else
            {
                // Strip optional "pid", "p", "client", "player" prefix to parse numeric pid
                std::string num = tl;
                if (num.rfind("client", 0) == 0) num = num.substr(6);
                else if (num.rfind("player", 0) == 0) num = num.substr(6);
                else if (num.rfind("pid", 0) == 0) num = num.substr(3);
                else if (num.size() > 1 && num[0] == 'p' && std::isdigit((unsigned char)num[1])) num = num.substr(1);
                if (!num.empty() && num[0] == '=') num.erase(num.begin());

                bool allDigits = !num.empty();
                for (char c : num) if (!std::isdigit((unsigned char)c)) allDigits = false;
                if (allDigits)
                {
                    int wantPid = std::atoi(num.c_str());
                    for (const auto& r : rows)
                        if (r.pid == wantPid) { pick = &r; break; }
                }
                if (!pick)
                {
                    // Exact or prefix match on peer SID
                    for (const auto& r : rows)
                        if (!r.sid.empty() && lower(r.sid) == tl) { pick = &r; break; }
                }
                if (!pick)
                {
                    for (const auto& r : rows)
                        if (!r.sid.empty() && lower(r.sid).rfind(tl, 0) == 0) { pick = &r; break; }
                }
            }

            if (!pick)
            {
                std::string avail;
                for (const auto& r : rows)
                {
                    if (!avail.empty()) avail += ", ";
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
        x0::on_tag_view(x0::Mod::x0, "DC", [](std::string_view val, const x0::Snap&, int v) { dbg_host_rx(v, val); });
        x0::on_tag(x0::Mod::x0, "DA", [](std::string_view val, const x0::Snap&) { dbg_client_rx(val); });
        x0::every(x0::Mod::x0, "dbgremTick", x0::Rate::t100, [] { dbg_tick(); });
        x0::on_role(x0::Mod::x0, [](const std::string&, const std::string&) { dbg_reset(); });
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
        x0::in::sync_log_flags();
        s2m_console::dbg_init();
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
        x0::logf(ok ? x0::LogLevel::Info : x0::LogLevel::Error, "console.reg ok=%d cmds=s2q,nola err=%s", ok ? 1 : 0, err.empty() ? "none" : s2m_console::lf_q(err).c_str());
    }
    ::x0::ModReg g_console_reg(::x0::Mod::x0, "console", &console_init);
}
#endif
