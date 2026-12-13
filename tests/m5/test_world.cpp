#include "../../src/s2m_world.h"

namespace s2m
{
void dobj_hook_notify(const World *w, bool armed, Ref actor);
void dobj_hook_pre(const World *w, Ref actor);
} // namespace s2m

namespace s2m_quest
{
bool is_hub_autodoor_node_sid(std::string_view sid);
} // namespace s2m_quest

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace s2m;

namespace
{

std::vector<std::string> toks(const std::string &line)
{
    std::vector<std::string> t;
    std::istringstream is(line);
    std::string w;
    while (is >> w)
        t.push_back(w);
    return t;
}

std::string str_num(double v)
{
    char b[64];
    std::snprintf(b, sizeof b, "%g", v);
    return b;
}

struct Obj
{
    std::string id, cls, kind;
    std::vector<std::string> anc;
    bool has_pos = false;
    Vec3 pos;
    double sc[3] = {1, 1, 1};
    bool dead = false;
    bool asset = false;
    bool listed = false;
    std::map<std::string, bool> pb;
    bool has_phase = false;
    int phase = 0;
    std::map<std::string, int> comps;
    int owner = -1;
    std::string fname;
    double yaw = 0;
    int mesh = -1;
    bool vis = false;
    int anim = -1;
    int doorstate = 1;
    std::map<std::string, std::string> fns;
    long addr = 0;
    // Anomaly / arch-anomaly test state.
    bool act = false;        // Niagara IsActive
    double fa = 0, fb = 0;   // GetTimeAlpha / GetScaleAlpha
    int seqframes = 0;       // GetPlaybackPositionInFrames
    float tick_iv = 2.0f;    // PrimaryActorTick.TickInterval
    bool has_tick_iv = true; // engine exposes the interval for this actor
    bool tick_en = true;     // AActor tick enabled (SetActorTickEnabled)
};

static const std::map<std::string, std::set<std::string>> &methods()
{
    static const std::map<std::string, std::set<std::string>> m = {
        {"door", {"ForceOpenDoor", "ForceCloseDoor"}},
        {"inter", {"SetEnabled", "Toggle", "StateChange", "IsEnabled", "SetBroken", "PauseSkeletalComponent"}},
        {"lamp",
         {"SetEnabled", "Toggle", "StateChange", "IsEnabled", "SetBroken", "PauseSkeletalComponent", "LightOn",
          "LightOff"}},
        {"destr", {"StartDestructActions", "SetActorHiddenInGame", "SetActorEnableCollision"}},
        {"anom",
         {"ForceActivateOnce", "SetTimeAlpha", "SetScaleAlpha", "GetTimeAlpha", "GetScaleAlpha",
          "SetTeleportationEnabled", "SetActorTickInterval", "SetActorTickEnabled"}},
        {"comp", {"SetInteractionActive", "IsVisible", "IsActive", "Activate"}},
        {"seq", {"GetPlaybackPositionInFrames", "SetPlaybackPositionInFrames", "GetSequencePlayer"}},
        {"meshcomp", {"SetStaticMesh", "SetSimulatePhysics"}},
    };
    return m;
}

class FakeEnv : public Env
{
  public:
    std::vector<Obj> objs;
    std::map<std::string, double> flags;
    std::map<std::string, std::string> remotes;
    std::vector<std::string> trace;
    std::string datadir;
    double t = 0;
    bool host = true;
    bool has_gate = true;
    std::string gate_key = "k1";
    bool gate_open = true;
    std::string level;
    bool has_level = false;
    int sessions = 1;
    bool loopback = false;
    int nviews = 1;
    std::map<int, std::map<std::string, std::string>> vrem;
    std::map<int, int> vsess;
    std::set<int> vloop;
    int pawn = -1;
    bool pawn_set = true;
    long pawn_id = 0;
    double shot_at = -1e9;
    std::vector<Vec3> peers;
    std::set<std::string> deny;
    std::map<std::string, int> assets;
    int flushes = 0;
    int p0_flushes = 0;
    int list_calls = 0;
    int loc_calls = 0;
    int pawn_calls = 0;
    int leaf_reads = 0;
    int keyfix_reads = 0;
    std::map<std::string, std::string> kill_on_call; // object id -> object id that dies when the first one is called
    std::vector<std::string> quiets;

    void rec(const std::string &s)
    {
        trace.push_back(s);
    }

    int add(const std::string &id, const std::string &cls, const std::vector<std::string> &anc, const std::string &kind)
    {
        Obj o;
        o.id = id;
        o.cls = cls;
        o.anc = anc;
        o.kind = kind;
        o.addr = 1001 + (long)objs.size();
        objs.push_back(o);
        return (int)objs.size() - 1;
    }
    int find(const std::string &id) const
    {
        for (size_t i = 0; i < objs.size(); ++i)
            if (objs[i].id == id)
                return (int)i;
        return -1;
    }
    Obj *get(Ref r)
    {
        if (r.idx < 0 || r.idx >= (int)objs.size())
            return nullptr;
        return &objs[(size_t)r.idx];
    }
    Obj *live(Ref r)
    {
        Obj *o = get(r);
        return (o && !o->dead) ? o : nullptr;
    }
    static Ref ref(int i)
    {
        Ref r;
        r.idx = i;
        r.ser = 1;
        return r;
    }

    double now() override
    {
        return t;
    }
    double flag(const char *name, double def) override
    {
        if (std::strcmp(name, "keyfix") == 0)
            ++keyfix_reads;
        auto it = flags.find(name);
        return it == flags.end() ? def : it->second;
    }
    bool is_host() override
    {
        return host;
    }
    void log(const std::string &line) override
    {
        rec("LOG " + line);
    }
    bool remote(const char *tag, std::string &out) override
    {
        auto it = remotes.find(tag);
        if (it == remotes.end())
            return false;
        out = it->second;
        return true;
    }
    bool peer_loopback() override
    {
        return loopback;
    }
    int peer_sessions() override
    {
        return sessions;
    }
    int views() override
    {
        return nviews;
    }
    bool remote_view(const char *tag, std::string &out, int view) override
    {
        if (view == 0)
            return remote(tag, out);
        auto v = vrem.find(view);
        if (v == vrem.end())
            return false;
        auto it = v->second.find(tag);
        if (it == v->second.end())
            return false;
        out = it->second;
        return true;
    }
    int view_sessions(int view) override
    {
        if (view == 0)
            return sessions;
        auto it = vsess.find(view);
        return it == vsess.end() ? 0 : it->second;
    }
    bool view_loopback(int view) override
    {
        return view == 0 ? loopback : vloop.count(view) > 0;
    }
    bool local_pawn(Vec3 &pos, int64_t &id) override
    {
        ++pawn_calls;
        if (!pawn_set || pawn < 0)
            return false;
        Obj *o = live(ref(pawn));
        if (!o)
            return false;
        pos = o->pos;
        id = pawn_id;
        return true;
    }
    bool gate(std::string &key, bool &open) override
    {
        if (!has_gate)
            return false;
        key = gate_key;
        open = gate_open;
        return true;
    }
    bool level_name(std::string &out) override
    {
        if (!has_level)
            return false;
        out = level;
        return true;
    }
    bool read_data(const char *name, std::string &out) override
    {
        std::ifstream f(datadir + "/" + name, std::ios::binary);
        if (!f)
            return false;
        std::stringstream ss;
        ss << f.rdbuf();
        out = ss.str();
        return true;
    }
    std::string brk_event(Ref r) override
    {
        Obj *o = live(r);
        if (!o)
            return {};
        if (o->cls == "BP_Trap_Grenade_C" || o->cls == "BP_Trap_Shotgun_C")
            return {};
        if (o->cls == "BP_Wire_C")
            return "BndEvt__BP_trap_wire_SignalReceiver_Deactivation_K2Node_ComponentBoundEvent_4_"
                   "SignalReceiverComponentReceiveSignature__DelegateSignature";
        if (o->cls == "BP_Padlock_Prototype_01_C" || o->cls == "BP_Padlock_Prototype_02_C")
            return "BndEvt__BP_Padlock_Prototype_01_DamageInteractable_K2Node_ComponentBoundEvent_0_"
                   "OnDamageAccumulated__DelegateSignature";
        return {};
    }
    void list_class(const char *cls, std::vector<Ref> &out) override
    {
        out.clear();
        ++list_calls;
        for (size_t i = 0; i < objs.size(); ++i)
        {
            const Obj &o = objs[i];
            if (!o.listed)
                continue;
            bool hit = o.cls == cls;
            for (auto &a : o.anc)
                if (a == cls)
                    hit = true;
            if (hit)
                out.push_back(ref((int)i));
        }
    }
    bool valid(Ref r) override
    {
        return live(r) != nullptr;
    }
    bool location(Ref r, Vec3 &out) override
    {
        ++loc_calls;
        Obj *o = live(r);
        if (!o || !o->has_pos)
            return false;
        out = o->pos;
        return true;
    }
    bool set_location(Ref r, const Vec3 &pos) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        o->has_pos = true;
        o->pos = pos;
        rec("SETLOC " + o->id + " " + str_num(pos.x) + "," + str_num(pos.y) + "," + str_num(pos.z));
        return true;
    }
    bool set_component_location(Ref r, const Vec3 &pos) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        o->has_pos = true;
        o->pos = pos;
        rec("SETCOMPLOC " + o->id + " " + str_num(pos.x) + "," + str_num(pos.y) + "," + str_num(pos.z));
        return true;
    }
    std::string full_name(Ref r) override
    {
        Obj *o = live(r);
        if (!o)
            return std::string();
        if (o->asset)
            return "Asset " + o->id;
        return o->cls + " /Game/Test." + o->id;
    }
    std::string class_name(Ref r) override
    {
        Obj *o = live(r);
        return o ? o->cls : std::string();
    }
    bool class_chain_has(Ref r, const char *cls, int depth) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        std::vector<std::string> seq;
        seq.push_back(o->cls);
        for (auto &a : o->anc)
            seq.push_back(a);
        for (int i = 0; i < depth && i < (int)seq.size(); ++i)
            if (seq[(size_t)i] == cls)
                return true;
        return false;
    }
    bool prop_bool(Ref r, const char *prop, bool &out) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        auto it = o->pb.find(prop);
        if (it == o->pb.end())
            return false;
        out = it->second;
        return true;
    }
    bool prop_obj(Ref r, const char *prop, Ref &out) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        auto it = o->comps.find(prop);
        if (it == o->comps.end())
            return false;
        out = ref(it->second);
        return true;
    }
    bool call_vec(Ref r, const char *fn, Vec3 &out) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        std::string f = fn;
        if (f == "K2_GetComponentRotation" && o->kind == "leaf")
        {
            ++leaf_reads;
            out = {0, o->yaw, 0};
            return true;
        }
        if (f == "GetActorScale3D")
        {
            out = {o->sc[0], o->sc[1], o->sc[2]};
            return true;
        }
        if (f == "K2_GetComponentLocation" && o->has_pos)
        {
            out = o->pos;
            return true;
        }
        return false;
    }
    bool call_bool(Ref r, const char *fn, bool &out) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        std::string f = fn;
        if (f == "IsVisible" && o->kind == "light")
        {
            out = o->vis;
            return true;
        }
        if (f == "IsVisible" && o->kind == "comp")
        {
            out = o->vis;
            return true;
        }
        if (f == "IsActive" && o->kind == "comp")
        {
            out = o->act;
            return true;
        }
        if (f == "IsActorTickEnabled" && o->kind == "anom")
        {
            out = o->tick_en;
            return true;
        }
        if (f == "IsLocked" && o->kind == "door")
        {
            auto it = o->pb.find("bLocked");
            if (it == o->pb.end())
                return false;
            out = it->second;
            return true;
        }
        if (!allowed(*o, f))
            return false;
        rec("CALL " + o->id + "." + f + "()");
        if (f == "IsEnabled")
        {
            auto it = o->pb.find("bEnabled");
            out = it != o->pb.end() && it->second;
            return true;
        }
        return false;
    }
    bool call_int(Ref r, const char *fn, int &out) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        if (std::string(fn) == "GetCurrentPhaseIndex" && o->has_phase)
        {
            out = o->phase;
            return true;
        }
        if (std::string(fn) == "GetPlaybackPositionInFrames" && o->kind == "seq")
        {
            out = o->seqframes;
            return true;
        }
        return false;
    }
    bool call_num(Ref r, const char *fn, double &out) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        std::string f = fn;
        if (f == "GetTimeAlpha")
        {
            out = o->fa;
            return true;
        }
        if (f == "GetScaleAlpha")
        {
            out = o->fb;
            return true;
        }
        return false;
    }
    bool call_obj(Ref r, const char *fn, Ref &out) override
    {
        Obj *o = live(r);
        if (!o || std::string(fn) != "GetSequencePlayer")
            return false;
        auto it = o->comps.find("SequencePlayer");
        if (it == o->comps.end())
            return false;
        out = ref(it->second);
        return true;
    }
    bool actor_tick_interval(Ref r, bool write, float &value) override
    {
        Obj *o = live(r);
        if (!o || !o->has_tick_iv)
            return false;
        if (!write)
        {
            value = o->tick_iv;
            return true;
        }
        o->tick_iv = value;
        rec("TICKINT " + o->id + " " + str_num((double)value));
        return true;
    }
    bool actor_tick_flush(Ref r) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        rec("TICKFLUSH " + o->id);
        return true;
    }
    bool recent_shot(double window) override
    {
        return shot_at > 0 && t - shot_at <= window;
    }
    void remote_players(std::vector<Vec3> &out) override
    {
        out.insert(out.end(), peers.begin(), peers.end());
    }
    std::string anom_reflect(Ref r) override
    {
        Obj *o = live(r);
        if (!o)
            return {};
        std::string s = "chain: " + o->cls;
        for (auto &a : o->anc)
            s += " > " + a;
        return s;
    }
    std::vector<HuntPlayer> hunters;
    bool steer_ok = false;
    bool lever_present = false; // the engine exposes a lever even when the steer attempt itself fails
    int hunt_calls = 0;
    std::vector<std::string> steered;
    void hunt_players(std::vector<HuntPlayer> &out) override
    {
        ++hunt_calls;
        out.insert(out.end(), hunters.begin(), hunters.end());
    }
    bool hunt_lever() override
    {
        return steer_ok || lever_present;
    }
    bool hunt_steer(Ref r, const Vec3 &at) override
    {
        Obj *o = live(r);
        if (!o || !steer_ok)
            return false;
        steered.push_back(o->id + "@" + str_num(at.x) + "," + str_num(at.y) + "," + str_num(at.z));
        return true;
    }

    bool allowed(const Obj &o, const std::string &f) const
    {
        auto m = methods().find(o.kind);
        if (m != methods().end() && m->second.count(f))
            return true;
        if (o.kind == "door" && std::find(o.anc.begin(), o.anc.end(), "InteractableObject") != o.anc.end())
        {
            auto im = methods().find("inter");
            if (im != methods().end() && im->second.count(f))
                return true;
        }
        if ((o.kind == "inter" || o.kind == "lamp") && f.rfind("BndEvt__", 0) == 0)
            return true;
        if (o.kind == "door" && o.pb.count("bLocked") && (f == "LockDoor" || f == "UnlockDoor"))
            return true;
        return o.fns.count(f) > 0;
    }
    static std::string argtext(FakeEnv &e, const Arg &a)
    {
        if (a.kind == Arg::Bool)
            return a.b ? "true" : "false";
        if (a.kind == Arg::Obj)
        {
            Obj *o = e.get(a.o);
            return o ? o->id : "?";
        }
        if (a.kind == Arg::Num)
            return str_num(a.num);
        return "nil";
    }
    bool call(Ref r, const char *fn, const std::vector<Arg> &args) override
    {
        Obj *o = live(r);
        if (!o)
            return false;
        std::string f = fn;
        if (!allowed(*o, f))
            return false;
        // `prop <id> nolever 1`: the engine build exposes no tick control for this actor.
        if (f == "SetActorTickEnabled" && o->pb.count("nolever") && o->pb["nolever"])
            return false;
        std::string a;
        for (size_t i = 0; i < args.size(); ++i)
        {
            if (i)
                a += ',';
            a += argtext(*this, args[i]);
        }
        rec("CALL " + o->id + "." + f + "(" + a + ")");
        auto kc = kill_on_call.find(o->id);
        if (kc != kill_on_call.end())
        {
            const int vi = find(kc->second);
            if (vi >= 0)
                objs[(size_t)vi].dead = true;
        }
        auto fi = o->fns.find(f);
        if (fi != o->fns.end())
        {
            bool cur = o->pb.count("bEnabled") && o->pb["bEnabled"];
            if (fi->second == "toggle")
                o->pb["bEnabled"] = !cur;
            else if (fi->second == "on")
                o->pb["bEnabled"] = true;
            else if (fi->second == "off")
                o->pb["bEnabled"] = false;
            return true;
        }
        bool b0 = !args.empty() && args[0].kind == Arg::Bool && args[0].b;
        // A door with `prop <id> stuck 1` accepts the call but its leaf never moves (driven by other logic).
        const bool stuck = o->pb.count("stuck") && o->pb["stuck"];
        if (f == "ForceOpenDoor")
        {
            auto lf = o->comps.find("FirstLeafMeshComponent");
            if (lf != o->comps.end() && !stuck)
                objs[(size_t)lf->second].yaw = objs[(size_t)lf->second].sc[0] + 90;
        }
        else if (f == "ForceCloseDoor")
        {
            auto lf = o->comps.find("FirstLeafMeshComponent");
            if (lf != o->comps.end() && !stuck)
                objs[(size_t)lf->second].yaw = objs[(size_t)lf->second].sc[0];
        }
        else if (f == "SetEnabled")
            o->pb["bEnabled"] = b0;
        else if (f == "Toggle")
            o->pb["bEnabled"] = !(o->pb.count("bEnabled") && o->pb["bEnabled"]);
        else if (f == "LightOn" || f == "LightOff")
        {
            auto ml = o->comps.find("MainLight");
            if (ml != o->comps.end())
                objs[(size_t)ml->second].vis = (f == "LightOn");
        }
        else if (f == "SetBroken")
            o->pb["bBroken"] = b0;
        else if (f == "LockDoor" || f == "UnlockDoor")
            o->pb["bLocked"] = f == "LockDoor";
        else if (f.rfind("BndEvt__", 0) == 0 && f.find("OnDamageAccumulated") != std::string::npos)
        {
            if (!(o->pb.count("bUnbreakable") && o->pb["bUnbreakable"]))
                o->pb["bBroken"] = true;
        }
        else if (f == "SetActorHiddenInGame")
            o->pb["bHidden"] = b0;
        else if (f == "SetInteractionActive")
            o->pb["bIsInteractionActive"] = b0;
        else if (f == "SetStaticMesh")
            o->mesh = (!args.empty() && args[0].kind == Arg::Obj) ? args[0].o.idx : -1;
        else if (f == "Activate")
            o->act = true;
        else if (f == "SetTimeAlpha" && !args.empty() && args[0].kind == Arg::Num)
            o->fa = args[0].num;
        else if (f == "SetScaleAlpha" && !args.empty() && args[0].kind == Arg::Num)
            o->fb = args[0].num;
        else if (f == "SetPlaybackPositionInFrames" && !args.empty() && args[0].kind == Arg::Num)
            o->seqframes = (int)args[0].num;
        else if (f == "SetTeleportationEnabled")
            o->pb["bTeleportationEnabled"] = b0;
        else if (f == "SetActorTickInterval" && !args.empty() && args[0].kind == Arg::Num)
            o->tick_iv = (float)args[0].num;
        else if (f == "SetActorTickEnabled")
            o->tick_en = b0;
        else if (f.rfind("BndEvt__", 0) == 0 && f.find("InteractSignature") != std::string::npos)
            o->pb["bEnabled"] = !(o->pb.count("bEnabled") && o->pb["bEnabled"]);
        return true;
    }
    MeshRead mesh_name(Ref actor, std::string &out) override
    {
        Obj *a = live(actor);
        if (!a)
            return MeshRead::NoActor;
        auto it = a->comps.find("StaticMeshComponent");
        if (it == a->comps.end())
            return MeshRead::NoComponent;
        Obj &mc = objs[(size_t)it->second];
        if (mc.mesh < 0)
            return MeshRead::NullMesh;
        out = objs[(size_t)mc.mesh].fname;
        return MeshRead::Ok;
    }
    Ref asset(const char *path) override
    {
        std::string p = path;
        if (p.rfind("/Game/", 0) != 0)
            return Ref{};
        auto it = assets.find(p);
        if (it == assets.end())
        {
            int i = add(p, "Asset", {}, "other");
            objs[(size_t)i].asset = true;
            assets[p] = i;
            return ref(i);
        }
        return ref(it->second);
    }
    bool spawn_fx(Ref at, Ref niagara) override
    {
        Obj *n = get(niagara);
        if (!live(at) || !n)
            return false;
        rec("CALL Default__NiagaraFunctionLibrary.SpawnSystemAtLocation(" + n->id + ")");
        return true;
    }
    bool play_sound(Ref at, Ref event) override
    {
        Obj *e = get(event);
        if (!live(at) || !e)
            return false;
        rec("CALL Default__AkGameplayStatics.PostEventAtLocation(" + e->id + ")");
        return true;
    }
    void owned_components(Ref actor, const char *, std::vector<NamedRef> &out) override
    {
        out.clear();
        Obj *a = live(actor);
        if (!a)
            return;
        for (size_t i = 0; i < objs.size(); ++i)
        {
            const Obj &c = objs[i];
            if (c.kind != "comp" || c.dead || c.owner != actor.idx)
                continue;
            out.push_back(NamedRef{c.fname, ref((int)i)});
        }
    }
    bool set_anim_door_state(Ref actor, const char *comp_prop, int value) override
    {
        Obj *a = live(actor);
        if (!a)
            return false;
        auto it = a->comps.find(comp_prop);
        if (it == a->comps.end())
            return false;
        Obj &c = objs[(size_t)it->second];
        if (c.anim < 0)
            return false;
        Obj &an = objs[(size_t)c.anim];
        an.doorstate = value;
        rec("ANIM DoorState=" + std::to_string(value));
        return true;
    }
    void flush_out() override
    {
        ++flushes;
    }
    void flush_out_p0() override
    {
        ++p0_flushes;
        ++flushes;
    }
    void note_anom_quiet(double x, double y, double r, double until) override
    {
        quiets.push_back(str_num(x) + "," + str_num(y) + "," + str_num(r) + "," + str_num(until));
    }
};

