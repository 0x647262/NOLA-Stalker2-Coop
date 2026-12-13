#include "s2m_session.h"
#include "s2m_session_logic.h"
#include "s2m_mod_detail.h"
#include "s2m_text.h"
#include "nola_diag.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <unordered_map>

namespace s2m
{

namespace
{

using nola_text::T;
using nola_text::tx;

std::string fmt(const char *f, ...)
{
    char buf[1024];
    va_list ap, ap2;
    va_start(ap, f);
    va_copy(ap2, ap);
    int n = vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    if (n < 0)
    {
        va_end(ap2);
        return {};
    }
    if (static_cast<size_t>(n) < sizeof buf)
    {
        va_end(ap2);
        return std::string(buf, static_cast<size_t>(n));
    }
    std::string out(static_cast<size_t>(n), '\0');
    int n2 = vsnprintf(out.data(), out.size() + 1, f, ap2);
    va_end(ap2);
    if (n2 < 0)
        return {};
    out.resize(static_cast<size_t>(std::min(n2, n)));
    return out;
}

std::string ns(double v)
{
    if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 1e15)
        return fmt("%lld", (long long)v);
    return fmt("%.14g", v);
}

std::string os(const std::optional<double> &v)
{
    return v ? ns(*v) : "nil";
}
std::string tb(bool b)
{
    return b ? "true" : "false";
}
double lmod(double a, double b)
{
    double r = std::fmod(a, b);
    if (r != 0 && ((r < 0) != (b < 0)))
        r += b;
    return r;
}

std::string hm(const std::optional<double> &t)
{
    if (!t)
        return "?";
    double v = lmod(*t, 86400);
    return fmt("%02d:%02d", (int)std::floor(v / 3600), (int)std::floor(lmod(v, 3600) / 60));
}

std::string hmc(double t)
{
    return hm(std::optional<double>(t));
}

std::string cleanNum(const std::string &s)
{
    std::string r;
    for (char c : s)
        if (isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_')
            r += c;
    return r;
}

std::string cleanHcVal(const std::string &s)
{
    std::string r;
    for (char c : s)
        if (isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_' || c == ',' || c == ':')
            r += c;
    return r;
}

std::string cleanAlnum(const std::string &s)
{
    std::string r;
    for (char c : s)
        if (isalnum((unsigned char)c))
            r += c;
    return r;
}

std::string lfQuote(const std::string &s)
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
        return s;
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

std::string whyText(char c)
{
    switch (c)
    {
    case 'B':
        return "busy_dialog_or_cinematic";
    case 'F':
        return "in_combat";
    case 'X':
        return "dead_or_downed";
    case 'T':
        return "bed_timeout";
    case 'O':
        return "no_pawn";
    }
    return std::string(1, c);
}

std::vector<std::string> split(const std::string &s, char d)
{
    std::vector<std::string> o;
    size_t a = 0;
    for (;;)
    {
        size_t b = s.find(d, a);
        if (b == std::string::npos)
        {
            o.push_back(s.substr(a));
            break;
        }
        o.push_back(s.substr(a, b - a));
        a = b + 1;
    }
    return o;
}

std::string modDiff(const std::string &mine, const std::string &there)
{
    std::map<std::string, std::string> a, b;
    char ma = 0, mb = 0;
    auto parse = [](const std::string &s, std::map<std::string, std::string> &out, char &mode) {
        if (s.size() < 2 || (s[0] != 'F' && s[0] != 'G' && s[0] != 'T') || s[1] != ';')
            return false;
        mode = s[0];
        size_t i = 2;
        while (i < s.size())
        {
            size_t e = s.find(';', i);
            if (e == std::string::npos)
                e = s.size();
            size_t t = s.find('=', i);
            if (t != std::string::npos && t < e)
                out[s.substr(i, t - i)] = s.substr(t + 1, e - t - 1);
            i = e + 1;
        }
        return true;
    };
    if (!parse(mine, a, ma) || !parse(there, b, mb))
        return {};
    bool ga = ma != 'F', gb = mb != 'F';
    bool trunc = ma == 'T' || mb == 'T';
    if (ga != gb)
        return "mode=summary why=granularity_mismatch";
    std::vector<std::string> here, gone, changed;
    for (auto &[k, v] : a)
    {
        auto it = b.find(k);
        if (it == b.end())
            here.push_back(k);
        else if (it->second != v)
            changed.push_back(k);
    }
    for (auto &[k, v] : b)
        if (!a.count(k))
            gone.push_back(k);
    std::string o;
    auto add = [&](const char *label, const std::vector<std::string> &v) {
        if (v.empty())
            return;
        std::string list;
        size_t n = std::min<size_t>(v.size(), 6);
        for (size_t i = 0; i < n; ++i)
            list += (i ? "," : "") + moddetail::unescape_path(v[i]);
        if (v.size() > n)
            list += ",+" + std::to_string(v.size() - n);
        o += " ";
        o += label;
        o += "=" + lfQuote(list);
    };
    add("here_only", here);
    add("there_only", gone);
    add("changed", changed);
    if (o.empty())
        return trunc ? "mode=summary truncated=1 prefix_match=1" : std::string();
    return std::string("mode=") + (ga ? "summary" : "files") + (trunc ? " truncated=1" : "") + o;
}

bool isDigits(const std::string &s)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!isdigit((unsigned char)c))
            return false;
    return true;
}

bool isNumTok(const std::string &s)
{
    if (s.empty())
        return false;
    for (char c : s)
        if (!(isdigit((unsigned char)c) || c == '.' || c == '-'))
            return false;
    return true;
}

bool toNum(const std::string &s, double &out)
{
    if (s.empty())
        return false;
    char *e = nullptr;
    out = strtod(s.c_str(), &e);
    return e && *e == 0;
}

bool isFlagKeyChar(char c)
{
    return isalnum((unsigned char)c) || c == '_';
}

template <class PlayersUpFn, class LeftMsgFn, class ModCheckFn>
void tickPeerSlot(Env &env, Peer &P, int v, const RemoteInfo &r, bool have, double now, const char *scr,
                  PlayersUpFn &&playersUp, LeftMsgFn &&leftMsg, ModCheckFn &&modCheck)
{
    const bool primary = (v == 0);
    const int pid = primary ? 0 : env.viewPid(v);
    const double silentSec = env.fnum("peersilent", 10);
    const double dt = (P.lastTick > -1e8) ? (now - P.lastTick) : 0.0;
    P.lastTick = now;
    const std::string loadScr = primary ? std::string("s2m_session_wait_load") : fmt("s2m_session_wait_load_v%d", v);
    bool fresh = have && !r.left && (now - r.recv) < silentSec;
    if (!fresh)
    {
        const double rxAge = env.viewLastRxAge(v);
        const bool transportAlive = (rxAge >= 0.0 && rxAge < silentSec) || env.sxBusy();
        const bool localStall = dt > silentSec * 0.5;
        if (P.state == "up" && !r.left && (transportAlive || localStall))
        {
            if (!P.loading)
            {
                P.loading = true;
                env.log(fmt("session.peer_loading pid=%d view=%d rx_age=%.1f sx_busy=%d dt=%.1f",
                            primary ? env.viewPid(0) : pid, v, rxAge, env.sxBusy() ? 1 : 0, dt));
            }
            env.screen(loadScr.c_str(), tx((!env.host() && primary) ? T::sess_wait_host_load : T::sess_wait_peer_load),
                       0);
            return;
        }
        if (P.loading)
        {
            P.loading = false;
            env.screenClear(loadScr.c_str());
        }
        if (P.state == "up")
        {
            P.state = "silent";
            P.silentAt = now;
            if (primary)
            {
                env.log(nola::LogLevel::Warn,
                        fmt("session.peer_silent pid=%d view=0 silent_s=%d", env.viewPid(0), (int)silentSec));
                env.onPeerSilent();
                if (!r.left)
                    env.screen(scr, tx(T::sess_peer_silent), 0);
            }
            else
            {
                env.log(nola::LogLevel::Warn, fmt("session.peer_silent pid=%d view=%d silent_s=%d players=%d max=%d",
                                                  pid, v, (int)silentSec, playersUp(), env.maxClients() + 1));
                if (!r.left)
                    env.screen(scr, nola_text::fmt(T::sess_view_silent, {{"pid", std::to_string(pid)}}), 0);
            }
        }
        if (P.state == "silent" && have && r.left)
        {
            P.state = "left";
            P.leftAt = now;
            P.lefts++;
            if (r.local)
            {
                env.log(fmt("session.peer_end pid=%d view=%d n=%d why=local_end", primary ? env.viewPid(0) : pid, v,
                            P.lefts));
                env.screenClear(scr);
                return;
            }
            const int lpid = primary ? env.viewPid(0) : pid;
            const char *why = r.bye ? "bye" : "timeout";
            if (primary)
            {
                env.log(nola::LogLevel::Warn,
                        fmt("session.peer_left why=%s pid=%d view=0 n=%d silent_s=%.0f players=%d max=%d", why, lpid,
                            P.lefts, now - P.silentAt, playersUp(), env.maxClients() + 1));
            }
            else
            {
                env.log(nola::LogLevel::Warn,
                        fmt("session.peer_left why=%s pid=%d view=%d n=%d silent_s=%.0f players=%d max=%d", why, pid, v,
                            P.lefts, now - P.silentAt, playersUp(), env.maxClients() + 1));
            }
            env.screenClear(scr);
            env.screen(scr, leftMsg(lpid), env.fnum("peerleftmsg", 10));
        }
        return;
    }
    if (P.live != 1)
    {
        if (!P.firstSeen)
        {
            P.firstSeen = true;
            P.firstT = r.t;
            P.live = -1;
        }
        else if (r.t != P.firstT)
            P.live = 1;
    }
    std::string role, mod, core, diff, nonce;
    auto f = split(r.hello, ',');
    P.helloOk = !r.hello.empty() && f.size() == 5;
    if (P.helloOk)
    {
        role = f[0];
        mod = f[1];
        core = f[2];
        diff = f[3];
        nonce = f[4];
    }
    std::string id = r.sid + "/" + (P.helloOk ? nonce : "nil");
    if (P.loading)
    {
        P.loading = false;
        env.screenClear(loadScr.c_str());
        env.log(fmt("session.peer_loaded pid=%d view=%d", primary ? env.viewPid(0) : pid, v));
    }
    std::string was = P.state;
    if (was != "up")
    {
        P.state = "up";
        P.ups++;
        const int upPid = primary ? env.viewPid(0) : pid;
        const std::string backKv = was == "silent" ? fmt(" silent_s=%.0f", now - P.silentAt)
                                   : was == "left" ? fmt(" away_s=%.0f", now - P.leftAt)
                                                   : std::string();
        env.log(fmt("session.peer_up pid=%d view=%d n=%d prev=%s%s players=%d max=%d", upPid, v, P.ups, was.c_str(),
                    backKv.c_str(), playersUp(), env.maxClients() + 1));
        env.screenClear(scr);
        if (was == "left")
        {
            if (primary)
                env.screen(scr, tx(T::sess_peer_back), 6);
            else
                env.screen(scr, nola_text::fmt(T::sess_view_back, {{"pid", std::to_string(pid)}}), 6);
        }
    }
    auto nz = [&](const std::string &s) { return (P.helloOk && !s.empty()) ? s : std::string("nil"); };
    auto nzRaw = [](const std::string &s) { return s.empty() ? std::string("nil") : s; };
    if (!P.hasId || id != P.id)
    {
        bool first = !P.hasId;
        P.hasId = true;
        P.id = id;
        P.sid = r.sid;
        P.nonce = nonce;
        P.role = role;
        P.mod = mod;
        P.core = core;
        P.diff = diff;
        P.manifest = r.manifest;
        P.detail = r.detail;
        P.name.clear();
        P.detailChecked = false;
        P.modWarned = false;
        P.sessAt = now;
        P.detailBad = 0;
        P.sessions++;
        P.warned = false;
        if (primary)
            env.onNewSession();
        env.log(fmt("session.peer_session pid=%d view=%d n=%d relaunch=%d role=%s mod=%s core=%s diff=%s id=%s "
                    "self_id=%s peer_id=%s",
                    primary ? env.viewPid(0) : pid, v, P.sessions, first ? 0 : 1, nz(role).c_str(), nz(mod).c_str(),
                    nz(core).c_str(), nz(diff).c_str(), lfQuote(id).c_str(), nzRaw(env.myNonce()).c_str(),
                    nz(nonce).c_str()));
        // Pairs this process's log with the peer's: a client has one host (view 0), a host logs each client.
        if (env.host() || primary)
        {
            s2r::link::Ident me;
            s2r::link::PeerLink them;
            env.linkSelf(me);
            env.linkPeer(v, them);
            env.log(s2r::link::link_line(env.host(), me, primary ? env.viewPid(0) : pid, them));
        }
    }
    std::string nmRaw;
    if (env.x1partView(v, "NM", nmRaw) && !nmRaw.empty())
    {
        std::string nm = sanitize_player_name(pct_decode(nmRaw), 48);
        if (!nm.empty() && nm != P.name)
        {
            P.name = std::move(nm);
            env.log(fmt("session.peer_name pid=%d view=%d name=%s", primary ? env.viewPid(0) : pid, v,
                        lfQuote(P.name).c_str()));
        }
    }
    const std::string who = fmt("pid=%d view=%d", primary ? env.viewPid(0) : pid, v);
    if (!P.warned)
    {
        P.warned = true;
        P.loopback = P.helloOk && nonce == env.myNonce();
        if (!P.helloOk)
        {
            env.log(nola::LogLevel::Warn, "session.peer_hello ok=0 why=no_hello " + who);
        }
        else if (P.loopback)
        {
            env.log("session.peer_hello ok=1 why=loopback " + who);
        }
        else
        {
            if (primary)
            {
                std::string myRole = env.host() ? "host" : "client";
                if (role == myRole)
                {
                    env.log(nola::LogLevel::Error,
                            "session.peer_role ok=0 why=same_role " + who + " role=" + lfQuote(role));
                    env.screen("s2m_session_role", nola_text::fmt(T::sess_role_both, {{"role", role}}), 20);
                }
            }
            else
            {
                if (env.host() && role == "host")
                {
                    env.log(nola::LogLevel::Error, "session.peer_role ok=0 why=duplicate_host " + who + " role=host");
                    env.screen("s2m_session_role", nola_text::fmt(T::sess_role_host_n, {{"pid", std::to_string(pid)}}),
                               20);
                }
            }
            if (mod != cleanNum(env.modVer()))
                env.log(nola::LogLevel::Warn, fmt("session.peer_ver ok=0 why=mod_mismatch %s here=%s there=%s",
                                                  who.c_str(), lfQuote(env.modVer()).c_str(), lfQuote(mod).c_str()));
            if (core != cleanNum(env.coreVer()))
                env.log(nola::LogLevel::Warn, fmt("session.peer_ver ok=0 why=core_mismatch %s here=%s there=%s",
                                                  who.c_str(), lfQuote(env.coreVer()).c_str(), lfQuote(core).c_str()));
            modCheck(P, who);
        }
    }
    if (!P.detailChecked && !P.loopback && P.helloOk)
    {
        if (P.manifest.empty() && !r.manifest.empty())
            P.manifest = r.manifest;
        if (!r.detail.empty())
            P.detail = r.detail;
        if (!P.manifest.empty() || now - P.sessAt >= 5.0)
            modCheck(P, who);
    }
}

struct SessionAux
{
    bool wtBackFailed = false;
    int wtBackSess = -1;
    // Time corrections skipped in a row because no clock sample is valid.
    int clockSkipN = 0;
};

struct SessionAuxStore
{
    std::mutex mu;
    std::unordered_map<const Session *, SessionAux> map;
    static std::atomic<bool> &alive()
    {
        static std::atomic<bool> a{false};
        return a;
    }
    SessionAuxStore()
    {
        alive().store(true, std::memory_order_release);
    }
    ~SessionAuxStore()
    {
        alive().store(false, std::memory_order_release);
    }
};

SessionAuxStore &session_aux_store()
{
    static SessionAuxStore s;
    return s;
}

} // namespace

