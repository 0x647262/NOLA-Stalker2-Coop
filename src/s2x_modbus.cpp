#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include "nola_mod_api.h"
#include "s2x.h"
#include "s2x_hot_reg.h"
#include "s2x_modbus.h"
#include "s2x_modsub.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace s2x_modbus
{
namespace
{
constexpr double kTxWindowSec = 1.5;
constexpr size_t kTxWireCap = 750;
constexpr size_t kTxRingMax = 128;
constexpr size_t kRxEventCap = 256;
constexpr size_t kRxSeenCap = 512;
// Reserved mod id of the host-hash records (`H` kind). Never delivered to mods.
constexpr std::string_view kHostHashMod = "nola.hh";

using ModKvMap = std::map<std::string, std::map<std::string, std::string>>;

bool id_char_ok(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
           c == '-';
}

size_t mod_bytes(const std::map<std::string, std::string> &m) noexcept
{
    size_t tot = 0;
    for (const auto &[k, v] : m)
        tot += k.size() + v.size();
    return tot;
}

bool set_kv_in_map(ModKvMap &scope, std::string_view mod_id, std::string_view key, std::string_view val)
{
    if (!valid_id(mod_id) || !valid_id(key) || val.size() > kMaxValBytes)
        return false;
    std::string mkey(mod_id);
    std::string kstr(key);
    if (val.empty())
    {
        auto mit = scope.find(mkey);
        if (mit != scope.end())
        {
            mit->second.erase(kstr);
            if (mit->second.empty())
                scope.erase(mit);
        }
        return true;
    }

    auto &mm = scope[mkey];
    auto kit = mm.find(kstr);
    const size_t curBytes = mod_bytes(mm);
    if (kit != mm.end())
    {
        const size_t nextBytes = curBytes - kit->second.size() + val.size();
        if (nextBytes > kMaxScopeBytes)
            return false;
        kit->second.assign(val);
        return true;
    }
    if (mm.size() + 1 > kMaxScopeKeys || curBytes + kstr.size() + val.size() > kMaxScopeBytes)
        return false;
    mm.emplace(std::move(kstr), std::string(val));
    return true;
}

std::string encode_kv_map(const ModKvMap &scope)
{
    std::string out(kKvSentinelLen, '\0');
    out[0] = 'N';
    out[1] = 'K';
    out[2] = 'V';
    out[3] = '\x01';
    for (const auto &[mod_id, mm] : scope)
    {
        if (!valid_id(mod_id))
            continue;
        for (const auto &[key, val] : mm)
        {
            if (!valid_id(key) || val.empty() || val.size() > kMaxValBytes)
                continue;
            out.push_back(static_cast<char>(static_cast<uint8_t>(mod_id.size())));
            out.append(mod_id);
            out.push_back(static_cast<char>(static_cast<uint8_t>(key.size())));
            out.append(key);
            const uint16_t vlen = static_cast<uint16_t>(val.size());
            out.push_back(static_cast<char>(vlen & 0xFFu));
            out.push_back(static_cast<char>((vlen >> 8) & 0xFFu));
            out.append(val);
        }
    }
    return out;
}

bool decode_kv_map(std::string_view blob, ModKvMap &out)
{
    out.clear();
    if (blob.empty())
        return true;
    if (!is_kv_populated(blob))
        return false;
    size_t pos = kKvSentinelLen;
    while (pos < blob.size())
    {
        if (pos + 2 > blob.size())
            return false;
        const uint8_t mlen = static_cast<uint8_t>(blob[pos++]);
        if (mlen == 0 || pos + mlen + 1 > blob.size())
            return false;
        std::string_view mod_id = blob.substr(pos, mlen);
        pos += mlen;

        const uint8_t klen = static_cast<uint8_t>(blob[pos++]);
        if (klen == 0 || pos + klen + 2 > blob.size())
            return false;
        std::string_view key = blob.substr(pos, klen);
        pos += klen;

        const uint16_t vlen = static_cast<uint16_t>(static_cast<uint8_t>(blob[pos])) |
                              (static_cast<uint16_t>(static_cast<uint8_t>(blob[pos + 1])) << 8);
        pos += 2;
        if (vlen == 0 || vlen > kMaxValBytes || pos + vlen > blob.size())
            return false;
        std::string_view val = blob.substr(pos, vlen);
        pos += vlen;

        if (!set_kv_in_map(out, mod_id, key, val))
            return false;
    }
    return true;
}

struct TokenBucket
{
    double tokens = static_cast<double>(kRateLimitBps);
    double last_t = -1.0;

    bool consume(double now_s, size_t raw_bytes) noexcept
    {
        const double cost = static_cast<double>(std::max<size_t>(1, raw_bytes));
        if (last_t < 0.0)
        {
            last_t = now_s;
            tokens = static_cast<double>(kRateLimitBps);
        }
        else if (now_s > last_t)
        {
            tokens = std::min(static_cast<double>(kRateLimitBps),
                              tokens + (now_s - last_t) * static_cast<double>(kRateLimitBps));
            last_t = now_s;
        }
        if (tokens < cost)
            return false;
        tokens -= cost;
        return true;
    }
};

struct TxItem
{
    uint64_t seq = 0;
    double at = 0.0;
    std::string wire;
};

struct RxPeerState
{
    uint64_t max_seq = 0;
    std::deque<uint64_t> seen_order;
    std::unordered_set<uint64_t> seen_set;

    bool accept_seq(uint64_t seq)
    {
        if (seq == 0)
            return false;
        if (seen_set.find(seq) != seen_set.end())
            return false;
        if (max_seq > kRxSeenCap && seq <= max_seq - kRxSeenCap)
            return false;
        seen_order.push_back(seq);
        seen_set.insert(seq);
        if (seq > max_seq)
            max_seq = seq;
        while (seen_order.size() > kRxSeenCap)
        {
            seen_set.erase(seen_order.front());
            seen_order.pop_front();
        }
        return true;
    }
};

struct NolaModApiHub
{
    NolaModApiV1 vtable{};
    std::atomic<const NolaModApiV1 *> active_impl{nullptr};
    std::mutex cb_mu;
    uint64_t next_id = 1;
    struct Sub
    {
        uint64_t id = 0;
        std::string filter;
        NolaModEventFn fn = nullptr;
        void *user = nullptr;
    };
    std::vector<Sub> subs;
};

NolaModApiHub *get_hub();

int __cdecl hub_is_coop()
{
    auto *p = get_hub()->active_impl.load(std::memory_order_acquire);
    return (p && p->is_coop) ? p->is_coop() : 0;
}
int __cdecl hub_is_host()
{
    auto *p = get_hub()->active_impl.load(std::memory_order_acquire);
    return (p && p->is_host) ? p->is_host() : 0;
}
int __cdecl hub_my_pid()
{
    auto *p = get_hub()->active_impl.load(std::memory_order_acquire);
    return (p && p->my_pid) ? p->my_pid() : 0;
}
int __cdecl hub_emit_event(const char *mod_id, const char *key, const char *payload, size_t payload_len)
{
    auto *p = get_hub()->active_impl.load(std::memory_order_acquire);
    return (p && p->emit_event) ? p->emit_event(mod_id, key, payload, payload_len) : 0;
}
int __cdecl hub_set_player_state(const char *mod_id, const char *key, const char *val, size_t val_len)
{
    auto *p = get_hub()->active_impl.load(std::memory_order_acquire);
    return (p && p->set_player_state) ? p->set_player_state(mod_id, key, val, val_len) : 0;
}
int __cdecl hub_set_world_state(const char *mod_id, const char *key, const char *val, size_t val_len)
{
    auto *p = get_hub()->active_impl.load(std::memory_order_acquire);
    return (p && p->set_world_state) ? p->set_world_state(mod_id, key, val, val_len) : 0;
}
int __cdecl hub_get_player_state(int pid, const char *mod_id, const char *key, char *out_buf, size_t out_cap,
                                 size_t *out_len)
{
    auto *p = get_hub()->active_impl.load(std::memory_order_acquire);
    return (p && p->get_player_state) ? p->get_player_state(pid, mod_id, key, out_buf, out_cap, out_len) : 0;
}
int __cdecl hub_get_world_state(const char *mod_id, const char *key, char *out_buf, size_t out_cap, size_t *out_len)
{
    auto *p = get_hub()->active_impl.load(std::memory_order_acquire);
    return (p && p->get_world_state) ? p->get_world_state(mod_id, key, out_buf, out_cap, out_len) : 0;
}
uint64_t __cdecl hub_subscribe_events(const char *mod_id_filter, NolaModEventFn fn, void *user)
{
    if (!fn)
        return 0;
    std::string filter = (mod_id_filter && *mod_id_filter) ? std::string(mod_id_filter) : std::string();
    if (!filter.empty() && !valid_id(filter))
        return 0;
    auto *h = get_hub();
    std::lock_guard<std::mutex> lk(h->cb_mu);
    const uint64_t id = h->next_id++;
    h->subs.push_back({id, std::move(filter), fn, user});
    return id;
}
void __cdecl hub_unsubscribe_events(uint64_t handle)
{
    if (handle == 0)
        return;
    auto *h = get_hub();
    std::lock_guard<std::mutex> lk(h->cb_mu);
    h->subs.erase(std::remove_if(h->subs.begin(), h->subs.end(),
                                 [handle](const NolaModApiHub::Sub &s) { return s.id == handle; }),
                  h->subs.end());
}

void hub_dispatch_event(const ModEvent &ev)
{
    auto *h = get_hub();
    std::vector<NolaModApiHub::Sub> snap;
    {
        std::lock_guard<std::mutex> lk(h->cb_mu);
        for (const auto &s : h->subs)
        {
            if (s.filter.empty() || s.filter == ev.mod_id)
                snap.push_back(s);
        }
    }
    for (const auto &s : snap)
        s.fn(ev.sender_pid, ev.mod_id.c_str(), ev.key.c_str(), ev.payload.data(), ev.payload.size(), s.user);
}

NolaModApiHub *create_or_load_hub()
{
    wchar_t mname[64];
    std::swprintf(mname, 64, L"Local\\NolaModApiHub_%lu", static_cast<unsigned long>(GetCurrentProcessId()));
    HANDLE mx = CreateMutexW(nullptr, FALSE, mname);
    if (mx)
        WaitForSingleObject(mx, INFINITE);

    NolaModApiHub *hub = nullptr;
    wchar_t buf[64]{};
    DWORD n = GetEnvironmentVariableW(L"NOLA_MOD_API_PTR", buf, 64);
    if (n > 0 && n < 64)
    {
        wchar_t *endp = nullptr;
        uintptr_t ptr = static_cast<uintptr_t>(std::wcstoull(buf, &endp, 16));
        if (endp != buf && ptr != 0)
            hub = reinterpret_cast<NolaModApiHub *>(ptr);
    }
    if (!hub)
    {
        hub = new NolaModApiHub();
        hub->vtable.struct_size = sizeof(NolaModApiV1);
        hub->vtable.api_version = NOLA_MOD_API_V1_VERSION;
        hub->vtable.is_coop = &hub_is_coop;
        hub->vtable.is_host = &hub_is_host;
        hub->vtable.my_pid = &hub_my_pid;
        hub->vtable.emit_event = &hub_emit_event;
        hub->vtable.set_player_state = &hub_set_player_state;
        hub->vtable.set_world_state = &hub_set_world_state;
        hub->vtable.get_player_state = &hub_get_player_state;
        hub->vtable.get_world_state = &hub_get_world_state;
        hub->vtable.subscribe_events = &hub_subscribe_events;
        hub->vtable.unsubscribe_events = &hub_unsubscribe_events;
        wchar_t ptrBuf[32];
        std::swprintf(ptrBuf, 32, L"%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hub)));
        SetEnvironmentVariableW(L"NOLA_MOD_API_PTR", ptrBuf);
    }

    if (mx)
    {
        ReleaseMutex(mx);
        CloseHandle(mx);
    }
    return hub;
}

NolaModApiHub *get_hub()
{
    static NolaModApiHub *g_hub = create_or_load_hub();
    return g_hub;
}

class Bus
{
  public:
    std::string export_world_kv()
    {
        std::lock_guard<std::mutex> lk(mu_);
        return encode_kv_map(world_kv_);
    }

    bool import_world_kv(std::string_view blob)
    {
        ModKvMap parsed;
        if (!decode_kv_map(blob, parsed))
        {
            x0::logf(x0::LogLevel::Warn, "modbus.import_err scope=world bytes=%zu", blob.size());
            return false;
        }
        std::lock_guard<std::mutex> lk(mu_);
        world_kv_ = std::move(parsed);
        clear_state_seq_prefix_locked("W:");
        return true;
    }

    std::string export_player_kv(int owner_pid)
    {
        const int eff = owner_pid < 0 ? x0::my_pid() : owner_pid;
        std::lock_guard<std::mutex> lk(mu_);
        auto it = player_kv_.find(eff);
        if (it == player_kv_.end())
            return encode_kv_map(ModKvMap{});
        return encode_kv_map(it->second);
    }

    bool import_player_kv(int owner_pid, std::string_view blob)
    {
        ModKvMap parsed;
        if (!decode_kv_map(blob, parsed))
        {
            x0::logf(x0::LogLevel::Warn, "modbus.import_err scope=player pid=%d bytes=%zu", owner_pid, blob.size());
            return false;
        }
        const int eff = owner_pid < 0 ? x0::my_pid() : owner_pid;
        std::lock_guard<std::mutex> lk(mu_);
        if (parsed.empty())
            player_kv_.erase(eff);
        else
            player_kv_[eff] = std::move(parsed);
        clear_state_seq_prefix_locked("P:" + std::to_string(eff) + ":");
        return true;
    }

    void on_host_rx_player_kv(std::function<void(int view, int sender_pid, std::string_view kv_blob)> cb)
    {
        std::lock_guard<std::mutex> lk(mu_);
        host_rx_cb_ = std::move(cb);
    }

    bool emit_event(std::string_view mod_id, std::string_view key, std::string_view payload)
    {
        if (!valid_id(mod_id) || !valid_id(key) || payload.size() > kMaxValBytes)
            return false;
        const int pid = x0::my_pid();
        const double nowS = x0::now();
        std::lock_guard<std::mutex> lk(mu_);
        if (!consume_bucket_locked(tx_buckets_, pid, mod_id, nowS, payload.size()))
        {
            x0::log_everyf(x0::LogLevel::Warn, "modbus.tx_rl", 2.0, "modbus.ratelimit dir=tx pid=%d mod=%.*s", pid,
                           static_cast<int>(mod_id.size()), mod_id.data());
            return false;
        }
        enqueue_tx_locked('E', mod_id, key, payload, nowS);
        return true;
    }

    bool set_player_state(std::string_view mod_id, std::string_view key, std::string_view val)
    {
        if (!valid_id(mod_id) || !valid_id(key) || val.size() > kMaxValBytes)
            return false;
        const int pid = x0::my_pid();
        const double nowS = x0::now();
        std::lock_guard<std::mutex> lk(mu_);
        if (!consume_bucket_locked(tx_buckets_, pid, mod_id, nowS, val.size()))
        {
            x0::log_everyf(x0::LogLevel::Warn, "modbus.tx_rl", 2.0, "modbus.ratelimit dir=tx pid=%d mod=%.*s", pid,
                           static_cast<int>(mod_id.size()), mod_id.data());
            return false;
        }
        if (!set_kv_in_map(player_kv_[pid], mod_id, key, val))
            return false;
        if (player_kv_[pid].empty())
            player_kv_.erase(pid);
        enqueue_tx_locked('P', mod_id, key, val, nowS);
        return true;
    }

    bool set_world_state(std::string_view mod_id, std::string_view key, std::string_view val)
    {
        if (!x0::is_host())
            return false;
        if (!valid_id(mod_id) || !valid_id(key) || val.size() > kMaxValBytes)
            return false;
        const double nowS = x0::now();
        std::lock_guard<std::mutex> lk(mu_);
        if (!consume_bucket_locked(tx_buckets_, 0, mod_id, nowS, val.size()))
        {
            x0::log_everyf(x0::LogLevel::Warn, "modbus.tx_rl", 2.0, "modbus.ratelimit dir=tx pid=0 mod=%.*s",
                           static_cast<int>(mod_id.size()), mod_id.data());
            return false;
        }
        if (!set_kv_in_map(world_kv_, mod_id, key, val))
            return false;
        enqueue_tx_locked('W', mod_id, key, val, nowS);
        return true;
    }

    bool get_player_state(int owner_pid, std::string_view mod_id, std::string_view key, std::string &out_val)
    {
        out_val.clear();
        if (!valid_id(mod_id) || !valid_id(key))
            return false;
        const int eff = owner_pid < 0 ? x0::my_pid() : owner_pid;
        std::lock_guard<std::mutex> lk(mu_);
        auto pit = player_kv_.find(eff);
        if (pit == player_kv_.end())
            return false;
        auto mit = pit->second.find(std::string(mod_id));
        if (mit == pit->second.end())
            return false;
        auto kit = mit->second.find(std::string(key));
        if (kit == mit->second.end())
            return false;
        out_val = kit->second;
        return true;
    }

    bool get_world_state(std::string_view mod_id, std::string_view key, std::string &out_val)
    {
        out_val.clear();
        if (!valid_id(mod_id) || !valid_id(key))
            return false;
        std::lock_guard<std::mutex> lk(mu_);
        auto mit = world_kv_.find(std::string(mod_id));
        if (mit == world_kv_.end())
            return false;
        auto kit = mit->second.find(std::string(key));
        if (kit == mit->second.end())
            return false;
        out_val = kit->second;
        return true;
    }

    std::vector<ModEvent> poll_events(size_t max_count)
    {
        std::vector<ModEvent> out;
        std::lock_guard<std::mutex> lk(mu_);
        const size_t n = std::min(max_count, rx_events_.size());
        out.reserve(n);
        for (size_t i = 0; i < n; ++i)
        {
            out.push_back(std::move(rx_events_.front()));
            rx_events_.pop_front();
        }
        return out;
    }

    std::string produce_tx()
    {
        const double nowS = x0::now();
        std::lock_guard<std::mutex> lk(mu_);
        prune_tx_locked(nowS);
        const size_t n = tx_ring_.size();
        if (n == 0)
            return {};
        // Oldest-first round robin: resume at the first entry at or after the cursor and wrap past the ring end, so
        // every live entry gets wire airtime within a bounded number of ticks.
        const auto first = std::lower_bound(tx_ring_.begin(), tx_ring_.end(), tx_cursor_seq_,
                                            [](const TxItem &item, uint64_t seq) { return item.seq < seq; });
        const size_t start = first == tx_ring_.end() ? 0 : static_cast<size_t>(first - tx_ring_.begin());
        std::string out;
        size_t bytes = 0;
        size_t sent = 0;
        for (; sent < n; ++sent)
        {
            const TxItem &item = tx_ring_[(start + sent) % n];
            const size_t add = sent == 0 ? item.wire.size() : 1 + item.wire.size();
            if (bytes + add > kTxWireCap)
                break;
            if (sent != 0)
                out.push_back(';');
            out.append(item.wire);
            bytes += add;
        }
        if (sent < n)
            tx_cursor_seq_ = tx_ring_[(start + sent) % n].seq;
        return out;
    }

    void on_rx(int view, std::string_view raw)
    {
        if (raw.empty())
            return;
        const int sender_pid = x0::is_host() ? (view + 1) : x0::view_pid(view);
        if (sender_pid < 0 || sender_pid == x0::my_pid())
            return;

        const double nowS = x0::now();
        std::vector<ModEvent> hubEvents;
        std::vector<ModEvent> bpEvents;
        std::function<void(int, int, std::string_view)> hostCb;
        std::string hostKvBlob;
        bool fireHostKv = false;

        {
            std::lock_guard<std::mutex> lk(mu_);
            size_t pos = 0;
            while (pos <= raw.size())
            {
                const size_t sep = raw.find(';', pos);
                std::string_view rec = (sep == std::string_view::npos) ? raw.substr(pos) : raw.substr(pos, sep - pos);
                pos = (sep == std::string_view::npos) ? (raw.size() + 1) : (sep + 1);
                if (rec.empty())
                    continue;

                std::string_view parts[5];
                int np = 0;
                size_t fp = 0;
                bool extra = false;
                while (fp <= rec.size())
                {
                    const size_t bar = rec.find('|', fp);
                    if (np == 5)
                    {
                        extra = true;
                        break;
                    }
                    parts[np++] = (bar == std::string_view::npos) ? rec.substr(fp) : rec.substr(fp, bar - fp);
                    if (bar == std::string_view::npos)
                        break;
                    fp = bar + 1;
                }
                if (extra || np != 5 || parts[0].size() != 1)
                    continue;
                const char kind = parts[0][0];
                if (kind != 'E' && kind != 'W' && kind != 'P' && kind != 'H')
                    continue;

                uint64_t seq = 0;
                const char *sb = parts[1].data();
                const char *se = sb + parts[1].size();
                auto fc = std::from_chars(sb, se, seq);
                if (fc.ec != std::errc{} || fc.ptr != se || seq == 0)
                    continue;

                const std::string_view mod_id = parts[2];
                const std::string_view key = parts[3];
                if (!valid_id(mod_id) || !valid_id(key))
                    continue;

                std::vector<uint8_t> decoded;
                if (!x0::modsub::b64url_decode(parts[4], decoded) || decoded.size() > kMaxValBytes)
                    continue;

                if (!rx_peers_[sender_pid].accept_seq(seq))
                    continue;

                if (!consume_bucket_locked(rx_buckets_, sender_pid, mod_id, nowS, decoded.size()))
                {
                    x0::log_everyf(x0::LogLevel::Warn, "modbus.rx_rl", 2.0, "modbus.ratelimit dir=rx pid=%d mod=%.*s",
                                   sender_pid, static_cast<int>(mod_id.size()), mod_id.data());
                    continue;
                }

                std::string val(reinterpret_cast<const char *>(decoded.data()), decoded.size());
                if (kind == 'E')
                {
                    ModEvent ev{sender_pid, std::string(mod_id), std::string(key), std::move(val)};
                    if (rx_events_.size() >= kRxEventCap)
                        rx_events_.pop_front();
                    rx_events_.push_back(ev);
                    bpEvents.push_back(ev);
                    hubEvents.push_back(std::move(ev));
                }
                else if (kind == 'H')
                {
                    if (sender_pid != 0 || x0::is_host() || mod_id != kHostHashMod || key.size() != 16)
                        continue;
                    const std::string skey = state_seq_key('H', 0, mod_id, key);
                    auto sit = rx_state_seq_.find(skey);
                    if (sit != rx_state_seq_.end() && seq <= sit->second)
                        continue;
                    std::vector<uint64_t> hashes;
                    if (!x0::modsub::decode_host_hashes(val, hashes))
                        continue;
                    rx_state_seq_[skey] = seq;
                    const std::string kstr(key);
                    const uint64_t newest = hashes.front();
                    const auto &held = host_hashes_.all();
                    auto hit = held.find(kstr);
                    const bool changed = hit == held.end() || hit->second.empty() || hit->second.front() != newest;
                    host_hashes_.set(kstr, std::move(hashes));
                    if (changed)
                        x0::logf("modsub.hosthash act=recv key=%s h=%016llx", kstr.c_str(),
                                 static_cast<unsigned long long>(newest));
                }
                else if (kind == 'W')
                {
                    if (sender_pid != 0)
                        continue;
                    const std::string skey = state_seq_key('W', 0, mod_id, key);
                    auto sit = rx_state_seq_.find(skey);
                    if (sit != rx_state_seq_.end() && seq <= sit->second)
                        continue;
                    if (set_kv_in_map(world_kv_, mod_id, key, val))
                    {
                        rx_state_seq_[skey] = seq;
                        bpEvents.push_back(ModEvent{sender_pid, std::string(mod_id), std::string(key), std::move(val)});
                    }
                }
                else if (kind == 'P')
                {
                    const std::string skey = state_seq_key('P', sender_pid, mod_id, key);
                    auto sit = rx_state_seq_.find(skey);
                    if (sit != rx_state_seq_.end() && seq <= sit->second)
                        continue;
                    if (set_kv_in_map(player_kv_[sender_pid], mod_id, key, val))
                    {
                        rx_state_seq_[skey] = seq;
                        if (player_kv_[sender_pid].empty())
                            player_kv_.erase(sender_pid);
                        if (x0::is_host() && host_rx_cb_)
                        {
                            hostCb = host_rx_cb_;
                            auto pit = player_kv_.find(sender_pid);
                            hostKvBlob = encode_kv_map(pit != player_kv_.end() ? pit->second : ModKvMap{});
                            fireHostKv = true;
                        }
                        bpEvents.push_back(ModEvent{sender_pid, std::string(mod_id), std::string(key), std::move(val)});
                    }
                }
            }
        }

        if (fireHostKv && hostCb)
            hostCb(view, sender_pid, hostKvBlob);

        for (const auto &ev : bpEvents)
            x0::modsub::dispatch_mod_event(ev.sender_pid, ev.mod_id, ev.key, ev.payload);

        for (const auto &ev : hubEvents)
            hub_dispatch_event(ev);
    }

    void on_role_change()
    {
        std::lock_guard<std::mutex> lk(mu_);
        tx_ring_.clear();
        tx_cursor_seq_ = 0;
        rx_peers_.clear();
        rx_state_seq_.clear();
        tx_buckets_.clear();
        rx_buckets_.clear();
        rx_events_.clear();
        host_hashes_.clear();
        const int myPid = x0::my_pid();
        for (auto it = player_kv_.begin(); it != player_kv_.end();)
        {
            if (it->first != myPid)
                it = player_kv_.erase(it);
            else
                ++it;
        }
    }

    void reset_peer_rx(int view)
    {
        const int pid = x0::is_host() ? view + 1 : x0::view_pid(view);
        if (pid < 0)
            return;
        std::lock_guard<std::mutex> lk(mu_);
        rx_peers_.erase(pid);
        clear_state_seq_prefix_locked("P:" + std::to_string(pid) + ":");
        // The host's world KV is refreshed on its session reset, so its W:0 sequence entries go too.
        if (view == 0)
            clear_state_seq_prefix_locked("W:0:");
        if (x0::is_host())
            republish_host_hashes_locked(x0::now()); // a peer (re)joined: it has not heard the hashes yet
        else if (view == 0)
        {
            host_hashes_.clear(); // a new host session: the old host's copies say nothing about the next one
            clear_state_seq_prefix_locked("H:0:");
        }
    }

    bool publish_host_hash(std::string_view key, uint64_t hash)
    {
        if (!x0::is_host() || key.size() != 16)
            return false;
        const double nowS = x0::now();
        std::lock_guard<std::mutex> lk(mu_);
        if (!host_hashes_.note(std::string(key), hash))
            return false;
        enqueue_host_hash_locked(std::string(key), nowS);
        return true;
    }

    void republish_host_hashes()
    {
        if (!x0::is_host())
            return;
        std::lock_guard<std::mutex> lk(mu_);
        republish_host_hashes_locked(x0::now());
    }

    x0::modsub::HostCmp host_copy(std::string_view key, uint64_t hash)
    {
        std::lock_guard<std::mutex> lk(mu_);
        return host_hashes_.compare(std::string(key), hash);
    }

    void clear_for_shutdown()
    {
        std::lock_guard<std::mutex> lk(mu_);
        host_rx_cb_ = nullptr;
        rx_state_seq_.clear();
    }

    void reset_all()
    {
        std::lock_guard<std::mutex> lk(mu_);
        world_kv_.clear();
        player_kv_.clear();
        host_hashes_.clear();
        tx_ring_.clear();
        tx_cursor_seq_ = 0;
        rx_peers_.clear();
        rx_state_seq_.clear();
        tx_buckets_.clear();
        rx_buckets_.clear();
        rx_events_.clear();
        tx_seq_ = 0;
        host_rx_cb_ = nullptr;
    }

  private:
    static std::string state_seq_key(char kind, int pid, std::string_view mod_id, std::string_view key)
    {
        std::string out;
        out.reserve(16 + mod_id.size() + key.size());
        out.push_back(kind);
        out.push_back(':');
        out.append(std::to_string(pid));
        out.push_back(':');
        out.append(mod_id);
        out.push_back(':');
        out.append(key);
        return out;
    }

    void enqueue_host_hash_locked(const std::string &key, double nowS)
    {
        const auto &held = host_hashes_.all();
        auto it = held.find(key);
        if (it == held.end() || it->second.empty())
            return;
        const std::string val = x0::modsub::encode_host_hashes(it->second);
        // A refused record is not lost: the periodic republish carries the table again.
        if (consume_bucket_locked(tx_buckets_, 0, kHostHashMod, nowS, val.size()))
            enqueue_tx_locked('H', kHostHashMod, key, val, nowS);
    }

    void republish_host_hashes_locked(double nowS)
    {
        for (const auto &kv : host_hashes_.all())
            enqueue_host_hash_locked(kv.first, nowS);
    }

    void clear_state_seq_prefix_locked(std::string_view prefix)
    {
        for (auto it = rx_state_seq_.begin(); it != rx_state_seq_.end();)
        {
            if (it->first.starts_with(prefix))
                it = rx_state_seq_.erase(it);
            else
                ++it;
        }
    }
    static bool consume_bucket_locked(std::unordered_map<std::string, TokenBucket> &map, int pid,
                                      std::string_view mod_id, double now_s, size_t raw_bytes)
    {
        std::string bkey = std::to_string(pid) + ":" + std::string(mod_id);
        return map[std::move(bkey)].consume(now_s, raw_bytes);
    }

    void prune_tx_locked(double now_s)
    {
        while (!tx_ring_.empty())
        {
            const double age = now_s - tx_ring_.front().at;
            if (age > kTxWindowSec || age < -kTxWindowSec)
                tx_ring_.pop_front();
            else
                break;
        }
    }

    void enqueue_tx_locked(char kind, std::string_view mod_id, std::string_view key, std::string_view raw_payload,
                           double now_s)
    {
        prune_tx_locked(now_s);
        const uint64_t seq = ++tx_seq_;
        std::string b64 =
            raw_payload.empty()
                ? std::string()
                : x0::modsub::b64url_encode(reinterpret_cast<const uint8_t *>(raw_payload.data()), raw_payload.size());
        std::string wire;
        wire.reserve(32 + mod_id.size() + key.size() + b64.size());
        wire.push_back(kind);
        wire.push_back('|');
        wire.append(std::to_string(seq));
        wire.push_back('|');
        wire.append(mod_id);
        wire.push_back('|');
        wire.append(key);
        wire.push_back('|');
        wire.append(b64);
        while (tx_ring_.size() >= kTxRingMax)
            tx_ring_.pop_front();
        tx_ring_.push_back({seq, now_s, std::move(wire)});
    }

    std::mutex mu_;
    ModKvMap world_kv_;
    std::unordered_map<int, ModKvMap> player_kv_;
    x0::modsub::HostHashes host_hashes_;
    std::deque<TxItem> tx_ring_;
    std::unordered_map<int, RxPeerState> rx_peers_;
    std::unordered_map<std::string, uint64_t> rx_state_seq_;
    std::unordered_map<std::string, TokenBucket> tx_buckets_;
    std::unordered_map<std::string, TokenBucket> rx_buckets_;
    std::deque<ModEvent> rx_events_;
    uint64_t tx_seq_ = 0;
    uint64_t tx_cursor_seq_ = 0; // seq of the next TX entry to emit once the ring no longer fits one tick
    std::function<void(int, int, std::string_view)> host_rx_cb_;
};

Bus &bus()
{
    static Bus b;
    return b;
}

int __cdecl gen_is_coop()
{
    return x0::coop() ? 1 : 0;
}
int __cdecl gen_is_host()
{
    return x0::is_host() ? 1 : 0;
}
int __cdecl gen_my_pid()
{
    return x0::my_pid();
}
int __cdecl gen_emit_event(const char *mod_id, const char *key, const char *payload, size_t payload_len)
{
    if (!mod_id || !key)
        return 0;
    std::string_view pv = (payload && payload_len > 0) ? std::string_view(payload, payload_len) : std::string_view();
    return emit_event(mod_id, key, pv) ? 1 : 0;
}
int __cdecl gen_set_player_state(const char *mod_id, const char *key, const char *val, size_t val_len)
{
    if (!mod_id || !key)
        return 0;
    std::string_view vv = (val && val_len > 0) ? std::string_view(val, val_len) : std::string_view();
    return set_player_state(mod_id, key, vv) ? 1 : 0;
}
int __cdecl gen_set_world_state(const char *mod_id, const char *key, const char *val, size_t val_len)
{
    if (!mod_id || !key)
        return 0;
    std::string_view vv = (val && val_len > 0) ? std::string_view(val, val_len) : std::string_view();
    return set_world_state(mod_id, key, vv) ? 1 : 0;
}
int __cdecl copy_out(const std::string &v, char *out_buf, size_t out_cap, size_t *out_len)
{
    if (out_len)
        *out_len = v.size();
    if (out_buf && out_cap > 0)
    {
        const size_t n = std::min(v.size(), out_cap);
        if (n > 0)
            std::memcpy(out_buf, v.data(), n);
        if (n < out_cap)
            out_buf[n] = '\0';
    }
    return 1;
}
int __cdecl gen_get_player_state(int pid, const char *mod_id, const char *key, char *out_buf, size_t out_cap,
                                 size_t *out_len)
{
    if (out_len)
        *out_len = 0;
    if (!mod_id || !key)
        return 0;
    std::string v;
    if (!get_player_state(pid, mod_id, key, v))
        return 0;
    return copy_out(v, out_buf, out_cap, out_len);
}
int __cdecl gen_get_world_state(const char *mod_id, const char *key, char *out_buf, size_t out_cap, size_t *out_len)
{
    if (out_len)
        *out_len = 0;
    if (!mod_id || !key)
        return 0;
    std::string v;
    if (!get_world_state(mod_id, key, v))
        return 0;
    return copy_out(v, out_buf, out_cap, out_len);
}

const NolaModApiV1 kGenImpl{
    sizeof(NolaModApiV1),  NOLA_MOD_API_V1_VERSION, &gen_is_coop,          &gen_is_host,
    &gen_my_pid,           &gen_emit_event,         &gen_set_player_state, &gen_set_world_state,
    &gen_get_player_state, &gen_get_world_state,    &hub_subscribe_events, &hub_unsubscribe_events,
};

bool g_inited = false;
::x0::ModReg g_modbus_reg(::x0::Mod::x0, "modbus", &init);
} // namespace

bool valid_id(std::string_view s) noexcept
{
    if (s.empty() || s.size() > kMaxIdLen)
        return false;
    for (char c : s)
        if (!id_char_ok(c))
            return false;
    return true;
}

std::string export_world_kv()
{
    return bus().export_world_kv();
}

bool import_world_kv(std::string_view blob)
{
    return bus().import_world_kv(blob);
}

std::string export_player_kv(int owner_pid)
{
    return bus().export_player_kv(owner_pid);
}

bool import_player_kv(int owner_pid, std::string_view blob)
{
    return bus().import_player_kv(owner_pid, blob);
}

void on_host_rx_player_kv(std::function<void(int view, int sender_pid, std::string_view kv_blob)> cb)
{
    bus().on_host_rx_player_kv(std::move(cb));
}

bool emit_event(std::string_view mod_id, std::string_view key, std::string_view payload)
{
    return bus().emit_event(mod_id, key, payload);
}

bool set_player_state(std::string_view mod_id, std::string_view key, std::string_view val)
{
    return bus().set_player_state(mod_id, key, val);
}

bool set_world_state(std::string_view mod_id, std::string_view key, std::string_view val)
{
    return bus().set_world_state(mod_id, key, val);
}

bool get_player_state(int owner_pid, std::string_view mod_id, std::string_view key, std::string &out_val)
{
    return bus().get_player_state(owner_pid, mod_id, key, out_val);
}

bool get_world_state(std::string_view mod_id, std::string_view key, std::string &out_val)
{
    return bus().get_world_state(mod_id, key, out_val);
}

std::vector<ModEvent> poll_events(size_t max_count)
{
    return bus().poll_events(max_count);
}

bool publish_host_hash(std::string_view class_key, uint64_t hash)
{
    return bus().publish_host_hash(class_key, hash);
}

void republish_host_hashes()
{
    bus().republish_host_hashes();
}

x0::modsub::HostCmp host_copy(std::string_view class_key, uint64_t hash)
{
    return bus().host_copy(class_key, hash);
}

void init()
{
    NolaModApiHub *hub = get_hub();
    hub->active_impl.store(&kGenImpl, std::memory_order_release);
    if (g_inited)
        return;
    g_inited = true;

    x0::hot::on_shutdown([] {
        const NolaModApiV1 *expected = &kGenImpl;
        get_hub()->active_impl.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
        bus().clear_for_shutdown();
    });

    (void)x0::own_tag(x0::Mod::x0, "XM", [] { return bus().produce_tx(); });
    x0::on_tag_view(x0::Mod::x0, "XM",
                    [](std::string_view val, const x0::Snap &, int view) { bus().on_rx(view, val); });
    x0::on_role(x0::Mod::x0, [](const std::string &, const std::string &) { bus().on_role_change(); });
    x0::on_view_session(x0::Mod::x0, [](int view, const x0::Peer &) { bus().reset_peer_rx(view); });
}

void reset_session_for_test()
{
    bus().reset_all();
}
} // namespace s2x_modbus

extern "C" __declspec(dllexport) const NolaModApiV1 *__cdecl nola_get_mod_api_v1(void)
{
    return &s2x_modbus::get_hub()->vtable;
}
