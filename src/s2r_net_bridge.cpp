// Bridge/mailbox: Net public entry points and the relay worker thread lifecycle.
#include "s2r_net_internal.h"

namespace s2r
{
Net::Net() : p_(std::make_unique<Impl>())
{
    p_->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

Net::~Net()
{
    stop();
    if (p_->wake)
        CloseHandle(p_->wake);
}

void Net::set_log_lvl(LogLvlFn fn)
{
    p_->log_lvl = std::move(fn);
}

void Net::set_link_metrics(int pid_or_0, int ping_ms, float quality_min)
{
    {
        std::lock_guard<std::mutex> g(p_->m_metrics);
        p_->pending_metrics.push_back(Impl::MetricUpdate{pid_or_0, 0, ping_ms, quality_min, false, false});
    }
    if (p_->wake)
        SetEvent(p_->wake);
}

void Net::set_link_metrics_port(uint16_t local_port, int ping_ms, float quality_min, bool proxy_active)
{
    {
        std::lock_guard<std::mutex> g(p_->m_metrics);
        p_->pending_metrics.push_back(Impl::MetricUpdate{0, local_port, ping_ms, quality_min, true, proxy_active});
    }
    if (p_->wake)
        SetEvent(p_->wake);
}

void Net::set_local_in_world(bool live)
{
    p_->local_in_world.store(live, std::memory_order_release);
}

void Net::mark_npc_bin_dirty()
{
    p_->bin_dirty_req.fetch_add(1, std::memory_order_acq_rel);
    if (p_->wake)
        SetEvent(p_->wake);
}

void Net::set_sx_ram_builder(SxBuildFn fn)
{
    {
        std::lock_guard<std::mutex> g(p_->m_sx);
        p_->sx_ram_builder = std::move(fn);
        ++p_->sx_builder_seq;
    }
    if (p_->wake)
        SetEvent(p_->wake);
}

void Net::put_sx_pkg(std::string wid, std::string data, std::string base_hguid)
{
    {
        std::lock_guard<std::mutex> g(p_->m_sx);
        p_->sx_pending_pkgs.push_back(Impl::PendingSxPkg{std::move(wid), std::move(data), std::move(base_hguid)});
    }
    if (p_->wake)
        SetEvent(p_->wake);
}

void Net::set_sx_raw_want(std::string wid, std::string base_hguid, SxRecvFn on_done)
{
    {
        std::lock_guard<std::mutex> g(p_->m_sx);
        p_->sx_raw_active = true;
        p_->sx_raw_wid = std::move(wid);
        p_->sx_raw_base_hguid = std::move(base_hguid);
        p_->sx_raw_cb = std::move(on_done);
        ++p_->sx_raw_seq;
    }
    if (p_->wake)
        SetEvent(p_->wake);
}

void Net::clear_sx_raw_want()
{
    {
        std::lock_guard<std::mutex> g(p_->m_sx);
        p_->sx_raw_active = false;
        p_->sx_raw_wid.clear();
        p_->sx_raw_base_hguid.clear();
        p_->sx_raw_cb = nullptr;
        ++p_->sx_raw_seq;
    }
    if (p_->wake)
        SetEvent(p_->wake);
}

void Net::clear_sx_pending()
{
    std::lock_guard<std::mutex> g(p_->m_sx);
    p_->sx_pending_pkgs.clear();
}

bool Net::start(const Config &c, LogFn log)
{
    stop();
    if (c.listen <= 0 || c.listen > 65535 || c.peer_port <= 0 || c.peer_port > 65535 || c.peer_host.empty())
        return false;
    p_->cfg = c;
    if (p_->cfg.loop_ms < 1)
        p_->cfg.loop_ms = 1;
    p_->log = std::move(log);
    p_->stop = false;
    p_->bye_req = false;
    p_->bye_done = false;
    p_->hubm = c.role == "host" && c.maxclients > 1;
    p_->netbin_on.store(c.netbin);
    p_->hot_retry_on.store(c.hot_retry);
    p_->reload_req.store(false);
    {
        std::lock_guard<std::mutex> g(p_->mo);
        p_->out_text.clear();
        p_->out_new = false;
        p_->world_out.clear();
    }
    {
        std::lock_guard<std::mutex> g(p_->ms);
        p_->pub = Stats{};
    }
    {
        std::lock_guard<std::mutex> g(p_->ml);
        for (auto &l : p_->link_pub)
            l = link::PeerLink{};
    }
    {
        std::lock_guard<std::mutex> g(p_->m_metrics);
        p_->pending_metrics.clear();
    }
    {
        std::lock_guard<std::mutex> g(p_->mi);
        p_->in_text.clear();
        p_->in_seq = 0;
        for (int i = 0; i < proto::MAXV; ++i)
        {
            p_->vin_text[i].clear();
            p_->vin_seq[i] = 0;
            p_->vin_x1[i] = proto::RenderX1Slot{};
            p_->vin_bin[i].clear();
            p_->pose_head[i] = 0;
            p_->pose_len[i] = 0;
        }
        p_->ros = Roster{};
        p_->bye_n = 0;
        p_->bye_sid.clear();
        p_->bye_real = false;
        for (int i = 0; i < proto::MAXV; ++i)
        {
            p_->vbye_n[i] = 0;
            p_->vbye_sid[i].clear();
            p_->vbye_real[i] = false;
        }
        if (p_->hubm)
        {
            p_->ros.hub = true;
            p_->ros.you = 0;
            p_->ros.max = std::clamp(c.maxclients, 1, proto::MAXV);
        }
    }
    if (c.files)
    {
        DeleteFileW((c.dir + L"in.json").c_str());
        for (int i = 1; i < proto::MAXV; ++i)
            DeleteFileW((c.dir + L"in_v" + std::to_wstring(i) + L".json").c_str());
    }
    p_->alive = true;
    p_->th = std::thread([this] { p_->run(); });
    return true;
}

void Net::stop()
{
    if (!p_->th.joinable())
        return;
    p_->stop = true;
    SetEvent(p_->wake);
    p_->th.join();
    p_->alive = false;
}

bool Net::running() const
{
    return p_->alive.load();
}

bool Net::hub() const
{
    return p_->hubm.load();
}

void Net::put_out(std::string text)
{
    {
        std::lock_guard<std::mutex> g(p_->mo);
        if (p_->out_new)
            ++p_->out_coalesce;
        p_->out_text = std::move(text);
        p_->out_new = true;
    }
    SetEvent(p_->wake);
}

bool Net::take_in(std::string &text, uint64_t &seq)
{
    return take_in(0, text, seq);
}

size_t Net::drain_poses(int view, PoseStamp *out, size_t max_out)
{
    if (view < 0 || view >= proto::MAXV || !out || max_out == 0)
        return 0;
    std::lock_guard<std::mutex> g(p_->mi);
    const size_t n = std::min(p_->pose_len[view], max_out);
    for (size_t i = 0; i < n; ++i)
    {
        out[i] = p_->pose_ring[view][p_->pose_head[view]];
        p_->pose_head[view] = (p_->pose_head[view] + 1) % Impl::kPoseCap;
    }
    p_->pose_len[view] -= n;
    return n;
}

bool Net::take_in(int view, std::string &text, uint64_t &seq)
{
    if (view < 0 || view >= proto::MAXV)
        return false;
    std::string base;
    proto::RenderX1Slot slot;
    bin::BinDeltaBatch batch;
    bool need_splice = false;
    {
        std::lock_guard<std::mutex> g(p_->mi);
        uint64_t &cur_seq = (view == 0) ? p_->in_seq : p_->vin_seq[view];
        if (cur_seq == seq)
            return false;
        base = (view == 0) ? p_->in_text : p_->vin_text[view];
        if (!p_->vin_bin[view].empty() && !p_->vin_x1[view].has_ascii_nn)
        {
            slot = p_->vin_x1[view];
            batch = std::move(p_->vin_bin[view]);
            p_->vin_bin[view].clear();
            need_splice = true;
        }
        seq = cur_seq;
    }
    if (need_splice)
        text = proto::apply_bin_tags_to_json(base, slot, batch);
    else
        text = std::move(base);
    return true;
}

bool Net::peek_in(std::string &text, uint64_t &seq)
{
    std::string base;
    proto::RenderX1Slot slot;
    bin::BinDeltaBatch batch;
    bool need_splice = false;
    {
        std::lock_guard<std::mutex> g(p_->mi);
        const uint64_t cur_seq = p_->in_seq;
        if (cur_seq == seq)
            return false;
        base = p_->in_text;
        if (!p_->vin_bin[0].empty() && !p_->vin_x1[0].has_ascii_nn)
        {
            slot = p_->vin_x1[0];
            batch = p_->vin_bin[0];
            need_splice = true;
        }
        seq = cur_seq;
    }
    if (need_splice)
        text = proto::apply_bin_tags_to_json(base, slot, batch);
    else
        text = std::move(base);
    return true;
}

bool Net::bye(int wait_ms)
{
    if (!p_->alive.load())
        return false;
    p_->bye_done = false;
    p_->bye_req = true;
    SetEvent(p_->wake);
    for (int i = 0; i < wait_ms && !p_->bye_done.load(); ++i)
        Sleep(1);
    return p_->bye_done.load();
}

bool Net::take_bye(uint64_t &seen, std::string &sid, bool *real)
{
    std::lock_guard<std::mutex> g(p_->mi);
    if (p_->bye_n == seen)
        return false;
    seen = p_->bye_n;
    sid = p_->bye_sid;
    if (real)
        *real = p_->bye_real;
    return true;
}

bool Net::take_bye(int view, uint64_t &seen, std::string &sid, bool *real)
{
    if (view == 0)
        return take_bye(seen, sid, real);
    if (view < 0 || view >= proto::MAXV)
        return false;
    std::lock_guard<std::mutex> g(p_->mi);
    if (p_->vbye_n[view] == seen)
        return false;
    seen = p_->vbye_n[view];
    sid = p_->vbye_sid[view];
    if (real)
        *real = p_->vbye_real[view];
    return true;
}

void Net::put_world(std::string w)
{
    {
        std::lock_guard<std::mutex> g(p_->mo);
        p_->world_out = std::move(w);
    }
    SetEvent(p_->wake);
}

Roster Net::roster() const
{
    std::lock_guard<std::mutex> g(p_->mi);
    return p_->ros;
}

Stats Net::stats() const
{
    std::lock_guard<std::mutex> g(p_->ms);
    return p_->pub;
}

bool Net::peer_link(int view, link::PeerLink &out) const
{
    if (view < 0 || view >= proto::MAXV)
        return false;
    std::lock_guard<std::mutex> g(p_->ml);
    out = p_->link_pub[view];
    return true;
}

int Net::x1_budget(int view) const
{
    if (view < 0 || view >= proto::MAXV)
        return 0;
    std::lock_guard<std::mutex> g(p_->ms);
    return p_->pub.x1budget[view];
}

const Config &Net::config() const
{
    return p_->cfg;
}

void Net::set_netbin(bool on)
{
    p_->netbin_on.store(on);
    if (p_->wake)
        SetEvent(p_->wake);
}

bool Net::netbin() const
{
    return p_->netbin_on.load();
}

void Net::set_hot_retry(bool on)
{
    p_->hot_retry_on.store(on);
    if (p_->wake)
        SetEvent(p_->wake);
}

void Net::notify_reloading()
{
    if (!p_->alive.load())
        return;
    p_->reload_req.store(true);
    if (p_->wake)
        SetEvent(p_->wake);
    for (int i = 0; i < 100 && p_->reload_req.load() && p_->alive.load(); ++i)
        Sleep(1);
}

} // namespace s2r
