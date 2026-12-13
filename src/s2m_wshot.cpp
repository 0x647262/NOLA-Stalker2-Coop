#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#define RC_UNREAL_DISABLE_PROPERTY_DEPRECATION_WARNINGS
#endif
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#undef far
#undef near

#include "s2m_wshot.h"
#include "s2m_bodies.h"
#include "s2n_join_api.h"
#include "s2n_nat_api.h"
#include "s2x_archetype.h"
#include "s2x_extern.h"
#include "nola_diag.h"
#include "nola_math.h"
#include "nola_time.h"
#include "nola_utf.h"
#include "s2m_wshot_fx_logic.h"
#include "s2m_audio_logic.h"
#include "s2m_wshot_logic.h"
#include "s2m_wsub_logic.h"
#include "s2m_wvoice_logic.h"

#ifndef S2M_CONSOLE_PURE
#include "s2m_lock.h"
#include "s2m_qbranch.h"
#include "s2m_solo_api.h"
#include "s2x_hot_reg.h"
#include "s2x_ui.h"
#include <Unreal/UObject.hpp>
#include <Unreal/UObjectArray.hpp>
#endif

namespace s2m
{
// Defined in s2m_world_x0.cpp; declared here so the console-only build links against its test stub.
void world_peer_shot(int view, double pitchDeg, double yawDeg);
} // namespace s2m

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" bool s2m_wshot_hand_sid_none(char *, int)
{
    return false;
}
extern "C" bool s2m_wshot_hand_sup_none(uint64_t, const char *)
{
    return false;
}
extern "C" bool s2m_wshot_nat_bullet_on_none()
{
    return false;
}
extern "C" bool s2m_wshot_nat_bullet_cov_none(uint64_t)
{
    return false;
}
// Spoken-line tap, defined in s2m_audio.cpp.
extern "C" void s2m_audio_vo_tap(int on);
extern "C" void s2m_audio_vo_mirror(int on);
extern "C" int s2m_audio_vo_next(uint64_t *cursor, uint32_t *id, uint64_t *obj, uint64_t *at);
extern "C" void s2m_wshot_vo_tap_none(int)
{
}
extern "C" void s2m_wshot_vo_mirror_none(int)
{
}
extern "C" int s2m_wshot_vo_next_none(uint64_t *, uint32_t *, uint64_t *, uint64_t *)
{
    return 0;
}
#pragma comment(linker, "/alternatename:s2n_hand_sid=s2m_wshot_hand_sid_none")
#pragma comment(linker, "/alternatename:s2x_isn_hand_suppressed=s2m_wshot_hand_sup_none")
#pragma comment(linker, "/alternatename:s2n_nat_bullet_on=s2m_wshot_nat_bullet_on_none")
#pragma comment(linker, "/alternatename:s2n_nat_bullet_covered=s2m_wshot_nat_bullet_cov_none")
#pragma comment(linker, "/alternatename:s2m_audio_vo_tap=s2m_wshot_vo_tap_none")
#pragma comment(linker, "/alternatename:s2m_audio_vo_mirror=s2m_wshot_vo_mirror_none")
#pragma comment(linker, "/alternatename:s2m_audio_vo_next=s2m_wshot_vo_next_none")

namespace s2m_wshot::pure
{
namespace
{
bool safe_ch(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '/' ||
           c == '.' || c == '-';
}
bool upper(char c)
{
    return c >= 'A' && c <= 'Z';
}
} // namespace

bool ws_safe(std::string_view s)
{
    if (s.empty() || s.size() > 160)
        return false;
    for (char c : s)
        if (!safe_ch(c))
            return false;
    return true;
}

bool wv_safe(std::string_view s)
{
    if (s.empty() || s.size() > 200)
        return false;
    for (char c : s)
        if (!safe_ch(c))
            return false;
    return true;
}

std::string strip_dot(std::string_view p)
{
    size_t sl = p.rfind('/');
    size_t from = sl == std::string_view::npos ? 0 : sl + 1;
    size_t d = p.find('.', from);
    return std::string(d == std::string_view::npos ? p : p.substr(0, d));
}

std::string strip_class(std::string_view full)
{
    size_t i = 0;
    while (i < full.size() && full[i] != ' ' && full[i] != '\t' && full[i] != '\n' && full[i] != '\r' &&
           full[i] != '\f' && full[i] != '\v')
        ++i;
    if (i == 0 || i >= full.size() || full[i] != ' ')
        return std::string(full);
    return std::string(full.substr(i + 1));
}

std::optional<WvRule> wv_rule(std::string_view path)
{
    static const std::string FA = "/Game/_STALKER2/Animations/CharacterHead/";
    std::string p = strip_dot(path);
    size_t sl = p.rfind('/');
    if (sl == std::string::npos || sl + 1 >= p.size())
        return std::nullopt;
    std::string folder = p.substr(0, sl), nm = p.substr(sl + 1);
    if (nm.rfind("AS_FAC_", 0) != 0)
        return std::nullopt;
    size_t i = 7, j = i;
    while (j < nm.size() && upper(nm[j]))
        ++j;
    if (j == i || j >= nm.size() || nm[j] != '_')
        return std::nullopt;
    std::string lang = nm.substr(i, j - i), vx, sid;
    std::string rest = nm.substr(j + 1);
    auto vok = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
    if (rest.size() >= 8 && rest.rfind("Voice", 0) == 0 && vok(rest[5]) && rest[6] == '_')
    {
        vx = rest.substr(5, 1);
        sid = rest.substr(7);
    }
    else
        sid = rest;
    if (sid.empty())
        return std::nullopt;
    if (folder.compare(0, FA.size(), FA) != 0)
        return std::nullopt;
    std::vector<std::string> segs;
    std::string tail = folder.substr(FA.size());
    size_t b = 0;
    while (b <= tail.size())
    {
        size_t c = tail.find('/', b);
        std::string s = tail.substr(b, c == std::string::npos ? std::string::npos : c - b);
        if (!s.empty())
            segs.push_back(s);
        if (c == std::string::npos)
            break;
        b = c + 1;
    }
    if (!segs.empty() && segs.back() == lang)
        segs.pop_back();
    if (!segs.empty() && segs.back().size() == 6 && segs.back().rfind("Voice", 0) == 0 && vok(segs.back()[5]))
        segs.pop_back();
    if (segs.empty())
        return std::nullopt;
    if (segs[0] != "General" && segs.size() >= 2 && segs[1].substr(0, 3) != "VO_")
        segs[1] = "VO_" + segs[1];
    std::string out = "Voiceover/";
    for (size_t k = 0; k < segs.size(); ++k)
        out += (k ? "/" : "") + segs[k];
    out += "/VO_" + sid;
    return WvRule{out, vx, sid};
}

std::vector<WsEnt> ws_parse(std::string_view s)
{
    std::vector<WsEnt> out;
    size_t i = 0, n = s.size();
    auto run = [&](size_t at, auto pred) {
        size_t k = at;
        while (k < n && pred(s[k]))
            ++k;
        return k;
    };
    auto dig = [](char c) { return c >= '0' && c <= '9'; };
    auto tok = [](char c) { return c != ',' && c != ';'; };
    while (i < n)
    {
        size_t a = i, e1 = run(a, dig);
        bool ok = e1 > a && e1 < n && s[e1] == ',';
        size_t b = e1 + 1, e2 = ok ? run(b, tok) : b;
        ok = ok && e2 > b && e2 < n && s[e2] == ',';
        size_t c = e2 + 1;
        ok = ok && c + 1 < n && (s[c] == 's' || s[c] == 'v' || s[c] == 'x') && s[c + 1] == ',';
        size_t d = c + 2, e4 = ok ? run(d, tok) : d;
        ok = ok && e4 > d && e4 < n && s[e4] == ',';
        size_t f = e4 + 1, e5 = ok ? run(f, dig) : f;
        ok = ok && e5 > f;
        if (!ok)
        {
            ++i;
            continue;
        }
        WsEnt w;
        w.sq = std::strtod(std::string(s.substr(a, e1 - a)).c_str(), nullptr);
        w.nm = std::string(s.substr(b, e2 - b));
        w.k = std::string(1, s[c]);
        w.pl = std::string(s.substr(d, e4 - d));
        w.n = std::strtod(std::string(s.substr(f, e5 - f)).c_str(), nullptr);
        while (e5 + 1 < n && s[e5] == ',')
        {
            if (s[e5 + 1] == 'd')
            {
                size_t g = e5 + 2, e6 = run(g, tok);
                std::string t(s.substr(g, e6 - g));
                size_t m = t.find(':');
                if (m != std::string::npos)
                {
                    std::string sp = t.substr(0, m), sy = t.substr(m + 1);
                    char *ep = nullptr, *ey = nullptr;
                    double vp = std::strtod(sp.c_str(), &ep), vy = std::strtod(sy.c_str(), &ey);
                    if (!sp.empty() && !sy.empty() && ep && !*ep && ey && !*ey && std::abs(vp) <= 360 &&
                        std::abs(vy) <= 720)
                    {
                        w.dir = true;
                        w.ap = vp;
                        w.ay = vy;
                    }
                }
                e5 = e6;
            }
            else if (s[e5 + 1] == 's')
            {
                size_t g = e5 + 2, e6 = run(g, tok);
                if (e6 > g && s[g] == '1')
                    w.sil = true;
                e5 = e6;
            }
            else if (s[e5 + 1] == 't')
            {
                size_t g = e5 + 2, e6 = run(g, tok);
                wsub::Sub sb;
                if (s[c] == 'v' && wsub::parse(s.substr(g, e6 - g), sb))
                {
                    w.sub_name = std::move(sb.name);
                    w.sub_text = std::move(sb.text);
                }
                e5 = e6;
            }
            else
                break;
        }
        out.push_back(w);
        i = e5;
    }
    std::stable_sort(out.begin(), out.end(), [](const WsEnt &x, const WsEnt &y) { return x.sq < y.sq; });
    return out;
}

bool has_dot_leaf(std::string_view p)
{
    size_t sl = p.rfind('/');
    if (sl == std::string_view::npos)
        return false;
    return p.find('.', sl + 1) != std::string_view::npos;
}

std::string last_seg(std::string_view p)
{
    size_t sl = p.rfind('/');
    return std::string(sl == std::string_view::npos ? p : p.substr(sl + 1));
}

WsTab ws_tab(const std::vector<x0::TsvRow> &rows)
{
    WsTab t;
    std::map<int, std::string> mz;
    for (auto &r : rows)
    {
        if (r.key.empty())
            continue;
        if (r.key[0] == "WSHOT" && r.key.size() == 3)
        {
            WsRow &w = t.shot[r.key[1]];
            if (r.key[2] == "1")
                w.ev = r.v;
            else if (r.key[2] == "2")
                w.fam = r.v;
            else if (r.key[2] == "3")
                w.fi = std::strtod(r.v.c_str(), nullptr);
        }
        else if (r.key[0] == "WSFAM" && r.key.size() == 3)
        {
            auto &f = t.fam[r.key[1]];
            if (r.key[2] == "1")
                f.first = r.v;
            else if (r.key[2] == "2")
                f.second = r.v;
        }
        else if (r.key[0] == "WSMZ" && r.key.size() == 2)
            mz[std::atoi(r.key[1].c_str())] = r.v;
        else if (r.key[0] == "WSPFX" && r.key.size() == 1)
            t.pfx = r.v;
    }
    for (int i = 1; mz.count(i); ++i)
        t.mz.push_back(mz[i]);
    t.ok = t.shot.count("SK_AK74") && t.fam.count("A") && !t.pfx.empty();
    return t;
}
} // namespace s2m_wshot::pure

namespace s2m_wshot
{
namespace
{
using x0::Call;
using x0::Ref;
using x0::Rot;
using x0::Vec3;
using namespace pure;
constexpr x0::Mod MOD = x0::Mod::npc;

std::string sf(const char *f, ...)
{
    char b[2048];
    va_list a, a2;
    va_start(a, f);
    va_copy(a2, a);
    int n = std::vsnprintf(b, sizeof b, f, a);
    va_end(a);
    if (n < 0)
    {
        va_end(a2);
        return {};
    }
    if (static_cast<size_t>(n) < sizeof b)
    {
        va_end(a2);
        return std::string(b, static_cast<size_t>(n));
    }
    std::string out(static_cast<size_t>(n), '\0');
    int n2 = std::vsnprintf(out.data(), out.size() + 1, f, a2);
    va_end(a2);
    if (n2 < 0)
        return {};
    out.resize(static_cast<size_t>(std::min(n2, n)));
    return out;
}
std::string lf_quote(const std::string &s)
{
    if (s.empty())
        return "\"\"";
    bool need = false;
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=')
        {
            need = true;
            break;
        }
    if (!need)
        return s;
    std::string o;
    o.reserve(s.size() + 2);
    o.push_back('"');
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            o.push_back('\\');
            o.push_back((char)c);
        }
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else
            o.push_back((char)c);
    }
    o.push_back('"');
    return o;
}
void LOG(const std::string &s)
{
    x0::log(s);
}
bool valid(const Ref &r)
{
    return r.valid();
}
bool loc(const Ref &a, Vec3 &v)
{
    return valid(a) && x0::call_v(a, L"K2_GetActorLocation", v);
}
bool rot(const Ref &a, Rot &r)
{
    if (!valid(a))
        return false;
    Call c(a, L"K2_GetActorRotation");
    return c.run() && c.rr(r);
}
Ref pref(const Ref &a, const char *p)
{
    Ref r;
    if (valid(a) && x0::prop<Ref>(a, p, r) && valid(r))
        return r;
    return {};
}
Ref ocall(const Ref &a, const wchar_t *fn)
{
    if (!valid(a))
        return {};
    Ref r = x0::call_o(a, fn);
    return valid(r) ? r : Ref{};
}
Ref local_pawn()
{
    return x0::first_of(L"BP_Stalker2Character_C");
}
double d2(double ax, double ay, double bx, double by)
{
    return (ax - bx) * (ax - bx) + (ay - by) * (ay - by);
}
std::wstring wide(const std::string &s)
{
    return nola::utf::u2w(s);
}
Ref asset(const std::string &path, bool *inFlight = nullptr)
{
    if (inFlight)
        *inFlight = false;
    std::wstring w = wide(path);
    Ref a;
    x0::PathState st = x0::find_path_state(w.c_str(), a);
    if (st == x0::PathState::Ready)
        return a;
    if (st == x0::PathState::InFlight)
    {
        if (inFlight)
            *inFlight = true;
        return {};
    }
    uint64_t p = s2x_load_asset(w.c_str());
    if (p)
        a = Ref::addr(p);
    return x0::asset_ready(a) ? a : Ref{};
}
bool sock_exists(const Ref &c, const std::string &s)
{
    std::wstring w = wide(s);
    Call d(c, L"DoesSocketExist");
    d.n(L"InSocketName", w.c_str());
    return d.run() && d.rb();
}
bool sock_loc(const Ref &c, const std::string &s, Vec3 &v)
{
    std::wstring w = wide(s);
    Call d(c, L"GetSocketLocation");
    d.n(L"InSocketName", w.c_str());
    return d.run() && d.rv(v);
}
bool sock_rot(const Ref &c, const std::string &s, Rot &r)
{
    std::wstring w = wide(s);
    Call d(c, L"GetSocketRotation");
    d.n(L"InSocketName", w.c_str());
    return d.run() && d.rr(r);
}
std::string addr_s(uint64_t a)
{
    return std::to_string((long long)a);
}

