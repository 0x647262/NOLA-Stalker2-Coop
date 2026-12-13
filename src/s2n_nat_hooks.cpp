// Native engine binding for the NAT layer: the reflected-call and property caches,
// the class registry, the asset cache, the RVAs and PolyHook detours, the inline
// patch stubs (including the aggro scorer) and the install entry point.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include "nola_seh.h"
#include "s2m_hitshield.h"
#include "s2n_nat_internal.h"
#include "s2n_stimm.h"

extern "C" void s2n_nat_wshot_bullet_none(uint64_t, double, double, double, double, double, double)
{
}
#pragma comment(linker, "/alternatename:s2m_wshot_nat_bullet=s2n_nat_wshot_bullet_none")

namespace s2nat_impl
{
// Native module base lookup; tests inject a synthetic image here.
static auto real_base_module() -> HMODULE
{
    return GetModuleHandleW(nullptr);
}
static BaseModuleFn g_baseModule = &real_base_module;
auto base_module() -> HMODULE
{
    return g_baseModule();
}
void set_base_module_for_test(HMODULE (*fn)())
{
    g_baseModule = fn ? fn : &real_base_module;
}
auto now_s() -> double
{
    return nola::diag::now();
}

auto logl(x0::LogLevel lvl, const std::string &s) -> void
{
    x0::log(lvl, s);
}
auto logl(const std::string &s) -> void
{
    x0::log(x0::LogLevel::Info, s);
}
auto wall_ms_now() -> long long
{
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)(u.QuadPart / 10000ULL);
}
auto ST() -> std::string
{
    return nola::time::st(wall_ms_now());
}

Cfg C;
extern const x0::Flag f_natfloor("natfloor", int64_t{1});
extern const x0::Flag f_nattalk("nattalk", int64_t{1});

auto pe_seh(UObject *o, UFunction *f, void *p) -> bool
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        o->ProcessEvent(f, p);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return false;
    }
}

std::unordered_map<void *, nola::WStrMap<UFunction *>> g_fn;
uint64_t g_reflGen = 1;
auto fn_of(UObject *o, const wchar_t *name) -> UFunction *
{
    UClass *c = o ? o->GetClassPrivate() : nullptr;
    if (!c)
        return nullptr;
    auto &m = g_fn[c];
    auto it = m.find(std::wstring_view(name));
    if (it != m.end())
        return it->second;
    UFunction *f = o->GetFunctionByNameInChain(name);
    m.emplace(std::wstring(name), f);
    return f;
}

std::unordered_map<void *, nola::WStrMap<PropHit>> g_fnProps;
std::unordered_map<void *, nola::WStrMap<PropHit>> g_clsProps;
std::unordered_map<FProperty *, bool> g_boolProps;
uint64_t g_propLookups = 0, g_propHits = 0, g_propMisses = 0;
std::map<std::string, int> g_propMissWho;

auto note_prop_miss(const wchar_t *n) -> void
{
    ++g_propMisses;
    if (g_propMissWho.size() < 32 || g_propMissWho.count(w2u(n)))
        ++g_propMissWho[w2u(n)];
}

auto prop_cache(UFunction *f, const wchar_t *n) -> PropHit
{
    ++g_propLookups;
    auto &m = g_fnProps[f];
    auto it = m.find(std::wstring_view(n));
    if (it != m.end())
    {
        ++g_propHits;
        return it->second;
    }
    FProperty *p = f ? f->FindProperty(FName(n, FNAME_Add)) : nullptr;
    PropHit hit{p, p ? p->GetOffset_Internal() : 0, 0};
    m.emplace(std::wstring(n), hit);
    if (!p)
        note_prop_miss(n);
    return hit;
}

auto class_prop(UObject *o, const wchar_t *n) -> PropHit
{
    ++g_propLookups;
    UClass *c = o ? o->GetClassPrivate() : nullptr;
    if (!c)
    {
        note_prop_miss(n);
        return {};
    }
    auto &m = g_clsProps[c];
    auto it = m.find(std::wstring_view(n));
    if (it != m.end())
    {
        ++g_propHits;
        return it->second;
    }
    FProperty *p = o->GetPropertyByNameInChain(n);
    PropHit hit{p, p ? p->GetOffset_Internal() : 0, 0};
    m.emplace(std::wstring(n), hit);
    if (!p)
        note_prop_miss(n);
    return hit;
}

auto is_bool(FProperty *p) -> bool
{
    if (!p)
        return false;
    auto it = g_boolProps.find(p);
    if (it != g_boolProps.end())
        return it->second;
    bool b = p->GetClass().GetFName().ToString() == STR("BoolProperty");
    g_boolProps[p] = b;
    return b;
}

int g_peFail = 0, g_noFn = 0;
std::unordered_map<std::string, int> g_peWho;
auto pe_note(UFunction *f) -> void
{
    try
    {
        ++g_peWho[f ? w2u(f->GetFullName()) : std::string("?")];
    }
    catch (...)
    {
    }
}
auto pe_last() -> std::string
{
    std::string s;
    for (auto &[k, v] : g_peWho)
        s += k + " x" + std::to_string(v) + "; ";
    return s.empty() ? "-" : s;
}

auto c_bool(UObject *o, const wchar_t *fnName, bool def) -> bool
{
    Call c(o, fnName);
    return c.run() ? c.rb() : def;
}
auto c_float(UObject *o, const wchar_t *fnName, float def) -> float
{
    Call c(o, fnName);
    return c.run() ? c.rf() : def;
}
auto c_obj(UObject *o, const wchar_t *fnName) -> UObject *
{
    Call c(o, fnName);
    return c.run() ? c.ro() : nullptr;
}
auto c_vec(UObject *o, const wchar_t *fnName, double &x, double &y, double &z) -> bool
{
    Call c(o, fnName);
    return c.run() && c.rv(x, y, z);
}
auto c_set_bool(UObject *o, const wchar_t *fnName, const wchar_t *arg, bool v) -> bool
{
    Call c(o, fnName);
    c.bl(arg, v);
    return c.run();
}

auto bool_masks_nat(FBoolProperty *bp, int baseOff, int limitSz, uint16_t &byteOff, uint8_t &readMask,
                    uint8_t &writeBit) -> void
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
        if ((rm != 0 || p0[i] != 0) && (limitSz <= 0 || baseOff + i < limitSz))
        {
            byteOff = (uint16_t)(baseOff + i);
            readMask = rm ? rm : p0[i];
            writeBit = p0[i] ? p0[i] : rm;
            return;
        }
    }
}

auto rd_u8_seh(const uint8_t *p) -> int;
auto rd_p_seh(const uint8_t *p) -> UObject *;
auto mem_eq_seh(const uint8_t *p, const uint8_t *b, size_t n) -> bool;
auto off_of(UObject *o, const wchar_t *n) -> int;
auto wr_v3_seh(uint8_t *p, double x, double y, double z) -> bool;
auto stop_death_velocity(UObject *a) -> bool;