std::string Val::str() const
{
    return t == 2 ? s : ns(n);
}

const char *Session::kHcKeys =
    "qsync qrollback qrelay lead ldtrig ldkill ldhold ldclose ldblk ldblkr mqpull mqwin qpick choice n3kill n3trig "
    "n3use qitem qimirror qirm qdrop n7 cjoin "
    "locks taken takenown ground loot ptake contall cbusy cdeposit cown istate qreward itake lootshare lscont sstash "
    "sharedstash artsync artperplayer idrop qshare "
    "emsync cine doors dobj dobjgen dobjfx ien ientab ienprompt ienanim ienlamp ienhatch ientoggle lockbrk anomsync "
    "vendmir vendone "
    "lifeguard downhp downsecs revivehp reviveheal reviveradius revivesecs revwait revholdsecs downgod downdie "
    "reviveitem "
    "reviveextra bothdie lifegod bothdown dieload nopause ftfollow sleepsync sleepmode difficulty friendlyfire ffscale "
    "modstrict vaultmodsub vaultmodsub_deny";

Session::Session(Env &env) : env_(env)
{
    auto &st = session_aux_store();
    std::lock_guard<std::mutex> lk(st.mu);
    st.map[this] = SessionAux{false, peer_.sessions};
}

std::unique_ptr<Session> session_create(Env &env)
{
    return std::unique_ptr<Session>(new Session(env));
}

void Session::refreshClock()
{
    Clock c;
    if (!env_.readClock(c))
    {
        gameSecs_.reset();
        return;
    }
    gameSecs_ = c.gs;
    gtod_ = lmod(c.gs / 150 + 9, 24) * 3600;
    if (c.wt)
        wtod_ = *c.wt;
    int w = env_.targetWeather();
    if (w >= 0)
        wxCache_ = w;
    else
        wxCache_.reset();
}

void Session::fastTime()
{
    Clock c;
    if (!env_.readClock(c))
        return;
    gameSecs_ = c.gs;
    gtod_ = lmod(c.gs / 150 + 9, 24) * 3600;
    if (c.wt)
        wtod_ = *c.wt;
}

bool Session::setGameTime(int h, int m, int s, const std::string &why, bool weather)
{
    std::optional<double> bg = gtod_, bw = wtod_;
    SetTime r = env_.cmdSetTime(h, m, s, weather);
    if (r == SetTime::NoMgr)
    {
        log("session.time_set ok=0 why=no_console_mgr");
        return false;
    }
    bool okT = r == SetTime::Ok;
    refreshClock();
    log(fmt(
        "session.time_set ok=%d cmd=%s why=%s h=%d m=%d s=%d gt_from_s=%.0f gt_to_s=%.0f wt_from_s=%.0f wt_to_s=%.0f",
        okT ? 1 : 0, weather ? "XSetWeatherTime" : "XSetGameTime", lfQuote(why).c_str(), h, m, s, bg ? *bg : -1,
        gtod_ ? *gtod_ : -1, bw ? *bw : -1, wtod_ ? *wtod_ : -1));
    return okT;
}

std::string Session::headTimeFields()
{
    return fmt("\"gt\":%s,\"wt\":%s,\"wx\":%d", gtod_ ? fmt("%.1f", *gtod_).c_str() : "-1",
               wtod_ ? fmt("%.1f", *wtod_).c_str() : "-1", wxCache_ ? *wxCache_ : -1);
}

void Session::tick1000()
{
    double now = env_.clock();
    if (now - clkAt_ >= 5)
    {
        clkAt_ = now;
        refreshClock();
        int st = (int)F("settime", 0);
        if (st != 0 && st != settimeDone_)
        {
            settimeDone_ = st;
            setGameTime((st / 100) % 24, st % 100, 0, "flag_settime", false);
        }
    }
    else if (env_.host())
    {
        fastTime();
    }
}

void Session::onSnapshot()
{
    bool client = !env_.host();
    bool st = F("synctime", 0) == 1 && (client || F("synctimetest", 0) == 1);
    if (st)
        fastTime();
    if (st && gtod_ && wtod_)
    {
        bool wtBackFailed = false;
        // After a reload or a new peer session the clock exchange has not produced a sample yet, so the
        // peer's time of day cannot be trusted to correct against; wait for the first valid sample.
        const bool clockOk = ck_[0].valid || peer_.loopback;
        {
            auto &stAux = session_aux_store();
            std::lock_guard<std::mutex> lk(stAux.mu);
            auto &aux = stAux.map[this];
            if (clockOk)
                aux.clockSkipN = 0;
            if (aux.wtBackSess != peer_.sessions)
            {
                aux.wtBackFailed = false;
                aux.wtBackSess = peer_.sessions;
            }
            wtBackFailed = aux.wtBackFailed;
        }
        struct C
        {
            const char *k;
            double mine;
            bool w;
            double *at;
        } cs[2] = {{"gt", *gtod_, false, &syncAtGt_}, {"wt", *wtod_, true, &syncAtWt_}};
        for (auto &c : cs)
        {
            double r;
            if (env_.remoteTod(c.k, r) && r >= 0)
            {
                RemoteInfo ri;
                double age = env_.remote(ri) ? env_.clock() - ri.recv : 0;
                if (age < 0)
                    age = 0;
                if (age > F("peersilent", 10))
                    continue;
                double tod = lmod(r + age * 24 + F("synctimetest", 0) * 3 * 3600, 86400);
                double diff = std::fabs(tod - c.mine);
                if (diff > 43200)
                    diff = 86400 - diff;
                if (!clockOk)
                {
                    if (diff > F("syncthresh", 600) && env_.clock() > *c.at)
                    {
                        *c.at = env_.clock() + F("syncslewgap", 3);
                        log(fmt("session.time_skip why=clock_invalid kind=%s diff_s=%.0f", c.k, diff));
                        int skips;
                        {
                            auto &stAux = session_aux_store();
                            std::lock_guard<std::mutex> lk(stAux.mu);
                            skips = ++stAux.map[this].clockSkipN;
                        }
                        // About a minute without one valid clock sample: time sync is off until one arrives.
                        if (skips == 40)
                            env_.log(nola::LogLevel::Warn,
                                     fmt("session.time_stuck why=clock_invalid skips=%d diff_s=%.0f", skips, diff));
                    }
                    continue;
                }
                bool ahead = lmod(tod - c.mine, 86400) > 43200;
                bool blockBack = c.w ? (wtBackFailed || (F("syncbackwt", 1) != 1 && F("syncback", 0) != 1))
                                     : (F("syncback", 0) != 1);
                if (ahead && blockBack)
                {
                    if (diff > F("syncthresh", 600) && env_.clock() > *c.at)
                    {
                        *c.at = env_.clock() + F("syncgap", 30);
                        if (c.w)
                        {
                            ++wtBackBlk_;
                            log(fmt("session.time_skip why=client_ahead_no_wrap kind=wt diff_s=%.0f n=%d", diff,
                                    wtBackBlk_));
                        }
                        else
                        {
                            log(fmt("session.time_skip why=client_ahead kind=%s diff_s=%.0f", c.k, diff));
                        }
                    }
                    continue;
                }
                if (diff > F("syncthresh", 600) && env_.clock() > *c.at)
                {
                    // A large gap is closed in capped steps a few seconds apart, not in one jump.
                    const ClockSlew sl = clock_slew(c.mine, tod, F("syncslew", 900));
                    *c.at = env_.clock() + (sl.slewed ? F("syncslewgap", 3) : F("syncgap", 30));
                    const bool wtBack = c.w && ahead;
                    std::optional<double> gsBefore = gameSecs_, gtBefore = gtod_, wtBefore = wtod_;
                    std::string why =
                        wtBack ? fmt("sync_wt_back_diff_%.0fs", diff) : fmt("sync_%s_diff_%.0fs", c.k, diff);
                    if (sl.slewed)
                        why += "_slew";
                    const double tgt = sl.target;
                    bool ok = setGameTime((int)std::floor(tgt / 3600), (int)std::floor(lmod(tgt, 3600) / 60),
                                          (int)std::floor(lmod(tgt, 60)), why, c.w);
                    if (wtBack && ok)
                    {
                        double gsDelta = (gsBefore && gameSecs_) ? (*gameSecs_ - *gsBefore) : 0.0;
                        double gtDiff = 0.0;
                        if (gtBefore && gtod_)
                        {
                            gtDiff = std::fabs(*gtod_ - *gtBefore);
                            if (gtDiff > 43200)
                                gtDiff = 86400 - gtDiff;
                        }
                        double wtMove = 0.0;
                        if (wtBefore && wtod_)
                        {
                            wtMove = std::fabs(*wtod_ - *wtBefore);
                            if (wtMove > 43200)
                                wtMove = 86400 - wtMove;
                        }
                        bool gtJumped = (gsBefore && gameSecs_ && std::fabs(gsDelta) > 900.0) || gtDiff > 21600.0;
                        bool wtStuck = diff > 300.0 && wtBefore && wtod_ && wtMove <= 60.0;
                        if (gtJumped || wtStuck)
                        {
                            wtBackFailed = true;
                            auto &stAux = session_aux_store();
                            std::lock_guard<std::mutex> lk(stAux.mu);
                            auto &aux = stAux.map[this];
                            aux.wtBackFailed = true;
                            aux.wtBackSess = peer_.sessions;
                            log(fmt("session.time_skip why=wt_back_guard_disable kind=wt diff_s=%.0f dgs=%.0f "
                                    "gt_jump_s=%.0f wt_move_s=%.0f",
                                    diff, gsDelta, gtDiff, wtMove));
                        }
                    }
                }
            }
        }
    }
    if (F("syncweather", 0) == 1 && (client || F("wxtest", 99) < 99) && wxCache_)
    {
        int rwx = env_.remoteWx();
        if (F("wxtest", 99) < 99)
            rwx = (int)F("wxtest", 99);
        if (rwx >= 0 && rwx <= 9 && rwx != *wxCache_ && env_.clock() > wxAt_)
        {
            wxAt_ = env_.clock() + 60;
            int was = *wxCache_;
            bool okW = env_.cmdWeather(false, rwx);
            refreshClock();
            log(fmt("session.weather_set ok=%d cmd=XSwitchToWeather want=%d from=%d to=%s", okW ? 1 : 0, rwx, was,
                    wxCache_ ? ns(*wxCache_).c_str() : "nil"));
        }
    }
}

void Session::peerTick()
{
    RemoteInfo r;
    bool have = env_.remote(r);
    tickPeerSlot(
        env_, peer_, 0, r, have, env_.clock(), "s2m_session_peer", [&] { return playersUp(); },
        [&](int pid) { return leftMsg(pid); }, [&](Peer &p, const std::string &who) { modCheck(p, who); });
    auto &stAux = session_aux_store();
    std::lock_guard<std::mutex> lk(stAux.mu);
    auto &aux = stAux.map[this];
    if (aux.wtBackSess != peer_.sessions)
    {
        aux.wtBackFailed = false;
        aux.wtBackSess = peer_.sessions;
    }
}

int Session::playersUp() const
{
    int n = 1 + (peer_.state == "up" ? 1 : 0);
    for (int v = 1; v < kViews; ++v)
        n += vpeer_[v].state == "up" ? 1 : 0;
    return n;
}

std::string Session::leftMsg(int pid) const
{
    if (playersUp() > 1)
        return nola_text::fmt(T::sess_left_n, {{"pid", std::to_string(pid)}});
    int gone = peer_.state == "left" ? 1 : 0;
    for (int v = 1; v < kViews; ++v)
        gone += vpeer_[v].state == "left" ? 1 : 0;
    return tx(gone > 1 ? T::sess_alone_many : T::sess_alone_one);
}

void Session::viewsTick()
{
    int nv = env_.views();
    double now = env_.clock();
    for (int v = 1; v < kViews; ++v)
    {
        Peer &P = vpeer_[v];
        std::string scr = fmt("s2m_session_peer_v%d", v);
        if (v >= nv)
        {
            if (P.state != "none")
            {
                env_.screenClear(scr.c_str());
                env_.screenClear(fmt("s2m_session_wait_load_v%d", v).c_str());
                P = Peer{};
            }
            continue;
        }
        RemoteInfo r;
        bool have = env_.remoteView(v, r);
        tickPeerSlot(
            env_, P, v, r, have, now, scr.c_str(), [&] { return playersUp(); }, [&](int pid) { return leftMsg(pid); },
            [&](Peer &p, const std::string &who) { modCheck(p, who); });
    }
}

std::string Session::outHello()
{
    return "#H:" + std::string(env_.host() ? "host" : "client") + "," + cleanNum(env_.modVer()) + "," +
           cleanNum(env_.coreVer()) + "," + cleanAlnum(env_.fstr("difficulty", "Medium")) + "," + env_.myNonce();
}

std::string Session::outManifest()
{
    return env_.modManifest();
}

std::string Session::outManifestDetail()
{
    const double now = env_.clock();
    int sk = peer_.sessions;
    for (int v = 1; v < kViews; ++v)
        sk = sk * 31 + vpeer_[v].sessions;
    if (sk != mdSess_)
    {
        mdSess_ = sk;
        mdBurstStart_ = now;
        mdPeriodicUntil_ = -1e9;
        mdNext_ = now + 30.0;
        mdWasOn_ = false;
        log(fmt("session.mh_burst act=arm total_tx=%d pulses=%d", mdTxCount_, mdPulseCount_));
    }
    bool anyActive = false;
    bool allChecked = true;
    auto checkPeer = [&](const Peer &p) {
        if (p.state == "up")
        {
            anyActive = true;
            if (!p.detailChecked)
                allChecked = false;
        }
    };
    checkPeer(peer_);
    for (int v = 1; v < env_.views() && v < kViews; ++v)
        checkPeer(vpeer_[v]);
    const bool suppressPeriodic = anyActive && allChecked;
    const double dt = now - mdBurstStart_;
    const bool burst = dt >= 0.0 && ((dt < 0.20) || (dt >= 1.0 && dt < 1.20) || (dt >= 2.0 && dt < 2.20));
    bool periodic = false;
    if (now >= mdNext_)
    {
        mdNext_ = now + 30.0;
        if (!suppressPeriodic)
        {
            mdPeriodicUntil_ = now + 0.20;
            periodic = true;
        }
    }
    else if (now < mdPeriodicUntil_ && !suppressPeriodic)
    {
        periodic = true;
    }
    if (!burst && !periodic)
    {
        mdWasOn_ = false;
        return {};
    }
    std::string out = env_.modDetailForBudget(env_.modDetailBudget());
    if (!out.empty())
    {
        ++mdTxCount_;
        if (!mdWasOn_)
        {
            mdWasOn_ = true;
            ++mdPulseCount_;
            if (!burst)
            {
                log(fmt("session.mh_pulse n=%d total_tx=%d len_b=%d", mdPulseCount_, mdTxCount_, (int)out.size()));
            }
        }
    }
    return out;
}