struct WsOw
{
    double at = 0;
    std::string nm, sk;
    bool far = false;
};
struct WsQ
{
    double t = 0;
    std::string s;
};
struct FxPend
{
    double until = 0, next = 0;
    std::string nm, sk;
    bool tr = false, hasAim = false, sil = false;
    double ap = 0, ay = 0;
    uint64_t key = 0;
    int tries = 0;
    bool farBody = false;
};
struct VEnt
{
    Ref o, bi, fa, spk;
    uint64_t ad = 0;
    std::string nm;
};
struct WsS
{
    double at = 0;
    int hook = 0, npc = 0, mine = 0, noself = 0, far = 0, sent = 0, voice = 0, vnpc = 0, rx = 0, play = 0, vplay = 0,
        notgt = 0, noev = 0, cap = 0, err = 0, ply = 0, pplay = 0, pnotgt = 0, psnd = 0, pmz = 0, ptr = 0, pw = 0,
        pdir = 0;
    int vok = 0, vfind = 0, vmiss = 0, vnorule = 0, vdup = 0, vlong = 0, vface = 0, vspk = 0, vsw = 0, vswf = 0;
    int vcut = 0, vnolen = 0, vxrx = 0, vxstop = 0, vnew = 0, vcomp = 0, vown = 0, vownstop = 0;
    // Subtitles and the receiver's own spoken-line posts.
    int subok = 0, submiss = 0, sublate = 0, subshow = 0, suboff = 0, vlocal = 0, vldup = 0, vlstop = 0;
    int pretry = 0, pfar = 0, pfarfx = 0, fxdup = 0, psil = 0;
    int preok = 0, premiss = 0;
    uint64_t sq = 0; // diagnostic only: partner shot-FX attempt sequence
};
constexpr const char *PLY = "PLY";
bool is_ply(const std::string &nm)
{
    if (nm.compare(0, 3, PLY) != 0)
        return false;
    for (size_t i = 3; i < nm.size(); ++i)
        if (nm[i] < '0' || nm[i] > '9')
            return false;
    return nm.size() < 8;
}
int ply_view(const std::string &nm)
{
    if (nm.size() == 3)
        return 0;
    return x0::view_of_pid(std::atoi(nm.c_str() + 3));
}
struct Ws
{
    std::string plySk, plyRx;
    std::map<std::string, double> pend;
    std::map<std::string, std::pair<double, double>> pdir;
    std::set<std::string> psil;
    std::vector<WsQ> q;
    std::vector<FxPend> fxq;
    std::set<uint64_t> fxDone, fxPending;
    long long seq = 0;
    std::map<uint64_t, WsOw> ow;
    int owN = 0;
    // Per-NPC voice tables are bounded: going over a cap drops only the least recently used entry.
    wvoice::LruMap<std::string, std::string> vl{300};
    std::vector<VEnt> vlist;
    double vAt = -100, vPoll = -100, flushAt = 0, budAt = 0;
    std::array<double, x0::kMaxClients> last{-1, -1, -1, -1}, rxAt{-100, -100, -100, -100};
    std::array<uint64_t, x0::kMaxClients> seqGen{};
    std::array<uint64_t, x0::kMaxClients> lastSnapSeq{};
    std::array<int, x0::kMaxClients> lastSess{-1, -1, -1, -1};
    int bud = 0;
    std::map<std::string, std::string> mz;
    std::set<std::string> mzNone;
    std::map<std::string, Ref> ev;
    wlogic::MissCache evMiss;
    struct VGap
    {
        double t = 0;
        std::string lf;
    };
    wvoice::LruMap<std::string, VGap> vgap{512};
    int errT = 0;
    WsS s;
    bool vInit = false;
    wvoice::LruMap<std::string, std::optional<std::string>> vm{300};
    struct VRec
    {
        std::string p;
        double t = 0;
    };
    wvoice::LruMap<std::string, VRec> vrec{300};
    // Host: the line each NPC's montage is playing, to tell a cut from a natural end.
    struct VLine
    {
        std::string mk, nm, p;
        double pos = -1, len = -1, blend = 0;
    };
    wvoice::LruMap<std::string, VLine> vline{300};
    // Receiver: the mirrored voice component each NPC is playing, so a host stop can end it.
    wvoice::LruMap<std::string, wvoice::Playing<Ref>> vcur{128};
    // Host: a sent line whose subtitle text was not readable yet, by NPC name.
    struct SubWait
    {
        std::string p, vx;
        double t0 = 0;
    };
    wvoice::LruMap<std::string, SubWait> subWait{64};
    std::map<std::string, std::string> psub; // pending wire key -> packed subtitle field
    std::string subLast;                     // host: text of the last subtitle attached
    bool subProbed = false;
    int subMissN = 0;
    // Receiver: the subtitle on screen, and the setting read from the game.
    struct SubCur
    {
        std::string nm, lf;
    };
    std::optional<SubCur> subCur;
    double subEnAt = -100;
    bool subEn = true, subEnLogged = false;
    // Receiver: Wwise posts the game itself made (the ring in s2m_audio.cpp), the names of spoken-line
    // events seen so far, and whether the tap is armed.
    wvoice::LocalPosts voPosts;
    uint64_t voCursor = 0;
    std::unordered_map<uint32_t, std::string> voNames;
    double voNamesAt = -100, vRelayAt = -1e9;
    wvoice::LruMap<uint32_t, double> voLogged{64};
    bool voTapOn = false;
    double vownLog = -100;
    std::map<std::string, std::optional<std::string>> vfix;
    std::optional<double> vfixAt;
    std::unordered_map<std::string, std::string> vfixMap;
    uint64_t vfixEpoch = 0;
    bool vfixBuilt = false;
    wvoice::LruMap<std::string, std::string> vx{300};
    wvoice::LruMap<std::string, std::optional<std::string>> vma{500};
    int vsc = -1;
    int vuid = 0;
    double vDlgUntil = -1e9;
    struct Tr
    {
        Ref c;
        Vec3 o, d;
        double t0 = 0;
    };
    std::vector<Tr> tr;
    struct SilKey
    {
        uint64_t copy = 0;
        uint64_t wpn = 0;
        bool operator==(const SilKey &o) const = default;
    };
    struct SilKeyHash
    {
        size_t operator()(const SilKey &k) const noexcept
        {
            uint64_t h = k.copy * 0x9E3779B97F4A7C15ULL;
            h ^= k.wpn + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
            return static_cast<size_t>(h);
        }
    };
    struct SilCacheEnt
    {
        double at = -100.0;
        bool sil = false;
    };
    std::unordered_map<SilKey, SilCacheEnt, SilKeyHash> npcSil;
    uint64_t worldEpoch = 0;
    // Frame-rate flush bookkeeping, preload queue and last polled weapon
    // skeletons. `qAt` throttles the out-queue prune independently of the
    // flush gate so an empty tick never advances `flushAt`.
    double qAt = -1e9, preSkAt = -1, preNextAt = 0;
    wlogic::PreloadQueue preloadQ;
    std::string preSk;
    std::array<std::string, x0::kMaxClients> lastPreloadSk;
};
std::optional<Ws> g_ws;
Ws &WS()
{
    if (!g_ws)
    {
        g_ws.emplace();
        g_ws->s.at = x0::now();
    }
    return *g_ws;
}
const WsTab &tab()
{
    static WsTab t;
    static bool loaded = false;
    if (!loaded)
    {
        loaded = true;
        std::vector<x0::TsvRow> rows;
        std::string err;
        if (x0::data_tsv("s2u_wshot.tsv", rows, &err))
            t = ws_tab(rows);
        if (!t.ok)
            x0::log(x0::LogLevel::Warn,
                    "wshot.tab ok=0 why=" + lf_quote(err.empty() ? std::string("incomplete") : err) +
                        " file=s2u_wshot.tsv");
    }
    return t;
}
const WsRow &shot_row(const std::string &sk)
{
    static const WsRow none;
    const WsTab &t = tab();
    auto it = t.shot.find(sk);
    if (it != t.shot.end())
        return it->second;
    it = t.shot.find("SK_AK74");
    return it != t.shot.end() ? it->second : none;
}
std::pair<std::string, std::string> fam_of(const std::string &f)
{
    const WsTab &t = tab();
    auto it = t.fam.find(f);
    if (it != t.fam.end())
        return it->second;
    it = t.fam.find("A");
    return it != t.fam.end() ? it->second : std::pair<std::string, std::string>{};
}
const std::string &PFX()
{
    return tab().pfx;
}

void ws_err(Ws &W, const char *where, const std::string &e)
{
    W.s.err++;
    W.errT++;
    if (W.errT <= 5 || W.errT % 100 == 0)
        x0::log(x0::LogLevel::Warn,
                sf("wshot.err act=%s n=%d err=%s", where, W.errT, lf_quote(e.substr(0, 200)).c_str()));
}
std::string what(const std::exception &e)
{
    return e.what();
}

bool has_sil_tok(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
    return s.find("silen") != std::string::npos || s.find("suppr") != std::string::npos;
}
bool attached_silencer_visible(const Ref &pawn, const Ref &w)
{
    if (!valid(pawn) || !valid(w))
        return false;
    const uint64_t wa = w.address();
    Ref cls = x0::find_path(L"/Script/Engine.StaticMeshComponent");
    if (!valid(cls))
        return false;
    Call gc(pawn, L"K2_GetComponentsByClass");
    gc.o(L"ComponentClass", cls);
    if (!gc.run())
        return false;
    for (const Ref &sc : gc.rarr())
    {
        if (!valid(sc) || !x0::call_b(sc, L"IsVisible", false))
            continue;
        Ref par = ocall(sc, L"GetAttachParent");
        if (!valid(par) || par.address() != wa)
            continue;
        Ref sm = pref(sc, "StaticMesh");
        if (valid(sm) && has_sil_tok(x0::obj_name(sm)))
            return true;
    }
    return false;
}
bool npc_silenced(Ws &W, const Ref &wc, const Ref &w, double now)
{
    if (!valid(wc) || !valid(w))
        return false;
    const Ws::SilKey key{wc.address(), w.address()};
    auto it = W.npcSil.find(key);
    if (it != W.npcSil.end() && now - it->second.at < 0.5)
        return it->second.sil;
    const bool sil = attached_silencer_visible(wc, w);
    if (W.npcSil.size() > 512)
        W.npcSil.clear();
    W.npcSil[key] = Ws::SilCacheEnt{now, sil};
    return sil;
}
bool local_suppressed(const Ref &lp, const Ref &w)
{
    static uint64_t cPawn = 0, cWpn = 0;
    static double cAt = -100;
    static bool cVal = false;
    const double now = x0::now();
    const uint64_t pa = lp.address(), wa = valid(w) ? w.address() : 0;
    if (pa == cPawn && wa == cWpn && now - cAt < 0.25)
        return cVal;
    cPawn = pa;
    cWpn = wa;
    cAt = now;
    cVal = false;
    char hs[128] = {};
    if (s2n_hand_sid(hs, (int)sizeof hs) && hs[0] && s2x_isn_hand_suppressed(pa, hs))
    {
        cVal = true;
        return true;
    }
    if (attached_silencer_visible(lp, w))
    {
        cVal = true;
        return true;
    }
    return cVal;
}
bool all_clients_nat_bullet()
{
    if (!s2n_nat_bullet_on())
        return false;
    bool anyLive = false;
    const int nv = std::min(x0::views(), (int)x0::kMaxClients);
    for (int v = 0; v < nv; ++v)
    {
        const auto &p = x0::peer(v);
        if (p.left || p.state != x0::Peer::up)
            continue;
        anyLive = true;
        std::string nb;
        if (!x0::rpart("NB", nb, v) || nb != "1")
            return false;
    }
    return anyLive;
}

#define WS_FI(k, defv)                                                                                                 \
    ([]() -> int64_t {                                                                                                 \
        static const x0::Flag f_{(k), static_cast<int64_t>(defv)};                                                     \
        return f_.i();                                                                                                 \
    }())
#define WS_FD(k, defv)                                                                                                 \
    ([]() -> double {                                                                                                  \
        static const x0::Flag f_{(k), static_cast<double>(defv)};                                                      \
        return f_.d();                                                                                                 \
    }())

