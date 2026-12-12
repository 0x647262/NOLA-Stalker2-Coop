#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../../src/s2r_net.h"
#include "../../src/s2r_x0.h"
#include "../../src/s2x.h"
#include "../../src/s2x_hot.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace stub
{
std::map<std::string, std::string> flags;
std::map<std::string, std::vector<x0::FlagCb>> cbs;
std::vector<void (*)()> inits;
std::vector<std::function<std::string()>> stats;
std::mutex mu;
std::vector<std::function<void()>> posted;
std::string role = "host";
std::wstring dir;
std::vector<std::string> logs;
} // namespace stub

namespace x0
{
ModReg::ModReg(Mod, const char *, void (*init)())
{
    stub::inits.push_back(init);
}
const std::string &role()
{
    return stub::role;
}
bool is_host()
{
    return stub::role == "host";
}
bool is_client()
{
    return stub::role == "client";
}
const std::string &boot_role()
{
    static const std::string b = "host";
    return b;
}
bool set_session_role(std::string_view r, std::string_view)
{
    std::string w = r.empty() ? std::string("host") : std::string(r);
    if (w == stub::role)
        return false;
    stub::role = w;
    return true;
}
const std::wstring &bridge_dir()
{
    return stub::dir;
}
std::wstring bridge_file(std::wstring_view name)
{
    return stub::dir + std::wstring(name);
}
LogLevel log_level()
{
    return LogLevel::Debug;
}
void set_log_level(LogLevel)
{
}
bool log_enabled(LogLevel)
{
    return true;
}
void log(std::string_view text)
{
    stub::logs.emplace_back(text);
    std::printf("LOG %.*s\n", (int)text.size(), text.data());
    std::fflush(stdout);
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
void logf(LogLevel, const char *fmt, ...)
{
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    log(b);
}
void log_every(std::string_view, double, std::string_view text)
{
    log(text);
}
void log_every(LogLevel, std::string_view, double, std::string_view text)
{
    log(text);
}
void log_everyf(LogLevel, std::string_view, double, const char *fmt, ...)
{
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    log(b);
}
bool log_n(int &c, int m, std::string_view text)
{
    if (++c > m)
        return false;
    log(text);
    return true;
}
bool log_n(LogLevel, int &c, int m, std::string_view text)
{
    return log_n(c, m, text);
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
std::string fs(std::string_view key, std::string_view def)
{
    auto it = stub::flags.find(std::string(key));
    return it == stub::flags.end() ? std::string(def) : it->second;
}
bool fon(std::string_view key)
{
    return fi(key, 0) == 1;
}
const void *Flag::res() const
{
    return nullptr;
}
int64_t Flag::i() const
{
    return fi(key_, defI_);
}
double Flag::d() const
{
    return fd(key_, defD_);
}
std::string Flag::s() const
{
    return fs(key_, {});
}
bool Flag::on() const
{
    auto it = stub::flags.find(key_);
    if (it == stub::flags.end())
        return defD_ == 1.0;
    return std::atof(it->second.c_str()) == 1.0 && !it->second.empty() &&
           ((it->second[0] >= '0' && it->second[0] <= '9') || it->second[0] == '-');
}
void on_flag(Mod, std::string_view key, FlagCb cb)
{
    stub::cbs[std::string(key)].push_back(std::move(cb));
}
void status(Mod, std::function<std::string()> line)
{
    stub::stats.push_back(std::move(line));
}
void after(Mod, double, std::function<void()>)
{
}
void post(std::function<void()> fn)
{
    std::lock_guard<std::mutex> g(stub::mu);
    stub::posted.push_back(std::move(fn));
}
bool data(std::string_view name, std::string &out)
{
    wchar_t mod[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, mod, MAX_PATH);
    std::wstring p(mod, n);
    for (int i = 0; i < 3; ++i)
    {
        size_t k = p.find_last_of(L"\\/");
        if (k == std::wstring::npos)
            return false;
        p.resize(k);
    }
    std::ifstream f(p + L"\\data\\" + std::wstring(name.begin(), name.end()), std::ios::binary);
    if (!f)
        return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}
int g_resets = 0;
int g_steam_listen = -1;
void coop_session_reset()
{
    ++g_resets;
}
void ui_session_begin()
{
}
void coop_session_begin()
{
}
void log_add_peer_secret(std::string_view)
{
}
} // namespace x0

namespace s2r
{
void steam_session(int, const std::string &, int, int listen)
{
    x0::g_steam_listen = listen;
}
bool steam_host_peer(std::string &, int &)
{
    return false;
}
int steam_stop_exit()
{
    return 0;
}
void steam_set_wire(const std::string &, int)
{
}
void steam_set_hot_retry(bool)
{
}
void steam_hot_restore(uint64_t, bool, const std::string &, uint32_t, int)
{
}
bool steam_proxy_active()
{
    return false;
}

uint64_t steam_lobby_id()
{
    return 0;
}
} // namespace s2r

namespace x0::hot::handoff
{
void register_capturer(std::function<void(HotSessionHandoff &)>)
{
}
const HotSessionHandoff &take()
{
    static HotSessionHandoff h;
    return h;
}
} // namespace x0::hot::handoff

static void pump()
{
    std::vector<std::function<void()>> q;
    {
        std::lock_guard<std::mutex> g(stub::mu);
        q.swap(stub::posted);
    }
    for (auto &f : q)
        f();
}

static void setflag(const std::string &k, const std::string &v)
{
    stub::flags[k] = v;
    for (auto &cb : stub::cbs[k])
        cb(k, x0::Val{}, x0::Val{});
}

static std::string unhex(const std::string &s)
{
    auto v = [](char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
    std::string o;
    for (size_t i = 0; i + 1 < s.size(); i += 2)
        o.push_back((char)(v(s[i]) * 16 + v(s[i + 1])));
    return o;
}

static std::string hex(const std::string &s)
{
    static const char *h = "0123456789abcdef";
    std::string o;
    for (unsigned char c : s)
    {
        o.push_back(h[c >> 4]);
        o.push_back(h[c & 15]);
    }
    return o;
}

int main(int argc, char **argv)
{
    if (argc < 6)
        return 2;
    std::string listen = argv[1], peerport = argv[2], frames = argv[3], outp = argv[4];
    stub::dir = s2r::widen(argv[5]);
    if (!stub::dir.empty() && stub::dir.back() != L'\\')
        stub::dir.push_back(L'\\');
    std::vector<std::string> fr;
    {
        std::ifstream f(frames);
        std::string l;
        while (std::getline(f, l))
            if (!l.empty())
                fr.push_back(unhex(l));
    }
    int rc = 0;
    stub::flags["joinmenu"] = "0";
    stub::flags["cpp_net"] = "0";
    // Reference relay_v2.py in udp_test.py does not implement T_HELLO WireVersion handshake.
    stub::flags["wirechk"] = "0";
    for (auto f : stub::inits)
        f();
    pump();
    if (s2r::x0_active())
    {
        std::printf("FAIL active with cpp_net=0\n");
        rc = 1;
    }
    stub::flags["netfiles"] = "0";
    stub::flags["netlisten"] = listen;
    stub::flags["netpeerport"] = peerport;
    setflag("cpp_net", "1");
    pump();
    if (!s2r::x0_active() || !s2r::x0_mailbox())
    {
        std::printf("FAIL not active in mailbox mode\n");
        rc = 1;
    }
    std::ofstream out(outp);
    double t0 = s2r::clock_s();
    size_t i = 0;
    double next = t0;
    std::vector<double> sent_at;
    while (true)
    {
        double now = s2r::clock_s();
        if (i < fr.size() && now >= next)
        {
            s2r::x0_out(fr[i]);
            out << "O\t" << i << "\t" << (now - t0) << "\n";
            ++i;
            next += 0.1;
        }
        std::string t;
        if (s2r::x0_in(t))
            out << "I\t" << (now - t0) << "\t" << hex(t) << "\n";
        pump();
        if (i >= fr.size() && now - next > 1.0)
            break;
        Sleep(2);
    }
    for (auto &s : stub::stats)
        std::printf("STATUS %s\n", s().c_str());
    setflag("cpp_net", "0");
    pump();
    if (s2r::x0_active())
    {
        std::printf("FAIL still active after cpp_net=0\n");
        rc = 1;
    }
    stub::flags["netfiles"] = "1";
    setflag("cpp_net", "1");
    pump();
    bool fm = s2r::x0_active() && !s2r::x0_mailbox();
    std::printf("%s file mode after restart\n", fm ? "OK" : "FAIL");
    if (!fm)
        rc = 1;
    s2r::x0_stop();
    pump();
    stub::flags["netfiles"] = "0";
    setflag("joinmenu", "1");
    pump();
    bool dorm = !s2r::x0_active() && s2r::x0_dormant() && s2r::x0_mailbox() &&
                s2r::x0_status().find("dormant") != std::string::npos;
    std::printf("%s joinmenu=1 boot: relay dormant, mailbox without files\n", dorm ? "OK" : "FAIL");
    if (!dorm)
        rc = 1;
    std::string why;
    stub::flags["menurole"] = "0";
    bool bad = !s2r::x0_session(2, "127.0.0.1", 7000, why) && stub::role == "host";
    std::printf("%s menurole=0: join refused on a host install (%s)\n", bad ? "OK" : "FAIL", why.c_str());
    if (!bad)
        rc = 1;
    stub::flags.erase("menurole");
    int r_sess = x0::g_resets;
    bool on = s2r::x0_session(1, "", 0, why) && s2r::x0_active() && s2r::x0_session_mode() == 1 &&
              x0::g_resets == r_sess + 1 && stub::role == "host";
    bool sl = x0::g_steam_listen == std::atoi(listen.c_str());
    std::printf("%s host session starts the relay and opens Steam on the session-role listen port\n",
                on && sl ? "OK" : "FAIL");
    if (!on || !sl)
        rc = 1;
    bool off = s2r::x0_session(0, "", 0, why) && !s2r::x0_active() && s2r::x0_dormant() && x0::g_resets == r_sess + 2;
    std::printf("%s session end: relay stopped, dormant again\n", off ? "OK" : "FAIL");
    if (!off)
        rc = 1;
    bool cj = s2r::x0_session(2, "127.0.0.1", std::atoi(listen.c_str()), why) && s2r::x0_active() &&
              s2r::x0_session_peer() == "127.0.0.1:" + listen && stub::role == "client";
    s2r::Config cc = s2r::x0_config();
    cj = cj && cc.peer_host == "127.0.0.1" && cc.peer_port == std::atoi(listen.c_str());
    std::printf("%s client session uses the runtime peer, not the flags (%s)\n", cj ? "OK" : "FAIL",
                s2r::x0_session_peer().c_str());
    if (!cj)
        rc = 1;
    s2r::x0_session(0, "", 0, why);
    bool back = stub::role == "host";
    std::printf("%s menurole=1: join on a host-boot install runs as client, session end restores the boot role\n",
                back ? "OK" : "FAIL");
    if (!back)
        rc = 1;
    stub::flags.erase("netlisten");
    stub::flags.erase("netpeerport");
    s2r::Config sc = s2r::x0_config_role(false);
    s2r::Config hc = s2r::x0_config_role(true);
    bool sp = sc.role == "client" && hc.role == "host" && sc.peer_port == hc.listen && sc.listen == hc.peer_port &&
              sc.listen != hc.listen;
    std::printf("%s scan config: a joiner targets the host listen port\n", sp ? "OK" : "FAIL");
    if (!sp)
        rc = 1;
    // Unmask ec2a62b: without netlisten override, session mode (host vs client) determines the Steam listen port even
    // when boot role differs.
    stub::role = "client";
    x0::g_steam_listen = -1;
    bool hOnClientBoot = s2r::x0_session(1, "", 0, why) && x0::g_steam_listen == hc.listen;
    s2r::x0_session(0, "", 0, why);
    stub::role = "host";
    x0::g_steam_listen = -1;
    bool cOnHostBoot = s2r::x0_session(2, "127.0.0.1", hc.listen, why) && x0::g_steam_listen == sc.listen;
    s2r::x0_session(0, "", 0, why);
    std::printf("%s steam listen port follows session role without netlisten override (host=%d client=%d)\n",
                hOnClientBoot && cOnHostBoot ? "OK" : "FAIL", hc.listen, sc.listen);
    if (!hOnClientBoot || !cOnHostBoot)
        rc = 1;
    // Direct 1 -> 2 -> 0 transition sends BYE on 1 -> 2 and resets exactly once per transition (no double reset).
    stub::role = "host";
    int r0 = x0::g_resets;
    bool s1 =
        s2r::x0_session(1, "", 0, why) && s2r::x0_active() && s2r::x0_session_mode() == 1 && x0::g_resets == r0 + 1;
    size_t l0 = stub::logs.size();
    bool s12 = s2r::x0_session(2, "127.0.0.1", hc.listen, why) && s2r::x0_active() && s2r::x0_session_mode() == 2 &&
               stub::role == "client" && x0::g_resets == r0 + 2;
    bool bye12 = false;
    for (size_t k = l0; k < stub::logs.size(); ++k)
        if (stub::logs[k].find("net.bye ") != std::string::npos && stub::logs[k].find("mode=host") != std::string::npos)
            bye12 = true;
    size_t l1 = stub::logs.size();
    bool s20 = s2r::x0_session(0, "", 0, why) && !s2r::x0_active() && s2r::x0_dormant() && x0::g_resets == r0 + 3;
    bool bye20 = false;
    for (size_t k = l1; k < stub::logs.size(); ++k)
        if (stub::logs[k].find("net.bye ") != std::string::npos &&
            stub::logs[k].find("mode=client") != std::string::npos)
            bye20 = true;
    std::printf("%s direct 1->2->0 sends BYE on 1->2 and keeps g_resets exact (s1=%d s12=%d bye12=%d s20=%d bye20=%d "
                "resets=%d)\n",
                s1 && s12 && bye12 && s20 && bye20 ? "OK" : "FAIL", (int)s1, (int)s12, (int)bye12, (int)s20, (int)bye20,
                x0::g_resets - r0);
    if (!s1 || !s12 || !bye12 || !s20 || !bye20)
        rc = 1;
    // x0_stop_relay_keep_steam stops host relay without calling steam_session.
    int r1 = x0::g_resets;
    bool hk = s2r::x0_session(1, "", 0, why) && s2r::x0_active() && x0::g_resets == r1 + 1;
    x0::g_steam_listen = 99999;
    s2r::x0_stop_relay_keep_steam();
    bool ks = hk && !s2r::x0_active() && s2r::x0_dormant() && s2r::x0_session_mode() == 0 &&
              x0::g_steam_listen == 99999 && x0::g_resets == r1 + 2;
    std::printf("%s x0_stop_relay_keep_steam stops relay without calling steam_session\n", ks ? "OK" : "FAIL");
    if (!ks)
        rc = 1;
    stub::role = "host";
    pump();
    std::printf("GLUE %s\n", rc ? "FAIL" : "OK");
    return rc;
}
