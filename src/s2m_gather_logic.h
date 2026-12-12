#pragma once
// Pure decision logic for holding a mission conversation until every player is near the host. No engine types: the
// glue (s2m_gather.cpp) supplies the target and peer state and acts on the decisions.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "s2m_qobj_logic.h"
#include "s2m_text.h"

namespace gather
{
// One mission-dialogue speaker: the host-journal quests of the conversations they host, whether they are a vendor, and
// where they were placed in the world (0,0 = not a placed NPC).
struct Speaker
{
    std::string obj;
    bool trader = false;
    double x = 0, y = 0;
    std::vector<std::string> quests;
};
using Table = std::unordered_map<std::string, Speaker>;

// Rows are `guid quest trader x y obj journal` after one header line; a guid may repeat for several quests. `journal`
// (comma list) is the name the host quest log knows the quest by; a row without it falls back to `quest`.
inline int parse(const std::string &text, Table &out)
{
    int n = 0;
    size_t i = 0;
    bool first = true;
    while (i < text.size())
    {
        size_t e = text.find('\n', i);
        if (e == std::string::npos)
            e = text.size();
        std::string ln = text.substr(i, e - i);
        i = e + 1;
        if (!ln.empty() && ln.back() == '\r')
            ln.pop_back();
        if (first)
        {
            first = false;
            continue;
        }
        std::vector<std::string> f;
        size_t a = 0;
        while (true)
        {
            size_t t = ln.find('\t', a);
            f.push_back(ln.substr(a, t == std::string::npos ? std::string::npos : t - a));
            if (t == std::string::npos)
                break;
            a = t + 1;
        }
        if (f.size() < 5)
            continue;
        const std::string g = qobj::guid_norm(f[0]);
        if (g.empty() || f[1].empty())
            continue;
        Speaker &s = out[g];
        const std::string &jr = f.size() > 6 && !f[6].empty() ? f[6] : f[1];
        for (size_t b = 0; b <= jr.size();)
        {
            size_t c = jr.find(',', b);
            if (c == std::string::npos)
                c = jr.size();
            if (c > b)
            {
                const std::string q = jr.substr(b, c - b);
                if (std::find(s.quests.begin(), s.quests.end(), q) == s.quests.end())
                    s.quests.push_back(q);
            }
            b = c + 1;
        }
        s.trader = s.trader || f[2] == "1";
        s.x = std::atof(f[3].c_str());
        s.y = std::atof(f[4].c_str());
        if (f.size() > 5 && !f[5].empty())
            s.obj = f[5];
        ++n;
    }
    return n;
}

struct Cfg
{
    bool on = true;
    double radiusCm = 1500;
    double overrideS = 10;
    double maxS = 30;
};

// What the host just pressed the talk key on.
struct Target
{
    std::string key;     // speaker identity (guid), empty when the actor is not a mission speaker
    bool trader = false; // vendors are never held
    bool active = false; // one of the speaker's quests is still running
};

// A connected player other than the host. `eligible` = in the world, alive and not downed.
struct PeerIn
{
    int pid = -1;
    bool eligible = false;
    double distCm = 0;
};

struct Waiter
{
    int pid = -1;
    double distCm = 0;
};

inline constexpr double kGrantS = 60; // a released hold lets the same speaker through for this long
inline constexpr double kPressDebounce = 0.15;
inline constexpr double kHoldLogGap = 2.0;

struct State
{
    bool holding = false;
    std::string key;
    double since = 0;
    double lastPress = -1e9;
    double lastLog = -1e9;
    std::vector<int> heldPids;
    std::string grantKey;
    double grantUntil = -1e9;
};

struct Out
{
    bool block = false;
    bool hold = false;             // a hold began on this call
    bool logHold = false;          // the blocked press should be logged
    const char *release = nullptr; // why a hold ended on this call (near, override, timeout, peer_gone, retarget)
    std::vector<Waiter> waiting;   // away peers right now (hold only)
};

inline std::vector<Waiter> far_peers(const Cfg &c, std::span<const PeerIn> peers)
{
    std::vector<Waiter> w;
    for (const PeerIn &p : peers)
        if (p.eligible && p.distCm > c.radiusCm)
            w.push_back({p.pid, p.distCm});
    return w;
}

inline void drop(State &st)
{
    st.holding = false;
    st.key.clear();
    st.heldPids.clear();
}

inline void grant(State &st, double now)
{
    st.grantKey = st.key;
    st.grantUntil = now + kGrantS;
}

// Why a hold with nobody left to wait for ended: someone came near, or everyone it waited on left (disconnected,
// loading, dead or downed).
inline const char *clear_reason(const State &st, std::span<const PeerIn> peers)
{
    for (int pid : st.heldPids)
        for (const PeerIn &p : peers)
            if (p.pid == pid && p.eligible)
                return "near";
    return "peer_gone";
}

inline void track(State &st, const std::vector<Waiter> &away)
{
    for (const Waiter &w : away)
    {
        bool known = false;
        for (int p : st.heldPids)
            known = known || p == w.pid;
        if (!known)
            st.heldPids.push_back(w.pid);
    }
}

// The host pressed the talk key. `target.key` empty means the actor is not a mission speaker.
inline Out press(const Cfg &c, State &st, double now, const Target &t, std::span<const PeerIn> peers)
{
    Out o;
    const bool gated = c.on && !t.key.empty() && !t.trader && t.active;
    if (!gated)
    {
        if (st.holding)
        {
            o.release = "retarget";
            drop(st);
        }
        return o;
    }
    if (st.holding && st.key == t.key && now - st.lastPress < kPressDebounce)
    {
        st.lastPress = now;
        o.block = true;
        o.waiting = far_peers(c, peers);
        return o;
    }
    st.lastPress = now;
    if (st.grantKey == t.key && now < st.grantUntil)
    {
        if (st.holding)
            drop(st);
        return o;
    }
    std::vector<Waiter> away = far_peers(c, peers);
    if (away.empty())
    {
        if (st.holding)
        {
            o.release = clear_reason(st, peers);
            drop(st);
        }
        return o;
    }
    if (st.holding && st.key != t.key)
    {
        o.release = "retarget";
        drop(st);
    }
    if (!st.holding)
    {
        st.holding = true;
        st.key = t.key;
        st.since = now;
        st.heldPids.clear();
        track(st, away);
        st.lastLog = now;
        o.block = true;
        o.hold = true;
        o.logHold = true;
        o.waiting = std::move(away);
        return o;
    }
    const double held = now - st.since;
    if (held >= c.maxS)
    {
        o.release = "timeout";
        grant(st, now);
        drop(st);
        return o;
    }
    if (held >= c.overrideS)
    {
        o.release = "override";
        grant(st, now);
        drop(st);
        return o;
    }
    track(st, away);
    o.block = true;
    o.logHold = now - st.lastLog >= kHoldLogGap;
    if (o.logHold)
        st.lastLog = now;
    o.waiting = std::move(away);
    return o;
}

// Periodic upkeep while a hold is active: ends it when nobody is left to wait for or `maxS` has passed, and reports
// who is still waited on so the toast can update.
inline Out tick(const Cfg &c, State &st, double now, std::span<const PeerIn> peers)
{
    Out o;
    if (!st.holding)
        return o;
    if (!c.on)
    {
        o.release = "disabled";
        drop(st);
        return o;
    }
    std::vector<Waiter> away = far_peers(c, peers);
    if (away.empty())
    {
        o.release = clear_reason(st, peers);
        drop(st);
        return o;
    }
    if (now - st.since >= c.maxS)
    {
        o.release = "timeout";
        grant(st, now);
        drop(st);
        return o;
    }
    track(st, away);
    o.block = true;
    o.waiting = std::move(away);
    return o;
}

// The conversation started some other way (scene, cutscene, dialogue view): the hold has nothing left to guard.
inline const char *scene_started(State &st)
{
    if (!st.holding)
        return nullptr;
    drop(st);
    return "scene";
}

// Texts for the toast, already localized: `wait` carries {name} and {d}, `autoIn` carries {s}.
struct ToastText
{
    std::string wait, overrideHint, autoIn;
};

struct NamedWaiter
{
    std::string name;
    double distCm = 0;
};

inline std::string meters(double distCm)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.0f", distCm / 100.0);
    return b;
}

