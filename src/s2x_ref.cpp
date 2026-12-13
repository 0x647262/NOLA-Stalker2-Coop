#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include "nola_seh.h"
#include <Windows.h>
#include "s2x_int.h"
#include "s2x_hot_reg.h"
#include "s2n_peframe.h"
#include "nola_diag.h"
#include "nola_strmap.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <unordered_map>
#include <unordered_set>

#include <DynamicOutput/DynamicOutput.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>
#include <Unreal/FField.hpp>
#include <Unreal/FMemory.hpp>
#include <Unreal/FString.hpp>
#include <Unreal/NameTypes.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectArray.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <Unreal/UnrealFlags.hpp>

using namespace RC;
using namespace RC::Unreal;

namespace x0::in
{
static uint64_t name_key(const FName &n)
{
    return (uint64_t)n.GetComparisonIndex().ToUnstableInt() | ((uint64_t)n.GetNumber() << 32);
}

static int seh_obj_meta(const UObject *o, int32_t *idxOut, bool *destroyingOut, bool *notLoadedOut)
{
    __try
    {
        UObject *mo = const_cast<UObject *>(o);
        if (idxOut)
            *idxOut = mo->GetInternalIndex();
        if (destroyingOut)
            *destroyingOut = mo->HasAnyFlags(static_cast<EObjectFlags>(0x18000));
        if (notLoadedOut)
            *notLoadedOut = !mo->GetClassPrivate() || mo->HasAnyFlags(static_cast<EObjectFlags>(0x1B400)) ||
                            (mo->HasAnyFlags(static_cast<EObjectFlags>(0x80000)) &&
                             !mo->HasAnyFlags(static_cast<EObjectFlags>(0x200000)));
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}

static SlotView slot(int32_t idx)
{
    SlotView s;
    if (idx < 0 || idx >= FUObjectArray::GetNumElements())
        return s;
    FUObjectItem *it = FUObjectArray::IndexToObject(idx);
    if (!it)
        return s;
    UObject *o = it->GetUObject();
    if (!o)
        return s;
    s.ok = true;
    s.obj = o;
    s.serial = it->GetSerialNumber();
    bool destroying = false;
    s.dead = it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21))) ||
             !seh_obj_meta(o, nullptr, &destroying, nullptr) || destroying;
    if (s.dead)
        return s;
    s.cls = o->GetClassPrivate();
    s.name = name_key(o->GetNamePrivate());
    return s;
}

static Ref weak_ref(const uint8_t *d)
{
    Ref r;
    int32_t wi = *reinterpret_cast<const int32_t *>(d);
    int32_t ws = *reinterpret_cast<const int32_t *>(d + 4);
    if (ws == 0)
        return r;
    SlotView s = slot(wi);
    if (!s.ok || s.serial != ws || s.dead || !s.cls)
        return r;
    r.idx = wi;
    r.raw = const_cast<void *>(s.obj);
    r.serial = ws;
    r.name = s.name;
    return r;
}

static int seh_pe(UObject *o, UFunction *f, void *p)
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        o->ProcessEvent(f, p);
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return 0;
    }
}

constexpr uint32_t kRefDumpMaxProps = 64;
constexpr uint32_t kRefDumpMaxFns = 64;
constexpr uint32_t kRefDumpMaxSupers = 8;
constexpr uint32_t kRefDumpScanCap = 4096;
constexpr size_t kRefDumpNameCap = 96;

// Fixed-size output rows for ref_dump_class; the walk never hands back pointers into UE memory.
struct RefDumpProp
{
    wchar_t name[kRefDumpNameCap];
    wchar_t type[kRefDumpNameCap];
    int32_t off;
    int32_t size;
};

struct RefDumpFn
{
    wchar_t name[kRefDumpNameCap];
    uint32_t params;
};

struct RefDumpWalk
{
    wchar_t full[kRefDumpNameCap * 2];
    wchar_t chain[kRefDumpMaxSupers][kRefDumpNameCap];
    uint32_t nChain = 0;
    bool chainTruncated = false;
    RefDumpProp props[kRefDumpMaxProps];
    uint32_t nProps = 0;
    uint32_t propsTotal = 0;
    RefDumpFn fns[kRefDumpMaxFns];
    uint32_t nFns = 0;
    uint32_t fnsTotal = 0;
};

template <size_t N> void ref_dump_copy(wchar_t (&dst)[N], const std::wstring &src)
{
    const size_t n = std::min(src.size(), N - 1);
    std::memcpy(dst, src.data(), n * sizeof(wchar_t));
    dst[n] = L'\0';
}

// Pointer walk over one UStruct's own properties and functions; only called from seh_ref_dump_walk.
static void ref_dump_fields_of(UStruct *s, RefDumpWalk *w)
{
    uint32_t scanned = 0;
    for (FProperty *p : TFieldRange<FProperty>(s, EFieldIterationFlags::IncludeDeprecated))
    {
        if (++scanned > kRefDumpScanCap)
            break;
        ++w->propsTotal;
        if (w->nProps >= kRefDumpMaxProps)
            continue;
        RefDumpProp &row = w->props[w->nProps++];
        ref_dump_copy(row.name, std::wstring(p->GetName()));
        ref_dump_copy(row.type, std::wstring(p->GetClass().GetFName().ToString()));
        row.off = p->GetOffset_Internal();
        row.size = static_cast<int32_t>(p->GetSize());
    }
    scanned = 0;
    for (UFunction *f : TFieldRange<UFunction>(s, EFieldIterationFlags::IncludeDeprecated))
    {
        if (++scanned > kRefDumpScanCap)
            break;
        ++w->fnsTotal;
        if (w->nFns >= kRefDumpMaxFns)
            continue;
        RefDumpFn &row = w->fns[w->nFns++];
        ref_dump_copy(row.name, std::wstring(f->GetName()));
        row.params = 0;
        for (FProperty *q : TFieldRange<FProperty>(f, EFieldIterationFlags::IncludeDeprecated))
        {
            if (q->GetPropertyFlags() & CPF_Parm)
                ++row.params;
        }
    }
}

// noinline: keeps this walk's std::wstring temporaries out of seh_ref_dump_walk's __try frame.
__declspec(noinline) static void ref_dump_walk_chain(UStruct *top, RefDumpWalk *w)
{
    ref_dump_copy(w->full, std::wstring(top->GetFullName()));
    UStruct *s = top;
    for (; s && w->nChain < kRefDumpMaxSupers; s = s->GetSuperStruct())
    {
        ref_dump_copy(w->chain[w->nChain++], std::wstring(s->GetName()));
        ref_dump_fields_of(s, w);
    }
    w->chainTruncated = s != nullptr;
}

// SEH boundary for ref_dump_class: the __try body is a single call, so no C++ object with a destructor sits in this
// frame.
static int seh_ref_dump_walk(UStruct *top, RefDumpWalk *w)
{
    __try
    {
        ref_dump_walk_chain(top, w);
        return 1;
    }
    __except (NOLA_SEH_FILTER("ref_dump_class"))
    {
        return 0;
    }
}

enum class PropKind : uint8_t
{
    other = 0,
    bool_p,
    float_p,
    double_p,
    obj_p,
    weak_p,
    str_p,
    name_p
};

static PropKind prop_kind(FProperty *p)
{
    if (!p)
        return PropKind::other;
    static std::unordered_map<uint64_t, PropKind> cache;
    FName cn = p->GetClass().GetFName();
    uint64_t c = name_key(cn);
    auto it = cache.find(c);
    if (it != cache.end())
        return it->second;
    std::wstring nm(cn.ToString());
    PropKind k = PropKind::other;
    if (nm == L"BoolProperty")
        k = PropKind::bool_p;
    else if (nm == L"FloatProperty")
        k = PropKind::float_p;
    else if (nm == L"DoubleProperty")
        k = PropKind::double_p;
    else if (nm == L"WeakObjectProperty")
        k = PropKind::weak_p;
    else if (nm == L"ObjectProperty" || nm == L"ObjectPtrProperty" || nm == L"ClassProperty")
        k = PropKind::obj_p;
    else if (nm == L"StrProperty")
        k = PropKind::str_p;
    else if (nm == L"NameProperty")
        k = PropKind::name_p;
    cache.emplace(c, k);
    return k;
}

struct Hook
{
    Mod m;
    std::wstring path;
    bool post;
    std::function<void(const Ref &)> cb;
    bool done = false;
    double next = 0, wait = 1;
    int tries = 0;
    int errs = 0;
    bool off = false;
};
static std::deque<Hook> &hooks()
{
    static std::deque<Hook> h;
    return h;
}
static std::mutex g_hmu;
static std::vector<std::pair<int, Ref>> g_hq;
static int64_t g_hdrop = 0;

using nola::lf_q;

static void hook_fire(UnrealScriptFunctionCallableContext &ctx, void *data)
{
    int id = (int)(intptr_t)data;
    Ref r = Ref::of(ctx.Context);
    std::lock_guard<std::mutex> g(g_hmu);
    if (g_hq.size() >= 4096)
    {
        if (++g_hdrop == 1)
            log(LogLevel::Warn, "ref.hook_drop why=queue_overflow cap=4096");
        return;
    }
    g_hq.push_back({id, r});
}

