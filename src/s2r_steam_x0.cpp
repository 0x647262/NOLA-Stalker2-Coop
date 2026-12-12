#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "s2r_steam.h"

#include "s2m_text.h"
#include "s2r_net.h"
#include "s2r_x0.h"
#include "s2x.h"
#include "s2x_extern.h"

#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

extern "C" bool s2r_steam_no_true()
{
    return true;
}
extern "C" int s2r_steam_no_eos_i0()
{
    return 0;
}
extern "C" void s2r_steam_no_eos_v0()
{
}
extern "C" void s2r_steam_no_eos_wire(const char *, int)
{
}
extern "C" int s2r_steam_no_eos_host(int *)
{
    return 0;
}
extern "C" void s2r_steam_no_eos_sess(int, int)
{
}
extern "C" void s2r_steam_no_eos_stat(char *b, int cap)
{
    if (b && cap > 0)
        std::snprintf(b, static_cast<size_t>(cap), "%s", "eos pending (LAN only)");
}
#pragma comment(linker, "/alternatename:s2m_ls_host_up=s2r_steam_no_true")
#pragma comment(linker, "/alternatename:nola_eos_c_auto_start=s2r_steam_no_eos_i0")
#pragma comment(linker, "/alternatename:nola_eos_c_stop=s2r_steam_no_eos_v0")
#pragma comment(linker, "/alternatename:nola_eos_c_invite_copy=s2r_steam_no_eos_i0")
#pragma comment(linker, "/alternatename:nola_eos_c_set_wire=s2r_steam_no_eos_wire")
#pragma comment(linker, "/alternatename:nola_eos_c_host_peer=s2r_steam_no_eos_host")
#pragma comment(linker, "/alternatename:nola_eos_c_session=s2r_steam_no_eos_sess")
#pragma comment(linker, "/alternatename:nola_eos_c_status=s2r_steam_no_eos_stat")
#pragma comment(linker, "/alternatename:nola_eos_c_proxy_active=s2r_steam_no_eos_i0")

extern "C"
{
    int nola_eos_c_auto_start();
    void nola_eos_c_stop();
    int nola_eos_c_invite_copy();
    void nola_eos_c_set_wire(const char *w, int chk);
    int nola_eos_c_host_peer(int *port_out);
    void nola_eos_c_session(int mode, int listen_port);
    void nola_eos_c_status(char *buf, int cap);
    int nola_eos_c_proxy_active();
}

namespace s2r
{
namespace
{
std::mutex g_smu;
steam::Link *g_link = nullptr;
bool g_failed = false;
bool g_hooked = false;
bool g_invited = false;
bool g_cppNetOff = false;
bool g_livePeer = false;
bool g_hostReady = false;
std::string g_wireVer;
int g_wireChk = 1;
bool g_hotRetry = false;
struct PendHotRestore
{
    bool active = false;
    uint64_t lobby = 0;
    bool hosting = false;
    uint32_t epoch = 0;
};
PendHotRestore g_pendHot;
steam::Net g_resolved = steam::Net::ip;
std::string g_routeWhy;
std::string g_personaName;
SteamNoteFn g_menu;

void say(const std::string &s)
{
    x0::post([s] { x0::log(s); });
}
void say_lvl(uint8_t lv, const std::string &s)
{
    x0::post([lv, s] { x0::log(static_cast<x0::LogLevel>(lv), s); });
}

std::string lf_quote(std::string_view s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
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
            o.push_back((char)c);
        }
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else
            o.push_back((char)c);
    }
    o.push_back('"');
    return o;
}

std::string status_locked()
{
    if (g_link && g_link->running())
        return g_link->status();
    if (g_failed)
        return "steam failed (LAN only)";
    if (g_cppNetOff)
        return "steam off (cpp_net=0)";
    if (g_resolved == steam::Net::eos)
    {
        char eb[256] = {};
        nola_eos_c_status(eb, sizeof eb);
        return std::string(eb);
    }
    if (g_resolved == steam::Net::ip)
        return "steam off (auto->ip: no SDK)";
    return "steam off";
}

steam::HostOpts host_opts(int listen = 0)
{
    Config c = x0_config();
    steam::HostOpts o;
    o.members = c.maxclients + 1;
    o.multi = c.maxclients > 1;
    o.open = x0::fi("steamdev", 0) == 1;
    o.tag = x0::fs("steamtag", "nola-dev");
    o.relay_port = listen > 0 ? listen : c.listen;
    o.ready = s2m_ls_host_up();
    return o;
}

