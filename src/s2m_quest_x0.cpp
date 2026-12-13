#include "s2m_quest.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "s2x_fr.h"
#include "s2x_hot.h"
#include "s2x_int.h"
#include "s2x_istate_nat.h"
#include "s2m_bodies.h"
#include "s2m_cine_x0.h"
#include "s2m_damage.h"
#include "s2m_items.h"
#include "s2m_lock.h"
#include "s2m_lockbehind_api.h"
#include "s2m_lshold_api.h"
#include "s2m_pop.h"
#include "s2m_qbranch.h"
#include "s2m_solo_api.h"
#include "s2m_travel.h"
#include "s2m_vault.h"
#include "s2m_worn.h"
#include "s2n_join_api.h"

#include <algorithm>
#include <climits>
#include <ctime>
#include <random>
#include <unordered_set>
#include <windows.h>
#include "nola_utf.h"

namespace s2m_quest
{
void on_view_join(int v);
} // namespace s2m_quest

namespace s2m_quest
{
void set_allow_radio(void (*fn)(const char *));
namespace
{
std::wstring W(std::string_view s)
{
    return nola::utf::u2w(s);
}

x0::Ref R(Id a)
{
    return a ? x0::Ref::addr(a) : x0::Ref{};
}

enum TrigRc : int
{
    kTrigNoGuid = -11,
    kTrigNoNative = -10,
    kTrigOffThread = -9,
    kTrigSehExc = -8,
    kTrigNotEntered = -7,
    kTrigNotLoaded = -6,
    kTrigNoMgr = -5,
    kTrigWrongUnit = -4,
    kTrigNoUnit = -3,
    kTrigBadBuild = -2,
    kTrigBadGuid = -1,
    kTrigAlready = 0,
    kTrigOk = 1,
    kTrigChanged = 2,
    kTrigStillIn = 3,
};

x0::Ref mediator()
{
    return x0::find_path(L"/Script/Stalker2.Default__CppMediator");
}

struct ProdEnv final : Env
{
    std::mt19937 rng{static_cast<unsigned>(std::time(nullptr))};

    double now() override
    {
        return x0::now();
    }
    uint64_t localEpoch() override
    {
        return x0::local_world_epoch();
    }
    bool host() override
    {
        return x0::is_host();
    }
    double fl(const char *key, double def) override
    {
        x0::Val v = x0::flag(key);
        if (v.k == x0::Val::nil)
            return def;
        return v.num();
    }
    std::string fls(const char *key) override
    {
        x0::Val v = x0::flag(key);
        if (v.k == x0::Val::nil)
            return {};
        return v.str();
    }
    void fset(const char *key, double v, const char *why) override
    {
        x0::fset(key, x0::Val::I(static_cast<int64_t>(v)), why);
    }
    void log(const std::string &line) override
    {
        x0::log(line);
    }
    void log(nola::LogLevel lvl, const std::string &line) override
    {
        x0::log(lvl, line);
    }
    void screen(const char *id, const std::string &text, double secs) override
    {
        x0::ui_msg(id, text, secs);
    }
    bool part(const char *tag, std::string &out) override
    {
        return x0::rpart(tag, out);
    }
    int peer_state() override
    {
        return static_cast<int>(x0::peer().state);
    }
    int peer_sessions() override
    {
        return x0::peer().sessions;
    }
    bool peer_loopback() override
    {
        return x0::peer().loopback;
    }
    int nviews() override
    {
        return x0::hub() ? x0::views() : 1;
    }
    bool part_v(int v, const char *tag, std::string &out) override
    {
        return x0::rpart(tag, out, v);
    }
    int peer_state_v(int v) override
    {
        return static_cast<int>(x0::peer(v).state);
    }
    int peer_sessions_v(int v) override
    {
        return x0::peer(v).sessions;
    }
    bool peer_loopback_v(int v) override
    {
        return x0::peer(v).loopback;
    }
    int view_pid(int v) override
    {
        return x0::view_pid(v);
    }
    bool view_pos(int v, V3 &out) override
    {
        const x0::Snap &s = v == 0 ? x0::remote() : x0::remote(v);
        if (!s.ok || !s.has_pos)
            return false;
        out = {s.x, s.y, s.z};
        return true;
    }
    bool world_held() override
    {
        return m01::quest_graph_held();
    }
    bool look_ok() override
    {
        return true;
    }
    std::string look_put(const std::string &text) override
    {
        return x0::look_put(text);
    }

