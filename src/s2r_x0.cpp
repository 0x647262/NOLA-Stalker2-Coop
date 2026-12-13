#include "nola_seh.h"
#include "s2r_x0.h"

#include "s2r_net.h"
#include "s2m_menu_logic.h"
#include "s2m_text.h"
#include "s2r_steam.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "nola_diag.h"
#include "nola_hash.h"
#include "s2x_fr.h"
#include "s2x_hot_logic.h"
#include "s2x_log_secret.h"
#include "s2n_join_api.h"

#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <polyhook2/Detour/x64Detour.hpp>
#include "s2x_hot.h"

extern "C"
{
    void s2r_x0_no_void()
    {
    }
    void s2r_x0_no_ptr(void *)
    {
    }
    bool s2r_x0_no_lanes_probe(int)
    {
        return false;
    }
    void s2m_menu_shutdown();
    void s2x_bridge_set_net_probe(bool (*fn)(int view, double *last_rx_age, bool *sx_busy));
    void s2x_bridge_set_lanes_probe(bool (*fn)(int view));
    void s2x_bridge_set_iw_probe(bool (*fn)(int view, bool *loading));
    void s2m_damage_set_link_rtt(double (*fn)());
}
#pragma comment(linker, "/alternatename:s2n_join_shutdown=s2r_x0_no_void")
#pragma comment(linker, "/alternatename:s2m_menu_shutdown=s2r_x0_no_void")
#pragma comment(linker, "/alternatename:s2m_wshot_unroot_all=s2r_x0_no_void")
#pragma comment(linker, "/alternatename:s2m_save_host_session_end=s2r_x0_no_void")
#pragma comment(linker, "/alternatename:s2x_bridge_set_net_probe=s2r_x0_no_ptr")
#pragma comment(linker, "/alternatename:s2x_bridge_set_lanes_probe=s2r_x0_no_ptr")
#pragma comment(linker, "/alternatename:s2x_bridge_set_iw_probe=s2r_x0_no_ptr")
#pragma comment(linker, "/alternatename:s2m_damage_set_link_rtt=s2r_x0_no_ptr")

