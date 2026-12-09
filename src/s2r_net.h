#pragma once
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
            enum T : uint8_t { null = 0, boolean, integer, real, string, array, object } t = null;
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
            bool is_num() const { return t == boolean || t == integer || t == real; }
            double num() const;
            const V* get(std::string_view k) const;
            V* get(std::string_view k);
            void set(std::string_view k, V v);
            bool pop(std::string_view k, V* out = nullptr);
        };
        bool parse(std::string_view text, V& out, std::string* err = nullptr);
        void dump(const V& v, std::string& out, bool compact);
        std::string dumps(const V& v, bool compact);
        std::string float_repr(double x);
        std::string py_repr(const V& v);
        std::string py_str(const V& v);
        bool py_eq(const V& a, const V& b);
        bool py_lt(const V& a, const V& b, bool* type_error = nullptr);
        bool key_of(const V& v, std::string& out);
        bool utf8_valid(std::string_view s);
    }

    namespace z
    {
        std::string compress(std::string_view data, int level = 6);
        bool decompress(std::string_view data, std::string& out, std::string* err = nullptr, size_t max_out = ((size_t)64 << 20));
        uint32_t crc32(std::string_view data, uint32_t crc = 0);
        uint32_t adler32(std::string_view data, uint32_t a = 1);
    }

    namespace proto
    {
        constexpr int PROTO = 2;
        constexpr uint8_t T_HDR = 1, T_NPC = 2, T_APP = 3, T_SXW = 4, T_SXI = 5, T_SXC = 6, T_BYE = 7, T_PEER = 8, T_ROSTER = 9, T_FULL = 10, T_DISC = 11, T_DISCR = 12, T_FRAG = 13;
        constexpr int MAXV = 4;
        constexpr size_t MTU_SAFE = 1150; // wire datagram size cap when peer supports T_FRAG (diagnostic threshold otherwise; fits EOS 1170 B + VPN/PPPoE)
        constexpr int DG_TYPES = 14;
        constexpr size_t FRAG_HDR = 10; // "S2" | PROTO | T_FRAG | u32 msg_id (LE) | u8 idx | u8 total
        constexpr size_t FRAG_SLICE = MTU_SAFE - FRAG_HDR; // 1140 B max payload per TX wire fragment
        constexpr size_t FRAG_SLICE_RX_MAX = 1190; // RX accepts legacy 1200 B MTU peers (1200 - FRAG_HDR)
        constexpr uint8_t FRAG_MAX_PARTS = 64;
        constexpr int FRAG_RING_SLOTS = 8;
        constexpr double FRAG_TTL = 0.25;

        inline bool is_frag(std::string_view dg)
        {
            return dg.size() >= 4 && dg[0] == 'S' && dg[1] == '2' && (uint8_t)dg[2] == PROTO && (uint8_t)dg[3] == T_FRAG;
        }
        bool frag_split(std::string_view dg, uint32_t msg_id, std::vector<std::string>& out);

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
            int feed(std::string_view dg, double now, std::string& out);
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
        constexpr int SX_WIN = 256;
        constexpr int SX_WIN_MIN = 8;
        constexpr int SX_WIN_INIT = 48;
        constexpr double SX_GAP = 0.025;
        constexpr double SX_RETRY = 0.6;
        constexpr double SX_RETRY_MAX = 3.0;
        constexpr double SX_BACKOFF_MAX = 0.5;
        constexpr double SX_REQ_LIVE = 10.0;

        std::string pack(uint8_t typ, const js::V& obj);
        enum class Unpack : uint8_t { ok = 0, v1, unknown, version, corrupt };
        Unpack unpack(std::string_view data, uint8_t& typ, js::V& obj, std::string& err);

        struct AppCache
        {
            std::unordered_map<std::string, js::V> map;
            std::unordered_map<std::string, std::string> packed;
            std::vector<std::string> order;
            bool has(const std::string& key) const { return map.count(key) != 0; }
            void put(const std::string& key, js::V v);
            size_t size() const { return map.size(); }
        };

        class Sender
        {
          public:
            enum class Err : uint8_t { none = 0, json, proto, shape };
            Err split(std::string_view txt, double now, const AppCache& have, std::vector<std::string>& out, std::string& msg);
            Err split_n(std::string_view txt, double now, const std::vector<const AppCache*>& haves, std::vector<std::string>& common, std::vector<std::string>& hdrs,
                        std::string& msg, const std::vector<std::string>* strip_tags = nullptr, int* budget_dropped = nullptr, bool utf8_checked = false,
                        const std::vector<bool>* no_budget = nullptr);
            const std::set<std::string>& local_need() const { return local_need_; }
            const std::string& sid() const { return sid_; }

            // Diagnostic only (P1.1a): x1 lengths and per-tag payload maxima per header index.
            size_t x1_len(int i) const { return i >= 0 && i < MAXV ? x1_len_[(size_t)i] : 0; }
            const std::map<std::string, size_t>& x1_tags(int i) const { return x1_tags_[(size_t)(i < 0 ? 0 : i >= MAXV ? MAXV - 1 : i)]; }
            void reset_x1_tags()
            {
                for (auto& m : x1_tags_) m.clear();
                x1_len_.fill(0);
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
            std::array<std::map<std::string, size_t>, MAXV> x1_tags_{};
            std::array<size_t, MAXV> x1_len_{};
            std::array<uint64_t, MAXV> hdr_wseq_{};
        };

        class Assembler
        {
          public:
            enum class Err : uint8_t { none = 0, proto, corrupt };
            Err feed(std::string_view data, double now, std::string& msg, uint8_t* typ_out = nullptr);
            bool render(const std::set<std::string>& local_need, double now, double dx, std::string& out, int pid = -1);
            AppCache apps;
            size_t npc_count() const { return npcs_.size(); }
            const js::V* hdr() const { return has_hdr_ ? &hdr_ : nullptr; }
            uint64_t stale = 0;
            uint64_t hdr_n = 0;
            uint64_t hdr_lost = 0;
            double hdr_iat_max_ms = 0;
            double hdr_jitter_ms = 0;
            void reset_win_metrics() { hdr_lost = 0; hdr_iat_max_ms = 0; }

          private:
            struct Npc
            {
                js::V sid;
                js::V f;
                js::V n;
                double at = 0;
            };
            bool has_hdr_ = false;
            bool has_ws_ = false;
            int64_t last_ws_ = 0;
            double last_hdr_at_ = -1;
            double last_iat_ms_ = 0;
            js::V hdr_;
            std::unordered_map<std::string, Npc> npcs_;
        };

        struct SxStats
        {
            uint64_t sent = 0, recv = 0, done = 0, crcbad = 0, req = 0;
            uint64_t dup = 0, stale = 0, bad = 0, crc_retry = 0;
            uint64_t got = 0, n = 0, asked = 0;
            bool any() const { return sent || recv || done || crcbad || req || dup || stale || bad || crc_retry || n || asked; }
        };

        class SaveXfer
        {
          public:
            using Send = std::function<void(const std::string&)>;
            using SendOk = std::function<bool(const std::string&)>;
            using Say = std::function<void(const std::string&)>;
            explicit SaveXfer(std::wstring dir, Say say);
            ~SaveXfer();
            void feed(std::string_view data, const Send& send);
            void feed_checked(std::string_view data, const SendOk& send);
            void tick(double now, const Send& send);
            void tick_checked(double now, const SendOk& send);
            SxStats stats;

            static void serve(const std::string& wid, const std::string& pkg, uint32_t crc, const js::V& obj, const Send& send, SxStats& stats);
            static bool serve_checked(const std::string& wid, const std::string& pkg, uint32_t crc, const js::V& obj, const SendOk& send, SxStats& stats, int max_chunks = SX_WIN);

          private:
            std::wstring p(const wchar_t* name) const;
            void load_pkg();
            void on_want(const js::V& obj, const SendOk& send);
            void reset();
            void start(const js::V& info);
            void save_map();
            void finish();
            void on_info(const js::V& obj);
            void on_chunk(std::string_view data);
            std::wstring dir_;
            Say say_;
            bool has_want_ = false;
            std::string want_id_;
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
            double last_recv_ = 0, last_stall_ = 0, start_at_ = 0;
            std::map<uint64_t, double> asked_;
            int cwnd_ = SX_WIN_INIT;
            int cwnd_acc_ = 0;
            double retry_s_ = SX_RETRY;
            double rtt_est_ = 0.0;
            double last_cut_ = -1e9;
            double want_backoff_ = 0.0;
            double info_req_at_ = -1e9;
            uint64_t info_req_n_ = 0;
            void* part_ = nullptr;
            double next_want_ = 0, map_at_ = 0, last_info_ask_ = 0;
            bool has_pkg_ = false;
            std::string pkg_;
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
        };
    }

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
        int loop_ms = 20;
        bool files = false;
        int maxclients = 1;
        bool local_only = false;
        double slot_silent = 5;
        double slot_left = 60;
        double peer_gap = 0.1;
        std::set<std::string> relay_tags;
        std::string disc_name;
    };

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
    std::string x1_relay(std::string_view x1, const std::set<std::string>& keep);

    struct Stats
    {
        uint64_t sent = 0, bytes = 0, rx_bytes = 0, big = 0, maxlen = 0, recv = 0, lost = 0, senderr = 0, badlocal = 0, badpeer = 0, written = 0;
        uint64_t hdr_lost = 0, out_coalesce = 0;
        double hdr_iat_max_ms = 0, hdr_jitter_ms = 0;
        uint64_t stale = 0, apps = 0, npcs = 0;
        uint64_t tot_sent = 0, tot_recv = 0, tot_written = 0;
        uint64_t byes_rx = 0, byes_tx = 0;
        uint64_t peer_tx = 0, roster_tx = 0, full_tx = 0, peer_rx = 0, roster_rx = 0, full_rx = 0, app_fwd = 0;
        uint64_t disc_rx = 0, disc_tx = 0;
        uint64_t tag_drop = 0, last_drop = 0; // optional x1 tags removed by the all-tag budget
        uint64_t frag_tx_msg = 0, frag_tx_dg = 0, frag_rx_ok = 0, frag_rx_drop = 0;
        uint64_t rxmax = 0; // largest datagram received (non-hub: the single peer)
        uint64_t dg_n[proto::DG_TYPES] = {}, dg_max[proto::DG_TYPES] = {};
        int x1budget[proto::MAXV] = {}; // per-view x1 byte budget measured from that peer
        int conns = 0;
        bool bound = false;
        double last_rx = -1;
        double last_in = -1;
    };

    using LogFn = std::function<void(const std::string&)>;
    using LogLvlFn = std::function<void(uint8_t, const std::string&)>;

    class Net
    {
      public:
        Net();
        ~Net();
        Net(const Net&) = delete;
        Net& operator=(const Net&) = delete;
        void set_log_lvl(LogLvlFn fn);
        bool start(const Config& c, LogFn log);
        void stop();
        bool running() const;
        void put_out(std::string text);
        void put_world(std::string w);
        bool take_in(std::string& text, uint64_t& seq);
        bool take_in(int view, std::string& text, uint64_t& seq);
        bool bye(int wait_ms);
        bool take_bye(uint64_t& seen, std::string& sid, bool* real = nullptr);
        bool take_bye(int view, uint64_t& seen, std::string& sid, bool* real = nullptr);
        Roster roster() const;
        bool hub() const;
        Stats stats() const;
        int x1_budget(int view) const;
        const Config& config() const;

      private:
        struct Impl;
        std::unique_ptr<Impl> p_;
    };

    namespace disc
    {
        struct Info
        {
            std::string name, id;
            int n = 1, max = 2, port = 0;
            bool hub = false;
        };
        struct Host
        {
            std::string ip, name, id;
            int port = 0, n = 0, max = 0;
            bool hub = false;
            double ms = 0;
            bool full() const { return max > 0 && n >= max; }
            std::string addr() const { return ip + ":" + std::to_string(port); }
        };
        struct Target
        {
            std::string ip;
            int port = 0;
        };
        std::string probe(int64_t nonce);
        bool is_probe(std::string_view dg, int64_t& nonce);
        std::string reply(const Info& i, int64_t nonce);
        bool parse_reply(std::string_view dg, Host& out, int64_t& nonce);
        bool add_host(std::vector<Host>& v, const Host& h);
        int pick(const std::vector<Host>& v, const std::vector<std::string>& pref);
        bool parse_addr(std::string_view s, std::string& ip, int& port);
        std::vector<Target> targets(const std::vector<int>& ports, const std::vector<Target>& extra, bool bcast);
        std::vector<Host> run(const std::vector<Target>& t, int wait_ms, std::string* err);
    }

    double clock_s();
    std::string narrow(const std::wstring& w);
    std::wstring widen(const std::string& s);
}
