#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>

#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <polyhook2/Detour/x64Detour.hpp>
#include "s2x_hot.h"

#include "s2m_qbranch.h"
#include "s2m_lock.h"
#include "s2m_quest.h"
#include "s2n_equip_raw.h"
#include "s2x.h"
#include "nola_seh.h"

#pragma intrinsic(_ReturnAddress)

namespace
{
uint8_t *exe()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

const uint32_t kEnd = 0x7a8b56;
const uint32_t kPin = 0x7aa720;
const uint32_t kAns = 0x2ef4ad6;
const uint32_t kShow = 0x2f98a44;
const uint32_t kMake = 0x235663c;
const uint32_t kSm = 0xa2c8610;
const uint32_t kHash = 0x9ecfdc0;
const uint32_t kCallFin = 0x7a9520;
const uint32_t kCallDlg1 = 0x106184a;
const uint32_t kCallDlg2 = 0x1061e53;
const uint32_t kDlgCur = 0x350;
const uint32_t kWSid = 0x300;
const uint32_t kCloseDlg = 0x6b1e7c8;
const uint32_t kCanSkipDlg = 0x9b5f0a;
const uint32_t kCanSkipPhrase = 0xee5692;
const uint32_t kSkipPhrase = 0x30c9e58;

using EndFn = void (*)(uint64_t, uint32_t *, uint32_t *);
using PinFn = void (*)(uint64_t, uint32_t *, uint32_t *, uint32_t *);
using AnsFn = void (*)(uint64_t, uint32_t *);
using ShowFn = void (*)(uint64_t, uint64_t, int *, uint64_t);
using MakeFn = uint32_t (*)(void *, void *, char, uint32_t);
using HashFn = uint32_t (*)(const void *, uint64_t, uint32_t);
using RelFn = void (*)(void *, uint32_t);
using CloseDlgFn = void(__fastcall *)(uint64_t);
using CanSkipFn = bool(__fastcall *)(uint64_t);
using SkipPhraseFn = void(__fastcall *)(uint64_t);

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
        x0::logf(x0::LogLevel::Warn, "qbranch.hook ok=0 why=bad_bytes name=%s rva=0x%x", h.name, h.rva);
        return false;
    }
    h.det = new x0::hot::Detour((uint64_t)p, h.fn, h.tramp);
    if (!h.det->hook())
    {
        delete h.det;
        h.det = nullptr;
        *h.tramp = 0;
        x0::logf(x0::LogLevel::Error, "qbranch.hook ok=0 why=detour_failed name=%s rva=0x%x", h.name, h.rva);
        return false;
    }
    return true;
}

bool calls(uint32_t at, uint32_t to)
{
    uint8_t b[5] = {};
    if (!rd_seh(exe() + at, b, 5) || b[0] != 0xe8)
        return false;
    int32_t rel = 0;
    std::memcpy(&rel, b + 1, 4);
    return at + 5 + rel == to;
}

uint64_t glob(uintptr_t rva)
{
    uint64_t v = 0;
    rd_seh(exe() + rva, &v, 8);
    return v;
}

bool sid_str(uint32_t h, std::string &out)
{
    uint8_t *b = exe();
    if (!b)
        return false;
    wchar_t buf[257];
    int n = s2n::equip_raw::sid_read_wide_seh(reinterpret_cast<uintptr_t>(b + s2n::off::kGlobStrTab),
                                              static_cast<int32_t>(h), buf, 257, false);
    if (n <= 0)
        return false;
    out.clear();
    out.reserve(static_cast<size_t>(n));
    for (int k = 0; k < n; ++k)
    {
        if (buf[k] > 0x7e)
            return false;
        out += static_cast<char>(buf[k]);
    }
    return !out.empty();
}

void release(uint32_t *h)
{
    if (!h)
        return;
    if (*h)
        reinterpret_cast<RelFn>(exe() + s2n::off::kFnSidRelease)(exe() + s2n::off::kGlobStrTab, *h);
    *h = 0;
}

uint32_t make(const std::string &s)
{
    if (s.empty() || s.size() > 256)
        return 0;
    uint64_t hf = 0;
    if (!rd_seh(exe() + kHash, &hf, 8) || !hf)
        return 0;
    std::wstring w(s.begin(), s.end());
    struct
    {
        const wchar_t *p;
        int n;
    } sv{w.c_str(), (int)w.size()};
    uint32_t hs = reinterpret_cast<HashFn>(hf)(w.c_str(), w.size() * 2, 0);
    return reinterpret_cast<MakeFn>(exe() + kMake)(exe() + s2n::off::kGlobStrTab, &sv, 0, hs);
}

std::string lc(std::string s)
{
    for (auto &c : s)
        c = (char)std::tolower((unsigned char)c);
    return s;
}

uint64_t cur_dlg()
{
    uint64_t m = glob(s2n::off::kGlobDialogMgr), d = 0;
    if (m)
        rd_seh(reinterpret_cast<void *>(m + kDlgCur), &d, 8);
    return d;
}

bool code_ok_seh(uint32_t rva, uint8_t &b0)
{
    b0 = 0;
    if (!rd_seh(exe() + rva, &b0, 1))
        return false;
    return b0 != 0xC3 && b0 != 0xCC && b0 != 0x00 && b0 != 0xFF;
}