namespace s2r
{
namespace
{
enum class SessionMode : int
{
    Off = 0,
    Host = 1,
    Client = 2
};
constexpr int kByeShutdownMs = 300;

const char *session_mode_name(SessionMode m)
{
    switch (m)
    {
    case SessionMode::Off:
        return "off";
    case SessionMode::Host:
        return "host";
    case SessionMode::Client:
        return "client";
    }
    return "unknown";
}

std::mutex g_mu;
Net *g_net = nullptr;
uint64_t g_seq = 0;
uint64_t g_peek_seq = 0;
std::string g_peek_cache;
uint64_t g_peekOverwrites = 0;
uint64_t g_vseq[proto::MAXV] = {};
bool g_hooked = false;
SessionMode g_mode = SessionMode::Off;
std::string g_speer;
int g_sport = 0;
uint64_t g_lobby = 0;
bool g_dormantLogged = false;
size_t g_pidx = 0;
double g_pstart = 0;
bool g_ptick = false;
long long g_pticks = 0;
const char *g_pwhy = "-";
uint32_t g_hotEpoch = 0;
bool g_hotRetry = false;
std::string g_wireVer;
int g_wireChk = 1;

bool bridge_net_probe(int view, double *last_rx_age, bool *sx_busy)
{
    Stats st;
    if (!x0_stats(st) || view < 0 || view >= proto::MAXV)
        return false;
    if (last_rx_age)
        *last_rx_age = st.view_last_rx_age[view];
    if (sx_busy)
        *sx_busy = st.sx_busy;
    return true;
}

bool bridge_lanes_probe(int view)
{
    Stats st;
    if (!x0_stats(st) || view < 0 || view >= proto::MAXV)
        return false;
    return st.view_peer_lanes[view];
}

bool bridge_iw_probe(int view, bool *loading)
{
    Stats st;
    if (!x0_stats(st) || view < 0 || view >= proto::MAXV)
        return false;
    if (loading)
        *loading = st.view_peer_loading[view];
    return true;
}

void refresh_wire_cfg()
{
    std::string ver = nola::hash::self_build_id(x0::fs("build_md5", ""));
    {
        std::lock_guard<std::mutex> g(g_mu);
        g_wireVer = ver;
    }
    g_wireChk = static_cast<int>(x0::fi("wirechk", 1));
    steam_set_wire(ver, g_wireChk);
}

bool menu_on()
{
    static const x0::Flag f_joinmenu{"joinmenu", int64_t{1}};
    return f_joinmenu.i() == 1;
}

std::string host_name()
{
    wchar_t b[256] = {};
    DWORD n = 255;
    if (!GetComputerNameExW(ComputerNameDnsHostname, b, &n) || n == 0)
        return "host";
    std::string o;
    for (DWORD i = 0; i < n; ++i)
        o += (b[i] > 0 && b[i] < 0x80) ? (char)b[i] : '?';
    return o;
}

Net &net()
{
    if (!g_net)
        g_net = new Net();
    return *g_net;
}

const char *const kKeys[] = {"cpp_net",   "netpeer",  "netlisten", "netpeerport", "netdx",    "netloss",
                             "netrecord", "netfiles", "netloop",   "maxclients",  "netlocal", "joinmenu"};

void say(const std::string &s)
{
    x0::post([s] { x0::log(s); });
}
void say_lvl(uint8_t lv, const std::string &s)
{
    x0::post([lv, s] { x0::log(static_cast<x0::LogLevel>(lv), s); });
}

using PreExitFn = void (*)(void *);
uint64_t g_peTramp = 0;
PLH::x64Detour *g_peDet = nullptr;

bool mem_eq_seh(const uint8_t *p, const uint8_t *b, size_t n)
{
    __try
    {
        return std::memcmp(p, b, n) == 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

void pe_detour(void *eng)
{
    x0_pre_exit();
    reinterpret_cast<PreExitFn>(g_peTramp)(eng);
}

void pe_install()
{
    static bool tried = false;
    if (tried)
        return;
    tried = true;
    static const uint8_t kPE[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0x80, 0x3D};
    auto *base = reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
    uint8_t *at = base + 0x56cca96;
    if (!mem_eq_seh(at, kPE, sizeof kPE))
    {
        x0::log(x0::LogLevel::Warn, "net.preexit ok=0 why=bytes_differ act=fallback_timeout");
        return;
    }
    g_peDet = new x0::hot::Detour((uint64_t)at, (uint64_t)&pe_detour, &g_peTramp);
    bool ok = g_peDet->hook();
    x0::logf(ok ? x0::LogLevel::Info : x0::LogLevel::Warn, "net.preexit ok=%d act=detour", ok ? 1 : 0);
    if (!ok)
    {
        delete g_peDet;
        g_peDet = nullptr;
        g_peTramp = 0;
    }
}
} // namespace

void x0_pre_exit()
{
    S2FR(x0::fr::session_end("quit"));
    nola::diag::summary();
    s2n_join_shutdown();
    s2m_menu_shutdown();
    s2m_wshot_unroot_all();
    static const x0::Flag f_peerbye{"peerbye", int64_t{1}}, f_steamexitstop{"steamexitstop", int64_t{1}};
    if (f_peerbye.i() == 1)
    {
        bool ok = x0_bye(kByeShutdownMs);
        x0::logf("net.preexit ok=%d act=bye", ok ? 1 : 0);
    }
    if (f_steamexitstop.i() != 1)
        return;
    double t = clock_s();
    int r = steam_stop_exit();
    if (r == 1)
        x0::logf("steam.preexit ok=1 act=stop dur_ms=%.0f", (clock_s() - t) * 1000);
    else if (r == 2)
        x0::logf(x0::LogLevel::Warn, "steam.preexit ok=0 why=timeout act=left_running dur_ms=%.0f",
                 (clock_s() - t) * 1000);
}

Config x0_config()
{
    return x0_config_role(x0::is_host());
}

namespace
{
// Session fields role_config() reads. role_config() reaches steam_host_peer() and steam_proxy_active(), which take
// g_smu and g_emu, so it must run with g_mu released. Callers copy these fields under g_mu first.
struct RoleSnap
{
    SessionMode mode = SessionMode::Off;
    std::string speer;
    int sport = 0;
    size_t pidx = 0;
    std::string wireVer;
    uint32_t hotEpoch = 0;
    bool hotRetry = false;
};

// This process: id from process id + creation time, so a hot-reloaded DLL (a fresh image in the same process) tells
// peers the same id.
struct ProcInfo
{
    uint32_t pid = 0;
    int64_t started_unix = 0;
};

const ProcInfo &proc_info()
{
    static const ProcInfo p = [] {
        ProcInfo r;
        FILETIME created{}, exited{}, kernel{}, user{};
        if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        {
            ULARGE_INTEGER t;
            t.LowPart = created.dwLowDateTime;
            t.HighPart = created.dwHighDateTime;
            r.started_unix = static_cast<int64_t>(t.QuadPart / 10000000ULL) - 11644473600LL;
        }
        r.pid = GetCurrentProcessId();
        return r;
    }();
    return p;
}

constexpr const char *kJoinsEnv = "NOLA_LINK_JOINS";

std::mutex g_linkMu; // leaf lock: the net thread reads the world while the game thread writes it
std::string g_linkWorld;
int g_linkKh = -1;

// What this process tells its peer in T_HELLO. Runs on the net thread: takes no lock but g_linkMu.
link::Ident link_ident()
{
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER t;
    t.LowPart = ft.dwLowDateTime;
    t.HighPart = ft.dwHighDateTime;
    const int64_t now = static_cast<int64_t>(t.QuadPart / 10000000ULL) - 11644473600LL;
    const ProcInfo &pi = proc_info();
    std::lock_guard<std::mutex> g(g_linkMu);
    return link::self_ident(pi.pid, pi.started_unix, x0::log_session_id(), now, g_linkWorld, g_linkKh);
}

// Caller holds g_mu.
RoleSnap role_snap_locked()
{
    return RoleSnap{g_mode, g_speer, g_sport, g_pidx, g_wireVer, g_hotEpoch, g_hotRetry};
}

Config role_config(bool host, const RoleSnap &s)
{
    Config c;
    c.role = host ? "host" : "client";
    static const x0::Flag f_netlisten{"netlisten", int64_t{0}}, f_netpeerport{"netpeerport", int64_t{0}},
        f_netdx{"netdx", 0.0}, f_netloss{"netloss", 0.0}, f_netrecord{"netrecord", int64_t{0}},
        f_netloop{"netloop", int64_t{2}}, f_netfiles{"netfiles", int64_t{0}}, f_maxclients{"maxclients", int64_t{4}},
        f_netlocal{"netlocal", int64_t{0}}, f_netbin{"netbin", int64_t{1}}, f_peersilent{"peersilent", 5.0},
        f_peerleft{"peerleft", 60.0};
    int64_t l = f_netlisten.i();
    int64_t p = f_netpeerport.i();
    c.listen = (int)(l > 0 ? l : (host ? 7779 : 7778));
    c.peer_port = (int)(p > 0 ? p : (host ? 7778 : 7779));
    auto ps = nola::peers(x0::fs("netpeer", "127.0.0.1"));
    c.peer_host = ps.empty() ? std::string() : ps[s.pidx % ps.size()];
    if (s.mode == SessionMode::Client && !s.speer.empty() && s.sport > 0)
    {
        c.peer_host = s.speer;
        c.peer_port = s.sport;
    }
    // Registered here so every net.* line that prints the peer (net.start, net.listen, net.err act=resolve) is
    // already redacted; IP literals are skipped and `:port` is stripped.
    for (const auto &peer : ps)
        x0::log_add_peer_secret(peer);
    x0::log_add_peer_secret(c.peer_host);
    c.disc_name = host_name();
    c.dir = x0::bridge_dir();
    c.dx = f_netdx.d();
    c.loss = f_netloss.d();
    if (f_netrecord.i() == 1)
        c.record = x0::bridge_file(L"relay_record.txt");
    int64_t lp = f_netloop.i();
    c.loop_ms = (int)(lp >= 1 && lp <= 1000 ? lp : 2);
    c.files = f_netfiles.i() == 1;
    int64_t mc = f_maxclients.i();
    c.maxclients = (int)(mc < 1 ? 1 : mc > proto::MAXV ? proto::MAXV : mc);
    c.local_only = f_netlocal.i() == 1;
    c.netbin = f_netbin.i() == 1;
    if (s.mode == SessionMode::Host && c.maxclients <= 1)
    {
        std::string sh;
        int sp = 0;
        if (steam_host_peer(sh, sp))
        {
            c.peer_host = sh;
            c.peer_port = sp;
        }
    }
    c.slot_silent = f_peersilent.d();
    c.slot_left = f_peerleft.d();
    c.wire_ver = s.wireVer.empty() ? nola::hash::self_build_id(x0::fs("build_md5", "")) : s.wireVer;
    c.wire_chk = static_cast<int>(x0::fi("wirechk", 1));
    c.hot_epoch = s.hotEpoch;
    c.hot_retry = s.hotRetry;
    c.link_self = link_ident;
    {
        char buf[1024];
        const DWORD n = GetEnvironmentVariableA(kJoinsEnv, buf, sizeof buf);
        if (n > 0 && n < sizeof buf)
            c.joins_seed.assign(buf, n);
    }
    c.joins_save = [](const std::string &v) { SetEnvironmentVariableA(kJoinsEnv, v.c_str()); };
    c.proxy_active = steam_proxy_active();
    c.sx_wan_kbps = static_cast<int>(std::clamp<int64_t>(x0::fi("sxwankbps", 256), 8, 100000));
#ifdef S2X_DEVCMD
    c.delay_ms = std::clamp(x0::fd("netdelay", 0.0), 0.0, 5000.0);
    c.jitter_ms = std::clamp(x0::fd("netjitter", 0.0), 0.0, 5000.0);
    c.reorder = x0::fi("netreorder", 0) == 1;
#endif
    {
        std::string t;
        if (x0::data("mc_tags.tsv", t))
        {
            c.tag_lanes = tag_lanes_d1(t);
            if (c.maxclients > 1)
                c.relay_tags = relay_tags_d1(t);
        }
        else if (c.maxclients > 1)
            x0::log(x0::LogLevel::Warn, "net.hub ok=0 why=mc_tags_missing");
    }
    return c;
}
} // namespace

Config x0_config_role(bool host)
{
    RoleSnap s;
    {
        std::lock_guard<std::mutex> g(g_mu);
        s = role_snap_locked();
    }
    return role_config(host, s);
}

namespace
{
// A peer repoint must keep the handed-off coop state: only an explicit session change resets it.
bool net_start(bool reset_coop)
{
    bool was = false;
    {
        std::lock_guard<std::mutex> g(g_mu);
        Net &n = net();
        was = n.running();
        n.stop();
    }
    if (was && reset_coop)
        x0::coop_session_reset();
    RoleSnap rs;
    {
        std::lock_guard<std::mutex> g(g_mu);
        g_seq = 0;
        g_peek_seq = 0;
        g_peek_cache.clear();
        g_peekOverwrites = 0;
        for (auto &q : g_vseq)
            q = 0;
        static const x0::Flag f_cpp_net{"cpp_net"};
        if (!f_cpp_net.on())
        {
            x0::log("net.start ok=0 why=cpp_net_off");
            return false;
        }
        if (menu_on() && g_mode == SessionMode::Off)
        {
            if (!g_dormantLogged)
                x0::log("net.start ok=0 state=dormant why=joinmenu");
            g_dormantLogged = true;
            return false;
        }
        g_dormantLogged = false;
        rs = role_snap_locked();
    }
    // role_config() takes g_smu and g_emu via steam_host_peer()/steam_proxy_active(), so run it with g_mu released.
    Config c = role_config(x0::is_host(), rs);
    if (c.peer_host.empty())
    {
        x0::log(x0::LogLevel::Warn, "net.start ok=0 why=empty_peer");
        return false;
    }
    std::lock_guard<std::mutex> g(g_mu);
    Net &n = net();
    n.set_log_lvl(say_lvl);
    bool ok = n.start(c, say);
    g_pstart = clock_s();
    x0::logf(ok ? x0::LogLevel::Info : x0::LogLevel::Warn,
             "net.start ok=%d role=%s listen=%d peer=%s:%d files=%d loop_ms=%d", ok ? 1 : 0, c.role.c_str(), c.listen,
             c.peer_host.c_str(), c.peer_port, (int)c.files, c.loop_ms);
    if (ok && n.hub())
        x0::logf("net.hub ok=1 maxclients=%d relay_tags=%d listen=%d", c.maxclients, (int)c.relay_tags.size(),
                 c.listen);
    return ok;
}
} // namespace

bool x0_start()
{
    return net_start(true);
}

void x0_stop()
{
    std::lock_guard<std::mutex> g(g_mu);
    if (g_net)
        g_net->stop();
}

bool x0_active()
{
    std::lock_guard<std::mutex> g(g_mu);
    return g_net && g_net->running();
}

bool x0_mailbox()
{
    std::lock_guard<std::mutex> g(g_mu);
    static const x0::Flag f_cpp_net{"cpp_net"};
    if (f_cpp_net.on() && menu_on() && g_mode == SessionMode::Off)
        return true;
    return g_net && g_net->running() && !g_net->config().files;
}

void x0_out(std::string text)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (g_net && g_net->running())
        g_net->put_out(std::move(text));
}

bool x0_in(std::string &text)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_net || !g_net->running())
        return false;
    if (!g_net->take_in(text, g_seq))
        return false;
    if (g_peek_seq < g_seq)
    {
        g_peek_seq = g_seq;
        if (!g_peek_cache.empty())
            ++g_peekOverwrites;
        g_peek_cache = text;
    }
    return true;
}