std::string sorted_tag(const std::string &s)
{
    if (s.empty())
        return std::string();
    size_t c = s.find(':');
    std::string tag = s.substr(0, c + 1);
    std::string body = s.substr(c + 1);
    std::vector<std::string> items;
    size_t i = 0;
    while (i <= body.size())
    {
        size_t j = body.find('|', i);
        if (j == std::string::npos)
            j = body.size();
        if (j > i)
            items.push_back(body.substr(i, j - i));
        i = j + 1;
    }
    std::sort(items.begin(), items.end());
    std::string r = tag;
    for (size_t k = 0; k < items.size(); ++k)
    {
        if (k)
            r += '|';
        r += items[k];
    }
    return r;
}

struct Runner
{
    FakeEnv env;
    World *w = nullptr;
    int ticks = 0;
    int fails = 0;
    size_t tick_from = 0;
    bool use_deny_set = false;

    void tick()
    {
        tick_from = env.trace.size();
        env.rec("TICK " + std::to_string(++ticks));
        w->frame();
        w->tick100();
        std::string o[5] = {w->out_o(), w->out_z(), w->out_p(), w->out_an(), w->out_aa()};
        for (auto &s : o)
        {
            std::string n = sorted_tag(s);
            if (!n.empty())
                env.rec("OUT " + n);
        }
    }

    bool any_since(const std::string &sub) const
    {
        for (size_t i = tick_from; i < env.trace.size(); ++i)
            if (env.trace[i].find(sub) != std::string::npos)
                return true;
        return false;
    }

    void exec(const std::string &line)
    {
        auto t = toks(line);
        if (t.empty() || t[0][0] == '#')
            return;
        const std::string &c = t[0];
        FakeEnv &e = env;
        auto num = [&](size_t i) { return std::atof(t[i].c_str()); };
        auto idx = [&](size_t i) { return e.find(t[i]); };
        if (c == "role")
            e.host = t[1] == "host";
        else if (c == "flag")
            e.flags[t[1]] = num(2);
        else if (c == "gate")
        {
            e.has_gate = true;
            e.gate_key = t[1];
            e.gate_open = t[2] == "1";
        }
        else if (c == "nogate")
            e.has_gate = false;
        else if (c == "level")
        {
            e.has_level = t[1] != "-";
            e.level = t[1];
        }
        else if (c == "sessions")
            e.sessions = (int)num(1);
        else if (c == "loopback")
            e.loopback = t[1] == "1";
        else if (c == "views")
            e.nviews = (int)num(1);
        else if (c == "vremote")
        {
            int v = (int)num(1);
            if (v == 0)
            {
                if (t[3] == "-")
                    e.remotes.erase(t[2]);
                else
                    e.remotes[t[2]] = t[3];
            }
            else if (t[3] == "-")
                e.vrem[v].erase(t[2]);
            else
                e.vrem[v][t[2]] = t[3];
        }
        else if (c == "vsessions")
        {
            if ((int)num(1) == 0)
                e.sessions = (int)num(2);
            else
                e.vsess[(int)num(1)] = (int)num(2);
        }
        else if (c == "vloopback")
        {
            if (t[2] == "1")
                e.vloop.insert((int)num(1));
            else
                e.vloop.erase((int)num(1));
        }
        else if (c == "time")
            e.t = num(1);
        else if (c == "remote")
        {
            if (t[2] == "-")
                e.remotes.erase(t[1]);
            else
                e.remotes[t[1]] = t[2];
        }
        else if (c == "pawn")
        {
            int i = e.find("PAWN");
            if (i < 0)
            {
                i = e.add("PAWN", "Pawn", {}, "other");
                e.pawn_id = e.objs[(size_t)i].addr;
            }
            e.objs[(size_t)i].has_pos = true;
            e.objs[(size_t)i].pos = {num(1), num(2), num(3)};
            e.pawn = i;
            e.pawn_set = true;
        }
        else if (c == "pawnid")
            e.pawn_id = (long)num(1);
        else if (c == "nopawn")
            e.pawn_set = false;
        else if (c == "obj")
        {
            std::vector<std::string> anc;
            if (t[3] != "-")
            {
                std::string a = t[3];
                size_t i = 0;
                while (i < a.size())
                {
                    size_t j = a.find(',', i);
                    if (j == std::string::npos)
                        j = a.size();
                    anc.push_back(a.substr(i, j - i));
                    i = j + 1;
                }
            }
            int i = e.add(t[1], t[2], anc, t[4]);
            Obj &o = e.objs[(size_t)i];
            if (t[5] != "-")
            {
                o.has_pos = true;
                o.pos = {num(5), num(6), num(7)};
            }
            const std::string &k = t[4];
            if (k != "comp" && k != "leaf" && k != "mesh" && k != "light" && k != "meshcomp" && k != "cdo")
                o.listed = true;
        }
        else if (c == "scale")
        {
            Obj &o = e.objs[(size_t)idx(1)];
            o.sc[0] = num(2);
            o.sc[1] = num(3);
            o.sc[2] = num(4);
        }
        else if (c == "yaw")
        {
            Obj &o = e.objs[(size_t)idx(1)];
            auto it = o.comps.find("FirstLeafMeshComponent");
            if (it == o.comps.end())
            {
                int li = e.add(t[1] + "_leaf", "Leaf", {}, "leaf");
                e.objs[(size_t)li].sc[0] = num(2);
                e.objs[(size_t)idx(1)].comps["FirstLeafMeshComponent"] = li;
                it = e.objs[(size_t)idx(1)].comps.find("FirstLeafMeshComponent");
            }
            e.objs[(size_t)it->second].yaw = num(2);
        }
        else if (c == "prop")
        {
            Obj &o = e.objs[(size_t)idx(1)];
            if (t[3] == "1")
                o.pb[t[2]] = true;
            else if (t[3] == "0")
                o.pb[t[2]] = false;
        }
        else if (c == "phase")
        {
            Obj &o = e.objs[(size_t)idx(1)];
            o.has_phase = true;
            o.phase = (int)num(2);
        }
        else if (c == "mesh")
        {
            int oi = idx(1);
            if (t[2] == "none")
                e.objs[(size_t)oi].comps.erase("StaticMeshComponent");
            else
            {
                auto it = e.objs[(size_t)oi].comps.find("StaticMeshComponent");
                int mc;
                if (it == e.objs[(size_t)oi].comps.end())
                {
                    mc = e.add(t[1] + "/StaticMeshComponent", "StaticMeshComponent", {}, "meshcomp");
                    e.objs[(size_t)oi].comps["StaticMeshComponent"] = mc;
                }
                else
                    mc = it->second;
                if (t[2] == "null")
                    e.objs[(size_t)mc].mesh = -1;
                else
                {
                    int m = e.add("mesh_" + t[2], "StaticMesh", {}, "mesh");
                    e.objs[(size_t)m].fname = t[2];
                    e.objs[(size_t)mc].mesh = m;
                }
            }
        }
        else if (c == "comp")
        {
            int own = idx(2);
            int ci = e.add(t[1], "InteractionComponent", {}, "comp");
            Obj &co = e.objs[(size_t)ci];
            co.owner = own;
            co.fname = t[3];
            co.pb["bIsInteractionActive"] = t[4] == "1";
            co.listed = true;
        }
        else if (c == "compprop")
            e.objs[(size_t)idx(1)].comps[t[2]] = idx(3);
        else if (c == "mainlight")
        {
            int li = e.add(t[1] + "/MainLight", "Light", {}, "light");
            e.objs[(size_t)li].vis = t[2] == "1";
            e.objs[(size_t)idx(1)].comps["MainLight"] = li;
        }
        else if (c == "anim")
        {
            int ai = e.add(t[1] + "/Anim", "Anim", {}, "anim");
            int hi = e.add(t[1] + "/" + t[2], "AnimHost", {}, "animhost");
            e.objs[(size_t)hi].anim = ai;
            e.objs[(size_t)idx(1)].comps[t[2]] = hi;
        }
        else if (c == "fn")
            e.objs[(size_t)idx(1)].fns[t[2]] = t[3];
        else if (c == "tickint")
            e.objs[(size_t)idx(1)].tick_iv = (float)num(2);
        else if (c == "notickint")
            e.objs[(size_t)idx(1)].has_tick_iv = false;
        else if (c == "shot")
            e.shot_at = num(1);
        else if (c == "peershot")
            w->anom_peer_shot(Vec3{num(1), num(2), num(3)}, Vec3{num(4), num(5), num(6)});
        else if (c == "peer")
        {
            if (t[1] == "-")
                e.peers.clear();
            else
                e.peers.push_back(Vec3{num(1), num(2), num(3)});
        }
        else if (c == "alpha")
        {
            Obj &o = e.objs[(size_t)idx(1)];
            o.fa = num(2);
            o.fb = num(3);
        }
        else if (c == "seqframes")
            e.objs[(size_t)idx(1)].seqframes = (int)num(2);
        else if (c == "seqprop")
            e.objs[(size_t)idx(1)].comps[t[2]] = idx(3);
        else if (c == "nia")
        {
            int ci = e.add(t[1] + "/" + t[2], "NiagaraComponent", {}, "comp");
            Obj &co = e.objs[(size_t)ci];
            co.owner = idx(1);
            co.fname = t[2];
            co.vis = num(3) != 0;
            co.act = num(4) != 0;
        }
        else if (c == "activate")
        {
            int oi = idx(1);
            w->anom_on_activate(oi >= 0 ? FakeEnv::ref(oi) : Ref{}, "test", false);
        }
        else if (c == "move")
        {
            Obj &o = e.objs[(size_t)idx(1)];
            o.pos = {num(2), num(3), num(4)};
        }
        else if (c == "setyaw")
            e.objs[(size_t)e.objs[(size_t)idx(1)].comps["FirstLeafMeshComponent"]].yaw = num(2);
        else if (c == "ixtap")
            w->note_ixtap(e.t, t.size() > 1 ? t[1] : std::string());
        else if (c == "destroy")
        {
            Obj &o = e.objs[(size_t)idx(1)];
            o.dead = true;
            o.listed = false;
        }
        else if (c == "hook_pre")
        {
            int oi = idx(1);
            dobj_hook_pre(w, oi >= 0 ? FakeEnv::ref(oi) : Ref{});
        }
        else if (c == "hook_post")
        {
            int oi = (t[1] == "-") ? -1 : idx(1);
            dobj_hook_notify(w, true, oi >= 0 ? FakeEnv::ref(oi) : Ref{});
        }
        else if (c == "kill")
            e.objs[(size_t)idx(1)].dead = true;
        else if (c == "deny")
            e.deny.insert(t[1]);
        else if (c == "tick")
            tick();
        else if (c == "loop")
        {
            int n = (int)num(1);
            double dt = num(2);
            for (int i = 0; i < n; ++i)
            {
                e.t += dt;
                tick();
            }
        }
        else if (c == "mark")
            e.rec("MARK " + t[1]);
        else if (c == "expect_new")
        {
            std::string sub = line.substr(line.find(t[1]));
            if (!any_since(sub))
            {
                ++fails;
                std::printf("EXPECT FAIL (missing in last tick): %s\n", sub.c_str());
            }
        }
        else if (c == "expect_none")
        {
            std::string sub = line.substr(line.find(t[1]));
            if (any_since(sub))
            {
                ++fails;
                std::printf("EXPECT FAIL (present in last tick): %s\n", sub.c_str());
            }
        }
        else if (c == "expect_flushes")
        {
            if (e.flushes != (int)num(1))
            {
                ++fails;
                std::printf("EXPECT FAIL flushes=%d want %d\n", e.flushes, (int)num(1));
            }
        }
        else if (c == "expect_lists")
        {
            if (e.list_calls != (int)num(1))
            {
                ++fails;
                std::printf("EXPECT FAIL list_class calls=%d want %d\n", e.list_calls, (int)num(1));
            }
        }
        else if (c == "reset_lists")
            e.list_calls = 0;
        else if (c == "kill_on_call")
            e.kill_on_call[t[1]] = t[2];
        else if (c == "reset_keyfix_reads")
            e.keyfix_reads = 0;
        else if (c == "expect_keyfix_reads")
        {
            if (e.keyfix_reads != (int)num(1))
            {
                ++fails;
                std::printf("EXPECT FAIL keyfix reads=%d want %d\n", e.keyfix_reads, (int)num(1));
            }
        }
        else if (c == "reset_locs")
            e.loc_calls = 0;
        else if (c == "expect_locs_max")
        {
            if (e.loc_calls > (int)num(1))
            {
                ++fails;
                std::printf("EXPECT FAIL location calls=%d want <= %d\n", e.loc_calls, (int)num(1));
            }
        }
        else if (c == "expect_status")
        {
            std::string sub = line.substr(line.find(t[1]));
            if (w->status().find(sub) == std::string::npos)
            {
                ++fails;
                std::printf("EXPECT FAIL status %s: %s\n", w->status().c_str(), sub.c_str());
            }
        }
        else
        {
            std::printf("BAD SCENARIO LINE: %s\n", line.c_str());
            ++fails;
        }
    }
};