auto prop_obj(UObject *o, const wchar_t *n) -> UObject *
{
    if (!o)
        return nullptr;
    FProperty *p = class_prop(o, n).prop;
    if (!p || p->GetSize() != 8)
        return nullptr;
    return *reinterpret_cast<UObject **>(reinterpret_cast<uint8_t *>(o) + p->GetOffset_Internal());
}
auto prop_bool(UObject *o, const wchar_t *n, bool def) -> bool
{
    if (!o)
        return def;
    FProperty *p = class_prop(o, n).prop;
    if (!p)
        return def;
    uint8_t *d = reinterpret_cast<uint8_t *>(o) + p->GetOffset_Internal();
    return is_bool(p) ? static_cast<FBoolProperty *>(p)->GetPropertyValue(d) : (*d != 0);
}
auto prop_set_bool(UObject *o, const wchar_t *n, bool v) -> bool
{
    if (!o)
        return false;
    FProperty *p = class_prop(o, n).prop;
    if (!p)
        return false;
    const bool isb = is_bool(p);
    uint8_t *d = reinterpret_cast<uint8_t *>(o) + p->GetOffset_Internal();
    __try
    {
        if (isb)
            static_cast<FBoolProperty *>(p)->SetPropertyValue(d, v);
        else
            *d = v ? 1 : 0;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

auto loc_of(UObject *a, double &x, double &y, double &z) -> bool
{
    static FastFn ff;
    return ff.call_vec(a, STR("K2_GetActorLocation"), x, y, z);
}
auto yaw_of(UObject *a) -> double
{
    static FastFn ff;
    double p = 0, yw = 0, r = 0;
    ff.call_vec(a, STR("K2_GetActorRotation"), p, yw, r);
    return yw;
}
auto alive_of(UObject *a) -> bool
{
    static FastFn ff;
    return ff.call_bool(a, STR("IsAlive"), false);
}
auto pooled(double x, double y) -> bool
{
    return std::fabs(x) < 100 && std::fabs(y) < 100;
}
std::vector<NCls> g_cls;
size_t g_clsBaseN = 0;
uint64_t g_clsEpoch = 0;
std::unordered_map<void *, int> g_clsOf;
auto cls_ready() -> void
{
    if (!g_cls.empty())
        return;
    g_cls.push_back({C.natcls, false, C.natsid, 0});
    g_clsBaseN = g_cls.size();
    g_clsOf.clear();
}
auto cls_of(UObject *o) -> int
{
    if (!o)
        return -1;
    cls_ready();
    uint64_t ep = x0::local_world_epoch();
    if (ep && g_clsEpoch && ep != g_clsEpoch)
    {
        g_clsOf.clear();
        if (g_cls.size() > g_clsBaseN)
            g_cls.resize(g_clsBaseN);
    }
    if (ep)
        g_clsEpoch = ep;
    UClass *c = o->GetClassPrivate();
    if (!c)
        return -1;
    auto it = g_clsOf.find(c);
    if (it != g_clsOf.end())
        return it->second;
    int r = -1;
    for (UStruct *s = c; s && r < 0; s = s->GetSuperStruct())
    {
        std::wstring n = s->GetName();
        for (int i = 0; i < (int)g_cls.size(); ++i)
            if (g_cls[i].cls == n)
            {
                r = i;
                break;
            }
    }
    if (r < 0 && C.natdyncls && g_cls.size() < g_clsBaseN + 64)
    {
        std::wstring cn = c->GetName();
        if (cn.rfind(L"BP_AI_", 0) == 0 && cn != C.natcls && fn_of(o, STR("GetHP")) && fn_of(o, STR("GetMaxHP")) &&
            fn_of(o, STR("IsAlive")))
        {
            r = (int)g_cls.size();
            g_cls.push_back({cn, true, L"", 20000.0, {180, 420, 650}, false, true});
            logl("npc.cls_dyn cls=" + lf_q(w2u(cn)) + " idx=" + std::to_string(r));
        }
    }
    g_clsOf[c] = r;
    return r;
}
auto cls_mut(int i) -> bool
{
    return i >= 0 && i < (int)g_cls.size() && g_cls[i].mut;
}
auto cls_phantom(int i) -> bool
{
    return i >= 0 && i < (int)g_cls.size() && g_cls[i].phantom;
}
auto cls_sid(int i) -> std::wstring
{
    if (i < 0 || i >= (int)g_cls.size() || g_cls[i].cls == C.natcls)
        return C.natsid;
    return g_cls[i].sid;
}
auto cls_by_sid(const std::wstring &sid) -> int
{
    if (sid.empty())
        return -1;
    for (int i = 0; i < (int)g_cls.size(); ++i)
        if (cls_sid(i) == sid)
            return i;
    return -1;
}
auto cls_cut(int i) -> double
{
    if (i < 0 || i >= (int)g_cls.size())
        return 4000.0;
    if (g_cls[i].dyn)
        return std::max(20000.0, g_cls[i].hpmax * 4.0);
    return std::max(4000.0, g_cls[i].hpmax + 1.0);
}
auto local_garbage(UObject *r) -> bool;
auto nat_list_gap_s() -> double
{
    static const x0::Flag f_natlistgap{"natlistgap", 0.25};
    return std::clamp(f_natlistgap.d(), 0.05, 5.0);
}
auto nat_cli_r() -> double
{
    static const x0::Flag f_natclir{"natclir", int64_t(18000)};
    return static_cast<double>(f_natclir.i());
}
s2n_cli::SpawnWaitGuard g_spawnWait{};

auto wref_obj_obs_seh(UObject *o, const FName &nm, s2nwref::ObjObs &out) -> bool
{
    if (!o)
        return false;
    __try
    {
        out.dead = o->HasAnyFlags(static_cast<EObjectFlags>(0x18000));
        out.hasClass = o->GetClassPrivate() != nullptr;
        out.nameEq = o->GetNamePrivate() == nm;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

auto idx_actor_live(UObject *o) -> bool
{
    if (!o)
        return false;
    if (x0::fi("natidxlive", 1) != 1)
        return true;
    if (!is_real_fast(o))
        return false;
    __try
    {
        return !o->HasAnyFlags(static_cast<EObjectFlags>(0x18000)) && o->GetClassPrivate() != nullptr;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

auto actor_spawn_ready_seh(UObject *o) -> bool
{
    __try
    {
        if (!o)
            return false;
        const uint8_t b = *(reinterpret_cast<const uint8_t *>(o) + s2n::off::kActorSpawnBitOff);
        return (b & s2n::off::kActorSpawnBitMask) != 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return true; // fail-open on SEH fault
    }
}

auto spawn_wait_filter_skip(UObject *o) -> bool
{
    const bool flagOn = x0::fi("natspawnwait", 1) == 1;
    if (!g_spawnWait.active(flagOn))
        return false;
    return g_spawnWait.should_skip(flagOn, actor_spawn_ready_seh(o));
}

auto spawn_wait_note_scan(int scanned, int skipped, UObject *localPawn) -> void
{
    const bool flagOn = x0::fi("natspawnwait", 1) == 1;
    if (!g_spawnWait.active(flagOn))
        return;
    if (localPawn)
    {
        if (g_spawnWait.check_bhidden_canary(flagOn, off_of(localPawn, STR("bHidden"))))
            logl(x0::LogLevel::Warn, "natspawnwait.canary_fail act=auto_disable");
        if (g_spawnWait.check_local_pawn(flagOn, actor_spawn_ready_seh(localPawn)))
            logl(x0::LogLevel::Warn, "natspawnwait.offset_shift act=auto_disable");
    }
    if (g_spawnWait.note_scan(flagOn, scanned, skipped))
        logl(x0::LogLevel::Warn, "natspawnwait.fail_open act=auto_disable scanned=" + std::to_string(scanned) +
                                     " skipped=" + std::to_string(skipped));
}

auto pawn_scan_cached(std::vector<UObject *> &out) -> void
{
    out.clear();
    std::vector<x0::Ref> refs = x0::all_of(L"Pawn", nat_list_gap_s());
    out.reserve(refs.size());
    UObject *lp = H.me.r.get();
    if (!lp)
        lp = K.me.r.get();
    int scanned = 0;
    int skipped = 0;
    for (const x0::Ref &r : refs)
    {
        UObject *o = r.get();
        if (!o || o->HasAnyFlags(RF_ClassDefaultObject) || local_garbage(o))
            continue;
        ++scanned;
        if (o != lp && spawn_wait_filter_skip(o))
        {
            ++skipped;
            continue;
        }
        out.push_back(o);
    }
    spawn_wait_note_scan(scanned, skipped, lp);
}
auto cls_all(std::vector<UObject *> &out, std::vector<UObject *> *rawPawns) -> void
{
    std::vector<UObject *> localAll;
    std::vector<UObject *> &all = rawPawns ? *rawPawns : localAll;
    pawn_scan_cached(all);
    for (UObject *o : all)
    {
        int ci = cls_of(o);
        if (ci >= 0 && (C.natmut || !g_cls[ci].mut))
            out.push_back(o);
    }
}

auto wall_ms() -> int64_t
{
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (int64_t)(u.QuadPart / 10000ULL);
}
auto vend_table() -> const std::vector<VRow> &
{
    static const std::vector<VRow> rows = [] {
        std::vector<VRow> out;
        std::string txt;
        if (!x0::data("s2u_vendor.tsv", txt))
            return out;
        std::map<long long, std::vector<std::string>> cols;
        size_t pos = 0;
        while (pos < txt.size())
        {
            size_t nl = txt.find('\n', pos);
            std::string_view line(txt.data() + pos, (nl == std::string::npos ? txt.size() : nl) - pos);
            pos = (nl == std::string::npos) ? txt.size() : nl + 1;
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (line.empty())
                continue;
            std::vector<std::string_view> c;
            size_t b = 0;
            while (true)
            {
                size_t t = line.find('\t', b);
                c.push_back(line.substr(b, t == std::string_view::npos ? std::string_view::npos : t - b));
                if (t == std::string_view::npos)
                    break;
                b = t + 1;
            }
            if (c.size() < 5 || c[0] != "srows")
                continue;
            if (c[1].size() < 2 || c[2].size() < 2 || c[1][0] != 'i' || c[2][0] != 'i')
                continue;
            long long ri = std::atoll(std::string(c[1].substr(1)).c_str());
            long long ci = std::atoll(std::string(c[2].substr(1)).c_str());
            if (ri < 1 || ci < 1 || ci > 5)
                continue;
            auto &r = cols[ri];
            if (r.size() < 5)
                r.resize(5);
            r[static_cast<size_t>(ci - 1)] = std::string(c[4]);
        }
        out.reserve(cols.size());
        for (const auto &kv : cols)
        {
            const auto &r = kv.second;
            out.push_back({std::atof(r[0].c_str()), std::atof(r[1].c_str()), std::atof(r[2].c_str()), r[3], r[4]});
        }
        return out;
    }();
    return rows;
}
auto vend_pick(const std::vector<VPos> &live, const std::vector<s2nmc::Pt> &cs, double R,
               std::unordered_set<UObject *> &out) -> int
{
    const auto &vt = vend_table();
    return s2nmc::vend_rows(vt.data(), vt.size(), live, cs, R, C.natvendr, out);
}

auto obj_index_seh(const void *p, int32_t &out) -> bool
{
    uintptr_t u = reinterpret_cast<uintptr_t>(p);
    if (u < 0x10000 || (u & 7))
        return false;
    __try
    {
        out = reinterpret_cast<const UObject *>(p)->GetInternalIndex();
        return out >= 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto is_real_fast(const void *p) -> bool
{
    uintptr_t u = reinterpret_cast<uintptr_t>(p);
    if (u < 0x10000 || (u & 7) != 0)
        return false;
    int32_t idx = -1;
    if (!obj_index_seh(p, idx))
        return false;
    if (idx < 0 || idx >= FUObjectArray::GetNumElements())
        return false;
    FUObjectItem *it = FUObjectArray::IndexToObject(idx);
    if (!it || it->GetUObject() != p)
        return false;
    if (it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21))))
        return false;
    return true;
}

WRef g_med, g_ai2, g_dc, g_op, g_vp, g_rk, g_build;
auto single(WRef &r, const wchar_t *cls) -> UObject *
{
    if (UObject *o = r.get())
        return o;
    UObject *o = UObjectGlobals::FindFirstOf(cls);
    r.set(o);
    return o;
}
auto mediator() -> UObject *
{
    if (UObject *o = g_med.get())
        return o;
    UObject *o =
        UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr, STR("/Script/Stalker2.Default__CppMediator"));
    g_med.set(o);
    return o;
}
auto guid_of(UObject *a) -> int32_t
{
    UObject *m = mediator();
    if (!m || !a)
        return 0;
    Call c(m, STR("GetGUID"));
    c.ob(STR("Actor"), a);
    return c.run() ? c.ri() : 0;
}
WRef g_qbl;
int g_qgCalls = 0, g_qgFail = 0, g_qgSkip = 0, g_qgThrow = 0;
std::string g_qgLast = "-";
auto qg_of(UObject *a, bool *thr) -> std::string
{
    if (!a)
        return std::string();
    UObject *l = g_qbl.get();
    if (!l)
    {
        l = UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr,
                                                        STR("/Script/Stalker2.Default__QuestBindingFunctionLibrary"));
        g_qbl.set(l);
    }
    if (!l)
    {
        ++g_qgFail;
        return std::string();
    }
    Call c(l, STR("GetPlaceholderGuidByUObject"));
    c.ob(STR("InObject"), a);
    ++g_qgCalls;
    if (!c.run())
    {
        ++g_qgFail;
        if (thr)
            *thr = !c.bad;
        return std::string();
    }
    uint8_t *d = c.at(STR("ReturnValue"), 16);
    if (!d)
    {
        ++g_qgFail;
        return std::string();
    }
    int32_t g[4];
    std::memcpy(g, d, sizeof g);
    return s2nmc::qg_hex(g);
}
auto pid_of(UObject *a) -> int32_t
{
    UObject *m = mediator();
    if (!m || !a)
        return 0;
    Call c(m, STR("GetPrototypeID"));
    c.ob(STR("Actor"), a);
    return c.run() ? c.ri() : 0;
}
auto focus_of(UObject *a) -> UObject *
{
    UObject *m = mediator();
    if (!m || !a)
        return nullptr;
    Call c(m, STR("GetFocusedEnemy"));
    c.ob(STR("Obj"), a);
    return c.run() ? c.ro() : nullptr;
}
auto cc_uid(WRef &r, const wchar_t *cls, const wchar_t *fnName, const wchar_t *arg, int32_t uid) -> bool
{
    UObject *m = single(r, cls);
    if (!m)
        return false;
    Call c(m, fnName);
    c.i(arg, uid);
    return c.run();
}

auto c_u8(UObject *o, const wchar_t *fnName, int def) -> int
{
    Call c(o, fnName);
    if (!c.run())
        return def;
    FProperty *p = c.P(STR("ReturnValue"));
    return p ? (int)c.b[p->GetOffset_Internal()] : def;
}
auto anim_of(UObject *comp) -> UObject *
{
    return comp ? c_obj(comp, STR("GetAnimInstance")) : nullptr;
}
std::unordered_map<void *, nola::WStrMap<int>> g_off168;
auto off_of(UObject *o, const wchar_t *n) -> int
{
    UClass *c = o ? o->GetClassPrivate() : nullptr;
    if (!c)
        return -1;
    auto &m = g_off168[c];
    auto it = m.find(std::wstring_view(n));
    if (it != m.end())
        return it->second;
    FProperty *p = o->GetPropertyByNameInChain(n);
    int v = p ? p->GetOffset_Internal() : -1;
    m.emplace(std::wstring(n), v);
    return v;
}
auto rd_u8_seh(const uint8_t *p) -> int
{
    __try
    {
        return *p;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
auto rd_f_seh(const uint8_t *p) -> float
{
    __try
    {
        return *reinterpret_cast<const float *>(p);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0.f;
    }
}
auto rd_d_seh(const uint8_t *p) -> double
{
    __try
    {
        return *reinterpret_cast<const double *>(p);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0.0;
    }
}
auto wr_f_seh(uint8_t *p, float v) -> bool
{
    __try
    {
        *reinterpret_cast<float *>(p) = v;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto wr_u8_seh(uint8_t *p, int v) -> bool
{
    __try
    {
        *p = (uint8_t)v;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto rd_p_seh(const uint8_t *p) -> UObject *
{
    __try
    {
        return *reinterpret_cast<UObject *const *>(p);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return nullptr;
    }
}
auto obj_at(UObject *o, const wchar_t *n) -> UObject *
{
    if (!o)
        return nullptr;
    int off = off_of(o, n);
    return off >= 0 ? rd_p_seh(reinterpret_cast<const uint8_t *>(o) + off) : nullptr;
}
auto anim_fast(UObject *comp) -> UObject *
{
    if (!comp)
        return nullptr;
    if (UObject *ai = obj_at(comp, STR("AnimScriptInstance")))
        return ai;
    return anim_of(comp);
}
constexpr uintptr_t kCoverVtRva = 0x8e76b60;
int g_covSent = 0, g_covW = 0, g_covClr = 0, g_covBad = 0;
auto cov_raw_seh(uint8_t *S, uint8_t raw[0xa0], int16_t &pp, int16_t &pv) -> bool
{
    __try
    {
        uint8_t *cbp = *reinterpret_cast<uint8_t **>(S + 0x58);
        if (reinterpret_cast<uintptr_t>(cbp) >= 0x10000 &&
            *reinterpret_cast<uintptr_t *>(cbp) - reinterpret_cast<uintptr_t>(base_module()) == kCoverVtRva &&
            cbp[0x910] == 1)
        {
            std::memcpy(raw, cbp + 0x870, 0xa0);
            pp = static_cast<int16_t>(cbp[0x930]);
            pv = static_cast<int16_t>(cbp[0x931]);
            return true;
        }
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
    }
    return false;
}
auto cov_hex(uint8_t *S, int uid, char *vb, size_t n) -> int
{
    static constexpr char kHex[17] = "0123456789abcdef";
    uint8_t raw[0xa0];
    int16_t pp = 0, pv = 0;
    if (!cov_raw_seh(S, raw, pp, pv))
        return 0;
    int vn = snprintf(vb, n, "v%d,", uid);
    if (vn <= 0 || (size_t)vn + 0x140 + 16 > n)
        return 0;
    char *dst = vb + vn;
    for (int q = 0; q < 0xa0; ++q)
    {
        uint8_t b = raw[q];
        dst[q * 2] = kHex[b >> 4];
        dst[q * 2 + 1] = kHex[b & 0xf];
    }
    vn += 0x140;
    vn += snprintf(vb + vn, n - (size_t)vn, ",%d,%d", (int)pp, (int)pv);
    return vn;
}
auto ai_s_of(UObject *a) -> uint8_t *
{
    if (!a)
        return nullptr;
    __try
    {
        uint8_t *p = *reinterpret_cast<uint8_t **>(reinterpret_cast<uint8_t *>(a) + s2n::off::kObjData);
        if (reinterpret_cast<uintptr_t>(p) < s2n::off::kMinValidPtr)
            return nullptr;
        p = *reinterpret_cast<uint8_t **>(p + 0x660);
        if (reinterpret_cast<uintptr_t>(p) < 0x10000)
            return nullptr;
        p = *reinterpret_cast<uint8_t **>(p + 0x38);
        if (reinterpret_cast<uintptr_t>(p) < 0x10000)
            return nullptr;
        volatile uint8_t t = p[0x1ad];
        (void)t;
        return p;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return nullptr;
    }
}
auto anim_state(UObject *ai, AnimSt &s) -> bool
{
    if (!ai)
        return false;
    int sd = off_of(ai, STR("StateData")), wd = off_of(ai, STR("WeaponData")), la = off_of(ai, STR("LookAtData"));
    auto *b = reinterpret_cast<const uint8_t *>(ai);
    if (sd >= 0)
    {
        int v = rd_u8_seh(b + sd + 0x9);
        s.inCombat = v < 0 ? -1 : (v != 0);
    }
    if (wd >= 0)
    {
        int v = rd_u8_seh(b + wd);
        s.hasW = v < 0 ? -1 : (v != 0);
    }
    if (la >= 0)
        s.ls = rd_u8_seh(b + la + 0x132);
    if (const HitDataLayout *hl = hit_layout_of(ai))
    {
        int part = -1;
        float dir = 0.f, hv = 0.f;
        if (hit_read_seh(ai, hl, part, dir, hv))
        {
            s.hitPart = part;
            s.hitDir = dir;
            s.hitV = hv;
        }
    }
    return true;
}
auto shooter_on(UObject *a) -> int
{
    static WRef cls;
    UObject *sc = cls.get();
    if (!sc)
    {
        sc = UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr,
                                                         STR("/Script/Stalker2.ShootingWeaponComponent"));
        cls.set(sc);
    }
    if (!sc || !a)
        return -1;
    std::vector<UObject *> hosts{a};
    if (UObject *w = c_obj(a, STR("GetWeaponInHandsMeshComponent")))
        if (UObject *ow = c_obj(w, STR("GetOwner")); ow && ow != a)
            hosts.push_back(ow);
    int n = 0;
    for (UObject *h : hosts)
    {
        Call c(h, STR("GetComponentByClass"));
        c.ob(STR("ComponentClass"), sc);
        if (!c.run())
            continue;
        if (UObject *comp = c.ro())
        {
            c_set_bool(comp, STR("SetComponentTickEnabled"), STR("bEnabled"), true);
            c_set_bool(comp, STR("Activate"), STR("bReset"), false);
            ++n;
        }
    }
    return n;
}
auto brain_of(UObject *a) -> UObject *
{
    UObject *ctl = a ? c_obj(a, STR("GetController")) : nullptr;
    return ctl ? prop_obj(ctl, STR("BrainComponent")) : nullptr;
}
auto brain_st(UObject *a) -> int
{
    UObject *bc = brain_of(a);
    if (!bc)
        return -1;
    return (c_bool(bc, STR("IsRunning"), false) ? 1 : 0) | (c_bool(bc, STR("IsPaused"), false) ? 2 : 0);
}
auto mont_cur(UObject *ai) -> UObject *
{
    return ai ? c_obj(ai, STR("GetCurrentActiveMontage")) : nullptr;
}
auto mont_pos(UObject *ai, UObject *m) -> float
{
    Call c(ai, STR("Montage_GetPosition"));
    c.ob(STR("Montage"), m);
    return c.run() ? c.rf() : -1.f;
}
auto mont_playing(UObject *ai, UObject *m) -> bool
{
    Call c(ai, STR("Montage_IsPlaying"));
    c.ob(STR("Montage"), m);
    return c.run() && c.rb();
}
auto mont_seq_len(UObject *m) -> float
{
    if (!m)
        return -1.f;
    static FastProp fpSeqLen;
    const FastProp::Slot *sl = fpSeqLen.resolve(m, STR("SequenceLength"), false);
    if (!sl || sl->off < 0 || sl->sz != 4)
        return -1.f;
    const float len = rd_f_seh(reinterpret_cast<const uint8_t *>(m) + sl->off);
    return std::isfinite(len) && len > 0.f ? len : -1.f;
}
auto mont_play(UObject *ai, UObject *m, float at, bool stopAll, float rate) -> float
{
    Call c(ai, STR("Montage_Play"));
    c.ob(STR("MontageToPlay"), m)
        .fl(STR("InPlayRate"), rate)
        .i(STR("ReturnValueType"), 0)
        .fl(STR("InTimeToStartMontageAt"), at)
        .bl(STR("bStopAllMontages"), stopAll);
    return c.run() ? c.rf() : -1.f;
}
auto mont_stop(UObject *ai, UObject *m, float blend) -> bool
{
    Call c(ai, STR("Montage_Stop"));
    c.fl(STR("InBlendOutTime"), blend).ob(STR("Montage"), m);
    return c.run();
}
auto mont_setpos(UObject *ai, UObject *m, float p) -> bool
{
    Call c(ai, STR("Montage_SetPosition"));
    c.ob(STR("Montage"), m).fl(STR("NewPosition"), p);
    return c.run();
}
auto mont_inst(UObject *ai, UObject *m) -> uint8_t *
{
    __try
    {
        uint8_t *arr = reinterpret_cast<uint8_t *>(ai) + 0xa0;
        uint8_t **d = *reinterpret_cast<uint8_t ***>(arr);
        int n = *reinterpret_cast<int32_t *>(arr + 8);
        if (!d || n <= 0 || n > 32)
            return nullptr;
        for (int i = n - 1; i >= 0; --i)
        {
            uint8_t *in = d[i];
            if (reinterpret_cast<uintptr_t>(in) < 0x10000 || *reinterpret_cast<UObject **>(in) != m)
                continue;
            if (*reinterpret_cast<float *>(in + 0x1c0) != 0.f)
                return in;
        }
        return nullptr;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return nullptr;
    }
}
auto mont_active(UObject *ai, UObject **out, int cap) -> int
{
    __try
    {
        uint8_t *arr = reinterpret_cast<uint8_t *>(ai) + 0xa0;
        uint8_t **d = *reinterpret_cast<uint8_t ***>(arr);
        int n = *reinterpret_cast<int32_t *>(arr + 8);
        if (!d || n <= 0 || n > 32)
            return 0;
        int k = 0;
        for (int i = 0; i < n && k < cap; ++i)
        {
            uint8_t *in = d[i];
            if (reinterpret_cast<uintptr_t>(in) < 0x10000)
                continue;
            UObject *m = *reinterpret_cast<UObject **>(in);
            if (!m || *reinterpret_cast<float *>(in + 0x1c0) == 0.f)
                continue;
            out[k++] = m;
        }
        return k;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
auto mont_nx_raw(uint8_t *in, float &rate, int32_t *nx, int cap) -> int
{
    __try
    {
        rate = *reinterpret_cast<float *>(in + 0x19c);
        int32_t *d = *reinterpret_cast<int32_t **>(in + 0x158);
        int n = *reinterpret_cast<int32_t *>(in + 0x160);
        if (!d || n <= 0 || n > cap)
            return 0;
        for (int i = 0; i < n; ++i)
            nx[i] = d[i];
        return n;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
auto msec_rd(uint8_t *arr, int i, int es, int so, uint64_t &out) -> bool
{
    __try
    {
        uint8_t *d = *reinterpret_cast<uint8_t **>(arr);
        int n = *reinterpret_cast<int32_t *>(arr + 8);
        if (!d || i < 0 || i >= n)
            return false;
        out = *reinterpret_cast<uint64_t *>(d + (size_t)i * es + so);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
int g_msOff = -2, g_msEs = 0, g_msSo = 0;
int g_msRate = 0, g_msNext = 0, g_msMis = 0, g_msFail = 0;
int g_mxWait = 0, g_mxEnd = 0, g_mxOther = 0, g_mxLog = 0, g_mRefresh = 0, g_mxShort = 0, g_natDesyncLog = 0;
auto msec_name(UObject *m, int i, uint64_t &out) -> bool
{
    if (g_msOff == -2)
    {
        g_msOff = -1;
        auto *ap = CastField<FArrayProperty>(m->GetPropertyByNameInChain(STR("CompositeSections")));
        auto *sp = ap ? CastField<FStructProperty>(ap->GetInner()) : nullptr;
        FProperty *np = sp && sp->GetStruct() ? sp->GetStruct()->FindProperty(FName(STR("SectionName"))) : nullptr;
        if (np && np->GetSize() == 8)
        {
            g_msOff = ap->GetOffset_Internal();
            g_msEs = sp->GetSize();
            g_msSo = np->GetOffset_Internal();
        }
    }
    if (g_msOff < 0)
        return false;
    return msec_rd(reinterpret_cast<uint8_t *>(m) + g_msOff, i, g_msEs, g_msSo, out);
}
auto msec_starts_raw(uint8_t *arr, int es, float *st, int cap) -> int
{
    __try
    {
        uint8_t *d = *reinterpret_cast<uint8_t **>(arr);
        int n = *reinterpret_cast<int32_t *>(arr + 8);
        if (!d || n <= 0 || n > cap)
            return 0;
        for (int i = 0; i < n; ++i)
        {
            uint8_t *el = d + (size_t)i * es;
            float sb = *reinterpret_cast<float *>(el + 0x1c), sl = *reinterpret_cast<float *>(el + 0x20),
                  lv = *reinterpret_cast<float *>(el + 0x24);
            int lm = el[0x18];
            st[i] = lm == 1 ? sb + lv : lm == 2 ? sb + lv * sl : lv;
        }
        return n;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
int g_msKeep = 0, g_msWrap = 0, g_msClamp = 0, g_msLoop = 0;
auto msec_at(UObject *m, double pos, double at, const std::vector<int> &nx, double *loop_dur, double cur_pos) -> double
{
    if (loop_dur)
        *loop_dur = 0.0;
    uint64_t nm = 0;
    if (!msec_name(m, 0, nm) || g_msSo != 0x30 || g_msEs < 0x50)
        return at;
    float st[32];
    int n = msec_starts_raw(reinterpret_cast<uint8_t *>(m) + g_msOff, g_msEs, st, 32);
    float len = c_float(m, STR("GetPlayLength"), -1.f);
    int how = 0;
    const double tol = C.natmsecq ? 1e-3 : 1e-4;
    double r = s2nmc::sec_at(st, n, len, pos, at, nx, how, tol);
    if (how == 1)
        ++g_msWrap;
    else if (how == 2)
        ++g_msClamp;
    if (loop_dur && n > 0 && len > 0.f && (int)nx.size() == n)
    {
        int cur = -1;
        for (int i = 0; i < n; ++i)
            if (st[i] <= r + tol && (cur < 0 || st[i] > st[cur]))
                cur = i;
        if (cur >= 0 && nx[cur] == cur)
        {
            double e = len;
            for (int j = 0; j < n; ++j)
                if (st[j] > st[cur] + 1e-4f && st[j] < e)
                    e = st[j];
            if (cur_pos < 0.0 || (cur_pos >= st[cur] - 0.01 && cur_pos <= e + 0.01))
                *loop_dur = std::max(0.0, e - st[cur]);
        }
    }
    return r;
}
auto mont_msec(UObject *ai, UObject *m, int rate, const std::vector<int> &nx) -> void
{
    if (rate > 0)
    {
        Call c(ai, STR("Montage_SetPlayRate"));
        c.ob(STR("Montage"), m).fl(STR("NewPlayRate"), rate / 1000.f);
        if (c.run())
            ++g_msRate;
        else
            ++g_msFail;
    }
    if (nx.empty())
        return;
    uint8_t *in = mont_inst(ai, m);
    float r0 = 0;
    int32_t cur[32];
    int n = in ? mont_nx_raw(in, r0, cur, 32) : 0;
    if (n != (int)nx.size())
    {
        ++g_msMis;
        return;
    }
    for (int i = 0; i < n; ++i)
    {
        if (cur[i] == nx[i])
            continue;
        if (nx[i] == -1 && (!C.natmloop || cur[i] == i))
        {
            ++g_msKeep;
            continue;
        }
        int to = nx[i] == -1 ? i : nx[i];
        uint64_t a = 0, b = 0;
        if (to < -1 || to >= n || !msec_name(m, i, a) || (to >= 0 && !msec_name(m, to, b)))
        {
            ++g_msMis;
            return;
        }
        if (to != nx[i])
            ++g_msLoop;
        Call c(ai, STR("Montage_SetNextSection"));
        if (uint8_t *d = c.at(STR("SectionNameToChange"), 8))
            std::memcpy(d, &a, 8);
        if (uint8_t *d = c.at(STR("NextSection"), 8))
            std::memcpy(d, &b, 8);
        c.ob(STR("Montage"), m);
        if (c.run())
            ++g_msNext;
        else
            ++g_msFail;
    }
}

using FindObjFn = UObject *(*)(UClass *, UObject *, const wchar_t *, bool, void *);
uint64_t g_foTramp = 0;
PLH::x64Detour *g_foDet = nullptr;
DWORD g_gtid = 0;
WRef g_kslF;
int g_fFast = 0, g_fFound = 0, g_fSlow = 0, g_foInGt = 0;
double g_fSlowMs = 0, g_fSlowMax = 0;
auto fo_fast(const wchar_t *name, UObject *&out) -> bool
{
    if (!name || name[0] != L'/')
        return false;
    const wchar_t *sl = wcsrchr(name, L'/');
    const wchar_t *dot = wcschr(sl, L'.');
    if (!dot || !dot[1] || wcschr(dot + 1, L'.') || wcschr(name, L':') || wcschr(name, L' ') || wcschr(name, L'\''))
        return false;
    UObject *k = g_kslF.get();
    if (!k)
    {
        k = reinterpret_cast<FindObjFn>(g_foTramp)(nullptr, nullptr, STR("/Script/Engine.Default__KismetSystemLibrary"),
                                                   false, nullptr);
        if (!k)
            return false;
        g_kslF.set(k);
    }
    Call c(k, STR("Conv_SoftObjectReferenceToObject"));
    uint8_t *a = c.at(STR("SoftObject"), 0x28);
    uint8_t *r = c.at(STR("ReturnValue"), 8);
    if (c.bad || !a || !r)
        return false;
    std::wstring pk(name, (size_t)(dot - name));
    FName fp(pk.c_str(), FNAME_Add), fa(dot + 1, FNAME_Add);
    std::memcpy(a + 8, &fp, std::min<size_t>(8, sizeof fp));
    std::memcpy(a + 0x10, &fa, std::min<size_t>(8, sizeof fa));
    if (!c.run())
        return false;
    out = *reinterpret_cast<UObject **>(r);
    return true;
}
UObject *fo_detour(UClass *cls, UObject *outer, const wchar_t *name, bool exact, void *searcher)
{
    auto orig = reinterpret_cast<FindObjFn>(g_foTramp);
    bool gt = g_gtid != 0 && g_gtid == GetCurrentThreadId();
    if (C.natfind && gt && !cls && !outer && !searcher && !g_foInGt)
    {
        ++g_foInGt;
        UObject *o = nullptr;
        bool ok = false;
        try
        {
            ok = fo_fast(name, o);
        }
        catch (...)
        {
            ok = false;
        }
        --g_foInGt;
        if (ok)
        {
            ++g_fFast;
            if (o)
                ++g_fFound;
            return o;
        }
    }
    if (!gt)
        return orig(cls, outer, name, exact, searcher);
    auto t0 = Clock::now();
    UObject *r = orig(cls, outer, name, exact, searcher);
    double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    ++g_fSlow;
    g_fSlowMs += ms;
    g_fSlowMax = std::max(g_fSlowMax, ms);
    return r;
}
auto fo_install() -> void
{
    static bool tried = false;
    if (tried)
        return;
    tried = true;
    HMODULE u = GetModuleHandleW(L"UE4SS.dll");
    void *tg = u ? (void *)GetProcAddress(u, "?FindObject@UObjectGlobals@Unreal@RC@@YAPEAVUObject@23@PEAVUClass@23@"
                                             "PEAV423@PEB_W_NPEAUObjectSearcher@23@@Z")
                 : nullptr;
    if (!tg)
    {
        logl(x0::LogLevel::Warn, "npc.find_detour ok=0 why=export_not_found");
        return;
    }
    g_foDet = new x0::hot::Detour((uint64_t)tg, (uint64_t)&fo_detour, &g_foTramp);
    bool ok = g_foDet->hook();
    logl(ok ? x0::LogLevel::Info : x0::LogLevel::Warn, std::string("npc.find_detour ok=") + (ok ? "1" : "0"));
    if (!ok)
    {
        delete g_foDet;
        g_foDet = nullptr;
        g_foTramp = 0;
    }
}

nola::WStrMap<WRef> g_assets;
int g_assetMiss = 0, g_assetReload = 0, g_assetRooted = 0;
auto find_asset(const std::wstring &path) -> UObject *
{
    auto &r = g_assets[path];
    if (UObject *o = r.get())
        return o;
    if (r.raw)
        ++g_assetReload;
    UObject *o = UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr, path);
    if (!o)
    {
        auto *reg = static_cast<UAssetRegistry *>(UAssetRegistryHelpers::GetAssetRegistry().ObjectPointer);
        if (reg)
        {
            FAssetData ad = reg->GetAssetByObjectPath(FName(path.c_str(), FNAME_Add));
            if ((Version::IsAtMost(5, 0) && ad.ObjectPath().GetComparisonIndex()) ||
                ad.PackageName().GetComparisonIndex())
                o = UAssetRegistryHelpers::GetAsset(ad);
        }
    }
    if (!o)
        ++g_assetMiss;
    r.set(o);
    return o;
}
nola::WStrSet g_assetNeg;
auto find_asset_once(const std::wstring &path) -> UObject *
{
    if (g_assetNeg.count(path))
        return nullptr;
    UObject *o = find_asset(path);
    if (!o)
        g_assetNeg.insert(path);
    return o;
}
auto asset_ready(const std::wstring &path) -> bool
{
    if (g_assetNeg.count(path))
        return true;
    auto it = g_assets.find(path);
    return it != g_assets.end() && it->second.get() != nullptr;
}
std::unordered_map<std::wstring, double> g_asReq;
std::unordered_set<std::wstring> g_asGive;
WRef g_asMe, g_ksl;
int32_t g_asUuid = 0x173000;
int g_asLeft = 0;
std::unordered_map<int32_t, NatHiddenDead> g_natHiddenDead;
int g_asN = 0, g_asDone = 0, g_asTo = 0, g_asFail = 0, g_asSync = 0, g_asWaitN = 0;
double g_asWait = 0, g_asWaitMax = 0;
auto resident(const std::wstring &path) -> UObject *
{
    UObject *o = UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr, path);
    if (!o)
        return nullptr;
    if (o->HasAnyFlags(static_cast<EObjectFlags>(0x400 | 0x1000 | 0x2000)))
        return nullptr;
    if (o->HasAnyFlags(static_cast<EObjectFlags>(0x80000)) && !o->HasAnyFlags(static_cast<EObjectFlags>(0x200000)))
        return nullptr;
    FUObjectItem *it = FUObjectArray::IndexToObject(o->GetInternalIndex());
    if (!it || it->GetUObject() != o || it->HasAnyFlags(static_cast<EInternalObjectFlags>((1 << 28) | (1 << 21))))
        return nullptr;
    return o;
}
auto async_load(const std::wstring &path) -> bool
{
    UObject *me = g_asMe.get();
    UObject *k = g_ksl.get();
    if (!k)
    {
        k = UObjectGlobals::StaticFindObject<UObject *>(nullptr, nullptr,
                                                        STR("/Script/Engine.Default__KismetSystemLibrary"));
        g_ksl.set(k);
    }
    if (!me || !k)
        return false;
    size_t dot = path.rfind(L'.'), sl = path.rfind(L'/');
    if (dot == std::wstring::npos || sl == std::wstring::npos || dot < sl)
        return false;
    Call c(k, STR("LoadAsset"));
    c.ob(STR("WorldContextObject"), me);
    uint8_t *a = c.at(STR("Asset"), 0x28);
    uint8_t *li = c.at(STR("LatentInfo"), 0x18);
    if (c.bad || !a || !li)
        return false;
    FName pk(path.substr(0, dot).c_str(), FNAME_Add), an(path.substr(dot + 1).c_str(), FNAME_Add);
    std::memcpy(a + 8, &pk, std::min<size_t>(8, sizeof pk));
    std::memcpy(a + 0x10, &an, std::min<size_t>(8, sizeof an));
    *reinterpret_cast<int32_t *>(li) = -1;
    *reinterpret_cast<int32_t *>(li + 4) = ++g_asUuid;
    *reinterpret_cast<UObject **>(li + 0x10) = me;
    return c.run();
}
auto asset_state(const std::wstring &w) -> int
{
    if (asset_ready(w))
        return 0;
    if (!C.natasync || g_asGive.count(w) || !g_asMe.get())
        return 2;
    double now = now_s();
    auto it = g_asReq.find(w);
    if (UObject *o = resident(w))
    {
        g_assets[w].set(o);
        if (it != g_asReq.end())
        {
            double d = now - it->second;
            g_asWait += d;
            ++g_asWaitN;
            g_asWaitMax = std::max(g_asWaitMax, d);
            ++g_asDone;
            g_asReq.erase(it);
        }
        return 0;
    }
    if (it == g_asReq.end())
    {
        if (g_asLeft <= 0)
            return 1;
        --g_asLeft;
        if (!async_load(w))
        {
            ++g_asFail;
            g_asGive.insert(w);
            return 2;
        }
        g_asReq[w] = now;
        ++g_asN;
        return 1;
    }
    if (now - it->second < C.natasyncto)
        return 1;
    ++g_asTo;
    g_asReq.erase(it);
    g_asGive.insert(w);
    return 2;
}
int g_viaP = 0, g_pollSkip = 0, g_pollRead = 0, g_pollBad = 0;
double g_pollMs = 0;
// Set once x0::hot::on_shutdown runs. Detours that write game memory or queue state pass straight to their
// trampoline from then on, so nothing of this image is touched while the hooks are being removed.
std::atomic<bool> g_natShuttingDown{false};
// Objects whose root flag keep_loaded() itself raised, as validated references. An object that is already
// root-set (engine-owned, or pinned by the shot-FX, throw or menu layers) is never recorded, so unrooting
// here only ever lowers a flag this layer raised.
s2n_root::Ledger<x0::Ref> g_rooted;
uint64_t g_rootEpoch = 0;
auto unroot_loaded() -> void
{
    g_rooted.release([](const x0::Ref &r) {
        UObject *o = r.get();
        if (!o)
            return; // destroyed since rooting: nothing left to unroot
        FUObjectItem *it = FUObjectArray::IndexToObject(o->GetInternalIndex());
        if (it && it->GetUObject() == o && it->IsRootSet())
            it->UnsetRootSet();
    });
}
// Roots taken in an earlier world are released when the local world epoch moves on.
auto root_epoch_sync() -> void
{
    const uint64_t ep = x0::local_world_epoch();
    if (ep && g_rootEpoch && ep != g_rootEpoch)
        unroot_loaded();
    if (ep)
        g_rootEpoch = ep;
}
auto keep_loaded(UObject *o) -> void
{
    if (!o)
        return;
    root_epoch_sync();
    FUObjectItem *it = FUObjectArray::IndexToObject(o->GetInternalIndex());
    if (!it || it->GetUObject() != o)
        return;
    if (!g_rooted.acquire(it->IsRootSet(), [o] { return x0::Ref::of(o); }))
        return; // already root-set by the engine or another layer: not ours to hold or release
    it->SetRootSet();
    ++g_assetRooted;
}
auto root_mont(const std::string &p) -> bool
{
    std::string l = p;
    for (char &ch : l)
        if (ch >= 'A' && ch <= 'Z')
            ch = (char)(ch + 32);
    return l.find("cov") != std::string::npos || l.find("contextual") != std::string::npos ||
           l.find("_ca_") != std::string::npos;
}
void gen_pick_detour(uintptr_t gen, uint32_t *p2)
{
    if (gen && gen == g_genPend && g_genN > 0)
    {
        int n = g_genN;
        g_genN = 0;
        if (gen_write_ids_seh(gen, g_genIds, n))
        {
            ++g_genHook;
            return;
        }
    }
    reinterpret_cast<GenPickFn>(g_genTramp)(gen, p2);
    if (g_genArmorActive && gen && gen == g_genArmorPend)
    {
        g_genArmorActive = false;
        gen_armor_canonicalize(gen);
    }
}

thread_local int t_wpnOurs = 0;
volatile LONG g_wpOurs = 0, g_wpBlk = 0, g_wpBlkImpl = 0;

using s2n_ag::ag_emit;
using s2n_ag::ag_set;
using s2n_ag::AgData;
using s2n_ag::AgEmit;
using s2n_ag::AgStubs;
using s2n_ag::kAgTids;
uint8_t *g_agStub = nullptr;
AgData *g_agD = nullptr;
const char *g_agState = "not_installed";
bool g_agTried = false;
ULONGLONG g_agLogAt = 0;
LONG g_agLast = 0;
int g_agN = 0;
auto ag_eq(const uint8_t *p, const uint8_t *b, size_t n) -> bool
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
auto ag_near_alloc(uint8_t *base, size_t sz) -> uint8_t *
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uintptr_t g = si.dwAllocationGranularity, b = reinterpret_cast<uintptr_t>(base);
    uintptr_t lo = b > 0x60000000ull ? b - 0x60000000ull : 0x10000ull;
    for (uintptr_t a = (b - g) & ~(g - 1); a > lo; a -= g)
    {
        MEMORY_BASIC_INFORMATION mi{};
        if (!VirtualQuery(reinterpret_cast<void *>(a), &mi, sizeof mi) || mi.State != MEM_FREE)
            continue;
        if (void *p = VirtualAlloc(reinterpret_cast<void *>(a), sz, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE))
            return static_cast<uint8_t *>(p);
    }
    return nullptr;
}
auto ag_install() -> void
{
    g_agTried = true;
    auto *base = reinterpret_cast<uint8_t *>(base_module());
    uint8_t *sA = base + 0xaeea43;
    uint8_t *sB = base + 0xaeec03;
    uint8_t *sC = base + 0xaeece9;
    static const uint8_t kA[] = {0x3B, 0x05, 0xF7, 0xB6, 0x3E, 0x09, 0x0F, 0x84, 0x6F, 0x05, 0x00, 0x00, 0x31, 0xC0};
    static const uint8_t kB[] = {0x44, 0x8B, 0x25, 0x36, 0xB5, 0x3E, 0x09, 0x66, 0x45, 0x0F, 0x57, 0xFF, 0x44, 0x39,
                                 0xE7, 0x74, 0x05, 0x66, 0x45, 0x0F, 0x28, 0xF8, 0xE8, 0x24, 0x09, 0x00, 0x00};
    static const uint8_t kC[] = {0x31, 0xC0, 0x44, 0x39, 0xE7, 0x0F, 0x94, 0xC0, 0x31, 0xD2, 0x3B, 0x0D, 0x47, 0xB4,
                                 0x3E, 0x09, 0x0F, 0x94, 0xC2, 0x0F, 0x57, 0xC9, 0xF3, 0x0F, 0x5A, 0x4C, 0x95, 0x58};
    if (!ag_eq(sA, kA, sizeof kA) || !ag_eq(sB, kB, sizeof kB) || !ag_eq(sC, kC, sizeof kC))
    {
        g_agState = "sig_mismatch";
        C.aggrop = 0;
        return;
    }
    uint8_t *st = ag_near_alloc(base, 0x1000);
    if (!st)
    {
        g_agState = "no_near_mem";
        C.aggrop = 0;
        return;
    }
    g_agStub = st;
    g_agD = reinterpret_cast<AgData *>(st + 0x800);
    g_agD->hits = 0;
    ag_set(g_agD, nullptr, 0);
    AgStubs ss = ag_emit(st, base, g_agD);
    uint8_t *stA = ss.a;
    uint8_t *stB = ss.b;
    uint8_t *stC = ss.c;
    FlushInstructionCache(GetCurrentProcess(), st, 0x1000);
    struct Site
    {
        uint8_t *at;
        uint8_t *to;
        size_t n;
    } sites[] = {{sA, stA, 12}, {sB, stB, 0x16}, {sC, stC, 0x13}};
    struct Patched
    {
        uint8_t *at;
        std::vector<uint8_t> orig;
    };
    std::vector<Patched> done;
    auto restore_one = [](uint8_t *at, const std::vector<uint8_t> &orig) {
        DWORD o = 0;
        if (!VirtualProtect(at, orig.size(), PAGE_EXECUTE_READWRITE, &o))
            return;
        std::memcpy(at, orig.data(), orig.size());
        VirtualProtect(at, orig.size(), o, &o);
        FlushInstructionCache(GetCurrentProcess(), at, orig.size());
    };
    for (auto &x : sites)
    {
        DWORD old = 0;
        if (!VirtualProtect(x.at, x.n, PAGE_EXECUTE_READWRITE, &old))
        {
            for (auto it = done.rbegin(); it != done.rend(); ++it)
                restore_one(it->at, it->orig);
            VirtualFree(st, 0, MEM_RELEASE);
            g_agStub = nullptr;
            g_agD = nullptr;
            g_agState = "vprotect_failed";
            C.aggrop = 0;
            return;
        }
        uint8_t buf[0x16];
        std::memset(buf, 0x90, sizeof buf);
        buf[0] = 0xE9;
        int32_t r = (int32_t)(x.to - (x.at + 5));
        std::memcpy(buf + 1, &r, 4);
        std::vector<uint8_t> orig(x.at, x.at + x.n);
        std::memcpy(x.at, buf, x.n);
        VirtualProtect(x.at, x.n, old, &old);
        done.push_back({x.at, std::move(orig)});
    }
    x0::hot::on_shutdown([done = std::move(done), st, restore_one] {
        for (auto it = done.rbegin(); it != done.rend(); ++it)
            restore_one(it->at, it->orig);
        g_agD = nullptr;
        g_agStub = nullptr;
        VirtualFree(st, 0, MEM_RELEASE);
    });
    FlushInstructionCache(GetCurrentProcess(), base + 0xaee000, 0x2000);
    g_agState = "on";
    logl("npc.aggrop_install ok=1 rva_a=0xaeea43 rva_b=0xaeec03 rva_c=0xaeece9");
}
auto pl_id() -> uint32_t
{
    uint32_t v = s2n_nd::kInvalidId;
    uint8_t *b = reinterpret_cast<uint8_t *>(base_module());
    if (!b || !rd_val(b + s2n::off::kGlobPlayerId, v))
        return s2n_nd::kInvalidId;
    return v;
}
auto ag_tid_of(UObject *tgt) -> uint32_t
{
    __try
    {
        auto *ag = *reinterpret_cast<uint8_t **>(reinterpret_cast<uint8_t *>(tgt) + s2n::off::kObjData);
        if (reinterpret_cast<uintptr_t>(ag) < s2n::off::kMinValidPtr)
            return s2n_nd::kInvalidId;
        return *reinterpret_cast<uint32_t *>(ag + s2n::off::kObjEntId);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return s2n_nd::kInvalidId;
    }
}
auto ag_update(UObject *const *tgts, int n) -> void
{
    if (!g_agD)
        return;
    uint32_t pl = pl_id();
    uint32_t ids[kAgTids];
    int k = 0;
    for (int i = 0; i < n && k < kAgTids; ++i)
    {
        uint32_t id = (tgts[i] && C.aggrop) ? ag_tid_of(tgts[i]) : 0xFFFFFFFFu;
        if (id == pl || id == 0xFFFFFFFFu)
            continue;
        bool dup = false;
        for (int j = 0; j < k; ++j)
            dup = dup || ids[j] == id;
        if (!dup)
            ids[k++] = id;
    }
    g_agN = k;
    ag_set(g_agD, ids, k);
}
auto ag_update(UObject *tgt) -> void
{
    ag_update(&tgt, 1);
}
auto ag_tick() -> void
{
    if (C.aggrop && !g_agTried)
        ag_install();
    if (!g_agD)
        return;
    if (!C.aggrop)
        g_agD->on = 0;
    ULONGLONG t = GetTickCount64();
    if (C.natlog && t - g_agLogAt >= 10000)
    {
        g_agLogAt = t;
        LONG h = g_agD->hits;
        char b[200];
        snprintf(b, sizeof b, "npc.aggrop10 on=%d active=%d tid=0x%x hits=%ld targets=%d", C.aggrop, (int)g_agD->on,
                 g_agD->tid, h - g_agLast, g_agN);
        g_agLast = h;
        logl(b);
    }
}

using MontPlayFn = float (*)(void *, void *, float, uint8_t, float, bool);
using MakeAtkFn = void (*)(void *, int);
uint64_t g_mpTramp = 0, g_maTramp = 0;
PLH::x64Detour *g_mpDet = nullptr;
PLH::x64Detour *g_maDet = nullptr;
volatile LONG g_mpNull = 0, g_mpNullTot = 0;
int g_maCopy = 0, g_maSkip = 0, g_mpCopy = 0, g_mpFree = 0;
uintptr_t g_mpLastRet = 0;
std::string g_mpLastWho = "-";
thread_local UObject *g_maCur = nullptr;
const char *g_mpState = "not_installed";
const char *g_maState = "not_installed";
auto mem_eq_seh(const uint8_t *p, const uint8_t *b, size_t n) -> bool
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
float mp_detour(void *self, void *m, float rate, uint8_t rt, float at, bool stopAll)
{
    if (!self)
    {
        InterlockedIncrement(&g_mpNull);
        InterlockedIncrement(&g_mpNullTot);
        g_mpLastRet = reinterpret_cast<uintptr_t>(_ReturnAddress()) - reinterpret_cast<uintptr_t>(base_module());
        if (g_gtid != 0 && GetCurrentThreadId() == g_gtid && g_maCur)
        {
            bool ours = is_ours(g_maCur);
            ours ? ++g_mpCopy : ++g_mpFree;
            try
            {
                g_mpLastWho = std::string(ours ? "copy:" : "free:") + w2u(g_maCur->GetName());
            }
            catch (...)
            {
                g_mpLastWho = "?";
            }
        }
        if (C.montnull)
            return 0.f;
    }
    return reinterpret_cast<MontPlayFn>(g_mpTramp)(self, m, rate, rt, at, stopAll);
}
void ma_detour(void *comp, int k)
{
    UObject *owner = nullptr;
    if (comp && g_gtid != 0 && GetCurrentThreadId() == g_gtid)
        owner = reinterpret_cast<UObject *>(comp)->GetOuterPrivate();
    if (owner && is_ours(owner))
    {
        ++g_maCopy;
        if (C.natnoatk)
        {
            ++g_maSkip;
            return;
        }
    }
    else if (int why = in_block(owner))
    {
        why == 1 ? ++g_inMaIn : ++g_inMaHid;
        in_note(owner, why);
        return;
    }
    UObject *prev = g_maCur;
    g_maCur = owner;
    reinterpret_cast<MakeAtkFn>(g_maTramp)(comp, k);
    g_maCur = prev;
}
using V370Fn = void (*)(void *, float, void *);
using E87Fn = void (*)(void *, float, void *);
using PtFn = void (*)(void *);
using HitFn = void (*)(void *, void *);
using ImpFn = int (*)(void *, void *, void *, void *, void *, uint8_t);
using SpFn = void (*)(void *, void *, void *, uint8_t);
uint64_t g_bvTramp = 0, g_bpTramp = 0, g_bhTramp = 0, g_biTramp = 0, g_bsTramp = 0;
PLH::x64Detour *g_bvDet = nullptr;
PLH::x64Detour *g_bpDet = nullptr;
PLH::x64Detour *g_bhDet = nullptr;
PLH::x64Detour *g_biDet = nullptr;
PLH::x64Detour *g_bsDet = nullptr;
std::atomic<bool> g_bulShuttingDown{false};
thread_local bool g_bRep = false;
thread_local bool g_bCall = false;
constexpr int kBOwnN = 64;
volatile uintptr_t g_bOwn[kBOwnN] = {};
uintptr_t g_bOwnA[kBOwnN] = {};
auto bown_add(uintptr_t ent, uintptr_t a) -> void
{
    int fr = -1;
    for (int i = 0; i < kBOwnN; ++i)
    {
        if (g_bOwn[i] == ent)
        {
            g_bOwnA[i] = a;
            return;
        }
        if (fr < 0 && g_bOwn[i] == 0)
            fr = i;
    }
    if (fr < 0)
        fr = (int)((ent >> 4) % kBOwnN);
    g_bOwn[fr] = 0;
    MemoryBarrier();
    g_bOwnA[fr] = a;
    g_bOwn[fr] = ent;
}
auto bown_has(uintptr_t a) -> bool
{
    if (!a)
        return false;
    for (int i = 0; i < kBOwnN; ++i)
        if (g_bOwn[i] == a)
            return true;
    return false;
}
auto bown_erase_actor(uintptr_t a) -> void
{
    if (!a)
        return;
    for (int i = 0; i < kBOwnN; ++i)
        if (g_bOwnA[i] == a)
        {
            g_bOwn[i] = 0;
            MemoryBarrier();
            g_bOwnA[i] = 0;
        }
}
auto bown_clear() -> void
{
    for (int i = 0; i < kBOwnN; ++i)
        g_bOwn[i] = 0;
    MemoryBarrier();
    for (int i = 0; i < kBOwnN; ++i)
        g_bOwnA[i] = 0;
}
auto bown_prune() -> void
{
    for (int i = 0; i < kBOwnN; ++i)
        if (g_bOwn[i] && !K.own.count(g_bOwnA[i]))
        {
            g_bOwn[i] = 0;
            MemoryBarrier();
            g_bOwnA[i] = 0;
        }
}
auto bsd_read_seh(const uint8_t *b, double *st, int *n, double *d, int cap) -> bool
{
    __try
    {
        const double *t = reinterpret_cast<const double *>(b + 0x20);
        st[0] = t[0];
        st[1] = t[1];
        st[2] = t[2];
        const double *dd = *reinterpret_cast<const double *const *>(b + 0x60);
        int k = *reinterpret_cast<const int *>(b + 0x68);
        if (k < 0 || k > 64 || (k > 0 && !dd))
            return false;
        if (k > cap)
            k = cap;
        for (int i = 0; i < 3 * k; ++i)
            d[i] = dd[i];
        *n = k;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
void bv_detour(void *self, float f, void *bsd)
{
    if (g_bulShuttingDown.load(std::memory_order_acquire))
    {
        reinterpret_cast<V370Fn>(g_bvTramp)(self, f, bsd);
        return;
    }
    if (C.natbullet && self && bsd && !H.sel.empty())
    {
        if (g_gtid != 0 && GetCurrentThreadId() == g_gtid)
        {
            ++g_bhShots;
            auto it = H.sel.find(reinterpret_cast<UObject *>(self));
            if (it != H.sel.end() && it->second.r.get() == reinterpret_cast<UObject *>(self))
            {
                HSel &hs = it->second;
                HSel::HShot sh;
                double st[3], d[36];
                int n = 0;
                if (bsd_read_seh(reinterpret_cast<const uint8_t *>(bsd), st, &n, d, 12) && n > 0)
                {
                    if (++hs.shSeq > 999999)
                        hs.shSeq = 1;
                    sh.seq = hs.shSeq;
                    sh.ms = wall_ms();
                    sh.n = n;
                    sh.sx = (int)std::lround(st[0]);
                    sh.sy = (int)std::lround(st[1]);
                    sh.sz = (int)std::lround(st[2]);
                    sh.f = (int)std::lround(std::clamp((double)f, -1e6, 1e6) * 100);
                    for (int i = 0; i < 3 * n; ++i)
                        sh.d[i] = (int)std::lround(std::clamp(d[i], -1.0, 1.0) * 10000);
                    if (hs.shots.size() >= 24)
                        hs.shots.erase(hs.shots.begin());
                    hs.shots.push_back(sh);
                    ++g_bhSel;
                }
                else
                    ++g_bhRead;
            }
        }
        else
            ++g_bhOff;
    }
    reinterpret_cast<V370Fn>(g_bvTramp)(self, f, bsd);
}
alignas(16) uint8_t g_bGate[0x20] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
auto e87_call_seh(uint8_t *comp, float f, uint8_t *bsd) -> int
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        uint8_t **gp = reinterpret_cast<uint8_t **>(comp + 0x180);
        uint8_t *old = *gp;
        *gp = g_bGate;
        g_bCall = true;
        __try
        {
            reinterpret_cast<E87Fn>(g_bE87)(comp, f, bsd);
        }
        __finally
        {
            g_bCall = false;
            *gp = old;
        }
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return -1;
    }
}
auto bul_ok_seh(uint8_t *a, uint8_t *&comp, uint8_t *&ent, double &ts) -> int
{
    __try
    {
        comp = *reinterpret_cast<uint8_t **>(a + 0x7c8);
        if (!comp || *reinterpret_cast<uint8_t **>(comp + 0x98) != a)
            return 1;
        uint8_t *l320 = *reinterpret_cast<uint8_t **>(comp + 0x320);
        if (!l320 || !*reinterpret_cast<uint8_t **>(l320))
            return 1;
        uint8_t *a650 = *reinterpret_cast<uint8_t **>(a + s2n::off::kObjData);
        if (!a650 || !*reinterpret_cast<uint8_t **>(a650 + s2n::off::kObjEquip))
            return 1;
        ent = a650;
        uint8_t *tm = g_bTime ? *reinterpret_cast<uint8_t **>(g_bTime) : nullptr;
        if (!tm)
            return 2;
        ts = *reinterpret_cast<double *>(tm + 0x90);
        return 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 1;
    }
}
auto bullet_fire(Ent &e, const Ent::BShot &b, double now) -> void
{
    UObject *a = e.st == LIVE ? e.body.get() : nullptr;
    if (!a)
    {
        ++g_bNoCopy;
        return;
    }
    double ax = 0, ay = 0, az = 0;
    if (!loc_of(a, ax, ay, az) || pooled(ax, ay))
        return;
    uint8_t *comp = nullptr;
    uint8_t *ent = nullptr;
    double ts = 0;
    int r = bul_ok_seh(reinterpret_cast<uint8_t *>(a), comp, ent, ts);
    if (r != 0)
    {
        ++g_bNoComp;
        return;
    }
    alignas(16) uint8_t bsd[0x80] = {};
    double *q = reinterpret_cast<double *>(bsd);
    q[3] = 1.0;
    q[4] = b.sx;
    q[5] = b.sy;
    q[6] = b.sz;
    q[8] = q[9] = q[10] = 1.0;
    struct Arr
    {
        double *p;
        int32_t n, m;
    };
    double dd[36];
    for (int i = 0; i < 3 * b.n; ++i)
        dd[i] = b.d[i];
    Arr *ar = reinterpret_cast<Arr *>(bsd + 0x60);
    ar->p = dd;
    ar->n = b.n;
    ar->m = b.n;
    *reinterpret_cast<double *>(bsd + 0x70) = ts;
    *reinterpret_cast<uint32_t *>(bsd + 0x78) = 0x9E3779B9u * (uint32_t)b.seq;
    bown_add(reinterpret_cast<uintptr_t>(ent), reinterpret_cast<uintptr_t>(a));
    if (e87_call_seh(comp, b.f, bsd) < 0)
    {
        ++g_bExc;
        return;
    }
    ++g_bFire;
    s2m_wshot_nat_bullet(reinterpret_cast<uint64_t>(a), b.sx, b.sy, b.sz, b.d[0], b.d[1], b.d[2]);
    double age = (now - b.t) * 1000;
    g_bAgeSum += age;
    g_bAgeMax = std::max(g_bAgeMax, age);
}
auto bullet_frame() -> void
{
    if (!g_bE87)
        return;
    double now = now_s();
    auto t0 = Clock::now();
    bool any = false;
    for (auto &[k, e] : K.E)
    {
        if (e.bq.empty())
            continue;
        any = true;
        size_t i = 0;
        for (; i < e.bq.size(); ++i)
        {
            const Ent::BShot &b = e.bq[i];
            double at = b.t + C.natbdel;
            if (now < at)
                break;
            if (!C.natbullet || now - at > 1.0)
            {
                ++g_bStale;
                continue;
            }
            bullet_fire(e, b, now);
        }
        if (i)
            e.bq.erase(e.bq.begin(), e.bq.begin() + i);
    }
    if (any)
    {
        double us = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
        ++g_bFr;
        g_bUs += us;
        g_bUsMax = std::max(g_bUsMax, us);
    }
}
auto proj_owner_seh(const uint8_t *p) -> uintptr_t
{
    __try
    {
        return *reinterpret_cast<const uintptr_t *>(p + 0x310);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
void bp_detour(void *proj)
{
    if (g_bulShuttingDown.load(std::memory_order_acquire))
    {
        reinterpret_cast<PtFn>(g_bpTramp)(proj);
        return;
    }
    bool prev = g_bRep;
    bool rep = proj && bown_has(proj_owner_seh(reinterpret_cast<const uint8_t *>(proj)));
    if (rep)
    {
        g_bRep = true;
        InterlockedIncrement(&g_bPt);
    }
    reinterpret_cast<PtFn>(g_bpTramp)(proj);
    g_bRep = prev;
}
void bh_detour(void *comp, void *args)
{
    if (g_bulShuttingDown.load(std::memory_order_acquire))
    {
        reinterpret_cast<HitFn>(g_bhTramp)(comp, args);
        return;
    }
    if (g_bRep && C.natbullet)
    {
        InterlockedIncrement(&g_bBlk);
        return;
    }
    reinterpret_cast<HitFn>(g_bhTramp)(comp, args);
}
int bi_detour(void *a, void *proj, void *hit, void *res, void *p5, uint8_t p6)
{
    if (g_bulShuttingDown.load(std::memory_order_acquire))
        return reinterpret_cast<ImpFn>(g_biTramp)(a, proj, hit, res, p5, p6);
    if (g_bRep)
        InterlockedIncrement(&g_bImp);
    return reinterpret_cast<ImpFn>(g_biTramp)(a, proj, hit, res, p5, p6);
}
void bs_detour(void *sub, void *req, void *dirs, uint8_t pl)
{
    if (g_bulShuttingDown.load(std::memory_order_acquire))
    {
        reinterpret_cast<SpFn>(g_bsTramp)(sub, req, dirs, pl);
        return;
    }
    if (g_bCall)
        InterlockedIncrement(&g_bProj);
    reinterpret_cast<SpFn>(g_bsTramp)(sub, req, dirs, pl);
}
auto bul_hook(uint8_t *p, const uint8_t *k, size_t n, void *det, uint64_t &tr, PLH::x64Detour *&d) -> bool
{
    if (!mem_eq_seh(p, k, n))
        return false;
    d = new x0::hot::Detour((uint64_t)p, (uint64_t)det, &tr);
    if (d->hook())
        return true;
    delete d;
    d = nullptr;
    tr = 0;
    return false;
}
auto bul_install(uint8_t *base) -> void
{
    static const uint8_t kV[] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xC0,
                                 0x00, 0x00, 0x00, 0x0F, 0x29, 0xB4, 0x24, 0xB0, 0x00, 0x00, 0x00,
                                 0x4D, 0x89, 0xC6, 0x0F, 0x28, 0xF1, 0x48, 0x89, 0xCB};
    static const uint8_t kE[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                 0x55, 0x53, 0x48, 0x81, 0xEC, 0x98, 0x01, 0x00, 0x00};
    static const uint8_t kP[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                 0x55, 0x53, 0x48, 0x81, 0xEC, 0x38, 0x04, 0x00, 0x00};
    static const uint8_t kH[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55,
                                 0x53, 0x48, 0x83, 0xEC, 0x58, 0x48, 0x89, 0xD3, 0x48, 0x89, 0xCE};
    static const uint8_t kI[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                 0x55, 0x53, 0x48, 0x81, 0xEC, 0xB8, 0x02, 0x00, 0x00};
    static const uint8_t kS[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                 0x55, 0x53, 0x48, 0x81, 0xEC, 0xA8, 0x02, 0x00, 0x00};
    static const uint8_t kCall[] = {0xE8};
    uint8_t *e87 = base + 0xe6c378;
    bool okE = mem_eq_seh(e87, kE, sizeof kE) && mem_eq_seh(base + 0xb30cd0, kCall, 1);
    bool v = okE && bul_hook(base + 0xe6c1c8, kV, sizeof kV, (void *)&bv_detour, g_bvTramp, g_bvDet);
    bool pt = v && bul_hook(base + 0xb31106, kP, sizeof kP, (void *)&bp_detour, g_bpTramp, g_bpDet);
    bool h = pt && bul_hook(base + 0x7613b2, kH, sizeof kH, (void *)&bh_detour, g_bhTramp, g_bhDet);
    bool i = h && bul_hook(base + 0xb375f0, kI, sizeof kI, (void *)&bi_detour, g_biTramp, g_biDet);
    bool sp = i && bul_hook(base + 0xe6d378, kS, sizeof kS, (void *)&bs_detour, g_bsTramp, g_bsDet);
    if (sp)
    {
        g_bE87 = e87;
        g_bTime = base + 0xa2c85a8;
        g_bState = "on";
        x0::hot::on_shutdown([] { g_bulShuttingDown.store(true, std::memory_order_release); });
    }
    else
    {
        if (g_bsDet)
        {
            g_bsDet->unHook();
            delete g_bsDet;
            g_bsDet = nullptr;
            g_bsTramp = 0;
        }
        if (g_biDet)
        {
            g_biDet->unHook();
            delete g_biDet;
            g_biDet = nullptr;
            g_biTramp = 0;
        }
        if (g_bhDet)
        {
            g_bhDet->unHook();
            delete g_bhDet;
            g_bhDet = nullptr;
            g_bhTramp = 0;
        }
        if (g_bpDet)
        {
            g_bpDet->unHook();
            delete g_bpDet;
            g_bpDet = nullptr;
            g_bpTramp = 0;
        }
        if (g_bvDet)
        {
            g_bvDet->unHook();
            delete g_bvDet;
            g_bvDet = nullptr;
            g_bvTramp = 0;
        }
        g_bState = !okE  ? "sig_mismatch"
                   : !v  ? "vf_370_failed"
                   : !pt ? "acfd68_failed"
                   : !h  ? "6b73a6_failed"
                   : !i  ? "ad6130_failed"
                         : "e88d2a_failed";
        C.natbullet = 0;
    }
    logl(std::string("npc.bullet_install ok=") + (sp ? "1" : "0") + " state=" + g_bState);
}
using DmgFn = void (*)(void *, void *, char);
using DdBuildFn = void *(*)(void *, const void *);
using DdDtorFn = void (*)(void *);
uint64_t g_ddTramp = 0;
volatile LONG g_killBypassHit = 0;
PLH::x64Detour *g_ddDet = nullptr;
std::atomic<bool> g_ddShuttingDown{false};
uint8_t *g_ddBuild = nullptr;
uint8_t *g_ddDtor = nullptr;
const char *g_ddState = "not_installed";
s2n_nd::State g_dd{};
int g_ddLogN = 0;
volatile LONG g_ddTgtN = 0, g_ddKept = 0, g_ddNoAtk = 0, g_ddHost = 0, g_ddBleed = 0, g_ddRead = 0, g_ddPupN = 0,
              g_ddSentN = 0;
std::unordered_map<int, double> g_dcSeen;
int g_dcMax = 0, g_dcRx = 0, g_dcNew = 0, g_dcLost = 0, g_dcOk = 0, g_dcDead = 0, g_dcProt = 0, g_dcCap = 0,
    g_dcExc = 0, g_dcNoEnt = 0, g_dcOff = 0, g_dcBad = 0, g_dcLos = 0, g_dcLogN = 0, g_dcLosLogN = 0;
double g_dcSum = 0, g_dcHp = 0, g_dcAgeSum = 0, g_dcAgeMax = 0, g_dcBudget = -1, g_dcBudAt = 0, g_dcProtUntil = 0,
       g_dcPruneAt = 0;
uintptr_t g_dcMe = 0;
ULONGLONG g_ddLogAt = 0;
auto dd_read_seh(const uint8_t *d, DRaw *r) -> bool
{
    __try
    {
        s2n_nd::dd_decode(d, *r);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
s2n_nd::EntSkipLog g_entSkipLog;
// Reads an actor's object-data slot; false on a fault. Kept apart from the gate so neither needs object unwinding.
auto dd_slot_seh(UObject *a, uintptr_t *e) -> bool
{
    __try
    {
        *e = *reinterpret_cast<uintptr_t *>(reinterpret_cast<uint8_t *>(a) + s2n::off::kObjData);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
// True when the slot value is safe to dereference; otherwise logs once per world epoch and reason.
auto dd_ent_ok(UObject *a, bool live, uintptr_t e) -> bool
{
    const s2n_nd::EntSkip why = s2n_nd::ent_gate(live, e, s2n::off::kObjEntId + sizeof(uint32_t));
    if (why == s2n_nd::EntSkip::ok)
        return true;
    // A null slot is the normal state of an actor without entity data; only malformed values are worth a line.
    if ((why != s2n_nd::EntSkip::low || e != 0) && g_entSkipLog.first(x0::local_world_epoch(), why))
    {
        char b[128];
        snprintf(b, sizeof b, "nd.ent_skip why=%s addr=0x%llx", s2n_nd::ent_skip_name(why),
                 static_cast<unsigned long long>(live ? e : reinterpret_cast<uintptr_t>(a)));
        logl(x0::LogLevel::Warn, b);
    }
    return false;
}
auto dd_ent_seh(UObject *a, uint32_t *id) -> uintptr_t
{
    // A body from a world being torn down (a host load) is still a registered object but its entity slot holds
    // stale bytes; only a live, not-destroyed actor is worth the dereference chain below. A live actor can still
    // hold junk in its object-data slot (spawn not finished, teardown half done): a value above the user address
    // space makes the read below raise a general-protection fault, so it is rejected before the SEH guard, which
    // stays as the last line of defence for pointers that are well formed but unmapped.
    if (!a)
        return 0;
    const bool live = idx_actor_live(a);
    uintptr_t e = 0;
    if (live && !dd_slot_seh(a, &e))
        return 0;
    if (!dd_ent_ok(a, live, e))
        return 0;
    __try
    {
        if (id)
            *id = *reinterpret_cast<uint32_t *>(e + s2n::off::kObjEntId);
        return e;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
auto dd_id_seh(uintptr_t e) -> uint32_t
{
    __try
    {
        return *reinterpret_cast<uint32_t *>(e + s2n::off::kObjEntId);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0xFFFFFFFEu;
    }
}
CpSnap g_cpRing[kDetRing]{};
std::atomic<uint32_t> g_cpCur{0};
SRWLOCK g_cpLogLock = SRWLOCK_INIT;
std::unordered_map<int32_t, LONG> g_cpUidAcc;
volatile LONG g_cpSeen = 0, g_cpDrop = 0, g_cpMaxN = 0;
std::atomic<uint64_t> g_profCpLook{0}, g_profCpHit{0}, g_profNwLook{0}, g_profNwHit{0}, g_profCpTrunc{0};
double g_profAt = -100;
long g_cpHpSet = 0, g_cpHpOk = 0, g_cpHpFail = 0;
double g_cpHpErrMax = 0;
auto cp_publish_empty() -> void
{
    uint32_t next = (g_cpCur.load(std::memory_order_relaxed) + 1u) & (kDetRing - 1u);
    CpSnap &dst = g_cpRing[next];
    dst.n = 0;
    dst.tbN = 0;
    dst.at = GetTickCount64();
    g_cpCur.store(next, std::memory_order_release);
}
auto cp_find_ent(uintptr_t e, CpRow &out, int *outSlot = nullptr) -> bool
{
    const bool prof = nola::diag::enabled();
    if (prof)
        g_profCpLook.fetch_add(1, std::memory_order_relaxed);
    const CpSnap &s = g_cpRing[g_cpCur.load(std::memory_order_acquire)];
    const int n = std::min(s.n, kCpCap);
    if (n <= 0 || GetTickCount64() - s.at > 1000)
        return false;
    int lo = 0, hi = n;
    while (lo < hi)
    {
        int mid = lo + ((hi - lo) >> 1);
        if (s.rows[mid].e < e)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < n && s.rows[lo].e == e)
    {
        if (dd_id_seh(e) != s.rows[lo].id)
            return false;
        out = s.rows[lo];
        if (outSlot)
            *outSlot = lo;
        if (prof)
            g_profCpHit.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    return false;
}
auto cp_find_tb(uintptr_t x, CpRow &out) -> bool
{
    const CpSnap &s = g_cpRing[g_cpCur.load(std::memory_order_acquire)];
    const int n = std::min(s.tbN, kCpCap * 2);
    if (n <= 0 || GetTickCount64() - s.at > 1000)
        return false;
    int lo = 0, hi = n;
    while (lo < hi)
    {
        int mid = lo + ((hi - lo) >> 1);
        if (s.tb[mid].p < x)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < n && s.tb[lo].p == x)
    {
        uint16_t idx = s.tb[lo].idx;
        if (idx < (uint16_t)std::min(s.n, kCpCap))
        {
            out = s.rows[idx];
            return true;
        }
    }
    return false;
}
auto cp_has(uintptr_t e) -> bool
{
    CpRow r;
    return cp_find_ent(e, r);
}
auto cp_find_actor(uintptr_t actor, CpRow &out) -> bool
{
    if (!actor)
        return false;
    uint32_t id = 0;
    uintptr_t ent = dd_ent_seh(reinterpret_cast<UObject *>(actor), &id);
    if (ent && cp_find_ent(ent, out))
        return true;
    const CpSnap &s = g_cpRing[g_cpCur.load(std::memory_order_acquire)];
    const int n = std::min(s.n, kCpCap);
    if (n <= 0 || GetTickCount64() - s.at > 1000)
        return false;
    for (int i = 0; i < n; ++i)
    {
        if (s.rows[i].a == actor)
        {
            out = s.rows[i];
            return true;
        }
    }
    return false;
}
auto cp_uid_hits(int32_t uid) -> LONG
{
    AcquireSRWLockShared(&g_cpLogLock);
    auto it = g_cpUidAcc.find(uid);
    LONG v = it == g_cpUidAcc.end() ? 0 : it->second;
    ReleaseSRWLockShared(&g_cpLogLock);
    return v;
}
auto cp_uid_clear() -> void
{
    AcquireSRWLockExclusive(&g_cpLogLock);
    g_cpUidAcc.clear();
    ReleaseSRWLockExclusive(&g_cpLogLock);
}
using GsFn = uint32_t (*)(uint8_t *);
uint64_t g_gsTramp = 0;
PLH::x64Detour *g_gsDet = nullptr;
const char *g_gsState = "not_installed";
volatile LONG g_gsCp = 0, g_gsOv = 0, g_gsIdle = 0, g_gsMv = 0, g_gsWhy[6] = {};
auto gs_rec_seh(const uint8_t *m) -> uintptr_t
{
    __try
    {
        return *reinterpret_cast<const uintptr_t *>(m + 8);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
auto gs_why_seh(const uint8_t *m) -> int
{
    __try
    {
        if (m[0x218] > 1)
            return 1;
        if (m[0xa8] == 1)
            return 2;
        if (m[0x13a])
            return 3;
        if (m[0x228] & 1)
            return 4;
        return 5;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
auto gs_mv_seh(const uint8_t *m) -> int
{
    __try
    {
        return *reinterpret_cast<const int32_t *>(m + 0x108) >= 2 ? 1 : 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
uint32_t gs_detour(uint8_t *m)
{
    uint32_t r = reinterpret_cast<GsFn>(g_gsTramp)(m);
    if (!C.natgaitcp)
        return r;
    uintptr_t rec = gs_rec_seh(m);
    CpRow row;
    if (!rec || !cp_find_ent(rec, row))
        return r;
    InterlockedIncrement(&g_gsCp);
    LONG g = row.g;
    if (g < 1 || g > 4)
        return r;
    if ((r & 0xff) == 1 && g > 1)
    {
        InterlockedIncrement(&g_gsIdle);
        InterlockedIncrement(&g_gsWhy[gs_why_seh(m)]);
    }
    if (g > 1)
        InterlockedAdd(&g_gsMv, gs_mv_seh(m));
    if ((LONG)(r & 0xff) != g)
        InterlockedIncrement(&g_gsOv);
    return (r & ~0xffu) | (uint32_t)g;
}
auto gs_install(uint8_t *base) -> void
{
    static const uint8_t kGs[] = {0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28, 0xB3, 0x01,
                                  0x80, 0xB9, 0x18, 0x02, 0x00, 0x00, 0x01, 0x77, 0x0C, 0x48,
                                  0x89, 0xCE, 0x80, 0xB9, 0xA8, 0x00, 0x00, 0x00, 0x01};
    uint8_t *gs = base + 0x239895c;
    if (!mem_eq_seh(gs, kGs, sizeof kGs))
    {
        g_gsState = "sig_mismatch";
        return;
    }
    g_gsDet = new x0::hot::Detour((uint64_t)gs, (uint64_t)&gs_detour, &g_gsTramp);
    if (g_gsDet->hook())
        g_gsState = "on";
    else
    {
        delete g_gsDet;
        g_gsDet = nullptr;
        g_gsTramp = 0;
        g_gsState = "failed";
    }
}
using LuFn = void (*)(uint8_t *);
using TagFn = uint64_t (*)(uintptr_t, uint64_t);
uint64_t g_luTramp = 0;
PLH::x64Detour *g_luDet = nullptr;
const char *g_luState = "not_installed";
TagFn g_luClr = nullptr, g_luAdd = nullptr;
PrmFn g_luPrm = nullptr;
volatile LONG g_luPrmOk = 0, g_luPrmBad = 0;
volatile LONG g_luCall = 0, g_luCp = 0, g_luWr = 0, g_luFail = 0, g_luBad = 0, g_luIdle = 0, g_luMove = 0, g_luKeep = 0;
uint64_t g_luTag[2][2][5] = {};
uint64_t g_luTagS[2][2][5] = {};
volatile double g_luC0 = 0;
bool g_luTagOk = false;
volatile LONG g_luStrafe = 0, g_luStockMode = 0;
auto lu_tags() -> void
{
    if (g_luTagOk)
        return;
    static const wchar_t *gn[5] = {L"", L".Idle", L".Walk", L".Run", L".Sprint"};
    for (int c = 0; c < 2; ++c)
        for (int s = 0; s < 2; ++s)
            for (int g = 1; g <= 4; ++g)
                for (int sv = 0; sv < 2; ++sv)
                {
                    std::wstring n = std::wstring(L"Locomotion") + (c ? L".Combat" : L".Relax") +
                                     (sv ? L".Strafe" : L".Default") + (s ? L".Crouch" : L".Stand") + gn[g];
                    FName f(n.c_str(), FNAME_Add);
                    uint64_t raw = 0;
                    std::memcpy(&raw, &f, sizeof raw);
                    (sv ? g_luTagS : g_luTag)[c][s][g] = raw;
                }
    g_luTagOk = true;
}
auto lu_known(uint64_t v) -> bool
{
    for (int c = 0; c < 2; ++c)
        for (int s = 0; s < 2; ++s)
            for (int g = 1; g <= 4; ++g)
                if (g_luTag[c][s][g] == v)
                    return true;
    return false;
}
auto lu_is_strafe(uint64_t v) -> bool
{
    for (int c = 0; c < 2; ++c)
        for (int s = 0; s < 2; ++s)
            for (int g = 1; g <= 4; ++g)
                if (g_luTagS[c][s][g] == v)
                    return true;
    return false;
}
volatile LONG g_luOther = 0, g_luBits = 0, g_luTagW = 0, g_luSpW = 0, g_luSfFix = 0;
auto lu_fl_seh(uint8_t *m, uintptr_t rec, uint8_t *a, int g, float sp, int hc) -> bool
{
    __try
    {
        if (*reinterpret_cast<uintptr_t *>(a + s2n::off::kObjData) != rec)
            return false;
        int cr = m[0xa9] == 1 ? 1 : 0;
        uint8_t *x = nullptr;
        uintptr_t r658 = *reinterpret_cast<uintptr_t *>(rec + 0x658);
        if (r658 && *reinterpret_cast<int32_t *>(r658 + 0x5ac) != 0)
        {
            uintptr_t u2 = *reinterpret_cast<uintptr_t *>(a + 0xad0);
            if (!u2)
                return false;
            x = reinterpret_cast<uint8_t *>(u2) + 0x450;
        }
        else
        {
            uintptr_t u = *reinterpret_cast<uintptr_t *>(a + 0xac8);
            if (!u)
                return false;
            x = reinterpret_cast<uint8_t *>(u) + 0x620;
        }
        uint64_t cur = *reinterpret_cast<uint64_t *>(x + 0xb8);
        bool strafe = lu_is_strafe(cur);
        if (cur != 0 && !strafe && !lu_known(cur))
        {
            InterlockedIncrement(&g_luOther);
            return true;
        }
        bool useS = strafe;
        if (strafe && C.natlocosf && !(hc && g <= 2))
        {
            useS = false;
            InterlockedIncrement(&g_luSfFix);
        }
        uint64_t tag = (useS ? g_luTagS : g_luTag)[hc ? 1 : 0][cr][g];
        if (!tag)
            return false;
        bool mv = g > 1;
        if (C.natlocoprm && g_luPrm)
        {
            uint8_t *p668 = *reinterpret_cast<uint8_t **>(rec + 0x668);
            if (p668 && p668[0x1e8] != 0)
            {
                g_luPrm(rec, (uint8_t)(mv ? g : 2));
                InterlockedIncrement(p668[0x1e8] == 0 ? &g_luPrmOk : &g_luPrmBad);
            }
        }
        InterlockedIncrement(&g_luStockMode);
        if (strafe)
            InterlockedIncrement(&g_luStrafe);
        if (g_luC0 == 0 && cur == g_luTag[0][0][1] && *reinterpret_cast<double *>(x + 0xc0) != 0.0)
            g_luC0 = *reinterpret_cast<double *>(x + 0xc0);
        uint64_t clr = 0, add = 0;
        switch (g)
        {
        case 1:
            clr = 0x3f0;
            break;
        case 2:
            clr = 0x50;
            add = 0xa0;
            break;
        case 3:
            clr = 0x30;
            add = 0xc0;
            break;
        case 4:
            clr = 0x60;
            add = 0x90;
            break;
        }
        if (m[0xa9] == 0)
            clr |= 0x400;
        else if (m[0xa9] == 1)
            add |= 0x400;
        uint64_t bits = *reinterpret_cast<uint64_t *>(rec + 0x250);
        bool any = false;
        if ((bits & clr) != 0 || (bits & add) != add)
        {
            if (clr)
                g_luClr(rec, clr);
            if (add)
                g_luAdd(rec, add);
            InterlockedIncrement(&g_luBits);
            any = true;
        }
        *reinterpret_cast<uint64_t *>(m + 0x130) = tag;
        m[0x138] = (uint8_t)g;
        if (cur != tag)
        {
            *reinterpret_cast<uint64_t *>(x + 0xb8) = tag;
            if (mv || g_luC0 != 0)
                *reinterpret_cast<double *>(x + 0xc0) = mv ? 0.0 : g_luC0;
            x[0x224] = 1;
            InterlockedIncrement(&g_luTagW);
            mv ? InterlockedIncrement(&g_luMove) : InterlockedIncrement(&g_luIdle);
            any = true;
        }
        if (mv)
        {
            float d = *reinterpret_cast<float *>(x + 0xc8) - sp;
            if (x[0xcc] != 1 || d > 5.f || d < -5.f)
            {
                *reinterpret_cast<float *>(x + 0xc8) = sp;
                x[0xcc] = 1;
                InterlockedIncrement(&g_luSpW);
                any = true;
            }
            *reinterpret_cast<float *>(m + 0x128) = sp;
            m[0x12c] = 1;
        }
        else
        {
            if (x[0xcc] != 0)
            {
                x[0xcc] = 0;
                any = true;
            }
            m[0x12c] = 0;
        }
        InterlockedIncrement(any ? &g_luWr : &g_luKeep);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto lu_apply_seh(uint8_t *m, uintptr_t rec, uint8_t *a, int g, float sp, int hc) -> bool
{
    __try
    {
        if (*reinterpret_cast<uintptr_t *>(a + s2n::off::kObjData) != rec)
            return false;
        int cr = m[0xa9] == 1 ? 1 : 0;
        uint64_t tag = g_luTag[hc ? 1 : 0][cr][g];
        if (!tag)
            return false;
        bool mv = g > 1;
        uint64_t *lastTag = reinterpret_cast<uint64_t *>(m + 0x130);
        float *lastSp = reinterpret_cast<float *>(m + 0x128);
        if (C.natlocoprm && g_luPrm)
        {
            uint8_t *p668 = *reinterpret_cast<uint8_t **>(rec + 0x668);
            if (p668 && p668[0x1e8] != 0)
            {
                g_luPrm(rec, (uint8_t)(mv ? g : 2));
                InterlockedIncrement(p668[0x1e8] == 0 ? &g_luPrmOk : &g_luPrmBad);
            }
        }
        bool chg = *lastTag != tag || m[0x138] != (uint8_t)g;
        float dsp = *lastSp - sp;
        bool spChg = mv && (dsp > 5.f || dsp < -5.f);
        if (!chg && !spChg)
        {
            InterlockedIncrement(&g_luKeep);
            return true;
        }
        uintptr_t u = *reinterpret_cast<uintptr_t *>(a + 0xac8);
        if (!u)
            return false;
        uint8_t *x = reinterpret_cast<uint8_t *>(u) + 0x620;
        uintptr_t r658 = *reinterpret_cast<uintptr_t *>(rec + 0x658);
        if (r658 && *reinterpret_cast<int32_t *>(r658 + 0x5ac) != 0)
        {
            uintptr_t u2 = *reinterpret_cast<uintptr_t *>(a + 0xad0);
            if (!u2)
                return false;
            x = reinterpret_cast<uint8_t *>(u2) + 0x450;
        }
        uint64_t cur = *reinterpret_cast<uint64_t *>(x + 0xb8);
        if (cur != 0 && !lu_known(cur))
        {
            InterlockedIncrement(&g_luBad);
            return false;
        }
        if (g_luC0 == 0 && cur == g_luTag[0][0][1] && *reinterpret_cast<double *>(x + 0xc0) != 0.0)
            g_luC0 = *reinterpret_cast<double *>(x + 0xc0);
        if (chg)
        {
            switch (g)
            {
            case 1:
                g_luClr(rec, 0x3f0);
                break;
            case 2:
                g_luClr(rec, 0xd0);
                g_luAdd(rec, 0xa0);
                break;
            case 3:
                g_luClr(rec, 0xb0);
                g_luAdd(rec, 0xc0);
                break;
            case 4:
                g_luClr(rec, 0xe0);
                g_luAdd(rec, 0x90);
                break;
            }
            if (m[0xa9] == 0)
                g_luClr(rec, 0x400);
            else if (m[0xa9] == 1)
                g_luAdd(rec, 0x400);
            *lastTag = tag;
            m[0x138] = (uint8_t)g;
            *reinterpret_cast<uint64_t *>(x + 0xb8) = tag;
            if (mv || g_luC0 != 0)
                *reinterpret_cast<double *>(x + 0xc0) = mv ? 0.0 : g_luC0;
            mv ? InterlockedIncrement(&g_luMove) : InterlockedIncrement(&g_luIdle);
        }
        if (mv)
        {
            *lastSp = sp;
            *reinterpret_cast<float *>(x + 0xc8) = sp;
            x[0xcc] = 1;
            m[0x12c] = 1;
        }
        else
        {
            x[0xcc] = 0;
            m[0x12c] = 0;
        }
        x[0x224] = 1;
        InterlockedIncrement(&g_luWr);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
void lu_detour(uint8_t *m)
{
    InterlockedIncrement(&g_luCall);
    if (C.natloco && g_luTagOk)
    {
        uintptr_t rec = gs_rec_seh(m);
        CpRow row;
        if (rec && cp_find_ent(rec, row))
        {
            int g = row.g;
            uintptr_t a = row.a;
            if (g >= 1 && g <= 4 && a)
            {
                InterlockedIncrement(&g_luCp);
                if (C.natlocofl)
                {
                    reinterpret_cast<LuFn>(g_luTramp)(m);
                    if (!lu_fl_seh(m, rec, reinterpret_cast<uint8_t *>(a), g, (float)row.sp, row.hc))
                        InterlockedIncrement(&g_luFail);
                    return;
                }
                if (lu_apply_seh(m, rec, reinterpret_cast<uint8_t *>(a), g, (float)row.sp, row.hc))
                    return;
                InterlockedIncrement(&g_luFail);
            }
        }
    }
    reinterpret_cast<LuFn>(g_luTramp)(m);
}
auto lu_install(uint8_t *base) -> void
{
    static const uint8_t kLu[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48,
                                  0x81, 0xEC, 0x08, 0x05, 0x00, 0x00, 0x0F, 0x29, 0xBC, 0x24, 0xF0, 0x04, 0x00,
                                  0x00, 0x0F, 0x29, 0xB4, 0x24, 0xE0, 0x04, 0x00, 0x00, 0x48, 0x89, 0xCE};
    static const uint8_t kClr[] = {0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0x05};
    static const uint8_t kAdd[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x40, 0x48, 0x89, 0xD6, 0x48, 0x8B, 0x05};
    uint8_t *lu = base + 0x2397454;
    if (!mem_eq_seh(lu, kLu, sizeof kLu) || !mem_eq_seh(base + 0x53671c, kClr, sizeof kClr) ||
        !mem_eq_seh(base + 0x53677a, kAdd, sizeof kAdd))
    {
        g_luState = "sig_mismatch";
        return;
    }
    g_luClr = reinterpret_cast<TagFn>(base + 0x53671c);
    g_luAdd = reinterpret_cast<TagFn>(base + 0x53677a);
    static const uint8_t kPrm[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x89, 0xD3, 0x48, 0x89, 0xCE, 0x48,
                                   0x8B, 0xB9, 0x68, 0x06, 0x00, 0x00, 0x80, 0xBF, 0xE8, 0x01, 0x00, 0x00, 0x00};
    if (mem_eq_seh(base + 0x8ea172, kPrm, sizeof kPrm))
        g_luPrm = reinterpret_cast<PrmFn>(base + 0x8ea172);
    g_luDet = new x0::hot::Detour((uint64_t)lu, (uint64_t)&lu_detour, &g_luTramp);
    if (g_luDet->hook())
        g_luState = "on";
    else
    {
        delete g_luDet;
        g_luDet = nullptr;
        g_luTramp = 0;
        g_luState = "failed";
    }
}
using TbFn = uint64_t (*)(uint8_t *, float);
uint64_t g_tbTramp = 0;
PLH::x64Detour *g_tbDet = nullptr;
const char *g_tbState = "not_installed";
volatile LONG g_tbCall = 0, g_tbCp = 0, g_tbFill = 0, g_tbStock = 0, g_tbGrow = 0, g_tbFail = 0, g_tbIdle = 0,
              g_tbStill = 0, g_tbVel = 0, g_tbVelBad = 0, g_tbVelJump = 0;
auto tb_idle_seh(uint8_t *x) -> int
{
    __try
    {
        uint8_t *d = *reinterpret_cast<uint8_t **>(x + 8);
        if (!d || d[0x79] == 0)
            return 0;
        d[0x79] = 0;
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
volatile LONG g_tbOwn[2] = {}, g_tbOwnOff[2] = {}, g_tbOwnBack[2] = {};
auto tb_own_seh(uint8_t *data, int32_t num, double vx, double vy, int mut) -> int32_t
{
    constexpr int kSz = 0x60;
    int32_t k = num - 1;
    while (k > 0 && *reinterpret_cast<float *>(data + (size_t)k * kSz + 0x38) > 0.001f)
        --k;
    if (k == num - 1)
        return num;
    InterlockedIncrement(&g_tbOwn[mut]);
    double sp = std::hypot(vx, vy);
    if (sp > 1)
    {
        uint8_t *c = data + (size_t)k * kSz;
        uint8_t *f = data + (size_t)(num - 1) * kSz;
        double fx = *reinterpret_cast<double *>(f + 0x20) - *reinterpret_cast<double *>(c + 0x20),
               fy = *reinterpret_cast<double *>(f + 0x28) - *reinterpret_cast<double *>(c + 0x28);
        double fl = std::hypot(fx, fy);
        if (fl > 1)
        {
            double cs = (fx * vx + fy * vy) / (fl * sp);
            if (cs < 0.7071)
                InterlockedIncrement(&g_tbOwnOff[mut]);
            if (cs < 0)
                InterlockedIncrement(&g_tbOwnBack[mut]);
        }
    }
    return k + 1;
}
auto tb_fill_seh(uint8_t *x, double vx, double vy, double vz, bool mv, int mut) -> int
{
    __try
    {
        constexpr int kSz = 0x60;
        uint8_t *d = *reinterpret_cast<uint8_t **>(x + 8);
        if (!d)
            return -1;
        uint8_t *data = *reinterpret_cast<uint8_t **>(d);
        int32_t num = *reinterpret_cast<int32_t *>(d + 8), mx = *reinterpret_cast<int32_t *>(d + 0xc);
        if (!data || num < 1 || num > 4096 || mx < num || (data >= d && data < d + 0x200))
            return -1;
        int32_t k = tb_own_seh(data, num, mv ? vx : 0.0, mv ? vy : 0.0, mut);
        if (C.nattrajown && k != num)
        {
            num = k;
            *reinterpret_cast<int32_t *>(d + 8) = num;
        }
        if (!mv)
            return 3;
        uint8_t *base = data + (size_t)(num - 1) * kSz;
        float t0 = *reinterpret_cast<float *>(base + 0x38);
        if (t0 > 0.001f)
            return 2;
        int n = std::clamp(C.nattrajn, 1, 60);
        double h = std::clamp(C.nattrajh, 0.1, 3.0);
        int need = num + n;
        if (need > mx)
        {
            int nm = need + 8;
            void *p = (*RC::Unreal::GMalloc)->Realloc(data, (size_t)nm * kSz, 16);
            if (!p)
                return -1;
            data = static_cast<uint8_t *>(p);
            *reinterpret_cast<uint8_t **>(d) = data;
            *reinterpret_cast<int32_t *>(d + 0xc) = nm;
            base = data + (size_t)(num - 1) * kSz;
            InterlockedIncrement(&g_tbGrow);
        }
        double bx = *reinterpret_cast<double *>(base + 0x20), by = *reinterpret_cast<double *>(base + 0x28),
               bz = *reinterpret_cast<double *>(base + 0x30);
        for (int i = 1; i <= n; ++i)
        {
            uint8_t *s = base + (size_t)i * kSz;
            std::memcpy(s, base, kSz);
            float t = (float)(h * i / n);
            double dt = (double)t - (double)t0;
            *reinterpret_cast<double *>(s + 0x20) = bx + vx * dt;
            *reinterpret_cast<double *>(s + 0x28) = by + vy * dt;
            *reinterpret_cast<double *>(s + 0x30) = bz + vz * dt;
            *reinterpret_cast<float *>(s + 0x38) = t;
        }
        *reinterpret_cast<int32_t *>(d + 8) = need;
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
auto tb_vel_seh(uint8_t *x, double vx, double vy, double vz) -> int
{
    __try
    {
        constexpr int kSz = 0x60;
        uint8_t *d = *reinterpret_cast<uint8_t **>(x + 8);
        if (!d)
            return -1;
        uint8_t *data = *reinterpret_cast<uint8_t **>(d);
        int32_t num = *reinterpret_cast<int32_t *>(d + 8);
        if (!data || num < 1 || num > 4096)
            return -1;
        auto at = [&](int i) { return data + (size_t)i * kSz; };
        auto tt = [&](int i) { return (double)*reinterpret_cast<float *>(at(i) + 0x38); };
        for (int i = 0; i < num; ++i)
        {
            uint8_t *s = at(i);
            if (tt(i) > -0.001)
            {
                *reinterpret_cast<double *>(s + 0x40) = vx;
                *reinterpret_cast<double *>(s + 0x48) = vy;
                *reinterpret_cast<double *>(s + 0x50) = vz;
                continue;
            }
            int j0 = i > 0 ? i - 1 : i, j1 = i + 1 < num ? i + 1 : i;
            double h = tt(j1) - tt(j0);
            if (h < 1e-4)
                continue;
            double v[3];
            for (int c = 0; c < 3; ++c)
                v[c] = (*reinterpret_cast<double *>(at(j1) + 0x20 + c * 8) -
                        *reinterpret_cast<double *>(at(j0) + 0x20 + c * 8)) /
                       h;
            if (std::hypot(v[0], v[1]) > C.nattrajvmax)
            {
                v[0] = vx;
                v[1] = vy;
                v[2] = vz;
                InterlockedIncrement(&g_tbVelJump);
            }
            for (int c = 0; c < 3; ++c)
                *reinterpret_cast<double *>(s + 0x40 + c * 8) = v[c];
        }
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
volatile LONG g_tbCv = 0, g_tbCvBad = 0, g_tbCvMut = 0;
auto tb_cv_seh(uint8_t *x, uintptr_t cmc, double vx, double vy, double vz) -> int
{
    __try
    {
        uint8_t *d = *reinterpret_cast<uint8_t **>(x + 8);
        if (!d || !cmc || *reinterpret_cast<uintptr_t *>(d + 0x150) != cmc)
            return 0;
        auto *v = reinterpret_cast<double *>(cmc + 0x12d0);
        v[0] = vx;
        v[1] = vy;
        v[2] = vz;
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
uint64_t tb_detour(uint8_t *x, float dt)
{
    if (g_natShuttingDown.load(std::memory_order_acquire))
        return reinterpret_cast<TbFn>(g_tbTramp)(x, dt);
    InterlockedIncrement(&g_tbCall);
    CpRow row;
    if (!(C.nattraj || C.natcpvel) || !cp_find_tb(reinterpret_cast<uintptr_t>(x), row))
        return reinterpret_cast<TbFn>(g_tbTramp)(x, dt);
    double vx = row.vx, vy = row.vy, vz = row.vz;
    int mut = row.xm == reinterpret_cast<uintptr_t>(x) ? 1 : 0;
    if (C.natcpvel)
    {
        if (tb_cv_seh(x, row.cmc, vx, vy, vz))
        {
            InterlockedIncrement(&g_tbCv);
            if (mut)
                InterlockedIncrement(&g_tbCvMut);
        }
        else
            InterlockedIncrement(&g_tbCvBad);
    }
    if (!C.nattraj)
        return reinterpret_cast<TbFn>(g_tbTramp)(x, dt);
    InterlockedIncrement(&g_tbCp);
    bool mv = std::hypot(vx, vy) > C.nattrajmin;
    if (mv && tb_idle_seh(x) == 1)
        InterlockedIncrement(&g_tbIdle);
    uint64_t r = reinterpret_cast<TbFn>(g_tbTramp)(x, dt);
    if (mv)
    {
        int f = tb_fill_seh(x, vx, vy, vz, true, mut);
        InterlockedIncrement(f == 1 ? &g_tbFill : f == 2 ? &g_tbStock : &g_tbFail);
    }
    else
    {
        InterlockedIncrement(&g_tbStill);
        tb_fill_seh(x, vx, vy, 0.0, false, mut);
    }
    if (C.nattrajv)
        InterlockedIncrement(tb_vel_seh(x, mv ? vx : 0.0, mv ? vy : 0.0, mv ? vz : 0.0) == 1 ? &g_tbVel : &g_tbVelBad);
    return r;
}
auto tb_install(uint8_t *base) -> void
{
    static const uint8_t kTb[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56,
                                  0x57, 0x55, 0x53, 0xB8, 0x68, 0x22, 0x00, 0x00, 0xE8};
    uint8_t *tb = base + 0x237106c;
    if (!mem_eq_seh(tb, kTb, sizeof kTb))
    {
        g_tbState = "sig_mismatch";
        return;
    }
    g_tbDet = new x0::hot::Detour((uint64_t)tb, (uint64_t)&tb_detour, &g_tbTramp);
    if (g_tbDet->hook())
        g_tbState = "on";
    else
    {
        delete g_tbDet;
        g_tbDet = nullptr;
        g_tbTramp = 0;
        g_tbState = "failed";
    }
}
using NwFn = void (*)(uint8_t *, uint8_t *, float);
uint64_t g_nwTramp = 0;
PLH::x64Detour *g_nwDet = nullptr;
const char *g_nwState = "not_installed";
NwSnap g_nwRing[kDetRing]{};
std::atomic<uint32_t> g_nwCur{0};
volatile LONG g_nwSkip = 0, g_nwPass = 0, g_nwMaxN = 0;
auto nw_publish_empty() -> void
{
    uint32_t next = (g_nwCur.load(std::memory_order_relaxed) + 1u) & (kDetRing - 1u);
    NwSnap &dst = g_nwRing[next];
    dst.n = 0;
    dst.at = GetTickCount64();
    g_nwCur.store(next, std::memory_order_release);
}
auto nw_own(uintptr_t c) -> bool
{
    const bool prof = nola::diag::enabled();
    if (prof)
        g_profNwLook.fetch_add(1, std::memory_order_relaxed);
    const NwSnap &s = g_nwRing[g_nwCur.load(std::memory_order_acquire)];
    const int n = std::min(s.n, kCpCap);
    if (n <= 0 || GetTickCount64() - s.at > 1000)
        return false;
    bool hit = std::binary_search(s.cmc, s.cmc + n, c);
    if (hit && prof)
        g_profNwHit.fetch_add(1, std::memory_order_relaxed);
    return hit;
}
void nw_detour(uint8_t *cmc, uint8_t *q, float dt)
{
    if (g_natShuttingDown.load(std::memory_order_acquire))
    {
        reinterpret_cast<NwFn>(g_nwTramp)(cmc, q, dt);
        return;
    }
    if (C.natnavw && nw_own(reinterpret_cast<uintptr_t>(cmc)))
    {
        cmc[0x12c8] = 1;
        InterlockedIncrement(&g_nwSkip);
    }
    else
        InterlockedIncrement(&g_nwPass);
    reinterpret_cast<NwFn>(g_nwTramp)(cmc, q, dt);
}
auto nw_install(uint8_t *base) -> void
{
    static const uint8_t kNw[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                  0x55, 0x53, 0x48, 0x81, 0xEC, 0xD8, 0x01, 0x00, 0x00};
    static const uint8_t kNwRst[] = {0x80, 0xB9, 0xC8, 0x12, 0x00, 0x00, 0x00};
    static const uint8_t kTp[] = {0x80, 0x89, 0x44, 0x05, 0x00, 0x00, 0x20, 0xC6, 0x81, 0xC8, 0x12, 0x00, 0x00, 0x01};
    uint8_t *nw = base + 0x2167e2a;
    if (!mem_eq_seh(nw, kNw, sizeof kNw) || !mem_eq_seh(nw + 0x61, kNwRst, sizeof kNwRst) ||
        !mem_eq_seh(base + 0x116bb94, kTp, sizeof kTp))
    {
        g_nwState = "sig_mismatch";
        return;
    }
    g_nwDet = new x0::hot::Detour((uint64_t)nw, (uint64_t)&nw_detour, &g_nwTramp);
    if (g_nwDet->hook())
        g_nwState = "on";
    else
    {
        delete g_nwDet;
        g_nwDet = nullptr;
        g_nwTramp = 0;
        g_nwState = "failed";
    }
}
using WpFn = uint32_t (*)(uint8_t *, uint32_t, float, uint32_t);
uint64_t g_wpTramp = 0, g_wiTramp = 0;
PLH::x64Detour *g_wpDet = nullptr;
PLH::x64Detour *g_wiDet = nullptr;
const char *g_wpState = "not_installed";
auto wp_block(uint8_t *self) -> bool
{
    if (!C.natwpnlocal || t_wpnOurs > 0)
        return false;
    const CpSnap &s = g_cpRing[g_cpCur.load(std::memory_order_acquire)];
    if (s.n <= 0 || GetTickCount64() - s.at > 1000)
        return false;
    uint32_t id = 0;
    uintptr_t p = dd_ent_seh(reinterpret_cast<UObject *>(self), &id);
    if (!p)
        return false;
    const int n = std::min(s.n, kCpCap);
    int lo = 0, hi = n;
    while (lo < hi)
    {
        int mid = lo + ((hi - lo) >> 1);
        if (s.rows[mid].e < p)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < n && s.rows[lo].e == p)
        return id == s.rows[lo].id;
    return false;
}
uint32_t wp_wrap_detour(uint8_t *self, uint32_t t, float h, uint32_t s)
{
    if (wp_block(self))
    {
        InterlockedIncrement(&g_wpBlk);
        return 0;
    }
    return reinterpret_cast<WpFn>(g_wpTramp)(self, t, h, s);
}
uint32_t wp_impl_detour(uint8_t *self, uint32_t t, float h, uint32_t s)
{
    if (wp_block(self))
    {
        InterlockedIncrement(&g_wpBlkImpl);
        return 0;
    }
    return reinterpret_cast<WpFn>(g_wiTramp)(self, t, h, s);
}
auto wp_install(uint8_t *base) -> void
{
    static const uint8_t kWp[] = {0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x0F, 0x29,
                                  0x74, 0x24, 0x40, 0x44, 0x89, 0xCF, 0x0F, 0x28, 0xF2, 0x89, 0xD5};
    static const uint8_t kWi[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                                  0x48, 0x81, 0xEC, 0xC8, 0x00, 0x00, 0x00, 0x0F, 0x29, 0xB4, 0x24, 0xB0};
    uint8_t *wp = base + 0xc60660;
    uint8_t *wi = base + 0xc60752;
    if (!mem_eq_seh(wp, kWp, sizeof kWp) || !mem_eq_seh(wi, kWi, sizeof kWi))
    {
        g_wpState = "sig_mismatch";
        return;
    }
    g_wpDet = new x0::hot::Detour((uint64_t)wp, (uint64_t)&wp_wrap_detour, &g_wpTramp);
    if (!g_wpDet->hook())
    {
        delete g_wpDet;
        g_wpDet = nullptr;
        g_wpTramp = 0;
        g_wpState = "failed";
        return;
    }
    g_wiDet = new x0::hot::Detour((uint64_t)wi, (uint64_t)&wp_impl_detour, &g_wiTramp);
    if (g_wiDet->hook())
        g_wpState = "on";
    else
    {
        delete g_wiDet;
        g_wiDet = nullptr;
        g_wiTramp = 0;
        g_wpState = "wrapper_only";
    }
}
auto is_rat_swarm_cls(UObject *a) -> bool;
auto swarm_sync_actor(UObject *a, double hp, double mh, bool hostSide) -> void;
auto hp_mirror(const Ent &e, UObject *a) -> void
{
    if (!(e.h.fl & 1) || e.h.hp <= 0)
        return;
    const bool swarm = is_rat_swarm_cls(a);
    if (!g_cpHp && !swarm)
        return;
    float mh = c_float(a, STR("GetMaxHP"), 0.f);
    float cur = c_float(a, STR("GetHP"), -1.f);
    if (mh <= 0 || cur < 0)
        return;
    double want = s2nmc::hp_want(e.h.hp, e.h.hpS, mh);
    if (swarm)
        swarm_sync_actor(a, want, mh, false);
    if (!g_cpHp)
        return;
    double err = std::fabs(cur - want);
    if (err < 1.0)
        return;
    g_cpHpErrMax = std::max(g_cpHpErrMax, err);
    ++g_cpHpSet;
    Call c(a, STR("ForceSetHP"));
    c.i(STR("HP"), (int32_t)want);
    if (c.run())
        ++g_cpHpOk;
    else
        ++g_cpHpFail;
}
// Host player id as the damage hook sees it (read live from the player-id
// global on every hit, never cached) and the last value that was logged.
uint32_t g_ddHostIdSeen = 0xFFFFFFFDu; // sentinel: nothing logged yet
// Host-player hits on entities that never reach the #ND filter (NPCs and anything else that is not a joiner body).
volatile LONG g_ddHostOther = 0;
ULONGLONG g_ddHostStatAt = 0;
auto dd_atk_seh(const void *dd, uint32_t &atk) -> bool
{
    if (!dd)
        return false;
    __try
    {
        atk = *reinterpret_cast<const uint32_t *>(reinterpret_cast<const uint8_t *>(dd) + s2n::off::kDdAtk);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
// Logs the host player id whenever it changes (load, world change, hot reload),
// and the host-hit counter the #ND filter cannot see, at the damage cadence.
auto dd_hostid_note() -> void
{
    const uint32_t id = pl_id();
    if (id != g_ddHostIdSeen)
    {
        char b[200];
        snprintf(b, sizeof b, "npc.dd_hostid id=0x%x prev=0x%x state=%s src=glob_player_id rva=0x%x", id,
                 g_ddHostIdSeen, s2n_nd::host_id_state(id), (unsigned)s2n::off::kGlobPlayerId);
        g_ddHostIdSeen = id;
        logl(b);
    }
    const ULONGLONG t = GetTickCount64();
    if (t - g_ddHostStatAt < 10000)
        return;
    g_ddHostStatAt = t;
    const LONG n = InterlockedExchange(&g_ddHostOther, 0);
    if (n > 0 && C.natlog)
    {
        char b[160];
        snprintf(b, sizeof b, "npc.dd_hostid_stats id=0x%x host_other=%ld", id, n);
        logl(b);
    }
}
auto dmg_update_views(UObject *const (&tgts)[s2nmc::kViews], UObject *const (&pups)[s2nmc::kViews]) -> void
{
    dd_hostid_note();
    if (!g_ddDet)
        return;
    uintptr_t t[s2nmc::kViews]{};
    uint32_t id[s2nmc::kViews]{s2n_nd::kInvalidId, s2n_nd::kInvalidId, s2n_nd::kInvalidId, s2n_nd::kInvalidId};
    uintptr_t p[s2nmc::kViews]{};
    for (int v = 0; v < s2nmc::kViews; ++v)
    {
        t[v] = (C.natdmg && tgts[v]) ? dd_ent_seh(tgts[v], &id[v]) : 0;
        p[v] = pups[v] ? dd_ent_seh(pups[v], nullptr) : 0;
    }
    g_dd.publish_views(t, id, p, GetTickCount64());
}
auto dmg_update(UObject *tgt, UObject *pup) -> void
{
    UObject *tgts[s2nmc::kViews]{tgt, nullptr, nullptr, nullptr};
    UObject *pups[s2nmc::kViews]{pup, nullptr, nullptr, nullptr};
    dmg_update_views(tgts, pups);
}
auto dmg_reset_view(int v) -> void
{
    g_dd.reset_view(v);
}
auto dmg_reset_all() -> void
{
    g_dd.reset_all();
}
auto dd_capture(int v, const uint8_t *d) -> void
{
    InterlockedIncrement(&g_ddTgtN);
    DRaw r{};
    if (!d || !dd_read_seh(d, &r))
    {
        InterlockedIncrement(&g_ddRead);
        return;
    }
    switch (s2n_nd::dd_keep_hit(r, pl_id()))
    {
    case s2n_nd::DropReason::no_atk:
        InterlockedIncrement(&g_ddNoAtk);
        return;
    case s2n_nd::DropReason::host_shot:
        InterlockedIncrement(&g_ddHost);
        return;
    case s2n_nd::DropReason::bleed:
        InterlockedIncrement(&g_ddBleed);
        return;
    case s2n_nd::DropReason::keep:
        break;
    }
    if (!g_dd.push_hit(v, r, wall_ms(), GetTickCount64()))
        return;
    InterlockedIncrement(&g_ddKept);
    if (x0::on_game_thread())
        x0::io_urgent_p0("nd_hit");
    else
        x0::post([] { x0::io_urgent_p0("nd_hit"); });
}
FfSnap g_ffRing[kDetRing]{};
std::atomic<uint32_t> g_ffCur{0};
volatile LONG g_ffOff = 0;
SRWLOCK g_ffLock = SRWLOCK_INIT;
std::vector<FRaw> g_ffQ;
volatile LONG g_ffSeen = 0, g_ffKept = 0, g_ffOther = 0, g_ffOtherTgt = 0, g_ffOtherPup = 0, g_ffBleed = 0,
              g_ffRead = 0, g_ffFull = 0, g_ffApOk = 0, g_ffApExc = 0;
auto ff_find(uintptr_t e, FfRow &out, int32_t &live) -> bool
{
    const FfSnap &s = g_ffRing[g_ffCur.load(std::memory_order_acquire)];
    if (!s.ffOn || s.n <= 0 || GetTickCount64() - s.at > 2000)
        return false;
    for (int i = 0; i < s.n && i < kFfN; ++i)
    {
        if (s.rows[i].e == e)
        {
            if (dd_id_seh(e) != s.rows[i].id)
                return false;
            out = s.rows[i];
            live = s.ffLive;
            return true;
        }
    }
    return false;
}
auto ff_capture(const FfRow &row, int32_t ffLive, const uint8_t *d) -> bool
{
    InterlockedIncrement(&g_ffSeen);
    DRaw r{};
    if (!d || !dd_read_seh(d, &r))
    {
        InterlockedIncrement(&g_ffRead);
        return false;
    }
    if (r.atk >= 0x8000000u || r.atk != pl_id())
    {
        InterlockedIncrement(&g_ffOther);
        if (row.puppet)
            InterlockedIncrement(&g_ffOtherPup);
        else
            InterlockedIncrement(&g_ffOtherTgt);
        return false;
    }
    if (r.ty == 10 || r.src == 19)
    {
        InterlockedIncrement(&g_ffBleed);
        return true;
    }
    if (!ffLive)
    {
        InterlockedIncrement(&g_ffOff);
        return true;
    }
    FRaw h;
    h.view = (int)row.view;
    h.pid = (int)row.pid;
    h.puppet = (int)row.puppet;
    h.r = r;
    AcquireSRWLockExclusive(&g_ffLock);
    if (g_ffQ.size() >= 32)
    {
        g_ffQ.erase(g_ffQ.begin());
        InterlockedIncrement(&g_ffFull);
    }
    g_ffQ.push_back(h);
    ReleaseSRWLockExclusive(&g_ffLock);
    InterlockedIncrement(&g_ffKept);
    return true;
}
SRWLOCK g_mdLock = SRWLOCK_INIT;
std::vector<MRaw> g_mdQ;
volatile LONG g_mdOn = 0;
volatile LONG g_mdSeen = 0, g_mdKept = 0, g_mdBullet = 0, g_mdOther = 0, g_mdBleed = 0, g_mdRead = 0, g_mdFull = 0,
              g_mdApOk = 0, g_mdApExc = 0, g_mdOtherAtk = -1, g_mdOtherSrc = -1;
volatile LONG g_mdBySrc[48] = {};
auto md_bullet(uint8_t s) -> bool
{
    return s == 2 || s == 23 || s == 24;
}
auto md_capture(int32_t uid, const uint8_t *d) -> void
{
    InterlockedIncrement(&g_mdSeen);
    DRaw r{};
    if (!d || !dd_read_seh(d, &r))
    {
        InterlockedIncrement(&g_mdRead);
        return;
    }
    if (r.atk >= 0x8000000u || r.atk != pl_id())
    {
        InterlockedIncrement(&g_mdOther);
        g_mdOtherAtk = (LONG)r.atk;
        g_mdOtherSrc = r.src;
        return;
    }
    if (r.ty == 10 || r.src == 19)
    {
        InterlockedIncrement(&g_mdBleed);
        return;
    }
    MRaw h;
    h.uid = uid;
    h.r = r;
    AcquireSRWLockExclusive(&g_mdLock);
    if (g_mdQ.size() >= 128)
    {
        g_mdQ.erase(g_mdQ.begin());
        InterlockedIncrement(&g_mdFull);
    }
    g_mdQ.push_back(h);
    ReleaseSRWLockExclusive(&g_mdLock);
    InterlockedIncrement(&g_mdKept);
    InterlockedIncrement(&g_mdBySrc[r.src < 48 ? r.src : 47]);
}
using Sp2Fn = void (*)(void *);
static constexpr uint32_t kRvaSwarmSim2 = 0x2552C4E;
uint64_t g_sp2Tramp = 0;
PLH::x64Detour *g_sp2Det = nullptr;
const char *g_sp2State = "not_installed";
volatile LONG g_sp2Tx = 0, g_sp2TxRats = 0, g_sp2Zero = 0, g_sp2LastUid = 0, g_sp2LastDmgX100 = 0;
int g_sp2CliSync = 0, g_sp2HostSync = 0;
std::unordered_map<const void *, bool> g_ratSwarmClsCache;
uint64_t g_ratSwarmClsEpoch = 0;
auto is_rat_swarm_cls(UObject *a) -> bool
{
    if (!a)
        return false;
    uint64_t ep = x0::local_world_epoch();
    if (ep && g_ratSwarmClsEpoch && ep != g_ratSwarmClsEpoch)
        g_ratSwarmClsCache.clear();
    if (ep)
        g_ratSwarmClsEpoch = ep;
    UClass *c = a->GetClassPrivate();
    if (!c)
        return false;
    auto it = g_ratSwarmClsCache.find(c);
    if (it != g_ratSwarmClsCache.end())
        return it->second;
    bool yes = false;
    for (UStruct *s = c; s; s = s->GetSuperStruct())
    {
        std::wstring n = s->GetName();
        if (n.find(L"RatSwarm") != std::wstring::npos)
        {
            yes = true;
            break;
        }
    }
    g_ratSwarmClsCache[c] = yes;
    return yes;
}
auto swarm_comp_of(UObject *a) -> UObject *
{
    if (!a || !is_rat_swarm_cls(a))
        return nullptr;
    std::vector<UObject *> l;
    comps_of(a, STR("/Script/Stalker2.AISwarmComponent"), l);
    return l.empty() ? nullptr : l[0];
}
struct Sp2Read
{
    int32_t curAlive = 0, killed = 0, killer = 0, total = 0;
    uintptr_t owner = 0;
};
auto sp2_read_seh(void *swarm, Sp2Read &out) -> bool
{
    if (reinterpret_cast<uintptr_t>(swarm) < 0x10000)
        return false;
    __try
    {
        auto *s = reinterpret_cast<const uint8_t *>(swarm);
        out.curAlive = *reinterpret_cast<const int32_t *>(s + 0x294);
        out.killed = *reinterpret_cast<const int32_t *>(s + 0x298);
        out.killer = *reinterpret_cast<const int32_t *>(s + 0x2A0);
        out.total = *reinterpret_cast<const int32_t *>(s + 0x2A8);
        UObject *own = reinterpret_cast<UObject *>(swarm)->GetOuterPrivate();
        out.owner = reinterpret_cast<uintptr_t>(own);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto sp2_counts_seh(void *swarm, int32_t &curAlive, int32_t &total) -> bool
{
    if (reinterpret_cast<uintptr_t>(swarm) < 0x10000)
        return false;
    __try
    {
        auto *s = reinterpret_cast<const uint8_t *>(swarm);
        curAlive = *reinterpret_cast<const int32_t *>(s + 0x294);
        total = *reinterpret_cast<const int32_t *>(s + 0x2A8);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto sp2_zero_killed_seh(void *swarm) -> void
{
    __try
    {
        *reinterpret_cast<int32_t *>(reinterpret_cast<uint8_t *>(swarm) + 0x298) = 0;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
    }
}
auto swarm_set_alpha(void *swarm, int targetAlive) -> bool
{
    if (!swarm || !g_sp2Tramp || reinterpret_cast<uintptr_t>(swarm) < 0x10000)
        return false;
    __try
    {
        auto *s = reinterpret_cast<uint8_t *>(swarm);
        int32_t curAlive = *reinterpret_cast<const int32_t *>(s + 0x294);
        int32_t total = *reinterpret_cast<const int32_t *>(s + 0x2A8);
        if (curAlive <= 0 || total <= 0 || curAlive > total || total > 4096)
            return false;
        if (targetAlive < 0)
            targetAlive = 0;
        if (targetAlive >= curAlive)
            return false;
        uint8_t *impactIdx = *reinterpret_cast<uint8_t *const *>(s + 0x8D0);
        if (reinterpret_cast<uintptr_t>(impactIdx) < 0x10000)
            return false;
        int32_t delta = curAlive - targetAlive;
        std::memset(impactIdx + targetAlive, 0xFF, (size_t)delta);
        *reinterpret_cast<int32_t *>(s + 0x298) = delta;
        reinterpret_cast<Sp2Fn>(g_sp2Tramp)(swarm);
        *reinterpret_cast<int32_t *>(s + 0x298) = 0;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto swarm_sync_actor(UObject *a, double hp, double mh, bool hostSide) -> void
{
    if (!a || !g_sp2Tramp || hp <= 0.0 || mh <= 0.0)
        return;
    UObject *sw = swarm_comp_of(a);
    if (!sw)
        return;
    int32_t curAlive = 0, total = 0;
    if (!sp2_counts_seh(sw, curAlive, total) || total <= 0)
        return;
    int targetAlive = (int)std::lround((hp / mh) * (double)total);
    if (targetAlive < 1)
        targetAlive = 1;
    if (targetAlive < curAlive && swarm_set_alpha(sw, targetAlive))
    {
        int n = hostSide ? ++g_sp2HostSync : ++g_sp2CliSync;
        if (C.natlog && (n <= 30 || n % 50 == 0))
        {
            char b[240];
            snprintf(b, sizeof b,
                     "npc.swarm_alpha side=%s actor=%s hp=%.1f max_hp=%.1f alive_from=%d alive_to=%d total=%d n=%d",
                     hostSide ? "host" : "client", lf_q(w2u(a->GetName())).c_str(), hp, mh, curAlive, targetAlive,
                     total, n);
            logl(b);
        }
    }
}
void sp2_detour(void *swarm)
{
    if (g_natShuttingDown.load(std::memory_order_acquire))
    {
        reinterpret_cast<Sp2Fn>(g_sp2Tramp)(swarm);
        return;
    }
    Sp2Read r{};
    bool rdOk = sp2_read_seh(swarm, r);
    CpRow row{};
    bool isCopy = rdOk && r.owner && cp_find_actor(r.owner, row);
    if (isCopy && r.killed > 0 && static_cast<uint32_t>(r.killer) == pl_id() && g_mdOn && row.u > 0)
    {
        int denom = r.total > 0 ? r.total : (r.curAlive > 0 ? r.curAlive : 1);
        float hpMax = row.hpMax > 0.f ? row.hpMax : 60.f;
        float dmg = ((float)r.killed / (float)denom) * hpMax;
        if (r.killed >= r.curAlive && r.curAlive > 0)
            dmg += 1.0f;
        if (dmg > 0.f && dmg <= 10000.f)
        {
            MRaw h{};
            h.uid = row.u;
            h.r.f[0] = dmg;
            h.r.atk = pl_id();
            h.r.ty = 6;
            h.r.src = 4;
            h.r.bi = 0;
            h.r.bn = 0;
            AcquireSRWLockExclusive(&g_mdLock);
            if (g_mdQ.size() >= 128)
            {
                g_mdQ.erase(g_mdQ.begin());
                InterlockedIncrement(&g_mdFull);
            }
            g_mdQ.push_back(h);
            ReleaseSRWLockExclusive(&g_mdLock);
            InterlockedIncrement(&g_mdKept);
            InterlockedIncrement(&g_mdBySrc[4]);
            InterlockedIncrement(&g_sp2Tx);
            InterlockedAdd(&g_sp2TxRats, r.killed);
            InterlockedExchange(&g_sp2LastUid, row.u);
            InterlockedExchange(&g_sp2LastDmgX100, (LONG)std::lround(dmg * 100.f));
        }
    }
    reinterpret_cast<Sp2Fn>(g_sp2Tramp)(swarm);
    if (isCopy)
    {
        sp2_zero_killed_seh(swarm);
        if (r.killed > 0)
            InterlockedIncrement(&g_sp2Zero);
    }
}
auto sp2_buildchk_ok(const uint8_t *base) -> bool
{
    bchk::MemImage img(base);
    uint16_t mz = 0;
    uint32_t lfanew = 0, sig = 0, ts = 0;
    if (!img.read(0, &mz, sizeof mz) || mz != 0x5A4D)
        return false;
    if (!img.read(0x3C, &lfanew, sizeof lfanew) || lfanew > 0x1000)
        return false;
    if (!img.read(lfanew, &sig, sizeof sig) || sig != 0x4550)
        return false;
    if (!img.read(lfanew + 8, &ts, sizeof ts))
        return false;
    return ts == bchk::table().ts;
}
auto sp2_install(uint8_t *base) -> void
{
    static const uint8_t kSp2[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55,
                                   0x53, 0x48, 0x81, 0xEC, 0x78, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x29,
                                   0xBC, 0x24, 0x60, 0x02, 0x00, 0x00, 0x44, 0x0F, 0x29, 0xB4};
    if (!sp2_buildchk_ok(base))
    {
        g_sp2State = "buildchk_failed";
        return;
    }
    uint8_t *sp2 = base + kRvaSwarmSim2;
    if (!mem_eq_seh(sp2, kSp2, sizeof kSp2))
    {
        g_sp2State = "sig_mismatch";
        return;
    }
    g_sp2Det = new x0::hot::Detour((uint64_t)sp2, (uint64_t)&sp2_detour, &g_sp2Tramp);
    if (g_sp2Det->hook())
        g_sp2State = "on";
    else
    {
        delete g_sp2Det;
        g_sp2Det = nullptr;
        g_sp2Tramp = 0;
        g_sp2State = "failed";
    }
}
SRWLOCK g_dsLock = SRWLOCK_INIT;
std::vector<SRaw> g_dsQ;
volatile LONG g_dsSeen = 0, g_dsBleed = 0, g_dsFull = 0;
auto ds_capture(const uint8_t *d) -> void
{
    InterlockedIncrement(&g_dsSeen);
    DRaw r{};
    if (!d || !dd_read_seh(d, &r))
        return;
    if (r.ty == 10 || r.src == 19)
    {
        InterlockedIncrement(&g_dsBleed);
        return;
    }
    SRaw s;
    s.atk = r.atk;
    s.dmg = r.f[0];
    s.ty = r.ty;
    s.src = r.src;
    s.ms = wall_ms();
    AcquireSRWLockExclusive(&g_dsLock);
    if (g_dsQ.size() >= 32)
    {
        g_dsQ.erase(g_dsQ.begin());
        InterlockedIncrement(&g_dsFull);
    }
    g_dsQ.push_back(s);
    ReleaseSRWLockExclusive(&g_dsLock);
}
s2n_ds::Tracker g_dsLocal;
auto ds_local_note(uint32_t id) -> void
{
    int64_t now = wall_ms();
    AcquireSRWLockExclusive(&g_dsLock);
    g_dsLocal.note(id, now);
    ReleaseSRWLockExclusive(&g_dsLock);
}
auto ds_local_note_batch(const std::vector<uint32_t> &ids) -> void
{
    if (ids.empty())
        return;
    int64_t now = wall_ms();
    AcquireSRWLockExclusive(&g_dsLock);
    g_dsLocal.note_batch(ids.data(), ids.size(), now);
    ReleaseSRWLockExclusive(&g_dsLock);
}
auto ds_local_drop(const uint8_t *d) -> bool
{
    DRaw r{};
    if (!d || !dd_read_seh(d, &r))
        return false;
    int64_t now = wall_ms();
    AcquireSRWLockExclusive(&g_dsLock);
    bool hit = g_dsLocal.drop(r.atk, pl_id(), r.ty, r.src, now);
    ReleaseSRWLockExclusive(&g_dsLock);
    return hit;
}
volatile LONG g_dsDropped = 0;
volatile LONG g_lhCause = 0;
volatile LONG64 g_lhAt = 0;
auto lh_note(uintptr_t e, float dmg, uint8_t ty, uint8_t src) -> void
{
    if (e && dmg > 0 && dd_id_seh(e) == pl_id())
    {
        InterlockedExchange64(&g_lhAt, wall_ms());
        InterlockedExchange(&g_lhCause, 0x10000 | ty | (src << 8));
    }
}
auto lh_note_seh(uintptr_t e, const uint8_t *d) -> void
{
    __try
    {
        if (d)
            lh_note(e, *reinterpret_cast<const float *>(d), d[s2n::off::kDdType], d[s2n::off::kDdSrc]);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
    }
}
volatile LONG g_cpFlinch = 0;
volatile LONG g_cpBleedNote = 0;
struct CpLogEv
{
    uint64_t luid = 0;
    int uid = 0;
    float keep = 0.f;
    DRaw r{};
    int slot = 0;
};
std::vector<CpLogEv> g_cpLogQ;
auto cp_log_flush() -> void
{
    if (InterlockedExchange(&g_cpBleedNote, 0) != 0 && C.natlog)
        logl("npc.cpbleed act=suppressed");
    std::vector<CpLogEv> q;
    AcquireSRWLockExclusive(&g_cpLogLock);
    q.swap(g_cpLogQ);
    ReleaseSRWLockExclusive(&g_cpLogLock);
    static ULONGLONG cpLogAt = 0;
    static int cpLogN = 0, cpLogTotal = 0, cpLastUid = 0;
    static float cpLastKeep = 0.f;
    ULONGLONG ct = GetTickCount64();
    if (ct - cpLogAt > 10000)
    {
        if (C.natlog && cpLogTotal > 0)
        {
            char sb[220];
            snprintf(sb, sizeof sb, "npc.cpdmg10 hits=%d last_uid=%d last_pre_prot=%.2f", cpLogTotal, cpLastUid,
                     cpLastKeep);
            logl(sb);
        }
        LONG spTx = InterlockedExchange(&g_sp2Tx, 0);
        LONG spRats = InterlockedExchange(&g_sp2TxRats, 0);
        LONG spZero = InterlockedExchange(&g_sp2Zero, 0);
        if (C.natlog && (spTx > 0 || spZero > 0))
        {
            char sb[240];
            snprintf(sb, sizeof sb, "npc.swarm_tx10 events=%ld rats=%ld zeroed=%ld last_uid=%ld last_dmg=%.2f", spTx,
                     spRats, spZero, (long)g_sp2LastUid, (double)g_sp2LastDmgX100 / 100.0);
            logl(sb);
        }
        cpLogAt = ct;
        cpLogN = 0;
        cpLogTotal = 0;
    }
    if (q.empty())
        return;
    std::string diff = C.natlog ? x0::flag("difficulty").str() : std::string();
    for (const auto &ev : q)
    {
        ++cpLogTotal;
        cpLastUid = ev.uid;
        cpLastKeep = ev.keep;
        if (C.natlog && cpLogN++ < 64)
        {
            char cb[420];
            std::string bone = ev.r.bi ? w2u(FName(ev.r.bi, 0u).ToString()) : std::string("None");
            snprintf(cb, sizeof cb,
                     "npc.cpdmg uid=%d luid=%llu pre_prot=%.2f armor=%.2f ap=%.2f bleed=%.2f chance=%.2f type=%u "
                     "src=%u bone=%s diff=%s applied=0.01 q=%d",
                     ev.uid, (unsigned long long)ev.luid, ev.keep, ev.r.f[1], ev.r.f[2], ev.r.f[3], ev.r.f[4],
                     (unsigned)ev.r.ty, (unsigned)ev.r.src, lf_q(bone).c_str(),
                     diff.empty() ? "none" : lf_q(diff).c_str(), ev.slot);
            logl(cb);
        }
    }
}
auto cp_shrink_seh(uint8_t *d, float &keep, float &keepArmor, float &keepBleed, float &keepChance) -> bool
{
    bool note = false, ok = false;
    __try
    {
        float *f = reinterpret_cast<float *>(d);
        if (!(*f > 0.f))
            return false;
        keep = f[0];
        keepArmor = f[1];
        keepBleed = f[3];
        keepChance = f[4];
        f[0] = (std::min)(keep, 0.01f);
        f[1] = 0.0f;
        f[3] = 0.0f;
        f[4] = 0.0f;
        static LONG logged = 0;
        note = (keepArmor > 0.f || keepBleed > 0.f || keepChance > 0.f) && InterlockedExchange(&logged, 1) == 0;
        ok = true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
    if (note)
        InterlockedExchange(&g_cpBleedNote, 1);
    return ok;
}
auto cp_restore_seh(uint8_t *d, float keep, float keepArmor, float keepBleed, float keepChance) -> void
{
    __try
    {
        float *f = reinterpret_cast<float *>(d);
        f[0] = keep;
        f[1] = keepArmor;
        f[3] = keepBleed;
        f[4] = keepChance;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
    }
}
__declspec(noinline) auto dd_src_ty_seh(const uint8_t *d, uint8_t &src, uint8_t &ty) -> bool
{
    if (!d)
        return false;
    __try
    {
        ty = d[s2n::off::kDdType];
        src = d[s2n::off::kDdSrc];
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
void dd_detour(void *ent, void *dd, char p3)
{
    if (g_ddShuttingDown.load(std::memory_order_acquire))
    {
        reinterpret_cast<DmgFn>(g_ddTramp)(ent, dd, p3);
        return;
    }
    uintptr_t e = reinterpret_cast<uintptr_t>(ent);
    const bool killBypass = t_killBypass > 0 && e && e == t_killEnt;
    if (killBypass)
    {
        InterlockedIncrement(&g_killBypassHit);
        reinterpret_cast<DmgFn>(g_ddTramp)(ent, dd, p3);
        return;
    }
    if (e)
    {
        const uint32_t entId = dd_id_seh(e);
        const bool shieldBlk = s2m::hitshield::g_shield.blocks(entId);
        const bool isLocal = entId != 0u && entId == pl_id();
        bool stimmBlk = false;
        if (!shieldBlk && isLocal && dd && s2n_stimm::g_gate.expireMs_.load(std::memory_order_acquire) > 0)
        {
            uint8_t dsrc = 0, dty = 0;
            if (dd_src_ty_seh(reinterpret_cast<const uint8_t *>(dd), dsrc, dty))
                stimmBlk = s2n_stimm::g_gate.blocks_now(dsrc, dty);
        }
        const s2n_vis::DdGateAction act = s2n_vis::dd_detour_gate(false, shieldBlk, isLocal, stimmBlk);
        if (act == s2n_vis::DdGateAction::kBlockShield || act == s2n_vis::DdGateAction::kBlockStimm)
            return;
        if (g_dsOn && isLocal)
        {
            ds_capture(reinterpret_cast<const uint8_t *>(dd));
            if (ds_local_drop(reinterpret_cast<const uint8_t *>(dd)))
            {
                InterlockedIncrement(&g_dsDropped);
                return;
            }
        }
    }
    if (e)
    {
        FfRow frow;
        int32_t flive = 0;
        if (ff_find(e, frow, flive) && ff_capture(frow, flive, reinterpret_cast<const uint8_t *>(dd)))
            return;
    }
    if (e && C.natdmg)
    {
        uint32_t expId = s2n_nd::kInvalidId;
        const int mv = g_dd.match_target(e, GetTickCount64(), expId);
        if (mv >= 0 && dd_id_seh(e) == expId)
        {
            dd_capture(mv, reinterpret_cast<const uint8_t *>(dd));
            return;
        }
    }
    if (e && g_dd.match_puppet(e))
        InterlockedIncrement(&g_ddPupN);
    if (e && C.natlog)
    {
        uint32_t hitAtk = 0;
        if (dd_atk_seh(dd, hitAtk) && s2n_nd::host_id_usable(hitAtk) && hitAtk == pl_id())
            InterlockedIncrement(&g_ddHostOther);
    }
    if (e)
    {
        CpRow row;
        int cs = -1;
        if (cp_find_ent(e, row, &cs))
        {
            if (g_mdOn)
                md_capture(row.u, reinterpret_cast<const uint8_t *>(dd));
            InterlockedIncrement(&g_cpSeen);
            if (row.u)
            {
                AcquireSRWLockExclusive(&g_cpLogLock);
                g_cpUidAcc[row.u] += 1;
                ReleaseSRWLockExclusive(&g_cpLogLock);
            }
            if (g_cpOn == 2)
            {
                DRaw cr{};
                dd_read_seh(reinterpret_cast<const uint8_t *>(dd), &cr);
                float keep = 0.f, keepArmor = 0.f, keepBleed = 0.f, keepChance = 0.f;
                if (cp_shrink_seh(reinterpret_cast<uint8_t *>(dd), keep, keepArmor, keepBleed, keepChance))
                {
                    CpLogEv ev;
                    ev.luid = (uint64_t)row.id;
                    ev.uid = row.u;
                    ev.keep = keep;
                    ev.r = cr;
                    ev.slot = cs;
                    AcquireSRWLockExclusive(&g_cpLogLock);
                    if (g_cpLogQ.size() < 128)
                        g_cpLogQ.push_back(ev);
                    ReleaseSRWLockExclusive(&g_cpLogLock);
                    InterlockedIncrement(&g_cpFlinch);
                    reinterpret_cast<DmgFn>(g_ddTramp)(ent, dd, p3);
                    cp_restore_seh(reinterpret_cast<uint8_t *>(dd), keep, keepArmor, keepBleed, keepChance);
                    return;
                }
            }
            if (g_cpOn)
            {
                InterlockedIncrement(&g_cpDrop);
                return;
            }
        }
    }
    lh_note_seh(e, reinterpret_cast<const uint8_t *>(dd));
    reinterpret_cast<DmgFn>(g_ddTramp)(ent, dd, p3);
}
auto dd_bone_ok(std::string &b) -> void
{
    s2n_nd::sanitize_bone(b);
}
auto dd_apply_seh(uint8_t *actor, const DRaw *a, uint32_t atk) -> int
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        uint8_t *ent = *reinterpret_cast<uint8_t **>(actor + s2n::off::kObjData);
        if (!ent)
            return 0;
        const uint32_t entId = *reinterpret_cast<const uint32_t *>(ent + s2n::off::kObjEntId);
        if (s2n_vis::dd_apply_should_block(s2m::hitshield::g_shield.blocks(entId)))
            return 0;
        alignas(16) uint8_t bp[0x30] = {};
        std::memcpy(bp, a->f, s2n::off::kDdFloatsSize);
        *reinterpret_cast<uint32_t *>(bp + 0x14) = atk;
        bp[0x20] = a->ty;
        bp[0x21] = a->src;
        alignas(16) uint8_t nd[0xa0] = {};
        reinterpret_cast<DdBuildFn>(g_ddBuild)(nd, bp);
        *reinterpret_cast<uint32_t *>(nd + s2n::off::kDdBoneIdx) = a->bi;
        *reinterpret_cast<uint32_t *>(nd + s2n::off::kDdBoneNum) = a->bn;
        std::memcpy(nd + s2n::off::kDdVec, a->v, s2n::off::kDdVecSize);
        nd[s2n::off::kDdB7a] = a->b7a;
        nd[s2n::off::kDdB7b] = a->b7b;
        lh_note(reinterpret_cast<uintptr_t>(ent), a->f[0], a->ty, a->src);
        reinterpret_cast<DmgFn>(g_ddTramp)(ent, nd, 0);
        reinterpret_cast<DdDtorFn>(g_ddDtor)(nd);
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return -1;
    }
}
auto nd_los_blocked(UObject *me, uint32_t atkUid, double &hostDistM, int &losDiag) -> bool
{
    hostDistM = 0;
    losDiag = 0; // 0=near/off, 1=no_atk, 2=crouch_pass, 3=stand_pass, 4=blocked
    if (x0::fi("ndlos", 1) != 1 || !me || atkUid == 0 || atkUid >= 0x8000000u)
        return false;
    const x0::Snap &hs = x0::remote();
    if (!hs.ok || !hs.has_pos)
        return false;
    double mx = 0, my = 0, mz = 0;
    if (!loc_of(me, mx, my, mz))
        return false;
    double hdx = hs.x - mx, hdy = hs.y - my;
    double hdist = std::sqrt(hdx * hdx + hdy * hdy);
    hostDistM = hdist / 100.0;
    if (hdist < x0::fd("ndlosr", 12000.0))
        return false;
    auto it = K.E.find((int32_t)atkUid);
    if (it == K.E.end())
    {
        losDiag = 1;
        return false;
    }
    const Ent &ae = it->second;
    double ax = 0, ay = 0, az = 0;
    bool hasBody = ae.st == LIVE && ae.body.get() && loc_of(ae.body.get(), ax, ay, az);
    if (hasBody)
        az += 55.0;
    else
    {
        ax = ae.h.x;
        ay = ae.h.y;
        az = ae.h.zg + 145.0;
    }
    bool crouch = prop_bool(me, STR("bIsCrouched"), false);
    double chestZ = crouch ? mz : (mz + 20.0);
    double eyeZ = crouch ? (mz + 22.0) : (mz + 55.0);
    double dx = mx - ax, dy = my - ay;
    auto blocked_ray = [&](double targetZ) -> bool {
        double dz = targetZ - az;
        double len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (len < 150.0)
            return false;
        double pad = 60.0 / len;
        x0::Vec3 a{ax + dx * pad, ay + dy * pad, az + dz * pad};
        x0::Vec3 b{mx - dx * pad, my - dy * pad, targetZ - dz * pad};
        bool hit = false;
        x0::Vec3 imp{};
        if (!x0::trace_line(a, b, hit, imp))
            return false;
        return hit;
    };
    if (blocked_ray(chestZ) && blocked_ray(eyeZ))
    {
        losDiag = 4;
        return true;
    }
    losDiag = crouch ? 2 : 3;
    return false;
}
auto dmg_install(uint8_t *base) -> void
{
    static const uint8_t kD[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57,
                                 0x55, 0x53, 0x48, 0x81, 0xEC, 0x88, 0x02, 0x00, 0x00};
    static const uint8_t kB[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0xF3,
                                 0x0F, 0x10, 0x42, 0x10, 0x8B, 0x42, 0x14, 0x0F, 0xB7, 0x7A, 0x20};
    static const uint8_t kX[] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89,
                                 0xCE, 0x80, 0xB9, 0x80, 0x00, 0x00, 0x00, 0x00};
    bool ok = mem_eq_seh(base + 0x6c4e86e, kB, sizeof kB) && mem_eq_seh(base + 0x25fcefa, kX, sizeof kX);
    if (ok && bul_hook(base + 0xc4c814, kD, sizeof kD, (void *)&dd_detour, g_ddTramp, g_ddDet))
    {
        g_ddBuild = base + 0x6c4e86e;
        g_ddDtor = base + 0x25fcefa;
        g_ddState = "on";
        x0::hot::on_shutdown([] { g_ddShuttingDown.store(true, std::memory_order_release); });
    }
    else
    {
        g_ddState = ok ? "detour_failed" : "sig_mismatch";
        C.natdmg = 0;
    }
    logl(std::string("npc.dmg_install ok=") + (std::strcmp(g_ddState, "on") == 0 ? "1" : "0") + " state=" + g_ddState);
}
struct StEnt
{
    std::atomic<uintptr_t> ai{0};
    std::atomic<int32_t> st{0};
    std::atomic<uint64_t> t{0};
};
constexpr int kStN = 512;
StEnt g_stTab[kStN]{};
// Tick of the newest stance_set(): every entry's timestamp is at or below it, so once it is stale
// st_detour has nothing to force and skips the table scan.
std::atomic<uint64_t> g_stLast{0};
using OwnStFn = uint64_t (*)(void **);
uint64_t g_stTramp = 0;
PLH::x64Detour *g_stDet = nullptr;
const char *g_stState = "not_installed";
volatile LONG g_stForced = 0, g_stSame = 0;
LookReqFn g_lkFn = nullptr;
const char *g_lkState = "not_installed";
auto look_stop_raw(uint8_t *a, uint8_t *ai, uint8_t *lad) -> int
{
    __try
    {
        uint8_t *U = *reinterpret_cast<uint8_t **>(a + 0xac8);
        if (reinterpret_cast<uintptr_t>(U) < 0x10000)
            return -1;
        uint8_t *lk = nullptr;
        for (int o = 0x500; o <= 0x700; o += 8)
            if (*reinterpret_cast<uint8_t **>(U + o + 8) == lad && *reinterpret_cast<uint8_t **>(U + o) == ai)
            {
                lk = U + o;
                break;
            }
        if (!lk)
            return -2;
        if (lad[0xa8] == 0 || lad[0x40] == 3)
            return 0;
        alignas(16) uint8_t req[0x68] = {};
        req[0] = 3;
        std::memcpy(req + 0x18, lad + 0x158, 24);
        req[0x4c] = 1;
        g_lkFn(lk, req);
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -3;
    }
}
auto stance_set(UObject *ai, int st) -> void
{
    auto k = reinterpret_cast<uintptr_t>(ai);
    uint64_t now = GetTickCount64();
    int fr = -1;
    for (int i = 0; i < kStN; ++i)
    {
        uintptr_t cur = g_stTab[i].ai.load(std::memory_order_relaxed);
        if (cur == k)
        {
            g_stTab[i].st.store(st, std::memory_order_relaxed);
            g_stTab[i].t.store(now, std::memory_order_release);
            g_stLast.store(now, std::memory_order_release);
            return;
        }
        if (fr < 0 && (cur == 0 || now - g_stTab[i].t.load(std::memory_order_relaxed) > 2000))
            fr = i;
    }
    if (fr < 0)
        return;
    g_stTab[fr].ai.store(0, std::memory_order_release);
    g_stTab[fr].st.store(st, std::memory_order_relaxed);
    g_stTab[fr].t.store(now, std::memory_order_relaxed);
    g_stTab[fr].ai.store(k, std::memory_order_release);
    g_stLast.store(now, std::memory_order_release);
}
uint64_t st_detour(void **ctx)
{
    uint64_t r = reinterpret_cast<OwnStFn>(g_stTramp)(ctx);
    if (!C.natstance || !ctx)
        return r;
    uintptr_t k = reinterpret_cast<uintptr_t>(ctx[0]);
    if (!k || GetTickCount64() - g_stLast.load(std::memory_order_acquire) > 1000)
        return r;
    for (int i = 0; i < kStN; ++i)
        if (g_stTab[i].ai.load(std::memory_order_acquire) == k)
        {
            uint64_t ts = g_stTab[i].t.load(std::memory_order_acquire);
            int32_t st = g_stTab[i].st.load(std::memory_order_relaxed);
            if (GetTickCount64() - ts > 1000 || st < 1 || st > 12)
                return r;
            if ((r & 0xff) != (uint64_t)st)
                InterlockedIncrement(&g_stForced);
            else
                InterlockedIncrement(&g_stSame);
            return (r & ~0xffull) | (uint64_t)st;
        }
    return r;
}
auto stance_entries() -> int
{
    uint64_t now = GetTickCount64();
    int n = 0;
    for (int i = 0; i < kStN; ++i)
        n += (g_stTab[i].ai.load(std::memory_order_acquire) != 0 &&
              now - g_stTab[i].t.load(std::memory_order_relaxed) <= 1000);
    return n;
}
struct IvEnt
{
    std::atomic<uintptr_t> c{0};
    std::atomic<int32_t> st{0};
    std::atomic<uint64_t> t{0};
};
constexpr int kIvN = 512;
IvEnt g_ivTab[kIvN]{};
std::atomic<uint64_t> g_ivLast{0};
using InvMgrFn = void (*)(void *, float, uint8_t *);
uint64_t g_imTramp = 0;
PLH::x64Detour *g_imDet = nullptr;
const char *g_imState = "not_installed";
volatile LONG g_imHit = 0, g_imForced = 0, g_imWr = 0, g_imDead = 0, g_imExc = 0;
InvApplyFn g_iaFn = nullptr;
const char *g_iaState = "not_installed";
int g_clSnap = 0, g_clRe = 0, g_clExc = 0, g_clRx = 0, g_clMaxErr = 0;
auto cloak_apply_seh(uint8_t *ic, float v) -> int
{
    __try
    {
        *reinterpret_cast<float *>(ic + 0xa8) = v;
        g_iaFn(ic);
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
auto cloak_rd_seh(const uint8_t *ic, float &cur, float &tgt) -> bool
{
    __try
    {
        cur = *reinterpret_cast<const float *>(ic + 0xa8);
        tgt = *reinterpret_cast<const float *>(ic + 0xac);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}
auto inv_set(uintptr_t c, int st) -> void
{
    uint64_t now = GetTickCount64();
    int fr = -1;
    for (int i = 0; i < kIvN; ++i)
    {
        uintptr_t cur = g_ivTab[i].c.load(std::memory_order_relaxed);
        if (cur == c)
        {
            g_ivTab[i].st.store(st, std::memory_order_relaxed);
            g_ivTab[i].t.store(now, std::memory_order_release);
            g_ivLast.store(now, std::memory_order_release);
            return;
        }
        if (fr < 0 && (cur == 0 || now - g_ivTab[i].t.load(std::memory_order_relaxed) > 2000))
            fr = i;
    }
    if (fr < 0)
    {
        g_ivLast.store(now, std::memory_order_release);
        return;
    }
    g_ivTab[fr].c.store(0, std::memory_order_release);
    g_ivTab[fr].st.store(st, std::memory_order_relaxed);
    g_ivTab[fr].t.store(now, std::memory_order_relaxed);
    g_ivTab[fr].c.store(c, std::memory_order_release);
    g_ivLast.store(now, std::memory_order_release);
}
auto inv_find(uintptr_t c) -> int
{
    if (!c)
        return -1;
    uint64_t now = GetTickCount64();
    if (now - g_ivLast.load(std::memory_order_acquire) > 1000)
        return -1;
    for (int i = 0; i < kIvN; ++i)
        if (g_ivTab[i].c.load(std::memory_order_acquire) == c)
        {
            uint64_t ts = g_ivTab[i].t.load(std::memory_order_acquire);
            int32_t st = g_ivTab[i].st.load(std::memory_order_relaxed);
            return now - ts > 1000 || st < 0 || st > 1 ? -1 : (int)st;
        }
    return -1;
}
auto inv_entries() -> int
{
    uint64_t now = GetTickCount64();
    int n = 0;
    for (int i = 0; i < kIvN; ++i)
        n += (g_ivTab[i].c.load(std::memory_order_acquire) != 0 &&
              now - g_ivTab[i].t.load(std::memory_order_relaxed) <= 1000);
    return n;
}
auto im_comp_seh(const uint8_t *mgr) -> uintptr_t
{
    __try
    {
        return *reinterpret_cast<const uintptr_t *>(mgr + 0x28);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return 0;
    }
}
auto im_apply_seh(const uint8_t *mgr, uint8_t *comp, int st) -> int
{
    __try
    {
        const uint8_t *ad = *reinterpret_cast<uint8_t *const *>(mgr + 8);
        if (ad && ad[0x88] == 1)
            return 2;
        float t = s2nmab::inv_target(st);
        float *p = reinterpret_cast<float *>(comp + 0xac);
        if (*p == t)
            return 0;
        *p = t;
        return 1;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return -1;
    }
}
void im_detour(uint8_t *mgr, float dt, uint8_t *req)
{
    uintptr_t c = (C.natmab & 2) && mgr && GetTickCount64() - g_ivLast.load(std::memory_order_acquire) <= 1000
                      ? im_comp_seh(mgr)
                      : 0;
    int st = c ? inv_find(c) : -1;
    if (st < 0)
    {
        reinterpret_cast<InvMgrFn>(g_imTramp)(mgr, dt, req);
        return;
    }
    InterlockedIncrement(&g_imHit);
    uint8_t q[2] = {(uint8_t)st, 1};
    if (req && req[1] && req[0] != q[0])
        InterlockedIncrement(&g_imForced);
    reinterpret_cast<InvMgrFn>(g_imTramp)(mgr, dt, q);
    int r = im_apply_seh(mgr, reinterpret_cast<uint8_t *>(c), st);
    if (r == 1)
        InterlockedIncrement(&g_imWr);
    else if (r == 2)
        InterlockedIncrement(&g_imDead);
    else if (r < 0)
        InterlockedIncrement(&g_imExc);
}
using InvCntFn = uint32_t (*)(void *, void *);
uint64_t g_ivTramp = 0;
PLH::x64Detour *g_ivDet = nullptr;
const char *g_ivState = "not_installed";
volatile LONG g_ivCalls = 0, g_ivGuard = 0, g_ivGuardTot = 0;
volatile uintptr_t g_ivLastRet = 0;
auto inv_unsafe(void *a) -> bool
{
    if (!a)
        return false;
    __try
    {
        uintptr_t p = *reinterpret_cast<volatile uintptr_t *>(reinterpret_cast<uint8_t *>(a) + s2n::off::kObjData);
        if (!p)
            return true;
        (void)*reinterpret_cast<volatile uintptr_t *>(p + s2n::off::kObjEquip);
        return false;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return true;
    }
}
uint32_t iv_detour(void *actor, void *fstr)
{
    InterlockedIncrement(&g_ivCalls);
    if (C.invnull && inv_unsafe(actor))
    {
        InterlockedIncrement(&g_ivGuard);
        InterlockedIncrement(&g_ivGuardTot);
        g_ivLastRet = reinterpret_cast<uintptr_t>(_ReturnAddress()) - reinterpret_cast<uintptr_t>(base_module());
        return reinterpret_cast<InvCntFn>(g_ivTramp)(nullptr, fstr);
    }
    return reinterpret_cast<InvCntFn>(g_ivTramp)(actor, fstr);
}
auto inv_install(uint8_t *base) -> void
{
    static const uint8_t kIvA[] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x38, 0x48, 0x89, 0xD6, 0x48};
    static const uint8_t kIvB[] = {0x31, 0xFF, 0x48, 0x85, 0xC9, 0x74, 0x41, 0x48, 0x8B, 0x81, 0x50, 0x06, 0x00,
                                   0x00, 0x48, 0x8B, 0x88, 0x78, 0x06, 0x00, 0x00, 0x48, 0x85, 0xC9, 0x74, 0x2E};
    uint8_t *iv = base + 0x6b07ee0;
    if (mem_eq_seh(iv, kIvA, sizeof kIvA) && mem_eq_seh(iv + 0x18, kIvB, sizeof kIvB))
    {
        g_ivDet = new x0::hot::Detour((uint64_t)iv, (uint64_t)&iv_detour, &g_ivTramp);
        if (g_ivDet->hook())
            g_ivState = "on";
        else
        {
            delete g_ivDet;
            g_ivDet = nullptr;
            g_ivTramp = 0;
            g_ivState = "failed";
        }
    }
    else
        g_ivState = "sig_mismatch";
}
constexpr int kThN = 512;
struct ThEnt
{
    std::atomic<uintptr_t> k{0};
    std::atomic<uint8_t> want{1};
};
ThEnt g_thTab[kThN]{};
// Live entries in g_thTab, never below the true count, so th_detour skips the scan while nothing is marked.
std::atomic<int> g_thCount{0};
using ThrFn = void (*)(uint8_t *);
using U8Fn = uint8_t (*)(uint8_t *);
using HolFn = void (*)(uint8_t *);
uint64_t g_thTramp = 0, g_hoTramp = 0;
PLH::x64Detour *g_thDet = nullptr;
PLH::x64Detour *g_hoDet = nullptr;
U8Fn g_thSecond = nullptr;
const char *g_thState = "not_installed";
const char *g_hoState = "not_installed";
volatile LONG g_thKeep = 0, g_thNat = 0;
int g_hoSkip = 0, g_ssW = 0, g_ssClr = 0;
auto thr_mark(uint8_t *S, bool on, uint8_t want) -> void
{
    auto k = reinterpret_cast<uintptr_t>(S);
    if (!k)
        return; // zero is the empty-slot marker; it can never name a live entry
    int fr = -1;
    for (int i = 0; i < kThN; ++i)
    {
        uintptr_t cur = g_thTab[i].k.load(std::memory_order_relaxed);
        if (cur == k)
        {
            if (!on)
            {
                g_thTab[i].k.store(0, std::memory_order_release);
                g_thTab[i].want.store(0, std::memory_order_relaxed);
                g_thCount.fetch_sub(1, std::memory_order_release);
            }
            else
                g_thTab[i].want.store(want, std::memory_order_relaxed);
            return;
        }
        if (fr < 0 && cur == 0)
            fr = i;
    }
    if (on && fr >= 0)
    {
        g_thCount.fetch_add(1, std::memory_order_release);
        g_thTab[fr].want.store(want, std::memory_order_relaxed);
        g_thTab[fr].k.store(k, std::memory_order_release);
    }
}
auto thr_clear_all() -> void
{
    for (int i = 0; i < kThN; ++i)
    {
        g_thTab[i].k.store(0, std::memory_order_release);
        g_thTab[i].want.store(0, std::memory_order_relaxed);
    }
    g_thCount.store(0, std::memory_order_release);
}
auto thr_want(uint8_t *S, uint8_t &want) -> bool
{
    auto k = reinterpret_cast<uintptr_t>(S);
    for (int i = 0; i < kThN; ++i)
        if (g_thTab[i].k.load(std::memory_order_acquire) == k)
        {
            want = g_thTab[i].want.load(std::memory_order_relaxed);
            return true;
        }
    return false;
}
void th_detour(uint8_t *S)
{
    uint8_t want = 1;
    if (C.natthrsrc && S && g_thSecond && g_thCount.load(std::memory_order_acquire) > 0 && thr_want(S, want))
    {
        bool kept = false;
        __try
        {
            if (S[0x1ad] == 1 && S[0x1ac] == want)
            {
                S[0x1af] = 0;
                S[0x1ae] = g_thSecond(S);
                S[0x1af] = 1;
                kept = true;
            }
        }
        __except (NOLA_SEH_FILTER(__func__))
        {
            kept = false;
        }
        if (kept)
        {
            InterlockedIncrement(&g_thKeep);
            return;
        }
        InterlockedIncrement(&g_thNat);
    }
    reinterpret_cast<ThrFn>(g_thTramp)(S);
}
auto weak_get_seh(const uint8_t *w) -> UObject *
{
    auto *base = reinterpret_cast<uint8_t *>(base_module());
    __try
    {
        int idx = *reinterpret_cast<const int *>(w), ser = *reinterpret_cast<const int *>(w + 4);
        if (!ser || idx < 0 || idx >= *reinterpret_cast<int *>(base + 0xa0d49a4))
            return nullptr;
        uint8_t *ch = reinterpret_cast<uint8_t **>(*reinterpret_cast<uint8_t **>(base + 0xa0d4990))[idx >> 16];
        if (!ch)
            return nullptr;
        uint8_t *it = ch + (size_t)(idx & 0xffff) * 0x18;
        if (*reinterpret_cast<int *>(it + 0x10) != ser || (*reinterpret_cast<uint32_t *>(it + 8) & 0x10200000))
            return nullptr;
        return *reinterpret_cast<UObject **>(it);
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return nullptr;
    }
}
void ho_detour(uint8_t *ctx)
{
    if (C.nathol && ctx && g_gtid != 0 && GetCurrentThreadId() == g_gtid)
        if (UObject *ag = weak_get_seh(ctx + 0x50); ag && is_ours(ag))
        {
            ++g_hoSkip;
            return;
        }
    reinterpret_cast<HolFn>(g_hoTramp)(ctx);
}
constexpr int kCvN = 128;
struct CvEnt
{
    volatile uintptr_t key;
    volatile uint8_t scp;
    uint8_t pad[7];
};
CvEnt *g_cvT = nullptr;
volatile LONG *g_cvHits = nullptr;
const char *g_cvState = "not_installed";
auto cvt_key_off(uintptr_t k) -> void
{
    if (!k || !g_cvT)
        return;
    for (int i = 0; i < kCvN; ++i)
        if (g_cvT[i].key == k)
            g_cvT[i].key = 0;
}
auto cvt_clear_all() -> void
{
    if (!g_cvT)
        return;
    for (int i = 0; i < kCvN; ++i)
        g_cvT[i].key = 0;
}
auto cvt_mark(uintptr_t k, uint8_t scp) -> void
{
    if (!k || !g_cvT)
        return;
    int fr = -1;
    for (int i = 0; i < kCvN; ++i)
    {
        if (g_cvT[i].key == k)
        {
            g_cvT[i].scp = scp;
            return;
        }
        if (fr < 0 && g_cvT[i].key == 0)
            fr = i;
    }
    if (fr >= 0)
    {
        g_cvT[fr].scp = scp;
        g_cvT[fr].key = k;
    }
}
auto cov_scp(int act, int valid) -> uint8_t
{
    if (!valid)
        return 0;
    uint8_t k = (uint8_t)(act - 1);
    return k < 8 ? (uint8_t)((0x0001000100010100ull >> (k * 8)) & 1) : 1;
}
auto cv_install(uint8_t *base) -> void
{
    uint8_t *site = base + 0x2372df5;
    uint8_t *zero = base + 0x23712b8;
    uint8_t *store = base + 0x23712ba;
    uint8_t *cont = base + 0x2372e02;
    static const uint8_t kSite[] = {0x80, 0xB8, 0x31, 0x09, 0x00, 0x00, 0x00, 0x0F, 0x84, 0xB6,
                                    0xE4, 0xFF, 0xFF, 0x8A, 0x88, 0x30, 0x09, 0x00, 0x00};
    static const uint8_t kStore[] = {0x31, 0xC0, 0x48, 0x8B, 0x4B, 0x08, 0x88, 0x81, 0x11, 0x01, 0x00, 0x00};
    if (!mem_eq_seh(site, kSite, sizeof kSite) || !mem_eq_seh(zero, kStore, sizeof kStore))
    {
        g_cvState = "sig_mismatch";
        return;
    }
    uint8_t *st = ag_near_alloc(base, 0x1000);
    if (!st)
    {
        g_cvState = "no_near_mem";
        return;
    }
    auto *T = reinterpret_cast<CvEnt *>(st + 0x100);
    for (int i = 0; i < kCvN; ++i)
    {
        T[i].key = 0;
        T[i].scp = 0;
    }
    T[kCvN].key = ~uintptr_t(0);
    auto *hits = reinterpret_cast<volatile LONG *>(st + 0xF0);
    *hits = 0;
    AgEmit e{st};
    e.b({0x48, 0x8D, 0x0D});
    e.rel(reinterpret_cast<uint8_t *>(T));
    uint8_t *L = e.p;
    e.b({0x48, 0x83, 0x39, 0xFF});
    e.b({0x74});
    uint8_t *jMiss = e.j8();
    e.b({0x48, 0x3B, 0x01});
    e.b({0x74});
    uint8_t *jHit = e.j8();
    e.b({0x48, 0x83, 0xC1, 0x10});
    e.b({0xEB});
    *e.p = (uint8_t)(int8_t)(L - (e.p + 1));
    ++e.p;
    e.at(jHit);
    e.b({0xF0, 0xFF, 0x05});
    e.rel(reinterpret_cast<uint8_t *>(const_cast<LONG *>(hits)));
    e.b({0x8A, 0x41, 0x08});
    e.b({0xE9});
    e.rel(store);
    e.at(jMiss);
    e.b({0x80, 0xB8, 0x31, 0x09, 0x00, 0x00, 0x00});
    e.b({0x0F, 0x84});
    e.rel(zero);
    e.b({0xE9});
    e.rel(cont);
    FlushInstructionCache(GetCurrentProcess(), st, 0x1000);
    DWORD old = 0;
    // clang-format off
        if (!VirtualProtect(site, 13, PAGE_EXECUTE_READWRITE, &old)) { g_cvState = "vprotect_failed"; return; }
    // clang-format on
    uint8_t buf[13];
    std::memset(buf, 0x90, sizeof buf);
    buf[0] = 0xE9;
    int32_t r = (int32_t)(st - (site + 5));
    std::memcpy(buf + 1, &r, 4);
    std::vector<uint8_t> orig(site, site + 13);
    g_cvT = T;
    g_cvHits = hits;
    std::memcpy(site, buf, 13);
    VirtualProtect(site, 13, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 13);
    x0::hot::on_shutdown([site, orig] {
        DWORD o = 0;
        if (!VirtualProtect(site, orig.size(), PAGE_EXECUTE_READWRITE, &o))
            return;
        std::memcpy(site, orig.data(), orig.size());
        VirtualProtect(site, orig.size(), o, &o);
        FlushInstructionCache(GetCurrentProcess(), site, orig.size());
    });
    g_cvState = "on";
}
constexpr uintptr_t kCoverMachineOff = 0x720, kCoverEntityOff = 0x08, kCoverBackOff = 0x50;
auto cover_probe(UObject *a, uint8_t *S) -> CoverCb
{
    __try
    {
        uint8_t *cb = *reinterpret_cast<uint8_t **>(S + 0x58);
        if (reinterpret_cast<uintptr_t>(cb) < 0x10000)
            return CoverCb{};
        uintptr_t base = reinterpret_cast<uintptr_t>(base_module());
        uintptr_t vtRva = *reinterpret_cast<uintptr_t *>(cb) - base;
        if (vtRva != kCoverVtRva)
            return CoverCb{cb, vtRva, false};
        uint8_t *ent = *reinterpret_cast<uint8_t **>(cb + kCoverMachineOff + kCoverEntityOff);
        return CoverCb{cb, vtRva,
                       reinterpret_cast<uintptr_t>(ent) >= 0x10000 && weak_get_seh(ent + kCoverBackOff) == a};
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return CoverCb{};
    }
}
auto cover_cb(UObject *a, uint8_t *S) -> uint8_t *
{
    CoverCb p = kCoverVtRva ? cover_probe(a, S) : CoverCb{};
    if (p.cb && p.vtRva == kCoverVtRva && p.back)
        return p.cb;
    if (p.vtRva == kIdleNonCoverVtRva)
        return nullptr;
    ++g_covBad;
    return nullptr;
}
int g_covMode = 0, g_covModeFail = 0, g_covHold = 0;
auto wpn_install() -> void
{
    static bool tried = false;
    if (tried)
        return;
    tried = true;
    auto *base = reinterpret_cast<uint8_t *>(base_module());
    static const uint8_t kTh[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0x80, 0xB9, 0xAD,
                                  0x01, 0x00, 0x00, 0x00, 0x74, 0x07, 0xC6, 0x86, 0xAD, 0x01, 0x00,
                                  0x00, 0x00, 0x80, 0xBE, 0xAF, 0x01, 0x00, 0x00, 0x00, 0x74};
    static const uint8_t kThCall[] = {0x80, 0xBE, 0xAF, 0x01, 0x00, 0x00, 0x00};
    static const uint8_t kSec[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE,
                                   0x80, 0xB9, 0xAF, 0x01, 0x00, 0x00, 0x00, 0x74};
    uint8_t *th = base + 0x21c78c;
    if (mem_eq_seh(th, kTh, sizeof kTh) && mem_eq_seh(th + 0x40, kThCall, sizeof kThCall) &&
        mem_eq_seh(base + 0x49482e, kSec, sizeof kSec))
    {
        g_thSecond = reinterpret_cast<U8Fn>(base + 0x49482e);
        g_thDet = new x0::hot::Detour((uint64_t)th, (uint64_t)&th_detour, &g_thTramp);
        if (g_thDet->hook())
            g_thState = "on";
        else
        {
            delete g_thDet;
            g_thDet = nullptr;
            g_thTramp = 0;
            g_thState = "failed";
        }
    }
    else
        g_thState = "sig_mismatch";
    static const uint8_t kHo[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0x8B, 0x41, 0x54, 0x85,
                                  0xC0, 0x0F, 0x84, 0xE8, 0x00, 0x00, 0x00, 0x8B, 0x56, 0x50, 0x31, 0xC9,
                                  0x85, 0xD2, 0x78, 0x4D, 0x39, 0x15, 0x28, 0x44, 0x47, 0x09, 0x7E, 0x45,
                                  0x44, 0x0F, 0xB7, 0xC2, 0x48, 0x8B, 0x0D, 0x07, 0x44, 0x47, 0x09};
    uint8_t *ho = base + 0xc6055a;
    if (mem_eq_seh(ho, kHo, sizeof kHo))
    {
        g_hoDet = new x0::hot::Detour((uint64_t)ho, (uint64_t)&ho_detour, &g_hoTramp);
        if (g_hoDet->hook())
            g_hoState = "on";
        else
        {
            delete g_hoDet;
            g_hoDet = nullptr;
            g_hoTramp = 0;
            g_hoState = "failed";
        }
    }
    else
        g_hoState = "sig_mismatch";
    cv_install(base);
    logl(std::string("npc.wpn_hooks threat=") + g_thState + " holster=" + g_hoState + " cover_gate=" + g_cvState);
}
auto gen_install(uint8_t *base) -> void
{
    static const uint8_t kPick[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                                    0x48, 0x81, 0xEC, 0xB8, 0x01, 0x00, 0x00, 0x0F, 0x29, 0xBC, 0x24, 0xA0};
    static const uint8_t kRed[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48,
                                   0x81, 0xEC, 0xB8, 0x00, 0x00, 0x00, 0x48, 0x89, 0xD6};
    static const uint8_t kSid[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                                   0x48, 0x81, 0xEC, 0xD8, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x05, 0xC2, 0xE9};
    static const uint8_t kRes[] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xCE,
                                   0x85, 0xD2, 0x0F, 0x84, 0x88, 0x00, 0x00, 0x00};
    if (!mem_eq_seh(base + 0x854bbe, kPick, sizeof kPick) || !mem_eq_seh(base + 0x6898afe, kRed, sizeof kRed) ||
        !mem_eq_seh(base + 0x25db0e4, kSid, sizeof kSid) || !mem_eq_seh(base + 0x989d88, kRes, sizeof kRes))
    {
        g_genState = "sig_mismatch";
        return;
    }
    g_genSid = reinterpret_cast<GenSidFn>(base + 0x25db0e4);
    g_genResize = reinterpret_cast<GenResizeFn>(base + 0x989d88);
    g_genRedress = reinterpret_cast<GenRedressFn>(base + 0x6898afe);
    g_genTab = base + s2n::off::kGlobStrTab;
    g_genDet = new x0::hot::Detour((uint64_t)(base + 0x854bbe), (uint64_t)&gen_pick_detour, &g_genTramp);
    if (g_genDet->hook())
        g_genState = "on";
    else
    {
        delete g_genDet;
        g_genDet = nullptr;
        g_genTramp = 0;
        g_genState = "failed";
    }
}
auto mont_install() -> void
{
    static bool tried = false;
    if (tried)
        return;
    tried = true;
    auto *base = reinterpret_cast<uint8_t *>(base_module());
    static const uint8_t kMp[] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53,
                                  0x48, 0x81, 0xEC, 0xA8, 0x00, 0x00, 0x00, 0x44};
    static const uint8_t kMpCall[] = {0xE8, 0xD4, 0x09, 0x5D, 0x00};
    uint8_t *mp = base + 0x4d1476;
    if (mem_eq_seh(mp, kMp, sizeof kMp) && mem_eq_seh(mp + 0xe9, kMpCall, sizeof kMpCall))
    {
        g_mpDet = new x0::hot::Detour((uint64_t)mp, (uint64_t)&mp_detour, &g_mpTramp);
        if (g_mpDet->hook())
            g_mpState = "on";
        else
        {
            delete g_mpDet;
            g_mpDet = nullptr;
            g_mpTramp = 0;
            g_mpState = "failed";
        }
    }
    else
        g_mpState = "sig_mismatch";
    static const uint8_t kMa[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53,
                                  0x48, 0x81, 0xEC, 0xD8, 0x00, 0x00, 0x00, 0x89, 0xD5, 0x48, 0x89, 0xCB};
    uint8_t *ma = base + 0xf31c40;
    if (mem_eq_seh(ma, kMa, sizeof kMa))
    {
        g_maDet = new x0::hot::Detour((uint64_t)ma, (uint64_t)&ma_detour, &g_maTramp);
        if (g_maDet->hook())
            g_maState = "on";
        else
        {
            delete g_maDet;
            g_maDet = nullptr;
            g_maTramp = 0;
            g_maState = "failed";
        }
    }
    else
        g_maState = "sig_mismatch";
    static const uint8_t kSt[] = {0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x89, 0xCE, 0x48,
                                  0x8B, 0x05, 0x67, 0x0F, 0xCA, 0x09, 0x48, 0x31, 0xE0, 0x48, 0x89,
                                  0x44, 0x24, 0x28, 0x48, 0x8B, 0x09, 0x8B, 0x81, 0x1C, 0x04};
    uint8_t *sf = base + 0x1e8b48;
    if (mem_eq_seh(sf, kSt, sizeof kSt))
    {
        g_stDet = new x0::hot::Detour((uint64_t)sf, (uint64_t)&st_detour, &g_stTramp);
        if (g_stDet->hook())
            g_stState = "on";
        else
        {
            delete g_stDet;
            g_stDet = nullptr;
            g_stTramp = 0;
            g_stState = "failed";
        }
    }
    else
        g_stState = "sig_mismatch";
    static const uint8_t kLk[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48,
                                  0x81, 0xEC, 0xB8, 0x03, 0x00, 0x00, 0x48, 0x89, 0xD3, 0x49, 0x89, 0xCE};
    uint8_t *lk = base + 0x222e62;
    if (mem_eq_seh(lk, kLk, sizeof kLk))
    {
        g_lkFn = reinterpret_cast<LookReqFn>(lk);
        g_lkState = "on";
    }
    else
        g_lkState = "sig_mismatch";
    static const uint8_t kIm[] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x48, 0x0F, 0x29, 0x7C, 0x24, 0x30, 0x0F, 0x29,
                                  0x74, 0x24, 0x20, 0x48, 0x8B, 0x79, 0x28, 0x48, 0x85, 0xFF, 0x75, 0x11};
    uint8_t *im = base + 0x21df6a;
    if (mem_eq_seh(im, kIm, sizeof kIm))
    {
        g_imDet = new x0::hot::Detour((uint64_t)im, (uint64_t)&im_detour, &g_imTramp);
        if (g_imDet->hook())
            g_imState = "on";
        else
        {
            delete g_imDet;
            g_imDet = nullptr;
            g_imTramp = 0;
            g_imState = "failed";
        }
    }
    else
        g_imState = "sig_mismatch";
    static const uint8_t kIa[] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC,
                                  0x08, 0x01, 0x00, 0x00, 0x0F, 0x29, 0xBC, 0x24, 0xF0, 0x00, 0x00, 0x00};
    static const uint8_t kIaChk[] = {0x48, 0x83, 0xB9, 0x98, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t kIaCur[] = {0xF3, 0x0F, 0x10, 0x8E, 0xA8, 0x00, 0x00, 0x00};
    uint8_t *ia = base + 0xe939e2;
    if (mem_eq_seh(ia, kIa, sizeof kIa) && mem_eq_seh(ia + 0x35, kIaChk, sizeof kIaChk) &&
        mem_eq_seh(ia + 0x54, kIaCur, sizeof kIaCur))
    {
        g_iaFn = reinterpret_cast<InvApplyFn>(ia);
        g_iaState = "on";
    }
    else
        g_iaState = "sig_mismatch";
    bul_install(base);
    dmg_install(base);
    gen_install(base);
    inv_install(base);
    gs_install(base);
    wp_install(base);
    lu_install(base);
    tb_install(base);
    nw_install(base);
    sp2_install(base);
    logl(std::string("npc.hooks_install swarm=") + g_sp2State + " navw=" + g_nwState + " loco=" + g_luState +
         " traj=" + g_tbState + " gait=" + g_gsState + " wpn_local=" + g_wpState + " mont=" + g_mpState +
         " make_atk=" + g_maState + " stance=" + g_stState + " inv_guard=" + g_ivState + " gen_pick=" + g_genState +
         " look_req=" + g_lkState + " invis=" + g_imState + " cloak=" + g_iaState);
}
} // namespace s2nat_impl

using namespace s2nat_impl;

void s2n_nat_install()
{
    static bool b176 = false;
    if (!b176)
    {
        b176 = true;
        fo_install();
        mont_install();
        wpn_install();
        x0::hot::cb(Unreal::Hook::RegisterEngineTickPreCallback(
            [](Unreal::Hook::TCallbackIterationData<void> &, Unreal::UEngine *, float, bool) { tick_cb(); },
            {false, false, STR("NolaNative"), STR("b176tick")}));
        x0::hot::on_shutdown([] { hot_out(); });
        x0::hot::on_shutdown([] {
            g_natShuttingDown.store(true, std::memory_order_release);
            unroot_loaded();
        });
    }
}