bool x0_peek_in(std::string &text)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_peek_cache.empty())
    {
        text.swap(g_peek_cache);
        g_peek_cache.clear();
        return true;
    }
    if (!g_net || !g_net->running())
        return false;
    return g_net->peek_in(text, g_peek_seq);
}

bool x0_bye(int wait_ms)
{
    std::lock_guard<std::mutex> g(g_mu);
    return g_net && g_net->running() && g_net->bye(wait_ms);
}

bool x0_take_bye(uint64_t &seen, std::string &sid, bool *real)
{
    std::lock_guard<std::mutex> g(g_mu);
    return g_net && g_net->take_bye(seen, sid, real);
}

bool x0_in_view(int view, std::string &text)
{
    if (view == 0)
        return x0_in(text);
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_net || !g_net->running() || view < 0 || view >= proto::MAXV)
        return false;
    return g_net->take_in(view, text, g_vseq[view]);
}

size_t x0_drain_poses(int view, PoseStamp *out, size_t max_out)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_net || !g_net->running() || view < 0 || view >= proto::MAXV)
        return 0;
    return g_net->drain_poses(view, out, max_out);
}

bool x0_take_bye_view(int view, uint64_t &seen, std::string &sid, bool *real)
{
    std::lock_guard<std::mutex> g(g_mu);
    return g_net && g_net->take_bye(view, seen, sid, real);
}

