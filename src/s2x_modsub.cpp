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
#include "s2x_modbus.h"
#include "s2x_modsub_profile.h"
#include "s2m_csave_logic.h"
#include "s2n_peframe.h"
#include "s2n_save_api.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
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
std::atomic<uint64_t> g_fnReqKey{0};

RestoreVerify g_verify; // game thread only
// After the guard disarms on a client: every load/save request that reaches a player class is traced for a few
// minutes, and the restored blobs are compared with the live ones for a few more (all game thread only).
TraceGate g_trace;
LeakWatch g_watch;
std::vector<std::string> g_traceDeny; // world classes: not traced
// While non-zero the process-event hooks look at load/save requests (trace lines, game-load tracking). It is set
// to the end of the longer of the two windows and zeroed by tick() once that time has passed, so the hooks cost
// nothing for the rest of the session.
std::atomic<double> g_traceUntil{0.0};
std::atomic<uint64_t> g_metaGeneration{0}; // bumped when mod data may have changed (a new host load)
constexpr double kProfileMetaRecheckS = 120.0;
// Which live blobs the game's own load event produced (see GameLoadTrack); touched from the hooks and the vault.
std::mutex g_gameLoadMu;
GameLoadTrack g_gameLoad;
constexpr double kHostHashEveryS = 15.0;
constexpr int kHostHashRepublishEvery = 4;
double g_hostHashAt = 0;
int g_hostHashTicks = 0;

std::atomic<bool> g_armed{false};
std::atomic<DWORD> g_armTid{0};
std::atomic<int> g_suppressedCount{0};
std::vector<std::string>
    g_armedDeny; // written only on GameThread before g_armed=true; read only on g_armTid while armed
thread_local bool g_tlsReentrant = false; // inside NOLA's own LoadSaveDataFromBytes
thread_local int g_tlsNolaReq = 0;        // inside NOLA's own OnSaveDataRequested

uint64_t name_key(const FName &n)
{
    return static_cast<uint64_t>(n.GetComparisonIndex().ToUnstableInt()) | (static_cast<uint64_t>(n.GetNumber()) << 32);
}

using nola::lf_q;
using nola::utf::w2u;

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
    if (!bchk::ident_ok(base))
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
    g_fnReqKey.store(name_key(fnReq->GetNamePrivate()), std::memory_order_relaxed);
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

// A load event the game itself sent to a player class: remember it and the hash of the bytes it was handed.
void note_game_load(UObject *ctx)
{
    UClass *cls = ctx->GetClassPrivate();
    const std::string clsPath = cls ? w2u(cls->GetPathName()) : std::string();
    if (clsPath.empty() || is_denied(clsPath, g_traceDeny))
        return;
    uint64_t loaded = 0;
    const auto *arr = reinterpret_cast<const UeTArrayU8 *>(reinterpret_cast<const uint8_t *>(ctx) + kDataForSaveOff);
    const uint8_t *ptr = nullptr;
    int32_t num = 0, maxCap = 0;
    if (seh_read_arr_hdr(arr, &ptr, &num, &maxCap) && ptr && num > 0 && num <= maxCap && num <= kMaxRawSaveBytes)
    {
        std::vector<uint8_t> raw(static_cast<size_t>(num));
        if (seh_memcpy(raw.data(), ptr, raw.size()))
            loaded = blob_hash(raw.data(), raw.size());
    }
    std::lock_guard<std::mutex> lk(g_gameLoadMu);
    g_gameLoad.on_game_load(clsPath, loaded, x0::now());
}

const char *trace_source()
{
    return g_tlsReentrant ? "restore" : g_tlsNolaReq > 0 ? "capture" : "game";
}

// One load/save request that reached a player class (game thread, trace window open).
void trace_request(UObject *ctx, bool isLoad)
{
    UClass *cls = ctx->GetClassPrivate();
    const std::string clsPath = cls ? w2u(cls->GetPathName()) : std::string();
    if (clsPath.empty() || is_denied(clsPath, g_traceDeny))
        return;
    const double now = x0::now();
    const char *ev = isLoad ? "loaded" : "requested";
    const auto v = g_trace.allow(now, std::string(ev) + "|" + clsPath);
    if (!v.emit)
        return;
    x0::logf("modsub.trace ev=%s cls=%s by=%s armed=%d verify=%d t=%.1f skipped=%u", ev, lf_q(clsPath).c_str(),
             trace_source(), g_armed.load(std::memory_order_relaxed) ? 1 : 0, g_verify.active() ? 1 : 0,
             g_trace.age(now), v.skipped);
}

