#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include "s2x.h"
#include "s2x_hot.h"
#include "s2x_buildchk.h"
#include "s2m_world.h"
#include "s2m_bodies.h"
#include "s2m_lock.h"
#include "s2m_qobj.h"
#include "s2m_vault.h"
#include "s2x_istate_nat.h"
#include "s2m_ixtap.h"
#include "nola_seh.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace s2m
{
void dobj_hook_notify(const World *w, bool armed, Ref actor);
void dobj_hook_pre(const World *w, Ref actor);
} // namespace s2m

namespace s2m::damage
{
// Owned by the damage module; declared here so the anomaly transmit gate can ask whether the local player just fired
// without pulling that module's headers into this translation unit.
double last_local_shot();
} // namespace s2m::damage

namespace
{
using namespace s2m;

std::wstring W(const std::string &s)
{
    std::wstring r;
    r.reserve(s.size());
    for (unsigned char c : s)
        r += (wchar_t)c;
    return r;
}

struct ParamSpec
{
    const char *fn;
    const wchar_t *name;
    char kind;
};

const ParamSpec kParams[] = {
    {"SetEnabled", L"bInEnabled", 'b'},
    {"SetBroken", L"bInBroken", 'b'},
    {"PauseSkeletalComponent", L"bPause", 'b'},
    {"SetInteractionActive", L"bActive", 'b'},
    {"SetActorHiddenInGame", L"bNewHidden", 'b'},
    {"SetActorEnableCollision", L"bNewActorEnableCollision", 'b'},
    {"SetSimulatePhysics", L"bSimulate", 'b'},
    {"SetStaticMesh", L"NewMesh", 'o'},
    // Niagara: restart a stopped effect (bReset keeps the existing particles alive).
    {"Activate", L"bReset", 'b'},
    // Arch anomaly state mirrors. Parameter names are the generated ones, verified in the shipping executable.
    {"SetTimeAlpha", L"InTimeAlpha", 'f'},
    {"SetScaleAlpha", L"InScaleAlpha", 'f'},
    {"SetTeleportationEnabled", L"InbTeleportationEnabled", 'b'},
    {"SetPlaybackPositionInFrames", L"InFrameNumber", 'i'},
    {"SetActorTickInterval", L"TickInterval", 'f'},
    // Held-off native movement of a mirrored wanderer (AActor / UActorComponent parameters).
    {"SetActorTickEnabled", L"bEnabled", 'b'},
    {"SetComponentTickEnabled", L"bEnabled", 'b'},
};

class XEnv : public Env
{
  public:
    struct Slot
    {
        x0::Ref r;
        int32_t gen = 1;
        bool used = false;
    };
    std::vector<Slot> slots_;
    std::vector<int32_t> free_;
    std::map<std::tuple<int32_t, void *, int32_t>, int32_t> index_;
    double prune_at_ = 0;
    x0::Ref gate_pw_;
    std::string gate_key_;
    x0::Ref level_w_;
    std::string level_name_;
    x0::Ref clickerNs_;
    x0::Ref clickerEv_;
    x0::Ref clickerPawn_;
    x0::Ref clickerWorld_;
    std::unordered_map<std::string, std::pair<bool, std::pair<int, int>>> anomShapeCache_;
    uint64_t anomShapeEpoch_ = 0;
    struct FlagCacheEnt
    {
        const char *key = nullptr;
        double def = 0.0;
        const x0::Flag *flag = nullptr;
    };
    std::deque<x0::Flag> flagStorage_;
    std::vector<FlagCacheEnt> flagCache_;

    Ref to_s(const x0::Ref &r)
    {
        if (r.idx < 0 || !r.raw)
            return Ref{};
        auto k = std::make_tuple(r.idx, r.raw, r.serial);
        auto it = index_.find(k);
        if (it != index_.end() && slots_[it->second].used)
            return Ref{it->second, slots_[it->second].gen};
        int32_t at;
        if (!free_.empty())
        {
            at = free_.back();
            free_.pop_back();
        }
        else
        {
            at = (int32_t)slots_.size();
            slots_.emplace_back();
        }
        Slot &s = slots_[at];
        s.r = r;
        s.used = true;
        index_[k] = at;
        return Ref{at, s.gen};
    }
    x0::Ref to_x(Ref r) const
    {
        if (r.idx < 0 || r.idx >= (int32_t)slots_.size())
            return x0::Ref{};
        const Slot &s = slots_[r.idx];
        if (!s.used || s.gen != r.ser)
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
            free_.push_back((int32_t)i);
        }
        if ((clickerNs_.raw && !clickerNs_.valid()) || (clickerEv_.raw && !clickerEv_.valid()))
            clicker_cache_invalidate();
    }

    double now() override
    {
        return x0::now();
    }
    double flag(const char *name, double def) override
    {
        if (!name)
            return def;
        for (const auto &e : flagCache_)
            if (e.key == name && e.def == def)
                return e.flag->d();
        for (const auto &e : flagCache_)
            if (e.def == def && std::strcmp(e.key, name) == 0)
                return e.flag->d();
        if (flagCache_.size() < 128)
        {
            flagStorage_.emplace_back(name, def);
            const x0::Flag *f = &flagStorage_.back();
            flagCache_.push_back(FlagCacheEnt{f->key(), def, f});
            return f->d();
        }
        x0::Val v = x0::flag(name);
        return v.k == x0::Val::i || v.k == x0::Val::f ? v.num() : def;
    }
    bool is_host() override
    {
        return x0::is_host();
    }
    void log(const std::string &line) override
    {
        x0::log(line);
    }
    void log(nola::LogLevel lvl, const std::string &line) override
    {
        x0::log(lvl, line);
    }
    bool remote(const char *tag, std::string &out) override
    {
        return x0::rpart(tag, out);
    }
    bool peer_loopback() override
    {
        return x0::peer().loopback;
    }
    int peer_sessions() override
    {
        return x0::peer().sessions;
    }
    int views() override
    {
        return x0::views();
    }
    bool remote_view(const char *tag, std::string &out, int view) override
    {
        return x0::rpart(tag, out, view);
    }
    int view_sessions(int view) override
    {
        return x0::peer(view).sessions;
    }
    bool view_loopback(int view) override
    {
        return x0::peer(view).loopback;
    }

