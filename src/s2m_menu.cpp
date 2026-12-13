#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <polyhook2/Detour/x64Detour.hpp>
#include "s2x_hot.h"
#include "s2x_extern.h"

#include <Unreal/FMemory.hpp>
#include <Unreal/NameTypes.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectArray.hpp>
#include <Unreal/UObjectGlobals.hpp>

#include "s2m_csave.h"
#include "s2x_log_secret.h"
#include "s2m_loadscreen_logic.h"
#include "s2m_lockbehind_api.h"
#include "s2m_lshold_api.h"
#include "s2m_lshold_logic.h"
#include "s2m_menu_logic.h"
#include "s2m_session.h"
#include "s2m_steam_logic.h"
#include "s2m_text.h"
#include "s2m_title_logic.h"
#include "s2m_wpkg.h"
#include "s2n_join_api.h"
#include "s2r_net.h"
#include "s2r_steam.h"
#include "s2r_x0.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "nola_diag.h"
#include "nola_hash.h"
#include "nola_seh.h"
#include "nola_utf.h"

namespace s2r
{
void x0_set_hot_retry(bool on);
uint32_t x0_hot_epoch();
} // namespace s2r

using namespace RC;
using namespace RC::Unreal;

namespace
{
enum class MenuBtn : int
{
    Host = 1,
    Join = 2,
};

constexpr const char *menu_btn_name(MenuBtn b)
{
    return b == MenuBtn::Host ? "host" : "join";
}

using nola::lf_q;

uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

struct TArr
{
    uint8_t *d;
    int32_t n;
    int32_t m;
};

struct FStr
{
    wchar_t *d;
    int32_t n;
    int32_t m;
};

const uintptr_t kBuild = 0x33319a4;
const uintptr_t kWeakGet = 0x20afdf6;
const uintptr_t kSetName = 0x3331cf4;
const uint8_t kBuildSig[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48,
                             0x83, 0xec, 0x48, 0x0f, 0x29, 0x74, 0x24, 0x30, 0x48, 0x89, 0xd6, 0x48, 0x89};
const uint8_t kWeakSig[] = {0x8b, 0x51, 0x04, 0x85, 0xd2, 0x74, 0x4a, 0x8b, 0x09, 0x31, 0xc0, 0x85, 0xc9, 0x78, 0x41};
const uint8_t kNameSig[] = {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x81, 0x00, 0x03,
                            0x00, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x30, 0x48, 0x89, 0xce};
const size_t kBtnSize = 0x60;
const size_t kBtnSid = 0x28;
const size_t kBtnAct = 0x38;
const size_t kBtnShort = 0x40;
const size_t kBtnDef = 0x50;
const size_t kModelList = 0x30;
const size_t kWAction = 0x338;
const int kVtSlots = 91;
const int kExec = 89;

const uintptr_t kFlow = 0x346b32e;
const uintptr_t kFlowState = 0xb0f6590;
const uint8_t kFlowSig[] = {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0x88, 0x51,
                            0x68, 0xe8, 0x82, 0x00, 0x00, 0x00, 0x0f, 0xb6, 0x05};
const uint8_t kFlowMainMenu = 6;

const uintptr_t kRefresh = 0x33308e2;
const uint8_t kRefreshSig[] = {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x81, 0xe0,
                               0x02, 0x00, 0x00, 0x48, 0x85, 0xc0, 0x74, 0x4a};
const int kSelect = 158;
const uintptr_t kNewDefault = 0x3330a7a;

const size_t kImageBrush = 0x170;
const size_t kBrushImageSize = 0x34;

using BuildFn = void (*)(int64_t, int64_t);
using FlowFn = void (*)(int64_t, uint8_t);
using WeakGetFn = int64_t (*)(int64_t);
using SetNameFn = void (*)(int64_t, const FStr *);
using ExecFn = void (*)(int64_t);
using SelFn = void (*)(int64_t, int64_t);
using DefFn = int64_t (*)(int64_t);

x0::Flag F_menu("joinmenu");

x0::Flag F_exit("csexit");

x0::Flag F_refresh("csmenu");

uint64_t g_tramp = 0;
PLH::x64Detour *g_det = nullptr;
bool g_tried = false;
uint64_t g_flowTramp = 0;
PLH::x64Detour *g_flowDet = nullptr;
bool g_flowTried = false;
int g_exits = 0;
bool g_sigName = false;
bool g_sigRefresh = false;
int g_builds = 0;
int g_refreshes = 0;
csx::Store g_builtStore = csx::Store::normal;
bool g_builtSwitching = false;
int g_added = 0;
bool g_listLogged = false;

struct Act
{
    int64_t obj = 0;
    void *vt[kVtSlots + 1] = {};
    ExecFn base = nullptr;
    std::wstring text;
    x0::Ref ref;
    int remade = 0;
};
Act g_host, g_join;
std::atomic<int> g_clicks{0};

x0::Ref g_sv;
int64_t g_holder = 0;
x0::Ref g_cont;

int64_t g_popup = 0;
x0::Ref g_popupRef;

std::atomic<nola::Mode> g_mode{nola::Mode::none};
bool g_world = false;
bool g_busy = false;
nola::Toggle g_toggle;
nola::SettleChain g_settle;
bool g_relay = false;
bool g_forcedOff = false;
bool g_hostFailWorld = false;
uint64_t g_full0 = 0;
int g_fullN = 0;
int g_fullMax = 0;
double g_joinAt = -1;
bool g_peerSeen = false;
bool g_joinHostReady = true;
bool g_joinFromSteam = false;
bool g_joinHostLeft = false;
double g_joinWaitLogAt = -1e9;
int64_t g_flowObj = 0;
uint64_t g_steamLobby = 0;
uint64_t g_steamPeers[4] = {};
int g_steamPeerCount = 0;
bool g_wireRetryShown = false;
bool g_wireMisShown = false;
uint32_t g_hrjRxEpoch = 0;
double g_hrjTxUntil = -1e9;
uint32_t g_hrjTxEpoch = 0;

struct RejoinPending
{
    bool on = false;
    bool fromSteam = false;
    uint64_t lobby = 0;
    std::string ip;
    int port = 0;
    std::string name;
    int n = 0;
    int max = 0;
    double at = 0;
};
RejoinPending g_rejoin;

struct JoinBoot
{
    bool on = false;
    int gen = 0;
    int clickGen = 0;
    std::string reqId;
    std::string name;
    int n = 0;
    int max = 0;
    double t0 = 0;
    double waitBase = 0;
    double logAt = -1e9;
    bool writing = false;
};
JoinBoot g_boot;
int g_bootSeq = 0;

struct BootIo
{
    std::mutex mu;
    std::thread th;
    uint64_t id = 0;
    std::atomic<bool> stopping{false};
    bool shutdownReg = false;
    ~BootIo()
    {
        stopping.store(true, std::memory_order_release);
        if (th.joinable())
            th.detach();
    }
};
BootIo g_bootIo;

void join_bootstrap_io_shutdown()
{
    g_bootIo.stopping.store(true, std::memory_order_release);
    std::thread t;
    {
        std::lock_guard<std::mutex> lk(g_bootIo.mu);
        t = std::move(g_bootIo.th);
    }
    if (t.joinable())
        t.join();
}

bool menu_host_lost()
{
    const x0::Peer &p = x0::peer();
    return nola::host_lost(s2r::x0_active(), p.left, p.local, g_joinFromSteam && g_joinHostLeft);
}

std::string host_lost_diag()
{
    const x0::Peer &p = x0::peer();
    char b[96];
    std::snprintf(b, sizeof b, "active=%d left=%d local=%d steam_left=%d", s2r::x0_active() ? 1 : 0, p.left ? 1 : 0,
                  p.local ? 1 : 0, (g_joinFromSteam && g_joinHostLeft) ? 1 : 0);
    return b;
}

bool menu_host_wait(double now, double t0, bool &advWait)
{
    advWait = false;
    if (menu_host_lost())
        return false;
    s2r::Roster ros;
    const lsx::Hw hw = s2r::x0_roster(ros) ? lsx::hw_parse(ros.world, nullptr) : lsx::Hw::none;
    if (lsx::host_loading(hw))
        return (now - t0) <= x0::fd("lsholdhostmax", 600.0);
    if (hw == lsx::Hw::none && (!g_joinHostReady || (g_joinFromSteam && !s2r::steam_peer_ready())))
    {
        advWait = true;
        return (now - t0) <= x0::fd("joinreadywait", 10.0);
    }
    return false;
}

void join_bootstrap_cancel(const char *why);

int64_t weak_get(int64_t p)
{
    __try
    {
        return reinterpret_cast<WeakGetFn>(exe() + kWeakGet)(p);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}

bool set_name_seh(int64_t w, const FStr *s)
{
    __try
    {
        reinterpret_cast<SetNameFn>(exe() + kSetName)(w, s);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool exec_seh(ExecFn f, int64_t o)
{
    __try
    {
        f(o);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool refresh_seh(int64_t sv, SelFn sel)
{
    __try
    {
        reinterpret_cast<ExecFn>(exe() + kRefresh)(sv);
        int64_t def = reinterpret_cast<DefFn>(exe() + kNewDefault)(sv);
        sel(sv, def);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

using nola_text::tx;

bool fstr_set(FStr &s, const std::wstring &w)
{
    int32_t need = (int32_t)w.size() + 1;
    if (!s.d || s.m < need)
    {
        void *p = (*GMalloc)->Malloc(size_t(need) * sizeof(wchar_t), 8);
        if (!p)
            return false;
        if (s.d)
            (*GMalloc)->Free(s.d);
        s.d = static_cast<wchar_t *>(p);
        s.m = need;
    }
    std::memcpy(s.d, w.c_str(), size_t(need) * sizeof(wchar_t));
    s.n = need;
    return true;
}

bool fstr_new(FStr &s, const std::wstring &w)
{
    s = FStr{};
    return fstr_set(s, w);
}

void fstr_free(FStr &s)
{
    if (s.d)
        (*GMalloc)->Free(s.d);
    s = FStr{};
}

bool alive(int64_t obj, const x0::Ref &r)
{
    return obj && r.valid() && r.address() == (uint64_t)obj;
}

bool root(UObject *o)
{
    if (!o)
        return false;
    FUObjectItem *it = FUObjectArray::IndexToObject(o->GetInternalIndex());
    if (!it || it->GetUObject() != o)
        return false;
    it->SetRootSet();
    return true;
}

UObject *transient_pkg()
{
    static UObject *t = nullptr;
    if (t)
        return t;
    UObjectGlobals::ForEachUObject([](UObject *o, int32, int32) {
        if (o && !o->GetOuterPrivate() && o->GetNamePrivate().ToString() == STR("/Engine/Transient"))
        {
            t = o;
            return LoopAction::Break;
        }
        return LoopAction::Continue;
    });
    if (t)
        x0::logf("menu.transient_pkg addr=0x%llx idx=%d", (unsigned long long)(uintptr_t)t, (int)t->GetInternalIndex());
    return t;
}

UObject *make(const wchar_t *cls)
{
    auto *c = static_cast<UClass *>(x0::find_path(cls).get());
    UObject *outer = transient_pkg();
    if (!c || !outer)
        return nullptr;
    FStaticConstructObjectParameters P{c, outer};
    UObject *o = UObjectGlobals::StaticConstructObject(P);
    if (!root(o))
        return nullptr;
    return o;
}

void on_click(MenuBtn which);
void relabel(MenuBtn which);
bool pawn();
void settle(const char *why, std::function<void()> then, int tries = 40);

bool host_default_on()
{
    return F_menu.on() && x0::fi("hostdefault", 1) == 1 && (x0::fi("menurole", 1) == 1 || x0::is_host());
}

csx::Store default_host_store()
{
    return csx::Store::coop_host;
}

csx::Store host_store()
{
    return default_host_store();
}

nola::Mode default_mode()
{
    return (!g_forcedOff && host_default_on()) ? nola::Mode::host : nola::Mode::none;
}

void exec_host(int64_t self)
{
    if (g_host.base)
        g_host.base(self);
    x0::post([] { on_click(MenuBtn::Host); });
}

void exec_join(int64_t self)
{
    if (g_join.base)
        g_join.base(self);
    x0::post([] { on_click(MenuBtn::Join); });
}

bool make_act(Act &a, void (*thunk)(int64_t))
{
    const char *nm = thunk == &exec_host ? "host" : "join";
    if (a.obj)
    {
        void **cur = nullptr;
        bool live = alive(a.obj, a.ref) && rd_seh(reinterpret_cast<void *>(a.obj), &cur, 8) && cur == &a.vt[1];
        if (live)
            return true;
        ++a.remade;
        x0::logf("menu.action_remade btn=%s addr=0x%llx n=%d", nm, (unsigned long long)a.obj, a.remade);
        a.obj = 0;
        a.ref.reset();
    }
    UObject *o = make(L"/Script/Stalker2.DoNothing");
    if (!o)
        return false;
    int64_t self = reinterpret_cast<int64_t>(o);
    void **vt = nullptr;
    if (!rd_seh(reinterpret_cast<void *>(self), &vt, 8) || !vt)
        return false;
    if (!rd_seh(vt - 1, a.vt, sizeof a.vt))
        return false;
    a.base = reinterpret_cast<ExecFn>(a.vt[1 + kExec]);
    a.vt[1 + kExec] = reinterpret_cast<void *>(thunk);
    void **mine = &a.vt[1];
    if (!wr_seh(reinterpret_cast<void *>(self), &mine, 8))
        return false;
    a.obj = self;
    a.ref = x0::Ref::of(o);
    x0::logf("menu.action_init btn=%s addr=0x%llx slots=%d slot=%d", nm, (unsigned long long)self, kVtSlots, kExec);
    return true;
}

std::wstring wid(const std::string &s)
{
    std::wstring w;
    size_t i = 0;
    while (i < s.size())
    {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = c;
        int k = 0;
        if (c >= 0xf0)
        {
            cp = c & 7;
            k = 3;
        }
        else if (c >= 0xe0)
        {
            cp = c & 15;
            k = 2;
        }
        else if (c >= 0xc0)
        {
            cp = c & 31;
            k = 1;
        }
        ++i;
        for (int j = 0; j < k && i < s.size(); ++j, ++i)
            cp = (cp << 6) | ((unsigned char)s[i] & 63);
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            w.push_back((wchar_t)(0xd800 + (cp >> 10)));
            w.push_back((wchar_t)(0xdc00 + (cp & 0x3ff)));
        }
        else
            w.push_back((wchar_t)cp);
    }
    return w;
}

std::string sid_of(const uint8_t *e)
{
    FStr s{};
    if (!rd_seh(e + kBtnSid, &s, sizeof s) || !s.d || s.n <= 1 || s.n > 256)
        return {};
    wchar_t buf[257] = {};
    if (!rd_seh(s.d, buf, size_t(s.n) * sizeof(wchar_t)))
        return {};
    buf[s.n - 1] = 0;
    std::string o;
    for (int i = 0; i < s.n - 1; ++i)
        o += (buf[i] > 0 && buf[i] < 0x80) ? (char)buf[i] : '?';
    return o;
}

std::string act_class(const uint8_t *e)
{
    uint64_t a = 0;
    if (!rd_seh(e + kBtnAct, &a, 8) || !a)
        return {};
    return x0::class_name(x0::Ref::addr(a));
}

std::string label_for(MenuBtn which)
{
    if (which == MenuBtn::Host)
        return g_mode == nola::Mode::host ? tx(nola_text::T::menu_host_on) : tx(nola_text::T::menu_host);
    return g_mode == nola::Mode::join ? tx(nola_text::T::menu_join_on) : tx(nola_text::T::menu_join);
}

bool g_noPawnSeen = false;
s2r::SteamNote g_sjoin;
bool g_sjoinOn = false;
s2r::SteamNote g_sdefer{};
bool g_sdeferOn = false;
bool g_sfind = false;
int g_sfindGen = 0;
double g_sfindAt = 0;

void ui_end()
{
    g_noPawnSeen = false;
    x0::ui_session_end();
}

void park_at_menu(const char *why, bool keepPendingSteamJoin, bool settleIt = true)
{
    if (g_boot.on)
        join_bootstrap_cancel(why);
    ui_end();
    ++g_clicks;
    if (g_sfind)
        g_busy = false;
    g_sfind = false;
    g_world = false;
    const bool wasRelay = g_relay;
    g_relay = false;
    g_hostFailWorld = false;
    g_joinAt = -1;
    g_peerSeen = false;
    g_joinHostReady = true;
    g_joinFromSteam = false;
    g_joinHostLeft = false;
    g_joinWaitLogAt = -1e9;
    if (!keepPendingSteamJoin)
    {
        g_sjoinOn = false;
        g_sdeferOn = false;
    }
    s2r::steam_set_live_peer(false);
    const int sm = s2r::x0_session_mode();
    const bool hadActive = sm != 0;
    if (keepPendingSteamJoin && g_sjoinOn)
    {
        if (hadActive || wasRelay)
        {
            nola::diag::note("C5|end", why, x0::now(), [&] {
                return "menu.park why=" + lf_q(why) + " keep_steam=1 gen=" + std::to_string(g_clicks.load());
            });
            x0::logf("menu.relay_stop why=%s keep_steam=1", lf_q(why).c_str());
            s2r::x0_stop_relay_keep_steam();
        }
    }
    else if (hadActive)
    {
        nola::diag::note("C5|end", why, x0::now(), [&] {
            return "menu.park why=" + lf_q(why) + " keep_steam=0 gen=" + std::to_string(g_clicks.load());
        });
        x0::logf("menu.session_stop why=%s", lf_q(why).c_str());
        std::string w;
        s2r::x0_session(0, "", 0, w);
    }
    g_mode = default_mode();
    s2m_csave::want_store(g_mode == nola::Mode::host ? default_host_store() : csx::Store::normal);
    relabel(MenuBtn::Join);
    if (!host_default_on())
        relabel(MenuBtn::Host);
    // Whatever chain was in flight belongs to a menu state that no longer exists; a park never starts a
    // continuation, so it also frees the click toggle that chain held.
    g_settle.supersede();
    g_toggle.done();
    if (settleIt && !pawn() && x0::save_store_switching())
        settle(why, nullptr);
}

void force_off(const char *why)
{
    g_forcedOff = true;
    park_at_menu(why, false, true);
}

struct Prep
{
    uint8_t *lp = nullptr;
    TArr a{};
    std::vector<uint8_t> buf;
    int which = 0;
    int count = 1;
    nola::Plan pl{};
    std::string label;
    std::string tcls;
    bool main = false;
    std::vector<FStr> sids;
    ~Prep()
    {
        for (FStr &s : sids)
            fstr_free(s);
    }
};

bool build_prep(int64_t pair, int64_t holder, Prep &P)
{
    if (!pair || !F_menu.on())
        return false;
    int64_t sv = weak_get(pair + 8);
    if (!sv || !x0::is_a(x0::Ref::addr((uint64_t)sv), L"MainMenuSubView"))
        return false;
    P.main = true;
    int64_t model = weak_get(pair);
    if (!model)
        return false;
    ++g_builds;
    if (g_world)
    {
        park_at_menu("main_menu", true, false);
        if (g_sdeferOn)
        {
            uint64_t lb = g_sdefer.lobby;
            g_sdeferOn = false;
            s2r::steam_join(lb);
        }
    }
    if (g_mode == nola::Mode::none)
        s2m_csave::want_store(csx::Store::normal);
    else if (g_mode == nola::Mode::host)
        s2m_csave::want_store(host_store());
    else if (g_mode == nola::Mode::join)
        s2m_csave::want_store(csx::Store::coop_client);
    g_builtStore = s2m_csave::active_store();
    g_builtSwitching = x0::save_store_switching();
    if (g_builtSwitching)
    {
        x0::logf("menu.build_switching build=%d store=%s", g_builds, store_name(g_builtStore));
        settle("build_during_store_switch", nullptr);
    }
    g_sv = x0::Ref::addr((uint64_t)sv);
    g_holder = holder;
    uint8_t *lp = reinterpret_cast<uint8_t *>(model + kModelList);
    TArr a{};
    if (!rd_seh(lp, &a, sizeof a) || !a.d || a.n <= 0 || a.n > 64)
        return false;
    std::vector<nola::Entry> es;
    for (int i = 0; i < a.n; ++i)
    {
        const uint8_t *e = a.d + size_t(i) * kBtnSize;
        es.push_back({act_class(e), sid_of(e)});
    }
    if (!g_listLogged)
    {
        g_listLogged = true;
        std::string l;
        for (size_t i = 0; i < es.size(); ++i)
            l += (i ? ";" : "") + std::to_string(i) + ":" + es[i].cls + ":" + es[i].sid;
        x0::logf("menu.entries model=%s count=%d list=%s", lf_q(x0::obj_name(x0::Ref::addr((uint64_t)model))).c_str(),
                 a.n, lf_q(l).c_str());
    }
    g_cont.reset();
    for (int i = 0; i < a.n; ++i)
        if (es[(size_t)i].cls == "LoadLastSaveAction")
        {
            uint64_t c = 0;
            rd_seh(a.d + size_t(i) * kBtnSize + kBtnAct, &c, 8);
            g_cont = x0::Ref::addr(c);
        }
    std::vector<int> ws = nola::shown(x0::fi("menurole", 1) == 1, x0::is_host(), x0::is_client(), host_default_on());
    nola::Plan pl = nola::plan(es, ws.empty() ? 0 : ws[0]);
    if (pl.at < 0)
        return false;
    size_t k = ws.size();
    std::vector<uint8_t> buf(size_t(a.n + k) * kBtnSize);
    if (!rd_seh(a.d, buf.data(), size_t(pl.at) * kBtnSize) ||
        !rd_seh(a.d + size_t(pl.at) * kBtnSize, buf.data() + size_t(pl.at + k) * kBtnSize,
                size_t(a.n - pl.at) * kBtnSize))
        return false;
    std::string label;
    for (size_t j = 0; j < k; ++j)
    {
        MenuBtn which = static_cast<MenuBtn>(ws[j]);
        Act &act = which == MenuBtn::Host ? g_host : g_join;
        std::string l = label_for(which);
        FStr sid{};
        if (!make_act(act, which == MenuBtn::Host ? &exec_host : &exec_join) || !fstr_new(sid, wid(l)))
            return false;
        P.sids.push_back(sid);
        uint8_t *ne = buf.data() + size_t(pl.at + j) * kBtnSize;
        if (!rd_seh(a.d + size_t(pl.tmpl) * kBtnSize, ne, kBtnSize))
            return false;
        std::memcpy(ne + kBtnSid, &sid, sizeof(FStr));
        std::memcpy(ne + kBtnAct, &act.obj, 8);
        std::memset(ne + kBtnShort, 0, 16);
        std::memset(ne + kBtnDef, 0, 16);
        label += (j ? " + " : "") + l;
    }
    P.lp = lp;
    P.a = a;
    P.buf = std::move(buf);
    P.which = k == 2 ? 3 : ws[0];
    P.count = (int)k;
    P.pl = pl;
    P.label = std::move(label);
    P.tcls = es[(size_t)pl.tmpl].cls;
    return true;
}

x0::Flag F_title("nolatitle");
x0::Flag F_titleImg("nolatitleimg");
x0::Ref g_title;
x0::Ref g_titleSlot;
x0::Ref g_titleOv;
x0::Ref g_badge;
x0::Ref g_badgeSv;
std::string g_titleKey;
nola_title::Box g_titleBox;
int g_titleSrc = 0;
nola_title::Box g_badgeBox;
bool g_badgeBoxOk = false;
int g_titleErrs = 0;
int g_titleMade = 0;
int g_titleMoves = 0;
int g_titleWait = 0;
std::string g_badgeWhy;
std::atomic<bool> g_titlePosted{false};

const int kGeom = 0x38;
const int kGeomWait = 3;
const size_t kBrushDrawAs = 0x1c;
const size_t kBadgeContainer = 0x2d0;

struct TitleTex
{
    x0::Ref tex;
    std::string stamp;
    bool tried = false;
    nola_title::Why why = nola_title::Why::missing;
    int w = 0, h = 0;
};
TitleTex g_tt;

template <class T> bool rd_at(uint64_t a, T &v)
{
    return a && rd_seh(reinterpret_cast<const void *>(a), &v, sizeof v);
}

x0::Ref parent_of(const x0::Ref &w)
{
    uint64_t slot = 0, par = 0;
    if (!w.valid() || !rd_at(w.address() + 0x30, slot) || !slot)
        return {};
    x0::Ref s = x0::Ref::addr(slot);
    if (!x0::is_a(s, L"PanelSlot") || !rd_at(slot + 0x28, par) || !par)
        return {};
    x0::Ref p = x0::Ref::addr(par);
    return x0::is_a(p, L"PanelWidget") ? p : x0::Ref{};
}

x0::Ref menu_overlay(const x0::Ref &sv)
{
    uint64_t bp = 0;
    if (!rd_at(sv.address() + 0x2d8, bp) || !bp)
        return {};
    x0::Ref w = x0::Ref::addr(bp), top;
    for (int i = 0; i < 16 && w.valid(); ++i)
    {
        w = parent_of(w);
        if (w.valid() && x0::class_name(w) == "Overlay")
            top = w;
    }
    return top;
}

x0::Ref find_class(const x0::Ref &w, const wchar_t *cls, int depth)
{
    if (!w.valid() || depth < 0)
        return {};
    if (x0::is_a(w, cls))
        return w;
    if (!x0::is_a(w, L"PanelWidget"))
        return {};
    x0::Call n(w, L"GetChildrenCount");
    if (!n.ok() || !n.run())
        return {};
    int64_t k = n.ri();
    for (int64_t j = 0; j < k && j < 64; ++j)
    {
        x0::Call c(w, L"GetChildAt");
        c.i(L"Index", j);
        if (!c.ok() || !c.run())
            break;
        x0::Ref f = find_class(c.ro(), cls, depth - 1);
        if (f.valid())
            return f;
    }
    return {};
}

x0::Ref stock_badge(const x0::Ref &ov)
{
    return find_class(ov, L"MenuMainDLCIndicator", 4);
}

bool geom(const x0::Ref &w, uint8_t *g)
{
    x0::Call c(w, L"GetCachedGeometry");
    return c.ok() && c.run() && c.rraw(g, kGeom);
}

bool slate_v(const x0::Ref &lib, const wchar_t *fn, const wchar_t *arg, const uint8_t *g, const double *in, double *out)
{
    x0::Call c(lib, fn);
    c.raw(L"Geometry", g, kGeom);
    if (arg)
        c.raw(arg, in, 16);
    return c.ok() && c.run() && c.rraw(out, 16);
}

bool box_of(const x0::Ref &w, const x0::Ref &ov, nola_title::Box &b)
{
    x0::Ref lib = x0::find_path(L"/Script/UMG.Default__SlateBlueprintLibrary");
    alignas(16) uint8_t gl[kGeom] = {}, go[kGeom] = {};
    double sz[2] = {}, z[2] = {}, a0[2] = {}, a1[2] = {}, p0[2] = {}, p1[2] = {};
    if (!lib.valid() || !geom(w, gl) || !geom(ov, go))
        return false;
    if (!slate_v(lib, L"GetLocalSize", nullptr, gl, nullptr, sz) || sz[0] <= 0 || sz[1] <= 0)
        return false;
    if (!slate_v(lib, L"LocalToAbsolute", L"LocalCoordinate", gl, z, a0) ||
        !slate_v(lib, L"LocalToAbsolute", L"LocalCoordinate", gl, sz, a1))
        return false;
    if (!slate_v(lib, L"AbsoluteToLocal", L"AbsoluteCoordinate", go, a0, p0) ||
        !slate_v(lib, L"AbsoluteToLocal", L"AbsoluteCoordinate", go, a1, p1))
        return false;
    b = {p0[0], p0[1], p1[0] - p0[0], p1[1] - p0[1]};
    return nola_title::sane(b);
}

bool badge_box(const x0::Ref &ind, const x0::Ref &ov, nola_title::Box &b)
{
    uint64_t ct = 0;
    if (rd_at(ind.address() + kBadgeContainer, ct) && ct)
    {
        x0::Ref hb = x0::Ref::addr(ct);
        if (x0::is_a(hb, L"PanelWidget"))
        {
            x0::Call n(hb, L"GetChildrenCount");
            int64_t k = n.ok() && n.run() ? n.ri() : 0;
            bool any = false;
            for (int64_t j = 0; j < k && j < 16; ++j)
            {
                x0::Call c(hb, L"GetChildAt");
                c.i(L"Index", j);
                if (!c.ok() || !c.run())
                    break;
                x0::Ref ch = c.ro();
                x0::Call v(ch, L"GetVisibility");
                int64_t vis = v.ok() && v.run() ? v.ri() : 1;
                nola_title::Box cb;
                if (!ch.valid() || vis == 1 || vis == 2 || !box_of(ch, ov, cb))
                    continue;
                b = any ? nola_title::unite(b, cb) : cb;
                any = true;
            }
            if (any)
                return true;
        }
    }
    return box_of(ind, ov, b);
}

void title_off(const char *why)
{
    if (!g_title.valid())
    {
        g_title.reset();
        g_titleSlot.reset();
        g_titleOv.reset();
        return;
    }
    x0::Call(g_title, L"RemoveFromParent").run();
    g_title.reset();
    g_titleSlot.reset();
    g_titleOv.reset();
    x0::logf("menu.title_remove why=%s", lf_q(why).c_str());
}

bool title_fail(const char *why)
{
    if (++g_titleErrs <= 5)
        x0::logf(x0::LogLevel::Warn, "menu.title_fail ok=0 why=%s", lf_q(why).c_str());
    return false;
}

std::string u8(const std::wstring &w)
{
    return nola::utf::w2u(w);
}

const std::wstring &title_png()
{
    static std::wstring p;
    static bool done = false;
    if (done)
        return p;
    done = true;
    HMODULE m = nullptr;
    wchar_t b[2048] = {};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&title_png), &m) &&
        m)
    {
        DWORD n = GetModuleFileNameW(m, b, 2048);
        if (n > 0 && n < 2048)
            p = nola_title::asset_path(std::wstring_view(b, n));
    }
    x0::logf("menu.title_path path=%s", p.empty() ? "unknown" : lf_q(u8(p)).c_str());
    return p;
}

std::string file_stamp(const std::wstring &p)
{
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (p.empty() || !GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a) ||
        (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        return {};
    uint64_t sz = (uint64_t(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
    uint64_t mt = (uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
    return std::to_string(sz) + ":" + std::to_string(mt);
}

void title_tex_drop()
{
    if (UObject *o = g_tt.tex.get())
        if (FUObjectItem *it = FUObjectArray::IndexToObject(o->GetInternalIndex()))
            if (it->GetUObject() == o)
                it->UnsetRootSet();
    g_tt.tex.reset();
}

x0::Ref title_tex(const x0::Ref &ctx)
{
    using nola_title::Why;
    const std::wstring &p = title_png();
    std::string st = file_stamp(p);
    if (g_tt.tried && st == g_tt.stamp)
        return g_tt.why == Why::ok ? g_tt.tex : x0::Ref{};
    title_tex_drop();
    g_tt.tried = true;
    g_tt.stamp = st;
    g_tt.w = g_tt.h = 0;
    std::string bytes;
    bool rd = !st.empty() && x0::read_bin(p, bytes);
    int w = 0, h = 0;
    Why png = rd ? nola_title::png_check(bytes, w, h) : Why::ok;
    g_tt.why = nola_title::decide(1, !st.empty(), rd, png);
    if (g_tt.why == Why::ok)
    {
        x0::Ref lib = x0::find_path(L"/Script/Engine.Default__KismetRenderingLibrary");
        x0::Ref t;
        if (lib.valid())
        {
            x0::Call c(lib, L"ImportFileAsTexture2D");
            c.o(L"WorldContextObject", ctx).s(L"Filename", p);
            if (c.ok() && c.run())
                t = c.ro();
        }
        if (t.valid() && x0::is_a(t, L"Texture2D") && root(t.get()))
        {
            g_tt.tex = t;
            g_tt.w = w;
            g_tt.h = h;
            x0::logf("menu.title_load ok=1 w=%d h=%d bytes_b=%llu cls=%s obj=%s path=%s", w, h,
                     (unsigned long long)bytes.size(), x0::class_name(t).c_str(), lf_q(x0::obj_name(t)).c_str(),
                     lf_q(u8(p)).c_str());
            return t;
        }
        g_tt.why = Why::no_texture;
    }
    x0::logf("menu.title_load ok=0 why=%s path=%s", lf_q(nola_title::why_text(g_tt.why)).c_str(),
             p.empty() ? "none" : lf_q(u8(p)).c_str());
    return {};
}

bool title_place(const x0::Ref &w, const x0::Ref &slot, const nola_title::Box &r)
{
    float bs[2] = {(float)r.w, (float)r.h};
    if (!wr_seh(reinterpret_cast<uint8_t *>(w.address()) + kImageBrush + kBrushImageSize, bs, sizeof bs))
        return false;
    float m[4] = {(float)r.x, (float)r.y, 0.f, 0.f};
    x0::Call p(slot, L"SetPadding");
    p.raw(L"InPadding", m, (int)sizeof m);
    if (!p.ok() || !p.run())
        return false;
    double ds[2] = {r.w, r.h};
    x0::Call d(w, L"SetDesiredSizeOverride");
    d.raw(L"DesiredSize", ds, (int)sizeof ds);
    if (!d.ok() || !d.run())
        x0::logf(x0::LogLevel::Warn, "menu.title_size ok=0 w=%.0f h=%.0f", r.w, r.h);
    return true;
}

const char *title_image(const x0::Ref &ov, const x0::Ref &tex, const nola_title::Box &r, x0::Ref &out, x0::Ref &slotOut,
                        int &drawAs)
{
    auto *c = static_cast<UClass *>(x0::find_path(L"/Script/UMG.Image").get());
    UObject *outer = ov.get() ? ov.get()->GetOuterPrivate() : nullptr;
    if (!outer)
        outer = transient_pkg();
    if (!c || !outer)
        return "missing_image_class";
    FStaticConstructObjectParameters P{c, outer};
    x0::Ref w = x0::Ref::of(UObjectGlobals::StaticConstructObject(P));
    if (!w.valid() || !x0::is_a(w, L"Image"))
        return "image_create_failed";
    x0::Call b(w, L"SetBrushFromTexture");
    b.o(L"Texture", tex).b(L"bMatchSize", false);
    if (!b.ok() || !b.run())
        return "set_brush_failed";
    uint8_t da = 0xff;
    rd_seh(reinterpret_cast<uint8_t *>(w.address()) + kImageBrush + kBrushDrawAs, &da, 1);
    drawAs = da;
    x0::Call a(ov, L"AddChildToOverlay");
    a.o(L"Content", w);
    if (!a.ok() || !a.run())
        return "add_overlay_failed";
    x0::Ref slot = a.ro();
    if (!slot.valid())
        return "overlay_slot_null";
    x0::Call(slot, L"SetHorizontalAlignment").i(L"InHorizontalAlignment", 1).run();
    x0::Call(slot, L"SetVerticalAlignment").i(L"InVerticalAlignment", 1).run();
    x0::Call(w, L"SetVisibility").i(L"InVisibility", 3).run();
    x0::Call(w, L"SetRenderOpacity").f(L"InOpacity", (float)nola_title::kOpacity).run();
    if (!title_place(w, slot, r))
    {
        x0::Call(w, L"RemoveFromParent").run();
        return "place_failed";
    }
    out = w;
    slotOut = slot;
    return nullptr;
}

bool ensure_title()
{
    x0::Ref sv = g_sv;
    if (!F_title.on() || !F_titleImg.on() || !F_menu.on() || !sv.valid() || !x0::is_a(sv, L"MainMenuSubView"))
    {
        if (g_title.valid() || g_titleOv.valid())
            title_off(!F_title.on()      ? "nolatitle_off"
                      : !F_titleImg.on() ? "nolatitleimg_off"
                      : !F_menu.on()     ? "joinmenu_off"
                                         : "menu_gone");
        return false;
    }
    if (g_titleErrs >= 5 && !g_title.valid())
        return false;
    x0::Ref ov = menu_overlay(sv);
    if (!ov.valid())
        return title_fail("no_overlay");
    x0::Ref tex = title_tex(sv);
    if (!tex.valid())
    {
        if (g_title.valid())
            title_off("tex_unusable");
        return false;
    }
    if (!g_badgeSv.same(sv))
    {
        g_badge.reset();
        g_badgeBoxOk = false;
    }
    nola_title::Box lb;
    bool geo = g_badge.valid() && badge_box(g_badge, ov, lb);
    if (!geo)
    {
        uint64_t was = g_badge.address();
        g_badge = stock_badge(ov);
        g_badgeSv = sv;
        std::string why = g_badge.valid() ? "" : "no_dlc_indicator";
        if (why != g_badgeWhy && !why.empty())
            x0::logf("menu.badge ok=0 why=%s", why.c_str());
        if (g_badge.valid() && g_badge.address() != was)
            x0::logf("menu.badge ok=1 cls=%s obj=%s addr=0x%llx parent_cls=%s parent_obj=%s",
                     x0::class_name(g_badge).c_str(), lf_q(x0::obj_name(g_badge)).c_str(),
                     (unsigned long long)g_badge.address(), x0::class_name(parent_of(g_badge)).c_str(),
                     lf_q(x0::obj_name(parent_of(g_badge))).c_str());
        g_badgeWhy = why;
        geo = g_badge.valid() && badge_box(g_badge, ov, lb);
    }
    int src = 2;
    if (geo)
    {
        g_badgeBox = lb;
        g_badgeBoxOk = true;
    }
    else if (g_badgeBoxOk)
    {
        lb = g_badgeBox;
        src = 1;
    }
    else
    {
        if (!g_title.valid() && ++g_titleWait < kGeomWait)
            return false;
        lb = nola_title::kStockBadge;
        src = 0;
    }
    static const char *const kSrc[] = {"stock_layout", "last_geom", "live_geom"};
    nola_title::Box r = nola_title::corner(lb, x0::fi("nolatitlegap", nola_title::kDefGap), g_tt.w, g_tt.h);
    if (r.w <= 0)
        return title_fail("no_title_size");
    if (g_title.valid() && g_titleOv.same(ov) && g_tt.stamp == g_titleKey && parent_of(g_title).same(ov))
    {
        if (nola_title::moved(r, g_titleBox) || (src == 2 && g_titleSrc != 2))
        {
            bool ok = title_place(g_title, g_titleSlot, r);
            if (++g_titleMoves <= 10)
                x0::logf("menu.title_move ok=%d src=%s x=%.1f y=%.1f w=%.1f h=%.1f badge_x=%.1f badge_y=%.1f "
                         "badge_w=%.1f badge_h=%.1f",
                         ok ? 1 : 0, kSrc[src], r.x, r.y, r.w, r.h, lb.x, lb.y, lb.w, lb.h);
            g_titleBox = r;
            g_titleSrc = src;
        }
        return true;
    }
    title_off("rebuild_or_changed");
    x0::Ref w, slot;
    int da = -1;
    const char *bad = title_image(ov, tex, r, w, slot, da);
    if (bad)
        return title_fail(bad);
    g_title = w;
    g_titleSlot = slot;
    g_titleOv = ov;
    g_titleKey = g_tt.stamp;
    g_titleBox = r;
    g_titleSrc = src;
    g_titleWait = 0;
    ++g_titleMade;
    x0::logf("menu.title_show n=%d src=%s png_w=%d png_h=%d x=%.1f y=%.1f w=%.1f h=%.1f ov=%s badge_x=%.1f "
             "badge_y=%.1f badge_w=%.1f badge_h=%.1f gap=%d opacity=%.2f draw_as=%d",
             g_titleMade, kSrc[src], g_tt.w, g_tt.h, r.x, r.y, r.w, r.h, lf_q(x0::obj_name(ov)).c_str(), lb.x, lb.y,
             lb.w, lb.h, nola_title::clamp_gap(x0::fi("nolatitlegap", nola_title::kDefGap)), nola_title::kOpacity, da);
    return true;
}

void post_title()
{
    if (g_titlePosted.exchange(true))
        return;
    x0::post([] {
        g_titlePosted = false;
        ensure_title();
    });
}

int g_prepErrs = 0;

void build_detour(int64_t pair, int64_t holder)
{
    BuildFn orig = reinterpret_cast<BuildFn>(g_tramp);
    Prep P;
    bool ins = false;
    try
    {
        ins = build_prep(pair, holder, P);
    }
    catch (const std::exception &e)
    {
        ins = false;
        if (++g_prepErrs <= 5)
            x0::logf(x0::LogLevel::Error, "menu.build_err err=%s", lf_q(e.what()).c_str());
    }
    catch (...)
    {
        ins = false;
        if (++g_prepErrs <= 5)
            x0::log(x0::LogLevel::Error, "menu.build_err err=exception");
    }
    if (P.main)
        post_title();
    if (!ins)
    {
        orig(pair, holder);
        return;
    }
    TArr t{P.buf.data(), P.a.n + P.count, P.a.n + P.count};
    if (!wr_seh(P.lp, &t, sizeof t))
    {
        orig(pair, holder);
        return;
    }
    orig(pair, holder);
    wr_seh(P.lp, &P.a, sizeof P.a);
    ++g_added;
    if (g_added <= 3 || g_added % 50 == 0)
        x0::logf("menu.build n=%d count=%d at=%d tmpl=%d tcls=%s role=%s label=%s", g_added, P.count, P.pl.at,
                 P.pl.tmpl, P.tcls.c_str(), x0::role().c_str(), lf_q(P.label).c_str());
}

void relabel(MenuBtn which)
{
    if (!g_sigName || !g_sv.valid() || !g_holder)
        return;
    Act &act = which == MenuBtn::Host ? g_host : g_join;
    if (!act.obj)
        return;
    TArr h{};
    if (!rd_seh(reinterpret_cast<void *>(g_holder), &h, sizeof h) || !h.d || h.n <= 0 || h.n > 64)
        return;
    for (int i = 0; i < h.n; ++i)
    {
        int64_t w = 0, ac = 0;
        if (!rd_seh(h.d + size_t(i) * 8, &w, 8) || !w)
            continue;
        if (!rd_seh(reinterpret_cast<void *>(w + kWAction), &ac, 8) || ac != act.obj)
            continue;
        FStr nm{};
        if (!fstr_new(nm, wid(label_for(which))))
            return;
        bool ok = set_name_seh(w, &nm);
        fstr_free(nm);
        x0::logf("menu.relabel ok=%d btn=%s label=%s", ok ? 1 : 0, menu_btn_name(which),
                 lf_q(label_for(which)).c_str());
        return;
    }
}

bool popup(const std::string &title, const std::string &desc)
{
    x0::logf("menu.popup title=%s desc=%s", lf_q(title).c_str(), lf_q(desc).c_str());
    if (g_popup && !alive(g_popup, g_popupRef))
    {
        x0::logf("menu.popup_remake addr=0x%llx", (unsigned long long)g_popup);
        g_popup = 0;
        g_popupRef.reset();
    }
    if (!g_popup)
    {
        UObject *o = make(L"/Script/Stalker2.ShowPopupAction");
        if (!o)
        {
            x0::log(x0::LogLevel::Warn, "menu.popup_err ok=0 why=create_failed");
            return false;
        }
        g_popup = reinterpret_cast<int64_t>(o);
        g_popupRef = x0::Ref::of(o);
    }
    uint8_t *p = reinterpret_cast<uint8_t *>(g_popup);
    FStr ps[3] = {};
    rd_seh(p + 0x30, &ps[0], sizeof(FStr));
    rd_seh(p + 0x40, &ps[1], sizeof(FStr));
    rd_seh(p + 0x50, &ps[2], sizeof(FStr));
    if (!fstr_set(ps[0], wid(title)) || !fstr_set(ps[1], wid(desc)) ||
        !fstr_set(ps[2], wid(tx(nola_text::T::popup_ok))))
    {
        wr_seh(p + 0x30, &ps[0], sizeof(FStr));
        wr_seh(p + 0x40, &ps[1], sizeof(FStr));
        wr_seh(p + 0x50, &ps[2], sizeof(FStr));
        return false;
    }
    FStr none{};
    if (!wr_seh(p + 0x30, &ps[0], sizeof(FStr)) || !wr_seh(p + 0x40, &ps[1], sizeof(FStr)) ||
        !wr_seh(p + 0x50, &ps[2], sizeof(FStr)) || !wr_seh(p + 0x60, &none, sizeof(FStr)))
        return false;
    void **vt = nullptr;
    if (!rd_seh(p, &vt, 8) || !vt)
        return false;
    ExecFn f = nullptr;
    if (!rd_seh(vt + kExec, &f, 8) || !f)
        return false;
    bool ok = exec_seh(f, g_popup);
    if (!ok)
        x0::log(x0::LogLevel::Warn, "menu.popup_err ok=0 why=vf89_exception");
    return ok;
}

void say(const std::string &s, double secs = 6)
{
    x0::ui_msg("nola_host", s, secs);
}

void refresh_menu(const char *why, bool force = false)
{
    x0::Ref sv = g_sv;
    if (!F_refresh.on() || !g_sigRefresh || !sv.valid() || !x0::is_a(sv, L"MainMenuSubView") || pawn())
        return;
    csx::Store now = s2m_csave::active_store();
    if (!force && g_builtStore == now && !g_builtSwitching)
        return;
    int64_t o = (int64_t)sv.address();
    void **vt = nullptr;
    SelFn sel = nullptr;
    if (!rd_seh(reinterpret_cast<void *>(o), &vt, 8) || !vt || !rd_seh(vt + kSelect, &sel, 8) || !sel)
        return;
    csx::Store was = g_builtStore;
    bool wasSwitching = g_builtSwitching;
    int b = g_builds;
    bool ok = refresh_seh(o, sel);
    ++g_refreshes;
    int hs = x0::save_store_has_save();
    x0::logf("menu.refresh ok=%d why=%s n=%d store=%s from=%s switching=%d build_from=%d build_to=%d cont=%s",
             ok ? 1 : 0, lf_q(why).c_str(), g_refreshes, store_name(now), store_name(was), wasSwitching ? 1 : 0, b,
             g_builds,
             hs == 1   ? "shown"
             : hs == 0 ? "hidden"
                       : "unknown");
}

bool menu_animating()
{
    if (!g_sv.valid() || !g_holder)
        return false;
    TArr h{};
    if (!rd_seh(reinterpret_cast<void *>(g_holder), &h, sizeof h) || !h.d || h.n <= 0 || h.n > 64)
        return false;
    for (int i = 0; i < h.n; ++i)
    {
        int64_t w = 0;
        if (!rd_seh(h.d + size_t(i) * 8, &w, 8) || !w)
            continue;
        x0::Call c(x0::Ref::addr((uint64_t)w), L"IsAnyAnimationPlaying");
        if (c.ok() && c.run() && c.rb())
            return true;
    }
    return false;
}

// Whether stage of settle chain `gen` may run; the menu is gone once a pawn exists or the view died.
bool settle_go(int gen, bool user)
{
    return g_settle.proceed(gen, user, pawn() || !g_sv.valid(), g_toggle);
}

void settle_done(const char *why, std::function<void()> then, int gen)
{
    if (!x0::save_store_ready())
        x0::logf(x0::LogLevel::Warn, "menu.settle ok=0 why=%s wait_s=10", lf_q(why).c_str());
    else
        refresh_menu(why);
    if (!then)
        return;
    x0::after(x0::Mod::session, 0.1, [then, gen] {
        if (settle_go(gen, true) && g_settle.complete(gen, g_toggle))
            then();
    });
}

void settle_wait(const char *why, std::function<void()> then, int gen, nola::RefreshGate gate = {})
{
    if (!settle_go(gen, static_cast<bool>(then)))
        return;
    bool anim = x0::save_store_ready() && menu_animating();
    if (gate.allow(anim))
    {
        if (anim)
            x0::logf(x0::LogLevel::Warn, "menu.settle_anim why=%s wait_s=%.1f", lf_q(why).c_str(),
                     0.1 * nola::RefreshGate::kMax);
        settle_done(why, then, gen);
        return;
    }
    if (gate.waits == 1)
        x0::logf("menu.settle_wait why=%s act=anim_wait", lf_q(why).c_str());
    x0::after(x0::Mod::session, 0.1, [why, then, gen, gate] { settle_wait(why, then, gen, gate); });
}

void settle_poll(const char *why, std::function<void()> then, int tries, int gen)
{
    x0::after(x0::Mod::session, 0.25, [why, then, tries, gen] {
        if (!settle_go(gen, static_cast<bool>(then)))
            return;
        if (!x0::save_store_ready() && tries > 0)
        {
            settle_poll(why, then, tries - 1, gen);
            return;
        }
        settle_wait(why, then, gen);
    });
}

void settle(const char *why, std::function<void()> then, int tries)
{
    const int gen = g_settle.start(static_cast<bool>(then));
    if (gen)
        settle_poll(why, then, tries, gen);
}

std::wstring last_file()
{
    return x0::bridge_file(L"nola_lasthost.txt");
}

std::string last_host()
{
    std::string t;
    if (!x0::read_text(last_file(), t))
        return {};
    std::string ip;
    int port = 0;
    if (!s2r::disc::parse_addr(t, ip, port))
        return {};
    return ip + ":" + std::to_string(port);
}

struct Scan
{
    std::vector<s2r::disc::Host> hosts;
    std::vector<std::string> pref;
    std::string err;
    int port = 0;
};

struct IpScanCache
{
    std::mutex mu;
    std::vector<s2r::disc::Host> hosts;
    std::string err;
    int port = 0;
};

// Immortal heap singleton: detached scan threads may finish during DLL unload.
IpScanCache &ip_cache()
{
    static IpScanCache *p = new IpScanCache();
    return *p;
}

Scan scan_now(const std::string &forced)
{
    Scan r;
    s2r::Config c = x0::fi("menurole", 1) == 1 ? s2r::x0_config_role(false) : s2r::x0_config();
    r.port = c.peer_port;
    std::vector<s2r::disc::Target> extra;
    std::string ip;
    int port = 0;
    if (!forced.empty() && s2r::disc::parse_addr(forced, ip, port))
    {
        extra.push_back({ip, port});
        r.pref.push_back(ip + ":" + std::to_string(port));
    }
    std::string lh = last_host();
    if (!lh.empty() && s2r::disc::parse_addr(lh, ip, port))
    {
        extra.push_back({ip, port});
        r.pref.push_back(lh);
    }
    for (auto &np : nola::peers(x0::fs("netpeer", "127.0.0.1")))
    {
        extra.push_back({np, c.peer_port});
        r.pref.push_back(np + ":" + std::to_string(c.peer_port));
    }
    auto t = s2r::disc::targets({c.peer_port}, extra, x0::fi("nolabcast", 1) == 1);
    int64_t w = x0::fi("nolascan", 1500);
    r.hosts = s2r::disc::run(t, (int)(w < 200 ? 200 : w > 10000 ? 10000 : w), &r.err);
    // Machine names come from whoever answered on the LAN: register them before anything logs the scan result.
    for (const auto &h : r.hosts)
        x0::log_add_lan_secret(h.name);
    if (!forced.empty() && !s2r::disc::parse_addr(forced, ip, port))
    {
        auto low = [](std::string s) {
            for (char &ch : s)
                ch = (char)std::tolower((unsigned char)ch);
            return s;
        };
        std::string nf = low(forced);
        std::vector<s2r::disc::Host> filt;
        for (auto &h : r.hosts)
            if (low(h.name).find(nf) != std::string::npos || low(h.addr()).find(nf) != std::string::npos)
                filt.push_back(std::move(h));
        r.hosts = std::move(filt);
    }
    {
        IpScanCache &ipc = ip_cache();
        std::lock_guard<std::mutex> lk(ipc.mu);
        ipc.port = r.port;
        ipc.err = r.err;
        if (forced.empty())
        {
            ipc.hosts = r.hosts;
        }
        else
        {
            for (const auto &h : r.hosts)
            {
                const std::string addr = h.addr();
                auto it = std::find_if(ipc.hosts.begin(), ipc.hosts.end(),
                                       [&](const s2r::disc::Host &cur) { return cur.addr() == addr; });
                if (it != ipc.hosts.end())
                    *it = h;
                else
                    ipc.hosts.push_back(h);
            }
        }
    }
    return r;
}

long long boot_epoch_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool boot_guid_ok(const std::string &g)
{
    if (g.size() != 32)
        return false;
    for (char c : g)
        if (!std::isalnum((unsigned char)c))
            return false;
    return true;
}

void join_bootstrap_cancel(const char *why)
{
    ++g_bootSeq;
    if (!g_boot.on)
        return;
    std::string id = g_boot.reqId;
    g_boot = JoinBoot{};
    const std::wstring &br = x0::bridge_dir();
    if (!br.empty())
    {
        std::string none;
        s2n_join_api_want(&br, &none);
    }
    x0::logf("menu.join_bootstrap act=cancel why=%s id=%s", lf_q(why).c_str(), id.empty() ? "-" : id.c_str());
}

void join_bootstrap_wait_index(int gen, int tries)
{
    if (!g_boot.on || g_boot.gen != gen)
        return;
    if (g_mode != nola::Mode::join || g_boot.clickGen != g_clicks.load() || pawn())
    {
        join_bootstrap_cancel("aborted_index");
        return;
    }
    bool ready = x0::save_store_ready();
    int hs = ready ? x0::save_store_has_save() : -1;
    if (ready && hs == 1)
    {
        if (menu_host_lost())
        {
            x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=host_left id=%s %s", g_boot.reqId.c_str(),
                     host_lost_diag().c_str());
            park_at_menu("host_left", false);
            popup(tx(nola_text::T::popup_title_join), tx(nola_text::T::popup_fail) + " (host disconnected)");
            return;
        }
        bool advWait = false;
        const double now = x0::now();
        if (menu_host_wait(now, g_boot.t0, advWait))
        {
            if (now >= g_boot.logAt)
            {
                g_boot.logAt = now + 10.0;
                x0::logf("menu.join_bootstrap act=wait_host why=%s msg=\"Waiting for Host to finish loading...\"",
                         advWait ? "adv_not_ready" : "host_loading");
            }
            say(nola_text::fmt(tx(nola_text::T::ls_wait_host),
                               {{"s", std::to_string((long long)std::llround(now - g_boot.t0))}}),
                10);
            x0::after(x0::Mod::session, 0.25, [gen, tries] { join_bootstrap_wait_index(gen, tries); });
            return;
        }
        refresh_menu("join_bootstrap", true);
        std::string reqId = g_boot.reqId;
        std::string name = g_boot.name;
        int n = g_boot.n;
        int max = g_boot.max;
        g_boot = JoinBoot{};
        if (g_cont.valid())
        {
            void **vt = nullptr;
            ExecFn f = nullptr;
            int64_t o = (int64_t)g_cont.address();
            if (rd_seh(reinterpret_cast<void *>(o), &vt, 8) && vt && rd_seh(vt + kExec, &f, 8) && f)
            {
                s2m_lshold::adopt_prefetch(reqId);
                say(nola::fmt(tx(nola_text::T::say_joining), name, n, max), 10);
                bool ok = exec_seh(f, o);
                x0::logf("menu.join_bootstrap ok=%d act=stock_continue id=%s", ok ? 1 : 0, reqId.c_str());
                if (ok)
                    return;
            }
        }
        const std::wstring &br = x0::bridge_dir();
        if (!br.empty())
        {
            std::string none;
            s2n_join_api_want(&br, &none);
        }
        x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=continue_unavailable id=%s cont_valid=%d",
                 reqId.c_str(), g_cont.valid() ? 1 : 0);
        popup(tx(nola_text::T::popup_title_join), nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
        return;
    }
    if (tries > 0)
    {
        x0::after(x0::Mod::session, 0.25, [gen, tries] { join_bootstrap_wait_index(gen, tries - 1); });
        return;
    }
    std::string name = g_boot.name;
    int n = g_boot.n;
    int max = g_boot.max;
    x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=index_timeout id=%s ready=%d hs=%d",
             g_boot.reqId.c_str(), ready ? 1 : 0, hs);
    join_bootstrap_cancel("index_timeout");
    popup(tx(nola_text::T::popup_title_join), nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
}

void join_bootstrap_poll(int gen)
{
    if (!g_boot.on || g_boot.gen != gen)
        return;
    if (g_mode != nola::Mode::join || g_boot.clickGen != g_clicks.load() || pawn())
    {
        join_bootstrap_cancel("aborted");
        return;
    }
    if (g_boot.writing)
        return;
    if (menu_host_lost())
    {
        x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=host_left id=%s %s", g_boot.reqId.c_str(),
                 host_lost_diag().c_str());
        park_at_menu("host_left", false);
        popup(tx(nola_text::T::popup_title_join), tx(nola_text::T::popup_fail) + " (host disconnected)");
        return;
    }
    const double now = x0::now();
    bool advWait = false;
    const bool waitHost = menu_host_wait(now, g_boot.t0, advWait);
    g_boot.waitBase = lsh::host_wait_base(now, g_boot.t0, g_boot.waitBase, waitHost, x0::fd("lsholdhostmax", 600.0));
    if (waitHost)
    {
        if (now >= g_boot.logAt)
        {
            g_boot.logAt = now + 10.0;
            x0::logf("menu.join_bootstrap act=wait_host why=%s id=%s msg=\"Waiting for Host to finish loading...\"",
                     advWait ? "adv_not_ready" : "host_loading", g_boot.reqId.c_str());
        }
        say(nola_text::fmt(tx(nola_text::T::ls_wait_host),
                           {{"s", std::to_string((long long)std::llround(now - g_boot.t0))}}),
            10);
        x0::after(x0::Mod::session, 0.25, [gen] { join_bootstrap_poll(gen); });
        return;
    }
    const std::wstring &br = x0::bridge_dir();
    std::string st, detail;
    if (!br.empty())
        s2n_join_api_in(&br, &g_boot.reqId, &st, &detail);
    if (st == "ready")
    {
        if (s2m_csave::active_store() != csx::Store::coop_client)
        {
            std::string name = g_boot.name;
            int n = g_boot.n;
            int max = g_boot.max;
            x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=store_not_coop_client id=%s store=%d",
                     g_boot.reqId.c_str(), (int)s2m_csave::active_store());
            join_bootstrap_cancel("store_not_coop_client");
            popup(tx(nola_text::T::popup_title_join), nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
            return;
        }
        std::wstring clientDir;
        if (!s2m_csave::active_store_dir(clientDir) || clientDir.empty())
        {
            std::string name = g_boot.name;
            int n = g_boot.n;
            int max = g_boot.max;
            x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=no_client_dir id=%s", g_boot.reqId.c_str());
            join_bootstrap_cancel("no_client_dir");
            popup(tx(nola_text::T::popup_title_join), nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
            return;
        }
        g_boot.writing = true;
        std::string reqId = g_boot.reqId;
        std::thread oldTh;
        bool regShutdown = false;
        {
            std::lock_guard<std::mutex> lk(g_bootIo.mu);
            oldTh = std::move(g_bootIo.th);
            if (!g_bootIo.shutdownReg)
            {
                g_bootIo.shutdownReg = true;
                regShutdown = true;
            }
        }
        if (oldTh.joinable())
            oldTh.join();
        if (regShutdown)
            x0::hot::on_shutdown([] { join_bootstrap_io_shutdown(); });
        uint64_t workerId = 0;
        bool stoppingNow = false;
        {
            std::lock_guard<std::mutex> lk(g_bootIo.mu);
            if (g_bootIo.stopping.load(std::memory_order_acquire))
                stoppingNow = true;
            else
                workerId = ++g_bootIo.id;
        }
        if (stoppingNow)
        {
            join_bootstrap_cancel("stopping");
            return;
        }
        std::thread nw([br, clientDir, reqId, gen, workerId] {
            bool ok = false;
            std::string err, guid, newestGuid;
            size_t campBytes = 0, savBytes = 0;
            try
            {
                if (g_bootIo.stopping.load(std::memory_order_acquire))
                    return;
                std::string blob;
                s2m_wpkg::Pkg k;
                if (!s2m_wpkg::read_file(br + L"sx_in.pkg", blob))
                    err = "read_pkg_failed";
                else if (!s2m_wpkg::parse(blob, k, err))
                {
                    if (err.empty())
                        err = "parse_pkg_failed";
                }
                else if (k.id != reqId)
                    err = "req_id_mismatch";
                else if (k.hit && !s2m_wpkg::fulfill_cached(br, k, err))
                {
                    if (err.empty())
                        err = "fulfill_cached_failed";
                    DeleteFileW((br + L"wp_cache.txt").c_str());
                    DeleteFileW((br + L"wp_cache.sav").c_str());
                    DeleteFileW((br + L"wp_cache_camp.sav").c_str());
                }
                else if (k.camp.empty())
                    err = "no_campaign_save";
                else if (k.data.empty() || !boot_guid_ok(k.guid))
                    err = "bad_save_or_guid";
                else if (!g_bootIo.stopping.load(std::memory_order_acquire))
                {
                    std::wstring dataDir = clientDir + L"Data\\";
                    CreateDirectoryW(clientDir.c_str(), nullptr);
                    CreateDirectoryW(dataDir.c_str(), nullptr);
                    bool wOk = s2m_wpkg::write_atomic(dataDir + nola::utf::u2w(k.guid) + L".sav", k.data);
                    if (wOk && !k.newestGuid.empty() && k.newestGuid != k.guid && boot_guid_ok(k.newestGuid))
                        wOk = s2m_wpkg::write_atomic(dataDir + nola::utf::u2w(k.newestGuid) + L".sav", k.data);
                    if (wOk)
                        wOk = s2m_wpkg::write_atomic(clientDir + L"CampaignsSave.sav", k.camp);
                    if (!wOk)
                        err = "write_client_store_failed";
                    else
                    {
                        ok = true;
                        guid = k.guid;
                        newestGuid = k.newestGuid;
                        campBytes = k.camp.size();
                        savBytes = k.data.size();
                    }
                }
            }
            catch (...)
            {
                ok = false;
                err = "exception";
            }
            if (g_bootIo.stopping.load(std::memory_order_acquire))
                return;
            x0::post([ok, err, guid, newestGuid, campBytes, savBytes, reqId, gen, workerId] {
                std::thread doneTh;
                {
                    std::lock_guard<std::mutex> lk(g_bootIo.mu);
                    if (g_bootIo.id == workerId)
                        doneTh = std::move(g_bootIo.th);
                }
                if (doneTh.joinable())
                    doneTh.join();
                if (!g_boot.on || g_boot.gen != gen || g_boot.clickGen != g_clicks.load() ||
                    g_mode != nola::Mode::join || pawn())
                {
                    if (g_boot.on && g_boot.gen == gen)
                        join_bootstrap_cancel("aborted_after_write");
                    return;
                }
                if (!ok)
                {
                    std::string name = g_boot.name;
                    int n = g_boot.n;
                    int max = g_boot.max;
                    x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=%s id=%s", lf_q(err).c_str(),
                             reqId.c_str());
                    join_bootstrap_cancel("write_failed");
                    popup(tx(nola_text::T::popup_title_join),
                          nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
                    return;
                }
                x0::logf("menu.join_bootstrap act=written guid=%s newest=%s camp_b=%zu sav_b=%zu", guid.c_str(),
                         newestGuid.empty() ? "-" : newestGuid.c_str(), campBytes, savBytes);
                if (!s2m_csave::reread_active())
                {
                    std::string name = g_boot.name;
                    int n = g_boot.n;
                    int max = g_boot.max;
                    x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=reread_failed id=%s", reqId.c_str());
                    join_bootstrap_cancel("reread_failed");
                    popup(tx(nola_text::T::popup_title_join),
                          nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
                    return;
                }
                x0::after(x0::Mod::session, 0.25, [gen] { join_bootstrap_wait_index(gen, 20); });
            });
        });
        std::thread toJoin;
        {
            std::lock_guard<std::mutex> lk(g_bootIo.mu);
            if (g_bootIo.stopping.load(std::memory_order_acquire))
                toJoin = std::move(nw);
            else
                g_bootIo.th = std::move(nw);
        }
        if (toJoin.joinable())
            toJoin.join();
        return;
    }
    if (now - g_boot.waitBase > x0::fd("lsholdwait", 120))
    {
        std::string name = g_boot.name;
        int n = g_boot.n;
        int max = g_boot.max;
        x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=timeout id=%s", g_boot.reqId.c_str());
        join_bootstrap_cancel("timeout");
        popup(tx(nola_text::T::popup_title_join), nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
        return;
    }
    x0::after(x0::Mod::session, 0.25, [gen] { join_bootstrap_poll(gen); });
}

void join_bootstrap_start(const std::string &name, int n, int max)
{
    if (g_boot.on)
        join_bootstrap_cancel("restart");
    const std::wstring &br = x0::bridge_dir();
    std::wstring clientDir;
    if (br.empty() || !s2m_csave::active_store_dir(clientDir) || clientDir.empty())
    {
        x0::log(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=no_dirs");
        popup(tx(nola_text::T::popup_title_join), nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
        return;
    }
    std::string reqId = s2m_wpkg::world_id(boot_epoch_ms());
    if (!s2n_join_api_want(&br, &reqId))
    {
        x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap ok=0 why=want_fail id=%s", reqId.c_str());
        popup(tx(nola_text::T::popup_title_join), nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
        return;
    }
    g_boot = JoinBoot{};
    g_boot.on = true;
    g_boot.gen = ++g_bootSeq;
    g_boot.clickGen = g_clicks.load();
    g_boot.reqId = reqId;
    g_boot.name = name;
    g_boot.n = n;
    g_boot.max = max;
    g_boot.t0 = x0::now();
    g_boot.waitBase = g_boot.t0;
    g_boot.logAt = -1e9;
    g_boot.writing = false;
    say(nola::fmt(tx(nola_text::T::say_joining), name, n, max), 30);
    x0::logf("menu.join_bootstrap act=start id=%s name=%s", reqId.c_str(), lf_q(name).c_str());
    int gen = g_boot.gen;
    x0::after(x0::Mod::session, 0.25, [gen] { join_bootstrap_poll(gen); });
}

void join_continue(std::string name, int n, int max, int tries, int clickGen)
{
    if (g_mode != nola::Mode::join || clickGen != g_clicks.load() || pawn())
        return;
    if (!x0::save_store_ready() && tries > 0)
    {
        nola::diag::note("C5|continue|" + name, "store_not_ready", x0::now(), [&] {
            return "menu.join_wait why=store_not_ready name=" + lf_q(name) + " tries=" + std::to_string(tries);
        });
        x0::after(x0::Mod::session, 0.25,
                  [name, n, max, tries, clickGen] { join_continue(name, n, max, tries - 1, clickGen); });
        return;
    }
    const double now = x0::now();
    const double waitT0 = g_joinAt >= 0 ? g_joinAt : now;
    if (menu_host_lost())
    {
        x0::logf(x0::LogLevel::Warn, "menu.join_continue ok=0 why=host_left name=%s %s", lf_q(name).c_str(),
                 host_lost_diag().c_str());
        park_at_menu("host_left", false);
        popup(tx(nola_text::T::popup_title_join), tx(nola_text::T::popup_fail) + " (host disconnected)");
        return;
    }
    bool advWait = false;
    if (menu_host_wait(now, waitT0, advWait))
    {
        if (now >= g_joinWaitLogAt)
        {
            g_joinWaitLogAt = now + 10.0;
            x0::logf("menu.join_wait why=%s name=%s msg=\"Waiting for Host to finish loading...\"",
                     advWait ? "adv_not_ready" : "host_loading", lf_q(name).c_str());
        }
        say(nola_text::fmt(tx(nola_text::T::ls_wait_host),
                           {{"s", std::to_string((long long)std::llround(now - waitT0))}}),
            10);
        x0::after(x0::Mod::session, 0.25,
                  [name, n, max, tries, clickGen] { join_continue(name, n, max, tries, clickGen); });
        return;
    }
    if (!x0::save_store_ready())
        x0::log(x0::LogLevel::Warn, "menu.join_continue ok=0 why=store_timeout wait_s=10");
    else
        refresh_menu("join");
    int hs = x0::save_store_has_save();
    if (hs == 0)
    {
        if (x0::fi("lshold", 1) == 1 && x0::fi("sxjoin", 1) == 1 && x0::fi("wpkg", 1) == 1)
        {
            const bool storeReady = x0::save_store_ready();
            const csx::Store curStore = s2m_csave::active_store();
            if (storeReady && curStore == csx::Store::coop_client)
            {
                join_bootstrap_start(name, n, max);
                return;
            }
            x0::logf(x0::LogLevel::Warn, "menu.join_bootstrap act=skip why=store_not_coop_client ready=%d store=%d",
                     storeReady ? 1 : 0, (int)curStore);
        }
        else
            x0::log("menu.join_continue act=skip_continue why=no_coop_save");
    }
    else if (hs < 0)
        x0::log(x0::LogLevel::Warn, "menu.join_continue act=skip_continue why=store_unknown hs=-1");
    if (g_cont.valid() && hs == 1)
    {
        void **vt = nullptr;
        ExecFn f = nullptr;
        int64_t o = (int64_t)g_cont.address();
        if (rd_seh(reinterpret_cast<void *>(o), &vt, 8) && vt && rd_seh(vt + kExec, &f, 8) && f)
        {
            say(nola::fmt(tx(nola_text::T::say_joining), name, n, max), 10);
            bool ok = exec_seh(f, o);
            x0::logf("menu.join_continue ok=%d act=stock_continue", ok ? 1 : 0);
            if (ok)
            {
                s2m_lshold::prefetch();
                return;
            }
        }
    }
    popup(tx(nola_text::T::popup_title_join), nola::fmt(tx(nola_text::T::popup_joined_nosave), name, n, max));
}

bool begin_join(const std::string &ip, int port, const std::string &name, int n, int max, uint64_t lobby,
                const char *via, bool fromSteam, bool hostReady = true)
{
    if (g_boot.on)
        join_bootstrap_cancel("begin_join");
    std::string why;
    if (!s2r::x0_session(2, ip, port, why))
    {
        g_mode = default_mode();
        relabel(MenuBtn::Join);
        if (!host_default_on())
            relabel(MenuBtn::Host);
        popup(tx(nola_text::T::popup_title_join), tx(nola_text::T::popup_fail) + " (" + why + ")");
        return false;
    }
    g_forcedOff = false;
    g_mode = nola::Mode::join;
    g_relay = true;
    g_hostFailWorld = false;
    g_joinAt = x0::now();
    g_peerSeen = false;
    g_joinHostReady = hostReady;
    g_joinFromSteam = fromSteam;
    g_joinHostLeft = false;
    g_joinWaitLogAt = -1e9;
    s2r::Stats st;
    g_full0 = s2r::x0_stats(st) ? st.full_rx : 0;
    g_fullN = n;
    g_fullMax = max;
    if (!fromSteam)
        x0::write_text(last_file(), ip + ":" + std::to_string(port) + "\n");
    relabel(MenuBtn::Join);
    if (!host_default_on())
        relabel(MenuBtn::Host);
    if (fromSteam)
        x0::logf("menu.join via=steam name=%s lobby=%llu players=%d max=%d ready=%d reason=%s", lf_q(name).c_str(),
                 (unsigned long long)lobby, n, max, hostReady ? 1 : 0, lf_q(via).c_str());
    else
        x0::logf("menu.join via=lan name=%s ip=%s port=%d players=%d max=%d ready=%d reason=%s", lf_q(name).c_str(),
                 ip.c_str(), port, n, max, hostReady ? 1 : 0, lf_q(via).c_str());
    s2m_csave::want_store(csx::Store::coop_client);
    join_continue(name, n, max, 40, g_clicks.load());
    return true;
}

void join_result(const Scan &s, int gen)
{
    g_busy = false;
    if (gen != g_clicks.load() || pawn())
    {
        x0::logf("menu.scan_discard why=stale gen=%d cur=%d pawn=%d", gen, g_clicks.load(), pawn() ? 1 : 0);
        return;
    }
    std::string list;
    for (auto &h : s.hosts)
        list += (list.empty() ? "" : ",") + h.name + "@" + h.addr() + "(" + std::to_string(h.n) + "/" +
                std::to_string(h.max) + (h.hub ? ",hub" : "") + ")";
    x0::logf("menu.scan port=%d hosts=%d list=%s err=%s", s.port, (int)s.hosts.size(),
             list.empty() ? "none" : lf_q(list).c_str(), s.err.empty() ? "none" : lf_q(s.err).c_str());
    nola::diag::note("C5|join|" + std::to_string(g_clicks.load()),
                     "hosts=" + std::to_string((int)s.hosts.size()) + (s.err.empty() ? "" : "/error"), x0::now(), [&] {
                         return "menu.scan_res gen=" + std::to_string(g_clicks.load()) +
                                " hosts=" + std::to_string((int)s.hosts.size()) +
                                (s.err.empty() ? std::string() : " err=" + lf_q(s.err));
                     });
    nola::Pick pk = nola::choose(s.hosts, s.pref);
    if (pk.why == nola::Why::none)
    {
        g_mode = default_mode();
        popup(tx(nola_text::T::popup_title_join), tx(nola_text::T::popup_no_host));
        return;
    }
    if (pk.why == nola::Why::full)
    {
        g_mode = default_mode();
        const auto &h = s.hosts[0];
        popup(tx(nola_text::T::popup_title_join), nola::fmt(tx(nola_text::T::popup_full), h.name, h.n, h.max));
        return;
    }
    const auto &h = s.hosts[(size_t)pk.i];
    if (x0::fi("wirechk", 1) == 1 && !h.wire.empty())
    {
        const std::string localWire = nola::hash::self_build_id(x0::fs("build_md5", ""));
        if (!localWire.empty() && h.wire != localWire)
        {
            x0::logf(x0::LogLevel::Warn, "menu.wire_mismatch via=lan local=%s peer=%s host=%s", localWire.c_str(),
                     h.wire.c_str(), lf_q(h.name).c_str());
            g_mode = default_mode();
            const std::string wireMsg = tx(nola_text::T::wire_mismatch);
            x0::ui_msg("nola_wire", wireMsg, 10.0);
            if (!pawn())
                popup(tx(nola_text::T::popup_title_join), wireMsg);
            return;
        }
    }
    begin_join(h.ip, h.port, h.name, h.n, h.max, 0, "LAN", false, h.ready);
}

void start_join(const std::string &forced)
{
    if (g_busy)
    {
        nola::diag::note("C5|scan", "ignored_busy", x0::now(), [&] {
            return "menu.scan_skip why=busy gen=" + std::to_string(g_clicks.load()) +
                   (forced.empty() ? std::string() : " forced=" + lf_q(forced));
        });
        return;
    }
    g_busy = true;
    nola::diag::note("C5|scan", "start", x0::now(), [&] {
        return "menu.scan_start gen=" + std::to_string(g_clicks.load()) +
               (forced.empty() ? std::string() : " forced=" + lf_q(forced));
    });
    say(tx(nola_text::T::say_searching), 4);
    int gen = g_clicks.load();
    std::thread([forced, gen] {
        Scan s = scan_now(forced);
        x0::post([s, gen] { join_result(s, gen); });
    }).detach();
}

void steam_connect(const s2r::SteamNote &n)
{
    g_sjoinOn = false;
    begin_join("127.0.0.1", n.port, n.name, n.n, n.max, n.lobby, n.why.empty() ? "Steam" : n.why.c_str(), true,
               n.host_ready);
}

void steam_note(const s2r::SteamNote &n)
{
    using K = s2r::SteamNote::Kind;
    auto add_steam_peer = [](uint64_t id) {
        if (!id)
            return;
        for (int i = 0; i < g_steamPeerCount; ++i)
            if (g_steamPeers[i] == id)
                return;
        if (g_steamPeerCount < 4)
            g_steamPeers[g_steamPeerCount++] = id;
    };
    auto rm_steam_peer = [](uint64_t id) {
        for (int i = 0; i < g_steamPeerCount; ++i)
        {
            if (g_steamPeers[i] == id)
            {
                for (int j = i + 1; j < g_steamPeerCount; ++j)
                    g_steamPeers[j - 1] = g_steamPeers[j];
                if (g_steamPeerCount > 0)
                    g_steamPeers[--g_steamPeerCount] = 0;
                return;
            }
        }
    };
    if (n.kind == K::hosting || n.kind == K::joined)
    {
        if (n.lobby)
            g_steamLobby = n.lobby;
        if (n.kind == K::joined)
            add_steam_peer(n.id);
    }
    else if (n.kind == K::member_in)
        add_steam_peer(n.id);
    else if (n.kind == K::member_out)
        rm_steam_peer(n.id);
    else if (n.kind == K::closed || n.kind == K::host_left)
    {
        if (!n.lobby || n.lobby == g_steamLobby)
        {
            g_steamLobby = 0;
            g_steamPeerCount = 0;
            for (int i = 0; i < 4; ++i)
                g_steamPeers[i] = 0;
        }
        // A left lobby can never be reached again through its old loopback socket, so a cached
        // join target for it must not survive into the next Join click.
        if (g_sjoinOn && s2r::stale_join_target(g_sjoin.lobby, n.lobby, true))
        {
            g_sjoinOn = false;
            g_sjoin = {};
        }
    }
    if (n.kind == K::wire_mismatch || (n.kind == K::join_fail && n.code == s2r::steam::ENTER_WIRE_MISMATCH))
    {
        if (g_sfind)
            g_busy = false;
        g_sfind = false;
        if (g_mode != nola::Mode::join)
            g_mode = default_mode();
        const std::string wireMsg = tx(nola_text::T::wire_mismatch);
        x0::logf(x0::LogLevel::Warn, "menu.wire_mismatch via=steam code=%d lobby=%llu", n.code,
                 static_cast<unsigned long long>(n.lobby));
        x0::ui_msg("nola_wire", wireMsg, 10.0);
        if (!pawn())
            popup(tx(nola_text::T::popup_title_join), wireMsg);
        return;
    }
    std::string m = nola_steam::text(n, nola_text::cur(), x0::fi("steamdev", 0) == 1);
    x0::logf("menu.steam_note kind=%d name=%s lobby=%llu msg=%s", (int)n.kind, lf_q(n.name).c_str(),
             (unsigned long long)n.lobby, m.empty() ? "none" : lf_q(m).c_str());
    if (n.kind == K::closed && !n.why.empty())
        return; // our own lobby leave: the cached join target is dropped above, nothing to announce
    if (n.kind == K::host_left)
    {
        g_joinHostLeft = true;
        if (g_sjoinOn && s2r::stale_join_target(g_sjoin.lobby, n.lobby, true))
        {
            g_sjoinOn = false;
            g_sjoin = {};
        }
    }
    if (n.kind == K::none || n.kind == K::unavailable)
    {
        bool f = g_sfind;
        int fg = g_sfindGen;
        g_sfind = false;
        if (f)
        {
            g_busy = false;
            if (fg == g_clicks.load() && !pawn())
                start_join("");
        }
        return;
    }
    if (n.kind == K::join_fail)
    {
        if (g_sfind)
            g_busy = false;
        g_sfind = false;
        if (g_mode != nola::Mode::join)
            g_mode = default_mode();
        if (!pawn())
            popup(tx(nola_text::T::popup_title_join), m);
        else if (!m.empty())
            say(m, 8);
        return;
    }
    if (n.kind == K::join_deferred)
    {
        g_sdefer = n;
        g_sdeferOn = true;
        say(nola_steam::fill(tx(nola_text::T::steam_quit_to_join), n), 10);
        x0::logf("menu.steam_defer name=%s lobby=%llu why=hosting_active_peers", lf_q(n.name).c_str(),
                 (unsigned long long)n.lobby);
        return;
    }
    if (n.kind == K::joined)
    {
        if (g_sfind)
            g_busy = false;
        g_sfind = false;
        const std::string peer = "127.0.0.1:" + std::to_string(n.port);
        if (s2r::x0_session_peer() == peer)
            return;
        const bool world = pawn();
        const s2r::JoinRoute route =
            s2r::join_route(s2r::x0_session_mode(), s2r::x0_active_lobby(), n.lobby, world, g_sv.valid());
        if (route == s2r::JoinRoute::repoint)
        {
            // The Steam relay rebinds a fresh ephemeral loopback socket on every link start, so the
            // restored session must follow the new port instead of parking until the main menu.
            if (s2r::x0_repoint_peer("127.0.0.1", n.port, n.lobby))
            {
                g_mode = nola::Mode::join;
                g_relay = true;
                g_joinAt = x0::now();
                g_peerSeen = world;
                g_joinHostReady = n.host_ready;
                g_joinFromSteam = true;
                g_joinHostLeft = false;
                g_joinWaitLogAt = -1e9;
                s2r::Stats st;
                g_full0 = s2r::x0_stats(st) ? st.full_rx : 0;
                g_fullN = n.n;
                g_fullMax = n.max;
                if (g_sjoinOn && g_sjoin.lobby == n.lobby)
                {
                    g_sjoinOn = false;
                    g_sjoin = {};
                }
            }
            else
                x0::logf(x0::LogLevel::Warn, "net.hot_repoint ok=0 why=rejected port=%d lobby=%llu", n.port,
                         (unsigned long long)n.lobby);
            return;
        }
        if (route == s2r::JoinRoute::park)
        {
            g_sjoin = n;
            g_sjoinOn = true;
            if (world)
                say(nola_steam::fill(tx(nola_text::T::steam_quit_to_join), n), 10);
            x0::logf("menu.steam_wait name=%s lobby=%llu why=wait_main_menu", lf_q(n.name).c_str(),
                     (unsigned long long)n.lobby);
            return;
        }
        steam_connect(n);
        return;
    }
    // EOS players have to share the lobby code by hand, so only its hosting toast always shows.
    const bool eosHosting = n.kind == K::hosting && n.transport == s2r::SteamNote::Transport::eos;
    if ((n.kind == K::hosting || (n.kind == K::closed && !g_forcedOff)) && host_default_on() &&
        x0::fi("steamdev", 0) != 1 && !eosHosting)
        return;
    if (!m.empty())
    {
        if (n.kind == K::member_in || n.kind == K::member_out)
            x0::ui_msg("nola_member", m, 8);
        else
            say(m, 8);
    }
}

bool steam_join_click()
{
    if (g_busy)
        return true;
    if (!s2r::steam_find())
        return false;
    g_busy = true;
    g_sfind = true;
    g_sfindGen = g_clicks.load();
    g_sfindAt = x0::now();
    say(tx(nola_text::T::steam_searching), 4);
    return true;
}

// Finds the main-menu view again after a hot reload (the new DLL never saw the menu being built).
// `periodic` is the plain per-tick probe: it needs the build detour, stays silent during play, and logs
// why it found nothing at Info. The Steam-join wait passes false: it is waiting at the menu for a view
// to dial from, so every reason it cannot find one is a Warn. Each reason logs once per 30 s.
void hot_rediscover(const char *trigger, bool periodic)
{
    static double probeAt[2] = {-1e9, -1e9};
    const double now = x0::now();
    double &at = probeAt[periodic ? 1 : 0];
    if (now - at < 1.0)
        return;
    at = now;
    uint8_t fst = 0xff;
    const bool flowRead = rd_seh(exe() + kFlowState, &fst, 1);
    const char *why = nullptr;
    if (!F_menu.on())
        why = "menu_off";
    else if (periodic && !g_det)
        why = "no_detour";
    else if (periodic && g_world)
        why = "world";
    else if (pawn())
        why = "pawn";
    else if (flowRead && fst != kFlowMainMenu)
        why = "flow_state";
    if (periodic && why && (!F_menu.on() || pawn() || g_world))
        return;
    int views = 0;
    if (!why)
    {
        why = "no_view";
        for (const x0::Ref &sv : x0::all_of(L"MainMenuSubView", 0.0))
        {
            if (!sv.valid() || !x0::is_a(sv, L"MainMenuSubView"))
                continue;
            ++views;
            if (!x0::call_b(sv, L"IsInViewport", false))
            {
                why = "not_in_viewport";
                continue;
            }
            g_sv = sv;
            x0::logf("menu.hot_rediscover ok=1 sv=0x%llx trigger=%s", static_cast<unsigned long long>(sv.address()),
                     trigger);
            refresh_menu("hot_rediscover", true);
            return;
        }
    }
    x0::log_everyf(periodic ? x0::LogLevel::Info : x0::LogLevel::Warn, std::string("menu.hot_rediscover.") + why, 30.0,
                   "menu.hot_rediscover ok=0 why=%s trigger=%s views=%d flow=%d det=%d world=%d", why, trigger, views,
                   flowRead ? static_cast<int>(fst) : -1, g_det ? 1 : 0, g_world ? 1 : 0);
}

void steam_tick()
{
    if (g_sjoinOn && !pawn() && !g_sv.valid())
        hot_rediscover("steam_tick", false);
    if (g_sfind && x0::now() - g_sfindAt > 20)
    {
        x0::log("menu.steam_timeout wait_s=20 act=lan_fallback");
        int fg = g_sfindGen;
        g_sfind = false;
        g_busy = false;
        if (fg == g_clicks.load() && !pawn())
            start_join("");
    }
    if (g_sjoinOn && !pawn() && g_sv.valid())
    {
        if (g_sjoin.lobby != 0 && s2r::steam_lobby_id() != g_sjoin.lobby)
        {
            // The Steam link no longer sits in the cached lobby, so its loopback socket is dead;
            // force a fresh Steam lobby join instead of dialing the old port.
            x0::logf("menu.steam_wait act=drop why=lobby_gone lobby=%llu", (unsigned long long)g_sjoin.lobby);
            g_sjoinOn = false;
            g_sjoin = {};
            return;
        }
        steam_connect(g_sjoin);
    }
}

void on_click(MenuBtn which)
{
    int n = ++g_clicks;
    const char *btn = menu_btn_name(which);
    x0::logf("menu.click btn=%s n=%d mode=%s", btn, n, nola::mode_name(g_mode));
    nola::diag::note("C5|click|" + std::to_string(n), std::string(btn) + "/" + nola::mode_name(g_mode), x0::now(), [&] {
        return "menu.click_diag n=" + std::to_string(n) + " btn=" + std::string(btn) +
               " mode=" + nola::mode_name(g_mode);
    });
    if (!x0::port(x0::Mod::session))
        g_toggle.done();
    if (!g_toggle.accept())
    {
        x0::logf("menu.click_skip btn=%s why=toggle_busy", btn);
        return;
    }
    nola::Step st = nola::click(g_mode, static_cast<int>(which));
    if (which == MenuBtn::Host)
    {
        if (st.disarm)
        {
            if (host_default_on())
                g_forcedOff = true;
            park_at_menu("host_reclicked", false, false);
            g_toggle.begin();
            relabel(MenuBtn::Host);
            settle("host_reclicked",
                   [] { popup(tx(nola_text::T::popup_title_host), tx(nola_text::T::popup_host_off)); });
            return;
        }
        if (st.end_first)
            park_at_menu("host_while_joining", false, false);
        g_forcedOff = false;
        g_toggle.begin();
        g_mode = nola::Mode::host;
        g_world = false;
        g_relay = false;
        g_hostFailWorld = false;
        if (x0::fi("menurole", 1) == 1)
            x0::post([] {
                if (g_mode == nola::Mode::host)
                    x0::set_session_role("host", "menu_host_click");
            });
        s2m_csave::want_store(host_store());
        relabel(MenuBtn::Host);
        settle("host_entry", [] {
            if (g_mode == nola::Mode::host)
                popup(tx(nola_text::T::popup_title_host),
                      tx(x0::save_store_has_save() == 0 ? nola_text::T::popup_host_armed_new
                                                        : nola_text::T::popup_host_armed));
        });
        return;
    }
    if (st.disarm)
    {
        park_at_menu("join_reclicked", false, false);
        g_toggle.begin();
        relabel(MenuBtn::Join);
        settle("join_reclicked", [] {
            popup(tx(nola_text::T::popup_title_join),
                  tx(host_default_on() ? nola_text::T::popup_join_off_host : nola_text::T::popup_join_off));
        });
        return;
    }
    if (st.end_first)
    {
        if (!host_default_on())
            park_at_menu("join_while_hosting", false, true);
        else if (s2r::x0_session_mode() != 0 || g_relay)
        {
            std::string w;
            s2r::x0_session(0, "", 0, w);
            g_relay = false;
            g_world = false;
            g_hostFailWorld = false;
            s2r::steam_set_live_peer(false);
        }
    }
    if (!steam_join_click())
        start_join("");
}

bool pawn()
{
    return x0::first_of(L"BP_Stalker2Character_C").valid();
}

bool call_flow_seh(int64_t gf, uint8_t req)
{
    if (!gf)
        return false;
    FlowFn fn = g_flowTramp ? reinterpret_cast<FlowFn>(g_flowTramp) : reinterpret_cast<FlowFn>(exe() + kFlow);
    __try
    {
        fn(gf, req);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

void go_to_main_menu_for_rejoin()
{
    bool ok = call_flow_seh(g_flowObj, kFlowMainMenu);
    if (!ok)
    {
        x0::Ref ps = x0::first_of(L"PresentationSubsystem");
        ok = ps && x0::call0(ps, L"GoToMainMenu");
        x0::logf("menu.hot_rejoin act=go_main_menu via=presentation ok=%d", ok ? 1 : 0);
    }
    else
    {
        x0::logf("menu.hot_rejoin act=go_main_menu via=flow obj=0x%llx ok=1",
                 static_cast<unsigned long long>(g_flowObj));
    }
}

uint64_t parse_lobby_from_status()
{
    std::string st = s2r::steam_status();
    size_t p = st.find("lobby=");
    if (p == std::string::npos)
        return 0;
    return std::strtoull(st.c_str() + p + 6, nullptr, 10);
}

void tick()
{
    if (!g_det && !g_tried)
        return;
    if (g_rejoin.on)
    {
        if (!pawn() && g_sv.valid())
        {
            RejoinPending r = g_rejoin;
            g_rejoin = RejoinPending{};
            x0::logf("menu.hot_rejoin act=execute steam=%d lobby=%llu peer=%s:%d", r.fromSteam ? 1 : 0,
                     static_cast<unsigned long long>(r.lobby), r.ip.c_str(), r.port);
            if (r.fromSteam && r.lobby != 0)
                s2r::steam_join(r.lobby);
            else if (!r.ip.empty() && r.port > 0)
                begin_join(r.ip, r.port, r.name.empty() ? std::string("host") : r.name, r.n > 0 ? r.n : 1,
                           r.max > 0 ? r.max : 2, 0, "hot_rejoin", false, true);
            return;
        }
        if (x0::now() - g_rejoin.at > 30.0)
        {
            g_rejoin.on = false;
            x0::log(x0::LogLevel::Warn, "menu.hot_rejoin ok=0 why=main_menu_timeout");
        }
    }
    {
        s2r::Stats wst;
        if (s2r::x0_stats(wst))
        {
            if (wst.wire_retrying)
            {
                if (!g_wireRetryShown)
                {
                    g_wireRetryShown = true;
                    g_wireMisShown = false;
                    x0::logf("menu.wire_retry age_s=%.1f peer=%s", wst.wire_retry_age,
                             wst.wire_peer.empty() ? "-" : wst.wire_peer.c_str());
                }
                const int rem = std::max(1, static_cast<int>(std::ceil(120.0 - wst.wire_retry_age)));
                x0::ui_msg("nola_wire", nola_text::fmt(tx(nola_text::T::wire_retry), {{"s", std::to_string(rem)}}),
                           4.0);
                s2r::steam_set_hot_retry(true);
            }
            else if (wst.wire_mismatch)
            {
                g_wireRetryShown = false;
                if (!g_wireMisShown)
                {
                    g_wireMisShown = true;
                    x0::logf(x0::LogLevel::Warn, "menu.wire_mismatch via=relay mode=%s peer=%s",
                             nola::mode_name(g_mode), wst.wire_peer.empty() ? "-" : wst.wire_peer.c_str());
                }
                const std::string wireMsg = tx(nola_text::T::wire_mismatch);
                x0::ui_msg("nola_wire", wireMsg, 10.0);
                if (g_mode == nola::Mode::join)
                {
                    park_at_menu("wire_mismatch", false, !pawn());
                    if (!pawn())
                        popup(tx(nola_text::T::popup_title_join), wireMsg);
                    return;
                }
            }
            else
            {
                if (g_wireRetryShown && wst.wire_hello_ok)
                {
                    g_wireRetryShown = false;
                    g_wireMisShown = false;
                    x0::screen_text_clear("nola_wire");
                    s2r::steam_set_hot_retry(false);
                    x0::log("menu.wire_ok act=resumed");
                }
                else if (!wst.wire_mismatch)
                {
                    g_wireMisShown = false;
                }
            }
        }
    }
    s2r::steam_set_live_peer(x0::coop());
    if (!g_sv.valid())
        hot_rediscover("tick", true);
    if (g_title.valid() || g_titleOv.valid() || (g_sv.valid() && g_titleErrs < 5))
        ensure_title();
    steam_tick();
    if (x0::ui_session_blocked())
    {
        if (!pawn())
            g_noPawnSeen = true;
        else if (g_noPawnSeen)
        {
            g_noPawnSeen = false;
            x0::ui_session_begin();
        }
    }
    if (g_mode == nola::Mode::none)
        return;
    bool pw = pawn();
    if (pw && !g_world)
    {
        g_world = true;
        x0::logf("menu.world_load mode=%s", nola::mode_name(g_mode));
    }
    if (!g_relay && s2r::x0_active() &&
        ((g_mode == nola::Mode::host && s2r::x0_session_mode() == 1) ||
         (g_mode == nola::Mode::join && s2r::x0_session_mode() == 2)))
    {
        g_relay = true;
    }
    if (g_mode == nola::Mode::host && g_world && !g_relay && !g_hostFailWorld)
    {
        std::string why;
        g_relay = s2r::x0_session(1, "", 0, why);
        if (g_relay)
        {
            say(tx(host_default_on() ? nola_text::T::say_host_ready : nola_text::T::say_host_open),
                host_default_on() ? 4 : 8);
        }
        else
        {
            g_hostFailWorld = true;
            x0::logf(x0::LogLevel::Warn, "menu.host_relay ok=0 why=%s", lf_q(why).c_str());
            say(nola::fmt(tx(nola_text::T::say_fail), "", 0, 0, why), 8);
            if (!host_default_on())
                park_at_menu("host_relay_failed", false, true);
        }
        return;
    }
    if (g_mode == nola::Mode::join && g_relay)
    {
        s2r::Stats st;
        if (s2r::x0_stats(st) && st.full_rx > g_full0)
        {
            say(nola::fmt(tx(nola_text::T::say_full), "host", g_fullN, g_fullMax), 10);
            x0::log("menu.join_full ok=0 why=host_full");
            park_at_menu("host_full", false, true);
            return;
        }
        if (!g_peerSeen && x0::coop())
        {
            g_peerSeen = true;
            x0::logf("menu.peer_up elapsed_s=%.1f", x0::now() - g_joinAt);
        }
        if (!g_peerSeen && g_world && x0::now() - g_joinAt > 60)
        {
            g_peerSeen = true;
            say(tx(nola_text::T::say_no_answer), 10);
            x0::log(x0::LogLevel::Warn, "menu.peer_timeout wait_s=60 act=still_trying");
        }
    }
}

void world_exit(uint8_t from)
{
    ++g_exits;
    x0::logf("menu.world_exit n=%d req=%d from=%d mode=%s store=%s", g_exits, (int)kFlowMainMenu, (int)from,
             nola::mode_name(g_mode), store_name(s2m_csave::active_store()));
    x0::save_store_world_exit();
    if (x0::is_host())
        s2m_save_host_session_end();
    ui_end();
    park_at_menu("world_exit", true, false);
    if (g_sdeferOn)
    {
        uint64_t lb = g_sdefer.lobby;
        g_sdeferOn = false;
        s2r::steam_join(lb);
    }
}

void flow_detour(int64_t gf, uint8_t req)
{
    if (gf)
        g_flowObj = gf;
    FlowFn orig = reinterpret_cast<FlowFn>(g_flowTramp);
    bool leave = false;
    uint8_t from = 0xff;
    try
    {
        leave = req == kFlowMainMenu && F_exit.on() && x0::on_game_thread() &&
                x0::first_of(L"BP_Stalker2Character_C").valid();
        rd_seh(exe() + kFlowState, &from, 1);
    }
    catch (...)
    {
        leave = false;
    }
    if (leave)
        s2m_lockbehind_world_exit();
    orig(gf, req);
    if (!leave)
        return;
    try
    {
        world_exit(from);
    }
    catch (const std::exception &e)
    {
        x0::logf(x0::LogLevel::Error, "menu.world_exit_err err=%s", lf_q(e.what()).c_str());
    }
    catch (...)
    {
        x0::log(x0::LogLevel::Error, "menu.world_exit_err err=exception");
    }
}

void install_flow()
{
    if (g_flowDet || g_flowTried)
        return;
    g_flowTried = true;
    uint8_t *b = exe();
    if (!eq_seh(b + kFlow, kFlowSig, sizeof kFlowSig))
    {
        x0::log(x0::LogLevel::Warn, "menu.flow_install ok=0 why=sig_mismatch rva=0x346b32e");
        return;
    }
    g_flowDet = new x0::hot::Detour((uint64_t)(b + kFlow), (uint64_t)&flow_detour, &g_flowTramp);
    if (!g_flowDet->hook())
    {
        delete g_flowDet;
        g_flowDet = nullptr;
        g_flowTramp = 0;
        x0::log(x0::LogLevel::Warn, "menu.flow_install ok=0 why=detour_failed rva=0x346b32e");
        return;
    }
    x0::logf("menu.flow_install ok=1 rva=0x346b32e req=%d csexit=%lld", (int)kFlowMainMenu, (long long)F_exit.i());
}

void install()
{
    install_flow();
    if (g_det || g_tried)
        return;
    g_tried = true;
    uint8_t *b = exe();
    if (!eq_seh(b + kBuild, kBuildSig, sizeof kBuildSig) || !eq_seh(b + kWeakGet, kWeakSig, sizeof kWeakSig))
    {
        x0::log(x0::LogLevel::Warn, "menu.install ok=0 why=sig_mismatch rva=0x33319a4");
        return;
    }
    g_sigName = eq_seh(b + kSetName, kNameSig, sizeof kNameSig);
    g_sigRefresh = eq_seh(b + kRefresh, kRefreshSig, sizeof kRefreshSig);
    g_det = new x0::hot::Detour((uint64_t)(b + kBuild), (uint64_t)&build_detour, &g_tramp);
    if (!g_det->hook())
    {
        delete g_det;
        g_det = nullptr;
        g_tramp = 0;
        x0::log(x0::LogLevel::Warn, "menu.install ok=0 why=detour_failed rva=0x33319a4");
        return;
    }
    x0::logf("menu.install ok=1 rva=0x33319a4 joinmenu=%lld relabel=%d refresh=%d csmenu=%lld", (long long)F_menu.i(),
             g_sigName ? 1 : 0, g_sigRefresh ? 1 : 0, (long long)F_refresh.i());
}

std::string status_line()
{
    return std::string("nola mode=") + nola::mode_name(g_mode) + " role=" + x0::role() + " boot=" + x0::boot_role() +
           " menurole=" + std::to_string(x0::fi("menurole", 1)) + " world=" + (g_world ? "1" : "0") +
           " relay=" + (g_relay ? "1" : "0") + " builds=" + std::to_string(g_builds) +
           " added=" + std::to_string(g_added) + " refreshes=" + std::to_string(g_refreshes) +
           " clicks=" + std::to_string(g_clicks.load()) + " title=" + (g_title.valid() ? "1" : "0") + " titlepos=" +
           (g_title.valid() ? (g_titleSrc == 2   ? "badge"
                               : g_titleSrc == 1 ? "last"
                                                 : "stock")
                            : "-") +
           " name=" + lf_q(s2m_session::local_name()) + " peer=" + s2r::x0_session_peer();
}

std::string status_text()
{
    const std::string peer = s2r::x0_session_peer();
    const std::string localName = s2m_session::local_name();
    const std::string localNameSrc = s2m_session::local_name_source();
    std::string out = std::string("NOLA status: mode=") + nola::mode_name(g_mode) + " role=" + x0::role() +
                      " pid=" + std::to_string(x0::my_pid()) + " name=" + localName + " (" + localNameSrc + ")\n" +
                      "  world=" + (g_world ? "1" : "0") + " relay=" + (g_relay ? "1" : "0") +
                      " peer=" + (peer.empty() ? "-" : peer);
    int n = x0::hub() ? x0::views() : 1;
    std::vector<std::string> rows;
    for (int v = 0; v < n; ++v)
    {
        const x0::Peer &p = x0::peer(v);
        const x0::Snap &s = x0::remote(v);
        if (p.state == x0::Peer::none && !s.ok)
            continue;
        int pid = x0::view_pid(v);
        if (pid < 0)
            pid = p.pid;
        const char *st = p.state == x0::Peer::up ? "up" : (p.state == x0::Peer::silent ? "silent" : "none");
        const std::string pnm = s2m_session::peer_name(v);
        const std::string qnm = pnm.empty() ? std::string("-") : lf_q(pnm);
        char buf[340];
        if (s.ok && s.has_pos)
            std::snprintf(buf, sizeof buf, "  peer[%d]: pid=%d role=%s name=%s sid=%s state=%s pos=%.0f,%.0f,%.0f", v,
                          pid, p.role.empty() ? (pid == 0 ? "host" : "client") : p.role.c_str(), qnm.c_str(),
                          p.sid.empty() ? "-" : p.sid.c_str(), st, s.x, s.y, s.z);
        else
            std::snprintf(buf, sizeof buf, "  peer[%d]: pid=%d role=%s name=%s sid=%s state=%s pos=-", v, pid,
                          p.role.empty() ? (pid == 0 ? "host" : "client") : p.role.c_str(), qnm.c_str(),
                          p.sid.empty() ? "-" : p.sid.c_str(), st);
        rows.emplace_back(buf);
    }
    if (rows.empty())
        out += " peers=0";
    else
        for (const auto &r : rows)
            out += "\n" + r;
    return out;
}

std::string cmd(const std::vector<std::string> &a)
{
    std::string v = a.size() > 1 ? a[1] : "status";
    for (char &ch : v)
        ch = (char)std::tolower((unsigned char)ch);
    if (v == "host")
    {
        g_forcedOff = false;
        if (!host_default_on())
        {
            on_click(MenuBtn::Host);
            return status_line();
        }
        if (g_mode == nola::Mode::join)
        {
            park_at_menu("console_host", false, false);
        }
        else
        {
            g_mode = nola::Mode::host;
            g_hostFailWorld = false;
            s2m_csave::want_store(default_host_store());
            relabel(MenuBtn::Join);
        }
        return status_line();
    }
    if (v == "join")
    {
        if (g_mode == nola::Mode::join)
            on_click(MenuBtn::Join);
        else
        {
            if (!x0::port(x0::Mod::session))
                g_toggle.done();
            if (!g_toggle.accept())
                return "co-op switch still running";
            if (g_mode == nola::Mode::host)
            {
                if (!host_default_on())
                    park_at_menu("console_join_while_hosting", false, true);
                else if (s2r::x0_session_mode() != 0 || g_relay)
                {
                    std::string w;
                    s2r::x0_session(0, "", 0, w);
                    g_relay = false;
                    g_world = false;
                    g_hostFailWorld = false;
                    s2r::steam_set_live_peer(false);
                }
            }
            std::string f = a.size() > 2 ? a[2] : "";
            if (f.empty())
            {
                if (!steam_join_click())
                    start_join("");
            }
            else
                start_join(f);
        }
        return status_line();
    }
    if (v == "off")
    {
        force_off("console_off");
        return status_line();
    }
    if (v == "scan")
    {
        std::thread([f = a.size() > 2 ? a[2] : std::string()] {
            Scan s = scan_now(f);
            std::string l;
            for (auto &h : s.hosts)
                l += (l.empty() ? "" : ",") + h.name + "@" + h.addr() + "(" + std::to_string(h.n) + "/" +
                     std::to_string(h.max) + "," + std::to_string((int)h.ms) + "ms)";
            x0::logf("menu.scan port=%d hosts=%d list=%s err=%s", s.port, (int)s.hosts.size(),
                     l.empty() ? "none" : lf_q(l).c_str(), s.err.empty() ? "none" : lf_q(s.err).c_str());
        }).detach();
        return "scan started";
    }
    return status_line();
}

void menu_init()
{
    x0::hot::handoff::register_capturer([](x0::hot::HotSessionHandoff &h) {
        const bool active = (g_mode != nola::Mode::none) && (g_relay || g_world || s2r::x0_session_mode() != 0);
        if (active)
        {
            h.active = true;
            if (h.role.empty())
                h.role = (g_mode == nola::Mode::host) ? "host" : "client";
        }
        h.world_loaded = g_world || pawn();
        h.force_rejoin = x0::fi("hotrejoin", 0) == 1;
        h.flow_obj = static_cast<uint64_t>(g_flowObj);
        h.steam_lobby = g_steamLobby ? g_steamLobby : parse_lobby_from_status();
        h.steam_peer_count = g_steamPeerCount;
        for (int i = 0; i < 4; ++i)
            h.steam_peer_ids[i] = g_steamPeers[i];
    });
    x0::own_tag(x0::Mod::session, "HRJ", []() -> std::string {
        if (g_mode == nola::Mode::host && g_hrjTxEpoch > 0 && x0::now() <= g_hrjTxUntil)
            return std::to_string(g_hrjTxEpoch);
        return {};
    });
    x0::on_tag(x0::Mod::session, "HRJ", [](std::string_view val, const x0::Snap &) {
        if (g_mode != nola::Mode::join || val.empty() || !g_world || !pawn() || g_rejoin.on)
            return;
        uint32_t ep = static_cast<uint32_t>(std::strtoul(std::string(val).c_str(), nullptr, 10));
        if (ep == 0 || ep <= g_hrjRxEpoch)
            return;
        g_hrjRxEpoch = ep;
        std::string sp = s2r::x0_session_peer();
        std::string ip;
        int port = 0;
        size_t col = sp.rfind(':');
        if (col != std::string::npos)
        {
            ip = sp.substr(0, col);
            port = std::atoi(sp.substr(col + 1).c_str());
        }
        g_rejoin = RejoinPending{true, g_steamLobby != 0, g_steamLobby, ip, port, "host", 1, 2, x0::now()};
        x0::logf("menu.hot_rejoin act=hrj_tag epoch=%u lobby=%llu peer=%s:%d", ep,
                 static_cast<unsigned long long>(g_steamLobby), ip.c_str(), port);
        go_to_main_menu_for_rejoin();
    });
    const auto &h = x0::hot::handoff::take();
    if (h.flow_obj != 0)
        g_flowObj = static_cast<int64_t>(h.flow_obj);
    if (h.steam_lobby != 0)
        g_steamLobby = h.steam_lobby;
    g_steamPeerCount = std::clamp(h.steam_peer_count, 0, 4);
    for (int i = 0; i < 4; ++i)
        g_steamPeers[i] = h.steam_peer_ids[i];
    if (h.active)
    {
        g_forcedOff = false;
        g_mode = h.role == "host" ? nola::Mode::host : h.role == "client" ? nola::Mode::join : default_mode();
        g_world = h.world_loaded;
        g_relay = s2r::x0_active();
        if (g_mode == nola::Mode::host && h.force_rejoin && h.hot_epoch > 0)
        {
            g_hrjTxEpoch = h.hot_epoch;
            g_hrjTxUntil = x0::now() + 15.0;
        }
        if (g_mode == nola::Mode::join)
        {
            g_joinAt = x0::now();
            g_joinFromSteam = (h.steam_lobby != 0);
            g_peerSeen = h.world_loaded;
            if (h.force_rejoin && h.world_loaded)
            {
                g_rejoin = RejoinPending{true, h.steam_lobby != 0, h.steam_lobby, h.ip_peer, h.ip_port, "host", 1,
                                         2,    x0::now()};
                go_to_main_menu_for_rejoin();
            }
        }
        x0::logf("menu.hot_restore active=1 mode=%s world=%d relay=%d flow=0x%llx force_rejoin=%d",
                 nola::mode_name(g_mode), g_world ? 1 : 0, g_relay ? 1 : 0, static_cast<unsigned long long>(g_flowObj),
                 h.force_rejoin ? 1 : 0);
    }
    else
    {
        g_mode = default_mode();
        if (g_mode == nola::Mode::host && default_host_store() != csx::Store::normal)
            s2m_csave::want_store(default_host_store());
    }
    install();
    x0::every(x0::Mod::session, "nolamenu1000", x0::Rate::t1000, [] {
        install();
        tick();
    });
    s2r::steam_menu(&steam_note);
    x0::status(x0::Mod::session, [] { return status_line(); });
}

::x0::ModReg g_menu_reg(::x0::Mod::session, "nolamenu", &menu_init);
} // namespace

namespace s2m_menu
{
std::vector<s2r::disc::Host> ip_scan_snaps()
{
    IpScanCache &c = ip_cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return c.hosts;
}

std::string console(std::string_view full)
{
    std::vector<std::string> a;
    std::string cur;
    for (char c : full)
    {
        if (c == ' ' || c == '\t')
        {
            if (!cur.empty())
                a.push_back(std::move(cur));
            cur.clear();
        }
        else
            cur.push_back(c);
    }
    if (!cur.empty())
        a.push_back(std::move(cur));
    if (a.empty())
        a.push_back("nola");
    std::string r = cmd(a);
    return r.rfind("nola mode=", 0) == 0 ? status_text() : r;
}
} // namespace s2m_menu

namespace x0
{
CoopMode coop_mode()
{
    switch (g_mode.load())
    {
    case nola::Mode::host:
        return CoopMode::host;
    case nola::Mode::join:
        return CoopMode::join;
    default:
        return CoopMode::none;
    }
}
} // namespace x0

extern "C" void s2m_menu_shutdown()
{
    join_bootstrap_io_shutdown();
}
