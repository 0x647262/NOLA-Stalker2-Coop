// Hub/peer routing: roster, handshake, fan-out, tag lanes, save-transfer scheduling.
#include "s2r_net_internal.h"

namespace s2r
{
std::set<std::string> relay_tags_d1(std::string_view tsv)
{
    std::set<std::string> out;
    size_t b = 0;
    bool head = true;
    while (b < tsv.size())
    {
        size_t e = tsv.find('\n', b);
        if (e == std::string_view::npos)
            e = tsv.size();
        std::string_view ln = tsv.substr(b, e - b);
        b = e + 1;
        if (!ln.empty() && ln.back() == '\r')
            ln.remove_suffix(1);
        if (head)
        {
            head = false;
            continue;
        }
        std::vector<std::string_view> f;
        size_t s = 0;
        while (true)
        {
            size_t t = ln.find('\t', s);
            if (t == std::string_view::npos)
            {
                f.push_back(ln.substr(s));
                break;
            }
            f.push_back(ln.substr(s, t - s));
            s = t + 1;
        }
        if (f.size() < 4 || f[0].size() < 2 || f[0][0] != 's' || f[1] != "srelay")
            continue;
        if (f[3] == "1")
            out.insert(std::string(f[0].substr(1)));
    }
    return out;
}

std::unordered_map<std::string, uint8_t> tag_lanes_d1(std::string_view tsv)
{
    std::unordered_map<std::string, uint8_t> out;
    size_t b = 0;
    bool head = true;
    while (b < tsv.size())
    {
        size_t e = tsv.find('\n', b);
        if (e == std::string_view::npos)
            e = tsv.size();
        std::string_view ln = tsv.substr(b, e - b);
        b = e + 1;
        if (!ln.empty() && ln.back() == '\r')
            ln.remove_suffix(1);
        if (head)
        {
            head = false;
            continue;
        }
        std::vector<std::string_view> f;
        size_t s = 0;
        while (true)
        {
            size_t t = ln.find('\t', s);
            if (t == std::string_view::npos)
            {
                f.push_back(ln.substr(s));
                break;
            }
            f.push_back(ln.substr(s, t - s));
            s = t + 1;
        }
        if (f.size() < 4 || f[0].size() < 2 || f[0][0] != 's' || f[1] != "slane")
            continue;
        int lv = 1;
        auto pr = std::from_chars(f[3].data(), f[3].data() + f[3].size(), lv);
        if (pr.ec == std::errc() && lv >= 0 && lv <= 2)
            out[std::string(f[0].substr(1))] = (uint8_t)lv;
    }
    return out;
}

static bool rt_up(char c)
{
    return c >= 'A' && c <= 'Z';
}
static bool rt_ch(char c)
{
    return rt_up(c) || (c >= '0' && c <= '9');
}

std::string x1_relay(std::string_view x1, const std::set<std::string> &keep)
{
    std::string o;
    if (keep.count("@W"))
        o.append(x1.substr(0, x1.find('#')));
    size_t i = 0;
    while (i < x1.size())
    {
        if (x1[i] != '#')
        {
            ++i;
            continue;
        }
        size_t j = i + 1;
        if (j < x1.size() && rt_up(x1[j]))
        {
            while (j < x1.size() && rt_ch(x1[j]))
                ++j;
            if (j < x1.size() && x1[j] == ':')
            {
                size_t pe = x1.find('#', j + 1);
                if (pe == std::string_view::npos)
                    pe = x1.size();
                if (keep.count(std::string(x1.substr(i + 1, j - i - 1))))
                    o.append(x1.substr(i, pe - i));
                i = pe;
                continue;
            }
        }
        ++i;
    }
    return o;
}

void Net::Impl::run()
{
    auto emit_log = [&](uint8_t lv, const std::string &s) {
        if (log_lvl)
            log_lvl(lv, s);
        else if (log)
            log(s);
    };
    auto say = [&](const std::string &s) { emit_log(1, s); };
    auto err_log = [&](const std::string &s) { emit_log(3, s); };
    sock::WarnThrottle warn_throttle(5.0);
    auto warn = [&](const char *key, const std::string &msg) {
        if (!warn_throttle.allow(key))
            return;
        emit_log(2, msg);
    };
    try
    {
        sock::WsaScope wsa;
        if (!wsa.init())
        {
            err_log("net.err act=wsa_init err=wsastartup_failed");
            alive = false;
            return;
        }
        say(fmt("net.listen proto=%d listen=%d peer=%s:%d dir=%s", proto::PROTO, cfg.listen, cfg.peer_host.c_str(),
                cfg.peer_port, lf_quote(narrow(cfg.dir)).c_str()));
        const bool hub_on = hubm.load();
        const bool client_on = cfg.role != "host";
        sock::UdpSock s;
        WSAEVENT rx_ev = WSACreateEvent();
        double next_bind = 0;
        int bind_fails = 0;
        sockaddr_in peer{};
        bool peer_ok = false;
        double next_resolve = 0;
        auto resolve = [&] {
            peer = sockaddr_in{};
            peer.sin_family = AF_INET;
            peer.sin_port = htons((u_short)cfg.peer_port);
            if (inet_pton(AF_INET, cfg.peer_host.c_str(), &peer.sin_addr) == 1)
                return true;
            addrinfo hints{}, *res = nullptr;
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            if (getaddrinfo(cfg.peer_host.c_str(), nullptr, &hints, &res) != 0 || !res)
                return false;
            peer.sin_addr = reinterpret_cast<sockaddr_in *>(res->ai_addr)->sin_addr;
            freeaddrinfo(res);
            return true;
        };
        auto try_bind = [&] {
            sock::UdpSock t(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
            if (!t)
                return false;
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons((u_short)cfg.listen);
            bool loop = cfg.local_only || (!hub_on && cfg.peer_host.rfind("127.", 0) == 0);
            a.sin_addr.s_addr = loop ? htonl(INADDR_LOOPBACK) : htonl(INADDR_ANY);
            if (bind(t.get(), reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0)
            {
                int e = WSAGetLastError();
                ++bind_fails;
                warn("bind", fmt("net.err act=bind addr=%s:%d wsa=%d", loop ? "127.0.0.1" : "0.0.0.0", cfg.listen, e));
                return false;
            }
            t.configure(true, 1 << 20, 1 << 20);
            if (rx_ev != WSA_INVALID_EVENT)
                WSAEventSelect(t.get(), rx_ev, FD_READ);
            s = std::move(t);
            if (bind_fails)
                say(fmt("net.listen act=bound addr=%s:%d retries=%d", loop ? "127.0.0.1" : "0.0.0.0", cfg.listen,
                        bind_fails));
            return true;
        };
        proto::Sender snd;
        snd.local_in_world = &local_in_world;
        proto::Assembler asmb;
        proto::SaveXfer sx(cfg.dir, say);
        frag_rx.reset();
        peer_frag = (proto::PROTO >= 2);
        frag_seq = 0;
        bool peer_netbin = false;
        bool peer_bundle = false;
        bool peer_lanes = false;
        bool was_netbin = false;
        bin::StrInterner bin_str;
        bin::RecipientEncoder bin_enc;
        bin::SharedSnapCache shared_snap;
        std::unordered_map<int32_t, std::string> look_cache;
        bin::LaneScheduler lanes;
        lanes.token_bucket = true;
        proto::LinkMetrics link_metrics;
        link_metrics.proxy_active = cfg.proxy_active;
        proto::SxSendCursor sx_cursor;
        proto::LaneDeltaTx lane_tx[2];
        lane_tx[0].lane = 1;
        lane_tx[1].lane = 2;
        std::string bin_sid;
        std::string last_1v1_sid;
        std::string peer_sid;
        double last_str_req_at = -1e9;
        std::mt19937_64 rng(std::random_device{}());
        std::uniform_real_distribution<double> uni(0.0, 1.0);
        Stats st;
        uint64_t rxmax_peer = 0;
        size_t hdr_over_peer = 0;
        uint64_t tot_sent = 0, tot_recv = 0, tot_written = 0, byes_rx = 0, byes_tx = 0;
        uint64_t disc_rx = 0, disc_tx = 0;
        double last_rx = -1, last_in = -1, peer_seen = -1;
        WireGate wg1v1;
        // Single-peer host: joins by the one client process (the hub keeps its own in Hub::joins).
        link::JoinLedger joins1v1 = [&] {
            link::JoinLedger l;
            l.load(cfg.joins_seed);
            return l;
        }();
        double ping_at = -1e9;
        std::string last, last_bin;
        bool has_last = false;
        std::set<std::string> last_need;
        bool has_last_need = false;
        double last_stat = clock_s();
        auto sx_send = [&](const std::string &dg) -> bool {
            if (!s.valid() || !peer_ok)
            {
                warn("sxsend", "net.err act=sx_send err=no_socket_or_peer");
                return false;
            }
            if (sendto(s.get(), dg.data(), (int)dg.size(), 0, reinterpret_cast<sockaddr *>(&peer), sizeof(peer)) ==
                SOCKET_ERROR)
            {
                warn("sxsend", fmt("net.err act=sx_send wsa=%d", WSAGetLastError()));
                return false;
            }
            return true;
        };
        std::vector<std::string> dgs;
        std::vector<char> buf(65536);
        sock::WaitTimer tmr;
        std::wstring bd = cfg.dir;
        if (!bd.empty() && bd.back() != L'\\' && bd.back() != L'/')
            bd.push_back(L'\\');
        const std::wstring out_path = bd + L"out.json", in_path = bd + L"in.json";
        auto put_file = [&](const std::wstring &path, const std::string &text) {
            std::wstring tmp = path + L".tmp";
            if (!fs::write(tmp, text))
                return false;
            for (int k = 0; k < 5; ++k)
            {
                if (fs::replace(tmp, path))
                    return true;
                Sleep(10);
            }
            return false;
        };
        const double step_s = (double)cfg.loop_ms * 0.001;
        static constexpr double kNpcCoalesceS = 0.003;
        bool vfile_dirty[proto::MAXV] = {};
        double vfile_next[proto::MAXV] = {};
        std::string vfile_text[proto::MAXV];
        proto::RenderX1Slot vfile_x1[proto::MAXV];
        bin::BinDeltaBatch vfile_bin[proto::MAXV];
        auto view_path = [&](int v) -> std::wstring {
            return v == 0 ? in_path : bd + L"in_v" + std::to_wstring(v) + L".json";
        };
        auto put_view = [&](int v, std::string rin, proto::RenderX1Slot slot, bin::BinDeltaBatch bin_batch,
                            double now) {
            bool wrote = true;
            if (cfg.files)
            {
                if (slot.has_ascii_nn)
                    vfile_bin[v].clear();
                else if (bin_batch.reset_before || !bin_batch.empty())
                {
                    bin::BinDeltaBatch fcopy = bin_batch;
                    vfile_bin[v].merge(std::move(fcopy));
                }
                if (now >= vfile_next[v])
                {
                    std::string out_file = proto::apply_bin_tags_to_json(rin, slot, vfile_bin[v]);
                    wrote = put_file(view_path(v), out_file);
                    if (wrote)
                    {
                        vfile_bin[v].clear();
                        vfile_next[v] = now + step_s;
                        vfile_dirty[v] = false;
                        vfile_text[v].clear();
                        vfile_x1[v] = proto::RenderX1Slot{};
                    }
                    else
                    {
                        vfile_text[v] = rin;
                        vfile_x1[v] = slot;
                        vfile_dirty[v] = true;
                    }
                }
                else
                {
                    vfile_text[v] = rin;
                    vfile_x1[v] = slot;
                    vfile_dirty[v] = true;
                    wrote = false;
                }
            }
            {
                std::lock_guard<std::mutex> g(mi);
                if (slot.has_ascii_nn)
                    vin_bin[v].clear();
                else
                    vin_bin[v].merge(std::move(bin_batch));
                vin_x1[v] = slot;
                if (v == 0)
                {
                    in_text = std::move(rin);
                    in_seq++;
                }
                else
                {
                    vin_text[v] = std::move(rin);
                    vin_seq[v]++;
                }
            }
            if (wrote)
            {
                st.written++;
                tot_written++;
            }
            last_in = now;
        };
        auto push_pose = [&](int v, const PoseStamp &ps) {
            if (v < 0 || v >= proto::MAXV || !ps.has_pos)
                return;
            std::lock_guard<std::mutex> g(mi);
            if (pose_len[v] == kPoseCap)
            {
                pose_ring[v][pose_head[v]] = ps;
                pose_head[v] = (pose_head[v] + 1) % kPoseCap;
            }
            else
            {
                pose_ring[v][(pose_head[v] + pose_len[v]) % kPoseCap] = ps;
                ++pose_len[v];
            }
        };
        auto clear_poses = [&](int v) {
            if (v < 0 || v >= proto::MAXV)
                return;
            std::lock_guard<std::mutex> g(mi);
            pose_head[v] = 0;
            pose_len[v] = 0;
        };
        auto view_bye = [&](int v, const std::string &bsid, bool real) {
            std::lock_guard<std::mutex> g(mi);
            if (v == 0)
            {
                ++bye_n;
                bye_sid = bsid;
                bye_real = real;
                pose_head[0] = 0;
                pose_len[0] = 0;
            }
            else if (v > 0 && v < proto::MAXV)
            {
                ++vbye_n[v];
                vbye_sid[v] = bsid;
                vbye_real[v] = real;
                pose_head[v] = 0;
                pose_len[v] = 0;
            }
        };
        auto publish = [&](const Roster &r) {
            {
                std::lock_guard<std::mutex> g(mi);
                ros = r;
            }
            if (cfg.files)
                put_file(bd + L"roster.json", roster_json(r));
        };
        std::unique_ptr<Hub> hub;
        if (hub_on)
        {
            hub = std::make_unique<Hub>(cfg);
            hub->iw_flag = &local_in_world;
            hub->send = [&](const std::string &dg, const sockaddr_in &to) {
                if (!s.valid())
                    return false;
                if (sendto(s.get(), dg.data(), (int)dg.size(), 0, reinterpret_cast<const sockaddr *>(&to),
                           sizeof(to)) != SOCKET_ERROR)
                    return true;
                warn("send", fmt("net.err act=hub_send addr=%s size_b=%d wsa=%d", addr_key(to).c_str(), (int)dg.size(),
                                 WSAGetLastError()));
                return false;
            };
            hub->say = say;
            hub->warn = warn;
            hub->view_bye = view_bye;
            hub->publish = publish;
            hub->push_pose = push_pose;
            std::string tl;
            for (auto &t : cfg.relay_tags)
                tl += (tl.empty() ? "" : ",") + t;
            say(fmt("net.hub act=init max=%d tags=%s silent_s=%.0f left_s=%.0f", hub->max,
                    tl.empty() ? "none" : tl.c_str(), cfg.slot_silent, cfg.slot_left));
            publish(Roster{true, false, 0, hub->max, 0, {}});
        }
        CRx crx;
        crx.say = say;
        crx.warn = warn;
        crx.view_bye = view_bye;
        crx.publish = publish;
        crx.roster = [&] {
            std::lock_guard<std::mutex> g(mi);
            return ros;
        };
        crx.put_view = [&](int v, std::string rin, double now) {
            put_view(v, std::move(rin), proto::RenderX1Slot{}, bin::BinDeltaBatch{}, now);
        };
        crx.push_pose = push_pose;
        crx.clear_poses = clear_poses;
        double next_tick = clock_s() + step_s;
        bool first_iter = true;
        bool dirty_now = false;
        double npc_render_at = -1.0;
        double loop_max_ms = 0.0;
        uint64_t applied_sx_builder_seq = 0;
        uint64_t applied_sx_raw_seq = 0;
        uint64_t applied_bin_dirty = 0;
        proto::SxAimd sx_aimd;
        double sx_win_at = -1e9;
#ifndef S2X_RELEASE
        WanSimQueue wan_sim;
#endif
        while (!stop)
        {
            double now = clock_s();
            double iter_t0 = now;
            bool rx_capped = false;
            {
                bool has_b = false;
                SxBuildFn bfn;
                std::vector<PendingSxPkg> ppkgs;
                bool has_rw = false, rw_on = false;
                std::string rw_wid, rw_bh;
                SxRecvFn rw_cb;
                {
                    std::lock_guard<std::mutex> g(m_sx);
                    if (sx_builder_seq != applied_sx_builder_seq)
                    {
                        applied_sx_builder_seq = sx_builder_seq;
                        has_b = true;
                        bfn = sx_ram_builder;
                    }
                    if (!sx_pending_pkgs.empty())
                        ppkgs.swap(sx_pending_pkgs);
                    if (sx_raw_seq != applied_sx_raw_seq)
                    {
                        applied_sx_raw_seq = sx_raw_seq;
                        has_rw = true;
                        rw_on = sx_raw_active;
                        rw_wid = sx_raw_wid;
                        rw_bh = sx_raw_base_hguid;
                        rw_cb = sx_raw_cb;
                    }
                }
                if (has_b)
                {
                    if (hub)
                        hub->ram_builder = std::move(bfn);
                    else
                        sx.set_ram_builder(std::move(bfn));
                }
                for (auto &pk : ppkgs)
                {
                    if (hub)
                        hub->put_ram_pkg(pk.wid, std::move(pk.data), pk.base_hguid, now);
                    else
                        sx.put_pkg(pk.wid, std::move(pk.data), pk.base_hguid);
                }
                if (has_rw)
                {
                    if (rw_on)
                    {
                        const uint64_t req_seq = applied_sx_raw_seq;
                        SxRecvFn inner_cb = std::move(rw_cb);
                        sx.set_raw_want(std::move(rw_wid), std::move(rw_bh),
                                        [this, req_seq, inner = std::move(inner_cb)](const std::string &w,
                                                                                     std::string data) mutable {
                                            {
                                                std::lock_guard<std::mutex> g(m_sx);
                                                if (sx_raw_seq == req_seq)
                                                {
                                                    sx_raw_active = false;
                                                    sx_raw_wid.clear();
                                                    sx_raw_base_hguid.clear();
                                                    sx_raw_cb = nullptr;
                                                }
                                            }
                                            if (inner)
                                                inner(w, std::move(data));
                                        });
                    }
                    else
                    {
                        sx.clear_raw_want();
                    }
                }
            }
            {
                const uint64_t dirty = bin_dirty_req.load(std::memory_order_acquire);
                if (dirty != applied_bin_dirty)
                {
                    applied_bin_dirty = dirty;
                    if (hub)
                    {
                        for (auto &k : hub->c)
                            if (k.used)
                                k.asmb.mark_bin_dirty();
                    }
                    else
                        asmb.mark_bin_dirty();
                }
            }
            {
                std::vector<MetricUpdate> mu;
                {
                    std::lock_guard<std::mutex> g(m_metrics);
                    mu.swap(pending_metrics);
                }
                for (const auto &u : mu)
                {
                    auto apply_to = [&](proto::LinkMetrics &lm) {
                        if (u.ping_ms >= 0)
                            lm.sdr_ping_ms = static_cast<double>(u.ping_ms);
                        if (u.quality_min >= 0.0f)
                            lm.set_quality(u.quality_min);
                        if (u.has_proxy)
                            lm.proxy_active = u.proxy_active;
                    };
                    if (hub)
                    {
                        for (auto &k : hub->c)
                        {
                            if (!k.used)
                                continue;
                            if (u.port > 0)
                            {
                                if (ntohs(k.addr.sin_port) == u.port)
                                    apply_to(k.metrics);
                            }
                            else if (u.pid <= 0 || k.pid == u.pid)
                            {
                                apply_to(k.metrics);
                            }
                        }
                    }
                    else
                    {
                        apply_to(link_metrics);
                    }
                }
            }
            const bool nb_loop = netbin_on.load();
            if (hub)
            {
                hub->sync_netbin(nb_loop);
                hub->hot_retry_on = hot_retry_on.load();
            }
            else if (nb_loop != was_netbin)
            {
                was_netbin = nb_loop;
                lanes.reset();
                lane_tx[0].reset();
                lane_tx[1].reset();
                if (nb_loop)
                {
                    bin_str.reset();
                    bin_enc.reset(bin_str.epoch());
                }
            }
            bool tick_due = first_iter || now >= next_tick;
            if (tick_due)
                next_tick = now + step_s;
            first_iter = false;
            if (!s.valid() && now >= next_bind)
            {
                next_bind = now + 5;
                try_bind();
            }
            if (!hub_on && !peer_ok && now >= next_resolve)
            {
                next_resolve = now + 5;
                peer_ok = resolve();
                if (peer_ok)
                {
                    link_metrics.is_loopback = is_loopback_addr(peer);
                    link_metrics.lan_addr = direct_lan_addr(peer);
                }
                if (!peer_ok)
                    warn("resolve", fmt("net.err act=resolve peer=%s", lf_quote(cfg.peer_host).c_str()));
            }
            std::string txt;
            bool got = false;
            if (cfg.files)
            {
                if (tick_due)
                    got = fs::read(out_path, txt);
            }
            else
            {
                std::lock_guard<std::mutex> g(mo);
                if (out_new)
                {
                    txt.swap(out_text);
                    out_new = false;
                    got = true;
                }
            }
            if (got)
            {
                std::string bin_copy;
                {
                    size_t npos = txt.find('\0');
                    if (npos != std::string::npos && npos + 11 <= txt.size() &&
                        std::string_view(txt).substr(npos, 7) == std::string_view("\0S2BIN1", 7))
                    {
                        const uint8_t *lp = reinterpret_cast<const uint8_t *>(txt.data() + npos + 7);
                        uint32_t blen = (uint32_t)lp[0] | ((uint32_t)lp[1] << 8) | ((uint32_t)lp[2] << 16) |
                                        ((uint32_t)lp[3] << 24);
                        if (npos + 11 + (size_t)blen == txt.size())
                        {
                            bin_copy.assign(txt.data() + npos + 11, blen);
                            txt.resize(npos);
                        }
                    }
                }
                const std::string_view bin_sv = bin_copy;
                bool utf_ok = js::utf8_valid(txt);
                if (utf_ok)
                {
                    if (txt.find('\r') != std::string::npos)
                        txt = fs::universal_newlines(txt);
                    if (!txt.empty() && ((unsigned char)txt.front() <= 0x20 || (unsigned char)txt.front() >= 0x80 ||
                                         (unsigned char)txt.back() <= 0x20 || (unsigned char)txt.back() >= 0x80))
                        txt = py_strip(txt);
                }
                if (!utf_ok)
                {
                    st.badlocal++;
                    warn("local", "net.err act=local err=invalid_utf8");
                }
                else if (!txt.empty() && (!has_last || txt != last || bin_sv != last_bin))
                {
                    last = txt;
                    last_bin.assign(bin_sv);
                    has_last = true;
                    std::string msg;
                    proto::Sender::Err e;
                    const bool nb_now = netbin_on.load();
                    std::vector<std::pair<std::string, std::string>> nn_nl;
                    bool use_bin_1v1 = false;
                    bin::NpcSnapshot parsed_bin_1v1;
                    bool has_parsed_bin_1v1 = false;
                    bool p0_only_1v1 = false;
                    std::vector<std::vector<std::pair<std::string, std::string>>> p1_tags_1v1, p2_tags_1v1;
                    if (hub)
                    {
                        e = hub->out(snd, txt, now, st, tot_sent, msg, nb_now, bin_sv);
                    }
                    else
                    {
                        if (nb_now != was_netbin)
                        {
                            was_netbin = nb_now;
                            lanes.reset();
                            lane_tx[0].reset();
                            lane_tx[1].reset();
                            if (nb_now)
                            {
                                bin_str.reset();
                                look_cache.clear();
                                bin_enc.reset(bin_str.epoch());
                            }
                        }
                        use_bin_1v1 = nb_now && peer_netbin;
                        if (!bin_sv.empty())
                            has_parsed_bin_1v1 = bin::deserialize_snapshot(bin_sv, parsed_bin_1v1);
                        std::vector<std::string> x1_append(1);
                        bool has_x1_append = false;
                        if (has_parsed_bin_1v1 && !use_bin_1v1)
                        {
                            std::string nn_l, nl_l;
                            if (bin::render_legacy_nn_nl(parsed_bin_1v1, -1, nn_l, nl_l))
                            {
                                x1_append[0] = nn_l + nl_l;
                                has_x1_append = true;
                            }
                        }
                        const bool active_lanes_1v1 = nb_now && peer_lanes;
                        std::vector<const proto::AppCache *> hv{&asmb.apps};
                        std::vector<bool> no_budget{peer_frag && active_lanes_1v1};
                        std::vector<bool> bin_views{use_bin_1v1};
                        std::vector<bool> lane_views{active_lanes_1v1};
                        std::vector<std::pair<uint32_t, uint32_t>> ack_seqs{{asmb.rx_seq(1), asmb.rx_seq(2)}};
                        std::vector<std::string> common, hdrs;
                        int dropped = 0;
                        e = proto::split_budget(snd, txt, now, hv, common, hdrs, msg, dropped, true, &no_budget,
                                                &bin_views, &nn_nl, nb_now, has_x1_append ? &x1_append : nullptr,
                                                &lane_views, cfg.tag_lanes.empty() ? nullptr : &cfg.tag_lanes,
                                                &p1_tags_1v1, &p2_tags_1v1, &ack_seqs, &p0_only_1v1);
                        if (dropped)
                        {
                            st.tag_drop += (uint64_t)dropped;
                            st.last_drop += (uint64_t)dropped;
                        }
                        dgs.clear();
                        if (e == proto::Sender::Err::none)
                        {
                            if (!last_1v1_sid.empty() && snd.sid() != last_1v1_sid)
                            {
                                lane_tx[0].reset();
                                lane_tx[1].reset();
                                sx_cursor.reset();
                            }
                            last_1v1_sid = snd.sid();
                            if (use_bin_1v1 && snd.sid() != bin_sid)
                            {
                                bin_sid = snd.sid();
                                bin_str.reset();
                                look_cache.clear();
                                bin_enc.reset(bin_str.epoch());
                                lanes.reset();
                                lane_tx[0].reset();
                                lane_tx[1].reset();
                            }
                            dgs.reserve(common.size() + 1);
                            dgs.push_back(std::move(hdrs[0]));
                            for (auto &d : common)
                                dgs.push_back(std::move(d));
                        }
                    }
                    if (e == proto::Sender::Err::none)
                    {
                        if (!hub)
                        {
                            if (!dgs.empty())
                            {
                                const size_t hsz = dgs[0].size();
                                if (hsz > hdr_over_peer)
                                    hdr_over_peer = hsz;
                            }
                            auto tx_wire = [&](const std::string &wdg) -> bool {
                                return tx_wire_account(
                                    wdg, 0, peer_frag, st, tot_sent, nullptr, [&](const std::string &dg) {
                                        if (s.valid() && peer_ok &&
                                            sendto(s.get(), dg.data(), (int)dg.size(), 0,
                                                   reinterpret_cast<sockaddr *>(&peer), sizeof(peer)) != SOCKET_ERROR)
                                            return true;
                                        int we = !s.valid() ? -1 : !peer_ok ? -2 : WSAGetLastError();
                                        warn("send", fmt("net.err act=send size_b=%d err=%s", (int)dg.size(),
                                                         we == -1   ? "not_bound"
                                                         : we == -2 ? "unresolved"
                                                                    : fmt("wsa_%d", we).c_str()));
                                        return false;
                                    });
                            };
                            const bool active_lanes_1v1 = nb_now && peer_lanes;
                            if (p0_only_1v1)
                            {
                                if (active_lanes_1v1 && !dgs.empty())
                                    proto::send_maybe_frag(dgs[0], peer_frag, frag_seq, &st.frag_tx_msg, &st.frag_tx_dg,
                                                           tx_wire);
                            }
                            else if ((use_bin_1v1 || active_lanes_1v1) && !dgs.empty())
                            {
                                lanes.quality_min = link_metrics.quality_min;
                                lanes.push(bin::kLaneP0, std::move(dgs[0]));
                                if (active_lanes_1v1)
                                {
                                    std::string x1_pkt;
                                    // A loading peer or a save transfer holds back lane retransmits, bootstrap tags
                                    // excepted.
                                    const bool pause_retx = !asmb.peer_in_world() || sx_cursor.active();
                                    if (!p1_tags_1v1.empty() &&
                                        lane_tx[0].update_and_collect(p1_tags_1v1[0], now, link_metrics.rtt_s(), x1_pkt,
                                                                      pause_retx))
                                        lanes.push(bin::kLaneP1, std::move(x1_pkt));
                                    if (!p2_tags_1v1.empty() &&
                                        lane_tx[1].update_and_collect(p2_tags_1v1[0], now, link_metrics.rtt_s(), x1_pkt,
                                                                      pause_retx))
                                        lanes.push(bin::kLaneP2, std::move(x1_pkt));
                                }
                                if (use_bin_1v1)
                                {
                                    double rx = snd.host_x(), ry = snd.host_y(), rz = snd.host_z();
                                    hdr_pos(asmb.hdr(), rx, ry, rz);
                                    if (has_parsed_bin_1v1)
                                    {
                                        bin::update_look_cache(look_cache, parsed_bin_1v1);
                                        bin::prepare_shared_snap(parsed_bin_1v1, bin_str, shared_snap, &look_cache);
                                        std::vector<std::string> p0, p1, p2;
                                        bin_enc.encode_shared(shared_snap, -1, bin_str, rx, ry, rz, now, p0, p1, p2,
                                                              proto::MTU_SAFE);
                                        for (auto &d : p0)
                                            lanes.push(bin::kLaneP0, std::move(d));
                                        for (auto &d : p1)
                                            lanes.push(bin::kLaneP1, std::move(d));
                                        for (auto &d : p2)
                                            lanes.push(bin::kLaneP2, std::move(d));
                                    }
                                    else if (!nn_nl.empty() && (!nn_nl[0].first.empty() || !nn_nl[0].second.empty()))
                                    {
                                        bin::NpcSnapshot snap;
                                        bin::parse_nn_nl(nn_nl[0].first, nn_nl[0].second, snap);
                                        std::vector<std::string> p0, p1, p2;
                                        bin_enc.encode(snap, bin_str, rx, ry, rz, now, p0, p1, p2, proto::MTU_SAFE);
                                        for (auto &d : p0)
                                            lanes.push(bin::kLaneP0, std::move(d));
                                        for (auto &d : p1)
                                            lanes.push(bin::kLaneP1, std::move(d));
                                        for (auto &d : p2)
                                            lanes.push(bin::kLaneP2, std::move(d));
                                    }
                                }
                                for (size_t di = 1; di < dgs.size(); ++di)
                                {
                                    uint8_t lane = (di - 1 < snd.common_lanes().size()) ? snd.common_lanes()[di - 1]
                                                                                        : bin::kLaneP2;
                                    lanes.push(lane, std::move(dgs[di]));
                                }
                                proto::drain_lanes_bundled(
                                    lanes, now, lanes.default_tick_budget, peer_bundle, [&](const std::string &dg) {
                                        proto::send_maybe_frag(dg, peer_frag, frag_seq, &st.frag_tx_msg, &st.frag_tx_dg,
                                                               tx_wire);
                                    });
                            }
                            else
                            {
                                for (auto &dg : dgs)
                                    proto::send_maybe_frag(dg, peer_frag, frag_seq, &st.frag_tx_msg, &st.frag_tx_dg,
                                                           tx_wire);
                            }
                        }
                        if (!cfg.record.empty())
                            fs::append(cfg.record, fs::text_mode(txt + "\n"));
                    }
                    else if (e == proto::Sender::Err::json)
                        st.badlocal++;
                    else
                    {
                        st.badlocal++;
                        warn("local", "net.err act=local err=" + lf_quote(msg));
                    }
                    if (!has_last_need || snd.local_need() != last_need)
                    {
                        last_need = snd.local_need();
                        has_last_need = true;
                        dirty_now = true;
                        npc_render_at = -1.0;
                        if (hub)
                            hub->all_dirty();
                    }
                }
            }
            if (s.valid())
            {
                if (rx_ev != WSA_INVALID_EVENT)
                {
                    WSANETWORKEVENTS ne{};
                    WSAEnumNetworkEvents(s.get(), rx_ev, &ne);
                }
                static constexpr int kMaxRxBatch = 256;
                static constexpr double kMaxRxBudgetS = 0.004;
                const double rx_t0 = clock_s();
                int rx_batch = 0;
                auto process_dg = [&](std::string_view data, const sockaddr_in &from, bool from_held) {
                    if (!from_held)
                    {
                        st.rx_bytes += data.size();
                        if (cfg.loss > 0 && uni(rng) < cfg.loss)
                        {
                            st.lost++;
                            return;
                        }
#ifndef S2X_RELEASE
                        if (cfg.delay_ms > 0.0 || cfg.jitter_ms > 0.0)
                        {
                            if (!wan_sim.push(clock_s(), cfg.delay_ms * 0.001, cfg.jitter_ms * 0.001, cfg.reorder,
                                              uni(rng), from, data))
                                st.lost++;
                            return;
                        }
#endif
                    }
                    if (data.size() >= 4 && data[0] == 'S' && data[1] == '2' && (uint8_t)data[2] == proto::PROTO &&
                        ((uint8_t)data[3] == proto::T_DISC || (uint8_t)data[3] == proto::T_DISCR))
                    {
                        int64_t nonce = 0;
                        if (!client_on && disc::is_probe(data, nonce))
                        {
                            ++disc_rx;
                            if (hub || (peer_ok && from.sin_addr.s_addr == peer.sin_addr.s_addr))
                            {
                                disc::Info di;
                                di.name = cfg.disc_name.empty() ? std::string("host") : cfg.disc_name;
                                const std::string &cur_sid = (hub && !hub->sid.empty()) ? hub->sid : snd.sid();
                                di.id = cur_sid.empty() ? di.name + ":" + std::to_string(cfg.listen) : cur_sid;
                                di.port = cfg.listen;
                                di.hub = hub != nullptr;
                                di.max = hub ? hub->max + 1 : 2;
                                di.n = 1 + (hub ? hub->count() : (peer_seen >= 0 && now - peer_seen < 5 ? 1 : 0));
                                std::string cur_world;
                                {
                                    std::lock_guard<std::mutex> g(mo);
                                    cur_world = world_out;
                                }
                                const int ws = parse_world_state(cur_world);
                                di.ready = cur_world.empty() || (ws != 1 && ws != 2);
                                di.wire = cfg.wire_ver;
                                std::string dg = disc::reply(di, nonce);
                                if (sendto(s.get(), dg.data(), (int)dg.size(), 0,
                                           reinterpret_cast<const sockaddr *>(&from), sizeof(from)) != SOCKET_ERROR)
                                    ++disc_tx;
                            }
                        }
                        return;
                    }
                    if (hub)
                    {
                        last_rx = now;
                        hub->rx(data, from, now, st, tot_recv);
                        return;
                    }
                    if (!accept_1v1_peer_src(from, peer, peer_ok))
                        return;
                    std::string reasm;
                    bool from_frag = false;
                    const size_t wire_sz = data.size();
                    if (proto::is_frag(data))
                    {
                        uint64_t ok0 = frag_rx.rx_ok, drop0 = frag_rx.rx_drop;
                        int rc = frag_rx.feed(data, now, reasm);
                        st.frag_rx_ok += (frag_rx.rx_ok - ok0);
                        st.frag_rx_drop += (frag_rx.rx_drop - drop0);
                        if (rc < 0)
                        {
                            st.badpeer++;
                            warn("peer", "net.frag err=corrupt_frag");
                            return;
                        }
                        if (rc == 0)
                        {
                            if (wg1v1.allow_data(cfg))
                                last_rx = now;
                            return;
                        }
                        if (proto::is_frag(reasm))
                        {
                            st.badpeer++;
                            warn("peer", "net.frag err=nested_frag");
                            return;
                        }
                        if (wg1v1.allow_data(cfg))
                        {
                            last_rx = now;
                            peer_frag = true;
                            rxmax_peer = std::max<uint64_t>(rxmax_peer, data.size());
                        }
                        data = reasm;
                        from_frag = true;
                    }
                    auto rx_pkt = [&](std::string_view pkt, size_t outer_sz) {
                        if (pkt.size() >= 4 && pkt[0] == 'S' && pkt[1] == '2' && (uint8_t)pkt[2] == proto::PROTO &&
                            (uint8_t)pkt[3] == proto::T_PING)
                        {
                            if (wg1v1.allow_data(cfg))
                                last_rx = now;
                            handle_ping_pkt(pkt, now, link_metrics, asmb, local_in_world.load(),
                                            [&](const std::string &reply_dg) {
                                                if (s.valid() && peer_ok)
                                                    sendto(s.get(), reply_dg.data(), (int)reply_dg.size(), 0,
                                                           reinterpret_cast<sockaddr *>(&peer), sizeof(peer));
                                            });
                            return;
                        }
                        if (pkt.size() >= 4 && pkt[0] == 'S' && pkt[1] == '2' && (uint8_t)pkt[2] == proto::PROTO &&
                            (uint8_t)pkt[3] == proto::T_HELLO)
                        {
                            HelloMsg hm;
                            if (!parse_hello(pkt, hm))
                            {
                                st.badpeer++;
                                warn("peer", "net.err act=hello_corrupt");
                                return;
                            }
                            const bool in_sess = wg1v1.had_verified || (peer_seen >= 0) || hot_retry_on.load();
                            const bool prev_ok = wg1v1.hello_ok;
                            const bool prev_retry = wg1v1.retrying;
                            const bool prev_mis = wg1v1.mismatch;
                            const uint32_t prev_epoch = wg1v1.peer_epoch;
                            const std::string prev_proc = wg1v1.peer_link.id.proc;
                            const bool ok = wg1v1.on_hello(cfg, hm, in_sess, hot_retry_on.load(), now);
                            if (!prev_proc.empty() && wg1v1.peer_link.id.proc != prev_proc)
                                joins1v1.leave(prev_proc);
                            if (ok || wg1v1.retrying)
                                last_rx = now;
                            if (!ok)
                            {
                                if (wg1v1.retrying && !prev_retry)
                                    say(fmt("net.wire act=retry local=%s peer=%s epoch=%u", cfg.wire_ver.c_str(),
                                            hm.wire.empty() ? "-" : hm.wire.c_str(), hm.epoch));
                                else if (wg1v1.mismatch && !prev_mis)
                                    say(fmt("net.wire act=reject local=%s peer=%s why=%s", cfg.wire_ver.c_str(),
                                            hm.wire.empty() ? "-" : hm.wire.c_str(),
                                            in_sess ? "retry_expired" : "cold_mismatch"));
                                const bool peer_changed = hm.epoch != prev_epoch || hm.reloading;
                                if (s.valid() && peer_ok &&
                                    ((wg1v1.retrying && !prev_retry) || peer_changed ||
                                     now - wg1v1.last_hello_tx >= (wg1v1.retrying ? WireGate::kRetryGapS : 0.5)))
                                {
                                    wg1v1.last_hello_tx = now;
                                    std::string hdg = pack_hello(cfg, false, 0);
                                    sendto(s.get(), hdg.data(), (int)hdg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                                           sizeof(peer));
                                }
                                return;
                            }
                            link::JoinStamp stamp;
                            if (!client_on)
                            {
                                bool counted = false;
                                stamp = joins1v1.join(wg1v1.peer_link.id.proc, &counted);
                                wg1v1.peer_link.join = stamp;
                                if (counted && cfg.joins_save)
                                    cfg.joins_save(joins1v1.serialize());
                            }
                            if (s.valid() && peer_ok &&
                                (!prev_ok || prev_retry || (hm.ok != 1 && now - wg1v1.last_hello_tx >= 0.5)))
                            {
                                wg1v1.last_hello_tx = now;
                                std::string hdg = pack_hello(cfg, false, 1, client_on ? nullptr : &stamp);
                                sendto(s.get(), hdg.data(), (int)hdg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                                       sizeof(peer));
                            }
                            if (s.valid() && peer_ok && !link_metrics.ping_sent_initial)
                            {
                                link_metrics.ping_sent_initial = true;
                                link_metrics.last_ping_at = now;
                                std::string pdg = pack_ping_ts(now, local_in_world.load());
                                sendto(s.get(), pdg.data(), (int)pdg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                                       sizeof(peer));
                            }
                            return;
                        }
                        if (pkt.size() >= 4 && pkt[0] == 'S' && pkt[1] == '2' && (uint8_t)pkt[2] == proto::PROTO &&
                            (uint8_t)pkt[3] == proto::T_BYE)
                        {
                            uint8_t bt = 0;
                            js::V bo;
                            std::string berr;
                            std::string bsid;
                            if (proto::unpack(pkt, bt, bo, berr) == proto::Unpack::ok && bo.t == js::V::object)
                                if (const js::V *v = bo.get("sid"))
                                    bsid = js::py_str(*v);
                            bool dup = false;
                            {
                                std::lock_guard<std::mutex> g(mi);
                                dup = bye_n > 0 && bye_sid == bsid;
                                if (!dup)
                                {
                                    ++bye_n;
                                    bye_sid = bsid;
                                }
                                bye_real = true;
                                joins1v1.leave(wg1v1.peer_link.id.proc);
                                pose_head[0] = 0;
                                pose_len[0] = 0;
                            }
                            ++byes_rx;
                            bin_enc.reset(bin_str.epoch());
                            lanes.reset();
                            lane_tx[0].reset();
                            lane_tx[1].reset();
                            sx_cursor.reset();
                            sx_aimd = proto::SxAimd{};
                            // Prefer the known peer_sid over an untrusted payload sid when retiring the session.
                            const std::string retire_target =
                                !peer_sid.empty()
                                    ? peer_sid
                                    : ((!bsid.empty() && bsid.size() <= proto::kMaxSidLen) ? bsid : std::string{});
                            asmb.on_bye(retire_target, now);
                            peer_sid.clear();
                            peer_bundle = false;
                            peer_lanes = false;
                            if (!dup)
                                say("net.bye act=recv sid=" + lf_quote(bsid));
                            return;
                        }
                        if (!wg1v1.allow_data(cfg))
                        {
                            if (s.valid() && peer_ok && !wg1v1.mismatch && now - wg1v1.last_hello_tx >= 1.0)
                            {
                                wg1v1.last_hello_tx = now;
                                std::string hdg = pack_hello(cfg, false);
                                sendto(s.get(), hdg.data(), (int)hdg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                                       sizeof(peer));
                            }
                            return;
                        }
                        last_rx = now;
                        if (client_on && pkt.size() >= 4 && pkt[0] == 'S' && pkt[1] == '2' &&
                            (uint8_t)pkt[2] == proto::PROTO && (uint8_t)pkt[3] == proto::T_FULL)
                        {
                            crx.rx(pkt, (uint8_t)pkt[3], now, st);
                            return;
                        }
                        if (pkt.size() >= 4 && pkt[0] == 'S' && pkt[1] == '2' && (uint8_t)pkt[2] == proto::PROTO &&
                            ((uint8_t)pkt[3] == proto::T_SXW || (uint8_t)pkt[3] == proto::T_SXI ||
                             (uint8_t)pkt[3] == proto::T_SXC))
                        {
                            try
                            {
                                if ((uint8_t)pkt[3] == proto::T_SXW && !link_metrics.ping_sent_initial && s.valid() &&
                                    peer_ok)
                                {
                                    link_metrics.ping_sent_initial = true;
                                    link_metrics.last_ping_at = now;
                                    std::string pdg = pack_ping_ts(now, local_in_world.load());
                                    sendto(s.get(), pdg.data(), (int)pdg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                                           sizeof(peer));
                                }
                                const int64_t rate_bps =
                                    (int64_t)std::llround(proto::sx_pace(link_metrics, cfg.sx_wan_kbps).rate_bps);
                                sx.feed_checked_cursor(pkt, sx_send, sx_cursor, now, rate_bps);
                                if ((uint8_t)pkt[3] == proto::T_SXI || (uint8_t)pkt[3] == proto::T_SXC)
                                    tot_recv++;
                            }
                            catch (const std::exception &ex)
                            {
                                warn("sx", "net.err act=sx err=" + lf_quote(ex.what()));
                            }
                            return;
                        }
                        if (client_on && pkt.size() >= 4 && pkt[0] == 'S' && pkt[1] == '2' &&
                            (uint8_t)pkt[2] == proto::PROTO &&
                            ((uint8_t)pkt[3] == proto::T_PEER || (uint8_t)pkt[3] == proto::T_ROSTER ||
                             (uint8_t)pkt[3] == proto::T_FULL))
                        {
                            crx.rx(pkt, (uint8_t)pkt[3], now, st);
                            return;
                        }
                        if (bin::is_str_request(pkt))
                        {
                            if (was_netbin && peer_netbin && bin_enc.str_peer.on_request(pkt))
                            {
                                std::vector<std::string> p0, p1;
                                bin_enc.str_peer.flush_defs(bin_str, p0, p1, proto::MTU_SAFE);
                                for (auto &d : p0)
                                    lanes.push(bin::kLaneP0, std::move(d));
                                for (auto &d : p1)
                                    lanes.push(bin::kLaneP1, std::move(d));
                                if (s.valid() && peer_ok)
                                {
                                    auto tx_wire = [&](const std::string &wdg) -> bool {
                                        return tx_wire_account(wdg, 0, peer_frag, st, tot_sent, nullptr,
                                                               [&](const std::string &dg) {
                                                                   return sendto(s.get(), dg.data(), (int)dg.size(), 0,
                                                                                 reinterpret_cast<sockaddr *>(&peer),
                                                                                 sizeof(peer)) != SOCKET_ERROR;
                                                               });
                                    };
                                    proto::drain_lanes_bundled(
                                        lanes, now, lanes.default_tick_budget, peer_bundle, [&](const std::string &dg) {
                                            proto::send_maybe_frag(dg, peer_frag, frag_seq, &st.frag_tx_msg,
                                                                   &st.frag_tx_dg, tx_wire);
                                        });
                                }
                            }
                            return;
                        }
                        std::string msg;
                        uint8_t ftyp = 0;
                        const uint64_t h0 = asmb.hdr_n;
                        auto e = asmb.feed(pkt, now, msg, &ftyp);
                        if (e == proto::Assembler::Err::none)
                        {
                            if (!from_frag)
                                rxmax_peer = std::max<uint64_t>(rxmax_peer, outer_sz);
                            if (ftyp == proto::T_HDR && asmb.hdr_n != h0)
                                if (const js::V *h = asmb.hdr())
                                {
                                    push_pose(0, extract_pose_stamp(*h, 0, p1_now()));
                                    if (hdr_has_frag(*h))
                                        peer_frag = true;
                                    const bool new_pnb = hdr_netbin_val(*h, peer_netbin);
                                    if (new_pnb != peer_netbin)
                                    {
                                        peer_netbin = new_pnb;
                                        lanes.reset();
                                        if (new_pnb)
                                            bin_enc.reset(bin_str.epoch());
                                    }
                                    peer_bundle = hdr_bundle_val(*h);
                                    const bool new_pl = hdr_lanes_val(*h);
                                    if (new_pl != peer_lanes)
                                    {
                                        peer_lanes = new_pl;
                                        lane_tx[0].reset();
                                        lane_tx[1].reset();
                                    }
                                    if (const js::V *v = h->get("ap1"))
                                    {
                                        int64_t av = 0;
                                        if (py_int(*v, av) && av > 0)
                                            lane_tx[0].on_ack((uint32_t)av);
                                    }
                                    if (const js::V *v = h->get("ap2"))
                                    {
                                        int64_t av = 0;
                                        if (py_int(*v, av) && av > 0)
                                            lane_tx[1].on_ack((uint32_t)av);
                                    }
                                    std::string psid = js::py_str(proto::get_or_null(*h, "sid"));
                                    if (!psid.empty() && psid != peer_sid)
                                    {
                                        if (!peer_sid.empty())
                                        {
                                            bin_enc.reset(bin_str.epoch());
                                            lanes.reset();
                                            lane_tx[0].reset();
                                            lane_tx[1].reset();
                                            sx_cursor.reset();
                                        }
                                        peer_sid = std::move(psid);
                                    }
                                }
                            st.recv++;
                            tot_recv++;
                            if (ftyp == proto::T_NPC || (ftyp == proto::T_NPCB && bin::npcb_lane(pkt) != bin::kLaneP0))
                            {
                                if (!dirty_now && npc_render_at < 0.0)
                                    npc_render_at = now + kNpcCoalesceS;
                            }
                            else if (ftyp == proto::T_STR)
                            {
                                if (asmb.bin_dec_dirty())
                                {
                                    dirty_now = true;
                                    npc_render_at = -1.0;
                                }
                            }
                            else
                            {
                                dirty_now = true;
                                npc_render_at = -1.0;
                            }
                            peer_seen = now;
                        }
                        else if (e == proto::Assembler::Err::proto)
                        {
                            st.badpeer++;
                            warn("peer", "net.err act=proto err=" + lf_quote(msg));
                        }
                        else
                        {
                            st.badpeer++;
                            warn("peer", "net.err act=corrupt err=" + lf_quote(msg));
                        }
                    };
                    if (proto::is_bundle(data))
                    {
                        if (!proto::for_each_bundle_pkt(
                                data, [&](std::string_view sub) { rx_pkt(sub, from_frag ? wire_sz : data.size()); }))
                        {
                            st.badpeer++;
                            warn("peer", "net.err act=corrupt err=corrupt_bundle");
                        }
                    }
                    else
                    {
                        rx_pkt(data, data.size());
                    }
                };
#ifndef S2X_RELEASE
                WanSimQueue::HeldDg held_dg;
                while (wan_sim.pop_due(clock_s(), held_dg))
                {
                    ++rx_batch;
                    process_dg(held_dg.data, held_dg.from, true);
                    if (rx_batch >= kMaxRxBatch || (clock_s() - rx_t0) >= kMaxRxBudgetS)
                    {
                        rx_capped = true;
                        break;
                    }
                }
#endif
                while (!rx_capped)
                {
                    if (rx_batch >= kMaxRxBatch || (rx_batch > 0 && (clock_s() - rx_t0) >= kMaxRxBudgetS))
                    {
                        rx_capped = true;
                        break;
                    }
                    sockaddr_in from{};
                    int fl = sizeof(from);
                    int r = recvfrom(s.get(), buf.data(), (int)buf.size(), 0, reinterpret_cast<sockaddr *>(&from), &fl);
                    if (r == SOCKET_ERROR)
                    {
                        int e = WSAGetLastError();
                        if (e == WSAEWOULDBLOCK || e == WSAECONNRESET)
                            break;
                        if (e == WSAEMSGSIZE)
                        {
                            ++rx_batch;
                            st.badpeer++;
                            warn("peer", "net.err act=recv err=oversize_65535");
                            continue;
                        }
                        warn("recv", fmt("net.err act=recv wsa=%d", e));
                        break;
                    }
                    ++rx_batch;
                    process_dg(std::string_view(buf.data(), (size_t)r), from, false);
                }
#ifndef S2X_RELEASE
                while (!rx_capped && wan_sim.pop_due(clock_s(), held_dg))
                {
                    ++rx_batch;
                    process_dg(held_dg.data, held_dg.from, true);
                    if (rx_batch >= kMaxRxBatch || (clock_s() - rx_t0) >= kMaxRxBudgetS)
                    {
                        rx_capped = true;
                        break;
                    }
                }
#endif
            }
            if (reload_req.exchange(false))
            {
                std::string hdg = pack_hello(cfg, true);
                if (hub)
                {
                    for (auto &k : hub->c)
                        if (k.used)
                            hub->send(hdg, k.addr);
                }
                else if (s.valid() && peer_ok)
                {
                    sendto(s.get(), hdg.data(), (int)hdg.size(), 0, reinterpret_cast<sockaddr *>(&peer), sizeof(peer));
                }
            }
            if (bye_req.load() && !bye_done.load())
            {
                int ok = 0;
                if (hub)
                {
                    js::V bo = js::V::Object();
                    bo.set("sid", js::V::Str(!hub->sid.empty() ? hub->sid : snd.sid()));
                    std::string dg = proto::pack(proto::T_BYE, bo);
                    for (auto &k : hub->c)
                        if (k.used)
                            for (int r = 0; r < 3; ++r)
                                if (hub->send(dg, k.addr))
                                    ++ok;
                }
                else if (s.valid() && peer_ok)
                {
                    js::V bo = js::V::Object();
                    bo.set("sid", js::V::Str(snd.sid()));
                    std::string dg = proto::pack(proto::T_BYE, bo);
                    for (int k = 0; k < 3; ++k)
                        if (sendto(s.get(), dg.data(), (int)dg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                                   sizeof(peer)) != SOCKET_ERROR)
                            ++ok;
                }
                byes_tx += ok;
                bye_req = false;
                bye_done = true;
            }
            if (hub)
            {
                {
                    std::lock_guard<std::mutex> g(mo);
                    if (world_out != hub->world)
                    {
                        hub->world = world_out;
                        hub->roster_dirty = true;
                    }
                }
                hub->tick(now, st, tot_sent);
                hub->render_with_bin(
                    snd.local_need(), now, cfg.dx,
                    [&](int v, std::string rin, proto::RenderX1Slot slot, bin::BinDeltaBatch bin_batch) {
                        put_view(v, std::move(rin), slot, std::move(bin_batch), now);
                    });
            }
            else
            {
                const bool was_retry = wg1v1.retrying;
                wg1v1.tick(now);
                if (was_retry && wg1v1.mismatch)
                    say(fmt("net.wire act=reject local=%s peer=%s why=retry_expired", cfg.wire_ver.c_str(),
                            wg1v1.peer_wire.empty() ? "-" : wg1v1.peer_wire.c_str()));
                if (s.valid() && peer_ok)
                {
                    if (now - ping_at >= 2.0)
                    {
                        ping_at = now;
                        link_metrics.last_ping_at = now;
                        std::string pdg = pack_ping_ts(now, local_in_world.load());
                        sendto(s.get(), pdg.data(), (int)pdg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                               sizeof(peer));
                    }
                    if (WireGate::active_required(cfg) && !wg1v1.hello_ok && !wg1v1.mismatch)
                    {
                        const double gap = wg1v1.retrying ? WireGate::kRetryGapS : 1.0;
                        if (now - wg1v1.last_hello_tx >= gap)
                        {
                            wg1v1.last_hello_tx = now;
                            std::string hdg = pack_hello(cfg, false);
                            sendto(s.get(), hdg.data(), (int)hdg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                                   sizeof(peer));
                        }
                    }
                }
                // A loading peer and a save transfer take the bandwidth: non-bootstrap lane retransmits wait until both
                // clear.
                if (was_netbin && peer_lanes && s.valid() && peer_ok)
                {
                    const bool pause_retx = !asmb.peer_in_world() || sx_cursor.active();
                    std::string rpkt;
                    if (lane_tx[0].poll_retransmit(now, link_metrics.rtt_s(), rpkt, pause_retx))
                        lanes.push(bin::kLaneP1, std::move(rpkt));
                    if (lane_tx[1].poll_retransmit(now, link_metrics.rtt_s(), rpkt, pause_retx))
                        lanes.push(bin::kLaneP2, std::move(rpkt));
                }
                if (!lanes.empty() && s.valid() && peer_ok)
                {
                    lanes.quality_min = link_metrics.quality_min;
                    auto tx_wire = [&](const std::string &wdg) -> bool {
                        return tx_wire_account(wdg, 0, peer_frag, st, tot_sent, nullptr, [&](const std::string &dg) {
                            return sendto(s.get(), dg.data(), (int)dg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                                          sizeof(peer)) != SOCKET_ERROR;
                        });
                    };
                    proto::drain_lanes_bundled(
                        lanes, now, lanes.default_tick_budget, peer_bundle, [&](const std::string &dg) {
                            proto::send_maybe_frag(dg, peer_frag, frag_seq, &st.frag_tx_msg, &st.frag_tx_dg, tx_wire);
                        });
                }
                if (sx_cursor.active() && s.valid() && peer_ok)
                {
                    if (now - sx_win_at >= 1.0)
                    {
                        sx_win_at = now;
                        link_metrics.sx_retry_win = sx_cursor.take_retx();
                        sx_aimd.on_window(link_metrics, cfg.sx_wan_kbps, link_metrics.sx_retry_win, now);
                    }
                    const proto::SxPace pace = proto::sx_pace(link_metrics, cfg.sx_wan_kbps);
                    const double rate_bps =
                        sx_aimd.effective_rate(pace.rate_bps, link_metrics.is_lan(), cfg.sx_wan_kbps);
                    const uint64_t s0 = sx.stats.sent;
                    sx_cursor.drain(now, rate_bps, proto::sx_burst_b(rate_bps), sx_send, sx.stats);
                    if (sx.stats.sent > s0)
                        tot_sent += (sx.stats.sent - s0);
                }
                if (asmb.bin_str_missing() && s.valid() && peer_ok && now - last_str_req_at >= 0.10)
                {
                    std::string req_dg;
                    if (asmb.build_bin_str_req(req_dg))
                    {
                        last_str_req_at = now;
                        tx_wire_account(req_dg, 0, peer_frag, st, tot_sent, nullptr, [&](const std::string &dg) {
                            return sendto(s.get(), dg.data(), (int)dg.size(), 0, reinterpret_cast<sockaddr *>(&peer),
                                          sizeof(peer)) != SOCKET_ERROR;
                        });
                    }
                }
                uint64_t fd0 = frag_rx.rx_drop;
                frag_rx.evict_expired(now);
                st.frag_rx_drop += (frag_rx.rx_drop - fd0);
                try
                {
                    sx.tick_checked(now, sx_send);
                }
                catch (const std::exception &ex)
                {
                    warn("sx", "net.err act=sx err=" + lf_quote(ex.what()));
                }
            }
            if (!hub && (dirty_now || (npc_render_at >= 0.0 && now >= npc_render_at)))
            {
                dirty_now = false;
                npc_render_at = -1.0;
                std::string rin;
                proto::RenderX1Slot slot;
                bin::BinDeltaBatch bin_batch;
                if (asmb.render_with_bin(snd.local_need(), now, cfg.dx, rin, slot, bin_batch))
                    put_view(0, std::move(rin), slot, std::move(bin_batch), now);
            }
            if (cfg.files)
            {
                for (int v = 0; v < proto::MAXV; ++v)
                {
                    if (vfile_dirty[v] && now >= vfile_next[v])
                    {
                        std::string out_file = proto::apply_bin_tags_to_json(vfile_text[v], vfile_x1[v], vfile_bin[v]);
                        if (put_file(view_path(v), out_file))
                        {
                            vfile_bin[v].clear();
                            vfile_text[v].clear();
                            vfile_x1[v] = proto::RenderX1Slot{};
                            vfile_dirty[v] = false;
                            st.written++;
                            tot_written++;
                        }
                        vfile_next[v] = now + step_s;
                    }
                }
            }
            if (now - last_stat >= 10)
            {
                uint64_t stale = asmb.stale, apps_n = asmb.apps.size(), npcs_n = asmb.npc_count();
                uint64_t ftx_msg = st.frag_tx_msg, ftx_dg = st.frag_tx_dg, frx_ok = st.frag_rx_ok,
                         frx_drop = st.frag_rx_drop;
                uint64_t hdr_lost_w = asmb.hdr_lost;
                uint64_t rx_max_b_w = hub ? 0 : rxmax_peer;
                double iat_max_w = asmb.hdr_iat_max_ms, jit_w = asmb.hdr_jitter_ms, txgap_w = asmb.hdr_tx_gap_max_ms;
                if (!hub)
                    link_metrics.set_udp_loss(proto::loss_pct(asmb.hdr_lost, asmb.hdr_win));
                if (!hub)
                    asmb.reset_win_metrics();
                if (hub)
                {
                    stale = apps_n = npcs_n = 0;
                    ftx_msg = ftx_dg = 0;
                    hdr_lost_w = 0;
                    iat_max_w = 0;
                    txgap_w = 0;
                    jit_w = 0;
                    frx_ok = hub->pre_frag_rx_ok;
                    frx_drop = hub->pre_frag_rx_drop;
                    for (auto &k : hub->c)
                        if (k.used)
                        {
                            stale += k.asmb.stale;
                            apps_n += k.asmb.apps.size();
                            npcs_n += k.asmb.npc_count();
                            ftx_msg += k.frag_tx_msg;
                            ftx_dg += k.frag_tx_dg;
                            frx_ok += k.frag_rx_ok;
                            frx_drop += k.frag_rx_drop;
                            hdr_lost_w += k.asmb.hdr_lost;
                            if (k.rx_max > rx_max_b_w)
                                rx_max_b_w = k.rx_max;
                            if (k.asmb.hdr_iat_max_ms > iat_max_w)
                                iat_max_w = k.asmb.hdr_iat_max_ms;
                            if (k.asmb.hdr_tx_gap_max_ms > txgap_w)
                                txgap_w = k.asmb.hdr_tx_gap_max_ms;
                            if (k.asmb.hdr_jitter_ms > jit_w)
                                jit_w = k.asmb.hdr_jitter_ms;
                            k.metrics.set_udp_loss(proto::loss_pct(k.asmb.hdr_lost, k.asmb.hdr_win));
                            k.asmb.reset_win_metrics();
                        }
                }
                uint64_t coal_w = 0;
                {
                    std::lock_guard<std::mutex> g(mo);
                    coal_w = out_coalesce;
                    out_coalesce = 0;
                }
                double dt_stat = std::max(0.1, now - last_stat);
                double tx_kbps = (double)st.bytes / (1024.0 * dt_stat);
                double rx_kbps = (double)st.rx_bytes / (1024.0 * dt_stat);
                uint64_t lost_for_pct = hdr_lost_w > 0 ? hdr_lost_w : st.lost;
                double loss_pct = (st.recv + lost_for_pct) > 0
                                      ? (100.0 * (double)lost_for_pct / (double)(st.recv + lost_for_pct))
                                      : 0.0;
                last_hdr_lost = hdr_lost_w;
                last_out_coalesce = coal_w;
                last_hdr_iat_max_ms = iat_max_w;
                last_hdr_tx_gap_max_ms = txgap_w;
                last_hdr_jitter_ms = jit_w;
                st.hdr_lost = hdr_lost_w;
                st.out_coalesce = coal_w;
                st.hdr_iat_max_ms = iat_max_w;
                st.hdr_tx_gap_max_ms = txgap_w;
                st.hdr_jitter_ms = jit_w;
                uint64_t zin = proto::g_zInBytes.exchange(0, std::memory_order_relaxed);
                uint64_t zout = proto::g_zOutBytes.exchange(0, std::memory_order_relaxed);
                uint64_t zus = proto::g_zUs.exchange(0, std::memory_order_relaxed);
                double zms = (double)zus / 1000.0;
                double zpct = zin > 0 ? (100.0 * (double)zout / (double)zin) : 0.0;
                double rtt_out = link_metrics.rtt_ms;
                if (hub)
                {
                    rtt_out = -1.0;
                    for (const auto &k : hub->c)
                        if (k.used && k.metrics.rtt_ms >= 0.0 && (rtt_out < 0.0 || k.metrics.rtt_ms > rtt_out))
                            rtt_out = k.metrics.rtt_ms;
                }
                st.rtt_ms = rtt_out;
                std::string r10 =
                    fmt("net.relay10 tx=%llu tx_b=%llu tx_kbps=%.1f max_b=%llu rx=%llu rx_b=%llu rx_kbps=%.1f "
                        "rx_max_b=%llu rtt_ms=%.1f loss_pct=%.1f iat_max_ms=%.0f tx_gap_max_ms=%.1f jit_ms=%.1f "
                        "loop_max_ms=%.1f "
                        "z_ms=%.1f z_pct=%.0f stale=%llu in_writes=%llu apps=%llu npcs=%llu",
                        (unsigned long long)st.sent, (unsigned long long)st.bytes, tx_kbps,
                        (unsigned long long)st.maxlen, (unsigned long long)st.recv, (unsigned long long)st.rx_bytes,
                        rx_kbps, (unsigned long long)rx_max_b_w, rtt_out, loss_pct, iat_max_w, txgap_w, jit_w,
                        loop_max_ms, zms, zpct, (unsigned long long)stale, (unsigned long long)st.written,
                        (unsigned long long)apps_n, (unsigned long long)npcs_n);
                if (st.big)
                    r10 += fmt(" over_mtu=%llu", (unsigned long long)st.big);
                if (st.last_drop)
                    r10 += fmt(" tag_drop=%llu", (unsigned long long)st.last_drop);
                if (ftx_msg)
                    r10 += fmt(" frag_tx=%llu", (unsigned long long)ftx_msg);
                if (ftx_dg)
                    r10 += fmt(" frag_tx_dg=%llu", (unsigned long long)ftx_dg);
                if (frx_ok)
                    r10 += fmt(" frag_rx=%llu", (unsigned long long)frx_ok);
                if (frx_drop)
                    r10 += fmt(" frag_drop=%llu", (unsigned long long)frx_drop);
                if (hdr_lost_w)
                    r10 += fmt(" hdr_lost=%llu", (unsigned long long)hdr_lost_w);
                if (coal_w)
                    r10 += fmt(" coal=%llu", (unsigned long long)coal_w);
                if (st.senderr)
                    r10 += fmt(" send_err=%llu", (unsigned long long)st.senderr);
                if (st.badlocal)
                    r10 += fmt(" bad_local=%llu", (unsigned long long)st.badlocal);
                if (st.badpeer)
                    r10 += fmt(" bad_peer=%llu", (unsigned long long)st.badpeer);
                if (st.lost)
                    r10 += fmt(" dropped_test=%llu", (unsigned long long)st.lost);
                say(r10);
                loop_max_ms = 0.0;
                static const char *DT[] = {"-",    "HDR",  "NPC",    "APP",  "SXW",   "SXI",   "SXC",
                                           "BYE",  "PEER", "ROSTER", "FULL", "DISC",  "DISCR", "FRAG",
                                           "NPCB", "STR",  "BUNDLE", "PING", "HELLO", "X1P1",  "X1P2"};
                static_assert(sizeof(DT) / sizeof(DT[0]) == proto::DG_TYPES, "DT size mismatch");
                auto dgstr = [](const uint64_t *n, const uint64_t *mx, std::string &o) {
                    for (int i = 1; i < proto::DG_TYPES; ++i)
                        if (n[i])
                            o += std::string(o.empty() ? "" : ",") + DT[i] + ":" +
                                 std::to_string((unsigned long long)n[i]) + "/" +
                                 std::to_string((unsigned long long)mx[i]);
                };
                auto tagstr = [&](int i, std::string &o) {
                    for (auto &kv : snd.x1_tags(i))
                        o += std::string(o.empty() ? "" : ";") + kv.first + ":" + std::to_string(kv.second);
                };
                if (hub)
                {
                    for (int i = 0; i < hub->max; ++i)
                    {
                        auto &k = hub->c[(size_t)i];
                        if (!k.used)
                            continue;
                        int headroom = k.peer_frag ? (int)(proto::FRAG_SLICE * proto::FRAG_MAX_PARTS)
                                                   : std::max(0, (int)proto::MTU_SAFE - (int)k.hdr_over);
                        std::string tp, tg;
                        dgstr(k.dg_n, k.dg_max, tp);
                        tagstr(i, tg);
                        size_t raw = snd.x1_len(i);
                        size_t raw_tags = 0;
                        for (auto &kv : snd.x1_tags(i))
                            raw_tags += kv.second;
                        say(fmt("net.sizes10 client=%d pid=%d peer_frag=%d frag_tx=%llu frag_tx_dg=%llu frag_rx=%llu "
                                "frag_drop=%llu rx_max_b=%llu tx_max_b=%llu hdr_max_b=%llu mtu_b=%d over_mtu=%llu "
                                "headroom_b=%d x1_last_b=%llu x1_max10s_b=%llu types=%s x1=%s",
                                i, k.pid, k.peer_frag ? 1 : 0, (unsigned long long)k.frag_tx_msg,
                                (unsigned long long)k.frag_tx_dg, (unsigned long long)k.frag_rx_ok,
                                (unsigned long long)k.frag_rx_drop, (unsigned long long)k.rx_max,
                                (unsigned long long)k.tx_max, (unsigned long long)k.hdr_over, (int)proto::MTU_SAFE,
                                (unsigned long long)k.tx_big, headroom, (unsigned long long)raw,
                                (unsigned long long)raw_tags, tp.empty() ? "-" : tp.c_str(),
                                tg.empty() ? "-" : tg.c_str()));
                        k.tx_n = 0;
                        k.tx_max = 0;
                        k.tx_big = 0;
                        k.frag_tx_msg = 0;
                        k.frag_tx_dg = 0;
                        k.frag_rx_ok = 0;
                        k.frag_rx_drop = 0;
                        std::fill(std::begin(k.dg_n), std::end(k.dg_n), 0);
                        std::fill(std::begin(k.dg_max), std::end(k.dg_max), 0);
                    }
                    hub->pre_frag_rx_ok = 0;
                    hub->pre_frag_rx_drop = 0;
                }
                else
                {
                    int headroom = peer_frag ? (int)(proto::FRAG_SLICE * proto::FRAG_MAX_PARTS)
                                             : std::max(0, (int)proto::MTU_SAFE - (int)hdr_over_peer);
                    std::string tp, tg;
                    dgstr(st.dg_n, st.dg_max, tp);
                    tagstr(0, tg);
                    size_t raw = snd.x1_len(0);
                    size_t raw_tags = 0;
                    for (auto &kv : snd.x1_tags(0))
                        raw_tags += kv.second;
                    say(fmt("net.sizes10 view=0 peer_frag=%d frag_tx=%llu frag_tx_dg=%llu frag_rx=%llu frag_drop=%llu "
                            "rx_max_b=%llu tx_max_b=%llu hdr_max_b=%llu mtu_b=%d over_mtu=%llu headroom_b=%d "
                            "x1_last_b=%llu x1_max10s_b=%llu types=%s x1=%s",
                            peer_frag ? 1 : 0, (unsigned long long)st.frag_tx_msg, (unsigned long long)st.frag_tx_dg,
                            (unsigned long long)st.frag_rx_ok, (unsigned long long)st.frag_rx_drop,
                            (unsigned long long)rxmax_peer, (unsigned long long)st.maxlen,
                            (unsigned long long)hdr_over_peer, (int)proto::MTU_SAFE, (unsigned long long)st.big,
                            headroom, (unsigned long long)raw, (unsigned long long)raw_tags,
                            tp.empty() ? "-" : tp.c_str(), tg.empty() ? "-" : tg.c_str()));
                }
                snd.reset_x1_tags();
                if (hub)
                {
                    say(fmt("net.hub10 clients=%d max=%d roster=%s peer_tx=%llu roster_tx=%llu full_tx=%llu "
                            "app_fwd=%llu bye_rx=%llu",
                            hub->count(), hub->max, lf_quote(hub->line()).c_str(), (unsigned long long)hub->peer_tx,
                            (unsigned long long)hub->roster_tx, (unsigned long long)hub->full_tx,
                            (unsigned long long)hub->app_fwd, (unsigned long long)hub->byes_rx));
                    if (hub->sxs.any())
                    {
                        say(fmt("net.sx10 sent=%llu recv=%llu done=%llu crc_bad=%llu req=%llu dup=%llu stale=%llu "
                                "bad=%llu crc_retry=%llu n=%llu got=%llu asked=%llu",
                                (unsigned long long)hub->sxs.sent, (unsigned long long)hub->sxs.recv,
                                (unsigned long long)hub->sxs.done, (unsigned long long)hub->sxs.crcbad,
                                (unsigned long long)hub->sxs.req, (unsigned long long)hub->sxs.dup,
                                (unsigned long long)hub->sxs.stale, (unsigned long long)hub->sxs.bad,
                                (unsigned long long)hub->sxs.crc_retry, (unsigned long long)hub->sxs.n,
                                (unsigned long long)hub->sxs.got, (unsigned long long)hub->sxs.asked));
                        hub->sxs = proto::SxStats{};
                    }
                }
                else if (crx.peer_rx || crx.roster_rx || crx.full_rx)
                    say(fmt("net.views10 you=%d max=%d peer_rx=%llu roster_rx=%llu full_rx=%llu", crx.you, crx.max,
                            (unsigned long long)crx.peer_rx, (unsigned long long)crx.roster_rx,
                            (unsigned long long)crx.full_rx));
                if (sx.stats.any())
                {
                    say(fmt("net.sx10 sent=%llu recv=%llu done=%llu crc_bad=%llu req=%llu dup=%llu stale=%llu bad=%llu "
                            "crc_retry=%llu n=%llu got=%llu asked=%llu",
                            (unsigned long long)sx.stats.sent, (unsigned long long)sx.stats.recv,
                            (unsigned long long)sx.stats.done, (unsigned long long)sx.stats.crcbad,
                            (unsigned long long)sx.stats.req, (unsigned long long)sx.stats.dup,
                            (unsigned long long)sx.stats.stale, (unsigned long long)sx.stats.bad,
                            (unsigned long long)sx.stats.crc_retry, (unsigned long long)sx.stats.n,
                            (unsigned long long)sx.stats.got, (unsigned long long)sx.stats.asked));
                    sx.stats = proto::SxStats{};
                }
                st = Stats{};
                last_stat = now;
            }
            {
                std::lock_guard<std::mutex> g(ms);
                pub = st;
                pub.hdr_lost = last_hdr_lost;
                pub.out_coalesce = last_out_coalesce;
                pub.hdr_iat_max_ms = last_hdr_iat_max_ms;
                pub.hdr_tx_gap_max_ms = last_hdr_tx_gap_max_ms;
                pub.hdr_jitter_ms = last_hdr_jitter_ms;
                pub.stale = asmb.stale;
                pub.apps = asmb.apps.size();
                pub.npcs = asmb.npc_count();
                pub.tot_sent = tot_sent;
                pub.tot_recv = tot_recv;
                pub.tot_written = tot_written;
                pub.byes_rx = byes_rx;
                pub.byes_tx = byes_tx;
                pub.peer_rx = crx.peer_rx;
                pub.roster_rx = crx.roster_rx;
                pub.full_rx = crx.full_rx;
                pub.disc_rx = disc_rx;
                pub.disc_tx = disc_tx;
                pub.p0_tx = lanes.stats.p0_tx;
                pub.p1_tx = lanes.stats.p1_tx;
                pub.p2_tx = lanes.stats.p2_tx;
                pub.p2_starve_saves = lanes.stats.p2_starve_saves;
                if (hub)
                {
                    pub.stale = 0;
                    pub.apps = 0;
                    pub.npcs = 0;
                    pub.frag_tx_msg = 0;
                    pub.frag_tx_dg = 0;
                    pub.p0_tx = 0;
                    pub.p1_tx = 0;
                    pub.p2_tx = 0;
                    pub.p2_starve_saves = 0;
                    pub.frag_rx_ok = hub->pre_frag_rx_ok;
                    pub.frag_rx_drop = hub->pre_frag_rx_drop;
                    for (auto &k : hub->c)
                        if (k.used)
                        {
                            pub.stale += k.asmb.stale;
                            pub.apps += k.asmb.apps.size();
                            pub.npcs += k.asmb.npc_count();
                            pub.frag_tx_msg += k.frag_tx_msg;
                            pub.frag_tx_dg += k.frag_tx_dg;
                            pub.frag_rx_ok += k.frag_rx_ok;
                            pub.frag_rx_drop += k.frag_rx_drop;
                            pub.p0_tx += k.lanes.stats.p0_tx;
                            pub.p1_tx += k.lanes.stats.p1_tx;
                            pub.p2_tx += k.lanes.stats.p2_tx;
                            pub.p2_starve_saves += k.lanes.stats.p2_starve_saves;
                        }
                    pub.byes_rx = hub->byes_rx;
                    pub.peer_tx = hub->peer_tx;
                    pub.roster_tx = hub->roster_tx;
                    pub.full_tx = hub->full_tx;
                    pub.app_fwd = hub->app_fwd;
                    pub.conns = hub->count();
                }
                pub.bound = s.valid();
                pub.last_rx = last_rx;
                pub.last_in = last_in;
                for (int i = 0; i < proto::MAXV; ++i)
                {
                    pub.x1budget[i] = 0;
                    pub.view_last_rx_age[i] = -1.0;
                    pub.view_peer_lanes[i] = false;
                    pub.view_peer_loading[i] = false;
                }
                if (hub)
                {
                    double hrtt = -1.0;
                    for (const auto &k : hub->c)
                        if (k.used && k.metrics.rtt_ms >= 0.0 && (hrtt < 0.0 || k.metrics.rtt_ms > hrtt))
                            hrtt = k.metrics.rtt_ms;
                    pub.rtt_ms = hrtt;
                    pub.sx_busy = hub->sx_busy(now);
                    bool any_retry = false;
                    double max_rage = 0.0;
                    std::string rpeer;
                    for (const auto &ge : hub->gates)
                    {
                        if (ge.second.retrying)
                        {
                            any_retry = true;
                            if (ge.second.retry_t0 >= 0.0)
                                max_rage = std::max(max_rage, now - ge.second.retry_t0);
                            if (rpeer.empty())
                                rpeer = ge.second.peer_wire;
                        }
                    }
                    pub.wire_retrying = any_retry;
                    pub.wire_retry_age = max_rage;
                    pub.wire_mismatch =
                        !any_retry && (hub->expired_mismatch_at > 0.0 && now - hub->expired_mismatch_at < 30.0);
                    pub.wire_peer = any_retry ? rpeer : (pub.wire_mismatch ? hub->expired_wire_peer : std::string());
                    pub.wire_hello_ok = !WireGate::active_required(cfg) || hub->count() > 0;
                    for (int i = 0; i < hub->max && i < proto::MAXV; ++i)
                    {
                        auto &k = hub->c[(size_t)i];
                        if (!k.used)
                        {
                            put_link(i, link::PeerLink{});
                            continue;
                        }
                        pub.x1budget[i] =
                            k.peer_frag ? (int)(proto::FRAG_SLICE * proto::FRAG_MAX_PARTS)
                                        : (k.hdr_over < proto::MTU_SAFE ? (int)(proto::MTU_SAFE - k.hdr_over) : 0);
                        if (k.last_rx >= 0.0)
                            pub.view_last_rx_age[i] = std::max(0.0, now - k.last_rx);
                        if (auto ge = hub->gates.find(k.akey); ge != hub->gates.end())
                            put_link(i, ge->second.peer_link);
                        pub.view_peer_lanes[i] = netbin_on.load() && k.peer_lanes;
                        pub.view_peer_loading[i] = k.asmb.peer_loading();
                    }
                }
                else
                {
                    pub.rtt_ms = link_metrics.rtt_ms;
                    pub.sx_busy = sx.busy(now) || sx_cursor.active();
                    pub.view_peer_lanes[0] = netbin_on.load() && peer_lanes;
                    pub.view_peer_loading[0] = asmb.peer_loading();
                    pub.wire_mismatch = wg1v1.mismatch;
                    pub.wire_retrying = wg1v1.retrying;
                    pub.wire_hello_ok = wg1v1.allow_data(cfg);
                    pub.wire_retry_age =
                        (wg1v1.retrying && wg1v1.retry_t0 >= 0.0) ? std::max(0.0, now - wg1v1.retry_t0) : 0.0;
                    pub.wire_peer = wg1v1.peer_wire;
                    put_link(0, wg1v1.peer_link);
                    pub.rxmax = rxmax_peer;
                    pub.x1budget[0] =
                        peer_frag ? (int)(proto::FRAG_SLICE * proto::FRAG_MAX_PARTS)
                                  : (hdr_over_peer < proto::MTU_SAFE ? (int)(proto::MTU_SAFE - hdr_over_peer) : 0);
                    if (last_rx >= 0.0)
                        pub.view_last_rx_age[0] = std::max(0.0, now - last_rx);
                    if (crx.you > 0)
                    {
                        Roster rsnap;
                        {
                            std::lock_guard<std::mutex> rg(mi);
                            rsnap = ros;
                        }
                        for (int v = 1; v < proto::MAXV; ++v)
                        {
                            if (crx.cv[v].pid < 0)
                                continue;
                            for (const auto &re : rsnap.peers)
                                if (re.pid == crx.cv[v].pid && re.st == "up" && last_rx >= 0.0)
                                {
                                    pub.view_last_rx_age[v] = std::max(0.0, now - last_rx);
                                    break;
                                }
                        }
                    }
                }
            }
            double iter_ms = (clock_s() - iter_t0) * 1000.0;
            if (iter_ms > loop_max_ms)
                loop_max_ms = iter_ms;
            double deadline = next_tick;
            if (!hub && npc_render_at >= 0.0 && npc_render_at < deadline)
                deadline = npc_render_at;
            if (hub)
            {
                double hr = hub->next_render_at();
                if (hr >= 0.0 && hr < deadline)
                    deadline = hr;
                if (hub->sx_cursor_due(now) && now + 0.005 < deadline)
                    deadline = now + 0.005;
            }
            else if (sx_cursor.active() && now >= sx_cursor.until_at && now + 0.005 < deadline)
            {
                deadline = now + 0.005;
            }
            if (cfg.files)
            {
                for (int v = 0; v < proto::MAXV; ++v)
                    if (vfile_dirty[v] && vfile_next[v] < deadline)
                        deadline = vfile_next[v];
            }
#ifndef S2X_RELEASE
            if (!wan_sim.empty() && wan_sim.next_at() < deadline)
                deadline = wan_sim.next_at();
#endif
            double wait_ms = net_loop_wait_ms(deadline, clock_s(), rx_capped);
            if (wait_ms > 0.0)
            {
                DWORD wto = (DWORD)wait_ms + 50;
                if (tmr.arm_ms(wait_ms))
                {
                    HANDLE hs[3] = {wake, tmr.handle(), rx_ev};
                    DWORD cnt = (s.valid() && rx_ev != WSA_INVALID_EVENT) ? 3 : 2;
                    WaitForMultipleObjects(cnt, hs, FALSE, wto);
                }
                else if (s.valid() && rx_ev != WSA_INVALID_EVENT)
                {
                    HANDLE hs[2] = {wake, rx_ev};
                    WaitForMultipleObjects(2, hs, FALSE, (DWORD)std::max(1.0, wait_ms));
                }
                else
                    WaitForSingleObject(wake, (DWORD)std::max(1.0, wait_ms));
            }
        }
        if (cfg.files)
        {
            for (int v = 0; v < proto::MAXV; ++v)
                if (vfile_dirty[v])
                    put_file(view_path(v), proto::apply_bin_tags_to_json(vfile_text[v], vfile_x1[v], vfile_bin[v]));
        }
        s.close();
        if (rx_ev != WSA_INVALID_EVENT)
            WSACloseEvent(rx_ev);
    }
    catch (const std::exception &ex)
    {
        err_log("net.err act=thread_stop err=" + lf_quote(ex.what()));
    }
    catch (...)
    {
        err_log("net.err act=thread_stop err=unknown_exception");
    }
    alive = false;
}
} // namespace s2r
