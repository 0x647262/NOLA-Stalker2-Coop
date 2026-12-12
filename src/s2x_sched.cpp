#include "s2x_int.h"
#include "s2x_extern.h"
#include "nola_diag.h"
#include "nola_perf.h"
#include "nola_time.h"
#include "nola_watchdog.h"
#include "nola_seh.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cassert>
#include <cctype>
#include <mutex>
#include <unordered_map>
#include "s2x_hot_reg.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <Psapi.h>

namespace x0
{
namespace
{
const char *kNames[] = {"x0",  "bodies", "damage", "npc",  "items",  "world",
                        "pop", "quest",  "lock",   "save", "travel", "session"};
using nola::lf_q;
DWORD g_gameThread = 0;
std::atomic<in::GtAssertFn> g_gtAssertFn{nullptr};
double g_fStart = -1, g_prevMod = 0, g_prevTopMs = 0;
std::string g_prevTop;
double g_prevNat = 0, g_prevNatTopMs = 0;
std::string g_prevNatTop;
double g_fgNolaSum = 0, g_fgNolaMax = 0;
uint32_t g_fgBkt[5] = {};
int64_t g_fgN = 0;
double g_fgMax = 0;
// Last completed 10s framegap snapshot for `nola perf`
int64_t g_lastFgFrames = 0;
double g_lastFgMaxMs = 0, g_lastFgNolaAvg = 0, g_lastFgNolaMax = 0;
uint32_t g_lastFgBkt[5] = {};
uint64_t g_lastEpoch = 0;
struct PortFlags
{
    Flag io{"cpp_port"};
    Flag m[11] = {Flag("cpp_bodies"), Flag("cpp_damage"), Flag("cpp_npc"),    Flag("cpp_items"),
                  Flag("cpp_world"),  Flag("cpp_pop"),    Flag("cpp_quest"),  Flag("cpp_lock"),
                  Flag("cpp_save"),   Flag("cpp_travel"), Flag("cpp_session")};
};
PortFlags &pf()
{
    static PortFlags p;
    return p;
}
struct KeyEnt
{
    Mod m;
    int vk;
    std::vector<int> mods;
    bool debug;
    double hold;
    std::function<void()> press, release;
    bool was = false, fired = false;
    double down_at = 0;
    int errs = 0;
    bool off = false;
};
std::deque<KeyEnt> &keys()
{
    static std::deque<KeyEnt> k;
    return k;
}
struct StatusEnt
{
    Mod m;
    std::function<std::string()> fn;
};
std::vector<StatusEnt> &statuses()
{
    static std::vector<StatusEnt> v;
    return v;
}
struct CmdEnt
{
    Mod m;
    std::string name;
    CmdFn fn;
};
std::vector<CmdEnt> &cmds()
{
    static std::vector<CmdEnt> v;
    return v;
}
bool window_front()
{
    HWND w = GetForegroundWindow();
    if (!w)
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}
} // namespace

const char *mod_name(Mod m)
{
    unsigned i = (unsigned)m;
    return i < sizeof kNames / sizeof kNames[0] ? kNames[i] : "?";
}
bool mod_from_name(std::string_view name, Mod &out)
{
    for (unsigned i = 0; i < sizeof kNames / sizeof kNames[0]; ++i)
        if (name == kNames[i])
        {
            out = (Mod)i;
            return true;
        }
    return false;
}
bool port(Mod m)
{
    auto &p = pf();
    if (p.io.i() != 1)
        return false;
    if (m == Mod::x0)
        return true;
    unsigned i = (unsigned)m;
    if (i == 0 || i > 11)
        return false;
    return p.m[i - 1].i() == 1;
}
bool on_game_thread()
{
    return g_gameThread != 0 && GetCurrentThreadId() == g_gameThread;
}
namespace in
{
double phase_offset(Mod m, std::string_view name, Rate r, int order);
bool off_game_thread()
{
    return g_gameThread != 0 && GetCurrentThreadId() != g_gameThread;
}
} // namespace in
namespace
{
// Log reports and asserts are throttled per site: one per cooldown window, bounded site count.
constexpr size_t kGtAssertMaxSites = 64;
constexpr double kGtAssertCooldownS = 10.0;
std::mutex g_gtAssertMu;
std::unordered_map<std::string, double> g_gtAssertLast;

void gt_assert_clear()
{
    std::lock_guard<std::mutex> g(g_gtAssertMu);
    g_gtAssertLast.clear();
}

// Log-safe site token: no spaces or quotes, bounded length.
std::string gt_assert_site(const char *site)
{
    std::string s = site ? site : "?";
    if (s.size() > 64)
        s.resize(64);
    for (char &c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '.')
            c = '_';
    return s;
}

bool gt_assert_should_report(const std::string &site)
{
    [[maybe_unused]] static const bool hooked = (hot::on_shutdown(gt_assert_clear), true);
    std::lock_guard<std::mutex> g(g_gtAssertMu);
    const double t = now();
    auto it = g_gtAssertLast.find(site);
    if (it == g_gtAssertLast.end())
    {
        if (g_gtAssertLast.size() >= kGtAssertMaxSites)
            return false;
        g_gtAssertLast.emplace(site, t);
        return true;
    }
    if (t - it->second < kGtAssertCooldownS)
        return false;
    it->second = t;
    return true;
}
} // namespace

void assert_game_thread(const char *site)
{
    const DWORD gt = g_gameThread;
    if (gt == 0)
        return;
    const DWORD tid = GetCurrentThreadId();
    if (tid == gt)
        return;
    const std::string where = gt_assert_site(site);
    if (in::GtAssertFn fn = g_gtAssertFn.load(std::memory_order_acquire))
    {
        fn(where.c_str(), tid, gt);
        return;
    }
    if (!gt_assert_should_report(where))
        return;
    char b[192];
    std::snprintf(b, sizeof b, "sched.gt_assert site=%s tid=%lu gt=%lu", where.c_str(), (unsigned long)tid,
                  (unsigned long)gt);
    log(LogLevel::Error, b);
#if !defined(NDEBUG) || defined(NOLA_GT_ASSERT_FATAL)
    assert(false);
#endif
}
namespace in
{
void set_gt_assert_handler(GtAssertFn fn)
{
    g_gtAssertFn.store(fn, std::memory_order_release);
}
void set_game_thread_for_test(uint32_t tid)
{
    g_gameThread = tid;
}
} // namespace in

Iface &iface()
{
    static Iface i;
    return i;
}
bool is_own_body(const Ref &r)
{
    auto &f = iface().is_own_body;
    return f && f(r);
}
bool story_locked()
{
    auto &f = iface().story_locked;
    return f && f();
}

ModReg::ModReg(Mod m, const char *id, void (*init)())
{
    in::mod_regs().push_back({m, id, init});
}

int every(Mod m, const char *name, Rate r, std::function<void()> fn, int order)
{
    auto &S = in::sched();
    in::Row row;
    row.m = m;
    row.name = name ? name : "?";
    row.r = r;
    row.fn = std::move(fn);
    row.order = order;
    row.acc = in::phase_offset(m, row.name, r, order);
    S.rows.push_back(std::move(row));
    S.run.clear();
    return (int)S.rows.size() - 1;
}
int every(Mod m, const char *name, Rate r, std::function<void()> fn)
{
    return every(m, name, r, std::move(fn), in::order_of(name ? name : ""));
}
void after(Mod m, double secs, std::function<void()> fn)
{
    in::sched().afters.push_back({m, now() + secs, std::move(fn)});
}
void post(std::function<void()> fn)
{
    auto &S = in::sched();
    std::lock_guard<std::mutex> g(S.qmu);
    if (S.posted.size() >= 4096)
    {
        if (++S.dropped == 1)
            log(LogLevel::Warn, "sched.post_overflow cap=4096 act=drop");
        return;
    }
    S.posted.push_back(std::move(fn));
}
void io_urgent(const char *why)
{
    auto &S = in::sched();
    S.ioUrgent = true;
    S.ioUrgentWhy = why ? why : "-";
}
void io_urgent_p0(const char *why)
{
    static const Flag f_uiurgentp0{"uiurgentp0", (int64_t)1};
    if (f_uiurgentp0.i() != 1)
    {
        io_urgent(why);
        return;
    }
    auto &S = in::sched();
    S.ioUrgentP0 = true;
    S.ioUrgentP0Why = why ? why : "-";
}

int key(Mod m, int vk, std::function<void()> on_press, std::initializer_list<int> mods, bool debug)
{
    KeyEnt k;
    k.m = m;
    k.vk = vk;
    k.mods.assign(mods.begin(), mods.end());
    k.debug = debug;
    k.hold = 0;
    k.press = std::move(on_press);
    keys().push_back(std::move(k));
    return (int)keys().size() - 1;
}
int key_hold(Mod m, int vk, double secs, std::function<void()> on_hold, std::function<void()> on_release)
{
    KeyEnt k;
    k.m = m;
    k.vk = vk;
    k.debug = false;
    k.hold = secs > 0 ? secs : 0.0001;
    k.press = std::move(on_hold);
    k.release = std::move(on_release);
    keys().push_back(std::move(k));
    return (int)keys().size() - 1;
}
bool key_down(int vk)
{
    return window_front() && (GetAsyncKeyState(vk) & 0x8000) != 0;
}

void cmd(Mod m, const char *name, CmdFn fn)
{
    cmds().push_back({m, name ? name : "", std::move(fn)});
}
void status(Mod m, std::function<std::string()> line)
{
    statuses().push_back({m, std::move(line)});
}
} // namespace x0

