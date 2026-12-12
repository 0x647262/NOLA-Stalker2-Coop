#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "s2m_text.h"
#include "s2r_net.h"

namespace nola
{
enum class Mode : uint8_t
{
    none = 0,
    host = 1,
    join = 2
};

inline const char *mode_name(Mode m)
{
    return m == Mode::host ? "host" : m == Mode::join ? "join" : "none";
}

inline std::vector<std::string> peers(const std::string &s)
{
    std::vector<std::string> r;
    std::string cur;
    auto flush = [&] {
        if (!cur.empty())
        {
            bool seen = false;
            for (auto &x : r)
                seen = seen || x == cur;
            if (!seen)
                r.push_back(cur);
        }
        cur.clear();
    };
    for (char c : s)
    {
        if (c == ',' || c == ';' || c == ' ' || c == '\t')
            flush();
        else
            cur += c;
    }
    flush();
    return r;
}

inline size_t peer_pick(size_t n, size_t cur, double now, double started, double last_rx, double wait)
{
    if (n < 2)
        return 0;
    cur %= n;
    if (now - started < wait)
        return cur;
    if (last_rx >= started && now - last_rx < wait)
        return cur;
    return (cur + 1) % n;
}

struct Entry
{
    std::string cls, sid;
};

struct Plan
{
    int at = -1;
    int tmpl = -1;
};

inline Plan plan(const std::vector<Entry> &es, int which)
{
    Plan p;
    if ((which != 1 && which != 2) || es.empty())
        return p;
    int n = (int)es.size();
    int c = -1;
    for (int i = 0; i < n; ++i)
        if (es[(size_t)i].cls == "LoadLastSaveAction")
        {
            c = i;
            break;
        }
    p.at = c >= 0 ? c + 1 : 0;
    p.tmpl = p.at < n ? p.at : n - 1;
    return p;
}

inline std::vector<int> shown(bool both, bool host, bool client, bool hostDefault = false)
{
    if (both)
    {
        if (hostDefault)
            return {2};
        return {1, 2};
    }
    if (host)
        return {1};
    if (client)
        return {2};
    return {};
}

struct Step
{
    bool end_first = false;
    bool disarm = false;
    bool arm_host = false;
    bool join = false;
};

inline Step click(Mode cur, int which)
{
    Step s;
    if (which == 1)
    {
        if (cur == Mode::host)
            s.disarm = true;
        else
        {
            s.end_first = cur == Mode::join;
            s.arm_host = true;
        }
    }
    else if (which == 2)
    {
        if (cur == Mode::join)
            s.disarm = true;
        else
        {
            s.end_first = cur == Mode::host;
            s.join = true;
        }
    }
    return s;
}

struct Toggle
{
    bool pending = false;
    bool accept() const
    {
        return !pending;
    }
    void begin()
    {
        pending = true;
    }
    void done()
    {
        pending = false;
    }
};

// Generation guard for the menu "settle" chain (wait for the save store, wait out the menu animation,
// then run a continuation). A chain that carries a continuation is a user chain: it owns the click
// toggle and supersedes every older chain. A refresh-only chain (no continuation) never supersedes,
// never touches the toggle, and is not started while a user chain is live.
struct SettleChain
{
    int cur = 1;
    bool userLive = false;

    // Returns the generation to carry through the chain, or 0 when a refresh-only chain is redundant.
    int start(bool user)
    {
        if (user)
        {
            userLive = true;
            return ++cur;
        }
        return userLive ? 0 : cur;
    }
    // Something other than a chain (a park, a world change) took over the menu.
    void supersede()
    {
        ++cur;
        userLive = false;
    }
    // May stage of chain `gen` run? A superseded chain stops silently and releases nothing. A current chain
    // whose menu is gone stops too (its continuation never runs); a user chain also frees the toggle it owns.
    bool proceed(int gen, bool user, bool menuGone, Toggle &toggle)
    {
        if (gen != cur)
            return false;
        if (!menuGone)
            return true;
        if (user)
        {
            userLive = false;
            toggle.done();
        }
        return false;
    }
    // The user chain `gen` reached its continuation: it frees the toggle and ends. False when superseded.
    bool complete(int gen, Toggle &toggle)
    {
        if (gen != cur)
            return false;
        userLive = false;
        toggle.done();
        return true;
    }
};

struct RefreshGate
{
    int waits = 0;
    static constexpr int kMax = 20;
    bool allow(bool animating)
    {
        if (animating && ++waits < kMax)
            return false;
        waits = 0;
        return true;
    }
};

inline const char *role_of(Mode m)
{
    return m == Mode::host ? "host" : m == Mode::join ? "client" : "";
}

inline std::string fmt(const std::string &t, const std::string &name, int n, int max, const std::string &why = {})
{
    const std::pair<const char *, std::string> keys[] = {
        {"{name}", name}, {"{n}", std::to_string(n)}, {"{max}", std::to_string(max)}, {"{why}", why}};
    std::string o;
    size_t i = 0;
    while (i < t.size())
    {
        bool hit = false;
        for (auto &[k, v] : keys)
        {
            size_t kl = std::char_traits<char>::length(k);
            if (t.compare(i, kl, k) == 0)
            {
                o += v;
                i += kl;
                hit = true;
                break;
            }
        }
        if (!hit)
            o += t[i++];
    }
    return o;
}

enum class Why : uint8_t
{
    ok = 0,
    none,
    full
};

struct Pick
{
    int i = -1;
    Why why = Why::none;
};

inline Pick choose(const std::vector<s2r::disc::Host> &v, const std::vector<std::string> &pref)
{
    Pick p;
    if (v.empty())
        return p;
    p.i = s2r::disc::pick(v, pref);
    p.why = p.i < 0 ? Why::full : Why::ok;
    return p;
}
// A local leave (PeerMirror::on_local_end: left && local) is not the Host leaving; only a remote left counts.
inline bool host_lost(bool x0Active, bool peerLeft, bool peerLocal, bool steamHostLeft)
{
    return !x0Active || (peerLeft && !peerLocal) || steamHostLeft;
}
} // namespace nola
