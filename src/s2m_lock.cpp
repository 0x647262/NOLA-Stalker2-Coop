#include "s2m_lock.h"
#include "s2m_dlgview.h"
#include "s2m_mq_logic.h"
#include "s2m_pop.h"
#include "nola_diag.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace s2m_lock
{
using x0::Ref;
using x0::Vec3;
using namespace detail;

namespace
{
std::string sf(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0)
        return {};
    if (n < (int)sizeof(buf))
        return std::string(buf, n);
    std::string big(n + 1, '\0');
    va_start(ap, fmt);
    std::vsnprintf(big.data(), big.size(), fmt, ap);
    va_end(ap);
    big.resize(n);
    return big;
}

using nola::lf_q;

std::string fstr(const char *key, int64_t def)
{
    x0::Val v = x0::flag(key);
    if (v.k == x0::Val::nil)
        return std::to_string(def);
    return v.str();
}

bool alpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool digit(char c)
{
    return c >= '0' && c <= '9';
}

bool has(const Ref &r)
{
    return r.raw != nullptr;
}

using s2m::mq::is_main_sid;

struct ChoiceTable
{
    int state = 0;
    std::string version;
    struct Cand
    {
        std::string g;
        double x = 0, y = 0;
        int tier = 1;
    };
    std::vector<Cand> list;
    std::unordered_map<std::string, int> use;
    std::unordered_map<std::string, int> trig;
    int nuse = 0;
};

struct Mine
{
    int seq = 0;
    int64_t ts = 0;
    std::string why;
    double x = 0, y = 0, z = 0;
    double at = 0;
    bool timed = false;
    double until = 0;
};

struct LockView
{
    std::string why;
    int seq = 0;
    double x = 0, y = 0, z = 0;
};

struct RawLock
{
    char side = 0;
    int seq = 0;
    int64_t ts = 0;
    std::string why;
    double x = 0, y = 0, z = 0;
    int pid = -1;
};

struct McLead
{
    int pid = -1;
    RawLock r;
    double since = 0;
};

struct PeerKill
{
    double x = 0, y = 0, z = 0;
    double until = 0;
};

struct Dlg
{
    double t0 = 0;
    std::string mode;
    bool has_q = false;
    Vec3 q;
    bool has_close = false;
    double close_at = 0;
    double held_at = 0;
    double cl = -99;
    int tries = 0;
    bool ds_saw_remote = false;
    bool ds_sh = false;
    bool ds_grace = false;
    double ds_grace_until = 0;
    int ds_owner_pid = -1;
    double vchk = -1e9;
};

struct DsKey
{
    int32_t pid = -1;
    int64_t ep = 0;
    int32_t seq = 0;
    bool operator==(const DsKey &o) const
    {
        return pid == o.pid && ep == o.ep && seq == o.seq;
    }
};

struct DsEntry
{
    int32_t seq = 0;
    uint32_t npc = 0;
    std::string phrase;
    double at = 0;
};

struct KillCache
{
    Ref ref;
    double at = 0;
    std::string g;
};

struct VendTrade
{
    bool on = false;
    double at = -1;
    bool seen = false;
    bool has_t0 = false;
    double t0 = 0;
    bool has_av = false;
    int av = 0;
    std::string st;
    double t1 = 0;
    double gone_at = 0; // service dialogue: when its view left the screen while the NPC was still interacted with
};

// A service vendor's row only describes the NPC standing at it (within this distance of the table row).
constexpr double kSvcMatchCm = 300;
// A service dialogue whose view stays gone this long while the NPC is still interacted with is a trade the player
// opened by hand.
constexpr double kManualTradeS = 0.5;

std::function<bool()> g_beds_probe;
Engine *g_eng = nullptr;

struct MqSeen
{
    bool has = false;
    double at = 0;
    std::string sid;
};
MqSeen g_mq;

// The same actor as the one remembered: the weak serial is allocated lazily, so a serial of 0 on either side
// matches any serial, while the slot, address and name must agree.
bool same_actor(const x0::Ref &a, const x0::Ref &b)
{
    return a.raw == b.raw && a.idx == b.idx && a.name == b.name &&
           (a.serial == 0 || b.serial == 0 || a.serial == b.serial);
}
} // namespace

struct Engine::Impl
{
    World &W;
    ChoiceTable tab;

    int seq = 0;
    std::optional<Mine> mine;
    std::optional<PeerKill> pk;
    bool has_tie = false;
    int tie_seq = 0;
    std::optional<McLead> lo;
    std::map<int, double> lo_first;
    std::unordered_map<std::string, double> log_at;
    int deny = 0;
    std::optional<Dlg> dlg;
    bool has_av = false;
    int av = 0;

    std::unordered_map<uint64_t, KillCache> kc;
    int c_shots = 0, c_trig = 0, c_use = 0, c_blk = 0;
    std::unordered_map<std::string, double> ch_log_at;
    double use_at = -1e9;
    std::map<std::string, std::set<std::string>> offk;

    std::unordered_set<uint64_t> off;
    std::unordered_map<uint64_t, Vec3> off_pos;
    // The object each `off` address held when it was blocked: a freed address can be reused by another actor.
    std::unordered_map<uint64_t, x0::Ref> off_ref;
    // NPCs whose interaction could not be switched back on (call refused, or the NPC was streamed out): retried
    // once a second until restored or expired, only on the very object that was blocked. Kept apart from `off`
    // so the aim toast never counts them.
    struct BlkPend
    {
        double at = 0;
        x0::Ref ref;
    };
    std::unordered_map<uint64_t, BlkPend> blk_pend;
    static constexpr size_t kBlkPendCap = 64;
    static constexpr double kBlkPendTtlS = 60;
    double npc_toast_at = -1e9;

    bool led_loaded = false;
    std::map<std::string, int64_t> led_n, led_u;
    bool led_has_addr = false;
    uint64_t led_addr = 0;
    int led_loads = 0;
    std::vector<double> led_passes;

    VendTrade vt;

    int64_t ds_ep = 0;
    int32_t ds_seq = 0;
    std::array<DsEntry, 16> ds_ring{};
    size_t ds_head = 0;
    size_t ds_count = 0;
    double ds_tail_until = 0;
    std::vector<DsKey> ds_done;

    explicit Impl(World &w) : W(w)
    {
    }

    double fnum(const char *key, double def)
    {
        return x0::fd(key, def);
    }
    int64_t fint(const char *key, int64_t def)
    {
        return x0::fi(key, def);
    }

    // Vendor kinds whose dialogue offers more than trade (the medic's free heal): the client keeps their answers
    // visible instead of jumping straight to the trade window. `vendsvc` is a comma-separated kind list.
    static bool kind_listed(std::string_view csv, std::string_view kind)
    {
        while (!csv.empty())
        {
            const size_t c = csv.find(',');
            if (csv.substr(0, c) == kind)
                return true;
            if (c == std::string_view::npos)
                break;
            csv.remove_prefix(c + 1);
        }
        return false;
    }
    bool vend_keeps_dialog(std::string_view kind)
    {
        const x0::Val v = x0::flag("vendsvc");
        return kind_listed(v.k == x0::Val::nil ? std::string("medic") : v.str(), kind);
    }

    void ld_log(const std::string &key, const std::string &msg)
    {
        double now = x0::now();
        auto it = log_at.find(key);
        double prev = it == log_at.end() ? -1e9 : it->second;
        if (now - prev < 10)
            return;
        log_at[key] = now;
        x0::log(msg);
    }

    void ch_log(const std::string &key, const std::string &msg)
    {
        double now = x0::now();
        auto it = ch_log_at.find(key);
        double prev = it == ch_log_at.end() ? -1e9 : it->second;
        if (now - prev < 30)
            return;
        ch_log_at[key] = now;
        x0::log(msg);
    }

    bool table(ChoiceTable *&out)
    {
        if (tab.state == 1)
        {
            out = &tab;
            return true;
        }
        if (tab.state == 2)
            return false;
        tab.state = 2;
        std::vector<x0::TsvRow> rows;
        std::string err;
        if (!x0::data_tsv("s2u_choice.tsv", rows, &err))
        {
            x0::log(x0::LogLevel::Warn, "lock.table ok=0 why=load_failed file=s2u_choice.tsv err=" + lf_q(err));
            return false;
        }
        struct NpcRow
        {
            double v[6] = {0, 0, 0, 0, 0, 0};
            bool has[6] = {false, false, false, false, false, false};
        };
        std::map<std::string, NpcRow> npc;
        bool has_npc = false, has_use = false, has_trig = false;
        for (auto &r : rows)
        {
            if (r.key.empty())
                continue;
            const std::string &k0 = r.key[0];
            if (k0 == "V")
                tab.version = r.v;
            else if (k0 == "npc")
            {
                has_npc = true;
                if (r.key.size() == 3)
                {
                    int i = std::atoi(r.key[2].c_str());
                    if (i >= 1 && i <= 5)
                    {
                        NpcRow &n = npc[r.key[1]];
                        n.v[i] = std::atof(r.v.c_str());
                        n.has[i] = true;
                    }
                }
            }
            else if (k0 == "use")
            {
                has_use = true;
                if (r.key.size() == 2)
                    tab.use[r.key[1]] = (int)std::atof(r.v.c_str());
            }
            else if (k0 == "trig")
            {
                has_trig = true;
                if (r.key.size() == 2)
                    tab.trig[r.key[1]] = (int)std::atof(r.v.c_str());
            }
        }
        if (!has_npc || !has_use || !has_trig)
        {
            x0::log(x0::LogLevel::Warn, "lock.table ok=0 why=missing_sections file=s2u_choice.tsv");
            return false;
        }
        for (auto &kv : npc)
        {
            const NpcRow &n = kv.second;
            double squad = n.has[5] ? n.v[5] : 0;
            if (squad != 0)
                continue;
            ChoiceTable::Cand c;
            c.g = kv.first;
            c.x = n.has[1] ? n.v[1] : 0;
            c.y = n.has[2] ? n.v[2] : 0;
            c.tier = n.has[4] ? (int)n.v[4] : 1;
            tab.list.push_back(c);
        }
        int nu = 0;
        for (auto &kv : tab.use)
            if (kv.second == 1)
                ++nu;
        tab.nuse = nu;
        tab.state = 1;
        x0::log(sf("lock.table ok=1 ver=%s npcs=%d resolved=%d usables=%d trigs=%d", lf_q(tab.version).c_str(),
                   (int)npc.size(), (int)tab.list.size(), nu, (int)tab.trig.size()));
        out = &tab;
        return true;
    }

    bool ld_mc()
    {
        return fint("mclock", 1) == 1 && x0::max_clients() > 1 && (x0::is_host() ? x0::hub() : x0::roster().on);
    }

    bool ld_raw(RawLock &out)
    {
        if (!ld_mc())
        {
            std::string s;
            if (!x0::rpart("LK", s))
                return false;
            return ld_parse(s, out);
        }
        if (x0::is_host())
        {
            if (!lo)
                return false;
            out = lo->r;
            return true;
        }
        std::string s;
        if (x0::rpart("LK", s, 0) && ld_parse(s, out))
        {
            out.pid = 0;
            return true;
        }
        if (!x0::rpart("LO", s, 0))
            return false;
        size_t c = s.find(',');
        if (c == std::string::npos || c == 0)
            return false;
        std::string ps = s.substr(0, c);
        for (char ch : ps)
            if (!digit(ch))
                return false;
        int pid = std::atoi(ps.c_str());
        if (pid == x0::my_pid())
            return false;
        if (!ld_parse("c," + s.substr(c + 1), out))
            return false;
        out.pid = pid;
        return true;
    }