void hooks_tick()
{
    double t = now();
    auto &H = hooks();
    for (size_t i = 0; i < H.size(); ++i)
    {
        Hook &h = H[i];
        if (h.done || t < h.next)
            continue;
        if (!port(h.m) && h.m != Mod::x0)
            continue;
        UFunction *f = UObjectGlobals::StaticFindObject<UFunction *>(nullptr, nullptr, h.path);
        if (!f)
        {
            constexpr int kMaxHookTries = 8;
            if (++h.tries >= kMaxHookTries)
            {
                h.done = true;
                h.off = true;
                logf(LogLevel::Warn, "ref.hook_giveup mod=%s path=%s tries=%d", mod_name(h.m),
                     lf_q(w2u(h.path)).c_str(), h.tries);
                continue;
            }
            h.next = t + h.wait;
            h.wait = std::min(h.wait * 2, 30.0);
            continue;
        }
        UnrealScriptFunctionCallable none = [](UnrealScriptFunctionCallableContext &, void *) {};
        UnrealScriptFunctionCallable fire = [](UnrealScriptFunctionCallableContext &c, void *d) { hook_fire(c, d); };
        x0::hot::ufn(f,
                     UObjectGlobals::RegisterHook(f, h.post ? none : fire, h.post ? fire : none, (void *)(intptr_t)i));
        h.done = true;
        logf("ref.hook_reg mod=%s phase=%s path=%s", mod_name(h.m), h.post ? "post" : "pre", lf_q(w2u(h.path)).c_str());
    }
    std::vector<std::pair<int, Ref>> q;
    {
        std::lock_guard<std::mutex> g(g_hmu);
        q.swap(g_hq);
    }
    for (auto &[id, r] : q)
    {
        if (id < 0 || id >= (int)H.size())
            continue;
        Hook &h = H[id];
        if (!port(h.m) && h.m != Mod::x0)
            continue;
        sched().guard("hook", h.m, h.errs, h.off, [&] { h.cb(r); });
    }
}
} // namespace x0::in

namespace x0
{
using namespace x0::in;

Ref Ref::of(const UObject *o)
{
    Ref r;
    if (!o)
        return r;
    int32_t i = -1;
    if (!seh_obj_meta(o, &i, nullptr, nullptr))
        return r;
    SlotView s = slot(i);
    if (!s.ok || s.obj != o || s.dead || !s.cls)
        return r;
    r.idx = i;
    r.raw = const_cast<UObject *>(o);
    r.serial = s.serial;
    r.name = s.name;
    return r;
}
Ref Ref::addr(uint64_t a)
{
    if (a < 0x10000)
        return Ref{};
    return of(reinterpret_cast<const UObject *>(a));
}
UObject *Ref::get() const
{
    if (!raw || idx < 0)
        return nullptr;
    return ref_check(*this, slot(idx)) ? static_cast<UObject *>(raw) : nullptr;
}

namespace
{
template <class V> using WMap = nola::WStrMap<V>;
template <class V> using SMap = nola::StrMap<V>;

struct AllEnt
{
    std::vector<Ref> refs;
    double at = -1e9;
};
WMap<AllEnt> &all_cache()
{
    static WMap<AllEnt> m;
    return m;
}
struct FirstEnt
{
    Ref r;
    double miss = -1e9;
};
WMap<FirstEnt> &first_cache()
{
    static WMap<FirstEnt> m;
    return m;
}
WMap<std::pair<Ref, double>> &path_cache()
{
    static WMap<std::pair<Ref, double>> m;
    return m;
}
std::unordered_map<const void *, WMap<bool>> &is_a_cache()
{
    static std::unordered_map<const void *, WMap<bool>> m;
    return m;
}
struct FindStat
{
    int64_t calls = 0, hits = 0, last_n = 0;
    double ms = 0, max_ms = 0;
};
WMap<FindStat> &find_stats()
{
    static WMap<FindStat> m;
    return m;
}
FindStat &find_stat(std::wstring_view cls)
{
    auto &m = find_stats();
    auto it = m.find(cls);
    if (it == m.end())
        it = m.emplace(std::wstring(cls), FindStat{}).first;
    return it->second;
}
int64_t g_findCalls = 0, g_findHits = 0;
double g_findMs = 0, g_findMaxMs = 0;
void note_find_hit(std::wstring_view cls)
{
    ++g_findHits;
    ++find_stat(cls).hits;
}
void note_find_miss(std::wstring_view cls, double ms, size_t n)
{
    ++g_findCalls;
    g_findMs += ms;
    if (ms > g_findMaxMs)
        g_findMaxMs = ms;
    auto &fs = find_stat(cls);
    ++fs.calls;
    fs.ms += ms;
    if (ms > fs.max_ms)
        fs.max_ms = ms;
    fs.last_n = (int64_t)n;
    if (ms >= 5.0 && nola::diag::enabled())
    {
        const std::string k = x0::in::w2u(cls);
        nola::diag::note("PERF|findall|" + k, "slow", now(), [&] {
            char b[160];
            std::snprintf(b, sizeof b, "ref.findall_slow cls=%s ms=%.2f count=%zu", k.c_str(), ms, n);
            return std::string(b);
        });
    }
}
bool is_cdo(UObject *o)
{
    return o->HasAnyFlags(static_cast<EObjectFlags>(0x00000010));
}
} // namespace

std::vector<Ref> all_of(const wchar_t *cls, double ttl_s)
{
    if (ttl_s < 0)
        ttl_s = fd("x0ttl", 1.0);
    std::wstring_view cv(cls);
    auto &ac = all_cache();
    auto ait = ac.find(cv);
    if (ait == ac.end())
        ait = ac.emplace(std::wstring(cv), AllEnt{}).first;
    auto &e = ait->second;
    double t = now();
    if (t - e.at >= ttl_s)
    {
        e.at = t;
        e.refs.clear();
        std::vector<UObject *> v;
        auto c0 = std::chrono::steady_clock::now();
        UObjectGlobals::FindAllOf(std::wstring(cv), v);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        note_find_miss(cv, ms, v.size());
        e.refs.reserve(v.size());
        for (UObject *o : v)
            if (o && !is_cdo(o))
            {
                Ref r = Ref::of(o);
                if (r.raw)
                    e.refs.push_back(r);
            }
        return e.refs;
    }
    note_find_hit(cv);
    std::vector<Ref> out;
    out.reserve(e.refs.size());
    for (auto &r : e.refs)
        if (r.get())
            out.push_back(r);
    return out;
}
std::vector<Ref> all_of_any(const wchar_t *const *cls, size_t n, double ttl_s)
{
    if (!cls || n == 0)
        return {};
    if (ttl_s < 0)
        ttl_s = fd("x0ttl", 1.0);
    double t = now();
    AllEnt *cache_ent = nullptr;
    if (ttl_s > 0)
    {
        std::wstring key;
        key.push_back(L'\x1f');
        for (size_t i = 0; i < n; ++i)
        {
            if (cls[i])
                key.append(cls[i]);
            key.push_back(L'\x1f');
        }
        auto &ac = all_cache();
        auto ait = ac.find(key);
        if (ait == ac.end())
            ait = ac.emplace(std::move(key), AllEnt{}).first;
        cache_ent = &ait->second;
        if (t - cache_ent->at < ttl_s)
        {
            if (cls[0])
                note_find_hit(cls[0]);
            std::vector<Ref> out;
            out.reserve(cache_ent->refs.size());
            for (auto &r : cache_ent->refs)
                if (r.get())
                    out.push_back(r);
            return out;
        }
    }
    std::vector<Ref> out;
    std::vector<UObject *> v;
    std::unordered_set<UObject *> seen;
    for (size_t i = 0; i < n; ++i)
    {
        if (!cls[i] || !cls[i][0])
            continue;
        v.clear();
        auto c0 = std::chrono::steady_clock::now();
        UObjectGlobals::FindAllOf(std::wstring(cls[i]), v);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        note_find_miss(cls[i], ms, v.size());
        for (UObject *o : v)
        {
            if (!o || is_cdo(o))
                continue;
            if (n > 1 && !seen.insert(o).second)
                continue;
            Ref r = Ref::of(o);
            if (r.raw)
                out.push_back(r);
        }
    }
    if (cache_ent)
    {
        cache_ent->at = t;
        cache_ent->refs = out;
    }
    return out;
}
Ref first_of(const wchar_t *cls)
{
    std::wstring_view cv(cls);
    auto &fc = first_cache();
    auto fit = fc.find(cv);
    if (fit == fc.end())
        fit = fc.emplace(std::wstring(cv), FirstEnt{}).first;
    auto &e = fit->second;
    if (e.r.get())
        return e.r;
    double t = now();
    if (t - e.miss < 0.5)
        return Ref{};
    UObject *o = UObjectGlobals::FindFirstOf(std::wstring(cv));
    Ref r = (o && !is_cdo(o)) ? Ref::of(o) : Ref{};
    if (o && !r.raw)
    {
        std::vector<UObject *> v;
        auto c0 = std::chrono::steady_clock::now();
        UObjectGlobals::FindAllOf(std::wstring(cv), v);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        note_find_miss(cv, ms, v.size());
        for (UObject *cur : v)
        {
            if (!cur || is_cdo(cur))
                continue;
            r = Ref::of(cur);
            if (r.raw)
                break;
        }
    }
    e.r = r;
    if (!e.r.raw)
        e.miss = t;
    return e.r;
}
bool uobj_ready(const void *uobj)
{
    if (!uobj)
        return false;
    const UObject *o = static_cast<const UObject *>(uobj);
    int32_t idx = -1;
    bool notLoaded = true;
    if (!seh_obj_meta(o, &idx, nullptr, &notLoaded) || notLoaded)
        return false;
    if (idx < 0 || idx >= FUObjectArray::GetNumElements())
        return false;
    FUObjectItem *it = FUObjectArray::IndexToObject(idx);
    if (!it || it->GetUObject() != o)
        return false;
    constexpr int32_t kBadInternal = static_cast<int32_t>(0xBC700000u);
    if (it->HasAnyFlags(static_cast<EInternalObjectFlags>(kBadInternal)))
        return false;
    return true;
}
bool asset_ready(const Ref &r)
{
    UObject *o = r.get();
    return o != nullptr && uobj_ready(o);
}
PathState find_path_state(const wchar_t *path, Ref &out)
{
    out.reset();
    if (!path || !*path)
        return PathState::Absent;
    std::wstring_view pv(path);
    auto &pc = path_cache();
    auto pit = pc.find(pv);
    if (pit == pc.end())
        pit = pc.emplace(std::wstring(pv), std::pair<Ref, double>{Ref{}, -1e9}).first;
    auto &e = pit->second;
    if (UObject *cached = e.first.get())
    {
        if (uobj_ready(cached))
        {
            out = e.first;
            return PathState::Ready;
        }
        e.first.reset();
    }
    UObject *o = UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr, std::wstring(pv));
    if (!o)
        return PathState::Absent;
    if (!uobj_ready(o))
        return PathState::InFlight;
    Ref r = Ref::of(o);
    if (!r.raw)
        return PathState::InFlight;
    e.first = r;
    e.second = now();
    out = r;
    return PathState::Ready;
}
Ref find_path(const wchar_t *path)
{
    if (!path || !*path)
        return Ref{};
    std::wstring_view pv(path);
    auto &pc = path_cache();
    auto pit = pc.find(pv);
    if (pit == pc.end())
        pit = pc.emplace(std::wstring(pv), std::pair<Ref, double>{Ref{}, -1e9}).first;
    auto &e = pit->second;
    if (UObject *cached = e.first.get())
    {
        if (uobj_ready(cached))
            return e.first;
        e.first.reset();
    }
    double t = now();
    if (t - e.second < 5 && e.second > -1)
        return Ref{};
    UObject *o = UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr, std::wstring(pv));
    if (!o)
    {
        e.second = t;
        return Ref{};
    }
    if (!uobj_ready(o))
        return Ref{};
    e.second = t;
    e.first = Ref::of(o);
    return e.first;
}
std::string class_name(const Ref &r)
{
    UObject *o = r.get();
    if (!o || !o->GetClassPrivate())
        return {};
    return w2u(o->GetClassPrivate()->GetName());
}
std::string full_name(const Ref &r)
{
    UObject *o = r.get();
    return o ? w2u(o->GetFullName()) : std::string();
}
std::string obj_name(const Ref &r)
{
    UObject *o = r.get();
    return o ? w2u(o->GetName()) : std::string();
}
namespace
{
struct PropEnt
{
    FProperty *p = nullptr;
    PropKind kind = PropKind::other;
};
std::unordered_map<const void *, WMap<FProperty *>> &sub_in_cache()
{
    static std::unordered_map<const void *, WMap<FProperty *>> m;
    return m;
}
std::unordered_map<const void *, SMap<PropEnt>> &find_in_cache()
{
    static std::unordered_map<const void *, SMap<PropEnt>> m;
    return m;
}
} // namespace
static bool is_a_cls(UClass *c, const wchar_t *cls)
{
    if (!c || !cls || !*cls)
        return false;
    auto &m = is_a_cache()[c];
    std::wstring_view cv(cls);
    auto it = m.find(cv);
    if (it != m.end())
        return it->second;
    bool hit = false;
    for (UStruct *s = c; s; s = s->GetSuperStruct())
        if (s->GetName() == cls)
        {
            hit = true;
            break;
        }
    m.emplace(std::wstring(cv), hit);
    return hit;
}
bool is_a(const Ref &r, const wchar_t *cls)
{
    UObject *o = r.get();
    return o && is_a_cls(o->GetClassPrivate(), cls);
}
bool class_is_a(const Ref &cls, const wchar_t *base)
{
    UObject *o = cls.get();
    return o && is_a(cls, L"Class") && is_a_cls(static_cast<UClass *>(o), base);
}

