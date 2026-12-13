#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "s2r_eos.h"
#include "s2m_text.h"
#include "s2r_net.h"
#include "s2r_x0.h"
#include "s2x.h"

#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

extern "C" void nola_eos_no_note(const void *)
{
}
extern "C" void nola_steam_c_emit_note(const void *p);
#pragma comment(linker, "/alternatename:nola_steam_c_emit_note=nola_eos_no_note")

namespace s2r
{
namespace
{
std::mutex g_emu;
eos::Link *g_eosLink = nullptr;
bool g_eosHooked = false;
bool g_eosFailed = false;
bool g_eosStarted = false;
SteamNoteFn g_eosMenu;
std::string g_eosWire;
int g_eosWireChk = 1;
std::string g_lastReason;
std::string g_pendJoinCode;
std::string g_pendJoinPuid;
std::string g_pendProbeCode;
std::vector<std::pair<std::string, std::string>> g_pendScan;

std::string lf_quote(std::string_view s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
    {
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    }
    if (!need)
        return std::string(s);
    std::string o;
    o.reserve(s.size() + 2);
    o.push_back('"');
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            o.push_back('\\');
            o.push_back(static_cast<char>(c));
        }
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else
            o.push_back(static_cast<char>(c));
    }
    o.push_back('"');
    return o;
}

std::wstring u2w_local(std::string_view s)
{
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

bool copy_clipboard_u8(std::string_view text)
{
    std::wstring w = u2w_local(text);
    if (w.empty())
        return false;
    if (!OpenClipboard(nullptr))
        return false;
    EmptyClipboard();
    size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hg)
    {
        CloseClipboard();
        return false;
    }
    void *ptr = GlobalLock(hg);
    if (!ptr)
    {
        GlobalFree(hg);
        CloseClipboard();
        return false;
    }
    std::memcpy(ptr, w.c_str(), bytes);
    GlobalUnlock(hg);
    SetClipboardData(CF_UNICODETEXT, hg);
    CloseClipboard();
    return true;
}

std::string replace_token(std::string tpl, std::string_view tok, std::string_view val)
{
    size_t p = tpl.find(tok);
    if (p != std::string::npos)
        tpl.replace(p, tok.size(), val);
    return tpl;
}

void eos_log_cb(uint8_t lv, const std::string &m)
{
    x0::log(static_cast<x0::LogLevel>(lv), m);
}

// The link is created once and never freed: a process-lifetime object has no static destructor to race a late SDK
// callback, and a pointer read under g_emu stays valid after the lock drops. Link calls can emit an event
// synchronously (a bad join code fails inside join_code()), and on_eos_event takes g_emu itself, so every call that
// can emit runs with g_emu released.
eos::Link *link_get()
{
    std::lock_guard<std::mutex> g(g_emu);
    return g_eosLink;
}

void eos_note(const SteamNote &n)
{
    SteamNoteFn fn;
    {
        std::lock_guard<std::mutex> g(g_emu);
        fn = g_eosMenu;
    }
    if (fn)
        fn(n);
    else
        nola_steam_c_emit_note(&n);
}