// One line per waiting player, the override hint once `overrideS` has passed, and the seconds left of the wait.
inline std::string compose_toast(const Cfg &c, const ToastText &tx, std::span<const NamedWaiter> waiters, double held)
{
    if (waiters.empty())
        return {};
    std::string out;
    for (const NamedWaiter &w : waiters)
    {
        if (!out.empty())
            out += '\n';
        out += nola_text::fmt(tx.wait, {{"name", w.name}, {"d", meters(w.distCm)}});
    }
    if (held >= c.overrideS)
        out += '\n' + tx.overrideHint;
    const double left = c.maxS - held;
    if (left > 0)
    {
        char b[32];
        std::snprintf(b, sizeof b, "%.0f", std::ceil(left));
        out += '\n' + nola_text::fmt(tx.autoIn, {{"s", b}});
    }
    return out;
}

// The toast widget is only touched when the wanted text changes.
struct ToastState
{
    std::string shown;
};
enum class ToastAct
{
    none,
    set,
    clear
};

inline ToastAct toast_step(ToastState &ts, const std::string &want)
{
    if (want.empty())
    {
        if (ts.shown.empty())
            return ToastAct::none;
        ts.shown.clear();
        return ToastAct::clear;
    }
    if (want == ts.shown)
        return ToastAct::none;
    ts.shown = want;
    return ToastAct::set;
}
} // namespace gather