bool x0_roster(Roster &r)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_net || !g_net->running())
        return false;
    r = g_net->roster();
    return r.hub;
}

int x0_x1_budget(int view)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_net || !g_net->running())
        return 0;
    return g_net->x1_budget(view);
}

std::string x0_status()
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_net || !g_net->running())
        return menu_on() && g_mode == SessionMode::Off ? "net dormant (joinmenu: solo until the NOLA menu entry)"
                                                       : "net off";
    Stats s = g_net->stats();
    const Config &c = g_net->config();
    double now = clock_s();
    char b[320];
    std::snprintf(b, sizeof b,
                  "net on listen=%d peer=%s:%d bound=%d files=%d sent=%llu recv=%llu in=%llu stale=%llu apps=%llu "
                  "npcs=%llu rx_age=%.1f",
                  c.listen, c.peer_host.c_str(), c.peer_port, (int)s.bound, (int)c.files,
                  (unsigned long long)s.tot_sent, (unsigned long long)s.tot_recv, (unsigned long long)s.tot_written,
                  (unsigned long long)s.stale, (unsigned long long)s.apps, (unsigned long long)s.npcs,
                  s.last_rx < 0 ? -1.0 : now - s.last_rx);
    std::string o = std::string(b) + " bye_tx=" + std::to_string(s.byes_tx) + " bye_rx=" + std::to_string(s.byes_rx);
    o += " peek_ov=" + std::to_string(g_peekOverwrites);
    if (g_net->hub())
        o += " hub clients=" + std::to_string(s.conns) + "/" + std::to_string(c.maxclients) +
             " peer_tx=" + std::to_string(s.peer_tx) + " roster_tx=" + std::to_string(s.roster_tx) +
             " full_tx=" + std::to_string(s.full_tx) + " app_fwd=" + std::to_string(s.app_fwd);
    else if (s.roster_rx || s.full_rx)
        o += " views you=" + std::to_string(g_net->roster().you) + " peer_rx=" + std::to_string(s.peer_rx) +
             " roster_rx=" + std::to_string(s.roster_rx) + " full_rx=" + std::to_string(s.full_rx);
    if (s.disc_rx || s.disc_tx)
        o += " disc_rx=" + std::to_string(s.disc_rx) + " disc_tx=" + std::to_string(s.disc_tx);
    if (g_mode != SessionMode::Off)
        o += std::string(" nola=") + (g_mode == SessionMode::Host ? "host" : "join");
    o += " ptick=" + std::to_string(g_pticks) + "/" + g_pwhy + " pidx=" + std::to_string(g_pidx) +
         " pstart_age=" + std::to_string((int)(now - g_pstart));
    return o;
}

