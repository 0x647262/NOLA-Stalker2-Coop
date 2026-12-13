#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace s2m_console
{

struct Token
{
    std::string text;
    size_t raw_begin = 0;
    size_t raw_end = 0;
    bool quoted = false;
};

inline std::string lower(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return s;
}

inline std::string lower_sv(std::string_view s)
{
    return lower(std::string(s));
}

inline std::vector<Token> tokenize(std::string_view full)
{
    auto is_ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    std::vector<Token> out;
    const size_t n = full.size();
    size_t i = 0;
    while (i < n)
    {
        while (i < n && is_ws(full[i]))
            ++i;
        if (i >= n)
            break;
        Token tok;
        tok.raw_begin = i;
        while (i < n && !is_ws(full[i]))
        {
            const char c = full[i];
            if (c == '"' || c == '\'')
            {
                const char q = c;
                tok.quoted = true;
                ++i;
                while (i < n && full[i] != q)
                {
                    if (full[i] == '\\' && i + 1 < n && (full[i + 1] == q || full[i + 1] == '\\'))
                    {
                        tok.text.push_back(full[i + 1]);
                        i += 2;
                        continue;
                    }
                    tok.text.push_back(full[i++]);
                }
                if (i < n && full[i] == q)
                    ++i;
            }
            else
            {
                tok.text.push_back(c);
                ++i;
            }
        }
        tok.raw_end = i;
        out.push_back(std::move(tok));
    }
    return out;
}

inline std::vector<std::string> words(std::string_view full)
{
    auto toks = tokenize(full);
    std::vector<std::string> out;
    out.reserve(toks.size());
    for (auto &t : toks)
        out.push_back(std::move(t.text));
    return out;
}

inline std::string raw_remainder_after(std::string_view full, size_t skipTokens)
{
    auto is_ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    size_t b = 0;
    if (skipTokens > 0)
    {
        auto toks = tokenize(full);
        if (skipTokens >= toks.size())
            return {};
        if (toks.size() == skipTokens + 1 && toks[skipTokens].quoted)
            return toks[skipTokens].text;
        b = toks[skipTokens].raw_begin;
    }
    else
    {
        while (b < full.size() && is_ws(full[b]))
            ++b;
    }
    size_t e = full.size();
    while (e > b && is_ws(full[e - 1]))
        --e;
    return std::string(full.substr(b, e - b));
}

inline std::string cmd_name(std::string_view full)
{
    auto toks = tokenize(full);
    if (toks.size() > 1)
        return toks[0].text;
    return std::string(full);
}

inline std::string sanitize_cmd_raw(std::string_view full, size_t maxBytes = 160)
{
    std::string out;
    out.reserve(std::min(full.size(), maxBytes));
    bool prevSpace = true;
    for (unsigned char c : full)
    {
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ')
        {
            if (!prevSpace && out.size() < maxBytes)
            {
                out.push_back(' ');
                prevSpace = true;
            }
            continue;
        }
        if (c < 0x20 || c == 0x7F)
            continue;
        if (out.size() >= maxBytes)
            break;
        out.push_back(static_cast<char>(c));
        prevSpace = false;
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80)
        out.pop_back();
    if (!out.empty() && (static_cast<unsigned char>(out.back()) & 0x80) != 0)
    {
        unsigned char lead = static_cast<unsigned char>(out.back());
        size_t need = (lead >= 0xF0) ? 4 : (lead >= 0xE0) ? 3 : (lead >= 0xC2) ? 2 : 1;
        if (need > 1)
            out.pop_back();
    }
    return out;
}

enum class Verb : uint8_t
{
    help = 0,
    status,
    mods,
    host,
    join,
    leave,
    peer,
    scan,
    name,
    config,
    difficulty,
    log,
    perf,
    debug,
    clock,
    emresume,
    rearm,
};

struct CmdSpec
{
    const char *canonical;
    Verb verb;
    const char *aliases[4];
};

inline constexpr CmdSpec kCmdSpecs[] = {
    {"status", Verb::status, {"st", nullptr, nullptr, nullptr}},
    {"mods", Verb::mods, {nullptr, nullptr, nullptr, nullptr}},
    {"host", Verb::host, {nullptr, nullptr, nullptr, nullptr}},
    {"join", Verb::join, {nullptr, nullptr, nullptr, nullptr}},
    {"leave", Verb::leave, {"off", "disconnect", nullptr, nullptr}},
    {"peer", Verb::peer, {"peers", nullptr, nullptr, nullptr}},
    {"scan", Verb::scan, {nullptr, nullptr, nullptr, nullptr}},
    {"name", Verb::name, {nullptr, nullptr, nullptr, nullptr}},
    {"config", Verb::config, {"cfg", nullptr, nullptr, nullptr}},
    {"difficulty", Verb::difficulty, {nullptr, nullptr, nullptr, nullptr}},
    {"log", Verb::log, {"logging", nullptr, nullptr, nullptr}},
    {"perf", Verb::perf, {nullptr, nullptr, nullptr, nullptr}},
    {"debug", Verb::debug, {"dbg", nullptr, nullptr, nullptr}},
    {"clock", Verb::clock, {nullptr, nullptr, nullptr, nullptr}},
    {"emresume", Verb::emresume, {nullptr, nullptr, nullptr, nullptr}},
    {"rearm", Verb::rearm, {nullptr, nullptr, nullptr, nullptr}},
    {"help", Verb::help, {nullptr, nullptr, nullptr, nullptr}},
};

inline bool resolve_verb(std::string_view raw, Verb &out, const char *&canonical)
{
    const std::string low = lower_sv(raw);
    for (const auto &spec : kCmdSpecs)
    {
        if (low == spec.canonical)
        {
            out = spec.verb;
            canonical = spec.canonical;
            return true;
        }
        for (const char *al : spec.aliases)
        {
            if (al && low == al)
            {
                out = spec.verb;
                canonical = spec.canonical;
                return true;
            }
        }
    }
    return false;
}

inline int edit_distance(std::string_view a, std::string_view b)
{
    const size_t n = a.size(), m = b.size();
    if (n > 24 || m > 24)
        return 99;
    int dp[25][25]{};
    for (size_t i = 0; i <= n; ++i)
        dp[i][0] = static_cast<int>(i);
    for (size_t j = 0; j <= m; ++j)
        dp[0][j] = static_cast<int>(j);
    for (size_t i = 1; i <= n; ++i)
    {
        for (size_t j = 1; j <= m; ++j)
        {
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            int del = dp[i - 1][j] + 1;
            int ins = dp[i][j - 1] + 1;
            int sub = dp[i - 1][j - 1] + cost;
            dp[i][j] = std::min({del, ins, sub});
        }
    }
    return dp[n][m];
}

inline std::string suggest_verb(std::string_view raw)
{
    const std::string low = lower_sv(raw);
    if (low.empty())
        return {};
    int bestD = 3;
    const char *best = nullptr;
    for (const auto &spec : kCmdSpecs)
    {
        int d = edit_distance(low, spec.canonical);
        if (d < bestD)
        {
            bestD = d;
            best = spec.canonical;
        }
        for (const char *al : spec.aliases)
        {
            if (!al)
                continue;
            int da = edit_distance(low, al);
            if (da < bestD)
            {
                bestD = da;
                best = spec.canonical;
            }
        }
    }
    return best ? std::string(best) : std::string();
}

inline std::string format_peer_row(int index, std::string_view transport, std::string_view name, std::string_view id,
                                   std::string_view status, std::string_view source)
{
    std::string out = "  [" + std::to_string(index) + "] ";
    out.append(transport);
    out += " | ";
    out.append(name.empty() ? "-" : name);
    if (!id.empty() && id != name)
    {
        out += " | ";
        out.append(id);
    }
    if (!status.empty())
    {
        out += " | ";
        out.append(status);
    }
    if (!source.empty())
    {
        out += " [";
        out.append(source);
        out += ']';
    }
    return out;
}

inline std::string nola_help(std::string_view topic)
{
    const std::string t = lower_sv(topic);
    if (t.empty() || t == "help" || t == "all")
    {
        return "NOLA commands (nola help <cmd> for details):\n"
               "  [Session] nola status [all|mods|save|net|<mod>]  session, wire, mods & peers\n"
               "            nola host [eos]                        host co-op or open EOS lobby\n"
               "            nola join [<#|name|code|id|ip>]        auto-join or join peer/code/IP\n"
               "            nola leave                             end co-op and return to solo (alias: off)\n"
               "            nola peer [list|scan|add|rm|invite|code|id|restart|reconnect]  peers\n"
               "  [Config]  nola name [show|<name>|clear]          show, set, or reset display name\n"
               "            nola config [list|diff|get|set|reset|reload|file|cli]  manage flags.txt\n"
               "  [Diag]    nola log [status|debug|info|warn|error|silent|off|dump]  log level & diag\n"
               "            nola perf [top|all|sys|threads|net|reset]                live perf counters\n"
               "            nola rearm [all|<mod>]                   re-arm rows and callbacks taken off by errors\n"
               "            nola debug <tp|unstick|fr|census|inv|savestore|stashrestore|clock|pos|anoms|seh|ref>";
    }
    if (t == "status" || t == "st" || t == "mods")
    {
        return "NOLA status:\n"
               "  nola status              compact session, wire, save & peer dashboard\n"
               "  nola status mods         modpack manifest, overlay pak sig & peer diff (alias: nola mods)\n"
               "  nola status save|net     save store/vault or transport/clock summary\n"
               "  nola status all|<mod>    show all 17 module callbacks or one module (e.g. quest, items)";
    }
    if (t == "host")
    {
        return "NOLA host:\n"
               "  nola host        enable host co-op mode and co-op save store (then load/continue)\n"
               "  nola host eos    host co-op and open an Epic Online Services lobby";
    }
    if (t == "join")
    {
        return "NOLA join:\n"
               "  nola join [<#|name|code|id|ip>]   (alias for nola peer join)\n"
               "Joins by latched [#] index, saved alias/friend, 6-char EOS code,\n"
               "32-hex EOS PUID, 17-digit SteamID64, ip[:port], or [filter].\n"
               "With no target: smart auto-join (Steam -> saved EOS -> IP/LAN).";
    }
    if (t == "leave" || t == "off" || t == "disconnect")
    {
        return "NOLA leave (aliases: off, disconnect):\n"
               "  nola leave\n"
               "Ends the current co-op session and returns to a solo game.";
    }
    if (t == "peer" || t == "peers" || t == "scan")
    {
        return "NOLA peer (aliases: peers, nola scan -> nola peer scan):\n"
               "  nola peer list [eos|steam|ip]            latched [1]..[N] table (incl. LAN scan)\n"
               "  nola peer scan [eos|steam|ip|<target>]   async probes across transports\n"
               "  nola peer join [<#|alias|code|id|ip>]    join peer/code/PUID/SteamID/IP\n"
               "  nola peer add [eos|steam|ip] <id|ip|@slot|#slot> [alias]\n"
               "  nola peer remove <#|alias|id|ip>         remove saved peer (aliases: rm, del)\n"
               "  nola peer clear <eos|steam|ip|all>       clear saved peers\n"
               "  nola peer invite [<#|name|steamid64>]    Steam invite or copy EOS code\n"
               "  nola peer code [copy] | id [eos|steam] [copy]\n"
               "  nola peer restart [steam|eos] [force]    restart transport (force leaves first)\n"
               "  nola peer reconnect                      capture -> leave -> restart -> re-host/re-join";
    }
    if (t == "name")
    {
        return "NOLA name:\n"
               "  nola name [show]        show active display name, source (custom/steam/default) and file\n"
               "  nola name <name...>     set custom UTF-8 display name (<=48 bytes, persisted in nola_name.txt)\n"
               "  nola name clear         remove custom name and fall back to Steam persona or Zone callsign\n"
               "Quote \"show\" or \"clear\" to use those words as a display name.";
    }
    if (t == "config" || t == "cfg" || t == "difficulty")
    {
        return "NOLA config (aliases: cfg, nola difficulty):\n"
               "  nola config list [all|prefix]   list user options (or all / matching prefix)\n"
               "  nola config diff                list non-default and hostcfg-adopted options\n"
               "  nola config get <key>           show value, default and hostcfg status\n"
               "  nola config set <key> <value>   set live and save to flags.txt\n"
               "  nola config reset <key>         restore default and remove from flags.txt (alias: unset)\n"
               "  nola config reload | file | cli reload flags.txt, show path, or show startup flags\n"
               "  nola difficulty [Easy|Normal|Hard|Stalker]  shortcut for config get/set difficulty";
    }
    if (t == "log" || t == "logging")
    {
        return "NOLA log (alias: logging):\n"
               "  nola log [status]           show active level, diag state and log file path\n"
               "  nola log <debug|info|warn|error|silent|off>  set level (off disables diag)\n"
               "  nola log level <mode>       set level explicitly\n"
               "  nola log debug              enable keyed diagnostics and persist\n"
               "  nola log dump               write keyed totals to the session log\n"
               "Persists nloglvl / nlogdebug in flags.txt; writes to ue4ss/logs/nola.log (warn/err -> UE4SS.log).";
    }
    if (t == "perf")
    {
        return "NOLA perf:\n"
               "  nola perf [top]     live FPS, frame buckets, top x0/nat rows, FindAllOf, sys, net\n"
               "  nola perf all       all x0 rows, all nat steps, top 8 FindAllOf scans\n"
               "  nola perf sys       process RAM, handles, UObjects, entity and map counts\n"
               "  nola perf threads   worker threads and scheduler queue timings\n"
               "  nola perf net       relay, Steam/EOS transport, and netrel queue counts\n"
               "  nola perf reset     reset windowed performance counters";
    }
    if (t == "rearm")
    {
        return "NOLA rearm:\n"
               "  nola rearm [all|<mod>]   re-arm scheduler rows and bridge callbacks that errors took off\n"
               "                           (clears OFF state and the re-arm count; mod e.g. items, quest)";
    }
    if (t == "debug" || t == "dbg" || t == "clock" || t == "emresume")
    {
        return "NOLA debug (alias: dbg):\n"
               "  nola debug tp [host|<pid|name|sid>|me]   teleport to peer/host (me: ask host to tp)\n"
               "  nola debug unstick <emission|vault>      resume emissions or push client vault\n"
               "  nola debug fr [status|dump|mark|dir]     flight recorder control\n"
               "  nola debug census [path] | inv           invariant census or inventory dump\n"
               "  nola debug savestore [auto|normal|coop_host|coop_client]\n"
               "  nola debug stashrestore [list|<n>]       host: put a backed-up shared stash back (n=1 newest)\n"
               "  nola debug clock | pos | anoms [r_cm]    peer clock RTT, local pos, nearby anomalies\n"
               "  nola debug seh                           recent SEH faults: site, code, where, rip, caller\n"
               "  nola debug ref                           reflection miss table: top 32 (kind, class, name) by count\n"
               "  nola debug refdump <ClassName>           props, fns, and super chain of a class (caps 64/64/8)\n"
               "Legacy aliases: nola clock, nola emresume, tptohost, tphosttome, tpto, vault push, peers.";
    }
    return "NOLA: unknown help topic '" + std::string(topic) + "'\n" + nola_help("");
}

struct SessionProbe
{
    int coop_mode = 0; // 0=none, 1=host, 2=join
    int x0_session_mode = 0;
    bool steam_hosting = false;
    bool eos_hosting = false;
    bool has_steam_lobby = false;
    bool raw_ip_live = false;
    bool boot_host = false;
    bool boot_client = false;
};

struct SessionDecision
{
    bool in_session = false;
    bool is_host = false;
    bool is_join = false;
};

inline SessionDecision classify_session(const SessionProbe &p)
{
    SessionDecision d;
    d.in_session = (p.coop_mode != 0) || (p.x0_session_mode != 0) || p.steam_hosting || p.eos_hosting ||
                   p.has_steam_lobby || p.raw_ip_live;
    d.is_host = (p.coop_mode == 1) || (p.coop_mode == 0 && (p.x0_session_mode == 1 || p.steam_hosting ||
                                                            p.eos_hosting || (p.raw_ip_live && p.boot_host)));
    d.is_join = !d.is_host && ((p.coop_mode == 2) || (p.x0_session_mode == 2) || p.has_steam_lobby ||
                               (p.raw_ip_live && p.boot_client));
    return d;
}

enum class DebugOp : uint8_t
{
    help = 0,
    pos,
    peers,
    allowlisted_cmd,
    clock,
    unstick,
    vault,
    anoms,
    tp,
    tptohost,
    tphosttome,
    tpto,
    unknown,
};

inline DebugOp resolve_debug_op(std::string_view rawAct)
{
    const std::string a = lower_sv(rawAct);
    if (a.empty() || a == "help")
        return DebugOp::help;
    if (a == "pos")
        return DebugOp::pos;
    if (a == "peers")
        return DebugOp::peers;
    if (a == "fr" || a == "census" || a == "inv" || a == "savestore" || a == "stashrestore")
        return DebugOp::allowlisted_cmd;
    if (a == "clock")
        return DebugOp::clock;
    if (a == "unstick")
        return DebugOp::unstick;
    if (a == "vault")
        return DebugOp::vault;
    if (a == "anoms")
        return DebugOp::anoms;
    if (a == "tp")
        return DebugOp::tp;
    if (a == "tptohost")
        return DebugOp::tptohost;
    if (a == "tphosttome")
        return DebugOp::tphosttome;
    if (a == "tpto" || a.rfind("tpto", 0) == 0)
        return DebugOp::tpto;
    return DebugOp::unknown;
}

} // namespace s2m_console
