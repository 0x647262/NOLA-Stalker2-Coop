#include "nola_seh.h"
#include "s2n_nat_internal.h"
#include "s2n_wpn_logic.h"

namespace s2nat_impl
{
int g_wsOn = 0;
int g_wsInit = 0;
const char *g_wsState = "not_init";
uint8_t *g_wsBase = nullptr;
WsInternFn g_wsIntern = nullptr;
WsEquipFn g_wsEquip = nullptr;
WsRecFn g_wsRec = nullptr;
int g_wsHRead = 0, g_wsHChg = 0, g_wsHSent = 0, g_wsHBad = 0;
int g_wsRx = 0, g_wsTry = 0, g_wsMade = 0, g_wsMadeFail = 0, g_wsOk = 0, g_wsFail = 0, g_wsSkip = 0, g_wsOff = 0,
    g_wsGive = 0;
double g_wsLogAt = -100;
constexpr double kWsGiveFor = 60.0;
constexpr int kWsMaxFail = 3;

std::unordered_map<int32_t, WsHost> g_wsHost;
std::unordered_map<int32_t, WsCli> g_wsCli;
int g_wsArmOn = 1;
int g_wsNativeDead = 0;
int g_wsArmN = 0, g_wsArmOk = 0, g_wsArmNoGate = 0, g_wsArmStale = 0, g_wsArmNoFlag = 0, g_wsArmHid = 0,
    g_wsArmNoAi = 0, g_wsArmLines = 0;
std::unordered_map<int32_t, double> g_wsArmAt;

namespace
{
// Per-uid weapon-sync state that the shared WsCli record does not carry.
struct WsAux
{
    void *body = nullptr; // identity only, never dereferenced
    double first = 0;     // when this body was first seen by the sync
    double seen = 0;
    double stageAt = 0, retryAt = 0;
    double askAt = -100; // last time the confirm driver re-entered for a stale created item
    int eq = -1;         // slot of the last equip request
    bool staged = false; // item created, equip still to run
    bool diag = false, heldLog = false;
    std::string madeSid; // SID the created item was made for
    // Empty-hand watch (see s2nwpn::hold_step).
    std::string holdSid;
    double holdSince = -1, holdSeen = -100, holdChk = -100, unarmedAt = -100;
    int holdStage = 0; // 0 none, 1 item added again, 2 set unarmed
    bool readdLog = false, unarmedLog = false;
    const char *why = "-"; // why the last step did not equip
};
std::unordered_map<int32_t, WsAux> g_wsAux;
struct ArmSeen
{
    void *body = nullptr;
    double first = 0;
};
std::unordered_map<int32_t, ArmSeen> g_wsArmSeen;
int g_wsDiagLines = 0, g_wsHoldLines = 0, g_wsRecheckLines = 0;
} // namespace

auto ws_mem(const uint8_t *p, const uint8_t *b, size_t n) -> bool
{
    __try
    {
        return std::memcmp(p, b, n) == 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto ws_ready() -> bool
{
    if (g_wsInit)
        return g_wsInit > 0;
    static const uint8_t kIn[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                                  0x48, 0x81, 0xEC, 0xD8, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x05, 0xC2, 0xE9};
    static const uint8_t kEq[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                                  0x48, 0x83, 0xEC, 0x48, 0x4C, 0x89, 0xC6, 0x89, 0xD3, 0x49, 0x89};
    static const uint8_t kRc[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x89, 0xD6, 0x8B, 0x05};
    auto *base = reinterpret_cast<uint8_t *>(base_module());
    if (!base || !ws_mem(base + 0x25db0e4, kIn, sizeof kIn) || !ws_mem(base + 0x3740bb1, kEq, sizeof kEq) ||
        !ws_mem(base + 0x25f9944, kRc, sizeof kRc))
    {
        g_wsInit = -1;
        g_wsState = "sig_mismatch";
        logl(x0::LogLevel::Warn, "wpn.sid_init ok=0 why=sig_mismatch");
        return false;
    }
    g_wsBase = base;
    g_wsIntern = reinterpret_cast<WsInternFn>(base + 0x25db0e4);
    g_wsEquip = reinterpret_cast<WsEquipFn>(base + 0x3740bb1);
    g_wsRec = reinterpret_cast<WsRecFn>(base + 0x25f9944);
    g_wsInit = 1;
    g_wsState = "on";
    logl("wpn.sid_init ok=1 intern_rva=0x25db0e4 equip_rva=0x3740bb1 rec_rva=0x25f9944");
    return true;
}
auto ws_ch(wchar_t c) -> bool
{
    return s2n::equip_raw::sid_char_ok(c);
}
auto ws_sid_ok(const std::string &s) -> bool
{
    if (s.empty() || s.size() > 95)
        return false;
    for (char c : s)
        if (!ws_ch((wchar_t)(unsigned char)c))
            return false;
    return true;
}
auto ws_hand_raw(const uint8_t *a, char *out, int cap) -> int
{
    return s2n::equip_raw::pawn_hand_sid_ascii_seh(reinterpret_cast<uintptr_t>(g_wsBase + s2n::off::kGlobStrTab),
                                                   g_wsRec, reinterpret_cast<uintptr_t>(a), out, cap, true);
}
auto ws_core_raw(const uint8_t *a) -> uint8_t *
{
    return reinterpret_cast<uint8_t *>(s2n::equip_raw::pawn_core_with_equip_seh(reinterpret_cast<uintptr_t>(a)));
}
auto ws_equip_raw0(uint8_t *core, uint32_t type, const wchar_t *s) -> int
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        uint32_t id = g_wsIntern(g_wsBase + s2n::off::kGlobStrTab, s, 1);
        if ((int32_t)id <= 0)
            return -2;
        uint8_t r = g_wsEquip(core, type, &id);
        return r ? 1 : 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return -1;
    }
}
auto ws_equip_raw(uint8_t *core, uint32_t type, const wchar_t *s) -> int
{
    ++t_wpnOurs;
    int r = ws_equip_raw0(core, type, s);
    --t_wpnOurs;
    InterlockedIncrement(&g_wpOurs);
    return r;
}
auto ws_hand(UObject *a, std::string &out) -> int
{
    out.clear();
    if (!a || !ws_ready())
        return -1;
    char b[96];
    int n = ws_hand_raw(reinterpret_cast<const uint8_t *>(a), b, (int)sizeof b);
    if (n > 0)
        out = b;
    return n;
}
auto ws_create(int32_t luid, const std::string &sid) -> bool
{
    UObject *m = single(g_rk, STR("CustomConsoleManagerRK"));
    if (!m || !luid)
        return false;
    Call c(m, STR("XCreateItemInInventoryByID"));
    c.str(STR("PrototypeID"), u2w(sid)).i(STR("ObjUID"), luid).i(STR("Count"), 1).fl(STR("Durability"), 1.f);
    return c.run();
}
// Wanted-item count in the copy's inventory, -1 when the engine call fails.
auto ws_item_count(UObject *a, const std::string &sid) -> int
{
    UObject *m = mediator();
    if (!m || !a || sid.empty())
        return -1;
    Call c(m, STR("GetItemsCountInInventory"));
    c.ob(STR("Obj"), a).str(STR("ItemName"), u2w(sid));
    return c.run() ? (int)c.ri() : -1;
}
auto ws_log(double now) -> void
{
    if (now - g_wsLogAt < 10)
        return;
    g_wsLogAt = now;
    for (auto it = g_wsHost.begin(); it != g_wsHost.end();)
        it = now - it->second.seen > 60 ? g_wsHost.erase(it) : std::next(it);
    for (auto it = g_wsCli.begin(); it != g_wsCli.end();)
        it = now - it->second.seen > 120 ? g_wsCli.erase(it) : std::next(it);
    bool any = g_wsHRead || g_wsHSent || g_wsHBad || g_wsRx || g_wsTry || g_wsSkip || g_wsOff || g_wsFail || g_wsOk;
    if (C.natlog && any)
    {
        char b[520];
        snprintf(b, sizeof b,
                 "wpn.sid10 on=%d state=%s h_read=%d h_chg=%d h_sent=%d h_bad=%d h_npcs=%d c_rx=%d c_try=%d c_made=%d "
                 "c_made_fail=%d c_ok=%d c_fail=%d c_skip=%d c_off=%d c_give=%d c_copies=%d nat_dead=%d",
                 g_wsOn, g_wsState, g_wsHRead, g_wsHChg, g_wsHSent, g_wsHBad, (int)g_wsHost.size(), g_wsRx, g_wsTry,
                 g_wsMade, g_wsMadeFail, g_wsOk, g_wsFail, g_wsSkip, g_wsOff, g_wsGive, (int)g_wsCli.size(),
                 g_wsNativeDead);
        logl(b);
    }
    for (auto it = g_wsArmAt.begin(); it != g_wsArmAt.end();)
        it = now - it->second > 120 ? g_wsArmAt.erase(it) : std::next(it);
    for (auto it = g_wsArmSeen.begin(); it != g_wsArmSeen.end();)
        it = now - it->second.first > 120 && !g_wsArmAt.contains(it->first) ? g_wsArmSeen.erase(it) : std::next(it);
    for (auto it = g_wsAux.begin(); it != g_wsAux.end();)
        it = now - it->second.seen > 120 ? g_wsAux.erase(it) : std::next(it);
    if (C.natlog && g_wsArmN)
    {
        char b[400];
        snprintf(b, sizeof b, "wpn.arm10 on=%d checked=%d ok=%d no_gate=%d stale_mesh=%d no_flag=%d hidden=%d no_ai=%d",
                 g_wsArmOn, g_wsArmN, g_wsArmOk, g_wsArmNoGate, g_wsArmStale, g_wsArmNoFlag, g_wsArmHid, g_wsArmNoAi);
        logl(b);
    }
    g_wsHRead = g_wsHChg = g_wsHSent = g_wsHBad = 0;
    g_wsRx = g_wsTry = g_wsMade = g_wsMadeFail = g_wsOk = g_wsFail = g_wsSkip = g_wsOff = g_wsGive = 0;
    g_wsArmN = g_wsArmOk = g_wsArmNoGate = g_wsArmStale = g_wsArmNoFlag = g_wsArmHid = g_wsArmNoAi = g_wsArmLines = 0;
}
auto ws_arm_raw(const uint8_t *a, const uint8_t *ai, int wd, int os, WsArmRaw *r) -> bool
{
    __try
    {
        const uint8_t *core = *reinterpret_cast<const uint8_t *const *>(a + s2n::off::kObjData);
        if (reinterpret_cast<uintptr_t>(core) >= s2n::off::kMinValidPtr)
        {
            const uint8_t *eq = *reinterpret_cast<const uint8_t *const *>(core + s2n::off::kObjEquip);
            if (reinterpret_cast<uintptr_t>(eq) >= s2n::off::kMinValidPtr)
                r->eqt = eq[s2n::off::kEqType];
        }
        const uint8_t *hi = *reinterpret_cast<const uint8_t *const *>(a + s2n::off::kObjHandItem);
        if (reinterpret_cast<uintptr_t>(hi) >= s2n::off::kMinValidPtr)
        {
            r->comp = *reinterpret_cast<void *const *>(hi + 0xd0);
            r->cache = *reinterpret_cast<void *const *>(hi + 0xd8);
        }
        if (ai && wd >= 0)
        {
            r->has = ai[wd];
            r->wmesh = *reinterpret_cast<void *const *>(ai + wd + 0x10);
        }
        if (ai && os >= 0)
            r->osd = ai[os];
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto ws_arm(UObject *a, int32_t huid, int hostEq, double now) -> void
{
    if (!g_wsArmOn || !a || huid == 0 || hostEq < 1 || hostEq > 3)
        return;
    if (g_gtid == 0 || GetCurrentThreadId() != g_gtid)
        return;
    auto ci = g_wsCli.find(huid);
    // A body that was just taken has no hands mesh yet, so its first sighting
    // only starts the settle window; the probe runs after the equip attempt.
    ArmSeen &seen = g_wsArmSeen[huid];
    if (seen.body != static_cast<void *>(a))
    {
        seen.body = a;
        seen.first = now;
        return;
    }
    const bool pend = ci != g_wsCli.end() && ci->second.pend;
    const double eqAt = ci != g_wsCli.end() ? ci->second.at : -100.0;
    if (!s2nwpn::arm_due(true, pend, eqAt, seen.first, now))
        return;
    double &at = g_wsArmAt[huid];
    if (now - at < 3.0)
        return;
    at = now;
    ws_log(now);
    ++g_wsArmN;
    UObject *mesh = prop_obj(a, STR("Mesh"));
    UObject *ai = mesh ? anim_of(mesh) : nullptr;
    if (!ai)
    {
        ++g_wsArmNoAi;
        return;
    }
    WsArmRaw r;
    int wd = off_of(ai, STR("WeaponData"));
    int os = off_of(ai, STR("CurrentOwnerState"));
    if (!ws_arm_raw(reinterpret_cast<const uint8_t *>(a), reinterpret_cast<const uint8_t *>(ai), wd, os, &r))
    {
        ++g_wsArmNoAi;
        return;
    }
    UObject *gate = c_obj(a, STR("GetWeaponInHandsMeshComponent"));
    bool hid = false, vis = true;
    if (gate)
    {
        hid = prop_bool(gate, STR("bHiddenInGame"), false);
        vis = c_bool(gate, STR("IsVisible"), true);
    }
    const char *why = nullptr;
    if (!gate)
    {
        ++g_wsArmNoGate;
        why = "no_weapon_mesh";
        // A copy playing an unarmed contextual idle has no hands mesh component,
        // so an arm request can only be observed, never satisfied. Probe on the
        // idle's own timescale instead of every couple of seconds per uid.
        at = now + 9.0;
    }
    else if (r.wmesh != gate)
    {
        ++g_wsArmStale;
        why = "stale_anim_mesh";
    }
    else if (r.has != 1)
    {
        ++g_wsArmNoFlag;
        why = "anim_no_weapon";
    }
    else if (hid || !vis)
    {
        ++g_wsArmHid;
        why = "weapon_hidden";
    }
    else
        ++g_wsArmOk;
    if (!why || !C.natlog || g_wsArmLines >= 6)
        return;
    ++g_wsArmLines;
    std::string cur;
    ws_hand(a, cur);
    UObject *m = mont_cur(ai);
    char b[520];
    snprintf(b, sizeof b,
             "wpn.arm_issue uid=%d why=%s host_eq=%d local_eq=%d hand=%s want=%s comp=%p cache=%p gate=%p anim_mesh=%p "
             "anim_has=%d hidden=%d vis=%d owner_st=%d montage=%s",
             huid, why, hostEq, r.eqt, cur.empty() ? "-" : cur.c_str(),
             ci != g_wsCli.end() && !ci->second.want.empty() ? ci->second.want.c_str() : "-", r.comp, r.cache,
             (void *)gate, r.wmesh, r.has, (int)hid, (int)vis, r.osd, m ? lf_q(w2u(m->GetName())).c_str() : "-");
    logl(b);
}
auto ws_host_reenter(int32_t uid) -> void
{
    if (uid == 0)
        return;
    auto it = g_wsHost.find(uid);
    if (it != g_wsHost.end() && it->second.left < 4)
        it->second.left = 4;
}
auto wpn_host(UObject *o, int32_t uid, double now, std::string &mm) -> void
{
    if (!g_wsOn || !o || uid == 0)
        return;
    ws_log(now);
    std::string s;
    int n = ws_hand(o, s);
    if (n < 0)
    {
        ++g_wsHBad;
        return;
    }
    ++g_wsHRead;
    WsHost &h = g_wsHost[uid];
    h.seen = now;
    if (s != h.sid)
    {
        h.sid = s;
        h.left = 4;
        ++g_wsHChg;
    }
    if (h.left <= 0 && now - h.at >= 5)
        h.left = 1;
    if (h.left <= 0)
        return;
    --h.left;
    h.at = now;
    if (!mm.empty())
        mm += ";";
    mm += "w" + std::to_string(uid) + "," + (s.empty() ? std::string("-") : s);
    ++g_wsHSent;
}
auto wpn_rx(const std::string &e, double now) -> void
{
    size_t c = e.find(',');
    if (c == std::string::npos || c < 2)
        return;
    int32_t uid = (int32_t)std::strtol(e.c_str() + 1, nullptr, 10);
    if (uid == 0)
        return;
    std::string s = e.substr(c + 1);
    if (s == "-")
        s.clear();
    else if (!ws_sid_ok(s))
        return;
    WsCli &w = g_wsCli[uid];
    w.want = s;
    w.seen = now;
    ++g_wsRx;
}
// wpn_apply result: the native equip was issued.
constexpr int kEquipped = 1;
// wpn_apply result: the sequence owns this copy (item created or awaited, equip
// not issued yet), so the caller must not also write the main-hand slot.
constexpr int kStaged = 2;
// One step of the create -> equip -> confirm sequence for a copy. A copy gets
// its weapon item created first and the native equip runs on a later tick, so
// the item is registered when the equip asks for it; the pending equip is
// settled by whichever call next observes the hand.
auto wpn_step(UObject *a, int32_t luid, int32_t huid, int hostEq, double now) -> int
{
    if (!g_wsOn || !a || huid == 0)
        return 0;
    ws_log(now);
    auto it = g_wsCli.find(huid);
    if (it == g_wsCli.end())
        return 0;
    WsCli &w = it->second;
    WsAux &ax = g_wsAux[huid];
    ax.seen = now;
    w.seen = now;
    // The confirm driver re-enters with this slot, so a holster must show here.
    ax.eq = hostEq;
    // A holster or an empty SID drops the sync state but keeps the created
    // item: it stays in the inventory, and creating it again would stack a
    // second copy every time the host idle montage reads unarmed.
    if (hostEq == 0 || w.want.empty())
    {
        w.tried.clear();
        w.fails = 0;
        w.pend = false;
        w.gave = false;
        ax.staged = false;
        ax.holdStage = 0;
        ax.holdSince = -1;
        ax.why = "holster";
        return 0;
    }
    if (w.body != a)
    {
        w.body = a;
        w.tried.clear();
        w.fails = 0;
        w.pend = false;
        w.made = false;
        w.gave = false;
        w.at = -100;
        ax.staged = false;
    }
    if (w.tried != w.want)
    {
        w.tried = w.want;
        w.fails = 0;
        w.pend = false;
        w.gave = false;
        w.at = -100;
    }
    // The created item belongs to one SID; a changed SID needs its own item.
    if (w.made && ax.madeSid != w.want)
        w.made = false;
    if (hostEq < 1 || hostEq > 3)
    {
        ++g_wsSkip;
        ax.why = "bad_slot";
        return 0;
    }
    if (!ws_ready())
    {
        ax.why = "no_signature";
        return 0;
    }
    if (g_gtid == 0 || GetCurrentThreadId() != g_gtid)
    {
        ++g_wsOff;
        ax.why = "off_thread";
        return 0;
    }
    std::string cur;
    int n = ws_hand(a, cur);
    if (n < 0)
    {
        ++g_wsSkip;
        ax.why = "hand_unreadable";
        return 0;
    }
    const s2nwpn::Settle settled = s2nwpn::sync_settle(cur == w.want, w.pend, w.at, now);
    if (cur == w.want)
    {
        if (settled == s2nwpn::Settle::Ok)
            ++g_wsOk;
        w.pend = false;
        w.fails = 0;
        w.nativeFails = 0;
        ax.staged = false;
        ax.why = "holding";
        return 0;
    }
    if (settled == s2nwpn::Settle::Timeout)
    {
        w.pend = false;
        ++g_wsFail;
        ++w.fails;
    }
    // L3: on a churning NPC the copy body is re-taken every ~3 s, which is
    // shorter than the confirm window, so a pending native equip is never verified and
    // nothing else gets a chance to run. Client totals: c_try=25,
    // c_made=19, c_ok=3, and every npc.wpn_nofx was how=spawned with
    // copy_eq=0. XsEquip answers 1 for these pooled copies yet the main-hand
    // slot and the weapon mesh component stay empty; after two unconfirmed
    // equips stop trusting it and let ChangeMainHandWeapon own this uid.
    if (!w.pend && !w.nativeDead && cur != w.want && w.nativeFails >= 2 && now - w.at >= s2nwpn::kSyncCheck)
    {
        w.nativeDead = true;
        ++g_wsNativeDead;
        logl("wpn.native_dead uid=" + std::to_string(huid) + " want=" + w.want +
             " hand=" + (cur.empty() ? std::string("-") : cur) + " fails=" + std::to_string(w.nativeFails));
    }
    if (w.gave)
    {
        if (now - w.gaveAt < kWsGiveFor)
        {
            ax.why = "gave_up";
            return 0;
        }
        w.gave = false;
        w.fails = 0;
    }
    if (w.fails >= kWsMaxFail)
    {
        w.gave = true;
        w.gaveAt = now;
        ++g_wsGive;
        logl("wpn.sid_giveup uid=" + std::to_string(huid) + " wait_s=" + std::to_string((int)kWsGiveFor) + " want=" +
             w.want + " hand=" + (cur.empty() ? std::string("-") : cur) + " fails=" + std::to_string(w.fails));
        return 0;
    }
    if (w.pend || now - w.at < s2nwpn::kSyncGap)
    {
        ax.why = w.pend ? "equip_pending" : "attempt_gap";
        return 0;
    }
    if (w.nativeDead)
    {
        ++g_wsSkip;
        ax.why = "native_dead";
        return 0;
    }
    UObject *mesh = prop_obj(a, STR("Mesh"));
    if (!mesh || !prop_obj(mesh, STR("AnimScriptInstance")))
    {
        ++g_wsSkip;
        ax.why = "no_anim";
        return 0;
    }
    if (!alive_of(a) || c_bool(a, STR("IsChangingWeapon"), false))
    {
        ++g_wsSkip;
        ax.why = "changing_or_dead";
        return 0;
    }
    uint8_t *core = ws_core_raw(reinterpret_cast<const uint8_t *>(a));
    if (!core)
    {
        ++g_wsSkip;
        ax.why = "no_equip_core";
        return 0;
    }
    // A Nola_NpcCopy taken from the pool has no weapon item: create it on one
    // tick and equip on a later one, once the inventory has registered it.
    s2nwpn::IssueIn in;
    in.made = w.made;
    in.madeAt = w.madeAt;
    in.at = w.at;
    in.drawn = !cur.empty();
    in.now = now;
    if (s2nwpn::issue_needs_count(in))
        in.itemN = ws_item_count(a, w.want);
    switch (s2nwpn::sync_issue(in))
    {
    case s2nwpn::Issue::Gap:
        ax.why = "attempt_gap";
        return 0;
    case s2nwpn::Issue::WaitItem:
        ax.why = "wait_item";
        return kStaged;
    case s2nwpn::Issue::Create:
        ax.why = "created";
        w.made = true;
        w.madeAt = now;
        ax.madeSid = w.want;
        if (ws_create(luid, w.want))
            ++g_wsMade;
        else
            ++g_wsMadeFail;
        ax.staged = true;
        ax.stageAt = now;
        ax.retryAt = now + s2nwpn::kSyncSplit;
        return kStaged;
    case s2nwpn::Issue::KeepDrawn:
        ++g_wsSkip;
        ax.why = "keep_drawn";
        if (!ax.staged)
            ax.stageAt = now;
        ax.staged = true;
        ax.retryAt = now + s2nwpn::kStageRetry;
        if (!ax.heldLog && C.natlog && g_wsHoldLines < 40)
        {
            ax.heldLog = true;
            ++g_wsHoldLines;
            char b[300];
            snprintf(b, sizeof b, "wpn.equip_hold uid=%d want=%s hand=%s want_n=%d reason=item_unconfirmed", huid,
                     w.want.c_str(), cur.c_str(), in.itemN);
            logl(b);
        }
        return kStaged;
    case s2nwpn::Issue::Equip:
        break;
    }
    ax.staged = false;
    w.at = now;
    ++g_wsTry;
    std::wstring ws = u2w(w.want);
    int r = ws_equip_raw(core, (uint32_t)hostEq, ws.c_str());
    if (r == 0)
        r = ws_equip_raw(core, (uint32_t)hostEq, ws.c_str());
    if (r > 0)
        ++w.nativeFails;
    if (r <= 0)
    {
        ++g_wsFail;
        ++w.fails;
        ax.why = "equip_refused";
        return 0;
    }
    w.pend = true;
    ax.why = "equip_issued";
    return kEquipped;
}
auto wpn_apply(UObject *a, int32_t luid, int32_t huid, int hostEq, double now) -> int
{
    // A copy set unarmed by the empty-hand watch stays unarmed until the hold
    // lapses or the host draws a different weapon: no hand writer may undo it.
    if (g_wsOn && a && huid != 0 && hostEq >= 1 && hostEq <= 3)
    {
        auto ai = g_wsAux.find(huid);
        if (ai != g_wsAux.end() && ai->second.body == static_cast<void *>(a) &&
            s2nwpn::hold_unarmed_active(ai->second.holdStage, ai->second.unarmedAt, now))
        {
            ai->second.seen = now;
            return s2nwpn::kApplyHeld;
        }
    }
    const int r = wpn_step(a, luid, huid, hostEq, now);
    // The arm probe runs after the equip attempt: a body that has just been
    // taken has no hands mesh component yet and would always report none.
    ws_arm(a, huid, hostEq, now);
    return r;
}
// One diagnostic per copy body, about a second after the sync first saw it:
// whether the wanted item exists in the inventory, what the main hand holds,
// and whether the hands mesh component is there.
auto ws_diag(UObject *a, int32_t luid, int32_t huid, int how, WsCli &w, WsAux &ax, double now) -> void
{
    ax.diag = true;
    if (!C.natlog || g_wsDiagLines >= 80 || w.want.empty())
        return;
    ++g_wsDiagLines;
    std::string cur;
    ws_hand(a, cur);
    const int wantN = ws_item_count(a, w.want);
    const int handN = cur.empty() ? -1 : ws_item_count(a, cur);
    char b[460];
    // want_n and hand_n are inventory-count queries; the hand SID itself is read
    // from the item record in the hand slot. A drawn weapon reads hand=<sid>
    // with want_n=0 once the equip has moved it out of the counted items, so a
    // zero count next to a matching hand is a healthy copy. `why` is the reason
    // the last sync step did not issue an equip.
    snprintf(b, sizeof b,
             "wpn.spawn_diag uid=%d luid=%d how=%s age_s=%.1f want=%s hand=%s main_eq=%d want_n=%d hand_n=%d made=%d "
             "pend=%d hands_mesh=%d why=%s",
             huid, luid, s2n_cli::copy_how_name(how), now - ax.first, w.want.c_str(), cur.empty() ? "-" : cur.c_str(),
             c_u8(a, STR("GetMainHandEquipType"), -1), wantN, handN, w.made ? 1 : 0, w.pend ? 1 : 0,
             c_obj(a, STR("GetWeaponInHandsMeshComponent")) ? 1 : 0, ax.why);
    logl(b);
}
// Empty-hand watch of one copy the host shows armed (see s2nwpn::hold_step).
// Returns after acting so the caller's tick does not also step the sequence.
auto ws_hold_watch(UObject *a, int32_t luid, int32_t huid, WsCli &w, WsAux &ax, double now) -> void
{
    if (ax.holdSid != w.want)
    {
        ax.holdSid = w.want;
        ax.holdStage = 0;
        ax.holdSince = -1;
        ax.readdLog = ax.unarmedLog = false;
    }
    if (ax.holdStage == 2 && !s2nwpn::hold_unarmed_active(2, ax.unarmedAt, now))
    {
        ax.holdStage = 0;
        ax.holdSince = -1;
        w.fails = 0;
        w.gave = false;
        ax.readdLog = ax.unarmedLog = false;
    }
    const bool observed = now - ax.holdSeen <= 2.0;
    ax.holdSeen = now;
    if (ax.holdStage == 2)
        return;
    if (now - ax.holdChk < 0.5 || g_gtid == 0 || GetCurrentThreadId() != g_gtid || !ws_ready())
        return;
    ax.holdChk = now;
    std::string cur;
    ws_hand(a, cur);
    ax.holdSince = s2nwpn::hold_track(ax.holdSince, cur.empty(), observed, now);
    if (!cur.empty())
        ax.holdStage = 0;
    const s2nwpn::Hold act = s2nwpn::hold_step(ax.holdSince, ax.holdStage, now);
    if (act == s2nwpn::Hold::None)
        return;
    const bool readd = act == s2nwpn::Hold::Readd;
    if (readd)
    {
        ax.holdStage = 1;
        w.pend = false;
        w.fails = 0;
        w.gave = false;
        w.at = -100;
        w.made = true;
        w.madeAt = now;
        ax.madeSid = w.want;
        // An item already in the copy's inventory is equipped again as it is;
        // creating another one on every cycle would pile weapons up on a copy
        // that stays stuck.
        if (ws_item_count(a, w.want) <= 0)
        {
            if (ws_create(luid, w.want))
                ++g_wsMade;
            else
                ++g_wsMadeFail;
        }
        ax.staged = true;
        ax.stageAt = now;
        ax.retryAt = now + s2nwpn::kSyncSplit;
    }
    else
    {
        ax.holdStage = 2;
        ax.unarmedAt = now;
        w.pend = false;
        ax.staged = false;
        Call c(a, STR("ChangeMainHandWeapon"));
        c.i(STR("MainHandEquipment"), 0).fl(STR("HideWeaponTimeLimit"), 0.f).bl(STR("bShouldSkipAnimation"), true);
        c.run();
    }
    bool &logged = readd ? ax.readdLog : ax.unarmedLog;
    if (logged || !C.natlog || g_wsRecheckLines >= 40)
        return;
    logged = true;
    ++g_wsRecheckLines;
    char b[360];
    snprintf(b, sizeof b, "wpn.hold_recheck uid=%d luid=%d act=%s want=%s hand=- lack_s=%.1f fails=%d why=%s", huid,
             luid, readd ? "readd" : "unarmed", w.want.c_str(), now - ax.holdSince, w.fails, ax.why);
    logl(b);
}
// Per-tick driver for the copy's weapon sync: logs the spawn diagnostic, and
// re-enters the sequence while an equip is awaiting confirmation or the staged
// equip is waiting for its created item, so the pending equip settles into c_ok
// or c_fail without waiting for the slot gate to ask again. Returns 1 when it
// issued the native equip.
auto wpn_confirm(UObject *a, int32_t luid, int32_t huid, int how, double now) -> int
{
    if (!g_wsOn || !a || huid == 0)
        return 0;
    auto it = g_wsCli.find(huid);
    if (it == g_wsCli.end() || it->second.want.empty())
        return 0;
    WsCli &w = it->second;
    WsAux &ax = g_wsAux[huid];
    ax.seen = now;
    if (ax.body != static_cast<void *>(a))
    {
        ax.body = a;
        ax.first = now;
        ax.diag = false;
        ax.heldLog = false;
        ax.holdStage = 0;
        ax.holdSince = -1;
        ax.readdLog = ax.unarmedLog = false;
        ax.why = "-";
    }
    if (!ax.diag && now - ax.first >= 1.0 && g_gtid != 0 && GetCurrentThreadId() == g_gtid)
        ws_diag(a, luid, huid, how, w, ax, now);
    ws_hold_watch(a, luid, huid, w, ax, now);
    if (ax.holdStage == 2)
        return 0;
    if (ax.staged && now - ax.stageAt > s2nwpn::kStageMax)
        ax.staged = false;
    const bool staged = ax.staged && now >= ax.retryAt;
    const bool stale = s2nwpn::recreate_due(w.made, w.pend, w.madeAt, ax.askAt, now);
    if (!w.pend && !staged && !stale)
        return 0;
    if (ax.eq < 1 || ax.eq > 3)
        return 0;
    if (stale)
        ax.askAt = now;
    return wpn_step(a, luid, huid, ax.eq, now) == kEquipped ? 1 : 0;
}
// L3: (re)create the wanted item for the engine equip path (ChangeMainHandWeapon
// equips out of the copy's inventory, which a spawned copy does not have).
auto wpn_ensure_item(int32_t luid, int32_t huid, double now) -> bool
{
    if (!g_wsOn || !luid || !huid)
        return false;
    auto it = g_wsCli.find(huid);
    if (it == g_wsCli.end() || it->second.want.empty())
        return false;
    WsCli &w = it->second;
    if (w.made && now - w.madeAt < s2nwpn::kSyncRecreate)
        return true;
    w.made = true;
    w.madeAt = now;
    g_wsAux[huid].madeSid = w.want;
    if (ws_create(luid, w.want))
    {
        ++g_wsMade;
        return true;
    }
    ++g_wsMadeFail;
    return false;
}
// A spawned copy carries a weapon item the client created for it. UE5's
// death handler drops the equipped weapon as a real world item, which is how
// killed illusion Ward soldiers left pickable rifles the host never had.
// Holster the copy's hand slot (and forget the sync state so nothing
// re-equips it) before the kill: slot 0 has no weapon in the hands to drop.
auto wpn_strip_on_death(UObject *a, int32_t luid, int32_t huid, double now) -> bool
{
    if (!a || !huid)
        return false;
    auto it = g_wsCli.find(huid);
    // The caller filters the mutant and fresh direct-to-dead cases it can see;
    // the sync entry is the only proof this copy ever held a weapon the client
    // created. Without it a holster request can only be a failed native call.
    s2nwpn::StripGate gate;
    gate.spawned = true;
    gate.age = 1.0; // the caller already applied the fresh-copy window
    gate.equipped = it != g_wsCli.end() && (!it->second.want.empty() || it->second.body != nullptr || it->second.made);
    g_wsAux.erase(huid);
    if (!s2nwpn::strip_needed(gate))
    {
        if (it != g_wsCli.end())
            g_wsCli.erase(it);
        return false;
    }
    g_wsCli.erase(huid);
    bool ok = false;
    // ChangeMainHandWeapon is the engine writer, not the native equip path, so
    // the strip still works when the SID signatures failed to resolve.
    if (g_gtid == 0 || GetCurrentThreadId() == g_gtid)
    {
        Call c(a, STR("ChangeMainHandWeapon"));
        c.i(STR("MainHandEquipment"), 0).fl(STR("HideWeaponTimeLimit"), 0.f).bl(STR("bShouldSkipAnimation"), true);
        ok = c.run();
    }
    static int s_stripLog = 0;
    if (C.natlog && s_stripLog < 40)
    {
        ++s_stripLog;
        char b[160];
        snprintf(b, sizeof b, "npc.kill_wstrip uid=%d luid=%d ok=%d", huid, luid, ok ? 1 : 0);
        logl(b);
    }
    return ok;
}
} // namespace s2nat_impl