void ws_shot(Ws &W, const Ref &self)
{
    W.s.hook++;
    if (!valid(self))
    {
        W.s.noself++;
        return;
    }
    Ref ow = ocall(self, L"GetOwner");
    if (!valid(ow))
        return;
    uint64_t ad = ow.address();
    Ref lp = local_pawn();
    bool mine = valid(lp) && lp.address() == ad;
    if (mine && WS_FI("wsply", 2) >= 1)
    {
        std::string sk = "-";
        Ref w = ocall(lp, L"GetWeaponInHandsMeshComponent");
        if (valid(w))
        {
            Ref m = ocall(w, L"GetSkeletalMeshAsset");
            if (valid(m))
                sk = x0::obj_name(m);
        }
        if (!ws_safe(sk))
            sk = "-";
        W.plySk = sk;
        W.s.ply++;
        std::string key = std::string(PLY) + ",s," + sk;
        W.pend[key] += 1;
        if (local_suppressed(lp, w))
            W.psil.insert(key);
        Rot cr;
        Call cc(lp, L"GetControlRotation");
        if (WS_FI("wstrdir", 1) == 1 && cc.run() && cc.rr(cr))
        {
            double pp = std::fmod(cr.pitch + 540.0, 360.0) - 180.0, yy = std::fmod(cr.yaw + 540.0, 360.0) - 180.0;
            W.pdir[key] = {pp, yy};
        }
        return;
    }
    if (!x0::is_host() || WS_FI("wshot", 0) != 1)
        return;
    for (int v = 0; v < x0::views() && !mine; ++v)
    {
        Ref pup = m01::puppet(v);
        if (valid(pup) && pup.address() == ad)
            mine = true;
    }
    if (mine)
    {
        W.s.mine++;
        return;
    }
    double now = x0::now();
    auto it = W.ow.find(ad);
    if (it == W.ow.end() || now - it->second.at > 2)
    {
        WsOw c;
        c.at = now;
        c.nm = x0::obj_name(ow);
        c.sk = "-";
        Ref w = ocall(ow, L"GetWeaponInHandsMeshComponent");
        if (valid(w))
        {
            Ref m = ocall(w, L"GetSkeletalMeshAsset");
            if (valid(m))
                c.sk = x0::obj_name(m);
        }
        Vec3 q;
        bool anyR = false, near = false;
        double R2 = std::pow(WS_FD("wsr", 11000), 2);
        bool hq = loc(ow, q);
        for (int v = 0; v < x0::views() && hq; ++v)
        {
            const x0::Snap &r = x0::remote(v);
            if (!(r.ok && r.has_pos))
                continue;
            anyR = true;
            if (d2(q.x, q.y, r.x, r.y) <= R2)
                near = true;
        }
        if (anyR)
            c.far = !near;
        if (it == W.ow.end())
        {
            W.owN++;
            if (W.owN > 300)
            {
                W.ow.clear();
                W.owN = 1;
            }
        }
        W.ow[ad] = c;
    }
    const WsOw &c = W.ow[ad];
    if (c.far)
    {
        W.s.far++;
        return;
    }
    if (!(ws_safe(c.nm) && ws_safe(c.sk)))
        return;
    if (c.sk != "SK_rpg7" && all_clients_nat_bullet() && s2n_nat_bullet_covered(ad))
        return;
    W.s.npc++;
    W.pend[c.nm + ",s," + c.sk] += 1;
}

#ifndef S2M_CONSOLE_PURE
// ---- subtitles, host ----
// The game's dialogue subtitle widget (SubtitleView: SubtitleName and SubtitleText) is the one source read.
// Its text is converted through the engine's own FText-to-string call.

std::string ftext_utf8(const Ref &tb)
{
    x0::TextKeep k;
    if (!x0::text_keep(tb, k))
        return {};
    Ref lib = x0::find_path(L"/Script/Engine.Default__KismetTextLibrary");
    if (!valid(lib))
        return {};
    Call c(lib, L"Conv_TextToString");
    c.raw(L"InText", k.b, k.n);
    if (!c.run())
        return {};
    return nola::utf::w2u(c.rs());
}

// A widget property read as text: a text widget (GetText) or a plain string property.
bool sub_prop_text(const Ref &view, const char *prop, std::string &out, bool &shown)
{
    Ref w = pref(view, prop);
    if (valid(w))
    {
        shown = x0::call_b(w, L"IsVisible", true);
        out = ftext_utf8(w);
        return true;
    }
    std::wstring s;
    if (x0::prop<std::wstring>(view, prop, s))
    {
        shown = true;
        out = nola::utf::w2u(s);
        return true;
    }
    return false;
}

struct SubRead
{
    std::string name, text;
};

// Reads the subtitle widget that is on screen. `why` names the step that failed.
bool sub_read(SubRead &r, std::string &why)
{
    static const wchar_t *const kCls[] = {L"SubtitleView_C", L"SubtitleView"};
    why = "no_view";
    for (const Ref &v : x0::all_of_any(kCls, 2, 0.5))
    {
        if (!valid(v) || !x0::call_b(v, L"IsInViewport", false))
            continue;
        why = "no_text_prop";
        std::string t, n;
        bool tShown = false, nShown = false;
        if (!sub_prop_text(v, "SubtitleText", t, tShown))
            continue;
        if (!tShown)
        {
            why = "hidden";
            continue;
        }
        if (t.empty())
        {
            why = "empty";
            continue;
        }
        if (!sub_prop_text(v, "SubtitleName", n, nShown) || !nShown)
            n.clear();
        r.name = std::move(n);
        r.text = std::move(t);
        return true;
    }
    return false;
}

// One log of the reflected layout of the classes a subtitle could be read from, so a miss on the first
// live capture says which property names to use.
void sub_probe(Ws &W)
{
    if (W.subProbed)
        return;
    W.subProbed = true;
    for (const char *cls : {"SubtitleView_C", "SubtitleView", "W_DialogueView_C"})
    {
        const std::string d = x0::ref_dump_class(cls);
        size_t b = 0;
        for (int n = 0; n < 90 && b <= d.size(); ++n)
        {
            size_t e = d.find('\n', b);
            if (e == std::string::npos)
                e = d.size();
            LOG(sf("wshot.sub_probe cls=%s row=%s", cls, lf_quote(d.substr(b, e - b)).c_str()));
            b = e + 1;
        }
    }
}

// Reads the subtitle of a line that started `now - w.t0` seconds ago. A fresh text goes onto the line's
// wire entry (queued again when the line was already sent without it) and true is returned.
bool sub_try(Ws &W, const std::string &nm, const Ws::SubWait &w, double now, std::string &why)
{
    SubRead r;
    const double age = now - w.t0;
    if (!sub_read(r, why))
        return false;
    if (!wsub::fresh(r.text, W.subLast, age))
    {
        why = "stale";
        return false;
    }
    const std::string packed = wsub::pack(r.name, r.text);
    if (packed.empty())
    {
        why = "empty";
        return false;
    }
    const std::string key = nm + ",v," + w.p;
    W.pend[key] = !w.vx.empty() ? static_cast<double>(static_cast<unsigned char>(w.vx[0])) : 1.0;
    W.psub[key] = packed;
    W.subLast = r.text;
    W.s.subok++;
    if (age >= 0.05)
        W.s.sublate++;
    const std::string lf = wvoice::leaf(w.p);
    LOG(sf("wshot.sub_host line=%s id=0x%08x ok=1 src=view npc=%s age_ms=%d chars=%d", lf.c_str(),
           s2m_audio_logic::ak_fnv1(lf.c_str()), nm.c_str(), static_cast<int>(age * 1000),
           static_cast<int>(wsub::cp_count(r.text))));
    return true;
}

void sub_start(Ws &W, const std::string &nm, const std::string &p, const std::string &vx, double now)
{
    const Ws::SubWait w{p, vx, now};
    std::string why;
    if (sub_try(W, nm, w, now, why))
        W.subWait.erase(nm);
    else
        W.subWait.put(nm, w);
}

void sub_poll(Ws &W, double now)
{
    W.subWait.prune([&](const std::string &nm, Ws::SubWait &w) {
        std::string why;
        if (sub_try(W, nm, w, now, why))
            return true;
        if (wsub::keep_looking(now - w.t0))
            return false;
        W.s.submiss++;
        const int n = ++W.subMissN;
        const std::string lf = wvoice::leaf(w.p);
        if (n <= 20 || n % 25 == 0)
            LOG(sf("wshot.sub_host line=%s id=0x%08x ok=0 src=%s npc=%s", lf.c_str(),
                   s2m_audio_logic::ak_fnv1(lf.c_str()), why.c_str(), nm.c_str()));
        if (why == "no_view" || why == "no_text_prop")
            sub_probe(W);
        return true;
    });
}
#else
void sub_start(Ws &, const std::string &, const std::string &, const std::string &, double)
{
}
void sub_poll(Ws &, double)
{
}
#endif

bool wv_send(Ws &W, const std::string &nm, const std::string &p, const std::string &vx, int &src, double now)
{
    if (!(wv_safe(p) && ws_safe(nm)))
    {
        W.s.vlong++;
        return false;
    }
    const Ws::VRec *r = W.vrec.find(nm);
    if (r && r->p == p && now - r->t < 3)
    {
        W.s.vdup++;
        return false;
    }
    W.vrec.put(nm, Ws::VRec{p, now});
    W.pend[nm + ",v," + p] = !vx.empty() ? (double)(unsigned char)vx[0] : 1.0;
    W.s.voice++;
    src++;
    sub_start(W, nm, p, vx, now);
    return true;
}

std::string wv_fix(Ws &W, const std::string &p, const std::string &sid, double now)
{
    std::string nm = last_seg(p);
    if (valid(x0::find_path(wide(PFX() + p + "." + nm).c_str())))
    {
        W.s.vok++;
        return p;
    }
    auto c = W.vfix.find(sid);
    if (c != W.vfix.end())
        return c->second ? *c->second : p;
    const uint64_t ep = x0::local_world_epoch();
    if (!W.vfixBuilt || (ep && W.vfixEpoch != ep))
    {
        if (W.vfixAt && now - *W.vfixAt < 2)
            return p;
        W.vfixAt = now;
        W.vfixMap.clear();
        W.vfixEpoch = ep;
        W.vfixBuilt = true;
        const std::string &pfx = PFX();
        for (const Ref &o : x0::all_of(L"AkAudioEvent", 2))
        {
            if (!valid(o))
                continue;
            std::string q = strip_class(x0::full_name(o));
            if (q.compare(0, pfx.size(), pfx) != 0)
                continue;
            W.vfixMap.emplace(x0::obj_name(o), strip_dot(q.substr(pfx.size())));
        }
    }
    auto it = W.vfixMap.find(nm);
    if (it != W.vfixMap.end())
    {
        W.vfix[sid] = it->second;
        W.s.vfind++;
        return it->second;
    }
    W.vfix[sid] = std::nullopt;
    W.s.vmiss++;
    return p;
}

bool wv_human_pawn(const Ref &o)
{
    for (const wchar_t *cls : nola::archetype::kHumanRootClassesW)
        if (x0::is_a(o, cls))
            return true;
    return false;
}

void wv_scan(Ws &W)
{
    std::vector<VEnt> hum, oth;
    std::vector<const x0::Snap *> rs;
    for (int v = 0; v < x0::views(); ++v)
    {
        const x0::Snap &r = x0::remote(v);
        if (r.ok && r.has_pos)
            rs.push_back(&r);
    }
    if (rs.empty())
    {
        W.vlist.clear();
        return;
    }
    std::set<uint64_t> skip;
    Ref lp = local_pawn();
    if (valid(lp))
        skip.insert(lp.address());
    for (int v = 0; v < x0::views(); ++v)
    {
        Ref pup = m01::puppet(v);
        if (valid(pup))
            skip.insert(pup.address());
    }
    double R2 = std::pow(WS_FD("wsr", 11000), 2);
    size_t mx = (size_t)WS_FI("wvmaxn", 12);
    struct Cand
    {
        double dist2;
        Ref o;
    };
    std::vector<Cand> cands;
    for (const Ref &o : x0::all_of(L"Pawn"))
    {
        if (!valid(o) || skip.count(o.address()))
            continue;
        if (!wv_human_pawn(o))
            continue;
        Vec3 q;
        if (!loc(o, q))
            continue;
        if (q.x == 0 && q.y == 0)
            continue;
        double best = R2 + 1.0;
        for (const x0::Snap *r : rs)
            best = std::min(best, d2(q.x, q.y, r->x, r->y));
        if (best > R2)
            continue;
        if (!x0::call_b(o, L"IsAlive", true))
            continue;
        cands.push_back({best, o});
    }
    std::sort(cands.begin(), cands.end(), [](const Cand &a, const Cand &b) { return a.dist2 < b.dist2; });
    for (const Cand &c : cands)
    {
        if (hum.size() >= mx || hum.size() + oth.size() >= 40)
            break;
        const Ref &o = c.o;
        VEnt e;
        e.o = o;
        e.ad = o.address();
        e.nm = x0::obj_name(o);
        if (WS_FI("wvface", 0) == 1)
        {
            Ref bi = ocall(pref(o, "Mesh"), L"GetAnimInstance");
            if (valid(bi))
            {
                e.bi = bi;
                Ref fm = pref(bi, "FaceData.FaceMeshComponent");
                Ref fa = ocall(fm, L"GetAnimInstance");
                if (valid(fa))
                    e.fa = fa;
            }
        }
        (valid(e.fa) ? hum : oth).push_back(e);
    }
    for (auto &e : oth)
    {
        if (hum.size() >= mx)
            break;
        hum.push_back(e);
    }
    if (WS_FI("wvspk", 0) == 1)
    {
        if (hum.empty())
        {
            W.vsc = 0;
        }
        else
        {
            std::map<uint64_t, size_t> byAd;
            for (size_t i = 0; i < hum.size(); ++i)
                byAd[hum[i].ad] = i;
            int ns = 0;
            for (const Ref &vc : x0::all_of(L"VoiceoverSpeechComponent", 1.5))
            {
                ns++;
                if (ns > 64)
                    break;
                if (!valid(vc))
                    continue;
                Ref spk = pref(vc, "AkVoiceoverSpeakerComponent");
                if (!valid(spk))
                    continue;
                Ref ow = ocall(spk, L"GetOwner");
                if (!valid(ow))
                    continue;
                auto it = byAd.find(ow.address());
                if (it != byAd.end())
                    hum[it->second].spk = spk;
            }
            W.vsc = ns;
        }
    }
    W.vlist = hum;
}

std::optional<std::string> wv_anim(const Ref &mo)
{
    std::string p = strip_class(x0::full_name(mo));
    if (p.find("/AS_FAC_") != std::string::npos)
        return p;
    Ref r = ocall(mo, L"GetFirstAnimReference");
    if (valid(r))
    {
        p = strip_class(x0::full_name(r));
        if (p.find("/AS_FAC_") != std::string::npos)
            return p;
    }
    return std::nullopt;
}

std::optional<std::string> wv_mont(Ws &W, const VEnt &e, std::string &ap, Ref *aiOut = nullptr, Ref *moOut = nullptr)
{
    for (const Ref *ai : {&e.fa, &e.bi})
    {
        if (!valid(*ai))
            continue;
        Ref mo = ocall(*ai, L"GetCurrentActiveMontage");
        if (!valid(mo))
            continue;
        std::string mk = addr_s(mo.address()) + ":" + x0::obj_name(mo);
        std::optional<std::string> an;
        if (const std::optional<std::string> *hit = W.vma.find(mk))
            an = *hit;
        else
        {
            an = wv_anim(mo);
            W.vma.put(mk, an);
        }
        if (an)
        {
            ap = *an;
            if (aiOut)
                *aiOut = *ai;
            if (moOut)
                *moOut = mo;
            return mk;
        }
    }
    return std::nullopt;
}

