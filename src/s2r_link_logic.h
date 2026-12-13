#pragma once
// Pure helpers for the host/client link identity: the ids two peers exchange in T_HELLO, the per-client join
// counter the host keeps, and the `session.link` / `session.hot` log lines. No engine, socket or wire types so the
// offline net and session suites can use them.
//
//   proc   one game process, stable across hot reloads of the DLL (process id + creation time)
//   log    the id in that process's nola-<epoch>-<id>.log file name
//   gen    hot-reload generation (the T_HELLO "epoch")
//   build  wire fingerprint (the T_HELLO "wire")
//   world  host save id prefix, kh the host's loaded timeline
//   join_n / rejoin   host-side count of joins by one client process, and whether it joined before

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace s2r::link
{

// Ids go into log lines and the wire: keep letters, digits and `._-`, drop the rest.
inline std::string clean_id(std::string_view s, size_t cap = 40)
{
    std::string o;
    for (char ch : s)
    {
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '.' ||
                        ch == '_' || ch == '-';
        if (ok && o.size() < cap)
            o.push_back(ch);
    }
    return o;
}

// Process id and creation time (unix seconds) as lowercase hex, e.g. `1a2c.69a1b2c3`.
inline std::string proc_id(uint32_t pid, int64_t created_unix)
{
    static const char *hex = "0123456789abcdef";
    auto h = [](uint64_t v) {
        std::string r;
        do
        {
            r.insert(r.begin(), hex[v & 15]);
            v >>= 4;
        } while (v);
        return r;
    };
    return h(pid) + "." + h(created_unix > 0 ? static_cast<uint64_t>(created_unix) : 0);
}

// One side's identity as told on the wire. Empty / unset means the peer did not say (an older build).
struct Ident
{
    std::string proc, log, build, world;
    std::optional<int64_t> gen, up_s, kh;
    bool operator==(const Ident &) const = default;
};

// This process: ids derive only from the process itself (process id, creation time, log file id), never from the DLL
// image, so a hot-reloaded DLL builds the same proc and log. The caller adds `gen` and `build`.
inline Ident self_ident(uint32_t pid, int64_t created_unix, std::string_view log, int64_t now_unix,
                        std::string_view world, int kh)
{
    Ident id;
    id.proc = proc_id(pid, created_unix);
    id.log = clean_id(log);
    if (created_unix > 0 && now_unix >= created_unix)
        id.up_s = now_unix - created_unix;
    id.world = clean_id(world, 8);
    if (kh >= 0)
        id.kh = kh;
    return id;
}

// Host's count of joins by one client process.
struct JoinStamp
{
    std::optional<int64_t> n, rejoin;
    bool operator==(const JoinStamp &) const = default;
};

struct PeerLink
{
    Ident id;
    JoinStamp join;
    bool operator==(const PeerLink &) const = default;
    // A later hello fills what it carries and keeps what an earlier one told (the join count only rides the reply).
    // A different process id is a different peer: nothing carries over.
    void merge(const PeerLink &o)
    {
        if (!o.id.proc.empty() && !id.proc.empty() && o.id.proc != id.proc)
            *this = PeerLink{};
        auto s = [](std::string &d, const std::string &v) {
            if (!v.empty())
                d = v;
        };
        auto n = [](std::optional<int64_t> &d, const std::optional<int64_t> &v) {
            if (v)
                d = v;
        };
        s(id.proc, o.id.proc);
        s(id.log, o.id.log);
        s(id.build, o.id.build);
        s(id.world, o.id.world);
        n(id.gen, o.id.gen);
        n(id.up_s, o.id.up_s);
        n(id.kh, o.id.kh);
        n(join.n, o.join.n);
        n(join.rejoin, o.join.rejoin);
    }
};

// Joins per client process. A hello from a process that is not live counts a new join; repeats of the hello while it
// is live (retransmits, a client hot reload) do not. `leave` marks it gone. The counts survive a host hot reload
// through serialize/load (every entry comes back not live, so the client's re-handshake counts as one more join).
class JoinLedger
{
  public:
    static constexpr size_t kMax = 16;

    JoinStamp join(const std::string &proc, bool *counted = nullptr)
    {
        if (counted)
            *counted = false;
        if (proc.empty())
            return {};
        auto it = m_.find(proc);
        if (it == m_.end())
        {
            if (m_.size() >= kMax)
                evict();
            it = m_.emplace(proc, Entry{}).first;
        }
        if (!it->second.live)
        {
            it->second.live = true;
            ++it->second.n;
            if (counted)
                *counted = true;
        }
        return {it->second.n, it->second.n > 1 ? 1 : 0};
    }

    void leave(const std::string &proc)
    {
        auto it = m_.find(proc);
        if (it != m_.end())
            it->second.live = false;
    }

    // `proc:n,proc:n`
    std::string serialize() const
    {
        std::string o;
        for (const auto &kv : m_)
        {
            if (!o.empty())
                o.push_back(',');
            o += kv.first + ":" + std::to_string(kv.second.n);
        }
        return o;
    }

    void load(std::string_view s)
    {
        m_.clear();
        size_t p = 0;
        while (p < s.size() && m_.size() < kMax)
        {
            size_t e = s.find(',', p);
            std::string_view item = s.substr(p, e == std::string_view::npos ? std::string_view::npos : e - p);
            p = e == std::string_view::npos ? s.size() : e + 1;
            const size_t c = item.rfind(':');
            if (c == std::string_view::npos || c == 0 || c + 1 >= item.size() || c + 1 + 9 < item.size())
                continue;
            int64_t n = 0;
            bool ok = true;
            for (char ch : item.substr(c + 1))
            {
                if (ch < '0' || ch > '9')
                {
                    ok = false;
                    break;
                }
                n = n * 10 + (ch - '0');
            }
            const std::string key = clean_id(item.substr(0, c));
            if (ok && n > 0 && !key.empty())
                m_[key].n = n;
        }
    }

  private:
    struct Entry
    {
        int64_t n = 0;
        bool live = false;
    };
    void evict()
    {
        for (auto it = m_.begin(); it != m_.end(); ++it)
            if (!it->second.live)
            {
                m_.erase(it);
                return;
            }
        m_.erase(m_.begin());
    }
    std::map<std::string, Entry> m_;
};

inline std::string dash(const std::string &s)
{
    return s.empty() ? std::string("-") : s;
}

inline std::string dash(const std::optional<int64_t> &v)
{
    return v ? std::to_string(*v) : std::string("-");
}

// Host: `peer` is the client on `peer_pid`, world/kh are the host's own. Client: `peer` is the host, world/kh are the
// host's as it said them. Fields the peer did not send log as `-`.
inline std::string link_line(bool host, const Ident &self, int peer_pid, const PeerLink &peer)
{
    std::string o = "session.link role=" + std::string(host ? "host" : "client") + " self_proc=" + dash(self.proc) +
                    " self_log=" + dash(self.log) + " self_gen=" + dash(self.gen);
    if (host)
    {
        o += " peer=" + std::to_string(peer_pid) + " peer_proc=" + dash(peer.id.proc) +
             " peer_log=" + dash(peer.id.log) + " peer_gen=" + dash(peer.id.gen) +
             " peer_build=" + dash(peer.id.build) + " join_n=" + dash(peer.join.n) +
             " rejoin=" + dash(peer.join.rejoin) + " world=" + dash(self.world) + " kh=" + dash(self.kh);
    }
    else
    {
        o += " host_proc=" + dash(peer.id.proc) + " host_log=" + dash(peer.id.log) + " host_gen=" + dash(peer.id.gen) +
             " host_build=" + dash(peer.id.build) + " host_up_s=" + dash(peer.id.up_s) +
             " world=" + dash(peer.id.world) + " kh=" + dash(peer.id.kh) + " join_n=" + dash(peer.join.n) +
             " rejoin=" + dash(peer.join.rejoin);
    }
    return o;
}

inline std::string hot_line(int64_t gen, const std::string &proc)
{
    return "session.hot gen=" + std::to_string(gen) + " proc=" + dash(proc);
}

} // namespace s2r::link