namespace
{
std::unordered_map<const void *, WMap<UFunction *>> &fn_cache()
{
    static std::unordered_map<const void *, WMap<UFunction *>> m;
    return m;
}
std::unordered_map<const void *, std::string> &brk_event_cache()
{
    static std::unordered_map<const void *, std::string> m;
    return m;
}
std::unordered_set<std::string> &brk_event_logged()
{
    static std::unordered_set<std::string> s;
    return s;
}
constexpr size_t kRefMissCap = 512;
std::unordered_map<std::wstring, uint64_t> g_refMiss;
uint64_t g_refMissOverflow = 0;
void ref_miss_clear()
{
    g_refMiss.clear();
    g_refMissOverflow = 0;
}
// Records one failed reflection lookup under "kind|cls|name". The key is built in a reused wide buffer, so a repeated
// miss converts and allocates nothing; logs at Debug only on the first sighting of a key.
void ref_miss_note(std::wstring_view kind, std::wstring_view cls, std::wstring_view name)
{
    static std::wstring key;
    key.assign(kind).append(L"|").append(cls).append(L"|").append(name);
    if (auto it = g_refMiss.find(key); it != g_refMiss.end())
    {
        ++it->second;
        return;
    }
    if (g_refMiss.size() >= kRefMissCap)
    {
        ++g_refMissOverflow;
        return;
    }
    logf(LogLevel::Debug, "ref.miss kind=%s cls=%s name=%s", w2u(kind).c_str(), lf_q(w2u(cls)).c_str(),
         lf_q(w2u(name)).c_str());
    g_refMiss.emplace(key, uint64_t{1});
}
UFunction *fn_of(UObject *o, const wchar_t *name)
{
    UClass *c = o->GetClassPrivate();
    auto &m = fn_cache()[c];
    std::wstring_view nv(name);
    UFunction *f = nullptr;
    if (auto it = m.find(nv); it != m.end())
        f = it->second;
    else
    {
        f = o->GetFunctionByNameInChain(name);
        m.emplace(std::wstring(nv), f);
    }
    if (!f)
        ref_miss_note(L"fn", c->GetName(), nv);
    return f;
}
int g_noFn = 0, g_peFail = 0;
FProperty *sub_in(UStruct *st, std::wstring_view seg)
{
    auto &m = sub_in_cache()[st];
    auto it = m.find(seg);
    if (it != m.end())
        return it->second;
    std::wstring k(seg);
    FProperty *found = nullptr;
    for (UStruct *s = st; s && !found; s = s->GetSuperStruct())
        for (FProperty *q : TFieldRange<FProperty>(s, EFieldIterationFlags::IncludeDeprecated))
            if (q->GetName() == k)
            {
                found = q;
                break;
            }
    m.emplace(std::move(k), found);
    return found;
}
struct PoEnt
{
    FProperty *p = nullptr;
    int off = 0;
    PropKind kind = PropKind::other;
};
std::unordered_map<const void *, WMap<PoEnt>> &po_cache()
{
    static std::unordered_map<const void *, WMap<PoEnt>> m;
    return m;
}
void po_note_miss(void *fn, std::wstring_view key)
{
    auto *f = static_cast<UFunction *>(fn);
    ref_miss_note(L"po", f->GetName(), key);
    if (!nola::diag::enabled())
        return;
    const std::string k = w2u(f->GetName()) + "." + w2u(key);
    nola::diag::note("X1|prop|" + k, "null", now(),
                     [&] { return "ref.prop_miss path=" + lf_q(k) + " why=unresolved"; });
}
FProperty *PO(void *fn, const wchar_t *n, int &off, PropKind *kind = nullptr)
{
    off = 0;
    if (kind)
        *kind = PropKind::other;
    if (!fn || !n)
        return nullptr;
    std::wstring_view pv(n);
    auto &cache = po_cache()[fn];
    auto hit = cache.find(pv);
    if (hit != cache.end())
    {
        off = hit->second.off;
        if (kind)
            *kind = hit->second.kind;
        if (!hit->second.p)
            po_note_miss(fn, pv);
        return hit->second.p;
    }
    auto miss = [&] {
        cache.emplace(std::wstring(pv), PoEnt{nullptr, 0, PropKind::other});
        po_note_miss(fn, pv);
        return (FProperty *)nullptr;
    };
    size_t e = pv.find(L'.');
    std::wstring seg(pv.substr(0, e));
    FName fname(seg.c_str(), FNAME_Find);
    if (fname == Unreal::NAME_None)
        return miss();
    FProperty *pr = static_cast<UFunction *>(fn)->FindProperty(fname);
    if (!pr)
        return miss();
    off = pr->GetOffset_Internal();
    while (e != std::wstring_view::npos)
    {
        auto *sp = CastField<FStructProperty>(pr);
        if (!sp || !sp->GetStruct())
            return miss();
        size_t b = e + 1;
        e = pv.find(L'.', b);
        pr = sub_in(sp->GetStruct(), pv.substr(b, e == std::wstring_view::npos ? std::wstring_view::npos : e - b));
        if (!pr)
            return miss();
        off += pr->GetOffset_Internal();
    }
    if (off < 0 || off + pr->GetSize() > 0x600)
        return miss();
    PropKind k = prop_kind(pr);
    cache.emplace(std::wstring(pv), PoEnt{pr, off, k});
    if (kind)
        *kind = k;
    return pr;
}
} // namespace