    bool read(const std::string &name, std::string &out) override
    {
        return x0::read_text(x0::bridge_file(W(name)), out);
    }
    bool write(const std::string &name, const std::string &text) override
    {
        return x0::write_text(x0::bridge_file(W(name)), text, true);
    }
    bool append(const std::string &name, const std::string &text) override
    {
        return x0::append_text(x0::bridge_file(W(name)), text);
    }
    bool exists(const std::string &name) override
    {
        return x0::file_exists(x0::bridge_file(W(name)));
    }
    bool remove(const std::string &name) override
    {
        return x0::remove_file(x0::bridge_file(W(name)));
    }
    bool rename(const std::string &from, const std::string &to) override
    {
        return MoveFileExW(x0::bridge_file(W(from)).c_str(), x0::bridge_file(W(to)).c_str(), MOVEFILE_COPY_ALLOWED) !=
               0;
    }
    bool data(const char *name, std::string &out) override
    {
        if (x0::data(name, out))
            return true;
        return x0::read_text(x0::bridge_file(W(name)), out);
    }
    int64_t unix_time() override
    {
        return static_cast<int64_t>(std::time(nullptr));
    }
    int rnd(int lo, int hi) override
    {
        return std::uniform_int_distribution<int>(lo, hi)(rng);
    }
    std::optional<double> game_secs() override
    {
        x0::Ref tm = x0::first_of(L"TimeManager");
        double v = 0;
        if (!tm || !x0::prop<double>(tm, "GameTimeSeconds", v))
            return std::nullopt;
        return v;
    }
    std::string campaign_slot() override
    {
        int slot = x0::save_store_campaign_slot();
        if (slot < 0)
            return {};
        return std::string(x0::save_store() == x0::SaveStore::coop ? "coop:" : "normal:") + std::to_string(slot);
    }