double wv_pos(const Ref &ai, const Ref &mo)
{
    if (!valid(ai) || !valid(mo))
        return -1;
    Call c(ai, L"Montage_GetPosition");
    c.o(L"Montage", mo);
    return c.run() ? c.rd() : -1;
}

// Tracks the line each NPC's montage plays. When it ends well before its length (the NPC was
// interrupted) the receivers get a stop entry for that line, so a mirrored voice cannot keep
// talking after the host's NPC fell silent.
void wv_line(Ws &W, const std::string &key, const std::string &nm, const std::optional<std::string> &cur, const Ref &ai,
             const Ref &mo, const std::string *curP, bool sent)
{
    Ws::VLine *L = W.vline.find(key);
    if (L && (!cur || *cur != L->mk))
    {
        const Ws::VLine v = *L;
        if (cur && curP && *curP == v.p)
        {
        }
        else if (!(v.len > 0))
            W.s.vnolen++;
        else if (wvoice::cut(v.pos, v.len, v.blend))
        {
            W.pend[v.nm + ",x," + v.p] = 0.0;
            W.s.vcut++;
            LOG(sf("wshot.voice_cut line=%s npc=%s pos=%.1f len=%.1f", wvoice::leaf(v.p).c_str(), v.nm.c_str(), v.pos,
                   v.len));
        }
        W.vline.erase(key);
        L = nullptr;
    }
    if (cur && L)
    {
        const double p = wv_pos(ai, mo);
        if (p >= 0)
            L->pos = p;
    }
    if (cur && curP && sent)
    {
        Ws::VLine v;
        v.mk = *cur;
        v.nm = nm;
        v.p = *curP;
        v.pos = wv_pos(ai, mo);
        v.len = x0::call_d(mo, L"GetPlayLength", -1);
        v.blend = x0::call_d(mo, L"GetDefaultBlendOutTime", 0);
        W.vline.put(key, v);
    }
}

void wv_host(Ws &W, double now)
{
    W.vInit = true;
    if (now - W.vAt >= 1)
    {
        W.vAt = now;
        wv_scan(W);
    }
    if (now - W.vPoll < 0.2)
        return;
    W.vPoll = now;
    sub_poll(W, now);
    for (auto &e : W.vlist)
    {
        if (!valid(e.o))
            continue;
        if (!x0::call_b(e.o, L"IsAlive", true))
            continue;
        W.s.vnpc++;
        std::string key = addr_s(e.ad) + ":" + e.nm;
        if (valid(e.fa) || valid(e.bi))
        {
            std::string ap;
            Ref lai, lmo;
            std::optional<std::string> cur = wv_mont(W, e, ap, &lai, &lmo);
            const std::optional<std::string> *was = W.vm.find(key);
            const bool had = was != nullptr;
            std::optional<std::string> wv = had ? *was : std::nullopt;
            W.vm.put(key, cur);
            std::string lp;
            bool lhas = false, lsent = false;
            if (had && cur && cur != wv)
            {
                auto rr = wv_rule(ap);
                if (rr)
                {
                    if (!rr->vx.empty())
                        W.vx.put(key, rr->vx);
                    lp = wv_fix(W, rr->path, rr->sid, now);
                    lhas = true;
                    lsent = wv_send(W, e.nm, lp, rr->vx, W.s.vface, now);
                }
                else
                    W.s.vnorule++;
            }
            if (WS_FI("wvstop", 0) == 1)
                wv_line(W, key, e.nm, cur, lai, lmo, lhas ? &lp : nullptr, lsent);
            else if (!W.vline.empty())
                W.vline.clear();
        }
        if (valid(e.spk))
        {
            Ref ev = pref(e.spk, "AkAudioEvent");
            if (valid(ev))
            {
                std::string p = strip_class(x0::full_name(ev));
                const std::string *was = W.vl.find(key);
                const bool had = was != nullptr;
                const std::string wp = had ? *was : std::string();
                W.vl.put(key, p);
                if (had && wp != p && p.find("/Weapons/") == std::string::npos &&
                    p.compare(0, PFX().size(), PFX()) == 0)
                {
                    const std::string *vx = W.vx.find(key);
                    wv_send(W, e.nm, strip_dot(p.substr(PFX().size())), vx ? *vx : std::string(), W.s.vspk, now);
                }
            }
        }
    }
}

// Out-queue liveness is independent of the flush gate: pruning a tick with
// nothing to send must not advance `flushAt`, and the gate must not be what
// expires already delivered lines.
void ws_prune(Ws &W, double now)
{
    if (W.q.empty() || now - W.qAt < 0.03)
        return;
    W.qAt = now;
    size_t w = 0;
    for (size_t i = 0; i < W.q.size(); ++i)
        if (now - W.q[i].t < 0.6)
            W.q[w++] = std::move(W.q[i]);
    W.q.resize(w);
    if (W.q.size() > 30)
        W.q.erase(W.q.begin(), W.q.end() - 30);
}

bool pend_ply(const Ws &W)
{
    for (const auto &kv : W.pend)
        if (wlogic::pend_key_ply(kv.first))
            return true;
    return false;
}

void ws_flush(Ws &W, double now)
{
    ws_prune(W, now);
    const bool ply = pend_ply(W);
    const wlogic::FlushPlan plan = wlogic::flush_plan(now, W.flushAt, !W.pend.empty(), ply);
    if (!plan.emit)
        return;
    W.flushAt = now;
    bool pushed = false;
    for (auto &[key, n] : W.pend)
    {
        W.seq++;
        std::string ln = std::to_string(W.seq) + "," + key + "," + std::to_string((long long)std::floor(n));
        auto d = W.pdir.find(key);
        if (d != W.pdir.end())
            ln += sf(",d%.1f:%.1f", d->second.first, d->second.second);
        if (W.psil.count(key))
            ln += ",s1";
        auto sb = W.psub.find(key);
        if (sb != W.psub.end())
            ln += ",t" + sb->second;
        W.q.push_back({now, ln});
        W.s.sent++;
        pushed = true;
    }
    // A player shot bypasses the 30 ms batching gate and takes the priority
    // lane, which is throttled at 16 ms by the scheduler instead.
    if (pushed)
    {
        if (plan.ply)
            x0::io_urgent_p0("wshot");
        else
            x0::io_urgent("wshot");
    }
    W.pend.clear();
    W.pdir.clear();
    W.psil.clear();
    W.psub.clear();
}

// Root-set slots for shot FX plus preloaded weapon audio/Niagara. Preloading
// keeps a reserve free so it can never starve live shot pinning.
constexpr size_t kMaxRooted = 512;
std::vector<Ref> g_rooted;

void ws_pin(const Ref &a)
{
#ifndef S2M_CONSOLE_PURE
    if (!x0::asset_ready(a) || g_rooted.size() >= kMaxRooted)
        return;
    RC::Unreal::UObject *o = a.get();
    if (!o)
        return;
    RC::Unreal::FUObjectItem *it = RC::Unreal::FUObjectArray::IndexToObject(o->GetInternalIndex());
    if (!it || it->GetUObject() != o)
        return;
    if (it->IsRootSet())
        return; // never pin/unroot engine-owned root-set assets (or already pinned)
    it->SetRootSet();
    g_rooted.push_back(a);
#else
    (void)a;
#endif
}

void ws_unroot_all_i()
{
#ifndef S2M_CONSOLE_PURE
    for (const Ref &r : g_rooted)
    {
        if (RC::Unreal::UObject *o = r.get())
            if (RC::Unreal::FUObjectItem *it = RC::Unreal::FUObjectArray::IndexToObject(o->GetInternalIndex()))
                if (it->GetUObject() == o && it->IsRootSet())
                    it->UnsetRootSet();
    }
#endif
    g_rooted.clear();
    if (g_ws)
    {
        g_ws->preloadQ.reset();
        g_ws->evMiss.clear();
        g_ws->preSkAt = -1;
        for (auto &sk : g_ws->lastPreloadSk)
            sk.clear();
    }
}

Ref ws_asset(Ws &W, const std::string &p, bool pin = false, bool needNiagara = false,
             double missMinAge = wlogic::kEvMissTtl, std::string_view sk = {})
{
    const bool allowPin = pin && p.rfind("/Game/", 0) == 0 && p.find("VO_") == std::string::npos;
    auto it = W.ev.find(p);
    if (it != W.ev.end() && x0::asset_ready(it->second))
    {
        if (needNiagara && !x0::is_a(it->second, L"NiagaraSystem"))
            return {};
        if (allowPin)
            ws_pin(it->second);
        return it->second;
    }
    const double now = x0::now();
    // A live shot may retry earlier than the preload pass: an asset that was
    // missing during the join warm-up must not stay silent for the full
    // preload window.
    if (W.evMiss.is_cooling(p, now, missMinAge))
        return {};
    bool inFlight = false;
    Ref a = asset(p, &inFlight);
    if (x0::asset_ready(a))
    {
        if (needNiagara && !x0::is_a(a, L"NiagaraSystem"))
        {
            W.ev.erase(p);
            W.evMiss.record(p, now, sk);
            return {};
        }
        W.ev[p] = a;
        W.evMiss.erase(p);
        if (allowPin)
            ws_pin(a);
        return a;
    }
    W.ev.erase(p);
    // In-flight async packages are transient; leave the cooldown untouched so
    // the next step retries as soon as the load completes.
    if (!inFlight)
        W.evMiss.record(p, now, sk);
    return {};
}

// Weapon skeleton of a pawn's hands mesh: the same key the shot table is
// indexed by. "-" means "no weapon in hands" and never preloads anything.
std::string pawn_sk(const Ref &pawn)
{
    std::string sk = "-";
    Ref w = ocall(pawn, L"GetWeaponInHandsMeshComponent");
    if (valid(w))
    {
        Ref m = ocall(w, L"GetSkeletalMeshAsset");
        if (valid(m))
            sk = x0::obj_name(m);
    }
    if (!ws_safe(sk))
        sk = "-";
    return sk;
}

// Weapon skeleton of an already resolved component. A mirrored peer's synced
// SK_* weapon mesh is attached straight to the puppet, so the generic weapon
// in hands accessor never sees it. A non skeletal component (detector,
// artifact, empty slot) answers with an invalid asset and stays "-".
std::string comp_sk(const Ref &w)
{
    if (!valid(w))
        return "-";
    std::string sk = "-";
    Ref m = ocall(w, L"GetSkeletalMeshAsset");
    if (valid(m))
        sk = x0::obj_name(m);
    if (!ws_safe(sk))
        sk = "-";
    return sk;
}

// Queue the Wwise event, the suppressed switch set and the family Niagara
// systems for one weapon so its first shot does not pay for the loads.
// `fresh` is set when the skeleton differs from the last polled one: an
// unmapped weapon is a real miss only once, not on every refresh.
void pre_enqueue(Ws &W, const std::string &sk, bool fresh)
{
    if (sk.empty() || sk == "-")
        return;
    const WsTab &t = tab();
    auto it = t.shot.find(sk);
    if (it == t.shot.end())
    {
        if (fresh)
            W.s.premiss++;
        return;
    }
    const WsRow &row = it->second;
    auto fam = fam_of(row.fam);
    W.preloadQ.add(PFX() + row.ev, false, sk);
    W.preloadQ.add(wlogic::sil_flash_small(row.fam) ? wlogic::kSilFlashSmall : wlogic::kSilFlashMedium, true, sk);
    if (!fam.first.empty())
        W.preloadQ.add(wlogic::muzzle_path(fam.first), true, sk);
    if (!fam.second.empty())
        W.preloadQ.add(wlogic::trace_path(fam.second), true, sk);
}

// Refresh the preload set once per second: the three shared silencer switches
// first, then the local player's and every mirrored peer's equipped weapon.
// Known weapons are re-offered every second so a transient in-flight load is
// retried; only an actual skeleton change is counted as a new observation.
void preload_poll(Ws &W, double now)
{
    if (W.preloadQ.epoch_begin(x0::local_world_epoch()))
    {
        W.preSkAt = -1;
        W.preSk.clear();
        W.evMiss.clear();
        for (auto &sk : W.lastPreloadSk)
            sk.clear();
    }
    if (now - W.preSkAt < 1)
        return;
    W.preSkAt = now;
    // A failed preload queues its path and keeps the dedupe mark for the miss
    // cooldown, but nothing else ever clears that mark once the cooldown ends.
    // Sweep expired misses before the retries below so a path that outlived its
    // cooldown is forgotten and queued again on this very poll; a path that
    // resolved in the meantime is still served by the cache and stays deduped.
    W.evMiss.sweep_expired(now, [&](const std::string &path) {
        if (W.ev.find(path) == W.ev.end())
            W.preloadQ.forget(path);
    });
    W.preloadQ.add(wlogic::kSilSwitch, false);
    W.preloadQ.add(wlogic::kSilTail, false);
    W.preloadQ.add(wlogic::kSilRtpc, false);
    std::string lp = pawn_sk(local_pawn());
    const bool lpFresh = lp != W.preSk;
    // A fresh skeleton is a new observation of this weapon: whatever failed for
    // it before says nothing about the assets now bound to it.
    if (lpFresh)
        W.evMiss.erase_sk(lp);
    pre_enqueue(W, lp, lpFresh);
    W.preSk = std::move(lp);
    const int nv = std::min(x0::views(), (int)x0::kMaxClients);
    for (int v = 0; v < nv; ++v)
    {
        std::string psk = comp_sk(m01::puppet_weapon(v));
        if (psk == "-")
            psk = pawn_sk(m01::puppet(v));
        const bool fresh = psk != W.lastPreloadSk[(size_t)v];
        if (fresh)
            W.evMiss.erase_sk(psk);
        pre_enqueue(W, psk, fresh);
        W.lastPreloadSk[(size_t)v] = std::move(psk);
    }
}

// Resolve at most a couple of queued assets every 100 ms. The root-set
// reserve belongs to live shots: preloading waits instead of taking it.
void preload_step(Ws &W, double now)
{
    if (W.preloadQ.size() == 0 || !wlogic::preload_due(now, W.preNextAt))
        return;
    if (!wlogic::preload_headroom(g_rooted.size(), kMaxRooted))
        return;
    wlogic::PreloadItem it;
    int n = 0;
    int stepOk = 0;
    std::string stepSk;
    while (n < wlogic::kPreloadPerStep && W.preloadQ.pop(it))
    {
        ++n;
        if (!it.sk.empty())
            stepSk = it.sk;
        Ref a = ws_asset(W, it.path, true, it.niagara, wlogic::kEvMissTtl, it.sk);
        if (valid(a))
        {
            W.s.preok++;
            ++stepOk;
            continue;
        }
        W.s.premiss++;
        // A recorded miss keeps the dedupe mark for its cooldown; once it
        // expires (or the package is merely in flight) the mark is dropped so
        // the next poll queues the path again.
        if (!W.evMiss.is_cooling(it.path, now))
            W.preloadQ.forget(it.path);
    }
    W.preNextAt = now + wlogic::kPreloadGap;
    if (stepSk.empty())
        stepSk = W.preSk;
    x0::log(x0::LogLevel::Debug,
            sf("wshot.preload ok=%d sk=%s n=%d q=%d", stepOk > 0 ? 1 : 0,
               lf_quote(stepSk.empty() ? std::string("-") : stepSk).c_str(), n, (int)W.preloadQ.size()));
}

