#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <polyhook2/Detour/x64Detour.hpp>
#include "s2x_hot.h"

#include "s2m_bodies.h"
#include "s2m_lockbehind_api.h"
#include "s2m_pcompass.h"
#include "s2m_qbranch.h"
#include "s2m_solo_api.h"
#include "s2m_solo_logic.h"
#include "s2n_equip_raw.h"
#include "s2x.h"
#include "s2x_extern.h"
#include "nola_diag.h"
#include "nola_seh.h"
#include "nola_utf.h"

bool s2m_travel_cine_on();
extern "C" void s2m_items_before_save();

namespace
{
uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

std::string w2u_solo(const std::wstring &w)
{
    return nola::utf::w2u(w);
}

using nola::lf_q;

const uint32_t kSlmGlobal = 0xa2c8698;
const uint32_t kAsmGlobal = 0xa2c86a0;
const uint32_t kMaskOff = 0x20c;
const uint32_t kIvOff = 0x80;

using solo::polClient;
using solo::polHost;
using solo::polStock;
volatile LONG g_pol = polStock;
volatile LONG g_mute = 0;
volatile LONG g_joinPass = 0;
solo::PassCount g_passCount;

struct Hook
{
    const char *name;
    uint32_t rva;
    std::vector<uint8_t> pro;
    uint64_t *tramp;
    uint64_t fn;
    PLH::x64Detour *det = nullptr;
};

bool hook(Hook &h)
{
    uint8_t *p = exe() + h.rva;
    if (!eq_seh(p, h.pro.data(), h.pro.size()))
    {
        x0::logf(x0::LogLevel::Warn, "solo.hook ok=0 why=bad_bytes name=%s rva=0x%x", h.name, h.rva);
        return false;
    }
    h.det = new x0::hot::Detour((uint64_t)p, h.fn, h.tramp);
    if (!h.det->hook())
    {
        delete h.det;
        h.det = nullptr;
        *h.tramp = 0;
        x0::logf(x0::LogLevel::Error, "solo.hook ok=0 why=detour_failed name=%s rva=0x%x", h.name, h.rva);
        return false;
    }
    return true;
}

SRWLOCK g_mk = SRWLOCK_INIT;
uint64_t g_slm = 0;
uint32_t g_stock = 0, g_written = 0;
bool g_haveStock = false, g_haveWritten = false;

uint32_t eff_mask(uint32_t st, LONG pol)
{
    return solo::eff_mask(st, pol, g_joinPass != 0);
}

void mask_apply(uint64_t slm, bool fresh)
{
    if (!slm)
        return;
    AcquireSRWLockExclusive(&g_mk);
    uint32_t cur = 0;
    if (rd_seh(reinterpret_cast<void *>(slm + kMaskOff), &cur, 4))
    {
        if (slm != g_slm)
        {
            g_slm = slm;
            g_haveWritten = false;
        }
        if (fresh || !g_haveWritten || cur != g_written)
        {
            g_stock = cur;
            g_haveStock = true;
        }
        uint32_t e = eff_mask(g_stock, g_pol);
        if (cur == e || wr_seh(reinterpret_cast<void *>(slm + kMaskOff), &e, 4))
        {
            g_written = e;
            g_haveWritten = true;
        }
    }
    ReleaseSRWLockExclusive(&g_mk);
}

void mask_stock(uint64_t slm)
{
    if (!slm)
        return;
    AcquireSRWLockExclusive(&g_mk);
    uint32_t cur = 0;
    if (slm == g_slm && g_haveStock && g_haveWritten && rd_seh(reinterpret_cast<void *>(slm + kMaskOff), &cur, 4) &&
        cur == g_written && cur != g_stock)
        wr_seh(reinterpret_cast<void *>(slm + kMaskOff), &g_stock, 4);
    ReleaseSRWLockExclusive(&g_mk);
}

uint64_t g_ivAsm = 0;
float g_ivStock = 0, g_ivWritten = 0;
bool g_ivHaveStock = false, g_ivHaveWritten = false;

void iv_apply(uint64_t a)
{
    if (!a)
        return;
    AcquireSRWLockExclusive(&g_mk);
    float cur = 0;
    if (rd_seh(reinterpret_cast<void *>(a + kIvOff), &cur, 4))
    {
        if (a != g_ivAsm)
        {
            g_ivAsm = a;
            g_ivHaveWritten = false;
        }
        if (!g_ivHaveWritten || cur != g_ivWritten)
        {
            g_ivStock = cur;
            g_ivHaveStock = true;
        }
        float w = g_pol == polClient ? 0.f : g_ivStock;
        if (cur == w || wr_seh(reinterpret_cast<void *>(a + kIvOff), &w, 4))
        {
            g_ivWritten = w;
            g_ivHaveWritten = true;
        }
    }
    ReleaseSRWLockExclusive(&g_mk);
}

uint64_t global(uint32_t rva)
{
    uint64_t v = 0;
    rd_seh(exe() + rva, &v, 8);
    return v;
}

using CanSaveFn = bool (*)(uint64_t, uint32_t);
using Pass4Fn = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t);
using StartNodeFn = void (*)(int64_t, uint32_t *, uint32_t *);
using ReleaseFn = void (*)(void *, uint32_t);

uint64_t g_csTr = 0, g_w1Tr = 0, g_w2Tr = 0, g_ivTr = 0, g_snTr = 0;
volatile LONG g_csN = 0, g_csNo = 0, g_w1N = 0, g_w2N = 0, g_ivN = 0;

bool cs_detour(uint64_t slm, uint32_t type)
{
    InterlockedIncrement(&g_csN);
    mask_apply(slm, false);
    bool r = reinterpret_cast<CanSaveFn>(g_csTr)(slm, type);
    if (r)
    {
        s2m_pcompass_before_save();
        s2m_items_before_save();
    }
    if (!r && g_pol != polStock)
        InterlockedIncrement(&g_csNo);
    solo::count_pass(g_passCount, g_joinPass != 0, type, r);
    return r;
}

uint64_t w1_detour(uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    InterlockedIncrement(&g_w1N);
    s2m_pcompass_before_save();
    s2m_lockbehind_before_save();
    mask_stock(a);
    uint64_t r = reinterpret_cast<Pass4Fn>(g_w1Tr)(a, b, c, d);
    mask_apply(a, true);
    return r;
}

uint64_t w2_detour(uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    InterlockedIncrement(&g_w2N);
    s2m_pcompass_before_save();
    s2m_lockbehind_before_save();
    mask_stock(a);
    uint64_t r = reinterpret_cast<Pass4Fn>(g_w2Tr)(a, b, c, d);
    mask_apply(a, true);
    return r;
}

uint64_t iv_detour(uint64_t a, uint64_t b, uint64_t c, uint64_t d)
{
    InterlockedIncrement(&g_ivN);
    iv_apply(a);
    return reinterpret_cast<Pass4Fn>(g_ivTr)(a, b, c, d);
}