    Id pawn() override
    {
        x0::Ref p = x0::first_of(L"BP_Stalker2Character_C");
        return p ? p.address() : 0;
    }
    Id pawn_pc() override
    {
        Id a = pawn();
        if (a)
            return a;
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref p;
        if (pc && x0::prop<x0::Ref>(pc, "Pawn", p) && p)
            return p.address();
        return 0;
    }
    bool pos(Id a, V3 &out) override
    {
        x0::Vec3 v;
        x0::Ref r = R(a);
        if (!r || !x0::call_v(r, L"K2_GetActorLocation", v))
            return false;
        out = {v.x, v.y, v.z};
        return true;
    }
    Id interacted(Id pw) override
    {
        x0::Ref r = R(pw);
        if (!r)
            return 0;
        x0::Ref o = x0::call_o(r, L"GetInteractedActor");
        return o ? o.address() : 0;
    }
    int count(Id obj, const std::string &sid) override
    {
        x0::Ref o = R(obj), med = mediator();
        if (!o || !med)
            return 0;
        x0::Call c(med, L"GetItemsCountInInventory");
        c.o(L"Obj", o).s(L"ItemName", W(sid));
        if (!c.run())
            return 0;
        return static_cast<int>(c.ri());
    }
    bool give(const std::string &sid, int n, std::string &err) override
    {
        x0::Ref rk = x0::first_of(L"CustomConsoleManagerRK");
        if (!rk)
        {
            err = "no_rk_mgr";
            return false;
        }
        x0::Call c(rk, L"XCreateItemInInventoryByID");
        c.s(L"PrototypeID", W(sid)).i(L"ObjUID", 0).i(L"Count", n).f(L"Durability", 1.0f);
        if (!c.run())
        {
            err = "create_item_failed";
            return false;
        }
        return true;
    }
    bool aa_present() override
    {
        return x0::first_of(L"CustomConsoleManagerAA").valid();
    }
    int aa(const char *fn, const std::string &sid, std::string &err) override
    {
        x0::Ref aa = x0::first_of(L"CustomConsoleManagerAA");
        if (!aa)
            return mgr_missing;
        x0::Call c(aa, W(fn).c_str());
        c.s(L"SID", W(sid));
        if (!c.run())
        {
            err = std::string(fn) + "_failed";
            return call_failed;
        }
        return call_ok;
    }
    int dk(const char *fn, const std::string &a, const std::string *b, int win, std::string &err) override
    {
        x0::Ref dk = x0::first_of(L"CustomConsoleManagerDK");
        if (!dk)
            return mgr_missing;
        std::wstring f = W(fn);
        x0::Call c(dk, f.c_str());
        if (b)
            c.s(L"QSID", W(a)).s(L"SSID", W(*b));
        else
            c.s(L"SID", W(a));
        if (win >= 0)
            c.b(L"bWin", win == 1);
        if (!c.run())
        {
            err = std::string(fn) + "_failed";
            return call_failed;
        }
        return call_ok;
    }
    int rk_bool(const std::string &var, bool v, std::string &err) override
    {
        x0::Ref rk = x0::first_of(L"CustomConsoleManagerRK");
        if (!rk)
            return mgr_missing;
        x0::Call c(rk, L"XSetGlobalBool");
        c.s(L"SID", W(var)).b(L"InValue", v);
        if (!c.run())
        {
            err = "set_global_bool_failed";
            return call_failed;
        }
        return call_ok;
    }
    bool load_last_save(std::string &err) override
    {
        x0::Ref mp = x0::first_of(L"CustomConsoleManagerMP");
        if (!mp)
        {
            err = "no_mp_mgr";
            return false;
        }
        s2m_ls_before_load();
        if (!x0::call0(mp, L"XLoadLastSave"))
        {
            err = "load_last_save_failed";
            return false;
        }
        return true;
    }
    bool journal(int out[4]) override
    {
        x0::Ref med = mediator();
        if (!med)
            return false;
        const wchar_t *fns[4] = {L"GetActiveMainQuests", L"GetActiveSecondaryQuests", L"GetFinishedQuests",
                                 L"GetFailedQuests"};
        for (int i = 0; i < 4; ++i)
        {
            x0::Call c(med, fns[i]);
            if (!c.run())
                return false;
            out[i] = static_cast<int>(c.rarr().size());
        }
        return true;
    }
    bool inv_counts(Id pw, std::map<std::string, int> &out) override
    {
        out.clear();
        if (!pw || pw != pawn())
            return false;
        s2m_items::Counts raw;
        if (!s2m_items::natPawnCounts(raw))
            return false;
        std::string ws;
        if (!s2n_join_api_worn_extra(pw, &ws))
            return false;
        for (const auto &kv : s2m_worn::parse(ws))
            raw[kv.second] += 1;
        for (const auto &kv : raw)
            if (kv.second > 0)
                out[kv.first] = static_cast<int>(std::min<long long>(kv.second, INT_MAX));
        return true;
    }
    bool nat_rm(Id pw, const std::string &sid, int n, int &done) override
    {
        return pw != 0 && s2x_isn_remove_in_pawn(pw, &sid, n, &done);
    }
    int share_held(const std::string &sid, int have) override
    {
        return static_cast<int>(std::min<long long>(s2m_items::qshareHeld(sid, have), INT_MAX));
    }
    bool nat_quest_sids(Id pw, std::vector<std::string> &out) override
    {
        return pw != 0 && s2x_isn_pawn_quest_sids(pw, &out);
    }
    Inv inv_snap(Id pw) override
    {
        Inv r;
        x0::Ref p = R(pw);
        if (!p)
            return r;
        std::map<std::string, int> raw;
        if (inv_counts(pw, raw))
        {
            for (auto &s : s2m_save::lootSids())
            {
                auto it = raw.find(s);
                if (it != raw.end() && it->second > 0)
                    r.items[s] = it->second;
            }
        }
        else
        {
            for (auto &s : s2m_save::lootSids())
            {
                int n = count(pw, s);
                if (n > 0)
                    r.items[s] = n;
            }
        }
        r.money = money(pw);
        return r;
    }
    double money(Id pw) override
    {
        x0::Ref p = R(pw);
        if (!p)
            return 0;
        x0::Call c(p, L"GetMoney");
        if (!c.run())
            return 0;
        return c.rf();
    }
    bool add_money(Id pw, int64_t d) override
    {
        x0::Ref p = R(pw);
        if (!p)
            return false;
        x0::Call c(p, L"ModifyMoney");
        c.i(L"Delta", d);
        return c.run();
    }