std::string find_brk_event(const Ref &r)
{
    UObject *o = r.get();
    if (!o)
        return {};
    UClass *c = o->GetClassPrivate();
    if (!c)
        return {};
    auto &cache = brk_event_cache();
    auto it = cache.find(c);
    if (it != cache.end())
        return it->second;
    if (is_a(r, L"BP_Trap_Grenade_C") || is_a(r, L"BP_Trap_Shotgun_C"))
    {
        cache.emplace(c, std::string());
        return {};
    }
    static constexpr const wchar_t *kWireDefuse =
        L"BndEvt__BP_trap_wire_SignalReceiver_Deactivation_K2Node_ComponentBoundEvent_4_"
        L"SignalReceiverComponentReceiveSignature__DelegateSignature";
    auto brk_fn_callable = [](UFunction *f) -> bool {
        if (!f)
            return false;
        int32_t sz = f->GetPropertiesSize();
        if (sz < 0 || sz > 0x600)
            return false;
        for (FProperty *p : TFieldRange<FProperty>(f, EFieldIterationFlags::IncludeDeprecated))
        {
            if (!p || !(p->GetPropertyFlags() & CPF_Parm))
                continue;
            std::wstring pcn(p->GetClass().GetFName().ToString());
            if (pcn == L"StrProperty" || pcn == L"ArrayProperty" || pcn == L"MapProperty" || pcn == L"SetProperty" ||
                pcn == L"TextProperty")
                return false;
        }
        return true;
    };
    std::string found;
    if (is_a(r, L"BP_Wire_C"))
    {
        UFunction *f = fn_of(o, kWireDefuse);
        if (brk_fn_callable(f))
            found = w2u(kWireDefuse);
    }
    else
    {
        for (UFunction *f : TFieldRange<UFunction>(c, EFieldIterationFlags::IncludeAll))
        {
            if (!brk_fn_callable(f))
                continue;
            std::wstring nm(f->GetName());
            if (nm.rfind(L"BndEvt__", 0) == 0 && nm.find(L"OnDamageAccumulated") != std::wstring::npos)
            {
                found = w2u(nm);
                break;
            }
        }
    }
    cache.emplace(c, found);
    if (!found.empty())
    {
        std::string cls = w2u(c->GetName());
        if (brk_event_logged().insert(cls).second)
            logf("ref.lockbrk cls=%s fn=%s", cls.c_str(), found.c_str());
    }
    return found;
}

Call::Call(const Ref &self, const wchar_t *fn) : self_(self)
{
    UObject *o = self_.get();
    if (!o)
    {
        bad_ = true;
        return;
    }
    UFunction *f = fn_of(o, fn);
    if (!f)
    {
        bad_ = true;
        ++g_noFn;
        return;
    }
    int32_t sz = f->GetPropertiesSize();
    if (sz < 0 || sz > (int32_t)sizeof buf_)
    {
        bad_ = true;
        return;
    }
    if (sz > 0)
        std::memset(buf_, 0, (size_t)sz);
    fn_ = f;
}
Call::~Call()
{
    for (void *d : strs_)
        reinterpret_cast<FString *>(d)->~FString();
}
void *Call::at(const wchar_t *p, int need, bool *isBool) const
{
    int off = 0;
    PropKind k = PropKind::other;
    FProperty *pr = PO(fn_, p, off, isBool ? &k : nullptr);
    if (!pr)
        return nullptr;
    if (isBool)
        *isBool = (k == PropKind::bool_p);
    if (need > 0 && pr->GetSize() != need)
        return nullptr;
    return const_cast<uint8_t *>(buf_) + off;
}
Call &Call::i(const wchar_t *p, int64_t v)
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr)
    {
        bad_ = true;
        return *this;
    }
    uint8_t *d = buf_ + off;
    switch (pr->GetSize())
    {
    case 1:
        *d = (uint8_t)v;
        break;
    case 2:
        *reinterpret_cast<int16_t *>(d) = (int16_t)v;
        break;
    case 4:
        *reinterpret_cast<int32_t *>(d) = (int32_t)v;
        break;
    case 8:
        *reinterpret_cast<int64_t *>(d) = v;
        break;
    default:
        bad_ = true;
    }
    return *this;
}
Call &Call::f(const wchar_t *p, float v)
{
    if (auto *d = at(p, 4))
        *reinterpret_cast<float *>(d) = v;
    else
        bad_ = true;
    return *this;
}
Call &Call::d(const wchar_t *p, double v)
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr)
    {
        bad_ = true;
        return *this;
    }
    uint8_t *q = buf_ + off;
    if (pr->GetSize() == 8)
        *reinterpret_cast<double *>(q) = v;
    else if (pr->GetSize() == 4)
        *reinterpret_cast<float *>(q) = (float)v;
    else
        bad_ = true;
    return *this;
}
Call &Call::b(const wchar_t *p, bool v)
{
    int off = 0;
    PropKind k = PropKind::other;
    FProperty *pr = PO(fn_, p, off, &k);
    if (!pr)
    {
        bad_ = true;
        return *this;
    }
    if (k == PropKind::bool_p)
        static_cast<FBoolProperty *>(pr)->SetPropertyValue(buf_ + off, v);
    else
        buf_[off] = v ? 1 : 0;
    return *this;
}
Call &Call::o(const wchar_t *p, const Ref &v)
{
    if (auto *d = at(p, 8))
        *reinterpret_cast<UObject **>(d) = v.get();
    else
        bad_ = true;
    return *this;
}
Call &Call::n(const wchar_t *p, const wchar_t *fname)
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr || pr->GetSize() < 8)
    {
        bad_ = true;
        return *this;
    }
    FName nm(fname, FNAME_Add);
    std::memcpy(buf_ + off, &nm, std::min<size_t>(sizeof nm, (size_t)pr->GetSize()));
    return *this;
}
Call &Call::v(const wchar_t *p, const Vec3 &v)
{
    if (auto *d = at(p, 24))
    {
        auto *q = reinterpret_cast<double *>(d);
        q[0] = v.x;
        q[1] = v.y;
        q[2] = v.z;
    }
    else
        bad_ = true;
    return *this;
}
Call &Call::r(const wchar_t *p, const Rot &v)
{
    if (auto *d = at(p, 24))
    {
        auto *q = reinterpret_cast<double *>(d);
        q[0] = v.pitch;
        q[1] = v.yaw;
        q[2] = v.roll;
    }
    else
        bad_ = true;
    return *this;
}
Call &Call::s(const wchar_t *p, const std::wstring &v)
{
    if (auto *d = at(p, (int)sizeof(FString)))
    {
        new (d) FString(v.c_str());
        strs_.push_back(d);
    }
    else
        bad_ = true;
    return *this;
}
Call &Call::raw(const wchar_t *p, const void *bytes, int size)
{
    if (!bytes || size <= 0)
    {
        bad_ = true;
        return *this;
    }
    if (auto *d = at(p, size))
        std::memcpy(d, bytes, (size_t)size);
    else
        bad_ = true;
    return *this;
}
Call &Call::xf(const wchar_t *p, const Vec3 &loc, const Rot &rot, const Vec3 &scale)
{
    const double h = 3.14159265358979323846 / 360.0;
    double sp = std::sin(rot.pitch * h), cp = std::cos(rot.pitch * h);
    double sy = std::sin(rot.yaw * h), cy = std::cos(rot.yaw * h);
    double sr = std::sin(rot.roll * h), cr = std::cos(rot.roll * h);
    alignas(16) double t[12] = {cr * sp * sy - sr * cp * cy,
                                -cr * sp * cy - sr * cp * sy,
                                cr * cp * sy - sr * sp * cy,
                                cr * cp * cy + sr * sp * sy,
                                loc.x,
                                loc.y,
                                loc.z,
                                0,
                                scale.x,
                                scale.y,
                                scale.z,
                                0};
    return raw(p, t, (int)sizeof t);
}
bool Call::rraw(void *out, int size, const wchar_t *p) const
{
    if (!out || size <= 0)
        return false;
    auto *d = at(p, size);
    if (!d)
        return false;
    std::memcpy(out, d, (size_t)size);
    return true;
}
bool Call::run()
{
    if (bad_ || !fn_ || ran_)
        return false;
    UObject *o = self_.get();
    if (!o)
        return false;
    ran_ = true;
    static Flag f_seh("x0seh");
    if (f_seh.on())
    {
        if (!seh_pe(o, static_cast<UFunction *>(fn_), buf_))
        {
            if (++g_peFail == 1)
                log(LogLevel::Error, "ref.pe_fault why=seh_exception first=1");
            bad_ = true;
            return false;
        }
        return true;
    }
    o->ProcessEvent(static_cast<UFunction *>(fn_), buf_);
    return true;
}
bool Call::rb(const wchar_t *p) const
{
    int off = 0;
    PropKind k = PropKind::other;
    FProperty *pr = PO(fn_, p, off, &k);
    if (!pr)
        return false;
    const uint8_t *d = buf_ + off;
    if (k == PropKind::bool_p)
        return static_cast<FBoolProperty *>(pr)->GetPropertyValue(const_cast<uint8_t *>(d));
    return *d != 0;
}
int64_t Call::ri(const wchar_t *p) const
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr)
        return 0;
    const uint8_t *d = buf_ + off;
    switch (pr->GetSize())
    {
    case 1:
        return *d;
    case 2:
        return *reinterpret_cast<const int16_t *>(d);
    case 4:
        return *reinterpret_cast<const int32_t *>(d);
    case 8:
        return *reinterpret_cast<const int64_t *>(d);
    }
    return 0;
}
float Call::rf(const wchar_t *p) const
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr)
        return 0.f;
    const uint8_t *d = buf_ + off;
    if (pr->GetSize() == 4)
        return *reinterpret_cast<const float *>(d);
    if (pr->GetSize() == 8)
        return (float)*reinterpret_cast<const double *>(d);
    return 0.f;
}
double Call::rd(const wchar_t *p) const
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr)
        return 0;
    const uint8_t *d = buf_ + off;
    if (pr->GetSize() == 8)
        return *reinterpret_cast<const double *>(d);
    if (pr->GetSize() == 4)
        return *reinterpret_cast<const float *>(d);
    return 0;
}
Ref Call::ro(const wchar_t *p) const
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr || pr->GetSize() != 8)
        return Ref{};
    return Ref::of(*reinterpret_cast<UObject *const *>(buf_ + off));
}
bool Call::rv(Vec3 &out, const wchar_t *p) const
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr || pr->GetSize() != 24)
        return false;
    auto *q = reinterpret_cast<const double *>(buf_ + off);
    out = {q[0], q[1], q[2]};
    return true;
}
bool Call::rr(Rot &out, const wchar_t *p) const
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr || pr->GetSize() != 24)
        return false;
    auto *q = reinterpret_cast<const double *>(buf_ + off);
    out = {q[0], q[1], q[2]};
    return true;
}
std::wstring Call::rs(const wchar_t *p) const
{
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr || pr->GetSize() != (int)sizeof(FString))
        return {};
    auto *s = reinterpret_cast<FString *>(const_cast<uint8_t *>(buf_) + off);
    const wchar_t *c = **s;
    std::wstring r = c ? std::wstring(c) : std::wstring();
    s->~FString();
    new (s) FString();
    return r;
}
std::string fname_str(uint64_t raw)
{
    FName n((int64_t)raw);
    return in::w2u(n.ToString());
}
std::string Call::rn(const wchar_t *p) const
{
    uint64_t raw = 0;
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr || pr->GetSize() != 8)
        return {};
    std::memcpy(&raw, buf_ + off, 8);
    return fname_str(raw);
}
std::vector<Ref> Call::rarr(const wchar_t *p) const
{
    std::vector<Ref> out;
    int off = 0;
    FProperty *pr = PO(fn_, p, off);
    if (!pr || pr->GetSize() != 16)
        return out;
    uint8_t *d = const_cast<uint8_t *>(buf_) + off;
    auto *data = *reinterpret_cast<UObject ***>(d);
    int32_t num = *reinterpret_cast<int32_t *>(d + 8);
    for (int32_t k = 0; data && k < num && k < 4096; ++k)
    {
        Ref r = Ref::of(data[k]);
        if (r.raw)
            out.push_back(r);
    }
    if (data)
        FMemory::Free(data);
    *reinterpret_cast<void **>(d) = nullptr;
    *reinterpret_cast<int32_t *>(d + 8) = 0;
    return out;
}