void Session::modCheck(Peer &p, const std::string &who)
{
    if (p.detailChecked)
        return;
    if (!p.helloOk)
        return;
    if (p.loopback)
    {
        p.detailChecked = true;
        return;
    }
    if (p.manifest.empty())
    {
        if (env_.clock() - p.sessAt < 5.0)
            return;
        env_.log(nola::LogLevel::Warn, "session.mod ok=0 why=no_manifest " + who + " fallback=whitelist");
        p.detailChecked = true;
        return;
    }
    const std::string mine = env_.modManifest();
    if (mine.empty())
        return;
    if (p.manifest != mine)
    {
        if (!p.modWarned)
        {
            p.modWarned = true;
            const bool strict = F("modstrict", 0) == 1;
            env_.log(strict ? nola::LogLevel::Error : nola::LogLevel::Warn,
                     "session.mod ok=0 why=manifest_mismatch " + who + " strict=" + (strict ? "1" : "0") +
                         " fallback=" + (strict ? "blocked" : "whitelist") + " here=" + lfQuote(mine) +
                         " there=" + lfQuote(p.manifest));
            if (strict)
                env_.screen("s2m_session_modstrict", tx(T::sess_modstrict), 20);
        }
        // #MH arrives in a short burst after the peer session starts; retry once it does.
        if (p.detail.empty())
            return;
        std::string d = modDiff(env_.modDetail(), p.detail);
        if (!d.empty())
        {
            env_.log(nola::LogLevel::Warn, "session.mod_diff " + who + " " + d);
            p.detailChecked = true;
        }
        else if (++p.detailBad >= 3)
        {
            p.detailChecked = true;
        }
    }
    else
    {
        log("session.mod ok=1 " + who + " manifest=" + lfQuote(mine));
        p.detailChecked = true;
    }
}

void Session::wxLock(double now, const std::string &why)
{
    if (F("wxlock", 1) != 1)
        return;
    double before = 0, after = 0;
    bool hb = env_.getReqDur(before);
    env_.setReqDur(1e9);
    bool ha = env_.getReqDur(after);
    wx_.lockAt = now + 10;
    if ((hb ? before : -12345.0) != (ha ? after : -12345.0))
        log(fmt("session.wx_lock why=%s dur_from_s=%s dur_to_s=%s", lfQuote(why).c_str(),
                hb ? ns(before).c_str() : "nil", ha ? ns(after).c_str() : "nil"));
}

static bool parseEmTag(const std::string &e, bool &on, int &n, bool &hasElapsed, double &elapsedS)
{
    on = false;
    n = -1;
    hasElapsed = false;
    elapsedS = 0.0;
    if (e.size() < 3 || (e[0] != '0' && e[0] != '1') || e[1] != ',')
        return false;
    size_t i = 2;
    while (i < e.size() && std::isdigit(static_cast<unsigned char>(e[i])))
        ++i;
    if (i == 2)
        return false;
    on = e[0] == '1';
    n = std::atoi(e.substr(2, i - 2).c_str());
    if (i < e.size())
    {
        if (e[i] != ',' || i + 1 >= e.size())
            return true;
        const char *start = e.c_str() + i + 1;
        char *end = nullptr;
        const double v = std::strtod(start, &end);
        if (end && end != start && *end == '\0' && std::isfinite(v) && v >= 0.0 && v <= 3600.0)
        {
            hasElapsed = true;
            elapsedS = v;
        }
    }
    return true;
}

void Session::wxTick()
{
    if (env_.host() || F("wxfollow", 1) != 1)
        return;
    if (!(peer_.state == "up" && peer_.live != -1))
        return;
    Wx &W = wx_;
    int rwx = env_.remoteWx();
    int mine = env_.targetWeather();
    if (rwx < 0 || rwx > 9 || mine < 0)
        return;
    double now = env_.clock();
    uintptr_t paddr;
    bool hasP = env_.ioPawn(paddr);
    bool fresh = false;
    if (hasP && (!W.paddr || *W.paddr != paddr))
    {
        W.paddr = paddr;
        fresh = true;
        W.done = false;
        wxLock(now, "new_pawn");
    }
    if (peer_.sessions != W.sess)
    {
        W.sess = peer_.sessions;
        fresh = true;
        W.done = false;
    }
    if (fresh)
    {
        W.instant = true;
        W.resetEm7Wave();
        em_.resetAlignWave();
        W.em7PrevHostOn = false;
    }
    const int rawRwx = rwx;
    bool hostEmOn = false;
    int curHostEmN = -1;
    bool hasHostElapsed = false;
    double hostElapsed = 0.0;
    {
        std::string e;
        if (env_.x1part("E", e))
            parseEmTag(e, hostEmOn, curHostEmN, hasHostElapsed, hostElapsed);
    }
    const bool hostEmRose = hostEmOn && !W.em7PrevHostOn;
    const bool emMirror = F("emmirror", 1) == 1;
    if (emMirror && mine == 7 && env_.emissionActive() == 1 && rawRwx != 7 && !hostEmOn)
    {
        if (W.em7HoldUntil <= 0.0)
            W.em7HoldUntil = now + 15.0;
        if (now < W.em7HoldUntil)
        {
            W.em7PrevHostOn = hostEmOn;
            return;
        }
    }
    if (rawRwx != 7 && !(rawRwx == 8 && hostEmOn))
    {
        if (W.em7Active || W.em7Done || W.em7HoldUntil > 0.0)
            em_.resetAlignWave();
        W.resetEm7Wave();
    }
    if (!fresh)
    {
        if (mine == 7)
        {
            if (!W.em7Active)
            {
                W.em7Active = true;
                W.em7Since = now;
            }
            if (hostEmOn)
            {
                W.em7SawHostOn = true;
                if (curHostEmN >= 0)
                    W.em7DoneN = curHostEmN;
            }
        }
        else if (W.em7Active)
        {
            if (now - W.em7Since >= 15.0)
            {
                W.em7Done = true;
                W.em7DoneAt = now;
                if (hostEmOn)
                {
                    W.em7SawHostOn = true;
                    if (curHostEmN >= 0)
                        W.em7DoneN = curHostEmN;
                }
                W.em7Active = false;
            }
            else
            {
                W.em7Active = false;
                W.em7Since = 0.0;
                W.em7SawHostOn = false;
                W.em7DoneN = -1;
            }
        }
        if (W.em7Done && hostEmOn)
        {
            if (!W.em7SawHostOn && (now - W.em7DoneAt) < 30.0)
            {
                W.em7SawHostOn = true;
                if (curHostEmN >= 0)
                    W.em7DoneN = curHostEmN;
            }
            else if ((W.em7DoneN >= 0 && curHostEmN >= 0 && curHostEmN != W.em7DoneN) ||
                     (!W.em7SawHostOn && (now - W.em7DoneAt) >= 30.0) ||
                     (W.em7DoneN < 0 && W.em7SawHostOn && hostEmRose))
            {
                W.resetEm7Wave();
                W.done = false;
                W.retryAt = 0;
            }
        }
    }
    const bool emNow = hostEmOn || env_.emissionActive() == 1;
    if (now >= W.lockAt)
    {
        double cur;
        if (env_.getReqDur(cur) && cur < 1e8 && mine != 7 && !(mine == 8 && emNow))
            wxLock(now, "game_changed");
        else
            W.lockAt = now + 10;
    }
    if (rwx != W.host)
    {
        W.host = rwx;
        W.done = false;
        W.retried = false;
        W.checkAt.reset();
    }
    if (W.checkAt && W.checkWant == 7 && W.em7Done)
        W.checkAt.reset();
    if (W.checkAt && now >= *W.checkAt)
    {
        int want = W.checkWant;
        W.checkAt.reset();
        if (mine == want)
        {
            W.retried = false;
            log(fmt("session.wx_confirm ok=1 want=%d how=%s", want, lfQuote(W.checkHow).c_str()));
        }
        else if (!W.retried)
        {
            W.retried = true;
            bool ok = env_.cmdWeather(true, want);
            W.checkAt = now + 2; // the forced change is instant, so its own check needs no blend time
            W.checkHow = "XForceWeather_retry";
            log(fmt("session.wx_retry ok=%d want=%d mine=%d cmd=XForceWeather", ok ? 1 : 0, want, mine));
        }
        else
        {
            W.retried = false;
            W.retryAt = now + 15;
            log(fmt("session.wx_confirm ok=0 why=force_failed want=%d mine=%d retry_s=15", want, mine));
        }
    }
    if (mine != W.mine)
    {
        W.mine = mine;
        W.done = false;
    }
    wxAt_ = now + 60;
    if (rwx == 8)
    {
        if (emNow)
        {
            if (W.slot8Log != 1)
            {
                W.slot8Log = 1;
                log(fmt("session.wx_slot8 act=skip em_now=1 host_em=%d mine_em=%d", hostEmOn ? 1 : 0,
                        env_.emissionActive() == 1 ? 1 : 0));
            }
            rwx = mine;
        }
        else if (W.slot8Log != 2)
        {
            W.slot8Log = 2;
            log("session.wx_slot8 act=sync em_now=0");
        }
    }
    else
    {
        W.slot8Log = 0;
    }
    if (W.em7Done && rwx == 7)
    {
        if (W.checkAt && W.checkWant == 7)
            W.checkAt.reset();
        if (mine != 7 && now - W.em7Log >= 10.0)
        {
            W.em7Log = now;
            log(fmt("session.wx_em7_suppress mine=%d host_em=%d done_n=%d", mine, hostEmOn ? 1 : 0, W.em7DoneN));
        }
        W.em7PrevHostOn = hostEmOn;
        return;
    }
    if (rwx == 7 && !hostEmOn && mine != 7)
    {
        if (W.checkAt && W.checkWant == 7)
            W.checkAt.reset();
        if (now - W.em7Log >= 10.0)
        {
            W.em7Log = now;
            log(fmt("session.wx_em7_wait mine=%d host_em=0", mine));
        }
        W.em7PrevHostOn = hostEmOn;
        return;
    }
    if (mine == rwx && W.instant)
        W.instant = false;
    bool hard = (mine == 7) != (rwx == 7);
    if (mine != rwx && now >= W.next && (!W.done || now >= W.retryAt))
    {
        W.next = now + 2;
        W.done = true;
        W.retryAt = now + 15;
        bool inst = F("wxinstant", 1) == 1 && W.instant;
        const char *how = inst ? "XForceWeather" : "XSwitchToWeather";
        bool ok = env_.cmdWeather(inst, rwx);
        W.instant = false;
        W.setTo = rwx;
        wxAt_ = now + 60;
        log(fmt("session.wx_apply ok=%d host=%d mine=%d cmd=%s em_mismatch=%d", ok ? 1 : 0, rwx, mine, how,
                hard ? 1 : 0));
        // A smooth switch blends for several seconds; forcing before it has finished would snap the sky.
        W.checkAt = now + (inst ? 2.0 : std::max(2.0, F("wxconfirm", 5.5)));
        W.checkWant = rwx;
        W.checkHow = how;
        if (rwx != 7 && !(rwx == 8 && emNow))
            wxLock(now, "after_switch");
    }
    W.em7PrevHostOn = hostEmOn;
}

void Session::emRelease(const std::string &why)
{
    if (!em_.paused)
        return;
    double now = env_.clock();
    if (now < em_.releaseRetryAt)
        return;
    bool ok = env_.cmdEm("XResumeScheduledEmission");
    if (ok)
    {
        em_.paused = false;
        em_.saveHold = false;
        em_.addr.reset();
        em_.releaseRetryAt = 0;
    }
    else
    {
        em_.releaseRetryAt = now + 2.0;
    }
    log(fmt("session.em_release ok=%d why=%s paused=%d", ok ? 1 : 0, lfQuote(why).c_str(), em_.paused ? 1 : 0));
}

bool Session::emSaveBegin(const char *why)
{
    if (!em_.paused || em_.saveHold)
        return false;
    double now = env_.clock();
    bool ok = env_.cmdEm("XResumeScheduledEmission");
    if (ok)
    {
        em_.saveHold = true;
        em_.saveHoldAt = now;
    }
    log(fmt("session.em_save_begin ok=%d why=%s cmd=XResumeScheduledEmission paused=%d hold=%d", ok ? 1 : 0,
            lfQuote(why && *why ? why : "save").c_str(), em_.paused ? 1 : 0, em_.saveHold ? 1 : 0));
    return ok;
}

bool Session::emSaveEnd(const char *why)
{
    if (!em_.saveHold)
        return false;
    double now = env_.clock();
    double elapsedMs = std::max(0.0, (now - em_.saveHoldAt) * 1000.0);
    bool ok = env_.cmdEm("XPauseScheduledEmission");
    em_.saveHold = false;
    em_.paused = ok;
    if (!ok)
        em_.pauseRetryAt = now + 5.0;
    log(fmt("session.em_save_end ok=%d why=%s elapsed_ms=%.0f cmd=XPauseScheduledEmission paused=%d hold=%d",
            ok ? 1 : 0, lfQuote(why && *why ? why : "done").c_str(), elapsedMs, em_.paused ? 1 : 0,
            em_.saveHold ? 1 : 0));
    return ok;
}

bool Session::emResumeManual()
{
    bool ok = env_.cmdEm("XResumeScheduledEmission");
    if (ok)
    {
        em_.paused = false;
        em_.saveHold = false;
        em_.addr.reset();
        em_.releaseRetryAt = 0;
    }
    log(fmt("session.em_resume ok=%d act=manual cmd=XResumeScheduledEmission paused=%d hold=%d", ok ? 1 : 0,
            em_.paused ? 1 : 0, em_.saveHold ? 1 : 0));
    return ok;
}

std::string Session::localNameSource() const
{
    if (!sanitize_player_name(env_.customName(), 48).empty())
        return "custom";
    if (!sanitize_player_name(env_.steamName(), 48).empty())
        return "steam";
    return "default";
}

std::string Session::localName() const
{
    std::string c = sanitize_player_name(env_.customName(), 48);
    if (!c.empty())
        return c;
    std::string s = sanitize_player_name(env_.steamName(), 48);
    if (!s.empty())
        return s;
    return default_player_name(env_.myPid(), env_.nameSeed());
}

std::string Session::outName() const
{
    return pct_encode(localName(), 192);
}

std::string Session::peerName(int view) const
{
    if (view == 0)
        return peer_.state == "none" ? std::string() : peer_.name;
    if (view > 0 && view < kViews)
        return vpeer_[view].state == "none" ? std::string() : vpeer_[view].name;
    return {};
}

std::string Session::status() const
{
    return fmt("session peer=%s name=%s em paused=%d hold=%d ron=%d retries=%d wt_back_blk=%d mh_tx=%d",
               peer_.state.c_str(), lfQuote(localName()).c_str(), em_.paused ? 1 : 0, em_.saveHold ? 1 : 0,
               em_.ron ? 1 : 0, em_.pauseRetries, wtBackBlk_, mdTxCount_);
}