bool x0_session(int mode, const std::string &peer, int port, std::string &why)
{
    if (mode < static_cast<int>(SessionMode::Off) || mode > static_cast<int>(SessionMode::Client))
    {
        why = nola_text::tx(nola_text::T::why_bad_mode);
        return false;
    }
    const SessionMode m = static_cast<SessionMode>(mode);
    x0::log_add_peer_secret(peer);
    static const x0::Flag f_menurole{"menurole", int64_t{1}};
    bool rt = f_menurole.i() == 1;
    if (!rt && m == SessionMode::Host && !x0::is_host())
    {
        why = nola_text::tx(nola_text::T::why_not_host);
        return false;
    }
    if (!rt && m == SessionMode::Client && !x0::is_client())
    {
        why = nola_text::tx(nola_text::T::why_not_client);
        return false;
    }
    if (m == SessionMode::Client && (peer.empty() || port < 1 || port > 65535))
    {
        why = nola_text::tx(nola_text::T::why_no_addr);
        return false;
    }
    SessionMode was;
    {
        std::lock_guard<std::mutex> g(g_mu);
        was = g_mode;
    }
    if (was != SessionMode::Off && was != m)
    {
        bool ok = x0_bye(kByeShutdownMs);
        S2FR(x0::fr::session_end("coop_end"));
        x0::logf("net.bye ok=%d mode=%s next=%s", ok ? 1 : 0, session_mode_name(was), session_mode_name(m));
    }
    const uint64_t lb = m == SessionMode::Client ? steam_lobby_id() : 0;
    {
        std::lock_guard<std::mutex> g(g_mu);
        g_mode = m;
        g_speer = m == SessionMode::Client ? peer : std::string();
        g_sport = m == SessionMode::Client ? port : 0;
        g_lobby = lb;
    }
    if (was != m)
    {
        x0_stop();
        {
            std::lock_guard<std::mutex> g(g_mu);
            if (g_net)
            {
                g_net->clear_sx_raw_want();
                g_net->clear_sx_pending();
            }
        }
        x0::coop_session_reset();
    }
    if (was == SessionMode::Host && m != SessionMode::Host)
    {
        s2m_save_host_session_end();
        SetEnvironmentVariableA(kJoinsEnv, nullptr); // the host session is over: the next one counts joins afresh
    }
    // The Steam link opens its relay port before set_session_role runs below, so pass the
    // session-role listen port explicitly instead of reading the stale boot role.
    const int listen = x0_config_role(m == SessionMode::Host).listen;
    steam_session(mode, peer, port, listen);
    if (m == SessionMode::Off)
    {
        {
            std::lock_guard<std::mutex> g(g_mu);
            g_hotRetry = false;
        }
        steam_set_hot_retry(false);
        x0_stop();
        if (rt)
            x0::set_session_role("", "coop_end");
        if (!menu_on())
            x0_start();
        return true;
    }
    x0::ui_session_begin();
    x0::coop_session_begin();
    if (rt)
        x0::set_session_role(m == SessionMode::Host ? "host" : "client",
                             m == SessionMode::Host ? "coop_host" : "coop_join");
    if (m == SessionMode::Client)
        x0::logf("net.session act=start mode=%s peer=%s:%d", session_mode_name(m), peer.c_str(), port);
    else
        x0::logf("net.session act=start mode=%s", session_mode_name(m));
    bool ok = x0_start();
    if (!ok)
        why = nola_text::tx(nola_text::T::why_relay);
    return ok;
}