    void ld_mc_tick()
    {
        if (!x0::is_host())
            return;
        double now = x0::now();
        std::map<int, RawLock> cl;
        for (int v = 0; v < x0::views(); ++v)
        {
            std::string s;
            if (!x0::rpart("LK", s, v))
                continue;
            RawLock r;
            if (!ld_parse(s, r))
                continue;
            int pid = x0::view_pid(v);
            if (pid <= 0)
                continue;
            r.pid = pid;
            cl[pid] = r;
        }
        for (auto it = lo_first.begin(); it != lo_first.end();)
            if (!cl.count(it->first))
                it = lo_first.erase(it);
            else
                ++it;
        for (auto &kv : cl)
            if (!lo_first.count(kv.first))
                lo_first[kv.first] = now;
        if (lo && cl.count(lo->pid))
        {
            lo->r = cl[lo->pid];
            return;
        }
        if (lo)
        {
            x0::log(sf("lock.mc_free pid=%d seq=%d why=%s dur_s=%.1f", lo->pid, lo->r.seq, lf_q(lo->r.why).c_str(),
                       now - lo->since));
            lo.reset();
        }
        int best = -1;
        for (auto &kv : lo_first)
            if (best < 0 || kv.second < lo_first[best] || (kv.second == lo_first[best] && kv.first < best))
                best = kv.first;
        if (best < 0)
            return;
        lo = McLead{best, cl[best], now};
        x0::log(
            sf("lock.mc_grant pid=%d seq=%d why=%s reqs=%d", best, lo->r.seq, lf_q(lo->r.why).c_str(), (int)cl.size()));
    }

    std::string lo_out()
    {
        if (fint("lead", 0) != 1 || !ld_mc() || !x0::is_host() || !lo || ld_mine())
            return {};
        const RawLock &r = lo->r;
        return sf("#LO:%d,%d,%lld,%s,%.0f,%.0f,%.0f", lo->pid, r.seq, (long long)r.ts, r.why.c_str(), r.x, r.y, r.z);
    }

    int ld_owner_pid()
    {
        if (fint("lead", 0) != 1)
            return -1;
        if (ld_mine())
            return ld_mc() ? x0::my_pid() : (x0::is_host() ? 0 : 1);
        if (pk && x0::now() < pk->until)
            return ld_mc() ? -1 : 1;
        RawLock r;
        if (!ld_raw(r))
            return -1;
        if (!ld_mc())
            return x0::is_host() ? 1 : 0;
        return r.pid;
    }

    bool ld_parse(const std::string &s, RawLock &out)
    {
        std::vector<std::string> f = x0::split(s, ',', true);
        if (f.size() < 7)
            return false;
        if (f[0].size() != 1 || (f[0][0] != 'h' && f[0][0] != 'c'))
            return false;
        auto alldig = [](const std::string &a) {
            if (a.empty())
                return false;
            for (char c : a)
                if (!digit(c))
                    return false;
            return true;
        };
        if (!alldig(f[1]) || !alldig(f[2]))
            return false;
        if (f[3].empty())
            return false;
        for (char c : f[3])
            if (!alpha(c))
                return false;
        auto num = [](const std::string &a, double &v) {
            size_t n = 0;
            while (n < a.size() && (digit(a[n]) || a[n] == '-' || a[n] == '.'))
                ++n;
            if (n == 0)
                return false;
            std::string t = a.substr(0, n);
            char *end = nullptr;
            v = std::strtod(t.c_str(), &end);
            return end && *end == '\0';
        };
        RawLock r;
        r.side = f[0][0];
        r.seq = std::atoi(f[1].c_str());
        r.ts = std::atoll(f[2].c_str());
        r.why = f[3];
        if (!num(f[4], r.x) || !num(f[5], r.y) || !num(f[6], r.z))
            return false;
        out = r;
        return true;
    }

    void ld_free(const std::string &why)
    {
        if (!mine)
            return;
        Mine m = *mine;
        mine.reset();
        x0::log(sf("lock.free seq=%d why=%s kind=%s dur_s=%.1f", m.seq, lf_q(why).c_str(), lf_q(m.why).c_str(),
                   x0::now() - m.at));
    }

    bool ld_stale()
    {
        if (!mine || mine->timed || mine->why != "dlg")
            return false;
        double age = x0::now() - mine->at;
        double lim = fnum("ldwatchs", 600);
        if (!(age > lim))
            return false;
        ld_free(sf("watchdog_timeout_%ds", (int)lim));
        return true;
    }

    bool ld_mine()
    {
        if (fint("lead", 0) != 1 || !mine)
            return false;
        if (mine->timed && x0::now() > mine->until)
        {
            ld_free("timeout");
            return false;
        }
        if (fint("ldwatch", 1) == 1 && ld_stale())
            return false;
        return true;
    }

    bool ld_peer(LockView &out)
    {
        if (fint("lead", 0) != 1)
            return false;
        if (pk && x0::now() < pk->until)
        {
            out = LockView{"kill", 0, pk->x, pk->y, pk->z};
            return true;
        }
        RawLock r;
        if (!ld_raw(r))
            return false;
        if (x0::is_host() && ld_mine())
            return false;
        out = LockView{r.why, r.seq, r.x, r.y, r.z};
        return true;
    }

    bool ld_take(const std::string &why, double x, double y, double z, bool has_dur, double dur)
    {
        if (fint("lead", 0) != 1)
            return false;
        double now = x0::now();
        LockView p;
        if (ld_peer(p))
        {
            ld_log("seg" + why,
                   sf("lock.hold act=%s peer_why=%s peer_seq=%d", lf_q(why).c_str(), lf_q(p.why).c_str(), p.seq));
            return false;
        }
        if (ld_mine())
        {
            if (!has_dur)
            {
                mine->timed = false;
                mine->why = why;
                mine->x = x;
                mine->y = y;
                mine->z = z;
            }
            else if (mine->timed)
                mine->until = std::max(mine->until, now + dur);
            return true;
        }
        ++seq;
        Mine m;
        m.seq = seq;
        m.ts = x0::wall_ms() / 1000;
        m.why = why;
        m.x = x;
        m.y = y;
        m.z = z;
        m.at = now;
        m.timed = has_dur;
        m.until = has_dur ? now + dur : 0;
        mine = m;
        x0::log(sf("lock.take seq=%d why=%s x=%.0f y=%.0f z=%.0f", seq, lf_q(why).c_str(), x, y, z));
        return true;
    }

    bool ld_deny(const std::string &what)
    {
        if (!ld_mine())
            return false;
        ++deny;
        ld_log("d" + what, sf("lock.deny act=%s seq=%d why=%s count=%d", lf_q(what).c_str(), mine->seq,
                              lf_q(mine->why).c_str(), deny));
        return true;
    }

    bool ld_kill(const Ref &best, const std::string &g)
    {
        if (ld_deny("shot:" + g))
            return true;
        double now = x0::now();
        Vec3 q;
        W.npc_pos(best, q);
        if (!(pk && now < pk->until))
            x0::log(sf("lock.kill_lead ok=1 guid=%s dur_s=%s", lf_q(g).c_str(), fstr("ldkill", 3).c_str()));
        pk = PeerKill{q.x, q.y, q.z, now + fnum("ldkill", 3)};
        return false;
    }

    void ld_hide(const Ref &vw, bool on, const std::string &why)
    {
        if (on)
        {
            const int want = (why == "host_scene") ? 3 : 1;
            int cur = W.answers_vis(vw);
            if (nola::diag::enabled())
                nola::diag::note("L2|hide|" + std::to_string(vw.address()),
                                 "on/cur=" + std::to_string(cur) +
                                     "/av=" + (has_av ? std::to_string(av) : std::string("-")),
                                 x0::now(), [&] {
                                     return "lock.dlg_hide act=hide why=" + lf_q(why) + " cur=" + std::to_string(cur) +
                                            " av=" + (has_av ? std::to_string(av) : std::string("nil"));
                                 });
            if (!has_av && cur >= 0 && cur != want)
            {
                has_av = true;
                av = cur;
                x0::log("lock.dlg_hide act=hide why=" + lf_q(why));
            }
            if (cur >= 0 && cur != want)
                W.set_answers_vis(vw, want);
        }
        else if (has_av)
        {
            bool ok = W.set_answers_vis(vw, av);
            x0::log(sf("lock.dlg_hide act=restore ok=%d why=%s", ok ? 1 : 0, lf_q(why).c_str()));
            if (nola::diag::enabled())
                nola::diag::note("L2|hide|" + std::to_string(vw.address()),
                                 std::string("off/av=") + std::to_string(av) + (ok ? "/ok" : "/fail"), x0::now(), [&] {
                                     return sf("lock.dlg_hide act=restore ok=%d why=%s av=%d", ok ? 1 : 0,
                                               lf_q(why).c_str(), av);
                                 });
            has_av = false;
        }
    }

    static bool ds_phrase_ok(std::string_view s)
    {
        if (s.empty() || s.size() > 200)
            return false;
        for (char c : s)
        {
            const unsigned char u = static_cast<unsigned char>(c);
            if (u < 0x21 || u > 0x7e || c == ',' || c == '|' || c == ';' || c == '#')
                return false;
        }
        return true;
    }

    bool ds_is_done(const DsKey &k) const
    {
        return std::find(ds_done.begin(), ds_done.end(), k) != ds_done.end();
    }

    void ds_mark_done(const DsKey &k)
    {
        if (ds_is_done(k))
            return;
        if (ds_done.size() >= 64)
            ds_done.erase(ds_done.begin());
        ds_done.push_back(k);
    }

    void ds_clear_mine()
    {
        ds_head = 0;
        ds_count = 0;
        ds_tail_until = 0;
    }

    void dlg_answer(std::string_view phrase_sid)
    {
        if (fint("lead", 0) != 1 || fint("dsync", 1) != 1)
            return;
        if (!dlg || dlg->mode != "lead" || !ld_mine() || !mine || mine->why != "dlg")
            return;
        if (!ds_phrase_ok(phrase_sid))
            return;
        if (ds_ep <= 0)
            ds_ep = std::max<int64_t>(1, x0::wall_ms() / 1000);
        uint32_t npc = 0;
        Ref vw = W.dialog_view();
        if (has(vw))
            npc = W.dialog_npc_uid(vw);
        const double now = x0::now();
        const int32_t nextSeq = ++ds_seq;
        DsEntry e{nextSeq, npc, std::string(phrase_sid), now};
        if (ds_count < ds_ring.size())
        {
            ds_ring[(ds_head + ds_count) % ds_ring.size()] = std::move(e);
            ++ds_count;
        }
        else
        {
            ds_ring[ds_head] = std::move(e);
            ds_head = (ds_head + 1) % ds_ring.size();
        }
        ds_tail_until = now + fnum("dstail", 2.0);
        x0::log(sf("lock.ds_tx seq=%d npc=%u phrase=%s", nextSeq, npc, lf_q(std::string(phrase_sid)).c_str()));
    }

    std::string ds_out()
    {
        if (fint("lead", 0) != 1 || fint("dsync", 1) != 1 || ds_count == 0)
            return {};
        const double now = x0::now();
        const bool activeLead = dlg && dlg->mode == "lead" && ld_mine() && mine && mine->why == "dlg";
        if (!activeLead && now > ds_tail_until)
        {
            ds_clear_mine();
            return {};
        }
        std::string out = sf("#DS:%d,%lld;", x0::my_pid(), static_cast<long long>(ds_ep));
        const size_t keep = std::min<size_t>(ds_count, 8);
        const size_t start = ds_count - keep;
        for (size_t i = 0; i < keep; ++i)
        {
            const DsEntry &e = ds_ring[(ds_head + start + i) % ds_ring.size()];
            if (i > 0)
                out += '|';
            out += sf("%d,%u,%s", e.seq, e.npc, e.phrase.c_str());
        }
        return out;
    }

    bool ds_read_raw(int ownerPid, std::string &out) const
    {
        out.clear();
        const int nv = std::max(1, x0::views());
        if (ownerPid >= 0)
        {
            for (int v = 0; v < nv; ++v)
            {
                if (x0::view_pid(v) == ownerPid && x0::rpart("DS", out, v) && !out.empty())
                    return true;
            }
        }
        if (x0::rpart("DS", out) && !out.empty())
            return true;
        for (int v = 0; v < nv; ++v)
        {
            if (x0::rpart("DS", out, v) && !out.empty())
                return true;
        }
        return false;
    }