std::string Session::modStatus() const
{
    const std::string mine = env_.modManifest();
    const std::string detail = env_.modDetail();
    const std::string pak = env_.overlayPakSig();
    const std::string bins = env_.binMods();
    const bool strict = env_.fnum("modstrict", 0) == 1;
    std::string out = "NOLA mods:\n";
    out += "  manifest: " + (mine.empty() ? std::string("scanning/none") : mine) +
           " modstrict=" + (strict ? "1" : "0") + " pak_sig=" + (pak.empty() ? std::string("none") : pak) +
           " bin_mods=" + (bins.empty() ? std::string("none") : bins);
    bool anyPeer = false;
    auto addPeer = [&](int view, const Peer &p) {
        if (p.state == "none")
            return;
        anyPeer = true;
        const int pid = env_.viewPid(view);
        const std::string pnm = p.name.empty() ? ("pid" + std::to_string(pid)) : p.name;
        std::string st;
        if (p.loopback)
            st = "loopback";
        else if (p.manifest.empty())
            st = "no_manifest";
        else if (mine.empty())
            st = "local_pending";
        else if (p.manifest == mine)
            st = "match";
        else if (!p.detail.empty() && !detail.empty())
        {
            std::string d = modDiff(detail, p.detail);
            st = d.empty() ? "mismatch" : ("mismatch(" + d + ")");
        }
        else
            st = "mismatch(no_detail)";
        out += "\n  peer pid=" + std::to_string(pid) + " " + lfQuote(pnm) + " state=" + p.state + " " + st +
               " manifest=" + (p.manifest.empty() ? std::string("none") : p.manifest);
    };
    addPeer(0, peer_);
    for (int v = 1; v < env_.views() && v < kViews; ++v)
        addPeer(v, vpeer_[v]);
    if (!anyPeer)
        out += "\n  peers: none";
    return out;
}

std::string Session::outEm()
{
    if (F("emsync", 0) != 1 || !env_.host() || !em_.on)
        return "";
    if (*em_.on && em_.hasOutSince && std::isfinite(em_.outSinceGs) && em_.outSinceGs >= 0.0)
        return fmt("#E:1,%d,%.1f", em_.n, em_.outSinceGs);
    return fmt("#E:%d,%d", *em_.on ? 1 : 0, em_.n);
}

bool Session::emReset(const std::string &why)
{
    bool a = env_.cmdEm("XGetEmissionState");
    bool p = env_.cmdEm("XPauseScheduledEmission");
    bool b = env_.cmdEm("XGetEmissionState");
    log(fmt("session.em_reset ok=%d why=%s state_before_ok=%d state_after_ok=%d", p ? 1 : 0, lfQuote(why).c_str(),
            a ? 1 : 0, b ? 1 : 0));
    return p;
}