bool call0(const Ref &self, const wchar_t *fn)
{
    Call c(self, fn);
    return c.run();
}
bool call_b(const Ref &self, const wchar_t *fn, bool def)
{
    Call c(self, fn);
    return c.run() ? c.rb() : def;
}
double call_d(const Ref &self, const wchar_t *fn, double def)
{
    Call c(self, fn);
    return c.run() ? c.rd() : def;
}
Ref call_o(const Ref &self, const wchar_t *fn)
{
    Call c(self, fn);
    return c.run() ? c.ro() : Ref{};
}
bool call_v(const Ref &self, const wchar_t *fn, Vec3 &out)
{
    Call c(self, fn);
    return c.run() && c.rv(out);
}

namespace
{
std::atomic<uint64_t> g_cacheGen{1};

bool run_pe_fast(UObject *o, UFunction *f, void *buf)
{
    static Flag f_seh("x0seh");
    if (f_seh.on())
    {
        if (!seh_pe(o, f, buf))
        {
            if (++g_peFail == 1)
                log(LogLevel::Error, "ref.pe_fault why=seh_exception first=1");
            return false;
        }
        return true;
    }
    o->ProcessEvent(f, buf);
    return true;
}

void bool_prop_masks(FBoolProperty *bp, int baseOff, int parmsSz, uint16_t &byteOff, uint8_t &readMask,
                     uint8_t &writeBit)
{
    byteOff = (uint16_t)baseOff;
    readMask = 0xFF;
    writeBit = 1;
    if (!bp)
        return;
    const int sz = std::clamp(bp->GetSize(), 1, 8);
    uint8_t p0[8]{};
    bp->SetPropertyValue(p0, true);
    uint8_t p1[8];
    std::memset(p1, 0xFF, sizeof(p1));
    bp->SetPropertyValue(p1, false);
    for (int i = 0; i < sz; ++i)
    {
        const uint8_t rm = (uint8_t)(~p1[i]);
        if ((rm != 0 || p0[i] != 0) && baseOff + i < parmsSz)
        {
            byteOff = (uint16_t)(baseOff + i);
            readMask = rm ? rm : p0[i];
            writeBit = p0[i] ? p0[i] : rm;
            return;
        }
    }
}

const FastCall::Slot *fc_resolve(FastCall &fc, UObject *o, const wchar_t *fn, bool needSetRot)
{
    UClass *c = o->GetClassPrivate();
    if (!c)
        return nullptr;
    const uint64_t g = g_cacheGen.load(std::memory_order_relaxed);
    if (fc.gen != g)
    {
        fc.slots[0] = {};
        fc.slots[1] = {};
        fc.gen = g;
        fc.next = 0;
    }
    if (fc.slots[0].cls == c)
        return fc.slots[0].fn ? &fc.slots[0] : nullptr;
    if (fc.slots[1].cls == c)
        return fc.slots[1].fn ? &fc.slots[1] : nullptr;
    FastCall::Slot &s = fc.slots[fc.next & 1];
    fc.next ^= 1;
    s = {};
    s.cls = c;
    UFunction *f = fn_of(o, fn);
    if (!f)
    {
        ++g_noFn;
        return nullptr;
    }
    int32_t ps = f->GetPropertiesSize();
    if (ps < 0 || ps > 0xFFFF)
        return nullptr;
    s.fn = f;
    s.parmsSize = (uint16_t)ps;
    if (needSetRot)
    {
        int o0 = 0, o1 = 0;
        PropKind k1 = PropKind::other;
        FProperty *p0 = PO(f, L"NewRotation", o0);
        FProperty *p1 = PO(f, L"bTeleportPhysics", o1, &k1);
        if (p0 && p0->GetSize() == 24 && o0 >= 0 && o0 + 24 <= ps && p1 && o1 >= 0 && o1 < ps)
        {
            s.arg0Off = (uint16_t)o0;
            if (k1 == PropKind::bool_p)
            {
                uint8_t rm = 0;
                bool_prop_masks(static_cast<FBoolProperty *>(p1), o1, ps, s.arg1Off, rm, s.arg1Mask);
            }
            else
            {
                s.arg1Off = (uint16_t)o1;
                s.arg1Mask = 1;
            }
            s.hasArgs = true;
        }
    }
    else
    {
        int ro = 0;
        PropKind rk = PropKind::other;
        FProperty *rp = PO(f, L"ReturnValue", ro, &rk);
        if (rp && ro >= 0 && ro + rp->GetSize() <= ps)
        {
            s.hasRet = true;
            s.retOff = (uint16_t)ro;
            s.retSize = (uint8_t)std::min(rp->GetSize(), 255);
            s.retBool = (rk == PropKind::bool_p);
            if (s.retBool)
            {
                uint8_t wb = 0;
                bool_prop_masks(static_cast<FBoolProperty *>(rp), ro, ps, s.retOff, s.retMask, wb);
            }
            else
            {
                s.retMask = 0xFF;
            }
        }
    }
    return &s;
}
} // namespace