bool target_i(const std::string &nm, Ref &a, Ref &w, Ref &b)
{
    a = w = b = Ref{};
    if (is_ply(nm))
    {
        int pv = ply_view(nm);
        if (pv < 0)
            return false;
        a = m01::puppet(pv);
        if (!valid(a))
            return false;
        w = m01::puppet_weapon(pv);
        b = pref(a, "Mesh");
        return true;
    }
    uint64_t wa = 0, ma = 0;
    uint64_t aa = 0;
    try
    {
        aa = s2nat::actor(nm, wa, ma);
    }
    catch (...)
    {
        aa = 0;
    }
    if (aa)
    {
        Ref r = Ref::addr(aa);
        if (valid(r))
        {
            a = r;
            Ref rw = Ref::addr(wa), rb = Ref::addr(ma);
            if (wa && valid(rw))
                w = rw;
            if (ma && valid(rb))
                b = rb;
            return true;
        }
    }
    return false;
}

void muzzle(Ws &W, const Ref &a, const Ref &w, const Ref &body, const std::string &sk, Vec3 &L, Rot &R)
{
    if (valid(w))
    {
        std::optional<std::string> mz;
        auto it = W.mz.find(sk);
        if (it != W.mz.end())
            mz = it->second;
        else if (!W.mzNone.count(sk))
        {
            for (auto &s : tab().mz)
                if (sock_exists(w, s))
                {
                    mz = s;
                    break;
                }
            if (mz)
                W.mz[sk] = *mz;
            else
                W.mzNone.insert(sk);
        }
        if (mz)
        {
            sock_loc(w, *mz, L);
            sock_rot(w, *mz, R);
            return;
        }
        x0::call_v(w, L"K2_GetComponentLocation", L);
        Call c(w, L"K2_GetComponentRotation");
        if (c.run())
            c.rr(R);
        return;
    }
    if (valid(body) && sock_exists(body, "jnt_r_hand"))
    {
        sock_loc(body, "jnt_r_hand", L);
        rot(a, R);
        return;
    }
    Vec3 q;
    loc(a, q);
    L = Vec3{q.x, q.y, q.z + (valid(body) ? 140 : 50)};
    rot(a, R);
}

Ref spawn_fx(const Ref &lib, const Ref &a, const Ref &ns, const Vec3 &L, const Rot &R)
{
    if (!valid(lib) || !valid(a) || !x0::asset_ready(ns) || !x0::is_a(ns, L"NiagaraSystem"))
        return {};
    Call c(lib, L"SpawnSystemAtLocation");
    c.o(L"WorldContextObject", a).o(L"SystemTemplate", ns).v(L"Location", L).r(L"Rotation", R);
    c.v(L"Scale", Vec3{1, 1, 1})
        .b(L"bAutoDestroy", true)
        .b(L"bAutoActivate", true)
        .i(L"PoolingMethod", 0)
        .b(L"bPreCullCheck", true);
    return c.run() ? c.ro() : Ref{};
}

void tr_kill(const Ref &c)
{
    if (valid(c))
        Call(c, L"K2_DestroyComponent").o(L"Object", c).run();
}

void tr_add(Ws &W, const Ref &c, const Vec3 &L, const Rot &R)
{
    if (!valid(c))
        return;
    if (W.tr.size() >= 64)
    {
        tr_kill(W.tr.front().c);
        W.tr.erase(W.tr.begin());
    }
    double p = nola::math::deg_to_rad(R.pitch), y = nola::math::deg_to_rad(R.yaw);
    W.tr.push_back({c, L, Vec3{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)}, x0::now()});
}

void tr_tick(Ws &W)
{
    if (W.tr.empty())
        return;
    double now = x0::now(), spd = WS_FD("wstrspd", 32000), life = WS_FD("wstrlife", 0.45);
    std::vector<Ws::Tr> keep;
    for (auto &t : W.tr)
    {
        double age = now - t.t0;
        if (!valid(t.c))
            continue;
        if (age >= life)
        {
            tr_kill(t.c);
            continue;
        }
        double k = spd * age;
        Call(t.c, L"K2_SetWorldLocation")
            .v(L"NewLocation", Vec3{t.o.x + t.d.x * k, t.o.y + t.d.y * k, t.o.z + t.d.z * k})
            .b(L"bSweep", false)
            .b(L"bTeleport", false)
            .run();
        keep.push_back(t);
    }
    W.tr = std::move(keep);
}

void ws_fx(Ws &W, const std::string &nm, const std::string &sk, bool tr, std::optional<std::pair<double, double>> aim,
           uint64_t key, bool retry, bool sil);
bool ws_far_fx(Ws &W, const std::string &nm, const std::string &sk, bool tr,
               const std::optional<std::pair<double, double>> &aim, bool sil, std::string *why = nullptr);
std::string far_diag(const std::string &nm);
bool target_i(const std::string &nm, Ref &a, Ref &w, Ref &b);

void ws_retry_tick(Ws &W, double now)
{
    if (W.fxDone.size() > 512)
        W.fxDone.clear();
    const uint64_t ep = x0::local_world_epoch();
    if (ep && W.worldEpoch && ep != W.worldEpoch)
    {
        W.fxq.clear();
        W.fxPending.clear();
        W.fxDone.clear();
        W.vfix.clear();
        W.vfixMap.clear();
        W.vfixBuilt = false;
        W.vfixEpoch = 0;
        W.npcSil.clear();
        W.evMiss.clear();
    }
    if (ep)
        W.worldEpoch = ep;
    if (W.fxq.empty())
        return;
    std::vector<FxPend> cur = std::exchange(W.fxq, {});
    std::vector<FxPend> keep;
    for (auto &p : cur)
    {
        if (W.fxDone.count(p.key))
        {
            W.fxPending.erase(p.key);
            continue;
        }
        if (now >= p.next)
        {
            Ref ta, tw, tb;
            if (target_i(p.nm, ta, tw, tb))
            {
                std::optional<std::pair<double, double>> aim;
                if (p.hasAim)
                    aim = std::make_pair(p.ap, p.ay);
                W.fxPending.erase(p.key);
                ws_fx(W, p.nm, p.sk, p.tr, aim, p.key, false, p.sil);
                if (W.fxDone.count(p.key))
                    continue;
                W.fxPending.insert(p.key);
            }
            else if (p.farBody)
            {
                std::optional<std::pair<double, double>> aim;
                if (p.hasAim)
                    aim = std::make_pair(p.ap, p.ay);
                std::string why;
                if (ws_far_fx(W, p.nm, p.sk, p.tr, aim, p.sil, &why))
                {
                    W.fxPending.erase(p.key);
                    W.fxDone.insert(p.key);
                    W.s.pfar++;
                    if (nola::diag::enabled())
                        nola::diag::note("C7|fx|" + p.nm, "far-body-fx", now, [&] {
                            return "wshot.diag ok=1 act=far_body_retry seq=" + std::to_string(p.key) +
                                   " nm=" + lf_quote(p.nm) + " sk=" + lf_quote(p.sk) + far_diag(p.nm) +
                                   nola::time::st(x0::wall_ms());
                        });
                    continue;
                }
                if (fx::retry_allowed(now, p.until))
                {
                    p.next = now + 0.1;
                    p.tries++;
                    keep.push_back(std::move(p));
                    continue;
                }
                W.fxPending.erase(p.key);
                W.fxDone.insert(p.key);
                W.s.pfar++;
                (is_ply(p.nm) ? W.s.pnotgt : W.s.notgt)++;
                if (nola::diag::enabled())
                    nola::diag::note("C7|fx|" + p.nm, "far-body-terminal", now, [&] {
                        return "wshot.diag ok=0 act=far_body_terminal why=" + lf_quote(why) +
                               " seq=" + std::to_string(p.key) + " nm=" + lf_quote(p.nm) + " sk=" + lf_quote(p.sk) +
                               " tries=" + std::to_string(p.tries) + far_diag(p.nm) + nola::time::st(x0::wall_ms());
                    });
                continue;
            }
            p.next = now + 0.1;
            p.tries++;
        }
        if (!fx::retry_allowed(now, p.until))
        {
            W.fxPending.erase(p.key);
            W.fxDone.insert(p.key);
            (is_ply(p.nm) ? W.s.pnotgt : W.s.notgt)++;
            if (nola::diag::enabled())
                nola::diag::note("C7|fx|" + p.nm, "no-target", now, [&] {
                    return "wshot.diag ok=0 act=drop why=no_target seq=" + std::to_string(p.key) +
                           " nm=" + lf_quote(p.nm) + " sk=" + lf_quote(p.sk) + " tries=" + std::to_string(p.tries) +
                           nola::time::st(x0::wall_ms());
                });
            continue;
        }
        keep.push_back(std::move(p));
    }
    for (auto &k : keep)
        W.fxq.push_back(std::move(k));
}

bool ws_far_body(const std::string &nm)
{
    if (!is_ply(nm))
        return false;
    int pv = ply_view(nm);
    if (pv < 0)
        return false;
    const x0::Snap &sn = x0::remote(pv);
    Ref lp = local_pawn();
    Vec3 q;
    if (!sn.ok || !sn.has_pos || !valid(lp) || !loc(lp, q))
        return false;
    const double dx = sn.x - q.x, dy = sn.y - q.y, dz = sn.z - q.z;
    const double lim = std::max(1000.0, WS_FD("wsfar", 12000));
    return fx::classify_far(std::sqrt(dx * dx + dy * dy + dz * dz), lim) != 0.0;
}

std::string far_diag(const std::string &nm)
{
    int pv = ply_view(nm);
    if (pv < 0)
        return " pv=-1";
    const x0::Snap &sn = x0::remote(pv);
    Ref lp = local_pawn();
    char b[260];
    snprintf(b, sizeof b, " pv=%d sn_ok=%d has_pos=%d has_pt=%d age_ms=%.0f pos=%.0f,%.0f,%.0f yaw=%.1f local=%s", pv,
             sn.ok ? 1 : 0, sn.has_pos ? 1 : 0, sn.has_pt ? 1 : 0, sn.recv >= 0 ? (x0::now() - sn.recv) * 1000.0 : -1.0,
             sn.x, sn.y, sn.z, sn.yaw, valid(lp) ? "ok" : "none");
    return b;
}

bool ws_sil_sfx(Ws &W, const Ref &ak, const Ref &ev, const Vec3 &L, const Rot &R, const Ref &wc)
{
    Ref swSil = ws_asset(W, wlogic::kSilSwitch, true, false, wlogic::kEvMissLiveAge);
    if (!valid(swSil))
        return false;
    Call sp(ak, L"SpawnAkComponentAtLocation");
    sp.o(L"WorldContextObject", wc)
        .o(L"AkEvent", ev)
        .v(L"Location", L)
        .r(L"Orientation", R)
        .b(L"AutoPost", false)
        .b(L"AutoDestroy", true);
    Ref c = sp.run() ? sp.ro() : Ref{};
    if (!valid(c))
        return false;
    Call(c, L"SetSwitch").o(L"SwitchValue", swSil).run();
    Ref swTail = ws_asset(W, wlogic::kSilTail, true, false, wlogic::kEvMissLiveAge);
    if (valid(swTail))
        Call(c, L"SetSwitch").o(L"SwitchValue", swTail).run();
    Ref rtpc = ws_asset(W, wlogic::kSilRtpc, true, false, wlogic::kEvMissLiveAge);
    if (valid(rtpc))
        Call(c, L"SetRTPCValue").o(L"RTPCValue", rtpc).f(L"Value", 1.0f).i(L"InterpolationTimeMs", 0).run();
    W.vuid = W.vuid % 1000000 + 1;
    struct
    {
        int32_t linkage;
        int32_t uuid;
        uint32_t fnIdx;
        uint32_t fnNum;
        uint64_t target;
    } li{-1, 147000000 + W.vuid, 0, 0, c.address()};
    Call pe(c, L"PostAkEventAndWaitForEnd");
    pe.o(L"AkEvent", ev).raw(L"LatentInfo", &li, (int)sizeof li);
    return pe.run() && pe.ri() != 0;
}

