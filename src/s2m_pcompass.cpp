#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "nola_seh.h"
#include "s2x_hot_reg.h"

#include "s2m_bodies.h"
#include "s2m_bodies_logic.h"
#include "s2m_pcompass.h"
#include "s2m_pcompass_logic.h"
#include "s2m_session.h"
#include "s2x.h"

using nola::lf_q;

namespace
{
uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

const uint32_t kMarkAdd = 0xd05340;
const uint32_t kMarkDel = 0xd01d10;
const uint32_t kMarkBucket = 0x9b51cc;
const uint32_t kMarkMove = 0xd2296;
const uint32_t kMapMgr = 0xa2c8650;

struct FadeSite
{
    uint32_t rva;
    uint8_t pre[3];
    uint8_t post[2];
};
// Manifest entries in data/hooks.tsv: pcompass.fade0 (24ab1da) and pcompass.fade1 (24ab36c)
const FadeSite kFade[2] = {{0x24ab1da, {0xF9, 0x81, 0xE1}, {0x0F, 0x84}},
                           {0x24ab36c, {0x41, 0xF7, 0xC7}, {0x0F, 0x85}}};
const int kFadeOff = 3;

using AddFn = void *(*)(uint64_t, int32_t, uint32_t, uint64_t *);
using DelFn = void (*)(uint64_t, uint32_t);
using BucketFn = void (*)(uint64_t, const double *);
using MoveFn = void (*)(uint64_t, const float *);

x0::Flag F_pcompass("pcompass");
x0::Flag F_pcompexpl("pcompexpl");
x0::Flag F_pcompmark("pcompmark");
x0::Flag F_pmapmark("pmapmark");
x0::Flag F_pwpsync("pwpsync", int64_t(1));

uint8_t cur_mark()
{
    return pcomp::marker_type(static_cast<int>(F_pcompmark.i()));
}

uint8_t cur_map_mark()
{
    return pcomp::map_marker_type(static_cast<int>(F_pmapmark.i()));
}

struct DeadSlot
{
    bool active = false;
    uint64_t key = 0;
    double x = 0, y = 0, z = 0;
};

struct NativeDead
{
    float x = 0, y = 0, z = 0;
    int32_t uid = 0;
};

struct ViewPos
{
    bool has = false;
    double x = 0, y = 0, z = 0;
    uint32_t cell = pcomp::kNoCell;
    double recreateAt = -1e9;
    bool needRecreate = false;
    // A recreate the open World Map page postponed; flushed on the first tick after it closes.
    bool rebucketPend = false;
    // Which of the two stable UIDs this view currently uses. Recreating the marker alternates the
    // parity so the compass HUD never sees a delete and an add for the same UID in one frame.
    uint8_t parity = 0;
    int32_t uid = 0;
};

struct St
{
    uint64_t mgr = 0;
    uint64_t epoch = 0;
    int fails = 0;
    bool failed = false;
    bool fadeOn = false;
    bool fadeBad = false;
    uint8_t fadeMark = pcomp::kPartyLeader;
    uint8_t fadeByte = pcomp::kFadeMaskStock;
    uint8_t activeMark = 0;
    int lastN = -2;
    int32_t lastU = 0;
    int moveLog = 0;
    double holdUntil = 0;
    int saves = 0;
    ViewPos viewPos[pcomp::kViews]{};

    // Dedicated PDA World Map peer marker slot (kMapUidBase, gated by pmapmark 1..35)
    uint8_t activeMapMark = 0;
    ViewPos mapViewPos[pcomp::kViews]{};
    int mapFails = 0;
    bool mapFailed = false;

    // Synced PDA custom peer waypoints (kWpUidBase, 64 slots x 2 parities, gated by pwpsync)
    std::mutex wpMu;
    std::string localWpWire;
    pcomp::WpSlotTable wpSlots{};
    double wpScanAt = -1e9;
    int wpFails = 0;
    bool wpFailed = false;
    int wpActive = 0;

    // Synthetic DeadBody (EMarkerType=14) compass markers on Client
    std::mutex deadMu;
    std::vector<s2m_pcompass::DeadMark> wantDead;
    DeadSlot deadSlots[pcomp::kMaxDead]{};
    int deadFails = 0;
    bool deadFailed = false;
    int deadAdded = 0;
    int deadDel = 0;
    int deadActive = 0;
    int deadNativeDedup = 0;
    int deadLastActive = -1;
    int deadLastDedup = -1;
    double deadLogAt = -1e9;