void on_eos_event(const steam::Event &e)
{
    using K = steam::Event::Kind;
    X0_ASSERT_GAME_THREAD();
    SteamNote n;
    n.transport = SteamNote::Transport::eos;
    n.lobby = e.lobby;
    n.id = e.id;
    n.name = e.name;
    n.n = e.n;
    n.max = e.max;
    n.code = e.code;
    n.host_ready = e.host_ready;
    n.why = e.why;
    if (!e.name.empty() && e.name != "?")
        x0::log_add_secret(e.name);
    switch (e.kind)
    {
    case K::ready: {
        std::string pendJoinCode, pendJoinPuid, pendProbeCode;
        std::vector<std::pair<std::string, std::string>> pendScan;
        // x0_session_mode() and x0_config() take g_mu, and net_start() reaches g_emu while holding it: read them first.
        const bool hostMode = x0_session_mode() == 1;
        const Config hostCfg = hostMode ? x0_config() : Config{};
        eos::Link *l = nullptr;
        {
            std::lock_guard<std::mutex> g(g_emu);
            l = g_eosLink;
            if (l)
            {
                pendJoinCode = std::move(g_pendJoinCode);
                pendJoinPuid = std::move(g_pendJoinPuid);
                pendProbeCode = std::move(g_pendProbeCode);
                pendScan = std::move(g_pendScan);
                g_pendJoinCode.clear();
                g_pendJoinPuid.clear();
                g_pendProbeCode.clear();
                g_pendScan.clear();
            }
        }
        // The queued requests are taken out of the globals first, so a nested ready finds nothing left to replay.
        if (l)
        {
            if (!pendJoinCode.empty())
                l->join_code(pendJoinCode);
            else if (!pendJoinPuid.empty())
                l->join_puid(pendJoinPuid);
            else if (hostMode && !l->hosting())
            {
                const Config &c = hostCfg;
                eos::HostOpts ho;
                ho.members = c.maxclients + 1;
                ho.multi = c.maxclients > 1;
                ho.relay_port = c.listen;
                l->host_open(ho);
            }
            if (!pendProbeCode.empty())
                l->probe_code(pendProbeCode);
            if (!pendScan.empty())
                l->scan_puids(pendScan);
        }
        return;
    }
    case K::hosting:
        n.kind = SteamNote::Kind::hosting;
        if (eos::Link *l = link_get())
            n.join_code = l->join_code();
        eos_note(n);
        return;
    case K::closed:
        n.kind = SteamNote::Kind::closed;
        eos_note(n);
        return;
    case K::member_in:
    case K::member_out:
        n.kind = (e.kind == K::member_in) ? SteamNote::Kind::member_in : SteamNote::Kind::member_out;
        eos_note(n);
        if (x0_session_mode() == 1 && x0_config().maxclients <= 1)
        {
            x0::log("eos.route act=relay_restart why=single_slot_member");
            x0_start();
        }
        return;
    case K::joined: {
        int lp = x0_config_role(false).listen;
        if (eos::Link *l = link_get())
        {
            l->set_relay_port(lp);
            n.port = l->port();
        }
        n.kind = SteamNote::Kind::joined;
        x0::logf("eos.join_ready ok=1 port=%d relay_port=%d", n.port, lp);
        eos_note(n);
        return;
    }
    case K::join_fail:
        n.kind = SteamNote::Kind::join_fail;
        eos_note(n);
        return;
    case K::wire_mismatch:
        n.kind = SteamNote::Kind::wire_mismatch;
        eos_note(n);
        return;
    case K::host_left:
        n.kind = SteamNote::Kind::host_left;
        eos_note(n);
        return;
    default:
        return;
    }
}

// Inputs start_eos_locked() needs from x0_config() and steam. Gathered before g_emu is taken: steam_persona_name()
// takes g_smu, and g_smu must not be taken under g_emu.
struct StartInputs
{
    int listen = 0;
    std::string display_name;
};

StartInputs start_inputs(const Config &c)
{
    StartInputs in;
    in.listen = c.listen;
    std::string nm = steam_persona_name();
    if (nm.empty())
    {
        wchar_t comp[64] = {};
        DWORD cn = 63;
        if (GetComputerNameW(comp, &cn) && cn > 0)
        {
            int u8len = WideCharToMultiByte(CP_UTF8, 0, comp, static_cast<int>(cn), nullptr, 0, nullptr, nullptr);
            if (u8len > 0)
            {
                nm.resize(static_cast<size_t>(u8len));
                WideCharToMultiByte(CP_UTF8, 0, comp, static_cast<int>(cn), nm.data(), u8len, nullptr, nullptr);
            }
        }
    }
    in.display_name = eos::clamp_utf8_display_name(nm, 32);
    if (!in.display_name.empty())
        x0::log_add_secret(in.display_name);
    return in;
}

