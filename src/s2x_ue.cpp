#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#include <Windows.h>
#include "s2x_int.h"
#include "s2r_net.h"
#include "s2r_x0.h"
#include <cstring>
#include <optional>
#include <unordered_map>

#include <Unreal/AActor.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/NameTypes.hpp>
#include <Unreal/Rotator.hpp>
#include <Unreal/UAssetRegistry.hpp>
#include <Unreal/UAssetRegistryHelpers.hpp>
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <Unreal/UnrealCoreStructs.hpp>
#include <Unreal/UnrealInitializer.hpp>
#include <Unreal/World.hpp>

using namespace RC;
using namespace RC::Unreal;

namespace x0::in
{
    namespace
    {
        int g_ueErr = 0;

        UClass* class_at(const wchar_t* path)
        {
            Ref r = find_path(path);
            UObject* o = r.get();
            return o ? static_cast<UClass*>(o) : nullptr;
        }

        UWorld* world_raw()
        {
            Ref w = world();
            return static_cast<UWorld*>(w.get());
        }

        uint64_t spawn_raw(const wchar_t* cls, double x, double y, double z, double pitch, double yaw, double roll)
        {
            if (!on_game_thread()) return 0;
            UWorld* w = world_raw();
            UClass* c = class_at(cls);
            if (!w || !c) return 0;
            FVector loc{};
            loc.SetX(x);
            loc.SetY(y);
            loc.SetZ(z);
            FRotator rot{};
            rot.SetPitch(pitch);
            rot.SetYaw(yaw);
            rot.SetRoll(roll);
            AActor* a = w->SpawnActor(c, &loc, &rot);
            return reinterpret_cast<uint64_t>(a);
        }

        bool g_on = false;
        bool g_abDone = false;
        double g_abAt = -1;
        int64_t g_n = 0;
        int g_stErr = 0;
        std::string g_level;
        bool g_hasLevel = false;
        bool g_keyed = false;
        bool g_perfSibChecked = false;
        bool g_perfSibPresent = false;
        uint64_t g_perfCvarEpoch = 0;

        bool file_present(const std::wstring& p)
        {
            DWORD a = GetFileAttributesW(p.c_str());
            return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
        }