void note(SteamNote n)
{
    if (g_menu)
        g_menu(n);
    else
        x0::logf("steam.note ok=0 why=no_menu_handler kind=%d name=%s", (int)n.kind, lf_quote(n.name).c_str());
}

steam::Link *link_ready()
{
    std::lock_guard<std::mutex> g(g_smu);
    return g_link && g_link->ready() ? g_link : nullptr;
}

void handle(const steam::Event &e)
{
    using K = steam::Event::Kind;
    SteamNote n;
    n.lobby = e.lobby;
    n.id = e.id;
    n.name = e.name;
    n.n = e.n;
    n.max = e.max;
    n.code = e.code;
    n.host_ready = e.host_ready;
    n.why = e.why;
    switch (e.kind)
    {
    case K::ready: {
        if (!e.name.empty())
            x0::log_add_secret(e.name);
        std::lock_guard<std::mutex> g(g_smu);
        g_personaName = e.name;
    }
        return;
    case K::hosting: {
        n.kind = SteamNote::Kind::hosting;
        note(n);
        if (x0::fi("steaminvite", 0) == 1 && !g_invited)
        {
            g_invited = true;
            if (steam::Link *l = link_ready())
                l->invite();
        }
        return;
    }
    case K::closed:
        n.kind = SteamNote::Kind::closed;
        note(n);
        return;
    case K::member_in:
    case K::member_out: {
        if (e.kind == K::member_in && !e.name.empty())
            x0::log_add_secret(e.name);
        n.kind = e.kind == K::member_in ? SteamNote::Kind::member_in : SteamNote::Kind::member_out;
        note(n);
        if (x0_session_mode() == 1 && x0_config().maxclients <= 1)
        {
            x0::log("steam.route act=relay_restart why=single_slot_member");
            x0_start();
        }
        return;
    }
    case K::joined: {
        n.kind = SteamNote::Kind::joined;
        int lp = x0_config_role(false).listen;
        steam::Link *l = link_ready();
        if (!l)
        {
            x0::log(x0::LogLevel::Warn, "steam.join_ok ok=0 why=link_stopped");
            return;
        }
        l->set_relay_port(lp);
        n.port = l->port();
        x0::logf("steam.join_ready ok=1 lobby=%llu peer=%llu name=%s n=%d max=%d port=%d relay_port=%d",
                 (unsigned long long)n.lobby, (unsigned long long)n.id, lf_quote(n.name).c_str(), n.n, n.max, n.port,
                 lp);
        note(n);
        return;
    }
    case K::join_fail: {
        bool soft = e.n == 1 && (e.code == 0 || e.code == steam::ENTER_DOESNT_EXIST ||
                                 e.code == steam::ENTER_NOT_NOLA || e.code == steam::ENTER_NO_HOST);
        n.kind = soft ? SteamNote::Kind::none : SteamNote::Kind::join_fail;
        note(n);
        return;
    }
    case K::found:
        if (e.n == 0 && e.code == 0)
        {
            n.kind = SteamNote::Kind::none;
            note(n);
        }
        return;
    case K::host_left:
        n.kind = SteamNote::Kind::host_left;
        note(n);
        return;
    case K::join_deferred:
        n.kind = SteamNote::Kind::join_deferred;
        note(n);
        return;
    case K::wire_mismatch:
        n.kind = SteamNote::Kind::wire_mismatch;
        note(n);
        return;
    }
}

void on_event(const steam::Event &e)
{
    x0::post([e] { handle(e); });
}

void on_fail()
{
    x0::post([] {
        {
            std::lock_guard<std::mutex> g(g_smu);
            g_failed = true;
            g_personaName.clear();
        }
        SteamNote n;
        n.kind = SteamNote::Kind::unavailable;
        note(n);
    });
}