namespace x0::in
{
double row_period(Rate r)
{
    switch (r)
    {
    case Rate::t100:
        return 0.1;
    case Rate::t250:
        return 0.25;
    case Rate::t500:
        return 0.5;
    case Rate::t1000:
        return 1.0;
    default:
        return 0.0;
    }
}

double phase_offset(Mod m, std::string_view name, Rate r, int order)
{
    if (order != ord::none)
        return 0.0;
    int slots = 1;
    const double period = row_period(r);
    if (r == Rate::t100)
        slots = 8;
    else if (r == Rate::t250)
        slots = 8;
    else if (r == Rate::t500)
        slots = 12;
    else if (r == Rate::t1000)
        slots = 24;
    else
        return 0.0;
    uint32_t h = 2166136261u;
    for (unsigned char c : std::string_view(mod_name(m)))
        h = (h ^ c) * 16777619u;
    h = (h ^ (unsigned char)'/') * 16777619u;
    for (unsigned char c : name)
        h = (h ^ c) * 16777619u;
    return (double)(h % (uint32_t)slots) * (period / (double)slots);
}

std::vector<ModEnt> &mod_regs()
{
    static std::vector<ModEnt> v;
    return v;
}
int order_of(std::string_view row)
{
    static const std::pair<const char *, int> t[] = {
        {"io", 0},
        {"session100", ord::t100_noPause},
        {"bodies100", ord::t100_bodyGate},
        {"travelA", ord::t100_cineTick},
        {"save100", ord::t100_joinTick},
        {"joinTick", ord::t100_joinTick},
        {"lifeGuard", ord::t100_lifeGuard},
        {"quest100", ord::t100_rbTick},
        {"rbTick", ord::t100_rbTick},
        {"saveIn", ord::t100_questIn},
        {"itemsT100", ord::t100_catchupIn},
        {"dmgIn", ord::t100_dmgIn},
        {"shotsOut", ord::t100_dmgIn + 1},
        {"shotsIn", ord::t100_dmgIn + 2},
        {"cadeia", ord::t100_dmgIn + 3},
        {"worldT100", ord::t100_doorTick},
        {"questA", ord::t100_trigTick},
        {"kitTick", ord::t100_kitTick},
        {"vendTrade", ord::t100_vendTradeTick},
        {"ldTick", ord::t100_ldTick},
        {"questB", ord::t100_qpTick},
        {"travelB", ord::t100_cfollowTick},
        {"quest1000", ord::t1000_questRollback},
        {"bodies1000", ord::t1000_noInteract},
        {"chUse", ord::t1000_chUseTick},
        {"ldBlk", ord::t1000_ldBlkTick},
        {"ldSave", ord::t1000_lgTick},
        {"pop", ord::t1000_alifeTick},
        {"relMir", ord::t1000_relMirTick},
    };
    for (auto &[n, o] : t)
        if (row == n)
            return o;
    return ord::none;
}

// Caches the module bounds and logs their bases once, before any module init or fault is classified.
void seh_boot()
{
    static std::once_flag once;
    std::call_once(once, [] {
        nola::seh::init_module_bounds();
        logf(LogLevel::Info, "seh.bases exe=0x%llx nola=0x%llx", (unsigned long long)nola::seh::exe_base(),
             (unsigned long long)nola::seh::nola_base());
    });
}

void run_mod_inits()
{
    std::stable_sort(mod_regs().begin(), mod_regs().end(),
                     [](const ModEnt &a, const ModEnt &b) { return (unsigned)a.m < (unsigned)b.m; });
    for (auto &r : mod_regs())
    {
        int errs = 0;
        bool off = false;
        sched().guard("init", r.m, errs, off, [&] { r.init(); });
        logf("sched.mod_reg mod=%s port=%d", r.id, (int)port(r.m));
    }
}

Sched &sched()
{
    static Sched s;
    return s;
}

bool Sched::guard(const char *what, Mod m, int &errs, bool &off, const std::function<void()> &fn, Rearm *ra)
{
    auto at = [this] { return this->clock ? this->clock() : now(); };
    if (off)
    {
        if (!ra || ra->perm)
            return false;
        const double t = at();
        if (t < ra->nextRearmAt)
            return false;
        off = false;
        errs = 0;
        ++ra->rearms;
        ra->cleanSince = t;
        logf(LogLevel::Warn, "sched.row_rearm mod=%s row=%s attempt=%d", mod_name(m), lf_q(what).c_str(), ra->rearms);
    }
    try
    {
        fn();
        if (ra && ra->rearms > 0)
        {
            const double t = at();
            if (ra->cleanSince <= 0)
                ra->cleanSince = t;
            else if (t - ra->cleanSince >= 60.0)
            {
                ra->rearms = 0;
                ra->cleanSince = 0;
            }
        }
        return true;
    }
    catch (const std::exception &e)
    {
        ++errs;
        if (errs <= errmax)
            logf(LogLevel::Error, "sched.err mod=%s row=%s count=%d err=%s", mod_name(m), lf_q(what).c_str(), errs,
                 lf_q(e.what()).c_str());
    }
    if (ra)
        ra->cleanSince = 0;
    if (errs >= errmax)
    {
        off = true;
        if (ra)
        {
            const double t = at();
            ra->offAt = t;
            if (ra->rearms < kMaxRearms)
                ra->nextRearmAt = t + kRearmBackoff[ra->rearms];
            else
            {
                ra->perm = true;
                ra->nextRearmAt = 0;
            }
        }
        logf(LogLevel::Error, "sched.row_off mod=%s row=%s errs=%d perm=%d", mod_name(m), lf_q(what).c_str(), errs,
             ra && ra->perm ? 1 : 0);
    }
    return false;
}

void Sched::tick(double t)
{
    seh_boot();
    if (t - sehDrainAt >= 1.0)
    {
        sehDrainAt = t;
        nola::seh::FaultRec faults[4];
        const size_t n = nola::seh::drain(faults, 4);
        for (size_t i = 0; i < n; ++i)
        {
            const nola::seh::FaultRec &f = faults[i];
            logf(LogLevel::Warn,
                 "seh.fault seq=%llu site=%s code=0x%08lx where=%s rip=0x%llx rip_rva=0x%llx caller=0x%llx "
                 "caller_rva=0x%llx addr=0x%llx total=%llu",
                 (unsigned long long)f.seq, lf_q(f.site).c_str(), (unsigned long)f.code, nola::seh::where_name(f.where),
                 (unsigned long long)f.rip, (unsigned long long)nola::seh::rva_of(f.rip, f.where),
                 (unsigned long long)f.caller,
                 (unsigned long long)nola::seh::rva_of(f.caller, nola::seh::classify(f.caller)),
                 (unsigned long long)f.addr, (unsigned long long)nola::seh::total_faults());
        }
    }
    if (last < 0)
        last = t;
    double dt = t - last;
    if (dt < 0)
        dt = 0;
    if (dt > 1)
        dt = 1;
    last = t;
    static const Flag f_errmax{"x0errmax", (int64_t)5}, f_io20{"io20", (int64_t)1}, f_iohz{"iohz", (int64_t)30};
    errmax = (int)std::max<int64_t>(1, f_errmax.i());
    const bool io20 = f_io20.i() == 1;
    const int rateHz = !io20 ? 10 : (int)std::clamp<int64_t>(f_iohz.i(), 10, 60);
    const double stepIo = !io20 ? 0.1 : (1.0 / (double)rateHz);
    const double step50 = stepIo;
    aIo += dt;
    a50 += dt;
    a100 += dt;
    a250 += dt;
    a500 += dt;
    a1000 += dt;
    bool doIo = aIo >= stepIo;
    bool do50 = a50 >= step50;
    if (do50)
        a50 -= step50 * (int)(a50 / step50);
    if (doIo)
        aIo -= stepIo * (int)(aIo / stepIo);
    if (a100 >= 0.1)
        a100 -= 0.1 * (int)(a100 / 0.1);
    if (a250 >= 0.25)
        a250 -= 0.25 * (int)(a250 / 0.25);
    if (a500 >= 0.5)
        a500 -= 0.5 * (int)(a500 / 0.5);
    if (a1000 >= 1.0)
        a1000 -= 1.0 * (int)(a1000 / 1.0);
    std::deque<std::function<void()>> q;
    {
        std::lock_guard<std::mutex> g(qmu);
        q.swap(posted);
    }
    auto top = [this](const char *n, std::chrono::steady_clock::time_point c0) {
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        if (ms > topMs)
        {
            topMs = ms;
            topName = n;
        }
        return ms;
    };
    for (auto &f : q)
    {
        int e = 0;
        bool o = false;
        auto c0 = std::chrono::steady_clock::now();
        guard("post", Mod::x0, e, o, f);
        top("x0/post", c0);
    }
    if (!afters.empty())
    {
        std::vector<After> due;
        for (auto it = afters.begin(); it != afters.end();)
            if (it->at <= t)
            {
                due.push_back(std::move(*it));
                it = afters.erase(it);
            }
            else
                ++it;
        for (auto &a : due)
        {
            if (a.m != Mod::x0 && !port(a.m))
                continue;
            int e = 0;
            bool o = false;
            auto c0 = std::chrono::steady_clock::now();
            guard("after", a.m, e, o, a.fn);
            top((std::string(mod_name(a.m)) + "/after").c_str(), c0);
        }
    }
    if (run.size() != rows.size())
    {
        run.resize(rows.size());
        for (size_t i = 0; i < rows.size(); ++i)
            run[i] = i;
        std::stable_sort(run.begin(), run.end(), [this](size_t a, size_t b) { return rows[a].order < rows[b].order; });
    }
    bool ioBoundaryDone = false;
    auto drain_io_boundary = [&] {
        if (ioBoundaryDone)
            return;
        ioBoundaryDone = true;
        bool urgentFired = false;
        if (!doIo && ioUrgent && (t - ioUrgentAt >= 0.016))
        {
            doIo = true;
            urgentFired = true;
            ioUrgent = false;
            ioUrgentAt = t;
            ++ioUrgentN;
            aIo = 0;
        }
        else if (doIo && ioUrgent)
        {
            ioUrgent = false;
            ioUrgentAt = t;
        }
        bool doUrgentP0 = false;
        if (doIo)
        {
            if (ioUrgentP0)
            {
                ioUrgentP0 = false;
                ioUrgentP0At = t;
            }
        }
        else if (ioUrgentP0 && (t - ioUrgentP0At >= 0.016))
        {
            doUrgentP0 = true;
            ioUrgentP0 = false;
            ioUrgentP0At = t;
            ++ioUrgentP0N;
        }
        if (doIo && nola::diag::enabled())
        {
            char sig[16];
            std::snprintf(sig, sizeof sig, "%dhz", rateHz);
            nola::diag::note("SYNC|io|rate", sig, t, [&] {
                char b[220];
                std::snprintf(b, sizeof b, "sched.io_rate rate_hz=%d step_ms=%.1f urgent=%lld last_why=%s%s", rateHz,
                              stepIo * 1000.0, (long long)ioUrgentN,
                              ioUrgentWhy.empty() ? "-" : lf_q(ioUrgentWhy).c_str(), nola::time::st(wall_ms()).c_str());
                return std::string(b);
            });
            if (urgentFired)
                nola::diag::note("SYNC|io|urgent", ioUrgentWhy.empty() ? "-" : ioUrgentWhy, t, [&] {
                    char b[200];
                    std::snprintf(b, sizeof b, "sched.io_urgent why=%s count=%lld%s",
                                  ioUrgentWhy.empty() ? "-" : lf_q(ioUrgentWhy).c_str(), (long long)ioUrgentN,
                                  nola::time::st(wall_ms()).c_str());
                    return std::string(b);
                });
        }
        if (doUrgentP0)
        {
            if (nola::diag::enabled())
            {
                nola::diag::note("SYNC|io|urgent_p0", ioUrgentP0Why.empty() ? "-" : ioUrgentP0Why, t, [&] {
                    char b[200];
                    std::snprintf(b, sizeof b, "sched.io_urgent_p0 why=%s count=%lld%s",
                                  ioUrgentP0Why.empty() ? "-" : lf_q(ioUrgentP0Why).c_str(), (long long)ioUrgentP0N,
                                  nola::time::st(wall_ms()).c_str());
                    return std::string(b);
                });
            }
            if (active ? active(Mod::x0) : port(Mod::x0))
            {
                nola::watchdog::Watchdog::get().set_phase("x0/io_p0");
                int e = 0;
                bool o = false;
                auto c0 = std::chrono::steady_clock::now();
                guard("io_p0", Mod::x0, e, o, [&] { bridge().io_step_p0(t); });
                top("x0/io_p0", c0);
            }
        }
    };
    for (size_t k = 0; k < run.size(); ++k)
    {
        size_t i = run[k];
        if (!ioBoundaryDone && rows[i].order >= 0)
            drain_io_boundary();
        Row &r = rows[i];
        if (r.off && (r.rs.perm || t < r.rs.nextRearmAt))
            continue;
        const bool isIoRow = (r.m == Mod::x0 && r.name == "io");
        if (isIoRow)
        {
            if (!doIo)
                continue;
        }
        else if (r.r == Rate::t50)
        {
            if (!do50)
                continue;
        }
        else if (r.r == Rate::t100 || r.r == Rate::t250 || r.r == Rate::t500 || r.r == Rate::t1000)
        {
            const double period = row_period(r.r);
            r.acc += dt;
            if (r.acc < period)
                continue;
            r.acc -= period * (int)(r.acc / period);
        }
        if (r.m != Mod::x0 && !(active ? active(r.m) : port(r.m)))
            continue;
        nola::watchdog::Watchdog::get().set_row(r.name.c_str());
        auto c0 = std::chrono::steady_clock::now();
        guard(r.name.c_str(), r.m, r.errs, r.off, r.fn, &r.rs);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        Row &rr = rows[i];
        std::string rlbl = std::string(mod_name(rr.m)) + "/" + rr.name;
        if (rr.m == Mod::x0 && rr.name == "io")
        {
            auto &B = bridge();
            if (B.top_prod_ms > 0.5 && !B.top_prod_name.empty())
                rlbl += "(" + B.top_prod_name + ")";
            else if (B.top_con_ms > 0.5 && !B.top_con_name.empty())
                rlbl += "(" + B.top_con_name + ")";
        }
        if (ms > topMs)
        {
            topMs = ms;
            topName = rlbl;
        }
        ++rr.n;
        rr.ms += ms;
        if (ms > rr.mx)
            rr.mx = ms;
        if (ms > 8)
            ++rr.over;
        ++rr.dn;
        rr.dms += ms;
        if (ms > rr.dmx)
            rr.dmx = ms;
        if (ms > 8)
            ++rr.dover;
    }
    if (!ioBoundaryDone)
        drain_io_boundary();
}

std::string status_text(std::string_view mod)
{
    std::string o;
    bool allRows = (mod == "all");
    bool activeOnly = mod.empty();
    Mod want = Mod::count;
    if (!mod.empty() && !allRows && !mod_from_name(mod, want))
        return "unknown module " + std::string(mod);
    for (auto &r : sched().rows)
    {
        if (want != Mod::count && r.m != want)
            continue;
        if (activeOnly && r.dms < 0.5 && r.dover == 0 && r.errs == 0 && !r.off)
            continue;
        char b[240];
        std::snprintf(b, sizeof b, "%s/%s n=%lld ms=%.1f(d%.1f) max=%.2f(d%.2f) over8=%d errs=%d%s", mod_name(r.m),
                      r.name.c_str(), (long long)r.n, r.ms, r.dms, r.mx, r.dmx, r.over, r.errs,
                      r.off ? (r.rs.perm ? " OFF(perm)" : " OFF(rearm)") : "");
        if (!o.empty())
            o += '\n';
        o += b;
    }
    for (auto &s : statuses())
    {
        if (want != Mod::count && s.m != want)
            continue;
        if (s.m != Mod::x0 && !port(s.m))
            continue;
        std::string l;
        int e = 0;
        bool off = false;
        sched().guard("status", s.m, e, off, [&] { l = s.fn(); });
        if (!l.empty())
        {
            if (!o.empty())
                o += '\n';
            o += std::string(mod_name(s.m)) + ": " + l;
        }
    }
    return o;
}

RefPerfFn &ref_perf_fn()
{
    static RefPerfFn fn = nullptr;
    return fn;
}
NatPerfFn &nat_perf_fn()
{
    static NatPerfFn fn = nullptr;
    return fn;
}
NatFrameFn &nat_frame_fn()
{
    static NatFrameFn fn = nullptr;
    return fn;
}
NetStatusFn &net_status_fn()
{
    static NetStatusFn fn = nullptr;
    return fn;
}
NetStatusFn &steam_status_fn()
{
    static NetStatusFn fn = nullptr;
    return fn;
}
NetStatusFn &eos_status_fn()
{
    static NetStatusFn fn = nullptr;
    return fn;
}
NetStatusFn &detour_status_fn()
{
    static NetStatusFn fn = nullptr;
    return fn;
}
ConsoleHandleFn &console_handle_fn()
{
    static ConsoleHandleFn fn = nullptr;
    return fn;
}
std::string sys_line()
{
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    int64_t wsMb = 0, peakMb = 0, privMb = 0;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc), sizeof(pmc)))
    {
        wsMb = (int64_t)((pmc.WorkingSetSize + (512ULL * 1024ULL)) / (1024ULL * 1024ULL));
        peakMb = (int64_t)((pmc.PeakWorkingSetSize + (512ULL * 1024ULL)) / (1024ULL * 1024ULL));
        privMb = (int64_t)((pmc.PrivateUsage + (512ULL * 1024ULL)) / (1024ULL * 1024ULL));
    }
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    RefPerf rp = ref_perf_fn() ? ref_perf_fn()(false) : RefPerf{};
    static bool uobjHighWarned = false;
    if (rp.uobjects >= 650000)
    {
        if (!uobjHighWarned)
        {
            uobjHighWarned = true;
            logf(LogLevel::Warn, "sys.uobj_high uobj=%lld default_cap=750000 hint=CoreVariables.MaxUObjectsInGame",
                 (long long)rp.uobjects);
        }
    }
    else if (rp.uobjects < 600000)
    {
        uobjHighWarned = false;
    }
    NatPerfInfo np = nat_perf_fn() ? nat_perf_fn()(false) : NatPerfInfo{};
    auto &B = bridge();
    size_t nrP = 0, nrSeen = 0, lappsN = 0, rappsN = 0;
    {
        std::lock_guard<std::mutex> g(B.mu);
        lappsN = B.lapps.size();
        rappsN = B.rapps.size();
        for (const auto &vw : B.vw)
        {
            nrP += vw.nr.p.size();
            nrSeen += vw.nr.seen.size();
        }
    }
    char b[512];
    std::snprintf(
        b, sizeof b,
        "sys.stat60 ws_mb=%lld peak_mb=%lld priv_mb=%lld hnd=%lu uobj=%lld epoch=%llu hangs=%u "
        "nr_pend=%zu nr_seen=%zu lapps=%zu rapps=%zu ref_all=%zu ref_first=%zu ref_path=%zu ref_fn=%zu ref_po=%zu "
        "nat_host=%d nat_live=%d nat_dead=%d nat_park=%d",
        (long long)wsMb, (long long)peakMb, (long long)privMb, (unsigned long)handles, (long long)rp.uobjects,
        (unsigned long long)g_lastEpoch, (unsigned)nola::watchdog::Watchdog::get().hang_count(), nrP, nrSeen, lappsN,
        rappsN, rp.cache_all, rp.cache_first, rp.cache_path, rp.cache_fn, rp.cache_po, np.host_npcs, np.copies_live,
        np.copies_dead, np.copies_parked);
    return std::string(b);
}
std::string threads_line()
{
    const auto &st = nola::threads::stats();
    char b[512];
    std::snprintf(
        b, sizeof b,
        "perf.threads60 net_splice_n=%llu net_splice_max_ms=%.2f net_idle_skip=%llu mi_hold_max_us=%llu "
        "flag_dyn=%llu flag_epoch_rebind=%llu vault_q=%u vault_hwm=%u vault_writes=%llu vault_mem_hits=%llu "
        "vault_max_ms=%.1f log_q=%u log_hwm=%u log_sent=%llu log_drop=%llu log_max_ms=%.1f manifest=%s",
        (unsigned long long)st.net_splice_n.load(std::memory_order_relaxed),
        static_cast<double>(st.net_splice_max_us.load(std::memory_order_relaxed)) / 1000.0,
        (unsigned long long)st.net_idle_skip.load(std::memory_order_relaxed),
        (unsigned long long)st.mi_hold_max_us.load(std::memory_order_relaxed),
        (unsigned long long)st.flag_dyn.load(std::memory_order_relaxed),
        (unsigned long long)st.flag_epoch_rebind.load(std::memory_order_relaxed),
        (unsigned)st.vault_q.load(std::memory_order_relaxed), (unsigned)st.vault_hwm.load(std::memory_order_relaxed),
        (unsigned long long)st.vault_writes.load(std::memory_order_relaxed),
        (unsigned long long)st.vault_mem_hits.load(std::memory_order_relaxed),
        static_cast<double>(st.vault_max_us.load(std::memory_order_relaxed)) / 1000.0,
        (unsigned)st.log_q.load(std::memory_order_relaxed), (unsigned)st.log_hwm.load(std::memory_order_relaxed),
        (unsigned long long)st.log_sent.load(std::memory_order_relaxed),
        (unsigned long long)st.log_drop.load(std::memory_order_relaxed),
        static_cast<double>(st.log_max_us.load(std::memory_order_relaxed)) / 1000.0,
        nola::threads::manifest_name(st.manifest.load(std::memory_order_relaxed)));
    return std::string(b);
}
std::string perf_report(std::string_view sub)
{
    if (sub == "reset")
    {
        perf_reset_window();
        return "NOLA perf: window counters reset";
    }
    if (sub == "sys")
        return sys_line();
    if (sub == "threads")
        return threads_line();
    if (sub == "net")
    {
        std::string o = "NOLA perf net:\n";
        if (auto fn = net_status_fn())
            o += "  relay: " + fn() + "\n";
        if (auto fn = steam_status_fn())
            o += "  steam: " + fn() + "\n";
        if (auto fn = eos_status_fn())
            o += "  eos: " + fn() + "\n";
        auto &B = bridge();
        size_t nrP = 0, nrSeen = 0;
        {
            std::lock_guard<std::mutex> g(B.mu);
            for (const auto &vw : B.vw)
            {
                nrP += vw.nr.p.size();
                nrSeen += vw.nr.seen.size();
            }
        }
        char b[160];
        std::snprintf(b, sizeof b, "  bridge: out=%lld in=%lld netrel_pending=%zu netrel_seen=%zu", (long long)B.outs,
                      (long long)B.ins, nrP, nrSeen);
        o += b;
        const std::string tops = B.wire_top_tags(now(), 5);
        o += "\n  wire: top_tags=" + (tops.empty() ? std::string("none") : tops);
        return o;
    }
    bool showAll = (sub == "all");
    std::string o = "NOLA perf:\n";
    {
        char b[240];
        double fps = g_lastFgFrames > 0 ? (double)g_lastFgFrames / 10.0 : 0.0;
        std::snprintf(b, sizeof b,
                      "  frame(10s): %.1f fps max_gap=%.0fms bkt=<16:%u,33:%u,50:%u,100:%u,100+:%u nola=%.2f/%.1fms\n",
                      fps, g_lastFgMaxMs, g_lastFgBkt[0], g_lastFgBkt[1], g_lastFgBkt[2], g_lastFgBkt[3],
                      g_lastFgBkt[4], g_lastFgNolaAvg, g_lastFgNolaMax);
        o += b;
    }
    struct TopR
    {
        std::string name;
        double dms, dmx, ms, mx;
        int64_t dn, n;
        int dover, errs;
        bool off;
    };
    std::vector<TopR> rows;
    for (auto &r : sched().rows)
        rows.push_back(
            {std::string(mod_name(r.m)) + "/" + r.name, r.dms, r.dmx, r.ms, r.mx, r.dn, r.n, r.dover, r.errs, r.off});
    std::sort(rows.begin(), rows.end(),
              [](const TopR &a, const TopR &b) { return a.dms != b.dms ? a.dms > b.dms : a.ms > b.ms; });
    size_t lim = showAll ? rows.size() : std::min<size_t>(rows.size(), 5);
    o += showAll ? "  x0 rows (all):\n" : "  x0 top 5 (window):\n";
    for (size_t i = 0; i < lim; ++i)
    {
        auto &r = rows[i];
        if (!showAll && r.dn == 0 && r.dms < 0.01)
            continue;
        char b[200];
        std::snprintf(b, sizeof b, "    %-22s win=%.1fms max=%.2fms n=%lld >8=%d (tot=%.1fms err=%d%s)\n",
                      r.name.c_str(), r.dms, r.dmx, (long long)r.dn, r.dover, r.ms, r.errs, r.off ? " OFF" : "");
        o += b;
    }
    NatPerfInfo np = nat_perf_fn() ? nat_perf_fn()(false) : NatPerfInfo{};
    if (np.ok)
    {
        std::vector<NatStepPerf> ns = np.steps;
        if (!showAll)
            std::sort(ns.begin(), ns.end(), [](const NatStepPerf &a, const NatStepPerf &b) { return a.dms > b.dms; });
        int64_t tcbExc = 0;
        for (auto &st : np.steps)
            tcbExc += st.exc;
        char nh[160];
        std::snprintf(nh, sizeof nh,
                      "  nat tick_cb: last=%.2fms(top=%s %.2fms) tcb_exc=%lld nat_pe=%lld npcs=%d(L%d/D%d/P%d)\n",
                      np.last_ms, np.last_top, np.last_top_ms, (long long)tcbExc, (long long)np.pe_fail, np.host_npcs,
                      np.copies_live, np.copies_dead, np.copies_parked);
        o += nh;
        size_t nlim = showAll ? ns.size() : std::min<size_t>(ns.size(), 4);
        for (size_t i = 0; i < nlim; ++i)
        {
            auto &st = ns[i];
            if (!showAll && st.dms < 0.05 && st.exc == 0)
                continue;
            char sb[160];
            std::snprintf(sb, sizeof sb, "    nat/%-8s win=%.1fms max=%.2fms n=%lld >8=%d exc=%lld\n", st.name, st.dms,
                          st.dmx, (long long)st.dn, st.dover, (long long)st.exc);
            o += sb;
        }
    }
    RefPerf rp = ref_perf_fn() ? ref_perf_fn()(false) : RefPerf{};
    {
        char fb[220];
        std::snprintf(fb, sizeof fb,
                      "  ref/drops: post_drop=%lld hook_drop=%lld pe_fail=%lld no_fn=%lld findall=%lld(hit=%lld %.1fms "
                      "max=%.1fms)\n",
                      (long long)sched().dropped, (long long)rp.hdrop, (long long)rp.pe_fail, (long long)rp.no_fn,
                      (long long)rp.find_calls, (long long)rp.find_hits, rp.find_ms, rp.find_max_ms);
        o += fb;
        size_t flim = showAll ? rp.top_finds.size() : std::min<size_t>(rp.top_finds.size(), 3);
        for (size_t i = 0; i < flim; ++i)
        {
            auto &f = rp.top_finds[i];
            char cb[160];
            std::snprintf(cb, sizeof cb, "    FindAllOf %-24s calls=%lld hits=%lld ms=%.1f max=%.2f last_n=%lld\n",
                          f.cls.c_str(), (long long)f.calls, (long long)f.hits, f.ms, f.max_ms, (long long)f.last_n);
            o += cb;
        }
    }
    o += "  " + sys_line();
    if (auto fn = detour_status_fn())
        o += "\n  hooks: " + fn();
    auto scopes = nola::perf::Registry::get().snapshot(false);
    if (!scopes.empty())
    {
        o += "\n  scopes:";
        for (size_t i = 0; i < scopes.size() && i < 6; ++i)
        {
            char sb[128];
            std::snprintf(sb, sizeof sb, " %s=%.1f/%.2fms(%lld)", scopes[i].first.c_str(), scopes[i].second.ms,
                          scopes[i].second.mx, (long long)scopes[i].second.n);
            o += sb;
        }
    }
    if (auto fn = net_status_fn())
        o += "\n  relay: " + fn();
    if (auto fn = steam_status_fn())
        o += "\n  steam: " + fn();
    if (auto fn = eos_status_fn())
        o += "\n  eos: " + fn();
    return o;
}
void record_phase(const char *name, double ms)
{
    sched().note_top(name ? name : "?", ms);
}
void perf_reset_window()
{
    for (auto &r : sched().rows)
    {
        r.dn = 0;
        r.dms = 0;
        r.dmx = 0;
        r.dover = 0;
    }
    if (auto fn = ref_perf_fn())
        fn(true);
    if (auto fn = nat_perf_fn())
        fn(true);
}
std::string perf_window_line(bool reset_win)
{
    struct TopR
    {
        std::string name;
        double dms, dmx;
        int64_t dn;
        int dover;
    };
    std::vector<TopR> tops;
    for (auto &r : sched().rows)
    {
        if (r.dn > 0 || r.dms > 0 || r.dover > 0)
            tops.push_back({std::string(mod_name(r.m)) + "/" + r.name, r.dms, r.dmx, r.dn, r.dover});
        if (reset_win)
        {
            r.dn = 0;
            r.dms = 0;
            r.dmx = 0;
            r.dover = 0;
        }
    }
    std::sort(tops.begin(), tops.end(), [](const TopR &a, const TopR &b) { return a.dms > b.dms; });
    std::string topStr;
    for (size_t i = 0; i < tops.size() && i < 5; ++i)
    {
        char b[128];
        std::snprintf(b, sizeof b, "%s%s %.1f/%.1fms(%lld%s)", i ? ", " : "", tops[i].name.c_str(), tops[i].dms,
                      tops[i].dmx, (long long)tops[i].dn, tops[i].dover ? ",>8" : "");
        topStr += b;
    }
    RefPerf rp = ref_perf_fn() ? ref_perf_fn()(reset_win) : RefPerf{};
    NatPerfInfo np = nat_perf_fn() ? nat_perf_fn()(reset_win) : NatPerfInfo{};
    std::string natStr;
    int64_t tcbExc = 0;
    int64_t natPe = 0;
    if (np.ok)
    {
        std::vector<NatStepPerf> ns = np.steps;
        std::sort(ns.begin(), ns.end(), [](const NatStepPerf &a, const NatStepPerf &b) { return a.dms > b.dms; });
        int shown = 0;
        for (auto &st : np.steps)
            tcbExc += st.exc;
        natPe = np.pe_fail;
        for (auto &st : ns)
        {
            if (st.dms < 0.05 && st.exc == 0)
                continue;
            char b[96];
            std::snprintf(b, sizeof b, "%s%s %.1f/%.1fms", shown ? ", " : "", st.name, st.dms, st.dmx);
            natStr += b;
            if (++shown >= 4)
                break;
        }
    }
    std::string o = "perf.stat60 top=\"" + topStr + "\" nat=\"" + natStr + "\"";
    char tail[320];
    std::string topFind = rp.top_finds.empty()
                              ? "-"
                              : (rp.top_finds[0].cls + ":" + std::to_string((long long)rp.top_finds[0].calls) + "/" +
                                 std::to_string((int)(rp.top_finds[0].ms + 0.5)) + "ms");
    std::snprintf(tail, sizeof tail,
                  " tcb_exc=%lld nat_pe=%lld post_drop=%lld hook_drop=%lld pe_fail=%lld no_fn=%lld "
                  "findall=%lld findall_hit=%lld findall_ms=%.1f findall_max_ms=%.1f findall_top=%s",
                  (long long)tcbExc, (long long)natPe, (long long)sched().dropped, (long long)rp.hdrop,
                  (long long)rp.pe_fail, (long long)rp.no_fn, (long long)rp.find_calls, (long long)rp.find_hits,
                  rp.find_ms, rp.find_max_ms, lf_q(topFind).c_str());
    o += tail;
    return o;
}