void x0_stop_relay_keep_steam()
{
    SessionMode was = SessionMode::Off;
    {
        std::lock_guard<std::mutex> g(g_mu);
        was = g_mode;
    }
    if (was != SessionMode::Off)
    {
        bool ok = x0_bye(kByeShutdownMs);
        S2FR(x0::fr::session_end("coop_end"));
        x0::logf("net.bye ok=%d mode=%s act=stop_keep_steam", ok ? 1 : 0, session_mode_name(was));
    }
    {
        std::lock_guard<std::mutex> g(g_mu);
        g_mode = SessionMode::Off;
        g_speer.clear();
        g_sport = 0;
        g_lobby = 0;
        g_hotRetry = false;
    }
    steam_set_hot_retry(false);
    x0_stop();
    {
        std::lock_guard<std::mutex> g(g_mu);
        if (g_net)
        {
            g_net->clear_sx_raw_want();
            g_net->clear_sx_pending();
        }
    }
    if (was != SessionMode::Off)
        x0::coop_session_reset();
    if (was == SessionMode::Host)
    {
        s2m_save_host_session_end();
        SetEnvironmentVariableA(kJoinsEnv, nullptr);
    }
    static const x0::Flag f_menurole{"menurole", int64_t{1}};
    if (f_menurole.i() == 1)
        x0::set_session_role("", "relay_stop_keep_steam");
    if (!menu_on())
        x0_start();
}

int x0_session_mode()
{
    std::lock_guard<std::mutex> g(g_mu);
    return static_cast<int>(g_mode);
}

std::string x0_session_peer()
{
    std::lock_guard<std::mutex> g(g_mu);
    return g_mode == SessionMode::Client ? g_speer + ":" + std::to_string(g_sport) : std::string();
}

uint64_t x0_active_lobby()
{
    SessionMode m;
    uint64_t tracked = 0;
    {
        std::lock_guard<std::mutex> g(g_mu);
        m = g_mode;
        tracked = g_lobby;
    }
    if (m != SessionMode::Client)
        return 0;
    const uint64_t live = steam_lobby_id();
    return live != 0 ? live : tracked;
}

bool x0_repoint_peer(const std::string &host, int port, uint64_t lobby)
{
    int from_port = 0;
    {
        std::lock_guard<std::mutex> g(g_mu);
        if (g_mode != SessionMode::Client || host.empty() || port < 1 || port > 65535)
            return false;
        if (g_speer == host && g_sport == port)
            return false;
        from_port = g_sport;
        g_speer = host;
        g_sport = port;
        if (lobby != 0)
            g_lobby = lobby;
    }
    x0::logf("net.hot_repoint from_port=%d to_port=%d lobby=%llu", from_port, port,
             static_cast<unsigned long long>(lobby));
    net_start(false);
    return true;
}

