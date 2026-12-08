#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "s2r_steam.h"

#include "s2m_text.h"
#include "s2r_net.h"
#include "s2r_x0.h"
#include "s2x.h"

#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace s2r
{
    namespace
    {
        std::mutex g_smu;
        steam::Link* g_link = nullptr;
        bool g_failed = false;
        bool g_hooked = false;
        bool g_invited = false;
        bool g_badnet = false;
        bool g_cppNetOff = false;
        bool g_livePeer = false;
        steam::Net g_wanted = steam::Net::auto_net;
        steam::Net g_resolved = steam::Net::ip;
        std::string g_routeWhy;
        SteamNoteFn g_menu;

        const char* net_name(steam::Net n)
        {
            switch (n)
            {
            case steam::Net::auto_net: return "auto";
            case steam::Net::steam: return "steam";
            case steam::Net::eos: return "eos";
            case steam::Net::ip: return "ip";
            }
            return "?";
        }

        void say(const std::string& s)
        {
            x0::post([s] { x0::log(s); });
        }
        void say_lvl(uint8_t lv, const std::string& s)
        {
            x0::post([lv, s] { x0::log(static_cast<x0::LogLevel>(lv), s); });
        }

        std::string lf_quote(std::string_view s)
        {
            if (s.empty()) return "\"\"";
            bool need = false;
            for (unsigned char c : s)
                if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=') { need = true; break; }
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

        steam::Net wanted()
        {
            std::string v = x0::fs("net", "auto");
            steam::Net n = steam::Net::auto_net;
            if (!steam::parse_net(v, n))
            {
                if (!g_badnet) x0::logf(x0::LogLevel::Warn, "steam.route why=bad_flag net=%s fallback=auto", lf_quote(v).c_str());
                g_badnet = true;
                n = steam::Net::auto_net;
            }
            return n;
        }

        std::string status_locked()
        {
            if (g_link && g_link->running()) return g_link->status();
            if (g_failed) return "steam failed (LAN only)";
            if (g_cppNetOff) return "steam off (cpp_net=0)";
            if (g_resolved == steam::Net::eos) return "eos pending (LAN only)";
            if (g_resolved == steam::Net::ip)
                return g_wanted == steam::Net::auto_net ? "steam off (auto->ip: no SDK)" : "steam off (net=ip)";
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
            return o;
        }

        void note(SteamNote n)
        {
            if (g_menu) g_menu(n);
            else x0::logf("steam.note ok=0 why=no_menu_handler kind=%d name=%s", (int)n.kind, lf_quote(n.name).c_str());
        }

        steam::Link* link_ready()
        {
            std::lock_guard<std::mutex> g(g_smu);
            return g_link && g_link->ready() ? g_link : nullptr;
        }

        void handle(const steam::Event& e)
        {
            using K = steam::Event::Kind;
            SteamNote n;
            n.lobby = e.lobby;
            n.id = e.id;
            n.name = e.name;
            n.n = e.n;
            n.max = e.max;
            n.code = e.code;
            n.why = e.why;
            switch (e.kind)
            {
            case K::ready: return;
            case K::hosting:
            {
                n.kind = SteamNote::Kind::hosting;
                note(n);
                if (x0::fi("steaminvite", 0) == 1 && !g_invited)
                {
                    g_invited = true;
                    if (steam::Link* l = link_ready()) l->invite();
                }
                return;
            }
            case K::closed: n.kind = SteamNote::Kind::closed; note(n); return;
            case K::member_in:
            case K::member_out:
            {
                n.kind = e.kind == K::member_in ? SteamNote::Kind::member_in : SteamNote::Kind::member_out;
                note(n);
                if (x0_session_mode() == 1 && x0_config().maxclients <= 1)
                {
                    x0::log("steam.route act=relay_restart why=single_slot_member");
                    x0_start();
                }
                return;
            }
            case K::joined:
            {
                n.kind = SteamNote::Kind::joined;
                int lp = x0_config_role(false).listen;
                steam::Link* l = link_ready();
                if (!l)
                {
                    x0::log(x0::LogLevel::Warn, "steam.join_ok ok=0 why=link_stopped");
                    return;
                }
                l->set_relay_port(lp);
                n.port = l->port();
                x0::logf("steam.join_ready ok=1 lobby=%llu peer=%llu name=%s n=%d max=%d port=%d relay_port=%d",
                         (unsigned long long)n.lobby, (unsigned long long)n.id, lf_quote(n.name).c_str(), n.n, n.max, n.port, lp);
                note(n);
                return;
            }
            case K::join_fail:
            {
                bool soft = e.n == 1 && (e.code == 0 || e.code == steam::ENTER_DOESNT_EXIST || e.code == steam::ENTER_NOT_NOLA || e.code == steam::ENTER_NO_HOST);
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
            case K::host_left: n.kind = SteamNote::Kind::host_left; note(n); return;
            case K::join_deferred: n.kind = SteamNote::Kind::join_deferred; note(n); return;
            }
        }

        void on_event(const steam::Event& e)
        {
            x0::post([e] { handle(e); });
        }

        void on_fail()
        {
            x0::post([] {
                {
                    std::lock_guard<std::mutex> g(g_smu);
                    g_failed = true;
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
                if (g_link && g_link->running()) g_link->stop();
                g_failed = false;
            }
            if (!x0::fon("cpp_net"))
            {
                {
                    std::lock_guard<std::mutex> g(g_smu);
                    g_cppNetOff = true;
                    g_wanted = steam::Net::ip;
                    g_resolved = steam::Net::ip;
                    g_routeWhy = "cpp_net=0";
                }
                x0::log("steam.route mode=off why=cpp_net_off");
                return;
            }
            steam::Net w = wanted();
            std::string why;
            steam::Sdk sdk = w == steam::Net::auto_net ? steam::detect_sdk(&why) : steam::Sdk::none;
            steam::Net r = steam::resolve_net(w, sdk);
            if (w != steam::Net::auto_net) why = "explicit";
            {
                std::lock_guard<std::mutex> g(g_smu);
                g_cppNetOff = false;
                g_wanted = w;
                g_resolved = r;
                g_routeWhy = why;
            }
            if (r == steam::Net::eos)
            {
                x0::logf("steam.route mode=eos wanted=%s why=%s fallback=ip", net_name(w), lf_quote(why).c_str());
                return;
            }
            if (r == steam::Net::ip)
            {
                if (w == steam::Net::auto_net) x0::logf("steam.route mode=ip wanted=%s why=%s", net_name(w), lf_quote(why).c_str());
                else x0::log("steam.route mode=ip wanted=ip why=explicit");
                return;
            }
            if (w == steam::Net::auto_net) x0::logf("steam.route mode=steam wanted=%s why=%s", net_name(w), lf_quote(why).c_str());
            else x0::log("steam.route mode=steam wanted=steam why=explicit");
            Config c = x0_config();
            steam::Config sc;
            sc.role = x0::role();
            sc.net_port = c.listen;
            double sw = x0::fd("netsteamwait", 60);
            sc.wait_s = sw > 0 ? sw : 60;
            const wchar_t* cl = GetCommandLineW();
            sc.cmdline = cl ? cl : L"";
            bool host = x0_session_mode() == 1;
            steam::HostOpts ho;
            if (host) ho = host_opts();
            std::lock_guard<std::mutex> g(g_smu);
            if (!g_link) g_link = new steam::Link();
            g_link->set_log_lvl(say_lvl);
            if (!g_link->start(sc, say, on_fail, on_event))
            {
                g_failed = true;
                x0::log(x0::LogLevel::Warn, "steam.service ok=0 why=start_failed fallback=ip");
                return;
            }
            g_link->set_live_peer(g_livePeer);
            if (host) g_link->host_open(ho);
            x0::log("steam.service ok=1 state=on");
        }
    }

    void steam_menu(SteamNoteFn fn) { g_menu = std::move(fn); }

    bool steam_find()
    {
        if (x0::fi("steamjoin", 1) != 1) return false;
        steam::Link* l = link_ready();
        if (!l) return false;
        steam::FindOpts o;
        o.friends = true;
        o.search = x0::fi("steamdev", 0) == 1;
        o.tag = x0::fs("steamtag", "nola-dev");
        l->find(o);
        return true;
    }

    void steam_join(uint64_t lobby)
    {
        if (!lobby) return;
        steam::Link* l = link_ready();
        if (l) l->join(lobby);
    }

    void steam_set_live_peer(bool v)
    {
        std::lock_guard<std::mutex> g(g_smu);
        g_livePeer = v;
        if (g_link) g_link->set_live_peer(v);
    }

    void steam_session(int mode, const std::string& peer, int port, int listen_port)
    {
        steam::Link* l = nullptr;
        {
            std::lock_guard<std::mutex> g(g_smu);
            if (g_link && g_link->running()) l = g_link;
        }
        if (!l) return;
        const int lp = listen_port > 0 ? listen_port : x0_config().listen;
        if (mode == 1)
        {
            g_invited = false;
            l->host_open(host_opts(lp));
            return;
        }
        if (mode == 0)
        {
            l->host_close();
            l->leave();
            return;
        }
        if (peer == "127.0.0.1" && port == l->port()) l->set_relay_port(lp);
        else
        {
            l->host_close();
            l->leave();
        }
    }

    bool steam_host_peer(std::string& host, int& port)
    {
        std::lock_guard<std::mutex> g(g_smu);
        if (!g_link || !g_link->running() || !g_link->hosting() || g_link->multi() || !g_link->peer()) return false;
        host = "127.0.0.1";
        port = g_link->port();
        return true;
    }

    void steam_stop()
    {
        std::lock_guard<std::mutex> g(g_smu);
        if (g_link && g_link->running()) g_link->stop();
    }

    int steam_stop_exit()
    {
        std::lock_guard<std::mutex> g(g_smu);
        if (!g_link || !g_link->running()) return 0;
        return g_link->stop_bounded() ? 1 : 2;
    }

    void steam_invite()
    {
        steam::Link* l = nullptr;
        {
            std::lock_guard<std::mutex> g(g_smu);
            if (!g_link || !g_link->running())
            {
                if (g_cppNetOff)
                    x0::log("steam.invite ok=0 why=cpp_net_off");
                else if (g_resolved == steam::Net::eos)
                    x0::log("steam.invite ok=0 why=eos_unimplemented");
                else if (g_resolved == steam::Net::ip)
                    x0::logf("steam.invite ok=0 why=%s", g_wanted == steam::Net::auto_net ? "no_steam_sdk" : "net_ip");
                else
                    x0::log("steam.invite ok=0 why=unavailable");
                return;
            }
            l = g_link;
        }
        if (!l->hosting() && x0_session_mode() == 0 && x0::fi("hostdefault", 1) == 1)
        {
            std::string msg = nola_text::tx(nola_text::T::steam_invite_need_world);
            x0::log("steam.invite ok=0 why=need_world");
            x0::ui_msg("nola", msg, 6);
            return;
        }
        l->invite();
    }

    std::string steam_status()
    {
        std::lock_guard<std::mutex> g(g_smu);
        return status_locked();
    }

    namespace
    {
        std::string cmd(const std::vector<std::string>& a)
        {
            std::string sub = a.size() >= 2 ? a[1] : "status";
            if (sub == "invite")
            {
                steam_invite();
                return "invite queued";
            }
            if (sub == "find") return steam_find() ? "find queued" : "steam not ready (or steamjoin=0)";
            if (sub == "restart")
            {
                restart();
                return steam_status();
            }
            std::lock_guard<std::mutex> g(g_smu);
            if (!g_link || !g_link->running()) return status_locked();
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
            if (x0_session_mode() != 1) return;
            steam::HostOpts o = host_opts();
            std::lock_guard<std::mutex> g(g_smu);
            if (g_link && g_link->running() && g_link->hosting()) g_link->host_open(o);
        }

        void reg_init()
        {
            if (g_hooked) return;
            g_hooked = true;
            // Only flags that change how the link starts need a stop/start.
            for (const char* k : {"net", "cpp_net", "netlisten"})
                x0::on_flag(x0::Mod::x0, k, [](const std::string&, const x0::Val&, const x0::Val&) { restart(); });
            // netsteamwait only bounds a future start; retry now only when the link is not running.
            x0::on_flag(x0::Mod::x0, "netsteamwait", [](const std::string&, const x0::Val&, const x0::Val&) {
                bool run = false;
                {
                    std::lock_guard<std::mutex> g(g_smu);
                    run = g_link && g_link->running() && !g_failed;
                }
                if (!run) restart();
            });
            // Lobby type/tag are applied by host_open without reconnecting the link.
            for (const char* k : {"steamdev", "steamtag"})
                x0::on_flag(x0::Mod::x0, k, [](const std::string&, const x0::Val&, const x0::Val&) { apply_host(); });
            x0::on_flag(x0::Mod::x0, "maxclients", [](const std::string&, const x0::Val&, const x0::Val&) {
                if (x0_session_mode() != 1) return;
                steam::HostOpts o = host_opts();
                std::lock_guard<std::mutex> g(g_smu);
                if (g_link && g_link->running() && g_link->hosting()) g_link->host_limit(o.members, o.multi);
            });
            x0::key(x0::Mod::x0, VK_HOME, [] { steam_invite(); });
            x0::cmd(x0::Mod::x0, "steam", &cmd);
            x0::status(x0::Mod::x0, [] { return steam_status(); });
            restart();
        }
        ::x0::ModReg g_reg(::x0::Mod::x0, "steam", &reg_init);
    }
}