void Session::emTick()
{
    Em &E = em_;
    double now = env_.clock();
    if (F("emsync", 0) != 1)
    {
        if (E.paused)
            emRelease("emsync_off");
        return;
    }
    if (!env_.host() && !env_.coop())
    {
        if (E.paused)
            emRelease(peer_.state == "left" ? "host_left" : "solo");
        E.noSave = false;
        E.armed = false;
        E.resetAlignWave();
        wx_.em7HoldUntil = 0.0;
        if (!E.god.empty() || E.hp)
        {
            if (!E.god.empty() && !env_.cineGodHeld())
                env_.cmdUnkillable(E.god, false);
            E.god.clear();
            E.hp.reset();
            E.godLogged = false;
            log("session.em_protect act=end why=no_host");
        }
        return;
    }
    if (now < E.at)
        return;
    E.at = now + 1;
    bool host = env_.host();
    if (!host && (peer_.state != "up" || peer_.sessions != E.alignSess))
    {
        E.alignSess = peer_.sessions;
        E.resetAlignWave();
    }
    if (host)
    {
        int on = env_.emissionActive();
        if (on >= 0 && (!E.on || *E.on != (on == 1)))
        {
            bool o = on == 1;
            if (o)
                E.n++;
            if (E.on || o)
                log(fmt("session.em_host act=%s n=%d", o ? "start" : "end", E.n));
            E.on = o;
        }
        if (E.on && *E.on && gameSecs_ && std::isfinite(*gameSecs_))
        {
            EmSnap snap;
            if (env_.emRead(*gameSecs_, snap) && snap.ok && !snap.drift && snap.on && std::isfinite(snap.since) &&
                snap.since >= 0.0 && snap.since <= 3600.0)
            {
                E.hasOutSince = true;
                E.outSinceGs = snap.since;
            }
            else
            {
                E.hasOutSince = false;
            }
        }
        else
        {
            E.hasOutSince = false;
        }
        if (F("emtest", 0) != 1)
        {
            if (E.paused)
                emRelease("host_role");
            return;
        }
    }
    if (E.saveHold && now - E.saveHoldAt > 12.0)
        emSaveEnd("timeout_12s");
    uintptr_t addr;
    if (!env_.ioPawn(addr) && !env_.anyPawn(addr))
        return;
    if (!E.addr || *E.addr != addr)
    {
        E.addr = addr;
        E.saveHold = false;
        E.stopAt = 0;
        E.stops = 0;
        E.offAt = now - F("emgrace", 10);
        E.newAt = now;
        E.gs0 = gameSecs_;
        E.ran = false;
        if (F("emreset", 0) == 1)
            E.paused = emReset("new_pawn");
        else
            E.paused = env_.cmdEm("XPauseScheduledEmission");
        if (!E.paused)
            E.pauseRetryAt = now + 5.0;
        log(fmt("session.em_pause ok=%d act=init", E.paused ? 1 : 0));
    }
    else if (!E.paused && !E.saveHold && now >= E.pauseRetryAt)
    {
        E.pauseRetryAt = now + 5.0;
        ++E.pauseRetries;
        if (F("emreset", 0) == 1)
            E.paused = emReset("retry");
        else
            E.paused = env_.cmdEm("XPauseScheduledEmission");
        log(fmt("session.em_pause ok=%d act=retry n=%d", E.paused ? 1 : 0, E.pauseRetries));
    }
    std::string c;
    int n = 0;
    bool haveC = false;
    bool hasHostElapsed = false;
    double hostElapsed = 0.0;
    if (host)
    {
        c = (E.on && *E.on) ? "1" : "0";
        n = E.n;
        haveC = true;
    }
    else
    {
        std::string e;
        bool parsedOn = false;
        int parsedN = -1;
        if (env_.x1part("E", e) && parseEmTag(e, parsedOn, parsedN, hasHostElapsed, hostElapsed))
        {
            c = parsedOn ? "1" : "0";
            n = parsedN;
            haveC = true;
        }
    }
    {
        int m = env_.emissionActive();
        if (m == 1)
            E.calmAt = now + F("emprotect", 120);
        E.noSave = (m == 1) || now < E.calmAt || (haveC && c == "1");
        if (haveC && c == "1")
            E.hostOnAt = now;
        if (m == 1)
        {
            if (!E.mineOn)
                E.mineOn = now;
        }
        else
            E.mineOn.reset();
        if (E.newAt && !E.ran)
        {
            if (gameSecs_ && E.gs0 && *gameSecs_ != *E.gs0)
                E.ran = true;
            else
                E.newAt = now;
            if (gameSecs_ && !E.gs0)
                E.gs0 = gameSecs_;
        }
        bool loadCase = m == 1 && E.newAt && now - *E.newAt <= 10;
        bool cNot1 = !(haveC && c == "1");
        bool alone =
            m == 1 && cNot1 && E.mineOn && now - std::max(*E.mineOn, E.hostOnAt ? *E.hostOnAt : -1e9) > F("emskew", 15);
        if ((loadCase || alone) && !E.armed && !host)
        {
            E.armed = true;
            log(fmt("session.em_protect act=arm why=%s skew_s=%s",
                    loadCase ? "loaded_in_emission" : "local_without_host", ns(F("emskew", 15)).c_str()));
        }
        if (E.armed && m != 1 && now >= E.calmAt)
            E.armed = false;
        bool want = E.armed && cNot1 && !host;
        if (want)
        {
            if (E.god.empty() || now >= E.godAt)
            {
                E.godAt = now + 5;
                std::string uid;
                bool ok = env_.pawnGuid(uid) && env_.cmdUnkillable(uid, true);
                if (ok)
                    E.god = uid;
                if (!E.godLogged)
                {
                    E.godLogged = true;
                    log(fmt("session.em_protect act=on ok=%d protect_s=%d", ok ? 1 : 0, (int)F("emprotect", 120)));
                }
            }
            double hp;
            if (env_.pawnHp(hp) && hp > 0)
            {
                if (!E.hp || hp > *E.hp)
                    E.hp = hp;
                if (hp < *E.hp)
                    env_.forceSetHp(*E.hp);
            }
        }
        else if (!E.god.empty() || E.hp)
        {
            bool keep = env_.cineGodHeld();
            if (!E.god.empty() && !keep)
                env_.cmdUnkillable(E.god, false);
            E.god.clear();
            E.hp.reset();
            E.godLogged = false;
            log("session.em_protect act=end");
        }
    }
    if (!haveC)
        return;
    bool ron = c == "1";
    int mineI = env_.emissionActive();
    bool mineKnown = mineI >= 0;
    bool mine = mineI == 1;
    if (ron && !E.ron && F("emreset", 0) == 1 && !host)
        emReset("host_em_" + std::to_string(n));
    if (ron && !E.ron)
    {
        E.hk++;
        E.hostSince = now;
        E.seenK = -1;
    }
    if (ron && mine)
        E.seenK = E.hk;
    if (ron && E.hostSince && now - *E.hostSince >= F("emwait", 20) && E.chkK != E.hk && mineKnown)
    {
        E.chkK = E.hk;
        int wx = env_.targetWeather();
        log(fmt("session.em_wait host_s=%s mine=%s wx=%s", ns(F("emwait", 20)).c_str(),
                mine ? "active" : (E.seenK == E.hk ? "ended" : "inactive"),
                wx >= 0 ? std::to_string(wx).c_str() : "nil"));
        if (F("emstart", 0) == 2 && !mine && E.seenK != E.hk && !host)
        {
            bool ok = env_.cmdEm("XStartEmission");
            log(fmt("session.em_start ok=%d act=weather_fallback cmd=XStartEmission", ok ? 1 : 0));
        }
    }
    if (ron != E.ron)
        log(fmt("session.em_state host=%d mine=%d", ron ? 1 : 0, mine ? 1 : 0));
    if (mineKnown)
    {
        if (ron)
        {
            E.offAt.reset();
            E.stops = 0;
            if (F("emstart", 0) == 1 && !mine && E.startedN != n && E.seenK != E.hk)
            {
                E.startedN = n;
                bool ok = env_.cmdEm("XStartEmission");
                log(fmt("session.em_start ok=%d n=%d cmd=XStartEmission", ok ? 1 : 0, n));
            }
            if (!host && mine && !E.alignDisabled)
            {
                if (!gameSecs_)
                    refreshClock();
                if (!gameSecs_ || !std::isfinite(*gameSecs_))
                {
                    // Clock unavailable; skip alignment until readable.
                }
                else
                {
                    const int maxAlign = static_cast<int>(F("emalign", 3));
                    if (maxAlign > 0)
                    {
                        if (E.alignSeq != n)
                        {
                            E.alignSeq = n;
                            E.seqAligns = 0;
                            E.alignAt = -1e9;
                            E.hasHostSince = false;
                        }
                        if (hasHostElapsed)
                        {
                            if (E.hostRxSeq != n || std::fabs(hostElapsed - E.hostSinceGs) > 1e-6)
                            {
                                E.hostRxSeq = n;
                                E.hostSinceGs = hostElapsed;
                                E.hostRxAt = now;
                                E.hasHostSince = true;
                            }
                        }
                        else
                        {
                            E.hasHostSince = false;
                        }
                        EmSnap snap;
                        if (env_.emRead(*gameSecs_, snap))
                        {
                            if (snap.drift)
                            {
                                E.alignDisabled = true;
                                env_.log(nola::LogLevel::Warn, "session.em_align ok=0 why=drift_disabled");
                            }
                            else if (snap.ok && snap.on && !snap.paused && E.hasHostSince && E.hostRxSeq == n &&
                                     now - E.hostRxAt <= 3.0 && E.seqAligns < maxAlign && now - E.alignAt >= 5.0)
                            {
                                const double age = std::clamp(now - E.hostRxAt, 0.0, 3.0);
                                const double wantSince = E.hostSinceGs + age;
                                const double diff = snap.since - wantSince;
                                if (std::isfinite(diff) && std::fabs(diff) >= 3.0)
                                {
                                    const double delta = std::clamp(diff, -120.0, 120.0);
                                    EmSnap after;
                                    if (env_.emShift(*gameSecs_, delta, after))
                                    {
                                        if (after.drift)
                                        {
                                            E.alignDisabled = true;
                                            env_.log(nola::LogLevel::Warn, "session.em_align ok=0 why=drift_disabled");
                                        }
                                        else
                                        {
                                            ++E.seqAligns;
                                            E.alignAt = now;
                                            log(fmt("session.em_align ok=1 seq=%d n=%d delta_s=%.1f local_s=%.1f "
                                                    "host_s=%.1f",
                                                    n, E.seqAligns, delta, snap.since, wantSince));
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        else
        {
            E.resetAlignWave();
        }
        if (!ron && mine)
        {
            if (!E.offAt)
                E.offAt = now;
            if (now - *E.offAt >= F("emgrace", 10) && now >= E.stopAt && E.stops < 3)
            {
                E.stops++;
                E.stopAt = now + F("emstopgap", 60);
                int rwx = env_.remoteWx();
                std::string okW = "-";
                if (rwx >= 0 && rwx <= 9 && rwx != 7)
                    okW = env_.cmdWeather(false, rwx) ? "1" : "0";
                bool ok = env_.cmdEm("XStopEmission");
                log(fmt("session.em_stop ok=%d active_s=%.0f wx=%s wx_ok=%s n=%d max=3", ok ? 1 : 0, now - *E.offAt,
                        rwx >= 0 ? std::to_string(rwx).c_str() : "nil", okW.c_str(), E.stops));
            }
        }
        else
        {
            E.offAt.reset();
            E.stops = 0;
        }
    }
    E.ron = ron;
}

void Session::noPause()
{
    if (F("nopause", 0) != 1 || !env_.coop())
        return;
    Np &N = np_;
    double now = env_.clock();
    uintptr_t addr;
    if (!env_.anyPawn(addr))
    {
        N.addr.reset();
        return;
    }
    if (!N.addr || *N.addr != addr)
    {
        N.addr = addr;
        N.at = now;
    }
    if (now - N.at < F("npwait", 3) || now < N.holdUntil)
        return;
    bool paused;
    if (!env_.gamePaused(paused) || !paused)
        return;
    if (env_.nodeathDead())
        return;
    bool alive = true;
    double hp = 1;
    env_.pawnAlive(alive);
    env_.pawnHp(hp);
    if (!alive || hp <= 0)
        return;
    if (F("npcine", 1) != 1 && env_.inCinematic())
        return;
    std::vector<double> h;
    for (double x : N.hits)
        if (now - x < 5)
            h.push_back(x);
    h.push_back(now);
    N.hits = h;
    if ((int)h.size() > (int)F("npmax", 10))
    {
        N.holdUntil = now + 30;
        N.hits.clear();
        log(fmt("session.nopause act=hold why=rate_limit hits=%d window_s=5 hold_s=30", (int)h.size()));
        return;
    }
    bool ret = false;
    bool ok = env_.setGamePaused(false, ret);
    bool still = true;
    env_.gamePaused(still);
    N.n++;
    if (now - N.logAt >= 5)
    {
        log(fmt("session.nopause act=unpause ok=%d ret=%d still_paused=%d n=%d sup=%d", ok ? 1 : 0, ret ? 1 : 0,
                still ? 1 : 0, N.n, N.sup));
        N.logAt = now;
        N.sup = 0;
    }
    else
        N.sup++;
}

void Session::slTick()
{
    if (env_.host())
        return;
    uintptr_t a;
    if (!env_.anyPawn(a))
        return;
    bool slp = env_.pawnSleeping();
    if (slp && !cslp_)
        log("session.sleep_local act=client_slept");
    cslp_ = slp;
}

std::optional<Clock> Session::slClock()
{
    Clock c;
    if (!env_.readClock(c))
        return std::nullopt;
    c.gt = lmod(c.gs / 150 + 9, 24) * 3600;
    return c;
}

Stats Session::slStats()
{
    Stats s;
    double v;
    if (env_.getSleepiness(v))
        s.sl = v;
    if (env_.pawnHp(v))
        s.hp = v;
    if (env_.getHunger(v))
        s.hu = v;
    return s;
}

bool Session::slSetTod(std::optional<double> gt, std::optional<double> wt, const std::string &why)
{
    auto parts = [&](double t, bool w) {
        double v = std::floor(lmod(t, 86400));
        return setGameTime((int)std::floor(v / 3600), (int)std::floor(lmod(v, 3600) / 60), (int)lmod(v, 60), why, w);
    };
    bool ok = true;
    if (gt)
        ok = parts(*gt, false) && ok;
    if (wt)
        ok = parts(*wt, true) && ok;
    return ok;
}

bool Session::slSetChk(std::optional<double> gt, std::optional<double> wt, const std::string &why,
                       std::optional<Clock> c0, std::string &msg, std::optional<Clock> &r0, std::optional<Clock> &r1)
{
    if (!c0)
        c0 = slClock();
    bool okS = slSetTod(gt, wt, why);
    auto c1 = slClock();
    auto off = [](std::optional<double> a, std::optional<double> b) -> std::optional<double> {
        if (!a || !b)
            return std::nullopt;
        double d = lmod(*a - *b, 86400);
        return d > 43200 ? d - 86400 : d;
    };
    auto dg = off(c1 ? std::optional<double>(c1->gt) : std::nullopt, gt);
    auto dw = off(c1 ? c1->wt : std::nullopt, wt);
    std::vector<std::string> bad;
    if (!okS)
        bad.push_back("set_time_failed");
    if (gt && !(dg && std::fabs(*dg) <= 300))
        bad.push_back("gt_" + (dg ? fmt("%+.0fs", *dg) : std::string("unreadable")));
    if (wt && !(dw && std::fabs(*dw) <= 300))
        bad.push_back("wt_" + (dw ? fmt("%+.0fs", *dw) : std::string("unreadable")));
    std::string s = fmt("gt_from=%s gt_to=%s gt_want=%s wt_from=%s wt_to=%s wt_want=%s dgs=%.0f",
                        hm(c0 ? std::optional<double>(c0->gt) : std::nullopt).c_str(),
                        hm(c1 ? std::optional<double>(c1->gt) : std::nullopt).c_str(), hm(gt).c_str(),
                        hm(c0 ? c0->wt : std::nullopt).c_str(), hm(c1 ? c1->wt : std::nullopt).c_str(), hm(wt).c_str(),
                        (c0 && c1) ? c1->gs - c0->gs : 0.0);
    if (!bad.empty())
    {
        std::string j;
        for (size_t i = 0; i < bad.size(); i++)
            j += (i ? "," : "") + bad[i];
        s += " clock_err=" + lfQuote(j);
    }
    msg = s;
    r0 = c0;
    r1 = c1;
    return bad.empty();
}

bool Session::slSkip(double h, const std::string &why, const Pre &pre, std::string &msg)
{
    auto c0o = slClock();
    if (!c0o)
    {
        msg = "why=no_time_mgr";
        return false;
    }
    Clock c0 = *c0o;
    Clock b = (pre.valid && env_.clock() - pre.at < 120) ? pre.c : c0;
    double add = h * 3600;
    std::optional<double> bw = b.wt ? b.wt : c0.wt;
    double tg = b.gt + add;
    std::optional<double> tw = bw ? std::optional<double>(*bw + add) : std::nullopt;
    std::string s;
    std::optional<Clock> r0, r1;
    bool ok = slSetChk(tg, tw, why, c0, s, r0, r1);
    if (r1 && r1->gs < c0.gs - 150)
    {
        bool okK = env_.cmdSkipHours(1);
        auto c2 = slClock();
        double fwd = c2 ? c2->gs - c0.gs : 0;
        double dd = c2 ? std::fabs(lmod(c2->gt - r1->gt + 43200, 86400) - 43200) : 99999;
        bool good = fwd > 0 && dd <= 300;
        ok = ok && good;
        s += fmt(" gs_back=%.0f skip1h_ok=%d gt2=%s wt2=%s dgs_total=%.0f skip1h_good=%d", r1->gs - c0.gs, okK ? 1 : 0,
                 hm(c2 ? std::optional<double>(c2->gt) : std::nullopt).c_str(), hm(c2 ? c2->wt : std::nullopt).c_str(),
                 fwd, good ? 1 : 0);
    }
    msg = fmt("pre_gt=%s add_h=%.2f %s", hmc(b.gt).c_str(), h, s.c_str());
    return ok;
}

void Session::slUndo(const Pre &pre, double now, const std::string &why)
{
    if (!pre.valid)
    {
        log("session.sleep_undo ok=0 why=" + lfQuote(why) + " err=no_pre_clock");
        return;
    }
    double back = (now - pre.at) * F("sleeprate", 24);
    double gt = pre.c.gt + back;
    std::optional<double> wt = pre.c.wt ? std::optional<double>(*pre.c.wt + back) : std::nullopt;
    std::string how;
    std::optional<Clock> c0, c1;
    bool ok = slSetChk(gt, wt, "sleep_cancel", std::nullopt, how, c0, c1);
    double s0v, s1v;
    bool h0 = env_.getSleepiness(s0v);
    std::string okS = "-";
    if (pre.st.sl)
        okS = env_.setSleepiness(*pre.st.sl) ? "1" : "0";
    bool h1 = env_.getSleepiness(s1v);
    double dgs = (c0 && c1) ? c1->gs - c0->gs : 0;
    log(fmt("session.sleep_undo ok=%d why=%s day_fwd=%d sleepiness_from=%s sleepiness_to=%s sleepiness_pre=%s "
            "sleepiness_ok=%s %s",
            ok ? 1 : 0, lfQuote(why).c_str(), dgs > 300 ? 1 : 0, h0 ? ns(s0v).c_str() : "nil",
            h1 ? ns(s1v).c_str() : "nil", os(pre.st.sl).c_str(), okS.c_str(), how.c_str()));
}

void Session::slBeds(char ob, double now)
{
    Sl &S = sl_;
    if (!ob && !S.bedOff)
        return;
    if (ob && S.bedOff == ob && now < S.bedAt)
        return;
    uintptr_t a;
    if (env_.ioPawn(a) && env_.pawnSleeping())
        return;
    int n = 0, okN = 0;
    std::vector<Bed> beds;
    env_.beds(beds);
    for (auto &b : beds)
    {
        if (b.key.empty() || b.key.find("Default__") != std::string::npos)
            continue;
        int cur = b.cur;
        if (ob)
        {
            if (!S.bedSv.count(b.key) && cur >= 0 && cur != 0)
                S.bedSv[b.key] = cur;
            if (S.bedSv.count(b.key))
            {
                n++;
                if (cur == 0 || env_.bedSet(b.key, 0))
                    okN++;
            }
        }
        else if (S.bedSv.count(b.key))
        {
            n++;
            if (env_.bedSet(b.key, S.bedSv[b.key]))
                okN++;
        }
    }
    if (ob && S.bedOff != ob)
        log(fmt("session.sleep_bed act=lock why=%s ok_n=%d total=%d", whyText(ob).c_str(), okN, n));
    else if (!ob)
    {
        log(fmt("session.sleep_bed act=unlock ok_n=%d total=%d", okN, n));
        S.bedSv.clear();
    }
    S.bedOff = ob;
    S.bedAt = now + 3;
}

void Session::slPark(std::optional<double> untilT)
{
    if (env_.host())
        return;
    Sl &S = sl_;
    if (untilT)
    {
        syncAtGt_ = std::max(syncAtGt_, *untilT);
        syncAtWt_ = std::max(syncAtWt_, *untilT);
        if (!S.park)
            log(fmt("session.sleep_park act=pause max_s=%.0f", *untilT - env_.clock()));
        S.park = syncAtGt_;
    }
    else if (S.park)
    {
        if (syncAtGt_ == *S.park)
            syncAtGt_ = 0;
        if (syncAtWt_ == *S.park)
            syncAtWt_ = 0;
        S.park.reset();
        log("session.sleep_park act=resume");
    }
}

char Session::slBusy(double now)
{
    bool alive = true;
    double hp = 0;
    env_.pawnAlive(alive);
    bool hasHp = env_.pawnHp(hp);
    if (!alive || (hasHp && hp <= 0) || env_.nodeathDead() || env_.lifeDown())
        return 'X';
    std::string lk = env_.ftLock();
    if (lk == "dialog" || lk == "cinematic")
        return 'B';
    if (now - sl_.hurtAt < F("sleepfight", 10))
        return 'F';
    return 0;
}

void Session::slBed(double now)
{
    Sl &S = sl_;
    char b = slBusy(now);
    S.busyTx = b ? std::string(1, b) : "-";
    std::string ob;
    char o = 0;
    if (env_.x1part("SB", ob) && !ob.empty() && (ob[0] == 'B' || ob[0] == 'F' || ob[0] == 'X'))
        o = ob[0];
    for (int v = 1, nv = slNv(); v < nv && !o; ++v)
        if (env_.viewState(v) == 1 && env_.x1partView(v, "SB", ob) && !ob.empty() &&
            (ob[0] == 'B' || ob[0] == 'F' || ob[0] == 'X'))
            o = ob[0];
    S.obusy = o;
    if ((S.mine && !S.mine->endAt) || (S.fol && S.fol->phase != "done" && S.fol->phase != "no"))
        return;
    slBeds(o, now);
}

void Session::slAnswer(const Fol &Fo, char a, double now)
{
    Ans an;
    an.seq = Fo.seq;
    an.ts = Fo.ts;
    an.a = a;
    an.untilT = now + F("sleepkeep", 30);
    an.pid = Fo.pid;
    sl_.ans = an;
}

bool Session::slPull(int seq, int view)
{
    if (F("sleeppull", 0) != 1)
        return false;
    RemotePos r;
    double qx, qy, qz;
    bool hasR = view == 0 ? env_.remotePos(r) : env_.remotePosView(view, r);
    bool hasQ = env_.localPos(qx, qy, qz);
    if (!hasR || !hasQ || env_.clock() - r.recv > 5)
    {
        log(fmt("session.sleep_pull ok=0 why=no_pos_or_pawn seq=%d view=%d", seq, view));
        return false;
    }
    double d = std::sqrt((qx - r.x) * (qx - r.x) + (qy - r.y) * (qy - r.y) + (qz - r.z) * (qz - r.z));
    if (d <= F("sleeppullr", 300))
    {
        log(fmt("session.sleep_pull ok=0 why=already_near seq=%d dist_cm=%.0f", seq, d));
        return false;
    }
    bool ok = env_.tpfNow(r.x, r.y, r.z, r.yaw, "sleep");
    double ax, ay, az;
    bool has = env_.localPos(ax, ay, az);
    log(fmt("session.sleep_pull ok=%d seq=%d dist_cm=%.0f dz_cm=%s dxy_cm=%s", ok ? 1 : 0, seq, d,
            has ? fmt("%.0f", az - r.z).c_str() : "?",
            has ? fmt("%.0f", std::sqrt((ax - r.x) * (ax - r.x) + (ay - r.y) * (ay - r.y))).c_str() : "?"));
    return ok;
}

void Session::slAsk(double now, const std::string &key, int seq, long long ts, std::optional<double> h, int view,
                    int pid)
{
    Sl &S = sl_;
    if (S.fol && S.fol->phase != "done" && S.fol->phase != "no")
        log(fmt("session.sleep_req act=supersede seq=%d prev_seq=%d", seq, S.fol->seq));
    Fol Fo;
    Fo.key = key;
    Fo.seq = seq;
    Fo.ts = ts;
    Fo.t0 = now;
    Fo.pre = S.pre;
    Fo.h = h;
    Fo.view = view;
    Fo.pid = pid;
    S.fol = Fo;
    slPark(now + F("sleepans", 15) + F("sleepwait", 60) + 180);
    Fol &f = *S.fol;
    if (S.mine && !S.mine->endAt)
    {
        f.phase = "tie";
        f.pre = S.mine->pre;
        slAnswer(f, 'Y', now);
        log(fmt("session.sleep_req act=tie seq=%d mine_seq=%d", seq, S.mine->seq));
        return;
    }
    char why = slBusy(now);
    if (why)
    {
        f.phase = "no";
        slAnswer(f, why, now);
        log(fmt("session.sleep_req ok=0 act=refuse why=%s seq=%d", whyText(why).c_str(), seq));
        return;
    }
    slPull(seq, view);
    if ((int)F("sleepmode", 1) == 2)
    {
        f.phase = "wait";
        slAnswer(f, '-', now);
        log(fmt("session.sleep_req act=wait_bed mode=2 seq=%d wait_s=%d", seq, (int)F("sleepwait", 60)));
        return;
    }
    f.phase = "start";
    slAnswer(f, 'Y', now);
    bool ok = env_.cmdStartSleep();
    if (ok && !f.toastShown)
    {
        f.toastShown = true;
        env_.screen("s2m_session_sleep", tx(T::sleep_synced), 4.5);
    }
    log(fmt("session.sleep_req ok=%d act=start_sleep mode=1 seq=%d cmd=XStartSleep", ok ? 1 : 0, seq));
}

int Session::slNv()
{
    if (F("mcsleep", 1) != 1)
        return 1;
    int n = env_.views();
    return n < 1 ? 1 : (n > 4 ? 4 : n);
}

void Session::slMineAns(int v, char ans, double now)
{
    Mine &Mi = *sl_.mine;
    Mi.va[v] = ans;
    int pid = env_.viewPid(v);
    if (ans != 'Y' && ans != 'D')
    {
        if (Mi.no.empty())
        {
            Mi.no = whyText(ans) + fmt("_pid_%d", pid);
            log(fmt("session.sleep_ans ok=0 why=%s pid=%d seq=%d", whyText(ans).c_str(), pid, Mi.seq));
        }
        return;
    }
    log(fmt("session.sleep_ans ok=1 act=%s pid=%d seq=%d dt_s=%.1f", ans == 'D' ? "woke" : "accept", pid, Mi.seq,
            now - Mi.t0));
    int up = 0, yes = 0, dn = 0;
    for (int u = 0; u < Mi.nv; ++u)
    {
        if (env_.viewState(u) != 1)
            continue;
        ++up;
        auto it = Mi.va.find(u);
        if (it == Mi.va.end())
            continue;
        if (it->second == 'Y' || it->second == 'D')
            ++yes;
        if (it->second == 'D')
            ++dn;
    }
    if (!Mi.ok && up > 0 && yes == up)
    {
        Mi.ok = now;
        log(fmt("session.sleep_all act=accepted seq=%d players=%d dt_s=%.1f", Mi.seq, up, now - Mi.t0));
    }
    if (!Mi.done && up > 0 && dn == up)
    {
        Mi.done = now;
        log(fmt("session.sleep_all act=woke seq=%d", Mi.seq));
    }
}

void Session::slIn(double now)
{
    int nv = slNv();
    for (int v = 0; v < nv; ++v)
    {
        std::string sg;
        if (!(v == 0 ? env_.x1part("SL", sg) : env_.x1partView(v, "SL", sg)))
            continue;
        slInV(now, v, sg);
    }
}

void Session::slInV(double now, int v, const std::string &sg)
{
    Sl &S = sl_;
    int nv = slNv();
    auto f = split(sg, ',');
    if (f.size() < 7)
        return;
    if (!isDigits(f[0]) || f[1].size() != 1 || !(isalpha((unsigned char)f[1][0]) || f[1][0] == '-') ||
        !isNumTok(f[2]) || !isDigits(f[3]) || !isDigits(f[4]) || !isDigits(f[5]) || f[6].empty())
        return;
    char ans = f[6][0];
    if (!(isalpha((unsigned char)ans) || ans == '-'))
        return;
    const std::string &rseq = f[0];
    char rst = f[1][0];
    const std::string &rh = f[2];
    const std::string &rts = f[3];
    int aseq = atoi(f[4].c_str());
    long long ats = atoll(f[5].c_str());
    bool forMe = nv == 1 || f.size() < 8 || atoi(f[7].c_str()) == env_.myPid();
    if (nv > 1 && forMe && S.mine && !S.mine->endAt && S.mine->nv > 1 && aseq == S.mine->seq && ats == S.mine->ts &&
        ans != '-')
    {
        auto it = S.mine->va.find(v);
        if (it == S.mine->va.end() || it->second != ans)
            slMineAns(v, ans, now);
    }
    else if (forMe && S.mine && !S.mine->endAt && aseq == S.mine->seq && ats == S.mine->ts && ans != '-' &&
             ans != S.mine->ra)
    {
        Mine &Mi = *S.mine;
        Mi.ra = ans;
        if (ans == 'Y' || ans == 'D')
        {
            if (!Mi.ok)
            {
                Mi.ok = now;
                log(fmt("session.sleep_ans ok=1 act=accept seq=%d dt_s=%.1f", Mi.seq, now - Mi.t0));
            }
            if (ans == 'D')
            {
                Mi.done = now;
                log(fmt("session.sleep_ans ok=1 act=woke seq=%d", Mi.seq));
            }
        }
        else
        {
            Mi.no = whyText(ans);
            log(fmt("session.sleep_ans ok=0 why=%s seq=%d", Mi.no.c_str(), Mi.seq));
        }
    }
    if (rseq == "0" || rst == '-')
        return;
    std::string key = (nv > 1 ? std::to_string(env_.viewPid(v)) + "/" : std::string()) + rseq + "@" + rts;
    if (S.fol && S.fol->key == key)
    {
        Fol &Fo = *S.fol;
        double hv = 0;
        bool hasH = toNum(rh, hv);
        if (rst == 'W' && hasH && !Fo.h)
            Fo.h = hv;
        if (rst == 'C' && !Fo.cancel)
        {
            Fo.cancel = now;
            log("session.sleep_peer act=cancel seq=" + rseq);
        }
        if (rst == 'A' && !Fo.closed)
        {
            Fo.closed = now;
            log(fmt("session.sleep_peer act=confirm seq=%s hours=%.2f", rseq.c_str(), hasH ? hv : 0.0));
        }
        return;
    }
    std::string &rk = v == 0 ? S.rkey : S.rkeyV[v & 3];
    if (key == rk)
        return;
    rk = key;
    if (rst != 'S' && rst != 'W')
        return;
    // rts is the sender's OS wall clock. ck.wallSkewLocalMs is local minus sender (clockAnswer: rawSkew = -delta with
    // delta = sender - local), so subtracting it maps the stamp onto our clock. Without a fresh sync the raw age
    // stands.
    long long age = env_.unixTime() - atoll(rts.c_str());
    const Ck &ck = ck_[v];
    if (ck.valid && now - ck.at <= 120.0)
        age -= std::llround(static_cast<double>(ck.wallSkewLocalMs) / 1000.0);
    if (age > F("sleepmaxage", 120))
    {
        log(fmt("session.sleep_skip why=stale seq=%s age_s=%lld", rseq.c_str(), age));
        return;
    }
    double hv = 0;
    std::optional<double> hh;
    if (rst == 'W' && toNum(rh, hv))
        hh = hv;
    slAsk(now, key, atoi(rseq.c_str()), atoll(rts.c_str()), hh, v, nv > 1 ? env_.viewPid(v) : -1);
}

void Session::sleepStep()
{
    Sl &S = sl_;
    if (F("sleepsync", 0) != 1 || !env_.coop())
    {
        if (S.active && (S.park || S.mine || S.fol))
        {
            slPark(std::nullopt);
            S.mine.reset();
            S.fol.reset();
            log("session.sleep_clear why=sleepsync_off");
        }
        if (S.active && S.bedOff)
            slBeds(0, env_.clock());
        return;
    }
    S.active = true;
    double now = env_.clock();
    double keep = F("sleepkeep", 30);
    uintptr_t addr;
    if (!env_.ioPawn(addr))
    {
        S.wasSlp.reset();
        return;
    }
    if (!S.addr || *S.addr != addr)
    {
        S.addr = addr;
        S.wasSlp.reset();
    }
    bool slp = env_.pawnSleeping();
    std::optional<bool> prev = S.wasSlp;
    S.wasSlp = slp;
    if (!prev)
        return;
    bool rise = slp && !*prev, fall = *prev && !slp;
    if (!rise && !fall && now < S.nextAt)
        return;
    S.nextAt = now + 0.5;
    if (!slp && !fall)
    {
        auto c = slClock();
        Stats st = slStats();
        if (st.hp && S.lastHp && *st.hp < *S.lastHp - 0.5)
            S.hurtAt = now;
        S.lastHp = st.hp;
        if (c)
        {
            if (S.pre.valid && c->gs - S.pre.c.gs > (now - S.pre.at) + 300)
            {
                S.jumpAt = now;
                if (!env_.host() && S.fol && S.fol->virt && !S.fol->nat && !S.fol->wfJump)
                {
                    S.fol->wfJump = true;
                    const bool wf = env_.applyWeirdFlowerWakeEffect();
                    log(fmt("session.sleep_follow act=virt_jump role=client seq=%d weird_flower=%d", S.fol->seq,
                            wf ? 1 : 0));
                }
            }
            S.prePrev = S.pre;
            S.pre.valid = true;
            S.pre.c = *c;
            S.pre.st = st;
            S.pre.at = now;
        }
        slBed(now);
    }
    if (rise)
    {
        Fol *Fo = S.fol ? &*S.fol : nullptr;
        if (Fo && (Fo->phase == "start" || Fo->phase == "wait" || Fo->phase == "virt"))
        {
            if (Fo->virt)
                log(fmt("session.sleep_follow act=native_after_virt seq=%d", Fo->seq));
            Fo->phase = "sleep";
            Fo->nat = now;
            if (!Fo->toastShown)
            {
                Fo->toastShown = true;
                env_.screen("s2m_session_sleep", tx(T::sleep_synced), 4.5);
            }
            slAnswer(*Fo, 'Y', now);
            log(fmt("session.sleep_follow act=native_start seq=%d dt_s=%.1f", Fo->seq, now - Fo->t0));
        }
        else if (Fo && (Fo->phase == "tie" || Fo->phase == "sleep"))
        {
        }
        else if (now < S.coolUntil)
        {
            log("session.sleep_skip why=cooldown");
        }
        else
        {
            Pre pre = S.pre;
            if (S.prePrev.valid && now - S.jumpAt < 2)
                pre = S.prePrev;
            S.seq++;
            double lim = F("sleepans", 15) + (((int)F("sleepmode", 1) == 2) ? F("sleepwait", 60) : 0);
            Mine Mi;
            Mi.seq = S.seq;
            Mi.ts = env_.unixTime();
            Mi.st = 'S';
            Mi.h = 0;
            Mi.t0 = now;
            Mi.pre = pre;
            Mi.lim = lim;
            Mi.untilT = now + keep;
            Mi.nv = slNv();
            S.mine = Mi;
            slPark(now + lim + F("sleepwait", 60) + 120);
            log(fmt("session.sleep_start seq=%d gt=%s sleepiness=%s lim_s=%d", S.seq,
                    pre.valid ? hmc(pre.c.gt).c_str() : "?", pre.valid ? os(pre.st.sl).c_str() : "nil", (int)lim));
        }
    }
    if (fall)
    {
        if (S.mine && !S.mine->endAt && !S.mine->woke)
        {
            Mine &Mi = *S.mine;
            Mi.woke = now;
            auto c = slClock();
            if (c && Mi.pre.valid)
                Mi.h = std::max(0.0, (c->gs - Mi.pre.c.gs) / 150);
            Mi.st = 'W';
            log(fmt("session.sleep_wake seq=%d hours=%.2f dur_s=%.0f gt_from=%s gt_to=%s wt_from=%s wt_to=%s", Mi.seq,
                    Mi.h, now - Mi.t0, Mi.pre.valid ? hmc(Mi.pre.c.gt).c_str() : "?", c ? hmc(c->gt).c_str() : "?",
                    Mi.pre.valid ? hm(Mi.pre.c.wt).c_str() : "?", c ? hm(c->wt).c_str() : "?"));
        }
        if (S.fol && S.fol->phase == "sleep")
        {
            Fol &Fo = *S.fol;
            Fo.phase = "done";
            Fo.doneAt = now;
            S.coolUntil = now + F("sleepcool", 30);
            slAnswer(Fo, 'D', now);
            auto c = slClock();
            log(fmt("session.sleep_follow act=woke seq=%d dur_s=%.0f gt=%s", Fo.seq, now - (Fo.nat ? *Fo.nat : now),
                    c ? hmc(c->gt).c_str() : "?"));
        }
    }
    slIn(now);
    if (S.fol)
    {
        Fol &Fo = *S.fol;
        if (Fo.phase != "done" && S.ans && S.ans->seq == Fo.seq)
            S.ans->untilT = now + keep;
        double cap = F("sleepans", 15) + F("sleepwait", 60) + 180;
        if (Fo.phase == "tie" && !slp)
        {
            Fo.phase = "done";
            Fo.doneAt = now;
            if (!Fo.nat)
                Fo.nat = Fo.t0;
            S.coolUntil = now + F("sleepcool", 30);
            slAnswer(Fo, 'D', now);
        }
        else if (Fo.phase == "wait" && now - Fo.t0 > F("sleepwait", 60))
        {
            Fo.phase = "no";
            slAnswer(Fo, 'T', now);
            log(fmt("session.sleep_follow ok=0 why=bed_timeout seq=%d wait_s=%d", Fo.seq, (int)F("sleepwait", 60)));
        }
        else if (Fo.phase == "start" && now - Fo.t0 > F("sleepnat", 4))
        {
            double s0, s1;
            bool h0 = env_.getSleepiness(s0);
            bool ok = env_.setSleepiness(F("sleepvirt", 0));
            bool h1 = env_.getSleepiness(s1);
            Fo.virt = now;
            Fo.phase = "virt";
            log(fmt("session.sleep_follow act=virt_fallback ok=%d seq=%d wait_s=%s sleepiness_from=%s sleepiness_to=%s",
                    ok ? 1 : 0, Fo.seq, ns(F("sleepnat", 4)).c_str(), h0 ? ns(s0).c_str() : "nil",
                    h1 ? ns(s1).c_str() : "nil"));
        }
        if (Fo.phase == "virt")
        {
            if (!env_.host())
            {
                Fo.phase = "done";
                Fo.doneAt = now;
                S.coolUntil = now + F("sleepcool", 30);
                const bool wf = env_.applyWeirdFlowerWakeEffect();
                if (!Fo.toastShown)
                {
                    Fo.toastShown = true;
                    env_.screen("s2m_session_sleep", tx(T::sleep_synced), 4.5);
                }
                slAnswer(Fo, 'D', now);
                log(fmt("session.sleep_follow act=virt_done role=client seq=%d weird_flower=%d", Fo.seq, wf ? 1 : 0));
            }
            else if (Fo.h)
            {
                bool ok = true;
                std::string how = "why=zero_hours";
                if (*Fo.h > 0.01)
                    ok = slSkip(*Fo.h, "sleep_follow_skip", Fo.pre, how);
                Fo.skip = ok;
                Fo.phase = "done";
                Fo.doneAt = now;
                S.coolUntil = now + F("sleepcool", 30);
                const bool wf = ok && env_.applyWeirdFlowerWakeEffect();
                if (!Fo.toastShown)
                {
                    Fo.toastShown = true;
                    env_.screen("s2m_session_sleep", tx(T::sleep_synced), 4.5);
                }
                slAnswer(Fo, 'D', now);
                log(fmt("session.sleep_follow act=virt_done role=host ok=%d seq=%d hours=%.2f %s weird_flower=%d",
                        ok ? 1 : 0, Fo.seq, *Fo.h, how.c_str(), wf ? 1 : 0));
            }
            else if (now - Fo.t0 > cap)
            {
                Fo.phase = "no";
                slAnswer(Fo, 'O', now);
                log(fmt("session.sleep_follow ok=0 why=no_client_hours seq=%d", Fo.seq));
            }
        }
        if (Fo.cancel && !Fo.undone && !slp)
        {
            Fo.undone = now;
            if (Fo.nat || Fo.virt)
                slUndo(Fo.pre, now, "peer_cancel_seq_" + std::to_string(Fo.seq));
            if (Fo.phase != "done")
                Fo.phase = "no";
            if (S.ans && S.ans->seq == Fo.seq && S.ans->a == 'Y')
                slAnswer(Fo, 'C', now);
        }
        if (Fo.closed || Fo.undone || now - Fo.t0 > cap)
        {
            if (!(Fo.closed || Fo.undone))
                log(fmt("session.sleep_follow act=expire seq=%d cap_s=%.0f", Fo.seq, cap));
            if (Fo.phase == "done" || Fo.phase == "no" || now - Fo.t0 > cap)
            {
                if (S.ans && S.ans->seq == Fo.seq && S.ans->a == 'Y')
                    slAnswer(Fo, 'C', now);
                S.fol.reset();
            }
        }
    }
    if (S.mine && !S.mine->endAt)
    {
        Mine &Mi = *S.mine;
        Mi.untilT = now + keep;
        if (!Mi.ok && Mi.no.empty() && now - Mi.t0 > Mi.lim)
        {
            Mi.no = fmt("no_answer_%ds", (int)Mi.lim);
            if (Mi.nv > 1)
            {
                std::string miss;
                for (int u = 0; u < Mi.nv; ++u)
                    if (env_.viewState(u) == 1 && !Mi.va.count(u))
                        miss += (miss.empty() ? "" : ",") + std::to_string(env_.viewPid(u));
                log(fmt("session.sleep_timeout seq=%d lim_s=%d missing_pids=%s", Mi.seq, (int)Mi.lim,
                        miss.empty() ? "-" : miss.c_str()));
            }
            else
                log(fmt("session.sleep_timeout seq=%d lim_s=%d", Mi.seq, (int)Mi.lim));
        }
        if (!Mi.no.empty())
        {
            if (!slp)
            {
                slUndo(Mi.pre, now, fmt("seq_%d_%s", Mi.seq, Mi.no.c_str()));
                Mi.st = 'C';
                Mi.endAt = now;
                S.coolUntil = now + F("sleepcool", 30);
            }
        }
        else if (Mi.ok && Mi.done && Mi.woke)
        {
            Mi.st = 'A';
            Mi.endAt = now;
            S.coolUntil = now + F("sleepcool", 30);
            auto c = slClock();
            log(fmt("session.sleep_done seq=%d hours=%.2f peer_lag_s=%.0f gt=%s", Mi.seq, Mi.h, *Mi.done - *Mi.woke,
                    c ? hmc(c->gt).c_str() : "?"));
        }
        else if (Mi.ok && now - Mi.t0 > Mi.lim + F("sleepwait", 60) + 120 && !slp)
        {
            Mi.st = 'A';
            Mi.endAt = now;
            log(fmt("session.sleep_done act=close_no_wake seq=%d", Mi.seq));
        }
    }
    if (S.park && !((S.mine && !S.mine->endAt) || (S.fol && S.fol->phase != "done")))
        slPark(std::nullopt);
}

std::string Session::outTail()
{
    std::string r;
    Sl &S = sl_;
    if (F("sleepsync", 0) == 1 && S.active)
    {
        double now = env_.clock();
        const Mine *m = (S.mine && now < S.mine->untilT) ? &*S.mine : nullptr;
        const Ans *a = (S.ans && now < S.ans->untilT) ? &*S.ans : nullptr;
        std::string sb = S.busyTx.empty() ? "" : "#SB:" + S.busyTx;
        if (!m && !a)
            r += sb;
        else
            r += fmt("#SL:%d,%c,%.2f,%lld,%d,%lld,%c", m ? m->seq : 0, m ? m->st : '-', m ? m->h : 0.0, m ? m->ts : 0LL,
                     a ? a->seq : 0, a ? a->ts : 0LL, a ? a->a : '-') +
                 (a && a->pid >= 0 ? "," + std::to_string(a->pid) : std::string()) + sb;
    }
    return r;
}

std::string Session::outHc()
{
    if (F("hostcfg", 0) != 1)
    {
        hc_.lastSent.clear();
        hc_.lastSentAt = -1e9;
        return {};
    }
    double now = env_.clock();
    std::string md = env_.buildMd5().empty() ? "-" : env_.buildMd5();
    std::string cur = "#HC:" + md;
    if (env_.host())
    {
        if (!hc_.hasOut || now - hc_.outAt >= 1)
        {
            std::string t;
            std::string keys = env_.hcKeys();
            if (keys.empty())
                keys = kHcKeys;
            size_t i = 0;
            while (i < keys.size())
            {
                size_t j = keys.find(' ', i);
                if (j == std::string::npos)
                    j = keys.size();
                std::string k = keys.substr(i, j - i);
                i = j + 1;
                if (k.empty() || env_.ftype(k.c_str()) == 0)
                    continue;
                if (!t.empty())
                    t += ";";
                t += k + "=" + cleanHcVal(env_.fget(k.c_str()).str());
            }
            hc_.outS = t;
            hc_.outAt = now;
            hc_.hasOut = true;
        }
        cur += ";" + hc_.outS;
    }
    // A peer/session change can reset the receiver's view, so force a keyframe.
    std::string key = peer_.id + "/" + std::to_string(peer_.sessions);
    const bool forced = key != hc_.forceKey;
    if (forced)
        hc_.forceKey = key;
    const double keyGap = std::max(1.0, F("hckey", 5.0));
    if (!forced && cur == hc_.lastSent && now - hc_.lastSentAt < keyGap)
    {
        ++hc_.omitN;
        return {};
    }
    const bool initial = hc_.lastSent.empty();
    const bool changed = cur != hc_.lastSent;
    const double fullGap = hc_.lastFullAt < 0 ? 0.0 : (now - hc_.lastFullAt);
    hc_.lastFullAt = now;
    hc_.lastSent = cur;
    hc_.lastSentAt = now;
    if (hc_.omitN || forced || changed)
    {
        const bool important = initial || changed;
        const bool steadyKeyframe = !important && !forced;
        if (important || (nola::diag::enabled() && (!steadyKeyframe || now - hc_.logAt >= 30.0)))
        {
            if (steadyKeyframe)
                hc_.logAt = now;
            const char *reason = initial ? "initial" : (changed ? "changed" : (forced ? "session" : "keyframe"));
            long long st = 0;
            const bool hasSt = sentinelLocal(env_.wallMs(), st);
            char b[240];
            if (hasSt)
                std::snprintf(b, sizeof b, "session.hc_tx act=keyframe why=%s len_b=%zu omit_n=%llu gap_s=%.1f st=%lld",
                              reason, cur.size(), (unsigned long long)hc_.omitN, fullGap, st);
            else
                std::snprintf(b, sizeof b, "session.hc_tx act=keyframe why=%s len_b=%zu omit_n=%llu gap_s=%.1f", reason,
                              cur.size(), (unsigned long long)hc_.omitN, fullGap);
            env_.log(important ? nola::LogLevel::Info : nola::LogLevel::Debug, b);
        }
        hc_.omitN = 0;
    }
    return cur;
}

namespace
{
bool clkInt(const std::string &s, long long &v)
{
    if (s.empty())
        return false;
    char *e = nullptr;
    v = std::strtoll(s.c_str(), &e, 10);
    return e && *e == 0;
}
bool clkNonceOk(const std::string &s)
{
    if (s.empty() || s.size() > 32)
        return false;
    for (unsigned char c : s)
        if (!(std::isalnum(c) || c == '_' || c == '-'))
            return false;
    return true;
}
} // namespace

void Session::clockPing()
{
    const double now = env_.clock();
    for (int v = 0; v < kViews; ++v)
    {
        ckReq_[v].pending = false;
        ckNext_[v] = now;
    }
    log("session.clock_ping act=request");
}

void Session::clockReply(int v, const std::string &in, double now)
{
    if (v < 0 || v >= kViews)
        return;
    std::vector<std::string> f = split(in, ',');
    if (f.size() != 3)
        return;
    if (!clkNonceOk(f[0]))
        return;
    long long t0 = 0, w0 = 0;
    if (!clkInt(f[1], t0) || !clkInt(f[2], w0))
        return;
    if (f[0] == ckLastNonce_[v] && now - ckLastNonceAt_[v] < 1.0)
        return;
    ckLastNonce_[v] = f[0];
    ckLastNonceAt_[v] = now;
    const long long t = (long long)std::llround(now * 1000.0);
    const long long w = env_.wallMs();
    ckReply_[v] =
        f[0] + "," + std::to_string(t) + "," + std::to_string(t) + "," + std::to_string(w) + "," + std::to_string(w);
    ckReplyUntil_[v] = now + 0.5;
}

void Session::clockAnswer(int v, const std::string &in, double now)
{
    if (v < 0 || v >= kViews)
        return;
    std::vector<std::string> f = split(in, ',');
    if (f.size() != 5)
        return;
    long long t1 = 0, t2 = 0, w1 = 0, w2 = 0;
    if (!clkInt(f[1], t1) || !clkInt(f[2], t2) || !clkInt(f[3], w1) || !clkInt(f[4], w2))
        return;
    CkReq &req = ckReq_[v];
    Ck &ck = ck_[v];
    if (!req.pending || f[0] != req.nonce)
        return;
    req.pending = false;
    const long long t3 = (long long)std::llround(now * 1000.0);
    const long long w3 = env_.wallMs();
    const long long t0ms = (long long)std::llround(req.t0 * 1000.0);
    const double rtt = (double)((t3 - t0ms) - (t2 - t1));
    const double offset = ((double)(t1 - t0ms) + (double)(t2 - t3)) / 2.0;
    const double maxRtt = std::max(50.0, F("clkrttmax", 1500));
    const double wallRtt = (double)((w1 - req.w0) + (w3 - w2));
    std::string why;
    if (rtt < -10.0)
        why = "rtt-negative";
    else if (rtt > maxRtt)
        why = "rtt";
    else if (std::fabs(wallRtt - rtt) > std::max(250.0, rtt * 0.5))
        why = "wall-rtt";
    if (!why.empty())
    {
        ck.rejected++;
        ck.lastReject = why;
        if (ck.rejected <= 3 || ck.rejected % 20 == 0)
            log(fmt("session.clock_reject why=%s view=%d rtt_ms=%.0f wall_rtt_ms=%.0f samples=%d nonce=%s", why.c_str(),
                    v, rtt, wallRtt, ck.samples, f[0].c_str()));
        return;
    }
    const long long delta = ((w1 - req.w0) + (w2 - w3)) / 2;
    const long long rawSkew = -delta;
    ck.win.erase(std::remove_if(ck.win.begin(), ck.win.end(), [&](const CkSample &s) { return now - s.at > 180.0; }),
                 ck.win.end());
    ck.win.push_back(CkSample{now, rtt, offset, rawSkew});
    if (ck.win.size() > 8)
        ck.win.erase(ck.win.begin());
    const CkSample *best = &ck.win.back();
    for (const CkSample &s : ck.win)
        if (s.rttMs < best->rttMs || (s.rttMs == best->rttMs && s.at > best->at))
            best = &s;
    ck.valid = true;
    ck.nonce = f[0];
    ck.at = now;
    ck.rttMs = best->rttMs;
    ck.offsetMs = best->offsetMs;
    ck.wallSkewLocalMs = best->wallSkewLocalMs;
    ck.samples++;
    long long sentinel = 0;
    sentinelLocal(w3, sentinel);
    log(fmt("clock.sync view=%d rtt_ms=%.0f offset_ms=%.0f wall_skew_ms=%lld raw_rtt_ms=%.0f raw_skew_ms=%lld "
            "samples=%d win=%d nonce=%s st=%lld",
            v, ck.rttMs, ck.offsetMs, (long long)ck.wallSkewLocalMs, rtt, rawSkew, ck.samples, (int)ck.win.size(),
            f[0].c_str(), sentinel));
    if (nola::diag::enabled() && best->rttMs + 0.5 < rtt)
        nola::diag::note("SYNC|clk|filter", "min-rtt", now, [&] {
            return fmt("session.clock_filter act=keep_min_rtt best_rtt_ms=%.0f best_skew_ms=%lld raw_rtt_ms=%.0f "
                       "raw_skew_ms=%lld win=%d st=%lld",
                       ck.rttMs, (long long)ck.wallSkewLocalMs, rtt, rawSkew, (int)ck.win.size(), sentinel);
        });
}

void Session::onClock(int v, const std::string &payload)
{
    if (!payload.empty())
        clockReply(v, payload, env_.clock());
}

void Session::onClockReply(int v, const std::string &payload)
{
    if (!payload.empty())
        clockAnswer(v, payload, env_.clock());
}

void Session::clockTick()
{
    const double now = env_.clock();
    const long long wnow = env_.wallMs();
    if (!tb_.on)
    {
        tb_.on = true;
        tb_.wall0 = wnow;
        tb_.steady0 = now;
        tb_.lastWall = wnow;
        tb_.lastSteady = now;
        log(fmt("session.time_init wall_ms=%lld steady_age_s=0 sentinel=0", wnow));
    }
    else
    {
        const double ds = (now - tb_.lastSteady) * 1000.0;
        const double dw = (double)(wnow - tb_.lastWall);
        if (ds >= 0.0 && (dw < -1000.0 || std::fabs(dw - ds) > 2000.0))
        {
            env_.log(nola::LogLevel::Warn,
                     fmt("session.time_reset why=wall_jump wall_d_ms=%.0f steady_d_ms=%.0f", dw, ds));
            tb_.wall0 = wnow;
            tb_.steady0 = now;
            tb_.resets++;
            for (int v = 0; v < kViews; ++v)
            {
                ck_[v].valid = false;
                ck_[v].win.clear();
                ckReq_[v].pending = false;
                ckNext_[v] = now;
            }
        }
        tb_.lastWall = wnow;
        tb_.lastSteady = now;
    }
    const int nv = std::min(kViews, std::max(1, env_.views()));
    for (int v = 0; v < nv; ++v)
    {
        const Peer &P = (v == 0) ? peer_ : vpeer_[v];
        if (P.sessions != ckSess_[v])
        {
            ckSess_[v] = P.sessions;
            ck_[v].valid = false;
            ck_[v].win.clear();
            ckReq_[v].pending = false;
            ckNext_[v] = now;
            if (v == 0 && P.state == "up" && !P.loopback)
                log(clockState());
        }
        std::string in;
        const bool hasCr = (v == 0) ? env_.x1part("CR", in) : env_.x1partView(v, "CR", in);
        if (hasCr && !in.empty())
            clockAnswer(v, in, now);
        in.clear();
        const bool hasCk = (v == 0) ? env_.x1part("CK", in) : env_.x1partView(v, "CK", in);
        if (hasCk && !in.empty())
            clockReply(v, in, now);
        if (P.state == "up" && !P.loopback)
        {
            CkReq &req = ckReq_[v];
            if (req.pending && now - req.sentAt > 2.0)
                req.pending = false;
            if (!req.pending && now >= ckNext_[v])
            {
                req.nonce = env_.myNonce() + "-" + std::to_string(v) + "-" + std::to_string(++req.n);
                req.t0 = now;
                req.w0 = wnow;
                req.sentAt = now;
                req.pending = true;
                req.emit = true;
                ckNext_[v] = now + std::max(5.0, F("clkgap", 30));
            }
        }
        if (ckReplyUntil_[v] > 0 && now > ckReplyUntil_[v])
        {
            ckReply_[v].clear();
            ckReplyUntil_[v] = -1e9;
        }
    }
}

std::string Session::outClockView(int v)
{
    if (v < 0 || v >= kViews)
        return {};
    const double now = env_.clock();
    CkReq &req = ckReq_[v];
    if (req.pending && req.emit && now - req.sentAt < 0.5)
        return "#CK:" + req.nonce + "," + std::to_string((long long)std::llround(req.t0 * 1000.0)) + "," +
               std::to_string(req.w0);
    if (req.pending && now - req.sentAt >= 0.5)
        req.emit = false;
    return {};
}

std::string Session::outClockReplyView(int v)
{
    if (v < 0 || v >= kViews)
        return {};
    const double now = env_.clock();
    if (!ckReply_[v].empty() && now <= ckReplyUntil_[v])
        return "#CR:" + ckReply_[v];
    if (!ckReply_[v].empty())
    {
        ckReply_[v].clear();
        ckReplyUntil_[v] = -1e9;
    }
    return {};
}

std::string Session::outClock()
{
    return outClockView(0);
}
std::string Session::outClockReply()
{
    return outClockReplyView(0);
}

bool Session::sentinelLocal(long long wallMs, long long &out) const
{
    if (!tb_.on)
        return false;
    out = wallMs - tb_.wall0;
    return true;
}

bool Session::sentinelPeerView(int v, long long peerWallMs, long long &out) const
{
    if (v < 0 || v >= kViews)
        return false;
    const Ck &ck = ck_[v];
    if (!tb_.on || !ck.valid)
        return false;
    if (env_.clock() - ck.at > 120.0)
        return false;
    out = peerWallMs + ck.wallSkewLocalMs - tb_.wall0;
    return true;
}

bool Session::sentinelPeer(long long peerWallMs, long long &out) const
{
    return sentinelPeerView(0, peerWallMs, out);
}

std::string Session::clockState() const
{
    long long sentinel = -1;
    sentinelLocal(env_.wallMs(), sentinel);
    const Ck &ck = ck_[0];
    std::string out = fmt("session.clock_state valid=%d rtt_ms=%.0f offset_ms=%.0f wall_skew_ms=%lld age_s=%.0f "
                          "samples=%d rejected=%d wall0_ms=%lld steady_age_s=%.0f sentinel=%lld",
                          ck.valid ? 1 : 0, ck.rttMs, ck.offsetMs, (long long)ck.wallSkewLocalMs,
                          ck.valid ? env_.clock() - ck.at : -1.0, ck.samples, ck.rejected, tb_.wall0,
                          env_.clock() - tb_.steady0, sentinel);
    for (int v = 1; v < kViews; ++v)
    {
        const Ck &cv = ck_[v];
        if (!cv.valid && cv.samples == 0 && env_.viewState(v) <= 0)
            continue;
        out += fmt(" v%d_pid=%d v%d_valid=%d v%d_rtt_ms=%.0f v%d_skew_ms=%lld v%d_age_s=%.0f v%d_n=%d", v,
                   env_.viewPid(v), v, cv.valid ? 1 : 0, v, cv.rttMs, v, (long long)cv.wallSkewLocalMs, v,
                   cv.valid ? env_.clock() - cv.at : -1.0, v, cv.samples);
    }
    return out;
}

void Session::hcGiveBack(const std::string &why, const std::string *only)
{
    struct SyncGuard
    {
        bool &f;
        bool prev;
        SyncGuard(bool &x) : f(x), prev(x)
        {
            f = true;
        }
        ~SyncGuard()
        {
            f = prev;
        }
    } sg(hc_.inSync);
    std::vector<std::string> ch;
    int okN = 0, failN = 0;
    const int had = (int)hc_.ad.size();
    for (auto it = hc_.ad.begin(); it != hc_.ad.end();)
    {
        if (!only || *only == it->first)
        {
            auto ov = hc_.own.find(it->first);
            std::string key = it->first;
            bool has_old = ov != hc_.own.end();
            Val old = has_old ? ov->second : Val();
            ch.push_back(key + " " + it->second.str() + " -> " + (has_old ? old.str() : "nil"));
            it = hc_.ad.erase(it);
            if (has_old)
            {
                env_.fset(key.c_str(), old);
                if (env_.fget(key.c_str()) == old)
                {
                    hc_.own.erase(key);
                    ++okN;
                }
                else
                    ++failN;
            }
        }
        else
            ++it;
    }
    std::sort(ch.begin(), ch.end());
    if (!ch.empty())
    {
        std::string j;
        for (size_t i = 0; i < ch.size(); i++)
            j += (i ? "," : "") + ch[i];
        log("session.hostcfg_restore why=" + lfQuote(why) + " n=" + std::to_string((int)ch.size()) +
            " keys=" + lfQuote(j));
        nola::diag::note("C3|giveback", why, env_.clock(), [&] {
            return "session.diag act=hc_giveback why=" + lfQuote(why) + " restored=" + std::to_string((int)ch.size()) +
                   " had=" + std::to_string(had) + " ok_n=" + std::to_string(okN) + " fail_n=" + std::to_string(failN);
        });
    }
    if (!only)
        hc_.lastAdopt.clear();
}

void Session::hcAdopt(const std::string &rest)
{
    struct SyncGuard
    {
        bool &f;
        bool prev;
        SyncGuard(bool &x) : f(x), prev(x)
        {
            f = true;
        }
        ~SyncGuard()
        {
            f = prev;
        }
    } sg(hc_.inSync);
    std::map<std::string, bool> set, seen;
    {
        std::string keys = env_.hcKeys();
        if (keys.empty())
            keys = kHcKeys;
        size_t i = 0;
        while (i < keys.size())
        {
            size_t j = keys.find(' ', i);
            if (j == std::string::npos)
                j = keys.size();
            set[keys.substr(i, j - i)] = true;
            i = j + 1;
        }
    }
    int n = 0;
    int badPair = 0, badKey = 0, notShared = 0, unknownType = 0, dup = 0, badValue = 0;
    for (auto &kv : split(rest, ';'))
    {
        if (kv.empty())
            continue;
        size_t e = kv.find('=');
        if (e == std::string::npos || e == 0)
        {
            ++badPair;
            continue;
        }
        std::string k = kv.substr(0, e), v = kv.substr(e + 1);
        bool okk = true;
        for (char c : k)
            if (!isFlagKeyChar(c))
                okk = false;
        if (!okk)
        {
            ++badKey;
            continue;
        }
        int ty = env_.ftype(k.c_str());
        if (!set.count(k))
        {
            ++notShared;
            continue;
        }
        if (ty == 0)
        {
            ++unknownType;
            continue;
        }
        if (seen.count(k))
        {
            ++dup;
            continue;
        }
        Val hv;
        if (ty == 1)
        {
            double d;
            if (!toNum(v, d))
            {
                ++badValue;
                continue;
            }
            hv.t = 1;
            hv.n = d;
        }
        else
        {
            hv.t = 2;
            hv.s = v;
        }
        Val cur = env_.fget(k.c_str());
        seen[k] = true;
        n++;
        auto ad = hc_.ad.find(k);
        if (ad != hc_.ad.end() && hc_.own.count(k) && hv == hc_.own[k])
        {
            hc_.ad.erase(k);
            hc_.own.erase(k);
            env_.fset(k.c_str(), hv);
            log("session.hostcfg_match key=" + k + " val=" + lfQuote(hv.str()) + " prev=" + lfQuote(cur.str()));
        }
        else if (!(cur == hv))
        {
            if (ad == hc_.ad.end())
                hc_.own[k] = cur;
            env_.fset(k.c_str(), hv);
            if (!(env_.fget(k.c_str()) == hv))
            {
                hc_.ad.erase(k);
                env_.log(nola::LogLevel::Warn,
                         "session.hostcfg_adopt ok=0 why=refused key=" + k + " val=" + lfQuote(hv.str()));
                nola::diag::note("C3|adopt|fail|" + k, "refused", env_.clock(),
                                 [&] { return "session.diag act=hc_refused key=" + k + " val=" + lfQuote(hv.str()); });
                continue;
            }
            hc_.ad[k] = hv;
            log("session.hostcfg_adopt ok=1 key=" + k + " from=" + lfQuote(cur.str()) + " to=" + lfQuote(hv.str()) +
                " own=" + lfQuote(hc_.own.count(k) ? hc_.own[k].str() : "nil"));
        }
    }
    std::vector<std::string> gone;
    for (auto &kv : hc_.ad)
        if (!seen.count(kv.first))
            gone.push_back(kv.first);
    for (auto &k : gone)
        hcGiveBack("host_dropped_" + k, &k);
    if (badPair + badKey + notShared + unknownType + dup + badValue > 0 && nola::diag::enabled())
        nola::diag::note("C3|adopt|skip", "skip", env_.clock(), [&] {
            return "session.diag act=hc_skip bad_pair=" + std::to_string(badPair) +
                   " bad_key=" + std::to_string(badKey) + " not_shared=" + std::to_string(notShared) +
                   " unknown_type=" + std::to_string(unknownType) + " dup=" + std::to_string(dup) +
                   " bad_value=" + std::to_string(badValue) + " applied=" + std::to_string(n);
        });
    if (hc_.sumKey != peer_.id)
    {
        hc_.sumKey = peer_.id;
        log(fmt("session.hostcfg_summary seen=%d adopted=%d id=%s", n, (int)hc_.ad.size(), lfQuote(peer_.id).c_str()));
    }
    nola::diag::note("C3|adopt|" + peer_.id, "ad=" + std::to_string((int)hc_.ad.size()), env_.clock(), [&] {
        return "session.diag act=hc_adopt id=" + lfQuote(peer_.id) + " adopted=" + std::to_string((int)hc_.ad.size()) +
               " seen=" + std::to_string(n);
    });
}

void Session::onFlagChanged(const std::string &key, const Val &after)
{
    if (hc_.inSync)
        return;
    auto it = hc_.ad.find(key);
    if (it == hc_.ad.end() || after == it->second)
        return;
    hc_.own[key] = after;
    struct SyncGuard
    {
        bool &f;
        bool prev;
        SyncGuard(bool &x) : f(x), prev(x)
        {
            f = true;
        }
        ~SyncGuard()
        {
            f = prev;
        }
    } sg(hc_.inSync);
    env_.fset(key.c_str(), it->second);
}

void Session::onHc(const std::string &payload)
{
    if (payload.empty())
        return;
    hc_.rxBuf = payload;
    hc_.hasRx = true;
}

void Session::hcTick()
{
    Hc &H = hc_;
    // The receipt is per peer: a config received from the previous peer must
    // not keep the watchdog quiet for a freshly joined one.
    if (H.gotId != peer_.id)
    {
        H.gotId = peer_.id;
        H.gotAny = false;
        H.noLog.clear();
        H.noAt.reset();
    }
    if (F("hostcfg", 0) != 1)
    {
        if (!H.ad.empty())
            hcGiveBack("hostcfg=0", nullptr);
        H.sumKey.clear();
        H.mdKey.clear();
        H.lastAdopt.clear();
        H.hasRx = false;
        H.rxBuf.clear();
        H.gotAny = false;
        H.noAt.reset();
        return;
    }
    if (peer_.state == "left")
    {
        if (!H.ad.empty())
            hcGiveBack("peer left", nullptr);
        H.sumKey.clear();
        H.mdKey.clear();
        H.noAt.reset();
        H.lastAdopt.clear();
        H.hasRx = false;
        H.rxBuf.clear();
        H.gotAny = false;
        H.noLog.clear();
        return;
    }
    double now = env_.clock();
    if (nola::diag::enabled())
        nola::diag::note(
            "C3|peer|" + peer_.id, "state=" + peer_.state + "/ad=" + std::to_string((int)H.ad.size()), now, [&] {
                return "session.diag act=hc_peer id=" + lfQuote(peer_.id) + " state=" + peer_.state +
                       " live=" + std::to_string(peer_.live) + " loopback=" + std::to_string(peer_.loopback) +
                       " adopted=" + std::to_string((int)H.ad.size());
            });
    std::string sg;
    bool got = false;
    if (H.hasRx)
    {
        sg = std::move(H.rxBuf);
        H.rxBuf.clear();
        H.hasRx = false;
        got = true;
    }
    else if (env_.x1part("HC", sg))
    {
        got = true;
    }
    if (!got)
    {
        if (peer_.state == "up" && peer_.live == 1 && !peer_.loopback && !H.gotAny)
        {
            // While the loading-screen hold splices the join save the client is
            // still loading, so an unanswered config is expected. Pause the
            // clock and let it start cleanly once gameplay resumes.
            if (env_.lsholdBusy())
                H.noAt.reset();
            else
            {
                if (!H.noAt)
                    H.noAt = now;
                if (now - *H.noAt >= 10 && H.noLog != peer_.id)
                {
                    H.noLog = peer_.id;
                    long long st = 0;
                    const std::string stS =
                        sentinelLocal(env_.wallMs(), st) ? (" st=" + std::to_string(st)) : std::string();
                    env_.log(nola::LogLevel::Warn,
                             "session.hostcfg_missing ok=0 why=no_hc_10s id=" + lfQuote(peer_.id) + stS);
                    nola::diag::note("C3|hc|" + peer_.id,
                                     "no-hc/state=" + peer_.state + "/ad=" + std::to_string((int)H.ad.size()), now,
                                     [&] {
                                         return "session.diag act=no_hc id=" + lfQuote(peer_.id) +
                                                " wait_s=" + std::to_string(now - *H.noAt) + " state=" + peer_.state +
                                                " adopted=" + std::to_string((int)H.ad.size()) + stS;
                                     });
                }
            }
        }
        else
            H.noAt.reset();
        return;
    }
    H.noAt.reset();
    if (peer_.loopback)
        return;
    H.gotAny = true;
    H.gotId = peer_.id;
    std::string rmd, rest;
    size_t p = sg.find(';');
    if (p == std::string::npos)
        rmd = sg;
    else
    {
        rmd = sg.substr(0, p);
        rest = sg.substr(p + 1);
    }
    std::string md5 = env_.buildMd5();
    if (!md5.empty() && !rmd.empty() && rmd != "-")
    {
        std::string key = peer_.id + "/" + rmd + "/" + md5;
        if (H.mdKey != key)
        {
            H.mdKey = key;
            if (rmd != md5)
            {
                env_.screen("s2m_session_ver", tx(T::sess_version), 20);
                env_.log(nola::LogLevel::Warn, "session.hostcfg_build ok=0 why=build_mismatch here=" + lfQuote(md5) +
                                                   " here_ver=" + lfQuote(env_.coreVer()) +
                                                   " peer_role=" + lfQuote(peer_.role) + " there=" + lfQuote(rmd) +
                                                   " there_ver=" + lfQuote(peer_.core));
            }
            else
                log("session.hostcfg_build ok=1 build=" + lfQuote(rmd));
        }
    }
    if (env_.host())
        return;
    if (rest != H.lastAdopt)
    {
        hcAdopt(rest);
        H.lastAdopt = rest;
    }
}

void Session::tick100()
{
    auto guard = [&](const char *name, int &cnt, void (Session::*fn)()) {
        try
        {
            (this->*fn)();
        }
        catch (const std::exception &e)
        {
            errs_++;
            if (++cnt <= 5)
                env_.log(nola::LogLevel::Warn, fmt("session.err act=%s err=%s", name, lfQuote(e.what()).c_str()));
        }
        catch (...)
        {
            errs_++;
            if (++cnt <= 5)
                env_.log(nola::LogLevel::Warn, fmt("session.err act=%s err=unknown", name));
        }
    };
    guard("noPause", errNp_, &Session::noPause);
    guard("peerTick", errTick_, &Session::peerTick);
    guard("viewsTick", errTick_, &Session::viewsTick);
    guard("clock", errTick_, &Session::clockTick);
    guard("wxTick", errTick_, &Session::wxTick);
    guard("slTick", errTick_, &Session::slTick);
    guard("emTick", errTick_, &Session::emTick);
    guard("sleepTick", errSleep_, &Session::sleepStep);
    guard("hostcfg", errHc_, &Session::hcTick);
}

} // namespace s2m