bool x0_dormant()
{
    std::lock_guard<std::mutex> g(g_mu);
    return menu_on() && g_mode == SessionMode::Off;
}

void x0_world(const std::string &w)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (g_net && g_net->running())
        g_net->put_world(w);
}

void x0_set_netbin(bool on)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (g_net)
        g_net->set_netbin(on);
}

std::string x0_wire_ver()
{
    std::lock_guard<std::mutex> g(g_mu);
    return g_wireVer;
}

link::Ident x0_link_self()
{
    link::Ident id = link_ident();
    std::lock_guard<std::mutex> g(g_mu);
    id.gen = g_hotEpoch;
    id.build = link::clean_id(g_wireVer, 64);
    return id;
}

bool x0_peer_link(int view, link::PeerLink &out)
{
    std::lock_guard<std::mutex> g(g_mu);
    return g_net && g_net->running() && g_net->peer_link(view, out);
}

void x0_link_world_save(const std::string &guid)
{
    const std::string w = link::clean_id(guid.substr(0, 8), 8);
    std::lock_guard<std::mutex> g(g_linkMu);
    g_linkWorld = w;
}

void x0_link_world_kh(int kh)
{
    std::lock_guard<std::mutex> g(g_linkMu);
    g_linkKh = kh;
}

void x0_set_link_metrics_port(uint16_t local_port, int ping_ms, float quality_min, bool proxy_active)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (g_net && g_net->running())
        g_net->set_link_metrics_port(local_port, ping_ms, quality_min, proxy_active);
}

void x0_set_local_in_world(bool live)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (g_net && g_net->running())
        g_net->set_local_in_world(live);
}

void x0_mark_npc_bin_dirty()
{
    std::lock_guard<std::mutex> g(g_mu);
    if (g_net && g_net->running())
        g_net->mark_npc_bin_dirty();
}

void x0_set_sx_ram_builder(SxBuildFn fn)
{
    std::lock_guard<std::mutex> g(g_mu);
    net().set_sx_ram_builder(std::move(fn));
}

void x0_put_sx_pkg(std::string wid, std::string data, std::string base_hguid)
{
    std::lock_guard<std::mutex> g(g_mu);
    net().put_sx_pkg(std::move(wid), std::move(data), std::move(base_hguid));
}

void x0_set_sx_raw_want(std::string wid, std::string base_hguid, SxRecvFn on_done)
{
    std::lock_guard<std::mutex> g(g_mu);
    net().set_sx_raw_want(std::move(wid), std::move(base_hguid), std::move(on_done));
}

void x0_clear_sx_raw_want()
{
    std::lock_guard<std::mutex> g(g_mu);
    net().clear_sx_raw_want();
}

bool x0_stats(Stats &out)
{
    std::lock_guard<std::mutex> g(g_mu);
    if (!g_net || !g_net->running())
        return false;
    out = g_net->stats();
    return true;
}

void peer_tick()
{
    x0::after(x0::Mod::x0, 2, [] { peer_tick(); });
    auto ps = nola::peers(x0::fs("netpeer", "127.0.0.1"));
    ++g_pticks;
    g_pwhy = ps.size() < 2 ? "one" : x0::is_host() ? "host" : "chk";
    if (ps.size() < 2 || x0::is_host())
        return;
    size_t cur, nxt;
    {
        std::lock_guard<std::mutex> g(g_mu);
        g_pwhy = g_mode == SessionMode::Client ? "menu"
                 : !g_net || !g_net->running() ? "off"
                 : g_net->hub()                ? "hub"
                                               : "wait";
        if (g_mode == SessionMode::Client || !g_net || !g_net->running() || g_net->hub())
            return;
        Stats s = g_net->stats();
        cur = g_pidx % ps.size();
        static const x0::Flag f_netpeerwait{"netpeerwait", 20.0};
        nxt = nola::peer_pick(ps.size(), cur, clock_s(), g_pstart, s.last_rx, f_netpeerwait.d());
        if (nxt == cur)
            return;
        g_pidx = nxt;
        g_pwhy = "moved";
    }
    static const x0::Flag f_netpeerwait_log{"netpeerwait", 20.0};
    x0::logf("net.peer act=failover from=%s to=%s wait_s=%.0f idx=%d total=%d", ps[cur].c_str(), ps[nxt].c_str(),
             f_netpeerwait_log.d(), (int)nxt + 1, (int)ps.size());
    x0_start();
}

void x0_set_hot_retry(bool on)
{
    std::lock_guard<std::mutex> g(g_mu);
    g_hotRetry = on;
    if (g_net)
        g_net->set_hot_retry(on);
}

void x0_notify_reloading()
{
    std::lock_guard<std::mutex> g(g_mu);
    if (g_net && g_net->running())
        g_net->notify_reloading();
}