    bool qi_npcadd(const std::string &sid) override
    {
        return hooks().qi_npcadd && hooks().qi_npcadd(sid);
    }
    bool quest_muted(const std::string &q) override
    {
        return s2m_solo_quest_muted(q.c_str());
    }
    bool vault_restore_busy() override
    {
        return s2m_vault::restore_suppress_active();
    }
    int nola_pak_schema() override
    {
        return x0::in::nola_pak_schema();
    }
    std::optional<std::string> qr_npc(const std::string &sid) override
    {
        if (!hooks().qr_npc || !hooks().nat_guid_listed)
            return std::nullopt;
        return hooks().qr_npc(sid);
    }
    bool nat_guid_listed(const std::string &guid) override
    {
        return hooks().nat_guid_listed && hooks().nat_guid_listed(guid);
    }

    bool inv_open() override
    {
        for (const x0::Ref &w : x0::all_of(L"InventoryNew", 0.5))
        {
            if (!w || x0::obj_name(w).rfind("Default__", 0) == 0)
                continue;
            if (x0::call_b(w, L"IsVisible", false))
                return true;
        }
        return false;
    }
    Id hovered() override
    {
        for (const x0::Ref &w : x0::all_of(L"InventoryNew", 0.5))
        {
            if (!w || x0::obj_name(w).rfind("Default__", 0) == 0 || !x0::call_b(w, L"IsVisible", false))
                continue;
            x0::Ref h;
            if (x0::prop<x0::Ref>(w, "HoveredItem", h) && h)
                return h.address();
        }
        return 0;
    }
    bool inv_call(const char *fn, std::string &err) override
    {
        x0::Ref target;
        for (const x0::Ref &w : x0::all_of(L"InventoryNew", 0.5))
        {
            if (!w || x0::obj_name(w).rfind("Default__", 0) == 0)
                continue;
            if (!target)
                target = w;
            if (x0::call_b(w, L"IsVisible", false))
            {
                target = w;
                break;
            }
        }
        if (!target)
        {
            err = "no_inv_widget";
            return false;
        }
        if (!x0::call0(target, W(fn).c_str()))
        {
            err = std::string(fn) + "_failed";
            return false;
        }
        return true;
    }
    bool key_d() override
    {
        return x0::key_down('D');
    }
    std::string bind_d() override
    {
        int id = x0::key(x0::Mod::quest, 'D', [] { key_d_pressed(); });
        return id >= 0 ? std::string("ok") : std::string("key_bind_failed");
    }