std::unordered_map<std::wstring, uint16_t> g_mq, g_mn;
std::vector<std::wstring> g_mp;
std::vector<std::string> g_why;
volatile LONG g_muteQ = 0;
struct MLog
{
    std::wstring sid, quest;
    uint16_t why = 0;
    bool byQuest = false;
};
SRWLOCK g_mlk = SRWLOCK_INIT;
std::vector<MLog> g_mlog;
volatile LONG g_muteN = 0, g_passN = 0, g_mlogLost = 0, g_swOn = 0, g_swStarts = 0;
std::unordered_set<std::wstring> g_mdSet;
struct ScnRow
{
    std::wstring name;
    char kind = 'S';
};
std::unordered_map<std::wstring, ScnRow> g_scn;
std::wstring g_scAllow;
std::wstring g_scAllowQuest;
std::wstring g_scQuestCut; // cutscene sub-quest owning the active scene
volatile LONG g_scCut = 0; // g_scQuestCut is a cutscene sub-quest
struct RadioAllow
{
    std::wstring sid;
    double until = 0;
};
std::vector<RadioAllow> g_radioAllow;
volatile LONG g_radioAllowAny = 0;
std::vector<std::wstring> g_scEv;
bool g_snLogged = false;
volatile LONG g_scHost = 0, g_scActive = 0, g_scHostOpen = 0, g_snSeen = 0;
// Client-side: set while a kind 'V' scene is open and the host still reports alive=1.
volatile LONG g_scVidHold = 0;

bool is_vendor_dialog_sid(const std::wstring &low);

bool report_node(const std::wstring &s)
{
    for (auto &x : g_mp)
        if (s.size() > x.size() && s.compare(s.size() - x.size(), x.size(), x) == 0)
            return true;
    return false;
}

bool sid_str(uint32_t h, std::wstring &out)
{
    uint8_t *b = exe();
    if (!b)
        return false;
    wchar_t buf[257];
    int n = s2n::equip_raw::sid_read_wide_seh(reinterpret_cast<uintptr_t>(b + s2n::off::kGlobStrTab),
                                              static_cast<int32_t>(h), buf, 257, false);
    if (n <= 0)
        return false;
    out.assign(buf, static_cast<size_t>(n));
    for (auto &c : out)
        c = (wchar_t)std::towlower(c);
    return !out.empty();
}

void sid_release(uint32_t *h)
{
    if (!h || !*h)
        return;
    reinterpret_cast<ReleaseFn>(exe() + s2n::off::kFnSidRelease)(exe() + s2n::off::kGlobStrTab, *h);
    *h = 0;
}

thread_local int t_snDepth = 0;
int g_snCut = 0;

bool sn_depth_cut(int d)
{
    if (d < 64)
        return false;
    x0::Val v = x0::flag("qdepthguard");
    return v.k == x0::Val::nil || v.num() != 0;
}

struct SnDepth
{
    int &d;
    explicit SnDepth(int &x) : d(x)
    {
        ++d;
    }
    ~SnDepth()
    {
        --d;
    }
};

void sn_detour(int64_t sm, uint32_t *q, uint32_t *n)
{
    if (sn_depth_cut(t_snDepth))
    {
        if (++g_snCut <= 5)
            x0::log(x0::LogLevel::Warn, "solo.depth_cut act=start_quest_node depth=64");
        sid_release(q);
        sid_release(n);
        return;
    }
    SnDepth sd(t_snDepth);
    InterlockedIncrement(&g_snSeen);
    if (n && !g_mute && s2m_lockbehind_on())
    {
        std::wstring lb;
        if (sid_str(*n, lb) && s2m_lockbehind_hold(lb.c_str()))
        {
            sid_release(q);
            sid_release(n);
            return;
        }
    }
    if ((g_mute || g_scHost) && n)
    {
        std::wstring s, qs;
        bool hit = false, byQ = false;
        uint16_t why = 0;
        bool sidOk = sid_str(*n, s);
        if (sidOk && g_scHost)
        {
            auto sc = g_scn.find(s);
            if (sc != g_scn.end())
            {
                AcquireSRWLockExclusive(&g_mlk);
                if (g_scEv.size() < 16)
                    g_scEv.push_back(sc->second.name);
                ReleaseSRWLockExclusive(&g_mlk);
            }
        }
        if (!g_mute)
        {
            reinterpret_cast<StartNodeFn>(g_snTr)(sm, q, n);
            return;
        }
        if (sidOk && g_swOn && g_mdSet.count(s))
            InterlockedIncrement(&g_swStarts);
        if (sidOk && !report_node(s))
        {
            auto it = g_mn.find(s);
            if (it != g_mn.end())
            {
                hit = true;
                why = it->second;
                if (q)
                    sid_str(*q, qs);
            }
            else if (g_muteQ && q && sid_str(*q, qs))
            {
                auto jt = g_mq.find(qs);
                if (jt != g_mq.end())
                {
                    hit = byQ = true;
                    why = jt->second;
                }
            }
        }
        if (hit && sidOk && is_vendor_dialog_sid(s))
        {
            hit = false;
            if (nola::diag::enabled())
            {
                std::string ns;
                ns.reserve(s.size());
                for (wchar_t ch : s)
                    ns += (char)(ch < 128 ? ch : '?');
                nola::diag::note("SYNC|vend|qmute|" + ns, "pass", x0::now(),
                                 [&] { return "solo.qmute_pass act=vendor_dialog sid=" + lf_q(ns); });
            }
        }
        if (hit && sidOk && g_scActive)
        {
            AcquireSRWLockShared(&g_mlk);
            bool al = (s == g_scAllow) ||
                      (!g_scAllowQuest.empty() && s.size() > g_scAllowQuest.size() &&
                       s.compare(0, g_scAllowQuest.size(), g_scAllowQuest) == 0 && g_scn.count(s) > 0) ||
                      solo::scene_helper_node(s, g_scQuestCut, g_scCut != 0);
            ReleaseSRWLockShared(&g_mlk);
            if (al)
                hit = false;
        }
        if (hit && sidOk && g_radioAllowAny)
        {
            const double now = x0::now();
            bool al = false;
            bool anyLive = false;
            AcquireSRWLockShared(&g_mlk);
            for (const auto &ra : g_radioAllow)
            {
                if (ra.until <= now)
                    continue;
                anyLive = true;
                if (s == ra.sid || (s.size() > ra.sid.size() && s.compare(0, ra.sid.size(), ra.sid) == 0))
                {
                    al = true;
                    break;
                }
            }
            ReleaseSRWLockShared(&g_mlk);
            if (!anyLive)
            {
                AcquireSRWLockExclusive(&g_mlk);
                g_radioAllow.erase(std::remove_if(g_radioAllow.begin(), g_radioAllow.end(),
                                                  [now](const RadioAllow &ra) { return ra.until <= now; }),
                                   g_radioAllow.end());
                if (g_radioAllow.empty())
                    InterlockedExchange(&g_radioAllowAny, 0);
                ReleaseSRWLockExclusive(&g_mlk);
            }
            if (al)
            {
                hit = false;
                std::string ns;
                ns.reserve(s.size());
                for (wchar_t ch : s)
                    ns += (ch > 0 && ch < 0x80) ? static_cast<char>(ch) : '?';
                x0::logf("solo.radio_allow sid=%s", lf_q(ns).c_str());
            }
        }
        if (hit)
        {
            InterlockedIncrement(&g_muteN);
            AcquireSRWLockExclusive(&g_mlk);
            if (g_mlog.size() < 512)
                g_mlog.push_back({s, qs, why, byQ});
            else
                InterlockedIncrement(&g_mlogLost);
            ReleaseSRWLockExclusive(&g_mlk);
            sid_release(q);
            sid_release(n);
            return;
        }
        InterlockedIncrement(&g_passN);
    }
    reinterpret_cast<StartNodeFn>(g_snTr)(sm, q, n);
}

Hook g_hCs{"CanSaveNow",
           0xe44e3c,
           {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48,
            0x81, 0xec, 0xd8, 0x00, 0x00, 0x00, 0x44, 0x0f, 0x29, 0x84, 0x24, 0xc0, 0x00},
           &g_csTr,
           (uint64_t)&cs_detour};
