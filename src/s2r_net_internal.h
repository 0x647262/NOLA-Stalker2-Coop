#pragma once

// Internal surface shared by the split relay (s2r_net_relay.cpp), hub (s2r_net_hub.cpp) and
// bridge (s2r_net_bridge.cpp) translation units. Declares the relay-level helpers that live
// in one TU but are used by another, the inline wire-fragmentation templates, and the
// hub/peer routing types (also used by the fuzz/net harnesses).

#include "s2r_sock.h"
#include "s2r_net.h"
#include "s2r_budget_logic.h"
#include "nola_diag.h"
#include "nola_fmt.h"
#include "nola_strmap.h"
#include "nola_utf.h"
#include "nola_x1.h"
#include "nola_zlib.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <queue>
#include <random>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <cstddef>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace s2r
{
// Relay-level helpers defined in s2r_net_relay.cpp and used from every split TU.
double p1_now();
using nola::fmt;
using nola::lf_q;

namespace fs
{
bool read(const std::wstring &path, std::string &out);
bool write(const std::wstring &path, std::string_view data);
bool append(const std::wstring &path, std::string_view data);
bool replace(const std::wstring &from, const std::wstring &to);
bool stat(const std::wstring &path, int64_t &mtime, uint64_t &size);
std::string text_mode(std::string_view s);
std::string universal_newlines(std::string_view s);
} // namespace fs

std::string py_strip(const std::string &s);
bool read_text_strip(const std::wstring &path, std::string &out, bool &decode_error);
bool ascii_digits(const std::string &s);
bool py_int(const js::V &v, int64_t &out);

namespace proto
{
extern std::atomic<uint64_t> g_zInBytes;
extern std::atomic<uint64_t> g_zOutBytes;
extern std::atomic<uint64_t> g_zUs;

const js::V &get_or_null(const js::V &o, std::string_view k);
const js::V &get_or_zero(const js::V &o, std::string_view k);
bool is_hex_tok(std::string_view s);
std::string lower_ascii(std::string_view s);
bool is_hex32(std::string_view s);
std::string sx_pkg_key(const std::string &wid, const std::string &base_hguid);
std::string build_sx_req_line(const std::string &wid, const js::V &obj);
bool pkg_id_of(const std::string &b, std::string &id);

Sender::Err split_budget(Sender &snd, std::string_view txt, double now, const std::vector<const AppCache *> &hv,
                         std::vector<std::string> &common, std::vector<std::string> &hdrs, std::string &msg,
                         int &dropped, bool utf8_checked = false, const std::vector<bool> *no_budget = nullptr,
                         const std::vector<bool> *bin_views = nullptr,
                         std::vector<std::pair<std::string, std::string>> *nn_nl_out = nullptr, bool netbin_cap = false,
                         const std::vector<std::string> *x1_append = nullptr,
                         const std::vector<bool> *lane_views = nullptr,
                         const std::unordered_map<std::string, uint8_t> *tag_lanes = nullptr,
                         std::vector<std::vector<std::pair<std::string, std::string>>> *p1_tags_out = nullptr,
                         std::vector<std::vector<std::pair<std::string, std::string>>> *p2_tags_out = nullptr,
                         const std::vector<std::pair<uint32_t, uint32_t>> *ack_seqs = nullptr,
                         bool *p0_only_out = nullptr);

template <class EmitWire>
inline bool send_maybe_frag(const std::string &dg, bool peer_frag, uint32_t &msg_seq, uint64_t *frag_tx_msg,
                            uint64_t *frag_tx_dg, EmitWire &&emit_wire)
{
    if (peer_frag && dg.size() > MTU_SAFE)
    {
        std::vector<std::string> frags;
        uint32_t id = ++msg_seq;
        if (frag_split(dg, id, frags))
        {
            bool all_ok = true;
            for (const auto &f : frags)
                if (!emit_wire(f))
                    all_ok = false;
            if (frag_tx_msg)
                ++(*frag_tx_msg);
            if (frag_tx_dg)
                *frag_tx_dg += frags.size();
            return all_ok;
        }
    }
    return emit_wire(dg);
}
} // namespace proto

namespace
{
using js::V;

std::string addr_key(const sockaddr_in &a)
{
    char b[INET_ADDRSTRLEN] = {0};
    inet_ntop(AF_INET, &a.sin_addr, b, sizeof b);
    return std::string(b) + ":" + std::to_string((int)ntohs(a.sin_port));
}

V num_or(const V &h, const char *k, int64_t d)
{
    const V *v = h.get(k);
    return v ? *v : V::Int(d);
}

bool hdr_has_frag(const V &h)
{
    const V *v = h.get("frag");
    int64_t fv = 0;
    return v && py_int(*v, fv) && fv >= 1;
}

bool hdr_netbin_val(const V &h, bool /*def*/)
{
    const V *v = h.get("frag");
    int64_t fv = 0;
    return v && py_int(*v, fv) && fv >= 2;
}

bool hdr_bundle_val(const V &h)
{
    const V *v = h.get("frag");
    int64_t fv = 0;
    return v && py_int(*v, fv) && fv >= 3;
}

bool hdr_lanes_val(const V &h)
{
    const V *v = h.get("frag");
    int64_t fv = 0;
    return v && py_int(*v, fv) && fv >= 4;
}

bool is_loopback_addr(const sockaddr_in &a)
{
    return (ntohl(a.sin_addr.s_addr) >> 24) == 127u;
}

inline bool accept_1v1_peer_src(const sockaddr_in &from, const sockaddr_in &peer, bool peer_ok)
{
    if (!peer_ok || from.sin_addr.s_addr != peer.sin_addr.s_addr)
        return false;
    if (is_loopback_addr(peer) && from.sin_port != peer.sin_port)
        return false;
    return true;
}

inline double net_loop_wait_ms(double deadline, double now, bool rx_capped)
{
    return rx_capped ? 0.0 : (deadline - now) * 1000.0;
}

inline PoseStamp extract_pose_stamp(const js::V &obj, int pid, double at_s)
{
    PoseStamp ps;
    ps.at_s = at_s;
    ps.pid = pid;
    if (obj.t != js::V::object)
        return ps;
    if (const js::V *v = obj.get("f"); v && v->is_num())
        ps.f = (int64_t)v->num();
    if (const js::V *v = obj.get("t"); v && v->is_num())
        ps.t = v->num();
    const js::V *vx = obj.get("x");
    const js::V *vy = obj.get("y");
    const js::V *vz = obj.get("z");
    if (vx && vy && vz && vx->is_num() && vy->is_num() && vz->is_num())
    {
        ps.x = vx->num();
        ps.y = vy->num();
        ps.z = vz->num();
        ps.has_pos = true;
    }
    if (const js::V *v = obj.get("vx"); v && v->is_num())
        ps.vx = v->num();
    if (const js::V *v = obj.get("vy"); v && v->is_num())
        ps.vy = v->num();
    if (const js::V *v = obj.get("yaw"); v && v->is_num())
        ps.yaw = (float)v->num();
    if (const js::V *v = obj.get("pt"); v && v->is_num())
        ps.pt = (float)v->num();
    if (const js::V *sv = obj.get("sid"); sv && sv->t == js::V::string && !sv->s.empty())
        ps.sid_hash = sid_hash_xxh64(sv->s);
    return ps;
}

#ifndef S2X_RELEASE
struct WanSimQueue
{
    static constexpr size_t kMaxHeld = 4096;
    struct HeldDg
    {
        double release_at = 0.0;
        uint64_t seq = 0;
        sockaddr_in from{};
        std::string data;
    };
    struct HeldCmp
    {
        bool operator()(const HeldDg &a, const HeldDg &b) const
        {
            if (a.release_at != b.release_at)
                return a.release_at > b.release_at;
            return a.seq > b.seq;
        }
    };
    std::priority_queue<HeldDg, std::vector<HeldDg>, HeldCmp> pq;
    uint64_t next_seq = 0;
    double last_release_at = -1e9;

    bool empty() const
    {
        return pq.empty();
    }
    size_t size() const
    {
        return pq.size();
    }
    double next_at() const
    {
        return pq.top().release_at;
    }
    void clear()
    {
        while (!pq.empty())
            pq.pop();
        last_release_at = -1e9;
    }
    bool push(double now, double delay_s, double jitter_s, bool reorder, double u01, const sockaddr_in &from,
              std::string_view data)
    {
        if (pq.size() >= kMaxHeld)
            return false;
        double d = std::max(0.0, delay_s) + std::max(0.0, jitter_s) * std::clamp(u01, 0.0, 1.0);
        double rel = now + d;
        if (!reorder && rel < last_release_at)
            rel = last_release_at;
        if (rel > last_release_at)
            last_release_at = rel;
        HeldDg h;
        h.release_at = rel;
        h.seq = ++next_seq;
        h.from = from;
        h.data.assign(data.data(), data.size());
        pq.push(std::move(h));
        return true;
    }
    bool pop_due(double now, HeldDg &out)
    {
        if (pq.empty() || pq.top().release_at > now)
            return false;
        out = pq.top();
        pq.pop();
        return true;
    }
};
#endif

// A peer on a private or link-local address has no routed hop between the two
// ends, so link speed rather than measured path latency bounds a save transfer.
// Proxied peers and public addresses keep the WAN pacing.
bool direct_lan_addr(const sockaddr_in &a)
{
    const uint32_t v = ntohl(a.sin_addr.s_addr);
    return (v >> 24) == 127 || (v >> 24) == 10 || (v >> 20) == 0xAC1 || (v >> 16) == 0xC0A8 || (v >> 16) == 0xA9FE;
}

std::string pack_ping_ts(double now, bool in_world)
{
    V o = V::Object();
    o.set("ts", V::Real(now * 1000.0));
    o.set("iw", V::Int(in_world ? 1 : 0));
    return proto::pack(proto::T_PING, o);
}

// A ping or pong carries the sender's iw flag, so a loading peer reaches the host without a gameplay header.
template <class ReplyFn>
void handle_ping_pkt(std::string_view pkt, double now, proto::LinkMetrics &metrics, proto::Assembler &asmb,
                     bool in_world, ReplyFn &&reply)
{
    uint8_t pt = 0;
    V po;
    std::string perr;
    if (proto::unpack(pkt, pt, po, perr) != proto::Unpack::ok || po.t != V::object)
        return;
    asmb.apply_iw(po.get("iw"));
    if (const V *tsv = po.get("ts"); tsv && tsv->is_num())
    {
        const V *pv = po.get("pong");
        if (pv && pv->is_num() && pv->num() != 0.0)
        {
            metrics.record_rtt_sample(now * 1000.0 - tsv->num());
        }
        else
        {
            V ro = V::Object();
            ro.set("ts", *tsv);
            ro.set("pong", V::Int(1));
            ro.set("iw", V::Int(in_world ? 1 : 0));
            reply(proto::pack(proto::T_PING, ro));
        }
    }
}

bool hdr_pos(const V *h, double &x, double &y, double &z)
{
    if (!h)
        return false;
    const V *vx = h->get("x");
    const V *vy = h->get("y");
    const V *vz = h->get("z");
    if (!vx || !vy || !vz || !vx->is_num() || !vy->is_num() || !vz->is_num())
        return false;
    x = vx->num();
    y = vy->num();
    z = vz->num();
    return true;
}

std::string roster_json(const Roster &r)
{
    V o = V::Object();
    o.set("hub", V::Int(r.hub ? 1 : 0));
    o.set("full", V::Int(r.full ? 1 : 0));
    o.set("you", V::Int(r.you));
    o.set("max", V::Int(r.max));
    o.set("seq", V::Int((int64_t)r.seq));
    V ps = V::Arr();
    for (auto &e : r.peers)
    {
        V q = V::Object();
        q.set("pid", V::Int(e.pid));
        q.set("sid", V::Str(e.sid));
        q.set("st", V::Str(e.st));
        q.set("addr", V::Str(e.addr));
        ps.a.push_back(std::move(q));
    }
    o.set("peers", std::move(ps));
    if (!r.world.empty())
        o.set("w", V::Str(r.world));
    return js::dumps(o, false);
}

struct TxConnStats
{
    uint64_t &n;
    uint64_t &max;
    uint64_t &big;
    uint64_t *dg_n;
    uint64_t *dg_max;
};

template <class SendFn>
bool tx_wire_account(const std::string &dg, int view, bool peer_frag, Stats &st, uint64_t &tot_sent,
                     const TxConnStats *conn, SendFn &&do_send)
{
    if (nola::diag::enabled() && dg.size() > proto::MTU_SAFE)
    {
        const uint8_t dt = dg.size() > 3 && dg[0] == 'S' && dg[1] == '2' ? (uint8_t)dg[3] : 255;
        nola::diag::note("P1|net|oversize", "over_mtu_safe", p1_now(), [&] {
            return "net.oversize view=" + std::to_string(view) + " type=" + std::to_string((int)dt) +
                   " bytes=" + std::to_string(dg.size()) + " mtu=" + std::to_string(proto::MTU_SAFE) +
                   " peer_frag=" + std::to_string((int)peer_frag);
        });
    }
    if (do_send(dg))
    {
        st.sent++;
        tot_sent++;
        st.bytes += dg.size();
        st.maxlen = std::max<uint64_t>(st.maxlen, dg.size());
        if (dg.size() > proto::MTU_SAFE)
            st.big++;
        if (conn)
        {
            conn->n++;
            conn->max = std::max<uint64_t>(conn->max, dg.size());
            if (dg.size() > proto::MTU_SAFE)
                conn->big++;
        }
        uint8_t dt = dg.size() > 3 && dg[0] == 'S' && dg[1] == '2' ? (uint8_t)dg[3] : 0;
        auto bump_dt = [&](uint8_t t, size_t sz) {
            if (t < proto::DG_TYPES)
            {
                st.dg_n[t]++;
                st.dg_max[t] = std::max<uint64_t>(st.dg_max[t], sz);
                if (conn)
                {
                    conn->dg_n[t]++;
                    conn->dg_max[t] = std::max<uint64_t>(conn->dg_max[t], sz);
                }
            }
        };
        bump_dt(dt, dg.size());
        if (dt == proto::T_BUNDLE)
        {
            proto::for_each_bundle_pkt(dg, [&](std::string_view sub) {
                uint8_t styp = sub.size() > 3 && sub[0] == 'S' && sub[1] == '2' ? (uint8_t)sub[3] : 0;
                bump_dt(styp, sub.size());
            });
        }
        return true;
    }
    st.senderr++;
    return false;
}

int parse_world_state(std::string_view s)
{
    size_t c = s.find(',');
    if (c == std::string_view::npos || c == 0 || c + 2 != s.size())
        return 0;
    for (size_t i = 0; i < c; ++i)
        if (s[i] < '0' || s[i] > '9')
            return 0;
    int v = s[c + 1] - '0';
    return (v >= 1 && v <= 3) ? v : 0;
}

struct HelloMsg
{
    std::string wire;
    uint32_t epoch = 0;
    bool reloading = false;
    int chk = 1;
    int ok = -1;
    link::PeerLink link; // keys an older peer does not send stay empty
};

// Extra keys are additive: parse_hello of an older build ignores them, and a hello without them leaves `link` empty.
// `join` rides only the host's ok=1 reply.
std::string pack_hello(const Config &cfg, bool reloading, int ok = -1, const link::JoinStamp *join = nullptr)
{
    V o = V::Object();
    o.set("wire", V::Str(cfg.wire_ver));
    o.set("epoch", V::Int(static_cast<int64_t>(cfg.hot_epoch)));
    o.set("reloading", V::Int(reloading ? 1 : 0));
    o.set("chk", V::Int(cfg.wire_chk));
    if (ok >= 0)
        o.set("ok", V::Int(ok));
    if (cfg.link_self)
    {
        const link::Ident id = cfg.link_self();
        if (!id.proc.empty())
            o.set("proc", V::Str(id.proc));
        if (!id.log.empty())
            o.set("log", V::Str(id.log));
        if (!id.world.empty())
            o.set("world", V::Str(id.world));
        if (id.kh)
            o.set("kh", V::Int(*id.kh));
        if (id.up_s)
            o.set("up", V::Int(*id.up_s));
    }
    if (join && join->n)
        o.set("jn", V::Int(*join->n));
    if (join && join->rejoin)
        o.set("rj", V::Int(*join->rejoin));
    return proto::pack(proto::T_HELLO, o);
}

bool parse_hello(std::string_view dg, HelloMsg &out)
{
    uint8_t typ = 0;
    V obj;
    std::string err;
    if (proto::unpack(dg, typ, obj, err) != proto::Unpack::ok || typ != proto::T_HELLO || obj.t != V::object)
        return false;
    if (const V *w = obj.get("wire"); w && w->t == V::string)
        out.wire = w->s.substr(0, 64);
    int64_t ep = 0, rel = 0, chk = 1, ok = -1;
    if (const V *v = obj.get("epoch"))
        py_int(*v, ep);
    if (const V *v = obj.get("reloading"))
        py_int(*v, rel);
    if (const V *v = obj.get("chk"))
        py_int(*v, chk);
    if (const V *v = obj.get("ok"))
        py_int(*v, ok);
    out.epoch = ep > 0 ? static_cast<uint32_t>(ep) : 0;
    out.reloading = rel != 0;
    out.chk = static_cast<int>(chk);
    out.ok = static_cast<int>(ok);
    link::PeerLink pl;
    if (!out.wire.empty())
        pl.id.build = link::clean_id(out.wire, 64);
    if (obj.get("epoch"))
        pl.id.gen = out.epoch;
    auto str = [&](const char *k) {
        const V *v = obj.get(k);
        return v && v->t == V::string ? link::clean_id(v->s) : std::string();
    };
    auto num = [&](const char *k) {
        std::optional<int64_t> r;
        int64_t x = 0;
        if (const V *v = obj.get(k); v && py_int(*v, x) && x >= 0)
            r = x;
        return r;
    };
    pl.id.proc = str("proc");
    pl.id.log = str("log");
    pl.id.world = str("world");
    pl.id.kh = num("kh");
    pl.id.up_s = num("up");
    pl.join.n = num("jn");
    pl.join.rejoin = num("rj");
    out.link = std::move(pl);
    return true;
}

struct WireGate
{
    static constexpr double kRetryWindowS = 120.0;
    static constexpr double kRetryGapS = 3.0;
    bool hello_ok = false;
    bool had_verified = false;
    bool mismatch = false;
    bool retrying = false;
    double retry_t0 = -1.0;
    double last_hello_tx = -1e9;
    double last_seen = -1e9;
    std::string peer_wire;
    uint32_t peer_epoch = 0;
    bool peer_reloading = false;
    link::PeerLink peer_link;

    static inline bool active_required(const Config &cfg)
    {
        return cfg.wire_chk != 0 && !cfg.wire_ver.empty();
    }

    bool allow_data(const Config &cfg) const
    {
        return !active_required(cfg) || hello_ok;
    }

    bool on_hello(const Config &cfg, const HelloMsg &hm, bool in_active_session, bool hot_retry_flag, double now)
    {
        last_seen = now;
        peer_wire = hm.wire;
        peer_epoch = hm.epoch;
        peer_reloading = hm.reloading;
        peer_link.merge(hm.link);
        if (!active_required(cfg) || (!hm.wire.empty() && hm.wire == cfg.wire_ver))
        {
            hello_ok = true;
            had_verified = true;
            mismatch = false;
            retrying = false;
            retry_t0 = -1.0;
            return true;
        }
        hello_ok = false;
        const bool can_retry =
            in_active_session || hot_retry_flag || cfg.hot_epoch > 0 || hm.epoch > 0 || hm.reloading || had_verified;
        if (can_retry)
        {
            if (!retrying)
            {
                retrying = true;
                retry_t0 = now;
            }
            if (now - retry_t0 >= kRetryWindowS)
            {
                retrying = false;
                mismatch = true;
            }
            else
            {
                mismatch = false;
            }
        }
        else
        {
            retrying = false;
            mismatch = true;
        }
        return false;
    }

    void tick(double now)
    {
        if (retrying && retry_t0 >= 0.0 && now - retry_t0 >= kRetryWindowS)
        {
            retrying = false;
            mismatch = true;
        }
    }
};

// True when a relayed x1 carries a tag that belongs on the fast lane. The world prefix before the first tag is
// steady-state data and does not count. Reads frames with the lane splitter's end rule.
inline bool x1_has_urgent_tag(std::string_view relayed, const std::unordered_map<std::string, uint8_t> *tag_lanes)
{
    return proto::x1_has_lane0_frame(relayed, tag_lanes);
}

// Byte budget for fast-lane T_PEER frames from one source to one recipient. The fast lane drains ahead of everything
// and spends the recipient's tokens, so it needs a ceiling or a burst of urgent relays would starve the other lanes.
struct PeerP0Cap
{
    static constexpr double kWindowS = 1.0;
    static constexpr size_t kBytesPerWindow = 8 * 1024;
    double win_at = -1e9;
    size_t used = 0;
    bool take(double now, size_t n)
    {
        if (now - win_at >= kWindowS || now < win_at)
        {
            win_at = now;
            used = 0;
        }
        if (used + n > kBytesPerWindow)
            return false;
        used += n;
        return true;
    }
};

// Lane choice for the T_PEER frames of one source toward one recipient. A frame goes to the fast lane only when it is
// urgent, the source has budget, and no earlier frame of that source still waits in the recipient's P1 queue: the fast
// lane drains first, so promoting past a queued frame would deliver the older one late and the receiver would drop it
// as stale.
struct PeerLane
{
    PeerP0Cap cap;
    int64_t p1_ord = -1; // all-time P1 position of the newest frame of this source queued there

    uint8_t pick(bool urgent, const bin::LaneScheduler &q, double now, size_t bytes)
    {
        const int64_t consumed = (int64_t)(q.stats.p1_tx + q.stats.p1_drop);
        const bool older_queued = p1_ord >= 0 && q.queued(bin::kLaneP1) > 0 && consumed <= p1_ord;
        if (urgent && !older_queued && cap.take(now, bytes))
            return bin::kLaneP0;
        p1_ord = consumed + (int64_t)q.queued(bin::kLaneP1);
        return bin::kLaneP1;
    }
};

struct Hub
{
    struct Conn
    {
        bool used = false;
        bool up = false;
        bool dirty = false;
        double npc_render_at = -1.0;
        int pid = 0;
        sockaddr_in addr{};
        std::string akey, sid, last_sid, want_id;
        proto::Assembler asmb;
        double last_rx = -1, silent_at = 0, want_at = -1e9, sx_until = 0;
        double peer_at_to[proto::MAXV] = {-1e9, -1e9, -1e9, -1e9};
        uint64_t peer_n_to[proto::MAXV] = {};
        PeerLane peer_lane_from[proto::MAXV];
        // Empties the P1/P2 queues. The queue position each source's newest P1 frame held goes with it.
        void reset_lanes()
        {
            lanes.reset();
            for (PeerLane &l : peer_lane_from)
                l.p1_ord = -1;
        }
        uint64_t rx = 0;
        uint64_t tx_n = 0, tx_max = 0, tx_big = 0, rx_max = 0;
        uint64_t dg_n[proto::DG_TYPES] = {}, dg_max[proto::DG_TYPES] = {};
        size_t hdr_over = 0;
        bool peer_frag = (proto::PROTO >= 2);
        bool peer_netbin = false;
        bool peer_bundle = false;
        bool peer_lanes = false;
        proto::FragRing frag_rx;
        uint32_t frag_seq = 0;
        uint64_t frag_tx_msg = 0, frag_tx_dg = 0, frag_rx_ok = 0, frag_rx_drop = 0;
        nola::StrMap<double> fwd;
        bin::RecipientEncoder bin_enc;
        bin::LaneScheduler lanes;
        proto::LaneDeltaTx lane_tx[2];
        proto::LinkMetrics metrics;
        proto::SxSendCursor sx_cursor;
        proto::SxAimd sx_aimd;
        double sx_win_at = -1e9;
        double last_str_req_at = -1e9;
    };
    struct PreFrag
    {
        proto::FragRing ring;
        double last_at = 0;
    };
    struct Pkg
    {
        std::shared_ptr<const std::string> data;
        uint32_t crc = 0;
        double used = 0;
    };

    const Config &cfg;
    int max = 1;
    std::function<bool(const std::string &, const sockaddr_in &)> send;
    std::function<void(const std::string &)> say;
    std::function<void(const char *, const std::string &)> warn;
    std::function<void(int, const std::string &, bool)> view_bye;
    std::function<void(const Roster &)> publish;
    std::function<void(int, const PoseStamp &)> push_pose;
    std::vector<Conn> c;
    nola::StrMap<int> by_addr;
    nola::StrMap<PreFrag> pre_frag;
    nola::StrMap<double> refused;
    proto::RetiredSidRing retired_sids_;
    std::string nonce;
    std::string sid;
    bool roster_dirty = true;
    std::string world;
    double roster_at = -1e9, pkg_at = -1e9;
    uint64_t roster_seq = 0;
    struct SxReq
    {
        std::string id;
        std::string key; // wid plus the client's cache hash; the bare wid when the client has no cache
        std::string line;
    };
    std::map<std::string, Pkg> pkgs;
    std::map<std::string, Pkg> ram_pkgs;
    proto::SaveXfer::BuildPkgFn ram_builder;
    std::deque<SxReq> q;
    bool pkg_has = false;
    int64_t pkg_mtime = 0;
    uint64_t pkg_size = 0;
    proto::SxStats sxs;
    uint64_t peer_tx = 0, roster_tx = 0, full_tx = 0, app_fwd = 0, byes_rx = 0;
    uint64_t pre_frag_rx_ok = 0, pre_frag_rx_drop = 0;
    bin::StrInterner bin_str;
    bin::SharedSnapCache shared_snap;
    std::unordered_map<int32_t, std::string> look_cache;
    std::string bin_sid;
    bool was_netbin = false;
    bool hot_retry_on = false;
    double ping_at = -1e9;
    // Host gameplay state for pings and headers; unset in tests, where every peer counts as in-world.
    const std::atomic<bool> *iw_flag = nullptr;
    bool local_iw() const
    {
        return iw_flag == nullptr || iw_flag->load(std::memory_order_acquire);
    }
    std::map<std::string, WireGate> gates;
    double expired_mismatch_at = -1e9;
    std::string expired_wire_peer;

    explicit Hub(const Config &k)
        : cfg(k), max(std::clamp(k.maxclients, 1, proto::MAXV)), c((size_t)std::clamp(k.maxclients, 1, proto::MAXV))
    {
        joins.load(k.joins_seed);
    }

    // Joins per client process. A client counts when its hello is accepted or its slot is admitted, and stops
    // counting once its slot is dropped; repeats while it counts leave the number alone.
    link::JoinLedger joins;
    link::JoinStamp note_join(WireGate &wg)
    {
        bool counted = false;
        const link::JoinStamp s = joins.join(wg.peer_link.id.proc, &counted);
        wg.peer_link.join = s;
        if (counted && cfg.joins_save)
            cfg.joins_save(joins.serialize());
        return s;
    }
    void note_leave(const std::string &ak)
    {
        auto g = gates.find(ak);
        if (g != gates.end())
            joins.leave(g->second.peer_link.id.proc);
    }

    int count() const
    {
        int n = 0;
        for (auto &k : c)
            n += k.used ? 1 : 0;
        return n;
    }

    std::wstring p(const wchar_t *name) const
    {
        std::wstring d = cfg.dir;
        if (!d.empty() && d.back() != L'\\' && d.back() != L'/')
            d.push_back(L'\\');
        return d + name;
    }

    int free_slot(const std::string &peer_sid) const
    {
        if (!peer_sid.empty())
            for (int i = 0; i < max; ++i)
                if (!c[(size_t)i].used && c[(size_t)i].last_sid == peer_sid)
                    return i;
        for (int i = 0; i < max; ++i)
            if (!c[(size_t)i].used)
                return i;
        return -1;
    }

    // Clears everything the other connections keep per source or recipient slot `i`, so a peer that takes the slot next
    // starts from scratch. Conn::peer_at_to, peer_n_to and peer_lane_from are the only such tables.
    void forget_slot(int i)
    {
        for (Conn &m : c)
        {
            m.peer_at_to[i] = -1e9;
            m.peer_n_to[i] = 0;
            m.peer_lane_from[i] = PeerLane{};
        }
    }

    void admit(int i, const sockaddr_in &from, const std::string &ak, const std::string &peer_sid, double now)
    {
        Conn &k = c[(size_t)i];
        std::string keep = k.last_sid;
        k = Conn{};
        k.last_sid = keep;
        k.used = true;
        k.up = true;
        k.pid = i + 1;
        k.addr = from;
        k.akey = ak;
        k.sid = peer_sid;
        k.last_rx = now;
        if (auto g = gates.find(ak); g != gates.end() && g->second.hello_ok)
            note_join(g->second);
        k.peer_netbin = false;
        k.peer_bundle = false;
        k.peer_lanes = false;
        k.bin_enc.reset(bin_str.epoch());
        k.reset_lanes();
        k.lanes.token_bucket = true;
        k.lane_tx[0].lane = 1;
        k.lane_tx[0].reset();
        k.lane_tx[1].lane = 2;
        k.lane_tx[1].reset();
        k.metrics.reset();
        k.metrics.proxy_active = cfg.proxy_active;
        k.metrics.is_loopback = is_loopback_addr(from);
        k.metrics.lan_addr = direct_lan_addr(from);
        k.sx_cursor.reset();
        forget_slot(i);
        by_addr[ak] = i;
        refused.erase(ak);
        roster_dirty = true;
        k.metrics.ping_sent_initial = true;
        k.metrics.last_ping_at = now;
        send(pack_ping_ts(now, local_iw()), from);
        say(fmt("net.hub act=admit pid=%d addr=%s sid=%s players=%d max=%d", k.pid, ak.c_str(),
                peer_sid.empty() ? "-" : peer_sid.c_str(), count(), max));
    }

    void drop(int i, const std::string &why)
    {
        Conn &k = c[(size_t)i];
        by_addr.erase(k.akey);
        std::string ls = k.sid.empty() ? k.last_sid : k.sid;
        int pid = k.pid;
        std::string ak = k.akey, peer_sid = k.sid;
        note_leave(ak);
        k = Conn{};
        k.last_sid = ls;
        forget_slot(i);
        roster_dirty = true;
        say(fmt("net.hub act=drop why=%s pid=%d sid=%s addr=%s players=%d max=%d", lf_q(why).c_str(), pid,
                peer_sid.empty() ? "-" : peer_sid.c_str(), ak.c_str(), count(), max));
    }

    void refuse(const sockaddr_in &from, const std::string &ak, double now)
    {
        auto it = refused.find(ak);
        if (it != refused.end() && now - it->second < 1.0)
            return;
        if (it == refused.end())
            say(fmt("net.hub act=refuse why=full addr=%s max=%d", ak.c_str(), max));
        refused[ak] = now;
        V o = V::Object();
        o.set("max", V::Int(max));
        if (send(proto::pack(proto::T_FULL, o), from))
            ++full_tx;
    }

    void rx(std::string_view data, const sockaddr_in &from, double now, Stats &st, uint64_t &tot_recv)
    {
        std::string ak = addr_key(from);
        auto it = by_addr.find(ak);
        int i = it == by_addr.end() ? -1 : it->second;
        std::string reasm;
        bool from_frag = false;
        size_t wire_sz = data.size();
        if (proto::is_frag(data))
        {
            proto::FragRing *ring = nullptr;
            if (i >= 0)
            {
                ring = &c[(size_t)i].frag_rx;
            }
            else
            {
                auto pfi = pre_frag.find(ak);
                if (pfi == pre_frag.end())
                {
                    for (auto pe = pre_frag.begin(); pe != pre_frag.end();)
                    {
                        uint64_t d0 = pe->second.ring.rx_drop;
                        pe->second.ring.evict_expired(now);
                        uint64_t dd = pe->second.ring.rx_drop - d0;
                        pre_frag_rx_drop += dd;
                        st.frag_rx_drop += dd;
                        if (now - pe->second.last_at > 1.0)
                        {
                            uint64_t di = pe->second.ring.clear_incomplete();
                            pre_frag_rx_drop += di;
                            st.frag_rx_drop += di;
                            pe = pre_frag.erase(pe);
                        }
                        else
                            ++pe;
                    }
                    if (pre_frag.size() >= 4)
                    {
                        auto oldest = pre_frag.begin();
                        for (auto pe = pre_frag.begin(); pe != pre_frag.end(); ++pe)
                            if (pe->second.last_at < oldest->second.last_at)
                                oldest = pe;
                        uint64_t di = oldest->second.ring.clear_incomplete();
                        pre_frag_rx_drop += di;
                        st.frag_rx_drop += di;
                        pre_frag.erase(oldest);
                    }
                    pfi = pre_frag.emplace(ak, PreFrag{}).first;
                }
                pfi->second.last_at = now;
                ring = &pfi->second.ring;
            }
            uint64_t ok0 = ring->rx_ok, drop0 = ring->rx_drop;
            int rc = ring->feed(data, now, reasm);
            uint64_t d_ok = ring->rx_ok - ok0;
            uint64_t d_drop = ring->rx_drop - drop0;
            st.frag_rx_ok += d_ok;
            st.frag_rx_drop += d_drop;
            if (i >= 0)
            {
                c[(size_t)i].frag_rx_ok += d_ok;
                c[(size_t)i].frag_rx_drop += d_drop;
            }
            else
            {
                pre_frag_rx_ok += d_ok;
                pre_frag_rx_drop += d_drop;
            }
            if (rc < 0)
            {
                st.badpeer++;
                warn("peer", "net.frag err=corrupt_frag");
                return;
            }
            if (rc == 0)
            {
                if (i >= 0)
                    c[(size_t)i].last_rx = now;
                return;
            }
            if (proto::is_frag(reasm))
            {
                st.badpeer++;
                warn("peer", "net.frag err=nested_frag");
                return;
            }
            if (i >= 0)
            {
                Conn &kc = c[(size_t)i];
                kc.peer_frag = true;
                kc.last_rx = now;
                kc.rx_max = std::max<uint64_t>(kc.rx_max, wire_sz);
            }
            data = reasm;
            from_frag = true;
        }
        if (proto::is_bundle(data))
        {
            const size_t outer_sz = from_frag ? wire_sz : data.size();
            if (!proto::for_each_bundle_pkt(data, [&](std::string_view sub) {
                    rx_pkt(sub, from, ak, i, from_frag, outer_sz, now, st, tot_recv);
                }))
            {
                st.badpeer++;
                warn("peer", "net.err act=corrupt err=corrupt_bundle");
            }
            return;
        }
        rx_pkt(data, from, ak, i, from_frag, wire_sz, now, st, tot_recv);
    }

    void rx_pkt(std::string_view data, const sockaddr_in &from, const std::string &ak, int &i, bool from_frag,
                size_t wire_sz, double now, Stats &st, uint64_t &tot_recv)
    {
        bool s2 = data.size() >= 4 && data[0] == 'S' && data[1] == '2' && (uint8_t)data[2] == proto::PROTO;
        uint8_t typ = s2 ? (uint8_t)data[3] : 0;
        if (s2 && typ == proto::T_BYE)
        {
            if (i < 0)
                return;
            uint8_t bt = 0;
            V bo;
            std::string berr, bsid;
            if (proto::unpack(data, bt, bo, berr) == proto::Unpack::ok && bo.t == V::object)
                if (const V *v = bo.get("sid"))
                    bsid = js::py_str(*v);
            // Retire only the sender slot's own sid so a spoofed T_BYE payload cannot retire another peer.
            if (!c[(size_t)i].sid.empty())
                retired_sids_.retire(c[(size_t)i].sid, now);
            ++byes_rx;
            view_bye(i, bsid, true);
            drop(i, "bye");
            i = -1;
            return;
        }
        if (!s2)
        {
            uint8_t t = 0;
            V o;
            std::string err;
            proto::unpack(data, t, o, err);
            st.badpeer++;
            warn("peer", "net.err act=unpack err=" + lf_q(err));
            return;
        }
        if (typ == proto::T_HELLO)
        {
            HelloMsg hm;
            if (!parse_hello(data, hm))
            {
                st.badpeer++;
                warn("peer", "net.err act=hello_corrupt");
                return;
            }
            WireGate &wg = gates[ak];
            const bool in_sess = (i >= 0) || wg.had_verified || hot_retry_on;
            const bool prev_ok = wg.hello_ok;
            const bool prev_retry = wg.retrying;
            const bool prev_mis = wg.mismatch;
            const uint32_t prev_epoch = wg.peer_epoch;
            const std::string prev_proc = wg.peer_link.id.proc;
            const bool ok = wg.on_hello(cfg, hm, in_sess, hot_retry_on, now);
            if (!prev_proc.empty() && wg.peer_link.id.proc != prev_proc)
                joins.leave(prev_proc); // another process took over this address: the old one is gone
            if (!ok)
            {
                if (wg.retrying && !prev_retry)
                    say(fmt("net.wire act=retry addr=%s local=%s peer=%s epoch=%u", ak.c_str(), cfg.wire_ver.c_str(),
                            hm.wire.empty() ? "-" : hm.wire.c_str(), hm.epoch));
                else if (wg.mismatch && !prev_mis)
                {
                    say(fmt("net.wire act=reject addr=%s local=%s peer=%s why=%s", ak.c_str(), cfg.wire_ver.c_str(),
                            hm.wire.empty() ? "-" : hm.wire.c_str(), in_sess ? "retry_expired" : "cold_mismatch"));
                    if (in_sess)
                    {
                        expired_mismatch_at = now;
                        expired_wire_peer = hm.wire;
                    }
                }
                const bool peer_changed = hm.epoch != prev_epoch || hm.reloading;
                if ((wg.retrying && !prev_retry) || peer_changed ||
                    now - wg.last_hello_tx >= (wg.retrying ? WireGate::kRetryGapS : 0.5))
                {
                    wg.last_hello_tx = now;
                    send(pack_hello(cfg, false, 0), from);
                }
                if (wg.mismatch && i >= 0)
                {
                    view_bye(i, c[(size_t)i].sid, false);
                    drop(i, "wire_mismatch");
                    i = -1;
                }
                return;
            }
            const link::JoinStamp stamp = note_join(wg);
            if (!prev_ok || prev_retry || (hm.ok != 1 && now - wg.last_hello_tx >= 0.5))
            {
                wg.last_hello_tx = now;
                send(pack_hello(cfg, false, 1, &stamp), from);
            }
            if (i >= 0)
            {
                Conn &kc = c[(size_t)i];
                kc.last_rx = now;
                if (!kc.metrics.ping_sent_initial)
                {
                    kc.metrics.ping_sent_initial = true;
                    kc.metrics.last_ping_at = now;
                    send(pack_ping_ts(now, local_iw()), from);
                }
            }
            return;
        }
        if (WireGate::active_required(cfg))
        {
            auto git = gates.find(ak);
            if (git == gates.end() || !git->second.allow_data(cfg))
            {
                if (typ == proto::T_HDR || typ == proto::T_SXW)
                {
                    WireGate &wg = gates[ak];
                    wg.last_seen = now;
                    if (now - wg.last_hello_tx >= 1.0)
                    {
                        wg.last_hello_tx = now;
                        send(pack_hello(cfg, false, 0), from);
                    }
                    return;
                }
                if (i < 0)
                    return;
            }
        }
        if (i < 0)
        {
            if (typ == proto::T_HDR)
            {
                uint8_t t2 = 0;
                V obj;
                std::string err;
                if (proto::unpack(data, t2, obj, err) != proto::Unpack::ok || obj.t != V::object)
                {
                    st.badpeer++;
                    warn("peer", "net.err act=hdr_corrupt err=" + lf_q(err));
                    return;
                }
                const V *sv = obj.get("sid");
                if (!sv || sv->t != V::string || sv->s.empty() || sv->s.size() > proto::kMaxSidLen)
                {
                    st.badpeer++;
                    warn("peer", "net.err act=hdr_corrupt err=invalid_sid");
                    return;
                }
                if (retired_sids_.is_retired(sv->s, now))
                    return;
                std::string peer_sid = sv->s;
                for (int j = 0; j < max; ++j)
                {
                    Conn &o = c[(size_t)j];
                    if (!o.used || o.sid.empty() || o.sid != peer_sid)
                        continue;
                    say(fmt("net.hub act=move pid=%d from=%s to=%s sid=%s", o.pid, o.akey.c_str(), ak.c_str(),
                            peer_sid.c_str()));
                    by_addr.erase(o.akey);
                    o.addr = from;
                    o.akey = ak;
                    o.metrics.is_loopback = is_loopback_addr(from);
                    o.metrics.lan_addr = direct_lan_addr(from);
                    by_addr[ak] = j;
                    refused.erase(ak);
                    roster_dirty = true;
                    i = j;
                    break;
                }
                if (i < 0)
                {
                    int j = free_slot(peer_sid);
                    if (j < 0)
                    {
                        refuse(from, ak, now);
                        return;
                    }
                    admit(j, from, ak, peer_sid, now);
                    i = j;
                }
                if (hdr_has_frag(obj))
                    c[(size_t)i].peer_frag = true;
                c[(size_t)i].peer_bundle = hdr_bundle_val(obj);
                c[(size_t)i].peer_lanes = hdr_lanes_val(obj);
            }
            else if (typ == proto::T_SXW)
            {
                int j = free_slot("");
                if (j < 0)
                {
                    refuse(from, ak, now);
                    return;
                }
                admit(j, from, ak, "", now);
                i = j;
            }
            else
                return;
        }
        Conn &k = c[(size_t)i];
        k.last_rx = now;
        ++k.rx;
        if (from_frag)
        {
            k.peer_frag = true;
            k.rx_max = std::max<uint64_t>(k.rx_max, wire_sz);
            auto pfi = pre_frag.find(ak);
            if (pfi != pre_frag.end())
            {
                uint64_t di = pfi->second.ring.clear_incomplete();
                pre_frag_rx_drop += di;
                st.frag_rx_drop += di;
                pre_frag.erase(pfi);
            }
        }
        else
            k.rx_max = std::max<uint64_t>(k.rx_max, wire_sz);
        if (!k.up)
        {
            k.up = true;
            roster_dirty = true;
            say(fmt("net.hub act=back pid=%d silent_s=%.0f", k.pid, now - k.silent_at));
        }
        if (typ == proto::T_SXW)
        {
            try
            {
                want(k, data, now);
            }
            catch (const std::exception &ex)
            {
                warn("sx", "net.err act=sx err=" + lf_q(ex.what()));
            }
            return;
        }
        if (typ == proto::T_PING)
        {
            handle_ping_pkt(data, now, k.metrics, k.asmb, local_iw(),
                            [&](const std::string &rdg) { send(rdg, k.addr); });
            return;
        }
        if (typ == proto::T_SXI || typ == proto::T_SXC || typ == proto::T_PEER || typ == proto::T_ROSTER ||
            typ == proto::T_FULL)
            return;
        if (typ == proto::T_STR && bin::is_str_request(data))
        {
            if (was_netbin && k.peer_netbin && k.bin_enc.str_peer.on_request(data))
            {
                std::vector<std::string> p0, p1;
                k.bin_enc.str_peer.flush_defs(bin_str, p0, p1, proto::MTU_SAFE);
                for (auto &d : p0)
                    k.lanes.push(bin::kLaneP0, std::move(d));
                for (auto &d : p1)
                    k.lanes.push(bin::kLaneP1, std::move(d));
                TxConnStats kst{k.tx_n, k.tx_max, k.tx_big, k.dg_n, k.dg_max};
                uint64_t dummy_tot = 0;
                auto tx_wire = [&](const std::string &wdg) -> bool {
                    return tx_wire_account(wdg, i, k.peer_frag, st, dummy_tot, &kst,
                                           [&](const std::string &dg) { return send(dg, k.addr); });
                };
                proto::drain_lanes_bundled(
                    k.lanes, now, k.lanes.default_tick_budget, k.peer_bundle, [&](const std::string &dg) {
                        proto::send_maybe_frag(dg, k.peer_frag, k.frag_seq, &k.frag_tx_msg, &k.frag_tx_dg, tx_wire);
                    });
            }
            return;
        }
        static constexpr double kNpcCoalesceS = 0.003;
        std::string msg;
        uint64_t h0 = k.asmb.hdr_n;
        uint8_t ftyp = 0;
        auto e = k.asmb.feed(data, now, msg, &ftyp, &retired_sids_);
        if (e == proto::Assembler::Err::none)
        {
            st.recv++;
            tot_recv++;
            if (ftyp == proto::T_NPC || (ftyp == proto::T_NPCB && bin::npcb_lane(data) != bin::kLaneP0))
            {
                if (!k.dirty && k.npc_render_at < 0.0)
                    k.npc_render_at = now + kNpcCoalesceS;
            }
            else if (ftyp == proto::T_STR)
            {
                if (k.asmb.bin_dec_dirty())
                {
                    k.dirty = true;
                    k.npc_render_at = -1.0;
                }
            }
            else
            {
                k.dirty = true;
                k.npc_render_at = -1.0;
            }
            if (k.asmb.hdr_n != h0)
                if (const V *h = k.asmb.hdr())
                {
                    if (push_pose)
                        push_pose(i, extract_pose_stamp(*h, k.pid, p1_now()));
                    if (hdr_has_frag(*h))
                        k.peer_frag = true;
                    const bool new_pnb = hdr_netbin_val(*h, k.peer_netbin);
                    if (new_pnb != k.peer_netbin)
                    {
                        k.peer_netbin = new_pnb;
                        k.reset_lanes();
                        if (new_pnb)
                            k.bin_enc.reset(bin_str.epoch());
                    }
                    k.peer_bundle = hdr_bundle_val(*h);
                    const bool new_pl = hdr_lanes_val(*h);
                    if (new_pl != k.peer_lanes)
                    {
                        k.peer_lanes = new_pl;
                        k.lane_tx[0].reset();
                        k.lane_tx[1].reset();
                    }
                    if (const V *v = h->get("ap1"))
                    {
                        int64_t av = 0;
                        if (py_int(*v, av) && av > 0)
                            k.lane_tx[0].on_ack((uint32_t)av);
                    }
                    if (const V *v = h->get("ap2"))
                    {
                        int64_t av = 0;
                        if (py_int(*v, av) && av > 0)
                            k.lane_tx[1].on_ack((uint32_t)av);
                    }
                    std::string peer_sid = js::py_str(proto::get_or_null(*h, "sid"));
                    if (peer_sid != k.sid)
                    {
                        if (!k.sid.empty())
                        {
                            say(fmt("net.hub act=new_sid pid=%d sid=%s prev_sid=%s", k.pid, peer_sid.c_str(),
                                    k.sid.c_str()));
                            k.bin_enc.reset(bin_str.epoch());
                            k.reset_lanes();
                            k.lane_tx[0].reset();
                            k.lane_tx[1].reset();
                            k.sx_cursor.reset();
                        }
                        k.sid = peer_sid;
                        roster_dirty = true;
                    }
                }
        }
        else if (e == proto::Assembler::Err::proto)
        {
            st.badpeer++;
            warn("peer", "net.err act=proto err=" + lf_q(msg));
        }
        else
        {
            st.badpeer++;
            warn("peer", "net.err act=corrupt err=" + lf_q(msg));
        }
    }

    // Active WAN peers that share the SX uplink: this one plus any other WAN peer that transferred recently.
    int active_wan_peers(const Conn &target, double now) const
    {
        int active_wan = 0;
        for (const auto &k : c)
        {
            if (!k.used)
                continue;
            if (!k.metrics.is_lan() && (&k == &target || k.sx_cursor.recently_active(now)))
                ++active_wan;
        }
        return std::max(1, active_wan);
    }

    double wan_pool_rate_for(const Conn &target, double now) const
    {
        if (target.metrics.is_lan())
            return proto::sx_pace(target.metrics, cfg.sx_wan_kbps).rate_bps;
        const int wan_kbps = std::clamp(cfg.sx_wan_kbps, 8, 100000);
        double r = (static_cast<double>(wan_kbps) * 1024.0) / static_cast<double>(active_wan_peers(target, now));
        if (target.metrics.is_degraded())
            r *= 0.5;
        return std::max(4096.0, r);
    }

    void want(Conn &k, std::string_view data, double now)
    {
        if (!k.metrics.ping_sent_initial)
        {
            k.metrics.ping_sent_initial = true;
            k.metrics.last_ping_at = now;
            send(pack_ping_ts(now, local_iw()), k.addr);
        }
        uint8_t t2 = 0;
        V obj;
        std::string err;
        if (proto::unpack(data, t2, obj, err) != proto::Unpack::ok)
            throw std::runtime_error(err);
        if (obj.t != V::object)
            throw std::runtime_error("AttributeError('not an object')");
        const V *idv = obj.get("id");
        std::string wid = idv ? js::py_str(*idv) : std::string();
        if (!ascii_digits(wid))
            return;
        k.want_id = wid;
        k.want_at = now;
        sockaddr_in to = k.addr;
        auto snd = [&](const std::string &d) -> bool { return send(d, to); };
        const int ws = parse_world_state(world);
        if (!world.empty() && (ws == 1 || ws == 2))
        {
            V o = V::Object();
            o.set("id", V::Str(wid));
            o.set("st", V::Str("wait"));
            snd(proto::pack(proto::T_SXI, o));
            return;
        }
        std::string base_hguid;
        if (const V *bhv = obj.get("base_hguid"); bhv && bhv->t == V::string && proto::is_hex32(bhv->s))
            base_hguid = bhv->s;
        const std::string key = proto::sx_pkg_key(wid, base_hguid);
        const std::string client_hash = proto::sx_client_hash(obj);
        const std::string hkey = proto::sx_hit_key(wid, client_hash);
        auto rpi = hkey.empty() ? ram_pkgs.end() : ram_pkgs.find(hkey);
        if (rpi == ram_pkgs.end())
            rpi = ram_pkgs.find(key);
        if (rpi == ram_pkgs.end() && ram_builder)
        {
            std::string rbuf;
            if (ram_builder(wid, base_hguid, rbuf))
            {
                put_ram_pkg(wid, std::move(rbuf), base_hguid, now);
                rpi = ram_pkgs.find(key);
            }
            else if (rbuf == "WAIT")
            {
                V o = V::Object();
                o.set("id", V::Str(wid));
                o.set("st", V::Str("wait"));
                snd(proto::pack(proto::T_SXI, o));
                return;
            }
        }
        if (rpi == ram_pkgs.end() && !base_hguid.empty())
            rpi = ram_pkgs.find(wid);
        if (rpi != ram_pkgs.end() && rpi->second.data)
        {
            rpi->second.used = now;
            const int64_t alloc_bps = (int64_t)std::llround(wan_pool_rate_for(k, now));
            k.sx_cursor.enqueue(wid, rpi->second.data, rpi->second.crc, obj, now, alloc_bps, snd);
            return;
        }
        pkg_scan(now);
        auto it = hkey.empty() ? pkgs.end() : pkgs.find(hkey);
        if (it == pkgs.end())
            it = pkgs.find(wid);
        if (it != pkgs.end() && it->second.data)
        {
            it->second.used = now;
            const int64_t alloc_bps = (int64_t)std::llround(wan_pool_rate_for(k, now));
            k.sx_cursor.enqueue(wid, it->second.data, it->second.crc, obj, now, alloc_bps, snd);
            return;
        }
        std::string req_line = proto::build_sx_req_line(wid, obj);
        const std::string qkey = hkey.empty() ? wid : hkey;
        auto qi = std::find_if(q.begin(), q.end(), [&](const SxReq &r) { return r.key == qkey; });
        if (qi == q.end())
        {
            q.push_back(SxReq{wid, qkey, std::move(req_line)});
            sxs.req++;
            say(fmt("net.sx act=hub_ask pid=%d req=%s queue=%d", k.pid, wid.c_str(), (int)q.size()));
        }
        else if (qi->line.size() == wid.size() && req_line.size() > wid.size())
        {
            qi->line = std::move(req_line);
        }
        pkg_next(now);
        V o = V::Object();
        o.set("id", V::Str(wid));
        o.set("st", V::Str("wait"));
        snd(proto::pack(proto::T_SXI, o));
    }

    void put_ram_pkg(const std::string &wid, std::string data, const std::string &base_hguid = {}, double now = 0.0)
    {
        const std::string bh = proto::is_hex32(base_hguid) ? std::string(base_hguid) : std::string();
        std::string hit_hash;
        const std::string key =
            proto::sx_pkg_hit_hash(data, hit_hash) ? proto::sx_hit_key(wid, hit_hash) : proto::sx_pkg_key(wid, bh);
        Pkg &g = ram_pkgs[key];
        g.crc = z::crc32(data);
        g.data = std::make_shared<const std::string>(std::move(data));
        g.used = now;
        const size_t lim = (size_t)std::max(4, max * 4 + 4);
        while (ram_pkgs.size() > lim)
        {
            auto old = ram_pkgs.begin();
            for (auto j = ram_pkgs.begin(); j != ram_pkgs.end(); ++j)
                if (j->second.used < old->second.used)
                    old = j;
            ram_pkgs.erase(old);
        }
    }

    void pkg_scan(double now)
    {
        int64_t mt = 0;
        uint64_t sz = 0;
        if (!fs::stat(p(L"sx_out.pkg"), mt, sz))
        {
            pkg_has = false;
            return;
        }
        if (pkg_has && mt == pkg_mtime && sz == pkg_size)
            return;
        std::string b;
        if (!fs::read(p(L"sx_out.pkg"), b) || b.size() != sz)
            return;
        pkg_has = true;
        pkg_mtime = mt;
        pkg_size = sz;
        std::string id;
        if (!proto::pkg_id_of(b, id))
            return;
        std::string hit_hash;
        const bool hit = proto::sx_pkg_hit_hash(b, hit_hash);
        const std::string key = hit ? proto::sx_hit_key(id, hit_hash) : id;
        Pkg &g = pkgs[key];
        g.crc = z::crc32(b);
        g.data = std::make_shared<const std::string>(std::move(b));
        g.used = now;
        q.erase(std::remove_if(q.begin(), q.end(), [&](const SxReq &r) { return hit ? r.key == key : r.id == id; }),
                q.end());
        int asking = 0;
        for (auto &k : c)
            if (k.used && k.want_id == id)
                ++asking;
        say(fmt("net.sx act=pkg_ready req=%s size_b=%llu asking=%d", id.c_str(),
                (unsigned long long)(g.data ? g.data->size() : 0), asking));
        while ((int)pkgs.size() > max + 1)
        {
            auto old = pkgs.begin();
            for (auto j = pkgs.begin(); j != pkgs.end(); ++j)
                if (j->second.used < old->second.used)
                    old = j;
            pkgs.erase(old);
        }
        pkg_next(now);
    }

    void pkg_next(double now)
    {
        for (auto j = q.begin(); j != q.end();)
        {
            bool live = false;
            for (auto &k : c)
                if (k.used && k.want_id == j->id && now - k.want_at < 10)
                    live = true;
            if (live)
            {
                ++j;
                continue;
            }
            say(fmt("net.sx act=queue_drop req=%s why=no_client", j->id.c_str()));
            j = q.erase(j);
        }
        if (q.empty())
        {
            std::string cur;
            bool bad = false;
            if (read_text_strip(p(L"sx_req.txt"), cur, bad) && DeleteFileW(p(L"sx_req.txt").c_str()))
                say(fmt("net.sx act=queue_empty req=%s", bad ? "?" : cur.c_str()));
            return;
        }
        const SxReq &head = q.front();
        std::string cur;
        bool bad = false;
        if (!read_text_strip(p(L"sx_req.txt"), cur, bad))
            cur.clear();
        if (bad)
            throw std::runtime_error("UnicodeDecodeError('utf-8')");
        if (cur == head.line)
            return;
        if (!fs::write(p(L"sx_req.txt.tmp"), fs::text_mode(head.line + "\n")))
            throw std::runtime_error("OSError('sx_req.txt.tmp')");
        if (!fs::replace(p(L"sx_req.txt.tmp"), p(L"sx_req.txt")))
            throw std::runtime_error("PermissionError('sx_req.txt')");
        say(fmt("net.sx act=queue_head req=%s waiting=%d", head.id.c_str(), (int)q.size()));
    }

    void sync_netbin(bool netbin_on)
    {
        if (netbin_on != was_netbin)
        {
            was_netbin = netbin_on;
            if (netbin_on)
            {
                bin_str.reset();
                look_cache.clear();
                for (auto &k : c)
                    if (k.used)
                    {
                        k.bin_enc.reset(bin_str.epoch());
                        k.reset_lanes();
                        k.lane_tx[0].reset();
                        k.lane_tx[1].reset();
                    }
            }
            else
            {
                for (auto &k : c)
                    if (k.used)
                    {
                        k.reset_lanes();
                        k.lane_tx[0].reset();
                        k.lane_tx[1].reset();
                    }
            }
        }
    }

    proto::Sender::Err out(proto::Sender &snd, const std::string &txt, double now, Stats &st, uint64_t &tot_sent,
                           std::string &msg, bool netbin_on, std::string_view bin_sv = {})
    {
        auto extract_nonce = [&] {
            nola::x1::Frame hf;
            if (nola::x1::find_frame(txt, "H", nola::x1::End::any_hash, hf))
            {
                // The text is JSON, so the frame also stops at the closing quote of the "x1" string.
                std::string hp(hf.payload.substr(0, hf.payload.find('"')));
                size_t lc = hp.rfind(',');
                if (lc != std::string::npos)
                    nonce = hp.substr(lc + 1);
            }
        };
        if (count() == 0)
        {
            extract_nonce();
            size_t sp = txt.find("\"sid\"");
            if (sp != std::string::npos)
            {
                size_t i = sp + 5;
                while (i < txt.size() && (txt[i] == ' ' || txt[i] == '\t'))
                    ++i;
                if (i < txt.size() && txt[i] == ':')
                {
                    ++i;
                    while (i < txt.size() && (txt[i] == ' ' || txt[i] == '\t'))
                        ++i;
                    if (i < txt.size() && txt[i] == '"')
                    {
                        size_t b = i + 1, e = txt.find('"', b);
                        if (e != std::string::npos)
                            sid.assign(txt, b, e - b);
                    }
                }
            }
            return proto::Sender::Err::none;
        }
        sync_netbin(netbin_on);
        bin::NpcSnapshot parsed_bin;
        bool has_parsed_bin = false;
        if (!bin_sv.empty())
            has_parsed_bin = bin::deserialize_snapshot(bin_sv, parsed_bin);
        std::vector<const proto::AppCache *> hv((size_t)max, nullptr);
        std::vector<bool> no_budget((size_t)max, false);
        std::vector<bool> bin_views((size_t)max, false);
        std::vector<bool> lane_views((size_t)max, false);
        std::vector<std::pair<uint32_t, uint32_t>> ack_seqs((size_t)max, {0u, 0u});
        std::vector<std::string> x1_append((size_t)max);
        bool any_x1_append = false;
        for (int i = 0; i < max; ++i)
            if (c[(size_t)i].used)
            {
                const bool active_lanes = netbin_on && c[(size_t)i].peer_lanes;
                hv[(size_t)i] = &c[(size_t)i].asmb.apps;
                no_budget[(size_t)i] = c[(size_t)i].peer_frag && active_lanes;
                bin_views[(size_t)i] = netbin_on && c[(size_t)i].peer_netbin;
                lane_views[(size_t)i] = active_lanes;
                ack_seqs[(size_t)i] = {c[(size_t)i].asmb.rx_seq(1), c[(size_t)i].asmb.rx_seq(2)};
                if (has_parsed_bin && !bin_views[(size_t)i])
                {
                    std::string nn_l, nl_l;
                    if (bin::render_legacy_nn_nl(parsed_bin, i, nn_l, nl_l))
                    {
                        x1_append[(size_t)i] = nn_l + nl_l;
                        any_x1_append = true;
                    }
                }
            }
        std::vector<std::string> common, hdrs;
        std::vector<std::pair<std::string, std::string>> nn_nl;
        std::vector<std::vector<std::pair<std::string, std::string>>> p1_tags, p2_tags;
        bool p0_only = false;
        int dropped = 0;
        const std::string prev_sid = sid;
        auto e = proto::split_budget(snd, txt, now, hv, common, hdrs, msg, dropped, true, &no_budget, &bin_views,
                                     &nn_nl, netbin_on, any_x1_append ? &x1_append : nullptr, &lane_views,
                                     cfg.tag_lanes.empty() ? nullptr : &cfg.tag_lanes, &p1_tags, &p2_tags, &ack_seqs,
                                     &p0_only);
        if (e != proto::Sender::Err::none)
            return e;
        sid = snd.sid();
        if (!prev_sid.empty() && sid != prev_sid)
        {
            for (auto &k : c)
                if (k.used)
                {
                    k.lane_tx[0].reset();
                    k.lane_tx[1].reset();
                }
        }
        if (netbin_on && sid != bin_sid)
        {
            bin_sid = sid;
            bin_str.reset();
            look_cache.clear();
            for (auto &k : c)
                if (k.used)
                {
                    k.bin_enc.reset(bin_str.epoch());
                    k.reset_lanes();
                    k.lane_tx[0].reset();
                    k.lane_tx[1].reset();
                }
        }
        bool shared_ready = false;
        if (netbin_on && has_parsed_bin && !p0_only)
        {
            bin::update_look_cache(look_cache, parsed_bin);
            bin::prepare_shared_snap(parsed_bin, bin_str, shared_snap, &look_cache);
            shared_ready = true;
        }
        if (dropped)
        {
            st.tag_drop += (uint64_t)dropped;
            st.last_drop += (uint64_t)dropped;
        }
        extract_nonce();
        for (int i = 0; i < max; ++i)
        {
            Conn &k = c[(size_t)i];
            if (!k.used)
                continue;
            const bool active_lanes = netbin_on && k.peer_lanes;
            if (p0_only && !active_lanes)
                continue;
            const size_t hsz = hdrs[(size_t)i].size();
            if (hsz > k.hdr_over)
                k.hdr_over = hsz;
            TxConnStats kst{k.tx_n, k.tx_max, k.tx_big, k.dg_n, k.dg_max};
            auto tx_wire = [&](const std::string &dg) -> bool {
                return tx_wire_account(dg, i, k.peer_frag, st, tot_sent, &kst,
                                       [&](const std::string &wdg) { return send(wdg, k.addr); });
            };
            auto tx = [&](const std::string &dg) {
                proto::send_maybe_frag(dg, k.peer_frag, k.frag_seq, &k.frag_tx_msg, &k.frag_tx_dg, tx_wire);
            };
            const bool use_lanes = bin_views[(size_t)i] || active_lanes;
            if (p0_only)
            {
                tx(hdrs[(size_t)i]);
                continue;
            }
            if (use_lanes)
            {
                k.lanes.quality_min = k.metrics.quality_min;
                k.lanes.push(bin::kLaneP0, std::move(hdrs[(size_t)i]));
                if (active_lanes)
                {
                    std::string x1_pkt;
                    // A loading peer or a save transfer holds back lane retransmits, bootstrap tags excepted.
                    const bool pause_retx = !k.asmb.peer_in_world() || k.sx_cursor.active();
                    if ((size_t)i < p1_tags.size() &&
                        k.lane_tx[0].update_and_collect(p1_tags[(size_t)i], now, k.metrics.rtt_s(), x1_pkt, pause_retx))
                        k.lanes.push(bin::kLaneP1, std::move(x1_pkt));
                    if ((size_t)i < p2_tags.size() &&
                        k.lane_tx[1].update_and_collect(p2_tags[(size_t)i], now, k.metrics.rtt_s(), x1_pkt, pause_retx))
                        k.lanes.push(bin::kLaneP2, std::move(x1_pkt));
                }
                if (bin_views[(size_t)i])
                {
                    double rx = snd.host_x(), ry = snd.host_y(), rz = snd.host_z();
                    hdr_pos(k.asmb.hdr(), rx, ry, rz);
                    if (shared_ready)
                    {
                        std::vector<std::string> p0, p1, p2;
                        k.bin_enc.encode_shared(shared_snap, i, bin_str, rx, ry, rz, now, p0, p1, p2, proto::MTU_SAFE);
                        for (auto &d : p0)
                            k.lanes.push(bin::kLaneP0, std::move(d));
                        for (auto &d : p1)
                            k.lanes.push(bin::kLaneP1, std::move(d));
                        for (auto &d : p2)
                            k.lanes.push(bin::kLaneP2, std::move(d));
                    }
                    else if ((size_t)i < nn_nl.size() &&
                             (!nn_nl[(size_t)i].first.empty() || !nn_nl[(size_t)i].second.empty()))
                    {
                        bin::NpcSnapshot snap;
                        bin::parse_nn_nl(nn_nl[(size_t)i].first, nn_nl[(size_t)i].second, snap);
                        std::vector<std::string> p0, p1, p2;
                        k.bin_enc.encode(snap, bin_str, rx, ry, rz, now, p0, p1, p2, proto::MTU_SAFE);
                        for (auto &d : p0)
                            k.lanes.push(bin::kLaneP0, std::move(d));
                        for (auto &d : p1)
                            k.lanes.push(bin::kLaneP1, std::move(d));
                        for (auto &d : p2)
                            k.lanes.push(bin::kLaneP2, std::move(d));
                    }
                }
                for (size_t ci = 0; ci < common.size(); ++ci)
                {
                    uint8_t lane = (ci < snd.common_lanes().size()) ? snd.common_lanes()[ci] : bin::kLaneP2;
                    k.lanes.push(lane, common[ci]);
                }
                proto::drain_lanes_bundled(k.lanes, now, k.lanes.default_tick_budget, k.peer_bundle, tx);
            }
            else
            {
                tx(hdrs[(size_t)i]);
                for (auto &d : common)
                    tx(d);
            }
        }
        return e;
    }

    void fan_out(double now)
    {
        int up_n = 0;
        for (const auto &k : c)
            if (k.used && k.up)
                ++up_n;
        if (up_n < 2)
            return;
        constexpr const char *const K[] = {"f", "t", "x", "y", "z", "yaw", "pt", "vx", "vy"};
        constexpr int64_t D[] = {0, -1, 0, 0, 0, 0, 0, 0, 0};
        for (int ki = 0; ki < max; ++ki)
        {
            Conn &k = c[(size_t)ki];
            if (!k.used || !k.up)
                continue;
            const V *h = k.asmb.hdr();
            if (!h)
                continue;
            double kx = 0, ky = 0, kz = 0;
            const bool kh_ok = hdr_pos(h, kx, ky, kz);
            std::string dg;
            bool urgent = false;
            for (int ji = 0; ji < max; ++ji)
            {
                if (ji == ki)
                    continue;
                Conn &j = c[(size_t)ji];
                if (!j.used || !j.up)
                    continue;
                if (k.asmb.hdr_n == k.peer_n_to[ji])
                    continue;
                double gap = 0.0;
                if (cfg.peer_gap > 0.0)
                {
                    gap = 0.033;
                    double jx = 0, jy = 0, jz = 0;
                    if (kh_ok && hdr_pos(j.asmb.hdr(), jx, jy, jz))
                    {
                        const double dx = kx - jx, dy = ky - jy, dz = kz - jz;
                        const double d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 > 30000.0 * 30000.0)
                            gap = 0.200;
                        else if (d2 > 12000.0 * 12000.0)
                            gap = 0.066;
                    }
                }
                if (now - k.peer_at_to[ji] < gap)
                    continue;
                if (dg.empty())
                {
                    V po = V::Object();
                    po.set("pid", V::Int(k.pid));
                    po.set("sid", proto::get_or_null(*h, "sid"));
                    for (size_t f = 0; f < 9; ++f)
                        po.set(K[f], num_or(*h, K[f], D[f]));
                    const V *x1 = h->get("x1");
                    std::string relayed = x1_relay(
                        x1 && x1->t == V::string ? std::string_view(x1->s) : std::string_view(), cfg.relay_tags);
                    urgent = x1_has_urgent_tag(relayed, cfg.tag_lanes.empty() ? nullptr : &cfg.tag_lanes);
                    po.set("x1", V::Str(std::move(relayed)));
                    dg = proto::pack(proto::T_PEER, po);
                }
                if (j.peer_bundle && (was_netbin || j.peer_lanes))
                {
                    j.lanes.push(j.peer_lane_from[ki].pick(urgent, j.lanes, now, dg.size()), dg);
                    ++peer_tx;
                    k.peer_n_to[ji] = k.asmb.hdr_n;
                    k.peer_at_to[ji] = now;
                }
                else if (proto::send_maybe_frag(dg, j.peer_frag, j.frag_seq, &j.frag_tx_msg, &j.frag_tx_dg,
                                                [&](const std::string &wdg) { return send(wdg, j.addr); }))
                {
                    ++peer_tx;
                    k.peer_n_to[ji] = k.asmb.hdr_n;
                    k.peer_at_to[ji] = now;
                }
            }
        }
    }

    void forward_apps(double now)
    {
        for (auto &j : c)
        {
            if (!j.used || !j.up)
                continue;
            const V *h = j.asmb.hdr();
            const V *nd = h ? h->get("need") : nullptr;
            if (nd && nd->t == V::string && !nd->s.empty())
            {
                const std::string &ns = nd->s;
                size_t s = 0;
                int sent = 0;
                std::string sk;
                while (s <= ns.size() && sent < 16)
                {
                    size_t e = ns.find(',', s);
                    if (e == std::string::npos)
                        e = ns.size();
                    std::string_view hh(ns.data() + s, e - s);
                    s = e + 1;
                    if (hh.empty())
                        continue;
                    auto fi = j.fwd.find(hh);
                    if (fi != j.fwd.end() && now - fi->second < proto::APP_MIN_GAP)
                        continue;
                    sk.clear();
                    sk.push_back('s');
                    sk.append(hh);
                    for (auto &k : c)
                    {
                        if (&k == &j || !k.used)
                            continue;
                        auto a = k.asmb.apps.map.find(sk);
                        if (a == k.asmb.apps.map.end())
                            continue;
                        auto &packed = k.asmb.apps.packed;
                        auto pi = packed.find(sk);
                        if (pi == packed.end())
                        {
                            pi = packed.emplace(sk, proto::pack(proto::T_APP, a->second)).first;
                            if (nola::diag::enabled())
                                nola::diag::note("P1|net|appcache|miss", "miss", p1_now(), [&] {
                                    return "net.diag act=appcache_miss pid=" + std::to_string(k.pid) +
                                           " app=" + std::string(hh) + " wire_b=" + std::to_string(pi->second.size());
                                });
                        }
                        else if (nola::diag::enabled())
                            nola::diag::note("P1|net|appcache|hit", "hit", p1_now(), [&] {
                                return "net.diag act=appcache_hit pid=" + std::to_string(k.pid) +
                                       " app=" + std::string(hh) + " wire_b=" + std::to_string(pi->second.size());
                            });
                        bool fwd_ok = false;
                        if (was_netbin && j.peer_netbin)
                        {
                            const uint8_t lane = proto::app_is_ql(a->second) ? bin::kLaneP2 : bin::kLaneP1;
                            j.lanes.push(lane, pi->second);
                            fwd_ok = true;
                        }
                        else
                        {
                            fwd_ok = proto::send_maybe_frag(pi->second, j.peer_frag, j.frag_seq, &j.frag_tx_msg,
                                                            &j.frag_tx_dg,
                                                            [&](const std::string &wdg) { return send(wdg, j.addr); });
                        }
                        if (fwd_ok)
                            ++app_fwd;
                        if (fi != j.fwd.end())
                            fi->second = now;
                        else
                            j.fwd.emplace(std::string(hh), now);
                        ++sent;
                        break;
                    }
                }
            }
            for (auto it = j.fwd.begin(); it != j.fwd.end();)
            {
                if (now - it->second > 30)
                    it = j.fwd.erase(it);
                else
                    ++it;
            }
        }
    }

    void roster(double now)
    {
        V peers = V::Arr();
        Roster r;
        r.hub = true;
        r.you = 0;
        r.max = max;
        r.world = world;
        for (auto &k : c)
        {
            if (!k.used)
                continue;
            const char *st = k.up ? "up" : "silent";
            V e = V::Object();
            e.set("pid", V::Int(k.pid));
            e.set("sid", V::Str(k.sid));
            e.set("st", V::Str(st));
            peers.a.push_back(std::move(e));
            r.peers.push_back({k.pid, k.sid, st, k.akey});
        }
        for (auto &k : c)
        {
            if (!k.used)
                continue;
            V o = V::Object();
            o.set("you", V::Int(k.pid));
            o.set("max", V::Int(max));
            o.set("host", V::Str(nonce));
            o.set("peers", peers);
            if (!world.empty())
                o.set("w", V::Str(world));
            if (send(proto::pack(proto::T_ROSTER, o), k.addr))
                ++roster_tx;
        }
        if (roster_dirty)
        {
            r.seq = ++roster_seq;
            publish(r);
        }
        roster_dirty = false;
        roster_at = now;
    }

    void tick(double now)
    {
        Stats st{};
        uint64_t tot = 0;
        tick(now, st, tot);
    }

    void tick(double now, Stats &st, uint64_t &tot_sent)
    {
        fan_out(now);
        forward_apps(now);
        for (int i = 0; i < max; ++i)
        {
            Conn &k = c[(size_t)i];
            if (!k.used)
                continue;
            // A loading peer and a save transfer take the bandwidth: non-bootstrap lane retransmits wait until both
            // clear.
            if (was_netbin && k.peer_lanes)
            {
                const bool pause_retx = !k.asmb.peer_in_world() || k.sx_cursor.active();
                std::string rpkt;
                if (k.lane_tx[0].poll_retransmit(now, k.metrics.rtt_s(), rpkt, pause_retx))
                    k.lanes.push(bin::kLaneP1, std::move(rpkt));
                if (k.lane_tx[1].poll_retransmit(now, k.metrics.rtt_s(), rpkt, pause_retx))
                    k.lanes.push(bin::kLaneP2, std::move(rpkt));
            }
            TxConnStats kst{k.tx_n, k.tx_max, k.tx_big, k.dg_n, k.dg_max};
            auto tx_wire = [&](const std::string &dg) -> bool {
                return tx_wire_account(dg, i, k.peer_frag, st, tot_sent, &kst,
                                       [&](const std::string &wdg) { return send(wdg, k.addr); });
            };
            if (!k.lanes.empty())
            {
                k.lanes.quality_min = k.metrics.quality_min;
                proto::drain_lanes_bundled(
                    k.lanes, now, k.lanes.default_tick_budget, k.peer_bundle, [&](const std::string &dg) {
                        proto::send_maybe_frag(dg, k.peer_frag, k.frag_seq, &k.frag_tx_msg, &k.frag_tx_dg, tx_wire);
                    });
            }
            if (k.sx_cursor.active())
            {
                const int peers = active_wan_peers(k, now);
                if (now - k.sx_win_at >= 1.0)
                {
                    k.sx_win_at = now;
                    k.metrics.sx_retry_win = k.sx_cursor.take_retx();
                    k.sx_aimd.on_window(k.metrics, cfg.sx_wan_kbps, k.metrics.sx_retry_win, now, peers);
                }
                const double rate_bps =
                    k.sx_aimd.effective_rate(wan_pool_rate_for(k, now), k.metrics.is_lan(), cfg.sx_wan_kbps, peers);
                const uint64_t s0 = sxs.sent;
                k.sx_cursor.drain(
                    now, rate_bps, proto::sx_burst_b(rate_bps),
                    [&](const std::string &cdg) { return send(cdg, k.addr); }, sxs);
                if (sxs.sent > s0)
                {
                    k.sx_until = now + 0.05;
                    tot_sent += (sxs.sent - s0);
                }
            }
            uint64_t d0 = k.frag_rx.rx_drop;
            k.frag_rx.evict_expired(now);
            k.frag_rx_drop += (k.frag_rx.rx_drop - d0);
            double age = now - k.last_rx;
            if (k.up && age >= cfg.slot_silent)
            {
                k.up = false;
                k.silent_at = now;
                roster_dirty = true;
                say(fmt("net.hub act=silent pid=%d age_s=%.0f", k.pid, age));
            }
            if (!k.up && cfg.slot_left > 0 && age >= cfg.slot_left)
                drop(i, "timeout");
        }
        for (auto pe = pre_frag.begin(); pe != pre_frag.end();)
        {
            uint64_t d0 = pe->second.ring.rx_drop;
            pe->second.ring.evict_expired(now);
            pre_frag_rx_drop += (pe->second.ring.rx_drop - d0);
            if (now - pe->second.last_at > 1.0)
            {
                pre_frag_rx_drop += pe->second.ring.clear_incomplete();
                pe = pre_frag.erase(pe);
            }
            else
                ++pe;
        }
        for (auto it = refused.begin(); it != refused.end();)
        {
            if (now - it->second > 60)
                it = refused.erase(it);
            else
                ++it;
        }
        if (!q.empty() && now - pkg_at >= 1.0)
        {
            pkg_at = now;
            try
            {
                pkg_scan(now);
                pkg_next(now);
            }
            catch (const std::exception &ex)
            {
                warn("sx", "net.err act=sx err=" + lf_q(ex.what()));
            }
        }
        if (now - ping_at >= 2.0)
        {
            ping_at = now;
            std::string ping_dg = pack_ping_ts(now, local_iw());
            for (auto &k : c)
                if (k.used)
                {
                    k.metrics.last_ping_at = now;
                    send(ping_dg, k.addr);
                }
        }
        for (auto git = gates.begin(); git != gates.end();)
        {
            WireGate &wg = git->second;
            const bool was_retry = wg.retrying;
            wg.tick(now);
            auto ait = by_addr.find(git->first);
            const int slot = ait == by_addr.end() ? -1 : ait->second;
            if (was_retry && wg.mismatch)
            {
                say(fmt("net.wire act=reject addr=%s local=%s peer=%s why=retry_expired", git->first.c_str(),
                        cfg.wire_ver.c_str(), wg.peer_wire.empty() ? "-" : wg.peer_wire.c_str()));
                expired_mismatch_at = now;
                expired_wire_peer = wg.peer_wire;
                if (slot >= 0)
                {
                    view_bye(slot, c[(size_t)slot].sid, false);
                    drop(slot, "wire_mismatch");
                }
            }
            if (wg.retrying && slot >= 0 && now - wg.last_hello_tx >= WireGate::kRetryGapS)
            {
                wg.last_hello_tx = now;
                send(pack_hello(cfg, false, 0), c[(size_t)slot].addr);
            }
            if (slot < 0 && now - wg.last_seen > 150.0)
            {
                joins.leave(wg.peer_link.id.proc);
                git = gates.erase(git);
            }
            else
                ++git;
        }
        if (roster_dirty || now - roster_at >= 1.0)
            roster(now);
    }

    bool sx_busy(double now) const
    {
        if (!q.empty())
            return true;
        for (const auto &k : c)
            if (k.used && ((k.want_at > 0 && now - k.want_at < 5.0) || now < k.sx_until || k.sx_cursor.active()))
                return true;
        return false;
    }

    bool sx_cursor_due(double now) const
    {
        for (const auto &k : c)
            if (k.used && k.sx_cursor.active() && now >= k.sx_cursor.until_at)
                return true;
        return false;
    }

    void render_with_bin(const std::set<std::string> &need, double now, double dx,
                         const std::function<void(int, std::string, proto::RenderX1Slot, bin::BinDeltaBatch)> &put)
    {
        for (auto &k : c)
        {
            if (!k.used)
                continue;
            bool due = k.dirty || (k.npc_render_at >= 0.0 && now >= k.npc_render_at);
            if (!due)
                continue;
            k.dirty = false;
            k.npc_render_at = -1.0;
            std::string rin;
            proto::RenderX1Slot slot;
            bin::BinDeltaBatch bin_batch;
            if (k.asmb.render_with_bin(need, now, dx, rin, slot, bin_batch, k.pid))
                put(k.pid - 1, std::move(rin), slot, std::move(bin_batch));
        }
    }

    void render(const std::set<std::string> &need, double now, double dx,
                const std::function<void(int, std::string)> &put)
    {
        render_with_bin(need, now, dx,
                        [&](int v, std::string rin, proto::RenderX1Slot slot, bin::BinDeltaBatch bin_batch) {
                            put(v, proto::apply_bin_tags_to_json(rin, slot, bin_batch));
                        });
    }

    double next_render_at() const
    {
        double best = -1.0;
        for (const auto &k : c)
            if (k.used && !k.dirty && k.npc_render_at >= 0.0 && (best < 0.0 || k.npc_render_at < best))
                best = k.npc_render_at;
        return best;
    }

    void all_dirty()
    {
        for (auto &k : c)
            if (k.used)
            {
                k.dirty = true;
                k.npc_render_at = -1.0;
            }
    }

    std::string line() const
    {
        std::string o;
        for (auto &k : c)
        {
            if (!k.used)
                continue;
            if (!o.empty())
                o += " ";
            o += fmt("%d:%s:%s:rx%llu", k.pid, k.up ? "up" : "silent", k.akey.c_str(), (unsigned long long)k.rx);
        }
        return o.empty() ? std::string("-") : o;
    }
};

struct CView
{
    int pid = -1;
    std::string sid;
    V f;
    bool has_f = false;
};

struct CRx
{
    std::function<void(const std::string &)> say;
    std::function<void(const char *, const std::string &)> warn;
    std::function<void(int, const std::string &, bool)> view_bye;
    std::function<void(const Roster &)> publish;
    std::function<Roster()> roster;
    std::function<void(int, std::string, double)> put_view;
    std::function<void(int, const PoseStamp &)> push_pose;
    std::function<void(int)> clear_poses;
    int you = -1, max = 1;
    bool full = false;
    double full_at = -1e9;
    CView cv[proto::MAXV];
    uint64_t peer_rx = 0, roster_rx = 0, full_rx = 0;
    void drop(int v, const char *why)
    {
        if (cv[v].pid < 0)
            return;
        say(fmt("net.peer act=drop why=%s pid=%d view=%d sid=%s", lf_q(why).c_str(), cv[v].pid, v,
                cv[v].sid.empty() ? "-" : cv[v].sid.c_str()));
        view_bye(v, cv[v].sid, false);
        if (clear_poses)
            clear_poses(v);
        cv[v] = CView{};
    }
    void rx(std::string_view data, uint8_t typ, double now, Stats &st)
    {
        uint8_t t2 = 0;
        js::V obj;
        std::string err;
        if (proto::unpack(data, t2, obj, err) != proto::Unpack::ok || obj.t != js::V::object)
        {
            st.badpeer++;
            warn("peer", "net.err act=crx_corrupt err=" + lf_q(err));
            return;
        }
        if (typ == proto::T_FULL)
        {
            ++full_rx;
            int64_t mx = 0;
            if (const js::V *m = obj.get("max"))
                py_int(*m, mx);
            if (!full || now - full_at >= 30)
            {
                say(fmt("net.peer act=refused why=host_full max=%lld", (long long)mx));
                full_at = now;
            }
            if (!full)
            {
                full = true;
                Roster r = roster();
                r.full = true;
                r.seq++;
                publish(r);
            }
            return;
        }
        if (typ == proto::T_ROSTER)
        {
            int64_t new_you = -1, mx = -1;
            const js::V *mv = obj.get("max");
            const js::V *yv = obj.get("you");
            const js::V *ps = obj.get("peers");
            auto reject_roster = [&]() {
                st.badpeer++;
                warn("peer", "net.err act=roster_invalid");
            };
            if (!mv || !py_int(*mv, mx) || mx < 1 || mx > proto::MAXV)
            {
                reject_roster();
                return;
            }
            if (!yv || !py_int(*yv, new_you) || new_you < 1 || new_you > mx)
            {
                reject_roster();
                return;
            }
            if (!ps || ps->t != js::V::array || ps->a.size() > (size_t)mx)
            {
                reject_roster();
                return;
            }
            Roster r;
            r.hub = true;
            r.you = (int)new_you;
            r.max = (int)mx;
            r.peers.reserve(ps->a.size());
            uint8_t seen[proto::MAXV + 1] = {};
            for (const auto &e : ps->a)
            {
                if (e.t != js::V::object)
                {
                    reject_roster();
                    return;
                }
                int64_t pid = 0;
                const js::V *pv = e.get("pid");
                const js::V *sv = e.get("sid");
                const js::V *stv = e.get("st");
                if (!pv || !py_int(*pv, pid) || pid < 1 || pid > mx || seen[pid])
                {
                    reject_roster();
                    return;
                }
                if (!sv || sv->t != js::V::string || sv->s.size() > proto::kMaxSidLen)
                {
                    reject_roster();
                    return;
                }
                if (!stv || stv->t != js::V::string || (stv->s != "up" && stv->s != "silent"))
                {
                    reject_roster();
                    return;
                }
                seen[pid] = 1;
                RosterEnt re;
                re.pid = (int)pid;
                re.sid = sv->s;
                re.st = stv->s;
                r.peers.push_back(std::move(re));
            }
            if (const js::V *wv = obj.get("w"))
            {
                if (wv->t != js::V::string || wv->s.size() > 128)
                {
                    reject_roster();
                    return;
                }
                r.world = wv->s;
            }
            ++roster_rx;
            bool you_changed = r.you != you;
            for (int v = 1; v < proto::MAXV; ++v)
            {
                if (cv[v].pid < 0)
                    continue;
                bool in = false;
                for (auto &e : r.peers)
                    if (e.pid == cv[v].pid && e.sid == cv[v].sid)
                        in = true;
                if (you_changed)
                    drop(v, "new_slot");
                else if (!in)
                    drop(v, "left_roster");
            }
            if (you_changed)
                say(fmt("net.peer act=admitted pid=%d max=%d", r.you, r.max));
            you = r.you;
            max = r.max;
            Roster cur = roster();
            bool same = cur.hub && !cur.full && cur.you == r.you && cur.max == r.max && cur.world == r.world &&
                        cur.peers.size() == r.peers.size();
            for (size_t i = 0; same && i < r.peers.size(); ++i)
                same = cur.peers[i].pid == r.peers[i].pid && cur.peers[i].sid == r.peers[i].sid &&
                       cur.peers[i].st == r.peers[i].st;
            full = false;
            if (!same)
            {
                r.seq = cur.seq + 1;
                publish(r);
            }
            return;
        }
        ++peer_rx;
        if (you < 1)
            return;
        int64_t pid = -1;
        if (const js::V *v = obj.get("pid"))
            py_int(*v, pid);
        if (pid < 1 || pid == you)
            return;
        int v = pid < you ? (int)pid : (int)pid - 1;
        if (v < 1 || v >= proto::MAXV || v >= max)
            return;
        std::string sid = js::py_str(proto::get_or_null(obj, "sid"));
        CView &w = cv[v];
        const js::V &f = proto::get_or_zero(obj, "f");
        if (w.pid == pid && w.sid == sid && w.has_f && js::py_lt(f, w.f))
        {
            st.stale++;
            return;
        }
        if (w.pid != pid || w.sid != sid)
        {
            if (w.pid >= 0)
                drop(v, "replaced");
            say(fmt("net.peer act=view pid=%d view=%d sid=%s", (int)pid, v, sid.empty() ? "-" : sid.c_str()));
        }
        w.pid = (int)pid;
        w.sid = sid;
        w.f = f;
        w.has_f = true;
        js::V m = js::V::Object();
        m.set("v", js::V::Int(proto::PROTO));
        m.set("sid", js::V::Str(sid));
        constexpr const char *const K[] = {"f", "t", "x", "y", "z", "vx", "vy", "yaw", "pt"};
        constexpr int64_t D[] = {0, -1, 0, 0, 0, 0, 0, 0, 0};
        for (size_t k = 0; k < 9; ++k)
            m.set(K[k], num_or(obj, K[k], D[k]));
        m.set("gt", js::V::Real(-1.0));
        m.set("wt", js::V::Real(-1.0));
        m.set("wx", js::V::Int(-1));
        m.set("avmesh", js::V::Str(""));
        m.set("avparts", js::V::Str(""));
        m.set("x1", proto::get_or_null(obj, "x1"));
        m.set("shots", js::V::Str(""));
        m.set("need", js::V::Str(""));
        m.set("pid", js::V::Int(pid));
        m.set("apps", js::V::Arr());
        m.set("npcs", js::V::Arr());
        if (push_pose)
            push_pose(v, extract_pose_stamp(obj, (int)pid, p1_now()));
        put_view(v, js::dumps(m, false), now);
    }
};
} // namespace