// Shared muzzle/trace emitter. Normal shots pass the resolved actor,
// weapon and body; a far-body shot passes the remote anchor as the
// world position with no local actor. `wc` is only the world context.
void fx_emit(Ws &W, bool ply, const std::string &nm, const std::string &sk, bool tr,
             const std::optional<std::pair<double, double>> &aim, const Ref &wc, const Ref &w, const Ref &body,
             const Vec3 &L, Rot &R, bool far, bool sil)
{
    (void)body;
    const double now = x0::now();
    if (now - W.budAt >= 1)
    {
        W.budAt = now;
        W.bud = 0;
    }
    if (W.bud >= WS_FI("wsmax", 30))
    {
        W.s.cap++;
        return;
    }
    W.bud++;
    const WsRow &row = shot_row(sk);
    auto fam = fam_of(row.fam);
    Ref ev = ws_asset(W, PFX() + row.ev, true, false, wlogic::kEvMissLiveAge, sk);
    Ref ak = x0::find_path(L"/Script/AkAudio.Default__AkGameplayStatics");
    if (valid(ev))
    {
        bool sfxDone = false;
        if (sil)
        {
            try
            {
                sfxDone = ws_sil_sfx(W, ak, ev, L, R, wc);
            }
            catch (...)
            {
                sfxDone = false;
            }
            if (sfxDone)
                W.s.psil++;
        }
        if (!sfxDone)
            Call(ak, L"PostEventAtLocation")
                .o(L"AkEvent", ev)
                .v(L"Location", L)
                .r(L"Orientation", R)
                .o(L"WorldContextObject", wc)
                .run();
    }
    else
        W.s.noev++;
    Ref nf = x0::find_path(L"/Script/Niagara.Default__NiagaraFunctionLibrary");
    Ref ns;
    if (sil)
    {
        ns = ws_asset(W, wlogic::sil_flash_small(row.fam) ? wlogic::kSilFlashSmall : wlogic::kSilFlashMedium, true,
                      true, wlogic::kEvMissLiveAge, sk);
    }
    if (!valid(ns))
        ns = ws_asset(W, wlogic::muzzle_path(fam.first), true, true, wlogic::kEvMissLiveAge, sk);
    if (valid(ns))
        spawn_fx(nf, wc, ns, L, R);
    if (tr)
    {
        Ref ts = ws_asset(W, wlogic::trace_path(fam.second), true, true, wlogic::kEvMissLiveAge, sk);
        if (valid(ts))
        {
            Rot TR = R;
            if (aim)
            {
                Vec3 eye = L;
                Vec3 q;
                if (!far && loc(wc, q))
                    eye = Vec3{q.x, q.y, q.z + WS_FD("wstreye", 64)};
                double p = nola::math::deg_to_rad(aim->first), y = nola::math::deg_to_rad(aim->second),
                       D = WS_FD("wstraim", 3000);
                Vec3 t{eye.x + std::cos(p) * std::cos(y) * D, eye.y + std::cos(p) * std::sin(y) * D,
                       eye.z + std::sin(p) * D};
                double dx = t.x - L.x, dy = t.y - L.y, dz = t.z - L.z, h = std::sqrt(dx * dx + dy * dy);
                TR = Rot{nola::math::rad_to_deg(std::atan2(dz, h)), nola::math::rad_to_deg(std::atan2(dy, dx)), 0};
                W.s.pdir++;
            }
            Ref c = spawn_fx(nf, wc, ts, L, TR);
            if (WS_FI("wstrfly", 1) == 1)
                tr_add(W, c, L, TR);
        }
        if (ply && valid(ts))
            W.s.ptr++;
    }
    if (!ply)
    {
        W.s.play++;
        return;
    }
    W.s.pplay++;
    ::m01::note_partner_shot(ply_view(nm));
    if (valid(ev))
        W.s.psnd++;
    if (valid(ns))
        W.s.pmz++;
    if (valid(w))
        W.s.pw++;
    if (far)
        ++W.s.pfarfx;
    W.plyRx = sk;
}

// The partner is only represented by the far body. The host snapshot
// still gives the pawn position, so play the same muzzle/trace at that
// anchor instead of suppressing the event. Returns false when there is
// no usable snapshot (the caller then keeps the counted suppression).
bool ws_far_fx(Ws &W, const std::string &nm, const std::string &sk, bool tr,
               const std::optional<std::pair<double, double>> &aim, bool sil, std::string *why)
{
    int pv = ply_view(nm);
    if (pv < 0)
    {
        if (why)
            *why = "view";
        return false;
    }
    const x0::Snap &sn = x0::remote(pv);
    if (!sn.ok)
    {
        if (why)
            *why = "snap";
        return false;
    }
    if (!sn.has_pos)
    {
        if (why)
            *why = "pos";
        return false;
    }
    auto a = fx::far_anchor(sn.ok, sn.has_pos, sn.x, sn.y, sn.z, sn.has_pt, sn.pt, sn.yaw, WS_FD("wseye", 140));
    if (!a.ok)
    {
        if (why)
            *why = "anchor";
        return false;
    }
    Ref wc = local_pawn();
    if (!valid(wc))
    {
        if (why)
            *why = "context";
        return false;
    }
    Vec3 L{a.x, a.y, a.z};
    Rot R{a.pitch, a.yaw, 0};
    if (tr)
    {
        // A far body cannot report a muzzle socket; step the flash/trace
        // slightly forward so it does not sit inside the partner mesh.
        double y = nola::math::deg_to_rad(a.yaw);
        L.x += std::cos(y) * 18;
        L.y += std::sin(y) * 18;
    }
    fx_emit(W, true, nm, sk, tr, aim, wc, Ref{}, Ref{}, L, R, true, sil);
    return true;
}

void ws_fx(Ws &W, const std::string &nm, const std::string &sk, bool tr,
           std::optional<std::pair<double, double>> aim = std::nullopt, uint64_t key = 0, bool retry = true,
           bool sil = false)
{
    Ref a, w, body;
    bool ply = is_ply(nm);
    const double now = x0::now();
    const uint64_t fxq = key ? key : ++W.s.sq;
    if (key && W.fxDone.count(key))
    {
        W.s.fxdup++;
        return;
    }
    if (key && W.fxPending.count(key))
    {
        W.s.fxdup++;
        return;
    }
    if (!target_i(nm, a, w, body))
    {
        if (ply && ws_far_body(nm))
        {
            std::string why;
            if (ws_far_fx(W, nm, sk, tr, aim, sil, &why))
            {
                W.fxDone.insert(fxq);
                W.s.pfar++;
                if (nola::diag::enabled())
                    nola::diag::note("C7|fx|" + nm, "far-body-fx", now, [&] {
                        return "wshot.diag ok=1 act=far_body_fx seq=" + std::to_string(fxq) + " nm=" + lf_quote(nm) +
                               " sk=" + lf_quote(sk) + " sil=" + (sil ? "1" : "0") + far_diag(nm) +
                               nola::time::st(x0::wall_ms());
                    });
                return;
            }
            int pv = ply_view(nm);
            if (retry && (!ply || ply_view(nm) >= 0) && !W.fxPending.count(fxq) && W.fxq.size() < 24)
            {
                FxPend p;
                p.until = now + std::max(0.2, WS_FD("wsretry", 1.2));
                p.next = now + 0.1;
                p.nm = nm;
                p.sk = sk;
                p.tr = tr;
                p.sil = sil;
                p.key = fxq;
                p.farBody = true;
                if (aim)
                {
                    p.hasAim = true;
                    p.ap = aim->first;
                    p.ay = aim->second;
                }
                W.fxPending.insert(fxq);
                W.fxq.push_back(std::move(p));
                W.s.pretry++;
                if (nola::diag::enabled())
                    nola::diag::note("C7|fx|" + nm, "far-anchor-retry", now, [&] {
                        return "wshot.diag ok=0 act=far_anchor_retry why=" + lf_quote(why) +
                               " seq=" + std::to_string(fxq) + " view=" + std::to_string(pv) + " nm=" + lf_quote(nm) +
                               far_diag(nm) + nola::time::st(x0::wall_ms());
                    });
                return;
            }
            W.fxDone.insert(fxq);
            W.fxPending.erase(fxq);
            W.s.pfar++;
            if (!retry || W.fxq.size() >= 24)
                W.s.cap++;
            if (nola::diag::enabled())
                nola::diag::note("C7|fx|" + nm, "far-body-terminal", now, [&] {
                    return "wshot.diag ok=0 act=far_body_terminal why=" + lf_quote(why) +
                           " seq=" + std::to_string(fxq) + " view=" + std::to_string(pv) +
                           " stop=" + (W.fxq.size() >= 24 ? "queue_full" : "no_retry") + far_diag(nm) +
                           nola::time::st(x0::wall_ms());
                });
            return;
        }
        if (retry && (!ply || ply_view(nm) >= 0) && !W.fxPending.count(fxq) && W.fxq.size() < 24)
        {
            FxPend p;
            p.until = now + std::max(0.2, WS_FD("wsretry", 1.2));
            p.next = now + 0.1;
            p.nm = nm;
            p.sk = sk;
            p.tr = tr;
            p.sil = sil;
            p.key = fxq;
            p.farBody = ply;
            if (aim)
            {
                p.hasAim = true;
                p.ap = aim->first;
                p.ay = aim->second;
            }
            W.fxPending.insert(fxq);
            W.fxq.push_back(std::move(p));
            W.s.pretry++;
            if (nola::diag::enabled())
                nola::diag::note("C7|fx|" + nm, "retry-queued", now, [&] {
                    return "wshot.diag ok=0 act=retry_queued why=no_target seq=" + std::to_string(fxq) +
                           " nm=" + lf_quote(nm) + " sk=" + lf_quote(sk) + nola::time::st(x0::wall_ms());
                });
            return;
        }
        (ply ? W.s.pnotgt : W.s.notgt)++;
        W.fxDone.insert(fxq);
        W.fxPending.erase(fxq);
        if (nola::diag::enabled())
            nola::diag::note("C7|fx|" + nm, "no-target", now, [&] {
                return "wshot.diag ok=0 act=drop why=no_target seq=" + std::to_string(fxq) + " nm=" + lf_quote(nm) +
                       " sk=" + lf_quote(sk) + nola::time::st(x0::wall_ms());
            });
        return;
    }
    W.fxDone.insert(fxq);
    W.fxPending.erase(fxq);
    if (nola::diag::enabled())
        nola::diag::note("C7|fx|" + nm, "target-ok", now, [&] {
            return "wshot.diag ok=1 act=target_ok seq=" + std::to_string(fxq) + " nm=" + lf_quote(nm) +
                   " sk=" + lf_quote(sk) + " sil=" + (sil ? "1" : "0") + nola::time::st(x0::wall_ms());
        });
    Vec3 L;
    Rot R;
    muzzle(W, a, w, body, sk, L, R);
    if (ply && WS_FI("wsaim", 1) == 1)
    {
        int pv = ply_view(nm);
        if (pv >= 0)
        {
            const x0::Snap &s = x0::remote(pv);
            if (s.ok && s.has_pt)
                R = Rot{s.pt, s.yaw, 0};
        }
    }
    fx_emit(W, ply, nm, sk, tr, aim, a, w, body, L, R, false, sil);
}

// Plays `ev` on a spawned component so the line can be stopped later. An empty `vx` skips the
// voice switch and plays the event's default voice; `out` receives the component on success.
bool wv_switch(Ws &W, const Ref &G, const Ref &ev, const std::string &vx, const Vec3 &L, const Ref &a,
               Ref *out = nullptr)
{
    Ref sw;
    if (!vx.empty())
    {
        sw = ws_asset(W, "/Game/_STALKER2/Audio/WwiseAudio/Switches/Voiceover/Voice/Voice-" + vx + ".Voice-" + vx,
                      false, false, wlogic::kEvMissLiveAge);
        if (!valid(sw))
            return false;
    }
    Rot R;
    rot(a, R);
    Call sp(G, L"SpawnAkComponentAtLocation");
    sp.o(L"WorldContextObject", a)
        .o(L"AkEvent", ev)
        .v(L"Location", L)
        .r(L"Orientation", R)
        .b(L"AutoPost", false)
        .b(L"AutoDestroy", true);
    Ref c = sp.run() ? sp.ro() : Ref{};
    if (!valid(c))
        return false;
    if (valid(sw))
        Call(c, L"SetSwitch").o(L"SwitchValue", sw).run();
    W.vuid = W.vuid % 1000000 + 1;
    struct
    {
        int32_t linkage;
        int32_t uuid;
        uint32_t fnIdx;
        uint32_t fnNum;
        uint64_t target;
    } li{-1, 146000000 + W.vuid, 0, 0, c.address()};
    Call pe(c, L"PostAkEventAndWaitForEnd");
    pe.o(L"AkEvent", ev).raw(L"LatentInfo", &li, (int)sizeof li);
    if (!pe.run() || pe.ri() == 0)
        return false;
    if (out)
        *out = c;
    return true;
}

// True when the receiver's own copy of the NPC has a voice montage running.
bool wv_own(Ws &W, const Ref &a, const Ref &body)
{
    VEnt e;
    Ref bi = ocall(valid(body) ? body : pref(a, "Mesh"), L"GetAnimInstance");
    if (valid(bi))
    {
        e.bi = bi;
        Ref fa = ocall(pref(bi, "FaceData.FaceMeshComponent"), L"GetAnimInstance");
        if (valid(fa))
            e.fa = fa;
    }
    std::string ap;
    if (wv_mont(W, e, ap))
        return true;
    Ref fa2 = ocall(ocall(a, L"GetAnimatedFaceMeshComponent"), L"GetAnimInstance");
    if (!valid(fa2) || (valid(e.fa) && fa2.address() == e.fa.address()))
        return false;
    VEnt f;
    f.fa = fa2;
    return wv_mont(W, f, ap).has_value();
}

// ---- receiver: subtitle toast ----
#ifndef S2M_CONSOLE_PURE
constexpr const char *kSubToast = "wsub";

// The game's own subtitle setting (AreSubtitlesEnabled). Subtitles count as on when no object answers.
bool sub_enabled(Ws &W, double now)
{
    if (now - W.subEnAt < 5.0)
        return W.subEn;
    W.subEnAt = now;
    bool en = true;
    const char *src = "default";
    static const wchar_t *const kHolders[] = {L"GameUserSettings", L"GameInstance", L"PlayerController",
                                              L"W_DialogueView_C", L"SubtitleView_C"};
    for (const wchar_t *cls : kHolders)
    {
        const Ref o = x0::first_of(cls);
        if (!valid(o))
            continue;
        Call c(o, L"AreSubtitlesEnabled");
        if (c.run())
        {
            en = c.rb();
            src = "fn";
            break;
        }
    }
    if (!W.subEnLogged || en != W.subEn)
    {
        W.subEnLogged = true;
        LOG(sf("wshot.sub_cfg enabled=%d src=%s", en ? 1 : 0, src));
    }
    W.subEn = en;
    return en;
}

void sub_show(Ws &W, const WsEnt &e, const std::string &lf, double now)
{
    if (e.sub_text.empty())
        return;
    if (WS_FI("vsub", 1) != 1 || !sub_enabled(W, now))
    {
        W.s.suboff++;
        return;
    }
    const wsub::Sub s{e.sub_name, e.sub_text};
    const double ttl = wsub::ttl_s(s);
    x0::ui_corner(kSubToast, wsub::toast(s), ttl);
    W.subCur = Ws::SubCur{e.nm, lf};
    W.s.subshow++;
    LOG(sf("wshot.sub_show line=%s npc=%s chars=%d ttl_s=%.1f", lf.c_str(), e.nm.c_str(),
           static_cast<int>(wsub::cp_count(s.text)), ttl));
}

// Removes the toast when it belongs to `nm`'s line `lf` (an empty `lf` matches any line of that NPC).
void sub_clear_if(Ws &W, const std::string &nm, const std::string &lf)
{
    if (!W.subCur || W.subCur->nm != nm || (!lf.empty() && W.subCur->lf != lf))
        return;
    x0::ui_corner_clear(kSubToast);
    W.subCur.reset();
}
#else
void sub_show(Ws &, const WsEnt &, const std::string &, double)
{
}
void sub_clear_if(Ws &, const std::string &, const std::string &)
{
}
#endif