Hook g_hW1{"SaveTypesFromDifficulty",
           0x361bea0,
           {0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x89, 0xd6,
            0x48, 0x89, 0xcf, 0x48, 0x8b, 0x05, 0x0c, 0xdc, 0x86, 0x06},
           &g_w1Tr,
           (uint64_t)&w1_detour};
Hook g_hW2{"SaveTypesQuickFix",
           0x6be8e5c,
           {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0x48, 0x8b,
            0x0d, 0x25, 0xf8, 0x6d, 0x03, 0xe8, 0x1c, 0x68, 0x33, 0xfc},
           &g_w2Tr,
           (uint64_t)&w2_detour};
Hook g_hIv{"AutoSaveArm",
           0x3554b0a,
           {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xec, 0x88, 0x00,
            0x00, 0x00, 0x0f, 0x29, 0x74, 0x24, 0x70, 0x48, 0x89, 0xce},
           &g_ivTr,
           (uint64_t)&iv_detour};
Hook g_hSn{"StartQuestNode",
           0x500f70,
           {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81,
            0xec, 0x98, 0x00, 0x00, 0x00, 0x4c, 0x89, 0xc6, 0x48, 0x89, 0xd7, 0x49, 0x89, 0xcf},
           &g_snTr,
           (uint64_t)&sn_detour};

const uint8_t kRelPro[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                           0x55, 0x53, 0x48, 0x83, 0xec, 0x48, 0x85, 0xd2, 0x7e, 0x50};

struct St
{
    bool tried = false;
    bool saveOk = false, muteOk = false;
    LONG pol = -1;
    LONG mute = -1;
    LONG muteQ = -1;
    struct Rate
    {
        double at = -1e9;
        int held = 0;
    };
    std::unordered_map<std::wstring, Rate> rate;
    LONG muteSeen = 0;
    double sumAt = 0;
} g;

std::wstring lower_w(const std::string &s)
{
    std::wstring w(s.begin(), s.end());
    for (auto &c : w)
        c = (wchar_t)std::towlower(c);
    return w;
}

std::unordered_map<std::string, uint16_t> g_whyIx;
std::vector<std::wstring> g_md;
std::vector<std::wstring> g_mdLow;
size_t g_mdKept = 0;

bool scene_following();
std::wstring scene_active_low();

bool is_base_service_topic(const std::wstring &low)
{
    // Strip optional trailing _<digits> suffix (e.g. _hellotopic_1).
    size_t end = low.size();
    size_t us = low.rfind(L'_');
    if (us != std::wstring::npos && us + 1 < end)
    {
        bool digits = true;
        for (size_t i = us + 1; i < end; ++i)
            if (low[i] < L'0' || low[i] > L'9')
            {
                digits = false;
                break;
            }
        if (digits)
            end = us;
    }
    static const wchar_t *kKeep[] = {L"_hellotopic", L"_tradetopic", L"_upgradetopic",
                                     L"_healtopic",  L"_byetopic",   L"_busytopic"};
    for (const wchar_t *suf : kKeep)
    {
        const size_t n = std::wcslen(suf);
        if (end >= n && low.compare(end - n, n, suf) == 0)
            return true;
    }
    return false;
}

bool is_vendor_dialog_sid(const std::wstring &low)
{
    if (is_base_service_topic(low))
        return true;
    if (low.find(L"setdialog") == std::wstring::npos)
        return false;
    static const wchar_t *kVendors[] = {
        L"hoteev",    L"eremeev",    L"sidorovich", L"boroda",   L"guron",     L"garpia",   L"konder",  L"hors",
        L"kardan",    L"batalov",    L"tihij",      L"bereza",   L"junker",    L"suska",    L"ponuryj", L"gera",
        L"ganza",     L"gavaec",     L"poplavok",   L"pifagor",  L"spica",     L"nikolaic", L"foma",    L"kostoprav",
        L"alenskij",  L"komissarov", L"lisajnik",   L"hana",     L"levafan",   L"doroznuk", L"orest",   L"hmaruk",
        L"stepsel",   L"ivajlov",    L"banzaj",     L"medulin",  L"kovyraska", L"multik",   L"semenyc", L"burahovskij",
        L"antonovic", L"trader",     L"technician", L"bartender"};
    for (const wchar_t *tok : kVendors)
        if (low.find(tok) != std::wstring::npos)
            return true;
    return false;
}

struct Sweep
{
    uint64_t pawn = 0;
    uint64_t epoch = 0;
    bool held = false, heldDone = false, playDone = false;
    size_t cursor = 0;
    int passes = 0;
    double passAt = 0;
    double passStart = 0;
    int ok = 0, bad = 0;
} g_sw;

bool sweep_chunk(const char *when, int pend, size_t budget)
{
    x0::Ref aa = x0::first_of(L"CustomConsoleManagerAA");
    if (!aa)
    {
        x0::logf(x0::LogLevel::Warn, "solo.sweep ok=0 why=no_aa_mgr when=%s", when);
        return true;
    }
    const double chunkStart = x0::now();
    if (g_sw.cursor == 0)
    {
        g_sw.ok = 0;
        g_sw.bad = 0;
        g_sw.passStart = chunkStart;
        InterlockedExchange(&g_swStarts, 0);
        InterlockedExchange(&g_swOn, 1);
    }
    const std::wstring activeLow = scene_active_low();
    size_t end = std::min(g_md.size(), g_sw.cursor + budget);
    for (size_t i = g_sw.cursor; i < end; ++i)
    {
        const std::wstring &low = i < g_mdLow.size() ? g_mdLow[i] : g_md[i];
        if (!activeLow.empty() && low == activeLow)
        {
            if (nola::diag::enabled())
            {
                std::string sidUtf8 = w2u_solo(g_md[i]);
                nola::diag::note("B5|sweep|" + sidUtf8, "scene-sid-skipped", chunkStart,
                                 [&] { return "solo.sweep_skip why=active_scene sid=" + lf_q(sidUtf8); });
            }
            continue;
        }
        if (g_scActive && nola::diag::enabled() && g_scn.count(low))
        {
            std::string sidUtf8 = w2u_solo(g_md[i]);
            nola::diag::note("B5|sweep|" + sidUtf8, "scene-sid", chunkStart, [&] {
                return "solo.sweep_scene act=end_scene_sid sid=" + lf_q(sidUtf8) +
                       " allow=" + lf_q(w2u_solo(g_scAllow));
            });
        }
        x0::Call c(aa, L"XEndQuestNodeBySID");
        c.s(L"SID", g_md[i]);
        if (c.run())
            ++g_sw.ok;
        else
            ++g_sw.bad;
    }
    const double chunkEnd = x0::now();
    const double ms = (chunkEnd - chunkStart) * 1000.0;
    g_sw.cursor = end;
    if (g_sw.cursor < g_md.size())
    {
        x0::logf(x0::LogLevel::Debug, "solo.sweep_chunk when=%s from=%d to=%d total=%d ms=%.1f", when,
                 (int)(end - budget), (int)end, (int)g_md.size(), ms);
        return false;
    }
    g_sw.cursor = 0;
    InterlockedExchange(&g_swOn, 0);
    const unsigned long long passMs =
        chunkEnd > g_sw.passStart ? static_cast<unsigned long long>((chunkEnd - g_sw.passStart) * 1000.0) : 0ULL;
    x0::logf("solo.sweep_done when=%s total=%d ok=%d fail=%d ms=%llu held=%d starts=%d", when, (int)g_md.size(),
             g_sw.ok, g_sw.bad, passMs, pend, (int)g_swStarts);
    return true;
}