    // PDA WorldMap tooltip override cache
    x0::Ref lp;
    double lpPollAt = -1e9;
    x0::Ref wmPage;
    double wmPollAt = -1e9;
    double tipAt = -1e9;
    double tipDiagAt = -1e9;
    uint64_t tipLastHover = 0;
    uint64_t tipLastMarker = 0;
    int32_t tipLastUid = 0;
    bool tipHadKeep = false;
    x0::TextKeep tipTitleKeep{};
    std::string tipLastStage;
    bool mapAny = false; // PDA or world-map page open at the last tooltip poll; read by the remove log
};
St g;
const double kSaveHold = 2.0;
const double kWpScanInterval = 0.5;

uint64_t mgr()
{
    uint64_t v = 0;
    return rd_val(exe() + kMapMgr, v) ? v : 0;
}

bool fade_site_ok(const FadeSite &s, uint8_t &cur, uint8_t mark)
{
    __try
    {
        const uint8_t *p = exe() + s.rva;
        if (std::memcmp(p - 3, s.pre, 3) != 0 || std::memcmp(p + 4, s.post, 2) != 0)
            return false;
        if (p[0] != 0x00 || p[1] != 0x1C || p[2] != 0x00)
            return false;
        cur = p[kFadeOff];
        return pcomp::fade_byte_known(cur, mark) || cur == g.fadeByte;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

uint8_t *fade_at(const FadeSite &s)
{
    return exe() + s.rva + kFadeOff;
}

bool fade_poke(uint8_t *p, uint8_t v)
{
    DWORD old = 0;
    if (!VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old))
        return false;
    *p = v;
    VirtualProtect(p, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 1);
    return *p == v;
}

void fade_restore_on_reload()
{
    static bool once = false;
    if (once)
        return;
    once = true;
    x0::hot::on_shutdown([] {
        for (const FadeSite &s : kFade)
            if (*fade_at(s) != pcomp::kFadeMaskStock)
                fade_poke(fade_at(s), pcomp::kFadeMaskStock);
    });
}

bool fade_write(const FadeSite &s, uint8_t v)
{
    fade_restore_on_reload();
    return fade_poke(fade_at(s), v);
}

void fade_apply(bool on, uint8_t mark)
{
    if (g.fadeBad || (g.fadeOn == on && (!on || g.fadeMark == mark)))
        return;
    uint8_t v = pcomp::fade_byte(on, mark);
    for (const FadeSite &s : kFade)
    {
        uint8_t cur = 0;
        if (!fade_site_ok(s, cur, mark))
        {
            g.fadeBad = true;
            x0::logf(x0::LogLevel::Warn, "pcompass.fade ok=0 why=sig_mismatch rva=0x%x", s.rva);
            return;
        }
        if (cur != v && !fade_write(s, v))
        {
            g.fadeBad = true;
            x0::logf(x0::LogLevel::Warn, "pcompass.fade ok=0 why=write_failed rva=0x%x", s.rva);
            return;
        }
    }
    g.fadeOn = on;
    g.fadeMark = mark;
    g.fadeByte = v;
    x0::logf("pcompass.fade ok=1 act=%s mark=%u rva0=0x%x rva1=0x%x", on ? "disabled" : "restored",
             static_cast<unsigned>(mark), kFade[0].rva, kFade[1].rva);
}

bool del_seh(uint64_t m, int32_t uid);
bool del_view_marks(uint64_t m, int v);

// Each view owns two UIDs (parity 0 and 1) so a rebucket can delete the old marker and add the new
// one in the same frame without the HUD aliasing both onto one widget.
int32_t mark_uid(int view, int parity)
{
    return pcomp::mark_uid(static_cast<int32_t>(pcomp::kUidBase), view, parity);
}

bool mark_synthetic_at(int32_t uid)
{
    return pcomp::mark_synthetic(uid, static_cast<int32_t>(pcomp::kUidBase), pcomp::kViews);
}

int mark_view_at(int32_t uid)
{
    return pcomp::mark_view_of(uid, static_cast<int32_t>(pcomp::kUidBase), pcomp::kViews);
}

int mark_parity_at(int32_t uid)
{
    return pcomp::mark_parity_of(uid, static_cast<int32_t>(pcomp::kUidBase), pcomp::kViews);
}

// Every synthetic classifier in this module has to see both parities, otherwise the orphan purge and
// the local-landmark scan would treat a parity-1 marker as a real world marker.
bool syn_any(uint32_t u)
{
    return pcomp::is_any_synthetic(u) || mark_synthetic_at(static_cast<int32_t>(u));
}

int32_t rec_uid_seh(uint64_t rec)
{
    int32_t u = 0;
    __try
    {
        u = *reinterpret_cast<int32_t *>(rec + 0x38);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
    return u;
}

int find_recs_raw(uint64_t m, uint64_t recs[pcomp::kViews], int counts[pcomp::kViews], int32_t &firstUid, uint8_t mark)
{
    int n = 0;
    firstUid = 0;
    for (int v = 0; v < pcomp::kViews; ++v)
    {
        recs[v] = 0;
        counts[v] = 0;
    }
    __try
    {
        int32_t cnt = *reinterpret_cast<int32_t *>(m + 0x188);
        uint64_t arr = *reinterpret_cast<uint64_t *>(m + 0x180);
        if (cnt <= 0 || cnt > 100000 || !arr)
            return 0;
        for (int32_t i = 0; i < cnt; ++i)
        {
            uint64_t rec = *reinterpret_cast<uint64_t *>(arr + uint64_t(i) * 0x40 + 8);
            if (!rec)
                continue;
            int32_t uid = *reinterpret_cast<int32_t *>(rec + 0x38);
            if (pcomp::is_map_synthetic(static_cast<uint32_t>(uid)) ||
                pcomp::is_wp_synthetic(static_cast<uint32_t>(uid)))
                continue;
            int v = mark_view_at(uid);
            uint8_t mt = *reinterpret_cast<uint8_t *>(rec + 0x81);
            if (mt != mark && v < 0)
                continue;
            if (!n)
                firstUid = uid;
            ++n;
            if (v >= 0)
            {
                if (!recs[v])
                    recs[v] = rec;
                ++counts[v];
            }
        }
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
    return n;
}

int find_recs(uint64_t m, uint64_t recs[pcomp::kViews], int32_t &firstUid, uint8_t mark)
{
    int counts[pcomp::kViews]{};
    int n = find_recs_raw(m, recs, counts, firstUid, mark);
    if (n <= 0)
        return n;
    bool wipedAny = false;
    for (int v = 0; v < pcomp::kViews; ++v)
    {
        if (counts[v] > 1)
        {
            int dels = std::min(counts[v], 8);
            int okDel = 0;
            for (int k = 0; k < dels; ++k)
                if (del_view_marks(m, v))
                    ++okDel;
            x0::logf(x0::LogLevel::Warn, "pcompass.dedup view=%d uid=0x%x wiped=%d dup=%d", v,
                     static_cast<uint32_t>(mark_uid(v, 0)), okDel, counts[v]);
            wipedAny = true;
        }
    }
    if (wipedAny)
        n = find_recs_raw(m, recs, counts, firstUid, mark);
    return n;
}

int find_map_recs_raw(uint64_t m, uint64_t recs[pcomp::kViews], int counts[pcomp::kViews])
{
    int n = 0;
    for (int v = 0; v < pcomp::kViews; ++v)
    {
        recs[v] = 0;
        counts[v] = 0;
    }
    __try
    {
        int32_t cnt = *reinterpret_cast<int32_t *>(m + 0x188);
        uint64_t arr = *reinterpret_cast<uint64_t *>(m + 0x180);
        if (cnt <= 0 || cnt > 100000 || !arr)
            return 0;
        for (int32_t i = 0; i < cnt; ++i)
        {
            uint64_t rec = *reinterpret_cast<uint64_t *>(arr + uint64_t(i) * 0x40 + 8);
            if (!rec)
                continue;
            int32_t uid = *reinterpret_cast<int32_t *>(rec + 0x38);
            int v = pcomp::map_view_of(uid);
            if (v < 0)
                continue;
            ++n;
            if (!recs[v])
                recs[v] = rec;
            ++counts[v];
        }
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
    return n;
}

int find_map_recs(uint64_t m, uint64_t recs[pcomp::kViews])
{
    int counts[pcomp::kViews]{};
    int n = find_map_recs_raw(m, recs, counts);
    if (n <= 0)
        return n;
    bool wipedAny = false;
    for (int v = 0; v < pcomp::kViews; ++v)
    {
        if (counts[v] > 1)
        {
            int32_t uid = pcomp::map_uid_for(v);
            int dels = std::min(counts[v], 8);
            int okDel = 0;
            for (int k = 0; k < dels; ++k)
                if (del_seh(m, uid))
                    ++okDel;
            x0::logf(x0::LogLevel::Warn, "pcompass.map_dedup view=%d uid=0x%x wiped=%d dup=%d", v,
                     static_cast<uint32_t>(uid), okDel, counts[v]);
            wipedAny = true;
        }
    }
    if (wipedAny)
        n = find_map_recs_raw(m, recs, counts);
    return n;
}

int find_dead_recs_seh(uint64_t m, uint64_t synRecs[pcomp::kMaxDead], NativeDead *natBuf, int natCap, int &natOut)
{
    int n = 0;
    natOut = 0;
    for (int s = 0; s < pcomp::kMaxDead; ++s)
        synRecs[s] = 0;
    __try
    {
        int32_t cnt = *reinterpret_cast<int32_t *>(m + 0x188);
        uint64_t arr = *reinterpret_cast<uint64_t *>(m + 0x180);
        if (cnt <= 0 || cnt > 100000 || !arr)
            return 0;
        for (int32_t i = 0; i < cnt; ++i)
        {
            uint64_t rec = *reinterpret_cast<uint64_t *>(arr + uint64_t(i) * 0x40 + 8);
            if (!rec || *reinterpret_cast<uint8_t *>(rec + 0x81) != pcomp::kDeadBody)
                continue;
            int32_t uid = *reinterpret_cast<int32_t *>(rec + 0x38);
            if (mark_synthetic_at(uid) || pcomp::is_map_synthetic(static_cast<uint32_t>(uid)) ||
                pcomp::is_wp_synthetic(static_cast<uint32_t>(uid)))
                continue;
            ++n;
            int sl = pcomp::dead_slot_of(uid);
            if (sl >= 0)
            {
                if (!synRecs[sl])
                    synRecs[sl] = rec;
            }
            else if (natBuf && natOut < natCap)
            {
                float fx = *reinterpret_cast<float *>(rec + 0x20);
                float fy = *reinterpret_cast<float *>(rec + 0x24);
                float fz = *reinterpret_cast<float *>(rec + 0x28);
                if (std::isfinite(fx) && std::isfinite(fy) && std::isfinite(fz))
                {
                    natBuf[natOut].x = fx;
                    natBuf[natOut].y = fy;
                    natBuf[natOut].z = fz;
                    natBuf[natOut].uid = uid;
                    ++natOut;
                }
            }
        }
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
    return n;
}

bool add_type_seh(uint64_t m, int32_t uid, uint8_t markerType)
{
    __try
    {
        uint64_t name = 0;
        reinterpret_cast<AddFn>(exe() + kMarkAdd)(m, uid, markerType, &name);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool add_seh(uint64_t m, int32_t uid, uint8_t mark)
{
    return add_type_seh(m, uid, mark);
}

bool state_seh(uint64_t rec, int &st0, int &st1)
{
    st0 = st1 = -1;
    __try
    {
        uint8_t *p = reinterpret_cast<uint8_t *>(rec);
        st0 = p[0x80];
        p[0x80] = pcomp::start_state(p[0x80], F_pcompexpl.on());
        st1 = p[0x80];
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool del_seh(uint64_t m, int32_t uid)
{
    __try
    {
        reinterpret_cast<DelFn>(exe() + kMarkDel)(m, static_cast<uint32_t>(uid));
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

// Both parities belong to the same view, so every removal has to clear whichever one is live.
bool del_view_marks(uint64_t m, int v)
{
    bool any = false;
    for (int p = 0; p < pcomp::kMarkParities; ++p)
        any = del_seh(m, mark_uid(v, p)) || any;
    return any;
}

bool place_seh(uint64_t rec, const double *pos, bool &rebucket)
{
    rebucket = false;
    __try
    {
        uint32_t have = *reinterpret_cast<uint32_t *>(rec + 0x2c);
        if (!pcomp::cell_valid(have))
        {
            reinterpret_cast<BucketFn>(exe() + kMarkBucket)(rec + 0x10, pos);
            rebucket = true;
            return true;
        }
        float f[3] = {static_cast<float>(pos[0]), static_cast<float>(pos[1]), static_cast<float>(pos[2])};
        reinterpret_cast<MoveFn>(exe() + kMarkMove)(rec + 0x10, f);
        rebucket = *reinterpret_cast<uint32_t *>(rec + 0x2c) != have;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool world_ready()
{
    return x0::first_of(L"BP_Stalker2Character_C").valid();
}

bool rec_mark_seh(uint64_t rec, uint8_t &mt)
{
    mt = 0;
    __try
    {
        mt = *reinterpret_cast<uint8_t *>(rec + 0x81);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool is_synthetic_prefix(uint32_t uid)
{
    return (uid & 0xFFF00000u) == 0x0BB00000u;
}

int collect_orphan_synthetic_seh(uint64_t m, bool allSynthetic, int32_t *out, int cap, int &outN)
{
    outN = 0;
    __try
    {
        int32_t cnt = *reinterpret_cast<int32_t *>(m + 0x188);
        uint64_t arr = *reinterpret_cast<uint64_t *>(m + 0x180);
        if (cnt <= 0 || cnt > 100000 || !arr)
            return 0;
        for (int32_t i = 0; i < cnt && outN < cap; ++i)
        {
            uint64_t rec = *reinterpret_cast<uint64_t *>(arr + uint64_t(i) * 0x40 + 8);
            if (!rec)
                continue;
            int32_t uid = *reinterpret_cast<int32_t *>(rec + 0x38);
            uint32_t u = static_cast<uint32_t>(uid);
            bool hit = allSynthetic ? (syn_any(u) || is_synthetic_prefix(u)) : (is_synthetic_prefix(u) && !syn_any(u));
            if (hit)
                out[outN++] = uid;
        }
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        outN = 0;
        return -1;
    }
}

int purge_orphan_synthetic(uint64_t m, bool allSynthetic)
{
    int32_t drop[128]{};
    int dropN = 0;
    int rc = collect_orphan_synthetic_seh(m, allSynthetic, drop, 128, dropN);
    if (rc < 0)
        return -1;
    int purged = 0;
    for (int i = 0; i < dropN; ++i)
    {
        if (del_seh(m, drop[i]))
            ++purged;
    }
    if (purged > 0 && !allSynthetic)
        x0::logf("pcompass.purge_orphan count=%d", purged);
    return purged;
}

struct HubRecLog
{
    uint32_t uid;
    uint8_t st;
    float x, y, z;
    int v;
};

int collect_hub_leader_recs_seh(uint64_t m, HubRecLog *out, int cap, int &outN)
{
    outN = 0;
    __try
    {
        int32_t cnt = *reinterpret_cast<int32_t *>(m + 0x188);
        uint64_t arr = *reinterpret_cast<uint64_t *>(m + 0x180);
        if (cnt <= 0 || cnt > 100000 || !arr)
            return 0;
        for (int32_t i = 0; i < cnt && outN < cap; ++i)
        {
            uint64_t rec = *reinterpret_cast<uint64_t *>(arr + uint64_t(i) * 0x40 + 8);
            if (!rec)
                continue;
            uint8_t mt = *reinterpret_cast<uint8_t *>(rec + 0x81);
            if (mt != pcomp::kHubLeader)
                continue;
            int32_t uid = *reinterpret_cast<int32_t *>(rec + 0x38);
            uint8_t st = *reinterpret_cast<uint8_t *>(rec + 0x80);
            float fx = *reinterpret_cast<float *>(rec + 0x20);
            float fy = *reinterpret_cast<float *>(rec + 0x24);
            float fz = *reinterpret_cast<float *>(rec + 0x28);
            out[outN++] = {static_cast<uint32_t>(uid),    st,
                           std::isfinite(fx) ? fx : 0.0f, std::isfinite(fy) ? fy : 0.0f,
                           std::isfinite(fz) ? fz : 0.0f, mark_view_at(uid)};
        }
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        outN = 0;
        return -1;
    }
}

void log_hub_leader_recs(uint64_t m)
{
    HubRecLog rows[128]{};
    int rowN = 0;
    if (collect_hub_leader_recs_seh(m, rows, 128, rowN) < 0)
        return;
    for (int i = 0; i < rowN; ++i)
    {
        const HubRecLog &r = rows[i];
        x0::logf("pcompass.hub_rec uid=0x%x state=%u x=%.0f y=%.0f z=%.0f v=%d", r.uid, static_cast<unsigned>(r.st),
                 r.x, r.y, r.z, r.v);
    }
}

void tally(uint64_t m, int n, int32_t u)
{
    if (n == g.lastN && u == g.lastU)
        return;
    g.lastN = n;
    g.lastU = u;
    x0::logf("pcompass.tally count=%d first_uid=0x%x", n, static_cast<uint32_t>(u));
    log_hub_leader_recs(m);
}

void fail(const char *what, int view)
{
    if (++g.fails >= 3)
        g.failed = true;
    x0::logf(x0::LogLevel::Warn, "pcompass.fail ok=0 act=%s view=%d uid=0x%x fails=%d disabled=%d", what, view,
             static_cast<uint32_t>((view >= 0 && view < pcomp::kViews) ? mark_uid(view, g.viewPos[view].parity) : 0),
             g.fails, g.failed ? 1 : 0);
}

void fail_dead(const char *what, int slot)
{
    if (++g.deadFails >= 3)
        g.deadFailed = true;
    x0::logf(x0::LogLevel::Warn, "pcompass.dead_fail ok=0 act=%s slot=%d uid=0x%x fails=%d disabled=%d", what, slot,
             slot >= 0 ? static_cast<uint32_t>(pcomp::dead_uid_for(slot)) : 0u, g.deadFails, g.deadFailed ? 1 : 0);
}

void fail_map(const char *what, int view)
{
    if (++g.mapFails >= 3)
        g.mapFailed = true;
    x0::logf(x0::LogLevel::Warn, "pcompass.map_fail ok=0 act=%s view=%d uid=0x%x fails=%d disabled=%d", what, view,
             view >= 0 ? static_cast<uint32_t>(pcomp::map_uid_for(view)) : 0u, g.mapFails, g.mapFailed ? 1 : 0);
}

void fail_wp(const char *what, int slot)
{
    if (++g.wpFails >= 3)
        g.wpFailed = true;
    const uint32_t u =
        (slot >= 0 && slot < pcomp::kWpMaxSlots)
            ? static_cast<uint32_t>(pcomp::wp_slot_uid(slot, g.wpSlots[static_cast<size_t>(slot)].parity))
            : 0u;
    x0::logf(x0::LogLevel::Warn, "pcompass.wp_fail ok=0 act=%s slot=%d uid=0x%x fails=%d disabled=%d", what, slot, u,
             g.wpFails, g.wpFailed ? 1 : 0);
}

void clear_local_wp()
{
    std::lock_guard<std::mutex> l(g.wpMu);
    g.localWpWire.clear();
}

bool del_wp_slot_marks(uint64_t m, int slot)
{
    bool any = false;
    for (int p = 0; p < pcomp::kMarkParities; ++p)
        any = del_seh(m, pcomp::wp_slot_uid(slot, p)) || any;
    return any;
}

int find_wp_recs_raw(uint64_t m, uint64_t recs[pcomp::kWpMaxSlots], int32_t uids[pcomp::kWpMaxSlots],
                     int counts[pcomp::kWpMaxSlots])
{
    int n = 0;
    for (int s = 0; s < pcomp::kWpMaxSlots; ++s)
    {
        recs[s] = 0;
        uids[s] = 0;
        counts[s] = 0;
    }
    __try
    {
        int32_t cnt = *reinterpret_cast<int32_t *>(m + 0x188);
        uint64_t arr = *reinterpret_cast<uint64_t *>(m + 0x180);
        if (cnt <= 0 || cnt > 100000 || !arr)
            return 0;
        for (int32_t i = 0; i < cnt; ++i)
        {
            uint64_t rec = *reinterpret_cast<uint64_t *>(arr + uint64_t(i) * 0x40 + 8);
            if (!rec)
                continue;
            int32_t uid = *reinterpret_cast<int32_t *>(rec + 0x38);
            int s = pcomp::wp_slot_of(uid);
            if (s < 0)
                continue;
            ++n;
            if (!recs[s])
            {
                recs[s] = rec;
                uids[s] = uid;
            }
            ++counts[s];
        }
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
    return n;
}

int find_wp_recs(uint64_t m, uint64_t recs[pcomp::kWpMaxSlots], int32_t uids[pcomp::kWpMaxSlots])
{
    int counts[pcomp::kWpMaxSlots]{};
    int n = find_wp_recs_raw(m, recs, uids, counts);
    if (n <= 0)
        return n;
    bool wipedAny = false;
    for (int s = 0; s < pcomp::kWpMaxSlots; ++s)
    {
        if (counts[s] > 1)
        {
            int dels = std::min(counts[s], 8);
            int okDel = 0;
            for (int k = 0; k < dels; ++k)
                if (del_wp_slot_marks(m, s))
                    ++okDel;
            x0::logf(x0::LogLevel::Warn, "pcompass.wp_dedup slot=%d uid=0x%x wiped=%d dup=%d", s,
                     static_cast<uint32_t>(pcomp::wp_slot_uid(s, 0)), okDel, counts[s]);
            wipedAny = true;
        }
    }
    if (wipedAny)
        n = find_wp_recs_raw(m, recs, uids, counts);
    return n;
}

int find_local_landmarks_seh(uint64_t m, pcomp::WpPin *out, int cap, int &outN)
{
    outN = 0;
    __try
    {
        int32_t cnt = *reinterpret_cast<int32_t *>(m + 0x188);
        uint64_t arr = *reinterpret_cast<uint64_t *>(m + 0x180);
        if (cnt <= 0 || cnt > 100000 || !arr)
            return 0;
        for (int32_t i = 0; i < cnt && outN < cap; ++i)
        {
            uint64_t rec = *reinterpret_cast<uint64_t *>(arr + uint64_t(i) * 0x40 + 8);
            if (!rec)
                continue;
            int32_t uid = *reinterpret_cast<int32_t *>(rec + 0x38);
            if (syn_any(static_cast<uint32_t>(uid)))
                continue;
            uint8_t st = *reinterpret_cast<uint8_t *>(rec + 0x80);
            if (st == 0)
                continue;
            uint8_t mt = *reinterpret_cast<uint8_t *>(rec + 0x81);
            if (!pcomp::is_player_landmark(mt))
                continue;
            float fx = *reinterpret_cast<float *>(rec + 0x20);
            float fy = *reinterpret_cast<float *>(rec + 0x24);
            float fz = *reinterpret_cast<float *>(rec + 0x28);
            if (!std::isfinite(fx) || !std::isfinite(fy) || !std::isfinite(fz))
                continue;
            out[outN++] = {uid, mt, static_cast<double>(fx), static_cast<double>(fy), static_cast<double>(fz)};
        }
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        outN = 0;
        return -1;
    }
    return outN;
}

void tick_wp(uint64_t m, bool held, bool gateOk, double now)
{
    bool wpOn = F_pwpsync.on();
    if (!wpOn)
    {
        clear_local_wp();
    }
    else if (!held && now - g.wpScanAt >= kWpScanInterval)
    {
        g.wpScanAt = now;
        pcomp::WpPin rawPins[pcomp::kWpMaxPerPeer * 2]{};
        int rawN = 0;
        if (find_local_landmarks_seh(m, rawPins, pcomp::kWpMaxPerPeer * 2, rawN) >= 0)
        {
            std::vector<pcomp::WpPin> local;
            local.reserve(static_cast<size_t>(rawN));
            for (int i = 0; i < rawN; ++i)
            {
                if (x0::in_world(rawPins[i].x, rawPins[i].y, rawPins[i].z))
                    local.push_back(rawPins[i]);
            }
            std::string wire = pcomp::format_wp_list(local);
            std::lock_guard<std::mutex> l(g.wpMu);
            g.localWpWire = std::move(wire);
        }
    }

    if (g.wpFailed)
        return;

    std::vector<pcomp::WpPeerWant> peers;
    if (wpOn && !held)
    {
        for (int v = 0; v < pcomp::kViews; ++v)
        {
            if (v >= x0::kMaxClients || !m01::view_live(v) || x0::peer(v).state != x0::Peer::up)
                continue;
            int pid = x0::view_pid(v);
            if (pid < 0)
                pid = v;
            std::string raw;
            std::vector<pcomp::WpPin> parsed;
            if (!x0::rpart("WP", raw, v) || !pcomp::parse_wp_list(raw, parsed) || parsed.empty())
                continue;
            pcomp::WpPeerWant pw;
            pw.pid = pid;
            pw.pins.reserve(parsed.size());
            for (const auto &p : parsed)
            {
                if (x0::in_world(p.x, p.y, p.z))
                    pw.pins.push_back(p);
            }
            if (!pw.pins.empty())
                peers.push_back(std::move(pw));
        }
    }

    uint64_t recs[pcomp::kWpMaxSlots]{};
    int32_t uids[pcomp::kWpMaxSlots]{};
    if (find_wp_recs(m, recs, uids) < 0)
        return fail_wp("read_markers", -1);

    pcomp::WpSlotFlags liveRec{};
    for (int s = 0; s < pcomp::kWpMaxSlots; ++s)
    {
        liveRec[static_cast<size_t>(s)] = (recs[s] != 0);
        if (recs[s] != 0)
        {
            int par = pcomp::wp_parity_of(uids[s]);
            if (par >= 0)
                g.wpSlots[static_cast<size_t>(s)].parity = static_cast<uint8_t>(par);
        }
    }

    const pcomp::WpSlotTable prevSlots = g.wpSlots;
    const std::vector<pcomp::WpSlotOp> ops = pcomp::plan_wp_slots(g.wpSlots, liveRec, peers, wpOn && !held);
    bool needsRescan = false;
    for (const pcomp::WpSlotOp &op : ops)
    {
        if (op.action == pcomp::WpSlotAction::Remove)
        {
            if (!del_wp_slot_marks(m, op.slot))
                return fail_wp("del", op.slot);
            const char *why = !wpOn ? "flag_off" : (held ? "save_hold" : "wp_cleared");
            x0::logf("pcompass.wp_remove slot=%d pid=%d uid=0x%x why=%s", op.slot, op.pid,
                     static_cast<uint32_t>(op.oldUid), why);
            recs[op.slot] = 0;
            uids[op.slot] = 0;
            needsRescan = true;
            continue;
        }
        if (op.action == pcomp::WpSlotAction::MoveInPlace)
        {
            if (needsRescan)
            {
                if (find_wp_recs(m, recs, uids) < 0)
                    return fail_wp("read_before_move", op.slot);
                needsRescan = false;
            }
            if (!recs[op.slot])
                continue;
            double pos[3] = {op.x, op.y, op.z};
            bool rebucket = false;
            if (!place_seh(recs[op.slot], pos, rebucket))
                return fail_wp("move_place", op.slot);
            continue;
        }
        if (!gateOk)
        {
            // Restore pre-plan slot state so Create/Recreate retries once gate opens.
            g.wpSlots[static_cast<size_t>(op.slot)] = prevSlots[static_cast<size_t>(op.slot)];
            continue;
        }
        const bool recreated = (op.action == pcomp::WpSlotAction::Recreate);
        if (recreated && !del_seh(m, op.oldUid))
            return fail_wp("recreate_del", op.slot);
        if (!add_type_seh(m, op.newUid, op.mark))
            return fail_wp(recreated ? "recreate_add" : "add", op.slot);
        if (find_wp_recs(m, recs, uids) < 0 || !recs[op.slot])
            return fail_wp(recreated ? "recreate_lookup" : "add_missing", op.slot);
        needsRescan = false;
        int st0 = -1, st1 = -1;
        if (!state_seh(recs[op.slot], st0, st1))
            return fail_wp(recreated ? "recreate_state" : "state", op.slot);
        double pos[3] = {op.x, op.y, op.z};
        bool rebucket = false;
        if (!place_seh(recs[op.slot], pos, rebucket))
            return fail_wp(recreated ? "recreate_place" : "place", op.slot);
        x0::logf("pcompass.wp_create slot=%d pid=%d uid=0x%x old=0x%x mark=%u recreated=%d state_from=%d state_to=%d "
                 "x=%.0f y=%.0f z=%.0f cell=%u",
                 op.slot, op.pid, static_cast<uint32_t>(op.newUid), static_cast<uint32_t>(op.oldUid),
                 static_cast<unsigned>(op.mark), recreated ? 1 : 0, st0, st1, op.x, op.y, op.z,
                 pcomp::cell(op.x, op.y));
    }
    if (needsRescan && find_wp_recs(m, recs, uids) < 0)
        return fail_wp("read_after_ops", -1);

    int active = 0;
    for (int s = 0; s < pcomp::kWpMaxSlots; ++s)
        if (recs[s] != 0)
            ++active;
    g.wpActive = active;
    g.wpFails = 0;
}

void tick_map(uint64_t m, bool on, bool gateOk, const pcomp::Flags &want, const double pos[pcomp::kViews][3],
              double now)
{
    if (g.mapFailed)
        return;
    uint8_t mapMark = cur_map_mark();
    bool mapOn = on && mapMark > 0;
    uint64_t recs[pcomp::kViews]{};
    int n = find_map_recs(m, recs);
    if (n < 0)
        return fail_map("read_markers", -1);
    bool deferMapAdd[pcomp::kViews]{};
    if (g.activeMapMark != mapMark)
    {
        bool anyDel = false;
        for (int v = 0; v < pcomp::kViews; ++v)
        {
            if (recs[v])
            {
                uint8_t recMt = 0;
                if (!rec_mark_seh(recs[v], recMt) || recMt != mapMark)
                {
                    if (del_seh(m, pcomp::map_uid_for(v)))
                    {
                        g.mapViewPos[v] = {};
                        deferMapAdd[v] = true;
                        anyDel = true;
                    }
                }
            }
        }
        g.activeMapMark = mapMark;
        if (anyDel)
        {
            n = find_map_recs(m, recs);
            if (n < 0)
                return fail_map("read_after_mark", -1);
        }
    }
    pcomp::Flags present{};
    for (int v = 0; v < pcomp::kViews; ++v)
        present[v] = recs[v] != 0;
    std::vector<pcomp::Op> ops = pcomp::plan(present, want, mapOn);
    for (const pcomp::Op &op : ops)
    {
        int32_t uid = pcomp::map_uid_for(op.view);
        ViewPos &vp = g.mapViewPos[op.view];
        if (!op.add)
        {
            if (!del_seh(m, uid))
                return fail_map("del", op.view);
            vp = {};
            x0::logf("pcompass.map_remove view=%d uid=0x%x why=%s", op.view, static_cast<uint32_t>(uid),
                     mapOn ? "peer_gone" : "flag_off");
            if (find_map_recs(m, recs) < 0)
                return fail_map("read_after_del", op.view);
            continue;
        }
        if (op.fresh && (!gateOk || deferMapAdd[op.view]))
            continue;
        uint64_t rec = recs[op.view];
        int st0 = -1, st1 = -1;
        if (op.fresh)
        {
            if (!add_type_seh(m, uid, mapMark))
                return fail_map("add", op.view);
            if (find_map_recs(m, recs) < 0 || !recs[op.view])
                return fail_map("add_missing", op.view);
            rec = recs[op.view];
            if (!state_seh(rec, st0, st1))
                return fail_map("state", op.view);
        }
        bool bigJump = false;
        if (!op.fresh && vp.has)
        {
            double dx = pos[op.view][0] - vp.x;
            double dy = pos[op.view][1] - vp.y;
            double dz = pos[op.view][2] - vp.z;
            bigJump = (dx * dx + dy * dy + dz * dz) > (2500.0 * 2500.0);
        }
        bool rebucket = false;
        if (!place_seh(rec, pos[op.view], rebucket))
            return fail_map("pos", op.view);
        if (op.fresh)
        {
            vp.recreateAt = now;
            vp.needRecreate = false;
            vp.cell = pcomp::cell(pos[op.view][0], pos[op.view][1]);
            x0::logf("pcompass.map_create view=%d uid=0x%x mark=%u state_from=%d state_to=%d x=%.0f y=%.0f z=%.0f "
                     "cell=%u",
                     op.view, static_cast<uint32_t>(uid), static_cast<unsigned>(mapMark), st0, st1, pos[op.view][0],
                     pos[op.view][1], pos[op.view][2], vp.cell);
        }
        else
        {
            bool crossedHyst = pcomp::cell_crossed_hyst(vp.cell, pos[op.view][0], pos[op.view][1], pcomp::kCellHystCm);
            if (bigJump || crossedHyst)
                vp.needRecreate = true;
            if (vp.needRecreate && (now - vp.recreateAt >= 1.0))
            {
                if (!del_seh(m, uid))
                    return fail_map("recreate_del", op.view);
                if (!add_type_seh(m, uid, mapMark))
                    return fail_map("recreate_add", op.view);
                if (find_map_recs(m, recs) < 0 || !recs[op.view])
                    return fail_map("recreate_lookup", op.view);
                if (!state_seh(recs[op.view], st0, st1))
                    return fail_map("recreate_state", op.view);
                bool rrb = false;
                if (!place_seh(recs[op.view], pos[op.view], rrb))
                    return fail_map("recreate_pos", op.view);
                vp.recreateAt = now;
                vp.needRecreate = false;
                vp.cell = pcomp::cell(pos[op.view][0], pos[op.view][1]);
            }
        }
        vp.has = true;
        vp.x = pos[op.view][0];
        vp.y = pos[op.view][1];
        vp.z = pos[op.view][2];
    }
    g.mapFails = 0;
}

void tick_dead(uint64_t m, bool on, bool held, bool gateOk)
{
    if (g.deadFailed)
        return;
    uint64_t synRecs[pcomp::kMaxDead]{};
    NativeDead natBuf[256]{};
    int natN = 0;
    if (find_dead_recs_seh(m, synRecs, natBuf, 256, natN) < 0)
        return fail_dead("scan", -1);

    const bool allow = x0::is_client() && on && !held && x0::peer().state == x0::Peer::up;
    if (!allow)
    {
        int removed = 0;
        for (int s = 0; s < pcomp::kMaxDead; ++s)
        {
            if (synRecs[s])
            {
                if (!del_seh(m, pcomp::dead_uid_for(s)))
                    return fail_dead("del", s);
                ++g.deadDel;
                ++removed;
            }
            g.deadSlots[s] = {};
        }
        g.deadActive = 0;
        g.deadNativeDedup = 0;
        double now = x0::now();
        if ((removed > 0 || g.deadLastActive > 0) && (now - g.deadLogAt >= 2.0 || removed > 0))
        {
            g.deadLastActive = 0;
            g.deadLastDedup = 0;
            g.deadLogAt = now;
            x0::logf("pcompass.dead active=0 added=%d del=%d native_dedup=0 fails=%d", g.deadAdded, g.deadDel,
                     g.deadFails);
        }
        return;
    }

    std::vector<s2m_pcompass::DeadMark> want;
    {
        std::lock_guard<std::mutex> l(g.deadMu);
        want = g.wantDead;
    }

    const double dedup2 = pcomp::kDeadNativeDedupeCm * pcomp::kDeadNativeDedupeCm;
    const double move2 = pcomp::kDeadMoveCm * pcomp::kDeadMoveCm;
    std::vector<s2m_pcompass::DeadMark> filtered;
    filtered.reserve(want.size());
    std::unordered_set<uint64_t> wantKeys;
    int dedupNow = 0;
    for (const auto &dm : want)
    {
        if (dm.key == 0 || wantKeys.count(dm.key))
            continue;
        bool hasNative = false;
        if (dm.localUid != 0)
        {
            for (int i = 0; i < natN; ++i)
            {
                if (natBuf[i].uid == dm.localUid)
                {
                    hasNative = true;
                    break;
                }
            }
        }
        if (!hasNative)
        {
            for (int i = 0; i < natN; ++i)
            {
                double dx = dm.x - static_cast<double>(natBuf[i].x);
                double dy = dm.y - static_cast<double>(natBuf[i].y);
                double dz = dm.z - static_cast<double>(natBuf[i].z);
                if (dx * dx + dy * dy + dz * dz <= dedup2)
                {
                    hasNative = true;
                    break;
                }
            }
        }
        if (hasNative)
        {
            ++dedupNow;
            continue;
        }
        if ((int)filtered.size() >= pcomp::kMaxDead)
            break;
        wantKeys.insert(dm.key);
        filtered.push_back(dm);
    }

    // Pass 1: remove stale, deduped, or ghost synthetic DeadBody markers.
    bool anyDel = false;
    for (int s = 0; s < pcomp::kMaxDead; ++s)
    {
        if (synRecs[s])
        {
            if (!g.deadSlots[s].active || wantKeys.count(g.deadSlots[s].key) == 0)
            {
                if (!del_seh(m, pcomp::dead_uid_for(s)))
                    return fail_dead("del", s);
                ++g.deadDel;
                anyDel = true;
                synRecs[s] = 0;
                g.deadSlots[s] = {};
            }
        }
        else if (g.deadSlots[s].active)
        {
            g.deadSlots[s] = {};
        }
    }
    if (anyDel)
    {
        int dummyNat = 0;
        if (find_dead_recs_seh(m, synRecs, nullptr, 0, dummyNat) < 0)
            return fail_dead("scan_after_del", -1);
    }

    // Pass 2: update moved markers (>100 cm) or add fresh ones (up to 8/tick).
    int freshThisTick = 0;
    for (const auto &dm : filtered)
    {
        int found = -1;
        for (int s = 0; s < pcomp::kMaxDead; ++s)
        {
            if (g.deadSlots[s].active && g.deadSlots[s].key == dm.key && synRecs[s] != 0)
            {
                found = s;
                break;
            }
        }
        double pos[3] = {dm.x, dm.y, dm.z};
        if (found >= 0)
        {
            double dx = dm.x - g.deadSlots[found].x;
            double dy = dm.y - g.deadSlots[found].y;
            double dz = dm.z - g.deadSlots[found].z;
            if (dx * dx + dy * dy + dz * dz > move2)
            {
                bool rebucket = false;
                if (!place_seh(synRecs[found], pos, rebucket))
                    return fail_dead("move", found);
                g.deadSlots[found].x = dm.x;
                g.deadSlots[found].y = dm.y;
                g.deadSlots[found].z = dm.z;
            }
            continue;
        }
        if (!gateOk || freshThisTick >= 8)
            continue;
        int freeSlot = -1;
        for (int s = 0; s < pcomp::kMaxDead; ++s)
        {
            if (!g.deadSlots[s].active && synRecs[s] == 0)
            {
                freeSlot = s;
                break;
            }
        }
        if (freeSlot < 0)
            break;
        int32_t uid = pcomp::dead_uid_for(freeSlot);
        if (!add_type_seh(m, uid, pcomp::kDeadBody))
            return fail_dead("add", freeSlot);
        int dummyNat = 0;
        if (find_dead_recs_seh(m, synRecs, nullptr, 0, dummyNat) < 0 || !synRecs[freeSlot])
            return fail_dead("add_lookup", freeSlot);
        int st0 = -1, st1 = -1;
        if (!state_seh(synRecs[freeSlot], st0, st1))
            return fail_dead("state", freeSlot);
        bool rebucket = false;
        if (!place_seh(synRecs[freeSlot], pos, rebucket))
            return fail_dead("place", freeSlot);
        g.deadSlots[freeSlot] = {true, dm.key, dm.x, dm.y, dm.z};
        ++g.deadAdded;
        ++freshThisTick;
    }

    int activeNow = 0;
    for (int s = 0; s < pcomp::kMaxDead; ++s)
        if (g.deadSlots[s].active && synRecs[s] != 0)
            ++activeNow;
    g.deadActive = activeNow;
    g.deadNativeDedup = dedupNow;
    g.deadFails = 0;

    double now = x0::now();
    if ((activeNow != g.deadLastActive || dedupNow != g.deadLastDedup) && (now - g.deadLogAt >= 2.0 || activeNow == 0))
    {
        g.deadLastActive = activeNow;
        g.deadLastDedup = dedupNow;
        g.deadLogAt = now;
        x0::logf("pcompass.dead active=%d added=%d del=%d native_dedup=%d fails=%d", activeNow, g.deadAdded, g.deadDel,
                 dedupNow, g.deadFails);
    }
}

struct SynTipCand
{
    int32_t uid = 0;
    uint64_t rec = 0;
};

int collect_syn_cands_seh(uint64_t m, SynTipCand *out, int cap)
{
    int n = 0;
    __try
    {
        int32_t cnt = *reinterpret_cast<int32_t *>(m + 0x188);
        uint64_t arr = *reinterpret_cast<uint64_t *>(m + 0x180);
        if (cnt <= 0 || cnt > 100000 || !arr)
            return 0;
        for (int32_t i = 0; i < cnt && n < cap; ++i)
        {
            uint64_t rec = *reinterpret_cast<uint64_t *>(arr + uint64_t(i) * 0x40 + 8);
            if (!rec)
                continue;
            int32_t uid = *reinterpret_cast<int32_t *>(rec + 0x38);
            uint32_t u = static_cast<uint32_t>(uid);
            if (syn_any(u))
                out[n++] = {uid, rec};
        }
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
    return n;
}

int32_t match_hover_marker_seh(const uint8_t *marker, const SynTipCand *cands, int nCands)
{
    if (!marker || nCands <= 0)
        return 0;
    __try
    {
        for (int off = 0x2d0; off <= 0x480; off += 8)
        {
            uint64_t q = *reinterpret_cast<const uint64_t *>(marker + off);
            if (q > 0x10000)
            {
                for (int i = 0; i < nCands; ++i)
                    if (cands[i].rec == q)
                        return cands[i].uid;
            }
        }
        for (int off = 0x2d0; off <= 0x480; off += 4)
        {
            int32_t v = *reinterpret_cast<const int32_t *>(marker + off);
            for (int i = 0; i < nCands; ++i)
                if (cands[i].uid == v)
                    return v;
        }
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
    return 0;
}

void reset_tip_cache()
{
    g.tipLastMarker = 0;
    g.tipLastUid = 0;
    g.tipHadKeep = false;
    g.tipLastStage.clear();
}

// The map page can be opened directly with [M], where IsUsingPDA on the character stays false while
// the World Map widget and its markers are fully visible. Everything the tooltip override needs is on
// that page, so it is polled independently of the PDA state.
x0::Ref wm_page(double now)
{
    if (!g.wmPage.valid())
    {
        if (now - g.wmPollAt < 1.0)
            return x0::Ref{};
        g.wmPollAt = now;
        g.wmPage = x0::first_of(L"WorldMapPage");
    }
    return g.wmPage;
}

bool map_open(double now)
{
    x0::Ref page = wm_page(now);
    return page.valid() && x0::call_b(page, L"IsVisible", false);
}

void tick_tooltip(uint64_t m, double now)
{
    if (now - g.tipAt < 0.05)
        return;
    g.tipAt = now;
    if (!g.lp.valid() && now - g.lpPollAt >= 0.5)
    {
        g.lpPollAt = now;
        g.lp = x0::first_of(L"BP_Stalker2Character_C");
    }
    static x0::FastCall fcPda;
    bool pdaOpen = false;
    if (g.lp.valid() && !fcPda.call_b(g.lp, L"IsUsingPDA", pdaOpen))
        pdaOpen = false;
    x0::Ref page = wm_page(now);
    const bool pageOpen = page.valid() && x0::call_b(page, L"IsVisible", false);
    g.mapAny = pdaOpen || pageOpen;
    if (!pdaOpen && !pageOpen)
    {
        reset_tip_cache();
        return;
    }
    x0::Ref tooltip, wm, hover, titleTb, subTb;
    int nc = 0, nTb = 0;
    int32_t uid = 0;
    bool tipVis = false;
    // Throttled per stage: a stage change or a new hover logs at once, a steady stage every 5 s.
    auto note = [&](const char *stage) {
        const uint64_t hoverAddr = hover.valid() ? hover.address() : 0;
        if (stage == g.tipLastStage && hoverAddr == g.tipLastHover && now - g.tipDiagAt < 5.0)
            return;
        g.tipDiagAt = now;
        g.tipLastHover = hoverAddr;
        g.tipLastStage = stage;
        x0::logf(x0::LogLevel::Debug,
                 "pcompass.tip_diag stage=%s pda=%d page=%d tip=%d hover_cls=%s cands=%d uid=0x%x t_ok=%d s_ok=%d "
                 "set=%d",
                 stage, pdaOpen ? 1 : 0, pageOpen ? 1 : 0, tipVis ? 1 : 0,
                 lf_q(hover.valid() ? x0::class_name(hover) : std::string("-")).c_str(), nc, static_cast<uint32_t>(uid),
                 titleTb.valid() ? 1 : 0, subTb.valid() ? 1 : 0, nTb);
    };
    if (page.valid() && x0::prop<x0::Ref>(page, "WorldMapTooltip", tooltip) && tooltip.valid())
        tipVis = x0::call_b(tooltip, L"IsVisible", false);
    if (!tipVis)
    {
        note("no_tip");
        reset_tip_cache();
        return;
    }
    if (x0::prop<x0::Ref>(page, "WorldMap", wm) && wm.valid())
        x0::prop<x0::Ref>(wm, "CurrHoverMarker", hover);
    if (!hover.valid())
        x0::prop<x0::Ref>(page, "CachedHoveredMarker", hover);
    if (!hover.valid())
    {
        note("no_hover");
        reset_tip_cache();
        return;
    }
    SynTipCand cands[128]{};
    nc = collect_syn_cands_seh(m, cands, 128);
    uid = nc > 0 ? match_hover_marker_seh(reinterpret_cast<const uint8_t *>(hover.get()), cands, nc) : 0;
    if (!uid)
    {
        note("no_uid");
        return;
    }
    x0::prop<x0::Ref>(tooltip, "TitleText", titleTb);
    x0::prop<x0::Ref>(tooltip, "SubTitleText", subTb);
    x0::TextKeep curKeep{};
    bool hasKeep = titleTb.valid() && x0::text_keep(titleTb, curKeep);
    bool textChanged = !hasKeep || !g.tipHadKeep || curKeep.n != g.tipTitleKeep.n ||
                       std::memcmp(curKeep.b, g.tipTitleKeep.b, static_cast<size_t>(curKeep.n)) != 0;
    if (hover.address() == g.tipLastMarker && uid == g.tipLastUid && !textChanged)
    {
        note("cached");
        return;
    }
    int v = mark_view_at(uid);
    if (v < 0)
        v = pcomp::map_view_of(uid);
    if (v < 0)
    {
        int sl = pcomp::wp_slot_of(uid);
        if (sl >= 0 && g.wpSlots[static_cast<size_t>(sl)].used)
        {
            const int targetPid = g.wpSlots[static_cast<size_t>(sl)].pid;
            for (int cv = 0; cv < pcomp::kViews; ++cv)
            {
                if (cv < x0::kMaxClients && x0::view_pid(cv) == targetPid)
                {
                    v = cv;
                    break;
                }
            }
        }
    }
    std::string label = (v >= 0) ? s2m_session::peer_name(v) : std::string();
    if (label.empty())
        label = "Co-op Partner";
    if (titleTb.valid())
    {
        x0::text_set(titleTb, label);
        nTb++;
    }
    if (subTb.valid())
    {
        x0::text_set(subTb, pcomp::is_wp_synthetic(static_cast<uint32_t>(uid)) ? "Co-op Waypoint" : "Co-op Partner");
        nTb++;
    }
    note(nTb ? "applied" : "no_tb");
    g.tipLastMarker = hover.address();
    g.tipLastUid = uid;
    g.tipHadKeep = titleTb.valid() && x0::text_keep(titleTb, g.tipTitleKeep);
}

void tick()
{
    uint64_t ep = x0::local_world_epoch();
    uint64_t m = mgr();
    if (ep != g.epoch || (m && m != g.mgr))
    {
        g.epoch = ep;
        g.failed = false;
        g.fails = 0;
        g.mapFailed = false;
        g.mapFails = 0;
        g.deadFailed = false;
        g.deadFails = 0;
        g.wpFailed = false;
        g.wpFails = 0;
        g.wpScanAt = -1e9;
        g.wpActive = 0;
        g.wpSlots = {};
        clear_local_wp();
        for (int v = 0; v < pcomp::kViews; ++v)
        {
            g.viewPos[v] = {};
            g.mapViewPos[v] = {};
        }
        for (int s = 0; s < pcomp::kMaxDead; ++s)
            g.deadSlots[s] = {};
        g.deadActive = 0;
        g.deadLastActive = -1;
        g.deadLastDedup = -1;
        {
            std::lock_guard<std::mutex> l(g.deadMu);
            g.wantDead.clear();
        }
        g.activeMark = 0;
        g.activeMapMark = 0;
        g.lp.reset();
        g.wmPage.reset();
        g.tipDiagAt = -1e9;
        g.tipLastHover = 0;
        reset_tip_cache();
        if (m != g.mgr)
        {
            g.mgr = m;
            g.lastN = -2;
        }
    }
    bool on = F_pcompass.on();
    uint8_t mark = cur_mark();
    fade_apply(on, mark);
    if (!world_ready())
    {
        clear_local_wp();
        return;
    }
    if (!m)
    {
        g.mgr = 0;
        clear_local_wp();
        return;
    }
    double now = x0::now();
    bool held = now < g.holdUntil;
    bool gateOk = m01::body_gate();
    pcomp::Flags want{};
    double pos[pcomp::kViews][3]{};
    for (int v = 0; v < pcomp::kViews; ++v)
    {
        if (held || v >= x0::kMaxClients || !m01::view_live(v))
            continue;
        const x0::Snap &s = x0::remote(v);
        if (!s.ok || !s.has_pos || x0::peer(v).state != x0::Peer::up || !x0::in_world(s.x, s.y, s.z))
            continue;
        want[v] = true;
        pos[v][0] = s.x;
        pos[v][1] = s.y;
        pos[v][2] = s.z;
    }
    if (!g.failed)
    {
        purge_orphan_synthetic(m, false);
        uint64_t recs[pcomp::kViews];
        int32_t firstUid = 0;
        int n = find_recs(m, recs, firstUid, mark);
        if (n >= 0)
            for (int v = 0; v < pcomp::kViews; ++v)
            {
                if (!recs[v])
                    continue;
                int32_t ru = rec_uid_seh(recs[v]);
                if (mark_view_at(ru) != v)
                    continue;
                g.viewPos[v].uid = ru;
                int p = mark_parity_at(ru);
                if (p >= 0)
                    g.viewPos[v].parity = static_cast<uint8_t>(p);
            }
        bool deferAdd[pcomp::kViews]{};
        if (n >= 0 && g.activeMark != mark)
        {
            bool anyDel = false;
            for (int v = 0; v < pcomp::kViews; ++v)
            {
                if (recs[v])
                {
                    uint8_t recMt = 0;
                    if (!rec_mark_seh(recs[v], recMt) || recMt != mark)
                    {
                        if (del_view_marks(m, v))
                        {
                            // Keep the parity so the marker re-added after this reset still rotates to
                            // the other UID instead of recreating the identity that was just removed.
                            const uint8_t keepParity = g.viewPos[v].parity;
                            g.viewPos[v] = {};
                            g.viewPos[v].parity = keepParity;
                            deferAdd[v] = true;
                            anyDel = true;
                        }
                    }
                }
            }
            g.activeMark = mark;
            if (anyDel)
                n = find_recs(m, recs, firstUid, mark);
        }
        if (n < 0)
            fail("read_markers", -1);
        else
        {
            pcomp::Flags present{};
            for (int v = 0; v < pcomp::kViews; ++v)
                present[v] = recs[v] != 0;
            std::vector<pcomp::Op> ops = pcomp::plan(present, want, on);
            const bool mapNow = map_open(now);
            bool ok = true;
            for (const pcomp::Op &op : ops)
            {
                ViewPos &vp = g.viewPos[op.view];
                int32_t uid = mark_uid(op.view, vp.parity);
                if (!op.add)
                {
                    if (!del_view_marks(m, op.view))
                    {
                        fail("del", op.view);
                        ok = false;
                        break;
                    }
                    {
                        const uint8_t keepParity = vp.parity;
                        vp = {};
                        vp.parity = keepParity;
                    }
                    x0::logf("pcompass.remove view=%d uid=0x%x why=%s map_open=%d", op.view, static_cast<uint32_t>(uid),
                             on ? "peer_gone" : "flag_off", g.mapAny ? 1 : 0);
                    n = find_recs(m, recs, firstUid, mark);
                    if (n < 0)
                    {
                        fail("read_after_del", op.view);
                        ok = false;
                        break;
                    }
                    continue;
                }
                if (op.fresh && (!gateOk || deferAdd[op.view]))
                    continue;
                uint64_t rec = recs[op.view];
                int st0 = -1, st1 = -1;
                if (op.fresh)
                {
                    // Alternate the stable UID for every add. The marker that came before this one was
                    // deleted already, so a different UID guarantees the compass HUD never binds the new
                    // position onto the widget it is still removing.
                    vp.parity = static_cast<uint8_t>(pcomp::mark_parity_next(vp.parity));
                    uid = mark_uid(op.view, vp.parity);
                    vp.uid = uid;
                    if (!add_seh(m, uid, mark))
                    {
                        fail("add", op.view);
                        ok = false;
                        break;
                    }
                    n = find_recs(m, recs, firstUid, mark);
                    if (n < 0 || !recs[op.view])
                    {
                        fail("add_missing", op.view);
                        ok = false;
                        break;
                    }
                    rec = recs[op.view];
                    if (!state_seh(rec, st0, st1))
                    {
                        fail("state", op.view);
                        ok = false;
                        break;
                    }
                }
                bool bigJump = false;
                if (!op.fresh && vp.has)
                {
                    double dx = pos[op.view][0] - vp.x;
                    double dy = pos[op.view][1] - vp.y;
                    double dz = pos[op.view][2] - vp.z;
                    bigJump = (dx * dx + dy * dy + dz * dz) > (2500.0 * 2500.0);
                }
                bool rebucket = false;
                if (!place_seh(rec, pos[op.view], rebucket))
                {
                    fail("pos", op.view);
                    ok = false;
                    break;
                }
                if (op.fresh)
                {
                    vp.recreateAt = now;
                    vp.needRecreate = false;
                    vp.rebucketPend = false;
                    vp.cell = pcomp::cell(pos[op.view][0], pos[op.view][1]);
                    x0::logf(x0::LogLevel::Debug, "pcompass.add view=%d uid=0x%x map_open=%d cell=%u", op.view,
                             static_cast<uint32_t>(uid), g.mapAny ? 1 : 0, vp.cell);
                    x0::logf("pcompass.create view=%d uid=0x%x mark=%u state_from=%d state_to=%d x=%.0f y=%.0f z=%.0f "
                             "cell=%u",
                             op.view, static_cast<uint32_t>(uid), static_cast<unsigned>(mark), st0, st1,
                             pos[op.view][0], pos[op.view][1], pos[op.view][2], vp.cell);
                }
                else
                {
                    bool crossedHyst =
                        pcomp::cell_crossed_hyst(vp.cell, pos[op.view][0], pos[op.view][1], pcomp::kCellHystCm);
                    if (bigJump || crossedHyst)
                        vp.needRecreate = true;
                    const bool wasPend = vp.rebucketPend;
                    const pcomp::RebucketGate rg =
                        pcomp::rebucket_gate(mapNow, vp.needRecreate, vp.rebucketPend, now - vp.recreateAt >= 1.0);
                    vp.rebucketPend = rg.pend;
                    if (rg.pend && !wasPend && g.moveLog < 40)
                    {
                        ++g.moveLog;
                        x0::logf("pcompass.rebucket_defer view=%d uid=0x%x cell=%u x=%.0f y=%.0f", op.view,
                                 static_cast<uint32_t>(vp.uid ? vp.uid : mark_uid(op.view, vp.parity)), vp.cell,
                                 pos[op.view][0], pos[op.view][1]);
                    }
                    if (rg.run)
                    {
                        vp.rebucketPend = false;
                        // Rotate the UID before the delete+add pair: the removed widget keeps its old
                        // identity, so the HUD spawns a genuinely new marker at the new cell instead of
                        // reusing the widget it is still tearing down this frame.
                        const int32_t oldUid = vp.uid ? vp.uid : mark_uid(op.view, vp.parity);
                        vp.parity = static_cast<uint8_t>(pcomp::mark_parity_next(vp.parity));
                        uid = mark_uid(op.view, vp.parity);
                        vp.uid = uid;
                        if (!del_seh(m, oldUid))
                        {
                            fail("recreate_del", op.view);
                            ok = false;
                            break;
                        }
                        if (!add_seh(m, uid, mark))
                        {
                            fail("recreate_add", op.view);
                            ok = false;
                            break;
                        }
                        n = find_recs(m, recs, firstUid, mark);
                        if (n < 0 || !recs[op.view])
                        {
                            fail("recreate_lookup", op.view);
                            ok = false;
                            break;
                        }
                        if (!state_seh(recs[op.view], st0, st1))
                        {
                            fail("recreate_state", op.view);
                            ok = false;
                            break;
                        }
                        bool rrb = false;
                        if (!place_seh(recs[op.view], pos[op.view], rrb))
                        {
                            fail("recreate_pos", op.view);
                            ok = false;
                            break;
                        }
                        vp.recreateAt = now;
                        vp.needRecreate = false;
                        vp.cell = pcomp::cell(pos[op.view][0], pos[op.view][1]);
                        if (g.moveLog < 20)
                        {
                            ++g.moveLog;
                            x0::logf("pcompass.recreate view=%d why=%s uid=0x%x old=0x%x cell=%u x=%.0f y=%.0f",
                                     op.view, bigJump ? "jump_25m" : "rebucket", static_cast<uint32_t>(uid),
                                     static_cast<uint32_t>(oldUid), vp.cell, pos[op.view][0], pos[op.view][1]);
                        }
                    }
                }
                vp.has = true;
                vp.x = pos[op.view][0];
                vp.y = pos[op.view][1];
                vp.z = pos[op.view][2];
            }
            if (ok)
            {
                g.fails = 0;
                tally(m, n, firstUid);
            }
        }
    }
    tick_map(m, on, gateOk, want, pos, now);
    tick_dead(m, on, held, gateOk);
    tick_wp(m, held, gateOk, now);
    tick_tooltip(m, now);
}

void init()
{
    x0::hot::on_shutdown([] {
        g.lp.reset();
        g.wmPage.reset();
        reset_tip_cache();
    });
    x0::own_tag(x0::Mod::bodies, "WP", [] {
        if (!F_pwpsync.on())
            return std::string();
        std::lock_guard<std::mutex> l(g.wpMu);
        return g.localWpWire;
    });
    x0::every(x0::Mod::bodies, "pcompass", x0::Rate::t100, [] { tick(); });
    x0::status(x0::Mod::bodies, [] {
        return "pcompass: on=" + std::to_string(F_pcompass.on() ? 1 : 0) + " mark=" + std::to_string(cur_mark()) +
               " map_mark=" + std::to_string(cur_map_mark()) + " dead_active=" + std::to_string(g.deadActive) +
               " dead_add=" + std::to_string(g.deadAdded) + " dead_del=" + std::to_string(g.deadDel) +
               " dead_dedup=" + std::to_string(g.deadNativeDedup) + " dead_fails=" + std::to_string(g.deadFails) +
               " wp_on=" + std::to_string(F_pwpsync.on() ? 1 : 0) + " wp_active=" + std::to_string(g.wpActive);
    });
}
::x0::ModReg g_reg(::x0::Mod::bodies, "pcompass", &init);
} // namespace

namespace s2m_pcompass
{
void set_dead_markers(const std::vector<DeadMark> &list)
{
    std::lock_guard<std::mutex> l(g.deadMu);
    g.wantDead = list;
}

void clear_dead_markers()
{
    std::lock_guard<std::mutex> l(g.deadMu);
    g.wantDead.clear();
}
} // namespace s2m_pcompass

extern "C" void s2m_pcompass_before_save()
{
    if (!x0::on_game_thread())
        return;
    g.holdUntil = x0::now() + kSaveHold;
    uint64_t m = mgr();
    if (!m)
        return;
    int n = 0;
    if (!g.failed)
    {
        uint64_t recs[pcomp::kViews];
        int32_t firstUid = 0;
        if (find_recs(m, recs, firstUid, cur_mark()) >= 0)
            for (int v = 0; v < pcomp::kViews; ++v)
                if (recs[v] && del_view_marks(m, v))
                {
                    ++n;
                    g.viewPos[v] = {};
                }
    }
    int mn = 0;
    if (!g.mapFailed)
    {
        uint64_t mapRecs[pcomp::kViews]{};
        if (find_map_recs(m, mapRecs) >= 0)
            for (int v = 0; v < pcomp::kViews; ++v)
                if (mapRecs[v] && del_seh(m, pcomp::map_uid_for(v)))
                {
                    ++mn;
                    g.mapViewPos[v] = {};
                }
    }
    int dn = 0;
    if (!g.deadFailed)
    {
        uint64_t deadRecs[pcomp::kMaxDead]{};
        int dummyNat = 0;
        if (find_dead_recs_seh(m, deadRecs, nullptr, 0, dummyNat) >= 0)
        {
            for (int s = 0; s < pcomp::kMaxDead; ++s)
            {
                if (deadRecs[s] && del_seh(m, pcomp::dead_uid_for(s)))
                {
                    ++dn;
                    g.deadSlots[s] = {};
                }
            }
        }
        g.deadActive = 0;
    }
    int wn = 0;
    if (!g.wpFailed)
    {
        uint64_t wpRecs[pcomp::kWpMaxSlots]{};
        int32_t wpUids[pcomp::kWpMaxSlots]{};
        if (find_wp_recs(m, wpRecs, wpUids) >= 0)
        {
            for (int s = 0; s < pcomp::kWpMaxSlots; ++s)
            {
                if (wpRecs[s] && del_wp_slot_marks(m, s))
                    ++wn;
                const uint8_t keepPar = g.wpSlots[static_cast<size_t>(s)].parity;
                g.wpSlots[static_cast<size_t>(s)] = {};
                g.wpSlots[static_cast<size_t>(s)].parity = keepPar;
            }
        }
        g.wpActive = 0;
    }
    int on = purge_orphan_synthetic(m, true);
    if ((n || mn || dn || wn || on > 0) && g.saves++ < 10)
        x0::logf("pcompass.save_strip party=%d map=%d dead=%d wp=%d orphan=%d hold_s=%.1f", n, mn, dn, wn,
                 on > 0 ? on : 0, kSaveHold);
}