// ---- receiver: the game's own spoken-line posts ----
// Brackets the calls that post a mirrored line so the tap does not mistake NOLA's post for the game's.
struct VoMirror
{
    VoMirror()
    {
        s2m_audio_vo_mirror(1);
    }
    ~VoMirror()
    {
        s2m_audio_vo_mirror(0);
    }
    VoMirror(const VoMirror &) = delete;
    VoMirror &operator=(const VoMirror &) = delete;
};

// Names of the loaded spoken-line events, so a post seen by the tap can be reported by name.
void vo_names_scan(Ws &W, double now)
{
    W.voNamesAt = now;
    for (const Ref &o : x0::all_of(L"AkAudioEvent", 5))
    {
        if (!valid(o))
            continue;
        const std::string n = x0::obj_name(o);
        if (wvoice::vo_name(n))
            W.voNames.emplace(s2m_audio_logic::ak_fnv1(n.c_str()), n);
    }
}

// Address of the actor a Wwise game object belongs to; zero when the object cannot be resolved.
uint64_t vo_owner_addr(uint64_t obj)
{
    const Ref c = Ref::addr(obj);
    if (!valid(c))
        return 0;
    const Ref ow = ocall(c, L"GetOwner");
    return valid(ow) ? ow.address() : 0;
}

// The actor a Wwise game object belongs to, or the raw object id when it cannot be resolved.
std::string vo_owner(uint64_t obj)
{
    const Ref c = Ref::addr(obj);
    if (valid(c))
    {
        const Ref ow = ocall(c, L"GetOwner");
        return x0::obj_name(valid(ow) ? ow : c);
    }
    return sf("0x%llx", static_cast<unsigned long long>(obj));
}

// Moves the game's own Wwise posts from the audio ring into the short history, and logs the ones that
// are spoken lines. Names resolve only around a relayed dialogue: the scan of loaded events is rare.
void vo_pump(Ws &W, double now)
{
    if (!W.voTapOn)
        return;
    const uint64_t nowMs = GetTickCount64();
    uint32_t id = 0;
    uint64_t obj = 0, at = 0;
    for (int n = 0; n < 512 && s2m_audio_vo_next(&W.voCursor, &id, &obj, &at); ++n)
    {
        W.voPosts.add(wvoice::LocalPost{id, obj, at}, nowMs);
        W.s.vlocal++;
        if (now - W.vRelayAt > 120.0)
            continue;
        auto it = W.voNames.find(id);
        if (it == W.voNames.end() && now - W.voNamesAt >= 20.0)
        {
            vo_names_scan(W, now);
            it = W.voNames.find(id);
        }
        if (it == W.voNames.end() || !wvoice::vo_name(it->second))
            continue;
        const double *lg = W.voLogged.find(id);
        if (lg && now - *lg < 3.0)
            continue;
        W.voLogged.put(id, now);
        LOG(sf("wshot.voice_local ev=%s id=0x%08x obj=%s t=%.2f", it->second.c_str(), id, vo_owner(obj).c_str(),
               now - static_cast<double>(nowMs > at ? nowMs - at : 0) / 1000.0));
    }
    W.voPosts.prune(nowMs);
}

// Ends the voice component an NPC is playing, if it still exists; an auto-destroyed component that
// already finished is only forgotten.
bool wv_stop_cur(Ws &W, const std::string &nm, int &stat)
{
    return wvoice::stop_current(
        W.vcur, nm, [](const Ref &c) { return valid(c); },
        [&](const Ref &c) {
            if (x0::call0(c, L"Stop"))
                stat++;
        });
}

// Host stop entry: ends the NPC's mirrored line only when it is the line the host cut.
void wv_stop_rx(Ws &W, const WsEnt &e)
{
    W.s.vxrx++;
    if (WS_FI("wvoice", 0) < 1 || WS_FI("wvstop", 0) != 1)
        return;
    const std::string lf = wvoice::leaf(e.pl);
    sub_clear_if(W, e.nm, lf);
    const int before = W.s.vxstop;
    wvoice::stop_if_leaf(
        W.vcur, e.nm, lf, [](const Ref &c) { return valid(c); },
        [&](const Ref &c) {
            if (x0::call0(c, L"Stop"))
                W.s.vxstop++;
        });
    if (W.s.vxstop > before)
        LOG(sf("wshot.voice_stop line=%s npc=%s", lf.c_str(), e.nm.c_str()));
}

// True when the receiver took the line: played it, or left it to its own game, which already said it.
// Its subtitle shows in either case.
bool wv_play_line(Ws &W, const WsEnt &e, double now)
{
    const bool stopOn = WS_FI("wvstop", 0) == 1, ownOn = WS_FI("wvown", 0) == 1;
    const std::string lf = wvoice::leaf(e.pl);
    const Ws::VGap *g = W.vgap.find(e.nm);
    if (wvoice::gap_cap(g != nullptr, g ? now - g->t : 0.0, stopOn, !g || g->lf == lf))
    {
        W.s.cap++;
        return false;
    }
#ifndef S2M_CONSOLE_PURE
    if (s2m_solo_scene_take() || s2m_lock::in_scene() || s2m_qbranch_dlg_active())
    {
        W.vDlgUntil = now + 1.0;
        W.s.cap++;
        return false;
    }
    if (now < W.vDlgUntil)
    {
        W.s.cap++;
        return false;
    }
    if (s2nat::dead(e.nm))
        return false;
#endif
    Ref a, w, body;
    if (!target_i(e.nm, a, w, body))
    {
        W.s.notgt++;
        return false;
    }
    if (!x0::call_b(a, L"IsAlive", true))
        return false;
    if (ownOn && wvoice::own_mute(ownOn, wv_own(W, a, body)))
    {
        W.s.vown++;
        if (now - W.vownLog >= 10)
        {
            W.vownLog = now;
            LOG(sf("wshot.voice_own_mute line=%s npc=%s", lf.c_str(), e.nm.c_str()));
        }
        return false;
    }
    std::string pl = (!e.pl.empty() && e.pl[0] == '/') ? e.pl : (PFX() + e.pl);
    if (!has_dot_leaf(pl))
        pl = pl + "." + last_seg(pl);
    Ref ev = ws_asset(W, pl, false, false, wlogic::kEvMissLiveAge);
    if (!valid(ev))
    {
        W.s.noev++;
        return true;
    }
    // Did the receiver's own game already post this line's event? The tap sees Wwise posts by event id,
    // and a Wwise event's id is the hash of its name, which is the asset's leaf.
    const uint32_t evId = s2m_audio_logic::ak_fnv1(lf.c_str());
    W.voNames.emplace(evId, lf);
    W.vRelayAt = now;
    vo_pump(W, now);
    const uint64_t nowMs = GetTickCount64();
    // Only a post made on this NPC's own copy counts; the same event posted by another actor says nothing
    // about this one, and a game object that cannot be resolved is never tied.
    const uint64_t actorAddr = a.address();
    const wvoice::LocalPost *lp = W.voPosts.latest_if(
        evId, 0, [&](const wvoice::LocalPost &p) { return wvoice::tied(vo_owner_addr(p.obj), actorAddr); });
    const wvoice::LocalPost *lpAny = lp ? lp : W.voPosts.latest(evId);
    const double lage = lp ? static_cast<double>(nowMs > lp->ms ? nowMs - lp->ms : 0) / 1000.0 : -1.0;
    const int localMs = lpAny ? static_cast<int>(nowMs > lpAny->ms ? nowMs - lpAny->ms : 0) : -1;
    const int tiedOwn = lp ? 1 : 0;
    W.vgap.put(e.nm, Ws::VGap{now, lf});
    if (wvoice::local_dup(lp != nullptr, lage))
    {
        W.s.vldup++;
        LOG(sf("wshot.voice_dup_local line=%s npc=%s id=0x%08x local_ms=%d obj=%s", lf.c_str(), e.nm.c_str(), evId,
               localMs, vo_owner(lp->obj).c_str()));
        return true;
    }
    if (stopOn)
        wv_stop_cur(W, e.nm, W.s.vnew);
    sub_clear_if(W, e.nm, std::string());
    VoMirror mirror;
    auto played = [&](const char *via, bool sw, const Ref &c) {
        if (stopOn && valid(c))
            W.vcur.put(e.nm, wvoice::Playing<Ref>{c, lf, now, evId, GetTickCount64(), c.address(), actorAddr});
        LOG(sf("wshot.voice_play line=%s npc=%s via=%s sw=%d id=0x%08x local_ms=%d tied=%d", lf.c_str(), e.nm.c_str(),
               via, sw ? 1 : 0, evId, localMs, tiedOwn));
    };
    Vec3 q;
    loc(a, q);
    Vec3 L{q.x, q.y, q.z + (valid(body) ? 160 : 70)};
    if (valid(body) && sock_exists(body, "jnt_head"))
    {
        Vec3 h;
        if (sock_loc(body, "jnt_head", h))
            L = h;
    }
    Ref G = x0::find_path(L"/Script/AkAudio.Default__AkGameplayStatics");
    bool hasVx = e.n >= 48 && e.n <= 90;
    Ref pc;
    if (WS_FI("wvsw", 0) == 1 && hasVx)
    {
        bool r = false;
        try
        {
            r = wv_switch(W, G, ev, std::string(1, (char)(int)e.n), L, a, &pc);
        }
        catch (const std::exception &ex)
        {
            ws_err(W, "voice_switch", what(ex));
        }
        if (r)
        {
            W.s.vsw++;
            W.s.vplay++;
            played("comp", true, pc);
            return true;
        }
        W.s.vswf++;
    }
    // A line with no usable voice switch still has to be stoppable: spawn the component with the
    // event's default voice instead of the fire-and-forget post.
    if (stopOn)
    {
        bool r = false;
        pc = Ref{};
        try
        {
            r = wv_switch(W, G, ev, std::string(), L, a, &pc);
        }
        catch (const std::exception &ex)
        {
            ws_err(W, "voice_comp", what(ex));
        }
        if (r && valid(pc))
        {
            W.s.vcomp++;
            W.s.vplay++;
            played("comp", false, pc);
            return true;
        }
    }
    Rot R;
    rot(a, R);
    Call(G, L"PostEventAtLocation")
        .o(L"AkEvent", ev)
        .v(L"Location", L)
        .r(L"Orientation", R)
        .o(L"WorldContextObject", a)
        .run();
    W.s.vplay++;
    played("post", false, Ref{});
    return true;
}

void wv_play(Ws &W, const WsEnt &e, double now)
{
    if (WS_FI("wvoice", 0) < 1)
        return;
    const std::string lf = wvoice::leaf(e.pl);
    const Ws::VGap *g = W.vgap.find(e.nm);
    // The host sends a line again once its subtitle text could be read; that entry only adds the text,
    // whenever it arrives while the NPC is still playing that line.
    const wvoice::Playing<Ref> *cur = W.vcur.peek(e.nm);
    const bool playingSame = cur && cur->lf == lf && valid(cur->h) && now - cur->t <= wvoice::kCurTtl;
    if (!e.sub_text.empty() &&
        wsub::text_only(playingSame, g != nullptr, g && g->lf == lf, g ? now - g->t : -1.0, wvoice::kGap))
    {
        sub_show(W, e, lf, now);
        return;
    }
    if (wv_play_line(W, e, now))
        sub_show(W, e, lf, now);
}

// Receiver upkeep: forgets finished or stale components and, with the local-speech rule on, ends
// a mirrored line whose NPC copy has started speaking by itself.
void wv_client_tick(Ws &W, double now)
{
    const bool on = WS_FI("wvoice", 0) >= 1;
    if (W.voTapOn != on)
    {
        W.voTapOn = on;
        s2m_audio_vo_tap(on ? 1 : 0);
    }
    if (!on)
    {
        W.vcur.clear();
        return;
    }
    vo_pump(W, now);
    if (W.vcur.empty())
        return;
    const bool ownOn = WS_FI("wvown", 0) == 1;
    W.vcur.prune([&](const std::string &nm, wvoice::Playing<Ref> &p) {
        if (!valid(p.h) || now - p.t > wvoice::kCurTtl)
        {
            sub_clear_if(W, nm, p.lf);
            return true;
        }
        // The receiver's own game started the same line after the mirrored one did: keep the game's.
        const wvoice::LocalPost *lp =
            p.id ? W.voPosts.latest_if(p.id, p.ms,
                                       [&](const wvoice::LocalPost &q) {
                                           return q.obj != p.obj && wvoice::tied(vo_owner_addr(q.obj), p.actor);
                                       })
                 : nullptr;
        if (wvoice::local_replaces(true, lp != nullptr, lp ? lp->ms : 0, p.ms, lp ? lp->obj : 0, p.obj))
        {
            x0::call0(p.h, L"Stop");
            W.s.vlstop++;
            LOG(sf("wshot.voice_local_stop line=%s npc=%s id=0x%08x obj=%s", p.lf.c_str(), nm.c_str(), p.id,
                   vo_owner(lp->obj).c_str()));
            return true;
        }
        if (!ownOn)
            return false;
        Ref a, w, body;
        if (!(target_i(nm, a, w, body) && wv_own(W, a, body)))
            return false;
        if (x0::call0(p.h, L"Stop"))
            W.s.vownstop++;
        LOG(sf("wshot.voice_own_stop line=%s npc=%s", p.lf.c_str(), nm.c_str()));
        return true;
    });
}