void restart()
{
    {
        std::lock_guard<std::mutex> g(g_smu);
        if (g_link && g_link->running())
            g_link->stop();
        g_failed = false;
        g_personaName.clear();
    }
    if (!x0::fon("cpp_net"))
    {
        {
            std::lock_guard<std::mutex> g(g_smu);
            g_cppNetOff = true;
            g_resolved = steam::Net::ip;
            g_routeWhy = "cpp_net=0";
        }
        x0::log("steam.route mode=off why=cpp_net_off");
        return;
    }
    std::string why;
    steam::Sdk sdk = steam::detect_sdk(&why);
    steam::Net r = steam::resolve_net(steam::Net::auto_net, sdk);
    {
        std::lock_guard<std::mutex> g(g_smu);
        g_cppNetOff = false;
        g_resolved = r;
        g_routeWhy = why;
    }
    if (r == steam::Net::eos)
    {
        int started = nola_eos_c_auto_start();
        if (started)
            x0::logf("steam.route mode=eos why=%s active=1", lf_quote(why).c_str());
        else
            x0::logf("steam.route mode=eos why=%s fallback=ip", lf_quote(why).c_str());
        return;
    }
    if (r == steam::Net::ip)
    {
        x0::logf("steam.route mode=ip why=%s", lf_quote(why).c_str());
        return;
    }
    x0::logf("steam.route mode=steam why=%s", lf_quote(why).c_str());
    Config c = x0_config();
    steam::Config sc;
    sc.role = x0::role();
    sc.net_port = c.listen;
    double sw = x0::fd("netsteamwait", 60);
    sc.wait_s = sw > 0 ? sw : 60;
    sc.ice_enable = static_cast<int>(x0::fi("steamice", steam::ICE_ENABLE_DEFAULT));
    const wchar_t *cl = GetCommandLineW();
    sc.cmdline = cl ? cl : L"";
    bool host = x0_session_mode() == 1;
    steam::HostOpts ho;
    if (host)
        ho = host_opts();
    std::lock_guard<std::mutex> g(g_smu);
    if (!g_link)
        g_link = new steam::Link();
    g_link->set_log_lvl(say_lvl);
    g_link->set_sdr_metric_fn([](uint16_t local_port, int ping_ms, float quality_min) {
        x0_set_link_metrics_port(local_port, ping_ms, quality_min, true);
    });
    if (!g_link->start(sc, say, on_fail, on_event))
    {
        g_failed = true;
        x0::log(x0::LogLevel::Warn, "steam.service ok=0 why=start_failed fallback=ip");
        return;
    }
    g_link->set_live_peer(g_livePeer);
    if (!g_wireVer.empty() || g_wireChk != 1)
        g_link->set_wire(g_wireVer, g_wireChk);
    if (g_hotRetry)
        g_link->set_hot_retry(true);
    if (g_pendHot.active)
    {
        PendHotRestore pr = g_pendHot;
        g_pendHot = {};
        if (pr.hosting)
        {
            g_hostReady = ho.ready;
            g_link->set_ready(ho.ready);
        }
        g_link->hot_restore(pr.lobby, pr.hosting, g_wireVer, pr.epoch, g_wireChk);
    }
    else if (host)
    {
        g_hostReady = ho.ready;
        g_link->host_open(ho);
    }
    x0::log("steam.service ok=1 state=on");
}
} // namespace

void steam_menu(SteamNoteFn fn)
{
    g_menu = std::move(fn);
}

bool steam_find()
{
    if (x0::fi("steamjoin", 1) != 1)
        return false;
    steam::Link *l = link_ready();
    if (!l)
        return false;
    steam::FindOpts o;
    o.friends = true;
    o.search = x0::fi("steamdev", 0) == 1;
    o.tag = x0::fs("steamtag", "nola-dev");
    l->find(o);
    return true;
}

void steam_join(uint64_t lobby)
{
    if (!lobby)
        return;
    steam::Link *l = link_ready();
    if (l)
        l->join(lobby);
}

void steam_set_live_peer(bool v)
{
    std::lock_guard<std::mutex> g(g_smu);
    g_livePeer = v;
    if (g_link)
        g_link->set_live_peer(v);
}

void steam_set_ready(bool v)
{
    std::lock_guard<std::mutex> g(g_smu);
    if (g_hostReady == v)
        return;
    g_hostReady = v;
    if (g_link && g_link->running())
        g_link->set_ready(v);
}

bool steam_peer_ready()
{
    std::lock_guard<std::mutex> g(g_smu);
    return !g_link || !g_link->running() || g_link->peer_host_ready();
}

void steam_session(int mode, const std::string &peer, int port, int listen_port)
{
    const int lp = listen_port > 0 ? listen_port : x0_config().listen;
    steam::Link *l = nullptr;
    {
        std::lock_guard<std::mutex> g(g_smu);
        if (g_link && g_link->running())
            l = g_link;
    }
    if (l)
    {
        if (mode == 1)
        {
            g_invited = false;
            steam::HostOpts o = host_opts(lp);
            {
                std::lock_guard<std::mutex> g(g_smu);
                g_hostReady = o.ready;
            }
            l->host_open(o);
        }
        else if (mode == 0)
        {
            l->host_close();
            l->leave();
        }
        else if (peer == "127.0.0.1" && port == l->port())
            l->set_relay_port(lp);
        else
        {
            l->host_close();
            l->leave();
        }
    }
    nola_eos_c_session(mode, lp);
}