// The blob a class holds after a request, logged when it differs from the previous one seen.
void trace_blob(const std::string &clsPath, const BlobId &id, const char *by)
{
    if (!g_trace.blob_changed(clsPath, id))
        return;
    const double now = x0::now();
    const auto v = g_trace.allow(now, "data|" + clsPath);
    if (!v.emit)
        return;
    x0::logf("modsub.trace ev=data cls=%s bytes=%zu h=%016llx by=%s t=%.1f skipped=%u", lf_q(clsPath).c_str(), id.bytes,
             static_cast<unsigned long long>(id.hash), by, g_trace.age(now), v.skipped);
}

void on_process_event_pre(RC::Unreal::Hook::TCallbackIterationData<void> &iter, UObject *ctx, UFunction *fn)
{
    const bool armed = g_armed.load(std::memory_order_acquire);
    const bool tracing = g_traceUntil.load(std::memory_order_relaxed) > 0.0;
    if (!armed && !tracing)
        return;
    if (!ctx || !fn)
        return;
    const uint64_t loadKey = g_fnLoadKey.load(std::memory_order_relaxed);
    const uint64_t reqKey = g_fnReqKey.load(std::memory_order_relaxed);
    const uint64_t key = name_key(fn->GetNamePrivate());
    const bool isLoad = loadKey != 0 && key == loadKey;
    const bool isReq = reqKey != 0 && key == reqKey;
    if (!isLoad && !isReq)
        return;
    UClass *baseCls = g_modSubClass.load(std::memory_order_acquire);
    if (!baseCls || ctx->HasAnyFlags(RC::Unreal::RF_ClassDefaultObject) || !ctx->IsA(baseCls))
        return;
    if (tracing && x0::on_game_thread() && x0::now() < g_traceUntil.load(std::memory_order_relaxed))
    {
        trace_request(ctx, isLoad);
        if (isLoad && !armed && !g_tlsReentrant)
            note_game_load(ctx);
    }

    if (!armed || !isLoad)
        return;
    if (g_tlsReentrant || GetCurrentThreadId() != g_armTid.load(std::memory_order_relaxed))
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

// Requests the game made itself (a save, a mod's own timer): what the class handed back.
void on_process_event_post(RC::Unreal::Hook::TCallbackIterationData<void> &, UObject *ctx, UFunction *fn)
{
    if (g_traceUntil.load(std::memory_order_relaxed) <= 0.0 || !ctx || !fn || g_tlsNolaReq > 0 || g_tlsReentrant)
        return;
    const uint64_t reqKey = g_fnReqKey.load(std::memory_order_relaxed);
    if (reqKey == 0 || name_key(fn->GetNamePrivate()) != reqKey)
        return;
    if (!x0::on_game_thread() || x0::now() >= g_traceUntil.load(std::memory_order_relaxed))
        return;
    UClass *baseCls = g_modSubClass.load(std::memory_order_acquire);
    if (!baseCls || ctx->HasAnyFlags(RC::Unreal::RF_ClassDefaultObject) || !ctx->IsA(baseCls))
        return;
    UClass *cls = ctx->GetClassPrivate();
    const std::string clsPath = cls ? w2u(cls->GetPathName()) : std::string();
    if (clsPath.empty() || is_denied(clsPath, g_traceDeny))
        return;
    const auto *arr = reinterpret_cast<const UeTArrayU8 *>(reinterpret_cast<const uint8_t *>(ctx) + kDataForSaveOff);
    const uint8_t *ptr = nullptr;
    int32_t num = 0, maxCap = 0;
    BlobId id;
    if (seh_read_arr_hdr(arr, &ptr, &num, &maxCap) && ptr && num > 0 && num <= maxCap && num <= kMaxRawSaveBytes)
    {
        std::vector<uint8_t> raw(static_cast<size_t>(num));
        if (seh_memcpy(raw.data(), ptr, raw.size()))
            id = {raw.size(), blob_hash(raw.data(), raw.size())};
    }
    trace_blob(clsPath, id, "game");
}

void tick();
void open_trace_window();
} // namespace