    bool local_pawn(Vec3 &pos, int64_t &id) override
    {
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref pw;
        if (!pc.valid() || !x0::prop<x0::Ref>(pc, "Pawn", pw) || !pw.valid())
            return false;
        x0::Vec3 v;
        if (!x0::call_v(pw, L"K2_GetActorLocation", v))
            return false;
        pos = {v.x, v.y, v.z};
        id = (int64_t)pw.address();
        return true;
    }
    bool gate(std::string &key, bool &open) override
    {
        x0::Ref pw = x0::first_of(L"BP_Stalker2Character_C");
        if (!pw.valid())
        {
            gate_pw_.reset();
            gate_key_.clear();
            return false;
        }
        if (!pw.same(gate_pw_))
        {
            gate_pw_ = pw;
            gate_key_ = std::to_string(pw.address()) + "|" + x0::full_name(pw);
        }
        key = gate_key_;
        const auto &f = x0::iface().body_gate;
        open = f ? f() : true;
        return true;
    }
    bool level_name(std::string &out) override
    {
        x0::Ref w = x0::first_of(L"World");
        if (!w.valid())
        {
            level_w_.reset();
            level_name_.clear();
            return false;
        }
        if (!w.same(level_w_))
        {
            level_w_ = w;
            level_name_ = x0::full_name(w);
        }
        out = level_name_;
        return !out.empty();
    }
    bool read_data(const char *name, std::string &out) override
    {
        if (x0::data(name, out))
            return true;
        return x0::read_text(x0::bridge_file(W(name)), out);
    }