bool steam_host_peer(std::string &host, int &port)
{
    {
        std::lock_guard<std::mutex> g(g_smu);
        if (g_link && g_link->running() && g_link->hosting() && !g_link->multi() && g_link->peer())
        {
            host = "127.0.0.1";
            port = g_link->port();
            return true;
        }
    }
    int ep = 0;
    if (nola_eos_c_host_peer(&ep) && ep > 0)
    {
        host = "127.0.0.1";
        port = ep;
        return true;
    }
    return false;
}

void steam_stop()
{
    {
        std::lock_guard<std::mutex> g(g_smu);
        g_personaName.clear();
        if (g_link && g_link->running())
            g_link->stop();
    }
    nola_eos_c_stop();
}

int steam_stop_exit()
{
    nola_eos_c_stop();
    std::lock_guard<std::mutex> g(g_smu);
    g_personaName.clear();
    if (!g_link || !g_link->running())
        return 0;
    return g_link->stop_bounded() ? 1 : 2;
}

int steam_stop_hot_keep_lobby()
{
    nola_eos_c_stop();
    std::lock_guard<std::mutex> g(g_smu);
    g_personaName.clear();
    if (!g_link || !g_link->running())
        return 0;
    return g_link->stop_hot_keep_lobby() ? 1 : 2;
}

void steam_set_wire(const std::string &wire, int wire_chk)
{
    nola_eos_c_set_wire(wire.c_str(), wire_chk);
    std::lock_guard<std::mutex> g(g_smu);
    g_wireVer = wire;
    g_wireChk = wire_chk;
    if (g_link && g_link->running())
        g_link->set_wire(wire, wire_chk);
}

void steam_set_hot_retry(bool on)
{
    std::lock_guard<std::mutex> g(g_smu);
    g_hotRetry = on;
    if (g_link && g_link->running())
        g_link->set_hot_retry(on);
}

void steam_hot_restore(uint64_t lobby, bool hosting, const std::string &wire, uint32_t epoch, int wire_chk)
{
    std::lock_guard<std::mutex> g(g_smu);
    g_wireVer = wire;
    g_wireChk = wire_chk;
    if (g_link && g_link->running())
        g_link->hot_restore(lobby, hosting, wire, epoch, wire_chk);
    else if (lobby != 0)
        g_pendHot = {true, lobby, hosting, epoch};
}

bool steam_invite_user(uint64_t steam_id)
{
    steam::Link *l = link_ready();
    if (!l || !l->hosting() || !steam_id)
        return false;
    l->invite_user(steam_id);
    return true;
}

std::vector<FriendSnap> steam_friend_snaps()
{
    std::lock_guard<std::mutex> g(g_smu);
    if (!g_link || !g_link->running())
        return {};
    return g_link->friend_snaps();
}

void steam_refresh_friends()
{
    steam::Link *l = link_ready();
    if (l)
        l->refresh_friends();
}

uint64_t steam_lobby_id()
{
    std::lock_guard<std::mutex> g(g_smu);
    return (g_link && g_link->running()) ? g_link->lobby() : 0;
}

uint64_t steam_self_id()
{
    std::lock_guard<std::mutex> g(g_smu);
    return (g_link && g_link->running()) ? g_link->self() : 0;
}

bool steam_is_hosting()
{
    std::lock_guard<std::mutex> g(g_smu);
    return g_link && g_link->running() && g_link->hosting();
}

void steam_invite()
{
    steam::Link *l = nullptr;
    bool eosInvite = false;
    {
        std::lock_guard<std::mutex> g(g_smu);
        if (!g_link || !g_link->running())
        {
            if (g_cppNetOff)
                x0::log("steam.invite ok=0 why=cpp_net_off");
            else if (g_resolved == steam::Net::eos)
                eosInvite = true;
            else if (g_resolved == steam::Net::ip)
                x0::log("steam.invite ok=0 why=no_steam_sdk");
            else
                x0::log("steam.invite ok=0 why=unavailable");
            if (!eosInvite)
                return;
        }
        else
            l = g_link;
    }
    if (eosInvite)
    {
        nola_eos_c_invite_copy();
        return;
    }
    if (!l->hosting() && x0_session_mode() == 0 && x0::fi("hostdefault", 1) == 1)
    {
        std::string msg = nola_text::tx(nola_text::T::steam_invite_need_world);
        x0::log("steam.invite ok=0 why=need_world");
        x0::ui_msg("nola_clip", msg, 6);
        return;
    }
    if (x0::is_host() && !s2m_ls_host_up())
    {
        std::string msg = nola_text::tx(nola_text::T::steam_invite_need_world);
        x0::log("steam.invite ok=0 why=host_loading");
        x0::ui_msg("nola_clip", msg, 6);
        return;
    }
    l->invite();
}