uint64_t cache_gen()
{
    return g_cacheGen.load(std::memory_order_relaxed);
}

bool FastCall::call_v(const Ref &self, const wchar_t *fn, Vec3 &out)
{
    UObject *o = self.get();
    if (!o)
        return false;
    const Slot *s = fc_resolve(*this, o, fn, false);
    if (!s || !s->hasRet || s->retSize != 24)
        return false;
    alignas(16) uint8_t buf[64];
    if (s->parmsSize > sizeof(buf))
        return x0::call_v(self, fn, out);
    if (s->parmsSize > 0)
        std::memset(buf, 0, s->parmsSize);
    if (!run_pe_fast(o, static_cast<UFunction *>(s->fn), buf))
        return false;
    const auto *q = reinterpret_cast<const double *>(buf + s->retOff);
    out = {q[0], q[1], q[2]};
    return true;
}

bool FastCall::call_r(const Ref &self, const wchar_t *fn, Rot &out)
{
    UObject *o = self.get();
    if (!o)
        return false;
    const Slot *s = fc_resolve(*this, o, fn, false);
    if (!s || !s->hasRet || s->retSize != 24)
        return false;
    alignas(16) uint8_t buf[64];
    if (s->parmsSize > sizeof(buf))
    {
        Call c(self, fn);
        return c.run() && c.rr(out);
    }
    if (s->parmsSize > 0)
        std::memset(buf, 0, s->parmsSize);
    if (!run_pe_fast(o, static_cast<UFunction *>(s->fn), buf))
        return false;
    const auto *q = reinterpret_cast<const double *>(buf + s->retOff);
    out = {q[0], q[1], q[2]};
    return true;
}

bool FastCall::call_b(const Ref &self, const wchar_t *fn, bool &out)
{
    UObject *o = self.get();
    if (!o)
        return false;
    const Slot *s = fc_resolve(*this, o, fn, false);
    if (!s || !s->hasRet)
        return false;
    alignas(16) uint8_t buf[64];
    if (s->parmsSize > sizeof(buf))
    {
        Call c(self, fn);
        if (!c.run())
            return false;
        out = c.rb();
        return true;
    }
    if (s->parmsSize > 0)
        std::memset(buf, 0, s->parmsSize);
    if (!run_pe_fast(o, static_cast<UFunction *>(s->fn), buf))
        return false;
    out = (buf[s->retOff] & s->retMask) != 0;
    return true;
}

bool FastCall::call_f(const Ref &self, const wchar_t *fn, float &out)
{
    UObject *o = self.get();
    if (!o)
        return false;
    const Slot *s = fc_resolve(*this, o, fn, false);
    if (!s || !s->hasRet || (s->retSize != 4 && s->retSize != 8))
        return false;
    alignas(16) uint8_t buf[64];
    if (s->parmsSize > sizeof(buf))
    {
        Call c(self, fn);
        if (!c.run())
            return false;
        out = c.rf();
        return true;
    }
    if (s->parmsSize > 0)
        std::memset(buf, 0, s->parmsSize);
    if (!run_pe_fast(o, static_cast<UFunction *>(s->fn), buf))
        return false;
    if (s->retSize == 4)
        out = *reinterpret_cast<const float *>(buf + s->retOff);
    else
        out = (float)*reinterpret_cast<const double *>(buf + s->retOff);
    return true;
}

bool FastCall::call_set_rot(const Ref &self, const wchar_t *fn, const Rot &rot, bool teleportPhysics)
{
    UObject *o = self.get();
    if (!o)
        return false;
    const Slot *s = fc_resolve(*this, o, fn, true);
    if (!s || !s->hasArgs)
        return Call(self, fn).r(L"NewRotation", rot).b(L"bTeleportPhysics", teleportPhysics).run();
    alignas(16) uint8_t buf[64];
    if (s->parmsSize > sizeof(buf))
        return Call(self, fn).r(L"NewRotation", rot).b(L"bTeleportPhysics", teleportPhysics).run();
    if (s->parmsSize > 0)
        std::memset(buf, 0, s->parmsSize);
    auto *q = reinterpret_cast<double *>(buf + s->arg0Off);
    q[0] = rot.pitch;
    q[1] = rot.yaw;
    q[2] = rot.roll;
    if (teleportPhysics)
        buf[s->arg1Off] |= s->arg1Mask;
    return run_pe_fast(o, static_cast<UFunction *>(s->fn), buf);
}

Ref world()
{
    Ref pc = first_of(L"PlayerController");
    UObject *o = pc.get();
    if (!o)
        return Ref{};
    return Ref::of(reinterpret_cast<UObject *>(o->GetWorld()));
}

uint64_t local_world_epoch()
{
    static uint64_t gen = 1;
    static bool hadWorld = false;
    static uint64_t lastRaw = 0;
    static int32_t lastIdx = -1, lastSerial = 0;
    static uint64_t lastName = 0;
    auto clear_caches = [] {
        g_cacheGen.fetch_add(1, std::memory_order_relaxed);
        ref_miss_clear();
        is_a_cache().clear();
        fn_cache().clear();
        brk_event_cache().clear();
        sub_in_cache().clear();
        po_cache().clear();
        find_in_cache().clear();
        all_cache().clear();
        first_cache().clear();
        path_cache().clear();
    };
    Ref w = world();
    if (!w.valid())
    {
        if (hadWorld)
        {
            hadWorld = false;
            lastRaw = 0;
            lastIdx = -1;
            lastSerial = 0;
            lastName = 0;
            ++gen;
            clear_caches();
        }
        return gen;
    }
    if (!hadWorld || w.address() != lastRaw || w.idx != lastIdx || w.serial != lastSerial || w.name != lastName)
    {
        hadWorld = true;
        lastRaw = w.address();
        lastIdx = w.idx;
        lastSerial = w.serial;
        lastName = w.name;
        ++gen;
        clear_caches();
    }
    return gen;
}

namespace
{
const bool g_world_epoch_reg = [] {
    x0::in::world_epoch_fn() = &x0::local_world_epoch;
    return true;
}();
} // namespace

bool trace_line(const Vec3 &a, const Vec3 &b, bool &hit, Vec3 &impact)
{
    hit = false;
    impact = {};
    Ref ksl = find_path(L"/Script/Engine.Default__KismetSystemLibrary");
    Ref ctx = first_of(L"PlayerController");
    if (!ksl || !ctx)
        return false;
    Call c(ksl, L"LineTraceSingle");
    c.o(L"WorldContextObject", ctx)
        .v(L"Start", a)
        .v(L"End", b)
        .i(L"TraceChannel", 0)
        .b(L"bTraceComplex", false)
        .i(L"DrawDebugType", 0)
        .b(L"bIgnoreSelf", true)
        .f(L"DrawTime", 0.f);
    if (!c.run())
        return false;
    hit = c.rb();
    if (hit && !c.rv(impact, L"OutHit.ImpactPoint"))
        return false;
    return true;
}

namespace
{
struct PropAt
{
    uint8_t *base = nullptr;
    FProperty *p = nullptr;
    PropKind kind = PropKind::other;
};
PropEnt find_in(UStruct *st, std::string_view seg)
{
    auto &m = find_in_cache()[st];
    auto it = m.find(seg);
    if (it != m.end())
        return it->second;
    FProperty *found = nullptr;
    std::wstring w = u2w(seg);
    for (UStruct *s = st; s && !found; s = s->GetSuperStruct())
        for (FProperty *p : TFieldRange<FProperty>(s, EFieldIterationFlags::IncludeDeprecated))
            if (p->GetName() == w)
            {
                found = p;
                break;
            }
    PropEnt ent{found, prop_kind(found)};
    m.emplace(std::string(seg), ent);
    return ent;
}
bool resolve(const Ref &self, const char *path, PropAt &out)
{
    UObject *o = self.get();
    if (!o)
        return false;
    uint8_t *base = reinterpret_cast<uint8_t *>(o);
    UStruct *st = o->GetClassPrivate();
    std::string_view pv(path);
    size_t b = 0;
    while (true)
    {
        size_t e = pv.find('.', b);
        std::string_view seg = pv.substr(b, e == std::string_view::npos ? std::string_view::npos : e - b);
        PropEnt pe = find_in(st, seg);
        if (!pe.p)
        {
            ref_miss_note(L"prop", st->GetName(), u2w(seg));
            return false;
        }
        if (e == std::string_view::npos)
        {
            out.base = base;
            out.p = pe.p;
            out.kind = pe.kind;
            return true;
        }
        uint8_t *at = base + pe.p->GetOffset_Internal();
        if (auto *sp = CastField<FStructProperty>(pe.p))
        {
            base = at;
            st = sp->GetStruct();
            if (!st)
                return false;
        }
        else if (pe.kind == PropKind::obj_p || pe.kind == PropKind::weak_p)
        {
            Ref r = (pe.kind == PropKind::weak_p) ? weak_ref(at) : Ref::of(*reinterpret_cast<UObject **>(at));
            UObject *g = r.get();
            if (!g)
                return false;
            base = reinterpret_cast<uint8_t *>(g);
            st = g->GetClassPrivate();
        }
        else
            return false;
        b = e + 1;
    }
}
} // namespace