    void list_class(const char *cls, std::vector<Ref> &out) override
    {
        out.clear();
        if (!cls || !*cls)
            return;
        const wchar_t *wcls = nullptr;
        double ttl = 0.1;
        if (std::strcmp(cls, "DestructibleObject") == 0)
        {
            wcls = L"DestructibleObject";
            ttl = 0.35;
        }
        else if (std::strcmp(cls, "InteractableObject") == 0)
        {
            wcls = L"InteractableObject";
            ttl = 0.25;
        }
        else if (std::strcmp(cls, "DoorView") == 0)
            wcls = L"DoorView";
        else if (std::strcmp(cls, "Anomaly") == 0)
            wcls = L"Anomaly";
        else if (std::strcmp(cls, "Artifact") == 0)
            wcls = L"Artifact";
        std::wstring dyn;
        if (!wcls)
        {
            dyn = W(cls);
            wcls = dyn.c_str();
        }
        for (const x0::Ref &r : x0::all_of(wcls, ttl))
        {
            Ref s = to_s(r);
            if (s)
                out.push_back(s);
        }
    }
    bool valid(Ref r) override
    {
        return to_x(r).valid();
    }
    bool location(Ref r, Vec3 &out) override
    {
        x0::Vec3 v;
        if (!x0::call_v(to_x(r), L"K2_GetActorLocation", v))
            return false;
        out = {v.x, v.y, v.z};
        return true;
    }
    bool set_location(Ref r, const Vec3 &v) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        return x0::Call(x, L"K2_SetActorLocation")
            .v(L"NewLocation", x0::Vec3{v.x, v.y, v.z})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
    }
    bool set_component_location(Ref r, const Vec3 &v) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        // The spline follower is a scene component: moving it in world space is a teleport with no sweep, so a
        // replicated phase never drags collision along the curve.
        return x0::Call(x, L"K2_SetWorldLocation")
            .v(L"NewLocation", x0::Vec3{v.x, v.y, v.z})
            .b(L"bSweep", false)
            .b(L"bTeleport", true)
            .run();
    }
    std::string full_name(Ref r) override
    {
        x0::Ref x = to_x(r);
        return x.valid() ? x0::full_name(x) : std::string();
    }
    std::string class_name(Ref r) override
    {
        x0::Ref x = to_x(r);
        return x.valid() ? x0::class_name(x) : std::string();
    }
    bool class_chain_has(Ref r, const char *cls, int) override
    {
        x0::Ref x = to_x(r);
        return x.valid() && x0::is_a(x, W(cls).c_str());
    }
    bool prop_bool(Ref r, const char *prop, bool &out) override
    {
        x0::Ref x = to_x(r);
        return x.valid() && x0::prop<bool>(x, prop, out);
    }
    bool prop_obj(Ref r, const char *prop, Ref &out) override
    {
        x0::Ref x = to_x(r);
        x0::Ref o;
        if (!x.valid() || !x0::prop<x0::Ref>(x, prop, o) || !o.valid())
            return false;
        out = to_s(o);
        return (bool)out;
    }
    bool call_vec(Ref r, const char *fn, Vec3 &out) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        std::wstring f = W(fn);
        x0::Call c(x, f.c_str());
        if (!c.run())
            return false;
        if (std::string(fn) == "K2_GetComponentRotation")
        {
            x0::Rot rot;
            if (!c.rr(rot))
                return false;
            out = {rot.pitch, rot.yaw, rot.roll};
            return true;
        }
        x0::Vec3 v;
        if (!c.rv(v))
            return false;
        out = {v.x, v.y, v.z};
        return true;
    }
    bool call_bool(Ref r, const char *fn, bool &out) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        std::wstring f = W(fn);
        x0::Call c(x, f.c_str());
        if (!c.run())
            return false;
        out = c.rb();
        return true;
    }
    bool call_int(Ref r, const char *fn, int &out) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        std::wstring f = W(fn);
        x0::Call c(x, f.c_str());
        if (!c.run())
            return false;
        out = (int)c.ri();
        return true;
    }
    bool call(Ref r, const char *fn, const std::vector<Arg> &args) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        std::wstring f = W(fn);
        x0::Call c(x, f.c_str());
        if (!args.empty())
        {
            const ParamSpec *spec = nullptr;
            for (const ParamSpec &p : kParams)
                if (std::string(p.fn) == fn)
                {
                    spec = &p;
                    break;
                }
            if (!spec || args.size() != 1)
                return false;
            const Arg &a = args[0];
            if (spec->kind == 'b' && a.kind == Arg::Bool)
                c.b(spec->name, a.b);
            else if (spec->kind == 'o' && a.kind == Arg::Obj)
                c.o(spec->name, to_x(a.o));
            else if (spec->kind == 'f' && a.kind == Arg::Num)
                c.f(spec->name, (float)a.num);
            else if (spec->kind == 'i' && a.kind == Arg::Num)
                c.i(spec->name, (int64_t)std::llround(a.num));
            else
                return false;
        }
        return c.run();
    }
    bool call_num(Ref r, const char *fn, double &out) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        std::wstring f = W(fn);
        x0::Call c(x, f.c_str());
        if (!c.run())
            return false;
        out = c.rd();
        return true;
    }
    bool call_obj(Ref r, const char *fn, Ref &out) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        std::wstring f = W(fn);
        x0::Ref o = x0::call_o(x, f.c_str());
        if (!o.valid())
            return false;
        out = to_s(o);
        return (bool)out;
    }
    void hunt_players(std::vector<HuntPlayer> &out) override
    {
        // The host's own pawn: its equipped artifact slots (1..16 of the native equip array), read the same way the
        // sleep/wake bloom reads them.
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref pw;
        x0::Vec3 v;
        if (pc.valid() && x0::prop<x0::Ref>(pc, "Pawn", pw) && pw.valid() && x0::call_v(pw, L"K2_GetActorLocation", v))
        {
            HuntPlayer me;
            me.id = x0::my_pid();
            me.local = true;
            me.pos = {v.x, v.y, v.z};
            uint32_t eqIds[17] = {};
            if (s2x_isn::ready() && s2x_isn::eq_uids(static_cast<uintptr_t>(pw.address()), eqIds))
                for (int s = 1; s <= 16; ++s)
                {
                    s2x_is::IState st;
                    if (eqIds[s] != 0 && eqIds[s] < 0xfffffff0u && s2x_isn::capture(eqIds[s], st))
                        me.artifacts.push_back(st.sid);
                }
            out.push_back(std::move(me));
        }
        // Remote players: pose from the peer snapshot, slots from the Host's record of that player.
        constexpr double kPoseAge = 5.0;
        const double now = x0::now();
        x0::each_view([&](int view, const x0::Snap &s, const x0::Peer &p) {
            if (!s.ok || !s.has_pos || p.state != x0::Peer::up || p.left || s.recv < 0 || now - s.recv > kPoseAge)
                return;
            HuntPlayer h;
            h.id = p.pid >= 0 ? p.pid : view + 1;
            h.pos = {s.x, s.y, s.z};
            (void)s2m_vault::host_peer_worn_sids(view, h.artifacts);
            out.push_back(std::move(h));
        });
    }
    std::string anom_reflect(Ref r) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return {};
        // The class dump already walks the chain with all properties and functions; keep the chain and the names
        // that could carry movement, targeting or tick control, on one line.
        const std::string dump = x0::ref_dump_class(x0::class_name(x).c_str());
        std::string out;
        size_t pos = 0;
        int kept = 0;
        while (pos < dump.size() && kept < 40)
        {
            size_t e = dump.find('\n', pos);
            if (e == std::string::npos)
                e = dump.size();
            const std::string ln = dump.substr(pos, e - pos);
            pos = e + 1;
            const bool chain = ln.find("chain:") != std::string::npos;
            static const char *const kWords[] = {"Move",   "Speed", "Nav",      "Hunt",     "Target", "Stuck",
                                                 "Wander", "Tick",  "Velocity", "Artifact", "Slot",   "Detect"};
            bool hit = chain;
            for (const char *w : kWords)
                if (!hit && ln.find(w) != std::string::npos)
                    hit = true;
            if (!hit)
                continue;
            size_t b = ln.find_first_not_of(' ');
            out += (out.empty() ? "" : " ; ") + (b == std::string::npos ? std::string() : ln.substr(b));
            ++kept;
        }
        return out;
    }
    bool actor_tick_interval(Ref r, bool write, float &value) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        float cur = 0.f;
        const bool readable = x0::prop<float>(x, "PrimaryActorTick.TickInterval", cur);
        if (!write)
        {
            if (!readable)
                return false;
            value = cur;
            return true;
        }
        // TickInterval is a plain member of the tick function on this engine build, so the only writable path is the
        // reflected setter; the read-back confirms the engine actually took the new interval.
        x0::Call c(x, L"SetActorTickInterval");
        if (!c.f(L"TickInterval", value).run())
            return false;
        float back = 0.f;
        if (x0::prop<float>(x, "PrimaryActorTick.TickInterval", back))
        {
            value = back;
            return true;
        }
        return true;
    }
    bool actor_tick_flush(Ref r) override
    {
        x0::Ref x = to_x(r);
        if (!x.valid())
            return false;
        // A tick function the game keeps disabled must stay disabled: re-enabling it would start an effect loop the
        // game deliberately parked. Only an actor that is already ticking gets re-registered.
        {
            x0::Call q(x, L"IsActorTickEnabled");
            if (q.run() && !q.rb())
                return false;
        }
        // UnRegisterTickFunction drops the actor out of the level's FTickTask cooldown bucket; RegisterTickFunction
        // queues it in the next frame's task list instead of behind the old interval.
        if (!x0::Call(x, L"SetActorTickEnabled").b(L"bEnabled", false).run())
            return false;
        return x0::Call(x, L"SetActorTickEnabled").b(L"bEnabled", true).run();
    }
    bool recent_shot(double window) override
    {
        const double t = s2m::damage::last_local_shot();
        return t > 0 && x0::now() - t <= window;
    }
    void remote_players(std::vector<Vec3> &out) override
    {
        // Pose snapshots only: a handful of views, no actor calls. A pose older than 5 s no longer says where the
        // player is.
        constexpr double kPoseAge = 5.0;
        const double now = x0::now();
        x0::each_view([&](int, const x0::Snap &s, const x0::Peer &p) {
            if (!s.ok || !s.has_pos || p.state != x0::Peer::up || p.left || s.recv < 0 || now - s.recv > kPoseAge)
                return;
            out.push_back(Vec3{s.x, s.y, s.z});
        });
    }
    MeshRead mesh_name(Ref actor, std::string &out) override
    {
        x0::Ref a = to_x(actor);
        if (!a.valid())
            return MeshRead::NoActor;
        x0::Ref comp;
        if (!x0::prop<x0::Ref>(a, "StaticMeshComponent", comp) || !comp.valid())
            return MeshRead::NoComponent;
        x0::Ref mesh;
        if (!x0::prop<x0::Ref>(comp, "StaticMesh", mesh) || !mesh.valid())
            return MeshRead::NullMesh;
        out = x0::obj_name(mesh);
        return out.empty() ? MeshRead::NullMesh : MeshRead::Ok;
    }
    Ref asset(const char *path) override
    {
        x0::Ref a = x0::find_path(W(path).c_str());
        return a.valid() ? to_s(a) : Ref{};
    }
    bool spawn_fx(Ref at, Ref niagara) override
    {
        x0::Ref a = to_x(at), ns = to_x(niagara);
        x0::Ref lib = x0::find_path(L"/Script/Niagara.Default__NiagaraFunctionLibrary");
        if (!a.valid() || !ns.valid() || !lib.valid())
            return false;
        x0::Vec3 loc;
        x0::Rot rot;
        if (!x0::call_v(a, L"K2_GetActorLocation", loc))
            return false;
        x0::Call rc(a, L"K2_GetActorRotation");
        if (!rc.run() || !rc.rr(rot))
            return false;
        x0::Call c(lib, L"SpawnSystemAtLocation");
        c.o(L"WorldContextObject", a).o(L"SystemTemplate", ns).v(L"Location", loc).r(L"Rotation", rot);
        c.v(L"Scale", x0::Vec3{1, 1, 1})
            .b(L"bAutoDestroy", true)
            .b(L"bAutoActivate", true)
            .i(L"PoolingMethod", 0)
            .b(L"bPreCullCheck", true);
        return c.run();
    }
    bool play_sound(Ref at, Ref event) override
    {
        x0::Ref a = to_x(at), ev = to_x(event);
        x0::Ref ak = x0::find_path(L"/Script/AkAudio.Default__AkGameplayStatics");
        if (!a.valid() || !ev.valid() || !ak.valid())
            return false;
        x0::Vec3 loc;
        x0::Rot rot;
        if (!x0::call_v(a, L"K2_GetActorLocation", loc))
            return false;
        x0::Call rc(a, L"K2_GetActorRotation");
        if (!rc.run() || !rc.rr(rot))
            return false;
        x0::Call c(ak, L"PostEventAtLocation");
        c.o(L"AkEvent", ev).v(L"Location", loc).r(L"Orientation", rot).o(L"WorldContextObject", a);
        return c.run();
    }
    bool spawn_fx_at(Ref ctx, Ref niagara, const Vec3 &loc) override
    {
        x0::Ref a = to_x(ctx), ns = to_x(niagara);
        x0::Ref lib = x0::find_path(L"/Script/Niagara.Default__NiagaraFunctionLibrary");
        if (!a.valid() || !ns.valid() || !lib.valid())
            return false;
        x0::Call c(lib, L"SpawnSystemAtLocation");
        c.o(L"WorldContextObject", a)
            .o(L"SystemTemplate", ns)
            .v(L"Location", x0::Vec3{loc.x, loc.y, loc.z})
            .r(L"Rotation", x0::Rot{})
            .v(L"Scale", x0::Vec3{1, 1, 1})
            .b(L"bAutoDestroy", true)
            .b(L"bAutoActivate", true)
            .i(L"PoolingMethod", 0)
            .b(L"bPreCullCheck", true);
        return c.run();
    }
    bool play_sound_at(Ref ctx, Ref event, const Vec3 &loc) override
    {
        x0::Ref a = to_x(ctx), ev = to_x(event);
        x0::Ref ak = x0::find_path(L"/Script/AkAudio.Default__AkGameplayStatics");
        if (!a.valid() || !ev.valid() || !ak.valid())
            return false;
        x0::Call c(ak, L"PostEventAtLocation");
        c.o(L"AkEvent", ev)
            .v(L"Location", x0::Vec3{loc.x, loc.y, loc.z})
            .r(L"Orientation", x0::Rot{})
            .o(L"WorldContextObject", a);
        return c.run();
    }
    void owned_components(Ref actor, const char *comp_class, std::vector<NamedRef> &out) override
    {
        out.clear();
        x0::Ref a = to_x(actor);
        if (!a.valid() || !comp_class || !*comp_class)
            return;
        std::wstring path =
            (comp_class[0] == '/') ? W(comp_class) : (std::wstring(L"/Script/Stalker2.") + W(comp_class));
        x0::Ref cls = x0::find_path(path.c_str());
        if (cls.valid() && x0::class_is_a(cls, L"ActorComponent"))
        {
            x0::Call c(a, L"K2_GetComponentsByClass");
            c.o(L"ComponentClass", cls);
            if (c.run())
            {
                for (const x0::Ref &comp : c.rarr())
                {
                    if (!comp.valid())
                        continue;
                    NamedRef n;
                    n.name = x0::obj_name(comp);
                    n.ref = to_s(comp);
                    out.push_back(std::move(n));
                }
                return;
            }
        }
        if (comp_class[0] == '/') // all_of() takes short class names, not /Script paths
            return;
        for (const x0::Ref &c : x0::all_of(W(comp_class).c_str(), 0.5))
        {
            x0::Ref own = x0::call_o(c, L"GetOwner");
            if (!own.valid() || !own.same(a))
                continue;
            NamedRef n;
            n.name = x0::obj_name(c);
            n.ref = to_s(c);
            out.push_back(std::move(n));
        }
    }
    bool set_anim_door_state(Ref actor, const char *comp_prop, int value) override
    {
        x0::Ref a = to_x(actor);
        x0::Ref comp;
        if (!a.valid() || !x0::prop<x0::Ref>(a, comp_prop, comp) || !comp.valid())
            return false;
        x0::Ref ai = x0::call_o(comp, L"GetAnimInstance");
        if (!ai.valid())
            return false;
        uint8_t u8;
        if (x0::prop<uint8_t>(ai, "DoorState", u8))
            return x0::prop_set<uint8_t>(ai, "DoorState", (uint8_t)value);
        return false;
    }
    void flush_out() override
    {
        x0::io_urgent("world");
    }
    void flush_out_p0() override
    {
        x0::io_urgent_p0("world");
    }
    void note_anom_quiet(double x, double y, double r, double until) override
    {
        m01::note_anom_quiet(x, y, r, until);
    }
    bool quest_obj(Ref r) override
    {
        x0::Ref x = to_x(r);
        return x.valid() && s2m_qobj_is_objective(x);
    }
    uint64_t actor_addr(Ref r) override
    {
        x0::Ref x = to_x(r);
        return x.valid() ? x.address() : 0;
    }
    bool near_local_bolt(const Vec3 &q, double radius) override
    {
        double th = m01::last_th_at();
        if (th <= 0 || x0::now() - th > 6.0)
            return false;
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref pw;
        if (pc.valid())
            x0::prop<x0::Ref>(pc, "Pawn", pw);
        static constexpr const wchar_t *kCls[2] = {L"Bolt", L"BP_Bolt_C"};
        const double r2 = radius * radius;
        for (const x0::Ref &b : x0::all_of_any(kCls, 2, 0.1))
        {
            if (!b.valid())
                continue;
            if (pw.valid() || pc.valid())
            {
                x0::Ref own = x0::call_o(b, L"GetOwner");
                if (!own.valid())
                    own = x0::call_o(b, L"GetInstigator");
                if (own.valid() && !(pw.valid() && own.same(pw)) && !(pc.valid() && own.same(pc)))
                    continue;
            }
            x0::Vec3 v;
            if (!x0::call_v(b, L"K2_GetActorLocation", v))
                continue;
            double dx = v.x - q.x, dy = v.y - q.y, dz = v.z - q.z;
            if (dx * dx + dy * dy + dz * dz <= r2)
                return true;
        }
        return false;
    }
    void clicker_cache_invalidate() override
    {
        clickerNs_.reset();
        clickerEv_.reset();
        clickerPawn_.reset();
        clickerWorld_.reset();
        anomShapeCache_.clear();
        anomShapeEpoch_ = 0;
    }
    void clicker_cache_assets(Ref ns, Ref ev) override
    {
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref pw;
        if (!pc.valid() || !x0::prop<x0::Ref>(pc, "Pawn", pw) || !pw.valid())
            return;
        x0::Ref w = x0::first_of(L"World");
        if (!w.valid())
            return;
        x0::Ref xns = to_x(ns);
        x0::Ref xev = to_x(ev);
        clickerNs_ = xns.valid() ? xns : x0::Ref{};
        clickerEv_ = xev.valid() ? xev : x0::Ref{};
        clickerPawn_ = pw;
        clickerWorld_ = w;
    }
    bool clicker_play_cached(const Vec3 &loc, bool &fxOk, bool &sfxOk) override
    {
        fxOk = false;
        sfxOk = false;
        x0::Ref pc = x0::first_of(L"PlayerController");
        x0::Ref pw;
        if (!pc.valid() || !x0::prop<x0::Ref>(pc, "Pawn", pw) || !pw.valid())
        {
            clicker_cache_invalidate();
            return false;
        }
        x0::Ref w = x0::first_of(L"World");
        if (!w.valid() || !pw.same(clickerPawn_) || !w.same(clickerWorld_))
        {
            clicker_cache_invalidate();
            return false;
        }
        if ((clickerNs_.raw && !clickerNs_.valid()) || (clickerEv_.raw && !clickerEv_.valid()))
        {
            clicker_cache_invalidate();
            return false;
        }
        const bool hasNs = clickerNs_.valid();
        const bool hasEv = clickerEv_.valid();
        if (!hasNs && !hasEv)
            return false;
        x0::Vec3 pp;
        if (!x0::call_v(pw, L"K2_GetActorLocation", pp))
            return false;
        const double dx = loc.x - pp.x, dy = loc.y - pp.y, dz = loc.z - pp.z;
        if (dx * dx + dy * dy + dz * dz > 4500.0 * 4500.0)
            return false;
        if (hasNs)
        {
            x0::Ref lib = x0::find_path(L"/Script/Niagara.Default__NiagaraFunctionLibrary");
            if (lib.valid())
            {
                x0::Call c(lib, L"SpawnSystemAtLocation");
                c.o(L"WorldContextObject", pw)
                    .o(L"SystemTemplate", clickerNs_)
                    .v(L"Location", x0::Vec3{loc.x, loc.y, loc.z})
                    .r(L"Rotation", x0::Rot{})
                    .v(L"Scale", x0::Vec3{1, 1, 1})
                    .b(L"bAutoDestroy", true)
                    .b(L"bAutoActivate", true)
                    .i(L"PoolingMethod", 0)
                    .b(L"bPreCullCheck", true);
                fxOk = c.run();
            }
        }
        if (hasEv)
        {
            x0::Ref ak = x0::find_path(L"/Script/AkAudio.Default__AkGameplayStatics");
            if (ak.valid())
            {
                x0::Call c(ak, L"PostEventAtLocation");
                c.o(L"AkEvent", clickerEv_)
                    .v(L"Location", x0::Vec3{loc.x, loc.y, loc.z})
                    .r(L"Orientation", x0::Rot{})
                    .o(L"WorldContextObject", pw);
                sfxOk = c.run();
            }
        }
        return true;
    }
    std::string brk_event(Ref r) override
    {
        x0::Ref x = to_x(r);
        return x.valid() ? x0::find_brk_event(x) : std::string();
    }
    bool anom_shape_bounds(Ref r, int &out_r, int &out_h) override
    {
        const uint64_t ep = x0::local_world_epoch();
        if (ep != anomShapeEpoch_)
        {
            anomShapeCache_.clear();
            anomShapeEpoch_ = ep;
        }
        x0::Ref a = to_x(r);
        if (!a.valid())
            return false;
        std::string cls = x0::class_name(a);
        if (!cls.empty())
        {
            auto it = anomShapeCache_.find(cls);
            if (it != anomShapeCache_.end())
            {
                if (!it->second.first)
                    return false;
                out_r = it->second.second.first;
                out_h = it->second.second.second;
                return true;
            }
        }
        double bestR = 0.0, bestH = 0.0;
        bool found = false;
        x0::Ref k = x0::find_path(L"/Script/Engine.ShapeComponent");
        if (k.valid())
        {
            x0::Call call(a, L"K2_GetComponentsByClass");
            call.o(L"ComponentClass", k);
            if (call.run())
            {
                for (const x0::Ref &c : call.rarr())
                {
                    if (!c.valid())
                        continue;
                    if (x0::is_a(c, L"SphereComponent"))
                    {
                        double rad = x0::call_d(c, L"GetScaledSphereRadius", 0.0);
                        if (std::isfinite(rad) && rad > 1.0)
                        {
                            bestR = std::max(bestR, rad);
                            bestH = std::max(bestH, rad);
                            found = true;
                        }
                    }
                    else if (x0::is_a(c, L"CapsuleComponent"))
                    {
                        double rad = x0::call_d(c, L"GetScaledCapsuleRadius", 0.0);
                        double hh = x0::call_d(c, L"GetScaledCapsuleHalfHeight", 0.0);
                        if (std::isfinite(rad) && rad > 1.0 && std::isfinite(hh) && hh > 1.0)
                        {
                            bestR = std::max(bestR, rad);
                            bestH = std::max(bestH, hh);
                            found = true;
                        }
                    }
                    else if (x0::is_a(c, L"BoxComponent"))
                    {
                        x0::Vec3 ext{};
                        if (x0::call_v(c, L"GetScaledBoxExtent", ext) && std::isfinite(ext.x) && std::isfinite(ext.y) &&
                            std::isfinite(ext.z))
                        {
                            double rad = std::max(std::fabs(ext.x), std::fabs(ext.y));
                            double hh = std::fabs(ext.z);
                            if (rad > 1.0 && hh > 1.0)
                            {
                                bestR = std::max(bestR, rad);
                                bestH = std::max(bestH, hh);
                                found = true;
                            }
                        }
                    }
                }
            }
        }
        if (!found)
        {
            if (!cls.empty())
                anomShapeCache_.emplace(cls, std::make_pair(false, std::make_pair(0, 0)));
            return false;
        }
        out_r = (int)std::lround(std::clamp(bestR, 50.0, 1200.0));
        out_h = (int)std::lround(std::clamp(bestH, 20.0, 800.0));
        if (!cls.empty())
            anomShapeCache_.emplace(cls, std::make_pair(true, std::make_pair(out_r, out_h)));
        return true;
    }
};