void ws_play(Ws &W, const WsEnt &e, double now, int v)
{
    bool ply = is_ply(e.nm);
    int lvl = (int)(ply ? WS_FI("wsply", 2) : WS_FI("wsfx", 0));
    if (e.k == "x")
    {
        if (!ply && lvl >= 1)
            wv_stop_rx(W, e);
        return;
    }
    if (lvl < 1)
        return;
    if (e.k == "v")
    {
        wv_play(W, e, now);
        return;
    }
    const WsRow &row = shot_row(e.pl);
    int n = (int)std::min<double>(e.n, (double)(ply ? WS_FI("wsplynmax", 8) : WS_FI("wsnmax", 4)));
    double fi = std::max(row.fi, 0.05);
    if (ply && n > 1)
        fi = std::min(fi, 0.18 / (n - 1));
    bool tr = lvl >= 2;
    std::optional<std::pair<double, double>> aim;
    if (e.dir && WS_FI("wstrdir", 1) == 1)
        aim = std::make_pair(e.ap, e.ay);
    // A player's shot can pop a bubble that only this PC has loaded; the anomaly layer ray-tests it.
    if (ply && e.dir)
        s2m::world_peer_shot(ply_view(e.nm), e.ap, e.ay);
    const uint64_t peer = is_ply(e.nm) ? (uint64_t)(ply_view(e.nm) + 1) : 1;
    uint64_t sessMix = (v >= 0 && v < x0::kMaxClients) ? (W.seqGen[v] * 0xBF58476D1CE4E5B9ULL) : 0ULL;
    if (is_ply(e.nm))
    {
        int pv = ply_view(e.nm);
        if (pv >= 0)
        {
            const x0::Peer &pp = x0::peer(pv);
            uint64_t h = 1469598103934665603ULL;
            for (unsigned char c : pp.nonce)
                h = (h ^ c) * 1099511628211ULL;
            sessMix ^= h ^ (((uint64_t)pp.sessions + 1) * 0x9E3779B97F4A7C15ULL) ^
                       ((uint64_t)(pp.pid + 1) * 0xD6E8FEB86659FD93ULL);
        }
    }
    const uint64_t peerMix = (peer * 0x9E3779B97F4A7C15ULL) ^ sessMix;
    bool sil = e.sil;
    ws_fx(W, e.nm, e.pl, tr, aim, fx::key_of(e.sq, 1) ^ peerMix, true, sil);
    for (int i = 2; i <= n; ++i)
    {
        long long ms = (long long)std::floor(fi * 1000 * (i - 1));
        if (ms > 190)
            break;
        std::string nm = e.nm, pl = e.pl;
        const uint64_t key = fx::key_of(e.sq, i) ^ peerMix;
        x0::after(MOD, (double)ms / 1000.0, [nm, pl, tr, aim, key, sil] {
            if (!g_ws)
                return;
            try
            {
                ws_fx(*g_ws, nm, pl, tr, aim, key, true, sil);
            }
            catch (const std::exception &ex)
            {
                ws_err(*g_ws, "delay", what(ex));
            }
        });
    }
}

void ws_client(Ws &W, double now)
{
    bool host = x0::is_host();
    int nv = host ? std::min(x0::views(), (int)x0::kMaxClients) : 1;
    for (int v = 0; v < nv; ++v)
    {
        int sess = x0::peer(v).sessions;
        if (sess != W.lastSess[v])
        {
            W.lastSess[v] = sess;
            W.last[v] = -1;
            W.lastSnapSeq[v] = 0;
        }
        uint64_t snapSeq = x0::remote(v).seq;
        if (snapSeq != 0 && snapSeq == W.lastSnapSeq[v])
            continue;
        W.lastSnapSeq[v] = snapSeq;
        std::string part;
        if (!(host ? x0::rpart("WS", part, v) : x0::rpart("WS", part)) || part.empty())
            continue;
        for (auto &e : ws_parse(part))
        {
            if (e.sq < W.last[v] && now - W.rxAt[v] > 2)
            {
                W.last[v] = e.sq - 1;
                W.seqGen[v]++;
            }
            if (e.sq <= W.last[v])
                continue;
            W.last[v] = e.sq;
            W.rxAt[v] = now;
            W.s.rx++;
            if (host)
            {
                if (!is_ply(e.nm))
                    continue;
                e.nm = PLY + std::to_string(x0::view_pid(v));
            }
            else if (is_ply(e.nm) && e.nm.size() > 3 && std::atoi(e.nm.c_str() + 3) == x0::my_pid())
            {
                continue;
            }
            try
            {
                ws_play(W, e, now, v);
            }
            catch (const std::exception &ex)
            {
                ws_err(W, "play", what(ex));
            }
            if (host && x0::views() > 1 && WS_FI("wsply", 2) >= 1 && W.pend.size() < 64)
            {
                double cap = (double)WS_FI("wsplynmax", 8);
                std::string rk = e.nm + ",s," + e.pl;
                W.pend[rk] += std::min(e.n, cap);
                if (e.dir)
                    W.pdir[rk] = {e.ap, e.ay};
                if (e.sil)
                    W.psil.insert(rk);
            }
        }
    }
}

// Mirrors of the module gates so the per-frame tick can bail out before it
// touches flags. Refreshed on the 30 Hz tick.
bool g_trOn = false, g_wsPlyOn = false;

void ws_tick_i()
{
    g_trOn = WS_FI("wshot", 0) == 1 || WS_FI("wsfx", 0) >= 1 || WS_FI("wvoice", 0) >= 1 || WS_FI("wsply", 2) >= 1;
    g_wsPlyOn = WS_FI("wsply", 2) >= 1;
    if (!g_trOn)
        return;
    Ws &W = WS();
    double now = x0::now();
    if (x0::is_host() && WS_FI("wvoice", 0) == 1)
    {
        try
        {
            wv_host(W, now);
        }
        catch (const std::exception &ex)
        {
            ws_err(W, "voice", what(ex));
        }
    }
    else if (x0::is_client())
    {
        try
        {
            wv_client_tick(W, now);
        }
        catch (const std::exception &ex)
        {
            ws_err(W, "voice_tick", what(ex));
        }
    }
    else if (W.voTapOn)
    {
        W.voTapOn = false;
        s2m_audio_vo_tap(0);
    }
    // Out-queue liveness stays on this cadence; sending itself is frame-rate.
    ws_prune(W, now);
    try
    {
        preload_poll(W, now);
        preload_step(W, now);
    }
    catch (const std::exception &ex)
    {
        ws_err(W, "preload", what(ex));
    }
    catch (...)
    {
        ws_err(W, "preload", "exception");
    }
    WsS &s = W.s;
    if (now - s.at >= 10)
    {
        if (s.ply + s.pplay + s.pnotgt + s.pfar > 0)
        {
            LOG(sf("wshot.stat10_ply shots=%d wpn=%s played=%d sfx=%d sil=%d muzzle=%d trace=%d aim=%d wpn_av=%d "
                   "wpn_rx=%s no_tgt=%d retry=%d far=%d dup=%d",
                   s.ply, W.plySk.empty() ? "-" : W.plySk.c_str(), s.pplay, s.psnd, s.psil, s.pmz, s.ptr, s.pdir, s.pw,
                   W.plyRx.empty() ? "-" : W.plyRx.c_str(), s.pnotgt, s.pretry, s.pfar, s.fxdup));
            if (s.pfar > 0)
                LOG(sf("wshot.stat10_far fx=%d no_anchor=%d", s.pfarfx, s.pfar - s.pfarfx));
        }
        if (x0::is_host())
        {
            if (s.hook + s.voice + s.sent + s.err + s.vnpc > 0)
                LOG(sf("wshot.stat10_host hook=%d npc=%d mine=%d no_self=%d far=%d v_npc=%d v_lines=%d v_face=%d "
                       "v_spk=%d v_comps=%d v_ok=%d v_find=%d v_miss=%d v_norule=%d v_dup=%d v_long=%d v_cut=%d "
                       "v_nolen=%d sent=%d err=%d",
                       s.hook, s.npc, s.mine, s.noself, s.far, s.vnpc, s.voice, s.vface, s.vspk, W.vsc, s.vok, s.vfind,
                       s.vmiss, s.vnorule, s.vdup, s.vlong, s.vcut, s.vnolen, s.sent, s.err));
            if (s.subok + s.submiss > 0)
                LOG(sf("wshot.stat10_sub ok=%d late=%d miss=%d", s.subok, s.sublate, s.submiss));
        }
        else if (s.rx + s.err > 0)
        {
            LOG(sf("wshot.stat10_client rx=%d shots=%d voices=%d v_sw=%d v_swf=%d no_tgt=%d no_ev=%d cap=%d err=%d",
                   s.rx, s.play, s.vplay, s.vsw, s.vswf, s.notgt, s.noev, s.cap, s.err));
            if (s.vxrx + s.vxstop + s.vnew + s.vcomp + s.vown + s.vownstop > 0)
                LOG(sf("wshot.stat10_voice_stop stop_rx=%d stopped=%d replaced=%d comp=%d own_muted=%d own_stopped=%d",
                       s.vxrx, s.vxstop, s.vnew, s.vcomp, s.vown, s.vownstop));
            if (s.vldup + s.vlstop + s.subshow + s.suboff > 0)
                LOG(sf("wshot.stat10_voice_local posts=%d dup_skip=%d local_stop=%d sub_shown=%d sub_off=%d", s.vlocal,
                       s.vldup, s.vlstop, s.subshow, s.suboff));
        }
        if (s.preok + s.premiss > 0)
            LOG(sf("wshot.stat10_preload ok=%d miss=%d q=%d rooted=%d", s.preok, s.premiss, (int)W.preloadQ.size(),
                   (int)g_rooted.size()));
        W.s = WsS{};
        W.s.at = now;
    }
}
} // namespace

bool target(const std::string &nm, x0::Ref &actor, x0::Ref &weapon, x0::Ref &body)
{
    return target_i(nm, actor, weapon, body);
}

std::string out_ws()
{
    if (!g_ws || g_ws->q.empty())
        return "";
    std::string s = "#WS:";
    for (size_t i = 0; i < g_ws->q.size(); ++i)
        s += (i ? ";" : "") + g_ws->q[i].s;
    return s;
}

void on_shot(const x0::Ref &self)
{
    if (!(WS_FI("wshot", 0) == 1 && x0::is_host()) && WS_FI("wsply", 2) < 1)
        return;
    Ws &W = WS();
    try
    {
        ws_shot(W, self);
    }
    catch (const std::exception &e)
    {
        ws_err(W, "hook", e.what());
    }
}

void tick_ws()
{
    ws_tick_i();
}

// Pre-io frame tick: send queued shot lines as soon as they exist instead of
// waiting for the next 30 Hz flush. Empty ticks cost one map probe.
void tick_fast()
{
    if (!g_ws || g_ws->pend.empty())
        return;
    Ws &W = *g_ws;
    double now = x0::now();
    try
    {
        ws_flush(W, now);
    }
    catch (const std::exception &e)
    {
        ws_err(W, "flush", e.what());
    }
    catch (...)
    {
        ws_err(W, "flush", "exception");
    }
}

void tick_tr()
{
    if (!g_ws)
        return;
    Ws &W = *g_ws;
    try
    {
        tr_tick(W);
    }
    catch (const std::exception &e)
    {
        ws_err(W, "tracer", e.what());
    }
    if (!g_trOn)
        return;
    double now = x0::now();
    const bool host = x0::is_host();
    const bool rxOn = !host || g_wsPlyOn;
    // Nothing consumes snapshots when a host has the player relay off, so the
    // frame pass is woken by queued retries and world epoch changes only.
    const int nv = rxOn ? std::min(x0::views(), (int)x0::kMaxClients) : 0;
    wlogic::ViewState cur[x0::kMaxClients]{}, was[x0::kMaxClients]{};
    for (int v = 0; v < nv; ++v)
    {
        cur[v].snap = x0::remote(v).seq;
        cur[v].sess = x0::peer(v).sessions;
        was[v].snap = W.lastSnapSeq[(size_t)v];
        was[v].sess = W.lastSess[(size_t)v];
    }
    if (wlogic::idle_skip(!W.fxq.empty(), x0::local_world_epoch() != W.worldEpoch, cur, was, nv))
        return;
    try
    {
        ws_retry_tick(W, now);
    }
    catch (const std::exception &ex)
    {
        ws_err(W, "retry", what(ex));
    }
    catch (...)
    {
        ws_err(W, "retry", "exception");
    }
    if (rxOn)
    {
        try
        {
            ws_client(W, now);
        }
        catch (const std::exception &ex)
        {
            ws_err(W, "client", what(ex));
        }
    }
}

void reset()
{
    g_ws.reset();
}
void unroot_all()
{
    ws_unroot_all_i();
}
void nat_bullet(uint64_t copyAddr, double sx, double sy, double sz, double dx, double dy, double dz)
{
    if (x0::is_host() || WS_FI("wsfx", 0) < 1)
        return;
    double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!(len > 1e-6))
        return;
    dx /= len;
    dy /= len;
    dz /= len;
    const Ref wc = Ref::addr(copyAddr);
    if (!valid(wc))
        return;
    Ws &W = WS();
    try
    {
        std::string nm = x0::obj_name(wc);
        if (!ws_safe(nm))
            nm = "-";
        std::string sk = "-";
        Ref w = ocall(wc, L"GetWeaponInHandsMeshComponent");
        if (valid(w))
        {
            Ref m = ocall(w, L"GetSkeletalMeshAsset");
            if (valid(m))
                sk = x0::obj_name(m);
        }
        if (!ws_safe(sk))
            sk = "-";
        const bool sil = npc_silenced(W, wc, w, x0::now());
        const double h = std::sqrt(dx * dx + dy * dy);
        Rot R{nola::math::rad_to_deg(std::atan2(dz, h)), nola::math::rad_to_deg(std::atan2(dy, dx)), 0};
        fx_emit(W, false, nm, sk, false, std::nullopt, wc, w, Ref{}, Vec3{sx, sy, sz}, R, false, sil);
    }
    catch (const std::exception &ex)
    {
        ws_err(W, "nat_bullet", what(ex));
    }
    catch (...)
    {
        ws_err(W, "nat_bullet", "exception");
    }
}
} // namespace s2m_wshot

extern "C" void s2m_wshot_unroot_all()
{
    s2m_wshot::unroot_all();
}
extern "C" void s2m_wshot_nat_bullet(uint64_t copyAddr, double sx, double sy, double sz, double dx, double dy,
                                     double dz)
{
    s2m_wshot::nat_bullet(copyAddr, sx, sy, sz, dx, dy, dz);
}

namespace
{
void wshot_init()
{
    constexpr x0::Mod M = x0::Mod::npc;
#ifndef S2M_CONSOLE_PURE
    x0::hot::on_shutdown([] { s2m_wshot_unroot_all(); });
#endif
    x0::own_tag(M, "WS", [] { return s2m_wshot::out_ws(); });
    // Literal -10 runs before the io boundary drain, so a player shot lands in
    // the same frame's priority-zero send.
    x0::every(M, "wshotFast", x0::Rate::frame, [] { s2m_wshot::tick_fast(); }, -10);
    x0::every(M, "wshotWs", x0::Rate::t50, [] { s2m_wshot::tick_ws(); }, x0::ord::t100_wsTick);
    x0::every(M, "wshotTr", x0::Rate::frame, [] { s2m_wshot::tick_tr(); });
    x0::hook(M, L"/Script/Stalker2.ItemAppearanceComponent:OnShotSoundStart", false,
             [](const x0::Ref &self) { s2m_wshot::on_shot(self); });
}
::x0::ModReg g_wshot_reg(::x0::Mod::npc, "wshot", &wshot_init);
} // namespace