#define SOLO_FI(k, defv)                                                                                               \
    ([]() -> int64_t {                                                                                                 \
        static const x0::Flag f_{(k), static_cast<int64_t>(defv)};                                                     \
        return f_.i();                                                                                                 \
    }())
#define SOLO_FD(k, defv)                                                                                               \
    ([]() -> double {                                                                                                  \
        static const x0::Flag f_{(k), static_cast<double>(defv)};                                                      \
        return f_.d();                                                                                                 \
    }())

void sweep_tick()
{
    if (!g.muteOk || g_md.empty() || !g_mute || !g_muteQ || SOLO_FI("qmuteact", 1) != 1)
        return;
    x0::Ref pw = x0::first_of(L"BP_Stalker2Character_C");
    uint64_t a = pw.valid() ? pw.address() : 0;
    if (!a)
        return;
    const uint64_t ep = x0::local_world_epoch();
    if (a != g_sw.pawn || (ep && ep != g_sw.epoch))
    {
        g_sw = Sweep{};
        g_sw.pawn = a;
        g_sw.epoch = ep;
    }
    if (g_sw.playDone)
        return;
    if (scene_following())
        return;
    int pend = m01::quests_held();
    if (pend < 0)
        return;
    const bool spread = SOLO_FI("qmutespread", 1) == 1;
    const size_t budget =
        spread ? static_cast<size_t>(std::max(1, static_cast<int>(SOLO_FI("qmutebudget", 150)))) : g_md.size();
    if (pend > 0)
    {
        g_sw.held = true;
        if (!g_sw.heldDone && sweep_chunk("load_held", pend, budget))
            g_sw.heldDone = true;
        return;
    }
    const int passes = spread ? std::max(1, static_cast<int>(SOLO_FI("qmutepasses", 3))) : 1;
    if (g_sw.passes >= passes)
    {
        g_sw.playDone = true;
        return;
    }
    if (g_sw.cursor == 0 && x0::now() < g_sw.passAt)
        return;
    if (!sweep_chunk(g_sw.held ? "post_load_release" : "fresh_load", pend, budget))
        return;
    g_sw.passes += 1;
    g_sw.passAt = x0::now() + static_cast<double>(std::max(0, static_cast<int>(SOLO_FI("qmutegap", 2000)))) / 1000.0;
    if (g_sw.passes >= passes)
        g_sw.playDone = true;
}

uint16_t why_id(const std::string &w)
{
    auto it = g_whyIx.find(w);
    if (it != g_whyIx.end())
        return it->second;
    if (g_why.size() >= 0xffff)
        return 0;
    g_why.push_back(w);
    uint16_t i = (uint16_t)(g_why.size() - 1);
    g_whyIx[w] = i;
    return i;
}

bool load_muted()
{
    std::string text;
    if (x0::data("qmute_client.txt", text))
    {
        size_t p = 0;
        while (p < text.size())
        {
            size_t e = text.find('\n', p);
            if (e == std::string::npos)
                e = text.size();
            std::string ln = text.substr(p, e - p);
            p = e + 1;
            while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t'))
                ln.pop_back();
            if (ln.empty())
                continue;
            std::vector<std::string> f;
            size_t a = 0;
            while (true)
            {
                size_t t = ln.find('\t', a);
                f.push_back(ln.substr(a, t == std::string::npos ? std::string::npos : t - a));
                if (t == std::string::npos)
                    break;
                a = t + 1;
            }
            if (f.size() == 1)
            {
                g_mn[lower_w(f[0])] = why_id("list");
                continue;
            }
            std::string why = f.size() >= 3 ? f[2] : std::string("-");
            if (f[0] == "Q")
                g_mq[lower_w(f[1])] = why_id("host_only:" + f[1] + ":" + why);
            else if (f[0] == "N")
                g_mn[lower_w(f[1])] = why_id(why);
            else if (f[0] == "P")
                g_mp.push_back(lower_w(f[1]));
            else if (f[0] == "D")
            {
                std::wstring lw = lower_w(f[1]);
                if (is_vendor_dialog_sid(lw))
                {
                    ++g_mdKept;
                    continue;
                }
                g_md.push_back(std::wstring(f[1].begin(), f[1].end()));
                g_mdLow.push_back(lw);
                g_mdSet.insert(std::move(lw));
            }
            else if (f[0] == "S" || f[0] == "T" || f[0] == "V")
                g_scn[lower_w(f[1])] = ScnRow{std::wstring(f[1].begin(), f[1].end()), f[0][0]};
        }
    }
    std::string metaText;
    if (x0::data("mod_meta.tsv", metaText))
    {
        size_t p = 0;
        while (p < metaText.size())
        {
            size_t e = metaText.find('\n', p);
            if (e == std::string::npos)
                e = metaText.size();
            std::string ln = metaText.substr(p, e - p);
            p = e + 1;
            while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t'))
                ln.pop_back();
            size_t lead = 0;
            while (lead < ln.size() && (ln[lead] == ' ' || ln[lead] == '\t'))
                ++lead;
            if (lead >= ln.size() || ln[lead] == '#')
                continue;
            std::vector<std::string> f;
            size_t a = 0;
            while (true)
            {
                size_t t = ln.find('\t', a);
                f.push_back(ln.substr(a, t == std::string::npos ? std::string::npos : t - a));
                if (t == std::string::npos)
                    break;
                a = t + 1;
            }
            if (f.size() < 3 || f[0] != "quest" || f[1].empty())
                continue;
            const std::wstring key = lower_w(f[1]);
            if (f[2] == "host_only")
            {
                const std::string extra = (f.size() >= 4 && !f[3].empty()) ? f[3] : std::string("mod_meta");
                g_mq[key] = why_id("host_only:" + f[1] + ":" + extra);
            }
            else if (f[2] == "mirror" || f[2] == "local")
                g_mq.erase(key);
        }
    }
    return !g_mn.empty() || !g_mq.empty();
}

void install()
{
    g.tried = true;
    bool cs = hook(g_hCs);
    bool w1 = cs && hook(g_hW1);
    bool w2 = cs && hook(g_hW2);
    bool iv = hook(g_hIv);
    g.saveOk = cs;
    x0::logf((cs && w1 && w2 && iv) ? x0::LogLevel::Info : x0::LogLevel::Warn,
             "solo.init_save ok=%d cansave=%d w1=%d w2=%d iv=%d", (cs && w1 && w2 && iv) ? 1 : 0, cs ? 1 : 0,
             w1 ? 1 : 0, w2 ? 1 : 0, iv ? 1 : 0);
    bool data = load_muted();
    bool rel = eq_seh(exe() + s2n::off::kFnSidRelease, kRelPro, sizeof kRelPro);
    bool sn = data && rel && hook(g_hSn);
    g.muteOk = sn;
    x0::logf(sn ? x0::LogLevel::Info : x0::LogLevel::Warn,
             "solo.init_mute ok=%d quests=%d nodes=%d suffixes=%d sweep=%d kept=%d rel_ok=%d", sn ? 1 : 0,
             (int)g_mq.size(), (int)g_mn.size(), (int)g_mp.size(), (int)g_md.size(), (int)g_mdKept, rel ? 1 : 0);
}

struct Scene
{
    int hSeq = 0;
    std::string hNode;
    solo::SceneHostState hst;
    bool hPrev = false;
    unsigned long long hPrevView = 0;
    bool vid = false;
    long long epoch = x0::wall_ms() / 1000;
    bool seen = false;
    long long cEp = 0;
    int cSeq = 0;
    std::wstring node;
    double at = 0;
    bool sawOpen = false;
    double t0 = 0;
    long long rxEp = -1;
    int rxSeq = -1, rxOpen = -1, rxAlive = -2;
    int logSt = 0;
    int retrySeq = -1;
    int retryTries = 0;
    double retryAt = 0;
    bool gaveUp = false;
    std::string vidSnap; // Debug-only: last live-widget candidate list, logged on change
    double vidProbeAt = 0;
    int vidDiscSeq = -1; // hSeq the one-shot class-name scan ran for
} g_sc;