    bool ds_tick(double now, const Ref &vw, Dlg &d, int ownerPid)
    {
        (void)now;
        if (fint("dsync", 1) != 1)
            return false;
        std::string raw;
        if (!ds_read_raw(ownerPid, raw))
            return false;
        const size_t semi = raw.find(';');
        if (semi == std::string::npos || semi == 0 || semi + 1 >= raw.size())
            return false;
        auto hdr = x0::split(std::string_view(raw).substr(0, semi), ',', true);
        if (hdr.size() != 2)
            return false;
        const int32_t pid = static_cast<int32_t>(std::strtol(hdr[0].c_str(), nullptr, 10));
        const int64_t ep = std::strtoll(hdr[1].c_str(), nullptr, 10);
        if (pid < 0 || ep <= 0)
            return false;
        if (ownerPid >= 0 && pid != ownerPid)
            return false;
        d.ds_saw_remote = true;
        d.ds_owner_pid = pid;

        std::vector<DsEntry> entries;
        for (const std::string &tok : x0::split(std::string_view(raw).substr(semi + 1), '|', false))
        {
            const size_t c1 = tok.find(',');
            const size_t c2 = c1 == std::string::npos ? std::string::npos : tok.find(',', c1 + 1);
            if (c1 == std::string::npos || c2 == std::string::npos || c2 + 1 >= tok.size())
                continue;
            DsEntry e;
            e.seq = static_cast<int32_t>(std::strtol(tok.substr(0, c1).c_str(), nullptr, 10));
            e.npc = static_cast<uint32_t>(std::strtoul(tok.substr(c1 + 1, c2 - c1 - 1).c_str(), nullptr, 10));
            e.phrase = tok.substr(c2 + 1);
            if (e.seq > 0 && ds_phrase_ok(e.phrase))
                entries.push_back(std::move(e));
        }
        if (entries.empty())
            return false;

        bool anyPending = false;
        for (const DsEntry &e : entries)
        {
            if (!ds_is_done(DsKey{pid, ep, e.seq}))
            {
                anyPending = true;
                break;
            }
        }
        if (!anyPending)
            return false;
        if (W.qb_pick_busy())
            return true;

        const uint32_t localNpc = W.dialog_npc_uid(vw);
        for (const DsEntry &e : entries)
        {
            const DsKey key{pid, ep, e.seq};
            if (ds_is_done(key))
                continue;
            if (localNpc != 0 && e.npc != 0 && localNpc != e.npc)
                continue;
            if (!W.qb_has_phrase(e.phrase))
                return true;
            if (W.qb_pick_phrase(e.phrase))
            {
                ds_mark_done(key);
                x0::log(sf("lock.ds_rx act=pick pid=%d seq=%d npc=%u phrase=%s", pid, e.seq, localNpc,
                           lf_q(e.phrase).c_str()));
            }
            return true;
        }
        return false;
    }

    void ld_dlg(double now)
    {
        Ref vw = W.dialog_view();
        if (!has(vw))
        {
            if (!dlg)
                return;
            Dlg &d = *dlg;
            if (d.mode == "lead" && mine && mine->why == "dlg")
            {
                if (!d.has_close)
                {
                    d.has_close = true;
                    d.close_at = now;
                    if (ds_count > 0)
                        ds_tail_until = std::max(ds_tail_until, now + fnum("dstail", 2.0));
                }
                if (now - d.close_at < fnum("ldhold", 1))
                    return;
                ld_free("dialog_closed");
            }
            if (d.mode != "lead")
                x0::log("lock.dlg_close mode=" + (d.mode.empty() ? std::string("nil") : lf_q(d.mode)));
            dlg.reset();
            return;
        }
        if (!dlg)
        {
            dlg = Dlg{};
            dlg->t0 = now;
            if (has_av)
                ld_hide(vw, false, "new_dialog");
        }
        Dlg &d = *dlg;
        d.has_close = false;
        if (nola::diag::enabled())
        {
            int cur = W.answers_vis(vw);
            nola::diag::note("L2|mode",
                             (d.mode.empty() ? std::string("nil") : d.mode) + "/cur=" + std::to_string(cur) +
                                 "/av=" + (has_av ? std::to_string(av) : std::string("-")),
                             now, [&] {
                                 return sf("lock.dlg_mode mode=%s vis=%d av=%s held_s=%.1f",
                                           d.mode.empty() ? "nil" : lf_q(d.mode).c_str(), cur,
                                           has_av ? std::to_string(av).c_str() : "nil", now - d.held_at);
                             });
        }
        if (d.mode.empty() && fint("qscene", 1) == 1 && W.scene_take())
        {
            d.mode = "scene";
            x0::log("lock.dlg_open mode=scene");
        }
        if (d.mode == "scene")
        {
            if (!W.scene_take())
            {
                W.close_dialog(vw);
                d.mode.clear();
                return;
            }
            ld_hide(vw, true, "host_scene");
            return;
        }
        if (d.mode.empty())
        {
            Vec3 q;
            bool got = W.interacted_actor(&q);
            if (!got && now - d.t0 < 2)
                return;
            if (got)
            {
                d.has_q = true;
                d.q = q;
            }
            if ((fint("vendtrade", 0) != 0 || fint("ldblk", 0) == 1) && got)
            {
                s2m_pop::VendHit vh;
                if (s2m_pop::vendorNear(q.x, q.y, q.z, fnum("vendtr", 1500), vh))
                {
                    d.mode = "vend";
                    x0::log("lock.dlg_open mode=vend");
                    return;
                }
            }
            LockView p;
            if (ld_peer(p))
            {
                d.mode = "held";
                d.held_at = now;
                d.ds_owner_pid = ld_owner_pid();
                x0::log(sf("lock.dlg_open mode=held peer_why=%s peer_seq=%d", lf_q(p.why).c_str(), p.seq));
            }
            else if (!x0::is_host() && fint("qbranch", 1) == 1 && fint("qclivendonly", 0) == 1)
            {
                d.mode = "held";
                d.held_at = now;
                x0::log("lock.dlg_open mode=held why=qclivendonly");
            }
            else
            {
                if (fint("ldown", 1) == 1)
                {
                    const int64_t endMs = W.solo_scene_end_ms();
                    const int64_t coolMs = fint("ldownms", 3000);
                    const int64_t ageMs = x0::wall_ms() - endMs;
                    if (endMs > 0 && ageMs >= 0 && ageMs < coolMs)
                        return;
                }
                Vec3 pp = d.has_q ? d.q : Vec3{};
                if (ld_take("dlg", pp.x, pp.y, pp.z, false, 0))
                    d.mode = "lead";
            }
        }
        if (d.mode == "held")
        {
            LockView p;
            if (!ld_peer(p))
            {
                if (fint("dsync", 1) == 1 && d.ds_saw_remote)
                {
                    const bool pending = ds_tick(now, vw, d, d.ds_owner_pid);
                    if (!d.ds_grace)
                    {
                        d.ds_grace = true;
                        d.ds_grace_until = now + fnum("dsend", 3.5);
                    }
                    if (pending && now < d.ds_grace_until)
                    {
                        ld_hide(vw, true, "ds_grace");
                        d.ds_sh = true;
                        return;
                    }
                    ld_hide(vw, false, pending ? "ds_timeout" : "ds_drained");
                    d.ds_grace = false;
                    d.ds_saw_remote = false;
                    d.ds_sh = false;
                    d.mode.clear();
                    return;
                }
                if (nola::diag::enabled())
                    nola::diag::note(
                        "L2|dlg", "released-no-close/av=" + (has_av ? std::to_string(av) : std::string("-")), now, [&] {
                            return sf("lock.dlg_release why=peer_released vis=%d av=%s", W.answers_vis(vw),
                                      has_av ? std::to_string(av).c_str() : "nil");
                        });
                ld_hide(vw, false, "peer_released");
                d.ds_sh = false;
                d.mode.clear();
                return;
            }
            d.ds_grace = false;
            d.ds_owner_pid = ld_owner_pid();
            ds_tick(now, vw, d, d.ds_owner_pid);
            // The interacted actor can resolve as a vendor after the hold began (the vendor table loads late, or the
            // actor only just became the interacted one). The peer's dialogue is not mirrored here (no answers seen
            // from it), so this is the player's own vendor: give the answers back and let the trade flow run.
            if (!d.ds_saw_remote && now - d.vchk >= 0.5)
            {
                d.vchk = now;
                if (W.interacted_vendor())
                {
                    ld_hide(vw, false, "late_vendor");
                    d.ds_sh = false;
                    d.mode = "vend";
                    x0::log("lock.dlg_open mode=vend why=late_vendor");
                    return;
                }
            }
            ld_hide(vw, true, "peer_leads");
            d.ds_sh = true;
            if (!d.ds_saw_remote && now - d.held_at >= fnum("ldclose", 4) && now - d.cl >= 0.5)
            {
                d.cl = now;
                ++d.tries;
                bool ok = W.close_dialog(vw);
                if (d.tries == 1)
                    x0::log(sf("lock.dlg_close ok=%d act=ui_close", ok ? 1 : 0));
                if (nola::diag::enabled())
                    nola::diag::note("L2|close|" + std::to_string(vw.address()), ok ? "close-ok" : "close-fail", now,
                                     [&] {
                                         return sf("lock.dlg_close ok=%d act=ui_close tries=%d mode=%s", ok ? 1 : 0,
                                                   d.tries, lf_q(d.mode).c_str());
                                     });
            }
        }
    }

    std::string ld_out()
    {
        if (fint("lead", 0) != 1)
            return {};
        if (!ld_mine())
            return {};
        const Mine &m = *mine;
        return sf("#LK:%s,%d,%d,%s,%.0f,%.0f,%.0f", x0::is_host() ? "h" : "c", m.seq, (int)m.ts, m.why.c_str(), m.x,
                  m.y, m.z);
    }

    void ld_tick()
    {
        if (fint("lead", 0) != 1)
        {
            lo.reset();
            lo_first.clear();
            ds_clear_mine();
            ds_done.clear();
            if (mine || dlg || has_av)
            {
                bool had = mine || dlg || pk;
                mine.reset();
                dlg.reset();
                pk.reset();
                bool restored = false;
                Ref vw = W.dialog_view();
                if (has(vw) && has_av)
                {
                    ld_hide(vw, false, "lead_off");
                    restored = true;
                }
                if (had || restored)
                    x0::log("lock.state on=0 why=lead_off");
            }
            return;
        }
        double now = x0::now();
        if (ld_mc())
            ld_mc_tick();
        else if (lo || !lo_first.empty())
        {
            lo.reset();
            lo_first.clear();
        }
        bool m = ld_mine();
        RawLock p;
        bool hp = ld_raw(p);
        if (m && hp)
        {
            if (!x0::is_host() && p.pid > 0)
            {
                x0::log(sf("lock.tie winner=peer pid=%d seq=%d why=%s", p.pid, mine->seq, lf_q(mine->why).c_str()));
                mine.reset();
                if (dlg && dlg->mode == "lead")
                    dlg->mode.clear();
            }
            else if (!x0::is_host())
            {
                x0::log(sf("lock.tie winner=host my_seq=%d my_why=%s host_seq=%d host_why=%s", mine->seq,
                           lf_q(mine->why).c_str(), p.seq, lf_q(p.why).c_str()));
                mine.reset();
                if (dlg && dlg->mode == "lead")
                    dlg->mode.clear();
            }
            else if (!has_tie || tie_seq != p.seq)
            {
                has_tie = true;
                tie_seq = p.seq;
                x0::log(sf("lock.tie winner=host cli_seq=%d cli_why=%s host_seq=%d host_why=%s", p.seq,
                           lf_q(p.why).c_str(), mine->seq, lf_q(mine->why).c_str()));
            }
        }
        ld_dlg(now);
    }

    void blk_pend_add(uint64_t addr, const x0::Ref &ref)
    {
        if (blk_pend.size() >= kBlkPendCap && !blk_pend.count(addr))
        {
            auto oldest = blk_pend.begin();
            for (auto it = blk_pend.begin(); it != blk_pend.end(); ++it)
                if (it->second.at < oldest->second.at)
                    oldest = it;
            blk_pend.erase(oldest);
        }
        blk_pend[addr] = BlkPend{x0::now(), ref};
    }

    // Switch an NPC's interaction back on; an NPC the engine refuses to restore goes to the retry map.
    bool blk_restore(const NpcSnap &s)
    {
        if (!s.comp_ok || s.active || W.set_active(s.comp, true))
            return true;
        blk_pend_add(s.addr, s.ref);
        return false;
    }

