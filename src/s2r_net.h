#pragma once
#include "s2r_bin.h"
#include "s2r_link_logic.h"
#include <atomic>
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace s2r
{
namespace js
{
struct V;
using Obj = std::vector<std::pair<std::string, V>>;
struct V
{
    enum T : uint8_t
    {
        null = 0,
        boolean,
        integer,
        real,
        string,
        array,
        object
    } t = null;
    bool b = false;
    double d = 0;
    std::string s;
    std::vector<V> a;
    Obj o;
    static V Str(std::string v);
    static V Int(int64_t v);
    static V Real(double v);
    static V Arr();
    static V Object();
    bool is_num() const
    {
        return t == boolean || t == integer || t == real;
    }
    double num() const;
    const V *get(std::string_view k) const;
    V *get(std::string_view k);
    void set(std::string_view k, V v);
    bool pop(std::string_view k, V *out = nullptr);
};
bool parse(std::string_view text, V &out, std::string *err = nullptr);
void dump(const V &v, std::string &out, bool compact);
std::string dumps(const V &v, bool compact);
std::string float_repr(double x);
std::string py_repr(const V &v);
std::string py_str(const V &v);
bool py_eq(const V &a, const V &b);
bool py_lt(const V &a, const V &b, bool *type_error = nullptr);
bool key_of(const V &v, std::string &out);
bool utf8_valid(std::string_view s);
} // namespace js

namespace z
{
std::string compress(std::string_view data, int level = 6);
bool decompress(std::string_view data, std::string &out, std::string *err = nullptr,
                size_t max_out = ((size_t)64 << 20));
uint32_t crc32(std::string_view data, uint32_t crc = 0);
uint32_t adler32(std::string_view data, uint32_t a = 1);
} // namespace z

namespace proto
{
constexpr int PROTO = 2;
constexpr uint8_t T_HDR = 1, T_NPC = 2, T_APP = 3, T_SXW = 4, T_SXI = 5, T_SXC = 6, T_BYE = 7, T_PEER = 8, T_ROSTER = 9,
                  T_FULL = 10, T_DISC = 11, T_DISCR = 12, T_FRAG = 13, T_NPCB = 14, T_STR = 15, T_BUNDLE = 16,
                  T_PING = 17, T_HELLO = 18, T_X1_P1 = 19, T_X1_P2 = 20;
constexpr int MAXV = 4;
constexpr size_t MTU_SAFE = 1150; // wire datagram size cap when peer supports T_FRAG (diagnostic threshold otherwise;
                                  // fits EOS 1170 B + VPN/PPPoE)
constexpr int DG_TYPES = 21;
constexpr size_t FRAG_HDR = 10;                    // "S2" | PROTO | T_FRAG | u32 msg_id (LE) | u8 idx | u8 total
constexpr size_t FRAG_SLICE = MTU_SAFE - FRAG_HDR; // 1140 B max payload per TX wire fragment
constexpr size_t FRAG_SLICE_RX_MAX = 1190;         // RX accepts legacy 1200 B MTU peers (1200 - FRAG_HDR)
constexpr uint8_t FRAG_MAX_PARTS = 64;
constexpr int FRAG_RING_SLOTS = 24;
constexpr double FRAG_TTL = 0.25;

inline bool is_frag(std::string_view dg)
{
    return dg.size() >= 4 && dg[0] == 'S' && dg[1] == '2' && (uint8_t)dg[2] == PROTO && (uint8_t)dg[3] == T_FRAG;
}
inline bool is_bundle(std::string_view dg)
{
    return dg.size() >= 4 && dg[0] == 'S' && dg[1] == '2' && (uint8_t)dg[2] == PROTO && (uint8_t)dg[3] == T_BUNDLE;
}
template <class Fn> inline bool for_each_bundle_pkt(std::string_view dg, Fn &&fn)
{
    if (!is_bundle(dg) || dg.size() < 8)
        return false;
    size_t off = 4;
    bool any = false;
    while (off < dg.size())
    {
        if (off + 2 > dg.size())
            return false;
        uint16_t len = (uint16_t)(uint8_t)dg[off] | ((uint16_t)(uint8_t)dg[off + 1] << 8);
        off += 2;
        if (len < 4 || off + len > dg.size())
            return false;
        std::string_view sub(dg.data() + off, len);
        off += len;
        if (sub[0] != 'S' || sub[1] != '2' || (uint8_t)sub[2] != PROTO || (uint8_t)sub[3] == T_BUNDLE ||
            (uint8_t)sub[3] == T_FRAG)
            return false;
        fn(sub);
        any = true;
    }
    return any && off == dg.size();
}
template <class EmitFn>
inline void drain_lanes_bundled(s2r::bin::LaneScheduler &lanes, double now, size_t budget, bool bundle_on,
                                EmitFn &&emit)
{
    if (!bundle_on)
    {
        lanes.drain(now, budget, [&](const std::string &dg, uint8_t) { emit(dg); });
        return;
    }
    std::vector<std::string> pending;
    size_t cur_sz = 4;
    auto flush = [&] {
        if (pending.empty())
            return;
        if (pending.size() == 1)
        {
            emit(pending[0]);
        }
        else
        {
            std::string b;
            b.reserve(cur_sz);
            b.append("S2", 2);
            b.push_back((char)PROTO);
            b.push_back((char)T_BUNDLE);
            for (const auto &s : pending)
            {
                uint16_t l = (uint16_t)s.size();
                b.push_back((char)(l & 0xFFu));
                b.push_back((char)((l >> 8) & 0xFFu));
                b.append(s);
            }
            emit(b);
        }
        pending.clear();
        cur_sz = 4;
    };
    lanes.drain(now, budget, [&](const std::string &dg, uint8_t) {
        if (dg.size() > MTU_SAFE - 6 || is_frag(dg) || is_bundle(dg))
        {
            flush();
            emit(dg);
            return;
        }
        if (!pending.empty() && cur_sz + 2 + dg.size() > MTU_SAFE)
            flush();
        cur_sz += 2 + dg.size();
        pending.push_back(dg);
    });
    flush();
}
bool frag_split(std::string_view dg, uint32_t msg_id, std::vector<std::string> &out);

struct FragRing
{
    struct Slot
    {
        bool used = false;
        uint32_t msg_id = 0;
        uint8_t total = 0;
        uint64_t got_mask = 0;
        double last_at = 0;
        std::vector<std::string> parts;
    };
    std::array<Slot, FRAG_RING_SLOTS> slots{};
    uint64_t rx_ok = 0;
    uint64_t rx_drop = 0;
    uint64_t rx_bad = 0;

    // Returns 1 if reassembled message is ready in `out`, 0 if valid partial/duplicate, -1 if malformed.
    int feed(std::string_view dg, double now, std::string &out);
    void evict_expired(double now);
    uint64_t clear_incomplete();
    void reset();
};

// Diagnostic only: per-tag payload sizes of an x1 line ("#TAG:payload#TAG:...").
std::vector<std::pair<std::string, size_t>> x1_tag_sizes(std::string_view x1);
constexpr double KEEPALIVE = 1.0;
constexpr double APP_MIN_GAP = 0.5;
constexpr double NPC_STALE = 5.0;
constexpr size_t SX_CH = 1100;
constexpr int64_t SX_MAX_SIZE = 512ll << 20;
constexpr int64_t SX_MAX_CH = 65536;
constexpr uint64_t SX_MAX_N = 1u << 20;
constexpr int SX_WIN = 512;
constexpr int SX_WIN_MIN = 8;
constexpr int SX_WIN_INIT = 96;
constexpr double SX_GAP = 0.010;
constexpr double SX_RETRY = 0.6;
constexpr double SX_RETRY_MAX = 3.0;
constexpr double SX_BACKOFF_MAX = 0.5;
constexpr double SX_REQ_LIVE = 10.0;

std::string pack(uint8_t typ, const js::V &obj);
inline bool app_is_ql(const js::V &obj)
{
    const js::V *m = obj.t == js::V::object ? obj.get("mesh") : nullptr;
    return m && m->t == js::V::string && m->s == "@x";
}
enum class Unpack : uint8_t
{
    ok = 0,
    v1,
    unknown,
    version,
    corrupt
};
Unpack unpack(std::string_view data, uint8_t &typ, js::V &obj, std::string &err);

struct AppCache
{
    std::unordered_map<std::string, js::V> map;
    std::unordered_map<std::string, std::string> packed;
    std::vector<std::string> order;
    bool has(const std::string &key) const
    {
        return map.count(key) != 0;
    }
    void put(const std::string &key, js::V v);
    size_t size() const
    {
        return map.size();
    }
};

class Sender
{
  public:
    enum class Err : uint8_t
    {
        none = 0,
        json,
        proto,
        shape
    };
    Err split(std::string_view txt, double now, const AppCache &have, std::vector<std::string> &out, std::string &msg);
    Err split_n(std::string_view txt, double now, const std::vector<const AppCache *> &haves,
                std::vector<std::string> &common, std::vector<std::string> &hdrs, std::string &msg,
                const std::vector<std::string> *strip_tags = nullptr, int *budget_dropped = nullptr,
                bool utf8_checked = false, const std::vector<bool> *no_budget = nullptr,
                const std::vector<bool> *bin_views = nullptr,
                std::vector<std::pair<std::string, std::string>> *nn_nl_out = nullptr, bool netbin_cap = false,
                const std::vector<std::string> *x1_append = nullptr, const std::vector<bool> *lane_views = nullptr,
                const std::unordered_map<std::string, uint8_t> *tag_lanes = nullptr,
                std::vector<std::vector<std::pair<std::string, std::string>>> *p1_tags_out = nullptr,
                std::vector<std::vector<std::pair<std::string, std::string>>> *p2_tags_out = nullptr,
                const std::vector<std::pair<uint32_t, uint32_t>> *ack_seqs = nullptr, bool *p0_only_out = nullptr);
    const std::set<std::string> &local_need() const
    {
        return local_need_;
    }
    const std::string &sid() const
    {
        return sid_;
    }
    double host_x() const
    {
        return host_x_;
    }
    double host_y() const
    {
        return host_y_;
    }
    double host_z() const
    {
        return host_z_;
    }
    // Host gameplay state; false while the local pawn is loading. Net sets it before each send so the header says iw=0.
    const std::atomic<bool> *local_in_world = nullptr;
    bool in_world() const
    {
        return local_in_world == nullptr || local_in_world->load(std::memory_order_acquire);
    }

    // Diagnostic only (P1.1a): x1 lengths and per-tag payload maxima per header index.
    size_t x1_len(int i) const
    {
        return i >= 0 && i < MAXV ? x1_len_[(size_t)i] : 0;
    }
    const std::map<std::string, size_t> &x1_tags(int i) const
    {
        return x1_tags_[(size_t)(i < 0 ? 0 : i >= MAXV ? MAXV - 1 : i)];
    }
    void reset_x1_tags()
    {
        for (auto &m : x1_tags_)
            m.clear();
        x1_len_.fill(0);
    }

    const std::vector<uint8_t> &common_lanes() const
    {
        return common_lanes_;
    }

  private:
    struct Sent
    {
        std::array<js::V, 7> sig;
        double at = 0;
    };
    std::unordered_map<std::string, Sent> npc_sent_;
    std::unordered_map<std::string, double> app_sent_;
    std::set<std::string> local_need_;
    std::string sid_;
    std::vector<uint8_t> common_lanes_;
    std::array<std::map<std::string, size_t>, MAXV> x1_tags_{};
    std::array<size_t, MAXV> x1_len_{};
    std::array<uint64_t, MAXV> hdr_wseq_{};
    double host_x_ = 0.0, host_y_ = 0.0, host_z_ = 0.0;
};

struct RenderX1Slot
{
    size_t pos = std::string::npos;
    bool has_x1 = false;
    bool prefix_comma = false;
    bool has_ascii_nn = false;
};

std::string apply_bin_tags_to_json(const std::string &base_json, const RenderX1Slot &slot,
                                   const bin::BinDeltaBatch &batch);

std::string pack_x1_lane(uint8_t typ, uint32_t seq, std::string_view body);
bool unpack_x1_lane(std::string_view dg, uint8_t &typ, uint32_t &seq, std::string &body, std::string &err);
void split_x1_lanes(std::string_view x1, const std::unordered_map<std::string, uint8_t> *tag_lanes, std::string &p0_out,
                    std::vector<std::pair<std::string, std::string>> &p1_out,
                    std::vector<std::pair<std::string, std::string>> &p2_out);
// True when split_x1_lanes would put a frame on the fast lane (P0); the lead text does not count.
bool x1_has_lane0_frame(std::string_view x1, const std::unordered_map<std::string, uint8_t> *tag_lanes);

struct LinkMetrics
{
    bool proxy_active = false;
    bool is_loopback = false;
    bool lan_addr = false; // peer address is unrouted (private or link-local)
    double rtt_ms = -1.0;
    double rtt_min_ms = -1.0; // floor of the samples: path latency without queueing
    double sdr_ping_ms = -1.0;
    float quality_min = -1.0f;
    uint64_t quality_seq = 0; // bumped on each SDR quality reading (2.5 s cadence)
    double metrics_at = -1e9;
    bool ping_sent_initial = false;
    double last_ping_at = -1e9;
    double udp_loss_pct = 0.0; // receiver-measured header loss over the last stat window, percent
    uint64_t udp_loss_seq = 0; // bumped on each 10 s header-loss stat window
    uint32_t sx_retry_win = 0; // save-transfer chunks resent in the last pacing window

    double rtt_s() const
    {
        if (rtt_ms >= 0.0)
            return rtt_ms * 0.001;
        return sdr_ping_ms >= 0.0 ? sdr_ping_ms * 0.001 : 0.0;
    }
    bool is_lan() const
    {
        if (!proxy_active && is_loopback)
            return true;
        if (sdr_ping_ms >= 0.0)
            return sdr_ping_ms <= 8.0;
        // A direct peer on an unrouted address is LAN speed up to a 20 ms RTT floor. A routed VPN also uses private
        // addresses but keeps its propagation delay in the floor; loss still halves the rate through is_degraded().
        if (!proxy_active && lan_addr)
        {
            if (rtt_min_ms >= 0.0)
                return rtt_min_ms <= 20.0;
            return rtt_ms < 0.0 || rtt_ms <= 20.0;
        }
        // Public, proxied, and address-less (one-to-one) links are LAN only on a floor of 12 ms or less: the echoed
        // ping floor is path latency, and a routed path cannot reach that.
        if (rtt_min_ms >= 0.0)
            return rtt_min_ms <= 12.0;
        return rtt_ms >= 0.0 && rtt_ms <= 12.0;
    }
    bool is_degraded() const
    {
        return (quality_min > 0.0f && quality_min < 0.90f) || udp_loss_pct >= 2.0 || sx_retry_win >= 2;
    }
    void record_rtt_sample(double sample_ms)
    {
        if (sample_ms < 0.0 || sample_ms > 60000.0)
            return;
        if (rtt_ms < 0.0)
            rtt_ms = sample_ms;
        else
            rtt_ms = 0.875 * rtt_ms + 0.125 * sample_ms;
        if (rtt_min_ms < 0.0 || sample_ms < rtt_min_ms)
            rtt_min_ms = sample_ms;
        else
            rtt_min_ms += (sample_ms - rtt_min_ms) * 0.01; // recovers if the path changes
    }
    void set_udp_loss(double pct)
    {
        udp_loss_pct = pct;
        ++udp_loss_seq;
    }
    void set_quality(float q)
    {
        quality_min = q;
        ++quality_seq;
    }
    void reset()
    {
        *this = LinkMetrics{};
    }
};

// Save-transfer pacing for one link. The rate follows the link class and is
// halved when the quality signal says the path is losing packets; the burst
// covers a quarter second of that rate because a drain only runs once per app
// tick and a tick can take tens of milliseconds while the disk is busy. A fixed
// per-tick datagram count would cap a gigabit LAN far below the rate it can
// carry while still letting the bucket enforce the average on a slow path.
struct SxPace
{
    double rate_bps = 0.0;
    double burst_b = 0.0;
};

inline double sx_burst_b(double rate_bps)
{
    return std::clamp(rate_bps * 0.25, 16.0 * 1024.0, 128.0 * 1024.0);
}

inline SxPace sx_pace(const LinkMetrics &lm, int wan_kbps)
{
    const double lan_bps = 1750.0 * 1024.0;
    const double base =
        lm.is_lan() ? lan_bps : std::max(4096.0, static_cast<double>(std::clamp(wan_kbps, 8, 100000)) * 1024.0);
    SxPace p;
    p.rate_bps = lm.is_degraded() ? base * 0.5 : base;
    p.burst_b = sx_burst_b(p.rate_bps);
    return p;
}

// Percent of headers lost in a window, from the receiver's sequence gaps.
inline double loss_pct(uint64_t lost, uint64_t got)
{
    const uint64_t n = lost + got;
    return n > 0 ? 100.0 * static_cast<double>(lost) / static_cast<double>(n) : 0.0;
}

// Save-transfer rate for one peer. A window with a resent chunk, a rising RTT, a weak quality signal or sustained
// UDP loss cuts the rate toward the floor; a clean window adds a fixed step back up to the link ceiling.
struct SxAimd
{
    double rate_bps = 0.0;
    double rtt_base_ms = -1.0;
    int clean_ticks = 0;
    double window_at = -1e9;
    uint64_t last_loss_seq = 0;
    bool has_loss_seq = false;
    uint64_t last_quality_seq = 0;
    bool has_quality_seq = false;

    static double wan_ceil_bps(int wan_kbps)
    {
        return std::max(64.0 * 1024.0, std::clamp(wan_kbps, 8, 100000) * 1024.0 * 4.0);
    }
    // The drain rate for one peer. On LAN the AIMD rate caps the pool share, so backoff still applies. On WAN the AIMD
    // rate may probe past the configured rate up to four times it, split across the active WAN peers.
    double effective_rate(double base_bps, bool is_lan, int wan_kbps, int active_wan_peers = 1) const
    {
        if (rate_bps <= 0.0)
            return base_bps;
        if (is_lan)
            return std::min(base_bps, rate_bps);
        const double floor_bps = 16.0 * 1024.0;
        const double peer_ceil = wan_ceil_bps(wan_kbps) / static_cast<double>(std::max(1, active_wan_peers));
        return std::clamp(rate_bps, floor_bps, std::max(floor_bps, peer_ceil));
    }
    void on_window(const LinkMetrics &lm, int wan_kbps, uint32_t retries, double now, int active_wan_peers = 1)
    {
        const double floor_bps = 16.0 * 1024.0;
        const bool lan = lm.is_lan();
        const double ceil_bps = lan ? 1750.0 * 1024.0 : wan_ceil_bps(wan_kbps);
        if (rate_bps <= 0.0)
            rate_bps =
                sx_pace(lm, wan_kbps).rate_bps / (lan ? 1.0 : static_cast<double>(std::max(1, active_wan_peers)));
        if (lm.rtt_min_ms > 0.0 && (rtt_base_ms < 0.0 || lm.rtt_min_ms < rtt_base_ms))
            rtt_base_ms = lm.rtt_min_ms;
        const bool rtt_up = lm.rtt_ms > 0.0 && rtt_base_ms > 0.0 && lm.rtt_ms > rtt_base_ms * 1.5 + 25.0;
        // Disk and tick jitter moves a LAN RTT without congestion, so a LAN rate is cut only by a large rise.
        const bool rtt_cut = lan ? (rtt_up && lm.rtt_ms > rtt_base_ms * 2.5 + 50.0) : rtt_up;
        // UDP loss refreshes every 10 s and SDR quality every 2.5 s; cut at most once per reading while keeping
        // udp_loss_pct and quality_min intact for is_degraded() and lane pacing.
        const bool raw_quality_low = lm.quality_min > 0.0f && lm.quality_min < 0.95f;
        const bool quality_low = raw_quality_low && (!has_quality_seq || lm.quality_seq != last_quality_seq);
        if (quality_low)
        {
            has_quality_seq = true;
            last_quality_seq = lm.quality_seq;
        }
        else if (!raw_quality_low && lm.quality_seq == 0)
        {
            has_quality_seq = false;
        }
        const bool raw_loss_high = lm.udp_loss_pct >= 2.0;
        const bool loss_high = raw_loss_high && (!has_loss_seq || lm.udp_loss_seq != last_loss_seq);
        if (loss_high)
        {
            has_loss_seq = true;
            last_loss_seq = lm.udp_loss_seq;
        }
        else if (!raw_loss_high && lm.udp_loss_seq == 0)
        {
            has_loss_seq = false;
        }
        window_at = now;
        if (retries > 0 || rtt_cut || quality_low || loss_high)
        {
            clean_ticks = 0;
            rate_bps = std::max(floor_bps, rate_bps * 0.7);
        }
        else
        {
            ++clean_ticks;
            rate_bps = std::min(ceil_bps, rate_bps + 32.0 * 1024.0);
        }
        rate_bps = std::clamp(rate_bps, floor_bps, ceil_bps);
    }
};

struct LaneDeltaTx
{
    struct Slot
    {
        std::string val;
        uint32_t changed_seq = 0;
        double last_tx_at = -1e9;
        bool sent_once = false;
        bool hold_until_ack = false;
    };

    uint8_t lane = 1; // 1 (T_X1_P1) or 2 (T_X1_P2)
    uint32_t tx_seq = 0;
    uint32_t peer_acked_seq = 0;
    std::map<std::string, Slot> slots;

    void reset();
    void on_ack(uint32_t ack_seq);
    // pause_retx holds back the due check for non-bootstrap tags; a packet still carries every unacked slot.
    bool update_and_collect(const std::vector<std::pair<std::string, std::string>> &cur_tags, double now, double rtt_s,
                            std::string &out_pkt, bool pause_retx = false);
    bool poll_retransmit(double now, double rtt_s, std::string &out_pkt, bool pause_retx = false);
};

inline constexpr size_t kMaxSidLen = 64;

struct RetiredSidRing
{
    static constexpr size_t kCap = 64;
    static constexpr double kTtlS = 120.0;
    struct Slot
    {
        uint64_t hash = 0;
        double at = -1e9;
        bool used = false;
    };
    Slot slots[kCap]{};

    void retire(std::string_view sid, double now);
    bool is_retired(std::string_view sid, double now) const;
    void clear();
};

class Assembler
{
  public:
    enum class Err : uint8_t
    {
        none = 0,
        proto,
        corrupt
    };
    Err feed(std::string_view data, double now, std::string &msg, uint8_t *typ_out = nullptr,
             const RetiredSidRing *extra_retired = nullptr);
    void retire_sid(std::string_view sid, double now);
    void on_bye(std::string_view sid, double now);
    bool render(const std::set<std::string> &local_need, double now, double dx, std::string &out, int pid = -1);
    bool render_with_bin(const std::set<std::string> &local_need, double now, double dx, std::string &base_out,
                         RenderX1Slot &slot, bin::BinDeltaBatch &bin_out, int pid = -1);
    AppCache apps;
    size_t npc_count() const
    {
        return npcs_.size() + bin_dec_.npc_count();
    }
    bool bin_str_missing() const
    {
        return bin_str_.has_missing();
    }
    bool build_bin_str_req(std::string &out_dg) const
    {
        return bin_str_.build_req(out_dg);
    }
    bool bin_dec_dirty() const
    {
        return bin_dec_.has_pending_render();
    }
    const bin::NpcBinDecoder &bin_dec() const
    {
        return bin_dec_;
    }
    // Peer state from its latest header: iw=0 means the peer is loading. Defaults to in-world for older peers.
    bool peer_in_world() const
    {
        return iw_in_world_;
    }
    bool peer_loading() const
    {
        return iw_loading_;
    }
    void mark_bin_dirty()
    {
        bin_dec_.mark_all_dirty();
    }
    // Applies the iw key of a header or ping: iw=0 is a loading peer; an absent key is an older peer and is in-world.
    void apply_iw(const js::V *iwv)
    {
        iw_loading_ = iwv && iwv->is_num() && iwv->num() == 0.0;
        iw_in_world_ = !iw_loading_;
    }
    const bin::StrTable &bin_str() const
    {
        return bin_str_;
    }
    const js::V *hdr() const
    {
        return has_hdr_ ? &hdr_ : nullptr;
    }
    uint32_t rx_seq(int lane) const
    {
        return (lane >= 1 && lane <= 2) ? rx_seq_[lane] : 0;
    }
    void reset_lanes();
    uint64_t stale = 0;
    uint64_t hdr_n = 0;
    uint64_t hdr_lost = 0;
    uint64_t hdr_win = 0; // headers accepted in the current stat window
    double hdr_iat_max_ms = 0;
    double hdr_tx_gap_max_ms = 0;
    double hdr_jitter_ms = 0;
    void reset_win_metrics()
    {
        hdr_lost = 0;
        hdr_win = 0;
        hdr_iat_max_ms = 0;
        hdr_tx_gap_max_ms = 0;
    }

  private:
    struct Npc
    {
        js::V sid;
        js::V f;
        js::V n;
        double at = 0;
    };
    void rebuild_merged_x1();
    bool has_hdr_ = false;
    bool has_ws_ = false;
    int64_t last_ws_ = 0;
    bool has_hdr_t_ = false;
    double last_hdr_t_ = 0.0;
    double last_hdr_at_ = -1;
    double last_iat_ms_ = 0;
    js::V hdr_;
    std::string p0_x1_;
    uint32_t rx_seq_[3] = {};
    std::map<std::string, std::string> rx_tags_[3];
    std::unordered_map<std::string, Npc> npcs_;
    bin::StrTable bin_str_;
    bin::NpcBinDecoder bin_dec_;
    bool bin_reset_pending_ = false;
    bool iw_in_world_ = true;
    bool iw_loading_ = false;
    RetiredSidRing retired_sids_;
};

struct SxStats
{
    uint64_t sent = 0, recv = 0, done = 0, crcbad = 0, req = 0;
    uint64_t dup = 0, stale = 0, bad = 0, crc_retry = 0;
    uint64_t got = 0, n = 0, asked = 0;
    bool any() const
    {
        return sent || recv || done || crcbad || req || dup || stale || bad || crc_retry || n || asked;
    }
};

struct SxSendCursor;

// A cache-hit ack answers one client's cached copy, so it is keyed by that client's hash and never shared.
std::string sx_client_hash(const js::V &obj);
std::string sx_hit_key(const std::string &wid, const std::string &client_hash);
bool sx_pkg_hit_hash(std::string_view pkg, std::string &hash_out);

class SaveXfer
{
  public:
    using Send = std::function<void(const std::string &)>;
    using SendOk = std::function<bool(const std::string &)>;
    using Say = std::function<void(const std::string &)>;
    using BuildPkgFn = std::function<bool(const std::string &wid, const std::string &base_hguid, std::string &out_buf)>;
    using RecvPkgFn = std::function<void(const std::string &wid, std::string data)>;
    explicit SaveXfer(std::wstring dir, Say say);
    ~SaveXfer();
    void set_ram_builder(BuildPkgFn fn);
    void put_pkg(const std::string &wid, std::string data, const std::string &base_hguid = {});
    void set_raw_want(std::string wid, std::string base_hguid, RecvPkgFn on_done);
    void clear_raw_want();
    void feed(std::string_view data, const Send &send);
    void feed_checked(std::string_view data, const SendOk &send);
    bool feed_checked_cursor(std::string_view data, const SendOk &send, SxSendCursor &cursor, double now,
                             int64_t alloc_rate_bps);
    void tick(double now, const Send &send);
    void tick_checked(double now, const SendOk &send);
    SxStats stats;

    static void serve(const std::string &wid, const std::string &pkg, uint32_t crc, const js::V &obj, const Send &send,
                      SxStats &stats);
    static bool serve_checked(const std::string &wid, const std::string &pkg, uint32_t crc, const js::V &obj,
                              const SendOk &send, SxStats &stats, int max_chunks = SX_WIN);
    bool busy(double now) const
    {
        return (has_want_ && want_id_.rfind("done:", 0) != 0 && (now - std::max(last_recv_, start_at_)) < 10.0) ||
               (last_serve_at_ > 0.0 && (now - last_serve_at_) < 5.0);
    }

  private:
    std::wstring p(const wchar_t *name) const;
    void load_pkg();
    void on_want(const js::V &obj, const SendOk &send);
    bool on_want_cursor(const js::V &obj, const SendOk &send, SxSendCursor &cursor, double now, int64_t alloc_rate_bps);
    void reset();
    void start(const js::V &info);
    void save_map();
    void finish();
    void on_info(const js::V &obj);
    void on_chunk(std::string_view data);
    std::wstring dir_;
    Say say_;
    bool has_want_ = false;
    std::string want_id_;
    std::string want_base_hguid_;
    double want_chk_ = 0;
    bool has_info_ = false;
    bool map_dirty_ = false;
    uint64_t size_ = 0;
    uint32_t crc_ = 0;
    uint64_t ch_ = 0;
    uint64_t n_ = 0;
    std::string head_;
    std::vector<uint8_t> got_;
    uint64_t remaining_ = 0;
    uint64_t expected_wid_ = 0;
    bool expected_ok_ = false;
    double last_recv_ = 0, last_stall_ = 0, start_at_ = 0, last_serve_at_ = 0;
    std::map<uint64_t, double> asked_;
    int cwnd_ = SX_WIN_INIT;
    int cwnd_cap_ = SX_WIN;
    int cwnd_acc_ = 0;
    double retry_s_ = SX_RETRY;
    double retry_floor_ = SX_RETRY;
    double rtt_est_ = 0.0;
    double last_cut_ = -1e9;
    double want_backoff_ = 0.0;
    double info_req_at_ = -1e9;
    uint64_t info_req_n_ = 0;
    void *part_ = nullptr;
    double next_want_ = 0, map_at_ = 0, last_info_ask_ = 0;
    bool has_pkg_ = false;
    std::string pkg_;
    std::shared_ptr<const std::string> pkg_ptr_;
    int64_t pkg_mtime_ = 0;
    uint64_t pkg_size_ = 0;
    bool has_pkg_id_ = false;
    std::string pkg_id_;
    uint32_t pkg_crc_ = 0;
    int serve_win_ = SX_WIN;
    double serve_until_ = 0.0;
    double serve_backoff_ = 0.0;
    std::string req_id_;
    double req_at_ = 0, now_ = 0;
    BuildPkgFn ram_builder_;
    struct RamPkg
    {
        std::shared_ptr<const std::string> data;
        uint32_t crc = 0;
        uint64_t seq = 0;
    };
    uint64_t ram_seq_ = 0;
    std::unordered_map<std::string, RamPkg> ram_pkgs_;
    bool raw_want_active_ = false;
    std::string raw_want_id_;
    std::string raw_base_hguid_;
    RecvPkgFn on_raw_done_;
    bool mem_mode_ = false;
    std::string mem_buf_;
};

struct SxSendCursor
{
    std::string wid;
    uint64_t wid_n = 0;
    bool wid_ok = false;
    std::shared_ptr<const std::string> pkg;
    uint32_t crc = 0;
    uint64_t total_chunks = 0;
    std::deque<uint32_t> pending;
    std::vector<uint8_t> queued_bm;
    double tokens_b = 0.0;
    double last_refill_at = -1.0;
    double until_at = 0.0;
    double backoff_s = 0.0;
    double last_want_at = -1e9;
    std::vector<uint8_t> sent_bm; // chunks already sent once: a second send is a resend
    uint32_t retx_n = 0;          // resent chunks since the last take_retx()
    uint32_t take_retx()
    {
        const uint32_t n = retx_n;
        retx_n = 0;
        return n;
    }

    void reset();
    bool active() const
    {
        return !pending.empty();
    }
    bool recently_active(double now, double window_s = 0.5) const
    {
        return !pending.empty() || (!wid.empty() && last_want_at > -1e8 && now - last_want_at < window_s);
    }
    bool enqueue(const std::string &w, std::shared_ptr<const std::string> p, uint32_t pkg_crc, const js::V &obj,
                 double now, int64_t alloc_rate_bps, const SaveXfer::SendOk &send);
    void drain(double now, double rate_bps, double max_burst_b, const SaveXfer::SendOk &send, SxStats &stats);
};
} // namespace proto

struct Config
{
    std::string role;
    int listen = 0;
    std::string peer_host;
    int peer_port = 0;
    std::wstring dir;
    double dx = 0;
    double loss = 0;
    std::wstring record;
    int loop_ms = 2;
    bool files = false;
    int maxclients = 1;
    bool local_only = false;
    double slot_silent = 5;
    double slot_left = 60;
    double peer_gap = 0.1;
    std::set<std::string> relay_tags;
    std::string disc_name;
    bool netbin = false;
    std::string wire_ver;
    int wire_chk = 1;
    uint32_t hot_epoch = 0;
    bool hot_retry = false;
    bool proxy_active = false;
    int sx_wan_kbps = 256;
    double delay_ms = 0.0;
    double jitter_ms = 0.0;
    bool reorder = false;
    std::unordered_map<std::string, uint8_t> tag_lanes;
    // Identity this process tells its peer in T_HELLO (called on the net thread). Unset in tests that skip it.
    std::function<link::Ident()> link_self;
    // Join counts kept across a host hot reload: seed read at start, save called after each new join.
    std::string joins_seed;
    std::function<void(const std::string &)> joins_save;
};

struct PoseStamp
{
    int64_t f = 0;
    double t = -1.0;
    double at_s = 0.0; // receiver arrival time in nola::diag::now() epoch
    double x = 0.0, y = 0.0, z = 0.0;
    double vx = 0.0, vy = 0.0;
    float yaw = 0.0f, pt = 0.0f;
    uint64_t sid_hash = 0;
    int pid = -1;
    bool has_pos = false;
};
static_assert(std::is_trivially_copyable_v<PoseStamp>, "PoseStamp must stay trivially copyable POD");

uint64_t sid_hash_xxh64(std::string_view sid);

struct RosterEnt
{
    int pid = 0;
    std::string sid;
    std::string st;
    std::string addr;
};

struct Roster
{
    bool hub = false;
    bool full = false;
    int you = -1;
    int max = 1;
    uint64_t seq = 0;
    std::vector<RosterEnt> peers;
    std::string world;
};

std::set<std::string> relay_tags_d1(std::string_view tsv);
std::unordered_map<std::string, uint8_t> tag_lanes_d1(std::string_view tsv);
std::string x1_relay(std::string_view x1, const std::set<std::string> &keep);

struct Stats
{
    uint64_t sent = 0, bytes = 0, rx_bytes = 0, big = 0, maxlen = 0, recv = 0, lost = 0, senderr = 0, badlocal = 0,
             badpeer = 0, written = 0;
    uint64_t hdr_lost = 0, out_coalesce = 0;
    double hdr_iat_max_ms = 0, hdr_tx_gap_max_ms = 0, hdr_jitter_ms = 0, rtt_ms = -1.0;
    uint64_t stale = 0, apps = 0, npcs = 0;
    uint64_t tot_sent = 0, tot_recv = 0, tot_written = 0;
    uint64_t byes_rx = 0, byes_tx = 0;
    uint64_t peer_tx = 0, roster_tx = 0, full_tx = 0, peer_rx = 0, roster_rx = 0, full_rx = 0, app_fwd = 0;
    uint64_t disc_rx = 0, disc_tx = 0;
    uint64_t tag_drop = 0, last_drop = 0; // optional x1 tags removed by the all-tag budget
    uint64_t frag_tx_msg = 0, frag_tx_dg = 0, frag_rx_ok = 0, frag_rx_drop = 0;
    uint64_t p0_tx = 0, p1_tx = 0, p2_tx = 0, p2_starve_saves = 0;
    uint64_t rxmax = 0; // largest datagram received (non-hub: the single peer)
    uint64_t dg_n[proto::DG_TYPES] = {}, dg_max[proto::DG_TYPES] = {};
    int x1budget[proto::MAXV] = {}; // per-view x1 byte budget measured from that peer
    int conns = 0;
    bool bound = false;
    double last_rx = -1;
    double last_in = -1;
    double view_last_rx_age[proto::MAXV] = {-1, -1, -1, -1};
    bool view_peer_lanes[proto::MAXV] = {};
    bool view_peer_loading[proto::MAXV] = {};
    bool sx_busy = false;
    bool wire_mismatch = false;
    bool wire_retrying = false;
    bool wire_hello_ok = false;
    double wire_retry_age = 0;
    std::string wire_peer;
};

using LogFn = std::function<void(const std::string &)>;
using LogLvlFn = std::function<void(uint8_t, const std::string &)>;

class Net
{
  public:
    Net();
    ~Net();
    Net(const Net &) = delete;
    Net &operator=(const Net &) = delete;
    void set_log_lvl(LogLvlFn fn);
    bool start(const Config &c, LogFn log);
    void stop();
    bool running() const;
    void put_out(std::string text);
    void put_world(std::string w);
    bool take_in(std::string &text, uint64_t &seq);
    bool take_in(int view, std::string &text, uint64_t &seq);
    bool peek_in(std::string &text, uint64_t &seq);
    size_t drain_poses(int view, PoseStamp *out, size_t max_out);
    bool bye(int wait_ms);
    bool take_bye(uint64_t &seen, std::string &sid, bool *real = nullptr);
    bool take_bye(int view, uint64_t &seen, std::string &sid, bool *real = nullptr);
    Roster roster() const;
    bool hub() const;
    Stats stats() const;
    // What the peer on `view` said in T_HELLO (host: the client on that hub slot; client: the host on view 0).
    // Kept apart from Stats so the per-frame stats copy does not carry the id strings.
    bool peer_link(int view, link::PeerLink &out) const;
    int x1_budget(int view) const;
    const Config &config() const;
    void set_netbin(bool on);
    bool netbin() const;
    void set_hot_retry(bool on);
    void notify_reloading();
    void set_link_metrics(int pid_or_0, int ping_ms, float quality_min);
    void set_link_metrics_port(uint16_t peer_port, int ping_ms, float quality_min, bool proxy_active = true);
    using SxBuildFn = proto::SaveXfer::BuildPkgFn;
    using SxRecvFn = proto::SaveXfer::RecvPkgFn;
    void set_sx_ram_builder(SxBuildFn fn);
    void put_sx_pkg(std::string wid, std::string data, std::string base_hguid = {});
    void set_sx_raw_want(std::string wid, std::string base_hguid, SxRecvFn on_done);
    void clear_sx_raw_want();
    void clear_sx_pending();
    void set_local_in_world(bool live);
    void mark_npc_bin_dirty();

  private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

namespace disc
{
struct Info
{
    std::string name, id, wire;
    int n = 1, max = 2, port = 0;
    bool hub = false;
    bool ready = true;
};
struct Host
{
    std::string ip, name, id, wire;
    int port = 0, n = 0, max = 0;
    bool hub = false;
    bool ready = true;
    double ms = 0;
    bool full() const
    {
        return max > 0 && n >= max;
    }
    std::string addr() const
    {
        return ip + ":" + std::to_string(port);
    }
};
struct Target
{
    std::string ip;
    int port = 0;
};
std::string probe(int64_t nonce);
bool is_probe(std::string_view dg, int64_t &nonce);
std::string reply(const Info &i, int64_t nonce);
bool parse_reply(std::string_view dg, Host &out, int64_t &nonce);
bool add_host(std::vector<Host> &v, const Host &h);
int pick(const std::vector<Host> &v, const std::vector<std::string> &pref);
bool parse_addr(std::string_view s, std::string &ip, int &port);
std::vector<Target> targets(const std::vector<int> &ports, const std::vector<Target> &extra, bool bcast);
std::vector<Host> run(const std::vector<Target> &t, int wait_ms, std::string *err);
} // namespace disc

double clock_s();
std::string narrow(const std::wstring &w);
std::wstring widen(const std::string &s);
} // namespace s2r