bool scene_following()
{
    return g_scActive != 0 || (!g_sc.node.empty() && !g_sc.vid);
}

// Exact reflected classes of the cutscene video player (verified in Stalker2-Win64-Shipping.exe):
// `UPlayVideoWidget` / `UVideoWidget` are the native widget classes and the PlayVideo quest node
// creates the `/Game/GameLite/FPS_Game/UI/Video/W_PlayVideo` widget blueprint. The player drops the
// cinematic lock within a few hundred milliseconds of starting, so its live widget is the only
// trustworthy "video still playing" signal.
// snapOut/cntOut are Debug-only: when set, every candidate is listed with its viewport and visible flags
// and the result is computed over all of them, so a missed or stuck lock shows which class was seen.
bool video_widget_live(std::string *snapOut = nullptr, int *cntOut = nullptr)
{
    static const wchar_t *const kCls[] = {L"W_PlayVideo_C", L"PlayVideoWidget", L"VideoWidget"};
    bool on = false;
    for (const x0::Ref &w : x0::all_of_any(kCls, 3, 0.2))
    {
        const bool vp = x0::call_b(w, L"IsInViewport", false);
        const bool vis = x0::call_b(w, L"IsVisible", false);
        const bool hit = solo::video_widget_on(vp, vis);
        if (!snapOut)
        {
            if (hit)
                return true;
            continue;
        }
        if (cntOut)
            ++*cntOut;
        if (!snapOut->empty())
            *snapOut += ',';
        *snapOut += x0::class_name(w) + (vp ? ":1" : ":0") + (vis ? "/1" : "/0");
        on = on || hit;
    }
    return on;
}