void keys_tick()
{
    bool front = window_front();
    double t = now();
    bool dbg = fi("debugkeys", 0) == 1;
    for (auto &k : keys())
    {
        if (k.off)
            continue;
        bool act = (k.m == Mod::x0 || port(k.m)) && (!k.debug || dbg);
        bool down = act && front && (GetAsyncKeyState(k.vk) & 0x8000) != 0;
        if (down && !k.mods.empty())
        {
            bool any = false;
            for (int mv : k.mods)
                if (GetAsyncKeyState(mv) & 0x8000)
                {
                    any = true;
                    break;
                }
            down = any;
        }
        if (k.hold <= 0)
        {
            if (down && !k.was && k.press)
                sched().guard("key", k.m, k.errs, k.off, k.press);
        }
        else
        {
            if (down && !k.was)
            {
                k.down_at = t;
                k.fired = false;
            }
            if (down && !k.fired && t - k.down_at >= k.hold)
            {
                k.fired = true;
                if (k.press)
                    sched().guard("key_hold", k.m, k.errs, k.off, k.press);
            }
            if (!down && k.was && k.fired)
            {
                k.fired = false;
                if (k.release)
                    sched().guard("key_release", k.m, k.errs, k.off, k.release);
            }
        }
        k.was = down;
    }
}