XEnv g_env;
std::unique_ptr<World> g_world;

// Native anomaly hooks (binary-verified on Stalker2-Win64-Shipping.exe)
constexpr uintptr_t kClickerSetParticleState = 0x06c4c73a;
constexpr uintptr_t kAnomalyOnActivation = 0x033944c6;
constexpr uintptr_t kAnomalyOnActive = 0x03119d6c;

const uint8_t kClickerPro[24] = {
    0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x4C,
    0x89, 0xC6, 0x48, 0x89, 0xD3, 0x48, 0x89, 0xCF, 0x48, 0x8B, 0x05, 0x6B,
};
const uint8_t kAnomActPro[24] = {
    0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0x48, 0x8B, 0x15, 0x73,
    0x77, 0xF3, 0x06, 0xE8, 0xC8, 0x7C, 0xD4, 0xFE, 0x48, 0x8B, 0x0E, 0x4C,
};
const uint8_t kAnomActivePro[24] = {
    0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE, 0x48, 0x8B, 0x15, 0xDD,
    0x1E, 0x1B, 0x07, 0xE8, 0x22, 0x24, 0xFC, 0xFE, 0x48, 0x8B, 0x0E, 0x4C,
};

enum class AnomHookKind : uint8_t
{
    Clicker = 0,
    Activation = 1,
    Active = 2,
};