void init()
{
    if (g_inited)
        return;
    g_inited = true;
    x0::hot::on_shutdown([] {
        g_armed.store(false, std::memory_order_release);
        g_traceUntil.store(0.0, std::memory_order_relaxed);
        g_verify.reset();
        g_watch.reset();
        g_cacheValid = false;
        g_cacheSubs.clear();
        g_cacheWorld = nullptr;
    });
    x0::every(x0::Mod::save, "modsubTick", x0::Rate::t500, [] { tick(); });
    if (!check_binary())
        return;
    try
    {
        x0::hot::cb(RC::Unreal::Hook::RegisterProcessEventPreCallback(
            [](RC::Unreal::Hook::TCallbackIterationData<void> &iter, RC::Unreal::UObject *ctx,
               RC::Unreal::UFunction *fn, void *) { on_process_event_pre(iter, ctx, fn); },
            RC::Unreal::Hook::FCallbackOptions{false, false, STR("NolaNative"), STR("modsub")}));
        x0::hot::cb(RC::Unreal::Hook::RegisterProcessEventPostCallback(
            [](RC::Unreal::Hook::TCallbackIterationData<void> &iter, RC::Unreal::UObject *ctx,
               RC::Unreal::UFunction *fn, void *) { on_process_event_post(iter, ctx, fn); },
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
    g_watch.reset();
    g_trace.close();
    g_traceUntil.store(0.0, std::memory_order_relaxed);
    g_metaGeneration.fetch_add(1, std::memory_order_relaxed);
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
    {
        x0::logf("modsub.guard act=disarm suppressed=%d", g_suppressedCount.load(std::memory_order_relaxed));
        open_trace_window();
    }
}

namespace
{
enum class BlobRead : uint8_t
{
    ok,
    empty,
    fail,
};

struct NolaReqScope
{
    NolaReqScope()
    {
        ++g_tlsNolaReq;
    }
    ~NolaReqScope()
    {
        --g_tlsNolaReq;
    }
};

// Client: feeds the game-load tracker with what a class holds right now.
void track_live(const std::string &cls, const BlobId &id)
{
    if (!x0::is_client() || g_traceUntil.load(std::memory_order_relaxed) <= 0.0)
        return;
    std::lock_guard<std::mutex> lk(g_gameLoadMu);
    g_gameLoad.on_live(cls, id.hash, x0::now());
}

// Asks one live subsystem for its save data (its own OnSaveDataRequested) and copies the bytes out.
BlobRead read_live_blob(const LiveSub &s, std::vector<uint8_t> &raw, BlobId &id)
{
    id = {};
    UFunction *fnReq = s.obj->GetFunctionByNameInChain(STR("OnSaveDataRequested"));
    if (!fnReq)
        fnReq = g_fnSaveReq;
    if (!fnReq)
        return BlobRead::fail;

    auto *arr = reinterpret_cast<UeTArrayU8 *>(reinterpret_cast<uint8_t *>(s.obj) + kDataForSaveOff);
    bool peOk = false;
    {
        NolaReqScope scope;
        peOk = seh_reset_and_pe(s.obj, fnReq, arr);
    }
    if (!peOk)
    {
        x0::logf(x0::LogLevel::Warn, "modsub.capture_err why=pe_fault class=%s", lf_q(s.class_path).c_str());
        return BlobRead::fail;
    }
    const uint8_t *ptr = nullptr;
    int32_t num = 0, maxCap = 0;
    if (!seh_read_arr_hdr(arr, &ptr, &num, &maxCap))
    {
        x0::logf(x0::LogLevel::Warn, "modsub.capture_err why=arr_fault class=%s", lf_q(s.class_path).c_str());
        return BlobRead::fail;
    }
    if (num == 0)
    {
        track_live(s.class_path, id);
        return BlobRead::empty;
    }
    if (!ptr || num < 0 || num > maxCap || num > kMaxRawSaveBytes)
    {
        x0::logf(x0::LogLevel::Warn, "modsub.capture_err why=bad_array class=%s num=%d max=%d",
                 lf_q(s.class_path).c_str(), num, maxCap);
        return BlobRead::fail;
    }
    raw.resize(static_cast<size_t>(num));
    if (!seh_memcpy(raw.data(), ptr, raw.size()))
    {
        x0::logf(x0::LogLevel::Warn, "modsub.capture_err why=copy_fault class=%s bytes=%d", lf_q(s.class_path).c_str(),
                 num);
        return BlobRead::fail;
    }
    id = {raw.size(), blob_hash(raw.data(), raw.size())};
    track_live(s.class_path, id);
    return BlobRead::ok;
}

// Live subsystems of the player's own classes (world classes are denied). False off the game thread or when the
// layout is unusable.
bool live_players(std::vector<LiveSub> &live, int &deniedCount)
{
    live.clear();
    deniedCount = 0;
    if (!x0::on_game_thread())
        return false;
    if (!g_inited)
        init();
    if (!g_binOk || !resolve_layout())
        return false;
    live = collect_live_subsystems(effective_deny_tokens(), deniedCount);
    return true;
}

// `blobs` (optional): the blobs are returned as read, with their ids, and no base64 entries are built.
bool capture_live(std::vector<Entry> &out, bool quiet, const std::vector<std::string> *only = nullptr,
                  std::vector<LiveBlob> *blobs = nullptr)
{
    out.clear();
    if (blobs)
        blobs->clear();
    std::vector<LiveSub> live;
    int deniedCount = 0;
    if (!live_players(live, deniedCount))
        return false;
    int emptyCount = 0, failCount = 0;
    const bool tracing = g_trace.active(x0::now());

    for (const auto &s : live)
    {
        if (only && std::find(only->begin(), only->end(), s.class_path) == only->end())
            continue;
        std::vector<uint8_t> raw;
        BlobId id;
        const BlobRead rd = read_live_blob(s, raw, id);
        if (rd == BlobRead::fail)
        {
            ++failCount;
            continue;
        }
        if (tracing)
            trace_blob(s.class_path, id, "capture");
        if (rd == BlobRead::empty)
        {
            ++emptyCount;
            continue;
        }
        if (blobs)
        {
            blobs->push_back(LiveBlob{s.class_path, id, std::move(raw)});
            continue;
        }
        std::string b64 = b64url_encode(raw.data(), raw.size());
        if (b64.empty())
        {
            ++emptyCount;
            continue;
        }
        if (!quiet)
            x0::logf(x0::LogLevel::Debug, "modsub.entry cls=%s raw_b=%zu b64_b=%zu", lf_q(s.class_path).c_str(),
                     raw.size(), b64.size());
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

// Hash of every live player class's blob (empty or failing classes are left out), without keeping the bytes.
bool capture_hashes(std::vector<std::pair<std::string, uint64_t>> &out)
{
    out.clear();
    std::vector<LiveSub> live;
    int deniedCount = 0;
    if (!live_players(live, deniedCount))
        return false;
    for (const auto &s : live)
    {
        std::vector<uint8_t> raw;
        BlobId id;
        if (read_live_blob(s, raw, id) == BlobRead::ok)
            out.emplace_back(s.class_path, id.hash);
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
        {
            ++st.restored;
            std::lock_guard<std::mutex> lk(g_gameLoadMu);
            g_gameLoad.on_nola_load(s.class_path);
        }
        else
        {
            ++st.fail;
            x0::logf(x0::LogLevel::Warn, "modsub.restore_err why=load_fault class=%s bytes=%zu",
                     lf_q(s.class_path).c_str(), raw.size());
        }
    }
    return st;
}

HostCmp host_cmp(std::string_view cls, uint64_t hash)
{
    return s2x_modbus::host_copy(class_key(cls), hash);
}

bool game_cmp(std::string_view cls, uint64_t hash)
{
    std::lock_guard<std::mutex> lk(g_gameLoadMu);
    return g_gameLoad.by_game(cls, hash);
}

// The hooks stay live until `until`; later calls only ever extend it.
void extend_hook_window(double until)
{
    if (until > g_traceUntil.load(std::memory_order_relaxed))
        g_traceUntil.store(until, std::memory_order_relaxed);
}

void open_trace_window()
{
    if (!x0::is_client() || !x0::on_game_thread() || !g_binOk)
        return;
    const double now = x0::now();
    g_traceDeny = effective_deny_tokens();
    g_trace.open(now);
    {
        std::lock_guard<std::mutex> lk(g_gameLoadMu);
        g_gameLoad.clear();
    }
    g_traceUntil.store(0.0, std::memory_order_relaxed);
    extend_hook_window(now + std::max(TraceGate::kWindowS, LeakWatch::kWindowS));
    x0::logf("modsub.trace act=open window_s=%.0f", TraceGate::kWindowS);
}

// Client: compares the restored blobs with the live ones for a few minutes after the restore.
void watch_tick(double now)
{
    if (!g_watch.armed())
        return;
    if (!g_watch.active(now))
    {
        g_watch.reset();
        x0::log("modsub.leak act=watch_end");
        return;
    }
    if (g_verify.active() || !g_watch.sample_due(now))
        return;
    const std::vector<std::string> classes = g_watch.classes();
    std::vector<Entry> unused;
    std::vector<LiveBlob> live;
    if (classes.empty() || !capture_live(unused, true, &classes, &live))
        return;
    for (const auto &d : g_watch.step(now, live, host_cmp, game_cmp))
    {
        if (d.act == LeakWatch::Act::gave_up)
        {
            x0::logf(x0::LogLevel::Warn, "modsub.leak cls=%s act=gave_up attempts=%d live_h=%016llx own_h=%016llx",
                     lf_q(d.class_path).c_str(), d.attempt, static_cast<unsigned long long>(d.live.hash),
                     static_cast<unsigned long long>(d.good.hash));
            continue;
        }
        std::vector<Entry> attempted;
        const LoadStats st = load_entries({d.good_entry}, attempted);
        x0::logf(st.restored > 0 ? x0::LogLevel::Info : x0::LogLevel::Warn,
                 "modsub.leak cls=%s act=rerestore attempt=%d ok=%d live_h=%016llx own_h=%016llx own_b=%zu",
                 lf_q(d.class_path).c_str(), d.attempt, st.restored > 0 ? 1 : 0,
                 static_cast<unsigned long long>(d.live.hash), static_cast<unsigned long long>(d.good.hash),
                 d.good.bytes);
    }
}

bool any_peer_up()
{
    for (int v = 0, n = x0::views(); v < n; ++v)
        if (x0::peer(v).state == x0::Peer::up)
            return true;
    return false;
}

// Host: reports the hash of its own live player blobs so clients can tell a copy of them from their own data.
void host_hash_tick(double now)
{
    if (!x0::coop() || !any_peer_up())
    {
        g_hostHashAt = 0; // sample as soon as a peer is up
        return;
    }
    if (now < g_hostHashAt)
        return;
    g_hostHashAt = now + kHostHashEveryS;
    std::vector<std::pair<std::string, uint64_t>> hashes;
    if (!capture_hashes(hashes))
        return;
    for (const auto &[cls, hash] : hashes)
    {
        if (s2x_modbus::publish_host_hash(class_key(cls), hash))
            x0::logf("modsub.hosthash act=publish cls=%s h=%016llx", lf_q(cls).c_str(),
                     static_cast<unsigned long long>(hash));
    }
    if (++g_hostHashTicks % kHostHashRepublishEvery == 0)
        s2x_modbus::republish_host_hashes();
}

void tick()
{
    if (!x0::on_game_thread())
        return;
    const double now = x0::now();
    const double hookUntil = g_traceUntil.load(std::memory_order_relaxed);
    if (hookUntil > 0.0 && now >= hookUntil)
    {
        g_traceUntil.store(0.0, std::memory_order_relaxed);
        g_trace.close();
        std::lock_guard<std::mutex> lk(g_gameLoadMu);
        g_gameLoad.clear();
    }
    if (!g_binOk || x0::fi("vaultmodsub", 1) != 1)
        return;
    if (x0::is_host())
        host_hash_tick(now);
    else if (x0::is_client())
        watch_tick(now);
}

// SaveGamesNOLA\Client\Profile of the active platform, or empty while the save folder is unknown.
std::filesystem::path resolve_profile_dir()
{
    std::string dir, stamp, plat;
    if (!s2n_save_api_info(&dir, &stamp, &plat, nullptr) || dir.empty())
        return {};
    std::wstring wdir = nola::utf::u2w(dir);
    if (!wdir.empty() && !csx::is_sep(wdir.back()))
        wdir.push_back(L'\\');
    std::wstring wcd = nola::utf::u2w(x0::fs("coopsavedir", "SaveGamesNOLA"));
    std::wstring unused;
    if (!csx::coop_path(L"SaveGames\\", wcd, unused))
        wcd = L"SaveGamesNOLA";
    auto is_dir = [](const std::wstring &p) {
        const DWORD a = GetFileAttributesW(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    };
    std::wstring wplat = nola::utf::u2w(plat);
    if (wplat.empty())
        wplat = is_dir(wdir + L"STEAM") ? L"STEAM" : is_dir(wdir + L"NULL") ? L"NULL" : L"";
    if (wplat.empty())
        return {};
    return std::filesystem::path(wdir + wplat + L"\\" + wcd + L"\\Client\\Profile");
}

std::mutex g_profileMu;
std::shared_ptr<ProfileStore> g_profile;
double g_profileResolvedAt = -1e9;
constexpr double kProfileDirRecheckS = 60.0; // resolving the save folder walks the platform directories

// The store for the current save folder; null while the folder is unknown.
std::shared_ptr<ProfileStore> profile_store_ptr()
{
    std::lock_guard<std::mutex> lk(g_profileMu);
    const double now = x0::now();
    if (g_profile && now >= g_profileResolvedAt && now - g_profileResolvedAt < kProfileDirRecheckS)
        return g_profile;
    const std::filesystem::path dir = resolve_profile_dir();
    if (dir.empty())
        return nullptr;
    g_profileResolvedAt = now;
    if (!g_profile || g_profile->dir() != dir)
        g_profile = std::make_shared<ProfileStore>(dir);
    return g_profile;
}
} // namespace

bool capture_all(std::vector<Entry> &out)
{
    if (!capture_live(out, false))
        return false;
    g_verify.overlay(out);
    g_watch.overlay(out, host_cmp, game_cmp);
    return true;
}

bool is_profile_scope(std::string_view cls)
{
    // mod_meta.tsv is rebuilt from the data layers (a file read per call), so the parsed rows are kept and rebuilt
    // when a new host load arms the guard (a mod pack may have changed) or after kProfileMetaRecheckS.
    static std::mutex mu;
    static std::vector<std::string> tokens;
    static double builtAt = -1e9;
    static uint64_t builtGen = 0;
    const double now = x0::now();
    const uint64_t gen = g_metaGeneration.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(mu);
        if (gen == builtGen && now >= builtAt && now - builtAt < kProfileMetaRecheckS)
            return is_denied(cls, tokens);
    }
    std::string meta;
    (void)x0::data("mod_meta.tsv", meta);
    std::vector<std::string> fresh = resolve_profile_tokens(meta);
    std::lock_guard<std::mutex> lk(mu);
    tokens = std::move(fresh);
    builtAt = now;
    builtGen = gen;
    return is_denied(cls, tokens);
}

bool changed_by_game_load(std::string_view cls, uint64_t hash)
{
    return game_cmp(cls, hash);
}

bool host_hashes_known(std::string_view cls)
{
    // A zero hash is never held, so only an unreported class answers `unknown`.
    return host_cmp(cls, 0) != HostCmp::unknown;
}

bool profile_blob(std::string_view ckey, std::string_view cls, std::string &out)
{
    out.clear();
    const auto ps = profile_store_ptr();
    if (!ps)
        return false;
    bool corrupt = false;
    const bool ok = ps->get(ckey, cls, out, &corrupt);
    if (corrupt)
        x0::log_everyf(x0::LogLevel::Warn, "modsub.profile_bad", 60.0, "modsub.profile act=corrupt ckey=%.*s",
                       static_cast<int>(ckey.size()), ckey.data());
    return ok;
}

void profile_store(std::string_view ckey, std::string_view cls, std::string_view bytes)
{
    const auto ps = profile_store_ptr();
    if (!ps)
        return;
    bool corrupt = false;
    const ProfilePut r = ps->put(ckey, cls, bytes, &corrupt);
    if (corrupt)
        x0::logf(x0::LogLevel::Warn, "modsub.profile act=corrupt ckey=%.*s kept=bad", static_cast<int>(ckey.size()),
                 ckey.data());
    switch (r)
    {
    case ProfilePut::stored:
        x0::logf(
            "modsub.profile act=store cls=%s bytes=%zu h=%016llx", lf_q(std::string(cls)).c_str(), bytes.size(),
            static_cast<unsigned long long>(blob_hash(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size())));
        break;
    case ProfilePut::too_big:
    case ProfilePut::io_error:
        x0::log_everyf(x0::LogLevel::Warn, "modsub.profile_put", 30.0,
                       "modsub.profile act=reject why=%s cls=%s bytes=%zu", r == ProfilePut::too_big ? "size" : "io",
                       lf_q(std::string(cls)).c_str(), bytes.size());
        break;
    case ProfilePut::bad_args:
    case ProfilePut::unchanged:
        break;
    }
}

bool is_host_copy(std::string_view cls, uint64_t hash)
{
    return host_cmp(cls, hash) == HostCmp::same;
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
    g_watch.begin(attempted, x0::now());
    extend_hook_window(x0::now() + LeakWatch::kWindowS);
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