std::string cmd_run_args(const std::vector<std::string> &a)
{
    if (a.empty())
        return "";
    const std::string &c = a[0];
    if (c == "cfg" && a.size() >= 3)
    {
        Val v;
        if (!lua_tonumber(a[2], v))
            v = Val::S(a[2]);
        Val before = flag(a[1]);
        fset(a[1], v, "devcmd");
        return "cfg " + a[1] + " " + before.str() + " -> " + flag(a[1]).str();
    }
    if (c == "flags")
    {
        if (a.size() >= 2)
            return a[1] + "=" + flag(a[1]).str();
        std::vector<std::string> ks;
        for (auto &[k, e] : flags().m)
            ks.push_back(k + "=" + e.v.str());
        std::sort(ks.begin(), ks.end());
        std::string o;
        for (auto &k : ks)
            o += k + " ";
        return o;
    }
    if (c == "status")
        return status_text(a.size() >= 2 ? a[1] : std::string());
    if (c == "perf")
        return perf_report(a.size() >= 2 ? a[1] : std::string("top"));
    if (c == "port")
    {
        std::string o = "cpp_port=" + flag("cpp_port").str();
        for (unsigned i = 1; i < (unsigned)Mod::count; ++i)
            o += std::string(" ") + mod_name((Mod)i) + "=" + (port((Mod)i) ? "1" : "0");
        return o;
    }
    const std::string &name = c;
    std::string target;
    if (c == "dump" && a.size() >= 2)
        target = a[1];
    for (auto &e : cmds())
    {
        if (e.name != name)
            continue;
        if (!target.empty() && target != mod_name(e.m))
            continue;
        std::string r;
        int er = 0;
        bool off = false;
        sched().guard(("cmd " + name).c_str(), e.m, er, off, [&] { r = e.fn(a); });
        return r;
    }
    return "unknown command " + c;
}

