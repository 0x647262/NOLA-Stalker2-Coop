#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "nola_seh.h"
#include <windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <polyhook2/Detour/x64Detour.hpp>
#include "s2x_hot.h"

#include "s2m_lshold_logic.h"
#include "s2m_loadscreen_logic.h"
#include "s2m_oodle.h"
#include "s2m_quest.h"
#include "s2m_strip.h"
#include "s2m_vault.h"
namespace s2m_strip
{
auto strip(const std::string &raw, Report &rep, std::string &err, bool copyClean) -> int;
}
#include "s2m_wpkg.h"
#include "s2m_wsplice.h"
#include "s2r_net.h"
#include "s2r_x0.h"
#include "s2x.h"
#include "nola_perf.h"
#include "s2m_damage.h"
#include "s2n_join_api.h"
#include "s2m_lshold_api.h"

namespace
{
uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

const uintptr_t kGate = 0x389e3b8;
const uintptr_t kMalloc = 0x23cfda2;
const uintptr_t kFree = 0x1fedb86;
const uintptr_t kLoadDelegateVt = 0x8eb3030;
const uintptr_t kLoadDelegateVt2 = 0x8eba5c0;
const uint8_t kGateA[] = {0x56, 0x48, 0x83, 0xec, 0x40, 0x4c, 0x89, 0xc6, 0x48, 0x8b, 0x05};
const uint8_t kGateB[] = {0x48, 0x31, 0xe0, 0x48, 0x89, 0x44, 0x24, 0x38, 0x83, 0x79, 0x08, 0x00, 0x74,
                          0x32, 0x48, 0x8b, 0x09, 0x48, 0x85, 0xc9, 0x74, 0x2a, 0x48, 0x8b, 0x06};
const uint8_t kMallocSig[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                              0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x78};
const uint8_t kFreeSig[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                            0x55, 0x53, 0x48, 0x83, 0xec, 0x58, 0x48, 0x85, 0xc9};

struct Del
{
    void *data;
    int32_t size;
    int32_t pad;
};

struct Arr
{
    uint8_t *data;
    int32_t num;
    int32_t max;
};

using GateFn = void (*)(Del *, uint64_t, Arr *);
using DtorFn = void *(*)(void *, int);
using MallocFn = void *(*)(uint64_t, uint32_t);
using FreeFn = void (*)(void *);

x0::Flag F_lshold("lshold");
x0::Flag F_ldstrip("ldstrip");

uint64_t g_tramp = 0;
PLH::x64Detour *g_det = nullptr;
bool g_tried = false;
bool g_pass = false;
std::atomic<bool> g_resume{false};
bool g_joined = false;
uint64_t g_rearmPawn = 0;
double g_rearmUntil = 0;
int g_lbSeen = 0;
std::string g_sess;
int g_n = 0;
std::string g_prefetchId;
double g_prefetchAt = -1e9;
long long g_lastReqMs = 0;
constexpr double kPrefetchMaxAge = 60.0;

// Rejoin timeline of one host-driven reload, in seconds from the moment the load began on this peer (the early
// follow of the host's load; the hold itself when there was none): the host world became current, the first
// bulk of the transfer arrived, the transfer completed, the peer was back in game.
struct RejoinTl
{
    bool pending = false;
    double t0 = 0, save = -1, tx = -1, done = -1;
    uint64_t rxPrev = 0;
    double rxPrevAt = 0;
};
RejoinTl g_rtl;
double g_rtlRearmAt = -1e9;

void rtl_begin(double now)
{
    g_rtl = RejoinTl{};
    g_rtl.pending = true;
    g_rtl.t0 = (now - g_rtlRearmAt) < 60.0 ? g_rtlRearmAt : now;
    g_rtlRearmAt = -1e9;
}

void rtl_mark(double &slot, double now)
{
    if (g_rtl.pending && slot < 0)
        slot = now - g_rtl.t0;
}

std::string rtl_fmt(double v)
{
    if (v < 0)
        return "-";
    char b[32];
    std::snprintf(b, sizeof b, "%.1f", v);
    return b;
}

void rtl_rx(uint64_t rx, double now)
{
    if (!g_rtl.pending || g_rtl.tx >= 0)
        return;
    if (lsh::tx_burst(g_rtl.rxPrev, g_rtl.rxPrevAt, rx, now))
        g_rtl.tx = g_rtl.rxPrevAt - g_rtl.t0;
    if (g_rtl.rxPrevAt <= 0 || now - g_rtl.rxPrevAt >= 0.25)
    {
        g_rtl.rxPrev = rx;
        g_rtl.rxPrevAt = now;
    }
}

void rtl_emit_in_game(double now)
{
    if (!g_rtl.pending)
        return;
    g_rtl.pending = false;
    x0::logf("vault.rejoin_tl side=client t_save=%s t_tx_start=%s t_tx_done=%s t_in_game=%s",
             rtl_fmt(g_rtl.save).c_str(), rtl_fmt(g_rtl.tx).c_str(), rtl_fmt(g_rtl.done).c_str(),
             rtl_fmt(now - g_rtl.t0).c_str());
}

std::string next_world_id()
{
    long long ms = lsh::epoch_ms();
    if (ms <= g_lastReqMs)
        ms = g_lastReqMs + 1;
    g_lastReqMs = ms;
    return s2m_wpkg::world_id(ms);
}

struct Job
{
    std::mutex m;
    uint64_t gen = 0;
    int st = 0;
    bool installed = false; // raw was already moved into the engine's own save buffer
    std::string raw, detail;
    std::string quick; // logfmt fields of the quickslot restore for this load
    std::thread worker;
    bool shutdownReg = false;
};

using Quick = std::optional<std::array<std::string, 4>>;

// The local player's quickslots from the newest record this client holds for the host session it is joining.
Quick own_quick()
{
    std::array<std::string, 4> q;
    if (s2m_vault::own_quick_for_load(q))
        return q;
    return std::nullopt;
}

struct Hold
{
    bool on = false;
    Del del{};
    uint64_t code = 0;
    Arr raw{};
    std::string id;
    double t0 = 0, waitBase = 0, logAt = 0, rxAt = 0, pollAt = 0;
    double sxAt = -1.0, stripMs = 0, spliceT0 = 0, spliceMs = 0, spliceReadyAt = 0;
    uint64_t rx = 0;
    lsx::Hw host = lsx::Hw::none;
    bool hostSeenWorld = false;
    bool splicing = false;
    std::string ap, cid, hguid;
    int kh = -1, hs = -1;
    bool fresh = false;
};

Hold g_h;
nola::perf::Waterfall g_wf;
Job g_job;
struct RamPkg
{
    std::mutex m;
    bool ready = false;
    std::string id;
    std::string data;
} g_ramPkg;
std::string g_last = "none";
int g_stripN = 0, g_stripBodies = 0;
std::string g_stripLast = "none";

using nola::lf_q;

void strip_load(Arr *raw)
{
    std::string in(reinterpret_cast<const char *>(raw->data), (size_t)raw->num);
    uint32_t ver = 0;
    if (in.size() >= 4)
        std::memcpy(&ver, in.data(), 4);
    s2m_strip::Report rep;
    std::string err;
    int rc = -1;
    auto t0 = GetTickCount64();
    try
    {
        rc = s2m_strip::strip(in, rep, err, false);
    }
    catch (const std::exception &x)
    {
        err = std::string("exception: ") + x.what();
    }
    catch (...)
    {
        err = "exception";
    }
    unsigned long long ms = GetTickCount64() - t0;
    ++g_stripN;
    if (rc != s2m_strip::kOk)
    {
        g_stripLast = "refused " + std::to_string(rc);
        x0::logf(x0::LogLevel::Warn, "lshold.strip ok=0 rc=%d ver=0x%x ms=%llu err=%s", rc, ver, ms, lf_q(err).c_str());
        return;
    }
    if ((rep.removed[0] == 0 && rep.removed[3] == 0) || rep.raw.empty())
    {
        g_stripLast = "clean";
        x0::logf("lshold.strip ok=1 bodies=0 ver=0x%x ms=%llu", ver, ms);
        return;
    }
    void *p = reinterpret_cast<MallocFn>(exe() + kMalloc)((uint64_t)rep.raw.size(), 0);
    if (!p)
    {
        g_stripLast = "malloc failed";
        x0::logf(x0::LogLevel::Warn, "lshold.strip ok=0 why=malloc_fail ver=0x%x", ver);
        return;
    }
    std::memcpy(p, rep.raw.data(), rep.raw.size());
    reinterpret_cast<FreeFn>(exe() + kFree)(raw->data);
    raw->data = static_cast<uint8_t *>(p);
    raw->num = (int32_t)rep.raw.size();
    raw->max = (int32_t)rep.raw.size();
    g_stripBodies += (int)rep.removed[0];
    g_stripLast = rep.summary();
    x0::logf("lshold.strip ok=1 bodies=%zu ver=0x%x in_b=%zu out_b=%zu ms=%llu summary=%s", rep.removed[0], ver,
             in.size(), rep.raw.size(), ms, lf_q(rep.summary()).c_str());
}

bool relay_rx(uint64_t &rx)
{
    s2r::Stats st;
    if (!s2r::x0_stats(st))
        return false;
    rx = st.tot_recv + st.roster_rx + st.peer_rx;
    return true;
}

std::string sess_key()
{
    return std::to_string(s2r::x0_session_mode()) + "|" + s2r::x0_session_peer();
}

void arm_ram_want(const std::string &reqId)
{
    if (reqId.empty() || x0::fi("hostinvsave", 1) != 1)
        return;
    {
        std::lock_guard<std::mutex> lk(g_ramPkg.m);
        g_ramPkg.ready = false;
        g_ramPkg.id.clear();
        g_ramPkg.data.clear();
    }
    s2r::x0_set_sx_raw_want(reqId, s2m_vault::client_cdc_base_hguid(), [](const std::string &wid, std::string data) {
        std::lock_guard<std::mutex> lk(g_ramPkg.m);
        g_ramPkg.ready = true;
        g_ramPkg.id = wid;
        g_ramPkg.data = std::move(data);
    });
}

void clear_ram_want()
{
    s2r::x0_clear_sx_raw_want();
    std::lock_guard<std::mutex> lk(g_ramPkg.m);
    g_ramPkg.ready = false;
    g_ramPkg.id.clear();
    g_ramPkg.data.clear();
}

void clear_prefetch(bool cancelWant)
{
    const bool had = !g_prefetchId.empty();
    g_prefetchId.clear();
    g_prefetchAt = -1e9;
    if (cancelWant && had && !g_h.on)
    {
        clear_ram_want();
        const std::wstring &br = x0::bridge_dir();
        if (!br.empty())
        {
            std::string none;
            s2n_join_api_want(&br, &none);
        }
    }
}

void track_joined()
{
    std::string k = sess_key();
    if (!x0::is_client() || !s2r::x0_active() || k != g_sess)
    {
        if (g_joined)
            x0::logf("lshold.session act=reset sess=%s", lf_q(k).c_str());
        g_joined = false;
        g_sess = k;
        clear_prefetch(true);
        if (!x0::is_client() || !s2r::x0_active())
            return;
    }
    if (!g_joined && !g_h.on && x0::peer().state == x0::Peer::up)
    {
        x0::Ref pw = x0::first_of(L"BP_Stalker2Character_C");
        if (pw.valid())
        {
            if (g_rearmUntil > 0 && x0::now() < g_rearmUntil && (g_rearmPawn == 0 || pw.address() == g_rearmPawn))
                return;
            g_rearmUntil = 0;
            g_rearmPawn = 0;
            g_joined = true;
            x0::log("lshold.session act=joined");
            rtl_emit_in_game(x0::now());
        }
    }
}

bool del_free_seh(Del *d, FreeFn fr)
{
    __try
    {
        if (d->size != 0 && d->data)
        {
            auto vt = *reinterpret_cast<void (***)(void *, int)>(d->data);
            vt[0](d->data, 0);
        }
        if (d->data)
            fr(d->data);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

void del_free(Del *d)
{
    auto fr = reinterpret_cast<FreeFn>(exe() + kFree);
    if (!del_free_seh(d, fr))
        x0::log(x0::LogLevel::Error, "lshold.del_free ok=0 why=exception");
    d->data = nullptr;
    d->size = 0;
}

void resume(Arr a, const char *how)
{
    uint8_t obj[0x40] = {};
    std::memcpy(obj + 8, &g_h.del, sizeof(Del));
    obj[0x18] = (uint8_t)(g_h.code & 0xff);
    Del *d = reinterpret_cast<Del *>(obj + 8);
    double held = x0::now() - g_h.t0;
    {
        std::lock_guard<std::mutex> l(g_job.m);
        ++g_job.gen;
        g_job.st = 0;
        g_job.installed = false;
        g_job.raw.clear();
        g_job.detail.clear();
    }
    g_h.splicing = false;
    g_h.on = false;
    g_h.del = Del{};
    g_h.raw = Arr{};
    const double sxS = g_h.sxAt >= 0.0 ? g_h.sxAt - g_h.t0 : -1.0;
    const double hostWait = g_h.spliceReadyAt > 0.0 ? x0::now() - g_h.spliceReadyAt : 0.0;
    x0::logf(
        "lshold.release seq=%d how=%s held_s=%.1f raw_b=%d sx_s=%.2f strip_ms=%.1f splice_ms=%.1f host_wait_s=%.2f",
        g_n, how, held, a.num, sxS, g_h.stripMs, g_h.spliceMs, hostWait);
    const auto deserT0 = std::chrono::steady_clock::now();
    g_pass = true;
    // Synchronous UE5 save deserialization (~25 MB at join) runs here on the GameThread and cannot be
    // offloaded: it IS the load. g_resume keeps lsh::busy() true for its whole duration so the hang
    // watchdog (loadingFn = s2m_lshold_busy) and the save/bodies gates treat it as loading instead of
    // counting a multi-second mod hang.
    g_resume.store(true, std::memory_order_relaxed);
    reinterpret_cast<GateFn>(g_tramp)(d, g_h.code, &a);
    g_resume.store(false, std::memory_order_relaxed);
    x0::suppress_stall_frame();
    g_pass = false;
    const double deserMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - deserT0).count();
    del_free(d);
    x0::logf("lshold.deserialized seq=%d raw_b=%d deser_ms=%.1f expected_stall=1", g_n, a.num, deserMs);
}

void release_stock(const std::string &why)
{
    s2m_vault::client_note_loaded_kh(-1);
    clear_ram_want();
    clear_prefetch(false);
    const std::wstring &br = x0::bridge_dir();
    std::string none;
    s2n_join_api_want(&br, &none);
    if (F_ldstrip.on() && g_h.raw.data && g_h.raw.num > 0)
    {
        const double s0 = x0::now();
        strip_load(&g_h.raw);
        g_h.stripMs += (x0::now() - s0) * 1000.0;
    }
    g_last = "stock: " + why;
    x0::logf("lshold.fallback why=%s", lf_q(why).c_str());
    resume(g_h.raw, "own_save");
}

// Runs on the GameThread with the payload the worker already prepared: client_applied.txt is written
// and, when it fits, the spliced bytes sit in the buffer the engine allocated for the client's own
// save. Nothing here allocates, copies or touches the disk, so the only blocking work left on this
// frame is the engine deserialize itself.
void apply_splice(const std::string &raw, const std::string &detail, const std::string &quick, bool installed)
{
    Arr a{};
    if (installed && g_h.raw.data)
    {
        a = Arr{g_h.raw.data, (int32_t)raw.size(), g_h.raw.max};
    }
    else
    {
        void *p = reinterpret_cast<MallocFn>(exe() + kMalloc)((uint64_t)raw.size(), 0);
        if (!p)
        {
            release_stock("FMemory::Malloc of the spliced save failed");
            return;
        }
        std::memcpy(p, raw.data(), raw.size());
        if (g_h.raw.data)
            reinterpret_cast<FreeFn>(exe() + kFree)(g_h.raw.data);
        a = Arr{static_cast<uint8_t *>(p), (int32_t)raw.size(), (int32_t)raw.size()};
    }
    g_h.raw = Arr{};
    g_last = "host world " + g_h.id;
    if (!quick.empty())
        x0::logf("lshold.quick %s", quick.c_str());
    x0::logf("lshold.apply ok=1 mode=%s hs=%d kh=%d cid=%s detail=%s", g_h.fresh ? "host_player" : "client_char",
             g_h.hs, g_h.kh, g_h.cid.c_str(), lf_q(detail).c_str());
    if (x0::fi("hostinvsave", 1) == 1 || x0::fi("sharedstash", 1) == 1)
        s2m_vault::client_on_host_save_loaded(g_h.hguid, g_h.hs, g_h.kh);
    else
        s2m_vault::client_note_loaded_kh(g_h.kh);
    resume(a, g_h.fresh ? "host_world" : "host_world_spliced");
}

// Worker thread: splice, write client_applied.txt and stage the bytes (in place in the engine's own
// save buffer when they fit). Everything that allocates, copies or hits the disk happens here, so the
// join frame on the GameThread only swaps pointers before the engine deserialize.
void work(uint64_t myGen, const uint8_t *cli, int32_t cliN, std::string world, bool fresh, bool own, bool strip,
          bool keepHostQ, std::set<std::string> qSids, lsh::SpawnPosInput spIn, std::string ap, std::wstring br,
          uint8_t *dst, int32_t cap, Quick quick)
{
    std::string rc, raw, err, d, quickNote;
    bool installed = false;
    int st = 2;
    try
    {
        // The client's own save stays in the buffer the engine allocated: copy it here, not on the
        // GameThread. The in-place install below happens last, so `dst` is still the client save here.
        if (cli && cliN > 0)
            rc.assign(reinterpret_cast<const char *>(cli), (size_t)cliN);
        if (spIn.allowClientPos && spIn.sameCampaign && (spIn.hasHostLive || spIn.hasHostPkg))
        {
            float cpos[3] = {};
            if (lsh::read_raw_player_pos(rc, cpos))
            {
                spIn.hasClientPos = true;
                spIn.clientPos[0] = cpos[0];
                spIn.clientPos[1] = cpos[1];
                spIn.clientPos[2] = cpos[2];
            }
        }
        const lsh::SpawnPosOut sp = lsh::decide_spawn_pos(spIn);
        s2m_savefile::Opt o;
        o.keepPos = !own;
        o.vitals = true;
        o.strip = strip;
        o.keepHostQuestItems = keepHostQ;
        o.questSids = std::move(qSids);
        o.hasOverridePos = sp.hasPos;
        if (sp.hasPos)
        {
            o.overridePos[0] = sp.pos[0];
            o.overridePos[1] = sp.pos[1];
            o.overridePos[2] = sp.pos[2];
        }
        if (fresh && quick)
        {
            o.hasQuick = true;
            o.quick = *quick;
        }
        s2m_wsplice::Out out;
        auto t0 = GetTickCount64();
        if (s2m_wsplice::run_raw(rc, world, s2m_oodle::codec(), o, fresh, out, raw, err))
        {
            if (!fresh || !quick)
                quickNote = lsh::quick_note("none", lsh::quick_missing_why(fresh, true), std::nullopt);
            else if (out.quickAct.empty())
                quickNote = lsh::quick_note("fail", "not_attempted", quick);
            else
                quickNote = lsh::quick_note(out.quickAct.c_str(), out.quickWhy, quick);
            if (!s2m_wpkg::write_atomic(br + L"client_applied.txt", ap))
            {
                d = "client_applied.txt not written";
            }
            else
            {
                st = 1;
                char b[480];
                if (sp.distM >= 0.0)
                    std::snprintf(
                        b, sizeof b,
                        "world %zu B, client %zu B -> %zu B raw, %zu items, money %u, spawn=%s(%.0fm), %s, %llu ms",
                        out.worldRaw, out.clientRaw, out.outRaw, out.items, out.money, sp.src, sp.distM,
                        out.strip.empty() ? "not stripped" : out.strip.c_str(),
                        (unsigned long long)(GetTickCount64() - t0));
                else
                    std::snprintf(b, sizeof b,
                                  "world %zu B, client %zu B -> %zu B raw, %zu items, money %u, spawn=%s, %s, %llu ms",
                                  out.worldRaw, out.clientRaw, out.outRaw, out.items, out.money, sp.src,
                                  out.strip.empty() ? "not stripped" : out.strip.c_str(),
                                  (unsigned long long)(GetTickCount64() - t0));
                d = b;
            }
        }
        else
            d = err;
    }
    catch (const std::exception &x)
    {
        d = std::string("exception: ") + x.what();
    }
    catch (...)
    {
        d = "exception";
    }
    std::lock_guard<std::mutex> l(g_job.m);
    if (myGen != g_job.gen)
        return;
    // Last step under g_job.m after verifying myGen == g_job.gen so a stale/cancelled worker
    // never mutates dst, and a failure above never hands a half-written save to release_stock.
    if (st == 1)
    {
        installed = lsh::fits_in_place(dst, cap, raw.size());
        if (installed)
            std::memmove(dst, raw.data(), raw.size());
    }
    g_job.raw = std::move(raw);
    g_job.detail = d;
    g_job.quick = std::move(quickNote);
    g_job.installed = installed;
    g_job.st = st;
}

void work_raw_ram(uint64_t myGen, std::string rw, bool strip, lsh::SpawnPosInput spIn, std::string ap, std::wstring br,
                  uint8_t *dst, int32_t cap, Quick quick)
{
    std::string detail, quickNote;
    bool installed = false;
    int st = 2;
    try
    {
        const auto t0 = GetTickCount64();
        const lsh::SpawnPosOut sp = lsh::decide_spawn_pos(spIn);
        std::string stripStr = "not stripped";
        if (strip)
        {
            s2m_strip::Report sr;
            std::string e;
            int sc = s2m_strip::strip(rw, sr, e);
            if (sc == s2m_strip::kOk)
            {
                stripStr = sr.summary();
                rw = std::move(sr.raw);
            }
            else
            {
                stripStr = "passthrough (" + e + ")";
            }
        }
        bool patchedPos = false;
        try
        {
            auto wPr = s2m_savefile::parse_expected(rw, false);
            if (wPr && sp.hasPos && wPr->unit.atPos > 0)
            {
                float pos[3] = {sp.pos[0], sp.pos[1], sp.pos[2]};
                s2m_savefile::patch_pos(rw, wPr->unit.atPos, pos);
                patchedPos = true;
            }
            if (!quick)
                quickNote = lsh::quick_note("none", lsh::quick_missing_why(true, false), std::nullopt);
            else if (!wPr)
                quickNote = lsh::quick_note("fail", "world_parse", quick);
            else
            {
                std::string why;
                const bool ok = s2m_savefile::patch_quick(rw, *wPr, *quick, why);
                quickNote = lsh::quick_note(s2m_savefile::quick_act(ok, why), why, quick);
            }
        }
        catch (const std::exception &)
        {
            patchedPos = false;
            if (quickNote.empty())
                quickNote = lsh::quick_note("fail", "exception", quick);
        }
        if (!s2m_wpkg::write_atomic(br + L"client_applied.txt", ap))
        {
            detail = "client_applied.txt not written";
        }
        else
        {
            char b[320];
            std::snprintf(b, sizeof b, "ram_cdc %zu B, spawn=%s%s, %s, %llu ms", rw.size(), sp.src,
                          patchedPos ? "" : "_post", stripStr.c_str(), (unsigned long long)(GetTickCount64() - t0));
            detail = b;
            st = 1;
        }
    }
    catch (const std::exception &x)
    {
        detail = std::string("ram_cdc exception: ") + x.what();
    }
    catch (...)
    {
        detail = "ram_cdc exception";
    }
    std::lock_guard<std::mutex> l(g_job.m);
    if (myGen != g_job.gen)
        return;
    if (st == 1)
    {
        installed = lsh::fits_in_place(dst, cap, rw.size());
        if (installed)
            std::memmove(dst, rw.data(), rw.size());
    }
    g_job.raw = std::move(rw);
    g_job.detail = std::move(detail);
    g_job.quick = std::move(quickNote);
    g_job.installed = installed;
    g_job.st = st;
}

void take_pkg_from_blob(std::string blob, bool fromRam)
{
    if (g_h.on && g_h.sxAt < 0.0)
        g_h.sxAt = x0::now();
    std::wstring br = x0::bridge_dir();
    std::string e;
    if (blob.rfind("NOLA_CDC1", 0) == 0)
    {
        std::string hguid, cid, ap, rw, err;
        int hs = 0, kh = 0;
        bool hasPos = false;
        double hpos[3] = {};
        if (!s2m_vault::client_take_raw_world(blob, hguid, cid, hs, kh, ap, hasPos, hpos, rw, err))
        {
            release_stock("cdc decode failed (" + err + ")");
            return;
        }
        DeleteFileW((br + L"sx_in.pkg").c_str());
        std::string none;
        s2n_join_api_want(&br, &none);
        clear_ram_want();

        g_h.fresh = true;
        g_h.ap = std::move(ap);
        g_h.cid = cid.empty() ? "-" : cid;
        g_h.hguid = std::move(hguid);
        g_h.kh = kh;
        g_h.hs = hs;

        uint64_t myGen = 0;
        std::thread oldTh;
        bool regShutdown = false;
        {
            std::lock_guard<std::mutex> l(g_job.m);
            oldTh = std::move(g_job.worker);
            myGen = ++g_job.gen;
            g_job.st = 0;
            g_job.installed = false;
            g_job.raw.clear();
            g_job.detail.clear();
            if (!g_job.shutdownReg)
            {
                g_job.shutdownReg = true;
                regShutdown = true;
            }
        }
        if (oldTh.joinable())
            oldTh.join();
        if (regShutdown)
            x0::hot::on_shutdown([] {
                clear_ram_want();
                std::thread t;
                {
                    std::lock_guard<std::mutex> l(g_job.m);
                    ++g_job.gen;
                    t = std::move(g_job.worker);
                }
                if (t.joinable())
                    t.join();
            });
        g_h.splicing = true;
        g_h.spliceT0 = x0::now();
        const x0::Snap &sn = x0::remote(0);
        const double now = x0::now();
        const double xyMax = x0::fd("kzxy", 5000000.0);
        const double zMin = x0::fd("killz", -20000.0);
        const double zMax = x0::fd("kztop", 1000000.0);
        lsh::OverridePosInput ovIn;
        ovIn.ok = sn.ok;
        ovIn.has_pos = sn.has_pos;
        ovIn.recv = sn.recv;
        ovIn.now = now;
        ovIn.x = sn.x;
        ovIn.y = sn.y;
        ovIn.z = sn.z;
        ovIn.xyMax = xyMax;
        ovIn.zMin = zMin;
        ovIn.zMax = zMax;
        const bool hasLivePos = lsh::override_pos_ok(ovIn);
        const bool hasPkgPos = hasPos && lsh::pos_in_world(hpos[0], hpos[1], hpos[2], xyMax, zMin, zMax);
        bool sameCid = false, hasClientPos = false;
        double cliPos[3] = {};
        if (s2m_vault::client_prefetched_spawn_input(g_h.hguid, sameCid, hasClientPos, cliPos))
            hasClientPos = hasClientPos && lsh::pos_in_world(cliPos[0], cliPos[1], cliPos[2], xyMax, zMin, zMax);
        lsh::SpawnPosInput spIn;
        spIn.hasHostLive = hasLivePos;
        if (hasLivePos)
        {
            spIn.hostLive[0] = sn.x;
            spIn.hostLive[1] = sn.y;
            spIn.hostLive[2] = sn.z;
        }
        spIn.hasHostPkg = hasPkgPos;
        if (hasPkgPos)
        {
            spIn.hostPkg[0] = hpos[0];
            spIn.hostPkg[1] = hpos[1];
            spIn.hostPkg[2] = hpos[2];
        }
        spIn.sameCampaign = sameCid;
        spIn.allowClientPos = (x0::fi("wspos", 1) == 1) && sameCid && hasClientPos;
        spIn.hasClientPos = hasClientPos;
        if (hasClientPos)
        {
            spIn.clientPos[0] = static_cast<float>(cliPos[0]);
            spIn.clientPos[1] = static_cast<float>(cliPos[1]);
            spIn.clientPos[2] = static_cast<float>(cliPos[2]);
        }
        spIn.leashM = x0::fd("leashm", 350.0);
        spIn.xyMax = xyMax;
        spIn.zMin = zMin;
        spIn.zMax = zMax;
        x0::logf("lshold.cdc_apply id=%s save=%s raw_b=%zu wire_b=%zu ram=%d", g_h.id.c_str(),
                 g_h.hguid.empty() ? "-" : g_h.hguid.substr(0, 8).c_str(), rw.size(), blob.size(), fromRam ? 1 : 0);
        std::thread nw(work_raw_ram, myGen, std::move(rw), x0::fi("wstrip", 1) == 1, spIn, g_h.ap, br, g_h.raw.data,
                       g_h.raw.max, own_quick());
        {
            std::lock_guard<std::mutex> l(g_job.m);
            g_job.worker = std::move(nw);
        }
        return;
    }

    auto pk = s2m_wpkg::parse_expected(blob);
    if (!pk || pk->id != g_h.id)
    {
        const std::string why = pk ? std::string() : pk.error().detail;
        release_stock("host world package unreadable (" + (why.empty() ? std::string("sx_in.pkg") : why) + ")");
        return;
    }
    s2m_wpkg::Pkg k = std::move(*pk);
    const bool wasHit = k.hit;
    if (wasHit && !s2m_wpkg::fulfill_cached(br, k, e))
    {
        DeleteFileW((br + L"sx_in.pkg").c_str());
        DeleteFileW((br + L"wp_cache.txt").c_str());
        DeleteFileW((br + L"wp_cache.sav").c_str());
        DeleteFileW((br + L"wp_cache_camp.sav").c_str());
        const std::string oldId = g_h.id;
        std::string newId = next_world_id();
        if (!s2n_join_api_want(&br, &newId))
        {
            x0::logf(x0::LogLevel::Warn, "lshold.cache_miss old_id=%s new_id=%s err=%s act=release_stock",
                     oldId.c_str(), newId.c_str(), lf_q(e).c_str());
            release_stock("host world cache miss (" + e + ")");
            return;
        }
        g_h.id = std::move(newId);
        arm_ram_want(g_h.id);
        g_h.pollAt = 0;
        x0::logf(x0::LogLevel::Warn, "lshold.cache_miss old_id=%s new_id=%s err=%s act=retry_full", oldId.c_str(),
                 g_h.id.c_str(), lf_q(e).c_str());
        return;
    }
    DeleteFileW((br + L"sx_in.pkg").c_str());
    std::string none;
    s2n_join_api_want(&br, &none);
    clear_ram_want();
    if (!wasHit)
    {
        std::string ce;
        if (!s2m_wpkg::cache_save(br, k, ce))
            x0::logf(x0::LogLevel::Warn, "wpkg.cache ok=0 err=%s", lf_q(ce).c_str());
        else
            x0::logf("wpkg.cache ok=1 bytes=%zu hash=%s", k.data.size(), s2m_wpkg::hex16(k.hash).c_str());
    }
    else
    {
        x0::logf("wpkg.cache act=hit bytes=%zu hash=%s", k.data.size(), s2m_wpkg::hex16(k.hash).c_str());
    }
    std::string ape;
    bool apOk = x0::fi("lscrlf", 1) == 1 ? x0::read_text(br + L"client_applied.txt", ape)
                                         : s2m_wpkg::read_file(br + L"client_applied.txt", ape);
    if (!apOk)
        ape.clear();
    lsh::Ap a = lsh::parse_ap(ape);
    const bool hostInv = x0::fi("hostinvsave", 1) == 1;
    g_h.fresh = hostInv || (lsh::is_other(a, k.cid, x0::fi("cswc", 1)) && x0::fi("sxscope", 1) == 1);
    g_h.ap = k.ap;
    g_h.cid = k.cid.empty() ? "-" : k.cid;
    g_h.hguid = k.guid;
    g_h.kh = k.kh;
    g_h.hs = k.hs;
    if (!s2m_oodle::ready(e))
    {
        release_stock("Oodle not ready: " + e);
        return;
    }
    uint64_t myGen = 0;
    std::thread oldTh;
    bool regShutdown = false;
    {
        std::lock_guard<std::mutex> l(g_job.m);
        oldTh = std::move(g_job.worker);
        myGen = ++g_job.gen;
        g_job.st = 0;
        g_job.installed = false;
        g_job.raw.clear();
        g_job.detail.clear();
        if (!g_job.shutdownReg)
        {
            g_job.shutdownReg = true;
            regShutdown = true;
        }
    }
    if (oldTh.joinable())
        oldTh.join();
    if (regShutdown)
        x0::hot::on_shutdown([] {
            clear_ram_want();
            std::thread t;
            {
                std::lock_guard<std::mutex> l(g_job.m);
                ++g_job.gen;
                t = std::move(g_job.worker);
            }
            if (t.joinable())
                t.join();
        });
    g_h.splicing = true;
    g_h.spliceT0 = x0::now();
    const bool hostProgressed = k.kh > a.n;
    const bool ownPos = x0::fi("wspos", 1) == 1 && !hostProgressed;
    const bool keepQ = x0::fi("wskeepqi", 1) == 1;
    std::set<std::string> qSids;
    if (keepQ)
    {
        const auto &ql = s2m_quest::qi_list();
        qSids.insert(ql.begin(), ql.end());
    }
    const x0::Snap &sn = x0::remote(0);
    const double now = x0::now();
    const double xyMax = x0::fd("kzxy", 5000000.0);
    const double zMin = x0::fd("killz", -20000.0);
    const double zMax = x0::fd("kztop", 1000000.0);
    lsh::OverridePosInput ovIn;
    ovIn.ok = sn.ok;
    ovIn.has_pos = sn.has_pos;
    ovIn.recv = sn.recv;
    ovIn.now = now;
    ovIn.x = sn.x;
    ovIn.y = sn.y;
    ovIn.z = sn.z;
    ovIn.xyMax = xyMax;
    ovIn.zMin = zMin;
    ovIn.zMax = zMax;
    const bool hasLivePos = lsh::override_pos_ok(ovIn);
    const bool hasPkgPos =
        k.hasHostPos && lsh::pos_in_world(k.hostPos[0], k.hostPos[1], k.hostPos[2], xyMax, zMin, zMax);
    const bool sameCid = a.cid.has_value() && !k.cid.empty() && *a.cid == k.cid;
    const double leashM = x0::fd("leashm", 350.0);
    lsh::SpawnPosInput spIn;
    spIn.hasHostLive = hasLivePos;
    if (hasLivePos)
    {
        spIn.hostLive[0] = sn.x;
        spIn.hostLive[1] = sn.y;
        spIn.hostLive[2] = sn.z;
    }
    spIn.hasHostPkg = hasPkgPos;
    if (hasPkgPos)
    {
        spIn.hostPkg[0] = k.hostPos[0];
        spIn.hostPkg[1] = k.hostPos[1];
        spIn.hostPkg[2] = k.hostPos[2];
    }
    spIn.sameCampaign = sameCid;
    spIn.allowClientPos = ownPos;
    spIn.leashM = leashM;
    spIn.xyMax = xyMax;
    spIn.zMin = zMin;
    spIn.zMax = zMax;
    const double snAge = sn.recv >= 0.0 ? (now - sn.recv) : -1.0;
    x0::logf("lshold.pkg_recv id=%s mode=%s hs=%d kh=%d cid=%s pkg_b=%zu cli_cid=%s cli_n=%d keep_pos=%d "
             "override_pos=%d pkg_hpos=%d sn_age_s=%.1f same_cid=%d leash_m=%.0f",
             k.id.c_str(), g_h.fresh ? "host_player" : "splice", k.hs, k.kh, g_h.cid.c_str(), k.data.size(),
             a.cid ? a.cid->c_str() : "-", a.n, hostProgressed ? 1 : 0, (hasLivePos || hasPkgPos) ? 1 : 0,
             hasPkgPos ? 1 : 0, snAge, sameCid ? 1 : 0, leashM);
    std::thread nw(work, myGen, g_h.raw.data, g_h.raw.num, std::move(k.data), g_h.fresh, ownPos,
                   x0::fi("wstrip", 1) == 1, keepQ && !qSids.empty(), std::move(qSids), spIn, g_h.ap, br, g_h.raw.data,
                   g_h.raw.max, g_h.fresh ? own_quick() : Quick{});
    {
        std::lock_guard<std::mutex> l(g_job.m);
        g_job.worker = std::move(nw);
    }
}

void take_pkg()
{
    const std::wstring &br = x0::bridge_dir();
    std::string blob;
    if (!s2m_wpkg::read_file(br + L"sx_in.pkg", blob))
    {
        release_stock("host world package unreadable (sx_in.pkg)");
        return;
    }
    take_pkg_from_blob(std::move(blob), false);
}

void tick()
{
    s2m_savefile::g_acceptU21 = x0::fi("savebe", 1) == 1;
    const lsh::Kind kind = lsh::next_kind(lsh::TickIn{g_h.on, g_h.splicing, 0});
    if (kind == lsh::Kind::idle)
    {
        track_joined();
        if (lsh::prefetch_expired(g_prefetchId, g_prefetchAt, x0::now(), kPrefetchMaxAge))
            clear_prefetch(true);
        return;
    }
    double t = x0::now();
    if (kind == lsh::Kind::spliceWait)
    {
        int st = 0;
        bool installed = false;
        std::string raw, d, quickNote;
        std::thread doneTh;
        {
            std::lock_guard<std::mutex> l(g_job.m);
            st = g_job.st;
            if (st)
            {
                raw.swap(g_job.raw);
                d = g_job.detail;
                quickNote.swap(g_job.quick);
                installed = g_job.installed;
                g_job.st = 0;
                g_job.installed = false;
                doneTh = std::move(g_job.worker);
            }
        }
        const lsh::Kind done = lsh::next_kind(lsh::TickIn{g_h.on, true, st});
        if (done == lsh::Kind::spliceWait)
            return;
        if (doneTh.joinable())
            doneTh.join();
        g_h.splicing = false;
        g_h.spliceMs = (t - g_h.spliceT0) * 1000.0;
        if (done == lsh::Kind::spliceReady)
        {
            g_h.spliceReadyAt = t;
            apply_splice(raw, d, quickNote, installed);
            if (g_wf.active())
                x0::log(g_wf.finish("splice_apply"));
        }
        else
        {
            release_stock("host world not spliced: " + d);
            if (g_wf.active())
                x0::log(g_wf.finish("splice_fail"));
        }
        return;
    }
    if (!s2r::x0_active() || x0::peer().left)
    {
        release_stock("host left session");
        if (g_wf.active())
            x0::log(g_wf.finish("host_left"));
        return;
    }
    {
        s2r::Roster r;
        uint32_t ep = 0;
        lsx::Hw hw = s2r::x0_roster(r) ? lsx::hw_parse(r.world, &ep) : lsx::Hw::none;
        if (hw != lsx::Hw::none)
            g_h.hostSeenWorld = true;
        if (hw != g_h.host)
        {
            x0::logf("lshold.host_world seq=%d from=%s to=%s epoch=%u held_s=%.1f", g_n, lsx::hw_name(g_h.host),
                     lsx::hw_name(hw), ep, t - g_h.t0);
            if (g_h.host == lsx::Hw::loading && hw == lsx::Hw::none && g_h.hostSeenWorld &&
                x0::peer().state != x0::Peer::up)
            {
                release_stock("host cancelled load");
                if (g_wf.active())
                    x0::log(g_wf.finish("host_cancelled"));
                return;
            }
            if (hw == lsx::Hw::held || hw == lsx::Hw::up)
                rtl_mark(g_rtl.save, t);
            g_h.host = hw;
        }
        g_h.waitBase = lsh::host_wait_base(t, g_h.t0, g_h.waitBase, hw == lsx::Hw::loading || hw == lsx::Hw::held,
                                           x0::fd("lsholdhostmax", 600));
    }
    uint64_t rx = 0;
    if (relay_rx(rx))
    {
        rtl_rx(rx, t);
        if (rx != g_h.rx)
        {
            g_h.rx = rx;
            g_h.rxAt = t;
        }
    }
    lsh::Step s = lsh::step(t, g_h.waitBase, x0::fd("lsholdwait", 120), g_h.rxAt, 20);
    if (s == lsh::Step::timeout)
    {
        release_stock("no host world after " + std::to_string((int)(t - g_h.t0)) + " s");
        if (g_wf.active())
            x0::log(g_wf.finish("timeout"));
        return;
    }
    if (s == lsh::Step::silent)
    {
        release_stock("no data from the host for 20 s");
        if (g_wf.active())
            x0::log(g_wf.finish("silent"));
        return;
    }
    if (t < g_h.pollAt)
        return;
    g_h.pollAt = t + 0.5;
    {
        std::string ramBlob;
        bool hasRam = false;
        {
            std::lock_guard<std::mutex> lk(g_ramPkg.m);
            if (g_ramPkg.ready && g_ramPkg.id == g_h.id)
            {
                ramBlob = std::move(g_ramPkg.data);
                g_ramPkg.ready = false;
                g_ramPkg.id.clear();
                hasRam = true;
            }
        }
        if (hasRam)
        {
            if (lsx::host_loading(g_h.host))
            {
                std::lock_guard<std::mutex> lk(g_ramPkg.m);
                g_ramPkg.ready = true;
                g_ramPkg.id = g_h.id;
                g_ramPkg.data = std::move(ramBlob);
                if (t >= g_h.logAt)
                {
                    g_h.logAt = t + 10;
                    x0::logf("lshold.wait seq=%d id=%s state=ram_ready_host_%s held_s=%.0f", g_n, g_h.id.c_str(),
                             lsx::hw_name(g_h.host), t - g_h.t0);
                }
                return;
            }
            g_wf.mark("sx_xfer");
            rtl_mark(g_rtl.done, t);
            take_pkg_from_blob(std::move(ramBlob), true);
            return;
        }
    }
    const std::wstring &br = x0::bridge_dir();
    std::string st, d;
    if (!s2n_join_api_in(&br, &g_h.id, &st, &d) && st.empty())
        st = "none";
    if (st == "ready")
    {
        if (lsx::host_loading(g_h.host))
        {
            if (t >= g_h.logAt)
            {
                g_h.logAt = t + 10;
                x0::logf("lshold.wait seq=%d id=%s state=pkg_ready_host_%s held_s=%.0f", g_n, g_h.id.c_str(),
                         lsx::hw_name(g_h.host), t - g_h.t0);
            }
            return;
        }
        g_wf.mark("sx_xfer");
        rtl_mark(g_rtl.done, t);
        take_pkg();
        return;
    }
    if (t >= g_h.logAt)
    {
        g_h.logAt = t + 10;
        x0::logf("lshold.wait seq=%d id=%s state=%s held_s=%.0f detail=%s", g_n, g_h.id.c_str(), st.c_str(), t - g_h.t0,
                 lf_q(d).c_str());
    }
}

void gate_detour(Del *del, uint64_t code, Arr *raw)
{
    if (g_pass || g_h.on || !del || !raw)
    {
        reinterpret_cast<GateFn>(g_tramp)(del, code, raw);
        return;
    }
    lsh::Gate g;
    g.flag = F_lshold.i();
    g.sxjoin = x0::fi("sxjoin", 0);
    g.wpkg = x0::fi("wpkg", 1);
    g.client = x0::is_client();
    g.relay = s2r::x0_active();
    g.joined = g_joined;
    void *vt = nullptr;
    g.loadDelegate = del->size != 0 && del->data && rd_seh(del->data, &vt, 8) &&
                     (vt == exe() + kLoadDelegateVt || vt == exe() + kLoadDelegateVt2);
    int lb = s2m_load_begins(nullptr);
    g.loadBegan = lb > g_lbSeen;
    if (g.loadDelegate)
        g_lbSeen = lb;
    g.code = (uint8_t)(code & 0xff);
    g.rawNum = raw->data && raw->num > 0 ? (uint64_t)raw->num : 0;
    if (g.rawNum >= 4)
        rd_seh(raw->data, &g.rawHead, 4);
    lsh::Why y = lsh::decide(g);
    if (y != lsh::Why::hold)
    {
        if (lsh::strip_wanted(g, F_ldstrip.i()))
        {
            strip_load(raw);
            g.rawNum = raw->data && raw->num > 0 ? (uint64_t)raw->num : 0;
        }
        if (y != lsh::Why::off && y != lsh::Why::host && y != lsh::Why::notload)
            x0::logf("lshold.skip why=%s raw_b=%llu", lsh::why_name(y), (unsigned long long)g.rawNum);
        reinterpret_cast<GateFn>(g_tramp)(del, code, raw);
        return;
    }
    const double now = x0::now();
    std::string reqId;
    const bool prefetched = lsh::prefetch_valid(g_prefetchId, g_prefetchAt, now, kPrefetchMaxAge);
    if (prefetched)
    {
        reqId = g_prefetchId;
        clear_prefetch(false);
    }
    else
    {
        if (lsh::prefetch_expired(g_prefetchId, g_prefetchAt, now, kPrefetchMaxAge))
            clear_prefetch(true);
        reqId = next_world_id();
        const std::wstring &br = x0::bridge_dir();
        if (!s2n_join_api_want(&br, &reqId))
        {
            x0::logf(x0::LogLevel::Error, "lshold.want ok=0 id=%s why=write_fail", reqId.c_str());
            reinterpret_cast<GateFn>(g_tramp)(del, code, raw);
            return;
        }
        arm_ram_want(reqId);
    }
    ++g_n;
    g_rearmUntil = 0;
    g_rearmPawn = 0;
    g_h = Hold{};
    g_h.on = true;
    g_h.del = *del;
    del->data = nullptr;
    del->size = 0;
    g_h.code = code;
    g_h.raw = *raw;
    raw->data = nullptr;
    raw->num = 0;
    raw->max = 0;
    g_h.t0 = now;
    if (prefetched)
        g_h.sxAt = now;
    g_h.waitBase = now;
    {
        s2r::Roster r;
        g_h.host = s2r::x0_roster(r) ? lsx::hw_parse(r.world, nullptr) : lsx::Hw::none;
        g_h.hostSeenWorld = g_h.host != lsx::Hw::none;
    }
    g_wf.begin("join_load");
    rtl_begin(now);
    g_h.rxAt = g_h.t0;
    relay_rx(g_h.rx);
    g_h.id = std::move(reqId);
    g_last = "holding " + g_h.id;
    x0::logf("lshold.hold seq=%d id=%s raw_b=%d prefetched=%d", g_n, g_h.id.c_str(), g_h.raw.num, prefetched ? 1 : 0);
}

void install()
{
    if (g_det || g_tried)
        return;
    if (!(x0::is_client() && F_lshold.on()) && !F_ldstrip.on())
        return;
    g_tried = true;
    g_lbSeen = s2m_load_begins(nullptr);
    uint8_t *b = exe();
    if (!eq_seh(b + kGate, kGateA, sizeof kGateA) || !eq_seh(b + kGate + 15, kGateB, sizeof kGateB) ||
        !eq_seh(b + kMalloc, kMallocSig, sizeof kMallocSig) || !eq_seh(b + kFree, kFreeSig, sizeof kFreeSig))
    {
        x0::log(x0::LogLevel::Warn, "lshold.install ok=0 why=sig_mismatch rva=0x389e3b8");
        return;
    }
    g_det = new x0::hot::Detour((uint64_t)(b + kGate), (uint64_t)&gate_detour, &g_tramp);
    if (!g_det->hook())
    {
        delete g_det;
        g_det = nullptr;
        g_tramp = 0;
        x0::log(x0::LogLevel::Warn, "lshold.install ok=0 why=detour_fail rva=0x389e3b8");
        return;
    }
    x0::logf("lshold.install ok=1 rva=0x389e3b8 hold=%d ldstrip=%d", x0::is_client() && F_lshold.on() ? 1 : 0,
             F_ldstrip.on() ? 1 : 0);
}

void init()
{
    x0::every(x0::Mod::save, "lsholdInstall", x0::Rate::t1000, [] { install(); });
    x0::every(x0::Mod::save, "lshold", x0::Rate::t100, [] {
        if (g_det)
            tick();
    });
    x0::status(x0::Mod::save, [] {
        return std::string("lshold: ") + (g_det ? "hooked" : "off") + " joined=" + (g_joined ? "1" : "0") +
               " loads=" + std::to_string(g_n) + " last=" + g_last + " ldstrip=" + std::to_string(g_stripN) + "/" +
               std::to_string(g_stripBodies) + " " + g_stripLast;
    });
}

::x0::ModReg g_reg(::x0::Mod::save, "lshold", &init);
} // namespace

extern "C" bool s2m_lshold_busy()
{
    // True while holding AND while the engine deserializes the spliced save: the hang watchdog uses
    // this as its loading predicate, so a multi-second join deserialize must not read as a mod hang.
    return lsh::busy(lsh::BusyIn{g_h.on, g_resume.load(std::memory_order_relaxed)});
}
extern "C" void s2m_lshold_rearm()
{
    g_joined = false;
    clear_prefetch(true);
    x0::Ref pw = x0::first_of(L"BP_Stalker2Character_C");
    g_rearmPawn = pw.valid() ? pw.address() : 0;
    g_rearmUntil = x0::now() + 45.0;
    g_rtlRearmAt = x0::now();
    x0::logf("lshold.rearm pawn=0x%llx grace_s=45", (unsigned long long)g_rearmPawn);
}
extern "C" void s2m_lshold_adopt_prefetch(const std::string *reqId)
{
    if (!reqId || reqId->empty())
        return;
    g_joined = false;
    g_sess = sess_key();
    g_prefetchId = *reqId;
    g_prefetchAt = x0::now();
    arm_ram_want(g_prefetchId);
    x0::logf("lshold.adopt_prefetch id=%s", g_prefetchId.c_str());
}
extern "C" void s2m_lshold_prefetch()
{
    if (F_lshold.i() != 1 || x0::fi("sxjoin", 0) != 1 || x0::fi("wpkg", 1) != 1)
        return;
    if (!x0::is_client() || !s2r::x0_active())
        return;
    std::string k = sess_key();
    if (k != g_sess)
    {
        g_joined = false;
        g_sess = k;
        clear_prefetch(true);
    }
    if (g_h.on || g_joined)
        return;
    const double now = x0::now();
    if (lsh::prefetch_valid(g_prefetchId, g_prefetchAt, now, kPrefetchMaxAge))
        return;
    if (lsh::prefetch_expired(g_prefetchId, g_prefetchAt, now, kPrefetchMaxAge))
        clear_prefetch(true);
    const std::wstring &br = x0::bridge_dir();
    if (br.empty())
        return;
    std::string id = next_world_id();
    if (!s2n_join_api_want(&br, &id))
    {
        x0::logf(x0::LogLevel::Warn, "lshold.prefetch ok=0 id=%s why=write_fail", id.c_str());
        return;
    }
    g_prefetchId = std::move(id);
    g_prefetchAt = now;
    arm_ram_want(g_prefetchId);
    x0::logf("lshold.prefetch ok=1 id=%s", g_prefetchId.c_str());
}