    void ld_blk_free(const std::string &why)
    {
        int n = 0, failed = 0;
        for (auto &s : W.humans())
        {
            if (!off.count(s.addr))
                continue;
            off.erase(s.addr);
            off_ref.erase(s.addr);
            if (blk_restore(s))
                ++n;
            else
                ++failed;
        }
        // Entries not in the world any more may stream back in still switched off: keep them for the retry.
        int gone = (int)off.size();
        for (uint64_t a : off)
        {
            auto r = off_ref.find(a);
            if (r != off_ref.end())
                blk_pend_add(a, r->second);
        }
        off.clear();
        off_pos.clear();
        off_ref.clear();
        x0::log(sf("lock.blk_free why=%s restored=%d gone=%d failed=%d pending=%d", lf_q(why).c_str(), n, gone, failed,
                   (int)blk_pend.size()));
    }

    void blk_pend_tick()
    {
        if (blk_pend.empty())
            return;
        const double now = x0::now();
        std::unordered_map<uint64_t, NpcSnap> here;
        for (auto &s : W.humans())
            here.emplace(s.addr, s);
        int restored = 0, expired = 0;
        for (auto it = blk_pend.begin(); it != blk_pend.end();)
        {
            const uint64_t addr = it->first;
            bool done = false;
            if (now - it->second.at > kBlkPendTtlS)
            {
                ++expired;
                done = true;
            }
            else if (off.count(addr))
                done = true; // blocked again on purpose
            else
            {
                auto h = here.find(addr);
                if (h != here.end())
                {
                    const NpcSnap &s = h->second;
                    if (!same_actor(s.ref, it->second.ref) || !s.alive || !s.comp_ok)
                        done = true; // another actor reuses the address, or the NPC is gone for good
                    else if (s.active || W.set_active(s.comp, true))
                    {
                        ++restored;
                        done = true;
                    }
                }
            }
            it = done ? blk_pend.erase(it) : std::next(it);
        }
        if (restored > 0 || expired > 0)
            x0::log(sf("lock.blk_retry restored=%d expired=%d pending=%d", restored, expired, (int)blk_pend.size()));
    }

    void ld_blk_tick()
    {
        bool want = fint("lead", 0) == 1 && fint("ldblk", 0) == 1;
        LockView p;
        bool hp = want && ld_peer(p);
        if (!hp)
        {
            if (!off.empty())
                ld_blk_free(fint("ldblk", 0) != 1 ? "ldblk_off"
                                                  : (fint("lead", 0) != 1 ? "lead_off" : "peer_released"));
            else
                blk_pend_tick();
            return;
        }
        uint64_t la = 0;
        Vec3 lp;
        if (!W.local_pawn(la, lp))
            return;
        double r = fnum("ldblkr", 3000);
        double r2 = r * r;
        double vr = fnum("vendtr", 1500);
        int n = 0, back = 0, unblk = 0;
        // Vendors by identity, resolved once for the whole pass.
        std::unordered_set<uint64_t> vend;
        bool vend_got = false;
        auto is_vend = [&](uint64_t addr) {
            if (!vend_got)
            {
                vend_got = true;
                W.vendor_addrs(vend);
            }
            return vend.count(addr) != 0;
        };
        for (auto &s : W.humans())
        {
            if (!s.comp_ok)
                continue;
            if (off.count(s.addr))
            {
                if (!s.alive)
                {
                    blk_restore(s);
                    off.erase(s.addr);
                    off_pos.erase(s.addr);
                    off_ref.erase(s.addr);
                    ++back;
                }
                else if (is_vend(s.addr))
                {
                    blk_restore(s);
                    off.erase(s.addr);
                    off_pos.erase(s.addr);
                    off_ref.erase(s.addr);
                    ++unblk;
                }
                else
                {
                    off_pos[s.addr] = s.pos;
                    if (s.active)
                        W.set_active(s.comp, false);
                }
                continue;
            }
            if (!s.alive || s.is_local || s.own)
                continue;
            double dx = s.pos.x - lp.x, dy = s.pos.y - lp.y;
            if (dx * dx + dy * dy > r2)
                continue;
            s2m_pop::VendHit vh;
            if (s2m_pop::vendorNear(s.pos.x, s.pos.y, s.pos.z, vr, vh))
                continue;
            if (!s.active)
                continue;
            if (is_vend(s.addr))
                continue;
            if (!W.set_active(s.comp, false))
                continue;
            off.insert(s.addr);
            off_pos[s.addr] = s.pos;
            off_ref[s.addr] = s.ref;
            blk_pend.erase(s.addr);
            ++n;
            lg_note('N', s.ref);
        }
        if (n > 0)
            x0::log(sf("lock.blk_apply count=%d total=%d peer_why=%s peer_seq=%d", n, (int)off.size(),
                       lf_q(p.why).c_str(), p.seq));
        if (back > 0)
            x0::log(sf("lock.blk_dead restored=%d", back));
        if (unblk > 0)
            x0::log(sf("lock.blk_vend restored=%d", unblk));
    }

    void led_load()
    {
        if (led_loaded)
            return;
        led_loaded = true;
        std::string txt;
        if (!x0::read_text(x0::bridge_file(L"s2_blk_ledger.txt"), txt))
            return;
        for (auto &ln : x0::split(txt, '\n', false))
        {
            std::vector<std::string> f = x0::split(ln, '\t', true);
            if (f.size() < 3 || (f[0] != "N" && f[0] != "U"))
                continue;
            const std::string &id = f[1];
            if (id.empty())
                continue;
            size_t i = id[0] == '-' ? 1 : 0;
            if (i >= id.size())
                continue;
            bool okid = true;
            for (size_t k = i; k < id.size(); ++k)
                if (!(digit(id[k]) || alpha(id[k])))
                    okid = false;
            if (!okid)
                continue;
            size_t d = 0;
            while (d < f[2].size() && digit(f[2][d]))
                ++d;
            if (d == 0)
                continue;
            int64_t ts = std::atoll(f[2].substr(0, d).c_str());
            (f[0] == "N" ? led_n : led_u)[id] = ts;
        }
    }

    void led_save()
    {
        struct E
        {
            char k;
            std::string id;
            int64_t ts;
        };
        std::vector<E> t;
        int64_t now = x0::wall_ms() / 1000;
        double keep = fnum("ldsavekeep", 604800);
        for (auto *m : {&led_n, &led_u})
        {
            char k = m == &led_n ? 'N' : 'U';
            for (auto it = m->begin(); it != m->end();)
            {
                if ((double)(now - it->second) > keep)
                    it = m->erase(it);
                else
                {
                    t.push_back(E{k, it->first, it->second});
                    ++it;
                }
            }
        }
        std::sort(t.begin(), t.end(), [](const E &a, const E &b) {
            if (a.ts != b.ts)
                return a.ts > b.ts;
            return a.id < b.id;
        });
        for (size_t i = 400; i < t.size(); ++i)
            (t[i].k == 'N' ? led_n : led_u).erase(t[i].id);
        std::string out;
        for (size_t i = 0; i < t.size() && i < 400; ++i)
            out += std::string(1, t[i].k) + "\t" + t[i].id + "\t" + std::to_string(t[i].ts) + "\n";
        x0::write_text(x0::bridge_file(L"s2_blk_ledger.txt"), out, true);
    }

    void lg_note_id(char k, const std::string &id)
    {
        if (fint("ldsave", 1) < 1)
            return;
        led_load();
        if (id.empty())
            return;
        auto &m = k == 'N' ? led_n : led_u;
        auto it = m.find(id);
        bool had = it != m.end();
        int64_t prev = had ? it->second : 0;
        int64_t now = x0::wall_ms() / 1000;
        m[id] = now;
        if (had && now - prev < 600)
            return;
        led_save();
    }

    void lg_note(char k, const Ref &npc)
    {
        if (fint("ldsave", 1) < 1)
            return;
        lg_note_id(k, W.npc_guid(npc));
    }

    void lg_scan(bool fix, const std::string &tag)
    {
        led_load();
        int npc = 0, npcOff = 0, npcLed = 0, npcFix = 0, useOff = 0, useLed = 0, useFix = 0, beds = 0, bedOff = 0;
        for (auto &s : W.humans())
        {
            if (off.count(s.addr) || !s.alive || s.own || !s.comp_ok)
                continue;
            ++npc;
            if (s.active)
                continue;
            ++npcOff;
            if (led_n.empty())
                continue;
            std::string id = W.npc_guid(s.ref);
            if (!id.empty() && led_n.count(id))
            {
                ++npcLed;
                if (fix && W.set_active(s.comp, true))
                {
                    ++npcFix;
                    led_n.erase(id);
                }
            }
        }
        for (auto &c : W.inactive_use_comps())
        {
            ++useOff;
            if (led_u.count(c.hex))
            {
                ++useLed;
                if (fix && W.set_active(c.comp, true))
                {
                    ++useFix;
                    led_u.erase(c.hex);
                }
            }
        }
        bool bed_blocked = g_beds_probe && g_beds_probe();
        if (!bed_blocked)
            W.beds(beds, bedOff);
        if (npcFix + useFix > 0)
            led_save();
        x0::log(sf("lock.ldsave tag=%s npcs=%d npc_off=%d npc_led=%d npc_fix=%d use_off=%d use_led=%d use_fix=%d "
                   "beds=%d bed_off=%d bed_blocked=%d led_n=%d led_u=%d",
                   lf_q(tag).c_str(), npc, npcOff, npcLed, npcFix, useOff, useLed, useFix, bed_blocked ? -1 : beds,
                   bed_blocked ? -1 : bedOff, bed_blocked ? 1 : 0, (int)led_n.size(), (int)led_u.size()));
    }

    void lg_tick()
    {
        if (fint("ldsave", 1) < 1)
            return;
        uint64_t a = 0;
        Vec3 pos;
        if (!W.local_pawn(a, pos))
            return;
        led_load();
        double now = x0::now();
        double w = fnum("ldsavew", 8);
        if (!led_has_addr || a != led_addr)
        {
            led_has_addr = true;
            led_addr = a;
            ++led_loads;
            led_passes = {now + w, now + w + 25};
        }
        if (led_passes.empty() || now < led_passes[0])
            return;
        led_passes.erase(led_passes.begin());
        x0::Val wv = x0::flag("ldsavew");
        if (wv.k == x0::Val::nil)
            wv = x0::Val::I(8);
        std::string first = wv.str();
        std::string second = wv.k == x0::Val::i ? std::to_string(wv.iv + 25) : x0::Val::F(wv.num() + 25).str();
        lg_scan(fint("ldsave", 1) >= 1, sf("pawn%d_+%ss", led_loads, (!led_passes.empty() ? first : second).c_str()));
    }

    bool guid_cand_match(const Ref &best, const std::string &hex)
    {
        Ref o = W.placeholder_actor(hex);
        return has(o) && o.same(best);
    }

    std::string ch_prot(const Ref &best)
    {
        ChoiceTable *T = nullptr;
        if (!table(T))
            return {};
        double now = x0::now();
        uint64_t addr = best.address();
        auto it = kc.find(addr);
        if (it != kc.end() && it->second.ref.same(best) && now - it->second.at < fnum("n3cache", 10))
            return it->second.g;
        int maxTier = (int)fint("n3kill", 2);
        std::string g;
        Vec3 q;
        if (W.npc_pos(best, q))
        {
            double r = fnum("n3r", 20000);
            double r2 = r * r;
            struct Cand
            {
                const ChoiceTable::Cand *c;
                double d;
            };
            std::vector<Cand> cand;
            for (auto &c : T->list)
            {
                if (c.tier > maxTier)
                    continue;
                double d2 = (c.x == 0 && c.y == 0) ? 0 : (c.x - q.x) * (c.x - q.x) + (c.y - q.y) * (c.y - q.y);
                if (d2 <= r2)
                    cand.push_back(Cand{&c, d2});
            }
            std::sort(cand.begin(), cand.end(), [](const Cand &a, const Cand &b) {
                if (a.d != b.d)
                    return a.d < b.d;
                return a.c->g < b.c->g;
            });
            size_t lim = std::min<size_t>(cand.size(), (size_t)fint("n3max", 60));
            for (size_t i = 0; i < lim; ++i)
            {
                if (guid_cand_match(best, cand[i].c->g))
                {
                    g = cand[i].c->g;
                    break;
                }
            }
        }
        kc[addr] = KillCache{best, now, g};
        for (auto k = kc.begin(); k != kc.end();)
        {
            if (now - k->second.at > 60)
                k = kc.erase(k);
            else
                ++k;
        }
        return g;
    }