        void check_perf_sibling()
        {
            if (g_perfSibChecked) return;
            g_perfSibChecked = true;
            wchar_t exe[1024]{};
            DWORD n = GetModuleFileNameW(nullptr, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
            if (n == 0 || n >= sizeof(exe) / sizeof(exe[0])) return;
            std::wstring dir(exe, n);
            size_t sep = dir.find_last_of(L"\\/");
            if (sep == std::wstring::npos) return;
            dir.resize(sep);
            const bool hasVer = file_present(dir + L"\\version.dll");
            const bool hasIni = file_present(dir + L"\\Stalker2PerfFix.ini");
            const bool hasLog = file_present(dir + L"\\Stalker2PerfFix.log");
            if (hasVer && (hasIni || hasLog))
            {
                g_perfSibPresent = true;
                logf("perf.sibling_detected mod=Stalker2PerfFix ini_present=%d log_present=%d", hasIni ? 1 : 0, hasLog ? 1 : 0);
            }
        }

        void apply_perfcvar(const Ref& pawn)
        {
            if (g_perfSibPresent || fi("perfcvar", 1) != 1 || !pawn) return;
            const uint64_t ep = local_world_epoch();
            if (ep == g_perfCvarEpoch) return;
            Ref ksl = find_path(L"/Script/Engine.Default__KismetSystemLibrary");
            if (!ksl) return;
            g_perfCvarEpoch = ep;
            struct PerfCvar { const wchar_t* name; int stock; int want; };
            static constexpr PerfCvar kTier1[] = {
                {L"r.GPUScene.ParallelUpdate", 0, 1},
                {L"FX.BatchAsync", 0, 1},
                {L"FX.BatchAsyncBatchSize", 8, 64},
                {L"fx.Niagara.SystemSimulation.TickBatchSize", 4, 16},
                {L"au.DisableParallelSourceProcessing", 1, 0},
                {L"gsc.Misc.ParticlePooling.ForceEnable", 0, 1},
                {L"r.Emitter.FastPoolEnable", 0, 1},
                {L"r.DistanceFields.ParallelUpdate", 0, 1},
                {L"grass.GrassMap.UseAsyncFetch", 0, 1},
            };
            int applied = 0, skipped = 0;
            for (const PerfCvar& cv : kTier1)
            {
                Call g(ksl, L"GetConsoleVariableIntValue");
                g.s(L"VariableName", cv.name);
                if (!g.run()) { ++skipped; continue; }
                const int cur = (int)g.ri();
                if (cur != cv.stock) { ++skipped; continue; }
                std::wstring cmd(cv.name);
                cmd.push_back(L' ');
                cmd += std::to_wstring(cv.want);
                if (Call(ksl, L"ExecuteConsoleCommand").o(L"WorldContextObject", pawn).s(L"Command", cmd).run())
                    ++applied;
            }
            logf("perf.cvar_apply epoch=%llu applied=%d skipped=%d", (unsigned long long)ep, applied, skipped);
        }

        Ref local_pawn() { return first_of(L"BP_Stalker2Character_C"); }

        void toggle()
        {
            g_on = !g_on;
            logf("ue.bridge_toggle on=%d via=num0", g_on ? 1 : 0);
        }

        void setup()
        {
            if (g_keyed) return;
            g_keyed = true;
            check_perf_sibling();
            key(Mod::x0, VK_NUMPAD0, [] { toggle(); });
            auto& B = bridge();
            B.mbox.on = [] { return s2r::x0_mailbox(); };
            B.mbox.put = [](std::string s) { s2r::x0_out(std::move(s)); };
            B.mbox.get = [](std::string& s) { return s2r::x0_in(s); };
            B.mbox.bye = [](uint64_t& seen, std::string& sid, bool& real) { return s2r::x0_take_bye(seen, sid, &real); };
            B.mbox.vget = [](int v, std::string& s) { return s2r::x0_in_view(v, s); };
            B.mbox.vbye = [](int v, uint64_t& seen, std::string& sid, bool& real) { return s2r::x0_take_bye_view(v, seen, sid, &real); };
            B.mbox.budget = nullptr;
            B.mbox.roster = [](Roster& r)
            {
                s2r::Roster n;
                if (!s2r::x0_roster(n)) return false;
                r.on = n.hub;
                r.full = n.full;
                r.you = n.you;
                r.max = n.max;
                r.seq = n.seq;
                r.peers.clear();
                for (auto& e : n.peers) r.peers.push_back({e.pid, e.sid, e.st});
                return true;
            };
        }

        void autobridge(const Ref& pawn)
        {
            if (fi("autobridge", 0) != 1 || g_abDone) return;
            double t = now();
            if (!pawn) { g_abAt = -1; return; }
            if (g_abAt < 0) g_abAt = t + 5;
            if (t < g_abAt) return;
            g_abDone = true;
            if (g_on) { log("ue.autobridge on=1 why=already_on"); return; }
            toggle();
            logf("ue.autobridge on=%d why=auto", g_on ? 1 : 0);
        }

        void write_state(const Ref& pawn)
        {
            bool inw = pawn.valid();
            std::optional<bool> paused;
            if (!inw) { g_hasLevel = false; g_level.clear(); }
            else
            {
                Ref w = world();
                Ref gs = find_path(L"/Script/Engine.Default__GameplayStatics");
                if (w && gs)
                {
                    {
                        Call c(gs, L"IsGamePaused");
                        c.o(L"WorldContextObject", w);
                        if (c.run()) paused = c.rb();
                    }
                    if (!g_hasLevel)
                    {
                        Call c(gs, L"GetCurrentLevelName");
                        c.o(L"WorldContextObject", w).b(L"bRemovePrefixString", true);
                        if (c.run()) { g_level = w2u(c.rs()); g_hasLevel = true; }
                    }
                }
            }
            std::optional<double> hp, mx;
            std::optional<bool> alive;
            if (inw)
            {
                { Call c(pawn, L"GetHP"); if (c.run()) hp = c.rd(); }
                { Call c(pawn, L"GetMaxHP"); if (c.run()) mx = c.rd(); }
                { Call c(pawn, L"IsAlive"); if (c.run()) alive = c.rb(); }
            }
            std::string body = state_json(inw, hp ? &*hp : nullptr, mx ? &*mx : nullptr, alive ? &*alive : nullptr, g_hasLevel ? &g_level : nullptr, paused ? &*paused : nullptr);
            if (fi("devstate", 0) == 1) write_atomic(bridge_file(L"state.json"), body);
        }
    }