struct AnomHookEv
{
    uint64_t actor = 0;
    double x = 0;
    double y = 0;
    double z = 0;
    AnomHookKind kind = AnomHookKind::Clicker;
};

constexpr size_t kAnomQCap = 64;
std::mutex g_anomQMu;
std::vector<AnomHookEv> g_anomQ;
std::atomic<bool> g_anomQHas{false};
std::atomic<int> g_anomHookDrop{0};
std::atomic<bool> g_anomHooksLive{false};
std::atomic<bool> g_anomSyncOn{false};
x0::Flag F_anomsync("anomsync", int64_t(0));

using ClickerSetStateFn = void(__fastcall *)(void *p, void *ns, void *sfx, uint8_t bExploding);
using AnomalyStateFn = void(__fastcall *)(void *anomalyActor);

uint64_t g_anomClickerTramp = 0;
uint64_t g_anomActTramp = 0;
uint64_t g_anomActiveTramp = 0;
x0::hot::Detour *g_anomClickerDet = nullptr;
x0::hot::Detour *g_anomActDet = nullptr;
x0::hot::Detour *g_anomActiveDet = nullptr;
bool g_anomHooksTried = false;

double g_anomStatAt = 0;
World::AnomStats g_anomStatPrev{};
int g_anomDropPrev = 0;