    bool shot_deny(const Ref &best)
    {
        if ((fint("choice", 0) != 1 && fint("lead", 0) != 1) || fint("n3kill", 2) < 1 || !x0::is_host())
            return false;
        std::string g;
        try
        {
            g = ch_prot(best);
        }
        catch (const std::exception &e)
        {
            ch_log("kerr", "lock.choice_err act=shot_id err=" + lf_q(e.what()));
            return false;
        }
        if (g.empty())
            return false;
        if (fint("lead", 0) == 1)
            return ld_kill(best, g);
        ++c_shots;
        std::string nm = W.npc_name(best);
        if (nm.empty())
            nm = "?";
        ch_log("k" + g,
               sf("lock.choice_deny act=shot guid=%s npc=%s count=%d", lf_q(g).c_str(), lf_q(nm).c_str(), c_shots));
        return true;
    }

    bool trig_deny(std::string_view sid, std::string_view seqs)
    {
        if ((fint("choice", 0) != 1 && fint("lead", 0) != 1) || fint("n3trig", 2) < 1)
            return false;
        ChoiceTable *T = nullptr;
        if (!table(T))
            return false;
        auto it = T->trig.find(std::string(sid));
        if (it == T->trig.end() || it->second > fint("n3trig", 2))
            return false;
        int tier = it->second;
        std::string s(sid), q(seqs);
        if (fint("lead", 0) == 1)
            return ld_deny("trig:" + s + ":" + q);
        ++c_trig;
        ch_log("t" + s, sf("lock.choice_deny act=trig sid=%s seq=%s tier=%d count=%d", lf_q(s).c_str(), lf_q(q).c_str(),
                           tier, c_trig));
        return true;
    }

    void trig_entered(std::string_view sid, double x, double y, double z)
    {
        if (fint("lead", 0) != 1)
            return;
        ChoiceTable *T = nullptr;
        if (!table(T))
            return;
        auto it = T->trig.find(std::string(sid));
        if (it == T->trig.end() || it->second > fint("n3trig", 2))
            return;
        if (!ld_take("trig", x, y, z, true, fnum("ldtrig", 3)) && x0::is_host())
            x0::log("lock.trig_warn why=host_entered_peer_lead sid=" + lf_q(sid));
    }

    bool use_deny(const Ref &obj, std::string_view key)
    {
        if ((fint("choice", 0) != 1 && fint("lead", 0) != 1) || fint("n3use", 1) != 1 || !x0::is_host())
            return false;
        ChoiceTable *T = nullptr;
        if (!table(T))
            return false;
        std::string hx;
        if (!W.use_hex(obj, hx))
            return false;
        auto it = T->use.find(hx);
        if (it == T->use.end() || it->second != 1)
            return false;
        std::string k(key);
        if (fint("lead", 0) == 1)
            return ld_deny("use:" + k);
        ++c_use;
        ch_log("u" + k,
               sf("lock.choice_deny act=use key=%s guid=%s count=%d", lf_q(k).c_str(), lf_q(hx).c_str(), c_use));
        return true;
    }

    bool ld_use_gate()
    {
        LockView p;
        if (ld_peer(p))
            return true;
        if (offk.empty())
            return false;
        uint64_t la = 0;
        Vec3 lp;
        if (!W.local_pawn(la, lp))
            return false;
        double r = fnum("n3ur", 2500) * 4;
        int n = 0;
        auto snaps = W.usables(lp, r * r, [&](const std::string &hex) { return offk.count(hex) > 0; });
        for (auto &u : snaps)
        {
            auto it = offk.find(u.hex);
            if (it == offk.end())
                continue;
            std::set<std::string> names = it->second;
            offk.erase(it);
            for (auto &c : u.comps)
                if (names.count(c.name) && W.set_active(c.ref, true))
                    ++n;
        }
        int left = (int)offk.size();
        if (n > 0)
            x0::log(sf("lock.use_restore count=%d far_left=%d", n, left));
        return false;
    }

    void ch_use_tick()
    {
        if (fint("lead", 0) == 1)
        {
            if (fint("n3use", 1) != 1 || !ld_use_gate())
                return;
        }
        else if (fint("choice", 0) != 1 || fint("n3use", 1) != 1 || x0::is_host())
            return;
        double now = x0::now();
        if (now - use_at < fnum("n3usesec", 2))
            return;
        use_at = now;
        ChoiceTable *T = nullptr;
        if (!table(T) || T->nuse == 0)
            return;
        uint64_t la = 0;
        Vec3 lp;
        if (!W.local_pawn(la, lp))
            return;
        double r = fnum("n3ur", 2500);
        auto snaps = W.usables(lp, r * r, [&](const std::string &hex) {
            auto it = T->use.find(hex);
            return it != T->use.end() && it->second == 1;
        });
        for (auto &u : snaps)
        {
            int n = 0;
            for (auto &c : u.comps)
            {
                if (!c.active)
                    continue;
                if (W.set_active(c.ref, false))
                {
                    ++n;
                    if (fint("lead", 0) == 1)
                        offk[u.hex].insert(c.name);
                    lg_note_id('U', u.hex);
                }
            }
            if (n > 0)
            {
                ++c_blk;
                ch_log("b" + u.key, sf("lock.choice_block act=use key=%s guid=%s prompts=%d count=%d",
                                       lf_q(u.key).c_str(), lf_q(u.hex).c_str(), n, c_blk));
            }
        }
    }

    void vend_show(const Ref &vw, const std::string &why)
    {
        if (!vt.has_av || !has(vw))
            return;
        bool ok = W.set_answers_vis(vw, vt.av);
        x0::log(sf("lock.vend_restore ok=%d why=%s", ok ? 1 : 0, lf_q(why).c_str()));
        vt.has_av = false;
    }

    void vend_trade_tick()
    {
        if (fint("vendtrade", 0) == 0 || !x0::is_client())
        {
            if (vt.on)
            {
                vt.on = false;
                x0::log("lock.vend_off why=flag_off");
            }
            return;
        }
        double now = x0::now();
        if (now - vt.at < 0.2)
            return;
        vt.at = now;
        Ref vw = W.vend_view();
        if (!vt.on)
        {
            if (!has(vw))
            {
                if (vt.seen && vt.st == "svc" && W.interacted_actor(nullptr))
                {
                    if (vt.gone_at == 0)
                        vt.gone_at = now;
                    else if (now - vt.gone_at >= kManualTradeS)
                    {
                        vt.on = true;
                        vt.st = "manual";
                        vt.t1 = now;
                        x0::log("lock.vend_state act=manual_trade_open");
                    }
                    return;
                }
                vt.seen = false;
                vt.st.clear();
                vt.gone_at = 0;
                return;
            }
            if (vt.st == "svc" && vt.gone_at != 0)
            {
                // The view is back before the gap counted as a trade: a new dialogue, judged afresh.
                vt.seen = false;
                vt.st.clear();
                vt.gone_at = 0;
            }
            if (vt.has_av)
                vend_show(vw, "new_dialog");
            if (vt.seen)
                return;
            if (!vt.has_t0)
            {
                vt.has_t0 = true;
                vt.t0 = now;
            }
            Vec3 q;
            bool got = W.interacted_actor(&q);
            s2m_pop::VendHit vh;
            const double vr = fnum("vendtr", 1500);
            const s2m_pop::VendHit *row = got && s2m_pop::vendorNear(q.x, q.y, q.z, vr, vh) ? &vh : nullptr;
            if (!got && now - vt.t0 < 2)
                return;
            vt.seen = true;
            vt.has_t0 = false;
            if (nola::diag::enabled() && got)
            {
                s2m_pop::VendHit vh15;
                const bool near15 = s2m_pop::vendorNear(q.x, q.y, q.z, 1500.0, vh15);
                if (row || near15)
                    nola::diag::note("SYNC|vend|near", row ? "match" : "outside-vendtr", now, [&] {
                        const s2m_pop::VendHit &h = row ? *row : vh15;
                        return sf("lock.vend_near ok=%d why=%s kind=%s obj=%s dist_cm=%.0f vendtr_cm=%.0f", row ? 1 : 0,
                                  row ? "matched" : "outside_vendtr", lf_q(h.kind).c_str(), lf_q(h.obj).c_str(), h.dist,
                                  vr);
                    });
            }
            if (!row)
                return;
            // A service kind only applies to the NPC standing at that table row: a trader a few metres from the
            // medic's counter is matched to the row by nearness alone and must still get its trade window.
            if (row->dist <= kSvcMatchCm && vend_keeps_dialog(row->kind))
            {
                x0::log(sf("lock.vend_open act=skip why=service_answers kind=%s obj=%s dist_cm=%.0f",
                           lf_q(row->kind).c_str(), lf_q(row->obj).c_str(), row->dist));
                vt.st = "svc";
                vt.gone_at = 0;
                return;
            }
            int hint = W.trade_hint_vis(vw);
            bool tech = row->kind == "technician";
            std::string fn = tech ? "UIDialogOpenUpgrade" : "UIDialogOpenTrade";
            if (fint("vendtrade", 0) != 1)
            {
                x0::log(sf("lock.vend_open act=dry_run kind=%s obj=%s dist_cm=%.0f hint=%d fn=%s",
                           lf_q(row->kind).c_str(), lf_q(row->obj).c_str(), row->dist, hint, fn.c_str()));
                return;
            }
            int cur = W.answers_vis(vw);
            if (cur >= 0)
            {
                vt.has_av = true;
                vt.av = cur;
                W.set_answers_vis(vw, 1);
            }
            bool ok = W.open_trade(vw, tech);
            x0::log(sf("lock.vend_open ok=%d kind=%s obj=%s dist_cm=%.0f hint=%d fn=%s", ok ? 1 : 0,
                       lf_q(row->kind).c_str(), lf_q(row->obj).c_str(), row->dist, hint, fn.c_str()));
            if (!ok)
            {
                // No trade view will follow: put the dialog's answers back now instead of waiting out the 3 s
                // `open` timeout, and keep vt.on false so the save/travel gates never see a phantom trade.
                // vt.seen stays true, so this view is not retried until it closes.
                vend_show(vw, "open_trade_failed");
                return;
            }
            vt.on = true;
            vt.st = "open";
            vt.t1 = now;
            return;
        }
        if (vt.st == "open")
        {
            if (!has(vw))
            {
                vt.st = "trade";
                x0::log(sf("lock.vend_state act=trade_opened dur_s=%.1f", now - vt.t1));
            }
            else if (now - vt.t1 >= 3)
            {
                vt.on = false;
                vend_show(vw, "no_trade_view_3s");
            }
        }
        else if (vt.st == "trade")
        {
            if (has(vw))
            {
                vend_show(vw, "trade_closed");
                bool ok = W.close_dialog(vw);
                vt.st = "closing";
                vt.t1 = now;
                x0::log(sf("lock.vend_state ok=%d act=trade_close_dlg", ok ? 1 : 0));
            }
            else if (!W.interacted_actor(nullptr))
            {
                vt.on = false;
                x0::log("lock.vend_state act=trade_closed_dlg_gone");
            }
        }
        else if (vt.st == "manual")
        {
            if (has(vw))
            {
                // Back at the dialogue: the hand-opened trade is over, the answers are still the player's.
                vt.on = false;
                vt.st = "svc";
                vt.gone_at = 0;
                x0::log(sf("lock.vend_state act=manual_trade_closed dur_s=%.1f", now - vt.t1));
            }
            else if (!W.interacted_actor(nullptr))
            {
                vt.on = false;
                vt.st.clear();
                vt.gone_at = 0;
                x0::log(sf("lock.vend_state act=manual_trade_closed_dlg_gone dur_s=%.1f", now - vt.t1));
            }
        }
        else if (vt.st == "closing")
        {
            if (!has(vw))
            {
                vt.on = false;
                x0::log(sf("lock.vend_state act=dlg_closed dur_s=%.1f", now - vt.t1));
            }
            else if (now - vt.t1 >= 2)
            {
                vt.on = false;
                x0::log("lock.vend_state ok=0 act=dlg_close_timeout dur_s=2");
            }
        }
    }

