#pragma once
#include "s2x.h"
#include "nola_strmap.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace x0::in
{
bool lua_tonumber(std::string_view s, Val &out);
std::string lua_num_str(double v);
std::string lua_num_str_or_int(double v);
std::string w2u(std::wstring_view w);
std::wstring u2w(std::string_view s);

struct FlagEnt
{
    Val def;
    Val v;
    std::string scope;
    bool lua_known = false;
    bool has_def = false;
    bool hc = false;
    bool priv = false;
    std::atomic<uint8_t> ak{0};
    std::atomic<int64_t> ai{0};
    std::atomic<double> ad{0.0};
    FlagEnt() = default;
    FlagEnt(const FlagEnt &o)
        : def(o.def), v(o.v), scope(o.scope), lua_known(o.lua_known), has_def(o.has_def), hc(o.hc), priv(o.priv)
    {
        sync_atomics();
    }
    FlagEnt &operator=(const FlagEnt &o)
    {
        if (this != &o)
        {
            def = o.def;
            v = o.v;
            scope = o.scope;
            lua_known = o.lua_known;
            has_def = o.has_def;
            hc = o.hc;
            priv = o.priv;
            sync_atomics();
        }
        return *this;
    }
    void sync_atomics()
    {
        ai.store(v.k == Val::nil ? 0 : v.integer(), std::memory_order_relaxed);
        ad.store(v.k == Val::nil ? 0.0 : v.num(), std::memory_order_relaxed);
        ak.store((uint8_t)v.k, std::memory_order_release);
    }
};
struct FlagLine
{
    std::string k;
    std::string v;
    int line = 0;
};
std::vector<FlagLine> parse_flags_text(std::string_view text);

using nola::StringEq;
using nola::StringHash;

struct Flags
{
    nola::StrMap<FlagEnt> m;
    std::map<std::string, Val> own;
    std::map<std::string, Val> ad;
    std::string last_dup_sig;
    std::vector<std::pair<std::string, std::string>> dup_defaults;
    Flags() = default;
    Flags(const Flags &) = default;
    Flags(Flags &&) = default;
    Flags &operator=(const Flags &o);
    Flags &operator=(Flags &&o) noexcept;
    FlagEnt &ent(std::string_view k);
    const Val *find(std::string_view k) const;
    void set_default(std::string_view k, const Val &v, bool lua_known);
    int apply_text(std::string_view text, std::vector<std::string> *logs, bool all = false);
    bool set(std::string_view k, const Val &v, std::vector<std::string> *logs, std::string_view why);
    bool reset_to_default(std::string_view k, std::vector<std::string> *logs, std::string_view why);
    int hc_adopt(std::string_view rest, const std::string &hc_keys, std::vector<std::string> *logs,
                 const std::string &peer_id, std::string &sum_key);
    void hc_give_back(std::string_view why, std::string_view only, std::vector<std::string> *logs);
    std::string hc_keys() const;
};
extern std::recursive_mutex g_flags_mu;
Flags &flags();
void flags_reset();
std::string hc_keys();
bool load_default_tables(Flags &f, std::vector<std::string> *logs);
int flags_role_switch(Flags &f, const std::string &to, std::vector<std::string> *logs);

using FlagNotify = std::function<void(const std::string &, const Val &, const Val &)>;
void flags_set_notify(FlagNotify n);

struct HcAdoptHook
{
    std::function<bool(const std::string &, Val &)> get_own;
    std::function<void(const std::string &, const Val &)> set_own;
};
void flags_set_hc_hook(HcAdoptHook h);

struct TagSpan
{
    std::string_view tag;
    std::string_view pay;
    size_t begin = 0;
    size_t end = 0;
};
std::vector<TagSpan> x1_tags(std::string_view x1);
bool x1_first(std::string_view x1, std::string_view tag, std::string &out);
std::string_view x1_lead(std::string_view x1);
std::string x1_strip(std::string_view x1, const std::set<std::string> &tags, bool strip_lead);
std::vector<std::string_view> split_nonempty(std::string_view s, char sep);

bool json_str(std::string_view head, std::string_view key, std::string &out, size_t *vb = nullptr,
              size_t *ve = nullptr);
bool json_num(std::string_view head, std::string_view key, double &out);
std::string_view snap_head(std::string_view text);
bool parse_snap(std::string_view text, Snap &s);
bool parse_snap(std::string_view text, Snap &s, std::string_view *apps_slice, size_t *x1_vb = nullptr,
                size_t *x1_ve = nullptr);
struct App
{
    std::string a, mesh, parts, mats, statics;
};
std::vector<App> parse_apps(std::string_view text);
std::vector<App> parse_apps_slice(std::string_view slice);
uint32_t djb2(std::string_view s);
std::string hash_hex(std::string_view s);

struct NetRel
{
    struct Q
    {
        std::string k;
        double at = 0;
        int64_t o = 0;
        int64_t n0 = 0;
        int64_t cur_n = 0;
        bool done = false, run = false, inq = false, rs = false, inc = false;
    };
    struct Hold
    {
        std::string k;
        double at = 0;
    };
    int64_t n = 0, ack = 0, ins = 0;
    nola::StrMap<Q> p;
    std::vector<std::pair<std::string, int64_t>> q;
    nola::StrMap<double> seen;
    std::vector<Hold> hold;
    bool has_pid = false;
    std::string pid;
    bool acked = false;
    std::string ack_out;
    bool has_raw = false;
    bool merged_is_raw = false;
    std::string raw, merged;
    double raw_t = 0, prune_at = -1e9, as_ka_at = -1e9;
    struct S
    {
        int rs = 0, rin = 0, dup = 0, gone = 0;
        double at = 0;
    } s;
    std::vector<std::string> *logs = nullptr;
    bool inited = false;
    bool sess(const std::string *peer_id);
    std::string x1in(const std::string &x1, double now, const std::string *peer_id, bool peer_ok,
                     const std::string &my_nonce, double hold_s, double seen_s, bool nrdoor);
    std::string out(const std::string &s, double now, const std::string &remote_x1, const std::string *peer_id,
                    bool peer_ok, const std::string &my_nonce, double mx, int per, double hold_s, double seen_s,
                    bool nrdoor);
};
bool nr_tag(std::string_view t, bool nrdoor);

struct PeerMirror
{
    Peer p;
    bool has_first = false;
    bool first_is_t = false;
    double first_t = 0;
    bool bye_has = false;
    std::string bye_sid;
    bool iw_loading = false; // the view's peer last sent iw=0 (loading); set from the net side each update
    void update(const Snap &s, double now, double silent_s, double left_s, const std::string &my_nonce);
    void on_bye(double now, const std::string &sid, bool real);
    void on_local_end(double now);
};

// Re-arm state for a row or bridge callback taken off by errmax. Each automatic re-arm waits kRearmBackoff[rearms]
// seconds; after kMaxRearms re-arms the next trip is permanent until x0::rearm_all() clears it.
inline constexpr double kRearmBackoff[3] = {5.0, 15.0, 60.0};
inline constexpr int kMaxRearms = 3;
struct Rearm
{
    bool perm = false;
    int rearms = 0;
    double offAt = 0;
    double nextRearmAt = 0;
    double cleanSince = 0; // 0 = not in a clean window
};

// Empty, "all" or null matches every module.
inline bool rearm_match(Mod m, const char *modFilter)
{
    const std::string_view f = modFilter ? modFilter : "";
    return f.empty() || f == "all" || f == mod_name(m);
}
// Clears trip and re-arm history of one entry; returns whether it was off.
inline bool rearm_clear(bool &off, int &errs, Rearm &ra)
{
    const bool was = off;
    off = false;
    errs = 0;
    ra = Rearm{};
    return was;
}

struct Row
{
    Mod m;
    std::string name;
    Rate r;
    std::function<void()> fn;
    int order = 0x7fffffff;
    double acc = 0;
    int64_t n = 0;
    double ms = 0, mx = 0;
    int over = 0, errs = 0;
    int64_t dn = 0;
    double dms = 0, dmx = 0;
    int dover = 0;
    bool off = false;
    Rearm rs;
};
struct Sched
{
    std::deque<Row> rows;
    std::vector<size_t> run;
    struct After
    {
        Mod m;
        double at;
        std::function<void()> fn;
    };
    std::vector<After> afters;
    std::mutex qmu;
    std::deque<std::function<void()>> posted;
    int64_t dropped = 0;
    double last = -1, a50 = 0, a100 = 0, a1000 = 0, aIo = 0, a250 = 0, a500 = 0;
    bool ioUrgent = false;
    double ioUrgentAt = -1e9;
    int64_t ioUrgentN = 0;
    std::string ioUrgentWhy;
    bool ioUrgentP0 = false;
    double ioUrgentP0At = -1e9;
    int64_t ioUrgentP0N = 0;
    std::string ioUrgentP0Why;
    int errmax = 5;
    std::vector<std::string> *logs = nullptr;
    std::function<bool(Mod)> active;
    std::function<double()> clock;
    std::string topName;
    double topMs = 0;
    void note_top(const std::string &name, double ms)
    {
        if (ms > topMs)
        {
            topMs = ms;
            topName = name;
        }
    }
    double sehDrainAt = -1e9;
    void tick(double now);
    bool guard(const char *what, Mod m, int &errs, bool &off, const std::function<void()> &fn, Rearm *ra = nullptr);
};
Sched &sched();

struct RefFindRow
{
    std::string cls;
    int64_t calls = 0, hits = 0, last_n = 0;
    double ms = 0, max_ms = 0;
};
struct RefPerf
{
    int64_t hdrop = 0, pe_fail = 0, no_fn = 0;
    int64_t find_calls = 0, find_hits = 0;
    double find_ms = 0, find_max_ms = 0;
    std::vector<RefFindRow> top_finds;
    size_t cache_all = 0, cache_first = 0, cache_path = 0, cache_fn = 0, cache_po = 0;
    int64_t uobjects = 0;
};
using RefPerfFn = RefPerf (*)(bool reset_win);
RefPerfFn &ref_perf_fn();

struct NatStepPerf
{
    const char *name = "";
    int64_t dn = 0, n = 0;
    double dms = 0, dmx = 0, ms = 0, mx = 0;
    int dover = 0, over = 0;
    int64_t exc = 0;
};
struct NatPerfInfo
{
    bool ok = false;
    double last_ms = 0;
    const char *last_top = "-";
    double last_top_ms = 0;
    std::vector<NatStepPerf> steps;
    int64_t pe_fail = 0, no_fn = 0;
    int host_npcs = 0, copies_live = 0, copies_dead = 0, copies_parked = 0;
    int64_t cp_cap_hits = 0;
};
using NatPerfFn = NatPerfInfo (*)(bool reset_win);
using NatFrameFn = double (*)(const char *&top_name, double &top_ms);
NatPerfFn &nat_perf_fn();
NatFrameFn &nat_frame_fn();
void record_phase(const char *name, double ms);
void perf_reset_window();
std::string perf_window_line(bool reset_win);
std::string sys_line();
std::string perf_report(std::string_view sub);
using NetStatusFn = std::string (*)();
NetStatusFn &net_status_fn();
NetStatusFn &steam_status_fn();
NetStatusFn &eos_status_fn();
NetStatusFn &detour_status_fn();
using ConsoleHandleFn = bool (*)(std::string_view full, std::string *reply);
ConsoleHandleFn &console_handle_fn();

struct ModEnt
{
    Mod m;
    const char *id;
    void (*init)();
};
std::vector<ModEnt> &mod_regs();
int order_of(std::string_view row);
void run_mod_inits();

struct LogSink
{
    std::function<void(const std::string &)> out;
    std::function<void(LogLevel, const std::string &)> out_lvl;
};
LogSink &log_sink();
void sink_init();
void log_direct(LogLevel lvl, std::string_view text);
void sync_log_flags();
void set_role_for_test(const std::string &r, const std::wstring &dir);
void set_overlay_dirs_for_test(const std::wstring &mod_dir, const std::wstring &mods_pak_dir);
void reset_overlay_for_test();
std::string overlay_pak_sig();
// True when mod paks are mounted but no pack_data overlay matches them (sync_modpack not re-run).
bool overlay_stale();
int nola_pak_schema();
std::string nola_pak_status();
bool dev_locked(std::string_view k);

bool tsv_parse(std::string_view text, std::vector<TsvRow> &rows, std::string *err);
std::string tsv_unescape(std::string_view v);

struct Cfg
{
    bool netrel = false;
    bool nrdoor = false;
    double netrelmax = 120, netrelhold = 6, netrelseen = 300, peersilent = 5, netlockkeep = 0, peerleft = 60;
    bool peerbye = true;
    bool iostamp = true;
    int netrelper = 40, appsper = 2;
};
Cfg bridge_cfg();

struct PoseSample
{
    int64_t f = 0;
    double t = -1.0;
    double at_s = 0.0;
    double x = 0.0, y = 0.0, z = 0.0;
    double vx = 0.0, vy = 0.0;
    float yaw = 0.0f, pt = 0.0f;
    uint64_t sid_hash = 0;
    int pid = -1;
    bool has_pos = false;
};

struct Bridge
{
    // Lock order: mu, then slow_mu(), then the peer aux store mutex. Never held across a producer or consumer
    // call: those re-enter the bridge through look_put, own_tag, on_tag and friends.
    std::mutex mu;
    // Callback lists only grow at the tail, and deque push_back keeps existing elements in place. Walkers read the
    // size once, then fetch each entry by index under mu, so a callback may register new ones mid-walk.
    template <class T> size_t cb_size(const std::deque<T> &dq)
    {
        std::lock_guard<std::mutex> g(mu);
        return dq.size();
    }
    template <class T> T &cb_at(std::deque<T> &dq, size_t i)
    {
        std::lock_guard<std::mutex> g(mu);
        return dq[i];
    }
    struct View
    {
        struct X1Span
        {
            uint32_t tb = 0, tl = 0, pb = 0, pl = 0;
        };
        Snap snap;
        std::vector<X1Span> x1_idx;
        std::string last_in_text;
        std::string merged_text;
        bool has_merged = false;
        bool pending = false;
        PeerMirror peer;
        NetRel nr;
        uint64_t bye_seen = 0;
        std::string mb_last;
        std::set<std::string> rneed;
        std::vector<std::string> app_keys;
        int sess_seen = 0;
        bool new_sess = false;
        static constexpr size_t kPoseCap = 16;
        PoseSample pose_q[kPoseCap]{};
        size_t pose_head = 0;
        size_t pose_len = 0;
        uint64_t snap_sid_hash = 0;
        uint64_t last_pose_sid_hash = 0;
        double last_pose_t = -1.0;
        double last_pose_at = -1.0;
        bool has_last_pose = false;
    };
    std::array<View, kMaxClients> vw;
    Snap &snap = vw[0].snap;
    std::string &last_in_text = vw[0].last_in_text;
    std::string &merged_text = vw[0].merged_text;
    bool &has_merged = vw[0].has_merged;
    bool &pending = vw[0].pending;
    std::string my_x1;
    std::vector<std::string> vx1;
    std::string nonce;
    PeerMirror &peer = vw[0].peer;
    NetRel &nr = vw[0].nr;
    Roster ros;
    struct Own
    {
        Mod m;
        std::string tag;
        Producer p;
        std::string cache;
        bool has = false;
        int errs = 0;
        bool off = false;
        Rearm rs;
        ProducerV pv;
        std::array<std::string, kMaxClients> vcache;
        std::array<bool, kMaxClients> vhas{};
        uint64_t wireBytes = 0, wireBytesWin = 0;
    };
    std::deque<Own> own;
    struct OwnV
    {
        Mod m;
        std::string tag;
        ProducerV p;
        std::array<std::string, kMaxClients> cache;
        std::array<bool, kMaxClients> has{};
        int errs = 0;
        bool off = false;
        Rearm rs;
        uint64_t wireBytes = 0, wireBytesWin = 0;
    };
    std::deque<OwnV> ownv;
    double wireWinAt = 0.0;
    struct Con
    {
        Mod m;
        std::string tag;
        Consumer c;
        int errs = 0;
        bool off = false;
        Rearm rs;
    };
    std::deque<Con> cons;
    struct ConV
    {
        Mod m;
        std::string tag;
        ConsumerV c;
        int errs = 0;
        bool off = false;
        Rearm rs;
    };
    std::deque<ConV> consv;
    struct SnapCb
    {
        Mod m;
        std::function<void(const Snap &)> c;
        int errs = 0;
        bool off = false;
        Rearm rs;
    };
    std::deque<SnapCb> snapcbs;
    struct SessCb
    {
        Mod m;
        std::function<void(int, const Peer &)> c;
        int errs = 0;
        bool off = false;
        Rearm rs;
    };
    std::deque<SessCb> sesscbs;
    struct LApp
    {
        std::string text, h, js;
        double sent = -100, used = -100;
    };
    std::map<std::string, LApp> lapps;
    struct RApp
    {
        std::string parts;
        double at = 0;
    };
    std::map<std::string, RApp> rapps;
    std::map<std::string, double> need;
    std::set<std::string> rneed;
    std::string put_text, put_h;
    int64_t outs = 0, ins = 0, outfail = 0;
    std::vector<std::string> logs;
    struct LocalIn
    {
        bool ok = false;
        double x = 0, y = 0, z = 0, vx = 0, vy = 0, yaw = 0, pt = 0;
        double at = 0;
    };
    LocalIn last_local;
    std::string sid;
    int64_t f = 0;
    double proto_log_at = -100;
    std::string proto_err;
    int64_t nopawn = 0, noin = 0, reads = 0;
    std::string top_prod_name;
    double top_prod_ms = 0;
    std::string top_con_name;
    double top_con_ms = 0;
    struct Mbox
    {
        std::function<bool()> on;
        std::function<void(std::string)> put;
        std::function<bool(std::string &)> get;
        std::function<bool(uint64_t &, std::string &, bool &)> bye;
        std::function<bool(int, std::string &)> vget;
        std::function<bool(int, uint64_t &, std::string &, bool &)> vbye;
        std::function<bool(Roster &)> roster;
        std::function<int(int)> budget;
        std::function<size_t(int, PoseSample *, size_t)> vpose;
    };
    Mbox mbox;
    uint64_t &bye_seen = vw[0].bye_seen;
    std::string &mb_last = vw[0].mb_last;
    int views_n() const;
    // A view with no live peer is neither in-world nor loading.
    bool iw_in_world(int view) const
    {
        return view >= 0 && view < views_n() && vw[(size_t)view].peer.p.live && !vw[(size_t)view].peer.iw_loading;
    }
    bool iw_loading(int view) const
    {
        return view >= 0 && view < views_n() && vw[(size_t)view].peer.p.live && vw[(size_t)view].peer.iw_loading;
    }
    bool hub_host() const;
    int view_pid(int v) const;
    void roster_step(double now);
    std::string personal(int v) const;
    const Own *pseudo(std::string_view tag) const;
    const std::string &make_x1(double now);
    const std::string &make_x1(double now, const Cfg &c);
    std::string wire_top_tags(double now, size_t n);
    void wire_window_rotate(double now);
    std::string make_body(const LocalIn &L, double now);
    std::string make_body(const LocalIn &L, double now, const Cfg &c);
    bool io_step(const LocalIn &L, double now);
    // Frame-rate receive drain: only queued mailbox datagrams, never the disk
    // bridge file and never the 30 Hz io_step timers or transmit path.
    bool io_rx_drain_fast(double t);
    bool drain_pose_ring(int v);
    size_t drain_view_poses(int v, PoseSample *out, size_t max_out);
    void run_producers_p0();
    std::string make_x1_p0(double now, const Cfg &c);
    std::string make_body_p0(const LocalIn &L, double now, const Cfg &c);
    bool io_step_p0(double now);
    std::string take_in(const std::string &text, double now, bool &changed);
    std::string take_in_view(int v, const std::string &text, double now, bool &changed);
    std::string take_in_view(int v, const std::string &text, double now, bool &changed, const Cfg &c);
    bool touch_idle_view(int v, double now, const Cfg &c);
    void touch_idle_locked(View &w, double now, const Cfg &c);
    void run_producers();
    int rearm(const char *modFilter);
    void dispatch();
    void dispatch_view(int v);
    std::string needs_out(double now);
    std::string apps_out(double now, int appsper);
    std::string apps_out(double now, int appsper, int &count);
    bool pseudo_lead(std::string_view tag) const
    {
        return tag == "@W";
    }
    ~Bridge();
};
Bridge &bridge();
size_t slow_map_size_for_test();
bool owner_ported(std::string_view tag);

using WorldEpochFn = uint64_t (*)();
WorldEpochFn &world_epoch_fn();

bool write_atomic(const std::wstring &path, std::string_view bytes);
bool read_all(const std::wstring &path, std::string &out);
bool off_game_thread();
using GtAssertFn = void (*)(const char *site, uint32_t tid, uint32_t gt);
void set_gt_assert_handler(GtAssertFn fn);
void set_game_thread_for_test(uint32_t tid);
bool data_res(std::string_view name, std::string &out);
std::vector<std::string> data_res_names();
std::string cmd_run(const std::string &line);
std::string cmd_run_args(const std::vector<std::string> &args);
void cmd_poll();
void flags_poll(double now, bool force);
std::string status_text(std::string_view mod);
void x0_tick_frame();
void x0_tick_end();
void io_tick();
bool coop_lua_seen();
void nat_after_read();
void nat_feed_tick();
void state_tick();
std::string state_json(bool in_world, const double *hp, const double *mx, const bool *alive, const std::string *level,
                       const bool *paused);
void hooks_tick();
void keys_tick();

struct SlotView
{
    bool ok = false;
    const void *obj = nullptr;
    int32_t serial = 0;
    bool dead = false;
    const void *cls = nullptr;
    uint64_t name = 0;
};
namespace tut
{
bool available();
int show(const std::string &body, const std::string &title, std::string &why);
bool set(const std::string &body);
bool mine();
void release();
void tick();
std::string status();
} // namespace tut

inline bool ref_check(const Ref &r, const SlotView &s)
{
    if (!r.raw || r.idx < 0 || !s.ok)
        return false;
    if (s.obj != r.raw)
        return false;
    if (r.serial != 0 && s.serial != r.serial)
        return false;
    if (s.dead)
        return false;
    if (!s.cls)
        return false;
    if (s.name != r.name)
        return false;
    return true;
}
} // namespace x0::in