bool load_flag_file(FakeEnv &e, const std::string &path)
{
    std::ifstream f(path);
    if (!f)
        return false;
    std::string name;
    double v;
    while (f >> name >> v)
        e.flags[name] = v;
    return true;
}

int run_throttle_selftest(const std::string &datadir)
{
    int fails = 0;
    auto check = [&](bool cond, const char *msg) {
        if (!cond)
        {
            ++fails;
            std::printf("SELFTEST FAIL: %s\n", msg);
        }
    };

    // 1. Host: stationary throttling (2.5 s), <10 m stays throttled, >=10 m wakes immediately,
    //    active window after break restores 1.0 s cadence for 3.0 s then returns to 2.5 s.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role host",
            "flag dobj 1",
            "flag doors 0",
            "flag dobjgen 1",
            "flag dobjfast 1",
            "flag dobjfsec 0.15",
            "flag dobjfmiss 1",
            "flag dobjsec 1",
            "flag dobjfx 0",
            "flag meshsafe 1",
            "flag dobjstat 1",
            "level LvlA",
            "gate k1 1",
            "pawn 0 0 0",
            "obj P1 BP_DestructibleObject_C DestructibleObject destr 300 0 0",
            "mesh P1 SM_foo_potato_01_c",
            "obj P2 BP_DestructibleObject_C DestructibleObject destr 1200 0 0",
            "mesh P2 SM_foo_potato_01_c",
        };
        for (const char *s : setup)
            r.exec(s);

        r.exec("time 1");
        r.exec("tick");
        check(r.env.list_calls == 1, "host initial scan");

        r.exec("time 2.0");
        r.exec("tick");
        check(r.env.list_calls == 1, "host stationary throttled at +1.0s");

        // Sub-period ticks between 1.0 s and 2.5 s must early-return without spinning local_pawn()
        int pawns_before = r.env.pawn_calls;
        r.exec("time 2.02");
        r.exec("tick");
        r.exec("time 2.05");
        r.exec("tick");
        r.exec("time 2.10");
        r.exec("tick");
        check(r.env.pawn_calls == pawns_before, "host idle sub-period ticks skip without per-frame spin");

        r.exec("time 3.0");
        r.exec("tick");
        check(r.env.list_calls == 1, "host stationary throttled at +2.0s");

        r.exec("time 3.4");
        r.exec("tick");
        check(r.env.list_calls == 1, "host stationary throttled at +2.4s");

        r.exec("time 3.5");
        r.exec("tick");
        check(r.env.list_calls == 2, "host stationary scan fires at +2.5s");

        r.exec("pawn 500 0 0");
        r.exec("time 4.6");
        r.exec("tick");
        check(r.env.list_calls == 2, "host <10m move stays throttled at +1.1s");

        r.exec("pawn 1000 0 0");
        r.exec("time 4.8");
        r.exec("tick");
        check(r.env.list_calls == 3, "host >=10m move wakes scan immediately");

        r.exec("destroy P2");
        r.exec("time 5.0");
        r.exec("tick");
        check(r.any_since("world.dobj_broken dry=0 key=120,0,0"), "host detects break during poll");
        check(r.env.list_calls == 4, "host break confirm calls list_class");

        r.exec("time 5.8");
        r.exec("tick");
        check(r.env.list_calls == 5, "host active window scans at 1.0s cadence");

        r.exec("time 8.1");
        r.exec("tick");
        check(r.env.list_calls == 5, "host returns to 2.5s throttle after 3s active window");

        r.exec("time 8.3");
        r.exec("tick");
        check(r.env.list_calls == 6, "host throttled scan fires at +2.5s after quiet");
    }

    // 2. Client: idle throttling (3.0 s), immediate 0-delay wake on incoming #Z:, and >=10 m wake.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role client",
            "flag dobj 1",
            "flag doors 0",
            "flag dobjgen 1",
            "flag dobjfast 1",
            "flag dobjfsec 0.15",
            "flag dobjfmiss 1",
            "flag dobjsec 1",
            "flag dobjfx 0",
            "flag meshsafe 1",
            "flag dobjstat 1",
            "level LvlA",
            "gate k1 1",
            "pawn 0 0 0",
            "obj P1 BP_DestructibleObject_C DestructibleObject destr 300 0 0",
            "mesh P1 SM_foo_potato_01_c",
        };
        for (const char *s : setup)
            r.exec(s);

        r.exec("time 1");
        r.exec("tick");
        check(r.env.list_calls == 1, "client initial scan");

        r.exec("time 2.5");
        r.exec("tick");
        check(r.env.list_calls == 1, "client idle throttled at +1.5s");

        r.exec("time 3.5");
        r.exec("tick");
        check(r.env.list_calls == 1, "client idle throttled at +2.5s");

        r.exec("time 3.9");
        r.exec("tick");
        check(r.env.list_calls == 1, "client idle throttled at +2.9s");

        r.exec("time 4.0");
        r.exec("tick");
        check(r.env.list_calls == 2, "client idle fallback scan fires at +3.0s");

        r.exec("remote Z 30,0,0");
        r.exec("time 4.2");
        r.exec("tick");
        check(r.any_since("world.dobj_recv ok=1 ent=30,0,0"), "client #Z: applies immediately with 0 delay");
        check(r.env.list_calls == 3, "client #Z: ensure_index runs immediately");

        r.exec("time 7.5");
        r.exec("tick");
        check(r.env.list_calls == 4, "client periodic scan resumes after quiet");

        r.exec("pawn 1100 0 0");
        r.exec("time 7.8");
        r.exec("tick");
        check(r.env.list_calls == 5, "client >=10m move wakes scan immediately");
    }

    // 3. Hub autodoor exemption: BP_BunkerDoor_07_C + BP_BunkerDoor_06_C at Rookie Village / NoonBase
    //    vs non-hub BP_BunkerDoor_06_C quest door.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role host",
            "flag doors 1",
            "flag doorfix 1",
            "flag doorsec 1",
            "flag ien 1",
            "flag iensec 1",
            "flag ienr 2500",
            "flag ientab 0",
            "flag ienprompt 0",
            "flag dobj 0",
            "obj D7 BP_BunkerDoor_07_C DoorView,InteractableObject door 500 0 0",
            "prop D7 bEnabled 0",
            "yaw D7 0",
            "obj D_RV BP_BunkerDoor_06_C DoorView,InteractableObject door 442949 654430 -2942",
            "prop D_RV bEnabled 0",
            "yaw D_RV 0",
            "obj D_NB BP_BunkerDoor_06_C DoorView,InteractableObject door 500030 530220 790",
            "prop D_NB bEnabled 0",
            "yaw D_NB 0",
            "obj D_Q BP_BunkerDoor_06_C DoorView,InteractableObject door 100000 100000 0",
            "prop D_Q bEnabled 0",
            "yaw D_Q 0",
        };
        for (const char *s : setup)
            r.exec(s);

        // Baseline scan near each door, then mutate state and verify only D_Q emits #P:/#O:
        r.exec("pawn 0 0 0");
        r.exec("time 1");
        r.exec("tick");
        r.exec("prop D7 bEnabled 1");
        r.exec("setyaw D7 90");
        r.exec("time 2");
        r.exec("tick");
        check(!r.any_since("OUT #P:") && !r.any_since("OUT #O:"), "BP_BunkerDoor_07_C skips #P:/#O:");

        r.exec("pawn 442900 654400 -2942");
        r.exec("time 3");
        r.exec("tick");
        r.exec("prop D_RV bEnabled 1");
        r.exec("setyaw D_RV 90");
        r.exec("time 4");
        r.exec("tick");
        check(!r.any_since("OUT #P:") && !r.any_since("OUT #O:"), "Rookie Village BP_BunkerDoor_06_C skips #P:/#O:");

        r.exec("pawn 500000 530200 790");
        r.exec("time 5");
        r.exec("tick");
        r.exec("prop D_NB bEnabled 1");
        r.exec("setyaw D_NB 90");
        r.exec("time 6");
        r.exec("tick");
        check(!r.any_since("OUT #P:") && !r.any_since("OUT #O:"), "NoonBase BP_BunkerDoor_06_C skips #P:/#O:");

        r.exec("pawn 100000 100000 0");
        r.exec("time 7");
        r.exec("tick");
        r.exec("prop D_Q bEnabled 1");
        r.exec("setyaw D_Q 90");
        r.exec("time 8");
        r.exec("tick");
        check(r.any_since("OUT #P:10000,10000,0;1") && r.any_since("OUT #O:10000,10000,0;1"),
              "non-hub BP_BunkerDoor_06_C emits #P:/#O:");

        // Remote receive: hub doors skip with world.ien_skip why=hub_autodoor; D_Q applies
        r.exec("remote P 50,0,0;0|44295,65443,-294;0|50003,53022,79;0|10000,10000,0;0");
        r.exec("remote O 50,0,0;0|44295,65443,-294;0|50003,53022,79;0|10000,10000,0;0");
        r.exec("time 9");
        r.exec("tick");
        check(r.any_since("world.ien_skip why=hub_autodoor key=50,0,0"), "BP_BunkerDoor_07_C logs hub_autodoor skip");
        check(r.any_since("world.ien_skip why=hub_autodoor key=44295,65443,-294"),
              "Rookie Village BP_BunkerDoor_06_C logs hub_autodoor skip");
        check(r.any_since("world.ien_skip why=hub_autodoor key=50003,53022,79"),
              "NoonBase BP_BunkerDoor_06_C logs hub_autodoor skip");
        check(r.any_since("CALL D_Q.Toggle()"), "non-hub BP_BunkerDoor_06_C applies remote #P:");
        check(r.any_since("CALL D_Q.ForceCloseDoor()"), "non-hub BP_BunkerDoor_06_C applies remote #O:");
    }

    // 4. StartDestructActions pre-hook captures un-scanned instant-destroy and multi-phase actors.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role host",       "flag dobj 1",        "flag doors 0",   "flag dobjgen 1",
            "flag dobjfast 1", "flag dobjfsec 0.15", "flag dobjsec 1", "flag dobjfx 0",
            "flag meshsafe 1", "level LvlA",         "gate k1 1",      "pawn 0 0 0",
        };
        for (const char *s : setup)
            r.exec(s);

        r.exec("time 1");
        r.exec("tick");
        // Arm hook and spawn two un-scanned actors while scan is throttled (idle 5s)
        r.exec("hook_post -");
        r.exec("obj P_INST BP_DestructibleObject_C DestructibleObject destr 300 0 0");
        r.exec("mesh P_INST SM_foo_potato_01_c");
        r.exec("obj P_MULTI BP_DestructibleObject_C DestructibleObject destr 800 0 0");
        r.exec("mesh P_MULTI SM_gen_parcel_01_c_solid");
        r.exec("phase P_MULTI 0");

        r.exec("hook_pre P_INST");
        r.exec("destroy P_INST");
        r.exec("hook_post -");
        r.exec("time 1.2");
        r.exec("tick");
        check(r.any_since("world.dobj_broken dry=0 key=30,0,0 why=hook_gone"),
              "un-scanned instant-destroyed actor reports hook_gone via pre-hook");
        check(r.any_since("OUT #Z:30,0,0"), "un-scanned instant-destroyed actor emits #Z:");

        r.exec("hook_pre P_MULTI");
        r.exec("phase P_MULTI 1");
        r.exec("hook_post P_MULTI");
        r.exec("time 1.4");
        r.exec("tick");
        check(r.any_since("world.dobj_broken dry=0 key=80,0,0@1 why=hook_sig"),
              "un-scanned multi-phase watched actor reports hook_sig via pre-hook");
        check(r.any_since("OUT #Z:30,0,0|30,0,0|80,0,0@1|80,0,0@1"), "un-scanned multi-phase actor emits #Z:@1");
    }

    // 5. door_apply(st=="1") deferred y0 & doorrot pruning beyond doorr.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role client",
            "flag doors 1",
            "flag doorfix 1",
            "flag doorre 1",
            "pawn 0 0 0",
            "pawnid 5",
            "obj D1 DoorView - door 500 0 0",
            "yaw D1 10",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("remote O 50,0,0;1");
        r.exec("tick");
        r.exec("time 2");
        r.exec("tick");
        r.exec("pawnid 6");
        r.exec("time 3");
        r.exec("tick");
        r.exec("time 4");
        r.exec("tick");
        r.exec("time 6");
        r.exec("tick");
        check(!r.any_since("world.door_state") && !r.any_since("OUT #O:"),
              "door_apply(1) after reset defers y0 capture without false close");
        r.exec("time 7");
        r.exec("tick");
        check(!r.any_since("world.door_state") && !r.any_since("OUT #O:"),
              "door_apply(1) stays open on subsequent scan while yaw remains open");
        r.exec("setyaw D1 10");
        r.exec("time 8");
        r.exec("tick");
        check(r.any_since("world.door_state key=50,0,0 open=0") && r.any_since("OUT #O:50,0,0;0"),
              "door_apply(1) still detects genuine local close after deferred y0");
    }
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role host",       "flag doors 1",
            "flag doorfix 1",  "flag doorrot 1",
            "flag doorr 2000", "flag doorhold 2",
            "flag ien 0",      "flag dobj 0",
            "pawn 0 0 0",      "obj D1 DoorView - door 500 0 0",
            "yaw D1 0",        "obj D2 DoorView - door 600 0 0",
            "yaw D2 0",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        r.exec("setyaw D1 90");
        r.exec("setyaw D2 90");
        r.exec("time 2");
        r.exec("tick");
        r.exec("setyaw D2 0");
        r.exec("time 3");
        r.exec("tick");
        r.exec("time 6");
        r.exec("tick");
        check(r.any_since("OUT #O:50,0,0;1;1|60,0,0;0;2"), "doorrot emits nearby open and closed-changed doors");
        r.exec("pawn 5000 0 0");
        r.exec("time 8.5");
        r.exec("tick");
        check(!r.any_since("50,0,0") && !r.any_since("60,0,0"), "doorrot prunes open and closed entries beyond doorr");
        r.exec("pawn 0 0 0");
        r.exec("time 11");
        r.exec("tick");
        check(!r.any_since("60,0,0;0"), "pruned closed door does not resume rotating on return");
        check(r.any_since("50,0,0;1"), "still-open door resumes rotating cleanly without y0 corruption");
    }

    // 6. H2.4d door_tick & ien_scan idle vs active throttle.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role host",
            "flag doors 1",
            "flag doorsec 1",
            "flag ien 1",
            "flag iensec 1",
            "flag qobjsync 0",
            "flag dobj 0",
            "flag anomsync 0",
            "pawn 0 0 0",
            "obj D1 DoorView - door 500 0 0",
            "yaw D1 0",
            "obj LV1 BP_Lever_Vertical_C InteractableObject inter 600 0 0",
            "prop LV1 bEnabled 0",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        check(r.env.list_calls == 2, "H2.4d host initial scan lists DoorView + InteractableObject");
        r.exec("time 2");
        r.exec("tick");
        r.exec("time 3");
        r.exec("tick");
        r.exec("time 4");
        r.exec("tick");
        check(r.env.list_calls == 8, "H2.4d host grace window preserves 1s cadence up to +3s");
        r.exec("time 5");
        r.exec("tick");
        r.exec("time 6");
        r.exec("tick");
        check(r.env.list_calls == 8, "H2.4d host idle stationary throttles past 1s after grace window");
        r.exec("time 6.5");
        r.exec("tick");
        check(r.env.list_calls == 10, "H2.4d host throttled scan fires at +2.5s");
        r.exec("time 7.5");
        r.exec("tick");
        check(r.env.list_calls == 10, "H2.4d host stays throttled at +1.0s after throttled scan");
        r.exec("pawn 1100 0 0");
        r.exec("time 7.7");
        r.exec("tick");
        check(r.env.list_calls == 12, "H2.4d >=10m move wakes door_tick and ien_scan immediately");
    }
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role client",
            "flag doors 1",
            "flag doorsec 1",
            "flag ien 1",
            "flag iensec 1",
            "flag qobjsync 0",
            "flag dobj 0",
            "flag anomsync 0",
            "pawn 0 0 0",
            "obj D1 DoorView - door 500 0 0",
            "yaw D1 0",
            "obj LV1 BP_Lever_Vertical_C InteractableObject inter 600 0 0",
            "prop LV1 bEnabled 0",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        r.exec("time 4");
        r.exec("tick");
        int base_lists = r.env.list_calls;
        r.exec("time 6.9");
        r.exec("tick");
        check(r.env.list_calls == base_lists, "H2.4d client idle throttles at +2.9s");
        r.exec("time 7.0");
        r.exec("tick");
        check(r.env.list_calls == base_lists + 2, "H2.4d client idle scan fires at +3.0s");
    }

    // 7. World::frame() drains #AN: on frame 0, flush_out counts on hook/clicker TX, nlogdebug st_ms/src=.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        r.exec("role client");
        r.exec("flag anomsync 1");
        r.exec("flag nlogdebug 1");
        r.exec("pawn 0 0 0");
        r.exec("obj AN1 BP_ElectroAnomaly_C Anomaly anom 10 0 0");
        r.exec("remote AN 1;BP_ElectroAnomaly_C;10,0,0");
        r.exec("time 1.25");
        r.tick_from = r.env.trace.size();
        w.frame();
        check(r.any_since("world.anom_tab ok=1"), "anom_ensure_tab loads anomaly table on frame 0");
        check(r.any_since("CALL AN1.ForceActivateOnce()"), "World::frame() drains #AN: without tick100()");
        check(r.any_since("world.anom_rx ok=1") && r.any_since("src=frame") && r.any_since("st_ms=1250"),
              "World::frame() logs src=frame and st_ms under nlogdebug=1");
        check(r.env.list_calls == 1, "World::frame() only lists Anomaly for #AN: rx, not anom_tick scan");
    }
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        r.exec("role host");
        r.exec("flag anomsync 1");
        r.exec("flag nlogdebug 1");
        r.exec("pawn 0 0 0");
        r.exec("obj AN1 BP_ElectroAnomaly_C Anomaly anom 200 0 0");
        r.exec("time 2.5");
        r.tick_from = r.env.trace.size();
        w.anom_clicker_hit(Vec3{100, 0, 0});
        check(r.env.flushes == 1 && r.env.p0_flushes == 1, "anom_clicker_hit calls flush_out_p0()");
        check(r.any_since("world.anom_clicker_tx") && r.any_since("src=clicker") && r.any_since("st_ms=2500"),
              "anom_clicker_hit logs src=clicker and st_ms under nlogdebug=1");
        r.tick_from = r.env.trace.size();
        w.anom_on_activate(FakeEnv::ref(r.env.find("AN1")), "OnActivationStateStarted", false);
        check(r.env.flushes == 2 && r.env.p0_flushes == 2, "anom_on_activate calls flush_out_p0()");
        check(r.any_since("world.anom_hook_tx src=OnActivationStateStarted") && r.any_since("stage=act") &&
                  r.any_since("st_ms=2500"),
              "anom_on_activate logs src=, stage=act, and st_ms under nlogdebug=1");
        // stage=2 is its own event: the trailing OnActiveStateStarted of a cycle now sends ;2. It used to be
        // swallowed by the Activation limiter (which is why active_tx stayed at 0 on every live peer).
        r.exec("flag anomcd 0");
        r.exec("time 3.1");
        r.tick_from = r.env.trace.size();
        w.anom_on_activate(FakeEnv::ref(r.env.find("AN1")), "OnActiveStateStarted", true);
        std::string an = w.out_an();
        check(an.find("BP_ClickerAnomaly_C") != std::string::npos &&
                  an.find("BP_ElectroAnomaly_C;200,0,0;2") != std::string::npos && r.any_since("stage=active"),
              "trailing Active after Activation emits ;2 stage tag and logs stage=active");
        // The ;2 limiter is per key too: a second Active inside the cooldown window emits nothing.
        std::string before = w.out_an();
        r.exec("time 3.3");
        r.tick_from = r.env.trace.size();
        w.anom_on_activate(FakeEnv::ref(r.env.find("AN1")), "OnActiveStateStarted", true);
        check(w.out_an() == before && !r.any_since("world.anom_hook_tx"),
              "second Active inside the ;2 cooldown window emits no #AN entry");
        // Direct Active with no prior ;2 for the key past the cooldown window emits ;2 again.
        r.exec("time 6.5");
        r.tick_from = r.env.trace.size();
        w.anom_on_activate(FakeEnv::ref(r.env.find("AN1")), "OnActiveStateStarted", true);
        an = w.out_an();
        check(an.find("BP_ElectroAnomaly_C;200,0,0;2") != std::string::npos && r.any_since("stage=active"),
              "direct Active emits ;2 stage tag and logs stage=active");
    }
    {
        // F4: our own copy is already in its active phase -> do not queue a second ForceActivateOnce behind the
        // native state machine (825..1998 ms stall). Report the skip instead.
        Runner sr;
        sr.env.datadir = datadir;
        World sw(sr.env);
        sr.w = &sw;
        sr.exec("role client");
        sr.exec("flag anomsync 1");
        sr.exec("pawn 0 0 0");
        sr.exec("obj AN1 BP_ElectroAnomaly_C Anomaly anom 10 0 0");
        sr.exec("time 1.0");
        sw.anom_on_activate(FakeEnv::ref(sr.env.find("AN1")), "OnActiveStateStarted", true);
        sw.out_an();
        sr.exec("remote AN 9;BP_ElectroAnomaly_C;10,0,0");
        sr.exec("time 1.2");
        sr.tick_from = sr.env.trace.size();
        sw.frame();
        check(!sr.any_since("CALL AN1.ForceActivateOnce()") && sr.any_since("act=skip why=recent_cycle"),
              "recent local cycle skips #AN ForceActivateOnce and logs why=recent_cycle");
        check(sw.anom_stats().skip_active == 1, "skip_active stat counts the skipped force");
        // A ;2 that arrives while our own force is in flight is a phase confirmation, not a second force.
        Runner cr2;
        cr2.env.datadir = datadir;
        World cw2(cr2.env);
        cr2.w = &cw2;
        cr2.exec("role client");
        cr2.exec("flag anomsync 1");
        cr2.exec("pawn 0 0 0");
        cr2.exec("obj AN1 BP_ElectroAnomaly_C Anomaly anom 10 0 0");
        cr2.exec("remote AN 1;BP_ElectroAnomaly_C;10,0,0");
        cr2.exec("time 1.0");
        cw2.frame();
        cr2.exec("remote AN 2;BP_ElectroAnomaly_C;10,0,0;2");
        cr2.exec("time 1.15");
        cr2.tick_from = cr2.env.trace.size();
        cw2.frame();
        int forced = 0;
        for (size_t i = 0; i < cr2.env.trace.size(); ++i)
            if (cr2.env.trace[i] == "CALL AN1.ForceActivateOnce()")
                ++forced;
        check(forced == 1 && cr2.any_since("stage=active why=confirm") && cw2.anom_stats().stage2_confirm == 1,
              ";2 after our own force confirms the active stage without a second ForceActivateOnce");
    }
    {
        Runner cr;
        cr.env.datadir = datadir;
        World cw(cr.env);
        cr.w = &cw;
        cr.exec("role client");
        cr.exec("flag anomsync 1");
        cr.exec("pawn 0 0 0");
        cr.exec("obj AN1 BP_ElectroAnomaly_C Anomaly anom 10 0 0");
        cr.exec("remote AN 1;BP_ElectroAnomaly_C;10,0,0;2");
        cr.exec("time 1.0");
        cr.tick_from = cr.env.trace.size();
        cw.frame();
        check(cr.any_since("CALL AN1.ForceActivateOnce()") && cr.any_since("stage=active"),
              "client accepts ;2 direct Active #AN entry and logs stage=active");
        cr.exec("time 1.6");
        cr.tick_from = cr.env.trace.size();
        cw.anom_on_activate(FakeEnv::ref(cr.env.find("AN1")), "OnActivationStateStarted", false);
        cw.anom_on_activate(FakeEnv::ref(cr.env.find("AN1")), "OnActiveStateStarted", true);
        check(cr.any_since("world.anom_hook_forced cls=BP_ElectroAnomaly_C stage=act") &&
                  cr.any_since("forced_dt_ms=600") && cr.any_since("stage=active"),
              "forcedUntil logs stage=act|active and forced_dt_ms without echoing #AN");
    }

    // 8. isHubAutoDoorNodeSid coverage across Icarus, Zalesie, RV, and hubs.
    {
        using s2m_quest::is_hub_autodoor_node_sid;
        const char *yes[] = {
            "Skadovsk_Radio_SendSignal_5_2_BP_BunkerDoor_07_hub_door_1.ReceiverOn",
            "Shevchenko_Radio_SendSignal_5_4_BP_BunkerDoor_07_hub_door_1.ReceiverOn",
            "NoonBase_Radio_SendSignal_Lodochka_BunkerDoor_06.ReceiverOff",
            "NoonBase_Hub_SendSignal_Lodochka_BunkerDoor_06.ReceiverOn",
            "RookieVillage_DoorOpener_SendSignal_BP_BunkerDoor_06.ReceiverOn",
            "RookieVillage_Hub_SendSignal_BP_BunkerDoor_06.ReceiverOff",
            "RookieVillage_Hub_SendSignal_BP_DoorView.CloseDoorReceiver",
            "RookieVillage_Hub_SendSignal_BP_DoorView.CloseDoorReceiver_1",
            "IKARCamp_Hub_SendSignal_BP_DoorView.CloseDoorReceiver",
            "IKARCamp_Hub_SendSignal_BP_DoorView_2.CloseDoorReceiver_1",
            "IKARCamp_Hub_SendSignal_10",
            "IKARCamp_Hub_SendSignal_10.ReceiverOff",
            "IKARCamp_Hub_SendSignal_11.ReceiverOff",
            "IKARCamp_Hub_SendSignal_12.ReceiverOff",
            "IKARCamp_Hub_SendSignal_13.ReceiverOff",
            "IKARCamp_Hub_SendSignal_25.ReceiverOff",
            "IKARCamp_Hub_SendSignal_28.ReceiverOff",
            "IKARCamp_Hub_SendSignal_4.ReceiverOff",
            "Zalesie_Hub_SendSignal",
            "Zalesie_Hub_SendSignal.ReceiverOff",
            "Zalesie_Hub_SendSignal_1.ReceiverOff",
            "Zalesie_Hub_SendSignal_2.ReceiverOff",
            "Zalesie_Hub_SendSignal_3.ReceiverOff",
            "Zalesie_Hub_SendSignal_4.ReceiverOff",
            "Zalesie_Hub_SendSignal_5.ReceiverOff",
            "Zalesie_Hub_SendSignal_6.ReceiverOff",
            "NoonBase_Hub_SendSignal_BP_DoorView.CloseDoorReceiver",
            "Rostok_Radio_SendSignal_BP_DoorView.CloseDoorReceiver",
            "Rostok_Hub_SendSignal_BP_DoorView.CloseDoorReceiver",
            "Yanov_Hub_SendSignal_BP_DoorView.CloseDoorReceiver",
            "Terricon_Hub_SendSignal_BP_DoorView.CloseDoorReceiver",
            "DKEnergetic_Hub_SendSignal_BP_DoorView.CloseDoorReceiver",
            "Himzavod_Hub_SendSignal_BP_DoorView.CloseDoorReceiver",
            "ConcretePlant_Hub_SendSignal_BP_DoorView.CloseDoorReceiver_1",
            "ConcretePlant_Hub_SendSignal_BP_DoorView.OpenDoorReceiver",
            "Shevchenko_Hub_SendSignal_BP_DoorView.CloseDoorReceiver",
            "Cordon_Hub_SendSignal_BP_BunkerDoor_06_hub_door_2.ReceiverOn",
            "Yanov_Hub_SendSignal_Proximity_hub_door_3.ReceiverOff",
        };
        for (const char *s : yes)
            check(is_hub_autodoor_node_sid(s), s);
        const char *no[] = {
            "Skadovsk_Radio_SendSignal_5_2_BP_BunkerDoor_07_hub_door_4.ReceiverOn",
            "RookieVillage_Hub_SendSignal_BP_BunkerDoor_06.ReceiverOn",
            "IKARCamp_Hub_SendSignal_BP_DoorView.OpenDoorReceiver",
            "IKARCamp_Hub_SendSignal_40.ReceiverOff",
            "IKARCamp_Hub_SendSignal_100.ReceiverOff",
            "Zalesie_Hub_SendSignal_7.ReceiverOff",
            "ConcretePlant_Hub_SendSignal_BP_DoorView.LockDoorReceiver",
            "ConcretePlant_Hub_SendSignal_BP_DoorView.UnlockDoorReceiver",
            "ConcretePlant_Hub_SendSignal_BP_DoorView.ForceOpenDoorReceiver",
            "Shevchenko_Hub_SendSignal_BP_DoorView.LockDoorReceiver",
            "Yanov_Hub_SendSignal_BP_DoorView.UnlockDoorReceiver",
            "IKARCamp_Hub_SendSignal_BP_DoorView.ForceCloseDoorReceiver",
            "E02_MQ02_SendSignal_BP_DoorView.CloseDoorReceiver",
            "SQ01_SendSignal_BP_DoorView.CloseDoorReceiver_1",
            "E06_MQ01_SendSignal_5_2_BP_BunkerDoor_07_hub_door_4.ReceiverOn",
        };
        for (const char *s : no)
            check(!is_hub_autodoor_node_sid(s), s);
    }

    // Explosive barrels received from a peer: the host runs the native destruction by default (blast VFX/
    // SFX and area damage on the authoritative side), dobjexp=0 is the kill-switch, and a destructible
    // whose native call is unavailable falls back to the mesh replay without echoing the break back.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role host",
            "flag dobj 1",
            "flag dobjgen 1",
            "flag dobjsec 1",
            "flag dobjfx 1",
            "flag dobjexp 1",
            "flag meshsafe 1",
            "level LvlA",
            "gate k1 1",
            "pawn 0 0 0",
            "obj P_EX BP_DestructibleObject_C DestructibleObject destr 300 0 0",
            "mesh P_EX SM_gen_explosive_barrel_01_a",
            "obj P_OFF BP_DestructibleObject_C DestructibleObject destr 900 0 0",
            "mesh P_OFF SM_gen_explosive_barrel_01_a",
            "obj P_FAIL BP_DestructibleObject_C DestructibleObject inter 1500 0 0",
            "mesh P_FAIL SM_gen_explosive_barrel_01_a",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        r.exec("time 2");
        r.exec("remote Z 30,0,0");
        r.exec("tick");
        check(r.any_since("CALL P_EX.StartDestructActions()"), "received explode runs StartDestructActions");
        check(r.any_since("world.dobj_recv ok=1 ent=30,0,0 fx=1 kind=explode act=sda act_ok=1"),
              "received explode reports the native destruction path by default");
        // The applied break stays inside the quiet window and is never echoed back to the sender.
        r.exec("hook_post -");
        r.exec("hook_post P_EX");
        check(!r.any_since("OUT #Z:30,0,0") && !r.any_since("world.dobj_broken dry=0 key=30,0,0"),
              "applied explode is quiet and does not echo back");
        // dobjexp=0 keeps the mesh-swap replay path.
        r.exec("flag dobjexp 0");
        r.exec("time 4");
        r.exec("remote Z 90,0,0");
        r.exec("tick");
        check(!r.any_since("CALL P_OFF.StartDestructActions()"), "dobjexp=0 keeps the kill-switch");
        check(r.any_since("world.dobj_recv ok=1 ent=90,0,0 fx=1 kind=explode mode=replay"),
              "dobjexp=0 replays the mesh swap");
        // A destructible without StartDestructActions falls back to the replay cleanly.
        r.exec("flag dobjexp 1");
        r.exec("time 5");
        r.exec("remote Z 150,0,0");
        r.exec("tick");
        check(r.any_since("world.dobj_sda ok=0 act=fallback_replay"),
              "failed StartDestructActions falls back to the replay");
        check(r.any_since("world.dobj_recv ok=1 ent=150,0,0 fx=1 kind=explode mode=replay"),
              "fallback replay swaps the mesh instead of hiding the barrel");
    }

    // 9. dobjhookr=9000 hook radius vs dobjr=2500 poll radius + note_ixtap edge flush.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        r.exec("role host");
        r.exec("flag dobj 1");
        r.exec("flag dobjgen 1");
        r.exec("flag dobjr 2500");
        r.exec("flag dobjhookr 9000");
        r.exec("flag dobjfx 0");
        r.exec("flag meshsafe 1");
        r.exec("flag doors 0");
        r.exec("flag ien 0");
        r.exec("level LvlH");
        r.exec("gate kh 1");
        r.exec("pawn 0 0 0");
        r.exec("time 1.0");
        r.exec("tick");
        r.exec("obj H_IN BP_DestructibleObject_C DestructibleObject destr 6000 0 0");
        r.exec("mesh H_IN SM_foo_potato_01_c");
        r.exec("obj H_OUT BP_DestructibleObject_C DestructibleObject destr 9500 0 0");
        r.exec("mesh H_OUT SM_foo_potato_01_c");
        r.exec("hook_pre H_IN");
        r.exec("hook_pre H_OUT");
        r.exec("destroy H_IN");
        r.exec("destroy H_OUT");
        r.exec("hook_post -");
        r.tick_from = r.env.trace.size();
        r.exec("time 1.2");
        r.exec("tick");
        check(r.any_since("key=600,0,0") && !r.any_since("key=950,0,0"),
              "dobjhookr=9000 accepts 60m hook break and rejects 95m hook break");
        check(r.env.flushes == 1 && r.env.p0_flushes == 0,
              "dobj_hook_ev break calls lane-safe flush_out() (not p0_only)");

        Runner dr;
        dr.env.datadir = datadir;
        World dw(dr.env);
        dr.w = &dw;
        dr.exec("role host");
        dr.exec("flag doors 1");
        dr.exec("flag dobj 0");
        dr.exec("flag ien 0");
        dr.exec("pawn 0 0 0");
        dr.exec("obj D1 BP_DoorView_C DoorView door 100 0 0");
        dr.exec("yaw D1 0");
        dr.exec("time 1.0");
        dr.exec("tick");
        dr.exec("yaw D1 90");
        dr.exec("time 1.1");
        dw.note_ixtap(1.1, "D1");
        dr.tick_from = dr.env.trace.size();
        dr.exec("tick");
        check(dr.any_since("world.door_state key=10,0,0 open=1") && dr.env.flushes == 1 && dr.env.p0_flushes == 0,
              "note_ixtap triggers immediate door scan + lane-safe flush_out() (not p0_only)");
    }

    // 10. Track 11D: dobj_broken export/restore + BP_FireBallAnomaly_C moving-anomaly sync & matchR=2000.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        r.exec("role host");
        r.exec("flag dobj 1");
        r.exec("flag dobjgen 1");
        r.exec("flag doors 0");
        r.exec("flag ien 0");
        w.restore_dobj_broken({"50,0,0"});
        check(w.export_dobj_broken() == std::vector<std::string>{"50,0,0"},
              "dobj_broken export reflects restored keys before init");
        r.exec("level Lvl1");
        r.exec("gate kh 1");
        r.exec("pawn 0 0 0");
        r.exec("obj CRATE BP_DestructibleObject_C DestructibleObject destr 500 0 0");
        r.exec("time 1.0");
        r.exec("tick");
        check(r.any_since("world.dobj_rehide key=50,0,0"),
              "restored dobj_broken survives init/level/pawn dobj_reset and hides crate");
        check(w.out_z().find("50,0,0") != std::string::npos, "restored dobj_broken is queued in #Z");

        // Watched @1 loot crate export/restore also inserts stripped "x,y,z" so Host rehides intact crate on reload
        Runner wr1;
        wr1.env.datadir = datadir;
        World ww1(wr1.env);
        wr1.w = &ww1;
        wr1.exec("role host");
        wr1.exec("flag dobj 1");
        wr1.exec("flag dobjgen 1");
        wr1.exec("flag doors 0");
        wr1.exec("flag ien 0");
        wr1.exec("level Lvl1");
        wr1.exec("gate kh 1");
        wr1.exec("pawn 0 0 0");
        wr1.exec("obj P4 BP_DestructibleObject_C DestructibleObject destr 600 0 0");
        wr1.exec("mesh P4 SM_ele_lamp_06");
        wr1.exec("phase P4 1");
        wr1.exec("time 1.0");
        wr1.exec("tick");
        wr1.exec("mesh P4 SM_ele_lamp_06_a");
        wr1.exec("time 2.0");
        wr1.exec("tick");
        auto wexp1 = ww1.export_dobj_broken();
        check(std::find(wexp1.begin(), wexp1.end(), "60,0,0@1") != wexp1.end(),
              "watched crate exports @1 key when smashed");

        Runner wr;
        wr.env.datadir = datadir;
        World ww(wr.env);
        wr.w = &ww;
        wr.exec("role host");
        wr.exec("flag dobj 1");
        wr.exec("flag dobjgen 1");
        wr.exec("flag doors 0");
        wr.exec("flag ien 0");
        ww.restore_dobj_broken(wexp1);
        auto wexp = ww.export_dobj_broken();
        check(std::find(wexp.begin(), wexp.end(), "60,0,0") != wexp.end() &&
                  std::find(wexp.begin(), wexp.end(), "60,0,0@1") != wexp.end(),
              "restore_dobj_broken keeps @1 key and inserts base x,y,z key for Host rehide");
        wr.exec("level Lvl1");
        wr.exec("gate kh 1");
        wr.exec("pawn 0 0 0");
        wr.exec("obj P4 BP_DestructibleObject_C DestructibleObject destr 600 0 0");
        wr.exec("mesh P4 SM_ele_lamp_06");
        wr.exec("phase P4 1");
        wr.exec("time 1.0");
        wr.exec("tick");
        check(wr.any_since("world.dobj_rehide key=60,0,0"),
              "watched @1 restore hides intact crate at base x,y,z after reload");

        Runner hr;
        hr.env.datadir = datadir;
        World hw(hr.env);
        hr.w = &hw;
        hr.exec("role host");
        hr.exec("flag anomsync 1");
        hr.exec("flag pwrldiag 1");
        hr.exec("pawn 0 0 0");
        hr.exec("obj FB BP_FireBallAnomaly_C Anomaly anom 1200 300 0");
        hr.exec("obj FB2 BP_FireBallAnomaly_C Anomaly anom 4000 300 0");
        hr.exec("time 1.0");
        hr.env.flushes = 0;
        hr.env.p0_flushes = 0;
        hw.anom_tick();
        std::string han = hw.out_an();
        check(han.find("BP_FireBallAnomaly_C;1200,300,0;M") != std::string::npos &&
                  han.find("BP_FireBallAnomaly_C;4000,300,0;M") != std::string::npos && hr.env.flushes == 0 &&
                  hr.env.p0_flushes == 0,
              "host anom_tick emits distinct multi-orb ;M entries without urgent flush");
        // A wandering orb moving through the player never emits anom_enter (it was re-sent every 3 s as
        // its key changed, so the Host force-activated it again and again); #AN ;M pose sync stays.
        hr.env.objs[(size_t)hr.env.find("FB")].pos = Vec3{0, 0, 0};
        hr.exec("time 1.3");
        hw.anom_tick();
        hr.exec("time 5.0");
        hw.anom_tick();
        check(!hr.any_since("world.anom_enter") && hr.env.p0_flushes == 0,
              "moving anomaly refreshes A.list coords but never emits anom_enter");
        size_t probes = 0;
        for (const auto &t : hr.env.trace)
            if (t.find("world.anom_move_probe cls=BP_FireBallAnomaly_C") != std::string::npos)
                ++probes;
        check(probes == 2, "anom_move_probe logs once per moving actor (2 orbs), not per tick");
        hr.env.p0_flushes = 0;
        hw.anom_on_activate(FakeEnv::ref(hr.env.find("FB")), "OnActiveStateStarted", true);
        hw.anom_on_activate(FakeEnv::ref(hr.env.find("FB")), "OnActivationStateStarted", false);
        check(hr.env.p0_flushes == 2 && hr.any_since("world.anom_hook_tx"),
              "host hook activations of a wanderer are published (the client resolves them through its binding)");

        Runner cr;
        cr.env.datadir = datadir;
        World cw(cr.env);
        cr.w = &cw;
        cr.exec("role client");
        cr.exec("flag anomsync 1");
        cr.exec("pawn 0 0 0");
        cr.exec("obj FB BP_FireBallAnomaly_C Anomaly anom 0 0 0");
        cr.exec("obj FB2 BP_FireBallAnomaly_C Anomaly anom 4000 0 0");
        // Test relaxed matchR (1200cm apart > 300cm static radius) before moving sync updates location
        cr.exec("remote AN 1;BP_FireBallAnomaly_C;1200,0,0");
        cr.exec("time 1.0");
        cw.frame();
        check(!cr.any_since("CALL FB.ForceActivateOnce()") && cr.any_since("why=moving_cls"),
              "wanderer #AN enter with no pose binding is never force-activated by position");
        cw.anom_on_activate(FakeEnv::ref(cr.env.find("FB")), "OnActivationStateStarted", false);
        check(cr.env.p0_flushes == 0 && !cr.any_since("world.anom_hook_tx"),
              "a client never publishes the activation of a wanderer (the host is authoritative)");
        // Test ;M moving pose sync updates two distinct FireBall orbs independently
        cr.exec("remote AN 2;BP_FireBallAnomaly_C;1200,300,0;M|3;BP_FireBallAnomaly_C;4200,500,0;M");
        cr.exec("time 1.1");
        cw.frame();
        Obj *fb = cr.env.get(FakeEnv::ref(cr.env.find("FB")));
        Obj *fb2 = cr.env.get(FakeEnv::ref(cr.env.find("FB2")));
        check(fb && fb->pos.x == 1200.0 && fb->pos.y == 300.0 && fb2 && fb2->pos.x == 4200.0 && fb2->pos.y == 500.0,
              "client applies multi-orb #AN ;M pose sync independently to both BP_FireBallAnomaly_C orbs");
    }

    // Wanderers: one classifier (table row, native base, observed motion), identity-bound pose stream, hunt target.
    {
        auto count_trace = [](const Runner &rr, const std::string &sub) {
            size_t n = 0;
            for (const auto &t : rr.env.trace)
                if (t.find(sub) != std::string::npos)
                    ++n;
            return n;
        };

        // Host: a class nobody listed becomes a wanderer once its root made three consecutive bounded steps.
        Runner hr;
        hr.env.datadir = datadir;
        World hw(hr.env);
        hr.w = &hw;
        hr.exec("role host");
        hr.exec("flag anomsync 1");
        hr.exec("flag pwrldiag 1");
        hr.exec("pawn 0 0 0");
        hr.exec("obj DRIFT BP_ModdedDrifter_C Anomaly anom 1000 0 0");
        hr.exec("obj STILL BP_ModdedStill_C Anomaly anom 1000 500 0");
        hr.exec("obj JUMP BP_ModdedJumper_C Anomaly anom 1000 900 0");
        hr.exec("obj POOL BP_ModdedPooled_C Anomaly anom 1000 1300 0");
        hr.exec("obj ELECM BP_ElectroAnomaly_C Anomaly anom 1000 1700 0");
        hr.exec("obj SPARK BP_Spark_C Anomaly,LightningBallAnomaly anom 500 0 0");
        hr.exec("obj MED BP_LightningBallMediumAnomaly_C Anomaly anom 700 0 0");
        const double scanAt[] = {1.0, 6.0, 11.0, 16.0};
        const double driftX[] = {1000, 1500, 2200, 3000};
        for (int i = 0; i < 4; ++i)
        {
            hr.exec("time " + str_num(scanAt[i]));
            hr.env.objs[(size_t)hr.env.find("DRIFT")].pos.x = driftX[i];
            // A row that does not say sm=1 stays put whatever it does.
            hr.env.objs[(size_t)hr.env.find("ELECM")].pos.x = driftX[i];
            // Jumps far beyond any walk, scan after scan: relocations, not roaming.
            hr.env.objs[(size_t)hr.env.find("JUMP")].pos.x = (i % 2 == 1) ? 5500 : -5500;
            // A pooled actor goes out and comes back: two bounded steps, never three.
            hr.env.objs[(size_t)hr.env.find("POOL")].pos.x = (i == 1 || i == 2) ? 4000 : 1000;
            hw.anom_tick();
            if (i == 0)
            {
                const std::string a0 = hw.out_an();
                check(a0.find("BP_ModdedDrifter_C") == std::string::npos,
                      "an unlisted class that has not moved yet is not a wanderer");
                check(a0.find("BP_Spark_C;500,0,0;M") != std::string::npos &&
                          a0.find("BP_LightningBallMediumAnomaly_C;700,0,0;M") != std::string::npos,
                      "wanderers named by the data (row, native base) publish #AN ;M from the first scan");
            }
            if (i == 2)
                check(!hr.any_since("world.anom_move act=detected"),
                      "two bounded steps are not yet roaming (a relocation or a pool trip is not a wanderer)");
        }
        const std::string an = hw.out_an();
        check(an.find("BP_ModdedDrifter_C;3000,0,0;M") != std::string::npos &&
                  hr.any_since("world.anom_move act=detected cls=BP_ModdedDrifter_C"),
              "an unlisted class whose root made three consecutive bounded steps becomes a wanderer");
        check(an.find("BP_ModdedStill_C") == std::string::npos && an.find("BP_ModdedJumper_C") == std::string::npos &&
                  an.find("BP_ModdedPooled_C") == std::string::npos,
              "stationary, relocated and pooled actors never publish #AN ;M");
        check(an.find("BP_ElectroAnomaly_C") == std::string::npos, "a table row without sm=1 always wins over motion");
        check(hw.anom_stats().mv_tx >= 3, "mv_tx counts published wanderer poses");
        check(count_trace(hr, "world.anom_move_probe_ref cls=BP_Spark_C by=chain") == 1 &&
                  count_trace(hr, "chain: BP_Spark_C > Anomaly > LightningBallAnomaly") >= 1,
              "pwrldiag probe prints the class chain once per wanderer");

        // Host hunt target: the best slotted setup wins among the players in range; only a remote winner is steered.
        {
            Runner r;
            r.env.datadir = datadir;
            World w(r.env);
            r.w = &w;
            r.exec("role host");
            r.exec("flag anomsync 1");
            r.exec("pawn 0 0 0");
            r.exec("obj MED BP_LightningBallMediumAnomaly_C Anomaly anom 1000 0 0");
            Env::HuntPlayer me, joiner;
            me.id = 1;
            me.local = true;
            me.pos = {1100, 0, 0};
            joiner.id = 2;
            joiner.pos = {1100, 150, 0};
            joiner.artifacts = {"AArtifactWeirdBall"};
            r.env.hunters = {me, joiner};
            r.env.steer_ok = true;
            r.exec("time 1.0");
            w.anom_tick();
            check(r.env.steered.size() == 1 && r.env.steered[0] == "MED@1100,150,0" &&
                      r.any_since("world.anom_hunt act=target cls=BP_LightningBallMediumAnomaly_C pid=2"),
                  "a wanderer that hunts slotted artifacts is steered to the remote player holding them");
            r.env.hunters[0].artifacts = {"AArtifactWeirdBall", "AArtifactWeirdBolt"};
            r.env.steered.clear();
            r.exec("time 2.0");
            w.anom_tick();
            check(r.env.steered.empty(), "the host's own better setup stays with the native scan, no steering");
            r.env.hunters[0].artifacts.clear();
            r.env.hunters[1].artifacts.clear();
            r.exec("time 3.0");
            w.anom_tick();
            check(r.env.steered.empty(), "nobody with a slotted artifact is ever a hunt target");
            r.env.hunters[1].artifacts = {"SomeArmorSid"};
            r.exec("time 4.0");
            w.anom_tick();
            check(r.env.steered.empty(), "worn items that are not artifacts never make a hunt target");

            Runner n;
            n.env.datadir = datadir;
            World nw(n.env);
            n.w = &nw;
            n.exec("role host");
            n.exec("flag anomsync 1");
            n.exec("pawn 0 0 0");
            n.exec("obj MED BP_LightningBallMediumAnomaly_C Anomaly anom 1000 0 0");
            n.env.hunters = {me, joiner};
            n.env.steer_ok = false;
            n.env.lever_present = true;
            n.exec("time 1.0");
            nw.anom_tick();
            check(n.any_since("world.anom_hunt act=no_lever cls=BP_LightningBallMediumAnomaly_C pid=2") &&
                      nw.anom_stats().hunt_nolever == 1 && nw.anom_stats().hunt_tgt == 0,
                  "a hunt steer that fails is reported, not faked");

            // No lever on the build: asked once, logged once, and no player or slot is ever read.
            Runner z;
            z.env.datadir = datadir;
            World zw(z.env);
            z.w = &zw;
            z.exec("role host");
            z.exec("flag anomsync 1");
            z.exec("pawn 0 0 0");
            z.exec("obj MED BP_LightningBallMediumAnomaly_C Anomaly anom 1000 0 0");
            z.env.hunters = {me, joiner};
            for (int k = 1; k <= 4; ++k)
            {
                z.exec("time " + str_num(k));
                zw.anom_tick();
            }
            check(z.env.hunt_calls == 0 && count_trace(z, "world.anom_hunt act=no_lever") == 1 &&
                      zw.anom_stats().hunt_nolever == 0,
                  "without a steering lever the hunt choice does no work and says so once");
        }

        // Client: ;M for a class the table does not list is accepted, binds the nearest same-class actor once,
        // and keeps that identity while the host pose moves on.
        Runner cr;
        cr.env.datadir = datadir;
        World cw(cr.env);
        cr.w = &cw;
        cr.exec("role client");
        cr.exec("flag anomsync 1");
        cr.exec("pawn 0 0 0");
        cr.exec("obj NEAR BP_Spark_C Anomaly,LightningBallAnomaly anom 0 0 0");
        cr.exec("obj FAR BP_Spark_C Anomaly,LightningBallAnomaly anom 3500 0 0");
        cr.exec("remote AN 1;BP_Spark_C;1200,0,0;M|9;Roam;0,0,0;R");
        cr.exec("time 1.0");
        cw.frame();
        Obj *nr = cr.env.get(FakeEnv::ref(cr.env.find("NEAR")));
        Obj *fr = cr.env.get(FakeEnv::ref(cr.env.find("FAR")));
        check(nr && nr->pos.x == 1200.0 && fr && fr->pos.x == 3500.0 && cw.anom_stats().mv_bind == 1,
              "client accepts ;M for an unlisted class and binds the nearest local actor");
        check(cr.any_since("CALL NEAR.SetActorTickEnabled(false)") && !nr->tick_en,
              "a bound wanderer copy has its native tick held off");
        cr.exec("remote AN 2;BP_Spark_C;1500,0,0;M");
        cr.exec("time 1.3");
        cw.frame();
        cr.exec("remote AN 3;BP_Spark_C;1800,0,0;M");
        cr.exec("time 1.6");
        cw.frame();
        check(cw.anom_stats().mv_bind == 1 && count_trace(cr, "world.anom_move_rx act=bind") == 1 &&
                  fr->pos.x == 3500.0 && nr->pos.x > 1500.0 && nr->pos.x < 2500.0,
              "the binding is kept as the host pose moves (one bind, same actor, smooth follow)");
        // Native AI drift: the local copy ends up far from the host ball; activation still reaches it by identity.
        nr->pos = {-2000, 0, 0};
        cr.exec("remote AN 4;BP_Spark_C;1850,0,0;1");
        cr.exec("time 1.65");
        cw.frame();
        check(cr.any_since("CALL NEAR.ForceActivateOnce()") && !cr.any_since("why=not_found"),
              "activation of a wanderer resolves through its binding even when the copies are >300 cm apart");
        check(cr.any_since("CALL NEAR.SetActorTickEnabled(true)"),
              "the held-off tick is opened for the activation window");
        // Older shapes keep parsing: a plain 3-field entry for a stationary class still resolves by position.
        cr.exec("obj ELEC BP_ElectroAnomaly_C Anomaly anom 5000 5000 0");
        cr.exec("remote AN 5;BP_ElectroAnomaly_C;5000,5000,0");
        cr.exec("time 2.0");
        cw.frame();
        check(cr.any_since("CALL ELEC.ForceActivateOnce()"),
              "older 3-field activation entries still resolve by position");

        // No lever on the engine build: logged once, the pose is still written every frame.
        Runner lr;
        lr.env.datadir = datadir;
        World lw(lr.env);
        lr.w = &lw;
        lr.exec("role client");
        lr.exec("flag anomsync 1");
        lr.exec("pawn 0 0 0");
        lr.exec("obj BALL BP_Spark_C Anomaly,LightningBallAnomaly anom 0 0 0");
        lr.exec("prop BALL nolever 1");
        lr.exec("remote AN 1;BP_Spark_C;1000,0,0;M|9;Roam;0,0,0;R");
        lr.exec("time 1.0");
        lw.frame();
        lr.exec("time 1.1");
        lw.frame();
        lr.exec("time 1.2");
        lw.frame();
        check(lr.any_since("world.anom_move act=no_lever cls=BP_Spark_C") && lw.anom_stats().mv_nolever == 1 &&
                  count_trace(lr, "SETLOC BALL") >= 3,
              "without a tick lever the follower reports it and snaps the pose every frame");

        // The lever is switchable: anomroamlock 0 leaves the native tick alone.
        Runner fr2;
        fr2.env.datadir = datadir;
        World fw(fr2.env);
        fr2.w = &fw;
        fr2.exec("role client");
        fr2.exec("flag anomsync 1");
        fr2.exec("flag anomroamlock 0");
        fr2.exec("pawn 0 0 0");
        fr2.exec("obj BALL BP_Spark_C Anomaly,LightningBallAnomaly anom 0 0 0");
        fr2.exec("remote AN 1;BP_Spark_C;1000,0,0;M|9;Roam;0,0,0;R");
        fr2.exec("time 1.0");
        fw.frame();
        check(!fr2.any_since("SetActorTickEnabled") && fr2.env.objs[(size_t)fr2.env.find("BALL")].pos.x == 1000.0,
              "anomroamlock 0 keeps the native tick and still follows the pose");

        // The tick is held off only while the host advertises that it relays activations, and only for classes the
        // data or the native chain name as wanderers.
        {
            struct Rig
            {
                Runner r;
                World w;
                explicit Rig(const std::string &dd) : w(r.env)
                {
                    r.env.datadir = dd;
                    r.w = &w;
                    r.exec("role client");
                    r.exec("flag anomsync 1");
                    r.exec("pawn 0 0 0");
                }
                bool ball_ticking()
                {
                    return r.env.objs[(size_t)r.env.find("BALL")].tick_en;
                }
                void lock(const char *cls, const char *anc, bool relay)
                {
                    r.exec(std::string("obj BALL ") + cls + " " + anc + " anom 0 0 0");
                    r.exec(std::string("remote AN 1;") + cls + ";1000,0,0;M" + (relay ? "|9;Roam;0,0,0;R" : ""));
                    r.exec("time 1.0");
                    w.frame();
                }
            };
            Rig nrly(datadir);
            nrly.lock("BP_Spark_C", "Anomaly,LightningBallAnomaly", false);
            check(nrly.ball_ticking() && !nrly.r.any_since("SetActorTickEnabled") &&
                      nrly.r.env.objs[(size_t)nrly.r.env.find("BALL")].pos.x == 1000.0,
                  "a host that does not advertise the activation relay: pose is followed, the tick stays on");
            nrly.r.exec("remote AN 2;BP_Spark_C;1100,0,0;M|9;Roam;0,0,0;R");
            nrly.r.exec("time 1.2");
            nrly.w.frame();
            check(!nrly.ball_ticking(), "the tick is held off as soon as the host advertises the relay");
            nrly.r.exec("remote AN 3;BP_Spark_C;1300,0,0;M");
            nrly.r.exec("time 7.5");
            nrly.w.frame();
            check(nrly.ball_ticking(), "when the host stops advertising the relay the held-off tick is given back");

            Rig mo(datadir);
            mo.lock("BP_ModdedDrifter_C", "Anomaly", true);
            check(mo.ball_ticking() && !mo.r.any_since("SetActorTickEnabled") &&
                      mo.r.env.objs[(size_t)mo.r.env.find("BALL")].pos.x == 1000.0,
                  "a class known to the host's motion detector alone is followed but never tick-locked");

            // Every way out of the session gives the tick back.
            Rig fl(datadir), ro(datadir), se(datadir), sd(datadir);
            for (Rig *g : {&fl, &ro, &se, &sd})
            {
                g->lock("BP_Spark_C", "Anomaly,LightningBallAnomaly", true);
                check(!g->ball_ticking(), "release setup: the wanderer copy is held off");
            }
            fl.r.exec("flag anomsync 0");
            fl.w.frame();
            check(fl.ball_ticking() && fl.r.any_since("world.anom_move act=release_all why=anomsync_off"),
                  "anomsync 0 gives the held-off tick back");
            ro.r.exec("role host");
            ro.w.frame();
            check(ro.ball_ticking() && ro.r.any_since("act=release_all why=host"),
                  "becoming the host gives the held-off tick back");
            se.r.env.sessions = 0;
            se.w.frame();
            check(se.ball_ticking() && se.r.any_since("act=release_all why=session_end"),
                  "the end of the session gives the held-off tick back");
            sd.w.anom_roam_release_all("shutdown");
            check(sd.ball_ticking() && sd.r.any_since("act=release_all why=shutdown"),
                  "hot reload / port off (anom_roam_release_all) gives the held-off tick back");
        }

        // End to end: a joiner next to a held-off ball is still zapped, because the host relays the activation.
        {
            Runner hr2;
            hr2.env.datadir = datadir;
            World hw2(hr2.env);
            hr2.w = &hw2;
            hr2.exec("role host");
            hr2.exec("flag anomsync 1");
            hr2.exec("pawn 0 0 0");
            hr2.exec("obj MED BP_LightningBallMediumAnomaly_C Anomaly anom 1000 0 0");
            hr2.exec("time 1.0");
            hw2.anom_tick();
            const std::string poseBatch = hw2.out_an().substr(4); // the "#AN:" tag is the lane, not the payload

            Runner jr;
            jr.env.datadir = datadir;
            World jw(jr.env);
            jr.w = &jw;
            jr.exec("role client");
            jr.exec("flag anomsync 1");
            jr.exec("pawn 0 0 0");
            jr.exec("obj MED BP_LightningBallMediumAnomaly_C Anomaly anom 3000 0 0");
            jr.exec("remote AN " + poseBatch);
            jr.exec("time 1.0");
            jw.frame();
            check(!jr.env.objs[(size_t)jr.env.find("MED")].tick_en,
                  "the host's pose batch carries the relay advertisement and the joiner's copy is held off");
            hr2.exec("time 1.2");
            hw2.anom_on_activate(FakeEnv::ref(hr2.env.find("MED")), "OnActivationStateStarted", false);
            jr.exec("remote AN " + hw2.out_an().substr(4));
            jr.exec("time 1.3");
            jw.frame();
            check(jr.any_since("CALL MED.ForceActivateOnce()") && jr.any_since("world.anom_rx ok=1 act=force_activate"),
                  "the joiner's held-off ball still discharges: the host's activation relay reaches it");
        }

        // Two host balls of one class keep two bindings, and the host copy never binds (the host classifies).
        Runner tr;
        tr.env.datadir = datadir;
        World tw(tr.env);
        tr.w = &tw;
        tr.exec("role client");
        tr.exec("flag anomsync 1");
        tr.exec("pawn 0 0 0");
        tr.exec("obj A BP_ModdedDrifter_C Anomaly anom 0 0 0");
        tr.exec("obj B BP_ModdedDrifter_C Anomaly anom 100 0 0");
        tr.exec("remote AN 1;BP_ModdedDrifter_C;300,0,0;M|2;BP_ModdedDrifter_C;2500,0,0;M");
        tr.exec("time 1.0");
        tw.frame();
        tr.exec("remote AN 3;BP_ModdedDrifter_C;2700,0,0;M|4;BP_ModdedDrifter_C;500,0,0;M");
        tr.exec("time 1.2");
        tw.frame();
        Obj *oa = tr.env.get(FakeEnv::ref(tr.env.find("A")));
        Obj *ob = tr.env.get(FakeEnv::ref(tr.env.find("B")));
        check(tw.anom_stats().mv_bind == 2 && oa && ob && ob->pos.x > 250 && ob->pos.x < 700 && oa->pos.x > 2000,
              "two host wanderers of one class follow their own streams by continuity");
    }

    // Hunt target choice (pure): tier order, empty slots, range, ties.
    {
        auto cand = [](int64_t id, double dist, std::vector<int> tiers) {
            wl::HuntCand c;
            c.id = id;
            c.dist = dist;
            c.tiers = std::move(tiers);
            return c;
        };
        check(wl::hunt_pick({cand(1, 100, {}), cand(2, 100, {})}, 300, true, "b").idx == -1,
              "players without a slotted artifact are never hunted");
        check(wl::hunt_pick({cand(1, 100, {1, 1, 1}), cand(2, 100, {3})}, 300, true, "b").idx == 1,
              "the higher best tier wins over more lower-tier artifacts");
        check(wl::hunt_pick({cand(1, 100, {3, 1}), cand(2, 100, {3})}, 300, true, "b").idx == 0,
              "equal best tier: the longer setup wins");
        check(wl::hunt_pick({cand(1, 500, {3}), cand(2, 100, {1})}, 300, true, "b").idx == 1,
              "a player beyond the hunt range is not a candidate");
        check(wl::hunt_pick({cand(1, 100, {3})}, 300, false, "b").idx == -1,
              "a wanderer that also sees loose artifacts is left to the native scan");
        bool seen1 = false, seen2 = false, stable = true;
        for (int k = 0; k < 32; ++k)
        {
            const std::string key = "ball" + std::to_string(k);
            const wl::HuntPick a = wl::hunt_pick({cand(7, 100, {2}), cand(9, 100, {2})}, 300, true, key);
            const wl::HuntPick b = wl::hunt_pick({cand(9, 100, {2}), cand(7, 100, {2})}, 300, true, key);
            // Same winner regardless of candidate order: a is {7,9}, b is {9,7}.
            stable = stable && a.tied == 2 && ((a.idx == 0) == (b.idx == 1));
            (a.idx == 0 ? seen1 : seen2) = true;
        }
        check(stable && seen1 && seen2, "equal setups are a deterministic per-ball coin, independent of list order");
    }

    // Arch/Spline anomalies are resolved by class probes, not by a capped sweep of every placed actor.
    {
        // Exact class matching: a world prop that only shares an anomaly word must never classify.
        check(arch_kind_of("BP_LightBulb_C") == 0 && arch_kind_of("BP_MistVolume_C") == 0 &&
                  arch_kind_of("BP_VortexDecal_C") == 0,
              "arch_kind_of rejects props whose class only contains Bulb/Mist/Vortex");
        check(arch_kind_of("BP_FireBreathArchiAnomaly_C") == 'T' && arch_kind_of("BP_BulbAnomaly_C") == 'Q' &&
                  arch_kind_of("BP_WaterElectroTornado_Spline_C") == 'S' &&
                  arch_kind_of("BP_WaterTornado_Spline_C") == 'S' && arch_kind_of("BP_VortexAnomaly_C") == 'S' &&
                  arch_kind_of("BP_WanderingLightsArchiAnomaly_C") == 'L' && arch_kind_of("BP_MistAnomaly_C") == 'M' &&
                  arch_kind_of("BP_VortexAnomaly") == 'S',
              "arch_kind_of accepts every arch/spline anomaly class with and without the _C suffix");
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        r.exec("role host");
        r.exec("flag anomsync 1");
        r.exec("pawn 0 0 0");
        // World props that merely contain Bulb/Mist/Vortex must never be routed as anomalies.
        r.exec("obj L1 BP_LightBulb_C Actor,AActor other 1000 0 0");
        r.exec("obj M1 BP_MistVolume_C Actor,AActor other 2000 0 0");
        r.exec("obj V1 BP_VortexDecal_C Actor,AActor other 3000 0 0");
        r.exec("obj T1 BP_FireBreathArchiAnomaly_C Actor,AActor other 4000 0 0");
        r.exec("obj B1 BP_BulbAnomaly_C Actor,AActor other 5000 0 0");
        r.exec("obj W1 BP_WaterTornado_Spline_C Actor,AActor other 6000 0 0");
        r.exec("obj S1 BP_MistAnomaly_C Actor,AActor other 7000 0 0");
        // More placed arch actors than the old 8000-actor sweep could reach, all far outside every mirror radius.
        for (int i = 0; i < 8100; ++i)
        {
            int oi =
                r.env.add("WL" + std::to_string(i), "BP_WanderingLightsArchiAnomaly_C", {"Actor", "AActor"}, "other");
            Obj &o = r.env.objs[(size_t)oi];
            o.listed = true;
            o.has_pos = true;
            o.pos = {200000.0 + i * 10.0, 0, 0};
        }
        r.exec("time 1");
        r.exec("tick");
        check(r.any_since("world.aa_scan ok=1 actors=8104 probes=8"),
              "arch scan finds every arch actor past 8000 through class probes");
        check(!r.any_since("BP_LightBulb_C;") && !r.any_since("BP_MistVolume_C;") && !r.any_since("BP_VortexDecal_C;"),
              "arch scan rejects props whose class only contains Bulb/Mist/Vortex");
    }

    // 'S' spline phase: the root stays at the spline origin and a child component travels, so the mirror must carry
    // that child's world location.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        r.exec("role host");
        r.exec("flag anomsync 1");
        r.exec("pawn 0 0 0");
        int ai = r.env.add("WT", "BP_WaterElectroTornado_Spline_C", {"Actor", "AActor"}, "other");
        Obj &a = r.env.objs[(size_t)ai];
        a.listed = true;
        a.has_pos = true;
        a.pos = {0, 0, 0};
        auto comp = [&](const char *id, const char *cls, const char *fname, const Vec3 &p) {
            int ci = r.env.add(id, cls, {"SceneComponent"}, "comp");
            Obj &c = r.env.objs[(size_t)ci];
            c.owner = ai;
            c.fname = fname;
            c.has_pos = true;
            c.pos = p;
            return ci;
        };
        int root = comp("WT/Root", "SceneComponent", "DefaultSceneRoot", Vec3{0, 0, 0});
        comp("WT/Spline", "SplineComponent", "Spline", Vec3{0, 0, 0});
        int follower = comp("WT/Follower", "SphereComponent", "TornadoCollision", Vec3{1000, 0, 0});
        r.env.objs[(size_t)ai].comps["RootComponent"] = root;
        r.exec("time 1");
        r.exec("tick");
        check(r.any_since("#AA:1;BP_WaterElectroTornado_Spline_C;1000,0,0;S"),
              "spline actor mirrors the moving child instead of the parked root");
        check(!r.any_since(";BP_WaterElectroTornado_Spline_C;0,0,0;S"), "spline actor never publishes its parked root");
        r.env.objs[(size_t)follower].pos = {2000, 0, 0};
        r.exec("time 1.2");
        r.exec("tick");
        check(r.any_since("2;BP_WaterElectroTornado_Spline_C;2000,0,0;S"),
              "spline actor follows the child along the curve");
    }

    // A spline actor whose root itself travels (the vortex anomaly) mirrors the root, not a child riding on it.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        r.exec("role host");
        r.exec("flag anomsync 1");
        r.exec("pawn 0 0 0");
        int ai = r.env.add("VP", "BP_VortexAnomaly_C", {"Actor", "AActor"}, "other");
        Obj &a = r.env.objs[(size_t)ai];
        a.listed = true;
        a.has_pos = true;
        a.pos = {5000, 0, 0};
        auto comp = [&](const char *id, const char *cls, const char *fname, const Vec3 &p) {
            int ci = r.env.add(id, cls, {"SceneComponent"}, "comp");
            Obj &c = r.env.objs[(size_t)ci];
            c.owner = ai;
            c.fname = fname;
            c.has_pos = true;
            c.pos = p;
            return ci;
        };
        r.env.objs[(size_t)ai].comps["RootComponent"] =
            comp("VP/Root", "SceneComponent", "DefaultSceneRoot", Vec3{5000, 0, 0});
        comp("VP/Spline", "SplineComponent", "Spline", Vec3{5000, 0, 0});
        int child = comp("VP/VFX", "SphereComponent", "VortexParticle", Vec3{8000, 0, 0});
        r.exec("time 1");
        r.exec("tick");
        r.env.objs[(size_t)ai].pos = {6000, 0, 0};
        r.env.objs[(size_t)child].pos = {9000, 0, 0};
        r.exec("time 1.2");
        r.exec("tick");
        check(r.any_since("2;BP_VortexAnomaly_C;6000,0,0;S"),
              "travelling spline root is mirrored once it is seen moving");
    }

    // Receiver side of 'S': the child component (and its co-moving siblings) move, the root stays parked.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        r.exec("role client");
        r.exec("flag anomsync 1");
        r.exec("pawn 900000 0 0");
        int ai = r.env.add("WD", "BP_WaterTornado_Spline_C", {"Actor", "AActor"}, "other");
        Obj &a = r.env.objs[(size_t)ai];
        a.listed = true;
        a.has_pos = true;
        a.pos = {0, 0, 0};
        auto comp = [&](const char *id, const char *cls, const char *fname, const Vec3 &p) {
            int ci = r.env.add(id, cls, {"SceneComponent"}, "comp");
            Obj &c = r.env.objs[(size_t)ci];
            c.owner = ai;
            c.fname = fname;
            c.has_pos = true;
            c.pos = p;
            return ci;
        };
        int root = comp("WD/Root", "SceneComponent", "DefaultSceneRoot", Vec3{0, 0, 0});
        comp("WD/Spline", "SplineComponent", "Spline", Vec3{0, 0, 0});
        int follower = comp("WD/Follower", "SphereComponent", "VortexParticle", Vec3{1000, 0, 0});
        int sibling = comp("WD/Damage", "SphereComponent", "DamageSphere", Vec3{1000, 100, 0});
        r.env.objs[(size_t)ai].comps["RootComponent"] = root;
        r.exec("time 1");
        r.tick();
        r.exec("remote AA 1;BP_WaterTornado_Spline_C;3000,0,0;S");
        r.exec("time 2");
        r.tick();
        const Obj &f = r.env.objs[(size_t)follower];
        const Obj &s = r.env.objs[(size_t)sibling];
        const Obj &rt = r.env.objs[(size_t)root];
        check(f.pos.x == 3000.0 && s.pos.x == 3000.0 && s.pos.y == 100.0,
              "client moves the spline follower and its co-moving sibling together");
        check(rt.pos.x == 0.0 && rt.pos.y == 0.0, "client leaves the spline actor root parked");
        check(r.any_since("SETCOMPLOC WD/Follower 3000,0,0"), "client writes the follower component location");
    }

    // Soap bubbles pop on the client too, and replaying a received pop must not echo it back.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        r.exec("role client");
        r.exec("flag anomsync 1");
        r.exec("pawn 1000 0 0");
        int bi = r.env.add("BB1", "BP_SoapBubbleAnomaly_C", {"Anomaly"}, "anom");
        Obj &b = r.env.objs[(size_t)bi];
        b.listed = true;
        b.has_pos = true;
        b.pos = {300, 0, 0};
        int ni = r.env.add("BB1/ExplosionParticle", "NiagaraComponent", {}, "comp");
        Obj &n = r.env.objs[(size_t)ni];
        n.owner = bi;
        n.fname = "ExplosionParticle";
        n.vis = true;
        n.act = false;
        r.exec("time 1");
        r.exec("tick");
        check(!r.any_since(";B"), "no bubble pop is broadcast before the explosion effect runs");
        n.act = true;
        r.exec("time 2");
        r.exec("tick");
        check(r.any_since("#AN:1;BP_SoapBubbleAnomaly_C;300,0,0;B"), "client bubble pop is broadcast to the host");
        r.exec("remote AN 1;BP_SoapBubbleAnomaly_C;300,0,0;B");
        r.exec("time 3");
        r.exec("tick");
        check(r.any_since("CALL BB1/ExplosionParticle.Activate(true)"), "received bubble pop is replayed locally");
        check(!r.any_since("OUT #AN:"), "replayed bubble pop is not echoed back to the sender");
    }

    // 11. dobj: a remote key with no loaded actor waits in `pending` (digest stays clean) and migrates into
    //     `broken` once its actor streams in, on the bounded retry cadence.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role client",
            "flag dobj 1",
            "flag doors 0",
            "flag dobjgen 1",
            "flag dobjfast 1",
            "flag dobjfsec 0.15",
            "flag dobjfmiss 1",
            "flag dobjsec 1",
            "flag dobjfx 0",
            "flag meshsafe 1",
            "flag dobjstat 1",
            "level LvlA",
            "gate k1 1",
            "pawn 0 0 0",
            "obj P1 BP_DestructibleObject_C DestructibleObject destr 300 0 0",
            "mesh P1 SM_foo_potato_01_c",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        r.exec("remote Z 90,0,0");
        r.exec("time 1.5");
        r.exec("tick");
        check(r.any_since("world.dobj_recv ok=0 why=not_found pending=1 ent=90,0,0"),
              "unresolved #Z key is parked as pending");
        const uint64_t parked = w.digest();
        check(parked != 0, "pending key counts in the world digest");
        r.exec("obj P3 BP_DestructibleObject_C DestructibleObject destr 900 0 0");
        r.exec("mesh P3 SM_foo_potato_01_c");
        r.exec("time 6.0");
        r.exec("tick");
        check(!r.any_since("world.dobj_recv ok=1 ent=90,0,0"), "pending key waits for the retry cadence");
        r.exec("time 6.8");
        r.exec("tick");
        check(r.any_since("world.dobj_recv ok=1 ent=90,0,0"), "pending key migrates once its actor streams in");
        check(w.digest() == parked, "migrating a pending key keeps the world digest");
    }

    // 12. O transition seq: every door transition gets a fresh seq on the wire, so a re-opened door is not
    //     swallowed by NetRel's 300 s text dedupe. Receive accepts the seq form.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role host",       "flag doors 1", "flag doorfix 1", "flag doorrot 1", "flag doorr 2000",
            "flag doorhold 2", "flag ien 0",   "flag dobj 0",    "pawn 0 0 0",     "obj D1 DoorView - door 500 0 0",
            "yaw D1 0",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        r.exec("setyaw D1 90");
        r.exec("time 4");
        r.exec("tick");
        check(r.any_since("OUT #O:50,0,0;1;1"), "door open emits O text with transition seq 1");
        r.exec("setyaw D1 0");
        r.exec("time 8");
        r.exec("tick");
        check(r.any_since("OUT #O:50,0,0;0;2"), "door close emits O text with transition seq 2");
        r.exec("setyaw D1 90");
        r.exec("time 12");
        r.exec("tick");
        check(r.any_since("OUT #O:50,0,0;1;3"), "re-open emits a fresh O text (seq 3), distinct from the first open");
    }

    // 13. Multi-client O merge: a "key;st;seq" door entry reads its lock status from the field after the key.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role client", "flag doors 1", "flag doorfix 1", "views 2", "pawn 0 0 0", "obj D1 DoorView - door 500 0 0",
            "yaw D1 0",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        r.exec("vremote 1 O 10,0,0;u;3");
        r.exec("time 2");
        r.exec("tick");
        check(r.any_since("world.doorlock_miss why=not_found pending=1 key=10,0,0") && !r.any_since("key=10,0,0;"),
              "multi-client O entry key;u;seq reads the lock status and drops the seq");
    }

    // 13b. Two views report one door's open state: the newest report wins and the stale open entry is not applied.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role client", "flag doors 1", "flag doorfix 1", "views 2", "pawn 0 0 0", "obj D1 DoorView - door 500 0 0",
            "yaw D1 0",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        r.exec("vremote 1 O 50,0,0;1;5");
        r.exec("time 2");
        r.exec("tick");
        check(r.any_since("CALL D1.ForceOpenDoor()"), "multi-client O entry key;1;seq opens the door from view 1");
        r.exec("time 3");
        r.exec("remote O 50,0,0;0;7");
        r.exec("tick");
        check(r.any_since("CALL D1.ForceCloseDoor()") && !r.any_since("CALL D1.ForceOpenDoor()"),
              "multi-client O key;0;seq from the newer view closes the door and the stale open entry is dropped");
    }

    // 14. A host relays a #Z key it cannot resolve yet, so 3rd+ clients still learn of the break.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role host",
            "views 2",
            "flag dobj 1",
            "flag dobjgen 1",
            "flag doors 0",
            "flag ien 0",
            "flag dobjfast 1",
            "flag dobjfsec 0.15",
            "flag dobjfmiss 1",
            "flag dobjsec 1",
            "flag dobjfx 0",
            "flag meshsafe 1",
            "level LvlA",
            "gate k1 1",
            "pawn 0 0 0",
            "obj P1 BP_DestructibleObject_C DestructibleObject destr 300 0 0",
            "mesh P1 SM_foo_potato_01_c",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        r.exec("remote Z 90,0,0");
        r.exec("time 1.5");
        r.exec("tick");
        check(r.any_since("world.dobj_recv ok=0 why=not_found pending=1 ent=90,0,0"),
              "host parks an unresolved #Z key as pending");
        check(w.out_z().find("90,0,0") != std::string::npos, "host relays the parked #Z key to 3rd+ clients");
    }
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        const char *setup[] = {
            "role client", "flag doors 1", "flag doorfix 1", "pawn 0 0 0", "obj D1 DoorView - door 500 0 0", "yaw D1 0",
        };
        for (const char *s : setup)
            r.exec(s);
        r.exec("time 1");
        r.exec("tick");
        r.exec("remote O 50,0,0;1;7");
        r.exec("time 2");
        r.exec("tick");
        check(r.any_since("CALL D1.ForceOpenDoor()"),
              "remote O entry with a trailing seq applies like the legacy form");
    }

    // Door fixtures: a door at x=500+100*n gets key 50+10n,0,0.
    auto door_world = [&](Runner &r, const char *role) {
        r.exec(std::string("role ") + role);
        for (const char *s :
             {"flag doors 1", "flag doorfix 1", "flag dobj 0", "flag ien 0", "flag doorfast 0", "pawn 0 0 0"})
            r.exec(s);
    };
    auto step = [&](Runner &r, double t) {
        r.exec("time " + str_num(t));
        r.exec("tick");
    };

    // 15. A door first met while open latches its open pose as "closed". The remote close that follows moves the
    //     leaf to its true rest pose; the baseline is re-captured instead of reading that pose as open.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "host");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 -175");
        r.exec("scale D1_leaf -90 0 0");
        step(r, 1);
        r.exec("remote O 50,0,0;0");
        step(r, 2);
        check(r.any_since("CALL D1.ForceCloseDoor()"), "host applies the remote close");
        bool bounced = false, rebased = false;
        for (int i = 3; i <= 14; ++i)
        {
            step(r, i);
            bounced = bounced || r.any_since("world.door_state") || r.any_since("OUT #O:");
            rebased = rebased || r.any_since("world.door_rebase key=50,0,0 act=close y0_from=-175 y0_to=-90");
        }
        check(rebased, "closed door settles and its baseline moves from -175 to -90");
        check(!bounced, "a remotely closed door is not re-sent as open");
        r.exec("setyaw D1 0");
        bool opened = false;
        for (int i = 15; i <= 18 && !opened; ++i)
        {
            step(r, i);
            opened = r.any_since("world.door_state key=50,0,0 open=1") && r.any_since("OUT #O:50,0,0;1");
        }
        check(opened, "a genuine local open is still sent after the re-baseline");
    }

    // 16. A remote open moves a door that was latched closed at the wrong pose: the pose before the command
    //     becomes the closed baseline, and a door that did not move (already open) keeps the open band.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "client");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        step(r, 1);
        // D2 streams in already open and the open command does not move it; it is first met by the remote apply.
        r.exec("obj D2 DoorView - door 600 0 0");
        r.exec("yaw D2 90");
        r.exec("scale D2_leaf 0 0 0");
        r.exec("remote O 50,0,0;1|60,0,0;1");
        bool echoed = false;
        for (int i = 2; i <= 9; ++i)
        {
            step(r, i);
            echoed = echoed || r.any_since("OUT #O:") || r.any_since("world.door_state");
        }
        check(!echoed, "applied opens settle without echoing a state change");
        // D2 was already open when the command arrived: wobble inside the open band stays open, leaving it closes.
        r.exec("setyaw D2 75");
        step(r, 20);
        check(!r.any_since("world.door_state key=60,0,0"), "15 degree wobble on an open-baseline door stays open");
        r.exec("setyaw D2 60");
        step(r, 30);
        check(r.any_since("world.door_state key=60,0,0 open=0"), "leaving the open band reads closed");
        // D1 moved on open, so its closed baseline is the pre-command pose: 0 degrees.
        r.exec("setyaw D1 0");
        step(r, 40);
        check(r.any_since("world.door_state key=50,0,0 open=0"), "closing the applied-open door reads closed");
    }

    // 17. doorang applies to the closed-baseline side only and wraps at +-180.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "host");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        r.exec("obj D2 DoorView - door 600 0 0");
        r.exec("yaw D2 -179");
        step(r, 1);
        r.exec("setyaw D1 7.9");
        r.exec("setyaw D2 179");
        step(r, 2);
        check(!r.any_since("world.door_state"), "7.9 degrees and a wrapped 2 degrees stay closed");
        r.exec("setyaw D1 8.1");
        r.exec("setyaw D2 170");
        step(r, 3);
        check(r.any_since("world.door_state key=50,0,0 open=1") && r.any_since("world.door_state key=60,0,0 open=1"),
              "8.1 degrees and a wrapped 11 degrees read open");
    }

    // 18. Doors that change without a tap, over and over, are self-driven: a client stops sending their untapped
    //     changes, a host keeps sending, and a tapped change always goes out.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "client");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        step(r, 1);
        // Taps that never name a door prove nothing: untapped changes are not counted until a tap has matched one.
        r.exec("ixtap SomeNpc");
        r.exec("setyaw D1 90");
        step(r, 2);
        check(r.any_since("OUT #O:50,0,0;1") && r.any_since("world.door_tap_match ok=0 key=50,0,0"),
              "an untapped change with no door tap match is sent and reported once");
        r.exec("setyaw D1 0");
        step(r, 3);
        check(r.any_since("OUT #O:50,0,0;0") && !r.any_since("world.door_auto"),
              "without a door tap match a door is never marked self-driven");
        r.exec("time 15");
        r.exec("ixtap D1");
        r.exec("setyaw D1 90");
        r.exec("tick");
        check(r.any_since("OUT #O:50,0,0;1"), "a tapped change is sent");
        r.exec("setyaw D1 0");
        step(r, 25);
        check(r.any_since("OUT #O:50,0,0;0"), "first untapped change after a door tap match is sent");
        r.exec("setyaw D1 90");
        step(r, 35);
        check(r.any_since("world.door_auto key=50,0,0 why=untapped_flips") && r.any_since("tx=0 why=self_driven") &&
                  !r.any_since("OUT #O:50,0,0;1"),
              "second untapped change marks the door self-driven and is not sent by a client");
        r.exec("setyaw D1 0");
        step(r, 45);
        check(r.any_since("tx=0 why=self_driven") && !r.any_since("OUT #O:50,0,0;0"),
              "a client sends no untapped change of a self-driven door");
        r.exec("time 55");
        r.exec("ixtap D1");
        r.exec("setyaw D1 90");
        r.exec("tick");
        check(r.any_since("OUT #O:50,0,0;1"), "a tapped change of a self-driven door is sent");
    }
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "host");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        step(r, 1);
        r.exec("ixtap SomeNpc");
        const char *poses[] = {"90", "0", "90"};
        int t = 2;
        bool sent_all = true;
        for (const char *p : poses)
        {
            r.exec(std::string("setyaw D1 ") + p);
            step(r, t++);
            sent_all = sent_all && r.any_since("OUT #O:50,0,0;");
        }
        check(sent_all, "the host stays authoritative for self-driven doors");
    }
    // A door that ignores ForceOpen/ForceCloseDoor is self-driven; the real state is kept and never echoed.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "client");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        r.exec("prop D1 stuck 1");
        step(r, 1);
        bool sent = false, refused = false, auto_door = false;
        const char *want[] = {"1", "0", "1"};
        int t = 2;
        for (const char *w1 : want)
        {
            r.exec(std::string("remote O 50,0,0;") + w1);
            for (int i = 0; i < 12; ++i)
            {
                step(r, t++);
                sent = sent || r.any_since("OUT #O:");
                refused = refused || r.any_since("world.door_refused key=50,0,0");
                auto_door = auto_door || r.any_since("world.door_auto key=50,0,0 why=refused");
            }
        }
        check(refused && auto_door, "a door that ignores two applied states is marked self-driven");
        check(!sent, "a refused state is not echoed back to the sender");
    }

    // 19. Flip-flop breaker: the fourth state change of one door inside 10 s mutes it for the session.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "client");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        r.exec("obj D2 DoorView - door 600 0 0");
        r.exec("yaw D2 0");
        step(r, 1);
        r.exec("remote O 50,0,0;1");
        step(r, 2);
        r.exec("remote O 50,0,0;0");
        step(r, 3);
        r.exec("remote O 50,0,0;1");
        step(r, 4);
        check(r.any_since("CALL D1.ForceOpenDoor()"), "third change inside the window still applies");
        r.exec("remote O 50,0,0;0");
        step(r, 5);
        check(r.any_since("world.door_breaker key=50,0,0") && !r.any_since("CALL D1.ForceCloseDoor()"),
              "fourth change inside 10 s trips the breaker instead of applying");
        r.exec("remote O 50,0,0;1");
        step(r, 6);
        check(!r.any_since("CALL D1.ForceOpenDoor()"), "a muted door ignores later remote states");
        // Local flips of D2 spaced beyond the window never trip it.
        r.exec("ixtap D2");
        bool tripped = false;
        for (int i = 0; i < 4; ++i)
        {
            r.exec(std::string("setyaw D2 ") + (i % 2 == 0 ? "90" : "0"));
            step(r, 20.0 + 11.0 * i);
            tripped = tripped || r.any_since("world.door_breaker key=60,0,0");
        }
        check(!tripped, "flips spaced beyond the window do not trip the breaker");
    }
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "host");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        step(r, 1);
        bool tripped = false;
        int sent = 0;
        for (int i = 0; i < 6; ++i)
        {
            r.exec(std::string("setyaw D1 ") + (i % 2 == 0 ? "90" : "0"));
            step(r, 2 + i);
            tripped = tripped || r.any_since("world.door_breaker key=50,0,0");
            if (r.any_since("world.door_state key=50,0,0"))
                ++sent;
        }
        check(tripped && sent == 3, "four local flips in 10 s trip the breaker after three were sent");
    }

    // 20. Urgent flush follows the tapped door only, and only inside the tap window. Until a tap has matched a door
    //     by name, any tap opens that window for every door.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "host");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        r.exec("obj D2 DoorView - door 600 0 0");
        r.exec("yaw D2 0");
        step(r, 1);
        r.exec("ixtap D1");
        const int f0 = r.env.flushes;
        r.exec("setyaw D2 90");
        step(r, 1.2);
        check(r.any_since("world.door_state key=60,0,0 open=1") && r.env.flushes == f0 + 1,
              "before a tap has matched a door by name, a door changing right after any tap flushes at once");
        r.exec("setyaw D1 90");
        r.exec("time 1.4");
        r.exec("ixtap D1");
        r.exec("tick");
        check(r.any_since("world.door_state key=50,0,0 open=1") && r.env.flushes == f0 + 2,
              "the tapped door flushes at once");
        r.exec("setyaw D1 0");
        step(r, 7);
        check(r.any_since("world.door_state key=50,0,0 open=0") && r.env.flushes == f0 + 2,
              "the tap no longer attributes changes after the window");
        r.exec("ixtap D1");
        const int f1 = r.env.flushes;
        r.exec("setyaw D2 0");
        step(r, 8);
        check(r.any_since("world.door_state key=60,0,0 open=0") && r.env.flushes == f1,
              "once a tap has matched a door, a door nobody tapped changes without an urgent flush");
        // A tap on something that is no door (a switch, an NPC) still opens its own window for any door.
        r.exec("time 20");
        r.exec("ixtap SomeNpc");
        const int f2 = r.env.flushes;
        r.exec("setyaw D2 90");
        step(r, 20.5);
        check(r.any_since("world.door_state key=60,0,0 open=1") && r.env.flushes == f2 + 1,
              "after a door tap matched, a door changing inside the window of a tap on a non-door flushes at once");
        r.exec("setyaw D2 0");
        step(r, 26);
        check(r.any_since("world.door_state key=60,0,0 open=0") && r.env.flushes == f2 + 1,
              "the non-door tap no longer flushes door changes after its window");
        // A tap on a door we know is not unmatched, so it does not open the window for the other door.
        r.exec("time 40");
        r.exec("ixtap D1");
        const int f3 = r.env.flushes;
        r.exec("setyaw D2 90");
        step(r, 40.5);
        check(r.any_since("world.door_state key=60,0,0 open=1") && r.env.flushes == f3,
              "a tap on a known door does not flush another door");
    }
    {
        // Tap names that never match a door: the global window stays, a client's own door still goes out at once
        // inside it and not after it.
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "client");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        step(r, 1);
        r.exec("ixtap SomeNpc");
        const int f0 = r.env.flushes;
        r.exec("setyaw D1 90");
        step(r, 1.2);
        check(r.any_since("OUT #O:50,0,0;1") && r.env.flushes == f0 + 1,
              "a door opening inside the tap window flushes at once when no tap name ever matches a door");
        r.exec("setyaw D1 0");
        step(r, 7);
        check(r.any_since("OUT #O:50,0,0;0") && r.env.flushes == f0 + 1,
              "outside the tap window the same door waits for the regular send");
    }

    // 21. Closed->open edges of nearby doors are read between full scans, capped at the 64 nearest, at their own
    //     rate; closes wait for the full scan.
    {
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "host");
        r.exec("flag doorfast 1");
        r.exec("flag doorsec 5");
        for (int i = 0; i < 70; ++i)
        {
            const std::string id = "N" + std::to_string(i);
            r.exec("obj " + id + " DoorView - door " + std::to_string(100 + i * 10) + " 0 0");
            r.exec("yaw " + id + " 0");
        }
        step(r, 1);
        const int base = r.env.leaf_reads;
        auto fast_n = [&] {
            const std::string s = w.status();
            const size_t at = s.find("door.fast=");
            return at == std::string::npos ? -1LL : std::atoll(s.c_str() + at + 10);
        };
        const long long fast0 = fast_n();
        r.exec("setyaw N0 90");
        step(r, 1.2);
        check(r.env.leaf_reads - base == 64, "a fast read polls the 64 nearest doors only");
        check(fast0 >= 0 && fast_n() - fast0 == 64, "the stats line counts the doors the fast read polled");
        check(r.any_since("world.door_state key=10,0,0 open=1") && r.any_since("OUT #O:10,0,0;1"),
              "an opening is sent from the fast read before the next full scan");
        const int mark = r.env.leaf_reads;
        step(r, 1.25);
        check(r.env.leaf_reads == mark, "fast reads respect their own rate limit");
        r.exec("setyaw N69 90");
        step(r, 1.4);
        check(!r.any_since("world.door_state key=79,0,0"), "a door beyond the cap waits for the full scan");
        r.exec("setyaw N0 0");
        step(r, 1.6);
        check(!r.any_since("world.door_state key=10,0,0"), "the fast read never sends a close");
        step(r, 7);
        check(r.any_since("world.door_state key=10,0,0 open=0") && r.any_since("world.door_state key=79,0,0 open=1"),
              "the full scan sends the close and the opening beyond the cap");
    }
    {
        // Doors inside their quiet window or still unverified after a remote apply are left to the full scan.
        Runner r;
        r.env.datadir = datadir;
        World w(r.env);
        r.w = &w;
        door_world(r, "client");
        r.exec("flag doorfast 1");
        r.exec("flag doorsec 5");
        r.exec("obj D1 DoorView - door 500 0 0");
        r.exec("yaw D1 0");
        step(r, 1);
        r.exec("setyaw D1 90");
        step(r, 6);
        check(r.any_since("world.door_state key=50,0,0 open=1"), "the full scan sees the door open");
        r.exec("remote O 50,0,0;0");
        step(r, 6.1);
        check(r.any_since("CALL D1.ForceCloseDoor()"), "client applies the remote close");
        r.exec("setyaw D1 90");
        step(r, 6.3);
        check(!r.any_since("world.door_state") && !r.any_since("OUT #O:50,0,0;1;2"),
              "fast reads stay silent while an applied state is quiet");
    }

    // 22. A phased loot-crate break leaves host and client digests equal and is not echoed back.
    {
        const char *common[] = {"flag dobj 1",   "flag dobjgen 1",  "flag dobjfast 0", "flag dobjsec 1",
                                "flag dobjfx 0", "flag meshsafe 1", "flag doors 0",    "flag ien 0",
                                "level LvlA",    "gate k1 1",       "pawn 0 0 0"};
        Runner h;
        h.env.datadir = datadir;
        World hw(h.env);
        h.w = &hw;
        h.exec("role host");
        for (const char *s : common)
            h.exec(s);
        h.exec("obj P6 BP_DestructibleObject_C DestructibleObject destr 800 0 0");
        h.exec("mesh P6 SM_gen_parcel_01_c_solid");
        h.exec("phase P6 1");
        step(h, 1);
        step(h, 2);
        h.exec("mesh P6 SM_gen_parcel_01_c");
        h.exec("phase P6 2");
        step(h, 3);
        check(h.any_since("world.dobj_broken dry=0 key=80,0,0@2"), "host detects the phased crate break");

        Runner c;
        c.env.datadir = datadir;
        World cw(c.env);
        c.w = &cw;
        c.exec("role client");
        for (const char *s : common)
            c.exec(s);
        c.exec("obj P6 BP_DestructibleObject_C DestructibleObject destr 800 0 0");
        c.exec("mesh P6 SM_gen_parcel_01_c_solid");
        c.exec("phase P6 1");
        step(c, 1);
        c.exec("remote Z 80,0,0@2");
        bool echoed = false, replayed = false;
        for (int i = 2; i <= 14; ++i)
        {
            step(c, i);
            echoed = echoed || c.any_since("world.dobj_broken");
            replayed = replayed || c.any_since("world.dobj_crate key=80,0,0");
        }
        check(replayed, "client replays the crate break");
        check(!echoed, "the client does not report its own replay back");
        check(cw.digest() == hw.digest() && hw.digest() != 0, "host and client digests match after a phased break");
        const auto exported = cw.export_dobj_broken();
        check(exported.size() == 1 && exported[0] == "80,0,0@2", "the saved set holds only the synced key");

        // A client that restored a save holds the bare key as well; the digest still matches the host.
        // (restore adds the bare key next to every phased key)
        Runner d;
        d.env.datadir = datadir;
        World dw(d.env);
        d.w = &dw;
        dw.restore_dobj_broken({"80,0,0@2"});
        check(dw.digest() == hw.digest(), "a restored phased key plus its bare key hashes like the host's phased key");
        Runner e;
        e.env.datadir = datadir;
        World ew(e.env);
        e.w = &ew;
        ew.restore_dobj_broken({"80,0,0@2", "10,0,0"});
        check(ew.digest() != hw.digest(), "an unrelated broken key still changes the digest");
    }

    std::printf("SELFTEST %s fails=%d\n", fails ? "FAIL" : "OK", fails);
    return fails ? 1 : 0;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc >= 3 && std::string(argv[1]) == "selftest")
        return run_throttle_selftest(argv[2]);
    if (argc >= 3 && std::string(argv[1]) == "dump")
    {
        FakeEnv env;
        env.datadir = argv[2];
        Tables t;
        if (!load_tables(env, t))
        {
            std::printf("load_tables failed\n");
            return 2;
        }
        std::printf("%s", dump_tables(t).c_str());
        return 0;
    }
    if (argc < 5 || std::string(argv[1]) != "run")
    {
        std::printf("usage: test_world run <scenario> <flags.txt> <datadir> | dump <datadir>\n");
        return 2;
    }
    Runner r;
    r.env.datadir = argv[4];
    if (!load_flag_file(r.env, argv[3]))
    {
        std::printf("flags file missing\n");
        return 2;
    }
    World w(r.env);
    r.w = &w;
    w.set_use_deny([&r](Ref hit, const std::string &) {
        Obj *o = r.env.get(hit);
        return o && r.env.deny.count(o->id) > 0;
    });
    std::ifstream f(argv[2]);
    if (!f)
    {
        std::printf("scenario missing\n");
        return 2;
    }
    std::string line;
    while (std::getline(f, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        r.exec(line);
    }
    for (auto &s : r.env.trace)
        std::printf("%s\n", s.c_str());
    for (auto &q : r.env.quiets)
        std::printf("QUIET %s\n", q.c_str());
    std::printf("END fails=%d flushes=%d\n", r.fails, r.env.flushes);
    return r.fails ? 1 : 0;
}