bool start_eos(bool as_default, const StartInputs &in)
{
    X0_ASSERT_GAME_THREAD();
    {
        std::lock_guard<std::mutex> g(g_emu);
        if (g_eosLink && g_eosLink->running())
            return true;
    }
    if (!x0::fon("cpp_net"))
    {
        std::lock_guard<std::mutex> g(g_emu);
        g_lastReason = "cpp_net_off";
        return false;
    }
    std::wstring iniPrimary = x0::bridge_file(L"eos.ini");
    std::wstring iniSecondary;
    HMODULE selfMod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&start_eos), &selfMod);
    if (selfMod)
    {
        wchar_t buf[MAX_PATH] = {};
        DWORD n = GetModuleFileNameW(selfMod, buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH)
        {
            std::wstring p(buf, n);
            size_t slash = p.find_last_of(L"\\/");
            if (slash != std::wstring::npos)
                iniSecondary = p.substr(0, slash + 1) + L"eos.ini";
        }
    }

    eos::Creds creds = eos::resolve_creds(iniPrimary, iniSecondary);
    if (!creds.valid())
    {
        {
            std::lock_guard<std::mutex> g(g_emu);
            g_eosFailed = true;
            g_lastReason = "missing_credentials";
        }
        x0::log("eos.config ok=0 why=missing_credentials fallback=ip");
        return false;
    }

    eos::Config ec;
    ec.role = x0::role();
    ec.net_port = in.listen;
    ec.relay_mode = static_cast<int>(x0::fi("eosrelay", 1));
    double ew = x0::fd("neteoswait", 30);
    ec.wait_s = ew > 0 ? ew : 30.0;
    ec.creds = std::move(creds);
    ec.display_name = in.display_name;

    eos::Link *l = nullptr;
    {
        std::lock_guard<std::mutex> g(g_emu);
        if (!g_eosLink)
            g_eosLink = new eos::Link();
        l = g_eosLink;
    }
    if (!l->start(ec, eos_log_cb, on_eos_event))
    {
        std::lock_guard<std::mutex> g(g_emu);
        g_eosFailed = true;
        g_lastReason = "start_failed";
        return false;
    }
    std::string wire;
    int wireChk = 1;
    {
        std::lock_guard<std::mutex> g(g_emu);
        g_eosFailed = false;
        g_eosStarted = true;
        g_lastReason.clear();
        wire = g_eosWire;
        wireChk = g_eosWireChk;
    }
    if (!wire.empty() || wireChk != 1)
        l->set_wire(wire, wireChk);
    x0::logf("eos.service ok=1 default=%d relay_mode=%d", as_default ? 1 : 0, ec.relay_mode);
    return true;
}

void scan_toast()
{
    x0::ui_msg("nola_eos_scan", nola_text::tx(nola_text::T::eos_searching), 4);
}

void reg_init()
{
    if (g_eosHooked)
        return;
    g_eosHooked = true;
    x0::every(x0::Mod::x0, "eos_pump", x0::Rate::frame, [] { eos_pump_frame(); });
    x0::on_flag(x0::Mod::x0, "eosrelay", [](const std::string &, const x0::Val &, const x0::Val &) {
        eos_set_relay_mode(static_cast<int>(x0::fi("eosrelay", 1)));
    });
    x0::on_flag(x0::Mod::x0, "wirechk", [](const std::string &, const x0::Val &, const x0::Val &) {
        eos::Link *l = nullptr;
        std::string wire;
        int chk = 1;
        {
            std::lock_guard<std::mutex> g(g_emu);
            g_eosWireChk = static_cast<int>(x0::fi("wirechk", 1));
            l = g_eosLink;
            wire = g_eosWire;
            chk = g_eosWireChk;
        }
        if (l && l->running())
            l->set_wire(wire, chk);
    });
    x0::status(x0::Mod::x0, []() -> std::string {
        if (eos_running() || steam::detect_sdk() == steam::Sdk::eos)
            return eos_status();
        return {};
    });
    if (steam::detect_sdk() == steam::Sdk::eos)
        eos_start_if_ready(true);
}
::x0::ModReg g_eosReg(::x0::Mod::x0, "eos", &reg_init);
} // namespace

void eos_menu(SteamNoteFn fn)
{
    std::lock_guard<std::mutex> g(g_emu);
    g_eosMenu = std::move(fn);
}

bool eos_start_if_ready(bool as_default)
{
    const StartInputs in = start_inputs(x0_config());
    return start_eos(as_default, in);
}

bool eos_ensure_started()
{
    const StartInputs in = start_inputs(x0_config());
    return start_eos(false, in);
}

bool eos_running()
{
    std::lock_guard<std::mutex> g(g_emu);
    return g_eosLink && g_eosLink->running();
}

bool eos_ready()
{
    std::lock_guard<std::mutex> g(g_emu);
    return g_eosLink && g_eosLink->ready();
}

bool eos_hosting()
{
    std::lock_guard<std::mutex> g(g_emu);
    return g_eosLink && g_eosLink->running() && g_eosLink->hosting();
}

std::string eos_puid()
{
    std::lock_guard<std::mutex> g(g_emu);
    return g_eosLink ? g_eosLink->self_puid() : std::string{};
}

std::string eos_join_code()
{
    std::lock_guard<std::mutex> g(g_emu);
    return g_eosLink ? g_eosLink->join_code() : std::string{};
}