template <class T> bool prop(const Ref &self, const char *path, T &out)
{
    PropAt a;
    if (!resolve(self, path, a))
        return false;
    uint8_t *d = a.base + a.p->GetOffset_Internal();
    int sz = a.p->GetSize();
    if constexpr (std::is_same_v<T, bool>)
    {
        if (a.kind == PropKind::bool_p)
            out = static_cast<FBoolProperty *>(a.p)->GetPropertyValue(d);
        else
            out = *d != 0;
        return true;
    }
    else if constexpr (std::is_same_v<T, float>)
    {
        if (sz == 4)
        {
            out = *reinterpret_cast<float *>(d);
            return true;
        }
        if (sz == 8 && a.kind == PropKind::double_p)
        {
            out = (float)*reinterpret_cast<double *>(d);
            return true;
        }
        return false;
    }
    else if constexpr (std::is_same_v<T, double>)
    {
        if (sz == 8 && a.kind == PropKind::double_p)
        {
            out = *reinterpret_cast<double *>(d);
            return true;
        }
        if (sz == 4 && a.kind == PropKind::float_p)
        {
            out = *reinterpret_cast<float *>(d);
            return true;
        }
        return false;
    }
    else if constexpr (std::is_same_v<T, uint8_t> || std::is_same_v<T, int32_t> || std::is_same_v<T, int64_t>)
    {
        switch (sz)
        {
        case 1:
            out = (T)*d;
            return true;
        case 2:
            out = (T) * reinterpret_cast<int16_t *>(d);
            return true;
        case 4:
            out = (T) * reinterpret_cast<int32_t *>(d);
            return true;
        case 8:
            out = (T) * reinterpret_cast<int64_t *>(d);
            return true;
        }
        return false;
    }
    else if constexpr (std::is_same_v<T, Vec3>)
    {
        if (sz != 24)
            return false;
        auto *q = reinterpret_cast<double *>(d);
        out = {q[0], q[1], q[2]};
        return true;
    }
    else if constexpr (std::is_same_v<T, Rot>)
    {
        if (sz != 24)
            return false;
        auto *q = reinterpret_cast<double *>(d);
        out = {q[0], q[1], q[2]};
        return true;
    }
    else if constexpr (std::is_same_v<T, Ref>)
    {
        if (sz != 8)
            return false;
        if (a.kind == PropKind::weak_p)
        {
            out = weak_ref(d);
            return true;
        }
        out = Ref::of(*reinterpret_cast<UObject **>(d));
        return true;
    }
    else if constexpr (std::is_same_v<T, std::wstring>)
    {
        if (a.kind == PropKind::str_p)
        {
            const wchar_t *c = **reinterpret_cast<FString *>(d);
            out = c ? c : L"";
            return true;
        }
        if (a.kind == PropKind::name_p)
        {
            out = reinterpret_cast<FName *>(d)->ToString();
            return true;
        }
        return false;
    }
    else
        return false;
}

template <class T> bool prop_set(const Ref &self, const char *path, const T &v)
{
    PropAt a;
    if (!resolve(self, path, a))
        return false;
    uint8_t *d = a.base + a.p->GetOffset_Internal();
    int sz = a.p->GetSize();
    if constexpr (std::is_same_v<T, bool>)
    {
        if (a.kind == PropKind::bool_p)
            static_cast<FBoolProperty *>(a.p)->SetPropertyValue(d, v);
        else
            *d = v ? 1 : 0;
        return true;
    }
    else if constexpr (std::is_same_v<T, float>)
    {
        if (sz == 4)
        {
            *reinterpret_cast<float *>(d) = v;
            return true;
        }
        if (sz == 8 && a.kind == PropKind::double_p)
        {
            *reinterpret_cast<double *>(d) = v;
            return true;
        }
        return false;
    }
    else if constexpr (std::is_same_v<T, double>)
    {
        if (sz == 8 && a.kind == PropKind::double_p)
        {
            *reinterpret_cast<double *>(d) = v;
            return true;
        }
        if (sz == 4 && a.kind == PropKind::float_p)
        {
            *reinterpret_cast<float *>(d) = (float)v;
            return true;
        }
        return false;
    }
    else if constexpr (std::is_same_v<T, uint8_t> || std::is_same_v<T, int32_t> || std::is_same_v<T, int64_t>)
    {
        switch (sz)
        {
        case 1:
            *d = (uint8_t)v;
            return true;
        case 2:
            *reinterpret_cast<int16_t *>(d) = (int16_t)v;
            return true;
        case 4:
            *reinterpret_cast<int32_t *>(d) = (int32_t)v;
            return true;
        case 8:
            *reinterpret_cast<int64_t *>(d) = (int64_t)v;
            return true;
        }
        return false;
    }
    else if constexpr (std::is_same_v<T, Vec3>)
    {
        if (sz != 24)
            return false;
        auto *q = reinterpret_cast<double *>(d);
        q[0] = v.x;
        q[1] = v.y;
        q[2] = v.z;
        return true;
    }
    else if constexpr (std::is_same_v<T, Rot>)
    {
        if (sz != 24)
            return false;
        auto *q = reinterpret_cast<double *>(d);
        q[0] = v.pitch;
        q[1] = v.yaw;
        q[2] = v.roll;
        return true;
    }
    else
        return false;
}

template bool prop<bool>(const Ref &, const char *, bool &);
template bool prop<uint8_t>(const Ref &, const char *, uint8_t &);
template bool prop<int32_t>(const Ref &, const char *, int32_t &);
template bool prop<int64_t>(const Ref &, const char *, int64_t &);
template bool prop<float>(const Ref &, const char *, float &);
template bool prop<double>(const Ref &, const char *, double &);
template bool prop<Vec3>(const Ref &, const char *, Vec3 &);
template bool prop<Rot>(const Ref &, const char *, Rot &);
template bool prop<Ref>(const Ref &, const char *, Ref &);
template bool prop<std::wstring>(const Ref &, const char *, std::wstring &);
template bool prop_set<bool>(const Ref &, const char *, const bool &);
template bool prop_set<uint8_t>(const Ref &, const char *, const uint8_t &);
template bool prop_set<int32_t>(const Ref &, const char *, const int32_t &);
template bool prop_set<int64_t>(const Ref &, const char *, const int64_t &);
template bool prop_set<float>(const Ref &, const char *, const float &);
template bool prop_set<double>(const Ref &, const char *, const double &);
template bool prop_set<Vec3>(const Ref &, const char *, const Vec3 &);
template bool prop_set<Rot>(const Ref &, const char *, const Rot &);

int64_t prop_off(const Ref &self, const char *path)
{
    PropAt a;
    UObject *o = self.get();
    if (!o || !resolve(self, path, a))
        return -1;
    int64_t off = (a.base + a.p->GetOffset_Internal()) - reinterpret_cast<uint8_t *>(o);
    return off >= 0 && off < 0x100000 ? off : -1;
}

int64_t field_off(const Ref &st, const char *path)
{
    UObject *o = st.get();
    if (!o || !is_a(st, L"Struct"))
        return -1;
    UStruct *s = static_cast<UStruct *>(o);
    int64_t off = 0;
    std::string_view pv(path);
    size_t b = 0;
    while (true)
    {
        size_t e = pv.find('.', b);
        FProperty *p = find_in(s, pv.substr(b, e == std::string_view::npos ? std::string_view::npos : e - b)).p;
        if (!p)
            return -1;
        off += p->GetOffset_Internal();
        if (e == std::string_view::npos)
            return off;
        auto *sp = CastField<FStructProperty>(p);
        if (!sp)
            return -1;
        s = sp->GetStruct();
        if (!s)
            return -1;
        b = e + 1;
    }
}

int struct_size(const Ref &st)
{
    UObject *o = st.get();
    if (!o || !is_a(st, L"Struct"))
        return -1;
    return static_cast<UStruct *>(o)->GetStructureSize();
}