    void role_changed()
    {
        if (!off.empty())
            ld_blk_free("role_changed");
        blk_pend.clear();
        if (has_av)
        {
            Ref vw = W.dialog_view();
            if (has(vw))
                ld_hide(vw, false, "role_changed");
            has_av = false;
        }
        if (vt.has_av)
        {
            Ref vw = W.vend_view();
            if (has(vw))
                vend_show(vw, "role_changed");
        }
        vt = VendTrade{};
        mine.reset();
        pk.reset();
        has_tie = false;
        tie_seq = 0;
        lo.reset();
        lo_first.clear();
        log_at.clear();
        dlg.reset();
        kc.clear();
        ch_log_at.clear();
        offk.clear();
        ds_clear_mine();
        ds_done.clear();
        ds_ep = 0;
        ds_seq = 0;
        reload_ledger();
        g_mq = MqSeen{};
    }

    void reload_ledger()
    {
        led_loaded = false;
        led_n.clear();
        led_u.clear();
        led_has_addr = false;
        led_addr = 0;
        led_passes.clear();
    }

    bool ld_blk_aim_hit(const Vec3 &origin, const Vec3 &dir, const Vec3 *pawn_pos, double now)
    {
        if (off.empty() || now - npc_toast_at < 3.0)
            return false;
        const double dirXy = std::hypot(dir.x, dir.y);
        for (uint64_t addr : off)
        {
            auto it = off_pos.find(addr);
            if (it == off_pos.end())
                continue;
            const Vec3 &pos = it->second;
            if (pawn_pos)
            {
                const double pdx = pos.x - pawn_pos->x;
                const double pdy = pos.y - pawn_pos->y;
                const double pdz = pos.z - pawn_pos->z;
                if (pdx * pdx + pdy * pdy + pdz * pdz > 450.0 * 450.0)
                    continue;
            }
            const double dx = pos.x - origin.x;
            const double dy = pos.y - origin.y;
            const double dz = pos.z - origin.z;
            const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (len < 1.0 || len > 450.0)
                continue;
            const double dot3 = (dx * dir.x + dy * dir.y + dz * dir.z) / len;
            const double xy = std::hypot(dx, dy);
            const double dot2 = (xy > 1.0 && dirXy > 0.1) ? (dx * dir.x + dy * dir.y) / (xy * dirXy) : dot3;
            if (dot3 >= 0.82 || (dot2 >= 0.90 && std::fabs(dz) <= 220.0))
            {
                npc_toast_at = now;
                return true;
            }
        }
        return false;
    }
};

namespace detail
{
namespace
{
using AimHitFn = std::function<bool(const x0::Vec3 &, const x0::Vec3 &, const x0::Vec3 *, double)>;
std::unordered_map<const Engine *, AimHitFn> &engine_aim_fns()
{
    static auto *m = new std::unordered_map<const Engine *, AimHitFn>();
    return *m;
}
} // namespace

Engine::Engine(World &w) : p_(new Impl(w))
{
    Impl *impl = p_.get();
    engine_aim_fns()[this] = [impl](const x0::Vec3 &o, const x0::Vec3 &d, const x0::Vec3 *p, double now) {
        return impl->ld_blk_aim_hit(o, d, p, now);
    };
}
Engine::~Engine()
{
    engine_aim_fns().erase(this);
}
bool ld_blk_aim_hit(Engine &eng, const x0::Vec3 &origin, const x0::Vec3 &dir, const x0::Vec3 *pawn_pos, double now)
{
    auto &m = engine_aim_fns();
    auto it = m.find(&eng);
    return it != m.end() && it->second(origin, dir, pawn_pos, now);
}
void Engine::vend_trade_tick()
{
    p_->vend_trade_tick();
}
void Engine::ld_tick()
{
    p_->ld_tick();
}
void Engine::ch_use_tick()
{
    p_->ch_use_tick();
}
void Engine::ld_blk_tick()
{
    p_->ld_blk_tick();
}
void Engine::lg_tick()
{
    p_->lg_tick();
}
std::string Engine::ld_out()
{
    return p_->ld_out();
}
std::string Engine::lo_out()
{
    return p_->lo_out();
}
std::string Engine::ds_out()
{
    return p_->ds_out();
}
void Engine::dlg_answer(std::string_view phrase_sid)
{
    p_->dlg_answer(phrase_sid);
}
int Engine::owner_pid()
{
    return p_->ld_owner_pid();
}
bool Engine::mine()
{
    return p_->ld_mine();
}
bool Engine::mine_dlg()
{
    return p_->ld_mine() && p_->mine && p_->mine->why == "dlg";
}
bool Engine::dlg_open()
{
    return p_->dlg.has_value();
}
bool Engine::in_scene()
{
    return p_->dlg && p_->dlg->mode == "scene";
}
bool Engine::in_vendor()
{
    return p_->dlg && p_->dlg->mode == "vend";
}
bool Engine::vend_trade_open()
{
    return p_->vt.on;
}
bool Engine::peer()
{
    LockView v;
    return p_->ld_peer(v);
}
std::string Engine::owner()
{
    if (p_->ld_mine())
        return x0::role();
    LockView v;
    if (p_->ld_peer(v))
    {
        RawLock r;
        if (!x0::is_host() && p_->ld_mc() && p_->ld_raw(r) && r.pid > 0)
            return "client";
        return x0::is_host() ? "client" : "host";
    }
    return {};
}
bool Engine::shot_deny(const x0::Ref &npc)
{
    return p_->shot_deny(npc);
}
bool Engine::trig_deny(std::string_view sid, std::string_view seq)
{
    return p_->trig_deny(sid, seq);
}
void Engine::trig_entered(std::string_view sid, double x, double y, double z)
{
    p_->trig_entered(sid, x, y, z);
}
bool Engine::use_deny(const x0::Ref &obj, std::string_view key)
{
    return p_->use_deny(obj, key);
}
std::string Engine::story_guid(const x0::Ref &npc)
{
    return p_->ch_prot(npc);
}
void Engine::set_beds_probe(std::function<bool()> fn)
{
    g_beds_probe = std::move(fn);
}
void Engine::role_changed()
{
    p_->role_changed();
}
void Engine::reload_ledger()
{
    p_->reload_ledger();
}
void bind(Engine *e)
{
    g_eng = e;
}
} // namespace detail

namespace
{
bool live()
{
    return g_eng != nullptr && x0::port(x0::Mod::lock);
}
} // namespace

bool lead_mine()
{
    return live() && g_eng->mine();
}
bool lead_dlg()
{
    return live() && g_eng->mine_dlg();
}
bool host_dlg_open()
{
    return live() && g_eng->dlg_open();
}
bool in_scene()
{
    return live() && g_eng->in_scene();
}
bool in_vendor()
{
    return live() && g_eng->in_vendor();
}
bool vend_trade_open()
{
    return live() && g_eng->vend_trade_open();
}
bool peer_leads()
{
    return live() && g_eng->peer();
}
int lead_owner_pid()
{
    return live() ? g_eng->owner_pid() : -1;
}

bool shot_deny(const Ref &npc)
{
    if (!live())
        return false;
    try
    {
        return g_eng->shot_deny(npc);
    }
    catch (...)
    {
        return false;
    }
}

bool trig_deny(std::string_view sid, std::string_view seq)
{
    if (!live())
        return false;
    try
    {
        return g_eng->trig_deny(sid, seq);
    }
    catch (...)
    {
        x0::log_every(x0::LogLevel::Error, "lock_trig_deny", 10.0, "lock.err act=trig_deny err=exception");
        return false;
    }
}

void trig_entered(std::string_view sid, double x, double y, double z)
{
    if (!live())
        return;
    try
    {
        g_eng->trig_entered(sid, x, y, z);
    }
    catch (...)
    {
        x0::log_every(x0::LogLevel::Error, "lock_trig_entered", 10.0, "lock.err act=trig_entered err=exception");
    }
}

bool use_deny(const Ref &obj, std::string_view key)
{
    if (!live())
        return false;
    try
    {
        return g_eng->use_deny(obj, key);
    }
    catch (...)
    {
        x0::log_every(x0::LogLevel::Error, "lock_use_deny", 10.0, "lock.err act=use_deny err=exception");
        return false;
    }
}

bool is_main(std::string_view sid)
{
    return is_main_sid(sid);
}

void mq_seen(std::string_view sid)
{
    if (!is_main_sid(sid))
        return;
    g_mq.has = true;
    g_mq.at = x0::now();
    g_mq.sid = std::string(sid);
}

int mq_flag(bool episode_on, bool sleeping, bool dialog, MqEpisode &ep)
{
    if (!episode_on)
    {
        ep.since = -1;
        ep.on = false;
        return 0;
    }
    double now = x0::now();
    if (ep.since < 0)
        ep.since = now;
    if (!ep.on && (sleeping || (g_mq.has && g_mq.at >= ep.since - x0::fd("mqwin", 15))))
    {
        ep.on = true;
        if (sleeping)
            x0::log(sf("lock.mq kind=%s why=sleeping", dialog ? "dialog" : "cinematic"));
        else
            x0::log(sf("lock.mq kind=%s sid=%s age_s=%.1f", dialog ? "dialog" : "cinematic", lf_q(g_mq.sid).c_str(),
                       now - g_mq.at));
    }
    return ep.on ? 1 : 0;
}

bool mq_ok(bool main_episode)
{
    return x0::fi("mqpull", 0) != 1 || main_episode;
}
bool mq_sid(std::string_view sid)
{
    return x0::fi("mqpull", 0) != 1 || is_main_sid(sid);
}
void set_beds_blocked_probe(std::function<bool()> fn)
{
    g_beds_probe = std::move(fn);
}

std::string story_guid(const Ref &npc)
{
    if (!live())
        return {};
    try
    {
        return g_eng->story_guid(npc);
    }
    catch (...)
    {
        return {};
    }
}
void reload_ledger()
{
    if (live())
        g_eng->reload_ledger();
}
void dlg_answer(std::string_view phrase_sid)
{
    if (live())
        g_eng->dlg_answer(phrase_sid);
}
} // namespace s2m_lock

#ifndef S2M_LOCK_TEST
#include "nola_seh.h"
#include "nola_time.h"
#include "s2m_ixtap.h"
#include "s2m_qbranch.h"
#include "s2m_solo_api.h"
#include "s2m_text.h"
#include "s2n_offsets.h"
#include "s2x_extern.h"

namespace s2m_pop
{
bool is_vendor_ref(const x0::Ref &a);
void vendor_addrs(std::unordered_set<uint64_t> &out);
} // namespace s2m_pop
bool s2m_travel_frozen();
bool s2m_travel_remote_cine();
namespace s2m_lock
{
x0::Ref dialog_on_screen(double ttl_s)
{
    static std::vector<x0::Ref> g_dlgRefs;
    static double g_dlgScanAt = -1e9;
    static uint64_t g_dlgGen = 0;
    static bool g_prevQb = false;
    static uint64_t g_prevIx = 0;
    static double g_ixAt = -1e9;
    static x0::FastCall g_fcInVp, g_fcVis;

    const double now = x0::now();
    const uint64_t gen = x0::cache_gen();
    const bool qb = s2m_qbranch_dlg_active();
    std::string ixActor;
    const uint64_t ixSeq = s2m_ixtap::peek(ixActor);

    bool forceRefresh = (gen != g_dlgGen);
    if (qb && !g_prevQb)
        forceRefresh = true;
    if (ixSeq != g_prevIx)
    {
        g_prevIx = ixSeq;
        g_ixAt = now;
        forceRefresh = true;
    }
    g_prevQb = qb;

    auto find_shown = [&]() -> x0::Ref {
        x0::Ref on;
        for (const x0::Ref &w : g_dlgRefs)
        {
            if (!w.valid())
                continue;
            bool inVp = false, vis = false;
            g_fcInVp.call_b(w, L"IsInViewport", inVp);
            g_fcVis.call_b(w, L"IsVisible", vis);
            if (s2m_dlgview::shown(inVp, vis))
                on = w;
        }
        return on;
    };

    if (!forceRefresh && now - g_dlgScanAt < 2.5)
    {
        x0::Ref on = find_shown();
        if (on)
            return on;
        const bool activeWin = qb || (now - g_ixAt < 2.0);
        const double effectiveTtl = activeWin ? std::max(ttl_s, 0.25) : std::max(ttl_s, 2.5);
        if (now - g_dlgScanAt < effectiveTtl)
            return {};
    }

    g_dlgGen = gen;
    g_dlgScanAt = now;
    g_dlgRefs = x0::all_of(L"W_DialogueView_C", forceRefresh ? 0.0 : 2.5);
    return find_shown();
}
} // namespace s2m_lock