std::string cmd_run(const std::string &line)
{
    std::string_view sv(line);
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r'))
        sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r'))
        sv.remove_suffix(1);
    if (sv.empty())
        return "";
    if (sv == "nola" || sv.rfind("nola ", 0) == 0 || sv.rfind("nola\t", 0) == 0)
    {
        if (auto fn = console_handle_fn())
        {
            thread_local bool in_nola = false;
            if (in_nola)
                return "error: recursive nola command";
            in_nola = true;
            std::string reply;
            bool handled = false;
            try
            {
                handled = fn(sv, &reply);
            }
            catch (...)
            {
                in_nola = false;
                throw;
            }
            in_nola = false;
            if (handled)
                return reply;
        }
    }
    return cmd_run_args(split(sv, ' ', false));
}

void cmd_poll()
{
#ifdef S2X_DEVCMD
    static double at = -1;
    double t = now();
    if (t - at < 0.5)
        return;
    at = t;
    if (fi("devcmd", 0) != 1)
        return;
    std::wstring in = bridge_file(L"s2cmd.txt");
    std::string text;
    if (!read_text(in, text))
        return;
    std::wstring taken = in + L".run";
    if (!MoveFileExW(in.c_str(), taken.c_str(), MOVEFILE_REPLACE_EXISTING))
        return;
    DeleteFileW(taken.c_str());
    std::string out;
    for (auto &l : split(text, '\n', false))
    {
        while (!l.empty() && l.back() == '\r')
            l.pop_back();
        if (l.empty())
            continue;
        std::string r = cmd_run(l);
        out += "> " + l + "\n" + r + "\n";
        log("x0.devcmd line=" + lf_q(l));
    }
    append_text(bridge_file(L"s2cmd_out.txt"), out);
#endif
}