struct Net::Impl
{
    Config cfg;
    LogFn log;
    LogLvlFn log_lvl;
    std::thread th;
    std::atomic<bool> stop{false};
    std::atomic<bool> alive{false};
    std::atomic<bool> hubm{false};
    std::atomic<bool> netbin_on{false};
    std::atomic<bool> hot_retry_on{false};
    std::atomic<bool> reload_req{false};
    HANDLE wake = nullptr;
    std::mutex mo;
    std::string out_text;
    bool out_new = false;
    uint64_t out_coalesce = 0;
    uint64_t last_hdr_lost = 0, last_out_coalesce = 0;
    double last_hdr_iat_max_ms = 0, last_hdr_jitter_ms = 0, last_hdr_tx_gap_max_ms = 0;
    std::string world_out;
    std::mutex mi;
    std::string in_text;
    uint64_t in_seq = 0;
    std::string vin_text[proto::MAXV];
    uint64_t vin_seq[proto::MAXV] = {};
    proto::RenderX1Slot vin_x1[proto::MAXV];
    bin::BinDeltaBatch vin_bin[proto::MAXV];
    static constexpr size_t kPoseCap = 16;
    PoseStamp pose_ring[proto::MAXV][kPoseCap]{};
    size_t pose_head[proto::MAXV] = {};
    size_t pose_len[proto::MAXV] = {};
    std::atomic<bool> bye_req{false};
    std::atomic<bool> bye_done{false};
    uint64_t bye_n = 0;
    std::string bye_sid;
    bool bye_real = false;
    uint64_t vbye_n[proto::MAXV] = {};
    std::string vbye_sid[proto::MAXV];
    bool vbye_real[proto::MAXV] = {};
    Roster ros;
    mutable std::mutex ms;
    Stats pub;
    // Peer link ids per view: written only when a view's record changes.
    mutable std::mutex ml;
    link::PeerLink link_pub[proto::MAXV];
    void put_link(int v, const link::PeerLink &l)
    {
        std::lock_guard<std::mutex> g(ml);
        if (!(link_pub[v] == l))
            link_pub[v] = l;
    }
    proto::FragRing frag_rx;
    bool peer_frag = (proto::PROTO >= 2);
    uint32_t frag_seq = 0;
    struct MetricUpdate
    {
        int pid = 0;
        uint16_t port = 0;
        int ping_ms = -1;
        float quality_min = -1.0f;
        bool has_proxy = false;
        bool proxy_active = false;
    };
    std::mutex m_metrics;
    std::vector<MetricUpdate> pending_metrics;
    struct PendingSxPkg
    {
        std::string wid;
        std::string data;
        std::string base_hguid;
    };
    std::mutex m_sx;
    uint64_t sx_builder_seq = 0;
    SxBuildFn sx_ram_builder;
    std::vector<PendingSxPkg> sx_pending_pkgs;
    uint64_t sx_raw_seq = 0;
    bool sx_raw_active = false;
    std::string sx_raw_wid;
    std::string sx_raw_base_hguid;
    SxRecvFn sx_raw_cb;
    std::atomic<bool> local_in_world{true};
    std::atomic<uint64_t> bin_dirty_req{0};
    void run();
};
} // namespace s2r