extern "C" bool s2m_lock_dialog_shown()
{
    return static_cast<bool>(s2m_lock::dialog_on_screen(0.5));
}

extern "C" bool s2m_lock_in_vendor()
{
    return s2m_lock::in_vendor();
}

extern "C" bool s2m_lock_vend_trade_open()
{
    return s2m_lock::vend_trade_open();
}

extern "C" uint64_t s2m_lock_dialog_view()
{
    const x0::Ref r = s2m_lock::dialog_on_screen(0.5);
    return r ? (r.address() ^ ((unsigned long long)(unsigned)r.serial << 48)) : 0ull;
}

namespace s2m_lock
{

namespace
{
std::string hex_of_guid(const Ref &o)
{
    int32_t a = 0, b = 0, c = 0, d = 0;
    if (!x0::prop<int32_t>(o, "Guid.A", a) || !x0::prop<int32_t>(o, "Guid.B", b) ||
        !x0::prop<int32_t>(o, "Guid.C", c) || !x0::prop<int32_t>(o, "Guid.D", d))
        return {};
    if (!a && !b && !c && !d)
        return {};
    return sf("%08X%08X%08X%08X", (uint32_t)a, (uint32_t)b, (uint32_t)c, (uint32_t)d);
}

std::string door_key(const Vec3 &q)
{
    return sf("%.0f,%.0f,%.0f", q.x / 10, q.y / 10, q.z / 10);
}

struct ProdWorld : World
{
    Ref vw_;
    double vw_at_ = -99;

    bool local_pawn(uint64_t &addr, Vec3 &pos) override
    {
        Ref p = x0::first_of(L"BP_Stalker2Character_C");
        if (!p)
            return false;
        addr = p.address();
        pos = Vec3{};
        x0::call_v(p, L"K2_GetActorLocation", pos);
        return true;
    }

    Ref dialog_view() override
    {
        double t = x0::now();
        if (!vw_.valid() || t - vw_at_ > 2)
        {
            vw_at_ = t;
            vw_ = dialog_on_screen();
        }
        if (vw_.valid())
        {
            bool on = s2m_dlgview::shown(x0::call_b(vw_, L"IsInViewport", false), x0::call_b(vw_, L"IsVisible", false));
            if (on)
                return vw_;
            vw_at_ = t;
            vw_ = dialog_on_screen();
        }
        if (!vw_.valid())
            return {};
        bool on = s2m_dlgview::shown(x0::call_b(vw_, L"IsInViewport", false), x0::call_b(vw_, L"IsVisible", false));
        return on ? vw_ : Ref{};
    }

    Ref vend_view() override
    {
        return dialog_on_screen(2.5);
    }

    bool interacted_vendor() override
    {
        Ref p = x0::first_of(L"BP_Stalker2Character_C");
        if (!p)
            return false;
        Ref a = x0::call_o(p, L"GetInteractedActor");
        return a && s2m_pop::is_vendor_ref(a);
    }

    void vendor_addrs(std::unordered_set<uint64_t> &out) override
    {
        s2m_pop::vendor_addrs(out);
    }

    bool interacted_actor(Vec3 *pos) override
    {
        Ref p = x0::first_of(L"BP_Stalker2Character_C");
        if (!p)
            return false;
        Ref a = x0::call_o(p, L"GetInteractedActor");
        if (!a)
            return false;
        if (pos && !x0::call_v(a, L"K2_GetActorLocation", *pos))
            return false;
        return true;
    }

    int answers_vis(const Ref &view) override
    {
        Ref ac;
        if (!x0::prop<Ref>(view, "AnswerContainer", ac) || !ac)
            return -1;
        x0::Call c(ac, L"GetVisibility");
        if (!c.run())
            return -1;
        return (int)c.ri();
    }

    bool set_answers_vis(const Ref &view, int vis) override
    {
        Ref ac;
        if (!x0::prop<Ref>(view, "AnswerContainer", ac) || !ac)
            return false;
        x0::Call c(ac, L"SetVisibility");
        c.i(L"InVisibility", vis);
        return c.run();
    }

    bool close_dialog(const Ref &view) override
    {
        return x0::call0(view, L"UIDialogClose");
    }
    bool scene_take() override
    {
        return s2m_solo_scene_take();
    }

    static uint32_t read_folder_npc_uid_seh(uintptr_t viewAddr, int64_t folderOff) noexcept
    {
        __try
        {
            const uint8_t *arr = reinterpret_cast<const uint8_t *>(viewAddr + static_cast<uintptr_t>(folderOff));
            uintptr_t data = 0;
            int32_t num = 0;
            int32_t max = 0;
            std::memcpy(&data, arr, sizeof(data));
            std::memcpy(&num, arr + 8, sizeof(num));
            std::memcpy(&max, arr + 12, sizeof(max));
            if (data < 0x10000 || num <= 0 || num > 32 || max < num)
                return 0;
            for (int32_t i = 0; i < num; ++i)
            {
                uintptr_t elem = 0;
                std::memcpy(&elem, reinterpret_cast<const void *>(data + static_cast<uintptr_t>(i) * 8), sizeof(elem));
                if (elem < 0x10000)
                    continue;
                uint32_t uid = 0;
                std::memcpy(&uid, reinterpret_cast<const void *>(elem + s2n::off::kDlgFolderNpcUidOff), sizeof(uid));
                if (uid != 0)
                    return uid;
            }
            return 0;
        }
        __except (NOLA_SEH_FILTER("lock.dlg_npc_uid"))
        {
            return 0;
        }
    }

    uint32_t dialog_npc_uid(const Ref &view) override
    {
        if (!view)
            return 0;
        const uint64_t gen = x0::cache_gen();
        const std::string cls = x0::class_name(view);
        if (cls.empty())
            return 0;
        static uint64_t s_gen = 0;
        static std::unordered_map<std::string, int64_t> s_off;
        if (s_gen != gen)
        {
            s_gen = gen;
            s_off.clear();
        }
        auto it = s_off.find(cls);
        int64_t off = -1;
        if (it == s_off.end())
        {
            off = x0::prop_off(view, "FolderWidgets");
            s_off.emplace(cls, off);
        }
        else
        {
            off = it->second;
        }
        if (off < 0)
            return 0;
        return read_folder_npc_uid_seh(static_cast<uintptr_t>(view.address()), off);
    }

    bool qb_pick_busy() override
    {
        return s2m_qbranch::pick_busy();
    }

    bool qb_has_phrase(std::string_view sid) override
    {
        return s2m_qbranch::has(std::string(sid));
    }

    bool qb_pick_phrase(std::string_view sid) override
    {
        std::string err;
        return s2m_qbranch::pick(std::string(sid), err);
    }

    int64_t solo_scene_end_ms() override
    {
        return s2m_solo_scene_end_ms();
    }

    bool open_trade(const Ref &view, bool upgrade) override
    {
        return x0::call0(view, upgrade ? L"UIDialogOpenUpgrade" : L"UIDialogOpenTrade");
    }

    int trade_hint_vis(const Ref &view) override
    {
        Ref h;
        if (!x0::prop<Ref>(view, "ButtonHintTrade", h) || !h)
            return -1;
        x0::Call c(h, L"GetVisibility");
        if (!c.run())
            return -1;
        return (int)c.ri();
    }

    std::vector<NpcSnap> humans() override
    {
        std::vector<NpcSnap> out;
        Ref lp = x0::first_of(L"BP_Stalker2Character_C");
        for (auto &r : x0::all_of(L"BP_AI_Human_C"))
        {
            if (!r)
                continue;
            NpcSnap s;
            s.ref = r;
            s.addr = r.address();
            s.alive = x0::call_b(r, L"IsAlive", false);
            x0::call_v(r, L"K2_GetActorLocation", s.pos);
            s.is_local = lp && lp.same(r);
            s.own = x0::is_own_body(r);
            Ref c;
            if (x0::prop<Ref>(r, "NPCComponent", c) && c)
            {
                s.comp = c;
                s.comp_ok = true;
                bool a = false;
                s.active = x0::prop<bool>(c, "bIsInteractionActive", a) && a;
            }
            out.push_back(s);
        }
        return out;
    }

    bool set_active(const Ref &comp, bool on) override
    {
        x0::Call c(comp, L"SetInteractionActive");
        c.b(L"bActive", on);
        return c.run();
    }

    std::string npc_guid(const Ref &npc) override
    {
        Ref cm = x0::find_path(L"/Script/Stalker2.Default__CppMediator");
        if (!cm)
            return {};
        x0::Call c(cm, L"GetGUID");
        c.o(L"Actor", npc);
        if (!c.run())
            return {};
        int64_t v = c.ri();
        if (v == 0)
            return {};
        return std::to_string(v);
    }

    bool npc_pos(const Ref &npc, Vec3 &pos) override
    {
        return x0::call_v(npc, L"K2_GetActorLocation", pos);
    }

    std::string npc_name(const Ref &npc) override
    {
        return x0::obj_name(npc);
    }

    Ref placeholder_actor(const std::string &hex) override
    {
        if (hex.size() != 32)
            return {};
        Ref cm = x0::find_path(L"/Script/Stalker2.Default__CppMediator");
        if (!cm)
            return {};
        int32_t g[4];
        for (int i = 0; i < 4; ++i)
            g[i] = (int32_t)(uint32_t)std::strtoul(hex.substr(i * 8, 8).c_str(), nullptr, 16);
        x0::Call c(cm, L"GetActorByGuid");
        c.raw(L"TargetGUID", g, sizeof(g));
        if (!c.run())
            return {};
        return c.ro();
    }

    std::vector<UseSnap> usables(const Vec3 &center, double r2,
                                 const std::function<bool(const std::string &)> &want) override
    {
        std::vector<UseSnap> out;
        std::unordered_map<void *, std::vector<CompSnap>> comps;
        bool built = false;
        for (auto &o : x0::all_of(L"InteractableObject"))
        {
            if (!o)
                continue;
            Vec3 q;
            if (!x0::call_v(o, L"K2_GetActorLocation", q))
                continue;
            double dx = q.x - center.x, dy = q.y - center.y;
            if (dx * dx + dy * dy > r2)
                continue;
            std::string hex = hex_of_guid(o);
            if (hex.empty() || !want(hex))
                continue;
            if (!built)
            {
                built = true;
                for (auto &c : x0::all_of(L"InteractionComponent"))
                {
                    if (!c)
                        continue;
                    Ref ow = x0::call_o(c, L"GetOwner");
                    if (!ow)
                        continue;
                    CompSnap cs;
                    cs.name = x0::obj_name(c);
                    cs.ref = c;
                    bool a = false;
                    cs.active = x0::prop<bool>(c, "bIsInteractionActive", a) && a;
                    comps[ow.raw].push_back(cs);
                }
            }
            UseSnap u;
            u.obj = o;
            u.hex = hex;
            u.key = door_key(q);
            auto it = comps.find(o.raw);
            if (it != comps.end())
                u.comps = it->second;
            std::sort(u.comps.begin(), u.comps.end(),
                      [](const CompSnap &a, const CompSnap &b) { return a.name < b.name; });
            out.push_back(std::move(u));
        }
        return out;
    }

    bool use_hex(const Ref &obj, std::string &hex) override
    {
        hex = hex_of_guid(obj);
        return !hex.empty();
    }

    std::vector<UseComp> inactive_use_comps() override
    {
        std::vector<UseComp> out;
        for (auto &c : x0::all_of(L"InteractionComponent"))
        {
            if (!c)
                continue;
            bool a = false;
            if (x0::prop<bool>(c, "bIsInteractionActive", a) && a)
                continue;
            Ref ow = x0::call_o(c, L"GetOwner");
            if (!ow)
                continue;
            std::string hex = hex_of_guid(ow);
            if (hex.empty())
                continue;
            out.push_back(UseComp{c, hex});
        }
        return out;
    }