// Debug-only probe trace: logs the candidates whenever they change (or every 2 s). With no candidate at all,
// it runs one class-name scan per scene so a renamed video widget shows up in the log.
void video_probe_log(double now, bool on, const std::string &snap, int cnt)
{
    if (snap != g_sc.vidSnap || now - g_sc.vidProbeAt >= 2.0)
    {
        x0::logf(x0::LogLevel::Debug, "solo.vid_probe seq=%d on=%d cands=%d snap=%s", g_sc.hSeq, on ? 1 : 0, cnt,
                 lf_q(snap).c_str());
        g_sc.vidSnap = snap;
        g_sc.vidProbeAt = now;
    }
    if (cnt != 0 || g_sc.vidDiscSeq == g_sc.hSeq || now - g_sc.hst.at < 1.0)
        return;
    g_sc.vidDiscSeq = g_sc.hSeq;
    std::string names;
    int n = 0;
    for (const x0::Ref &w : x0::all_of(L"UserWidget", 0.0))
    {
        std::string c = x0::class_name(w);
        std::string lc = c;
        std::transform(lc.begin(), lc.end(), lc.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
        if (lc.find("video") == std::string::npos && lc.find("movie") == std::string::npos &&
            lc.find("bink") == std::string::npos && lc.find("cutscene") == std::string::npos)
            continue;
        if (n == 12)
            break;
        if (n)
            names += ',';
        names += c;
        n++;
    }
    x0::logf(x0::LogLevel::Debug, "solo.vid_discover seq=%d matches=%d names=%s", g_sc.hSeq, n, lf_q(names).c_str());
}

std::wstring scene_active_low()
{
    if (!scene_following())
        return {};
    if (!g_sc.node.empty())
    {
        std::wstring w = g_sc.node;
        for (auto &c : w)
            c = (wchar_t)std::towlower(c);
        return w;
    }
    AcquireSRWLockShared(&g_mlk);
    std::wstring al = g_scAllow;
    ReleaseSRWLockShared(&g_mlk);
    return al;
}

std::string g_scWhy;

void sc_why(const char *s)
{
    if (g_scWhy == s)
        return;
    g_scWhy = s;
    x0::logf("solo.scene_wait why=%s", s);
}

void scene_retry_clear()
{
    g_sc.retrySeq = -1;
    g_sc.retryTries = 0;
    g_sc.retryAt = 0;
    g_sc.gaveUp = false;
}

void scene_end(const char *why)
{
    if (!g_sc.node.empty())
    {
        x0::Ref aa = x0::first_of(L"CustomConsoleManagerAA");
        bool ok = false;
        if (aa)
        {
            x0::Call c(aa, L"XEndQuestNodeBySID");
            c.s(L"SID", g_sc.node);
            ok = c.run();
        }
        x0::logf("solo.scene_end ok=%d why=%s node=%s", ok ? 1 : 0, why, lf_q(w2u_solo(g_sc.node)).c_str());
        // A superseded scene can leave its dialog widget behind while the qbranch tracker
        // no longer reports the dialog (close_dlg=skip): close those residual widgets so a
        // loudspeaker/NPC line does not play over the new scene. Activity is sampled once
        // so the teardown never half-runs between two differing evaluations.
        const bool superseded = std::strcmp(why, "host_new_scene") == 0;
        const bool dlgActive = s2m_qbranch_dlg_active();
        if (!g_sc.vid && (dlgActive || superseded) && std::strcmp(why, "start_failed") != 0 && !s2m_lock_in_vendor() &&
            !s2m_travel_cine_on())
        {
            bool clrOk = aa && x0::call0(aa, L"XClearDialogQueue");
            bool triedClose = false;
            bool closeOk = false;
            if (dlgActive)
            {
                triedClose = true;
                closeOk = s2m_qbranch_close_active_dlg();
            }
            int uiViews = 0;
            bool uiCloseOk = false;
            for (const x0::Ref &w : x0::all_of(L"W_DialogueView_C", 0.2))
            {
                if (x0::call_b(w, L"IsInViewport", false))
                {
                    ++uiViews;
                    if (x0::call0(w, L"UIDialogClose"))
                        uiCloseOk = true;
                }
            }
            x0::logf("solo.scene_teardown why=%s clear_q=%d close_dlg=%s ui_close=%s views=%d dlg_after=%d", why,
                     clrOk ? 1 : 0, triedClose ? (closeOk ? "ok" : "fail") : "skip",
                     uiViews ? (uiCloseOk ? "ok" : "fail") : "none", uiViews, s2m_qbranch_dlg_active() ? 1 : 0);
        }
    }
    g_sc.node.clear();
    g_sc.at = 0;
    g_sc.sawOpen = false;
    g_sc.vid = false;
    g_sc.vidSnap.clear();
    g_sc.vidProbeAt = 0;
    g_sc.vidDiscSeq = -1;
    AcquireSRWLockExclusive(&g_mlk);
    g_scAllow.clear();
    g_scAllowQuest.clear();
    g_scQuestCut.clear();
    InterlockedExchange(&g_scCut, 0);
    ReleaseSRWLockExclusive(&g_mlk);
    InterlockedExchange(&g_scActive, 0);
    InterlockedExchange(&g_scHostOpen, 0);
    InterlockedExchange(&g_scVidHold, 0);
}

void scene_tick()
{
    const bool on = x0::coop() && SOLO_FI("qscene", 1) == 1 && g.muteOk;
    const bool host = on && x0::is_host();
    InterlockedExchange(&g_scHost, host && !g_scn.empty() ? 1 : 0);
    std::vector<std::wstring> ev;
    AcquireSRWLockExclusive(&g_mlk);
    ev.swap(g_scEv);
    ReleaseSRWLockExclusive(&g_mlk);
    double now = x0::now();
    if (host)
    {
        const bool dlgMgrOn = SOLO_FI("qscenedlgmgr", 1) == 1 && s2m_qbranch_dlg_active();
        const bool shown = !g_scn.empty() && (s2m_lock_dialog_shown() || dlgMgrOn);
        const unsigned long long view = shown ? s2m_lock_dialog_view() : 0ull;
        for (auto &e : ev)
        {
            std::string n = w2u_solo(e);
            auto it = g_scn.find(lower_w(n));
            char k = it == g_scn.end() ? 'S' : it->second.kind;
            if ((k == 'T' && SOLO_FI("qscenenpc", 1) != 1) || (k == 'V' && SOLO_FI("qscenevid", 1) != 1))
                continue;
            if (g_sc.hst.st != solo::scClosed && lower_w(n) == lower_w(g_sc.hNode) && now - g_sc.hst.at < 2.0)
                continue;
            ++g_sc.hSeq;
            g_sc.hNode = n;
            solo::scene_host_begin(g_sc.hst, now, k == 'V', g_sc.hPrev, g_sc.hst.st == solo::scOpen, g_sc.hPrevView);
            x0::logf("solo.scene_host act=open seq=%d node=%s", g_sc.hSeq, lf_q(g_sc.hNode).c_str());
        }
        g_sc.hPrev = shown;
        g_sc.hPrevView = view;
        const bool cine = SOLO_FI("qscenecine", 1) == 1 && s2m_travel_cine_on();
        solo::SceneHostCfg cfg;
        cfg.wait = SOLO_FD("qscenewait", 8);
        cfg.deb = SOLO_FD("qscenedeb", 0.7);
        cfg.cap = SOLO_FD("qscenecap", 600);
        cfg.viewChange = SOLO_FI("qsceneview", 1) == 1;
        cfg.minOpen = g_sc.hst.vid ? 2.0 : 0.0; // a video needs a startup window before a close is accepted
        const bool probe = g_sc.hst.vid && g_sc.hst.st != solo::scClosed;
        const bool dbg = probe && x0::log_enabled(x0::LogLevel::Debug);
        std::string vidSnap;
        int vidCnt = 0;
        const bool vOn = probe && video_widget_live(dbg ? &vidSnap : nullptr, dbg ? &vidCnt : nullptr);
        if (dbg)
            video_probe_log(now, vOn, vidSnap, vidCnt);
        const solo::SceneHostEv he =
            solo::scene_host_step(g_sc.hst, solo::SceneHostTick{now, shown, view, cine, vOn}, cfg);
        if (he == solo::SceneHostEv::timeout)
        {
            nola::diag::note("B4|host|" + std::to_string(g_sc.hSeq), "wait-expired", now, [&] {
                char b[160];
                std::snprintf(b, sizeof b, "solo.scene_timeout role=host seq=%d node=%s wait_s=%.1f", g_sc.hSeq,
                              lf_q(g_sc.hNode).c_str(), now - g_sc.hst.at);
                return std::string(b);
            });
        }
        InterlockedExchange(&g_scHostOpen, g_sc.hst.st == solo::scOpen ? 1 : 0);
        if (g_sc.hst.st != g_sc.logSt)
        {
            x0::logf("solo.scene_state role=host seq=%d node=%s from=%d to=%d shown=%d open=%d cine=%d vid_on=%d "
                     "ever=%d elapsed_s=%.1f",
                     g_sc.hSeq, lf_q(g_sc.hNode).c_str(), g_sc.logSt, g_sc.hst.st, shown ? 1 : 0,
                     g_sc.hst.st == solo::scOpen ? 1 : 0, cine ? 1 : 0, vOn ? 1 : 0, g_sc.hst.vidEverSeen ? 1 : 0,
                     now - g_sc.hst.at);
            g_sc.logSt = g_sc.hst.st;
        }
        return;
    }
    const bool fresh = SOLO_FI("qscenefresh", 1) == 1;
    if (!on || !x0::is_client())
    {
        if (!g_sc.node.empty())
            scene_end("not_coop_client");
        InterlockedExchange(&g_scHostOpen, 0);
        scene_retry_clear();
        g_sc.seen = false;
        g_sc.t0 = 0;
        if (x0::coop() && x0::is_client())
            sc_why(SOLO_FI("qscene", 1) != 1 ? "qscene_off" : "mute_not_ready");
        return;
    }
    if (g_sc.t0 <= 0)
        g_sc.t0 = now;
    std::string t;
    if (!x0::rpart("QS", t) || t.empty())
    {
        if (!g_sc.node.empty())
            scene_end("host_no_scene");
        InterlockedExchange(&g_scHostOpen, 0);
        scene_retry_clear();
        if (x0::peer().state != x0::Peer::up)
            g_sc.t0 = now;
        else if (fresh && now - g_sc.t0 >= 3)
        {
            g_sc.seen = true;
            g_sc.cEp = 0;
            g_sc.cSeq = 0;
        }
        else
            g_sc.seen = false;
        sc_why("qs_empty");
        return;
    }
    long long ep = 0;
    int seq = 0, open = 0, alive = -1;
    char nd[160] = {};
    if (sscanf_s(t.c_str(), "%lld,%d,%159[^,],%d,%d", &ep, &seq, nd, (unsigned)sizeof(nd), &open, &alive) < 4)
    {
        sc_why("qs_malformed");
        return;
    }
    InterlockedExchange(&g_scHostOpen, open ? 1 : 0);
    if (ep != g_sc.rxEp || seq != g_sc.rxSeq || open != g_sc.rxOpen || alive != g_sc.rxAlive)
    {
        g_sc.rxEp = ep;
        g_sc.rxSeq = seq;
        g_sc.rxOpen = open;
        g_sc.rxAlive = alive;
        x0::logf("solo.scene_rx seq=%d node=%s open=%d alive=%d ep=%lld prev_seq=%d", seq, lf_q(nd).c_str(), open,
                 alive, ep, g_sc.cSeq);
    }
    if (!g_sc.seen)
    {
        scene_retry_clear();
        g_sc.seen = true;
        g_sc.cEp = ep;
        g_sc.cSeq = (open || alive == 1) ? 0 : seq;
        if (!open && alive != 1)
            x0::logf("solo.scene_skip why=closed_on_join seq=%d", seq);
    }
    else if (ep != g_sc.cEp)
    {
        scene_retry_clear();
        const bool wasEmpty = fresh && g_sc.cEp == 0;
        g_sc.cEp = ep;
        g_sc.cSeq = wasEmpty ? 0 : ((open || alive == 1) ? 0 : seq);
        if (wasEmpty)
            x0::logf("solo.scene_first seq=%d", seq);
    }
    if (seq != g_sc.cSeq)
    {
        if (seq == g_sc.retrySeq)
        {
            auto rk = g_scn.find(lower_w(std::string(nd)));
            const bool rvid = rk != g_scn.end() && rk->second.kind == 'V';
            if (!rvid && !open && alive != 1)
            {
                g_sc.cSeq = seq;
                g_sc.retrySeq = -1;
                g_sc.retryAt = 0;
                g_sc.gaveUp = true;
                x0::logf("solo.scene_retry act=cancel why=host_closed seq=%d open=%d alive=%d", seq, open, alive);
                return;
            }
            if (now < g_sc.retryAt)
                return;
        }
        if (seq != g_sc.retrySeq)
        {
            g_sc.retryTries = 0;
            g_sc.retryAt = 0;
            g_sc.gaveUp = false;
        }
        if (!g_sc.node.empty())
            scene_end("host_new_scene");
        g_sc.cSeq = seq;
        std::string a(nd);
        std::wstring w(a.begin(), a.end());
        auto kr = g_scn.find(lower_w(a));
        bool isVid = kr != g_scn.end() && kr->second.kind == 'V';
        const bool allowed = kr != g_scn.end() && (kr->second.kind != 'T' || SOLO_FI("qscenenpc", 1) == 1) &&
                             (!isVid || SOLO_FI("qscenevid", 1) == 1);
        if (!allowed)
        {
            x0::logf("solo.scene_skip why=%s seq=%d node=%s",
                     kr == g_scn.end()        ? "not_listed"
                     : kr->second.kind == 'T' ? "qscenenpc_off"
                                              : "qscenevid_off",
                     seq, lf_q(nd).c_str());
            g_sc.node.clear();
            g_sc.vid = false;
            g_sc.cSeq = seq;
            g_sc.retrySeq = -1;
            g_sc.gaveUp = true;
            return;
        }
        std::wstring lw = lower_w(a);
        std::wstring qpfx, qcut;
        size_t u1 = lw.find(L'_');
        if (u1 != std::wstring::npos)
        {
            size_t u2 = lw.find(L'_', u1 + 1);
            qpfx = (u2 != std::wstring::npos) ? lw.substr(0, u2 + 1) : lw.substr(0, u1 + 1);
        }
        // The cutscene sub-quest owning this scene is a muted quest whose full name is a
        // token prefix of the node. The chapter prefix above is too broad to tell a
        // cutscene quest from its siblings, and helper nodes such as `_cutscene_start`
        // are not scene-listed, so they need this narrower prefix to stay unmuted.
        for (const auto &kv : g_mq)
        {
            const std::wstring &q = kv.first;
            if (q.size() >= lw.size() || q.size() <= qcut.size())
                continue;
            if (lw.compare(0, q.size(), q) != 0 || lw[q.size()] != L'_' || !solo::is_cutscene_quest(q))
                continue;
            qcut = q;
        }
        AcquireSRWLockExclusive(&g_mlk);
        g_scAllow = lw;
        g_scAllowQuest = qpfx;
        g_scQuestCut = qcut;
        InterlockedExchange(&g_scCut, qcut.empty() ? 0 : 1);
        ReleaseSRWLockExclusive(&g_mlk);
        g_sc.node = w;
        g_sc.at = now;
        g_sc.sawOpen = false;
        g_sc.vid = isVid;
        InterlockedExchange(&g_scVidHold, 0);
        InterlockedExchange(&g_scActive, 1);
        x0::Ref aa = x0::first_of(L"CustomConsoleManagerAA");
        bool ok = false;
        if (aa)
        {
            x0::Call c(aa, L"XStartQuestNodeBySID");
            c.s(L"SID", w);
            ok = c.run();
        }
        x0::logf("solo.scene_start ok=%d seq=%d node=%s", ok ? 1 : 0, seq, lf_q(nd).c_str());
        if (!ok)
        {
            const int maxTries = (int)std::max(1.0, SOLO_FD("qscenetries", 3));
            const double gap = std::max(0.5, SOLO_FD("qsceneretry", 2.0));
            g_sc.retryTries += 1;
            g_sc.retrySeq = seq;
            if (g_sc.retryTries >= maxTries)
            {
                g_sc.cSeq = seq;
                g_sc.retrySeq = -1;
                g_sc.gaveUp = true;
                x0::logf(x0::LogLevel::Warn, "solo.scene_giveup seq=%d node=%s tries=%d", seq, lf_q(nd).c_str(),
                         g_sc.retryTries);
                nola::diag::note("B3|client|" + std::to_string(seq), "give-up", now, [&] {
                    return "solo.scene_giveup seq=" + std::to_string(seq) + " node=" + lf_q(nd) +
                           " tries=" + std::to_string(g_sc.retryTries);
                });
            }
            else
            {
                g_sc.cSeq = -1;
                g_sc.retryAt = now + gap;
                x0::logf("solo.scene_retry act=schedule seq=%d node=%s wait_s=%.1f next_try=%d max=%d", seq,
                         lf_q(nd).c_str(), gap, g_sc.retryTries + 1, maxTries);
                nola::diag::note("B3|client|" + std::to_string(seq), "retry", now, [&] {
                    char b[160];
                    std::snprintf(b, sizeof b, "solo.scene_retry act=schedule seq=%d node=%s wait_s=%.1f", seq,
                                  lf_q(nd).c_str(), gap);
                    return std::string(b);
                });
            }
            scene_end("start_failed");
        }
        else
        {
            g_sc.retrySeq = -1;
            g_sc.retryTries = 0;
            g_sc.retryAt = 0;
            g_sc.gaveUp = false;
            // XStartQuestNodeBySID dispatches asynchronously: XStartQuestNodeBySID returns
            // before the video's own StartQuestNode reaches sn_detour. A video therefore
            // keeps the take armed so the playvideo node is not muted a tick later; the
            // host alive flag ends it. Dialogs mirror the host open flag as before.
            const solo::SceneApplyPlan plan = solo::scene_apply_plan(g_sc.vid, true, open != 0);
            if (plan.take)
                InterlockedExchange(&g_scActive, 1);
            InterlockedExchange(&g_scHostOpen, plan.hostOpen ? 1 : 0);
        }
        return;
    }
    if (g_sc.node.empty())
    {
        if (!g_sc.gaveUp)
        {
            g_sc.gaveUp = true;
            x0::logf("solo.scene_idle why=empty_node seq=%d", seq);
            nola::diag::note("B3|client|" + std::to_string(seq), "stuck-empty-node", now,
                             [&] { return "solo.scene_idle why=stuck_empty_node seq=" + std::to_string(seq); });
        }
        return;
    }
    if (g_sc.vid)
    {
        if (alive == 1 || open)
            g_sc.sawOpen = true;
        // Skipping out of the Bink video locally ends this client's own playback, but the
        // host is still in the cutscene. Keep the remote-cinematic hold armed until the
        // host closes the scene so the local skip cannot release it early.
        if (alive == 1 || open)
            InterlockedExchange(&g_scVidHold, 1);
        else if (alive == 0)
            InterlockedExchange(&g_scVidHold, 0);
        if (solo::scene_video_dead(g_sc.sawOpen, alive, now, g_sc.at, 3.0))
            scene_end(g_sc.sawOpen ? "host_closed_video" : "host_ended_no_video");
        else if (now - g_sc.at > SOLO_FD("qscenemax", 180))
            scene_end("timeout");
        return;
    }
    InterlockedExchange(&g_scVidHold, 0);
    if (open)
        g_sc.sawOpen = true;
    if (alive >= 0 && SOLO_FI("qscenecine", 1) == 1)
    {
        if (!alive)
            scene_end(g_sc.sawOpen ? "host_closed_scene" : "host_ended_no_dialog");
        return;
    }
    if (g_sc.sawOpen && !open)
        scene_end("host_closed_dialog");
    else if (!g_sc.sawOpen && now - g_sc.at > SOLO_FD("qscenewait", 8))
    {
        nola::diag::note("B4|client|" + std::to_string(g_sc.cSeq), "wait-expired", now, [&] {
            char b[160];
            std::snprintf(b, sizeof b, "solo.scene_timeout role=client seq=%d wait_s=%.1f", g_sc.cSeq, now - g_sc.at);
            return std::string(b);
        });
        scene_end("host_no_dialog");
    }
    else if (now - g_sc.at > SOLO_FD("qscenemax", 180))
        scene_end("timeout");
}

std::string scene_out()
{
    if (!g_scHost || g_sc.hSeq <= 0)
        return {};
    char b[256];
    std::snprintf(b, sizeof b, "%lld,%d,%s,%d,%d", g_sc.epoch, g_sc.hSeq, g_sc.hNode.c_str(), g_scHostOpen ? 1 : 0,
                  g_sc.hst.st != 0 ? 1 : 0);
    static std::string last;
    if (last != b)
    {
        last = b;
        x0::logf("solo.scene_tx seq=%d node=%s open=%d alive=%d ep=%lld", g_sc.hSeq, lf_q(g_sc.hNode).c_str(),
                 g_scHostOpen ? 1 : 0, g_sc.hst.st != 0 ? 1 : 0, g_sc.epoch);
    }
    return b;
}

void tick()
{
    X0_ASSERT_GAME_THREAD();
    if (!g.tried)
        install();
    scene_tick();
    if (g_snSeen > 0 && !g_snLogged)
    {
        g_snLogged = true;
        x0::log("solo.hook act=first_start_quest_node rva=0x500f70");
    }
    bool co = x0::coop();
    LONG pol = polStock;
    if (co && SOLO_FI("rolesave", 1) == 1)
        pol = x0::is_host() ? polHost : polClient;
    LONG mute = (co && x0::is_client() && SOLO_FI("rolemute", 1) == 1 && g.muteOk) ? 1 : 0;
    LONG muteQ = SOLO_FI("qmuteq", 1) == 1 ? 1 : 0;
    InterlockedExchange(&g_pol, pol);
    InterlockedExchange(&g_mute, mute);
    InterlockedExchange(&g_muteQ, muteQ);
    if (muteQ != g.muteQ)
    {
        if (g.muteQ >= 0 || !muteQ)
            x0::logf("solo.qmuteq on=%d", (int)muteQ);
        g.muteQ = muteQ;
    }
    sweep_tick();
    if (g.saveOk)
        mask_apply(global(kSlmGlobal), false);
    if (g_hIv.det)
        iv_apply(global(kAsmGlobal));
    if (pol != g.pol || mute != g.mute)
    {
        const char *pn = pol == polHost ? "coop_host" : pol == polClient ? "coop_client" : "solo";
        AcquireSRWLockShared(&g_mk);
        uint32_t st = g_stock, wr = g_written;
        float ivs = g_ivStock, ivw = g_ivWritten;
        ReleaseSRWLockShared(&g_mk);
        x0::logf("solo.policy act=%s mode=%s mask=0x%x stock_mask=0x%x iv_s=%.0f stock_iv_s=%.0f mute=%d",
                 g.pol < 0 ? "init" : "change", pn, wr, st, ivw, ivs, mute ? 1 : 0);
        if (g.pol == polClient && pol != polClient)
            x0::log("solo.policy act=manual_save_restored autosave_on_next_load=1");
        g.pol = pol;
        g.mute = mute;
    }
    std::vector<MLog> ml;
    AcquireSRWLockExclusive(&g_mlk);
    ml.swap(g_mlog);
    ReleaseSRWLockExclusive(&g_mlk);
    double now = x0::now();
    auto narrow = [](const std::wstring &s) {
        std::string a;
        for (wchar_t c : s)
            a += (c > 0 && c < 0x80) ? (char)c : '?';
        return a;
    };
    for (auto &m : ml)
    {
        auto &r = g.rate[m.sid];
        if (now - r.at < 30)
        {
            ++r.held;
            continue;
        }
        int held = r.held;
        r.at = now;
        r.held = 0;
        const std::string &why = m.why < g_why.size() ? g_why[m.why] : std::string("-");
        x0::log("solo.mute sid=" + lf_q(narrow(m.sid)) +
                " quest=" + (m.quest.empty() ? std::string("unknown") : lf_q(narrow(m.quest))) +
                " by=" + (m.byQuest ? "quest" : "node") + " why=" + lf_q(why) +
                (held > 0 ? " suppressed=" + std::to_string(held) : std::string()));
    }
    LONG lost = InterlockedExchange(&g_mlogLost, 0);
    if (lost > 0)
        x0::logf(x0::LogLevel::Warn, "solo.mute_drop count=%d why=queue_full", (int)lost);
    LONG mn = g_muteN;
    if (mn != g.muteSeen && now >= g.sumAt)
    {
        g.sumAt = now + 30;
        g.muteSeen = mn;
        x0::logf("solo.stat30 muted=%d passed=%d cansave=%d cansave_deny=%d", (int)mn, (int)g_passN, (int)g_csN,
                 (int)g_csNo);
    }
}

void solo_init()
{
    x0::every(x0::Mod::session, "solo", x0::Rate::t100, [] { tick(); });
    x0::own_tag(x0::Mod::session, "QS", [] { return scene_out(); });
}
::x0::ModReg g_solo_reg(::x0::Mod::session, "solo", &solo_init);
} // namespace