bool read_clicker_loc_seh(void *p, double &x, double &y, double &z)
{
    if (!p || reinterpret_cast<uintptr_t>(p) < 0x10000)
        return false;
    __try
    {
        void *comp = *reinterpret_cast<void *const *>(reinterpret_cast<const uint8_t *>(p) + 0x10);
        if (!comp || reinterpret_cast<uintptr_t>(comp) < 0x10000)
            return false;
        const double *loc = reinterpret_cast<const double *>(reinterpret_cast<const uint8_t *>(comp) + 0x1F0);
        x = loc[0];
        y = loc[1];
        z = loc[2];
        return true;
    }
    __except (NOLA_SEH_FILTER(__func__))
    {
        return false;
    }
}

void anom_q_push(const AnomHookEv &ev)
{
    std::lock_guard<std::mutex> lk(g_anomQMu);
    if (g_anomQ.size() >= kAnomQCap)
    {
        g_anomHookDrop.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    g_anomQ.push_back(ev);
    g_anomQHas.store(true, std::memory_order_release);
}

void __fastcall clicker_set_state_detour(void *p, void *ns, void *sfx, uint8_t bExploding)
{
    bool captured = false;
    double x = 0, y = 0, z = 0;
    if (bExploding != 0 && g_anomHooksLive.load(std::memory_order_acquire) &&
        g_anomSyncOn.load(std::memory_order_relaxed))
    {
        if (read_clicker_loc_seh(p, x, y, z) && std::isfinite(x) && std::isfinite(y) && std::isfinite(z))
            captured = true;
    }
    reinterpret_cast<ClickerSetStateFn>(g_anomClickerTramp)(p, ns, sfx, bExploding);
    if (captured && g_anomHooksLive.load(std::memory_order_acquire))
        anom_q_push(AnomHookEv{0, x, y, z, AnomHookKind::Clicker});
}

void __fastcall anom_activation_detour(void *anomalyActor)
{
    reinterpret_cast<AnomalyStateFn>(g_anomActTramp)(anomalyActor);
    if (anomalyActor && g_anomHooksLive.load(std::memory_order_acquire) && g_anomSyncOn.load(std::memory_order_relaxed))
    {
        anom_q_push(AnomHookEv{reinterpret_cast<uint64_t>(anomalyActor), 0, 0, 0, AnomHookKind::Activation});
    }
}

void __fastcall anom_active_detour(void *anomalyActor)
{
    reinterpret_cast<AnomalyStateFn>(g_anomActiveTramp)(anomalyActor);
    if (anomalyActor && g_anomHooksLive.load(std::memory_order_acquire) && g_anomSyncOn.load(std::memory_order_relaxed))
    {
        anom_q_push(AnomHookEv{reinterpret_cast<uint64_t>(anomalyActor), 0, 0, 0, AnomHookKind::Active});
    }
}

void anom_install_native_hooks()
{
    if (g_anomHooksTried)
        return;
    g_anomHooksTried = true;
    uint8_t *base = reinterpret_cast<uint8_t *>(GetModuleHandleW(nullptr));
    if (!base)
    {
        x0::log("world.anom_hooks ok=0 why=no_base clicker=0 act=0 active=0");
        return;
    }
    const bool bcOk = bchk::ident_ok(base);
    const bool sigC = eq_seh(base + kClickerSetParticleState, kClickerPro, sizeof kClickerPro);
    const bool sigAct = eq_seh(base + kAnomalyOnActivation, kAnomActPro, sizeof kAnomActPro);
    const bool sigActive = eq_seh(base + kAnomalyOnActive, kAnomActivePro, sizeof kAnomActivePro);
    if (sigC)
    {
        g_anomClickerDet =
            new x0::hot::Detour(reinterpret_cast<uint64_t>(base + kClickerSetParticleState),
                                reinterpret_cast<uint64_t>(&clicker_set_state_detour), &g_anomClickerTramp);
        if (!g_anomClickerDet->hook())
        {
            delete g_anomClickerDet;
            g_anomClickerDet = nullptr;
            g_anomClickerTramp = 0;
        }
    }
    if (sigAct)
    {
        g_anomActDet = new x0::hot::Detour(reinterpret_cast<uint64_t>(base + kAnomalyOnActivation),
                                           reinterpret_cast<uint64_t>(&anom_activation_detour), &g_anomActTramp);
        if (!g_anomActDet->hook())
        {
            delete g_anomActDet;
            g_anomActDet = nullptr;
            g_anomActTramp = 0;
        }
    }
    if (sigActive)
    {
        g_anomActiveDet = new x0::hot::Detour(reinterpret_cast<uint64_t>(base + kAnomalyOnActive),
                                              reinterpret_cast<uint64_t>(&anom_active_detour), &g_anomActiveTramp);
        if (!g_anomActiveDet->hook())
        {
            delete g_anomActiveDet;
            g_anomActiveDet = nullptr;
            g_anomActiveTramp = 0;
        }
    }
    if (g_anomClickerDet || g_anomActDet || g_anomActiveDet)
    {
        g_anomHooksLive.store(true, std::memory_order_release);
        x0::hot::on_shutdown([] {
            g_anomHooksLive.store(false, std::memory_order_release);
            g_anomSyncOn.store(false, std::memory_order_relaxed);
        });
    }
    x0::logf("world.anom_hooks ok=%d buildchk=%s clicker=%d act=%d active=%d sig=%d/%d/%d",
             (g_anomClickerDet || g_anomActDet || g_anomActiveDet) ? 1 : 0, bcOk ? "ok" : "mismatch",
             g_anomClickerDet ? 1 : 0, g_anomActDet ? 1 : 0, g_anomActiveDet ? 1 : 0, sigC ? 1 : 0, sigAct ? 1 : 0,
             sigActive ? 1 : 0);
}

void anom_drain_queue(World *w)
{
    if (!w)
        return;
    if (!g_anomQHas.load(std::memory_order_acquire))
        return;
    std::vector<AnomHookEv> batch;
    {
        std::lock_guard<std::mutex> lk(g_anomQMu);
        if (g_anomQ.empty())
        {
            g_anomQHas.store(false, std::memory_order_release);
            return;
        }
        batch.swap(g_anomQ);
        g_anomQHas.store(false, std::memory_order_release);
    }
    if (F_anomsync.i() != 1)
        return;
    for (const AnomHookEv &ev : batch)
    {
        switch (ev.kind)
        {
        case AnomHookKind::Clicker:
            w->anom_clicker_hit(Vec3{ev.x, ev.y, ev.z});
            break;
        case AnomHookKind::Activation: {
            x0::Ref actor = x0::Ref::addr(ev.actor);
            if (!actor.valid() || !x0::is_a(actor, L"Anomaly"))
                continue;
            Ref s = g_env.to_s(actor);
            if (s)
                w->anom_on_activate(s, "OnActivationStateStarted", false);
            break;
        }
        case AnomHookKind::Active: {
            x0::Ref actor = x0::Ref::addr(ev.actor);
            if (!actor.valid() || !x0::is_a(actor, L"Anomaly"))
                continue;
            Ref s = g_env.to_s(actor);
            if (s)
                w->anom_on_activate(s, "OnActiveStateStarted", true);
            break;
        }
        }
    }
}

void anom_diag_summary(const World *w)
{
    if (!w || F_anomsync.i() != 1)
        return;
    double now = x0::now();
    if (g_anomStatAt <= 0)
    {
        g_anomStatAt = now;
        return;
    }
    if (now - g_anomStatAt < 10.0)
        return;
    g_anomStatAt = now;
    const World::AnomStats &cur = w->anom_stats();
    const int curDrop = g_anomHookDrop.load(std::memory_order_relaxed);
    const int dClickTx = cur.clicker_tx - g_anomStatPrev.clicker_tx;
    const int dClickRx = cur.clicker_rx - g_anomStatPrev.clicker_rx;
    const int dActTx = cur.act_tx - g_anomStatPrev.act_tx;
    const int dActRx = cur.act_rx - g_anomStatPrev.act_rx;
    const int dActiveTx = cur.active_tx - g_anomStatPrev.active_tx;
    const int dAmbSkip = cur.ambient_skip - g_anomStatPrev.ambient_skip;
    const int dNoAsset = cur.no_asset_drop - g_anomStatPrev.no_asset_drop;
    const int dDrop = curDrop - g_anomDropPrev;
    const int dEcho = cur.hook_echo - g_anomStatPrev.hook_echo;
    const int dFar = cur.hook_far - g_anomStatPrev.hook_far;
    const int dMiss = cur.rx_miss - g_anomStatPrev.rx_miss;
    const int dPeer = cur.hook_peer - g_anomStatPrev.hook_peer;
    const int dFarNp = cur.hook_far_nopeer - g_anomStatPrev.hook_far_nopeer;
    const int dBubPeer = cur.bubble_peer - g_anomStatPrev.bubble_peer;
    g_anomStatPrev = cur;
    g_anomDropPrev = curDrop;
    if ((dClickTx | dClickRx | dActTx | dActRx | dActiveTx | dAmbSkip | dNoAsset | dDrop | dEcho | dFar | dMiss |
         dPeer | dFarNp | dBubPeer) == 0)
        return;
    x0::logf("world.anom_stat10 clicker_tx=%d clicker_rx=%d act_tx=%d act_rx=%d active_tx=%d ambient_skip=%d "
             "no_asset_drop=%d hook_drop=%d echo=%d far=%d far_nopeer=%d peer=%d bubble_peer=%d miss=%d",
             dClickTx, dClickRx, dActTx, dActRx, dActiveTx, dAmbSkip, dNoAsset, dDrop, dEcho, dFar, dFarNp, dPeer,
             dBubPeer, dMiss);
}
} // namespace