void eos_set_wire(const std::string &wire, int wire_chk)
{
    X0_ASSERT_GAME_THREAD();
    eos::Link *l = nullptr;
    {
        std::lock_guard<std::mutex> g(g_emu);
        g_eosWire = wire;
        g_eosWireChk = wire_chk;
        l = g_eosLink;
    }
    if (l && l->running())
        l->set_wire(wire, wire_chk);
}

void eos_host_open(int members, bool multi, int relay_port)
{
    X0_ASSERT_GAME_THREAD();
    const Config c = x0_config();
    const StartInputs in = start_inputs(c);
    if (!start_eos(false, in))
        return;
    eos::HostOpts o;
    o.members = members > 1 ? members : (c.maxclients + 1);
    o.multi = multi;
    o.relay_port = relay_port > 0 ? relay_port : c.listen;
    link_get()->host_open(o);
}

void eos_host_close()
{
    X0_ASSERT_GAME_THREAD();
    eos::Link *l = link_get();
    if (l && l->running())
        l->host_close();
}

bool eos_join_code_or_puid(std::string_view target)
{
    std::string code, puid;
    bool isCode = eos::normalize_join_code(target, code);
    bool isPuid = !isCode && eos::normalize_puid(target, puid);
    if (!isCode && !isPuid)
        return false;
    X0_ASSERT_GAME_THREAD();
    const StartInputs in = start_inputs(x0_config());
    if (!start_eos(false, in))
        return false;
    eos::Link *l = nullptr;
    {
        std::lock_guard<std::mutex> g(g_emu);
        l = g_eosLink;
        if (!l->ready())
        {
            if (isCode)
            {
                g_pendJoinCode = code;
                g_pendJoinPuid.clear();
            }
            else
            {
                g_pendJoinPuid = puid;
                g_pendJoinCode.clear();
            }
            return true;
        }
    }
    if (isCode)
        l->join_code(code);
    else
        l->join_puid(puid);
    return true;
}

void eos_leave()
{
    X0_ASSERT_GAME_THREAD();
    eos::Link *l = nullptr;
    {
        std::lock_guard<std::mutex> g(g_emu);
        g_pendJoinCode.clear();
        g_pendJoinPuid.clear();
        l = g_eosLink;
    }
    if (l && l->running())
        l->leave();
}

void eos_scan(const std::vector<std::pair<std::string, std::string>> &saved_peers)
{
    X0_ASSERT_GAME_THREAD();
    const StartInputs in = start_inputs(x0_config());
    if (!start_eos(false, in))
        return;
    scan_toast();
    eos::Link *l = nullptr;
    {
        std::lock_guard<std::mutex> g(g_emu);
        l = g_eosLink;
        if (!l->ready())
        {
            g_pendScan = saved_peers;
            return;
        }
    }
    l->scan_puids(saved_peers);
}

bool eos_probe_code(std::string_view code)
{
    std::string norm;
    if (!eos::normalize_join_code(code, norm))
        return false;
    X0_ASSERT_GAME_THREAD();
    const StartInputs in = start_inputs(x0_config());
    if (!start_eos(false, in))
        return false;
    scan_toast();
    eos::Link *l = nullptr;
    {
        std::lock_guard<std::mutex> g(g_emu);
        l = g_eosLink;
        if (!l->ready())
        {
            g_pendProbeCode = norm;
            return true;
        }
    }
    l->probe_code(norm);
    return true;
}

std::vector<EosPeerSnap> eos_peer_snaps()
{
    std::lock_guard<std::mutex> g(g_emu);
    return g_eosLink ? g_eosLink->peer_snaps() : std::vector<EosPeerSnap>{};
}

bool eos_scan_pending()
{
    std::lock_guard<std::mutex> g(g_emu);
    return g_eosLink && g_eosLink->scan_pending();
}

void eos_set_relay_port(int port)
{
    X0_ASSERT_GAME_THREAD();
    eos::Link *l = link_get();
    if (l && l->running())
        l->set_relay_port(port);
}

void eos_set_relay_mode(int mode)
{
    X0_ASSERT_GAME_THREAD();
    eos::Link *l = link_get();
    if (l && l->running())
        l->set_relay_mode(mode);
}

bool eos_host_peer(std::string &host, int &port)
{
    std::lock_guard<std::mutex> g(g_emu);
    if (!g_eosLink || !g_eosLink->running() || !g_eosLink->hosting() || g_eosLink->multi() ||
        g_eosLink->peer_puid().empty())
        return false;
    host = "127.0.0.1";
    port = g_eosLink->port();
    return true;
}

