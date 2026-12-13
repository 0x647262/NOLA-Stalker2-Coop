#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "nola_seh.h"
#include <windows.h>

#include "s2x.h"
#include "s2x_io.h"
#include "nola_diag.h"
#include "nola_utf.h"
#include "s2n_equip_raw.h"
#include "s2m_items.h"
#include "s2m_items_internal.h"
#include "s2m_items_tapdiag_logic.h"
#include "s2m_ixtap.h"
#include "s2m_text.h"
#include "s2m_bodies.h"
#include "s2m_damage.h"
#include "s2m_lock.h"
#include "s2m_qobj.h"
#include "s2m_quest.h"
#include "s2m_save.h"
#include "s2m_vault.h"
#include "s2n_nat_api.h"
#include "s2m_cgc.h"
#include "s2m_inter.h"
#include "s2m_pcompass.h"
#include "s2n_join_api.h"
#include "s2x_extern.h"
#include "s2x_istate_nat.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <tuple>
#include <unordered_set>
#include <vector>

namespace
{
using namespace s2m_items;

std::wstring W(const std::string &s)
{
    return nola::utf::u2w(s);
}

std::string N(const std::wstring &s)
{
    return nola::utf::w2u(s);
}

enum class InvWhere : int
{
    Pawn = 0,
    Container = 1,
    Ground = 2,
};

constexpr int inv_where_id(InvWhere w)
{
    return static_cast<int>(w);
}

constexpr const char *inv_where_name(int w)
{
    switch (static_cast<InvWhere>(w))
    {
    case InvWhere::Pawn:
        return "pawn";
    case InvWhere::Container:
        return "container";
    case InvWhere::Ground:
        return "ground";
    }
    return "unknown";
}

using nola::lf_q;

bool invReadableSeh(uintptr_t a)
{
    if (a < s2n::off::kMinValidPtr)
        return false;
    __try
    {
        uintptr_t p = *reinterpret_cast<volatile uintptr_t *>(a + s2n::off::kObjData);
        if (p < s2n::off::kMinValidPtr)
            return false;
        uintptr_t c = *reinterpret_cast<volatile uintptr_t *>(p + s2n::off::kObjEquip);
        (void)c;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool unitFlagsSeh(uintptr_t a, uint8_t &flags)
{
    if (a < s2n::off::kMinValidPtr)
        return false;
    __try
    {
        uintptr_t p = *reinterpret_cast<volatile uintptr_t *>(a + s2n::off::kObjData);
        if (p < s2n::off::kMinValidPtr)
            return false;
        flags = *reinterpret_cast<volatile uint8_t *>(p + s2n::off::kObjUnitFlags);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

// What the game's tap handler asks of an interaction component before it acts on it (shipping build 26123434,
// the check at RVA 0x57feda): a TArray of condition objects at +0x1f0 (count at +0x1f8), each answering vtable slot 1
// with (pawn, 0); then a gate that refuses while the pawn's state byte says so, unless component vtable slot 0xa2
// answers true. The tap diagnostic asks the same questions, only to log the answers.
struct CondRead
{
    int n = -1;
    int bad = 0;
    uintptr_t badObj[8] = {};
    int gate = -1;
};

bool condReadSeh(uintptr_t comp, uintptr_t pawn, CondRead &o)
{
    if (comp < s2n::off::kMinValidPtr || pawn < s2n::off::kMinValidPtr)
        return false;
    __try
    {
        const uintptr_t arr = *reinterpret_cast<volatile uintptr_t *>(comp + s2n::off::kInterCondArr);
        const int32_t cnt = *reinterpret_cast<volatile int32_t *>(comp + s2n::off::kInterCondCount);
        if (cnt < 0 || cnt > s2n::off::kInterCondMax || (cnt > 0 && arr < s2n::off::kMinValidPtr))
            return false;
        o.n = cnt;
        for (int32_t i = 0; i < cnt; ++i)
        {
            const uintptr_t cond = reinterpret_cast<volatile uintptr_t *>(arr)[i];
            bool pass = false;
            if (cond >= s2n::off::kMinValidPtr)
            {
                const uintptr_t *vt = *reinterpret_cast<uintptr_t *const *>(cond);
                if (vt)
                    pass = reinterpret_cast<bool (*)(uintptr_t, uintptr_t, uint64_t)>(vt[s2n::off::kCondVtCheck])(
                        cond, pawn, 0);
            }
            if (!pass)
            {
                if (o.bad < 8)
                    o.badObj[o.bad] = cond;
                ++o.bad;
            }
        }
        const uintptr_t *cvt = *reinterpret_cast<uintptr_t *const *>(comp);
        const bool skip = cvt && reinterpret_cast<bool (*)(uintptr_t)>(cvt[s2n::off::kInterVtGateSkip])(comp);
        o.gate = 0;
        if (!skip &&
            !(*reinterpret_cast<volatile uint32_t *>(pawn + s2n::off::kUObjFlags) & s2n::off::kUObjPendingKillBit))
        {
            const uintptr_t st = *reinterpret_cast<volatile uintptr_t *>(pawn + s2n::off::kObjData);
            if (st >= s2n::off::kMinValidPtr &&
                (*reinterpret_cast<volatile uint8_t *>(st + s2n::off::kObjDataGateByte) & s2n::off::kObjDataGateBit))
                o.gate = 1;
        }
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

uint8_t *exeBase()
{
    return reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
}

bool bytesEq(const uint8_t *p, const uint8_t *b, size_t n)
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

struct RmStr
{
    const wchar_t *d;
    int32_t n;
    int32_t m;
};
using RmInternFn = int(__fastcall *)(void *, RmStr *, bool);
using RmRefFn = void(__fastcall *)(void *, int);
using RmRemoveFn = int(__fastcall *)(void *, int *, int, char);

int rmNative()
{
    static int ok = -1;
    if (ok >= 0)
        return ok;
    const uint8_t *b = exeBase();
    static const uint8_t kRemove[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55,
                                      0x53, 0x48, 0x83, 0xec, 0x78, 0x44, 0x88, 0x4c, 0x24, 0x2b};
    static const uint8_t kRel[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                   0x55, 0x53, 0x48, 0x83, 0xec, 0x48, 0x85, 0xd2, 0x7e, 0x50};
    static const uint8_t kIntern[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x40, 0x48, 0x89, 0xce, 0x48, 0x8b, 0x05};
    static const uint8_t kRef[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x20, 0x85,
                                   0xd2, 0x7e, 0x3b, 0x89, 0xd6, 0x48, 0x89, 0xcf};
    ok = b && bytesEq(b + s2n::off::kFnRemoveBySid, kRemove, sizeof kRemove) &&
                 bytesEq(b + s2n::off::kFnSidRelease, kRel, sizeof kRel) &&
                 bytesEq(b + s2n::off::kFnSidIntern, kIntern, sizeof kIntern) &&
                 bytesEq(b + s2n::off::kFnSidRef, kRef, sizeof kRef)
             ? 1
             : 0;
    return ok;
}

bool rmSeh(uintptr_t pawn, const wchar_t *w, int n, int cnt, int &out)
{
    __try
    {
        uint8_t *b = exeBase();
        if (!b)
            return false;
        void *ctr = reinterpret_cast<void *>(s2n::equip_raw::pawn_pack_ctr_unchecked(pawn));
        if (!ctr)
            return false;
        void *tab = b + s2n::off::kGlobStrTab;
        RmStr s{w, n, n};
        int h = reinterpret_cast<RmInternFn>(b + s2n::off::kFnSidIntern)(tab, &s, true);
        if (h <= 0)
        {
            out = 0;
            return true;
        }
        int cp = h;
        reinterpret_cast<RmRefFn>(b + s2n::off::kFnSidRef)(tab, cp);
        out = reinterpret_cast<RmRemoveFn>(b + s2n::off::kFnRemoveBySid)(ctr, &cp, cnt, 1);
        if (cp > 0)
            reinterpret_cast<RmRefFn>(b + s2n::off::kFnSidRelease)(tab, cp);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

struct NatRaw
{
    wchar_t s[96];
    int len;
    int n;
    uint8_t fl;
    uint8_t q;
};
using CtCreateFn = void(__fastcall *)(void *, uint32_t *, uint32_t, int *, int, float);
using CtPostFn = void(__fastcall *)(void *);
using WRefreshFn = void(__fastcall *)(void *);

int ctNative()
{
    static int ok = -1;
    if (ok >= 0)
        return ok;
    const uint8_t *b = exeBase();
    static const uint8_t kList[] = {0x48, 0x63, 0xa9, 0x18, 0x01, 0x00, 0x00, 0x48, 0x85, 0xed, 0x0f, 0x84, 0x8a, 0x03,
                                    0x00, 0x00, 0x4c, 0x8b, 0xa9, 0x10, 0x01, 0x00, 0x00, 0x48, 0xc1, 0xe5, 0x04};
    static const uint8_t kPool[] = {0x4c, 0x8d, 0x3d, 0x13, 0xb2, 0x25, 0x08, 0x81, 0xfe, 0x00, 0x10, 0x00, 0x00};
    static const uint8_t kRec[] = {0x48, 0xc1, 0xe1, 0x07, 0x48, 0x8d, 0x04, 0xc1};
    static const uint8_t kSid[] = {0x44, 0x8b, 0x72, 0x38};
    static const uint8_t kTake[] = {0x8a, 0x41, 0x40, 0x24, 0x01, 0xc3};
    static const uint8_t kCnt[] = {0x03, 0x7c, 0x11, 0x54};
    static const uint8_t kTab[] = {0x48, 0x8d, 0x05, 0x6c, 0x82, 0xc5, 0x0a};
    static const uint8_t kPage[] = {0x89, 0xf0, 0x25, 0xff, 0x03, 0x00, 0x00, 0xc1, 0xee,
                                    0x0a, 0x48, 0x8b, 0x0c, 0xf7, 0xc1, 0xe0, 0x05};
    static const uint8_t kStore[] = {0x4c, 0x8b, 0x35, 0xe9, 0x3c, 0x70, 0x03};
    static const uint8_t kMk[] = {0xe8, 0x2d, 0x0c, 0x37, 0xfc, 0x48, 0x89, 0xd9, 0xe8, 0xc3, 0x71,
                                  0xc8, 0xf9, 0x48, 0x89, 0xd9, 0xe8, 0xbf, 0x83, 0xea, 0xf9};
    static const uint8_t kId[] = {0x48, 0x89, 0xd0, 0x8b, 0x49, 0x08, 0x89, 0x0a, 0xc3};
    static const uint8_t kWin[] = {0x48, 0x8b, 0x8e, 0xe0, 0x06, 0x00, 0x00};
    static const uint8_t kRef[] = {0xff, 0x90, 0x70, 0x05, 0x00, 0x00};
    ok = b && rmNative() == 1 && bytesEq(b + 0x24efea0, kList, sizeof kList) &&
                 bytesEq(b + 0x24eff06, kPool, sizeof kPool) && bytesEq(b + 0x24eff56, kRec, sizeof kRec) &&
                 bytesEq(b + 0x68f5304, kSid, sizeof kSid) && bytesEq(b + 0x1fb59ea, kTake, sizeof kTake) &&
                 bytesEq(b + 0x4b74ea, kCnt, sizeof kCnt) && bytesEq(b + 0x4b7315, kTab, sizeof kTab) &&
                 bytesEq(b + 0x259c4bc, kPage, sizeof kPage) && bytesEq(b + 0x6bc4908, kStore, sizeof kStore) &&
                 bytesEq(b + 0x6bc4952, kMk, sizeof kMk) && bytesEq(b + 0xec4464, kId, sizeof kId) &&
                 bytesEq(b + 0x2ef5135, kWin, sizeof kWin) && bytesEq(b + 0x2ef51a2, kRef, sizeof kRef)
             ? 1
             : 0;
    return ok;
}

uintptr_t ctOf(uintptr_t a, int where)
{
    if (a < s2n::off::kMinValidPtr)
        return 0;
    if (static_cast<InvWhere>(where) != InvWhere::Container)
        return s2n::equip_raw::pawn_pack_ctr_seh(a);
    __try
    {
        uintptr_t ctr = *reinterpret_cast<volatile uintptr_t *>(a + s2n::off::kWidgetCtr);
        return ctr < s2n::off::kMinValidPtr ? 0 : ctr;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}

bool ctListSeh(uintptr_t ctr, NatRaw *out, int cap, int &n)
{
    n = 0;
    if (ctr < s2n::off::kMinValidPtr)
        return false;
    __try
    {
        uint8_t *b = exeBase();
        if (!b)
            return false;
        int cnt = *reinterpret_cast<volatile int *>(ctr + s2n::off::kCtrCount);
        uintptr_t arr = *reinterpret_cast<volatile uintptr_t *>(ctr + s2n::off::kCtrArr);
        if (cnt < 0 || cnt > cap)
            return false;
        if (cnt > 0 && arr < s2n::off::kMinValidPtr)
            return false;
        uintptr_t tab = reinterpret_cast<uintptr_t>(b + s2n::off::kGlobStrTab);
        uintptr_t pool = reinterpret_cast<uintptr_t>(b + s2n::off::kGlobRecPool);
        for (int i = 0; i < cnt; ++i)
        {
            uint32_t uid =
                *reinterpret_cast<volatile uint32_t *>(arr + static_cast<uintptr_t>(i) * s2n::off::kCtrElemStride);
            if (uid >= s2n::off::kUidInvalidMin)
                continue;
            uintptr_t r = s2n::equip_raw::rec_raw_unchecked(pool, uid);
            if (!r)
                continue;
            int h = *reinterpret_cast<volatile int *>(r + s2n::off::kRecSid);
            NatRaw &o = out[n];
            int slen = s2n::equip_raw::sid_read_wide_unchecked(tab, h, o.s,
                                                               static_cast<int>(sizeof(o.s) / sizeof(o.s[0])), false);
            if (slen <= 0)
                return false;
            o.len = slen;
            o.n = *reinterpret_cast<volatile int *>(r + s2n::off::kRecCount);
            o.fl = *reinterpret_cast<volatile uint8_t *>(r + s2n::off::kRecFlags40);
            o.q = (*reinterpret_cast<volatile uint8_t *>(r + s2n::off::kRecFlags41) & s2n::off::kQuestItemBit) != 0 ? 1
                                                                                                                    : 0;
            ++n;
        }
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool ctPutSeh(uintptr_t w, const wchar_t *s, int len, int d, int &done)
{
    done = 0;
    if (w < s2n::off::kMinValidPtr)
        return false;
    __try
    {
        uint8_t *b = exeBase();
        if (!b)
            return false;
        uintptr_t ctrAddr = *reinterpret_cast<volatile uintptr_t *>(w + s2n::off::kWidgetCtr);
        if (ctrAddr < s2n::off::kMinValidPtr)
            return false;
        void *ctr = reinterpret_cast<void *>(ctrAddr);
        void *tab = b + s2n::off::kGlobStrTab;
        RmStr st{s, len, len};
        int h = reinterpret_cast<RmInternFn>(b + s2n::off::kFnSidIntern)(tab, &st, true);
        if (h <= 0)
            return false;
        if (d > 0)
        {
            uintptr_t storeAddr = *reinterpret_cast<volatile uintptr_t *>(b + 0xa2c85f8);
            if (storeAddr < s2n::off::kMinValidPtr)
                return false;
            void *store = reinterpret_cast<void *>(storeAddr);
            uint32_t id = *reinterpret_cast<volatile uint32_t *>(ctrAddr + 8);
            uint32_t made = 0;
            int hh = h;
            reinterpret_cast<CtCreateFn>(b + 0x2f35584)(store, &made, id, &hh, d, 1.0f);
            reinterpret_cast<CtPostFn>(b + 0x84bb22)(ctr);
            reinterpret_cast<CtPostFn>(b + 0xa6cd26)(ctr);
            done = d;
            return true;
        }
        int cp = h;
        reinterpret_cast<RmRefFn>(b + s2n::off::kFnSidRef)(tab, cp);
        done = reinterpret_cast<RmRemoveFn>(b + s2n::off::kFnRemoveBySid)(ctr, &cp, -d, 1);
        if (cp > 0)
            reinterpret_cast<RmRefFn>(b + s2n::off::kFnSidRelease)(tab, cp);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool ctRefreshSeh(uintptr_t w)
{
    if (w < s2n::off::kMinValidPtr)
        return false;
    __try
    {
        uintptr_t vt = *reinterpret_cast<volatile uintptr_t *>(w);
        if (vt < s2n::off::kMinValidPtr)
            return false;
        WRefreshFn f = *reinterpret_cast<WRefreshFn volatile *>(vt + 0x570);
        if (reinterpret_cast<uintptr_t>(f) < s2n::off::kMinValidPtr)
            return false;
        f(reinterpret_cast<void *>(w));
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

class XEnv : public Env
{
  public:
    struct Slot
    {
        x0::Ref r;
        uint32_t gen = 1;
        bool used = false;
    };
    std::vector<Slot> slots_;
    std::vector<uint32_t> free_;
    std::map<std::tuple<int32_t, void *, int32_t>, uint32_t> index_;
    std::optional<double> latch_;
    std::mt19937 rng_{(unsigned)std::time(nullptr)};
    int meshNull_ = 0;
    long long clNtSkip_ = 0;
    double clNtSkipLogAt_ = -1e9;
    std::unordered_map<uint64_t, double> deadInterLogAt_;
    std::unordered_map<uint64_t, double> deadInterLostAt_;
    uint64_t invKeyGen_ = 0;
    uint64_t liveQuestEpoch_ = 0;
    std::unordered_set<std::string> liveQuestSids_;
    uint64_t wkAddr_ = 0;
    int32_t wkSerial_ = 0;
    uint64_t wkEpoch_ = 0;
    std::string wkStr_;
    void bumpInvKey()
    {
        ++invKeyGen_;
    }

    Obj to_s(const x0::Ref &r)
    {
        if (r.idx < 0 || !r.raw || !r.valid())
            return 0;
        auto k = std::make_tuple(r.idx, r.raw, r.serial);
        auto it = index_.find(k);
        if (it != index_.end() && slots_[it->second].used)
            return ((uint64_t)slots_[it->second].gen << 32) | (uint64_t)(it->second + 1);
        uint32_t at;
        if (!free_.empty())
        {
            at = free_.back();
            free_.pop_back();
        }
        else
        {
            at = (uint32_t)slots_.size();
            slots_.emplace_back();
        }
        Slot &s = slots_[at];
        s.r = r;
        s.used = true;
        index_[k] = at;
        return ((uint64_t)s.gen << 32) | (uint64_t)(at + 1);
    }
    x0::Ref to_x(Obj o) const
    {
        uint32_t lo = (uint32_t)(o & 0xffffffffu);
        if (lo == 0 || lo > slots_.size())
            return x0::Ref{};
        const Slot &s = slots_[lo - 1];
        if (!s.used || s.gen != (uint32_t)(o >> 32))
            return x0::Ref{};
        return s.r;
    }
    void prune()
    {
        for (size_t i = 0; i < slots_.size(); ++i)
        {
            Slot &s = slots_[i];
            if (!s.used || s.r.valid())
                continue;
            index_.erase(std::make_tuple(s.r.idx, s.r.raw, s.r.serial));
            s.r.reset();
            s.used = false;
            ++s.gen;
            free_.push_back((uint32_t)i);
        }
    }
    void latch()
    {
        latch_ = x0::now();
    }

    x0::Ref med()
    {
        return x0::find_path(L"/Script/Stalker2.Default__CppMediator");
    }
    x0::Ref pawnRef()
    {
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref pw;
        if (pc.valid() && x0::prop<x0::Ref>(pc, "Pawn", pw) && pw.valid())
            return pw;
        return x0::first_of(L"BP_Stalker2Character_C");
    }
    bool callB(Obj o, const wchar_t *fn, const wchar_t *p, bool v)
    {
        x0::Ref x = to_x(o);
        return x.valid() && x0::Call(x, fn).b(p, v).run();
    }
    x0::Ref meshComp(Obj o)
    {
        x0::Ref a = to_x(o), m;
        if (!a.valid() || !x0::prop<x0::Ref>(a, "Mesh", m) || !m.valid())
            return x0::Ref{};
        return m;
    }

    double now() override
    {
        return x0::now();
    }
    bool onGameThread() override
    {
        return x0::on_game_thread();
    }
    bool host() override
    {
        return x0::is_host();
    }
    double fnum(const char *key, double def) override
    {
        x0::Val v = x0::flag(key);
        return v.k == x0::Val::i || v.k == x0::Val::f ? v.num() : def;
    }
    bool fhas(const char *key) override
    {
        return x0::flag(key).k != x0::Val::nil;
    }
    std::string fstr(const char *key, const std::string &def) override
    {
        x0::Val v = x0::flag(key);
        return v.k == x0::Val::nil ? def : v.str();
    }
    void log(const std::string &line) override
    {
        x0::log(line);
    }
    void log(nola::LogLevel lvl, const std::string &line) override
    {
        x0::log(lvl, line);
    }

    bool part(const char *tag, std::string &out) override
    {
        return x0::rpart(tag, out);
    }
    bool peerLoopback() override
    {
        return x0::peer().loopback;
    }
    int peerSessions() override
    {
        return x0::peer().sessions;
    }
    bool peerSilent() override
    {
        return x0::peer().state == x0::Peer::silent;
    }
    bool peerLoading(int v) override
    {
        return x0::peer_loading(v);
    }
    bool remote(double &x, double &y, double &recv) override
    {
        const x0::Snap &s = x0::remote();
        if (!s.ok || !s.has_pos || s.recv < 0)
            return false;
        x = s.x;
        y = s.y;
        recv = s.recv;
        return true;
    }
    bool lookOn() override
    {
        return true;
    }
    std::string lookPut(const std::string &text) override
    {
        return x0::look_put(text);
    }
    bool lookGet(const std::string &hash, std::string &text) override
    {
        return x0::look_get(hash, text);
    }
    std::optional<double> gameSecs() override
    {
        x0::Ref tm = x0::first_of(L"TimeManager");
        double v = 0;
        if (!tm.valid() || !x0::prop<double>(tm, "GameTimeSeconds", v))
            return std::nullopt;
        return v;
    }
    uint64_t localEpoch() override
    {
        return x0::local_world_epoch();
    }
    double wallSecs() override
    {
        return (double)x0::wall_ms() / 1000.0;
    }
    int random(int lo, int hi) override
    {
        return std::uniform_int_distribution<int>(lo, hi)(rng_);
    }
    std::optional<double> keyLatch() override
    {
        return latch_;
    }
    bool keyDownG() override
    {
        return x0::key_down('G');
    }

    bool readText(const std::string &name, std::string &out) override
    {
        return x0::table(name, out);
    }
    bool appendText(const std::string &name, const std::string &text) override
    {
        return x0::append_text(x0::bridge_file(W(name)), text);
    }
    bool writeText(const std::string &name, const std::string &text) override
    {
        return x0::write_text(x0::bridge_file(W(name)), text);
    }
    bool dataText(const std::string &name, std::string &out) override
    {
        return x0::data(name, out);
    }

    bool valid(Obj o) override
    {
        return o != 0 && to_x(o).valid();
    }
    Obj pawn() override
    {
        return to_s(pawnRef());
    }
    Obj controller() override
    {
        return to_s(x0::first_of(L"PlayerController"));
    }
    Obj first(const char *cls) override
    {
        return to_s(x0::first_of(W(cls).c_str()));
    }
    std::vector<Obj> all(const char *cls) override
    {
        std::vector<Obj> r;
        for (const x0::Ref &x : x0::all_of(W(cls).c_str()))
        {
            Obj o = to_s(x);
            if (o)
                r.push_back(o);
        }
        return r;
    }
    uint64_t addr(Obj o) override
    {
        x0::Ref x = to_x(o);
        return x.valid() ? x.address() : 0;
    }
    std::string name(Obj o) override
    {
        x0::Ref x = to_x(o);
        return x.valid() ? x0::obj_name(x) : std::string();
    }
    std::string cls(Obj o) override
    {
        x0::Ref x = to_x(o);
        return x.valid() ? x0::class_name(x) : std::string();
    }
    std::string full(Obj o) override
    {
        x0::Ref x = to_x(o);
        return x.valid() ? x0::full_name(x) : std::string();
    }
    bool loc(Obj o, V3 &out) override
    {
        x0::Vec3 v;
        x0::Ref x = to_x(o);
        if (!x.valid() || !x0::call_v(x, L"K2_GetActorLocation", v))
            return false;
        out = {v.x, v.y, v.z};
        return true;
    }
    bool setLoc(Obj o, const V3 &v) override
    {
        x0::Ref x = to_x(o);
        return x.valid() && x0::Call(x, L"K2_SetActorLocation")
                                .v(L"NewLocation", x0::Vec3{v.x, v.y, v.z})
                                .b(L"bSweep", false)
                                .b(L"bTeleport", true)
                                .run();
    }
    bool rot(Obj o, Rot3 &out) override
    {
        static x0::FastCall fcRot;
        x0::Ref x = to_x(o);
        x0::Rot r;
        if (!x.valid() || !fcRot.call_r(x, L"K2_GetActorRotation", r))
            return false;
        out = {r.pitch, r.yaw, r.roll};
        return true;
    }
    bool setRot(Obj o, const Rot3 &r) override
    {
        static x0::FastCall fcSetRot;
        x0::Ref x = to_x(o);
        return x.valid() && fcSetRot.call_set_rot(x, L"K2_SetActorRotation", x0::Rot{r.pitch, r.yaw, r.roll}, true);
    }
    bool alive(Obj o, bool &out) override
    {
        x0::Ref x = to_x(o);
        if (!x.valid() || !x0::is_a(x, L"Obj"))
            return false;
        x0::Call c(x, L"IsAlive");
        if (!c.run())
            return false;
        out = c.rb();
        return true;
    }
    bool maxHp(Obj o, double &out) override
    {
        x0::Ref x = to_x(o);
        if (!x.valid())
            return false;
        x0::Call c(x, L"GetMaxHP");
        if (!c.run())
            return false;
        out = c.rd();
        return true;
    }
    bool hidden(Obj o, bool &out) override
    {
        x0::Ref x = to_x(o);
        return x.valid() && x0::prop<bool>(x, "bHidden", out);
    }
    bool dropVis(Obj o, Obj pawn, DropVis &out) override
    {
        x0::Ref a = to_x(o);
        if (!a.valid())
            return false;
        bool b = false;
        out.hidden = x0::prop<bool>(a, "bHidden", b) ? (b ? 1 : 0) : -1;
        x0::Call col(a, L"GetActorEnableCollision");
        out.collision = col.run() ? (col.rb() ? 1 : 0) : -1;
        x0::Ref m;
        if (!x0::prop<x0::Ref>(a, "StaticMeshComponent", m) || !m.valid())
            if (!x0::prop<x0::Ref>(a, "MeshComponent", m) || !m.valid())
                m = x0::Ref{};
        if (m.valid())
        {
            x0::Call sp(m, L"IsSimulatingPhysics");
            out.phys = sp.run() ? (sp.rb() ? 1 : 0) : -1;
        }
        V3 q;
        if (loc(o, q))
        {
            out.z = q.z;
            out.hasZ = true;
        }
        x0::Ref p = to_x(pawn);
        V3 pq;
        if (p.valid() && loc(pawn, pq))
        {
            x0::Call hh(p, L"GetScaledCapsuleHalfHeight");
            out.floorZ = pq.z - (hh.run() ? static_cast<double>(hh.rf()) : 0.0);
        }
        else
            out.floorZ = 0.0;
        return true;
    }
    bool setHidden(Obj o, bool on) override
    {
        return callB(o, L"SetActorHiddenInGame", L"bNewHidden", on);
    }
    bool setCollision(Obj o, bool on) override
    {
        return callB(o, L"SetActorEnableCollision", L"bNewActorEnableCollision", on);
    }
    bool setActorTick(Obj o, bool on) override
    {
        return callB(o, L"SetActorTickEnabled", L"bEnabled", on);
    }
    Obj interacted(Obj pawnOrPc) override
    {
        x0::Ref x = to_x(pawnOrPc);
        if (!x.valid())
            return 0;
        return to_s(x0::call_o(x, L"GetInteractedActor"));
    }
    bool closeLoot(Obj pawnOrPc) override
    {
        x0::Ref x = to_x(pawnOrPc);
        return x.valid() && x0::call0(x, L"CloseLootMenu");
    }
    bool visible(Obj widget, bool &out) override
    {
        x0::Ref x = to_x(widget);
        if (!x.valid())
            return false;
        x0::Call c(x, L"IsVisible");
        if (!c.run())
            return false;
        out = c.rb();
        return true;
    }
    bool natItems(Obj o, int where, bool all, Counts &out) override
    {
        out.clear();
        if (ctNative() != 1)
            return false;
        x0::Ref x = to_x(o);
        if (!x.valid())
            return false;
        uintptr_t ctr = ctOf(static_cast<uintptr_t>(x.address()), where);
        if (!ctr)
            return false;
        thread_local std::vector<NatRaw> buf;
        const bool grow = buf.size() < 1024;
        if (grow)
            buf.resize(1024);
        int n = 0;
        if (!ctListSeh(ctr, buf.data(), (int)buf.size(), n))
        {
            if (nola::diag::enabled())
                nola::diag::note("P1|items|natbuf", "fail", x0::now(), [&] {
                    return std::string("items.nat_buf ok=0 why=ctlist_fail where=") + inv_where_name(where);
                });
            return false;
        }
        if (nola::diag::enabled())
            nola::diag::note("P1|items|natbuf", grow ? "grow" : "reuse", x0::now(), [&] {
                return std::string("items.nat_buf ok=1 act=") + (grow ? "grow" : "reuse") +
                       " where=" + inv_where_name(where) + " n=" + std::to_string(n) +
                       " cap=" + std::to_string(buf.size());
            });
        int skipped = 0;
        uint64_t ep = x0::local_world_epoch();
        if (ep != liveQuestEpoch_)
        {
            liveQuestEpoch_ = ep;
            liveQuestSids_.clear();
        }
        for (int i = 0; i < n; ++i)
        {
            const NatRaw &r = buf[(size_t)i];
            if (r.n <= 0)
                continue;
            if (!all && !(r.fl & 1))
            {
                ++skipped;
                continue;
            }
            std::string sid;
            sid.reserve((size_t)r.len);
            for (int k = 0; k < r.len; ++k)
                sid += (char)(r.s[k] < 128 ? r.s[k] : '?');
            if (r.q)
                liveQuestSids_.insert(sid);
            out[sid] += r.n;
        }
        if (!all && static_cast<InvWhere>(where) == InvWhere::Pawn && skipped > 0)
        {
            clNtSkip_ += skipped;
            double t = x0::now();
            if (t - clNtSkipLogAt_ >= 10.0)
            {
                clNtSkipLogAt_ = t;
                x0::logf("loot.cl_nt_skip where=%s last=%d total=%lld", inv_where_name(where), skipped, clNtSkip_);
            }
        }
        return true;
    }
    bool natPut(Obj widget, const std::string &sid, long long d, long long &done) override
    {
        done = 0;
        if (d == 0)
            return true;
        if (ctNative() != 1)
            return false;
        x0::Ref x = to_x(widget);
        if (!x.valid())
            return false;
        std::wstring w = W(sid);
        int k = 0;
        int dd = (int)std::max<long long>(-1000000, std::min<long long>(1000000, d));
        if (!ctPutSeh(static_cast<uintptr_t>(x.address()), w.c_str(), (int)w.size() + 1, dd, k))
            return false;
        done = k;
        return true;
    }
    bool natRefresh(Obj widget) override
    {
        if (ctNative() != 1)
            return false;
        x0::Ref x = to_x(widget);
        return x.valid() && ctRefreshSeh(static_cast<uintptr_t>(x.address()));
    }
    uintptr_t isCtr(Obj o, int where)
    {
        if (ctNative() != 1 || !s2x_isn::ready())
            return 0;
        x0::Ref x = to_x(o);
        if (!x.valid())
            return 0;
        uintptr_t a = static_cast<uintptr_t>(x.address());
        return static_cast<InvWhere>(where) == InvWhere::Ground ? s2x_isn::groundCtr(a) : ctOf(a, where);
    }
    bool natInst(Obj o, int where, bool state, std::vector<s2x_is::Inst> &out) override
    {
        out.clear();
        uintptr_t ctr = isCtr(o, where);
        return ctr && s2x_isn::list(ctr, static_cast<InvWhere>(where) == InvWhere::Container, state, out);
    }
    bool natPutI(Obj o, int where, const s2x_is::IState &st, long long n, uint32_t &uid) override
    {
        uid = 0;
        uintptr_t ctr = isCtr(o, where);
        if (!ctr || n <= 0)
            return false;
        if (st.plain())
            return s2x_isn::create(ctr, st, n, uid);
        bool ok = true;
        for (long long i = 0; i < n; ++i)
            ok = s2x_isn::create(ctr, st, 1, uid) && ok;
        return ok;
    }
    bool natRmI(Obj o, int where, uint32_t uid, long long n, long long &done) override
    {
        done = 0;
        uintptr_t ctr = isCtr(o, where);
        return ctr && s2x_isn::remove(ctr, uid, n, done);
    }
    bool natApplyI(uint32_t uid, const s2x_is::IState &st) override
    {
        if (ctNative() != 1)
            return false;
        std::string how;
        bool r = s2x_isn::apply(uid, st, how);
        x0::log(r ? x0::LogLevel::Info : x0::LogLevel::Warn, "items.istate_apply ok=" + std::string(r ? "1" : "0") +
                                                                 " uid=" + std::to_string(uid) +
                                                                 " how=" + lf_q(how.empty() ? "not_set" : how));
        return r;
    }
    bool natSpawnI(const s2x_is::IState &st, double x, double y, double z) override
    {
        if (ctNative() != 1)
            return false;
        uint32_t uid = 0;
        return s2x_isn::spawn(st, x, y, z, uid);
    }
    bool invReadable(Obj o) override
    {
        x0::Ref x = to_x(o);
        if (!x.valid())
            return false;
        return invReadableSeh(static_cast<uintptr_t>(x.address()));
    }
    MarkResult lootMark(Obj corpse) override
    {
        x0::Ref x = to_x(corpse);
        if (!x.valid())
            return MarkResult::Skipped;
        uint8_t flags = 0;
        const bool readable = unitFlagsSeh(static_cast<uintptr_t>(x.address()), flags);
        switch (s2m_items::cl::mark_read(readable, flags))
        {
        case s2m_items::cl::MarkRead::Fault:
            return MarkResult::Fault;
        case s2m_items::cl::MarkRead::Skip:
            return MarkResult::Skipped;
        case s2m_items::cl::MarkRead::Call:
            break;
        }
        return x0::call0(x, L"CreateDeathBodyMarker") ? MarkResult::Called : MarkResult::Fault;
    }
    bool count(Obj pawn, const std::string &sid, long long &out) override
    {
        x0::Ref x = to_x(pawn), m = med();
        if (!x.valid() || !m.valid())
            return false;
        x0::Call c(m, L"GetItemsCountInInventory");
        c.o(L"Obj", x).s(L"ItemName", W(sid));
        if (!c.run())
            return false;
        out = (long long)c.ri();
        return true;
    }
    bool worn(Obj pawn, std::string &out) override
    {
        out.clear();
        x0::Ref x = to_x(pawn);
        if (!x.valid())
            return false;
        return s2n_join_api_worn(x.address(), &out);
    }
    bool wornExtra(Obj pawn, std::string &out) override
    {
        out.clear();
        x0::Ref x = to_x(pawn);
        if (!x.valid())
            return false;
        if (!s2n_join_api_worn_extra(x.address(), &out))
            return false;
        if (out.empty())
            return true;
        // An equipped item can already be one of the pawn's inventory instances (the device slot is). Counted from
        // both sources it would be two items, so a slot whose item the instance list holds is left out.
        uint32_t slots[17] = {0};
        std::vector<s2x_is::Inst> held;
        if (!s2n::equip_raw::pawn_equip_slots_seh(static_cast<uintptr_t>(x.address()), slots) ||
            !natInst(pawn, static_cast<int>(InvWhere::Pawn), false, held))
            return true;
        std::set<uint32_t> uids;
        std::map<std::string, long long> instN;
        for (const auto &i : held)
        {
            if (i.uid != 0)
                uids.insert(i.uid);
            instN[i.st.sid] += std::max<long long>(i.n, 1);
        }
        // The slot is only left out when the game's own count of that sid covers every instance listed for it.
        auto agrees = [&](const std::string &sid) {
            long long c = 0;
            return count(pawn, sid, c) && c >= instN[sid];
        };
        std::string dropped;
        out = pure::wornExtraUnique(out, std::vector<uint32_t>(slots, slots + 17), uids, &dropped, agrees);
        if (!dropped.empty())
            x0::log_every(x0::LogLevel::Debug, "items_worn_dup", 10.0, "items.worn_dup slots=" + lf_q(dropped));
        return true;
    }
    std::optional<long long> guid(Obj pawn) override
    {
        x0::Ref x = to_x(pawn), m = med();
        if (!x.valid() || !m.valid())
            return std::nullopt;
        x0::Call c(m, L"GetGUID");
        c.o(L"Actor", x);
        if (!c.run())
            return std::nullopt;
        return (long long)c.ri();
    }
    bool money(Obj pawn, long long &out) override
    {
        x0::Ref x = to_x(pawn);
        if (!x.valid())
            return false;
        x0::Call c(x, L"GetMoney");
        if (!c.run())
            return false;
        out = (long long)c.rf();
        return true;
    }
    bool guidHex(Obj o, std::string &out) override
    {
        x0::Ref x = to_x(o);
        int32_t a = 0, b = 0, c = 0, d = 0;
        if (!x.valid() || !x0::prop<int32_t>(x, "Guid.A", a) || !x0::prop<int32_t>(x, "Guid.B", b) ||
            !x0::prop<int32_t>(x, "Guid.C", c) || !x0::prop<int32_t>(x, "Guid.D", d))
            return false;
        char buf[40];
        snprintf(buf, sizeof buf, "%08X%08X%08X%08X", (uint32_t)a, (uint32_t)b, (uint32_t)c, (uint32_t)d);
        out = buf;
        return true;
    }
    std::optional<std::string> meshName(Obj o, const char *comp) override
    {
        x0::Ref a = to_x(o), c, sm;
        if (!a.valid())
            return std::nullopt;
        if (!x0::prop<x0::Ref>(a, comp, c) || !c.valid())
            return std::nullopt;
        if (!x0::prop<x0::Ref>(c, "StaticMesh", sm) || !sm.valid())
        {
            meshNull_ += 1;
            if (meshNull_ <= 10 || meshNull_ % 100 == 0)
            {
                std::string f = x0::full_name(a);
                size_t p = f.find_last_of(".:");
                std::string tail = p == std::string::npos ? f : f.substr(p + 1);
                x0::logf("items.mesh_null comp=%s prop=StaticMesh n=%d actor=%s", comp, meshNull_,
                         lf_q(tail.empty() ? "?" : tail).c_str());
            }
            return std::nullopt;
        }
        return x0::obj_name(sm);
    }
    bool meshVisible(Obj o, bool &out) override
    {
        x0::Ref m = meshComp(o);
        if (!m.valid())
            return false;
        x0::Call c(m, L"IsVisible");
        if (!c.run())
            return false;
        out = c.rb();
        return true;
    }
    bool setMeshVisible(Obj o, bool on) override
    {
        x0::Ref m = meshComp(o);
        return m.valid() &&
               x0::Call(m, L"SetVisibility").b(L"bNewVisibility", on).b(L"bPropagateToChildren", true).run();
    }
    // The interaction components of an actor in the order the game walks them; an NPC without any carries its
    // talk component only as a property.
    std::vector<x0::Ref> interList(const x0::Ref &a)
    {
        std::vector<x0::Ref> list = compsX(a, L"/Script/Stalker2.InteractionComponent");
        if (list.empty())
        {
            x0::Ref c;
            if (x0::prop<x0::Ref>(a, "NPCComponent", c) && c.valid())
                list.push_back(c);
        }
        return list;
    }
    struct InterInfo
    {
        std::string cls;
        pure::InterRole role = pure::InterRole::Other;
        bool active = false;
    };
    InterInfo interInfo(const x0::Ref &c)
    {
        InterInfo i;
        i.cls = x0::class_name(c);
        if (i.cls.empty())
            i.cls = x0::obj_name(c);
        x0::prop<bool>(c, "bIsInteractionActive", i.active);
        i.role = pure::interRole(i.cls);
        if (i.role == pure::InterRole::Other)
        {
            // Blueprint subclasses may not carry the native class token in their name; fall
            // back to the verified interaction class hierarchy.
            if (x0::is_a(c, L"DeadBody"))
                i.role = pure::InterRole::Search;
            else if (x0::is_a(c, L"HoldComponent"))
                i.role = pure::InterRole::Drag;
            else if (x0::is_a(c, L"NPCComponent"))
                i.role = pure::InterRole::LiveNpc;
        }
        return i;
    }
    // The mod's last change to one actor's interactions, for the corpse tap diagnostic.
    struct InterTouch
    {
        double at = 0.0;
        bool forced = false;
    };
    std::unordered_map<uint64_t, InterTouch> interTouch_;
    void noteInterTouch(const x0::Ref &a, bool forced)
    {
        if (interTouch_.size() > 256)
            interTouch_.clear();
        interTouch_[static_cast<uint64_t>(a.address())] = {x0::now(), forced};
    }
    // Corpse tap diagnostic (`loot.tap_diag`). A tap on a corpse is recorded just before the game acts on it
    // (components in the game's order, the mod's last touch) and just after (the pawn's interacted component). The
    // tap's result is then polled: the corpse picked up (the pawn is dragging it) or the loot window opened on it.
    // The line is written at the first such outcome or after kTapDiagWaitS, whichever comes first.
    static constexpr double kTapDiagWaitS = 1.5;
    static constexpr uint64_t kTapDiagHoldPressMs = 600;
    struct TapDiag
    {
        bool open = false;
        uint64_t addr = 0;
        double at = 0.0;
        uint64_t tickMs = 0;
        bool dragPre = false;
        bool windowPre = false;
        tapdiag::Fired ic = tapdiag::Fired::Unknown;
        tapdiag::Report rep;
    } tapDiag_;
    bool tapDiagDragging(const x0::Ref &pawn, uint64_t addr)
    {
        x0::Call c(pawn, L"GetDraggingCorpse");
        if (c.run())
        {
            x0::Ref r = c.ro();
            return r.valid() && static_cast<uint64_t>(r.address()) == addr;
        }
        bool b = false;
        return x0::prop<bool>(pawn, "bDragDeadBody", b) && b;
    }
    bool tapDiagWindow(const x0::Ref &pawn, uint64_t addr)
    {
        auto open = s2m_items::detail::clOpenAddr(to_s(pawn));
        return open && *open == addr;
    }
    void tapDiagEmit(const tapdiag::Evidence &ev)
    {
        TapDiag &d = tapDiag_;
        d.rep.verdict = tapdiag::classify(ev);
        const uint64_t pressMs = s2m_ixtap::last_hold_press_ms();
        d.rep.holdPress = pressMs != 0 && pressMs + kTapDiagHoldPressMs >= d.tickMs;
        x0::log(x0::LogLevel::Info, tapdiag::line(d.rep));
        d.open = false;
    }
    tapdiag::Evidence tapDiagEvidence()
    {
        tapdiag::Evidence ev;
        ev.interacted = tapDiag_.ic;
        x0::Ref pw = pawnRef();
        if (pw.valid())
        {
            ev.dragging = !tapDiag_.dragPre && tapDiagDragging(pw, tapDiag_.addr);
            ev.windowOpen = !tapDiag_.windowPre && tapDiagWindow(pw, tapDiag_.addr);
        }
        return ev;
    }
    void tapDiagBegin()
    {
        if (tapDiag_.open)
            tapDiagEmit(tapDiagEvidence());
        tapDiag_ = TapDiag{};
        x0::Ref pw = pawnRef();
        if (!pw.valid())
            return;
        x0::Ref a = x0::call_o(pw, L"GetInteractedActor");
        if (!a.valid() || x0::call_b(a, L"IsAlive", true))
            return;
        TapDiag &d = tapDiag_;
        d.addr = static_cast<uint64_t>(a.address());
        d.rep.actor = x0::obj_name(a);
        for (const x0::Ref &c : interList(a))
        {
            if (!c.valid())
                continue;
            const InterInfo info = interInfo(c);
            tapdiag::Comp tc{info.cls, pure::interRoleName(info.role), info.active};
            CondRead cr;
            // Calls into the game's condition objects: only while a diagnostic level is on.
            if ((x0::log_enabled(x0::LogLevel::Debug) || nola::diag::enabled()) &&
                condReadSeh(static_cast<uint64_t>(c.address()), static_cast<uint64_t>(pw.address()), cr))
            {
                tc.condN = cr.n;
                tc.condBad = cr.bad;
                tc.blocked = cr.gate;
                for (int i = 0; i < cr.bad && i < 8; ++i)
                {
                    std::string cn = x0::class_name(x0::Ref::addr(cr.badObj[i]));
                    if (!tc.bad.empty())
                        tc.bad += "+";
                    tc.bad += cn.empty() ? std::string("?") : cn;
                }
            }
            d.rep.comps.push_back(std::move(tc));
        }
        d.at = x0::now();
        d.tickMs = GetTickCount64();
        auto it = interTouch_.find(d.addr);
        if (it != interTouch_.end())
        {
            d.rep.touchS = d.at - it->second.at;
            d.rep.forcedOrder = it->second.forced;
        }
        d.dragPre = tapDiagDragging(pw, d.addr);
        d.windowPre = tapDiagWindow(pw, d.addr);
        d.open = true;
    }
    void tapDiagAfter()
    {
        if (!tapDiag_.open)
            return;
        x0::Ref pw = pawnRef();
        if (!pw.valid())
            return;
        x0::Ref ic = x0::call_o(pw, L"GetInteractedComponent");
        if (!ic.valid())
            return;
        const InterInfo info = interInfo(ic);
        tapDiag_.rep.ic = info.cls;
        tapDiag_.ic = tapdiag::firedOfRole(pure::interRoleName(info.role));
    }
    void tapDiagTick()
    {
        if (!tapDiag_.open)
            return;
        const tapdiag::Evidence ev = tapDiagEvidence();
        if (tapdiag::conclusive(ev) || x0::now() - tapDiag_.at >= kTapDiagWaitS)
            tapDiagEmit(ev);
    }
    void tapDiagObserve(bool post)
    {
        if (post)
            tapDiagAfter();
        else
            tapDiagBegin();
    }
    int setInteractionImpl(Obj o, bool on, bool allowDeadBody, bool forceOrder = false)
    {
        x0::Ref a = to_x(o);
        if (!a.valid())
            return 0;
        std::vector<x0::Ref> list = interList(a);
        if (!allowDeadBody)
        {
            int n = 0;
            for (const x0::Ref &c : list)
            {
                if (!c.valid())
                    continue;
                bool act = false;
                bool has = x0::prop<bool>(c, "bIsInteractionActive", act);
                bool owned = s2inter::stockOwned([&](const char *k) { return x0::is_a(c, W(k).c_str()); });
                if (s2inter::flip(owned, has, act, on, allowDeadBody))
                {
                    if (x0::Call(c, L"SetInteractionActive").b(L"bActive", on).run())
                        n += 1;
                }
            }
            if (n > 0)
                noteInterTouch(a, false);
            return n;
        }
        // A corpse has separate search and hold interaction components. The game leaves only the search on
        // a body that holds loot, and a tap lands on the pickup hold when that is on next to it. Enable
        // the search and switch off a hold or container prompt that is active beside it (see interPlan);
        // never switch one on. Live NPC talk/trade components are never enabled on a corpse.
        std::vector<x0::Ref> comps;
        std::vector<std::string> classes;
        std::vector<pure::InterRole> roles;
        std::vector<bool> active;
        for (const x0::Ref &c : list)
        {
            if (!c.valid())
                continue;
            const InterInfo info = interInfo(c);
            comps.push_back(c);
            classes.push_back(info.cls.empty() ? std::string("-") : info.cls);
            roles.push_back(info.role);
            active.push_back(info.active);
        }
        int ok = 0;
        std::string order;
        // An already armed corpse that has lost its search prompt: nothing of ours switches the search
        // component off, so the game did. The forced order is re-run at once (hold off, search on, hold
        // on) and the state the game did it in is recorded.
        const int searchOffBefore = on ? pure::interSearchOff(roles, active) : 0;
        const bool lost = allowDeadBody && !forceOrder && searchOffBefore > 0;
        const auto plan = pure::interPlan(roles, active, on, forceOrder || lost);
        if (lost)
        {
            const uint64_t key = static_cast<uint64_t>(a.address());
            const double t = x0::now();
            auto it = deadInterLostAt_.find(key);
            if (it == deadInterLostAt_.end() || t - it->second >= 10.0)
            {
                if (deadInterLostAt_.size() > 64)
                    deadInterLostAt_.clear();
                deadInterLostAt_[key] = t;
                bool isAlive = false;
                x0::Call ca(a, L"IsAlive");
                if (ca.run())
                    isAlive = ca.rb();
                double hp = -1.0;
                x0::Call ch(a, L"GetHP");
                if (ch.run())
                    hp = ch.rd();
                int dragOn = 0, otherOn = 0, contOn = 0;
                for (size_t i = 0; i < roles.size(); ++i)
                {
                    if (roles[i] == pure::InterRole::Drag && active[i])
                        ++dragOn;
                    else if (roles[i] == pure::InterRole::Container && active[i])
                        ++contOn;
                    else if (roles[i] == pure::InterRole::Other && active[i])
                        ++otherOn;
                }
                x0::logf(x0::LogLevel::Info,
                         "loot.inter_lost actor=%s search_off=%d drag_on=%d container_on=%d other_on=%d alive=%d "
                         "hp=%.1f",
                         lf_q(x0::obj_name(a)).c_str(), searchOffBefore, dragOn, contOn, otherOn, isAlive ? 1 : 0, hp);
            }
        }
        for (const pure::InterOp &op : plan)
        {
            if (op.slot < 0 || op.slot >= (int)comps.size())
                continue;
            if (x0::Call(comps[op.slot], L"SetInteractionActive").b(L"bActive", op.on).run())
                ok += 1;
            if (!order.empty())
                order += ",";
            order += classes[op.slot];
            order += op.on ? ":1" : ":0";
        }
        if (ok > 0)
            noteInterTouch(a, forceOrder || lost);
        // The plan enabled the search but the game left it off: the engine refuses the prompt on this body.
        if (on && searchOffBefore > 0)
        {
            int refused = 0;
            for (size_t i = 0; i < comps.size(); ++i)
            {
                if (roles[i] != pure::InterRole::Search)
                    continue;
                bool act = false;
                x0::prop<bool>(comps[i], "bIsInteractionActive", act);
                if (!act)
                    ++refused;
            }
            if (refused > 0)
                x0::log_every(x0::LogLevel::Info, "items_inter_refused", 10.0,
                              "loot.inter_refused actor=" + lf_q(x0::obj_name(a)) +
                                  " search_off=" + std::to_string(refused) + " forced=" + (forceOrder ? "1" : "0"));
        }
        if (allowDeadBody && !comps.empty() && x0::log_enabled(x0::LogLevel::Debug) &&
            (!order.empty() || ok < (int)plan.size()))
        {
            const uint64_t key = static_cast<uint64_t>(a.address());
            const double t = x0::now();
            auto it = deadInterLogAt_.find(key);
            if (forceOrder || it == deadInterLogAt_.end() || t - it->second >= 2.0)
            {
                if (deadInterLogAt_.size() > 64)
                    deadInterLogAt_.clear();
                deadInterLogAt_[key] = t;
                std::string desc;
                for (size_t i = 0; i < comps.size(); ++i)
                {
                    if (!desc.empty())
                        desc += ",";
                    desc += classes[i];
                    desc += ":";
                    desc += pure::interRoleName(roles[i]);
                    desc += active[i] ? ":1" : ":0";
                }
                x0::logf(x0::LogLevel::Debug, "loot.inter_dead actor=%s force=%d ok=%d want=%d n=%d order=%s comps=%s",
                         lf_q(x0::obj_name(a)).c_str(), forceOrder ? 1 : 0, ok, (int)plan.size(), (int)comps.size(),
                         lf_q(order.empty() ? std::string("-") : order).c_str(), lf_q(desc).c_str());
            }
        }
        return ok;
    }
    int setInteraction(Obj o, bool on) override
    {
        return setInteractionImpl(o, on, false);
    }
    int setInteractionDeadBody(Obj o, bool on, bool forceOrder = false) override
    {
        return setInteractionImpl(o, on, true, forceOrder);
    }
    bool destroyActor(Obj o) override
    {
        x0::Ref a = to_x(o);
        if (!a.valid())
            return false;
        if (x0::Call(a, L"K2_DestroyActor").run())
            return true;
        return x0::Call(a, L"SetLifeSpan").f(L"InLifespan", 0.01f).run();
    }
    int hideChildPrims(Obj o) override
    {
        x0::Ref a = to_x(o);
        if (!a.valid())
            return 0;
        int n = 0;
        // Every primitive of the actor and of the actors it carries as children, found by class rather than by
        // property name: container Blueprints do not share a mesh property. Collision and tick go off with the
        // visuals so the Blueprint has nothing left to answer a pickup with.
        for (const x0::Ref &c : artComps(a, L"PrimitiveComponent"))
        {
            if (!c.valid())
                continue;
            bool any = false;
            if (x0::Call(c, L"SetVisibility").b(L"bNewVisibility", false).b(L"bPropagateToChildren", true).run())
                any = true;
            if (x0::Call(c, L"SetHiddenInGame").b(L"NewHidden", true).b(L"bPropagateToChildren", true).run())
                any = true;
            if (x0::Call(c, L"SetSimulatePhysics").b(L"bSimulate", false).run())
                any = true;
            if (x0::Call(c, L"SetCollisionEnabled").i(L"NewType", 0).run())
                any = true;
            if (x0::Call(c, L"SetComponentTickEnabled").b(L"bEnabled", false).run())
                any = true;
            if (any)
                ++n;
        }
        return n;
    }
    std::vector<x0::Ref> compsX(const x0::Ref &a, const wchar_t *path)
    {
        x0::Ref k = x0::find_path(path);
        if (!k.valid() || !a.valid())
            return {};
        if (!x0::class_is_a(k, L"ActorComponent"))
        {
            x0::log_everyf(x0::LogLevel::Warn, "items.comps_nc", 300.0, "items.comps_not_component cls=%ls", path);
            return {};
        }
        x0::Call c(a, L"K2_GetComponentsByClass");
        c.o(L"ComponentClass", k);
        if (!c.run())
            return {};
        return c.rarr();
    }
    std::vector<Obj> comps(Obj o, const char *clsPath) override
    {
        std::vector<Obj> r;
        for (const x0::Ref &c : compsX(to_x(o), W(clsPath).c_str()))
        {
            Obj s = to_s(c);
            if (s)
                r.push_back(s);
        }
        return r;
    }
    bool compActive(Obj c, bool &out) override
    {
        x0::Ref x = to_x(c);
        if (!x.valid())
            return false;
        x0::Call k(x, L"IsActive");
        if (!k.run())
            return false;
        out = k.rb();
        return true;
    }
    bool compQuiet(Obj c, bool stopAudio) override
    {
        x0::Ref x = to_x(c);
        if (!x.valid())
            return false;
        if (stopAudio && !x0::call0(x, L"Stop"))
            return false;
        if (!x0::call0(x, L"Deactivate"))
            return false;
        if (!x0::Call(x, L"SetActive").b(L"bNewActive", false).b(L"bReset", false).run())
            return false;
        return x0::Call(x, L"SetComponentTickEnabled").b(L"bEnabled", false).run();
    }
    bool compWake(Obj c, bool activate) override
    {
        x0::Ref x = to_x(c);
        if (!x.valid())
            return false;
        if (!x0::Call(x, L"SetComponentTickEnabled").b(L"bEnabled", true).run())
            return false;
        if (activate)
            return x0::Call(x, L"SetActive").b(L"bNewActive", true).b(L"bReset", false).run();
        return true;
    }
    static void addCompUniq(std::vector<x0::Ref> &list, const x0::Ref &c)
    {
        if (!c.valid())
            return;
        for (const x0::Ref &e : list)
            if (e.address() == c.address())
                return;
        list.push_back(c);
    }
    // AArtifact subclasses disagree on which component class holds the visuals: the R12
    // diag on BP_EArtifactSoul_C / BP_FArtifactHellishHedgehog_C showed saw_m=0 nia=0 while
    // the interaction component resolved fine, so the class-path guesses below are not the
    // source of truth. Walk every ActorComponent, filter by the engine base class, and
    // follow ChildActorComponents one level deep (the visual is often a nested child actor).
    std::vector<x0::Ref> artComps(const x0::Ref &a, const wchar_t *base, int depth = 0)
    {
        std::vector<x0::Ref> list;
        if (!a.valid() || depth > 2)
            return list;
        std::vector<x0::Ref> all = compsX(a, L"/Script/Engine.ActorComponent");
        for (const x0::Ref &c : all)
        {
            if (!c.valid())
                continue;
            if (x0::is_a(c, base))
                addCompUniq(list, c);
            else if (x0::is_a(c, L"ChildActorComponent"))
                for (const x0::Ref &cc : artComps(x0::call_o(c, L"GetChildActor"), base, depth + 1))
                    addCompUniq(list, cc);
        }
        if (all.empty()) // stubs / pre-streaming: fall back to the full /Script/Engine.* class query
        {
            std::wstring fullPath =
                (base && base[0] == L'/') ? std::wstring(base) : (std::wstring(L"/Script/Engine.") + base);
            for (const x0::Ref &c : compsX(a, fullPath.c_str()))
                addCompUniq(list, c);
        }
        return list;
    }
    std::string artCompSummary(const x0::Ref &a)
    {
        std::string out;
        int n = 0;
        for (const x0::Ref &c : compsX(a, L"/Script/Engine.ActorComponent"))
        {
            if (!c.valid())
                continue;
            std::string cn = x0::class_name(c);
            if (cn.empty() || out.find(cn) != std::string::npos)
                continue;
            if (!out.empty())
                out += ",";
            out += cn;
            if (++n >= 6)
                break;
        }
        return out.empty() ? std::string("-") : out;
    }
    std::vector<x0::Ref> meshPhysComps(const x0::Ref &a)
    {
        std::vector<x0::Ref> list;
        x0::Ref propComp;
        if (x0::prop<x0::Ref>(a, "StaticMeshComponent", propComp))
            addCompUniq(list, propComp);
        if (x0::prop<x0::Ref>(a, "MeshComponent", propComp))
            addCompUniq(list, propComp);
        if (x0::prop<x0::Ref>(a, "ArtifactMesh", propComp))
            addCompUniq(list, propComp);
        std::vector<x0::Ref> prims = artComps(a, L"PrimitiveComponent");
        for (const x0::Ref &c : prims)
            if (!x0::is_a(c, L"ShapeComponent"))
                addCompUniq(list, c);
        if (list.empty())
            for (const x0::Ref &c : prims)
                addCompUniq(list, c);
        return list;
    }
    bool setArtShootable(Obj o) override
    {
        // XSpawnObjBySID mirrors keep the anomaly-field collision profile: their primitives
        // do not answer the weapon/projectile trace channel, so peers cannot shoot a dropped
        // artifact. Match a vanilla inventory drop: real physics collision that blocks every
        // channel. Pickup is distance/interaction driven, not trace driven, so looting still
        // works after this.
        x0::Ref a = to_x(o);
        if (!a.valid())
            return false;
        bool any = false;
        for (const x0::Ref &c : meshPhysComps(a))
        {
            if (x0::Call(c, L"SetCollisionEnabled").i(L"NewType", 3).run())
                any = true;
            if (x0::Call(c, L"SetCollisionResponseToAllChannels").i(L"NewResponse", 2).run())
                any = true;
            if (x0::Call(c, L"SetSimulatePhysics").b(L"bSimulate", true).run())
                any = true;
        }
        return any;
    }
    bool setArtifactPhysics(Obj o, bool on) override
    {
        x0::Ref a = to_x(o);
        if (!a.valid())
            return false;
        bool any = false;
        for (const x0::Ref &c : meshPhysComps(a))
        {
            if (on)
            {
                if (x0::Call(c, L"SetCollisionEnabled").i(L"NewType", 3).run())
                    any = true;
                if (x0::Call(c, L"SetSimulatePhysics").b(L"bSimulate", true).run())
                    any = true;
            }
            else
            {
                if (x0::Call(c, L"SetSimulatePhysics").b(L"bSimulate", false).run())
                    any = true;
                if (x0::Call(c, L"SetCollisionEnabled").i(L"NewType", 0).run())
                    any = true;
            }
        }
        return any;
    }
    bool setPhysSim(Obj o, bool on) override
    {
        x0::Ref a = to_x(o);
        if (!a.valid())
            return false;
        bool any = false;
        for (const x0::Ref &c : meshPhysComps(a))
            if (x0::Call(c, L"SetSimulatePhysics").b(L"bSimulate", on).run())
                any = true;
        return any;
    }
    bool artRevealed(Obj o, bool &out) override
    {
        out = false;
        x0::Ref a = to_x(o);
        if (!a.valid())
            return false;
        bool actorHid = false;
        if (!x0::prop<bool>(a, "bHidden", actorHid))
            actorHid = false;
        bool sawInter = false;
        bool interActive = false;
        for (const x0::Ref &c : compsX(a, L"/Script/Stalker2.ArtifactInteractableComponent"))
        {
            if (!c.valid())
                continue;
            bool act = false;
            if (x0::prop<bool>(c, "bIsInteractionActive", act))
            {
                sawInter = true;
                if (act)
                    interActive = true;
            }
        }
        bool sawMesh = false;
        bool primaryMeshVisible = false;
        auto compVisible = [&](const x0::Ref &c) {
            if (!c.valid())
                return false;
            x0::Call vis(c, L"IsVisible");
            bool compHid = false;
            return vis.run() && vis.rb() && !(x0::prop<bool>(c, "bHiddenInGame", compHid) && compHid);
        };
        auto meshVis = [&](const x0::Ref &c) {
            if (!c.valid())
                return false;
            sawMesh = true;
            return compVisible(c);
        };
        for (const char *pn : {"StaticMeshComponent", "MeshComponent", "ArtifactMesh"})
        {
            x0::Ref pc;
            if (x0::prop<x0::Ref>(a, pn, pc) && pc.valid())
            {
                primaryMeshVisible = meshVis(pc);
                break;
            }
        }
        bool sawNiagara = false;
        bool niagaraVisible = false;
        // Walk rendering primitives (MeshComponent, NiagaraComponent/FXSystemComponent,
        // custom visual PrimitiveComponents) and skip ShapeComponents/bare SceneComponents
        // so DefaultSceneRoot or trigger spheres never false-positive as revealed. Always
        // check Niagara/FX even when a named mesh property exists (mesh may be hidden while
        // Niagara is visible).
        const bool hadNamedMesh = sawMesh;
        for (const x0::Ref &c : artComps(a, L"PrimitiveComponent"))
        {
            if (!c.valid() || x0::is_a(c, L"ShapeComponent"))
                continue;
            if (x0::is_a(c, L"NiagaraComponent") || x0::is_a(c, L"FXSystemComponent") ||
                x0::is_a(c, L"ParticleSystemComponent"))
            {
                sawNiagara = true;
                if (compVisible(c))
                    niagaraVisible = true;
            }
            else if (!hadNamedMesh)
            {
                primaryMeshVisible = meshVis(c) || primaryMeshVisible;
            }
        }
        // No visible visual component (mesh or Niagara) => unrevealed, never default to visible.
        out = !actorHid && (primaryMeshVisible || niagaraVisible) && (!sawInter || interActive);
        if (nola::diag::enabled())
        {
            static std::unordered_set<uint64_t> logged;
            const uint64_t ad = static_cast<uint64_t>(a.address());
            if (logged.size() < 32 && logged.insert(ad).second)
            {
                std::string extra = (!sawMesh && !sawNiagara) ? artCompSummary(a) : std::string("-");
                x0::logf("items.art_rev_diag actor=%s hidden=%d mesh=%d saw_m=%d nia=%d inter=%d rev=%d comps=%s",
                         x0::obj_name(a).c_str(), actorHid ? 1 : 0, primaryMeshVisible ? 1 : 0, sawMesh ? 1 : 0,
                         niagaraVisible ? 1 : 0, interActive ? 1 : 0, out ? 1 : 0, extra.c_str());
            }
        }
        return sawInter || sawMesh || sawNiagara;
    }
    bool artDetectorRequired(Obj o, bool &out) override
    {
        out = true;
        x0::Ref a = to_x(o);
        return a.valid() && x0::prop<bool>(a, "bDetectorRequired", out);
    }
    bool disableMistTeleport() override
    {
        bool any = false;
        for (const x0::Ref &m : x0::all_of(L"MistAnomaly"))
        {
            if (m.valid() && x0::Call(m, L"SetTeleportationEnabled").b(L"InbTeleportationEnabled", false).run())
                any = true;
        }
        return any;
    }
    bool setArtVisible(Obj o, bool on) override
    {
        x0::Ref a = to_x(o);
        if (!a.valid())
            return false;
        bool any = false;
        // Toggle visual primitives (meshes, Niagara/FX, custom visual primitives) and lights
        // without blanking DefaultSceneRoot, trigger ShapeComponents, or AkComponents.
        std::vector<x0::Ref> vis;
        for (const x0::Ref &c : artComps(a, L"PrimitiveComponent"))
            if (c.valid() && !x0::is_a(c, L"ShapeComponent"))
                addCompUniq(vis, c);
        for (const x0::Ref &c : artComps(a, L"LightComponent"))
            if (c.valid())
                addCompUniq(vis, c);
        for (const x0::Ref &c : vis)
        {
            if (x0::Call(c, L"SetVisibility").b(L"bNewVisibility", on).b(L"bPropagateToChildren", true).run())
                any = true;
            if (x0::Call(c, L"SetHiddenInGame").b(L"NewHidden", !on).b(L"bPropagateToChildren", true).run())
                any = true;
        }
        if (!any)
        {
            if (x0::Call(a, L"SetActorHiddenInGame").b(L"bNewHidden", !on).run())
                any = true;
            static std::unordered_set<uint64_t> logged;
            const uint64_t ad = static_cast<uint64_t>(a.address());
            if (logged.size() < 32 && logged.insert(ad).second)
                x0::logf("items.art_vis_diag actor=%s comps=%d reveal=%d any=%d classes=%s", x0::obj_name(a).c_str(),
                         (int)vis.size(), on ? 1 : 0, any ? 1 : 0, artCompSummary(a).c_str());
        }
        return any;
    }
    bool detectorInHands(Obj pw, std::string &outSid) override
    {
        outSid.clear();
        x0::Ref p = to_x(pw);
        if (!p.valid())
            return false;
        static x0::FastCall fcDet;
        bool on = false;
        if (!fcDet.call_b(p, L"IsDetectorInHands", on) || !on)
            return false;
        for (const x0::Ref &sc : compsX(p, L"/Script/Engine.SkeletalMeshComponent"))
        {
            if (!sc.valid())
                continue;
            x0::Ref sk = x0::call_o(sc, L"GetSkeletalMeshAsset");
            if (!sk.valid())
                continue;
            std::string fn = x0::full_name(sk);
            for (char &ch : fn)
                if (ch >= 'A' && ch <= 'Z')
                    ch = (char)(ch - 'A' + 'a');
            if (fn.find("/weapons/items/detector") == std::string::npos && fn.find("detector") == std::string::npos)
                continue;
            if (fn.find("bear") != std::string::npos)
                outSid = "Bear";
            else if (fn.find("veles") != std::string::npos)
                outSid = "Veles";
            else if (fn.find("gilka") != std::string::npos || fn.find("sk_detector") != std::string::npos)
                outSid = "Gilka";
            else if (fn.find("echo") != std::string::npos)
                outSid = "Echo";
            else if (fn.find("oko") != std::string::npos)
                outSid = "DetectorOko";
            if (!outSid.empty())
                break;
        }
        return true;
    }
    void detectorCfgOverrides(std::vector<DetCfgOverride> &out) override
    {
        out.clear();
        for (const auto &o : x0::in::detector_cfg_overrides())
            out.push_back(DetCfgOverride{o.sid, o.hasShow, o.showRad, o.hasWork, o.workRad});
    }
    void ioUrgent(const char *why) override
    {
        x0::io_urgent(why);
    }
    void screen(const char *id, const std::string &text, double secs) override
    {
        if (id && std::strcmp(id, "lock_loot") == 0)
            x0::ui_msg(id, nola_text::tx(nola_text::T::loot_in_use), secs);
        else if (id && *id)
            x0::ui_msg(id, text, secs);
    }
    bool cameraRay(V3 &origin, V3 &dir) override
    {
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref cm;
        if (!pc.valid() || !x0::prop<x0::Ref>(pc, "PlayerCameraManager", cm) || !cm.valid())
            return false;
        x0::Vec3 o;
        x0::Rot r;
        x0::Call cl(cm, L"GetCameraLocation");
        if (!cl.run() || !cl.rv(o))
            return false;
        x0::Call cr(cm, L"GetCameraRotation");
        if (!cr.run() || !cr.rr(r))
            return false;
        constexpr double kDeg2Rad = 3.14159265358979323846 / 180.0;
        const double cp = std::cos(r.pitch * kDeg2Rad);
        const double yw = r.yaw * kDeg2Rad;
        origin = {o.x, o.y, o.z};
        dir = {cp * std::cos(yw), cp * std::sin(yw), std::sin(r.pitch * kDeg2Rad)};
        return true;
    }
    bool pawnInspectingArtifact(Obj pawn) override
    {
        x0::Ref p = to_x(pawn);
        if (!p.valid())
            return false;
        static x0::FastCall fcInsp;
        bool on = false;
        return fcInsp.call_b(p, L"IsInspectingArtifact", on) && on;
    }
    bool actorAttachedToPawn(Obj art, Obj pawn) override
    {
        x0::Ref a = to_x(art);
        if (!a.valid())
            return false;
        x0::Ref p = to_x(pawn);
        x0::Ref pc = x0::first_of(L"PlayerController");
        auto matches = [&](const x0::Ref &r) {
            return r.valid() && ((p.valid() && r.same(p)) || (pc.valid() && r.same(pc)));
        };
        return matches(x0::call_o(a, L"GetAttachParentActor")) || matches(x0::call_o(a, L"GetOwner"));
    }

    bool startNode(const std::string &sid, std::string &err) override
    {
        x0::Ref aa = x0::first_of(L"CustomConsoleManagerAA");
        if (!aa.valid())
        {
            err = "CustomConsoleManagerAA_missing";
            return false;
        }
        if (!x0::Call(aa, L"XStartQuestNodeBySID").s(L"SID", W(sid)).run())
        {
            err = "XStartQuestNodeBySID_failed";
            return false;
        }
        return true;
    }
    bool createItem(const std::string &sid, long long uid, long long n) override
    {
        x0::Ref rk = x0::first_of(L"CustomConsoleManagerRK");
        return rk.valid() && x0::Call(rk, L"XCreateItemInInventoryByID")
                                 .s(L"PrototypeID", W(sid))
                                 .i(L"ObjUID", uid)
                                 .i(L"Count", n)
                                 .f(L"Durability", 1.0f)
                                 .run();
    }
    bool spawnObj(const std::string &sid, double x, double y, double z, std::string &err) override
    {
        x0::Ref rk = x0::first_of(L"CustomConsoleManagerRK");
        if (!rk.valid())
        {
            err = "CustomConsoleManagerRK_missing";
            return false;
        }
        bool ok = x0::Call(rk, L"XSpawnObjBySID")
                      .s(L"PrototypeSID", W(sid))
                      .i(L"Rank", 1)
                      .b(L"bDestroyOnOffline", false)
                      .f(L"Px", (float)x)
                      .f(L"Py", (float)y)
                      .f(L"Pz", (float)z)
                      .f(L"Pitch", 0.f)
                      .f(L"Yaw", 0.f)
                      .f(L"Roll", 0.f)
                      .run();
        if (!ok)
            err = "XSpawnObjBySID_failed";
        return ok;
    }
    bool uiDrop(uint32_t uid, long long n) override
    {
        for (const x0::Ref &w : x0::all_of(L"InventoryNew"))
        {
            if (!w.valid() || x0::obj_name(w).rfind("Default__", 0) == 0)
                continue;
            return x0::Call(w, L"OnSplitConfirmed").i(L"ItemAmountSplitForDrop", n).raw(L"ItemUID", &uid, 4).run();
        }
        return false;
    }
    bool spawnItem(const std::string &sid, double x, double y, double z) override
    {
        x0::Ref m = x0::first_of(L"CustomConsoleManagerBuild");
        return m.valid() && x0::Call(m, L"XSpawnItemInCoordinatesBySID")
                                .s(L"ItemPrototypeSID", W(sid))
                                .f(L"Px", (float)x)
                                .f(L"Py", (float)y)
                                .f(L"Pz", (float)z)
                                .run();
    }
    bool killUid(long long uid) override
    {
        x0::Ref m = x0::first_of(L"CustomConsoleManagerDC");
        return m.valid() && x0::Call(m, L"XKillNpcByUID").i(L"NpcUID", uid).run();
    }
    bool setUnkillable(long long uid, bool on) override
    {
        x0::Ref m = x0::first_of(L"CustomConsoleManagerBuild");
        return m.valid() &&
               x0::Call(m, L"XSetEntityUnkillableByUID").i(L"EntityUID", uid).b(L"bGodModeState", on).run();
    }
    bool destroyModel(long long uid) override
    {
        x0::Ref m = x0::first_of(L"CustomConsoleManagerAI2");
        return m.valid() && x0::Call(m, L"XDestroyModel").i(L"UID", uid).run();
    }

    bool isOwnBody(Obj o) override
    {
        x0::Ref x = to_x(o);
        return x.valid() && m01::is_own_body(x);
    }
    Obj targetPawn() override
    {
        return to_s(m01::target());
    }
    Obj puppetPawn() override
    {
        return to_s(m01::puppet());
    }
    bool bodySpawning() override
    {
        return m01::spawn_pending();
    }
    std::string worldKey() override
    {
        x0::Ref pw = pawnRef();
        if (!pw.valid())
            return std::string();
        const uint64_t addr = pw.address();
        const int32_t ser = pw.serial;
        const uint64_t ep = x0::local_world_epoch();
        if (addr != wkAddr_ || ser != wkSerial_ || ep != wkEpoch_ || wkStr_.empty())
        {
            wkAddr_ = addr;
            wkSerial_ = ser;
            wkEpoch_ = ep;
            char buf[64];
            int n =
                std::snprintf(buf, sizeof buf, "%llu|%d|%llu", (unsigned long long)addr, ser, (unsigned long long)ep);
            wkStr_.assign(buf, n > 0 ? (size_t)n : 0);
        }
        return wkStr_;
    }
    bool worldOpen() override
    {
        return m01::body_gate();
    }
    bool storyNpc(Obj o) override
    {
        x0::Ref x = to_x(o);
        if (!x.valid())
            return false;
        if (!x0::port(x0::Mod::lock))
            return true;
        return !s2m_lock::story_guid(x).empty();
    }
    std::optional<long long> npcUid(uint64_t, const std::string &) override
    {
        return std::nullopt;
    }
    bool natOn() override
    {
        return true;
    }
    bool natDead(const std::string &hid) override
    {
        try
        {
            return s2nat::dead(hid);
        }
        catch (...)
        {
            return false;
        }
    }
    bool natCorpse(const std::string &hid, V3 &out) override
    {
        try
        {
            double x = 0, y = 0, z = 0;
            if (!s2nat::corpse(hid, x, y, z))
                return false;
            out = V3{x, y, z};
            return true;
        }
        catch (...)
        {
            return false;
        }
    }
    std::string lkHold(const std::string &slot, const std::string &key, double age, double lease, double hmax) override
    {
        try
        {
            return s2nat::lk_hold(slot, key, age, lease, hmax);
        }
        catch (...)
        {
            return key;
        }
    }
    int lkOff(uint64_t addr, int on, double lease) override
    {
        try
        {
            return s2nat::lk_off(addr, on, lease);
        }
        catch (...)
        {
            return 0;
        }
    }
    std::optional<double> clSwap(const std::string &hid, uint64_t loot, uint64_t src) override
    {
        try
        {
            int mism = -1;
            if (!s2nat::cl_swap(hid, loot, src, mism))
                return std::nullopt;
            return (double)mism;
        }
        catch (...)
        {
            return std::nullopt;
        }
    }
    void clSwapTick() override
    {
        try
        {
            s2nat::cl_swap_tick();
        }
        catch (...)
        {
            x0::log_every(x0::LogLevel::Error, "items_x0_clswap", 10.0,
                          "items.nat_err ok=0 act=cl_swap_tick err=exception");
        }
    }
    bool removeItem(Obj o, const std::string &sid, long long n, long long &removed) override
    {
        removed = 0;
        if (n <= 0)
            return true;
        if (rmNative() != 1)
            return false;
        x0::Ref x = to_x(o);
        if (!x.valid())
            return false;
        std::wstring w = W(sid);
        int out = 0;
        if (!rmSeh(static_cast<uintptr_t>(x.address()), w.c_str(), (int)w.size() + 1,
                   (int)std::min<long long>(n, 1000000), out))
            return false;
        removed = out;
        return true;
    }
    uint64_t natBody(const std::string &hid, int &st) override
    {
        st = 0;
        try
        {
            return s2nat::body(hid, st);
        }
        catch (...)
        {
            x0::log_every(x0::LogLevel::Error, "items_x0_natbody", 10.0,
                          "items.nat_err ok=0 act=nat_body err=exception");
            return 0;
        }
    }
    void natClOwn(uint64_t a, bool on) override
    {
        try
        {
            s2nat::cl_own(a, on ? 1 : 0);
        }
        catch (...)
        {
            x0::log_every(x0::LogLevel::Error, "items_x0_clown", 10.0, "items.nat_err ok=0 act=cl_own err=exception");
        }
    }
    void gcFeed(int mode, const std::vector<uint64_t> &keep) override
    {
        s2m_cgc::feed(mode, keep);
    }
    void natGcKeep(std::vector<uint64_t> &keep) override
    {
        try
        {
            s2nat::gc_keep(keep);
        }
        catch (...)
        {
            x0::log_every(x0::LogLevel::Error, "items_x0_gckeep", 10.0, "items.nat_err ok=0 act=gc_keep err=exception");
        }
    }
    std::string gcStat() override
    {
        return s2m_cgc::stat();
    }
    bool qiCorpse(Obj corpse, const std::string &id) override
    {
        if (!x0::port(x0::Mod::quest))
            return false;
        x0::Ref x = to_x(corpse);
        return x.valid() && s2m_quest::qi_corpse(x.address(), id);
    }
    bool qiHostKeep(const std::string &id, Obj pawn) override
    {
        if (!x0::port(x0::Mod::quest))
            return false;
        x0::Ref x = to_x(pawn);
        return x.valid() && s2m_quest::qi_host_keep(id, x.address());
    }
    bool isLiveQuest(const std::string &sid) override
    {
        uint64_t ep = x0::local_world_epoch();
        if (ep != liveQuestEpoch_)
        {
            liveQuestEpoch_ = ep;
            liveQuestSids_.clear();
        }
        return liveQuestSids_.count(sid) != 0 ||
               (x0::port(x0::Mod::quest) && s2m_quest::qi_table_on() && s2m_quest::is_quest_item(sid));
    }

    bool mc() override
    {
        return x0::max_clients() > 1 && (x0::is_host() ? x0::hub() : x0::roster().on);
    }
    int views() override
    {
        return x0::views();
    }
    int viewPid(int v) override
    {
        return x0::view_pid(v);
    }
    int myPid() override
    {
        return x0::my_pid();
    }
    bool partV(const char *tag, std::string &out, int v) override
    {
        return x0::rpart(tag, out, v);
    }
    bool remoteV(int v, double &x, double &y, double &recv) override
    {
        const x0::Snap &s = x0::remote(v);
        if (!s.ok || !s.has_pos || s.recv < 0)
            return false;
        x = s.x;
        y = s.y;
        recv = s.recv;
        return true;
    }
    bool remoteV3(int v, double &x, double &y, double &z, double &recv) override
    {
        const x0::Snap &s = x0::remote(v);
        if (!s.ok || !s.has_pos || s.recv < 0)
            return false;
        x = s.x;
        y = s.y;
        z = s.z;
        recv = s.recv;
        return true;
    }
    int viewSessions(int v) override
    {
        return x0::peer(v).sessions;
    }
    bool remoteDetector(int view, std::string &outSid) override
    {
        return m01::remote_detector(view, outSid);
    }
    void setDeadMarkers(const std::vector<DeadMark> &marks) override
    {
        std::vector<s2m_pcompass::DeadMark> out;
        out.reserve(marks.size());
        for (const auto &m : marks)
            out.push_back({m.key, m.x, m.y, m.z, m.localUid});
        s2m_pcompass::set_dead_markers(out);
    }
    std::vector<Obj> invWidgets() override
    {
        std::vector<Obj> r;
        for (const x0::Ref &x : x0::all_of(L"InventoryNew", 0.0))
        {
            if (!x.valid() || x0::obj_name(x).rfind("Default__", 0) == 0)
                continue;
            Obj o = to_s(x);
            if (o)
                r.push_back(o);
        }
        return r;
    }
    uint64_t invKeyGen() override
    {
        return invKeyGen_;
    }
    uintptr_t widgetCtr(Obj widget) override
    {
        if (ctNative() != 1 || !s2x_isn::ready())
            return 0;
        x0::Ref x = to_x(widget);
        if (!x.valid())
            return 0;
        return ctOf(static_cast<uintptr_t>(x.address()), inv_where_id(InvWhere::Container));
    }
    bool restoreSuppress() override
    {
        return s2m_vault::restore_suppress_active();
    }
    std::string peerId() override
    {
        return x0::peer().id;
    }
    std::string campaign() override
    {
        return x0::port(x0::Mod::quest) ? s2m_quest::camp_id() : std::string();
    }
    bool cuOn() override
    {
        return x0::port(x0::Mod::save) && x0::port(x0::Mod::quest);
    }
    s2m_save::QState *cuQ() override
    {
        return &s2m_save::qs();
    }
    std::map<std::string, int> *cuApplied() override
    {
        return &s2m_save::applied();
    }
    int cuApply(const std::string &ev) override
    {
        s2m_quest::Applied a = s2m_quest::quest_apply_ev(ev, false);
        if (!a.ok)
            return -2;
        return a.r;
    }
    bool cuRbReady() override
    {
        return s2m_quest::rb_ready();
    }
    void cuRbDone(const std::string &why) override
    {
        s2m_quest::rb_done(why);
    }
};

XEnv g_env;

bool on()
{
    return x0::port(x0::Mod::items);
}
} // namespace

bool s2m_items_host_quest_ground(const x0::Ref &actor)
{
    return on() && s2m_items::hostQuestGround(g_env.to_s(actor));
}

X0_MODULE(items)
{
    s2m_items::bind(&g_env);
    x0::every(x0::Mod::items, "itemsFrame", x0::Rate::frame, [] {
        if (on())
            s2m_items::frameTick();
    });
    x0::every(x0::Mod::items, "itemsT100", x0::Rate::t100, [] {
        X0_ASSERT_GAME_THREAD_AT("items.t100");
        if (on())
        {
            s2m_items::tick100();
            g_env.tapDiagTick();
        }
    });
    s2m_ixtap::set_observer([](bool post, const std::string &) {
        if (on())
            g_env.tapDiagObserve(post);
    });
    x0::every(x0::Mod::items, "itemsT1000", x0::Rate::t1000, [] {
        g_env.prune();
        if (on() && s2m_save::lootSids().empty() && !s2m_items::lootSids().empty())
            s2m_save::setLootSids(s2m_items::lootSids());
    });
    x0::key(x0::Mod::items, 'G', [] { g_env.latch(); });
    x0::key(x0::Mod::items, 'I', [] { g_env.bumpInvKey(); });
    x0::key(x0::Mod::items, VK_TAB, [] { g_env.bumpInvKey(); });
    x0::key(x0::Mod::items, 'F', [] {
        g_env.bumpInvKey();
        if (on())
            s2m_items::onInteractKey();
    });
    s2m::damage::links().item_take = [](const std::string &sid) {
        return on() && s2m_items::itemRemove("P", sid, "1", "");
    };
    s2m::damage::links().item_give = [](const std::string &sid) { return on() && g_env.createItem(sid, 0, 1); };
    s2m::damage::links().item_refresh = [] { return on() ? s2m_items::refreshUI() : std::string("items off"); };
    s2m_quest::hooks().campaign_rotated = [] {
        if (on())
            s2m_items::campaignRotated();
    };
    x0::on_role(x0::Mod::items, [](const std::string &, const std::string &) {
        if (on())
            s2m_items::roleChanged();
    });
    x0::own_tag(x0::Mod::items, "K", [] { return s2m_items::outK(); });
    x0::own_tag(x0::Mod::items, "X", [] { return s2m_items::outLoot(); });
    for (const char *t : {"C", "R", "Q", "T"})
        x0::own_tag(x0::Mod::items, t, [] { return std::string(); });
    x0::own_tag(x0::Mod::items, "G", [] { return s2m_items::outGround(); });
    x0::own_tag(x0::Mod::items, "GT", [] { return s2m_items::outGroundT(); });
    x0::own_tag(x0::Mod::items, "U", [] { return s2m_items::outU(); });
    x0::own_tag(x0::Mod::items, "Y", [] { return s2m_items::outStash(); });
    x0::own_tag(x0::Mod::items, "YL", [] { return std::string(); });
    x0::own_tag(x0::Mod::items, "AL", [] { return s2m_items::outArt(); });
    x0::own_tag(x0::Mod::items, "AR", [] { return s2m_items::outArtAR(); });
    x0::own_tag(x0::Mod::items, "CL", [] { return s2m_items::outCl(); });
    for (const char *t : {"CO", "CLT", "CLX"})
        x0::own_tag(x0::Mod::items, t, [] { return std::string(); });
    x0::own_tag(x0::Mod::items, "KH", [] { return s2m_items::outKH(); });
    x0::own_tag(x0::Mod::items, "GH", [] { return s2m_items::outGH(); });
    x0::own_tag(x0::Mod::items, "GC", [] { return s2m_items::outGC(); });
    x0::own_tag(x0::Mod::items, "GR", [] { return s2m_items::outGR(); });
    x0::own_tag(x0::Mod::items, "UR", [] { return s2m_items::outUR(); });
    x0::own_tag(x0::Mod::items, "IDR", [] { return s2m_items::outIDR(); });
    x0::own_tag(x0::Mod::items, "IDM", [] { return s2m_items::outIDM(); });
    x0::own_tag(x0::Mod::items, "IDS", [] { return s2m_items::outIDS(); });
    x0::own_tag(x0::Mod::items, "IDU", [] { return s2m_items::outIDU(); });
    x0::own_tag(x0::Mod::items, "YR", [] { return s2m_items::outYR(); });
    x0::own_tag(x0::Mod::items, "CLH", [] { return s2m_items::outCLH(); });
    m01::add_own_check(x0::Mod::items, [](const x0::Ref &r) { return on() && s2m_items::isLootBody(g_env.to_s(r)); });
    m01::Ext &ex = m01::ext();
    ex.loot_pending = [] { return on() && s2m_items::lootPending(); };
    ex.loot_body = [](const x0::Ref &r) { return on() && s2m_items::isLootBody(g_env.to_s(r)); };
    ex.loot_reshow = [](const x0::Ref &r) {
        if (on())
            s2m_items::lootReshow(g_env.to_s(r));
    };
    x0::status(x0::Mod::items, [] {
        return s2m_items::status() + s2m_items::statusExtra() + " cl_nt_skip=" + std::to_string(g_env.clNtSkip_);
    });
    x0::cmd(x0::Mod::items, "idropnow", [](const std::vector<std::string> &a) {
        return a.size() >= 3 ? s2m_items::idropNow(a[1], std::atoll(a[2].c_str())) : std::string("idropnow <sid> <n>");
    });
    x0::cmd(x0::Mod::items, "items", [](const std::vector<std::string> &) { return s2m_items::status(); });
}

extern "C" bool s2m_items_open_stash(uintptr_t *outCtr, uint64_t *outWidget)
{
    if (outCtr)
        *outCtr = 0;
    if (outWidget)
        *outWidget = 0;
    if (ctNative() != 1 || !s2x_isn::ready())
        return false;
    return s2m_items::openStash(outCtr, outWidget);
}

extern "C" bool s2m_items_refresh_widget(uint64_t widgetAddr)
{
    if (!widgetAddr || ctNative() != 1)
        return false;
    return ctRefreshSeh(static_cast<uintptr_t>(widgetAddr));
}