#if defined(S2X_DEVCMD)
namespace s2m_world_cen
{
void census(std::vector<s2m::World::CenRow> &out)
{
    if (g_world)
        g_world->census(out);
}
} // namespace s2m_world_cen
#endif

namespace s2m
{
std::vector<std::string> world_export_dobj_broken()
{
    return g_world ? g_world->export_dobj_broken() : std::vector<std::string>{};
}

void world_peer_shot(int view, double pitchDeg, double yawDeg)
{
    if (!g_world || view < 0 || view >= x0::views())
        return;
    const x0::Snap &s = x0::remote(view);
    if (!s.ok || !s.has_pos || !std::isfinite(pitchDeg) || !std::isfinite(yawDeg))
        return;
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    const double p = pitchDeg * kDeg, y = yawDeg * kDeg;
    // The wire carries the shooter's aim only; the pose snapshot places the eye (same offset the tracer uses).
    g_world->anom_peer_shot(Vec3{s.x, s.y, s.z + x0::fd("wstreye", 64)},
                            Vec3{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)});
}

void world_restore_dobj_broken(const std::vector<std::string> &keys)
{
    if (g_world)
        g_world->restore_dobj_broken(keys);
}

uint64_t world_digest()
{
    return g_world ? g_world->digest() : 0;
}
} // namespace s2m

