#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

#include "s2m_damage.h"
#include "s2m_gather_api.h"
#include "s2m_gather_logic.h"
#include "s2m_ixtap.h"
#include "s2m_pop.h"
#include "s2m_qobj.h"
#include "s2m_session.h"
#include "s2m_text.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_hot_reg.h"
#include "s2x_ui.h"

// Host-only: holds a quest dialogue the host starts with the talk key until every player in the world is near.
// Clients are never held, and neither is anyone talking to a vendor.
namespace
{
using x0::Ref;
using x0::Vec3;

constexpr const char *kToastId = "gather";
constexpr double kTraderNearCm = 500; // a vendor's spawn point this close to the speaker: treat the speaker as a trader
constexpr double kScanCm = 30000;     // speaker lookup by spawn position when the actor carries no quest guid
constexpr size_t kScanMax = 12;
constexpr double kCacheS = 20;
constexpr double kQuestStateTtlS = 2;

struct Cached
{
    std::string name;
    std::string key;
    const gather::Speaker *sp = nullptr;
    double at = 0;
};

struct QState
{
    bool active = false;
    double at = -1e9;
};

struct St
{
    gather::Table tab;
    std::vector<std::pair<const std::string *, const gather::Speaker *>> placed;
    int loaded = 0;
    gather::State hold;
    gather::ToastState toast;
    std::unordered_map<uint64_t, Cached> cache;
    std::unordered_map<std::string, QState> qstate;
    uint64_t epoch = 0;
    std::string sid; // speaker being held, for logs
};
St g;

bool table()
{
    if (g.loaded != 0)
        return g.loaded > 0;
    g.loaded = -1;
    std::string text;
    if (!x0::data("s2u_qspeaker.tsv", text))
    {
        x0::log(x0::LogLevel::Warn, "travel.gather act=load ok=0 why=missing_tsv file=s2u_qspeaker.tsv");
        return false;
    }
    const int n = gather::parse(text, g.tab);
    for (const auto &kv : g.tab)
        if (kv.second.x != 0 || kv.second.y != 0)
            g.placed.emplace_back(&kv.first, &kv.second);
    g.loaded = 1;
    x0::logf("travel.gather act=load ok=1 rows=%d speakers=%d placed=%d", n, (int)g.tab.size(), (int)g.placed.size());
    return true;
}

gather::Cfg cfg()
{
    gather::Cfg c;
    c.on = x0::fi("gatherdlg", 1) == 1;
    c.radiusCm = x0::fd("gatherdlgr", 1500);
    c.overrideS = x0::fd("gatherdlgo", 10);
    c.maxS = x0::fd("gathermax", 30);
    return c;
}

Ref actor_by_guid(const std::string &hex)
{
    if (hex.size() != 32)
        return {};
    Ref cm = x0::find_path(L"/Script/Stalker2.Default__CppMediator");
    if (!cm)
        return {};
    int32_t v[4];
    for (int i = 0; i < 4; ++i)
        v[i] = (int32_t)(uint32_t)std::strtoul(hex.substr((size_t)i * 8, 8).c_str(), nullptr, 16);
    x0::Call c(cm, L"GetActorByGuid");
    c.raw(L"TargetGUID", v, sizeof(v));
    if (!c.run())
        return {};
    return c.ro();
}

// The speaker row for a tapped actor: by the quest guid it carries, else by the placed NPC whose spawn point is near
// and whose guid resolves to this very actor.
const gather::Speaker *speaker_of(const Ref &a, const std::string &name, std::string &key)
{
    const double now = x0::now();
    auto it = g.cache.find(a.address());
    if (it != g.cache.end() && it->second.name == name && now - it->second.at < kCacheS)
    {
        key = it->second.key;
        return it->second.sp;
    }
    const gather::Speaker *sp = nullptr;
    for (const std::string &gd : s2m_qobj_actor_guids(a))
    {
        auto f = g.tab.find(qobj::guid_norm(gd));
        if (f != g.tab.end())
        {
            key = f->first;
            sp = &f->second;
            break;
        }
    }
    Vec3 pos;
    if (!sp && x0::call_v(a, L"K2_GetActorLocation", pos))
    {
        struct Cand
        {
            double d2;
            const std::string *key;
            const gather::Speaker *sp;
        };
        std::vector<Cand> cand;
        const double r2 = kScanCm * kScanCm;
        for (const auto &p : g.placed)
        {
            const double dx = p.second->x - pos.x, dy = p.second->y - pos.y;
            if (dx * dx + dy * dy <= r2)
                cand.push_back({dx * dx + dy * dy, p.first, p.second});
        }
        std::sort(cand.begin(), cand.end(),
                  [](const Cand &l, const Cand &r) { return l.d2 != r.d2 ? l.d2 < r.d2 : *l.key < *r.key; });
        for (size_t i = 0; i < cand.size() && i < kScanMax && !sp; ++i)
        {
            Ref o = actor_by_guid(*cand[i].key);
            if (o.valid() && o.same(a))
            {
                key = *cand[i].key;
                sp = cand[i].sp;
            }
        }
    }
    if (g.cache.size() >= 2048)
        g.cache.clear();
    g.cache[a.address()] = Cached{name, sp ? key : std::string(), sp, now};
    if (!sp)
        key.clear();
    return sp;
}

// Started and not ended in the host journal. A quest with no journal entry (not started yet, or one the journal
// never names) does not gate: holding ordinary talk with a hub NPC is worse than missing one gather.
bool quest_active(const std::string &quest)
{
    const double now = x0::now();
    QState &q = g.qstate[quest];
    if (now - q.at >= kQuestStateTtlS)
    {
        q.active = s2m_quest_journal_state(quest.c_str()) == 1;
        q.at = now;
    }
    return q.active;
}

bool any_quest_active(const gather::Speaker &sp)
{
    for (const std::string &q : sp.quests)
        if (quest_active(q))
            return true;
    return false;
}

std::vector<gather::PeerIn> collect_peers(const Vec3 &host)
{
    std::vector<gather::PeerIn> out;
    const double now = x0::now();
    x0::each_view([&](int view, const x0::Snap &sn, const x0::Peer &p) {
        if (p.state != x0::Peer::up || p.left || p.loopback)
            return;
        gather::PeerIn in;
        in.pid = x0::view_pid(view) >= 0 ? x0::view_pid(view) : 1000 + view;
        char st = 'a';
        double hp = 0, mx = 0;
        const bool lifeKnown = s2m::damage::remote_life(view, st, hp, mx);
        in.eligible =
            x0::peer_in_world(view) && sn.ok && sn.has_pos && now - sn.recv < 5.0 && (!lifeKnown || st == 'a');
        const double dx = sn.x - host.x, dy = sn.y - host.y, dz = sn.z - host.z;
        in.distCm = std::sqrt(dx * dx + dy * dy + dz * dz);
        out.push_back(in);
    });
    return out;
}

std::string name_of(int pid)
{
    for (int v = 0; v < x0::views(); ++v)
    {
        if (x0::view_pid(v) != pid && 1000 + v != pid)
            continue;
        std::string nm = s2m_session::peer_name(v);
        if (!nm.empty())
            return nm;
        break;
    }
    return "PLAYER " + std::to_string(pid);
}

std::vector<gather::NamedWaiter> named(const std::vector<gather::Waiter> &w)
{
    std::vector<gather::NamedWaiter> out;
    out.reserve(w.size());
    for (const gather::Waiter &x : w)
        out.push_back({name_of(x.pid), x.distCm});
    return out;
}

gather::ToastText toast_text()
{
    using nola_text::T;
    return {nola_text::tx(T::gather_wait), nola_text::tx(T::gather_override), nola_text::tx(T::gather_auto)};
}

void toast_apply(const std::string &want)
{
    switch (gather::toast_step(g.toast, want))
    {
    case gather::ToastAct::set:
        x0::ui_corner(kToastId, want, 0);
        break;
    case gather::ToastAct::clear:
        x0::ui_corner_clear(kToastId);
        break;
    case gather::ToastAct::none:
        break;
    }
}

void toast_update(const gather::Cfg &c, const std::vector<gather::Waiter> &waiting)
{
    const std::vector<gather::NamedWaiter> nw = named(waiting);
    toast_apply(gather::compose_toast(c, toast_text(), nw, x0::now() - g.hold.since));
}

void log_release(const char *why, double held)
{
    x0::logf("travel.gather act=release why=%s held_s=%.1f sid=%s", why, held, nola::lf_q(g.sid).c_str());
}

void reset(const char *why)
{
    if (g.hold.holding)
        log_release(why, x0::now() - g.hold.since);
    g.hold = gather::State{};
    toast_apply({});
}

bool host_pos(Vec3 &pos)
{
    Ref p = x0::first_of(L"BP_Stalker2Character_C");
    return p && x0::call_v(p, L"K2_GetActorLocation", pos);
}

bool near_vendor(const Ref &a)
{
    Vec3 q;
    s2m_pop::VendHit vh;
    return x0::call_v(a, L"K2_GetActorLocation", q) && s2m_pop::vendorNear(q.x, q.y, q.z, kTraderNearCm, vh);
}

bool gate()
{
    if (!x0::is_host() || !x0::coop() || x0::fi("gatherdlg", 1) != 1 || !table())
        return false;
    Ref p = x0::first_of(L"BP_Stalker2Character_C");
    if (!p)
        return false;
    Ref a = x0::call_o(p, L"GetInteractedActor");
    const std::string name = a ? x0::obj_name(a) : std::string();
    gather::Target t;
    const gather::Speaker *sp = nullptr;
    if (!a)
        x0::log_every(x0::LogLevel::Debug, "gather.no_target", 60.0, "travel.gather act=skip why=no_target");
    else if (name.rfind("BP_AI_Human", 0) == 0)
        sp = speaker_of(a, name, t.key);
    if (sp)
    {
        t.trader = sp->trader || near_vendor(a);
        t.active = any_quest_active(*sp);
    }
    const gather::Cfg c = cfg();
    Vec3 hp;
    if (!host_pos(hp))
        return false;
    const std::vector<gather::PeerIn> peers = collect_peers(hp);
    const double now = x0::now();
    const double heldBefore = g.hold.holding ? now - g.hold.since : 0.0;
    const gather::Out o = gather::press(c, g.hold, now, t, peers);
    if (a && name.rfind("BP_AI_Human", 0) == 0)
        x0::log_everyf(x0::LogLevel::Debug, "gather.target", 3.0,
                       "travel.gather act=target actor=%s speaker=%d trader=%d active=%d peers=%d far=%d block=%d",
                       nola::lf_q(name).c_str(), sp ? 1 : 0, t.trader ? 1 : 0, t.active ? 1 : 0, (int)peers.size(),
                       (int)gather::far_peers(c, peers).size(), o.block ? 1 : 0);
    if (o.release)
    {
        log_release(o.release, heldBefore);
        if (!o.block)
            toast_apply({});
    }
    if (o.hold)
        g.sid = sp && !sp->obj.empty() ? sp->obj : t.key;
    if (!o.block)
        return false;
    if (o.logHold && !o.waiting.empty())
    {
        const gather::Waiter &w = o.waiting.front();
        x0::logf("travel.gather act=hold who=%d dist_cm=%.0f sid=%s", w.pid, w.distCm, nola::lf_q(g.sid).c_str());
        const std::vector<gather::NamedWaiter> nw = named({w});
        x0::ui_msg("gather",
                   nola_text::fmt(nola_text::T::gather_wait, {{"name", nw[0].name}, {"d", gather::meters(w.distCm)}}),
                   3.0);
    }
    toast_update(c, o.waiting);
    return true;
}

void tick()
{
    const uint64_t ep = x0::local_world_epoch();
    if (ep != g.epoch)
    {
        g.epoch = ep;
        g.cache.clear();
        g.qstate.clear();
        reset("world_change");
    }
    if (!g.hold.holding)
    {
        toast_apply({});
        return;
    }
    if (!x0::is_host() || !x0::coop())
    {
        reset("role_change");
        return;
    }
    const double now = x0::now();
    const double held = now - g.hold.since;
    if (s2m_lock_dialog_shown())
    {
        log_release(gather::scene_started(g.hold), held);
        toast_apply({});
        return;
    }
    const gather::Cfg c = cfg();
    Vec3 hp;
    if (!host_pos(hp))
        return;
    const gather::Out o = gather::tick(c, g.hold, now, collect_peers(hp));
    if (o.release)
    {
        log_release(o.release, held);
        toast_apply({});
        return;
    }
    toast_update(c, o.waiting);
}

void gather_init()
{
    s2m_ixtap::add_gate(&gate);
    x0::on_role(x0::Mod::travel, [](const std::string &, const std::string &) { reset("role_change"); });
    x0::hot::on_shutdown([] { x0::ui_corner_clear(kToastId); });
    x0::every(x0::Mod::travel, "gather", x0::Rate::t250, [] { tick(); });
}
::x0::ModReg g_gather_reg(::x0::Mod::travel, "gather", &gather_init);
} // namespace

extern "C" bool s2m_gather_quest_talk()
{
    if (!x0::is_host() || !x0::coop() || !table())
        return false;
    x0::Ref p = x0::first_of(L"BP_Stalker2Character_C");
    if (!p)
        return false;
    x0::Ref a = x0::call_o(p, L"GetInteractedActor");
    if (!a)
        return false;
    const std::string name = x0::obj_name(a);
    if (name.rfind("BP_AI_Human", 0) != 0)
        return false;
    std::string key;
    const gather::Speaker *sp = speaker_of(a, name, key);
    if (!sp || sp->trader || near_vendor(a))
        return false;
    for (const std::string &q : sp->quests)
        if (s2m_quest_journal_state(q.c_str()) != 2)
            return true;
    return false;
}