uint32_t x0_hot_epoch()
{
    std::lock_guard<std::mutex> g(g_mu);
    return g_hotEpoch;
}

// Measured RTT to the peer, in seconds, for the both-down game-over debounce; 0 until the transport has a sample.
static double link_rtt_s()
{
    Stats st;
    return x0_stats(st) && st.rtt_ms > 0.0 ? st.rtt_ms * 0.001 : 0.0;
}

void x0_init()
{
    // Set on every init, not only the first, so a reloaded module never leaves the damage layer on a stale pointer.
    s2m_damage_set_link_rtt(&link_rtt_s);
    if (!g_hooked)
    {
        g_hooked = true;
        s2x_bridge_set_net_probe(&bridge_net_probe);
        s2x_bridge_set_lanes_probe(&bridge_lanes_probe);
        s2x_bridge_set_iw_probe(&bridge_iw_probe);
        x0::hot::on_shutdown([] { s2m_damage_set_link_rtt(nullptr); });
        x0::hot::handoff::register_capturer([](x0::hot::HotSessionHandoff &h) {
            std::lock_guard<std::mutex> g(g_mu);
            if (g_mode != SessionMode::Off)
            {
                h.active = true;
                if (h.role.empty())
                    h.role = g_mode == SessionMode::Host ? "host" : "client";
            }
            if (g_mode == SessionMode::Client)
            {
                h.ip_peer = g_speer;
                h.ip_port = g_sport;
            }
            if (g_hotEpoch >= h.hot_epoch)
                h.hot_epoch = g_hotEpoch + 1;
        });
        for (const char *k : kKeys)
            x0::on_flag(x0::Mod::x0, k, [](const std::string &, const x0::Val &, const x0::Val &) { x0_start(); });
        for (const char *k : {"wirechk", "build_md5"})
            x0::on_flag(x0::Mod::x0, k, [](const std::string &, const x0::Val &, const x0::Val &) {
                refresh_wire_cfg();
                x0_start();
            });
        x0::on_flag(x0::Mod::x0, "netbin", [](const std::string &, const x0::Val &, const x0::Val &) {
            static const x0::Flag f_netbin{"netbin", int64_t{1}};
            x0_set_netbin(f_netbin.i() == 1);
        });
        x0::status(x0::Mod::x0, [] { return x0_status(); });
        pe_install();
    }
    {
        const auto &h = x0::hot::handoff::take();
        x0::log_add_peer_secret(h.ip_peer);
        {
            std::lock_guard<std::mutex> g(g_mu);
            const uint32_t gen = static_cast<uint32_t>(std::max<long long>(0, x0::hot::logic::cur_gen()));
            g_hotEpoch = h.hot_epoch > 0 ? h.hot_epoch : gen;
            if (g_hotEpoch > 0)
                x0::log(link::hot_line(g_hotEpoch, link::proc_id(proc_info().pid, proc_info().started_unix)));
            if (h.active)
            {
                g_mode = h.role == "host"     ? SessionMode::Host
                         : h.role == "client" ? SessionMode::Client
                                              : SessionMode::Off;
                g_speer = g_mode == SessionMode::Client ? h.ip_peer : std::string();
                g_sport = g_mode == SessionMode::Client ? h.ip_port : 0;
                g_lobby = g_mode == SessionMode::Client ? h.steam_lobby : 0;
                g_hotRetry = true;
            }
        }
        refresh_wire_cfg();
        if (h.active)
        {
            if (x0::fi("menurole", 1) == 1 && !h.role.empty())
                x0::set_session_role(h.role, "hot_handoff");
            steam_set_hot_retry(true);
            if (h.steam_lobby != 0)
                steam_hot_restore(h.steam_lobby, h.role == "host", g_wireVer, g_hotEpoch, g_wireChk);
            x0::logf("net.hot_restore active=1 role=%s epoch=%u lobby=%llu peer=%s:%d",
                     h.role.empty() ? "-" : h.role.c_str(), g_hotEpoch, static_cast<unsigned long long>(h.steam_lobby),
                     h.ip_peer.empty() ? "-" : h.ip_peer.c_str(), h.ip_port);
        }
    }
    if (!g_ptick)
    {
        g_ptick = true;
        x0::after(x0::Mod::x0, 2, [] { peer_tick(); });
    }
    x0_start();
}

namespace
{
void reg_init()
{
    x0_init();
}
::x0::ModReg g_reg(::x0::Mod::x0, "net", &reg_init);
} // namespace
} // namespace s2r

namespace x0
{
void set_local_in_world(bool live)
{
    s2r::x0_set_local_in_world(live);
}
void mark_npc_bin_dirty()
{
    s2r::x0_mark_npc_bin_dirty();
}
} // namespace x0