    bool lead_mine() override
    {
        return s2m_lock::lead_mine();
    }
    bool lead_dlg() override
    {
        return s2m_lock::lead_dlg();
    }
    bool host_dlg_open() override
    {
        return s2m_lock::host_dlg_open();
    }
    bool in_scene() override
    {
        return s2m_lock::in_scene();
    }
    bool busy(std::string &why) override
    {
        BusyIn in;
        in.lead_dlg = s2m_lock::lead_dlg();
        in.host_dlg = s2m_lock::host_dlg_open();
        in.cine = x0::is_host() ? s2m_travel_cine_on() : s2m_travel_remote_cine();
        in.pc_cine = nola::x0_util::pc_cinematic_locked(x0::first_of(L"PC"));
        for (const x0::Ref &w : x0::all_of(L"W_DialogueView_C", 2))
            in.views.emplace_back(x0::call_b(w, L"IsInViewport", false), x0::call_b(w, L"IsVisible", false));
        return busy_of(in, why);
    }
    bool trig_deny(const std::string &sid, const std::string &seq) override
    {
        return s2m_lock::trig_deny(sid, seq);
    }
    void trig_entered(const std::string &sid, double x, double y, double z) override
    {
        s2m_lock::trig_entered(sid, x, y, z);
    }
    void mq_seen(const std::string &sid) override
    {
        s2m_lock::mq_seen(sid);
        s2m_travel_mq_seen(sid);
    }
    bool mq_sid(const std::string &sid) override
    {
        return s2m_lock::mq_sid(sid);
    }
    void cj_cause(const std::string &sid) override
    {
        s2m_travel_cj_on_remote_cause(sid);
    }
    void cj_before(const std::string &sid) override
    {
        s2m_travel_cj_before_start(sid);
    }
    s2m_pop::QGuard qg_;
    void reset_qg() override
    {
        qg_ = s2m_pop::QGuard();
    }
    DeadRes qg_dead(Id pw, bool rebase) override
    {
        s2m_pop::QSense s;
        x0::Ref p = R(pw);
        s.pawn = pw;
        s.alive = x0::call_b(p, L"IsAlive", true);
        {
            x0::Call c(p, L"GetHP");
            if (c.run())
            {
                s.hasHp = true;
                s.hp = c.rf();
            }
        }
        s.ndDead = x0::iface().nd_dead && x0::iface().nd_dead();
        s.lifeDown = x0::iface().local_downed && x0::iface().local_downed();
        s.godHeld =
            s2m_damage_god_held() || (x0::port(x0::Mod::travel) && s2m_travel_god_held()) || s2m_session_em_god();
        s2m_pop::QRes q = s2m_pop::qgDead(qg_, s, rebase);
        return DeadRes{q.skip, q.dropPending, q.rebase};
    }
    void qf_arm(const char *why) override
    {
        s2m_pop::qfArm(why);
    }
    bool n7_idle() override
    {
        return s2m_save::n7Idle();
    }
    bool n7_follow() override
    {
        s2m_save::n7Follow();
        // The follow can be accepted and still leave the save layer reporting idle: a host save reload
        // resets the stage before the engine deserializes, so lshold holding/splicing is the only signal
        // that the reload actually started. Deferred follows (busy/cooldown) arm nothing.
        return !s2m_save::n7Idle() || s2m_lshold_busy();
    }
    bool lshold_busy() override
    {
        return s2m_lshold_busy();
    }
    bool n7_rw(const std::string &quest) override
    {
        return s2m_save::n7Rw(quest);
    }
    std::string n7_b() override
    {
        return s2m_save::n7B();
    }
    bool ql_settled() override
    {
        return s2m_save::qlSettled();
    }
    bool join_pending() override
    {
        return s2m_save::joinPending();
    }
    void cp_flush(const char *why) override
    {
        if (hooks().cp_flush)
            hooks().cp_flush(why);
    }
    void campaign_rotated() override
    {
        if (hooks().campaign_rotated)
            hooks().campaign_rotated();
    }
    s2m_save::QState &sq() override
    {
        return s2m_save::qs();
    }
    s2m_save::Counts &applied() override
    {
        return s2m_save::applied();
    }
    int client_loaded_kh() override
    {
        return s2m_vault::client_loaded_kh();
    }
    uint64_t client_loaded_gen() override
    {
        return s2m_vault::client_loaded_gen();
    }
    bool hot_client_resume() override
    {
        const x0::hot::HotSessionHandoff &h = x0::hot::handoff::take();
        return h.active && h.role == "client";
    }
    int qb_force(const std::string &node, const std::string &q, const std::string &pin, bool fin,
                 std::string &err) override
    {
        return s2m_qbranch::force(node, q, pin, fin, err);
    }
    bool dlg_has(const std::string &phrase) override
    {
        return s2m_qbranch::has(phrase);
    }
    bool dlg_pick(const std::string &phrase, std::string &err) override
    {
        return s2m_qbranch::pick(phrase, err);
    }
    void post_dlg_pick(const std::string &, std::function<void()> fn) override
    {
        x0::post(std::move(fn));
    }
    void trig_hold_set(const std::set<std::string> &guids) override
    {
        s2m_qbranch::trig_hold_set(guids);
    }
    int trig_enter(const std::string &guid, int mode, std::string &info) override
    {
        Id p = pawn_pc();
        int r = s2m_qbranch::trig_enter(guid, p, info, mode);
        Id q = pawn();
        if (r == kTrigWrongUnit && q && q != p)
            r = s2m_qbranch::trig_enter(guid, q, info, mode);
        return r;
    }
};
} // namespace
} // namespace s2m_quest