extern "C" bool s2m_solo_quest_muted(const char *quest)
{
    if (!quest || !g_mute || !g_muteQ)
        return false;
    return g_mq.count(lower_w(quest)) > 0;
}

extern "C" bool s2m_solo_quest_hostonly(const char *quest)
{
    if (!quest)
        return false;
    return g_mq.count(lower_w(quest)) > 0;
}

extern "C" bool s2m_solo_scene_take()
{
    return g_scActive != 0;
}

extern "C" bool s2m_solo_scene_video_hold()
{
    return g_scVidHold != 0;
}

extern "C" bool s2m_solo_host_scene_open()
{
    return g_scHostOpen != 0;
}

double s2m_solo_scene_start_at()
{
    return (!g_sc.node.empty() && !g_sc.vid) ? g_sc.at : 0.0;
}

std::string s2m_solo_scene_node()
{
    if (g_sc.node.empty() || g_sc.vid)
        return {};
    std::string out;
    out.reserve(g_sc.node.size());
    for (wchar_t c : g_sc.node)
        out += (c > 0 && c < 0x80) ? static_cast<char>(c) : '?';
    return out;
}

extern "C" bool s2m_solo_join_pass(int on, int *asked, int *allowed, unsigned *mask)
{
    if (!g.saveOk)
        return false;
    if (on)
    {
        g_passCount = solo::PassCount{};
        InterlockedExchange(&g_joinPass, 1);
    }
    else
        InterlockedExchange(&g_joinPass, 0);
    uint64_t slm = global(kSlmGlobal);
    mask_apply(slm, false);
    uint32_t m = 0;
    if (slm)
        rd_seh(reinterpret_cast<void *>(slm + kMaskOff), &m, 4);
    if (asked)
        *asked = g_passCount.asked;
    if (allowed)
        *allowed = g_passCount.allowed;
    if (mask)
        *mask = m;
    return true;
}

extern "C" void s2m_solo_allow_radio(const char *sid)
{
    if (!sid || !*sid)
        return;
    std::wstring low = lower_w(sid);
    if (low.empty())
        return;
    const double now = x0::now();
    const double exp = now + 5.0;
    AcquireSRWLockExclusive(&g_mlk);
    g_radioAllow.erase(std::remove_if(g_radioAllow.begin(), g_radioAllow.end(),
                                      [now, &low](const RadioAllow &ra) { return ra.until <= now || ra.sid == low; }),
                       g_radioAllow.end());
    while (g_radioAllow.size() >= 8)
        g_radioAllow.erase(g_radioAllow.begin());
    g_radioAllow.push_back(RadioAllow{std::move(low), exp});
    InterlockedExchange(&g_radioAllowAny, 1);
    ReleaseSRWLockExclusive(&g_mlk);
}