void steam_restart()
{
    restart();
}

bool steam_proxy_active()
{
    bool check_eos = false;
    {
        std::lock_guard<std::mutex> g(g_smu);
        if (g_cppNetOff || g_failed)
            return false;
        if (g_resolved == steam::Net::steam)
            return g_link && g_link->running();
        check_eos = (g_resolved == steam::Net::eos);
    }
    return check_eos && nola_eos_c_proxy_active() != 0;
}

std::string steam_status()
{
    std::lock_guard<std::mutex> g(g_smu);
    return status_locked();
}

std::string steam_persona_name()
{
    std::lock_guard<std::mutex> g(g_smu);
    if (g_cppNetOff || g_failed || !g_link || !g_link->ready())
        return {};
    return g_personaName;
}

namespace
{
std::string cmd(const std::vector<std::string> &a)
{
    std::string sub = a.size() >= 2 ? a[1] : "status";
    if (sub == "invite")
    {
        steam_invite();
        return "invite queued";
    }
    if (sub == "find")
        return steam_find() ? "find queued" : "steam not ready (or steamjoin=0)";
    if (sub == "restart")
    {
        restart();
        return steam_status();
    }
    std::lock_guard<std::mutex> g(g_smu);
    if (!g_link || !g_link->running())
        return status_locked();
    if (sub == "join" && a.size() >= 3)
    {
        g_link->join(std::strtoull(a[2].c_str(), nullptr, 10));
        return "join queued";
    }
    if (sub == "leave")
    {
        g_link->leave();
        return "leave queued";
    }
    return g_link->status();
}

void apply_host()
{
    if (x0_session_mode() != 1)
        return;
    steam::HostOpts o = host_opts();
    std::lock_guard<std::mutex> g(g_smu);
    g_hostReady = o.ready;
    if (g_link && g_link->running() && g_link->hosting())
        g_link->host_open(o);
}

void reg_init()
{
    if (g_hooked)
        return;
    g_hooked = true;
    // Only flags that change how the link starts need a stop/start.
    for (const char *k : {"cpp_net", "netlisten", "steamice"})
        x0::on_flag(x0::Mod::x0, k, [](const std::string &, const x0::Val &, const x0::Val &) { restart(); });
    // netsteamwait only bounds a future start; retry now only when the link is not running.
    x0::on_flag(x0::Mod::x0, "netsteamwait", [](const std::string &, const x0::Val &, const x0::Val &) {
        bool run = false;
        {
            std::lock_guard<std::mutex> g(g_smu);
            run = g_link && g_link->running() && !g_failed;
        }
        if (!run)
            restart();
    });
    // Lobby type/tag are applied by host_open without reconnecting the link.
    for (const char *k : {"steamdev", "steamtag"})
        x0::on_flag(x0::Mod::x0, k, [](const std::string &, const x0::Val &, const x0::Val &) { apply_host(); });
    x0::on_flag(x0::Mod::x0, "maxclients", [](const std::string &, const x0::Val &, const x0::Val &) {
        if (x0_session_mode() != 1)
            return;
        steam::HostOpts o = host_opts();
        std::lock_guard<std::mutex> g(g_smu);
        if (g_link && g_link->running() && g_link->hosting())
            g_link->host_limit(o.members, o.multi);
    });
    // Home is also the downed-player UI key; never open the Steam overlay over a bleeding-out player.
    x0::key(x0::Mod::x0, VK_HOME, [] {
        const auto &downed = x0::iface().local_downed;
        if (downed && downed())
        {
            x0::log("steam.invite ok=0 why=downed");
            return;
        }
        steam_invite();
    });
    x0::cmd(x0::Mod::x0, "steam", &cmd);
    x0::status(x0::Mod::x0, [] { return steam_status(); });
    restart();
}
::x0::ModReg g_reg(::x0::Mod::x0, "steam", &reg_init);
} // namespace
} // namespace s2r

extern "C" void nola_steam_c_emit_note(const void *p)
{
    if (!p)
        return;
    const auto &n = *static_cast<const s2r::SteamNote *>(p);
    s2r::note(n);
}