X0_MODULE(quest)
{
    static s2m_quest::ProdEnv env;
    s2m_quest::bind(&env);
    x0::on_role(x0::Mod::quest, [](const std::string &, const std::string &) { s2m_quest::role_changed(); });
    auto &sb = s2m_quest::scene_bridge();
    sb.scene_take = &s2m_solo_scene_take;
    sb.in_vendor = &s2m_lock::in_vendor;
    sb.dlg_active = &s2m_qbranch::dlg_active;
    sb.has_shown_answers = &s2m_qbranch::has_shown_answers;
    sb.skip_dialog_line = &s2m_qbranch::skip_dialog_line;
    sb.scene_start_at = &s2m_solo_scene_start_at;
    sb.scene_node = &s2m_solo_scene_node;
    s2m_quest::set_io_urgent(&x0::io_urgent);
    s2m_quest::set_allow_radio(&s2m_solo_allow_radio);
    x0::iface().is_quest_item = [](std::string_view sid) { return s2m_quest::is_quest_item(sid); };
    x0::every(
        x0::Mod::quest, "questRb", x0::Rate::t250,
        [] {
            X0_ASSERT_GAME_THREAD_AT("quest.rb");
            s2m_quest::tick100_rb();
        },
        x0::ord::t100_rbTick);
    x0::every(x0::Mod::quest, "questTrig", x0::Rate::t100, [] { s2m_quest::tick100_trig(); }, x0::ord::t100_trigTick);
    x0::every(x0::Mod::quest, "questQp", x0::Rate::t100, [] { s2m_quest::tick100_qp(); }, x0::ord::t100_qpTick);
    x0::every(x0::Mod::quest, "questQi", x0::Rate::t100, [] { s2m_quest::tick100_qi(); }, x0::ord::t100_qiTick);
    x0::every(x0::Mod::quest, "questQb", x0::Rate::t250, [] { s2m_quest::tick100_qb(); });
    x0::every(x0::Mod::quest, "lockbehind", x0::Rate::t250, [] { s2m_lockbehind_tick(); });
    x0::every(x0::Mod::quest, "quest1000", x0::Rate::t1000, [] {
        X0_ASSERT_GAME_THREAD_AT("quest.t1000");
        s2m_quest::tick1000();
    });
    S2FR(x0::fr::track("QB"));
    x0::own_tag(x0::Mod::quest, "QN", [] { return s2m_quest::out_qn(); });
    x0::own_tag(x0::Mod::quest, "QNC", [] { return s2m_quest::out_qnc(); });
    x0::own_tag(x0::Mod::quest, "W", [] { return s2m_quest::out_w(); });
    x0::own_tag(x0::Mod::quest, "J", [] { return s2m_quest::out_j(); });
    x0::own_tag(x0::Mod::quest, "QD", [] { return s2m_quest::out_qd(); });
    x0::own_tag(x0::Mod::quest, "QH", [] { return s2m_quest::out_qh(); });
    x0::own_tag(x0::Mod::quest, "S", [] { return s2m_quest::out_s(); });
    x0::own_tag_hub(x0::Mod::quest, "QD", [](int v) { return s2m_quest::out_qd_v(v); });
    x0::own_tag_hub(x0::Mod::quest, "S", [](int v) { return s2m_quest::out_s_v(v); });
    x0::own_tag(x0::Mod::quest, "B", [] { return s2m_quest::out_b(); });
    x0::own_tag(x0::Mod::quest, "QI", [] { return s2m_quest::out_qi(); });
    x0::own_tag(x0::Mod::quest, "QF", [] { return s2m_quest::out_qf(); });
    x0::own_tag(x0::Mod::quest, "QB", [] { return s2m_quest::out_qb(); });
    x0::on_tag(x0::Mod::quest, "QB", [](std::string_view val, const x0::Snap &) {
        const x0::Peer &p = x0::peer();
        if (!val.empty() && p.state == x0::Peer::up && p.live && !p.loopback)
            s2m_quest::qbOnRx(val);
    });
    x0::own_tag(x0::Mod::quest, "EV", [] { return s2m_quest::out_ev(); });
    x0::own_tag_hub(x0::Mod::quest, "EV", [](int v) { return s2m_quest::out_ev_v(v); });
    x0::own_tag(x0::Mod::quest, "EA", [] { return s2m_quest::out_ea(); });
    x0::on_view_session(x0::Mod::quest, [](int v, const x0::Peer &) { s2m_quest::on_view_join(v); });
    x0::cmd(x0::Mod::quest, "s2q", [](const std::vector<std::string> &args) {
        std::string line;
        for (auto &a : args)
        {
            if (!line.empty())
                line += ' ';
            line += a;
        }
        s2m_quest::console(line);
        return std::string("ok");
    });
    x0::status(x0::Mod::quest, [] { return s2m_quest::status(); });
}