X0_MODULE(world)
{
    g_world = std::make_unique<World>(g_env);
    World *w = g_world.get();
    w->set_use_deny([](Ref hit, const std::string &key) {
        x0::Ref x = g_env.to_x(hit);
        return x.valid() && s2m_lock::use_deny(x, key);
    });
    x0::hook(x0::Mod::world, L"/Script/Stalker2.DestructibleObject:StartDestructActions", false,
             [w](const x0::Ref &self) {
                 if (!x0::port(x0::Mod::world) || self.idx < 0 || !self.raw)
                     return;
                 s2m::Ref s = g_env.to_s(self);
                 if (self.valid())
                     s2m::dobj_hook_pre(w, s);
                 else
                     s2m::dobj_hook_notify(w, true, s);
             });
    x0::hook(x0::Mod::world, L"/Script/Stalker2.DestructibleObject:StartDestructActions", true,
             [w](const x0::Ref &self) {
                 if (!x0::port(x0::Mod::world) || self.idx < 0 || !self.raw)
                     return;
                 s2m::dobj_hook_notify(w, true, g_env.to_s(self));
             });
    // A held-off wanderer copy must get its own movement back before this build is unloaded.
    x0::hot::on_shutdown([w] { w->anom_roam_release_all("shutdown"); });
    x0::every(
        x0::Mod::world, "worldAnomDrain", x0::Rate::frame,
        [w] {
            if (!x0::port(x0::Mod::world))
                return;
            anom_install_native_hooks();
            anom_drain_queue(w);
        },
        -10);
    x0::every(x0::Mod::world, "worldFrame", x0::Rate::frame, [w] {
        if (!x0::port(x0::Mod::world))
        {
            w->anom_roam_release_all("port_off");
            return;
        }
        anom_drain_queue(w);
        w->frame();
    });
    x0::every(x0::Mod::world, "worldT100", x0::Rate::t100, [w] {
        X0_ASSERT_GAME_THREAD_AT("world.t100");
        const bool portOn = x0::port(x0::Mod::world);
        g_anomSyncOn.store(portOn && F_anomsync.i() == 1, std::memory_order_relaxed);
        if (!portOn)
            return;
        static bool dobjHookArmed = false;
        static double dobjHookCheckAt = -1e9;
        if (!dobjHookArmed)
        {
            const double now = x0::now();
            if (now - dobjHookCheckAt >= 1.0)
            {
                dobjHookCheckAt = now;
                if (x0::find_path(L"/Script/Stalker2.DestructibleObject").valid())
                {
                    dobjHookArmed = true;
                    s2m::dobj_hook_notify(w, true, s2m::Ref{});
                    x0::log("world.dobj_hook ok=1 fn=DestructibleObject:StartDestructActions fallback_scan_s=5.0 "
                            "fallback_poll_s=1.0");
                }
            }
        }
        anom_install_native_hooks();
        anom_drain_queue(w);
        static uint64_t lastIxSeq = 0;
        std::string ixActor;
        const uint64_t ixSeq = s2m_ixtap::peek(ixActor);
        if (ixSeq != 0 && ixSeq != lastIxSeq)
        {
            lastIxSeq = ixSeq;
            w->note_ixtap(x0::now(), ixActor);
        }
        w->tick100();
        anom_diag_summary(w);
    });
    x0::every(x0::Mod::world, "worldPrune", x0::Rate::t1000, [] { g_env.prune(); });
    x0::own_tag(x0::Mod::world, "O", [w] { return w->out_o(); });
    x0::on_tag_view(x0::Mod::world, "O", [w](std::string_view v, const x0::Snap &, int) {
        if (!v.empty() && x0::port(x0::Mod::world))
            w->door_tick();
    });
    x0::own_tag(x0::Mod::world, "Z", [w] { return w->out_z(); });
    x0::on_tag_view(x0::Mod::world, "Z", [w](std::string_view v, const x0::Snap &, int) {
        if (!v.empty() && x0::port(x0::Mod::world))
            w->dobj_rx();
    });
    x0::own_tag(x0::Mod::world, "P", [w] { return w->out_p(); });
    x0::own_tag(x0::Mod::world, "QO", [w] { return w->out_qo(); });
    x0::own_tag(x0::Mod::world, "AN", [w] { return w->out_an(); });
    x0::on_tag_view(x0::Mod::world, "AN", [w](std::string_view v, const x0::Snap &, int) {
        if (!v.empty() && x0::port(x0::Mod::world))
            w->anom_frame_rx();
    });
    x0::own_tag(x0::Mod::world, "AA", [w] { return w->out_aa(); });
    x0::on_tag_view(x0::Mod::world, "AA", [w](std::string_view v, const x0::Snap &, int) {
        if (!v.empty() && x0::port(x0::Mod::world))
            w->aa_frame_rx();
    });
    x0::status(x0::Mod::world, [w] {
        return w->status() + " anom.hdrop=" + std::to_string(g_anomHookDrop.load(std::memory_order_relaxed));
    });
}
