#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include "nola_seh.h"
#include <Windows.h>
#include "s2x_modsub.h"
#include "s2x.h"
#include "s2x_buildchk.h"
#include "s2x_hot_reg.h"
#include "s2n_peframe.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>
#include <Unreal/Hooks/Hooks.hpp>
#include <Unreal/NameTypes.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectArray.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <Unreal/UnrealFlags.hpp>
#include <Unreal/World.hpp>

#include "nola_utf.h"

namespace x0::modsub
{
namespace
{
using RC::Unreal::FBoolProperty;
using RC::Unreal::FName;
using RC::Unreal::FProperty;
using RC::Unreal::UClass;
using RC::Unreal::UFunction;
using RC::Unreal::UObject;
namespace UObjectGlobals = RC::Unreal::UObjectGlobals;
using RC::Unreal::UWorld;

struct UeTArrayU8
{
    uint8_t *Data = nullptr;
    int32_t Num = 0;
    int32_t Max = 0;
};
static_assert(sizeof(UeTArrayU8) == 16);

using LoadSaveDataFromBytesFn = void(__fastcall *)(void *sub, const UeTArrayU8 *bytes);

constexpr uintptr_t kLoadSaveDataFromBytesRva = 0x6c2220a;
constexpr uint8_t kLoadSaveDataFromBytesPro[18] = {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0x88,
                                                   0x01, 0x00, 0x00, 0x48, 0x89, 0xD3, 0x48, 0x89, 0xCF};
constexpr int32_t kExpectPropsSize = 0x58;
constexpr int32_t kExpectShouldSaveOff = 0x41;
constexpr uintptr_t kDataForSaveOff = 0x48;
constexpr int32_t kMaxRawSaveBytes = 10 * 1024 * 1024;

bool g_inited = false;
bool g_binChecked = false;
bool g_binOk = false;
bool g_layoutOk = false;
bool g_layoutFailed = false;
LoadSaveDataFromBytesFn g_loadBytesFn = nullptr;

std::atomic<UClass *> g_modSubClass{nullptr};
FBoolProperty *g_shouldSaveProp = nullptr;
UFunction *g_fnSaveReq = nullptr;
std::atomic<uint64_t> g_fnLoadKey{0};

RestoreVerify g_verify; // game thread only

std::atomic<bool> g_armed{false};
std::atomic<DWORD> g_armTid{0};
std::atomic<int> g_suppressedCount{0};
std::vector<std::string>
    g_armedDeny; // written only on GameThread before g_armed=true; read only on g_armTid while armed
thread_local bool g_tlsReentrant = false;

uint64_t name_key(const FName &n)
{
    return static_cast<uint64_t>(n.GetComparisonIndex().ToUnstableInt()) | (static_cast<uint64_t>(n.GetNumber()) << 32);
}

using nola::lf_q;
using nola::utf::w2u;

bool buildchk_ident_ok(const uint8_t *base)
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

bool seh_read_bool_prop(UObject *sub, FBoolProperty *prop, bool *outVal)
{
    __try
    {
        *outVal = prop->GetPropertyValueInContainer(sub);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

__declspec(noinline) bool seh_zero_arr_num(UeTArrayU8 *arr)
{
    __try
    {
        if (arr && arr->Num >= 0 && arr->Max >= arr->Num)
            arr->Num = 0;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool seh_reset_and_pe(UObject *sub, UFunction *fn, UeTArrayU8 *arr)
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        if (arr->Num >= 0 && arr->Max >= arr->Num)
            arr->Num = 0;
        sub->ProcessEvent(fn, nullptr);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return false;
    }
}

bool seh_read_arr_hdr(const UeTArrayU8 *arr, const uint8_t **outPtr, int32_t *outNum, int32_t *outMax)
{
    __try
    {
        *outPtr = arr->Data;
        *outNum = arr->Num;
        *outMax = arr->Max;
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool seh_memcpy(void *dst, const void *src, size_t n)
{
    __try
    {
        std::memcpy(dst, src, n);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

bool seh_call_load_bytes(LoadSaveDataFromBytesFn fn, UObject *sub, const UeTArrayU8 *view)
{
    uintptr_t pf0 = s2n_pf::save();
    __try
    {
        fn(sub, view);
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        s2n_pf::fix(pf0);
        return false;
    }
}

bool check_binary()
{
    if (g_binChecked)
        return g_binOk;
    g_binChecked = true;
    auto *base = reinterpret_cast<const uint8_t *>(GetModuleHandleW(nullptr));
    if (!base)
    {
        x0::log(x0::LogLevel::Error, "modsub.disabled why=no_base");
        return false;
    }
    if (!buildchk_ident_ok(base))
    {
        x0::log(x0::LogLevel::Error, "modsub.disabled why=buildchk_mismatch");
        return false;
    }
    if (!eq_seh(base + kLoadSaveDataFromBytesRva, kLoadSaveDataFromBytesPro, sizeof kLoadSaveDataFromBytesPro))
    {
        x0::log(x0::LogLevel::Error, "modsub.disabled why=prologue_mismatch");
        return false;
    }
    g_loadBytesFn = reinterpret_cast<LoadSaveDataFromBytesFn>(const_cast<uint8_t *>(base + kLoadSaveDataFromBytesRva));
    g_binOk = true;
    return true;
}

UClass *find_modsub_class()
{
    UClass *cls =
        UObjectGlobals::StaticFindObject<UClass *>(nullptr, nullptr, STR("/Script/Stalker2.ModWorldSubsystem"));
    if (!cls)
        cls = UObjectGlobals::StaticFindObject<UClass *>(nullptr, nullptr,
                                                         STR("/Script/BlueprintableSubsystems.ModWorldSubsystem"));
    if (!cls)
        cls = static_cast<UClass *>(UObjectGlobals::FindObject(STR("Class"), STR("ModWorldSubsystem")));
    return cls;
}

bool resolve_layout()
{
    if (g_layoutOk)
        return true;
    if (g_layoutFailed)
        return false;
    UClass *cls = find_modsub_class();
    if (!cls)
        return false;

    int32_t propsSize = cls->GetPropertiesSize();
    FProperty *pSave = cls->GetPropertyByNameInChain(STR("bShouldSaveData"));
    FBoolProperty *bp = nullptr;
    int32_t saveOff = -1;
    if (pSave && pSave->GetClass().GetFName().ToString() == STR("BoolProperty"))
    {
        bp = static_cast<FBoolProperty *>(pSave);
        saveOff = bp->GetOffset_Internal() + bp->GetByteOffset();
    }
    UFunction *fnReq = cls->GetFunctionByNameInChain(STR("OnSaveDataRequested"));
    UFunction *fnLoad = cls->GetFunctionByNameInChain(STR("OnSaveDataLoaded"));

    if (propsSize != kExpectPropsSize || !bp || saveOff != kExpectShouldSaveOff || !fnReq || !fnLoad)
    {
        g_layoutFailed = true;
        x0::logf(x0::LogLevel::Error,
                 "modsub.disabled why=layout_mismatch props_size=%d save_off=%d fn_req=%d fn_load=%d", propsSize,
                 saveOff, fnReq ? 1 : 0, fnLoad ? 1 : 0);
        return false;
    }

    g_shouldSaveProp = bp;
    g_fnSaveReq = fnReq;
    g_fnLoadKey.store(name_key(fnLoad->GetNamePrivate()), std::memory_order_relaxed);
    g_modSubClass.store(cls, std::memory_order_release);
    g_layoutOk = true;
    return true;
}

struct LiveSub
{
    UObject *obj = nullptr;
    std::string class_path;
};

struct CachedSub
{
    x0::Ref ref;
    std::string class_path;
};

UObject *g_cacheWorld = nullptr;
int32_t g_cacheWorldIdx = -1;
int32_t g_cacheWorldSerial = 0;
uint64_t g_cacheWorldEpoch = 0;
bool g_cacheValid = false;
std::vector<CachedSub> g_cacheSubs;

std::vector<std::string> effective_deny_tokens()
{
    std::string meta;
    (void)x0::data("mod_meta.tsv", meta);
    return resolve_world_deny_tokens(x0::fs("vaultmodsub_deny", kDefaultVaultModSubDeny), meta);
}

bool refresh_cache_subs(UClass *baseCls, const x0::Ref &worldRef, UWorld *curWorld)
{
    const uint64_t wEpoch = x0::local_world_epoch();
    if (g_cacheValid && g_cacheWorld == curWorld && g_cacheWorldIdx == worldRef.idx &&
        g_cacheWorldSerial == worldRef.serial && g_cacheWorldEpoch == wEpoch)
    {
        bool allOk = true;
        for (const auto &cs : g_cacheSubs)
        {
            UObject *o = cs.ref.get();
            if (!o || o->HasAnyFlags(RC::Unreal::RF_ClassDefaultObject) ||
                o->GetOuterPrivate() != static_cast<UObject *>(curWorld) || !o->IsA(baseCls))
            {
                allOk = false;
                break;
            }
        }
        if (allOk)
            return true;
    }

    g_cacheSubs.clear();
    std::vector<UObject *> objs;
    UObjectGlobals::FindAllOf(baseCls->GetNamePrivate(), objs);
    for (UObject *o : objs)
    {
        if (!o)
            continue;
        x0::Ref r = x0::Ref::of(o);
        if (!r.valid())
            continue;
        if (o->HasAnyFlags(RC::Unreal::RF_ClassDefaultObject))
            continue;
        if (o->GetOuterPrivate() != static_cast<UObject *>(curWorld))
            continue;
        std::string objName = w2u(o->GetNamePrivate().ToString());
        if (objName.rfind("Default__", 0) == 0)
            continue;
        if (!o->IsA(baseCls))
            continue;

        UClass *cls = o->GetClassPrivate();
        if (!cls)
            continue;
        std::string clsPath = w2u(cls->GetPathName());
        if (!class_path_valid(clsPath))
            continue;
        g_cacheSubs.push_back({r, std::move(clsPath)});
    }
    std::sort(g_cacheSubs.begin(), g_cacheSubs.end(),
              [](const CachedSub &a, const CachedSub &b) { return a.class_path < b.class_path; });
    g_cacheWorld = curWorld;
    g_cacheWorldIdx = worldRef.idx;
    g_cacheWorldSerial = worldRef.serial;
    g_cacheWorldEpoch = wEpoch;
    g_cacheValid = true;
    return false;
}

std::vector<LiveSub> collect_live_subsystems(const std::vector<std::string> &denyTokens, int &deniedCount)
{
    deniedCount = 0;
    std::vector<LiveSub> out;
    UClass *baseCls = g_modSubClass.load(std::memory_order_acquire);
    if (!baseCls || !g_shouldSaveProp)
        return out;

    const x0::Ref worldRef = x0::world();
    auto *curWorld = static_cast<UWorld *>(worldRef.get());
    if (!curWorld)
    {
        g_cacheValid = false;
        g_cacheSubs.clear();
        g_cacheWorld = nullptr;
        return out;
    }

    (void)refresh_cache_subs(baseCls, worldRef, curWorld);
    for (const auto &cs : g_cacheSubs)
    {
        UObject *o = cs.ref.get();
        if (!o)
            continue;
        bool shouldSave = false;
        if (!seh_read_bool_prop(o, g_shouldSaveProp, &shouldSave) || !shouldSave)
            continue;
        if (is_denied(cs.class_path, denyTokens))
        {
            ++deniedCount;
            continue;
        }
        out.push_back({o, cs.class_path});
    }
    return out;
}

void on_process_event_pre(RC::Unreal::Hook::TCallbackIterationData<void> &iter, UObject *ctx, UFunction *fn)
{
    if (!g_armed.load(std::memory_order_acquire))
        return;
    if (g_tlsReentrant || GetCurrentThreadId() != g_armTid.load(std::memory_order_relaxed))
        return;
    if (!ctx || !fn)
        return;
    const uint64_t wantKey = g_fnLoadKey.load(std::memory_order_relaxed);
    if (wantKey == 0 || name_key(fn->GetNamePrivate()) != wantKey)
        return;
    UClass *baseCls = g_modSubClass.load(std::memory_order_acquire);
    if (!baseCls || ctx->HasAnyFlags(RC::Unreal::RF_ClassDefaultObject) || !ctx->IsA(baseCls))
        return;

    UClass *cls = ctx->GetClassPrivate();
    std::string clsPath = cls ? w2u(cls->GetPathName()) : std::string();
    if (!clsPath.empty() && is_denied(clsPath, g_armedDeny))
        return;

    iter.PreventOriginalFunctionCall();
    auto *arr = reinterpret_cast<UeTArrayU8 *>(reinterpret_cast<uint8_t *>(ctx) + kDataForSaveOff);
    (void)seh_zero_arr_num(arr);
    g_suppressedCount.fetch_add(1, std::memory_order_relaxed);
    x0::logf("modsub.suppress act=prevent class=%s", lf_q(clsPath).c_str());
}
} // namespace

void init()
{
    if (g_inited)
        return;
    g_inited = true;
    x0::hot::on_shutdown([] {
        disarm_client_load_guard();
        g_verify.reset();
        g_cacheValid = false;
        g_cacheSubs.clear();
        g_cacheWorld = nullptr;
    });
    if (!check_binary())
        return;
    try
    {
        x0::hot::cb(RC::Unreal::Hook::RegisterProcessEventPreCallback(
            [](RC::Unreal::Hook::TCallbackIterationData<void> &iter, RC::Unreal::UObject *ctx,
               RC::Unreal::UFunction *fn, void *) { on_process_event_pre(iter, ctx, fn); },
            RC::Unreal::Hook::FCallbackOptions{false, false, STR("NolaNative"), STR("modsub")}));
        x0::log("modsub.init ok=1 rva=0x6c2220a");
    }
    catch (...)
    {
        g_binOk = false;
        x0::log(x0::LogLevel::Error, "modsub.disabled why=hook_register_exception");
    }
}

void arm_client_load_guard()
{
    if (!x0::on_game_thread())
        return;
    if (!g_inited)
        init();
    if (!g_binOk || !resolve_layout())
    {
        g_armed.store(false, std::memory_order_release);
        return;
    }
    // A new host load makes whatever the last restore tracked irrelevant.
    g_verify.reset();
    g_armedDeny = effective_deny_tokens();
    g_armTid.store(GetCurrentThreadId(), std::memory_order_relaxed);
    g_suppressedCount.store(0, std::memory_order_relaxed);
    g_armed.store(true, std::memory_order_release);
    x0::logf("modsub.guard act=arm deny_n=%zu", g_armedDeny.size());
}

void disarm_client_load_guard()
{
    const bool was = g_armed.exchange(false, std::memory_order_acq_rel);
    if (was)
        x0::logf("modsub.guard act=disarm suppressed=%d", g_suppressedCount.load(std::memory_order_relaxed));
}

namespace
{
bool capture_live(std::vector<Entry> &out, bool quiet)
{
    out.clear();
    if (!x0::on_game_thread())
        return false;
    if (!g_inited)
        init();
    if (!g_binOk || !resolve_layout())
        return false;

    const auto denyTokens = effective_deny_tokens();
    int deniedCount = 0;
    const auto live = collect_live_subsystems(denyTokens, deniedCount);
    int emptyCount = 0, failCount = 0;

    for (const auto &s : live)
    {
        UFunction *fnReq = s.obj->GetFunctionByNameInChain(STR("OnSaveDataRequested"));
        if (!fnReq)
            fnReq = g_fnSaveReq;
        if (!fnReq)
        {
            ++failCount;
            continue;
        }

        auto *arr = reinterpret_cast<UeTArrayU8 *>(reinterpret_cast<uint8_t *>(s.obj) + kDataForSaveOff);
        if (!seh_reset_and_pe(s.obj, fnReq, arr))
        {
            ++failCount;
            x0::logf(x0::LogLevel::Warn, "modsub.capture_err why=pe_fault class=%s", lf_q(s.class_path).c_str());
            continue;
        }
        const uint8_t *ptr = nullptr;
        int32_t num = 0, maxCap = 0;
        if (!seh_read_arr_hdr(arr, &ptr, &num, &maxCap))
        {
            ++failCount;
            x0::logf(x0::LogLevel::Warn, "modsub.capture_err why=arr_fault class=%s", lf_q(s.class_path).c_str());
            continue;
        }
        if (num == 0)
        {
            ++emptyCount;
            continue;
        }
        if (!ptr || num < 0 || num > maxCap || num > kMaxRawSaveBytes)
        {
            ++failCount;
            x0::logf(x0::LogLevel::Warn, "modsub.capture_err why=bad_array class=%s num=%d max=%d",
                     lf_q(s.class_path).c_str(), num, maxCap);
            continue;
        }
        std::vector<uint8_t> raw(static_cast<size_t>(num));
        if (!seh_memcpy(raw.data(), ptr, raw.size()))
        {
            ++failCount;
            x0::logf(x0::LogLevel::Warn, "modsub.capture_err why=copy_fault class=%s bytes=%d",
                     lf_q(s.class_path).c_str(), num);
            continue;
        }
        std::string b64 = b64url_encode(raw.data(), raw.size());
        if (b64.empty())
        {
            ++emptyCount;
            continue;
        }
        if (!quiet)
            x0::logf(x0::LogLevel::Debug, "modsub.entry cls=%s raw_b=%d b64_b=%zu", lf_q(s.class_path).c_str(), num,
                     b64.size());
        out.push_back(Entry{s.class_path, "bin", std::move(b64)});
    }

    if (!quiet && (!out.empty() || failCount > 0 || emptyCount > 0))
    {
        x0::logf(failCount > 0 ? x0::LogLevel::Warn : x0::LogLevel::Info,
                 "modsub.capture ok=%d live=%zu captured=%zu empty=%d denied=%d fail=%d", failCount == 0 ? 1 : 0,
                 live.size(), out.size(), emptyCount, deniedCount, failCount);
    }
    return true;
}

struct LoadStats
{
    bool ran = false; // at least one valid entry to load
    size_t live = 0;
    int matched = 0, restored = 0, skippedMissing = 0, denied = 0, fail = 0;
};

// Runs each entry through the engine's own per-subsystem loader (LoadSaveDataFromBytes: the routine the world load
// calls with the stored blob) on the live subsystem of that class. `attempted` receives the entries it was run for.
LoadStats load_entries(const std::vector<Entry> &saved, std::vector<Entry> &attempted)
{
    LoadStats st;
    std::unordered_map<std::string, const Entry *> byClass;
    byClass.reserve(saved.size());
    for (const auto &e : saved)
    {
        if (e.fmt == "bin" && class_path_valid(e.class_path) && !e.b64_data.empty())
            byClass[e.class_path] = &e;
    }
    if (byClass.empty())
        return st;
    st.ran = true;

    const auto denyTokens = effective_deny_tokens();
    int deniedCount = 0;
    const auto live = collect_live_subsystems(denyTokens, deniedCount);
    st.live = live.size();
    st.denied = deniedCount;

    struct ReentrantGuard
    {
        bool prev;
        ReentrantGuard() : prev(g_tlsReentrant)
        {
            g_tlsReentrant = true;
        }
        ~ReentrantGuard()
        {
            g_tlsReentrant = prev;
        }
    };

    for (const auto &s : live)
    {
        auto it = byClass.find(s.class_path);
        if (it == byClass.end())
        {
            ++st.skippedMissing;
            continue;
        }
        ++st.matched;
        std::vector<uint8_t> raw;
        if (!b64url_decode(it->second->b64_data, raw) || raw.empty() ||
            raw.size() > static_cast<size_t>(kMaxRawSaveBytes))
        {
            ++st.fail;
            x0::logf(x0::LogLevel::Warn, "modsub.restore_err why=bad_b64 class=%s", lf_q(s.class_path).c_str());
            continue;
        }
        attempted.push_back(*it->second);
        UeTArrayU8 view{raw.data(), static_cast<int32_t>(raw.size()), static_cast<int32_t>(raw.size())};
        bool ok = false;
        {
            ReentrantGuard rg;
            ok = seh_call_load_bytes(g_loadBytesFn, s.obj, &view);
        }
        if (ok)
            ++st.restored;
        else
        {
            ++st.fail;
            x0::logf(x0::LogLevel::Warn, "modsub.restore_err why=load_fault class=%s bytes=%zu",
                     lf_q(s.class_path).c_str(), raw.size());
        }
    }
    return st;
}
} // namespace

bool capture_all(std::vector<Entry> &out)
{
    if (!capture_live(out, false))
        return false;
    g_verify.overlay(out);
    return true;
}

void restore_all(const std::vector<Entry> &saved)
{
    disarm_client_load_guard();
    if (!x0::on_game_thread())
        return;
    if (saved.empty())
        return;
    if (!g_inited)
        init();
    if (!g_binOk || !g_loadBytesFn || !resolve_layout())
        return;

    g_verify.reset();
    std::vector<Entry> attempted;
    const LoadStats st = load_entries(saved, attempted);
    if (!st.ran)
        return;
    x0::logf(st.fail > 0 ? x0::LogLevel::Warn : x0::LogLevel::Info,
             "modsub.restore ok=%d live=%zu matched=%d restored=%d skipped_missing=%d denied=%d fail=%d",
             st.fail == 0 ? 1 : 0, st.live, st.matched, st.restored, st.skippedMissing, st.denied, st.fail);
    for (const auto &e : attempted)
    {
        const BlobId id = entry_blob_id(e);
        x0::logf("modsub.restore class=%s want_b=%zu want_h=%016llx", lf_q(e.class_path).c_str(), id.bytes,
                 static_cast<unsigned long long>(id.hash));
    }
    g_verify.begin(attempted, x0::now());
}

bool verify_active()
{
    return g_verify.active();
}

RestoreVerify::Act verify_tick(bool ready)
{
    using Act = RestoreVerify::Act;
    if (!g_verify.active() || !x0::on_game_thread())
        return Act::none;
    const double now = x0::now();
    if (!g_verify.sample_due(now))
        return Act::none;
    std::vector<Entry> live;
    (void)capture_live(live, true);
    const int attempt = g_verify.attempt();
    const Act act = g_verify.step(now, live, ready);
    if (act == Act::none)
        return act;
    if (act == Act::giveup)
    {
        x0::log(x0::LogLevel::Warn, "modsub.verify act=giveup");
        return act;
    }
    for (const auto &l : g_verify.lines())
    {
        x0::logf(l.ok ? x0::LogLevel::Info : x0::LogLevel::Warn,
                 "modsub.verify class=%s want_b=%zu got_b=%zu ok=%d attempt=%d want_h=%016llx got_h=%016llx",
                 lf_q(l.class_path).c_str(), l.want.bytes, l.got.bytes, l.ok ? 1 : 0, attempt,
                 static_cast<unsigned long long>(l.want.hash), static_cast<unsigned long long>(l.got.hash));
    }
    if (act == Act::retry)
    {
        std::vector<Entry> attempted;
        const LoadStats st = load_entries(g_verify.retry_entries(), attempted);
        x0::logf(st.fail > 0 ? x0::LogLevel::Warn : x0::LogLevel::Info,
                 "modsub.restore act=retry matched=%d restored=%d fail=%d", st.matched, st.restored, st.fail);
    }
    else if (act == Act::warn)
        x0::log(x0::LogLevel::Warn, "modsub.verify act=warn");
    return act;
}

void dispatch_mod_event(int sender_pid, std::string_view mod_id, std::string_view key, std::string_view payload)
{
    if (!x0::on_game_thread())
    {
        x0::post([sender_pid, m = std::string(mod_id), k = std::string(key), p = std::string(payload)] {
            dispatch_mod_event(sender_pid, m, k, p);
        });
        return;
    }

    UClass *baseCls = g_modSubClass.load(std::memory_order_acquire);
    if (!baseCls)
    {
        baseCls = find_modsub_class();
        if (baseCls)
            g_modSubClass.store(baseCls, std::memory_order_release);
    }
    if (!baseCls)
        return;

    const x0::Ref worldRef = x0::world();
    auto *curWorld = static_cast<UWorld *>(worldRef.get());
    if (!curWorld)
    {
        g_cacheValid = false;
        g_cacheSubs.clear();
        g_cacheWorld = nullptr;
        return;
    }

    (void)refresh_cache_subs(baseCls, worldRef, curWorld);
    if (g_cacheSubs.empty())
        return;

    const std::wstring wMod = nola::utf::u2w(mod_id);
    const std::wstring wKey = nola::utf::u2w(key);
    const std::wstring wPay = nola::utf::u2w(payload);
    for (const auto &cs : g_cacheSubs)
    {
        UObject *o = cs.ref.get();
        if (!o || o->GetFunctionByNameInChain(STR("OnNolaModEvent")) == nullptr)
            continue;
        x0::Call(cs.ref, L"OnNolaModEvent")
            .i(L"SenderPid", sender_pid)
            .s(L"ModId", wMod)
            .s(L"Key", wKey)
            .s(L"Payload", wPay)
            .run();
    }
}
} // namespace x0::modsub