std::string eos_status()
{
    std::lock_guard<std::mutex> g(g_emu);
    if (g_eosLink && g_eosLink->running())
        return g_eosLink->status();
    if (g_eosFailed)
        return "eos off (" + (g_lastReason.empty() ? std::string("failed") : g_lastReason) + "; LAN fallback)";
    return "eos idle (lazy)";
}

void eos_pump_frame()
{
    X0_ASSERT_GAME_THREAD();
    eos::Link *l = link_get();
    if (l && l->running())
        l->pump();
}

void eos_stop()
{
    X0_ASSERT_GAME_THREAD();
    eos::Link *l = nullptr;
    {
        std::lock_guard<std::mutex> g(g_emu);
        g_pendJoinCode.clear();
        g_pendJoinPuid.clear();
        g_pendProbeCode.clear();
        g_pendScan.clear();
        l = g_eosLink;
    }
    if (l)
        l->stop();
}

void eos_stop_exit()
{
    eos_stop();
}

bool eos_restart()
{
    eos_stop();
    {
        std::lock_guard<std::mutex> g(g_emu);
        g_eosFailed = false;
        g_lastReason.clear();
    }
    return eos_ensure_started();
}

bool eos_proxy_active()
{
    std::lock_guard<std::mutex> g(g_emu);
    return g_eosLink && g_eosLink->running() && !g_eosFailed;
}

bool eos_copy_code_toast()
{
    std::string code;
    {
        std::lock_guard<std::mutex> g(g_emu);
        if (g_eosLink && g_eosLink->running() && g_eosLink->hosting())
            code = g_eosLink->join_code();
    }
    if (code.empty())
    {
        if (x0_session_mode() == 0 && x0::fi("hostdefault", 1) == 1)
        {
            x0::ui_msg("nola_clip", nola_text::tx(nola_text::T::steam_invite_need_world), 6);
            return false;
        }
        x0::ui_msg("nola_clip", nola_text::tx(nola_text::T::eos_unavailable), 6);
        return false;
    }
    bool copied = copy_clipboard_u8(code);
    x0::logf("eos.code_copy ok=%d code=%s", copied ? 1 : 0, lf_quote(code).c_str());
    std::string msg = replace_token(nola_text::tx(nola_text::T::eos_code_copied), "{code}", code);
    x0::ui_msg("nola_clip", msg, 6);
    return copied;
}

bool eos_looks_like_join_code(std::string_view s, std::string *normalized)
{
    std::string tmp;
    bool ok = eos::normalize_join_code(s, tmp);
    if (ok && normalized)
        *normalized = std::move(tmp);
    return ok;
}

bool eos_looks_like_puid(std::string_view s, std::string *normalized)
{
    std::string tmp;
    bool ok = eos::normalize_puid(s, tmp);
    if (ok && normalized)
        *normalized = std::move(tmp);
    return ok;
}

} // namespace s2r

extern "C"
{
    int nola_eos_c_auto_start()
    {
        return s2r::eos_start_if_ready(true) ? 1 : 0;
    }
    void nola_eos_c_stop()
    {
        s2r::eos_stop_exit();
    }
    int nola_eos_c_invite_copy()
    {
        return s2r::eos_copy_code_toast() ? 1 : 0;
    }
    void nola_eos_c_set_wire(const char *w, int chk)
    {
        s2r::eos_set_wire(w ? w : "", chk);
    }
    int nola_eos_c_host_peer(int *port_out)
    {
        std::string h;
        int p = 0;
        if (!s2r::eos_host_peer(h, p))
            return 0;
        if (port_out)
            *port_out = p;
        return 1;
    }
    void nola_eos_c_session(int mode, int listen_port)
    {
        if (mode == 1)
        {
            if (s2r::eos_running())
            {
                s2r::Config c = s2r::x0_config();
                s2r::eos_host_open(c.maxclients + 1, c.maxclients > 1, listen_port);
            }
        }
        else if (mode == 0)
        {
            s2r::eos_host_close();
            s2r::eos_leave();
        }
        else if (listen_port > 0)
        {
            s2r::eos_set_relay_port(listen_port);
        }
    }
    void nola_eos_c_status(char *buf, int cap)
    {
        if (!buf || cap <= 0)
            return;
        std::string s = s2r::eos_status();
        std::snprintf(buf, static_cast<size_t>(cap), "%s", s.c_str());
    }
    int nola_eos_c_proxy_active()
    {
        return s2r::eos_proxy_active() ? 1 : 0;
    }
}