bool close_dlg_seh(uint64_t m)
{
    __try
    {
        reinterpret_cast<CloseDlgFn>(exe() + kCloseDlg)(m);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

int skip_phrase_seh(uint64_t m)
{
    __try
    {
        if (!reinterpret_cast<CanSkipFn>(exe() + kCanSkipDlg)(m))
            return 1;
        if (!reinterpret_cast<CanSkipFn>(exe() + kCanSkipPhrase)(m))
            return 2;
        reinterpret_cast<SkipPhraseFn>(exe() + kSkipPhrase)(m);
        return 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}

struct Shown
{
    uint64_t w = 0, owner = 0, dlg = 0;
    uint32_t h = 0;
    std::string s;
    double t = 0;
};

struct SimPick
{
    uint64_t seq = 0;
    uint32_t h = 0;
    uint32_t expectedH = 0;
    uint64_t dlg = 0;
    uint64_t w = 0;
    uint64_t owner = 0;
    std::string phrase;
    bool active = false;
    bool committed = false;
};

uint64_t g_endTr = 0, g_pinTr = 0, g_ansTr = 0, g_showTr = 0;
std::map<std::string, Shown> g_shown;
SimPick g_sim;
uint64_t g_simSeq = 0;
bool g_simInConfirm = false;
bool g_shuttingDown = false;
bool g_shutReg = false;
uint32_t g_forceH = 0;
bool g_ended = false, g_ready = false, g_tried = false;

void erase_dlg_shown(uint64_t d)
{
    if (!d)
        return;
    for (auto it = g_shown.begin(); it != g_shown.end();)
        it = (it->second.dlg == d) ? g_shown.erase(it) : std::next(it);
}

void sim_clear()
{
    if (g_sim.h)
    {
        uint32_t h = g_sim.h;
        g_sim.h = 0;
        release(&h);
    }
    g_sim.expectedH = 0;
    g_sim.dlg = 0;
    g_sim.w = 0;
    g_sim.owner = 0;
    g_sim.phrase.clear();
    g_sim.active = false;
    g_sim.committed = false;
}

bool find_slot_index(const x0::Ref &ownerRef, uint64_t wAddr, int &outIdx, int &outCount)
{
    outIdx = -1;
    outCount = 0;
    if (!ownerRef || wAddr < 0x10000)
        return false;
    x0::Ref ac;
    if (!x0::prop<x0::Ref>(ownerRef, "AnswerContainer", ac) || !ac)
        return false;
    x0::Call nCall(ac, L"GetChildrenCount");
    if (!nCall.ok() || !nCall.run())
        return false;
    const int n = static_cast<int>(nCall.ri());
    outCount = n;
    for (int j = 0; j < n && j < 32; ++j)
    {
        x0::Call c(ac, L"GetChildAt");
        c.i(L"Index", j);
        if (!c.ok() || !c.run())
            break;
        if (c.ro().address() == wAddr)
        {
            outIdx = j;
            return true;
        }
    }
    return false;
}

bool select_slot(const x0::Ref &ownerRef, uint64_t wAddr)
{
    int idx = -1, count = 0;
    if (!find_slot_index(ownerRef, wAddr, idx, count) || idx < 0)
        return false;
    static constexpr const wchar_t *kIdxParams[] = {L"Index", L"InIndex", L"FolderIndex", L"SelectIndex",
                                                    L"AnswerIndex"};
    for (const wchar_t *pn : kIdxParams)
    {
        x0::Call cs(ownerRef, L"ChangeSelectFolder");
        cs.i(pn, idx);
        if (cs.ok() && cs.run())
            return true;
    }
    for (int k = 0; k < count; ++k)
        if (!x0::call0(ownerRef, L"UIDialogAnswerUp"))
            return false;
    for (int k = 0; k < idx; ++k)
        if (!x0::call0(ownerRef, L"UIDialogAnswerDown"))
            return false;
    return true;
}

bool live()
{
    return x0::on_game_thread() && s2m_quest::qb_on();
}

void swap_pin(uint32_t *p, const std::string &sub)
{
    uint32_t h = sub.empty() ? 0 : make(sub);
    if (!sub.empty() && !h)
        return;
    release(p);
    *p = h;
}

thread_local int t_endDepth = 0;
int g_endCut = 0;

bool depth_cut(int d)
{
    if (d < 64)
        return false;
    x0::Val v = x0::flag("qdepthguard");
    return v.k == x0::Val::nil || v.num() != 0;
}

struct DepthGuard
{
    int &d;
    explicit DepthGuard(int &x) : d(x)
    {
        ++d;
    }
    ~DepthGuard()
    {
        --d;
    }
};

void end_detour(uint64_t sm, uint32_t *n, uint32_t *p)
{
    if (depth_cut(t_endDepth))
    {
        if (++g_endCut <= 5)
            x0::log(x0::LogLevel::Warn, "qbranch.depth_cut act=end_quest_node depth=64");
        release(n);
        release(p);
        return;
    }
    DepthGuard dg(t_endDepth);
    int r = 0;
    std::string node, pin, sub;
    if (n && p && live() && sid_str(*n, node))
    {
        if (*p)
            sid_str(*p, pin);
        r = s2m_quest::qb_fire(node, pin, true, sub);
    }
    if (r == 2)
    {
        release(n);
        release(p);
        return;
    }
    if (r == 1)
        swap_pin(p, sub);
    reinterpret_cast<EndFn>(g_endTr)(sm, n, p);
}

thread_local int t_pinDepth = 0;
int g_pinCut = 0;

void pin_detour(uint64_t sm, uint32_t *q, uint32_t *n, uint32_t *p)
{
    if (depth_cut(t_pinDepth))
    {
        if (++g_pinCut <= 5)
            x0::log(x0::LogLevel::Warn, "qbranch.depth_cut act=fire_quest_node_pin depth=64");
        release(q);
        release(n);
        release(p);
        return;
    }
    DepthGuard dg(t_pinDepth);
    uint32_t ra = (uint32_t)(reinterpret_cast<uint8_t *>(_ReturnAddress()) - exe());
    if (ra == kCallFin + 5)
    {
        if (g_forceH && n && *n == g_forceH)
            g_ended = true;
    }
    else if ((ra == kCallDlg1 + 5 || ra == kCallDlg2 + 5) && q && n && p)
    {
        int r = 0;
        std::string node, pin, sub;
        if (live() && sid_str(*n, node))
        {
            if (*p)
                sid_str(*p, pin);
            r = s2m_quest::qb_fire(node, pin, false, sub);
        }
        if (r == 2)
        {
            release(q);
            release(n);
            release(p);
            return;
        }
        if (r == 1)
            swap_pin(p, sub);
    }
    reinterpret_cast<PinFn>(g_pinTr)(sm, q, n, p);
}

void ans_detour(uint64_t mgr, uint32_t *h)
{
    if (g_simInConfirm)
    {
        const uint32_t expH = g_sim.expectedH ? g_sim.expectedH : g_sim.h;
        if (!h || *h != expH)
        {
            x0::logf(x0::LogLevel::Warn, "qbranch.sim_pick mismatch expected=0x%08x got=0x%08x", expH, h ? *h : 0u);
            if (h)
                release(h);
            return;
        }
        g_sim.committed = true;
        erase_dlg_shown(cur_dlg());
        reinterpret_cast<AnsFn>(g_ansTr)(mgr, h);
        return;
    }
    std::string ph;
    const bool hasPh = h && *h && x0::on_game_thread() && !g_shuttingDown && sid_str(*h, ph);
    if (hasPh && live() && !s2m_quest::qb_answer(ph))
    {
        release(h);
        return;
    }
    if (hasPh && x0::coop())
        s2m_lock::dlg_answer(ph);
    uint64_t d = cur_dlg();
    if (g_sim.active && (!d || g_sim.dlg == d))
        sim_clear();
    erase_dlg_shown(d);
    reinterpret_cast<AnsFn>(g_ansTr)(mgr, h);
}

// Answer phrases that belong to a quest-graph dialogue (the `A` rows of s2u_qbranch.tsv). Trader menus and ambient
// talk offer answers too, but never these, so one shown means the conversation is a quest one.
std::set<std::string> g_questAns;
bool g_questAnsLoaded = false;
std::atomic<double> g_questAnsAt{-1e9};

bool quest_answer_phrase(const std::string &ph)
{
    if (!g_questAnsLoaded)
    {
        g_questAnsLoaded = true;
        std::string text;
        if (x0::data("s2u_qbranch.tsv", text))
        {
            size_t i = 0;
            while (i < text.size())
            {
                size_t e = text.find('\n', i);
                if (e == std::string::npos)
                    e = text.size();
                if (e - i > 2 && text[i] == 'A' && text[i + 1] == '\t')
                {
                    size_t b = i + 2, t = text.find('\t', b);
                    if (t != std::string::npos && t < e && t > b)
                        g_questAns.insert(lc(text.substr(b, t - b)));
                }
                i = e + 1;
            }
        }
        x0::logf(x0::LogLevel::Info, "qbranch.quest_answers n=%d", (int)g_questAns.size());
    }
    return g_questAns.count(lc(ph)) != 0;
}

void show_detour(uint64_t w, uint64_t owner, int *e, uint64_t st)
{
    reinterpret_cast<ShowFn>(g_showTr)(w, owner, e, st);
    uint32_t h = 0;
    std::string ph;
    if (!e || !x0::on_game_thread() || g_shuttingDown || (!x0::coop() && !s2m_quest::qb_on()) || !rd_seh(e, &h, 4) ||
        !sid_str(h, ph))
        return;
    double t = x0::now();
    if (g_shown.size() > 64)
        for (auto it = g_shown.begin(); it != g_shown.end();)
            it = t - it->second.t > 600 ? g_shown.erase(it) : std::next(it);
    uint64_t ownerAddr = 0;
    if (owner >= 0x10000)
    {
        x0::Ref ownerRef = x0::Ref::addr(owner);
        if (ownerRef && x0::is_a(ownerRef, L"DialogSelectAnswer"))
            ownerAddr = owner;
    }
    Shown &s = g_shown[lc(ph)];
    s.w = w;
    s.owner = ownerAddr;
    s.h = h;
    s.s = ph;
    s.dlg = cur_dlg();
    s.t = t;
    if (s.dlg && quest_answer_phrase(ph))
        g_questAnsAt.store(t, std::memory_order_relaxed);
    if (live())
        s2m_quest::qb_on_show(ph);
}

Hook g_hEnd{"EndQuestNode",
            kEnd,
            {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83,
             0xec, 0x40, 0x4c, 0x89, 0xc6, 0x48, 0x89, 0xd7, 0x48, 0x89, 0xcb, 0x48},
            &g_endTr,
            (uint64_t)&end_detour};
Hook g_hPin{"FireQuestNodePin",
            kPin,
            {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
             0x48, 0x83, 0xec, 0x68, 0x4c, 0x89, 0x4c, 0x24, 0x38, 0x4c, 0x89, 0xc7},
            &g_pinTr,
            (uint64_t)&pin_detour};
Hook g_hAns{"DialogAnswerCommit",
            kAns,
            {0x56, 0x57, 0x48, 0x83, 0xec, 0x38, 0x48, 0x89, 0xd6, 0x48, 0x8b, 0x05,
             0xda, 0x4f, 0xf9, 0x06, 0x48, 0x31, 0xe0, 0x48, 0x89, 0x44, 0x24, 0x30},
            &g_ansTr,
            (uint64_t)&ans_detour};
Hook g_hShow{"DialogAnswerShow",
             kShow,
             {0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0x4c, 0x89,
              0x81, 0x68, 0x03, 0x00, 0x00, 0x4c, 0x89, 0x89, 0x70, 0x03, 0x00, 0x00},
             &g_showTr,
             (uint64_t)&show_detour};

const uint8_t kMakePro[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                            0x48, 0x81, 0xec, 0xd8, 0x00, 0x00, 0x00, 0x44, 0x89, 0xcd, 0x49, 0x89};
const uint8_t kRelPro[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                           0x55, 0x53, 0x48, 0x83, 0xec, 0x48, 0x85, 0xd2, 0x7e, 0x50};

bool trig_code_ok();
void trig_install();

void install()
{
    g_tried = true;
    g_shuttingDown = false;
    if (!g_shutReg)
    {
        g_shutReg = true;
        x0::hot::on_shutdown([] {
            g_shuttingDown = true;
            sim_clear();
            g_shown.clear();
        });
    }
    bool base = eq_seh(exe() + kMake, kMakePro, sizeof kMakePro) &&
                eq_seh(exe() + s2n::off::kFnSidRelease, kRelPro, sizeof kRelPro) && glob(kHash) != 0;
    bool sites = calls(kCallFin, kPin) && calls(kCallDlg1, kPin) && calls(kCallDlg2, kPin);
    bool end = base && sites && hook(g_hEnd);
    bool pin = end && hook(g_hPin);
    bool ans = base && hook(g_hAns);
    bool show = ans && hook(g_hShow);
    g_ready = end && pin;
    trig_install();
    x0::logf((end && pin && ans && show) ? x0::LogLevel::Info : x0::LogLevel::Warn,
             "qbranch.init ok=%d end=%d pin=%d ans=%d show=%d base=%d sites=%d", (end && pin && ans && show) ? 1 : 0,
             end ? 1 : 0, pin ? 1 : 0, ans ? 1 : 0, show ? 1 : 0, base ? 1 : 0, sites ? 1 : 0);
}

void init()
{
    if (!g_tried)
        install();
}

::x0::ModReg g_qbranch_reg(::x0::Mod::quest, "qbranch", &init);

const uint32_t kTrigMgr = 0xa2c8678;
const uint32_t kTrigFind = 0xb92b86;
const uint32_t kTrigUpd = 0x2220860;
const uint32_t kPlayerId = 0x9eda140;
const uint32_t kUpdPlayerCmp = 0x2220a2e;
const uint32_t kUpdSimpleCmp = 0x2220942;
const uint8_t kUpdPro[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54,
                           0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x78};
const uint8_t kFindPro[] = {0x56, 0x8B, 0x81, 0xB0, 0x00, 0x00, 0x00, 0x3B, 0x81, 0xDC, 0x00, 0x00, 0x00};
const uint8_t kSimpleCmp[] = {0x80, 0xBE, 0xC4, 0x00, 0x00, 0x00, 0x00};
const uint32_t kUnitTrig = 0x221fa8a;
const uint32_t kTrigRel = 0x222053a;
const uint32_t kUnitTrigOld = 0x221fb0a;
const uint32_t kUnitTrigLock = 0x221fd87;
const uint32_t kUnitTrigCall = 0x221febe;
const uint32_t kTrigRelDec = 0x22206c6;
const uint8_t kUnitTrigPro[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                0x55, 0x53, 0x48, 0x81, 0xEC, 0xE8, 0x01, 0x00, 0x00};
const uint8_t kTrigRelPro[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                               0x48, 0x81, 0xEC, 0xA0, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x05};
const uint8_t kUnitTrigOldB[] = {0xF3, 0x0F, 0x10, 0x82, 0x2C, 0x02, 0x00, 0x00};
const uint8_t kUnitTrigLockB[] = {0xFF, 0x80, 0xD0, 0x00, 0x00, 0x00};
const uint8_t kUnitTrigCallB[] = {0xE8, 0x9D, 0x09, 0x00, 0x00};
const uint8_t kTrigRelDecB[] = {0x8B, 0x83, 0xD0, 0x00, 0x00, 0x00};

using TrigFindFn = uint64_t (*)(uint64_t, const uint32_t *);
using TrigUpdFn = void (*)(uint64_t, const uint32_t *, uint64_t, uint64_t);
using TrigRelFn = void (*)(uint32_t *);

uint64_t g_trigUpdTr = 0;
thread_local bool t_inTeCall = false;
SRWLOCK g_trigHoldLk = SRWLOCK_INIT;
std::vector<std::array<uint32_t, 4>> g_trigHold;
std::atomic<bool> g_trigHoldAny{false};

int te_listed(uint64_t trig, uint32_t uid);

bool trig_unit_listed_seh(const uint32_t *guid, uint64_t trig, uint64_t unit, uint32_t gOut[4])
{
    __try
    {
        if (!guid || trig < 0x10000 || unit < 0x10000)
            return false;
        uint32_t pid = *reinterpret_cast<uint32_t *>(exe() + kPlayerId);
        uint32_t uid = *reinterpret_cast<uint32_t *>(unit + 0x10);
        if (!pid || uid != pid)
            return false;
        if (!te_listed(trig, uid))
            return false;
        gOut[0] = guid[0];
        gOut[1] = guid[1];
        gOut[2] = guid[2];
        gOut[3] = guid[3];
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool trig_hold_match(const uint32_t *guid, uint64_t trig, uint64_t unit)
{
    uint32_t g[4] = {};
    if (!trig_unit_listed_seh(guid, trig, unit, g))
        return false;
    AcquireSRWLockShared(&g_trigHoldLk);
    bool hit = false;
    for (size_t i = 0; i < g_trigHold.size(); ++i)
    {
        const auto &h = g_trigHold[i];
        if (h[0] == g[0] && h[1] == g[1] && h[2] == g[2] && h[3] == g[3])
        {
            hit = true;
            break;
        }
    }
    ReleaseSRWLockShared(&g_trigHoldLk);
    return hit;
}

void trig_upd_detour(uint64_t mgr, const uint32_t *guid, uint64_t trig, uint64_t unit)
{
    if (!t_inTeCall && g_trigHoldAny.load(std::memory_order_relaxed) && x0::is_host() && x0::fi("qcondtrig", 1) == 1 &&
        trig_hold_match(guid, trig, unit))
        return;
    reinterpret_cast<TrigUpdFn>(g_trigUpdTr)(mgr, guid, trig, unit);
}

Hook g_hTrigUpd{"TriggerUpdate",
                kTrigUpd,
                {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x78},
                &g_trigUpdTr,
                (uint64_t)&trig_upd_detour};

void trig_install()
{
    if (g_trigUpdTr || !trig_code_ok())
        return;
    if (hook(g_hTrigUpd))
        x0::log("qbranch.hook ok=1 name=TriggerUpdate rva=0x2220860");
}

bool trig_code_ok()
{
    uint8_t *b = exe();
    uint8_t c[6] = {};
    if ((!g_trigUpdTr && !eq_seh(b + kTrigUpd, kUpdPro, sizeof kUpdPro)) ||
        !eq_seh(b + kTrigFind, kFindPro, sizeof kFindPro) ||
        !eq_seh(b + kUpdSimpleCmp, kSimpleCmp, sizeof kSimpleCmp) || !rd_seh(b + kUpdPlayerCmp, c, 6) || c[0] != 0x3B ||
        c[1] != 0x05)
        return false;
    if (!eq_seh(b + kUnitTrig, kUnitTrigPro, sizeof kUnitTrigPro) ||
        !eq_seh(b + kTrigRel, kTrigRelPro, sizeof kTrigRelPro) ||
        !eq_seh(b + kUnitTrigOld, kUnitTrigOldB, sizeof kUnitTrigOldB) ||
        !eq_seh(b + kUnitTrigLock, kUnitTrigLockB, sizeof kUnitTrigLockB) ||
        !eq_seh(b + kUnitTrigCall, kUnitTrigCallB, sizeof kUnitTrigCallB) ||
        !eq_seh(b + kTrigRelDec, kTrigRelDecB, sizeof kTrigRelDecB))
        return false;
    int32_t rel = 0;
    std::memcpy(&rel, c + 2, 4);
    return kUpdPlayerCmp + 6 + rel == kPlayerId;
}

struct TeRaw
{
    uint32_t g[4] = {};
    uint64_t pawn = 0, mgr = 0, unit = 0, trig = 0;
    uint32_t uid = 0, pid = 0;
    int before = 0, mid = 0, after = 0;
    int n0 = 0, n1 = 0, n2 = 0;
    int mode = 0;
};

int te_listed(uint64_t trig, uint32_t uid)
{
    int n = *reinterpret_cast<int *>(trig + 0xa8);
    uint64_t a = *reinterpret_cast<uint64_t *>(trig + 0xa0);
    if (n < 0 || n > 4096 || (n && !a))
        return 0;
    for (int i = 0; i < n; ++i)
        if (*reinterpret_cast<uint32_t *>(a + uint64_t(i) * 0x10) == uid)
            return 1;
    return 0;
}

int te_count(uint64_t trig)
{
    int n = *reinterpret_cast<int *>(trig + 0xa8);
    return n < 0 || n > 4096 ? -1 : n;
}

void te_release(const TeRaw &r)
{
    uint64_t t2 = reinterpret_cast<TrigFindFn>(exe() + kTrigFind)(r.mgr, r.g);
    if (t2 == r.trig)
    {
        uint32_t g[4] = {r.g[0], r.g[1], r.g[2], r.g[3]};
        reinterpret_cast<TrigRelFn>(exe() + kTrigRel)(g);
        return;
    }
    bool decOk = true;
    __try
    {
        int *ref = reinterpret_cast<int *>(r.trig + 0xd0);
        if (*ref > 0)
            --*ref;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        decOk = false;
    }
    if (!decOk)
        x0::log_every(x0::LogLevel::Error, "qbranch_ref", 10.0, "qbranch.trig_ref ok=0 err=seh_exc");
}

void te_call(TeRaw &r)
{
    float *pos = reinterpret_cast<float *>(r.unit + 0x28);
    const float *c = reinterpret_cast<const float *>(r.trig + 0x10);
    uint8_t *simple = reinterpret_cast<uint8_t *>(r.trig + 0xc4);
    const float p0 = pos[0], p1 = pos[1], p2 = pos[2];
    const uint8_t s0 = *simple;
    ++*reinterpret_cast<int *>(r.trig + 0xd0);
    t_inTeCall = true;
    __try
    {
        __try
        {
            *simple = 1;
            pos[0] = c[0];
            pos[1] = c[1];
            pos[2] = c[2];
            TrigUpdFn upd =
                g_trigUpdTr ? reinterpret_cast<TrigUpdFn>(g_trigUpdTr) : reinterpret_cast<TrigUpdFn>(exe() + kTrigUpd);
            upd(r.mgr, r.g, r.trig, r.unit);
        }
        __finally
        {
            t_inTeCall = false;
            pos[0] = p0;
            pos[1] = p1;
            pos[2] = p2;
            *simple = s0;
            r.mid = te_listed(r.trig, r.uid);
            r.n1 = te_count(r.trig);
        }
    }
    __finally
    {
        te_release(r);
    }
}

void te_settle(TeRaw &r)
{
    ++*reinterpret_cast<int *>(r.trig + 0xd0);
    t_inTeCall = true;
    __try
    {
        __try
        {
            TrigUpdFn upd =
                g_trigUpdTr ? reinterpret_cast<TrigUpdFn>(g_trigUpdTr) : reinterpret_cast<TrigUpdFn>(exe() + kTrigUpd);
            upd(r.mgr, r.g, r.trig, r.unit);
            r.after = te_listed(r.trig, r.uid);
            r.n2 = te_count(r.trig);
        }
        __finally
        {
            t_inTeCall = false;
        }
    }
    __finally
    {
        te_release(r);
    }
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

constexpr const char *trig_rc_name(int rc)
{
    switch (rc)
    {
    case kTrigNoGuid:
        return "no_guid";
    case kTrigNoNative:
        return "no_native";
    case kTrigOffThread:
        return "off_thread";
    case kTrigSehExc:
        return "seh_exc";
    case kTrigNotEntered:
        return "not_entered";
    case kTrigNotLoaded:
        return "not_loaded";
    case kTrigNoMgr:
        return "no_mgr";
    case kTrigWrongUnit:
        return "wrong_unit";
    case kTrigNoUnit:
        return "no_unit";
    case kTrigBadBuild:
        return "bad_build";
    case kTrigBadGuid:
        return "bad_guid";
    case kTrigAlready:
        return "already";
    case kTrigOk:
        return "ok";
    case kTrigChanged:
        return "trig_changed";
    case kTrigStillIn:
        return "still_in";
    default:
        return "unknown";
    }
}

int te_raw(TeRaw &r)
{
    __try
    {
        uint8_t *b = exe();
        r.pid = *reinterpret_cast<uint32_t *>(b + kPlayerId);
        r.unit = *reinterpret_cast<uint64_t *>(r.pawn + 0x650);
        if (r.unit < 0x10000)
            return kTrigNoUnit;
        r.uid = *reinterpret_cast<uint32_t *>(r.unit + 0x10);
        if (r.uid != r.pid)
            return kTrigWrongUnit;
        r.mgr = *reinterpret_cast<uint64_t *>(b + kTrigMgr);
        if (!r.mgr)
            return kTrigNoMgr;
        r.trig = reinterpret_cast<TrigFindFn>(b + kTrigFind)(r.mgr, r.g);
        if (!r.trig)
            return kTrigNotLoaded;
        r.before = te_listed(r.trig, r.uid);
        r.n0 = te_count(r.trig);
        if (r.mode == 2)
        {
            if (!r.before)
                return kTrigAlready;
            te_settle(r);
            return r.after ? kTrigStillIn : kTrigOk;
        }
        if (r.before)
            return kTrigAlready;
        te_call(r);
        const uint64_t t2 = reinterpret_cast<TrigFindFn>(b + kTrigFind)(r.mgr, r.g);
        if (t2 != r.trig)
            return kTrigChanged;
        if (r.mode == 1)
            return r.mid ? kTrigOk : kTrigNotEntered;
        te_settle(r);
        if (!r.mid)
            return kTrigNotEntered;
        return kTrigOk;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return kTrigSehExc;
    }
}

bool parse_guid(const std::string &s, uint32_t g[4])
{
    if (s.size() != 32)
        return false;
    for (int k = 0; k < 4; ++k)
    {
        uint32_t v = 0;
        for (int i = 0; i < 8; ++i)
        {
            char ch = s[static_cast<size_t>(k) * 8 + static_cast<size_t>(i)];
            int d = ch >= '0' && ch <= '9'   ? ch - '0'
                    : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
                    : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
                                             : -1;
            if (d < 0)
                return false;
            v = (v << 4) | uint32_t(d);
        }
        g[k] = v;
    }
    return true;
}
} // namespace

namespace s2m_qbranch
{
int force(const std::string &node, const std::string &q, const std::string &pin, bool fin, std::string &err)
{
    if (!g_ready)
    {
        err = "no_hooks";
        return -1;
    }
    if (!x0::on_game_thread())
    {
        err = "off_thread";
        return -1;
    }
    uint64_t sm = glob(kSm);
    if (!sm)
    {
        err = "no_mgr";
        return -1;
    }
    uint32_t nh = make(node);
    uint32_t ph = pin.empty() ? 0 : make(pin);
    uint32_t qh = fin ? 0 : make(q);
    if (!nh || (!pin.empty() && !ph) || (!fin && !qh))
    {
        release(&nh);
        release(&ph);
        release(&qh);
        err = "sid_make_failed";
        return -1;
    }
    if (fin)
    {
        g_forceH = nh;
        g_ended = false;
        reinterpret_cast<EndFn>(g_endTr)(sm, &nh, &ph);
        g_forceH = 0;
        return g_ended ? 1 : 0;
    }
    reinterpret_cast<PinFn>(g_pinTr)(sm, &qh, &nh, &ph);
    return 1;
}

bool has(const std::string &phrase)
{
    if (!g_showTr || !g_ansTr)
        return false;
    auto it = g_shown.find(lc(phrase));
    if (it == g_shown.end())
        return false;
    uint64_t d = cur_dlg();
    uint32_t h = 0;
    return d && d == it->second.dlg && rd_seh(reinterpret_cast<void *>(it->second.w + kWSid), &h, 4) &&
           h == it->second.h;
}

bool pick(const std::string &phrase, std::string &err)
{
    auto it = g_shown.find(lc(phrase));
    uint64_t m = glob(s2n::off::kGlobDialogMgr);
    if (!g_ansTr || it == g_shown.end() || !m)
    {
        err = "no_dialog";
        return false;
    }
    uint32_t h = make(it->second.s);
    if (!h)
    {
        err = "sid_make_failed";
        return false;
    }
    const uint64_t wAddr = it->second.w;
    const uint64_t ownerAddr = it->second.owner;
    const uint32_t expectedH = it->second.h;
    const std::string phraseSid = it->second.s;
    const uint64_t d = it->second.dlg ? it->second.dlg : cur_dlg();
    uint32_t wh = 0;
    const x0::Ref ownerRef = ownerAddr >= 0x10000 ? x0::Ref::addr(ownerAddr) : x0::Ref{};
    const bool uiReady = d != 0 && ownerRef && x0::is_a(ownerRef, L"DialogSelectAnswer") && wAddr >= 0x10000 &&
                         rd_seh(reinterpret_cast<void *>(wAddr + kWSid), &wh, 4) && wh == expectedH &&
                         select_slot(ownerRef, wAddr);
    if (!uiReady)
    {
        g_shown.erase(it);
        erase_dlg_shown(d);
        reinterpret_cast<AnsFn>(g_ansTr)(m, &h);
        return true;
    }
    if (g_sim.active)
        sim_clear();
    g_sim.seq = ++g_simSeq;
    g_sim.h = h;
    g_sim.expectedH = expectedH;
    g_sim.dlg = d;
    g_sim.w = wAddr;
    g_sim.owner = ownerAddr;
    g_sim.phrase = phraseSid;
    g_sim.active = true;
    g_sim.committed = false;
    const uint64_t seq = g_sim.seq;
    x0::after(x0::Mod::quest, 0.2, [seq]() {
        if (g_shuttingDown || !g_sim.active || g_sim.seq != seq)
            return;
        const uint64_t m2 = glob(s2n::off::kGlobDialogMgr);
        const uint64_t nowDlg = cur_dlg();
        if (!live() || !m2 || !nowDlg || nowDlg != g_sim.dlg)
        {
            sim_clear();
            return;
        }
        uint32_t wh2 = 0;
        const x0::Ref o2 = g_sim.owner >= 0x10000 ? x0::Ref::addr(g_sim.owner) : x0::Ref{};
        if (o2 && x0::is_a(o2, L"DialogSelectAnswer") && g_sim.w >= 0x10000 &&
            rd_seh(reinterpret_cast<void *>(g_sim.w + kWSid), &wh2, 4) && wh2 == g_sim.expectedH &&
            select_slot(o2, g_sim.w))
        {
            struct SimGuard
            {
                bool &flag;
                explicit SimGuard(bool &f) : flag(f)
                {
                    flag = true;
                }
                ~SimGuard()
                {
                    flag = false;
                }
            } sg(g_simInConfirm);
            x0::call0(o2, L"UIDialogAnswerConfirm");
        }
        if (g_sim.committed)
        {
            sim_clear();
            return;
        }
        if (cur_dlg() == g_sim.dlg && m2 && g_ansTr)
        {
            erase_dlg_shown(g_sim.dlg);
            uint32_t fh = g_sim.h;
            g_sim.h = 0;
            sim_clear();
            if (fh)
                reinterpret_cast<AnsFn>(g_ansTr)(m2, &fh);
            return;
        }
        sim_clear();
    });
    return true;
}

int trig_enter(const std::string &guid, uint64_t pawn, std::string &info, int mode)
{
    TeRaw r;
    int rc;
    if (!x0::on_game_thread())
    {
        info = "err=off_thread";
        return kTrigOffThread;
    }
    if (!pawn)
    {
        info = "err=no_pawn";
        return kTrigNoUnit;
    }
    if (!parse_guid(guid, r.g))
        rc = kTrigBadGuid;
    else if (!trig_code_ok())
        rc = kTrigBadBuild;
    else
    {
        r.pawn = pawn;
        r.mode = mode;
        rc = te_raw(r);
    }
    char b[240];
    std::snprintf(b, sizeof b, "uid=%u pid=%u trig=0x%llx before=%d mid=%d after=%d list=%d/%d/%d%s%s", r.uid, r.pid,
                  static_cast<unsigned long long>(r.trig), r.before, r.mid, r.after, r.n0, r.n1, r.n2,
                  rc < 0 ? " err=" : "", rc < 0 ? trig_rc_name(rc) : "");
    info = b;
    return rc;
}

void trig_hold_set(const std::set<std::string> &guids)
{
    std::vector<std::array<uint32_t, 4>> next;
    next.reserve(guids.size());
    for (const auto &s : guids)
    {
        std::array<uint32_t, 4> g{};
        if (parse_guid(s, g.data()))
            next.push_back(g);
    }
    AcquireSRWLockExclusive(&g_trigHoldLk);
    g_trigHold = std::move(next);
    g_trigHoldAny.store(!g_trigHold.empty(), std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_trigHoldLk);
}

bool dlg_active()
{
    return cur_dlg() != 0;
}

double quest_answer_at()
{
    return cur_dlg() != 0 ? g_questAnsAt.load(std::memory_order_relaxed) : -1e9;
}

bool pick_busy()
{
    return g_sim.active || g_simInConfirm;
}

bool close_active_dlg()
{
    if (!x0::on_game_thread())
        return false;
    uint64_t m = glob(s2n::off::kGlobDialogMgr);
    if (!m)
        return false;
    uint64_t d = 0;
    if (!rd_seh(reinterpret_cast<void *>(m + kDlgCur), &d, 8) || !d)
        return false;
    uint8_t b0 = 0;
    if (!code_ok_seh(kCloseDlg, b0))
    {
        static bool s_badLogged = false;
        if (!s_badLogged)
        {
            s_badLogged = true;
            x0::logf(x0::LogLevel::Warn, "qbranch.close_dlg ok=0 why=bad_prologue byte=0x%02x rva=0x%x", (unsigned)b0,
                     kCloseDlg);
        }
        return false;
    }
    return close_dlg_seh(m);
}

bool skip_dialog_line()
{
    if (!x0::on_game_thread())
        return false;
    uint64_t m = glob(s2n::off::kGlobDialogMgr);
    if (!m)
        return false;
    uint64_t d = 0;
    if (!rd_seh(reinterpret_cast<void *>(m + kDlgCur), &d, 8) || !d)
        return false;
    uint8_t b1 = 0, b2 = 0, b3 = 0;
    if (!code_ok_seh(kCanSkipDlg, b1) || !code_ok_seh(kCanSkipPhrase, b2) || !code_ok_seh(kSkipPhrase, b3))
    {
        static bool s_badSkipLogged = false;
        if (!s_badSkipLogged)
        {
            s_badSkipLogged = true;
            x0::logf(x0::LogLevel::Warn, "qbranch.skip_dlg ok=0 why=bad_prologue bytes=0x%02x/0x%02x/0x%02x",
                     (unsigned)b1, (unsigned)b2, (unsigned)b3);
        }
        return false;
    }
    return skip_phrase_seh(m) == 0;
}

bool has_shown_answers()
{
    if (!g_showTr || !g_ansTr)
        return false;
    uint64_t d = cur_dlg();
    if (!d)
        return false;
    if (g_sim.active && g_sim.dlg == d)
        return true;
    for (const auto &kv : g_shown)
    {
        const Shown &s = kv.second;
        uint32_t h = 0;
        if (s.dlg == d && s.w && rd_seh(reinterpret_cast<void *>(s.w + kWSid), &h, 4) && h == s.h)
            return true;
    }
    return false;
}
} // namespace s2m_qbranch

extern "C" bool s2m_qbranch_dlg_active()
{
    return s2m_qbranch::dlg_active();
}

extern "C" double s2m_qbranch_quest_answer_at()
{
    return s2m_qbranch::quest_answer_at();
}

extern "C" bool s2m_qbranch_close_active_dlg()
{
    return s2m_qbranch::close_active_dlg();
}