WorldEpochFn &world_epoch_fn()
{
    static WorldEpochFn fn = nullptr;
    return fn;
}

static std::atomic<bool> g_suppressStall{false};

void x0_tick_frame()
{
    if (g_gameThread == 0)
        g_gameThread = GetCurrentThreadId();
    static bool inited = false;
    double t = now();
    g_fStart = t;
    nola::watchdog::Watchdog::get().beat(g_lastEpoch);
    nola::watchdog::Watchdog::get().set_phase("frame_start");
    sched().topName.clear();
    sched().topMs = 0;
    {
        static double fl_last = -1, fl_stat = -1;
        if (fl_last > 0)
        {
            double gap = t - fl_last;
            double gapMs = gap * 1000.0;
            g_fgMax = std::max(g_fgMax, gap);
            if (gapMs < 16.0)
                ++g_fgBkt[0];
            else if (gapMs < 33.0)
                ++g_fgBkt[1];
            else if (gapMs < 50.0)
                ++g_fgBkt[2];
            else if (gapMs < 100.0)
                ++g_fgBkt[3];
            else
                ++g_fgBkt[4];
            static const Flag f_stallms{"stallms", 250.0};
            bool suppress = g_suppressStall.exchange(false, std::memory_order_acq_rel);
            if (gapMs >= f_stallms.d())
            {
                if (suppress)
                    logf(LogLevel::Debug, "perf.stall_suppressed ms=%.1f why=lshold", gapMs);
                else
                    logf(LogLevel::Warn,
                         "perf.stall ms=%.1f mod_ms=%.1f top=%s top_ms=%.1f nat_ms=%.1f nat_top=%s nat_top_ms=%.1f",
                         gapMs, g_prevMod, g_prevTop.empty() ? "-" : lf_q(g_prevTop).c_str(), g_prevTopMs, g_prevNat,
                         g_prevNatTop.empty() ? "-" : lf_q(g_prevNatTop).c_str(), g_prevNatTopMs);
            }
        }
        fl_last = t;
        ++g_fgN;
        if (fl_stat < 0)
            fl_stat = t;
        else if (t - fl_stat >= 10)
        {
            double avgNola = g_fgN > 0 ? g_fgNolaSum / (double)g_fgN : 0.0;
            g_lastFgFrames = g_fgN;
            g_lastFgMaxMs = g_fgMax * 1000.0;
            g_lastFgNolaAvg = avgNola;
            g_lastFgNolaMax = g_fgNolaMax;
            for (int i = 0; i < 5; ++i)
                g_lastFgBkt[i] = g_fgBkt[i];
            logf("perf.framegap10 frames=%lld max_ms=%.1f b0=%u b1=%u b2=%u b3=%u b4=%u nola_avg_ms=%.2f "
                 "nola_max_ms=%.1f",
                 (long long)g_fgN, g_fgMax * 1000.0, g_fgBkt[0], g_fgBkt[1], g_fgBkt[2], g_fgBkt[3], g_fgBkt[4],
                 avgNola, g_fgNolaMax);
            fl_stat = t;
            g_fgMax = 0;
            g_fgN = 0;
            g_fgNolaSum = 0;
            g_fgNolaMax = 0;
            for (int i = 0; i < 5; ++i)
                g_fgBkt[i] = 0;
        }
    }
    auto phase = [](const char *n, auto &&fn) {
        nola::watchdog::Watchdog::get().set_phase(n);
        auto c0 = std::chrono::steady_clock::now();
        fn();
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        sched().note_top(n, ms);
    };
    phase("x0/flags", [&] { flags_poll(t, false); });
    if (auto fn = world_epoch_fn())
        phase("x0/epoch", [&] { g_lastEpoch = fn(); });
    if (!inited)
    {
        inited = true;
        seh_boot();
        run_mod_inits();
        every(Mod::x0, "io", Rate::t50, [] { io_tick(); });
        // Pre-io receive drain: consume datagrams already queued so the
        // snapshot a frame carries is parsed on that same frame instead of
        // waiting for the next 30 Hz tick.
        every(
            Mod::x0, "ioRxFast", Rate::frame,
            [] {
                if (!port(Mod::x0))
                    return;
                bridge().io_rx_drain_fast(now());
            },
            -5);
        every(Mod::x0, "state", Rate::t1000, [] { state_tick(); });
        every(Mod::x0, "status60", Rate::t1000, [] {
            static double at = now();
            if (!port(Mod::x0) || now() - at < 60)
                return;
            at = now();
            auto &B = bridge();
            char b[300];
            std::snprintf(b, sizeof b, "x0.stat60 out=%lld in=%lld peer=%d live=%d nonce=%s", (long long)B.outs,
                          (long long)B.ins, (int)B.peer.p.state, (int)B.peer.p.live, B.nonce.c_str());
            std::string st = status_text("");
            const std::string tops = B.wire_top_tags(now(), 5);
            B.wire_window_rotate(now());
            const std::string line = std::string(b) + " top_tags=" + lf_q(tops.empty() ? std::string("none") : tops);
            log(st.empty() ? line : (line + " rows=" + lf_q(st)));
            log(perf_window_line(true));
            log(sys_line());
            log(threads_line());
        });
    }
    {
        nola::watchdog::Watchdog::get().set_phase("x0/dispatch");
        auto &B = bridge();
        B.top_con_name.clear();
        B.top_con_ms = 0;
        auto c0 = std::chrono::steady_clock::now();
        B.dispatch();
        double dms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        std::string dname =
            (!B.top_con_name.empty() && B.top_con_ms > 0.5) ? ("x0/dispatch(" + B.top_con_name + ")") : "x0/dispatch";
        sched().note_top(dname, dms);
    }
    phase("x0/logs", [] {
        auto &B = bridge();
        std::vector<std::string> l;
        {
            std::lock_guard<std::mutex> g(B.mu);
            l.swap(B.logs);
        }
        for (auto &s : l)
            log(s);
    });
    phase("x0/keys", [] { keys_tick(); });
    phase("x0/cmd", [] { cmd_poll(); });
    nola::watchdog::Watchdog::get().set_phase("x0/sched");
    sched().tick(t);
}