int array_stride(const Ref &st, const char *name)
{
    UObject *o = st.get();
    if (!o || !is_a(st, L"Struct"))
        return -1;
    auto *ap = CastField<FArrayProperty>(find_in(static_cast<UStruct *>(o), name).p);
    FProperty *in = ap ? ap->GetInner() : nullptr;
    return in ? in->GetElementSize() : -1;
}

bool sparse_of(const Ref &cls, uint64_t &data, Ref &st)
{
    data = 0;
    st.reset();
    UObject *o = cls.get();
    if (!o || !is_a(cls, L"Class"))
        return false;
    UClass *c = static_cast<UClass *>(o);
    try
    {
        st = Ref::of(static_cast<UObject *>(c->GetSparseClassDataStruct().Get()));
        data = reinterpret_cast<uint64_t>(c->GetSparseClassData());
    }
    catch (...)
    {
        data = 0;
        st.reset();
        return false;
    }
    return st.valid() && data > 0x10000;
}

std::vector<std::pair<uint64_t, int64_t>> struct_props(const Ref &cls, const wchar_t *structName)
{
    std::vector<std::pair<uint64_t, int64_t>> out;
    UObject *o = cls.get();
    if (!o || !is_a(cls, L"Struct"))
        return out;
    std::wstring want = structName;
    for (UStruct *s = static_cast<UStruct *>(o); s; s = s->GetSuperStruct())
        for (FProperty *p : TFieldRange<FProperty>(s, EFieldIterationFlags::IncludeDeprecated))
        {
            auto *sp = CastField<FStructProperty>(p);
            UScriptStruct *ss = sp ? sp->GetStruct() : nullptr;
            if (ss && ss->GetName() == want)
                out.emplace_back(reinterpret_cast<uint64_t>(p), (int64_t)p->GetOffset_Internal());
        }
    return out;
}

int hook(Mod m, const wchar_t *ufunc, bool post_hook, std::function<void(const Ref &self)> cb)
{
    auto &H = in::hooks();
    in::Hook h;
    h.m = m;
    h.path = ufunc ? ufunc : L"";
    h.post = post_hook;
    h.cb = std::move(cb);
    H.push_back(std::move(h));
    return (int)H.size() - 1;
}

std::string ref_miss_report()
{
    std::vector<std::pair<uint64_t, std::string>> rows;
    rows.reserve(g_refMiss.size());
    uint64_t misses = g_refMissOverflow;
    for (const auto &[key, count] : g_refMiss)
    {
        rows.emplace_back(count, w2u(key));
        misses += count;
    }
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    std::string out = "NOLA debug ref: unique=" + std::to_string(g_refMiss.size()) +
                      " misses=" + std::to_string(misses) + " overflow=" + std::to_string(g_refMissOverflow) +
                      " cap=" + std::to_string(kRefMissCap);
    const size_t shown = std::min<size_t>(rows.size(), 32);
    for (size_t i = 0; i < shown; ++i)
    {
        const std::string &k = rows[i].second;
        const size_t p1 = k.find('|');
        const size_t p2 = k.find('|', p1 + 1);
        out += "\n  " + std::to_string(rows[i].first) + " kind=" + k.substr(0, p1) +
               " cls=" + k.substr(p1 + 1, p2 - p1 - 1) + " name=" + k.substr(p2 + 1);
    }
    return out;
}

__declspec(noinline) static UClass *ref_dump_find_class(const std::wstring &name)
{
    auto is_class = [](UClass *c) {
        return uobj_ready(c) && c->GetClassPrivate() && c->GetClassPrivate()->GetName() == L"Class";
    };
    static constexpr const wchar_t *kPkgs[] = {L"/Script/Stalker2.", L"/Script/Engine."};
    if (UClass *c = UObjectGlobals::StaticFindObject<UClass *>(nullptr, nullptr, name); is_class(c))
        return c;
    if (name.find_first_of(L"/.") == std::wstring::npos)
    {
        for (const wchar_t *pkg : kPkgs)
        {
            if (UClass *c = UObjectGlobals::StaticFindObject<UClass *>(nullptr, nullptr, std::wstring(pkg) + name);
                is_class(c))
                return c;
        }
    }
    if (UObject *o = UObjectGlobals::FindFirstOf(name); uobj_ready(o))
    {
        if (UClass *c = o->GetClassPrivate(); uobj_ready(c))
            return c;
    }
    return nullptr;
}

// SEH boundary for ref_dump_find_class: the __try frame holds only pointers, and the lookup runs in a noinline callee.
__declspec(noinline) static bool seh_ref_dump_find(const std::wstring *name, UClass **out)
{
    __try
    {
        *out = ref_dump_find_class(*name);
        return true;
    }
    __except (NOLA_SEH_FILTER("ref_dump_find"))
    {
        return false;
    }
}

std::string ref_dump_class(const char *clsName)
{
    std::string name = clsName ? clsName : "";
    auto is_ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    size_t b = 0, e = name.size();
    while (b < e && is_ws(name[b]))
        ++b;
    while (e > b && is_ws(name[e - 1]))
        --e;
    name = name.substr(b, e - b);
    if (name.empty())
        return "usage: nola debug refdump <ClassName>";
    const std::wstring wname = u2w(name);
    UClass *cls = nullptr;
    if (!seh_ref_dump_find(&wname, &cls))
        return "refdump: fault while resolving " + name + " (see nola debug seh)";
    if (!cls)
        return "refdump: class not found: " + name;
    auto walk = std::make_unique<in::RefDumpWalk>();
    if (!in::seh_ref_dump_walk(cls, walk.get()))
        return "refdump: fault while walking " + name + " (see nola debug seh)";
    std::string out = "refdump: " + name + " -> " + w2u(walk->full);
    out += "\n  chain:";
    for (uint32_t i = 0; i < walk->nChain; ++i)
        out += (i ? " > " : " ") + w2u(walk->chain[i]);
    if (walk->chainTruncated)
        out += " > ...";
    out += "\n  props: showing " + std::to_string(walk->nProps) + " of " + std::to_string(walk->propsTotal);
    char buf[48];
    for (uint32_t i = 0; i < walk->nProps; ++i)
    {
        const in::RefDumpProp &p = walk->props[i];
        std::snprintf(buf, sizeof buf, "\n  +0x%04X (%uB) ", static_cast<unsigned>(p.off),
                      static_cast<unsigned>(p.size));
        out += buf;
        out += w2u(p.name);
        out += " : ";
        out += w2u(p.type);
    }
    if (walk->propsTotal > walk->nProps)
        out += "\n  ... (+" + std::to_string(walk->propsTotal - walk->nProps) + " more)";
    out += "\n  fns: showing " + std::to_string(walk->nFns) + " of " + std::to_string(walk->fnsTotal);
    for (uint32_t i = 0; i < walk->nFns; ++i)
    {
        const in::RefDumpFn &f = walk->fns[i];
        out += "\n  fn " + w2u(f.name) + " (params=" + std::to_string(f.params) + ")";
    }
    if (walk->fnsTotal > walk->nFns)
        out += "\n  ... (+" + std::to_string(walk->fnsTotal - walk->nFns) + " more)";
    return out;
}

namespace
{
in::RefPerf collect_ref_perf(bool reset_win)
{
    in::RefPerf p;
    {
        std::lock_guard<std::mutex> g(in::g_hmu);
        p.hdrop = in::g_hdrop;
    }
    p.pe_fail = g_peFail;
    p.no_fn = g_noFn;
    p.find_calls = g_findCalls;
    p.find_hits = g_findHits;
    p.find_ms = g_findMs;
    p.find_max_ms = g_findMaxMs;
    p.cache_all = all_cache().size();
    p.cache_first = first_cache().size();
    p.cache_path = path_cache().size();
    p.cache_fn = fn_cache().size();
    p.cache_po = po_cache().size();
    p.uobjects = (int64_t)FUObjectArray::GetNumElements();
    for (auto &[cls, st] : find_stats())
    {
        if (st.calls == 0 && st.hits == 0)
            continue;
        p.top_finds.push_back({x0::in::w2u(cls), st.calls, st.hits, st.last_n, st.ms, st.max_ms});
    }
    std::sort(p.top_finds.begin(), p.top_finds.end(), [](const in::RefFindRow &a, const in::RefFindRow &b) {
        return a.ms != b.ms ? a.ms > b.ms : a.calls > b.calls;
    });
    if (p.top_finds.size() > 8)
        p.top_finds.resize(8);
    if (reset_win)
    {
        g_findCalls = 0;
        g_findHits = 0;
        g_findMs = 0;
        g_findMaxMs = 0;
        find_stats().clear();
    }
    return p;
}

struct RefPerfBind
{
    RefPerfBind()
    {
        in::ref_perf_fn() = &collect_ref_perf;
    }
} g_refPerfBind;

struct RefMissBind
{
    RefMissBind()
    {
        x0::hot::on_shutdown([] { ref_miss_clear(); });
    }
} g_refMissBind;
} // namespace
} // namespace x0