    bool beds(int &total, int &off) override
    {
        total = 0;
        off = 0;
        for (auto &b : x0::all_of(L"BedView"))
        {
            if (!b)
                continue;
            Ref m;
            if (!x0::prop<Ref>(b, "BedMeshComponent", m) || !m)
                continue;
            ++total;
            x0::Call c(m, L"GetCollisionEnabled");
            if (c.run() && c.ri() == 0)
                ++off;
        }
        return true;
    }
};

ProdWorld g_world;
Engine *g_engine = nullptr;

struct VendTapDiag
{
    uint64_t lastSeq = 0;
    bool active = false;
    double t0 = 0;
    std::string actor, uid, vend15;
    int alive = -1, own = -1, npcInt = -1, icAct = 0, icTot = 0, vendIn = 0;
    int dlgOpen = 0, dlgAtMs = -1, hint = -1, ans = -1, peerLead = 0;
    int fQmute = 0, fVtrade = 0, fLdblk = 0;
    double vendTr = 0;
    Vec3 pos{};
} g_vtd;

void vend_tap_flush(double now)
{
    if (!g_vtd.active)
        return;
    const bool endOpen = static_cast<bool>(dialog_on_screen(0.05));
    const std::string st = nola::time::st(x0::wall_ms());
    x0::log(sf("lock.vend_tap actor=%s uid=%s alive=%d own=%d x=%.0f y=%.0f z=%.0f npc_int=%d ic_act=%d ic_tot=%d "
               "vend15=%s vendtr_cm=%.0f vend_in=%d dlg_open=%d dlg_at_ms=%d dlg_end=%d hint=%d ans=%d peer_lead=%d "
               "qmuteact=%d vendtrade=%d ldblk=%d%s",
               lf_q(g_vtd.actor).c_str(), g_vtd.uid.empty() ? "-" : lf_q(g_vtd.uid).c_str(), g_vtd.alive, g_vtd.own,
               g_vtd.pos.x, g_vtd.pos.y, g_vtd.pos.z, g_vtd.npcInt, g_vtd.icAct, g_vtd.icTot,
               lf_q(g_vtd.vend15).c_str(), g_vtd.vendTr, g_vtd.vendIn, g_vtd.dlgOpen, g_vtd.dlgAtMs, endOpen ? 1 : 0,
               g_vtd.hint, g_vtd.ans, g_vtd.peerLead, g_vtd.fQmute, g_vtd.fVtrade, g_vtd.fLdblk, st.c_str()));
    if (nola::diag::enabled())
        nola::diag::note("SYNC|vend|tap|" + g_vtd.vend15, g_vtd.dlgOpen ? "open" : "no_dlg", now, [&] {
            return sf("lock.vend_tap vend=%s uid=%s dlg=%d at_ms=%d hint=%d ans=%d%s", lf_q(g_vtd.vend15).c_str(),
                      g_vtd.uid.empty() ? "-" : lf_q(g_vtd.uid).c_str(), g_vtd.dlgOpen, g_vtd.dlgAtMs, g_vtd.hint,
                      g_vtd.ans, st.c_str());
        });
    g_vtd.active = false;
}

void vend_tap_diag_tick()
{
    if (!x0::is_client() || !x0::coop())
    {
        g_vtd.active = false;
        return;
    }
    const double now = x0::now();
    if (g_vtd.active)
    {
        Ref vw = dialog_on_screen(0.05);
        if (vw)
        {
            if (!g_vtd.dlgOpen)
            {
                g_vtd.dlgOpen = 1;
                g_vtd.dlgAtMs = (int)((now - g_vtd.t0) * 1000.0);
            }
            if (g_vtd.hint < 0)
                g_vtd.hint = g_world.trade_hint_vis(vw);
            if (g_vtd.ans < 0)
                g_vtd.ans = g_world.answers_vis(vw);
        }
        if (now - g_vtd.t0 >= 0.35)
            vend_tap_flush(now);
    }
    std::string act;
    const uint64_t seq = s2m_ixtap::peek(act);
    if (!seq || seq == g_vtd.lastSeq)
        return;
    g_vtd.lastSeq = seq;
    if (act.rfind("BP_AI_Human_C", 0) != 0)
        return;
    if (g_vtd.active)
        vend_tap_flush(now);

    g_vtd.active = true;
    g_vtd.t0 = now;
    g_vtd.actor = act;
    g_vtd.uid.clear();
    g_vtd.vend15 = "none";
    g_vtd.alive = g_vtd.own = g_vtd.npcInt = -1;
    g_vtd.icAct = g_vtd.icTot = g_vtd.vendIn = 0;
    g_vtd.dlgOpen = 0;
    g_vtd.dlgAtMs = g_vtd.hint = g_vtd.ans = -1;
    g_vtd.pos = Vec3{};
    g_vtd.peerLead = peer_leads() ? 1 : 0;
    g_vtd.vendTr = x0::fd("vendtr", 1500);
    g_vtd.fQmute = (int)x0::fi("qmuteact", 1);
    g_vtd.fVtrade = (int)x0::fi("vendtrade", 0);
    g_vtd.fLdblk = (int)x0::fi("ldblk", 0);

    Ref lp = x0::first_of(L"BP_Stalker2Character_C");
    Ref a = lp ? x0::call_o(lp, L"GetInteractedActor") : Ref{};
    if (a && x0::obj_name(a) == act)
    {
        g_vtd.uid = g_world.npc_guid(a);
        g_vtd.alive = x0::call_b(a, L"IsAlive", false) ? 1 : 0;
        g_vtd.own = x0::is_own_body(a) ? 1 : 0;
        if (x0::call_v(a, L"K2_GetActorLocation", g_vtd.pos))
        {
            s2m_pop::VendHit vh;
            if (s2m_pop::vendorNear(g_vtd.pos.x, g_vtd.pos.y, g_vtd.pos.z, 1500.0, vh))
            {
                g_vtd.vend15 = sf("%s:%s@%.0fcm", vh.kind.c_str(), vh.obj.c_str(), vh.dist);
                g_vtd.vendIn = vh.dist <= g_vtd.vendTr ? 1 : 0;
            }
        }
        Ref nc;
        if (x0::prop<Ref>(a, "NPCComponent", nc) && nc)
        {
            bool ia = false;
            g_vtd.npcInt = x0::prop<bool>(nc, "bIsInteractionActive", ia) ? (ia ? 1 : 0) : -1;
        }
        Ref icls = x0::find_path(L"/Script/Stalker2.InteractionComponent");
        if (icls)
        {
            x0::Call c(a, L"K2_GetComponentsByClass");
            c.o(L"ComponentClass", icls);
            if (c.run())
            {
                for (const Ref &comp : c.rarr())
                {
                    if (!comp)
                        continue;
                    ++g_vtd.icTot;
                    bool ia = false;
                    if (x0::prop<bool>(comp, "bIsInteractionActive", ia) && ia)
                        ++g_vtd.icAct;
                }
            }
        }
    }
    if (Ref vw = dialog_on_screen(0.05))
    {
        g_vtd.dlgOpen = 1;
        g_vtd.dlgAtMs = 0;
        g_vtd.hint = g_world.trade_hint_vis(vw);
        g_vtd.ans = g_world.answers_vis(vw);
    }
}
} // namespace
} // namespace s2m_lock

X0_MODULE(lock)
{
    using x0::Mod;
    using x0::Rate;
    static s2m_lock::detail::Engine engine(s2m_lock::g_world);
    s2m_lock::g_engine = &engine;
    s2m_lock::detail::bind(&engine);
    x0::on_role(Mod::lock, [](const std::string &, const std::string &) {
        s2m_lock::g_engine->role_changed();
        s2m_lock::g_world.vw_ = {};
        s2m_lock::g_world.vw_at_ = -99;
        s2m_lock::g_vtd.active = false;
    });
    x0::every(Mod::lock, "vendTrade", Rate::t250, [] { s2m_lock::g_engine->vend_trade_tick(); });
    x0::every(Mod::lock, "vendTapDiag", Rate::t250, [] { s2m_lock::vend_tap_diag_tick(); });
    x0::every(Mod::lock, "ldTick", Rate::t250, [] { s2m_lock::g_engine->ld_tick(); });
    x0::every(Mod::lock, "chUse", Rate::t1000, [] { s2m_lock::g_engine->ch_use_tick(); });
    x0::every(Mod::lock, "ldBlk", Rate::t1000, [] { s2m_lock::g_engine->ld_blk_tick(); });
    x0::every(Mod::lock, "ldSave", Rate::t1000, [] { s2m_lock::g_engine->lg_tick(); });
    x0::key(Mod::lock, 'F', [] {
        if (!s2m_lock::g_engine || s2m_lock::dialog_on_screen(0.05))
            return;
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref cm;
        if (!pc.valid() || !x0::prop<x0::Ref>(pc, "PlayerCameraManager", cm) || !cm.valid())
            return;
        x0::Vec3 o, lp;
        x0::Rot r;
        x0::Call cl(cm, L"GetCameraLocation");
        if (!cl.run() || !cl.rv(o))
            return;
        x0::Call cr(cm, L"GetCameraRotation");
        if (!cr.run() || !cr.rr(r))
            return;
        constexpr double kDeg2Rad = 3.14159265358979323846 / 180.0;
        const double cp = std::cos(r.pitch * kDeg2Rad);
        const double yw = r.yaw * kDeg2Rad;
        const x0::Vec3 dir{cp * std::cos(yw), cp * std::sin(yw), std::sin(r.pitch * kDeg2Rad)};
        uint64_t la = 0;
        const bool hasLp = s2m_lock::g_world.local_pawn(la, lp);
        if (s2m_lock::detail::ld_blk_aim_hit(*s2m_lock::g_engine, o, dir, hasLp ? &lp : nullptr, x0::now()))
            x0::ui_msg("lock_npc", nola_text::tx(nola_text::T::npc_in_use), 3.0);
    });
    x0::own_tag(Mod::lock, "LK", [] { return s2m_lock::g_engine->ld_out(); });
    x0::own_tag(Mod::lock, "LO", [] { return s2m_lock::g_engine->lo_out(); });
    x0::own_tag(Mod::lock, "DS", [] { return s2m_lock::g_engine->ds_out(); });
    x0::iface().story_locked = [] { return s2m_lock::peer_leads(); };
    x0::iface().lead_owner = [] { return s2m_lock::g_engine->owner(); };
    s2m_ixtap::skip_gate([]() -> bool {
        if (x0::is_host() || x0::fi("qskiplock", 1) != 1)
            return false;
        if (x0::peer().state != x0::Peer::up)
            return false;
        const char *why = nullptr;
        if ((s2m_lock::in_scene() || s2m_solo_scene_take()) && !s2m_lock::in_vendor() && s2m_solo_host_scene_open())
            why = "scene";
        else if (s2m_travel_frozen() || s2m_travel_remote_cine())
            why = "cine";
        if (!why)
            return false;
        static double s_skipLogAt = -1e9;
        static int s_skipLogN = 0;
        ++s_skipLogN;
        const double now = x0::now();
        if (s_skipLogN <= 3 || now - s_skipLogAt >= 5.0)
        {
            s_skipLogAt = now;
            x0::logf("lock.skip_gate why=%s n=%d in_scene=%d scene_take=%d in_vendor=%d host_open=%d", why, s_skipLogN,
                     s2m_lock::in_scene() ? 1 : 0, s2m_solo_scene_take() ? 1 : 0, s2m_lock::in_vendor() ? 1 : 0,
                     s2m_solo_host_scene_open() ? 1 : 0);
        }
        return true;
    });
}

extern "C" bool s2m_story_npc(uint64_t addr, char *guid_out, int cap)
{
    if (!guid_out || cap < 1)
        return false;
    guid_out[0] = 0;
    try
    {
        x0::Ref r = x0::Ref::addr(addr);
        if (!r.valid())
            return false;
        std::string g = s2m_lock::story_guid(r);
        if (g.empty() || (int)g.size() >= cap)
            return false;
        std::memcpy(guid_out, g.c_str(), g.size() + 1);
        return true;
    }
    catch (...)
    {
        return false;
    }
}
#endif