void x0_tick_end()
{
    nola::watchdog::Watchdog::get().end_tick();
    g_prevMod = g_fStart > 0 ? (now() - g_fStart) * 1000 : 0;
    g_prevTop = sched().topName;
    g_prevTopMs = sched().topMs;
    if (auto fn = nat_frame_fn())
    {
        const char *nt = "-";
        double ntms = 0;
        g_prevNat = fn(nt, ntms);
        g_prevNatTop = nt ? nt : "-";
        g_prevNatTopMs = ntms;
    }
    else
    {
        g_prevNat = 0;
        g_prevNatTop = "-";
        g_prevNatTopMs = 0;
    }
    double tot = g_prevMod + g_prevNat;
    g_fgNolaSum += tot;
    if (tot > g_fgNolaMax)
        g_fgNolaMax = tot;
}
} // namespace x0::in

namespace x0
{
void suppress_stall_frame()
{
    in::g_suppressStall.store(true, std::memory_order_release);
}

int rearm_all(const char *modFilter)
{
    int n = 0;
    for (auto &r : in::sched().rows)
        if (in::rearm_match(r.m, modFilter) && in::rearm_clear(r.off, r.errs, r.rs))
            ++n;
    return n + in::bridge().rearm(modFilter);
}
} // namespace x0
