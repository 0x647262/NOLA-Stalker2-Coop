#include "s2x.h"
#include "s2m_bodies.h"
#include "s2m_damage.h"
#include "s2m_damage_dot_logic.h"
#include "s2m_damage_downaggro_logic.h"
#include "s2m_damage_relmir_logic.h"
#include "s2m_damage_godkeep_logic.h"
#include "s2m_damage_nd_logic.h"
#include "s2m_damage_notice_logic.h"
#include "s2m_damage_rescue_logic.h"
#include "s2m_damage_scene_logic.h"
#include "s2m_hitshield.h"
#include "s2n_stimm.h"
#include "s2x_archetype.h"
#include "s2m_lock.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace
{
struct Obj
{
    std::string id, full;
    int kind = 0;
    double hp = 100, mx = 100, bleed = 0, rad = 0, x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0, capr = 34, caph = 88;
    bool alive = true, wounded = false, live = true, pawn = false, god = false;
    int64_t uid = -1;
    int focus = -1, cm = -1, cap = -1, pwn = -1;
    uint8_t mm = 0;
};
std::vector<Obj> W;
double NOW = 0;
int LHC = 0;
double LHAT = 0;
std::string ROLE = "client";
std::map<std::string, x0::Val> FL;
std::map<std::string, std::string> X1V[x0::kMaxClients];
x0::Snap SNAPV[x0::kMaxClients];
x0::Peer PEERV[x0::kMaxClients];
std::map<std::string, std::string> &X1 = X1V[0];
x0::Snap &SNAP = SNAPV[0];
x0::Peer &PEER = PEERV[0];
int NVIEWS = 1, MAXC = 1, MYPID = -1;
bool HUB = false;
int TGTV[x0::kMaxClients] = {-1, -1, -1, -1}, PUPV[x0::kMaxClients] = {-1, -1, -1, -1};
bool PARKV[x0::kMaxClients] = {};
m01::Dmg DMGV[x0::kMaxClients];
std::map<std::string, x0::ProducerV> TAGV;
x0::Iface IF;
int MED = -1, PC = -1, ME = -1, TGT = -1, PUP = -1, BLD = -1, RK = -1, MH = -1, CAM = -1, WPN = -1;
int WD_WHC = -1;
bool WD_PROMPT_READY = false;
int WD_HEALED = 0;
std::function<void(const x0::Ref &)> SHOT_HOOK, WOUNDED_HOOK;
bool OTHERGOD = false;
std::string TEST_PEER_NAME;
std::string TEST_PEER_NAME_V[x0::kMaxClients];
std::map<std::string, int> INV;
std::function<void()> KEYF;
bool KEYDOWN = false;
bool TAKEOK = true;
bool PARKED = false, CINE = false, CINEFZ = false;
m01::Dmg DMG;
std::map<std::string, std::function<void()>> ROWS;
std::map<std::string, x0::Rate> ROWRATES;
int IO_URGENT_MD = 0, IO_URGENT_LIFE = 0;
std::map<std::string, x0::Producer> TAGS;
std::vector<std::pair<void (*)(), std::string>> INITS;
bool LOGON = false;
std::vector<std::string> LOGCAP;
int LOADTRIES = 0;
bool HOMEDOWN = false, LSHOLD_BUSY = false, TPF_BUSY = false, JOIN_BUSY = false, TRAVEL_READY = true, BODY_GATE = true,
     TELEOK = true, PULLOK = true;
std::string FT_LOCK;
int SUPPRESS_FT = 0, PULLS = 0;
struct Tele
{
    double x, y, z, yaw;
};
std::vector<Tele> TELES;
int LOADBEGINS = 0;
int GODBITS = 2;
int GODBITS_READS = 0;
int GODSETS = 0;
struct FlinchCall
{
    int view;
    double x, y, dmg;
    std::string bone;
};
std::vector<FlinchCall> FLINCH;
int LOADBUILDS = 0;
bool LOADBLOCK = false;
bool GT = true;
int KDHOLD = 1;
double KDOUT = -1;
double LOWHP = -1;
std::vector<s2m::damage::FfHit> FFQ;
std::string FFB = "?";
bool FFHOOK = true;
std::vector<s2m::damage::MdHit> MDQ;
bool MDHOOK = true;
int RDS_CALLS = 0;
int64_t RDS_LAST_UID = -999;
int STOP_MOVE_CALLS = 0;
int DISABLE_MOVE_CALLS = 0;

std::string ws2s(const wchar_t *w)
{
    std::string s;
    for (; w && *w; ++w)
        s += (char)*w;
    return s;
}

int idx_of(const x0::Ref &r)
{
    if (r.idx < 0 || r.idx >= (int)W.size() || !W[r.idx].live)
        return -1;
    return r.idx;
}

x0::Ref ref_of(int i)
{
    x0::Ref r;
    if (i < 0)
        return r;
    r.idx = i;
    r.serial = 1;
    r.raw = reinterpret_cast<void *>((uintptr_t)(0x1000 + i * 16));
    return r;
}

void out(const std::string &s)
{
    std::printf("%s\n", s.c_str());
}

std::string f2(const char *f, double v)
{
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

struct CD
{
    std::string fn;
    std::map<std::string, double> num;
    std::map<std::string, std::string> nm;
    std::map<std::string, int> ob;
    double rnum = 0;
    bool rbool = false;
    int robj = -1;
    x0::Vec3 rvec;
    x0::Rot rrot;
};

bool dispatch(int i, CD &c)
{
    if (i < 0)
        return false;
    Obj &o = W[i];
    const std::string &f = c.fn;
    if (f == "GetHP")
    {
        if (!o.pawn)
            return false;
        c.rnum = o.hp;
        return true;
    }
    if (f == "GetMaxHP")
    {
        if (!o.pawn)
            return false;
        c.rnum = o.mx;
        return true;
    }
    if (f == "IsAlive")
    {
        if (!o.pawn)
            return false;
        c.rbool = o.alive;
        return true;
    }
    if (f == "GetBleeding")
    {
        if (!o.pawn)
            return false;
        c.rnum = o.bleed;
        return true;
    }
    if (f == "GetRadiation")
    {
        if (!o.pawn)
            return false;
        c.rnum = o.rad;
        return true;
    }
    if (f == "IsWounded")
    {
        c.rbool = o.wounded;
        return true;
    }
    if (f == "IsFallingWounded")
    {
        c.rbool = false;
        return true;
    }
    if (f == "K2_GetActorLocation")
    {
        c.rvec = {o.x, o.y, o.z};
        return true;
    }
    if (f == "GetVelocity")
    {
        c.rvec = {o.vx, o.vy, o.vz};
        return true;
    }
    if (f == "GetScaledCapsuleRadius")
    {
        c.rnum = W[o.pwn].capr;
        return true;
    }
    if (f == "GetScaledCapsuleHalfHeight")
    {
        c.rnum = W[o.pwn].caph;
        return true;
    }
    if (f == "IsLocalPlayerController")
    {
        c.rbool = i == PC;
        return true;
    }
    if (f == "ForceSetHP")
    {
        o.hp = (double)(int64_t)c.num["HP"];
        out("CALL " + o.id + " ForceSetHP " + std::to_string((long long)(int64_t)c.num["HP"]));
        return true;
    }
    if (f == "ForceSetBleeding")
    {
        o.bleed = c.num["Bleeding"];
        out("CALL " + o.id + " ForceSetBleeding " + f2("%.2f", o.bleed));
        return true;
    }
    if (f == "ForceSetRadiation")
    {
        o.rad = c.num["Radiation"];
        out("CALL " + o.id + " ForceSetRadiation " + f2("%.2f", o.rad));
        return true;
    }
    if (f == "K2_TeleportTo")
    {
        TELES.push_back(
            {c.num["DestLocation.x"], c.num["DestLocation.y"], c.num["DestLocation.z"], c.num["DestRotation.yaw"]});
        c.rbool = TELEOK;
        if (TELEOK)
        {
            o.x = c.num["DestLocation.x"];
            o.y = c.num["DestLocation.y"];
            o.z = c.num["DestLocation.z"];
        }
        return true;
    }
    if (f == "StopMovementImmediately")
    {
        ++STOP_MOVE_CALLS;
        if (o.pwn >= 0 && o.pwn < (int)W.size())
            W[o.pwn].vx = W[o.pwn].vy = W[o.pwn].vz = 0;
        return true;
    }
    if (f == "DisableMovement")
    {
        ++DISABLE_MOVE_CALLS;
        o.mm = 0;
        out("CALL " + o.id + " DisableMovement");
        return true;
    }
    if (f == "SetMovementMode")
    {
        o.mm = (uint8_t)c.num["NewMovementMode"];
        out("CALL " + o.id + " SetMovementMode " + std::to_string((int)c.num["NewMovementMode"]) + " " +
            std::to_string((int)c.num["NewCustomMode"]));
        return true;
    }
    if (f == "ReceiveDamageStruct")
    {
        double d = c.num["BriefDamageData.Damage"];
        auto u = c.num.find("BriefDamageData.AttackerUID.UID");
        RDS_CALLS++;
        RDS_LAST_UID = u == c.num.end() ? -1 : (int64_t)u->second;
        std::string us = u == c.num.end() ? "-" : std::to_string((long long)u->second);
        out("CALL " + o.id + " RDS dmg=" + f2("%.2f", d) + " ap=" + f2("%.2f", c.num["BriefDamageData.ArmorPiercing"]) +
            " uid=" + us + " bone=" + c.nm["BriefDamageData.BoneHit"] +
            " type=" + std::to_string((int)c.num["BriefDamageData.DamageType"]) +
            " src=" + std::to_string((int)c.num["BriefDamageData.DamageSource"]));
        o.hp = std::max(0.0, o.hp - d);
        if (o.hp <= 0 && !o.god)
            o.alive = false;
        return true;
    }
    if (f == "ReceiveDamage")
    {
        double d = c.num["InDamage"];
        out("CALL " + o.id + " RD dmg=" + f2("%.2f", d) + " bone=" + c.nm["BoneHit"]);
        o.hp = std::max(0.0, o.hp - d);
        if (o.hp <= 0 && !o.god)
            o.alive = false;
        return true;
    }
    if (f == "GetGUID")
    {
        int a = c.ob.count("Actor") ? c.ob["Actor"] : -1;
        if (a < 0 || W[a].uid < 0)
            return false;
        c.rnum = (double)W[a].uid;
        return true;
    }
    if (f == "XSetEntityUnkillableByUID")
    {
        int64_t u = (int64_t)c.num["EntityUID"];
        bool on = c.num["bGodModeState"] != 0;
        for (auto &w : W)
            if (w.live && w.pawn && w.uid == u)
                w.god = on;
        if (on)
            ++GODSETS;
        out("CALL " + o.id + " XSetEntityUnkillableByUID " + std::to_string((long long)u) + " " +
            (on ? "true" : "false"));
        return true;
    }
    if (f == "XApplyEffectOnPlayer" || f == "XRemoveEffectFromPlayer")
    {
        out("CALL " + o.id + " " + f + " " + c.nm["EffectPrototypeSID"]);
        return true;
    }
    if (f == "GetFocusedEnemy")
    {
        int a = c.ob.count("Obj") ? c.ob["Obj"] : -1;
        c.robj = a >= 0 ? W[a].focus : -1;
        return true;
    }
    if (f == "GetOwner")
    {
        c.robj = (i == WPN) ? ME : -1;
        return true;
    }
    if (f == "GetCameraLocation" && i == CAM)
    {
        c.rvec = {o.x, o.y, o.z};
        return true;
    }
    if (f == "GetCameraRotation" && i == CAM)
    {
        c.rrot = {0, 0, 0};
        return true;
    }
    if (f == "GetItemsCountInInventory" && i == MED)
    {
        std::string sid = c.nm["ItemName"];
        c.rnum = INV.count(sid) ? INV[sid] : 0;
        return true;
    }
    return false;
}

int add(const std::string &id, const std::string &full, bool pawn)
{
    Obj o;
    o.id = id;
    o.full = full;
    o.pawn = pawn;
    W.push_back(o);
    return (int)W.size() - 1;
}

int find(const std::string &id)
{
    if (id == "-")
        return -1;
    for (int i = (int)W.size() - 1; i >= 0; --i)
        if (W[i].live && W[i].id == id)
            return i;
    return -1;
}

x0::Val parse_val(const std::string &v)
{
    char *e = nullptr;
    long long n = std::strtoll(v.c_str(), &e, 10);
    if (!v.empty() && *e == 0)
        return x0::Val::I(n);
    double d = std::strtod(v.c_str(), &e);
    if (!v.empty() && *e == 0)
        return x0::Val::F(d);
    return x0::Val::S(v);
}

void load_flags(const std::string &path)
{
    std::ifstream f(path);
    std::string line;
    bool head = true;
    while (std::getline(f, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (head)
        {
            head = false;
            continue;
        }
        std::vector<std::string> c;
        std::stringstream ss(line);
        std::string cell;
        while (std::getline(ss, cell, '\t'))
            c.push_back(cell);
        if (c.size() < 3 || c[0].empty())
            continue;
        std::string k = (c[0].size() > 1 && c[0][0] == 's' && (c.size() == 3)) ? c[0].substr(1) : c[0];
        if (c[1] == "i")
            FL[k] = x0::Val::I(std::strtoll(c[2].c_str(), nullptr, 10));
        else if (c[1] == "f")
            FL[k] = x0::Val::F(std::strtod(c[2].c_str(), nullptr));
        else
            FL[k] = x0::Val::S(c[2]);
    }
}

std::string data_dir;
} // namespace

namespace x0
{
const char *mod_name(Mod)
{
    return "damage";
}
bool port(Mod)
{
    return true;
}
ModReg::ModReg(Mod, const char *id, void (*init)())
{
    INITS.push_back({init, id});
}
double now()
{
    return NOW;
}
int64_t wall_ms()
{
    return (int64_t)(NOW * 1000.0);
}
const std::string &role()
{
    return ROLE;
}
bool is_host()
{
    return ROLE == "host";
}
bool on_game_thread()
{
    return GT;
}
bool is_client()
{
    return ROLE == "client";
}
LogLevel log_level()
{
    return LogLevel::Debug;
}
void set_log_level(LogLevel)
{
}
bool log_enabled(LogLevel)
{
    return true;
}
void log(std::string_view text)
{
    LOGCAP.emplace_back(text);
    if (LOGON)
        out("LOG " + std::string(text));
}
void log(LogLevel, std::string_view text)
{
    log(text);
}
void log_every(std::string_view, double, std::string_view text)
{
    log(text);
}
void log_every(LogLevel, std::string_view, double, std::string_view text)
{
    log(text);
}
bool log_n(int &c, int m, std::string_view text)
{
    if (++c > m)
        return false;
    log(text);
    return true;
}
bool log_n(LogLevel, int &c, int m, std::string_view text)
{
    return log_n(c, m, text);
}
std::vector<std::string> UIREC;
void ui_msg(std::string_view id, std::string_view text, double secs)
{
    UIREC.push_back("MSG " + std::string(id) + " " + std::string(text) + " " + std::to_string((int)secs));
}
void screen_text_clear(std::string_view id)
{
    UIREC.push_back("CLEAR " + std::string(id));
}
void ui_top(std::string_view id, std::string_view text, double secs)
{
    UIREC.push_back("TOP " + std::string(id) + " " + std::string(text) + " " + std::to_string((int)secs));
}
void ui_top_clear(std::string_view id)
{
    UIREC.push_back("TOPCLEAR " + std::string(id));
}
void logf(const char *fmt, ...)
{
    char b[4096];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    log(b);
}
void logf(LogLevel, const char *fmt, ...)
{
    char b[4096];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    log(b);
}
void log_everyf(LogLevel, std::string_view, double, const char *fmt, ...)
{
    char b[4096];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    log(b);
}
double Val::num() const
{
    return k == i ? (double)iv : k == f ? fv : k == s ? std::strtod(sv.c_str(), nullptr) : 0;
}
int64_t Val::integer() const
{
    return k == i ? iv : (int64_t)num();
}
std::string Val::str() const
{
    if (k == i)
        return std::to_string((long long)iv);
    if (k == s)
        return sv;
    if (k == f)
    {
        char b[64];
        std::snprintf(b, sizeof b, "%.14g", fv);
        std::string r = b;
        if (r.find_first_of(".eEn") == std::string::npos)
            r += ".0";
        return r;
    }
    return "nil";
}
bool Val::operator==(const Val &o) const
{
    if (k == nil || o.k == nil)
        return k == o.k;
    if (k == s || o.k == s)
        return k == o.k && sv == o.sv;
    if (k == i && o.k == i)
        return iv == o.iv;
    return num() == o.num();
}
Val Val::I(int64_t v)
{
    Val x;
    x.k = i;
    x.iv = v;
    return x;
}
Val Val::F(double v)
{
    Val x;
    x.k = f;
    x.fv = v;
    return x;
}
Val Val::S(std::string v)
{
    Val x;
    x.k = s;
    x.sv = std::move(v);
    return x;
}
Val flag(std::string_view key)
{
    auto it = FL.find(std::string(key));
    return it == FL.end() ? Val{} : it->second;
}
int64_t fi(std::string_view key, int64_t def)
{
    auto it = FL.find(std::string(key));
    return it == FL.end() ? def : it->second.integer();
}
const void *Flag::res() const
{
    static Val nil;
    auto it = FL.find(key_);
    return it == FL.end() ? &nil : &it->second;
}
int64_t Flag::i() const
{
    const Val *v = static_cast<const Val *>(res());
    return v->k == Val::nil ? defI_ : v->integer();
}
double Flag::d() const
{
    const Val *v = static_cast<const Val *>(res());
    return v->k == Val::nil ? defD_ : v->num();
}
std::string Flag::s() const
{
    const Val *v = static_cast<const Val *>(res());
    return v->k == Val::nil ? std::string() : v->str();
}
bool Flag::on() const
{
    const Val *v = static_cast<const Val *>(res());
    if (v->k == Val::nil)
        return defD_ == 1.0;
    return v->k != Val::s && v->num() == 1.0;
}

UObject *Ref::get() const
{
    if (idx_of(*this) < 0)
        return nullptr;
    return reinterpret_cast<UObject *>(raw);
}
std::vector<Ref> all_of(const wchar_t *cls, double)
{
    std::string c = ws2s(cls);
    std::vector<Ref> r;
    for (int i = 0; i < (int)W.size(); ++i)
    {
        if (!W[i].live)
            continue;
        if (c == "Pawn" && W[i].pawn)
            r.push_back(ref_of(i));
        if (c == "PlayerController" && i == PC)
            r.push_back(ref_of(i));
    }
    return r;
}
Ref first_of(const wchar_t *cls)
{
    if (ws2s(cls) == "CustomConsoleManagerBuild")
        return ref_of(BLD);
    if (ws2s(cls) == "CustomConsoleManagerRK")
        return ref_of(RK);
    if (ws2s(cls) == "CustomConsoleManagerMH")
        return ref_of(MH);
    return {};
}
Ref find_path(const wchar_t *path)
{
    if (ws2s(path) == "/Script/Stalker2.Default__CppMediator")
        return ref_of(MED);
    return {};
}
std::string full_name(const Ref &r)
{
    int i = idx_of(r);
    return i < 0 ? "" : W[i].full;
}
std::string class_name(const Ref &r)
{
    std::string f = full_name(r);
    return f.substr(0, f.find(' '));
}

std::string obj_name(const Ref &r)
{
    std::string f = full_name(r);
    size_t d = f.find_last_of(". ");
    return d == std::string::npos ? f : f.substr(d + 1);
}
bool is_a(const Ref &, const wchar_t *)
{
    return false;
}
static uint64_t W_EPOCH = 1;
uint64_t local_world_epoch()
{
    return W_EPOCH;
}

Call::Call(const Ref &self, const wchar_t *fn) : self_(self)
{
    auto *c = new CD;
    c->fn = ws2s(fn);
    fn_ = c;
}
Call::~Call()
{
    delete static_cast<CD *>(fn_);
}
Call &Call::i(const wchar_t *p, int64_t v)
{
    static_cast<CD *>(fn_)->num[ws2s(p)] = (double)v;
    return *this;
}
Call &Call::f(const wchar_t *p, float v)
{
    static_cast<CD *>(fn_)->num[ws2s(p)] = (double)v;
    return *this;
}
Call &Call::d(const wchar_t *p, double v)
{
    static_cast<CD *>(fn_)->num[ws2s(p)] = v;
    return *this;
}
Call &Call::b(const wchar_t *p, bool v)
{
    static_cast<CD *>(fn_)->num[ws2s(p)] = v ? 1 : 0;
    return *this;
}
Call &Call::v(const wchar_t *p, const Vec3 &v)
{
    CD &c = *static_cast<CD *>(fn_);
    c.num[ws2s(p) + ".x"] = v.x;
    c.num[ws2s(p) + ".y"] = v.y;
    c.num[ws2s(p) + ".z"] = v.z;
    return *this;
}
Call &Call::r(const wchar_t *p, const Rot &v)
{
    CD &c = *static_cast<CD *>(fn_);
    c.num[ws2s(p) + ".pitch"] = v.pitch;
    c.num[ws2s(p) + ".yaw"] = v.yaw;
    c.num[ws2s(p) + ".roll"] = v.roll;
    return *this;
}
Call &Call::o(const wchar_t *p, const Ref &v)
{
    static_cast<CD *>(fn_)->ob[ws2s(p)] = idx_of(v);
    return *this;
}
Call &Call::n(const wchar_t *p, const wchar_t *fname)
{
    static_cast<CD *>(fn_)->nm[ws2s(p)] = ws2s(fname);
    return *this;
}
Call &Call::s(const wchar_t *p, const std::wstring &v)
{
    static_cast<CD *>(fn_)->nm[ws2s(p)] = ws2s(v.c_str());
    return *this;
}
bool Call::run()
{
    ran_ = dispatch(idx_of(self_), *static_cast<CD *>(fn_));
    return ran_;
}
bool Call::rb(const wchar_t *) const
{
    return static_cast<CD *>(fn_)->rbool;
}
int64_t Call::ri(const wchar_t *) const
{
    return (int64_t)static_cast<CD *>(fn_)->rnum;
}
float Call::rf(const wchar_t *) const
{
    return (float)static_cast<CD *>(fn_)->rnum;
}
double Call::rd(const wchar_t *) const
{
    return static_cast<CD *>(fn_)->rnum;
}
Ref Call::ro(const wchar_t *) const
{
    return ref_of(static_cast<CD *>(fn_)->robj);
}
std::vector<Ref> Call::rarr(const wchar_t *) const
{
    return {};
}
bool Call::rv(Vec3 &o, const wchar_t *) const
{
    o = static_cast<CD *>(fn_)->rvec;
    return ran_;
}
bool Call::rr(Rot &o, const wchar_t *) const
{
    o = static_cast<CD *>(fn_)->rrot;
    return ran_;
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

template <class T> bool prop(const Ref &self, const char *path, T &out);
template <> bool prop<Ref>(const Ref &self, const char *path, Ref &out)
{
    int i = idx_of(self);
    if (i < 0)
        return false;
    std::string p = path;
    if (p == "Pawn" && i == PC)
    {
        out = ref_of(ME);
        return true;
    }
    if (p == "PlayerCameraManager" && i == PC && CAM >= 0)
    {
        out = ref_of(CAM);
        return true;
    }
    if (p == "CharacterMovement" && W[i].cm >= 0)
    {
        out = ref_of(W[i].cm);
        return true;
    }
    if (p == "CapsuleComponent" && W[i].cap >= 0)
    {
        out = ref_of(W[i].cap);
        return true;
    }
    return false;
}
template <> bool prop<uint8_t>(const Ref &self, const char *path, uint8_t &out)
{
    int i = idx_of(self);
    if (i < 0)
        return false;
    if (std::string(path) == "MovementMode")
    {
        out = W[i].mm;
        return true;
    }
    return false;
}

const Snap &remote()
{
    return SNAP;
}
bool rpart(std::string_view tag, std::string &o)
{
    auto it = X1.find(std::string(tag));
    if (it == X1.end())
        return false;
    o = it->second;
    return true;
}
const Peer &peer()
{
    return PEER;
}
bool coop()
{
    for (int v = 0; v < NVIEWS; ++v)
    {
        const Peer &p = PEERV[v];
        if (!p.loopback && (p.state == Peer::up || (p.state == Peer::silent && !p.left)))
            return true;
    }
    return false;
}
int views()
{
    return NVIEWS;
}
int max_clients()
{
    return MAXC;
}
bool hub()
{
    return HUB;
}
const Snap &remote(int v)
{
    static Snap none;
    return v >= 0 && v < NVIEWS ? SNAPV[v] : none;
}
const Peer &peer(int v)
{
    static Peer none;
    return v >= 0 && v < NVIEWS ? PEERV[v] : none;
}
bool rpart(std::string_view tag, std::string &o, int v)
{
    if (v < 0 || v >= NVIEWS)
        return false;
    auto it = X1V[v].find(std::string(tag));
    if (it == X1V[v].end())
        return false;
    o = it->second;
    return true;
}
int view_pid(int v)
{
    if (v < 0 || v >= NVIEWS)
        return -1;
    if (is_host())
        return v + 1;
    return v == 0 ? 0 : SNAPV[v].pid;
}
int my_pid()
{
    return MYPID >= 0 ? MYPID : is_host() ? 0 : -1;
}
void each_view(const std::function<void(int view, const Snap &s, const Peer &p)> &fn)
{
    for (int v = 0; v < NVIEWS; ++v)
        fn(v, SNAPV[v], PEERV[v]);
}
bool own_tag_view(Mod, std::string_view tag, ProducerV p)
{
    TAGV[std::string(tag)] = std::move(p);
    return true;
}
std::map<std::string, std::function<void(std::string_view, const x0::Snap &)>> ONTAG;
void on_tag(Mod, std::string_view tag, std::function<void(std::string_view, const Snap &)> cb)
{
    ONTAG[std::string(tag)] = std::move(cb);
}
std::map<std::string, std::function<void(std::string_view, const Snap &, int)>> ONTAGV;
void on_tag_view(Mod, std::string_view tag, std::function<void(std::string_view, const Snap &, int)> cb)
{
    ONTAGV[std::string(tag)] = std::move(cb);
}
bool own_tag(Mod, std::string_view tag, Producer p)
{
    TAGS[std::string(tag)] = std::move(p);
    return true;
}
int every(Mod, const char *name, Rate r, std::function<void()> fn)
{
    ROWS[name] = std::move(fn);
    ROWRATES[name] = r;
    return 1;
}
void io_urgent(const char *tag)
{
    if (tag && std::string(tag) == "md_out")
        IO_URGENT_MD++;
    else if (tag && std::string(tag) == "life_edge")
        IO_URGENT_LIFE++;
}
int hook(Mod, const wchar_t *path, bool, std::function<void(const Ref &)> fn)
{
    if (path && ws2s(path).find("OnRunAction") != std::string::npos)
        WOUNDED_HOOK = std::move(fn);
    else if (!SHOT_HOOK)
        SHOT_HOOK = std::move(fn);
    return 1;
}
int key(Mod, int vk, std::function<void()> on_press, std::initializer_list<int>, bool)
{
    if (vk == 'F')
        KEYF = std::move(on_press);
    return 1;
}
bool key_down(int vk)
{
    return (vk == 'F' && KEYDOWN) || (vk == 0x24 && HOMEDOWN);
}
std::function<std::string()> STATUSF;
void status(Mod, std::function<std::string()> f)
{
    STATUSF = std::move(f);
}
Iface &iface()
{
    return IF;
}
bool data_tsv(std::string_view name, std::vector<TsvRow> &rows, std::string *err)
{
    if (name == "revive_items.tsv" || name == "revive_heal.tsv" || name == "revive_immune.tsv" ||
        name == "revive_dot.tsv")
    {
        std::ifstream f(data_dir + "\\" + std::string(name));
        std::string line;
        bool head = true;
        int kcols = 0;
        while (std::getline(f, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            std::vector<std::string> c;
            size_t b = 0;
            while (true)
            {
                size_t t = line.find('	', b);
                c.push_back(line.substr(b, t == std::string::npos ? std::string::npos : t - b));
                if (t == std::string::npos)
                    break;
                b = t + 1;
            }
            if (head)
            {
                head = false;
                kcols = (int)c.size() - 2;
                continue;
            }
            if ((int)c.size() != kcols + 2)
                continue;
            TsvRow r;
            for (int k = 0; k < kcols; ++k)
            {
                if (c[k].empty())
                    break;
                r.ktype += c[k][0];
                r.key.push_back(c[k].substr(1));
            }
            r.t = c[kcols].empty() ? 's' : c[kcols][0];
            r.v = c[kcols + 1];
            rows.push_back(r);
        }
        if (!rows.empty())
            return true;
    }
    if (err)
        *err = "teste";
    return false;
}
} // namespace x0

namespace s2m_lock
{
bool shot_deny(const x0::Ref &)
{
    return false;
}
} // namespace s2m_lock

namespace m01
{
x0::Ref puppet()
{
    return ref_of(PUP);
}
x0::Ref target()
{
    return ref_of(TGT);
}
std::optional<int64_t> target_uid()
{
    if (TGT < 0 || W[TGT].uid < 0)
        return std::nullopt;
    return W[TGT].uid;
}
bool target_parked()
{
    return PARKED;
}
Dmg &dmg()
{
    return DMG;
}
x0::Ref puppet(int v)
{
    return v == 0 ? ref_of(PUP) : v > 0 && v < x0::kMaxClients ? ref_of(PUPV[v]) : x0::Ref{};
}
x0::Ref far_body(int)
{
    return {};
}
x0::Ref target(int v)
{
    return v == 0 ? ref_of(TGT) : v > 0 && v < x0::kMaxClients ? ref_of(TGTV[v]) : x0::Ref{};
}
std::optional<int64_t> target_uid(int v)
{
    x0::Ref t = target(v);
    int i = idx_of(t);
    if (i < 0 || W[i].uid < 0)
        return std::nullopt;
    return W[i].uid;
}
bool target_parked(int v)
{
    return v == 0 ? PARKED : v > 0 && v < x0::kMaxClients && PARKV[v];
}
Dmg &dmg(int v)
{
    return v <= 0 || v >= x0::kMaxClients ? DMG : DMGV[v];
}
bool is_m1_body(const x0::Ref &r)
{
    int i = idx_of(r);
    if (i < 0)
        return false;
    for (int v = 0; v < x0::kMaxClients; ++v)
        if (idx_of(target(v)) == i || idx_of(puppet(v)) == i)
            return true;
    return false;
}
void note_local_shot(const x0::Vec3 &, const x0::Vec3 &)
{
}
void ff_flinch(int, double, const std::string &)
{
}
void flinch_from(int view, const x0::Vec3 &from, double amount, const std::string &bone)
{
    FLINCH.push_back({view, from.x, from.y, amount, bone});
}
bool body_gate()
{
    return BODY_GATE;
}
bool wounded_prompt_ready(int)
{
    return WD_PROMPT_READY && FL["revnative"].integer() == 1;
}
x0::Ref wounded_hold_comp(int)
{
    return ref_of(WD_WHC);
}
void note_wounded_heal(int)
{
    WD_HEALED++;
}
} // namespace m01

namespace s2m_session
{
std::string peer_name(int view)
{
    return view == 0 ? TEST_PEER_NAME : view > 0 && view < x0::kMaxClients ? TEST_PEER_NAME_V[view] : std::string();
}
} // namespace s2m_session

namespace s2m::damage
{
void wh_detour_test_set(bool on);
void wh_on_run_test(const x0::Ref &comp);
} // namespace s2m::damage

extern "C" bool s2m_life_gm_keep(bool on)
{
    out(std::string("CALL gm_keep ") + (on ? "1" : "0"));
    return true;
}

extern "C" bool s2m_life_load_block(bool on)
{
    LOADBLOCK = on;
    out(std::string("CALL load_block ") + (on ? "1" : "0"));
    return true;
}

extern "C" int s2m_life_knock(uint64_t, int on)
{
    if (on >= 0)
        out(std::string("CALL knock ") + (on ? "1" : "0"));
    return 1;
}

extern "C" int s2m_life_kdhold(uint64_t, int on)
{
    if (on >= 0)
        out("CALL kdhold " + std::to_string(on));
    return on == 1 ? KDHOLD : 1;
}

extern "C" double s2m_life_kdout_left(uint64_t)
{
    return KDOUT;
}

extern "C" double s2m_life_lowhp()
{
    return LOWHP;
}

extern "C" int s2m_life_load_tries()
{
    return LOADTRIES;
}

extern "C" int s2m_load_begins(char *)
{
    return LOADBEGINS;
}

extern "C" bool s2m_lshold_busy()
{
    return LSHOLD_BUSY;
}

extern "C" bool s2m_save_join_busy()
{
    return JOIN_BUSY;
}

bool s2m_travel_ready()
{
    return TRAVEL_READY;
}
bool s2m_travel_tpf_busy()
{
    return TPF_BUSY;
}
std::string s2m_travel_ft_lock()
{
    return FT_LOCK;
}
void s2m_travel_suppress_ft(double)
{
    ++SUPPRESS_FT;
}
bool s2m_travel_pull_now(double x, double y, double z, std::optional<double> yaw, const std::string &)
{
    ++PULLS;
    TELES.push_back({x, y, z, yaw ? *yaw : 0.0});
    return PULLOK;
}

extern "C" int s2m_life_god_bits(uint64_t)
{
    ++GODBITS_READS;
    return GODBITS;
}

extern "C" int s2m_life_load_hidden(int *builds)
{
    if (builds)
        *builds = LOADBUILDS;
    return LOADBUILDS * 2;
}

extern "C" void s2m_damage_before_save();
extern "C" void s2m_damage_on_save_enqueue(const char *guid, const wchar_t *dir);
extern "C" void s2m_damage_on_world_load(const char *guid, const wchar_t *dir);

namespace
{
// Fake relation table behind s2m::damage::downaggro::io(): (npc, entity) -> explicit value, else the npc's base.
struct RelSet
{
    uint32_t npc, ent;
    int32_t value;
};
std::map<std::pair<uint32_t, uint32_t>, int32_t> REL_P;
std::map<uint32_t, int32_t> REL_NPC_BASE;
std::vector<RelSet> REL_SETS;
bool REL_ADD = false;
int REL_GET_RC = 0;

int32_t rel_total(uint32_t a, uint32_t b)
{
    auto base = REL_NPC_BASE.find(a);
    const int32_t b0 = base == REL_NPC_BASE.end() ? -1000 : base->second;
    auto it = REL_P.find({a, b});
    if (it == REL_P.end())
        return b0;
    return REL_ADD ? b0 + it->second : it->second;
}
int rel_fake_get(uint32_t a, uint32_t b, int32_t &value, int &level)
{
    if (REL_GET_RC)
        return REL_GET_RC;
    value = rel_total(a, b);
    level = s2m::damage::downaggro::level_of(value);
    return 0;
}
int rel_fake_set(uint32_t a, uint32_t b, int32_t value)
{
    REL_SETS.push_back({a, b, value});
    REL_P[{a, b}] = value;
    return 0;
}
int rel_sets_to(uint32_t ent)
{
    int n = 0;
    for (const RelSet &s : REL_SETS)
        n += s.ent == ent;
    return n;
}
int rel_sets_for(uint32_t npc)
{
    int n = 0;
    for (const RelSet &s : REL_SETS)
        n += s.npc == npc;
    return n;
}
int log_count(const std::string &needle)
{
    int n = 0;
    for (const std::string &l : LOGCAP)
        n += l.find(needle) != std::string::npos;
    return n;
}
} // namespace

int main(int argc, char **argv)
{
    if (argc >= 3 && std::string(argv[1]) == "--selftest")
    {
        data_dir = argv[2];
        load_flags(data_dir + "\\flags.tsv");
        MED = add("med", "CppMediator /Script/Stalker2.Default__CppMediator", false);
        PC = add("pc", "PlayerController /Game:PersistentLevel.pc", false);
        BLD = add("build", "CustomConsoleManagerBuild /Game:PersistentLevel.build", false);
        RK = add("rk", "CustomConsoleManagerRK /Game:PersistentLevel.rk", false);
        MH = add("mh", "CustomConsoleManagerMH /Game:PersistentLevel.mh", false);
        for (auto &r : INITS)
            r.first();
        int mdCalls = 0;
        int64_t lastMdAtk = -999;
        s2m::damage::links().host_cine = [] { return false; };
        s2m::damage::links().cine_frozen = [] { return false; };
        s2m::damage::links().god_other = [] { return false; };
        s2m::damage::links().nd_on = [] { return false; };
        s2m::damage::links().shot_deny = [](const x0::Ref &) { return false; };
        int itemTakeCalls = 0, itemGiveCalls = 0;
        std::string lastGiveSid;
        s2m::damage::links().item_take = [&](const std::string &sid) {
            itemTakeCalls++;
            if (INV[sid] > 0)
                INV[sid]--;
            return TAKEOK;
        };
        s2m::damage::links().item_give = [&](const std::string &sid) {
            itemGiveCalls++;
            lastGiveSid = sid;
            INV[sid]++;
            return true;
        };
        s2m::damage::links().last_cause = [](double &age) {
            age = 1e9;
            return 0;
        };
        s2m::damage::links().md_take = [] {
            std::vector<s2m::damage::MdHit> q;
            q.swap(MDQ);
            return q;
        };
        s2m::damage::links().md_find = [](int64_t uid) {
            for (size_t i = 0; i < W.size(); ++i)
                if (W[i].live && W[i].pawn && W[i].uid == uid)
                    return ref_of((int)i);
            return x0::Ref{};
        };
        s2m::damage::links().md_apply = [&](const x0::Ref &, const s2m::damage::MdHit &, int64_t atk) {
            ++mdCalls;
            lastMdAtk = atk;
            return 1;
        };
        int sf = 0;
        auto ck = [&](bool ok, const char *what) {
            std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
            if (!ok)
                ++sf;
        };
        // Archetype predicates (s2x_archetype.h): quest and boss humans are human, mutants are never human.
        ck(nola::archetype::is_human_class("BP_AI_Human_C") && nola::archetype::is_human_class("BP_AI_Human_Boss_C") &&
               nola::archetype::is_human_class("BP_AI_Faust_C"),
           "archetype: human roots and bosses are human");
        ck(!nola::archetype::is_human_class("BP_AI_Bloodsucker_C") && !nola::archetype::is_human_class("BP_Door_C"),
           "archetype: mutants and non-AI classes are not human");
        ck(nola::archetype::is_mutant_class("BP_AI_Bloodsucker_C") &&
               !nola::archetype::is_mutant_class("BP_AI_Strelok_C") && !nola::archetype::is_mutant_class("BP_Door_C"),
           "archetype: BP_AI_ non-human is mutant, quest humans and non-AI are not");
        // Both-down game-over debounce is max(0.5, 2*rtt) and falls back to 0.5 s when the RTT is unknown.
        ck(s2m::damage::alldown_debounce_s(0.0) == 0.5 && s2m::damage::alldown_debounce_s(0.1) == 0.5 &&
               s2m::damage::alldown_debounce_s(0.25) == 0.5 &&
               std::fabs(s2m::damage::alldown_debounce_s(0.3) - 0.6) < 1e-9,
           "alldown: debounce is max(0.5, 2*rtt) with 0.5 s fallback");
        // The net layer feeds a 0.400 s measured RTT into the debounce, which must yield the 0.8 s hold.
        ck(std::fabs(s2m::damage::alldown_debounce_s(0.400) - 0.8) < 1e-9,
           "alldown: 0.400 s link RTT gives 0.8 s debounce");
        // An unsequenced MD hit pairs only with a shot from the last 0.25 s; a sequenced hit keeps the md window.
        ck(s2m::damage::md_pair_window_s(-1, 2.5) == 0.25 && s2m::damage::md_pair_window_s(0, 2.5) == 0.25 &&
               s2m::damage::md_pair_window_s(-1, 0.1) == 0.1 && s2m::damage::md_pair_window_s(7, 2.5) == 2.5,
           "md: unsequenced hit pairs within 0.25 s, sequenced hit keeps the md window");
        // Revive ack restate must last at least the reviver's ack timeout (6.3 s at the default revwait of 3.3 s).
        ck(s2m::damage::rv_ack_timeout_s() >= 6.3 - 1e-9, "rv: ack restate hold covers the 6.3 s ack timeout");
        // Decision 2: downsecs defaults to 300 in flags_s2core.tsv.
        ck(FL.count("downsecs") && FL["downsecs"].num() == 300.0, "downsecs default is 300");
        // Decision 1 + CRIT-4: host receives client MD without local puppet (farbody / avatar=0), world_epoch works in
        // 2P, atk < 0 when repsync=0.
        ROLE = "host";
        NVIEWS = 1;
        HUB = false;
        PEER.state = x0::Peer::up;
        PEER.sessions = 1;
        SNAP.ok = true;
        SNAP.recv = 10.0;
        NOW = 10.0;
        PUP = -1; // no local puppet!
        ME = add("me", "BP_Stalker2Character_C /Game:PersistentLevel.me", true);
        int meCm = add("me.cm", "CharacterMovementComponent /Game:PersistentLevel.me.cm", false);
        W[ME].cm = meCm;
        W[meCm].pwn = ME;
        W[meCm].mm = 1;
        W[ME].hp = 100;
        W[ME].mx = 100;
        W[ME].alive = true;
        int npc = add("npc", "BP_AI_Human_C /Game:PersistentLevel.npc", true);
        W[npc].uid = 424242;
        W[npc].hp = 100;
        W[npc].mx = 100;
        W[npc].alive = true;
        W[npc].x = 1000;
        FL["meleesync"] = x0::Val::I(1);
        FL["repsync"] = x0::Val::I(0);
        FL["shotlag"] = x0::Val::I(0);
        // Send a non-bullet melee MD hit from view 0 with no puppet (19 comma-separated fields).
        X1["MD"] = "1,424242,25,1,0.5,0,0,6,11,1,0,0,0,0,0,0,0,0,Head";
        ROWS["md"]();
        ck(mdCalls == 1 && lastMdAtk == -1,
           "Decision 1+4: 2P host applies client MD without puppet and with atk=-1 when repsync=0");
        // HIGH-2: shotgun multi-pellet ShotPend matches multiple MD hits on same shot without attacker field.
        mdCalls = 0;
        SNAP.shots = "7;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        X1["MD"] =
            "2,424242,10,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Torso,7;3,424242,10,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Head,7";
        ROWS["md"]();
        ck(mdCalls == 2, "HIGH-2: multi-pellet shotgun MD hits both match ShotPend");
        // A shotgun burst applies one pellet per record. Pellet 1 drops HP to zero while IsAlive still
        // reads true for that frame; pellets 2-4 must be refused as already_dead instead of re-entering
        // the damage hook (which replayed post-death barks and kill credit live).
        mdCalls = 0;
        W[npc].hp = 100;
        W[npc].mx = 100;
        W[npc].alive = true;
        NOW = 12.0;
        SNAP.recv = 12.0;
        SNAP.shots = "11;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        auto prevMdApply = s2m::damage::links().md_apply;
        s2m::damage::links().md_apply = [&](const x0::Ref &, const s2m::damage::MdHit &hit, int64_t) {
            ++mdCalls;
            W[npc].hp = W[npc].hp > hit.f[0] ? W[npc].hp - hit.f[0] : 0.0;
            return 1;
        };
        X1["MD"] = "301,424242,100,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Torso,11;"
                   "302,424242,25,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Torso,11;"
                   "303,424242,25,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Head,11;"
                   "304,424242,25,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Head,11";
        ROWS["md"]();
        ck(mdCalls == 1 && W[npc].hp == 0.0, "shotgun burst: pellet 1 kills, pellets 2-4 refused as already_dead");
        s2m::damage::links().md_apply = prevMdApply;
        W[npc].hp = 100;
        W[npc].alive = true;
        // Host scene gate: a dialogue refuses joiner hits on its cast (the interacted NPC, NPCs next to the host) and
        // applies every other hit; a camera-locked cutscene refuses all; outside a scene nothing is refused.
        {
            const int partnerI = add("partner", "BP_AI_Human_C /Game:PersistentLevel.partner", true);
            W[partnerI].uid = 424243;
            W[partnerI].hp = W[partnerI].mx = 100;
            W[partnerI].alive = true;
            W[partnerI].x = 5000;
            const int nearI = add("near", "BP_AI_Human_C /Game:PersistentLevel.near", true);
            W[nearI].uid = 424244;
            W[nearI].hp = W[nearI].mx = 100;
            W[nearI].alive = true;
            W[nearI].x = 300;
            bool dialogueOn = false, cameraOn = false;
            s2m::damage::links().host_cine = [&] { return dialogueOn; };
            s2m::damage::links().cine_camera = [&] { return cameraOn; };
            s2m::damage::links().scene_partner = [&] { return ref_of(partnerI); };
            int64_t seq = 500;
            auto hitAll = [&] {
                mdCalls = 0;
                LOGCAP.clear();
                X1["MD"].clear();
                for (int64_t uid : {424242, 424243, 424244})
                    X1["MD"] += (X1["MD"].empty() ? "" : ";") + std::to_string(++seq) + "," + std::to_string(uid) +
                                ",25,1,0.5,0,0,6,11,1,0,0,0,0,0,0,0,0,Head";
                NOW += 0.2;
                SNAP.recv = NOW;
                ROWS["md"]();
            };
            auto logged = [&](const char *needle) {
                return std::any_of(LOGCAP.begin(), LOGCAP.end(),
                                   [&](const std::string &l) { return l.find(needle) != std::string::npos; });
            };
            hitAll();
            ck(mdCalls == 3, "scene gate: outside a scene every joiner hit applies");
            dialogueOn = true;
            hitAll();
            ck(mdCalls == 1, "scene gate: in a dialogue only the hit on the unrelated NPC applies");
            ck(logged("why=scene_cast pid=1 uid=424243") && logged("why=scene_cast pid=1 uid=424244") &&
                   !logged("why=scene_cast pid=1 uid=424242"),
               "scene gate: the partner and the NPC beside the host are refused, the far one is not");
            ck(logged("damage.md_scene act=narrow edge=start") && !logged("md_cfg"),
               "scene gate: a dialogue logs a narrow start edge and does not switch the hit capture off");
            cameraOn = true;
            hitAll();
            ck(mdCalls == 0 && logged("damage.md_scene act=narrow edge=end partner=partner dropped=2 applied=1") &&
                   logged("damage.md_scene act=full edge=start"),
               "scene gate: a camera-locked cutscene refuses every hit and the mode switch is logged");
            cameraOn = dialogueOn = false;
            hitAll();
            ck(mdCalls == 3 && logged("damage.md_scene act=full edge=end partner=partner dropped=3 applied=0"),
               "scene gate: the scene's end restores every hit and logs the stretch's counts");
            // A new scene starts with an empty cast: the partner of the last scene is no longer held.
            dialogueOn = true;
            s2m::damage::links().scene_partner = [] { return x0::Ref{}; };
            hitAll();
            ck(mdCalls == 2, "scene gate: with no interacted NPC only the one beside the host is refused");
            dialogueOn = false;
            hitAll();
            s2m::damage::links().host_cine = [] { return false; };
            s2m::damage::links().cine_camera = nullptr;
            s2m::damage::links().scene_partner = nullptr;
            W[partnerI].live = W[nearI].live = false;
            W[npc].hp = 100;
            W[npc].alive = true;
            mdCalls = 0;
            LOGCAP.clear();
        }
        {
            namespace sc = s2m::damage::scene;
            ck(sc::mode_of(false, true) == sc::Mode::off && sc::mode_of(true, false) == sc::Mode::narrow &&
                   sc::mode_of(true, true) == sc::Mode::full,
               "scene logic: a camera lock makes a scene full, a dialogue narrow, none off");
            ck(!sc::refuses(sc::Mode::off, true, 0) && sc::refuses(sc::Mode::full, false, 1e9) &&
                   sc::refuses(sc::Mode::narrow, true, 1e9) && sc::refuses(sc::Mode::narrow, false, 799.0) &&
                   !sc::refuses(sc::Mode::narrow, false, 801.0) && !sc::refuses(sc::Mode::narrow, false, -1.0),
               "scene logic: narrow refuses the partner and NPCs within the hold radius only");
            sc::Tracker t;
            sc::Tracker::Step s = t.step(sc::Mode::narrow);
            t.dropped = 4;
            t.applied = 7;
            sc::Tracker::Step same = t.step(sc::Mode::narrow);
            sc::Tracker::Step sw = t.step(sc::Mode::full);
            sc::Tracker::Step end = t.step(sc::Mode::off);
            ck(s.started == sc::Mode::narrow && s.ended == sc::Mode::off && same.started == sc::Mode::off &&
                   same.ended == sc::Mode::off && sw.ended == sc::Mode::narrow && sw.endedDropped == 4 &&
                   sw.endedApplied == 7 && sw.started == sc::Mode::full && end.ended == sc::Mode::full &&
                   end.endedDropped == 0 && end.started == sc::Mode::off,
               "scene logic: one start edge, one end edge with the stretch's counts, a switch ends and starts");
        }
        // HIGH-3: client melee hit (src=11) does not consume bullet g_shotCtx.
        ROLE = "client";
        NOW = 20.0;
        SNAP.recv = 20.0;
        s2m::damage::MdHit melee{};
        melee.uid = 424242;
        melee.f[0] = 20;
        melee.bone = "Head";
        melee.ty = 6;
        melee.src = 11;
        MDQ.push_back(melee);
        ROWS["md"]();
        std::string mdOut = TAGS["MD"]();
        ck(mdOut.find(",424242,") != std::string::npos, "HIGH-3: client melee MD emits without stealing shotCtx");
        // W2.1 (a): rapid-fire 2-shot burst (dt=80ms, distinct shotSeq) -> both match, zero fallback double damage.
        ROLE = "host";
        NVIEWS = 1;
        MAXC = 1;
        HUB = false;
        PEER.state = x0::Peer::up;
        PEER.sessions = 1;
        SNAP.ok = true;
        W[npc].hp = 100;
        W[npc].mx = 100;
        W[npc].alive = true;
        W[npc].x = 1000;
        W[npc].y = 0;
        W[npc].z = 0;
        FL["meleesync"] = x0::Val::I(1);
        FL["repsync"] = x0::Val::I(0);
        FL["shotlag"] = x0::Val::I(0);
        mdCalls = 0;
        RDS_CALLS = 0;
        NOW = 30.00;
        SNAP.recv = 30.00;
        SNAP.shots = "101;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        X1["MD"] = "101,424242,10,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Torso,101";
        ROWS["md"]();
        NOW = 30.08;
        SNAP.recv = 30.08;
        SNAP.shots = "102;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        X1["MD"] = "102,424242,10,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Torso,102";
        ROWS["md"]();
        X1.erase("MD");
        NOW = 32.00;
        SNAP.recv = 32.00;
        ROWS["md"]();
        ck(mdCalls == 2 && RDS_CALLS == 0,
           "W2.1a: rapid-fire 2-shot burst (dt=80ms, distinct shotSeq) matches both with zero fallback double damage");
        // W2.1 (b): legacy shotSeq=-1 rapid-fire burst (hits==0 preference) -> zero double damage.
        mdCalls = 0;
        RDS_CALLS = 0;
        NOW = 40.00;
        SNAP.recv = 40.00;
        SNAP.shots = "201;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        X1["MD"] = "201,424242,10,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Torso";
        ROWS["md"]();
        NOW = 40.08;
        SNAP.recv = 40.08;
        SNAP.shots = "202;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        X1["MD"] = "202,424242,10,1,0.5,0,0,6,2,1,0,0,0,0,0,0,0,0,Torso";
        ROWS["md"]();
        X1.erase("MD");
        NOW = 42.00;
        SNAP.recv = 42.00;
        ROWS["md"]();
        ck(mdCalls == 2 && RDS_CALLS == 0,
           "W2.1b: legacy shotSeq=-1 rapid-fire burst prefers hits==0 with zero fallback double damage");
        // W2.1 (c): 2-view #MD aggro echo attributes to view 1 (not view 0) and tracks per-view cooldowns
        // independently.
        NVIEWS = 2;
        MAXC = 2;
        HUB = true;
        MYPID = 0;
        PEERV[0].state = x0::Peer::up;
        PEERV[0].sessions = 1;
        PEERV[0].id = "c0";
        PEERV[1].state = x0::Peer::up;
        PEERV[1].sessions = 1;
        PEERV[1].id = "c1";
        SNAPV[0].ok = true;
        SNAPV[0].recv = 50.0;
        SNAPV[1].ok = true;
        SNAPV[1].recv = 50.0;
        NOW = 50.0;
        W[ME].uid = 1001;
        int tgt0 = add("tgt0", "BP_AI_Human_C /Game:PersistentLevel.tgt0", true);
        W[tgt0].uid = 2001;
        int tgt1 = add("tgt1", "BP_AI_Human_C /Game:PersistentLevel.tgt1", true);
        W[tgt1].uid = 2002;
        TGT = tgt0;
        PARKED = false;
        TGTV[1] = tgt1;
        PARKV[1] = false;
        W[npc].hp = 100;
        W[npc].mx = 100;
        W[npc].alive = true;
        W[npc].focus = -1;
        FL["repsync"] = x0::Val::I(1);
        FL["shotattr"] = x0::Val::I(1);
        FL["repfoe"] = x0::Val::I(1);
        FL["repecho"] = x0::Val::F(1.0);
        FL["repechocd"] = x0::Val::F(5.0);
        mdCalls = 0;
        RDS_CALLS = 0;
        RDS_LAST_UID = -999;
        X1V[0].erase("MD");
        X1V[1]["MD"] = "301,424242,10,1,0.5,0,0,6,11,1,0,0,0,0,0,0,0,0,Torso";
        ROWS["md"]();
        bool echoV1Ok = (mdCalls == 1 && RDS_CALLS == 1 && RDS_LAST_UID == 2002);
        X1V[1].erase("MD");
        X1V[0]["MD"] = "302,424242,10,1,0.5,0,0,6,11,1,0,0,0,0,0,0,0,0,Torso";
        ROWS["md"]();
        bool echoV0Ok = (mdCalls == 2 && RDS_CALLS == 2 && RDS_LAST_UID == 2001);
        ck(echoV1Ok && echoV0Ok, "W2.1c: 2-view #MD aggro echo attributes to view 1 (uid 2002) and keeps view 0 "
                                 "cooldown independent (uid 2001)");

        // M1e: flags.tsv defaults.
        load_flags(data_dir + "\\flags.tsv");
        ck(FL["mdprimary"].integer() == 1 && FL["mdwin"].num() == 2.5 && FL["mdmaxr"].num() == 60000.0 &&
               FL["natdmax"].num() == 500.0 && FL["natdcap"].num() == 1000.0 && FL["qholdstall"].num() == 8.0,
           "M1e: flags_x0.tsv sets mdprimary=1, mdwin=2.5, mdmaxr=60000, natdmax=500, natdcap=1000, qholdstall=8");

        // M1a: client pellet coalescer merges 8 shotgun pellets on same (uid, shotSeq, bone, ty, src).
        ROLE = "client";
        NVIEWS = 1;
        MAXC = 1;
        HUB = false;
        PEER.state = x0::Peer::up;
        PEER.sessions = 5;
        PEER.id = "m1";
        SNAP.ok = true;
        SNAP.recv = 100.0;
        NOW = 100.0;
        FL["meleesync"] = x0::Val::I(1);
        FL["shotdetect"] = x0::Val::I(1);
        CAM = add("cam", "PlayerCameraManager /Game:PersistentLevel.cam", false);
        WPN = add("wpn", "Weapon /Game:PersistentLevel.wpn", false);
        W[CAM].x = 0;
        W[CAM].y = 0;
        W[CAM].z = 0;
        s2m::damage::HeldWpn mockHw{};
        mockHw.sid = "GunM860_ST";
        mockHw.ammoSid = "A12D";
        mockHw.ammoType = 1;
        mockHw.cal = 4;
        mockHw.rounds = 6;
        mockHw.hasAmmo = true;
        s2m::damage::links().held_weapon = [&](const x0::Ref &, s2m::damage::HeldWpn &out) {
            out = mockHw;
            return true;
        };
        if (SHOT_HOOK)
            SHOT_HOOK(ref_of(WPN));
        MDQ.clear();
        for (int k = 0; k < 8; ++k)
        {
            s2m::damage::MdHit p{};
            p.uid = 424242;
            p.f[0] = 15.0;
            p.f[1] = 2.0;
            p.f[2] = 1.2;
            p.f[3] = 5.0;
            p.f[4] = 0.2;
            p.ty = 6;
            p.src = 2;
            p.b7a = 1;
            p.bone = "jnt_spine_02";
            MDQ.push_back(p);
        }
        ROWS["md"]();
        std::string coalOut = TAGS["MD"]();
        // Expect exactly 1 entry (no ';' separator) after "#MD:" with dmg=120, arm=16, ap=1.2, bleed=40, chance=1-0.8^8
        bool coalSingle = coalOut.rfind("#MD:", 0) == 0 && coalOut.find(';') == std::string::npos;
        std::vector<std::string> cp;
        if (coalSingle)
        {
            std::stringstream css(coalOut.substr(4));
            std::string tok;
            while (std::getline(css, tok, ','))
                cp.push_back(tok);
        }
        double cDmg = cp.size() >= 7 ? std::strtod(cp[2].c_str(), nullptr) : -1;
        double cArm = cp.size() >= 7 ? std::strtod(cp[3].c_str(), nullptr) : -1;
        double cAp = cp.size() >= 7 ? std::strtod(cp[4].c_str(), nullptr) : -1;
        double cBld = cp.size() >= 7 ? std::strtod(cp[5].c_str(), nullptr) : -1;
        double cCh = cp.size() >= 7 ? std::strtod(cp[6].c_str(), nullptr) : -1;
        double expectCh = 1.0 - std::pow(0.8, 8);
        ck(coalSingle && std::fabs(cDmg - 120.0) < 0.01 && std::fabs(cArm - 16.0) < 0.01 &&
               std::fabs(cAp - 1.2) < 0.01 && std::fabs(cBld - 40.0) < 0.01 && std::fabs(cCh - expectCh) < 1e-4,
           "M1a: 8 shotgun pellets coalesce into 1 #MD hit (dmg=120, arm=16, ap=1.2, bleed=40, chance=1-0.8^8)");

        // M1d: held_weapon + exact ammoSid + g_mdLearn self-calibration (FMJ vs AP isolation, jnt_head ignored).
        NOW = 102.0;
        SNAP.recv = 102.0;
        mockHw.sid = "GunAK74_ST";
        mockHw.ammoSid = "A545D";
        mockHw.ammoType = 1;
        mockHw.cal = 2;
        mockHw.rounds = 30;
        if (SHOT_HOOK)
            SHOT_HOOK(ref_of(WPN));
        MDQ.clear();
        {
            s2m::damage::MdHit b{};
            b.uid = 424242;
            b.f[0] = 44.5;
            b.f[1] = 1.0;
            b.f[2] = 1.5;
            b.f[3] = 12.0;
            b.f[4] = 0.35;
            b.ty = 6;
            b.src = 2;
            b.bone = "jnt_spine_02";
            MDQ.push_back(b);
        }
        ROWS["md"]();
        // Headshot must NOT overwrite GunAK74_ST:A545D
        NOW = 103.0;
        SNAP.recv = 103.0;
        if (SHOT_HOOK)
            SHOT_HOOK(ref_of(WPN));
        MDQ.clear();
        {
            s2m::damage::MdHit hs{};
            hs.uid = 424242;
            hs.f[0] = 999.0;
            hs.f[2] = 9.9;
            hs.ty = 6;
            hs.src = 2;
            hs.bone = "jnt_head";
            MDQ.push_back(hs);
        }
        ROWS["md"]();
        // Advance > 1.5s so prior SO.q entries expire, then fire again with A545D -> should emit calibrated 44.50;1.50
        NOW = 105.0;
        SNAP.recv = 105.0;
        if (SHOT_HOOK)
            SHOT_HOOK(ref_of(WPN));
        std::string fmjShot = TAGS["@shots"] ? TAGS["@shots"]() : std::string();
        bool fmjCalOk = fmjShot.find(";44.50;1.50;") != std::string::npos;
        // Switch to AP ammo (A545A) -> must NOT inherit FMJ's 44.50, then learns its own 58.00;3.20
        NOW = 107.0;
        SNAP.recv = 107.0;
        mockHw.ammoSid = "A545A";
        mockHw.ammoType = 2;
        if (SHOT_HOOK)
            SHOT_HOOK(ref_of(WPN));
        std::string apPreShot = TAGS["@shots"] ? TAGS["@shots"]() : std::string();
        bool apIsolated = apPreShot.find(";44.50;1.50;") == std::string::npos;
        MDQ.clear();
        {
            s2m::damage::MdHit ap{};
            ap.uid = 424242;
            ap.f[0] = 58.0;
            ap.f[2] = 3.2;
            ap.f[3] = 18.0;
            ap.f[4] = 0.5;
            ap.ty = 6;
            ap.src = 2;
            ap.bone = "jnt_spine_02";
            MDQ.push_back(ap);
        }
        ROWS["md"]();
        NOW = 109.0;
        SNAP.recv = 109.0;
        if (SHOT_HOOK)
            SHOT_HOOK(ref_of(WPN));
        std::string apCalShot = TAGS["@shots"] ? TAGS["@shots"]() : std::string();
        bool apCalOk = apCalShot.find(";58.00;3.20;") != std::string::npos;
        ck(fmjCalOk && apIsolated && apCalOk,
           "M1d: g_mdLearn keys by weaponSid:ammoSid, ignores jnt_head, isolates FMJ vs AP");

        // M1b: host ballistics-tolerant envelope validator (250m drop accept; behind/up/stale/budget reject).
        ROLE = "host";
        NVIEWS = 1;
        MAXC = 1;
        HUB = false;
        PEER.state = x0::Peer::up;
        PEER.sessions = 6;
        PEER.id = "m1h";
        SNAP.ok = true;
        SNAP.recv = 200.0;
        NOW = 200.0;
        FL["meleesync"] = x0::Val::I(1);
        FL["mdprimary"] = x0::Val::I(1);
        FL["mdwin"] = x0::Val::F(2.5);
        FL["mdmaxr"] = x0::Val::F(60000.0);
        FL["repsync"] = x0::Val::I(0);
        FL["shotlag"] = x0::Val::I(0);
        // Place NPC at 250m forward, 15m lateral lead, 3m below aim line (straight ray misses completely!)
        W[npc].hp = 1000;
        W[npc].mx = 1000;
        W[npc].alive = true;
        W[npc].x = 25000.0;
        W[npc].y = 1500.0;
        W[npc].z = -300.0;
        mdCalls = 0;
        SNAP.shots = "501;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        X1["MD"] = "501,424242,35,1,1.5,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_head,501";
        ROWS["md"]();
        bool env250Ok = (mdCalls == 1);
        // Behind shooter (-200cm) -> rejected
        W[npc].x = -200.0;
        W[npc].y = 0.0;
        W[npc].z = 0.0;
        X1["MD"] = "502,424242,35,1,1.5,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,501";
        ROWS["md"]();
        bool envBehindRej = (mdCalls == 1);
        // Upward +700cm at 10m -> rejected (> 600cm human coneFloor, asymmetric Z)
        W[npc].x = 1000.0;
        W[npc].y = 0.0;
        W[npc].z = 700.0;
        X1["MD"] = "503,424242,35,1,1.5,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,501";
        ROWS["md"]();
        bool envUpRej = (mdCalls == 1);
        // 16-hit budget cap on same shot 501 (1 already used -> 15 more accepted, 17th rejected)
        W[npc].x = 1000.0;
        W[npc].y = 0.0;
        W[npc].z = 0.0;
        for (int k = 0; k < 16; ++k)
        {
            X1["MD"] = std::to_string(510 + k) + ",424242,10,0,0,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,501";
            ROWS["md"]();
        }
        bool envBudgetOk = (mdCalls == 16);
        // Stale shot (> 2.5s) -> rejected after 0.45s defer
        NOW = 203.0;
        SNAP.recv = 203.0;
        X1["MD"] = "530,424242,10,0,0,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,501";
        ROWS["md"]();
        NOW = 203.5;
        SNAP.recv = 203.5;
        ROWS["md"]();
        bool envStaleRej = (mdCalls == 16);
        ck(env250Ok && envBehindRej && envUpRej && envBudgetOk && envStaleRej,
           "M1b: ballistic envelope accepts 250m drop+lead, rejects behind/up/budget>16/stale");

        // R3 #9: 0.45s mdDefer accepts hit arriving 0.35s before shot_out
        mdCalls = 0;
        NOW = 205.00;
        SNAP.recv = 205.00;
        W[npc].x = 1000.0;
        W[npc].y = 0.0;
        W[npc].z = 0.0;
        W[npc].hp = 100;
        W[npc].alive = true;
        X1["MD"] = "540,424242,20,0,0,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,540";
        ROWS["md"]();
        bool r9Deferred0 = (mdCalls == 0);
        NOW = 205.35;
        SNAP.recv = 205.35;
        ROWS["md"]();
        bool r9StillDeferred = (mdCalls == 0);
        SNAP.shots = "540;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        ROWS["md"]();
        bool r9Accepted = (mdCalls == 1);
        ck(r9Deferred0 && r9StillDeferred && r9Accepted,
           "R3 #9: Host 0.45s mdDefer holds MD hit 0.35s until shot_out arrives");

        // M1c: TSV fallback suppressed when target is replicated, active when not replicated.
        NOW = 210.0;
        SNAP.recv = 210.0;
        W[npc].x = 1000.0;
        W[npc].y = 0.0;
        W[npc].z = 0.0;
        W[npc].hp = 100;
        W[npc].alive = true;
        X1.erase("MD");
        RDS_CALLS = 0;
        bool mockRep = true;
        s2m::damage::links().md_replicated = [&](int, int64_t) { return mockRep; };
        SNAP.shots = "601;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        NOW = 212.0;
        SNAP.recv = 212.0;
        ROWS["md"]();
        bool supWhenRep = (RDS_CALLS == 0);
        mockRep = false;
        SNAP.shots = "602;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
        ROWS["shotsIn"]();
        SNAP.shots.clear();
        NOW = 214.0;
        SNAP.recv = 214.0;
        ROWS["md"]();
        bool fbWhenUnrep = (RDS_CALLS == 1);
        ck(supWhenRep && fbWhenUnrep, "M1c: 1.2s TSV fallback suppressed when replicated, active when un-replicated");

        // R3 #2 + Track 10D: Downed-partner ui_msg banner, 20s refresh, 1.0s dist throttle, hysteresis, F feedback,
        // clear
        ROLE = "client";
        NVIEWS = 1;
        MAXC = 1;
        HUB = false;
        MYPID = 1;
        PEER.state = x0::Peer::up;
        PEER.left = false;
        PEER.sessions = 9;
        PEER.id = "r3p";
        FL["lifeguard"] = x0::Val::I(1);
        FL["reviveitem"] = x0::Val::I(1);
        FL["reviveradius"] = x0::Val::F(300.0);
        FL["revmsg"] = x0::Val::I(1);
        W[ME].hp = 100;
        W[ME].alive = true;
        W[ME].x = 0;
        W[ME].y = 0;
        W[ME].z = 0;
        INV.clear();
        x0::UIREC.clear();
        NOW = 300.0;
        SNAP.ok = true;
        SNAP.has_pos = true;
        SNAP.x = 1500.0;
        SNAP.y = 0.0;
        SNAP.z = 0.0;
        SNAP.recv = 300.0;
        X1["L"] = "w,15,100";
        ROWS["revive"]();
        bool uiFar15 =
            !x0::UIREC.empty() && x0::UIREC.back() == "MSG revpartner HOST is down! Revive with F + medkit (15 m) 20";
        // Distance change 0.6s later is throttled (< 1.0s dist throttle)
        x0::UIREC.clear();
        NOW = 300.6;
        SNAP.recv = 300.6;
        SNAP.x = 1400.0;
        ROWS["revive"]();
        bool uiThrottled = x0::UIREC.empty();
        // Distance change >= 1.0s later updates
        NOW = 301.1;
        SNAP.recv = 301.1;
        ROWS["revive"]();
        bool uiDist14 =
            !x0::UIREC.empty() && x0::UIREC.back() == "MSG revpartner HOST is down! Revive with F + medkit (14 m) 20";
        // 20s refresh at static distance redraws cleanly
        x0::UIREC.clear();
        NOW = 321.1;
        SNAP.recv = 321.1;
        ROWS["revive"]();
        bool uiRefresh20 =
            !x0::UIREC.empty() && x0::UIREC.back() == "MSG revpartner HOST is down! Revive with F + medkit (14 m) 20";
        // Enter <= 300cm: immediate switch to Press F prompt
        x0::UIREC.clear();
        NOW = 321.2;
        SNAP.recv = 321.2;
        SNAP.x = 290.0;
        ROWS["revive"]();
        bool uiNearIn = !x0::UIREC.empty() && x0::UIREC.back().find("MSG revpartner Press F to revive HOST") == 0;
        // Wobble to 330cm (<= 350cm hysteresis): stays in prompt, zero flicker
        x0::UIREC.clear();
        NOW = 322.0;
        SNAP.recv = 322.0;
        SNAP.x = 330.0;
        ROWS["revive"]();
        bool uiHystHold = x0::UIREC.empty();
        // Exit > 350cm: immediately switches back to distance banner
        NOW = 322.1;
        SNAP.recv = 322.1;
        SNAP.x = 360.0;
        ROWS["revive"]();
        bool uiHystExit =
            !x0::UIREC.empty() && x0::UIREC.back() == "MSG revpartner HOST is down! Revive with F + medkit (4 m) 20";
        // Re-enter <= 300cm and press F with no medkit -> feedback routed via ui_msg("revpartner", ..., 3)
        x0::UIREC.clear();
        NOW = 322.5;
        SNAP.recv = 322.5;
        SNAP.x = 200.0;
        if (KEYF)
            KEYF();
        ROWS["revive"]();
        bool uiNeedTop = !x0::UIREC.empty() && x0::UIREC.back() == "MSG revpartner You need a medkit to revive HOST 3";
        // After 3s feedback expires, switch to prox mode at 12m -> shows prox banner
        x0::UIREC.clear();
        FL["reviveitem"] = x0::Val::I(0);
        NOW = 326.5;
        SNAP.recv = 326.5;
        SNAP.x = 1200.0;
        ROWS["revive"]();
        bool uiProx =
            !x0::UIREC.empty() && x0::UIREC.back() == "MSG revpartner HOST is down! Stand close to revive (12 m) 20";
        // Partner stands up -> immediate CLEAR revpartner
        x0::UIREC.clear();
        X1["L"] = "a,50,100";
        NOW = 326.6;
        SNAP.recv = 326.6;
        ROWS["revive"]();
        bool uiClear = !x0::UIREC.empty() && x0::UIREC.back() == "CLEAR revpartner";
        ck(uiFar15 && uiThrottled && uiDist14 && uiRefresh20 && uiNearIn && uiHystHold && uiHystExit && uiNeedTop &&
               uiProx && uiClear,
           "R3 #2 + Track 10D: revpartner ui_msg, 1.0s dist throttle, 20s refresh, hysteresis, F feedback, clear");

        // R3 #4: 2.5s post-revive stand-up grace prevents instant 97ms redown during DoT
        FL["lifeguard"] = x0::Val::I(1);
        FL["downhp"] = x0::Val::F(15.0);
        FL["downsecs"] = x0::Val::F(30.0);
        FL["downdie"] = x0::Val::I(0);
        FL["reviveitem"] = x0::Val::I(1);
        FL["reviveheal"] = x0::Val::I(0);
        FL["revivehp"] = x0::Val::F(30.0);
        FL["revwait"] = x0::Val::F(0.0);
        FL["testgod"] = x0::Val::I(0);
        W[ME].hp = 10.0;
        W[ME].alive = true;
        X1["L"] = "a,100,100";
        X1["RV"] = "0,0";
        NOW = 320.0;
        SNAP.recv = 320.0;
        SNAP.x = 100.0;
        ROWS["lifeGuard"]();
        bool r4Down = s2m::damage::local_downed();
        // Revive via #RV
        X1["RV"] = "1,0";
        NOW = 321.0;
        SNAP.recv = 321.0;
        ROWS["lifeGuard"]();
        bool r4Up = !s2m::damage::local_downed();
        // 0.1s later (within 2.5s grace), emission DoT drops HP to 14.0 -> clamped to 16.0, stays standing!
        W[ME].hp = 14.0;
        NOW = 321.1;
        SNAP.recv = 321.1;
        ROWS["lifeGuard"]();
        bool r4GraceHeld = !s2m::damage::local_downed() && std::fabs(W[ME].hp - 16.0) < 0.01;
        // 3.0s later (past 2.5s grace), dropping to 10.0 re-downs normally
        W[ME].hp = 10.0;
        NOW = 324.0;
        SNAP.recv = 324.0;
        ROWS["lifeGuard"]();
        bool r4RedownAfterGrace = s2m::damage::local_downed();
        ck(r4Down && r4Up && r4GraceHeld && r4RedownAfterGrace,
           "R3 #4: 2.5s post-revive stand-up grace clamps HP to downhp+1 and prevents instant redown");

        // R3.1 #10: Downed player sliding fix (StopMovementImmediately + lifeGuard re-freeze on mm!=0 or vel>5)
        {
            FL["lifeguard"] = x0::Val::I(1);
            FL["downfreeze"] = x0::Val::I(1);
            FL["downhp"] = x0::Val::F(15.0);
            FL["downsecs"] = x0::Val::F(30.0);
            FL["downdie"] = x0::Val::I(0);
            FL["reviveitem"] = x0::Val::I(1);
            FL["testgod"] = x0::Val::I(0);
            // Stand up first from prior test via #RV
            X1["RV"] = "2,0";
            NOW = 330.0;
            SNAP.recv = 330.0;
            ROWS["lifeGuard"]();
            // Advance past 2.5s stand-up grace, then go down with lateral sprint velocity
            NOW = 340.0;
            SNAP.recv = 340.0;
            X1["RV"] = "2,0";
            W[ME].hp = 10.0;
            W[ME].alive = true;
            W[ME].vx = 300.0;
            W[ME].vy = 0.0;
            W[meCm].mm = 1;
            STOP_MOVE_CALLS = 0;
            DISABLE_MOVE_CALLS = 0;
            ROWS["lifeGuard"]();
            bool dEntryOk = s2m::damage::local_downed() && STOP_MOVE_CALLS == 1 && DISABLE_MOVE_CALLS == 1 &&
                            W[meCm].mm == 0 && W[ME].vx == 0.0;
            // At +0.2s while falling (mm=3): do not re-freeze yet so player can land
            NOW = 340.2;
            SNAP.recv = 340.2;
            W[meCm].mm = 3;
            ROWS["lifeGuard"]();
            bool dFallWaitOk = (STOP_MOVE_CALLS == 1 && DISABLE_MOVE_CALLS == 1);
            // At +0.3s when Knockdown resets to walking (mm=1): immediately re-freezes
            NOW = 340.3;
            SNAP.recv = 340.3;
            W[meCm].mm = 1;
            ROWS["lifeGuard"]();
            bool dMmResetOk = (STOP_MOVE_CALLS == 2 && DISABLE_MOVE_CALLS == 2 && W[meCm].mm == 0);
            // At +0.6s when falling (mm=3) past 0.5s window: re-freezes
            NOW = 340.6;
            SNAP.recv = 340.6;
            W[meCm].mm = 3;
            ROWS["lifeGuard"]();
            bool dFallAfterOk = (STOP_MOVE_CALLS == 3 && DISABLE_MOVE_CALLS == 3 && W[meCm].mm == 0);
            // Blast push gives horizontal velocity > 5 cm/s while mm=0: re-freezes and zeroes velocity
            NOW = 341.0;
            SNAP.recv = 341.0;
            W[ME].vx = 120.0;
            W[ME].vy = 0.0;
            ROWS["lifeGuard"]();
            bool dSlideOk = (STOP_MOVE_CALLS == 4 && DISABLE_MOVE_CALLS == 4 && W[ME].vx == 0.0);
            // Stationary (mm=0, vel<=5 cm/s): does NOT spam move_off
            NOW = 341.2;
            SNAP.recv = 341.2;
            W[ME].vx = 3.0;
            W[ME].vy = 0.0;
            ROWS["lifeGuard"]();
            bool dIdleOk = (STOP_MOVE_CALLS == 4 && DISABLE_MOVE_CALLS == 4);
            ck(dEntryOk && dFallWaitOk && dMmResetOk && dFallAfterOk && dSlideOk && dIdleOk,
               "R3.1 #10: downed move_off calls StopMovementImmediately and lifeGuard re-freezes on mm!=0 or vel>5");
        }

        // L6: repfoe mutant classifier keeps Poltergeist/Snork/RatSwarm mutants and
        // the nat_classes.tsv human archetypes (Faust/Scar/Strelok/...) humans.
        // The relation-foe override (kind=host_foe_rel_*) needs the live s2rel
        // table, so only the pure classifier is covered offline.
        {
            const bool l6Mut =
                s2m::damage::mutant_class("/Game/Characters/Poltergeist/BP_AI_E_Poltergeist.BP_AI_E_Poltergeist_C") &&
                s2m::damage::mutant_class("/Game/Characters/Mutants/Snork/BP_AI_Snork.BP_AI_Snork_C") &&
                s2m::damage::mutant_class(
                    "/Game/Characters/Mutants/Bloodsucker/BP_AI_Bloodsucker.BP_AI_Bloodsucker_C") &&
                s2m::damage::mutant_class(
                    "/Game/Characters/Mutants/Poltergeist/BP_AI_Poltergeist.BP_AI_Poltergeist_C") &&
                s2m::damage::mutant_class("RatSwarm_C /Game:PersistentLevel.RatSwarm_C_1");
            const bool l6Human = !s2m::damage::mutant_class("/Game/AI/BP_AI_Human.BP_AI_Human_C") &&
                                 !s2m::damage::mutant_class("/Game/AI/BP_AI_Human_PSYNPC.BP_AI_Human_PSYNPC_C") &&
                                 !s2m::damage::mutant_class("/Game/AI/BP_AI_Scar.BP_AI_Scar_C") &&
                                 !s2m::damage::mutant_class("/Game/AI/BP_AI_Faust.BP_AI_Faust_C") &&
                                 !s2m::damage::mutant_class("/Game/AI/BP_AI_Faust_Clone.BP_AI_Faust_Clone_C") &&
                                 !s2m::damage::mutant_class("/Game/AI/BP_AI_Korshunov.BP_AI_Korshunov_C") &&
                                 !s2m::damage::mutant_class("/Game/AI/BP_AI_Strelok.BP_AI_Strelok_C") &&
                                 !s2m::damage::mutant_class("/Game/AI/BP_AI_Supersoldier.BP_AI_Supersoldier_C") &&
                                 !s2m::damage::mutant_class("/Game/AI/BP_AI_PsyPhantomHuman.BP_AI_PsyPhantomHuman_C");
            ck(l6Mut && l6Human, "L6: repfoe classifies Poltergeist/Snork/Bloodsucker/RatSwarm as mutants and "
                                 "Faust/Scar/Strelok/Korshunov/Supersoldier as humans");
        }

        // R5.1: Host md_env uses widened cone floors (800cm mutant, 600cm human) and 0.18*tPos scaling
        {
            ROLE = "host";
            NVIEWS = 1;
            MAXC = 1;
            HUB = false;
            PEER.state = x0::Peer::up;
            PEER.sessions = 11;
            PEER.id = "r31m";
            SNAP.ok = true;
            NOW = 360.0;
            SNAP.recv = 360.0;
            FL["meleesync"] = x0::Val::I(1);
            FL["mdprimary"] = x0::Val::I(1);
            FL["mdwin"] = x0::Val::F(2.5);
            FL["mdmaxr"] = x0::Val::F(60000.0);
            FL["repsync"] = x0::Val::I(0);
            FL["shotlag"] = x0::Val::I(0);
            int snork = add("snork", "BP_AI_Snork_C /Game/Maps/World:PersistentLevel.BP_AI_Snork_C_1", true);
            W[snork].uid = 555777;
            W[snork].hp = 500;
            W[snork].mx = 500;
            W[snork].alive = true;
            W[npc].hp = 500;
            W[npc].mx = 500;
            W[npc].alive = true;
            mdCalls = 0;
            SNAP.shots = "701;0;0;0;1;0;0;30;1;1000;1000;0.5;1;0;0";
            ROWS["shotsIn"]();
            SNAP.shots.clear();
            // Mutant at 10m forward, 750cm lateral -> accepted (<= 800cm mutant floor)
            W[snork].x = 1000.0;
            W[snork].y = 750.0;
            W[snork].z = 0.0;
            X1["MD"] = "701,555777,30,0,0,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,701";
            ROWS["md"]();
            bool mutLatOk = (mdCalls == 1);
            // Mutant at 10m forward, +750cm upward leap -> accepted (<= 800cm mutant floor)
            W[snork].x = 1000.0;
            W[snork].y = 0.0;
            W[snork].z = 750.0;
            X1["MD"] = "702,555777,30,0,0,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,701";
            ROWS["md"]();
            bool mutUpOk = (mdCalls == 2);
            // Mutant at 10m forward, 820cm lateral -> rejected (> 800cm)
            W[snork].x = 1000.0;
            W[snork].y = 820.0;
            W[snork].z = 0.0;
            X1["MD"] = "703,555777,30,0,0,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,701";
            ROWS["md"]();
            bool mutFarRej = (mdCalls == 2);
            // Human at 10m forward, 550cm lateral -> accepted (<= 600cm human floor)
            W[npc].x = 1000.0;
            W[npc].y = 550.0;
            W[npc].z = 0.0;
            X1["MD"] = "704,424242,30,0,0,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,701";
            ROWS["md"]();
            bool humLatOk = (mdCalls == 3);
            // Human at 10m forward, 620cm lateral -> rejected (> 600cm human floor)
            W[npc].x = 1000.0;
            W[npc].y = 620.0;
            W[npc].z = 0.0;
            X1["MD"] = "705,424242,30,0,0,0,0,6,2,1,0,0,0,0,0,0,0,0,jnt_spine_02,701";
            ROWS["md"]();
            bool humLatRej = (mdCalls == 3);
            ck(mutLatOk && mutUpOk && mutFarRej && humLatOk && humLatRej,
               "R5.1: host md_env accepts mutant<=800cm (lat/up) and human<=600cm, rejects mutant>800cm / human>600cm");
        }

        // R5.1: mdSend runs at Rate::frame on Client, drains MDQ immediately, fires io_urgent("md_out")
        {
            bool hasRow = ROWS.count("mdSend") && ROWRATES["mdSend"] == x0::Rate::frame;
            ROLE = "client";
            PEER.state = x0::Peer::up;
            FL["meleesync"] = x0::Val::I(1);
            NOW = 370.0;
            MDQ.clear();
            IO_URGENT_MD = 0;
            ROWS["mdSend"]();
            bool idleNoUrgent = (IO_URGENT_MD == 0);
            s2m::damage::MdHit mh{};
            mh.uid = 424242;
            mh.f[0] = 35.0;
            mh.ty = 6;
            mh.src = 2;
            mh.bone = "jnt_spine_02";
            MDQ.push_back(mh);
            ROWS["mdSend"]();
            bool drained = MDQ.empty() && IO_URGENT_MD == 1;
            std::string mdWire = TAGS["MD"]();
            bool wireHasHit = mdWire.rfind("#MD:", 0) == 0 && mdWire.find(",424242,") != std::string::npos;
            ck(hasRow && idleNoUrgent && drained && wireHasHit,
               "R5.1: mdSend registered at Rate::frame drains client MDQ and triggers io_urgent(md_out)");
        }

        // Track 10D: native OnRunAction snap + refund, revdone ui_msg, downBeingRev (downsecs<=0), revwipe 1.5s,
        // revloadblk 3.5s debounce, on_tag D/L/RV
        {
            // Restore standing state cleanly after prior test (R3.1 #10 left ME downed)
            FL["lifeguard"] = x0::Val::I(1);
            FL["downsecs"] = x0::Val::F(0.0);
            FL["downdie"] = x0::Val::I(0);
            FL["reviveitem"] = x0::Val::I(1);
            FL["revwait"] = x0::Val::F(3.3);
            FL["revmsg"] = x0::Val::I(1);
            FL["revnative"] = x0::Val::I(1);
            FL["bothdown"] = x0::Val::I(1);
            FL["bothdie"] = x0::Val::I(1);
            FL["dieload"] = x0::Val::I(1);
            ROLE = "client";
            PEER.state = x0::Peer::up;
            PEER.sessions = 12;
            PEER.id = "r10d";
            SNAP.ok = true;
            SNAP.has_pos = true;
            SNAP.x = 150.0;
            SNAP.y = 0.0;
            SNAP.z = 0.0;
            X1["RV"] = "3,0";
            X1["L"] = "a,100,100";
            NOW = 380.0;
            SNAP.recv = 380.0;
            ROWS["lifeGuard"](); // receives RV=3 while downed -> starts 3.3s revwait
            NOW = 383.5;
            SNAP.recv = 383.5;
            ROWS["lifeGuard"](); // completes revive (revGraceUntil = 386.0)
            // Advance past 2.5s stand-up grace, then go down with downsecs<=0
            NOW = 387.0;
            SNAP.recv = 387.0;
            W[ME].alive = true;
            W[ME].hp = 10.0;
            x0::UIREC.clear();
            ROWS["lifeGuard"]();
            bool noTimerMsg = !x0::UIREC.empty() && x0::UIREC.back().find("TOP revdown") == 0;
            x0::UIREC.clear();
            X1["RV"] = "4,0";
            NOW = 387.1;
            SNAP.recv = 387.1;
            ROWS["lifeGuard"]();
            bool beingRevMsg = false;
            for (const auto &u : x0::UIREC)
                if (u.find("TOP revdown Being revived by ") == 0)
                    beingRevMsg = true;
            // Stand up after revwait (3.3s), then advance past 4.0s kGetupMax -> revdone via ui_msg
            NOW = 390.6;
            SNAP.recv = 390.6;
            ROWS["lifeGuard"]();
            NOW = 394.8;
            SNAP.recv = 394.8;
            x0::UIREC.clear();
            ROWS["lifeGuard"]();
            bool revDoneUi = !x0::UIREC.empty() && x0::UIREC.back() == "MSG revdone You have been revived 4";

            // 2p both-down revwipe + 1.5s kill beat (enter downed first past 2.5s grace, then partner goes 'w')
            NOW = 396.0;
            SNAP.recv = 396.0;
            W[ME].hp = 10.0;
            FL["downsecs"] = x0::Val::F(30.0);
            FL["downdie"] = x0::Val::I(1);
            ROWS["lifeGuard"](); // enters downed
            X1["L"] = "w,15,100";
            NOW = 397.0;
            SNAP.recv = 397.0;
            x0::UIREC.clear();
            ROWS["lifeGuard"](); // partner also 'w' -> both_down + revwipe + 1.5s killAt
            bool wipeToast = false;
            for (const auto &u : x0::UIREC)
                if (u == "MSG revwipe All stalkers are down! 6")
                    wipeToast = true;
            bool beatHeld = W[ME].alive && W[ME].hp > 0.0;
            NOW = 398.6;
            SNAP.recv = 398.6;
            ROWS["lifeGuard"]();
            bool beatKills = !W[ME].alive || W[ME].hp <= 0.0;
            ROWS["lifeGuard"](); // death_watch observes dead pawn and calls life_reset()

            // revloadblk debounced 3.5s on load_tries increment while dead
            x0::UIREC.clear();
            LOADTRIES = 1;
            NOW = 399.0;
            SNAP.recv = 399.0;
            ROWS["lifeGuard"]();
            bool loadToast1 =
                !x0::UIREC.empty() && x0::UIREC.back() == "MSG revloadblk Only the host can load saves in co-op 3";
            LOADTRIES = 2;
            NOW = 400.5;
            SNAP.recv = 400.5;
            x0::UIREC.clear();
            ROWS["lifeGuard"]();
            bool loadDebounced = x0::UIREC.empty();
            LOADTRIES = 3;
            NOW = 403.0;
            SNAP.recv = 403.0;
            ROWS["lifeGuard"]();
            bool loadToast2 =
                !x0::UIREC.empty() && x0::UIREC.back() == "MSG revloadblk Only the host can load saves in co-op 3";

            // Native OnRunAction suppress/snapshot/refund
            ME = add("me2", "BP_Stalker2Character_C /Game:PersistentLevel.me2", true);
            W[ME].alive = true;
            W[ME].hp = 100.0;
            W[ME].x = 0.0;
            W[ME].y = 0.0;
            W[ME].z = 0.0;
            WD_WHC = add("whc", "WoundedHoldComponent /Game:PersistentLevel.pup.whc", false);
            WD_PROMPT_READY = true;
            WD_HEALED = 0;
            INV.clear();
            INV["Medkit"] = 2;
            itemTakeCalls = 0;
            itemGiveCalls = 0;
            PEER.sessions = 13;
            NOW = 410.0;
            SNAP.recv = 410.0;
            SNAP.x = 120.0;
            X1["L"] = "w,15,100";
            X1["RV"] = "4,0";
            ROWS["lifeGuard"]();
            x0::UIREC.clear();
            ROWS["revive"](); // populates itemSnap and suppresses revpartner when nativeReady
            bool revUiSuppressed = true;
            for (const auto &u : x0::UIREC)
                if (u.find("MSG revpartner") == 0)
                    revUiSuppressed = false;
            std::string rvBefore = TAGS["RV"]();
            if (KEYF)
                KEYF();
            ROWS["revive"](); // raw 'F' suppressed while wounded_prompt_ready
            bool rawFSuppressed = (TAGS["RV"]() == rvBefore);
            // Simulate vanilla OnRunAction consuming 1 Medkit -> emits #RV, notes heal, ack=0 refunds via item_give
            INV["Medkit"] = 1;
            IO_URGENT_LIFE = 0;
            s2m::damage::wh_on_run_test(ref_of(WD_WHC));
            std::string rvAfter = TAGS["RV"]();
            bool nativeReqSent = (rvAfter != rvBefore) && WD_HEALED == 1 && IO_URGENT_LIFE > 0;
            X1["RVA"] = rvAfter.substr(4, rvAfter.find(',') - 4) + ",0,1,100,100,0,0,0,100,0,0,snap";
            if (x0::ONTAGV.count("RVA"))
                x0::ONTAGV["RVA"](X1["RVA"], SNAP, 0);
            ROWS["revive"]();
            bool refundOnRefuse =
                (itemTakeCalls == 0 && itemGiveCalls == 1 && lastGiveSid == "Medkit" && INV["Medkit"] == 2);
            // Outer native heal band (320cm, RV.ctx == false) still warms itemSnap and triggers #RV + refund
            SNAP.x = 320.0;
            NOW = 412.0;
            SNAP.recv = 412.0;
            WD_HEALED = 0;
            itemGiveCalls = 0;
            ROWS["revive"](); // RV.ctx becomes false (>300cm), yet itemSnap stays warm up to rr+150 (450cm)
            std::string rvOuterBefore = TAGS["RV"]();
            INV["Medkit"] = 1;
            s2m::damage::wh_on_run_test(ref_of(WD_WHC));
            std::string rvOuterAfter = TAGS["RV"]();
            bool outerBandSent = (rvOuterAfter != rvOuterBefore) && WD_HEALED == 1;
            X1["RVA"] = rvOuterAfter.substr(4, rvOuterAfter.find(',') - 4) + ",0,1,100,100,0,0,0,100,0,0,snap";
            if (x0::ONTAGV.count("RVA"))
                x0::ONTAGV["RVA"](X1["RVA"], SNAP, 0);
            ROWS["revive"]();
            bool outerBandRefund = (itemGiveCalls == 1 && INV["Medkit"] == 2);
            // Modded medkit consumed (vanilla item counts unchanged) -> fallback "Medkit" + sends #RV
            NOW = 414.0;
            SNAP.recv = 414.0;
            SNAP.x = 120.0;
            WD_HEALED = 0;
            ROWS["revive"]();
            std::string rvModBefore = TAGS["RV"]();
            s2m::damage::wh_on_run_test(ref_of(WD_WHC));
            std::string rvModAfter = TAGS["RV"]();
            bool moddedFallbackSent = (rvModAfter != rvModBefore) && WD_HEALED == 1;
            // Clear pending revive seq via ack=1 before testing detour-inactive fallback
            X1["RVA"] = rvModAfter.substr(4, rvModAfter.find(',') - 4) + ",1,1,100,100,0,0,0,100,0,0,snap";
            if (x0::ONTAGV.count("RVA"))
                x0::ONTAGV["RVA"](X1["RVA"], SNAP, 0);
            ROWS["revive"]();
            // Detour inactive -> nativeReady == false -> [F] revpartner UI + key F active; peer_name overrides HOST
            NOW = 420.0;
            SNAP.recv = 420.0;
            TEST_PEER_NAME = "Sasha";
            s2m::damage::wh_detour_test_set(false);
            x0::UIREC.clear();
            ROWS["revive"]();
            bool detourFallbackUi =
                !x0::UIREC.empty() && x0::UIREC.back().find("MSG revpartner Press F to revive Sasha") == 0;
            std::string rvFbBefore = TAGS["RV"]();
            if (KEYF)
                KEYF();
            ROWS["revive"]();
            bool detourFallbackF = (TAGS["RV"]() != rvFbBefore);
            s2m::damage::wh_detour_test_set(true);
            TEST_PEER_NAME.clear();
            // Tag RX registrations & dead InteractionComponent:OnRunAction x0::hook removed
            bool deadHookGone = !WOUNDED_HOOK;
            bool tagRegs = x0::ONTAG.count("D") && x0::ONTAGV.count("L") && x0::ONTAGV.count("RV");
            WD_PROMPT_READY = false;
            ck(noTimerMsg && beingRevMsg && revDoneUi && wipeToast && beatHeld && beatKills && loadToast1 &&
                   loadDebounced && loadToast2 && revUiSuppressed && rawFSuppressed && nativeReqSent &&
                   refundOnRefuse && outerBandSent && outerBandRefund && moddedFallbackSent && detourFallbackUi &&
                   detourFallbackF && deadHookGone && tagRegs,
               "Track 10D+11D: native OnRunAction/refund, modded fallback, detour gate, peer_name, dead hook removed, "
               "toasts, on_tag");
        }

        // F7: revive keeps the down-freeze movement lock through DV.getup and
        // releases it only at damage.getup_end. A redown during the getup, or a
        // getup that never starts, must never leak the lock.
        {
            FL["lifeguard"] = x0::Val::I(1);
            FL["downfreeze"] = x0::Val::I(1);
            FL["downhold"] = x0::Val::I(1);
            FL["downcam"] = x0::Val::I(1);
            FL["downhp"] = x0::Val::F(15.0);
            FL["downsecs"] = x0::Val::F(30.0);
            FL["downdie"] = x0::Val::I(0);
            FL["reviveitem"] = x0::Val::I(1);
            FL["revwait"] = x0::Val::F(0.0);
            FL["revivehp"] = x0::Val::F(30.0);
            FL["testgod"] = x0::Val::I(0);
            ROLE = "client";
            NVIEWS = 1;
            MAXC = 1;
            HUB = false;
            PEER.state = x0::Peer::up;
            PEER.left = false;
            PEER.sessions = 41;
            PEER.id = "f7";
            SNAP.ok = true;
            SNAP.has_pos = true;
            SNAP.x = 150.0;
            SNAP.y = 0.0;
            SNAP.z = 0.0;
            X1["L"] = "a,100,100";
            X1["RV"] = "20,0";
            // Fresh pawn + movement component: earlier blocks re-add ME without one.
            ME = add("me7", "BP_Stalker2Character_C /Game:PersistentLevel.me7", true);
            meCm = add("me7.cm", "CharacterMovementComponent /Game:PersistentLevel.me7.cm", false);
            W[ME].cm = meCm;
            W[meCm].pwn = ME;
            W[meCm].mm = 1;
            W[ME].alive = true;
            W[ME].hp = 100.0;
            W[ME].uid = 7007;
            // Settle any down/getup inherited from the previous block.
            NOW = 900.0;
            SNAP.recv = 900.0;
            ROWS["lifeGuard"]();
            NOW = 905.0;
            SNAP.recv = 905.0;
            ROWS["lifeGuard"]();
            bool f7Reset = !s2m::damage::life_frozen_now() && W[meCm].mm == 1;
            // Cycle 1: revive -> locked while the stand-up plays -> unlocked at its end.
            W[ME].hp = 10.0;
            NOW = 920.0;
            SNAP.recv = 920.0;
            ROWS["lifeGuard"]();
            bool f7Down = s2m::damage::local_downed() && s2m::damage::life_frozen_now() && W[meCm].mm == 0;
            X1["RV"] = "21,0";
            NOW = 920.6;
            SNAP.recv = 920.6;
            ROWS["lifeGuard"]();
            bool f7Locked = !s2m::damage::local_downed() && s2m::damage::life_frozen_now() && W[meCm].mm == 0;
            NOW = 923.6;
            SNAP.recv = 923.6;
            ROWS["lifeGuard"]();
            bool f7Held3s = s2m::damage::life_frozen_now() && W[meCm].mm == 0;
            NOW = 924.8;
            SNAP.recv = 924.8;
            ROWS["lifeGuard"]();
            bool f7Released = !s2m::damage::life_frozen_now() && W[meCm].mm == 1;
            // Cycle 2: redown during the getup keeps the lock; the second revive
            // releases it only after its own getup ends.
            W[ME].hp = 10.0;
            NOW = 940.0;
            SNAP.recv = 940.0;
            ROWS["lifeGuard"]();
            X1["RV"] = "22,0";
            NOW = 940.6;
            SNAP.recv = 940.6;
            ROWS["lifeGuard"]();
            bool f7Up2 = !s2m::damage::local_downed() && s2m::damage::life_frozen_now();
            W[ME].hp = 10.0;
            NOW = 943.6;
            SNAP.recv = 943.6;
            ROWS["lifeGuard"]();
            bool f7RedownLocked = s2m::damage::local_downed() && s2m::damage::life_frozen_now() && W[meCm].mm == 0;
            X1["RV"] = "23,0";
            NOW = 943.7;
            SNAP.recv = 943.7;
            ROWS["lifeGuard"]();
            NOW = 948.2;
            SNAP.recv = 948.2;
            ROWS["lifeGuard"]();
            bool f7Released2 = !s2m::damage::local_downed() && !s2m::damage::life_frozen_now() && W[meCm].mm == 1;
            // Cycle 3: downhold off -> no stand-up animation -> restored at once.
            FL["downhold"] = x0::Val::I(0);
            W[ME].hp = 10.0;
            NOW = 960.0;
            SNAP.recv = 960.0;
            ROWS["lifeGuard"]();
            bool f7Down3 = s2m::damage::local_downed() && s2m::damage::life_frozen_now() && W[meCm].mm == 0;
            X1["RV"] = "24,0";
            NOW = 960.6;
            SNAP.recv = 960.6;
            ROWS["lifeGuard"]();
            bool f7SkipRestored = !s2m::damage::local_downed() && !s2m::damage::life_frozen_now() && W[meCm].mm == 1;
            FL["downhold"] = x0::Val::I(1);
            ck(f7Reset && f7Down && f7Locked && f7Held3s && f7Released && f7Up2 && f7RedownLocked && f7Released2 &&
                   f7Down3 && f7SkipRestored,
               "F7: revive holds the down-freeze movement lock through DV.getup and releases it at getup end "
               "(redown / missing-getup paths never leak)");
        }

        // Game-over reset on a pawn swap (death_watch). The helper reads the handle, so a destroyed pawn (handle set,
        // valid() false) clears GO on a host swap; a first attach and a client swap keep it.
        {
            int goTag = 0;
            x0::Ref goNone{}, goDead{};
            goDead.raw = &goTag;
            goDead.idx = 999999;
            ck(!goDead.valid(), "GO: a destroyed pawn handle reads invalid");
            ck(s2m::damage::should_clear_go_on_pawn_swap(goDead, true),
               "GO: host pawn swap over a destroyed old pawn clears GO");
            ck(!s2m::damage::should_clear_go_on_pawn_swap(goNone, true), "GO: first pawn attach keeps GO");
            ck(!s2m::damage::should_clear_go_on_pawn_swap(goDead, false), "GO: client pawn swap keeps GO");
        }

        // End to end through life_guard(): a host both-down raises game-over for the live pawn, then that pawn is
        // destroyed and a new one attached. death_watch must clear GO on the swap; reverting its call site to
        // RV.dwPawn's valid() leaves GO set and fails here.
        {
            ROLE = "host";
            NVIEWS = 2;
            MAXC = 3;
            HUB = true;
            MYPID = 0;
            FL["lifeguard"] = x0::Val::I(1);
            FL["downfreeze"] = x0::Val::I(1);
            FL["downgod"] = x0::Val::I(1);
            FL["downdie"] = x0::Val::I(1);
            FL["downhp"] = x0::Val::F(15.0);
            FL["reviveitem"] = x0::Val::I(1);
            FL["bothdie"] = x0::Val::I(1);
            FL["bothdown"] = x0::Val::I(1);
            for (int v = 0; v < 2; ++v)
            {
                PEERV[v].state = x0::Peer::up;
                PEERV[v].left = false;
                PEERV[v].id = v == 0 ? "c1" : "c2";
                PEERV[v].sessions = 1;
                SNAPV[v].ok = true;
                SNAPV[v].has_pos = true;
                SNAPV[v].x = v == 0 ? 300.0 : 400.0;
                SNAPV[v].y = 0.0;
                SNAPV[v].z = 0.0;
                SNAPV[v].pid = v + 1;
                X1V[v]["L"] = "a,100,100";
                X1V[v]["RV"] = "0,0,0";
            }
            auto new_pawn = [&](double hp) {
                int pw = add("me", "BP_Stalker2Character_C /Game:PersistentLevel.me", true);
                int cm = add("me.cm", "CharacterMovementComponent /Game:PersistentLevel.me.cm", false);
                W[pw].cm = cm;
                W[cm].pwn = pw;
                W[cm].mm = 1;
                W[pw].hp = hp;
                W[pw].mx = 100;
                W[pw].alive = true;
                W[pw].uid = 0;
                return pw;
            };
            // Time runs forward from t0 so timers set by earlier blocks cannot go backwards.
            const double t0 = 100000.0;
            auto tick = [&](double t) {
                NOW = t;
                for (int v = 0; v < 2; ++v)
                    SNAPV[v].recv = t;
                ROWS["lifeGuard"]();
            };
            ME = new_pawn(100.0);
            tick(t0); // also expires a game-over latched earlier in this run (go_watch, 60 s)
            W[ME].hp = 10.0;
            tick(t0 + 0.1); // local pawn downed
            X1V[0]["L"] = "w,15,100";
            tick(t0 + 1.0);
            X1V[1]["L"] = "w,15,100";
            bool goRaised = false;
            for (double t = t0 + 1.1; t <= t0 + 4.0 && !goRaised; t += 0.1)
            {
                tick(t);
                goRaised = !TAGS["GO"]().empty();
            }
            ck(goRaised && s2m::damage::go_latched() && s2m::damage::go_until() > NOW,
               "GO: a host both-down raises game-over and latches GO.latched/GO.until for the live pawn");
            const int oldMe = ME;
            W[oldMe].live = false;
            W[W[oldMe].cm].live = false;
            ck(!ref_of(oldMe).valid(), "GO: the destroyed old pawn handle reads invalid");
            ME = new_pawn(100.0);
            tick(NOW + 0.1);
            ck(goRaised && TAGS["GO"]().empty() && !s2m::damage::go_latched() && s2m::damage::go_until() == 0.0,
               "GO: host pawn swap after a game-over clears GO.txt, GO.latched and GO.until");
        }

        // Downed hitshield: 36-bit clock wraparound, load-before-clock preemption, uid bounds, dd_detour &
        // dd_apply_seh.
        {
            s2m::hitshield::Shield sh;
            ck(!sh.arm_at(0u, 1000ull), "hitshield: rejects uid=0 in arm");
            ck(!sh.arm_at(s2m::hitshield::kUidLimit, 1000ull), "hitshield: rejects uid >= 0x8000000 in arm");
            ck(!sh.blocks_at(0u, 1000ull), "hitshield: rejects uid=0 in blocks");
            ck(!sh.blocks_at(s2m::hitshield::kUidLimit, 1000ull), "hitshield: rejects uid >= 0x8000000 in blocks");
            ck(!sh.blocks_at(42u, 1000ull), "hitshield: unarmed returns false");

            // Normal lease + both dd_detour and dd_apply_seh block paths.
            ck(sh.arm_at(42u, 10000ull), "hitshield: arm valid uid");
            auto dd_detour_sim = [&](uint32_t entUid, uint64_t nowMs) { return sh.blocks_at(entUid, nowMs); };
            auto dd_apply_seh_sim = [&](uint32_t entUid, uint64_t nowMs) { return sh.blocks_at(entUid, nowMs); };
            ck(dd_detour_sim(42u, 10050ull), "hitshield: dd_detour blocks shielded uid within lease");
            ck(dd_apply_seh_sim(42u, 11499ull), "hitshield: dd_apply_seh blocks shielded uid right before expiry");
            ck(!dd_detour_sim(43u, 10050ull), "hitshield: other uid not blocked");
            ck(!dd_apply_seh_sim(42u, 11500ull), "hitshield: expires cleanly at lease boundary");
            ck(sh.blocked_count() == 2u, "hitshield: blocked counter tracks both hook paths");

            // 36-bit wraparound (near 2^36 ms, ~2.17 years; 32-bit truncation would mis-compare here).
            sh.reset_for_test();
            const uint64_t nearWrap = s2m::hitshield::kClockMask - 15ull; // 0xFFFFFFFF0
            ck(sh.arm_at(77u, nearWrap, 1500), "hitshield: arm across 36-bit wraparound");
            ck(sh.blocks_at(77u, nearWrap + 5ull), "hitshield: blocks before 36-bit wrap");
            ck(sh.blocks_at(77u, (nearWrap + 1499ull) & s2m::hitshield::kClockMask),
               "hitshield: blocks after 36-bit wrap");
            ck(!sh.blocks_at(77u, (nearWrap + 1500ull) & s2m::hitshield::kClockMask),
               "hitshield: expires after 36-bit wrap");
            // Above 32-bit boundary: expire at (1<<32)+500 vs now at (1<<32)+200 must block, while now at 200 must NOT.
            const uint64_t hi32 = 0x100000000ull;
            ck(sh.arm_at(77u, hi32 + 100ull, 1000), "hitshield: arm above 32-bit boundary");
            ck(sh.blocks_at(77u, hi32 + 500ull), "hitshield: blocks at matching 36-bit epoch");
            ck(!sh.blocks_at(77u, 500ull), "hitshield: 36-bit clock distinguishes epochs 2^32 ms apart");

            // Preemption order proof: blocks_with_clock MUST load state_ BEFORE calling clockFn().
            // If clockFn() ran first and a thread was preempted while game thread armed a new lease at T+3000,
            // stale now=T would see rem=(T+4500)-T=4500 > lease+250 and falsely miss!
            sh.reset_for_test();
            bool clockRanWhenUnarmed = false;
            const bool preemptUnarmed = sh.blocks_with_clock(99u, [&]() noexcept {
                clockRanWhenUnarmed = true;
                sh.arm_at(99u, 5000ull, 1500);
                return 2000ull;
            });
            ck(!clockRanWhenUnarmed && !preemptUnarmed,
               "hitshield: load-before-clock fast-paths unarmed without calling clock");

            // Also prove armed state: if clockFn runs AFTER load, re-arming inside clockFn does not affect the
            // already-loaded state (so rem uses the pre-loaded expire=2500 against now=2000 -> blocked).
            sh.reset_for_test();
            sh.arm_at(99u, 1000ull, 1500); // expire = 2500
            const bool loadedFirst = sh.blocks_with_clock(99u, [&]() noexcept {
                sh.arm_at(99u, 6000ull, 1500); // expire = 7500; if load happened AFTER clockFn, rem=5500 -> false!
                return 2000ull;
            });
            ck(loadedFirst, "hitshield: state load strictly precedes clock sample under preemption");
            sh.clear();
            ck(!sh.blocks_at(99u, 6100ull), "hitshield: clear immediately disarms");
        }

        // Post-revive immunity gate (s2n_stimm.h + real data/revive_immune.tsv + ty=63 bitmask).
        {
            std::vector<x0::TsvRow> rows;
            std::string err;
            ck(x0::data_tsv("revive_immune.tsv", rows, &err) && !rows.empty(),
               "stimm: data/revive_immune.tsv loads via data_tsv");

            s2n_stimm::Gate gate;
            const size_t nLoaded = gate.load_tsv(rows);
            ck(nLoaded >= 40 && gate.is_loaded(), "stimm: loads real revive_immune.tsv pairs into 2 KB mask");
            ck(gate.load_tsv(rows) == 0, "stimm: one-shot immutable load refuses duplicate reload");

            ck(!gate.blocks(2, 6, 1000), "stimm: unarmed gate does not block");
            ck(gate.arm_for(3000, 1000), "stimm: arms expire release-store");
            ck(gate.blocks(2, 6, 1500), "stimm: blocks Bullet/Strike during window");
            ck(gate.blocks(17, 4, 1500), "stimm: blocks Radiation/Radiation during window");
            ck(gate.blocks(19, 10, 1500), "stimm: blocks Bleeding/Bleeding during window");
            ck(!gate.blocks(20, 9, 1500), "stimm: excludes Emission");
            ck(!gate.blocks(44, 0, 1500), "stimm: excludes Water");
            ck(!gate.blocks(45, 7, 1500), "stimm: excludes Fall");
            ck(!gate.blocks(46, 6, 1500), "stimm: excludes StealthKill");
            ck(!gate.blocks(56, 13, 1500), "stimm: excludes Darkness");
            ck(!gate.blocks(22, 11, 1500), "stimm: excludes Hunger");
            ck(!gate.blocks(2, 6, 4000), "stimm: stops blocking at exact expire boundary");
            ck(gate.blocked_count() == 3u && gate.passed_count() == 6u,
               "stimm: atomic counters track blocked and passed hits");

            // ty=63 high-bit mask + out-of-range rejection.
            gate.reset_for_test();
            std::vector<x0::TsvRow> customRows;
            customRows.push_back({{"255", "63"}, "ii", 'i', "1"});
            customRows.push_back({{"255", "64"}, "ii", 'i', "1"});
            customRows.push_back({{"256", "1"}, "ii", 'i', "1"});
            customRows.push_back({{"5", "10"}, "ii", 'i', "2"});
            ck(gate.load_tsv(customRows) == 1u, "stimm: accepts (255,63) and rejects ty>=64, src>=256, v>1");
            gate.arm_until(5000);
            ck(gate.blocks(255, 63, 4999), "stimm: ty=63 high bit blocks without 32-bit shift truncation");
            ck(!gate.blocks(255, 64, 4999), "stimm: ty=64 safely rejected in blocks");
            ck(!gate.blocks(255, 31, 4999), "stimm: ty=63 does not alias ty=31");
        }

        // Downed DoT table parser + 5 Hz throttle (s2m_damage_dot_logic.h + real data/revive_dot.tsv).
        {
            std::vector<x0::TsvRow> rows;
            std::string err;
            ck(x0::data_tsv("revive_dot.tsv", rows, &err) && !rows.empty(),
               "downdot: data/revive_dot.tsv loads via data_tsv");
            const auto rules = s2m_dot::parse_tsv(rows);
            ck(rules.size() == 2u && rules[0].id == "bleed" && rules[1].id == "rad",
               "downdot: parses real bleed and rad rules from revive_dot.tsv");
            ck(s2m_dot::should_clamp(rules[0], 0.5) && !s2m_dot::should_clamp(rules[0], 0.0),
               "downdot: bleed rule triggers above from threshold");
            ck(s2m_dot::should_clamp(rules[1], 30.0) && !s2m_dot::should_clamp(rules[1], 10.0),
               "downdot: rad rule triggers at/above 25 and leaves 10 untouched");

            // Validation: reject to >= from, to < 0, locale comma, trailing junk.
            std::vector<x0::TsvRow> badRows;
            badRows.push_back({{"eq", "get"}, "ss", 's', "GetBleeding"});
            badRows.push_back({{"eq", "set"}, "ss", 's', "ForceSetBleeding"});
            badRows.push_back({{"eq", "param"}, "ss", 's', "Bleeding"});
            badRows.push_back({{"eq", "from"}, "ss", 'f', "10.0"});
            badRows.push_back({{"eq", "to"}, "ss", 'f', "10.0"});
            badRows.push_back({{"neg", "get"}, "ss", 's', "GetBleeding"});
            badRows.push_back({{"neg", "set"}, "ss", 's', "ForceSetBleeding"});
            badRows.push_back({{"neg", "param"}, "ss", 's', "Bleeding"});
            badRows.push_back({{"neg", "from"}, "ss", 'f', "5.0"});
            badRows.push_back({{"neg", "to"}, "ss", 'f', "-1.0"});
            badRows.push_back({{"loc", "get"}, "ss", 's', "GetRadiation"});
            badRows.push_back({{"loc", "set"}, "ss", 's', "ForceSetRadiation"});
            badRows.push_back({{"loc", "param"}, "ss", 's', "Radiation"});
            badRows.push_back({{"loc", "from"}, "ss", 'f', "10,5"});
            badRows.push_back({{"loc", "to"}, "ss", 'f', "1.0"});
            badRows.push_back({{"junk", "get"}, "ss", 's', "GetRadiation"});
            badRows.push_back({{"junk", "set"}, "ss", 's', "ForceSetRadiation"});
            badRows.push_back({{"junk", "param"}, "ss", 's', "Radiation"});
            badRows.push_back({{"junk", "from"}, "ss", 'f', "10.0abc"});
            badRows.push_back({{"junk", "to"}, "ss", 'f', "0.0"});
            ck(s2m_dot::parse_tsv(badRows).empty(),
               "downdot: rejects to>=from, to<0, locale comma, and trailing-junk tokens");

            s2m_dot::DotThrottle thr;
            ck(!thr.due(10.0, false), "downdot: inactive does not poll");
            ck(thr.due(10.0, true), "downdot: immediate poll on downed state entry");
            ck(!thr.due(10.1, true), "downdot: throttled under 200 ms");
            ck(!thr.due(10.19, true), "downdot: still throttled at 190 ms");
            ck(thr.due(10.2, true), "downdot: fires again at 200 ms");
            ck(!thr.due(10.25, false), "downdot: leaving downed resets entry edge");
            ck(thr.due(10.26, true), "downdot: re-entering downed fires immediately");
            ck(FL["downdot"].integer() == 1 && FL["lsrad"].integer() == 1,
               "flags: downdot=1 and lsrad=1 present in data/flags.tsv");
        }

        // Wired end-to-end life_guard() integration: downed arms hitshield + runs 5 Hz downdot clamp;
        // stand-up clears hitshield and arms post-revive stimm gate; lifeguard=0 disarms both.
        {
            s2m::hitshield::g_shield.reset_for_test();
            s2n_stimm::g_gate.reset_for_test();
            ROLE = "client";
            NVIEWS = 1;
            HUB = false;
            PEER.state = x0::Peer::up;
            PEER.sessions = 1;
            SNAP.ok = true;
            NOW = 500.0;
            SNAP.recv = NOW;
            FL["lifeguard"] = x0::Val::I(1);
            FL["downdot"] = x0::Val::I(1);
            FL["downhp"] = x0::Val::I(5);
            FL["downsecs"] = x0::Val::I(300);
            FL["downfreeze"] = x0::Val::I(0);
            FL["downgod"] = x0::Val::I(0);
            FL["testgod"] = x0::Val::I(0);
            FL["reviveitem"] = x0::Val::I(1);
            FL["reviveheal"] = x0::Val::I(0);
            FL["revivehp"] = x0::Val::I(30);
            FL["bothdown"] = x0::Val::I(0);
            ME = add("me_down", "BP_Stalker2Character_C /Game:PersistentLevel.me_down", true);
            W[ME].uid = 7711;
            W[ME].hp = 100.0;
            W[ME].mx = 100.0;
            W[ME].alive = true;
            W[ME].bleed = 0.0;
            W[ME].rad = 0.0;
            FL["lifeguard"] = x0::Val::I(0);
            ROWS["lifeGuard"]();
            FL["lifeguard"] = x0::Val::I(1);
            ROWS["lifeGuard"]();
            ck(!s2m::hitshield::g_shield.blocks(7711u), "wired_life: hitshield unarmed while standing");

            // Drop into downed state with bleeding + radiation above revive_dot.tsv thresholds.
            W[ME].hp = 2.0;
            W[ME].bleed = 0.5;
            W[ME].rad = 45.0;
            NOW = 501.0;
            SNAP.recv = NOW;
            ROWS["lifeGuard"]();
            ck(s2m::hitshield::g_shield.blocks(7711u), "wired_life: downed entry arms global hitshield for pawn uid");
            ck(W[ME].bleed == 0.0 && W[ME].rad == 10.0,
               "wired_life: downed entry immediately clamps bleed (0.5->0) and rad (45->10) via revive_dot.tsv");

            // 100 ms later (< 200 ms): throttled, rad spike not clamped yet; hitshield stays armed.
            W[ME].rad = 40.0;
            NOW = 501.10;
            SNAP.recv = NOW;
            ROWS["lifeGuard"]();
            ck(W[ME].rad == 40.0, "wired_life: downdot throttles under 200 ms");
            ck(s2m::hitshield::g_shield.blocks(7711u), "wired_life: hitshield stays armed while downed");

            // 210 ms after entry (>= 200 ms): 5 Hz poll clamps rad back to 10.0.
            NOW = 501.21;
            SNAP.recv = NOW;
            ROWS["lifeGuard"]();
            ck(W[ME].rad == 10.0, "wired_life: downdot clamps again after 200 ms");

            // Stand up (no_peer path): clears hitshield and arms post-revive stimm immunity gate.
            PEER.state = x0::Peer::none;
            NOW = 502.0;
            ROWS["lifeGuard"]();
            ck(!s2m::hitshield::g_shield.blocks(7711u), "wired_life: stand-up clears global hitshield");
            ck(s2n_stimm::g_gate.is_loaded() && s2n_stimm::g_gate.blocks_now(2, 6),
               "wired_life: stand-up loads revive_immune.tsv and arms stimm gate for Bullet/Strike");
            ck(!s2n_stimm::g_gate.blocks_now(20, 9), "wired_life: armed stimm gate still excludes Emission (20,9)");

            // Disabling lifeguard clears both shield and stimm gate.
            FL["lifeguard"] = x0::Val::I(0);
            NOW = 502.1;
            ROWS["lifeGuard"]();
            ck(!s2n_stimm::g_gate.blocks_now(2, 6), "wired_life: lifeguard=0 disarms stimm gate");
            s2m::hitshield::g_shield.reset_for_test();
            s2n_stimm::g_gate.reset_for_test();
        }

        // Hand-off latch from the #ND emitter to the flinch tick.
        {
            using namespace s2m::damage;
            NdFlinchLatch L;
            NdFlinchHit h;
            ck(!L.take(0, h), "nd_latch: an empty latch gives nothing");
            L.note(0, 7, 4.0, "head");
            L.note(0, 8, 9.0, "spine_01");
            L.note(0, 9, 3.0, "hand_l");
            ck(L.take(0, h) && h.atk == 8 && h.dmg == 9.0 && std::string(h.bone) == "spine_01",
               "nd_latch: the biggest new hit wins while one is pending");
            ck(!L.take(0, h), "nd_latch: a taken hit is not replayed");
            L.note(1, 1, 2.0, "calf_l");
            L.note(2, 2, 3.0, nullptr);
            ck(L.take(2, h) && h.atk == 2 && h.bone[0] == 0 && L.take(1, h) && h.atk == 1 && !L.take(1, h),
               "nd_latch: views are independent and a null bone is empty");
            L.note(0, 1, 5.0, "a");
            L.note(0, 2, 5.0, "b");
            ck(L.take(0, h) && h.atk == 2, "nd_latch: an equal hit replaces the pending one");
            L.note(NdFlinchLatch::kViews, 1, 9.0, "x");
            L.note(-1, 1, 9.0, "x");
            ck(!L.take(NdFlinchLatch::kViews, h) && !L.take(-1, h), "nd_latch: out-of-range views are ignored");
            L.note(0, 1, 1.0, std::string(100, 'a').c_str());
            ck(L.take(0, h) && std::strlen(h.bone) == sizeof h.bone - 1, "nd_latch: a long bone is cut to fit");
        }

        // Peer-down notice edge logic.
        {
            using s2m::damage::PeerDownNotice;
            PeerDownNotice n;
            ck(!n.step(true, false, true, false, 0.0), "peer_notice: an up peer raises nothing");
            ck(n.step(true, true, true, false, 1.0), "peer_notice: first sample already down raises once");
            ck(!n.step(true, true, true, false, 1.1) && !n.step(true, true, true, false, 1.5),
               "peer_notice: staying down raises nothing more");
            ck(!n.step(false, false, true, false, 1.6) && !n.step(true, true, true, false, 1.7),
               "peer_notice: an unknown sample neither clears nor re-raises");
            n.step(true, false, true, false, 2.0);
            ck(!n.step(true, true, true, false, 3.0), "peer_notice: a down/up/down flap inside the cooldown is silent");
            n.step(true, false, true, false, 4.0);
            ck(n.step(true, true, true, false, 12.0), "peer_notice: a new down edge after the cooldown raises again");
            PeerDownNotice shown;
            ck(!shown.step(true, true, true, true, 0.0) && !shown.step(true, true, true, false, 0.1),
               "peer_notice: an edge another banner already names is spent, not raised later");
            PeerDownNotice w;
            ck(!w.step(true, true, false, false, 0.0) && !w.step(true, true, false, false, 2.9) &&
                   w.step(true, true, false, false, 3.0),
               "peer_notice: waits 3 s for name and position, then raises with fallbacks");
            PeerDownNotice w2;
            w2.step(true, true, false, false, 0.0);
            ck(w2.step(true, true, true, false, 0.5), "peer_notice: name arrival releases the wait early");
            PeerDownNotice w3;
            w3.step(true, true, false, false, 0.0);
            w3.step(true, false, false, false, 1.0);
            ck(!w3.step(true, false, true, false, 4.0), "peer_notice: a revive during the wait raises nothing");
            n.reset();
            ck(n.step(true, true, true, false, 0.0), "peer_notice: reset forgets the cooldown");
        }

        // Hold-to-rescue hold logic.
        {
            using s2m::damage::RescueHold;
            using Act = RescueHold::Act;
            RescueHold r;
            ck(r.step(false, true, 0.0).act == Act::none, "rescue_hold: idle raises nothing");
            RescueHold::Out o = r.step(true, true, 1.0);
            ck(o.act == Act::progress && o.remaining == 5, "rescue_hold: a hold starts at 5 s");
            int fires = 0, progress = 1;
            double fireAt = -1;
            for (int i = 1; i <= 80; ++i)
            {
                const double t = 1.0 + i * 0.1;
                o = r.step(true, true, t);
                if (o.act == Act::fire)
                {
                    ++fires;
                    fireAt = t;
                }
                else if (o.act == Act::progress)
                    ++progress;
            }
            ck(fires == 1 && fireAt > 5.99 && fireAt < 6.11 && progress == 5,
               "rescue_hold: one move after 5 s, one progress line per whole second");
            ck(r.step(false, true, 9.0).act == Act::none && r.step(true, true, 9.1).act == Act::progress,
               "rescue_hold: releasing re-arms the hold");

            RescueHold h2;
            for (int i = 0; i <= 10; ++i)
                h2.step(true, true, i * 0.1);
            o = h2.step(true, true, 1.7);
            ck(o.act == Act::progress && o.remaining == 5, "rescue_hold: a gap over 0.5 s restarts the count");
            fires = 0;
            for (int i = 1; i <= 49; ++i)
                fires += h2.step(true, true, 1.7 + i * 0.1).act == Act::fire;
            ck(fires == 0 && h2.step(true, true, 6.7).act == Act::fire,
               "rescue_hold: after a stall the move needs a fresh 5 s");

            RescueHold h3;
            h3.step(true, false, 0.0);
            ck(h3.step(true, true, 0.1).act == Act::none, "rescue_hold: a blocked hold stays spent until release");
            h3.step(false, true, 0.2);
            ck(h3.step(true, true, 0.3).act == Act::progress, "rescue_hold: release after a blocked hold re-arms");

            RescueHold h4;
            h4.step(true, true, 0.0);
            ck(h4.step(true, false, 1.0).act == Act::clear, "rescue_hold: becoming blocked clears the progress line");

            RescueHold h5;
            double t = 0;
            while (h5.step(true, true, t).act != Act::fire)
                t += 0.1;
            h5.moved(t);
            h5.step(false, true, t + 0.1);
            ck(h5.step(true, true, t + 1.0).act == Act::cooling, "rescue_hold: a hold inside the cooldown is refused");
            ck(h5.step(true, true, t + 1.1).act == Act::none, "rescue_hold: a refused hold stays spent");
            h5.step(false, true, t + 2.0);
            ck(h5.step(true, true, t + RescueHold::kCooldown + 0.1).act == Act::progress,
               "rescue_hold: after the cooldown the hold starts again");

            RescueHold h6;
            t = 0;
            while (h6.step(true, true, t).act != Act::fire)
                t += 0.1;
            h6.step(false, true, t + 0.1);
            ck(h6.step(true, true, t + 0.2).act == Act::progress, "rescue_hold: a move that failed has no cooldown");
        }

        // Unkillable-flag schedule.
        {
            using s2m::damage::GodKeep;
            GodKeep g;
            g.begin(100.0);
            ck(!g.due(100.5) && g.due(101.0), "god_keep: first check one second after a new hold");
            ck(!g.should_read(105.0) && g.should_read(110.0), "god_keep: no raw read before the pawn settles for 10 s");
            int sets = 0;
            for (int t = 101; t <= 129; ++t)
                sets += g.judge(t, 1) ? 1 : 0;
            ck(sets == 29, "god_keep: re-set every second inside the 30 s window even while the flag reads set");
            sets = 0;
            for (int t = 131; t <= 158; t += 5)
                sets += g.judge(t, 1) ? 1 : 0;
            ck(sets == 0, "god_keep: a flag that reads set is left alone after the window");
            ck(g.judge(160.0, 1), "god_keep: ...but re-set unconditionally every 30 s");

            GodKeep l;
            l.begin(0.0);
            bool allSet = true;
            for (int i = 0; i < 40; ++i)
                allSet = l.judge(12.0 + i, 0) && allSet;
            ck(allSet && !l.pollOff && l.lost == 40,
               "god_keep: a clear flag is re-set at the next due tick, never latched");
            ck(l.due(12.0 + 39 + 1.0) && !l.due(12.0 + 39 + 0.5), "god_keep: a loss is re-checked after 1 s");

            GodKeep u;
            u.begin(0.0);
            for (int i = 0; i < 5; ++i)
                u.judge(10.0 + i, -1);
            ck(!u.pollOff, "god_keep: five unreadable samples shortly after a hold do not latch");
            for (int i = 5; i < 25; ++i)
                u.judge(10.0 + i, -1);
            ck(u.pollOff && !u.should_read(100.0), "god_keep: unreadable on a settled pawn for 20 s stops the reads");
            ck(u.judge(90.0, GodKeep::kNotRead) && !u.judge(95.0, GodKeep::kNotRead),
               "god_keep: a latched monitor still re-sets at a low rate");
            u.begin(200.0);
            ck(!u.pollOff && u.should_read(210.0), "god_keep: a new hold, pawn or load re-enables the reads");

            GodKeep m;
            m.begin(0.0);
            for (int i = 0; i < 5; ++i)
                m.judge(10.0 + i, -1);
            m.judge(15.0, 1);
            for (int i = 0; i < 5; ++i)
                m.judge(16.0 + i, -1);
            ck(!m.pollOff, "god_keep: a readable sample resets the unreadable streak");
        }

        // Wired: NPC hits latched by the #ND emitter flinch the view's puppet once, from the attacker's position.
        {
            ROLE = "host";
            NVIEWS = 1;
            MAXC = 1;
            HUB = false;
            FL["pahitnd"] = x0::Val::I(1);
            const int npc = add("nd_npc", "BP_AI_Human_C /Game:PersistentLevel.nd_npc", true);
            W[npc].uid = 4242;
            W[npc].x = 500.0;
            W[npc].y = -300.0;
            FLINCH.clear();
            s2m_damage_nd_hit(0, 4242, 5.0, "head");
            s2m_damage_nd_hit(0, 4242, 9.0, "spine_01");
            s2m_damage_nd_hit(1, 4242, 2.0, "calf_l");
            NOW = 200000.0;
            ROWS["ff"]();
            ck(FLINCH.size() == 2 && FLINCH[0].view == 0 && FLINCH[0].dmg == 9.0 && FLINCH[0].bone == "spine_01" &&
                   FLINCH[0].x == 500.0 && FLINCH[0].y == -300.0 && FLINCH[1].view == 1 && FLINCH[1].dmg == 2.0,
               "nd_flinch: one flinch per view from the attacker position, biggest pending hit, bone kept");
            NOW += 0.1;
            ROWS["ff"]();
            ROWS["ff"]();
            ck(FLINCH.size() == 2, "nd_flinch: a hit the emitter keeps re-sending flinches only once");
            FLINCH.clear();
            s2m_damage_nd_hit(0, 9999, 9.0, "head");
            s2m_damage_nd_hit(1, 0, 9.0, "head");
            ROWS["ff"]();
            ck(FLINCH.empty(), "nd_flinch: no flinch when the attacker is gone or unknown");
            FL["pahitnd"] = x0::Val::I(0);
            s2m_damage_nd_hit(0, 4242, 9.0, "head");
            ROWS["ff"]();
            FL["pahitnd"] = x0::Val::I(1);
            ROWS["ff"]();
            ck(FLINCH.empty(), "nd_flinch: the kill switch drops hits instead of queueing them");
            ROLE = "client";
            s2m_damage_nd_hit(0, 4242, 9.0, "head");
            ROWS["ff"]();
            ck(FLINCH.empty(), "nd_flinch: only the host plays it");
            ROLE = "host";
            W[npc].live = false;
        }

        // Wired: unkillable-flag monitor on the testgod path.
        {
            ROLE = "client";
            NVIEWS = 1;
            MAXC = 1;
            HUB = false;
            PEER.state = x0::Peer::up;
            PEER.sessions = 1;
            SNAP.ok = true;
            FL["lifeguard"] = x0::Val::I(0);
            FL["testgod"] = x0::Val::I(1);
            auto fresh_pawn = [&] {
                ME = add("gk_me", "BP_Stalker2Character_C /Game:PersistentLevel.gk_me", true);
                W[ME].uid = 9100 + (int)W.size();
                W[ME].hp = W[ME].mx = 100.0;
                W[ME].alive = true;
            };
            double t = 300000.0;
            auto run = [&](double secs) {
                for (const double end = t + secs; t < end; t += 0.1)
                {
                    NOW = t;
                    SNAP.recv = NOW;
                    ROWS["testGod"]();
                    ROWS["lifeGuard"]();
                }
            };
            fresh_pawn();
            GODSETS = 0;
            GODBITS = 2;
            GODBITS_READS = 0;
            run(0.5);
            ck(GODSETS == 1, "god_keep: testgod takes the flag once");
            run(40.0);
            ck(GODSETS >= 26 && GODSETS <= 33, "god_keep: re-set about once a second in the first 30 s");
            const int afterWindow = GODSETS;
            run(20.0);
            ck(GODSETS - afterWindow <= 1, "god_keep: a flag that reads set is re-set only every 30 s afterwards");
            ck(GODBITS_READS > 0, "god_keep: the flag is read back on a settled pawn");

            GODBITS = 0;
            int sets0 = GODSETS, reads0 = GODBITS_READS;
            run(14.0);
            ck(GODSETS - sets0 >= 8 && GODBITS_READS - reads0 >= 8,
               "god_keep: a flag that reads clear is re-set every second and keeps being read");
            GODBITS = 2;
            run(8.0);

            // Unreadable field: reads stop only after a sustained run on a settled pawn.
            fresh_pawn();
            GODBITS = -1;
            reads0 = GODBITS_READS;
            run(9.0);
            ck(GODBITS_READS == reads0, "god_keep: no raw reads before the new pawn settles");
            run(16.0);
            ck(GODBITS_READS - reads0 >= 5, "god_keep: a few unreadable samples shortly after the pawn do not latch");
            run(20.0);
            reads0 = GODBITS_READS;
            sets0 = GODSETS;
            run(70.0);
            ck(GODBITS_READS == reads0, "god_keep: sustained unreadable samples on a settled pawn stop the reads");
            ck(GODSETS - sets0 >= 2, "god_keep: the flag is still re-set at a low rate while reads fail");
            ++LOADBEGINS;
            reads0 = GODBITS_READS;
            run(12.0);
            ck(GODBITS_READS > reads0, "god_keep: a load begin re-enables the reads");
            GODBITS = -1;
            run(60.0);
            reads0 = GODBITS_READS;
            run(10.0);
            ck(GODBITS_READS == reads0, "god_keep: unreadable again, latched again");
            ++x0::W_EPOCH;
            run(12.0);
            ck(GODBITS_READS > reads0, "god_keep: a world epoch change re-enables the reads");
            GODBITS = -1;
            run(60.0);
            reads0 = GODBITS_READS;
            fresh_pawn();
            run(12.0);
            ck(GODBITS_READS > reads0, "god_keep: a pawn change re-enables the reads");
            GODBITS = 2;
            FL["testgod"] = x0::Val::I(0);
            run(1.0);
        }

        // Wired: a peer that goes down is announced once per down edge, except where the revpartner banner already
        // names it, and never with a single peer.
        {
            auto toasts = [&](const char *id) {
                int n = 0;
                for (const std::string &u : x0::UIREC)
                    n += u.find(std::string("MSG ") + id + " ") == 0;
                return n;
            };
            ROLE = "host";
            NVIEWS = 3;
            MAXC = 3;
            HUB = true;
            MYPID = 0;
            FL["lifeguard"] = x0::Val::I(1);
            FL["testgod"] = x0::Val::I(0);
            FL["reviveitem"] = x0::Val::I(1);
            FL["revmsg"] = x0::Val::I(1);
            FL["reviveradius"] = x0::Val::F(300.0);
            FL["downhp"] = x0::Val::I(5);
            FL["downfreeze"] = x0::Val::I(0);
            FL["downgod"] = x0::Val::I(0);
            FL["bothdown"] = x0::Val::I(0);
            FL["bothdie"] = x0::Val::I(0);
            for (int v = 0; v < 3; ++v)
            {
                PEERV[v].state = x0::Peer::up;
                PEERV[v].left = false;
                PEERV[v].id = "pn" + std::to_string(v);
                PEERV[v].sessions = 1;
                SNAPV[v].ok = true;
                SNAPV[v].has_pos = true;
                SNAPV[v].x = v == 0 ? 300.0 : v == 1 ? 400.0 : 900.0;
                SNAPV[v].y = 0.0;
                SNAPV[v].z = 0.0;
                SNAPV[v].pid = v + 1;
                X1V[v]["L"] = "a,100,100";
                X1V[v]["RV"] = "0,0,0";
                TEST_PEER_NAME_V[v].clear();
            }
            TEST_PEER_NAME.clear();
            ME = add("pn_me", "BP_Stalker2Character_C /Game:PersistentLevel.pn_me", true);
            W[ME].x = W[ME].y = W[ME].z = 0.0;
            W[ME].hp = W[ME].mx = 100.0;
            W[ME].alive = true;
            W[ME].uid = 0;
            double t = 400000.0;
            auto tick = [&](double secs) {
                for (const double end = t + secs; t < end; t += 0.1)
                {
                    NOW = t;
                    for (int v = 0; v < 3; ++v)
                        SNAPV[v].recv = t;
                    ROWS["lifeGuard"]();
                    ROWS["revive"]();
                }
            };
            x0::UIREC.clear();
            tick(1.0);
            ck(toasts("revpeerdown0") + toasts("revpeerdown1") + toasts("revpeerdown2") == 0,
               "peer_notice: nobody down, no toast");
            // The closest downed peer is already named by the revpartner banner.
            TEST_PEER_NAME_V[1] = "Wolf";
            X1V[1]["L"] = "w,15,100";
            tick(2.0);
            ck(toasts("revpeerdown1") == 0 && toasts("revpartner") >= 1,
               "peer_notice: the peer the revpartner banner names gets no second line");

            // A second downed peer is not named by it: announced once, after its name or the 3 s fallback.
            X1V[2]["L"] = "w,15,100";
            tick(2.0);
            ck(toasts("revpeerdown2") == 0, "peer_notice: waits for the peer's name before raising");
            tick(1.5);
            ck(toasts("revpeerdown2") == 1 &&
                   std::any_of(x0::UIREC.begin(), x0::UIREC.end(),
                               [](const std::string &u) {
                                   return u == "MSG revpeerdown2 PLAYER 3 is down! Revive with F + medkit (9 m) 6";
                               }),
               "peer_notice: a non-closest peer going down raises one toast with the fallback name and distance");

            // Flap inside the cooldown stays silent.
            X1V[2]["L"] = "a,100,100";
            tick(0.5);
            X1V[2]["L"] = "w,15,100";
            tick(4.0);
            ck(toasts("revpeerdown2") == 1, "peer_notice: down, up, down inside the cooldown is silent");
            tick(10.0);
            ck(toasts("revpeerdown2") == 1, "peer_notice: staying down does not repeat the toast");

            // A new session resets the slot: the peer that is still down is announced again.
            x0::UIREC.clear();
            PEERV[2].sessions = 2;
            tick(4.0);
            ck(toasts("revpeerdown2") == 1, "peer_notice: a new peer session announces a peer that is still down");

            // One peer only: the existing banner stands alone.
            NVIEWS = 1;
            MAXC = 1;
            HUB = false;
            x0::UIREC.clear();
            PEERV[0].sessions = 7;
            X1V[0]["L"] = "w,15,100";
            tick(5.0);
            ck(toasts("revpeerdown0") == 0 && toasts("revpartner") >= 1,
               "peer_notice: with one peer only the revpartner banner shows");

            // With the local player down nothing else names the peers, so every downed peer is announced.
            NVIEWS = 3;
            MAXC = 3;
            HUB = true;
            x0::UIREC.clear();
            X1V[0]["L"] = "a,100,100";
            X1V[1]["L"] = "a,100,100";
            X1V[2]["L"] = "a,100,100";
            tick(1.0);
            W[ME].hp = 2.0;
            tick(1.0);
            ck(s2m::damage::local_downed(), "peer_notice: local player is down for the next case");
            PEERV[1].sessions = 5;
            tick(0.5);
            X1V[1]["L"] = "w,15,100";
            tick(4.0);
            ck(toasts("revpeerdown1") == 1, "peer_notice: a downed local player still sees the peer-down toast");
            ck(std::any_of(x0::UIREC.begin(), x0::UIREC.end(),
                           [](const std::string &u) {
                               return u.rfind("MSG revpeerdown1 ", 0) == 0 &&
                                      u.find("is down too") != std::string::npos &&
                                      u.find("Revive") == std::string::npos;
                           }),
               "peer_notice: a downed local player is not told to revive the peer");
        }

        // Wired: hold HOME while downed to be moved beside the nearest standing peer.
        {
            ROLE = "client";
            NVIEWS = 1;
            MAXC = 1;
            HUB = false;
            MYPID = 1;
            PEER.state = x0::Peer::up;
            PEER.left = false;
            PEER.sessions = 11;
            PEER.id = "rescue_p";
            SNAP.ok = true;
            SNAP.has_pos = true;
            SNAP.x = 1500.0;
            SNAP.y = 0.0;
            SNAP.z = 20.0;
            SNAP.yaw = 90.0;
            X1["L"] = "a,100,100";
            FL["lifeguard"] = x0::Val::I(1);
            FL["testgod"] = x0::Val::I(0);
            FL["downrescue"] = x0::Val::I(1);
            FL["downhp"] = x0::Val::I(5);
            FL["downsecs"] = x0::Val::I(3000);
            FL["downfreeze"] = x0::Val::I(1);
            FL["downgod"] = x0::Val::I(0);
            FL["revmsg"] = x0::Val::I(1);
            FL["reviveitem"] = x0::Val::I(1);
            FL["tpfloor"] = x0::Val::I(0);
            FL["bothdown"] = x0::Val::I(0);
            FL["bothdie"] = x0::Val::I(0);
            FL["cine"] = x0::Val::I(1);
            s2m::damage::links().host_cine = [] { return CINE; };
            // Continues with the downed pawn from the previous case.
            W[ME].x = W[ME].y = W[ME].z = 0.0;
            double t = NOW + 0.1;
            auto tick = [&](double secs) {
                for (const double end = t + secs; t < end; t += 0.1)
                {
                    NOW = t;
                    SNAP.recv = t;
                    ROWS["lifeGuard"]();
                }
            };
            auto count = [&](const std::string &prefix) {
                int n = 0;
                for (const std::string &u : x0::UIREC)
                    n += u.find(prefix) == 0;
                return n;
            };
            auto hold = [&](double secs) {
                HOMEDOWN = true;
                tick(secs);
                HOMEDOWN = false;
                tick(0.3);
            };
            x0::UIREC.clear();
            tick(1.5);
            ck(s2m::damage::local_downed(), "rescue: local player is downed");
            ck(std::any_of(x0::UIREC.begin(), x0::UIREC.end(),
                           [](const std::string &u) {
                               return u.find("TOP revdown ") == 0 && u.find("Hold HOME for 5 s") != std::string::npos;
                           }),
               "rescue: the down message tells the player about the key");
            TELES.clear();

            // Not while something else is moving or loading the player.
            struct Guard
            {
                const char *name;
                bool *flag;
            };
            for (const Guard &g : {Guard{"load screen hold", &LSHOLD_BUSY}, Guard{"fast-travel prep", &TPF_BUSY},
                                   Guard{"join in progress", &JOIN_BUSY}, Guard{"cinematic", &CINE}})
            {
                x0::UIREC.clear();
                *g.flag = true;
                hold(6.5);
                *g.flag = false;
                ck(TELES.empty() && count("MSG s2m_rescue") == 0,
                   (std::string("rescue: no move during ") + g.name).c_str());
            }
            BODY_GATE = false;
            hold(6.5);
            BODY_GATE = true;
            FT_LOCK = "dialog";
            hold(6.5);
            FT_LOCK.clear();
            ck(TELES.empty() && count("MSG s2m_rescue") == 0,
               "rescue: no move while bodies are gated or the travel lock is held");
            FL["downrescue"] = x0::Val::I(0);
            hold(6.5);
            FL["downrescue"] = x0::Val::I(1);
            ck(TELES.empty(), "rescue: the flag switches it off");

            // A stall in the samples is not a continuous hold.
            x0::UIREC.clear();
            HOMEDOWN = true;
            tick(3.0);
            HOMEDOWN = false;
            t += 0.8;
            HOMEDOWN = true;
            tick(3.0);
            HOMEDOWN = false;
            tick(0.3);
            ck(TELES.empty(), "rescue: 3 s, a stall over 0.5 s, 3 s does not complete a 5 s hold");

            // Hold 5 s: progress, then one move beside the peer at the peer's own height.
            x0::UIREC.clear();
            SUPPRESS_FT = 0;
            hold(5.3);
            ck(count("MSG s2m_rescue Rescue in 5 s") == 1 && count("MSG s2m_rescue Rescue in 1 s") == 1,
               "rescue: one progress line per second while holding");
            ck(TELES.size() == 1 && TELES[0].z == 20.0 && TELES[0].yaw == 90.0 && SUPPRESS_FT == 1 && PULLS == 0,
               "rescue: one plain teleport at the peer's height with fast-travel detection suppressed");
            ck(TELES.size() == 1 && std::fabs(std::hypot(TELES[0].x - 1500.0, TELES[0].y - 0.0) - 120.0) < 1e-6,
               "rescue: lands 120 cm beside the peer");
            ck(count("MSG s2m_rescue Moved beside") == 1, "rescue: success is reported");
            ck(s2m::damage::local_downed(), "rescue: the player is still downed afterwards");

            // Cooldown.
            x0::UIREC.clear();
            TELES.clear();
            hold(1.5);
            ck(TELES.empty() && count("MSG s2m_rescue Rescue is cooling down") == 1,
               "rescue: a second hold inside the cooldown is refused with a notice");
            tick(10.0);

            // Blocked destination: every ring position refuses, no cooldown, and a retry works.
            x0::UIREC.clear();
            TELEOK = false;
            hold(5.3);
            ck(TELES.size() == 8 && count("MSG s2m_rescue Rescue blocked") == 1,
               "rescue: eight ring positions tried, then reported");
            TELEOK = true;
            TELES.clear();
            hold(5.3);
            ck(TELES.size() == 1, "rescue: a failed move has no cooldown");
            tick(10.0);

            // Far peer: the travel pull only when the floor teleport is enabled and travel is ready.
            SNAP.x = 50000.0;
            W[ME].x = W[ME].y = W[ME].z = 0.0;
            x0::UIREC.clear();
            TELES.clear();
            TRAVEL_READY = false;
            hold(5.3);
            ck(TELES.empty() && PULLS == 0 &&
                   count("MSG s2m_rescue Rescue unavailable: the nearest standing player is too far") == 1,
               "rescue: a far peer is refused when the travel pull is not allowed");
            FL["tpfloor"] = x0::Val::I(1);
            TRAVEL_READY = true;
            hold(5.3);
            ck(PULLS == 1 && TELES.size() == 1 && TELES[0].z == 20.0, "rescue: a far peer uses the travel pull, once");
            tick(10.0);

            // Nobody standing.
            X1["L"] = "w,15,100";
            x0::UIREC.clear();
            TELES.clear();
            hold(5.3);
            ck(TELES.empty() && count("MSG s2m_rescue Rescue unavailable: no standing player") == 1,
               "rescue: no standing peer is reported");
            X1["L"] = "a,100,100";
            FL["tpfloor"] = x0::Val::I(0);
            FL["cine"] = x0::Val::I(0);
            s2m::damage::links().host_cine = [] { return false; };
        }

        // Downed-player aggro hold.
        {
            namespace da = s2m::damage::downaggro;
            // Level bands follow the game's relation ranges.
            ck(da::level_of(-9999999) == 0 && da::level_of(-800) == 0 && da::level_of(-799) == 1 &&
                   da::level_of(-201) == 1 && da::level_of(-200) == 2 && da::level_of(0) == 2 &&
                   da::level_of(200) == 2 && da::level_of(201) == 3 && da::level_of(100000) == 4,
               "downaggro: level bands");
            // A write that did not land is retried once with the missing difference; one that landed is left alone.
            ck(!da::retry_value(0, 2, 0).has_value(), "downaggro: a write at the wanted level is not retried");
            ck(da::retry_value(0, 0, -1000) == std::optional<int32_t>(1000),
               "downaggro: a write that kept the old total is retried with the difference added");
            // The latch holds through a flicker and releases once the player has been up for the grace.
            {
                da::Latch l;
                ck(l.step(false, 0.0, 1.0) == da::Latch::Edge::none, "downaggro: latch idle");
                ck(l.step(true, 1.0, 1.0) == da::Latch::Edge::on && l.on, "downaggro: latch takes on the first tick");
                ck(l.step(true, 1.1, 1.0) == da::Latch::Edge::none, "downaggro: latch is edge-triggered");
                ck(l.step(false, 2.0, 1.0) == da::Latch::Edge::none && l.on,
                   "downaggro: latch keeps the hold at first");
                ck(l.step(true, 2.5, 1.0) == da::Latch::Edge::none && l.on, "downaggro: a flicker does not release");
                ck(l.step(false, 3.0, 1.0) == da::Latch::Edge::none && l.on,
                   "downaggro: grace restarts after a flicker");
                ck(l.step(false, 3.9, 1.0) == da::Latch::Edge::none && l.on, "downaggro: still held inside the grace");
                ck(l.step(false, 4.0, 1.0) == da::Latch::Edge::off && !l.on, "downaggro: released after the grace");
                l.step(true, 5.0, 1.0);
                ck(l.step(false, 5.0, 0.0) == da::Latch::Edge::off, "downaggro: zero grace releases at once");
            }
            // Only hostile pairs are taken; a pair the game made hostile again is pushed back; the book is capped.
            {
                da::Book b;
                ck(b.see(1, 2) == da::Book::Do::none && b.see(1, 3) == da::Book::Do::none &&
                       b.see(1, 1) == da::Book::Do::none,
                   "downaggro: a neutral, friendly or merely cool NPC is left alone");
                ck(b.see(1, da::kEnemyLevel) == da::Book::Do::take, "downaggro: a hostile NPC is taken");
                b.add(1, -1000);
                ck(b.see(1, da::kEnemyLevel) == da::Book::Do::reassert && b.see(1, 2) == da::Book::Do::none,
                   "downaggro: a held NPC that turns hostile again is re-asserted");
                for (uint32_t i = 2; i <= da::kMaxHeld; ++i)
                    b.add(i, -1000);
                ck(b.see(100000, da::kEnemyLevel) == da::Book::Do::none && b.held.size() == da::kMaxHeld,
                   "downaggro: the book is capped");
                b.ent = 7;
                ck(b.retarget(7) == 0 && b.retarget(8) == da::kMaxHeld && b.held.empty() && b.ent == 8,
                   "downaggro: a replaced entity drops its held relations");
            }
            // An NPC that keeps focusing the downed player is reported once, after the stuck delay.
            {
                da::Entry e;
                ck(!e.note_focus(true, 10.0) && !e.note_focus(true, 10.0 + da::kStuckSec - 0.1) &&
                       e.note_focus(true, 10.0 + da::kStuckSec) && !e.note_focus(true, 20.0),
                   "downaggro: a stuck focus is reported once");
                da::Entry f;
                f.note_focus(true, 0.0);
                f.note_focus(false, 1.0);
                ck(!f.note_focus(true, 1.5) && !f.note_focus(true, 1.5 + da::kStuckSec - 0.1),
                   "downaggro: losing the focus restarts the stuck timer");
            }

            // A relation saved as a total is written back to that exact total, not only to its level.
            ck(!da::retry_exact(-800, -800, -800).has_value(), "downaggro: an exact write needs no retry");
            ck(da::retry_exact(-800, -800, -1600).value_or(0) == 0,
               "downaggro: an exact write that landed a base too low is corrected by that difference");
            ck(da::retry_exact(500, 100, 300).value_or(0) == 300, "downaggro: the correction is relative to the write");

            // Relation mirror decisions: hostility reaches the host only after provocation.
            {
                namespace rm = s2m::damage::relmir;
                int evals = 0;
                auto none = [&] {
                    ++evals;
                    return rm::Why::none;
                };
                auto hurt = [&] {
                    ++evals;
                    return rm::Why::damage;
                };
                rm::Why w = rm::Why::damage;
                ck(rm::decide(0, 800, -1000, 50, none, w) == rm::Copy::none && w == rm::Why::none && evals == 1,
                   "relmir: an enemy-to-stand-in NPC friendlier to the host is not copied without provocation");
                ck(rm::decide(0, 800, -1000, 50, hurt, w) == rm::Copy::to_host && w == rm::Why::damage,
                   "relmir: the same NPC is copied to the host once provoked");
                evals = 0;
                ck(rm::decide(0, -1000, -1000, 50, none, w) == rm::Copy::none && evals == 0,
                   "relmir: provocation is not evaluated when there is nothing to copy");
                ck(rm::decide(1, -1000, 300, 50, none, w) == rm::Copy::to_cli && evals == 0,
                   "relmir: host to stand-in copies need no provocation");
                ck(rm::provocation(true, false, 3) == rm::Why::damage &&
                       rm::provocation(false, true, 2) == rm::Why::focus &&
                       rm::provocation(false, true, 3) == rm::Why::none &&
                       rm::provocation(false, false, 2) == rm::Why::none,
                   "relmir: focus on the stand-in provokes only an NPC the host does not hold friendly");
                rm::Stamps s;
                s.note(0, 5, 10.0);
                ck(s.recent(0, 5, 20.0, 30.0) && !s.recent(0, 5, 41.0, 30.0) && !s.recent(1, 5, 20.0, 30.0) &&
                       !s.recent(0, 6, 20.0, 30.0) && s.recent_any(5, 20.0, 30.0),
                   "relmir: stamps are per view and npc and expire");
                for (uint32_t i = 0; i < rm::kMaxStamps + 10; ++i)
                    s.note(0, 100 + i, 50.0 + i);
                ck(s.v.size() == rm::kMaxStamps && !s.recent(0, 5, 51.0, 100.0) &&
                       s.recent(0, 100 + rm::kMaxStamps + 9, 400.0, 400.0),
                   "relmir: stamps are capped, the oldest goes first");
            }

            // World: relations are held and restored through the fake table.
            s2m::damage::downaggro::io() = {rel_fake_get, rel_fake_set};
            ROLE = "host";
            NVIEWS = 1;
            MAXC = 1;
            HUB = false;
            PEER.state = x0::Peer::up;
            PEER.left = false;
            SNAP.ok = true;
            SNAP.has_pos = true;
            FL["lifeguard"] = x0::Val::I(1);
            FL["downaggro"] = x0::Val::I(1);
            FL["relmir"] = x0::Val::I(0);
            W[ME].uid = 7;
            W[ME].x = W[ME].y = W[ME].z = 0.0;
            auto mknpc = [&](const char *id, const char *cls, uint32_t uid, double x, bool alive) {
                int i = add(id, std::string(cls) + " /Game:PersistentLevel." + id, true);
                W[i].uid = uid;
                W[i].x = x;
                W[i].alive = alive;
                return i;
            };
            int n1 = mknpc("dg_human", "BP_AI_Human_C", 11, 500.0, true);
            mknpc("dg_mutant", "BP_AI_Bloodsucker_C", 12, 900.0, true);
            mknpc("dg_far", "BP_AI_Human_C", 13, 20000.0, true);
            mknpc("dg_dead", "BP_AI_Human_C", 14, 300.0, false);
            mknpc("dg_friend", "BP_AI_Human_C", 15, 400.0, true);
            REL_NPC_BASE[15] = 300;
            W[n1].focus = ME;
            double t = 1000.0;
            auto step = [&](double dt) {
                t += dt;
                NOW = t;
                SNAP.recv = t;
                ROWS["downAggro"]();
            };

            // Host downed: the hostile NPCs in range stop treating the host as an enemy.
            if (!s2m::damage::local_downed())
            {
                FL["downhp"] = x0::Val::F(15.0);
                FL["downfreeze"] = x0::Val::I(1);
                W[ME].alive = true;
                W[ME].hp = 2.0;
                NOW = t;
                SNAP.recv = t;
                X1["L"] = "a,100,100";
                ROWS["lifeGuard"]();
            }
            ck(s2m::damage::local_downed(), "downaggro: the host is downed for the case");
            REL_SETS.clear();
            LOGCAP.clear();
            step(0.1);
            uint32_t hostEnt = REL_SETS.empty() ? 0u : REL_SETS[0].ent;
            ck(hostEnt != 0 && rel_total(11, hostEnt) == 0 && rel_total(12, hostEnt) == 0,
               "downaggro: hostile human and mutant are set neutral toward the downed host");
            ck(rel_sets_for(13) == 0 && rel_sets_for(14) == 0 && rel_sets_for(15) == 0 && rel_total(15, hostEnt) == 300,
               "downaggro: far, dead and friendly NPCs are untouched");
            ck(log_count("damage.downaggro act=on who=host") == 1 && log_count("act=on who=host view=-1") == 1 &&
                   log_count(" ok=1 ") >= 1,
               "downaggro: one act=on line for the host");
            // The game makes an NPC hostile again, and a new one walks into range: the next sweep fixes both.
            REL_P[{11, hostEnt}] = -1000;
            mknpc("dg_late", "BP_AI_Human_C", 16, 600.0, true);
            step(0.5);
            ck(rel_total(11, hostEnt) == -1000 && rel_sets_for(16) == 0, "downaggro: no sweep inside the interval");
            step(0.6);
            ck(rel_total(11, hostEnt) == 0 && rel_total(16, hostEnt) == 0,
               "downaggro: the next sweep re-asserts and takes the newcomer");
            // An NPC that keeps focusing the host is reported once, after the delay.
            step(1.0);
            step(1.0);
            step(1.0);
            step(1.0);
            ck(log_count("damage.downaggro act=stuck who=host") == 1, "downaggro: a stuck focus is logged once");
            // Standing up: held through the grace, then every relation goes back to its saved value.
            W[ME].alive = false;
            W[ME].hp = 0.0;
            ROWS["lifeGuard"]();
            ck(!s2m::damage::local_downed(), "downaggro: the host is no longer downed");
            step(0.2);
            ck(rel_total(11, hostEnt) == 0, "downaggro: still held inside the release grace");
            LOGCAP.clear();
            step(1.2);
            ck(rel_total(11, hostEnt) == -1000 && rel_total(12, hostEnt) == -1000 && rel_total(16, hostEnt) == -1000,
               "downaggro: relations are restored when the host is up");
            ck(log_count("damage.downaggro act=off who=host") == 1 && log_count(" why=up ok=1 ") == 1,
               "downaggro: one act=off line");

            // Client downed: the remote-target body is the entity the NPCs hold.
            int tg = mknpc("dg_tgt", "BP_AI_Human_C", 500, 0.0, true);
            TGT = tg;
            PARKED = false;
            W[n1].focus = tg;
            X1V[0]["L"] = "w,15,100";
            REL_SETS.clear();
            LOGCAP.clear();
            step(0.1);
            ck(rel_total(11, 500) == 0 && rel_total(12, 500) == 0 && rel_total(13, 500) == -1000,
               "downaggro: hostile NPCs in range are neutral toward the downed client");
            ck(rel_sets_to(500) > 0 && rel_sets_to(hostEnt) == 0, "downaggro: only the client's relations change");
            ck(log_count("damage.downaggro act=on who=client view=0 uid=500 ok=1") == 1,
               "downaggro: one act=on line for the client");
            // The relation mirror does not hand hostility back to a held NPC.
            FL["relmir"] = x0::Val::I(1);
            FL["relmirs"] = x0::Val::I(2);
            NOW = t + 5.0;
            t = NOW;
            SNAP.recv = t;
            ROWS["relMir"]();
            ck(rel_total(11, 500) == 0 && rel_total(12, 500) == 0, "downaggro: the relation mirror skips held NPCs");
            FL["relmir"] = x0::Val::I(0);
            // The client's body is replaced while it is down: the old relations are dropped, not restored.
            REL_SETS.clear();
            W[tg].live = false;
            int tg2 = mknpc("dg_tgt2", "BP_AI_Human_C", 501, 0.0, true);
            TGT = tg2;
            step(1.1);
            ck(rel_total(11, 501) == 0 && rel_sets_to(500) == 0,
               "downaggro: a replaced client body is held fresh and the old one is left alone");
            ck(log_count("damage.downaggro act=reset who=client") == 1, "downaggro: the replacement is logged");
            // The flag drops the hold at once, with no grace.
            FL["downaggro"] = x0::Val::I(0);
            LOGCAP.clear();
            step(0.1);
            ck(rel_total(11, 501) == -1000 && rel_total(12, 501) == -1000 && log_count(" why=flag_off ok=1 ") == 1,
               "downaggro: switching the flag off restores at once");
            FL["downaggro"] = x0::Val::I(1);
            // Revive: restored after the grace.
            step(0.2);
            ck(rel_total(11, 501) == 0, "downaggro: the flag back on holds the still-downed client again");
            X1V[0]["L"] = "a,100,100";
            step(0.2);
            ck(rel_total(11, 501) == 0, "downaggro: the client standing up is held through the grace");
            step(1.1);
            ck(rel_total(11, 501) == -1000 && rel_total(12, 501) == -1000,
               "downaggro: restored after the client stands");
            // The table keeps the faction base and adds the written value: the retry still reaches neutral.
            REL_ADD = true;
            REL_P.clear();
            X1V[0]["L"] = "w,15,100";
            step(0.1);
            ck(rel_total(11, 501) == 0 && rel_total(12, 501) == 0,
               "downaggro: an additive table is corrected by the retry");
            X1V[0]["L"] = "a,100,100";
            step(0.1);
            step(1.1);
            ck(da::level_of(rel_total(11, 501)) == 0, "downaggro: an additive table is restored to hostile");
            REL_ADD = false;
            REL_P.clear();
            // No relation table: the hold reports it and does not claim success.
            REL_GET_RC = 1;
            X1V[0]["L"] = "w,15,100";
            LOGCAP.clear();
            step(0.1);
            ck(log_count("damage.downaggro act=on who=client view=0 uid=501 ok=0 why=rel_unavailable") == 1,
               "downaggro: an unavailable relation table is reported");
            REL_GET_RC = 0;
            X1V[0]["L"] = "a,100,100";
            step(0.1);
            step(1.1);
            // A client that is not downed, and any non-host role, hold nothing.
            REL_SETS.clear();
            step(1.1);
            ck(REL_SETS.empty(), "downaggro: nothing is written for a standing player");
            X1V[0]["L"] = "w,15,100";
            ROLE = "client";
            step(1.1);
            ck(REL_SETS.empty(), "downaggro: a client machine never writes relations");
            ROLE = "host";

            // Saves: the table must not carry the hold into a save, and a save that did carry it is repaired on load.
            {
                namespace fs = std::filesystem;
                using da::Saved;
                // The sidecar format is strict.
                std::vector<Saved> sv{{501, 11, -1000}, {501, 12, -2500}}, back;
                ck(da::decode_saved(da::encode_saved(sv), back) && back.size() == 2 && back[1].npc == 12 &&
                       back[1].orig == -2500 && back[0].ent == 501,
                   "downaggro: the sidecar round-trips");
                ck(!da::decode_saved("nola_aggro 2\n", back) && !da::decode_saved("nola_aggro 1\n501 11\n", back) &&
                       !da::decode_saved("nola_aggro 1\n501 11 -1000", back) &&
                       !da::decode_saved("nola_aggro 1\n501 11 0\n", back) &&
                       !da::decode_saved("nola_aggro 1\n4294967295 11 -1000\n", back) &&
                       !da::decode_saved("nola_aggro 1\n501 11 -1000 x\n", back) && back.empty(),
                   "downaggro: a malformed, truncated or non-hostile sidecar is refused whole");
                ck(da::guid_ok("0123456789abcdefABCDEF0123456789") && !da::guid_ok("") && !da::guid_ok("..\\x") &&
                       da::sidecar_name("0a1b") == "nola_aggro_0A1B.dat",
                   "downaggro: the sidecar is named from a hex save guid only");

                const fs::path dir = fs::temp_directory_path() / "nola_dg_sidecar";
                fs::remove_all(dir);
                fs::create_directories(dir);
                const std::wstring wdir = dir.wstring() + L"\\";
                const char *guid = "0123456789ABCDEF0123456789ABCDEF";
                const fs::path file = dir / "nola_aggro_0123456789ABCDEF0123456789ABCDEF.dat";
                auto slurp = [&](const fs::path &p) {
                    std::ifstream in(p, std::ios::binary);
                    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                };

                // A save serialized while NPCs are held lists them beside the save.
                REL_P.clear();
                REL_SETS.clear();
                X1V[0]["L"] = "w,15,100";
                step(1.1);
                ck(rel_total(11, 501) == 0 && rel_total(12, 501) == 0, "downaggro: saves: the hold is on");
                s2m_damage_on_save_enqueue(guid, wdir.c_str());
                std::vector<Saved> got;
                ck(fs::exists(file) && da::decode_saved(slurp(file), got), "downaggro: saves: a sidecar is written");
                bool has11 = false, has12 = false;
                for (const Saved &s : got)
                {
                    has11 = has11 || (s.ent == 501 && s.npc == 11 && s.orig == -1000);
                    has12 = has12 || (s.ent == 501 && s.npc == 12 && s.orig == -1000);
                }
                ck(has11 && has12, "downaggro: saves: the sidecar names each held NPC with its original value");

                // Just before a save the relations go back; the sidecar of a clean save is removed.
                LOGCAP.clear();
                s2m_damage_before_save();
                ck(rel_total(11, 501) == -1000 && rel_total(12, 501) == -1000 &&
                       log_count("damage.downaggro act=presave who=client") == 1,
                   "downaggro: saves: relations are restored just before a save");
                s2m_damage_on_save_enqueue(guid, wdir.c_str());
                ck(!fs::exists(file), "downaggro: saves: a save taken after the restore leaves no sidecar");
                step(0.5);
                step(1.0);
                ck(rel_total(11, 501) == -1000, "downaggro: saves: the hold stays off while the save is written");
                step(1.0);
                ck(rel_total(11, 501) == 0 && rel_total(12, 501) == 0, "downaggro: saves: the hold returns afterwards");

                // A loaded save that carried the hold: the world is new, the table still has the neutral values.
                s2m_damage_on_save_enqueue(guid, wdir.c_str());
                ck(fs::exists(file) && da::decode_saved(slurp(file), got) && got.size() >= 3,
                   "downaggro: load: a sidecar is waiting");
                const size_t waiting = got.size();
                {
                    std::ofstream o(file, std::ios::binary | std::ios::app);
                    o << "501 13 -1000\n";
                }
                X1V[0]["L"] = "a,100,100";
                REL_SETS.clear();
                LOGCAP.clear();
                s2m_damage_on_world_load(guid, wdir.c_str());
                ck(REL_SETS.empty() && rel_total(11, 501) == 0,
                   "downaggro: load: the previous world's hold is dropped without writing to the table");
                step(1.0);
                ck(rel_total(11, 501) == 0 && log_count("act=recover") == 0,
                   "downaggro: load: nothing is touched before the new world has had time");
                step(2.5);
                ck(rel_total(11, 501) == -1000 && rel_total(12, 501) == -1000 && rel_total(16, 501) == -1000,
                   "downaggro: load: leftover neutral relations are restored");
                ck(log_count("damage.downaggro act=recover ok=1 n=" + std::to_string(waiting) + " skipped=1") == 1 &&
                       !fs::exists(file) && rel_sets_for(13) == 0,
                   "downaggro: load: one act=recover line, the hostile pair is left alone, the sidecar is gone");

                // A damaged sidecar is dropped and writes nothing.
                {
                    std::ofstream o(file, std::ios::binary | std::ios::trunc);
                    o << "garbage\n";
                }
                REL_SETS.clear();
                LOGCAP.clear();
                s2m_damage_on_world_load(guid, wdir.c_str());
                step(4.0);
                ck(REL_SETS.empty() && !fs::exists(file) && log_count("act=recover ok=0 why=bad_sidecar") == 1,
                   "downaggro: load: a damaged sidecar is dropped");
                fs::remove_all(dir);
            }
            // Relation mirror in the world: hostility the stand-in holds reaches the host only after provocation.
            {
                namespace rm = s2m::damage::relmir;
                for (auto &o : W)
                    if (o.id.rfind("dg_", 0) == 0 && o.id.rfind("dg_tgt", 0) != 0)
                        o.alive = false;
                REL_P.clear();
                REL_NPC_BASE.clear();
                REL_SETS.clear();
                X1V[0]["L"] = "a,100,100";
                FL["relmir"] = x0::Val::I(1);
                FL["relmirs"] = x0::Val::I(2);
                FL["relmirtol"] = x0::Val::I(50);
                FL["relmirr"] = x0::Val::F(6000.0);
                auto mdApplyBefore = s2m::damage::links().md_apply;
                s2m::damage::links().md_apply = [](const x0::Ref &, const s2m::damage::MdHit &, int64_t) { return 1; };
                int64_t mdSeq = 9000;
                auto hit = [&](uint32_t uid) {
                    X1["MD"] = std::to_string(++mdSeq) + "," + std::to_string(uid) +
                               ",25,1,0.5,0,0,6,11,1,0,0,0,0,0,0,0,0,Head";
                    ROWS["md"]();
                };
                auto mir = [&](double dt) {
                    t += dt;
                    NOW = t;
                    SNAP.recv = t;
                    ROWS["relMir"]();
                };
                // Host uid as the mirror reads it (cached by the earlier shot cases) and the stand-in uid.
                const uint32_t host = 1001, cli = 501;

                // Friendly to the host through a script, an enemy to the stand-in: left alone, one skip line.
                mknpc("rm_quest", "BP_AI_Human_C", 30, 300.0, true);
                REL_P[{30, host}] = 800;
                REL_P[{30, cli}] = -1000;
                LOGCAP.clear();
                mir(5.0);
                mir(2.1);
                ck(rel_total(30, host) == 800 && rel_sets_for(30) == 0,
                   "relmir: an NPC friendly to the host is not turned hostile by an unprovoked stand-in");
                ck(log_count("damage.relmir act=skip why=unprovoked") == 1 && log_count("uid=30 ") >= 1,
                   "relmir: the skip names the NPC once");
                // Its own aggression toward the stand-in does not provoke an NPC the host holds friendly.
                int q = find("rm_quest");
                W[q].focus = TGT;
                mir(2.1);
                ck(rel_total(30, host) == 800,
                   "relmir: focus on the stand-in does not override a friendly host relation");

                // The same NPC, once the joiner has hurt it, is copied.
                hit(30);
                LOGCAP.clear();
                mir(2.1);
                ck(rel_total(30, host) == -1000 && log_count("damage.relmir act=copy dir=cli_to_host") == 1 &&
                       log_count("uid=30 ") >= 1 && log_count("why=damage before=800 after=-1000") == 1,
                   "relmir: a joiner hit on the NPC is copied to the host, with name, before and after");

                // An NPC that itself goes after the stand-in, neutral to the host: copied on that aggression.
                mknpc("rm_aggr", "BP_AI_Human_C", 31, 400.0, true);
                REL_P[{31, host}] = 0;
                REL_P[{31, cli}] = -1000;
                mir(2.1);
                ck(rel_total(31, host) == 0, "relmir: an unprovoked neutral NPC is not copied");
                W[find("rm_aggr")].focus = TGT;
                LOGCAP.clear();
                mir(2.1);
                ck(rel_total(31, host) == -1000 && log_count("why=focus") == 1,
                   "relmir: a neutral NPC attacking the stand-in is copied");

                // A hold that lets go: the restored relation is not mirrored while it settles.
                mknpc("rm_settle", "BP_AI_Human_C", 32, 300.0, true);
                REL_P[{32, host}] = 0;
                REL_P[{32, cli}] = -1000;
                X1V[0]["L"] = "w,15,100";
                step(0.1);
                ck(rel_total(32, cli) == 0, "relmir: the hold takes the NPC");
                hit(32);
                X1V[0]["L"] = "a,100,100";
                step(0.2);
                LOGCAP.clear();
                step(1.2);
                ck(rel_total(32, cli) == -1000 && log_count("damage.downaggro act=restore") >= 1 &&
                       log_count("npc=rm_settle") >= 1 && log_count("want=-1000 after=-1000 exact=1") >= 1,
                   "relmir: the hold released the NPC at its saved value, logged with name and values");
                mir(2.1);
                ck(rel_total(32, host) == 0 && rel_sets_for(32) == 2,
                   "relmir: a just-released NPC is not mirrored inside the settle window");
                mir(rm::kSettleSec);
                ck(rel_total(32, host) == -1000, "relmir: the settle window ends and the provoked NPC is mirrored");

                // The restore lands on the saved total even when the table adds the pair's faction base.
                REL_ADD = true;
                REL_P.clear();
                REL_SETS.clear();
                mknpc("rm_base", "BP_AI_Human_C", 33, 300.0, true);
                REL_NPC_BASE[33] = -800;
                X1V[0]["L"] = "w,15,100";
                step(0.1);
                ck(rel_total(33, cli) == 0, "relmir: an additive table is held at neutral");
                hit(33);
                X1V[0]["L"] = "a,100,100";
                step(0.2);
                LOGCAP.clear();
                step(1.2);
                ck(rel_total(33, cli) == -800 && log_count("act=off who=client view=0 why=up ok=1") == 1 &&
                       log_count("inexact=0") == 1,
                   "relmir: the restore is exact, not just hostile again");
                mir(rm::kSettleSec + 2.1);
                ck(rel_total(33, host) == -800 && rel_total(33, cli) == -800,
                   "relmir: no hostility is invented between host and stand-in by the release");
                REL_ADD = false;
                REL_P.clear();
                REL_NPC_BASE.clear();
                FL["relmir"] = x0::Val::I(0);
                s2m::damage::links().md_apply = mdApplyBefore;
            }
            s2m::damage::downaggro::io() = {};
        }

        std::printf("damage selftest: %s (%d failed)\n", sf ? "FAIL" : "PASS", sf);
        return sf ? 1 : 0;
    }
    if (argc < 3)
        return 2;
    data_dir = argv[1];
    load_flags(data_dir + "\\flags.tsv");
    MED = add("med", "CppMediator /Script/Stalker2.Default__CppMediator", false);
    PC = add("pc", "PlayerController /Game:PersistentLevel.pc", false);
    BLD = add("build", "CustomConsoleManagerBuild /Game:PersistentLevel.build", false);
    RK = add("rk", "CustomConsoleManagerRK /Game:PersistentLevel.rk", false);
    MH = add("mh", "CustomConsoleManagerMH /Game:PersistentLevel.mh", false);
    for (auto &r : INITS)
        r.first();
    s2m::damage::links().host_cine = [] { return CINE; };
    s2m::damage::links().cine_frozen = [] { return CINEFZ; };
    s2m::damage::links().god_other = [] { return OTHERGOD; };
    s2m::damage::links().nd_on = [] { return x0::fi("natdmg", 0) == 1; };
    s2m::damage::links().item_take = [](const std::string &sid) {
        out("CALL itemRemove P " + sid + " 1 -> " + (TAKEOK ? "true" : "false"));
        if (TAKEOK && INV[sid] > 0)
            INV[sid]--;
        return TAKEOK;
    };
    s2m::damage::links().item_give = [](const std::string &sid) {
        out("CALL itemGive P " + sid + " 1 -> true");
        INV[sid]++;
        return true;
    };
    s2m::damage::links().shot_deny = [](const x0::Ref &) { return false; };
    s2m::damage::links().last_cause = [](double &age) {
        int c = LHC;
        LHC = 0;
        age = c ? NOW - LHAT : 1e9;
        return c;
    };
    s2m::damage::links().die_follow = [] { out("CALL die_follow"); };
    s2m::damage::links().ff_bodies = [](bool on, const std::vector<s2m::damage::FfBody> &b) {
        std::string t = on ? "on" : "off";
        for (const auto &x : b)
            t += " v" + std::to_string(x.view) + ":p" + std::to_string(x.pid) + ":" +
                 (idx_of(x.body) >= 0 ? W[idx_of(x.body)].id : std::string("?"));
        if (t == FFB)
            return;
        FFB = t;
        out("CALL ff_bodies " + t);
    };
    s2m::damage::links().ff_take = [] {
        std::vector<s2m::damage::FfHit> q;
        q.swap(FFQ);
        return q;
    };
    s2m::damage::links().ff_apply = [](const x0::Ref &pw, const s2m::damage::FfHit &h) {
        int i = idx_of(pw);
        if (i < 0 || !FFHOOK)
            return 0;
        Obj &o = W[i];
        out("CALL " + o.id + " ff_apply dmg=" + f2("%.2f", h.f[0]) + " arm=" + f2("%.2f", h.f[1]) +
            " ap=" + f2("%.2f", h.f[2]) + " bleed=" + f2("%.2f", h.f[3]) + "/" + f2("%.2f", h.f[4]) +
            " bone=" + h.bone + " bn=" + std::to_string((long long)h.bn) + " type=" + std::to_string(h.ty) +
            " src=" + std::to_string(h.src) + " flags=" + std::to_string(h.b7a) + "/" + std::to_string(h.b7b) +
            " v=" + f2("%.1f", h.v[0]) + "," + f2("%.1f", h.v[5]));
        o.hp = std::max(0.0, o.hp - h.f[0]);
        if (o.hp <= 0 && !o.god)
            o.alive = false;
        return 1;
    };
    s2m::damage::links().ff_stat = [](bool &any) {
        any = false;
        return std::string();
    };
    s2m::damage::links().md_cfg = [](bool on) { out(std::string("CALL md_cfg ") + (on ? "on" : "off")); };
    s2m::damage::links().md_take = [] {
        std::vector<s2m::damage::MdHit> q;
        q.swap(MDQ);
        return q;
    };
    s2m::damage::links().md_find = [](int64_t uid) {
        for (size_t i = 0; i < W.size(); ++i)
            if (W[i].live && W[i].pawn && W[i].uid == uid)
                return ref_of((int)i);
        return x0::Ref{};
    };
    s2m::damage::links().md_apply = [](const x0::Ref &npc, const s2m::damage::MdHit &h, int64_t atk) {
        int i = idx_of(npc);
        if (i < 0 || !MDHOOK)
            return 0;
        Obj &o = W[i];
        out("CALL " + o.id + " md_apply dmg=" + f2("%.2f", h.f[0]) + " arm=" + f2("%.2f", h.f[1]) + " bone=" + h.bone +
            " type=" + std::to_string(h.ty) + " src=" + std::to_string(h.src) +
            " atk=" + std::to_string((long long)atk));
        o.hp = std::max(0.0, o.hp - h.f[0]);
        if (o.hp <= 0)
            o.alive = false;
        return 1;
    };
    s2m::damage::links().md_stat = [](bool &any) {
        any = false;
        return std::string();
    };
    PEER.state = x0::Peer::up;
    SNAP.ok = true;
    LOGON = true;
    std::ifstream f(argv[2]);
    std::string line;
    while (std::getline(f, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        std::stringstream ss(line);
        std::string cmd;
        ss >> cmd;
        std::vector<std::string> a;
        std::string w;
        while (ss >> w)
            a.push_back(w);
        auto D = [&](size_t k) { return std::strtod(a[k].c_str(), nullptr); };
        if (cmd == "role")
            ROLE = a[0];
        else if (cmd == "flag")
            FL[a[0]] = parse_val(a[1]);
        else if (cmd == "t")
            NOW = D(0);
        else if (cmd == "uidump")
        {
            for (auto &s : x0::UIREC)
                out("OUT ui " + s);
            x0::UIREC.clear();
        }
        else if (cmd == "me" || cmd == "newpawn")
        {
            Obj keep;
            if (ME >= 0)
            {
                keep = W[ME];
                W[ME].live = false;
                if (W[ME].cm >= 0)
                    W[W[ME].cm].live = false;
            }
            ME = add("me", "BP_Stalker2Character_C /Game:PersistentLevel.me", true);
            int cm = add("me.cm", "CharacterMovementComponent /Game:PersistentLevel.me.cm", false);
            W[ME].cm = cm;
            W[cm].pwn = ME;
            W[cm].mm = 1;
            if (cmd == "newpawn")
            {
                W[ME].hp = keep.hp;
                W[ME].alive = keep.alive;
                W[ME].x = keep.x;
                W[ME].y = keep.y;
                W[ME].z = keep.z;
                W[ME].uid = keep.uid;
            }
            else
            {
                W[ME].hp = D(0);
                W[ME].alive = a[1] == "1";
                W[ME].x = D(2);
                W[ME].y = D(3);
                W[ME].z = D(4);
            }
        }
        else if (cmd == "set")
        {
            int i = find(a[0]);
            std::string k = a[1];
            if (k == "hp")
                W[i].hp = D(2);
            else if (k == "alive")
                W[i].alive = a[2] == "1";
            else if (k == "bleed")
                W[i].bleed = D(2);
            else if (k == "uid")
                W[i].uid = std::strtoll(a[2].c_str(), nullptr, 10);
            else if (k == "focus")
                W[i].focus = find(a[2]);
            else if (k == "wounded")
                W[i].wounded = a[2] == "1";
            else if (k == "vel")
            {
                W[i].vx = D(2);
                W[i].vy = D(3);
                W[i].vz = D(4);
            }
            else if (k == "pos")
            {
                W[i].x = D(2);
                W[i].y = D(3);
                W[i].z = D(4);
            }
        }
        else if (cmd == "npc")
        {
            std::string full = "BP_AI_" + a[1] + "_C /Game/Maps/World:PersistentLevel.BP_AI_" + a[1] + "_C_" + a[0];
            int i = add(a[0], full, true);
            W[i].x = D(2);
            W[i].y = D(3);
            W[i].z = D(4);
            W[i].hp = D(5);
            W[i].mx = D(5);
            W[i].alive = a[6] == "1";
            int c = add(a[0] + ".cap", "CapsuleComponent /Game:PersistentLevel." + a[0] + ".cap", false);
            W[i].cap = c;
            W[c].pwn = i;
            if (a.size() >= 9)
            {
                W[i].capr = D(7);
                W[i].caph = D(8);
            }
        }
        else if (cmd == "cause")
        {
            LHC = 0x10000 | (int)D(0) | ((int)D(1) << 8);
            LHAT = NOW;
        }
        else if (cmd == "tgt")
            TGT = find(a[0]);
        else if (cmd == "pup")
            PUP = find(a[0]);
        else if (cmd == "park")
            PARKED = a[0] == "1";
        else if (cmd == "cine")
            CINE = a[0] == "1";
        else if (cmd == "cinefz")
            CINEFZ = a[0] == "1";
        else if (cmd == "othergod")
            OTHERGOD = a[0] == "1";
        else if (cmd == "peer")
        {
            PEER.state = a[0] == "up" ? x0::Peer::up : x0::Peer::silent;
            PEER.left = a[0] == "left";
        }
        else if (cmd == "nopawn")
        {
            if (ME >= 0)
                W[ME].live = false;
        }
        else if (cmd == "kdout")
            KDOUT = D(0);
        else if (cmd == "lowhp")
            LOWHP = D(0);
        else if (cmd == "kdhold")
            KDHOLD = (int)D(0);
        else if (cmd == "gt")
            GT = a[0] == "1";
        else if (cmd == "unload")
            s2m_downview_unload();
        else if (cmd == "inv")
            INV[a[0]] = (int)D(1);
        else if (cmd == "invq")
            out("OUT inv " + a[0] + "=" + std::to_string(INV[a[0]]));
        else if (cmd == "takeok")
            TAKEOK = a[0] == "1";
        else if (cmd == "keyf")
        {
            if (KEYF)
                KEYF();
        }
        else if (cmd == "keydown")
            KEYDOWN = a[0] == "1";
        else if (cmd == "loadtry")
        {
            if (LOADBLOCK)
                LOADTRIES++;
            out(std::string("GAME load click -> ") + (LOADBLOCK ? "bloqueado" : "carrega"));
        }
        else if (cmd == "deathscreen")
        {
            if (LOADBLOCK)
                LOADBUILDS++;
            out(std::string("GAME death screen built -> ") + (LOADBLOCK ? "sem carregar" : "4 botoes"));
        }
        else if (cmd == "hit")
        {
            Obj &o = W[find(a[0])];
            o.hp = std::max(0.0, o.hp - D(1));
            if (o.hp <= 0 && !o.god)
                o.alive = false;
            out("GAME hit " + o.id + " " + f2("%.1f", D(1)) + " -> hp=" + f2("%.1f", o.hp) +
                " alive=" + (o.alive ? "true" : "false") + " god=" + (o.god ? "true" : "false"));
        }
        else if (cmd == "godq")
            out(std::string("OUT god_held=") + (s2m_damage_god_held() ? "true" : "false") +
                " bit=" + (W[ME].god ? "true" : "false"));
        else if (cmd == "views")
        {
            NVIEWS = (int)D(0);
            MAXC = (int)D(1);
            HUB = a[2] == "1";
            MYPID = (int)D(3);
        }
        else if (cmd == "vremote")
        {
            x0::Snap &s = SNAPV[(int)D(0)];
            s.ok = true;
            s.has_pos = true;
            s.x = D(1);
            s.y = D(2);
            s.z = D(3);
            s.recv = D(4);
            if (a.size() > 5)
                s.pid = (int)D(5);
        }
        else if (cmd == "vnosnap")
            SNAPV[(int)D(0)] = x0::Snap{};
        else if (cmd == "vpeer")
        {
            x0::Peer &p = PEERV[(int)D(0)];
            p.state = a[1] == "up" ? x0::Peer::up : a[1] == "none" ? x0::Peer::none : x0::Peer::silent;
            p.left = a.size() > 2 && a[2] == "left";
            if (a.size() > 3)
            {
                p.id = a[3];
                p.sessions = (int)D(4);
            }
        }
        else if (cmd == "vx1")
        {
            auto &m = X1V[(int)D(0)];
            if (a.size() < 3 || a[2] == "-")
                m.erase(a[1]);
            else
                m[a[1]] = a[2] == "=" ? "" : a[2];
        }
        else if (cmd == "vtgt")
            TGTV[(int)D(0)] = find(a[1]);
        else if (cmd == "vpup")
            PUPV[(int)D(0)] = find(a[1]);
        else if (cmd == "vdev")
            DMGV[(int)D(0)].list.push_back({std::strtoll(a[1].c_str(), nullptr, 10), D(2), D(3)});
        else if (cmd == "vshot")
        {
            SNAPV[(int)D(0)].shots = a[1];
            ROWS["shotsIn"]();
            SNAPV[(int)D(0)].shots.clear();
        }
        else if (cmd == "remote")
        {
            SNAP.has_pos = true;
            SNAP.x = D(0);
            SNAP.y = D(1);
            SNAP.z = D(2);
            SNAP.recv = D(3);
        }
        else if (cmd == "x1")
        {
            if (a.size() < 2 || a[1] == "-")
                X1.erase(a[0]);
            else
                X1[a[0]] = a[1] == "=" ? "" : a[1];
        }
        else if (cmd == "dseq")
        {
            DMG.seq = std::strtoll(a[0].c_str(), nullptr, 10);
            DMG.dropped = std::strtoll(a[1].c_str(), nullptr, 10);
        }
        else if (cmd == "nd")
        {
            if (a[0] == "send")
                out(std::string("OUT nd_send_allowed=") + (s2m::damage::nd_send_allowed() ? "true" : "false"));
            else if (a[0] == "apply")
                out(std::string("OUT nd_apply_allowed=") + (s2m::damage::nd_apply_allowed() ? "true" : "false"));
            else if (a[0] == "sent")
                s2m::damage::nd_sent(D(1));
            else if (a[0] == "applied")
                s2m::damage::nd_applied(D(1), D(2), D(3));
        }
        else if (cmd == "ffcap")
        {
            s2m::damage::FfHit h;
            h.view = (int)D(0);
            h.pid = (int)D(1);
            h.f[0] = D(2);
            h.f[1] = D(3);
            h.f[2] = D(4);
            h.f[3] = 0.5;
            h.f[4] = 0.25;
            h.bone = a[5];
            h.ty = a.size() > 6 ? (int)D(6) : 6;
            h.src = a.size() > 7 ? (int)D(7) : 3;
            h.puppet = a.size() > 8 && a[8] == "p";
            h.b7a = 1;
            h.b7b = 0;
            h.bn = 0;
            h.v[0] = 100.5;
            h.v[5] = -0.75;
            FFQ.push_back(h);
        }
        else if (cmd == "ffhook")
            FFHOOK = a[0] == "1";
        else if (cmd == "mdcap")
        {
            s2m::damage::MdHit h;
            h.uid = std::strtoll(a[0].c_str(), nullptr, 10);
            h.f[0] = D(1);
            h.f[1] = D(2);
            h.f[2] = 0.5;
            h.bone = a[3];
            h.ty = a.size() > 4 ? (int)D(4) : 6;
            h.src = a.size() > 5 ? (int)D(5) : 11;
            h.b7a = 1;
            MDQ.push_back(h);
        }
        else if (cmd == "mdhook")
            MDHOOK = a[0] == "1";
        else if (cmd == "dev")
            DMG.list.push_back({std::strtoll(a[0].c_str(), nullptr, 10), D(1), D(2)});
        else if (cmd == "do")
        {
            const std::string &n = a[0];
            if (n == "dmgStr")
                out("OUT " + TAGS["D"]());
            else if (n == "lifeStr")
                out("OUT " + TAGS["L"]());
            else if (n == "rvStr")
                out("OUT " + TAGS["RV"]());
            else if (n == "ffStr")
                out("OUT " + TAGS["FF"]());
            else if (n == "mdStr")
                out("OUT " + TAGS["MD"]());
            else if (n == "goStr")
                out("OUT " + TAGS["GO"]());
            else if (n == "statusStr")
                out("OUT " + x0::STATUSF());
            else if (n == "dvStr")
                out("OUT v" + a[1] + " " + TAGV["Dv"]((int)D(1)));
            else if (n == "remoteDownV")
                out(std::string("OUT v") + a[1] + " " + (s2m::damage::remote_down((int)D(1)) ? "true" : "false"));
            else if (n == "ndSendV")
                out(std::string("OUT v") + a[1] +
                    " nd_send_allowed=" + (s2m::damage::nd_send_allowed((int)D(1)) ? "true" : "false"));
            else if (n == "remoteDown")
                out(std::string("OUT ") + (s2m::damage::remote_down() ? "true" : "false"));
            else if (n == "listN")
                out("OUT n=" + std::to_string(DMG.list.size()));
            else
                ROWS[n]();
        }
        else if (cmd == "shot")
        {
            SNAP.shots = a[0];
            ROWS["shotsIn"]();
            SNAP.shots.clear();
        }
        else if (cmd == "hp")
            out("OUT " + a[0] + " hp=" + f2("%.1f", W[find(a[0])].hp) +
                " alive=" + (W[find(a[0])].alive ? "true" : "false"));
    }
    return 0;
}