    void io_tick()
    {
        if (!port(Mod::x0)) return;
        setup();
        if (!g_on) return;
        auto& B = bridge();
        static double io_last = -1, io_max = 0, io_stat = -1;
        static int64_t io_n = 0, io_np0 = 0, io_rd0 = 0;
        double io_t = now();
        if (io_last > 0) io_max = std::max(io_max, io_t - io_last);
        io_last = io_t;
        ++io_n;
        if (io_stat < 0) { io_stat = io_t; io_np0 = B.nopawn; io_rd0 = B.reads; }
        else if (io_t - io_stat >= 10)
        {
            logf("ue.iogap10 io=%lld gap_max_ms=%.0f nopawn=%lld reads=%lld", (long long)io_n, io_max * 1000, (long long)(B.nopawn - io_np0), (long long)(B.reads - io_rd0));
            io_stat = io_t; io_max = 0; io_n = 0; io_np0 = B.nopawn; io_rd0 = B.reads;
        }
        Ref pawn = local_pawn();
        Bridge::LocalIn L;
        if (pawn)
        {
            Vec3 p;
            if (call_v(pawn, L"K2_GetActorLocation", p))
            {
                L.ok = true;
                L.x = p.x;
                L.y = p.y;
                L.z = p.z;
                Vec3 v;
                if (prop(pawn, "CharacterMovement.Velocity", v)) { L.vx = v.x; L.vy = v.y; }
                Call c(pawn, L"K2_GetActorRotation");
                Rot r;
                if (c.run() && c.rr(r)) L.yaw = r.yaw;
                Call cr(pawn, L"GetControlRotation");
                Rot q;
                if (cr.run() && cr.rr(q)) L.pt = q.pitch > 180 ? q.pitch - 360 : q.pitch;
            }
        }
        if (L.ok) B.run_producers();
        int64_t r0 = B.reads;
        B.io_step(L, now());
        B.dispatch();
        if (B.reads != r0) nat_after_read();
    }

    void state_tick()
    {
        if (!port(Mod::x0)) return;
        setup();
        ++g_n;
        if (coop_lua_seen()) log_every(LogLevel::Warn, "x0_lua_dup", 60, "ue.lua_dup why=cpp_and_lua_both_active mod=NolaAlife");
        Ref pawn = local_pawn();
        apply_perfcvar(pawn);
        autobridge(pawn);
        if (fi("beacon", 0) != 1 || g_n % 5 != 0) return;
        try { write_state(pawn); }
        catch (...) { if (++g_stErr <= 5) log(LogLevel::Error, "ue.state_err err=exception"); }
    }
}

namespace x0
{
    bool bridge_on() { return in::g_on && port(Mod::x0); }
}

extern "C" uint64_t s2x_load_asset(const wchar_t* path)
{
    using namespace x0::in;
    try
    {
        if (!path || !IsInGameThread()) return 0;
        FName n(path, FNAME_Add);
        auto* reg = static_cast<UAssetRegistry*>(UAssetRegistryHelpers::GetAssetRegistry().ObjectPointer);
        if (!reg) return 0;
        FAssetData ad = reg->GetAssetByObjectPath(n);
        if (!((Version::IsAtMost(5, 0) && ad.ObjectPath().GetComparisonIndex()) || ad.PackageName().GetComparisonIndex())) return 0;
        return reinterpret_cast<uint64_t>(UAssetRegistryHelpers::GetAsset(ad));
    }
    catch (...)
    {
        if (++g_ueErr <= 5) x0::log(x0::LogLevel::Error, "ue.load_asset_err err=exception");
        return 0;
    }
}

extern "C" uint64_t s2x_spawn_actor(const wchar_t* cls, double x, double y, double z, double pitch, double yaw, double roll)
{
    using namespace x0::in;
    try { return spawn_raw(cls, x, y, z, pitch, yaw, roll); }
    catch (...)
    {
        if (++g_ueErr <= 5) x0::log(x0::LogLevel::Error, "ue.spawn_actor_err err=exception");
        return 0;
    }
}

extern "C" bool s2m_trace_line(double ax, double ay, double az, double bx, double by, double bz, bool* hit, double* impactZ)
{
    try
    {
        bool h = false;
        x0::Vec3 imp;
        if (!x0::trace_line({ax, ay, az}, {bx, by, bz}, h, imp)) return false;
        if (hit) *hit = h;
        if (impactZ) *impactZ = imp.z;
        return true;
    }
    catch (...) { x0::log_every(x0::LogLevel::Error, "trace_line", 10.0, "ue.trace_line_err err=exception"); return false; }
}

extern "C" unsigned long long s2m_travel_spawn_source(double x, double y, double z)
{
    using namespace x0::in;
    try
    {
        uint64_t a = spawn_raw(L"/Script/Engine.TargetPoint", x, y, z, 0, 0, 0);
        if (!a) return 0;
        x0::Ref ar = x0::Ref::addr(a);
        UObject* cc = x0::find_path(L"/Script/Engine.WorldPartitionStreamingSourceComponent").get();
        if (!ar || !cc) return a;
        x0::Call c(ar, L"AddComponentByClass");
        c.o(L"Class", x0::Ref::of(cc)).b(L"bManualAttachment", false).xf(L"RelativeTransform", {}, {}).b(L"bDeferredFinish", false);
        if (!c.run()) return a;
        x0::Ref comp = c.ro();
        if (comp)
        {
            x0::prop_set<bool>(comp, "bStreamingSourceEnabled", true);
            x0::prop_set<uint8_t>(comp, "TargetState", 1);
        }
        return a;
    }
    catch (...)
    {
        if (++g_ueErr <= 5) x0::log(x0::LogLevel::Error, "ue.spawn_source_err err=exception");
        return 0;
    }
}
