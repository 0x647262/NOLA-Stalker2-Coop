#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include "nola_math.h"
#include "s2m_armor_logic.h"

namespace m01::lg
{
#include "s2m_bodies_tab.inc"

struct Ctx
{
    double (*fl)(const char *key, double def) = nullptr;
    std::string (*fstr)(const char *key) = nullptr;
    void (*log)(const std::string &line) = nullptr;
    void (*log_lvl)(uint8_t lvl, const std::string &line) = nullptr;
    double f(const char *k, double d) const
    {
        return fl ? fl(k, d) : d;
    }
    std::string s(const char *k) const
    {
        return fstr ? fstr(k) : std::string("nil");
    }
    void say(const std::string &t) const
    {
        if (log)
            log(t);
    }
    void say(uint8_t lv, const std::string &t) const
    {
        if (log_lvl)
            log_lvl(lv, t);
        else if (log)
            log(t);
    }
};

inline std::string fmt(const char *f, ...)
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
        return std::string();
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
        return std::string();
    out.resize(static_cast<size_t>(std::min(n2, n)));
    return out;
}

inline std::string num(double v)
{
    if (std::isnan(v))
        return v != v && std::signbit(v) ? "-nan" : "nan";
    if (std::isinf(v))
        return v > 0 ? "inf" : "-inf";
    char b[64];
    std::snprintf(b, sizeof b, "%.14g", v);
    std::string s = b;
    if (s.find_first_of(".eEn") == std::string::npos)
        s += ".0";
    return s;
}

inline std::string inum(int64_t v)
{
    return fmt("%lld", (long long)v);
}

inline const char *tf(bool b)
{
    return b ? "true" : "false";
}

inline double lmod(double a, double b)
{
    return a - std::floor(a / b) * b;
}
inline double ang_diff(double a, double b)
{
    double d = lmod(a - b, 360.0);
    if (d > 180)
        d = d - 360;
    return d;
}
inline double deg(double r)
{
    return nola::math::rad_to_deg(r);
}
inline double datan2(double y, double x)
{
    return deg(std::atan2(y, x));
}

inline std::optional<double> tonum(const std::string &s)
{
    size_t i = 0, n = s.size();
    while (i < n && std::isspace((unsigned char)s[i]))
        i++;
    if (i == n)
        return std::nullopt;
    const char *b = s.c_str() + i;
    char *e = nullptr;
    double v = std::strtod(b, &e);
    if (e == b)
        return std::nullopt;
    size_t j = (size_t)(e - s.c_str());
    while (j < n && std::isspace((unsigned char)s[j]))
        j++;
    if (j != n)
        return std::nullopt;
    return v;
}

inline bool pa_row(const std::string &st)
{
    for (const auto &e : kPa)
        if (st == e.st)
            return true;
    for (const auto &e : kPaFb)
        if (st == e.st)
            return true;
    return false;
}
inline const PaEnt *pa_ent(const std::string &st, const char *fam)
{
    for (const auto &e : kPa)
        if (st == e.st && std::strcmp(fam, e.fam) == 0)
            return &e;
    return nullptr;
}
inline const char *pa_fb(const std::string &st)
{
    for (const auto &e : kPaFb)
        if (st == e.st)
            return e.fb;
    return nullptr;
}
inline const char *pa_sec(const std::string &sec)
{
    for (const auto &e : kPaSec)
        if (sec == e.sec)
            return e.st;
    return nullptr;
}
inline const char *pup_anim(const std::string &st)
{
    for (const auto &e : kPupAnim)
        if (st == e.st)
            return e.path;
    return nullptr;
}
inline std::optional<double> pup_nat(const std::string &st)
{
    for (const auto &e : kPupNat)
        if (st == e.st)
            return e.nat;
    return std::nullopt;
}
inline std::string pa_path(const std::string &rel)
{
    size_t k = rel.find_last_of('/');
    std::string leaf = k == std::string::npos ? rel : rel.substr(k + 1);
    std::string base = (!rel.empty() && rel[0] == '/') ? rel : (std::string(kPaDir) + rel);
    if (leaf.find('.') == std::string::npos)
        return base + "." + leaf;
    return base;
}
inline std::string leaf_of(const std::string &s, char sep)
{
    size_t k = s.find_last_of(sep);
    return k == std::string::npos ? s : s.substr(k + 1);
}

inline std::string speed_state(double speed)
{
    if (speed < 30)
        return "idle";
    if (speed < kWalkMax)
        return "walk";
    return "run";
}

inline std::string pa_fam(const std::string &w, bool bolt = false)
{
    (void)bolt;
    std::string c;
    bool got = false;
    for (size_t i = 0; i + 9 <= w.size() && !got; i++)
    {
        if (w[i] != '/' || (w[i + 1] != 'W' && w[i + 1] != 'w') || w.compare(i + 2, 7, "eapons/") != 0)
            continue;
        size_t j = i + 9, k = j;
        while (k < w.size() && std::isalpha((unsigned char)w[k]))
            k++;
        if (k > j && k < w.size() && w[k] == '/')
        {
            c = w.substr(j, k - j);
            got = true;
        }
    }
    if (got && c == "pt")
        return "pt";
    if (got && c != "knifes" && c != "grenades" && c != "items" && c != "attaches" && c != "bolt")
        return "ar";
    return "bh";
}
inline std::string pa_famc(const Ctx &C, const std::string &w)
{
    return pa_fam(w, C.f("pabolt", 1) == 1);
}

// KObjHolsterFlags: bit 0x20 marks a hub/safe-zone equipment lock and the low two bits latch the
// holstered state. In either case the peer's hands are empty, so the previously cached weapon mesh
// must not be replayed into them.
inline bool hr_safe_flags(int flags)
{
    return flags >= 0 && (((flags & 0x20) != 0) || ((flags & 0x03) == 0x03));
}

// The peer's own hand read is the authority: an empty main-hand equip type means the gun is holstered
// or locked away and nothing should be drawn. Replaying the cached weapon string would leave a gun in
// hands the peer is not holding it with.
inline bool peer_relax(bool eqEmpty, bool blocked, bool safe, bool hadWeapon)
{
    return hadWeapon && eqEmpty && !blocked && !safe;
}

inline bool pa_throwable(int64_t mainHandEquipType)
{
    return mainHandEquipType == 5 || mainHandEquipType == 6;
}

inline std::string pa_sector(std::optional<double> ry, double vx, double vy, double speed)
{
    if (speed < 30 || !ry)
        return "f";
    double d = ang_diff(datan2(vy, vx), *ry);
    double a = std::fabs(d);
    if (a <= 60)
        return "f";
    if (a <= 120)
        return d < 0 ? "l" : "r";
    if (a <= 150)
        return d < 0 ? "bl" : "br";
    return "b";
}

inline bool pa_aim(const Ctx &C, bool a, const std::string &fam, double speed)
{
    return a || (C.f("paaimdef", 1) == 1 && fam != "bh" && speed < kWalkMax);
}
inline bool pa_aim_mv(const Ctx &C, const std::optional<std::string> &a, const std::string &fam, double speed)
{
    if (a && *a == "2" && C.f("pahrelax", 1) == 1)
        return false;
    return pa_aim(C, a && *a == "1", fam, speed);
}

inline std::pair<std::string, std::string> pa_pick(const Ctx &C, double speed, const std::string &sec, bool c, bool a,
                                                   bool f, const std::optional<std::string> &turn, bool l = false)
{
    if (l && C.f("paladder", 1) == 1)
        return {"ladder", "look"};
    if (f && C.f("pafall", 1) == 1)
        return {"fall", "move"};
    if (speed < 30)
    {
        if (c)
            return {"cidle", "look"};
        if (turn)
            return {*turn, "look"};
        return {a ? "aidle" : "idle", "look"};
    }
    if (c && C.f("pacwalk", 0) == 1 && pa_sec(sec))
        return {pa_sec(sec), "look"};
    if (c)
        return {"cwalk", (sec == "f" && !a) ? "move" : "look"};
    if (C.f("pabh", 0) == 1 && speed >= kWalkMax && pa_sec(sec))
        return {std::string("r") + pa_sec(sec), "look"};
    if (sec == "l")
        return {"left", "look"};
    if (sec == "r")
        return {"right", "look"};
    if (sec == "bl")
        return {"bleft", "look"};
    if (sec == "br")
        return {"bright", "look"};
    if (sec == "b")
        return {"back", "look"};
    if (a && C.f("paaimmv", 1) == 1)
        return {"awalk", "look"};
    if (speed >= C.f("pupmvsprint", 520))
        return {"sprint", "move"};
    if (speed >= kWalkMax)
        return {"run", a ? "look" : "move"};
    return {a ? "awalk" : "walk", a ? "look" : "move"};
}

struct ClipPick
{
    const PaEnt *e = nullptr;
    std::string st;
};
inline const PaEnt kPaIdleE[] = {
    {"idle", "bh", "bh/Idles/AS_tp_bh_idle_e", 0.0, false},
    {"idle", "ar", "ar/relax/idle/add/AS_tp_ar_relax_stand_idle_e", 0.0, false},
};
inline const PaEnt kPaAimMv[] = {
    {"awalk", "any", "ar/combat/locomotion/strafe/stand/AS_tp_ar_strafe_walk_fwd", 156.0, true},
};
inline const PaEnt kPaCWalk[] = {
    {"cwalk", "any", "ar/combat/locomotion/strafe/stand/AS_tp_ar_strafe_walk_fwd", 156.0, true},
};
inline const PaEnt kPaLadder[] = {
    {"ladder", "any", "ar/combat/locomotion/strafe/stand/AS_tp_ar_strafe_walk_fwd", 0.0, false},
    {"ladul", "any", "/Game/_STALKER2/Animations/Player/AnimSequences/ar/common/ladder/ClimbUp/AS_fp_ladder_up_left",
     0.0, false},
    {"ladur", "any", "/Game/_STALKER2/Animations/Player/AnimSequences/ar/common/ladder/ClimbUp/AS_fp_ladder_up_right",
     0.0, false},
    {"laddl", "any",
     "/Game/_STALKER2/Animations/Player/AnimSequences/ar/common/ladder/ClimbDown/AS_fp_ladder_down_left", 0.0, false},
    {"laddr", "any",
     "/Game/_STALKER2/Animations/Player/AnimSequences/ar/common/ladder/ClimbDown/AS_fp_ladder_down_right", 0.0, false},
};
inline bool pa_lad(const std::string &u)
{
    return u == "ladder" || (u.size() == 5 && u.compare(0, 3, "lad") == 0);
}
struct LadSt
{
    uint64_t seq = 0;
    std::optional<double> z, t, at;
    double vz = 0, ph = 0, rate = 0;
    int side = 0, dir = 1, n = 0;
};
inline std::string lad_step(const Ctx &C, LadSt &L, uint64_t seq, double z, double t, double now)
{
    if (seq != L.seq)
    {
        L.seq = seq;
        double dt = (L.z && L.t) ? t - *L.t : -1;
        if (dt >= 0.03 && dt <= 1)
        {
            double v = (z - *L.z) / dt;
            double k = std::min(1.0, dt / std::max(0.01, C.f("paladtau", 0.2)));
            L.vz += (v - L.vz) * k;
        }
        if (dt < 0 || dt >= 0.03)
        {
            L.z = z;
            L.t = t;
        }
    }
    double av = std::fabs(L.vz);
    L.rate = av >= C.f("paladmin", 15) ? std::max(C.f("paladminr", 0.5),
                                                  std::min(C.f("paladmaxr", 2), av / std::max(1.0, C.f("paladv", 100))))
                                       : 0.0;
    if (L.rate > 0)
        L.dir = L.vz > 0 ? 1 : -1;
    if (L.at && now > *L.at)
        L.ph += std::min(now - *L.at, 0.25) * L.rate / std::max(0.05, C.f("paladlen", 0.5));
    L.at = now;
    if (L.ph >= 1)
    {
        L.ph -= std::floor(L.ph);
        L.side ^= 1;
        L.n++;
    }
    return std::string(L.dir > 0 ? "ladu" : "ladd") + (L.side ? "r" : "l");
}
inline const PaEnt kPaEquip[] = {
    {"eqar", "any", "ar/ak_74/Action/Equip/AS_tp_ar_relax_ak74_equip", 0.0, false},
    {"uqar", "any", "ar/ak_74/Action/Equip/AS_tp_ar_relax_ak74_unequip", 0.0, false},
    {"eqpt", "any", "pt/pm/Action/Equip/AS_tp_pm_equip", 0.0, false},
    {"uqpt", "any", "pt/pm/Action/Equip/AS_tp_pm_unequip", 0.0, false},
};
inline const PaEnt kPaDet[] = {
    {"dtidle", "bear", "bh/Contextual/stand/tp_bh_ca_detectors/bear/AS_tp_bh_ca_detector_bear_idle_a", 0.0, false},
    {"dtidle", "echo", "bh/Contextual/stand/tp_bh_ca_detectors/echo/AS_tp_bh_ca_detector_echo_idle_a", 0.0, false},
    {"dtidle", "gilka", "bh/Contextual/stand/tp_bh_ca_detectors/gilka/AS_tp_bh_ca_detector_gilka_idle_a", 0.0, false},
    {"dtidle", "veles", "bh/Contextual/stand/tp_bh_ca_detectors/veles/AS_tp_bh_ca_detector_veles_idle_a", 0.0, false},
};
static inline const PaEnt kPaArt[] = {
    {"artidle", "dalin", "bh/Contextual/stand/tp_bh_ca_dalin_bolt/AS_tp_bh_ca_dalin_bolt_idle", 0.0, false},
};
inline constexpr const char *kDetDef =
    "/Game/_STALKER2/SkeletalMeshes/weapons/items/detector_echo/SK_detector_echo.SK_detector_echo";
inline std::string det_lower(std::string s)
{
    for (char &ch : s)
        ch = (char)std::tolower((unsigned char)ch);
    return s;
}
inline bool det_path(const std::string &p)
{
    std::string l = det_lower(p);
    return l.find("/weapons/items/detector") != std::string::npos;
}
inline std::string det_model(const std::string &p)
{
    std::string l = det_lower(p);
    size_t s = l.find_last_of('/');
    std::string leaf = s == std::string::npos ? l : l.substr(s + 1);
    size_t d = leaf.find('.');
    if (d != std::string::npos)
        leaf = leaf.substr(0, d);
    if (leaf.find("bear") != std::string::npos)
        return "bear";
    if (leaf.find("veles") != std::string::npos)
        return "veles";
    if (leaf.find("gilka") != std::string::npos || leaf == "sk_detector")
        return "gilka";
    return "echo";
}
inline bool w_ext_tag(std::string &x1, char code, std::string &val)
{
    val.clear();
    if (x1.compare(0, 3, "W1~") != 0)
        return false;
    size_t k = x1.find('~', 3);
    if (k == std::string::npos)
        return false;
    size_t pos = x1.find('~', k + 1);
    while (pos != std::string::npos)
    {
        size_t next = x1.find('~', pos + 1);
        size_t end = next == std::string::npos ? x1.size() : next;
        if (pos + 1 < x1.size() && x1[pos + 1] == code)
        {
            val = x1.substr(pos + 2, end - (pos + 2));
            x1.erase(pos, end - pos);
            return true;
        }
        pos = next;
    }
    return false;
}
inline bool w_det(std::string &x1, std::string &det)
{
    return w_ext_tag(x1, 'D', det);
}
inline bool w_art(std::string &x1, std::string &art)
{
    return w_ext_tag(x1, 'A', art);
}
inline bool w2_parse(std::string_view raw, std::string &hash, std::string &fam)
{
    hash.clear();
    fam.clear();
    if (raw.compare(0, 3, "W2~") != 0)
        return false;
    std::string_view rest = raw.substr(3);
    size_t sep = rest.find('~');
    if (sep == std::string_view::npos)
    {
        hash = std::string(rest);
        return !hash.empty();
    }
    std::string_view f = rest.substr(0, sep);
    std::string_view h = rest.substr(sep + 1);
    if (h.empty())
        return false;
    if (f == "ar" || f == "pt" || f == "bh")
        fam = std::string(f);
    hash = std::string(h);
    return true;
}
struct ArtMesh
{
    bool skel = false;
    std::string path;
    std::vector<std::string> mats;
    double tx = 0, ty = 0, tz = 0, rp = 0, ry = 0, rr = 0, sx = 1, sy = 1, sz = 1;
};
struct ArtVfx
{
    std::string path;
    double tx = 0, ty = 0, tz = 0, rp = 0, ry = 0, rr = 0, sx = 1, sy = 1, sz = 1;
};
struct ArtVis
{
    std::vector<ArtMesh> meshes;
    std::vector<ArtVfx> vfx;
};
inline bool art_bad_str(std::string_view s)
{
    for (unsigned char c : s)
        if (c < 0x20 || c == '"' || c == '\\' || c == '~' || c == '#' || c == '|' || c == '>' || c == ',')
            return true;
    return false;
}
inline std::string art_encode(const ArtVis &vis)
{
    auto finite9 = [](double a, double b, double c, double d, double e, double f, double g, double h, double i) {
        return std::isfinite(a) && std::isfinite(b) && std::isfinite(c) && std::isfinite(d) && std::isfinite(e) &&
               std::isfinite(f) && std::isfinite(g) && std::isfinite(h) && std::isfinite(i);
    };
    std::string out;
    size_t nm = 0;
    for (const ArtMesh &m : vis.meshes)
    {
        if (nm >= 8)
            break;
        if (m.path.empty() || art_bad_str(m.path) || !finite9(m.tx, m.ty, m.tz, m.rp, m.ry, m.rr, m.sx, m.sy, m.sz))
            continue;
        std::string mats;
        for (size_t i = 0; i < m.mats.size() && i < 8; ++i)
        {
            if (i)
                mats += ',';
            if (!m.mats[i].empty() && !art_bad_str(m.mats[i]))
                mats += m.mats[i];
        }
        if (!out.empty())
            out += '|';
        out += fmt("%c>%s>%s>%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f", m.skel ? 'S' : 'M', m.path.c_str(),
                   mats.c_str(), m.tx, m.ty, m.tz, m.rp, m.ry, m.rr, m.sx, m.sy, m.sz);
        ++nm;
    }
    size_t nv = 0;
    for (const ArtVfx &v : vis.vfx)
    {
        if (nv >= 6)
            break;
        if (v.path.empty() || art_bad_str(v.path) || !finite9(v.tx, v.ty, v.tz, v.rp, v.ry, v.rr, v.sx, v.sy, v.sz))
            continue;
        if (!out.empty())
            out += '|';
        out += fmt("N>%s>%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f", v.path.c_str(), v.tx, v.ty, v.tz, v.rp, v.ry,
                   v.rr, v.sx, v.sy, v.sz);
        ++nv;
    }
    return out;
}
inline ArtVis art_decode(std::string_view raw)
{
    ArtVis vis;
    if (raw.empty() || raw.find_first_of("\"\\~#") != std::string_view::npos)
        return vis;
    auto parse9 = [](std::string_view tr, double &tx, double &ty, double &tz, double &rp, double &ry, double &rr,
                     double &sx, double &sy, double &sz) {
        double vals[9]{};
        int n = 0;
        size_t i = 0;
        while (i <= tr.size() && n < 10)
        {
            size_t j = tr.find(',', i);
            if (j == std::string_view::npos)
                j = tr.size();
            if (j == i)
                return false;
            auto v = tonum(std::string(tr.substr(i, j - i)));
            if (!v || !std::isfinite(*v))
                return false;
            if (n < 9)
                vals[n] = *v;
            ++n;
            if (j == tr.size())
                break;
            i = j + 1;
        }
        if (n != 9)
            return false;
        tx = vals[0];
        ty = vals[1];
        tz = vals[2];
        rp = vals[3];
        ry = vals[4];
        rr = vals[5];
        sx = vals[6];
        sy = vals[7];
        sz = vals[8];
        return true;
    };
    size_t pos = 0;
    while (pos < raw.size())
    {
        size_t bar = raw.find('|', pos);
        std::string_view tok = bar == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, bar - pos);
        pos = bar == std::string_view::npos ? raw.size() : bar + 1;
        if (tok.size() < 4 || tok[1] != '>')
            continue;
        if (tok[0] == 'M' || tok[0] == 'S')
        {
            if (vis.meshes.size() >= 8)
                continue;
            size_t p1 = tok.find('>', 2);
            if (p1 == std::string_view::npos)
                continue;
            size_t p2 = tok.find('>', p1 + 1);
            if (p2 == std::string_view::npos)
                continue;
            std::string_view path = tok.substr(2, p1 - 2);
            if (path.empty() || art_bad_str(path))
                continue;
            std::string_view matsStr = tok.substr(p1 + 1, p2 - (p1 + 1));
            std::string_view tr = tok.substr(p2 + 1);
            ArtMesh am;
            am.skel = (tok[0] == 'S');
            am.path = std::string(path);
            if (!parse9(tr, am.tx, am.ty, am.tz, am.rp, am.ry, am.rr, am.sx, am.sy, am.sz))
                continue;
            if (!matsStr.empty())
            {
                bool matsOk = true;
                size_t mp = 0;
                while (mp <= matsStr.size())
                {
                    size_t c = matsStr.find(',', mp);
                    std::string_view ms = c == std::string_view::npos ? matsStr.substr(mp) : matsStr.substr(mp, c - mp);
                    if (!ms.empty() && art_bad_str(ms))
                    {
                        matsOk = false;
                        break;
                    }
                    if (am.mats.size() < 8)
                        am.mats.emplace_back(ms);
                    if (c == std::string_view::npos)
                        break;
                    mp = c + 1;
                }
                if (!matsOk)
                    continue;
            }
            vis.meshes.push_back(std::move(am));
        }
        else if (tok[0] == 'N')
        {
            if (vis.vfx.size() >= 6)
                continue;
            size_t p1 = tok.find('>', 2);
            if (p1 == std::string_view::npos)
                continue;
            std::string_view path = tok.substr(2, p1 - 2);
            if (path.empty() || art_bad_str(path))
                continue;
            std::string_view tr = tok.substr(p1 + 1);
            ArtVfx av;
            av.path = std::string(path);
            if (!parse9(tr, av.tx, av.ty, av.tz, av.rp, av.ry, av.rr, av.sx, av.sy, av.sz))
                continue;
            vis.vfx.push_back(std::move(av));
        }
    }
    return vis;
}
inline const PaEnt *pa_art(const Ctx &C, const std::string &use, const std::optional<std::string> &art)
{
    if (C.f("paart", 1) != 1 || !art)
        return nullptr;
    if (use != "idle" && use != "aidle" && use != "turnl" && use != "turnr")
        return nullptr;
    if (C.s("paartmode") == "echo")
    {
        for (const auto &e : kPaDet)
            if (std::strcmp(e.fam, "echo") == 0)
                return &e;
    }
    return &kPaArt[0];
}
inline std::string det_tag(bool on, const std::string &path)
{
    if (!on)
        return "";
    return "~D" + (det_path(path) ? path : std::string());
}
inline const PaEnt *pa_det(const Ctx &C, const std::string &use, const std::optional<std::string> &det)
{
    if (C.f("padet", 1) != 1 || !det)
        return nullptr;
    if (use != "idle" && use != "aidle" && use != "turnl" && use != "turnr")
        return nullptr;
    std::string m = det_model(det->empty() ? std::string(kDetDef) : *det);
    for (const auto &e : kPaDet)
        if (m == e.fam)
            return &e;
    return nullptr;
}
inline constexpr const char *kPaOvPt = "pt/combat/Idles/AS_tp_pt_combat_idle";
struct PaOv
{
    std::string rel, prof, slot;
    int loop = 100000;
    std::string keyExtra;
};
inline std::string ov_slot(const Ctx &C, const char *k, const char *d)
{
    std::string s = C.s(k);
    return (s.empty() || s == "nil") ? std::string(d) : s;
}
inline std::vector<PaOv> pa_ov(const Ctx &C, const std::string &use, const std::string &fam,
                               const std::optional<std::string> &det, bool isAc, bool detBase, bool art = false,
                               const PaOv *customOv = nullptr)
{
    std::vector<PaOv> v;
    if (art || isAc)
        return v;
    if (pa_lad(use) || use == "fall" ||
        (use.size() == 4 && (use.compare(0, 2, "eq") == 0 || use.compare(0, 2, "uq") == 0)))
        return v;
    // A mod upper-body action owns ContextualSlot; kPaOvPt must never overwrite it.
    if (customOv)
    {
        v.push_back(*customOv);
        return v;
    }
    if (det)
    {
        if (C.f("padetov", 1) != 1 || C.f("padet", 1) != 1)
            return v;
        if (fam == "pt")
            v.push_back({kPaOvPt, "right_hand_blend_mask", ov_slot(C, "padetrslot", "ContextualSlot")});
        if (!detBase)
        {
            std::string m = det_model(det->empty() ? std::string(kDetDef) : *det);
            for (const auto &e : kPaDet)
                if (m == e.fam)
                    v.push_back({e.rel, "left_hand_blend_mask", ov_slot(C, "padetlslot", "MainActionSlot")});
        }
        return v;
    }
    if (fam == "pt" && C.f("paptov", 1) == 1)
    {
        const bool aimWalk = (use == "awalk") && C.f("paaimmv", 1) == 1;
        const bool arStrafe = C.f("papt", 1) != 1 &&
                              (use == "left" || use == "right" || use == "bleft" || use == "bright" || use == "back");
        if (aimWalk || arStrafe)
            v.push_back({kPaOvPt, ov_slot(C, "paptovprof", "upper_body_blend_mask"),
                         ov_slot(C, "padetrslot", "ContextualSlot")});
    }
    return v;
}
inline std::optional<std::string> pa_equip(const Ctx &C, const std::string &oldFam, const std::string &newFam)
{
    if (C.f("paequip", 1) != 1)
        return std::nullopt;
    if (newFam != "bh")
        return "eq" + newFam;
    if (oldFam != "bh")
        return "uq" + oldFam;
    return std::nullopt;
}
inline const PaEnt kPaAct[] = {
    {"acrl", "ar", "ar/ak_74/Action/Reload/AS_tp_ar_combat_ak74_reload", 0.0, false},
    {"acrl", "pt", "pt/pm/Action/Reload/AS_tp_pt_combat_pm_reload", 0.0, false},
    {"acml", "ar", "ar/Melee/Sequence/AS_tp_ar_melee_action_01", 0.0, false},
    {"acml", "any", "ar/Melee/Sequence/AS_tp_pt_melee_attack_01", 0.0, false},
    {"achl", "any", "bh/dialog/idle/stand/unique/AS_tp_quest_bh_unique_drinkpills_new", 0.0, false},
    {"achi", "any", "bh/dialog/idle/stand/unique/AS_tp_quest_bh_unique_drinkpills_new", 0.0, false},
    {"achf", "any", "bh/Contextual/stand/tp_bh_ca_bread/AS_tp_bh_ca_bread_action_a", 0.0, false},
    {"achd", "any", "bh/Contextual/stand/tp_bh_ca_drink_vodka/AS_tp_bh_ca_drink_vodka_action_a", 0.0, false},
    {"acia", "any", "ar/relax/weapon/Melee/AS_tp_ar_relax_ca_open_door", 0.0, false},
    {"aclt", "any", "bh/Contextual/stand/tp_bh_ca_search/AS_tp_bh_ca_search_action_a", 0.0, false},
    {"acli", "any", "bh/Contextual/stand/tp_bh_ca_search/AS_tp_bh_ca_search_in", 0.0, false},
    {"aclh", "any", "bh/Contextual/stand/tp_bh_ca_search/AS_tp_bh_ca_search_action_a", 0.0, false},
    {"aclo", "any", "bh/Contextual/stand/tp_bh_ca_search/AS_tp_bh_ca_search_out", 0.0, false},
    {"acpi", "any", "bh/Contextual/stand/tp_bh_ca_pda/AS_tp_bh_ca_pda_in", 0.0, false},
    {"acph", "any", "bh/Contextual/stand/tp_bh_ca_pda/AS_tp_bh_ca_pda_idle", 0.0, false},
    {"acpo", "any", "bh/Contextual/stand/tp_bh_ca_pda/AS_tp_bh_ca_pda_out", 0.0, false},
    {"acpk", "any", "bh/Contextual/stand/tp_bh_ca_shelf_search_down/AS_tp_bh_ca_shelf_search_down_action_a", 0.0,
     false},
    {"acgf", "ar", "ar/combat/critical_hit/AS_tp_ar_combat_hit_critical_head_front", 0.0, false},
    {"acgb", "ar", "ar/combat/critical_hit/AS_tp_ar_combat_hit_critical_head_back", 0.0, false},
    {"acgl", "ar", "ar/combat/critical_hit/AS_tp_ar_combat_hit_critical_head_left", 0.0, false},
    {"acgr", "ar", "ar/combat/critical_hit/AS_tp_ar_combat_hit_critical_head_right", 0.0, false},
    {"acgf", "any", "pt/combat/critical_hit/AS_tp_pt_combat_hit_critical_head_front", 0.0, false},
    {"acgb", "any", "pt/combat/critical_hit/AS_tp_pt_combat_hit_critical_head_back", 0.0, false},
    {"acgl", "any", "pt/combat/critical_hit/AS_tp_pt_combat_hit_critical_head_left", 0.0, false},
    {"acgr", "any", "pt/combat/critical_hit/AS_tp_pt_combat_hit_critical_head_right", 0.0, false},
    {"acqa", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_head_front_by_ar", 0.0, false},
    {"acqb", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_head_back_by_ar", 0.0, false},
    {"acqc", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_head_left_by_ar", 0.0, false},
    {"acqd", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_head_right_by_ar", 0.0, false},
    {"acqe", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_up_front_by_ar", 0.0, false},
    {"acqf", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_up_back_by_ar", 0.0, false},
    {"acqg", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_up_left_by_ar", 0.0, false},
    {"acqh", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_up_right_by_ar", 0.0, false},
    {"acqi", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_down_front_by_ar", 0.0, false},
    {"acqj", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_down_back_by_ar", 0.0, false},
    {"acqk", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_down_left_by_ar", 0.0, false},
    {"acql", "any", "ar/combat/hit/by_ar/AS_tp_ar_combat_hit_down_right_by_ar", 0.0, false},
    {"acth", "pt", "pt/combat/grenade/AS_tp_pt_combat_grenade", 0.0, false},
    {"acth", "any", "ar/combat/grenade/AS_tp_ar_combat_grenade", 0.0, false},
    {"acvt", "any", "bossfight/Korshunov/AS_tp_ar_combat_korshunov_jump_in", 0.0, false},
};
inline const char *const kAcKey[][2] = {
    {"revive", "hi"},        {"reload", "rl"},         {"melee", "ml"},         {"kick", "ml"},
    {"break_bullet", "rl"},  {"breakbullet", "rl"},    {"stealth_kill", "ml"},  {"failed_landing", "qi"},
    {"grenlaunch_in", "ia"}, {"grenlaunch_out", "ia"}, {"bucklaunch_in", "ia"}, {"bucklaunch_out", "ia"},
    {"throw", "th"},         {"grenade", "th"},        {"bandage", "hl"},       {"medkit", "hi"},
    {"pills", "hl"},         {"injector", "hi"},       {"antirad", "hl"},       {"hercules", "hl"},
    {"cinnamon", "hl"},      {"psyblocker", "hl"},     {"food", "hf"},          {"bread", "hf"},
    {"sausage", "hf"},       {"canned", "hf"},         {"drink", "hd"},         {"vodka", "hd"},
    {"water", "hd"},         {"beer", "hd"},           {"milk", "hd"},          {"energ", "hd"},
    {"loot", "lt"},          {"stash", "lt"},          {"dead_body", "lt"},     {"pickup", "pk"},
    {"lever", "ia"},         {"button", "ia"},         {"valve", "ia"},         {"hatch", "ia"},
    {"door", "ia"},          {"interact", "ia"},       {"cardlock", "ia"},
};
inline bool is_legacy_ac(std::string_view id)
{
    return id.size() == 2 && (id[0] == 'x' || id[0] == 'y') &&
           ((id[1] >= '0' && id[1] <= '9') || (id[1] >= 'a' && id[1] <= 'z'));
}
inline bool is_hash_ac(std::string_view id)
{
    if (id.size() != 5 || id[0] != 'z')
        return false;
    for (size_t i = 1; i < id.size(); i++)
        if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'z')))
            return false;
    return true;
}
inline bool is_custom_ac(std::string_view id)
{
    return is_legacy_ac(id) || is_hash_ac(id);
}
inline int ac_id_len(std::string_view tok)
{
    return (!tok.empty() && tok[0] == 'z') ? 5 : 2;
}
inline uint32_t ac_fnv1a32(std::string_view s)
{
    uint32_t h = 2166136261u;
    for (char ch : s)
    {
        h ^= static_cast<uint32_t>(static_cast<unsigned char>(ch));
        h *= 16777619u;
    }
    return h;
}
inline std::string ac_hash_id(std::string_view match)
{
    static constexpr char kBase36[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    uint32_t h = ac_fnv1a32(match);
    std::string id(5, '0');
    id[0] = 'z';
    for (int i = 4; i >= 1; --i)
    {
        id[static_cast<size_t>(i)] = kBase36[h % 36u];
        h /= 36u;
    }
    return id;
}
struct ActRule
{
    std::string match, fam, slot;
    double dur = 0.0;
    bool suppress = false, exact = false, hold = false, upper = false;
};
struct PaDyn
{
    std::string st, fam, rel;
    double dur = 0.0;
    bool add = false;
    PaEnt view{};
};
struct WrlEnt
{
    const char *skel;
    const char *chr;
    const char *wpn;
    int add;
    double len;
    double rate;
};
struct WshEnt
{
    const char *skel;
    const char *chr;
    int add;
    double len;
    double rate;
    const char *wpn;
    double bi;
    double bo;
};
struct WrlDyn
{
    std::string skel, chr, wpn;
    int add = 1;
    double len = 3.6667, rate = 1.0;
    WrlEnt view{};
};
struct WshDyn
{
    std::string skel, chr, wpn;
    int add = 2;
    double len = 0.1333, rate = 1.0, bi = 0.025, bo = 0.025;
    WshEnt view{};
};
struct AnimOv
{
    std::vector<ActRule> rules;
    std::deque<PaDyn> acts;
    std::deque<WrlDyn> wrl;
    std::deque<WshDyn> wsh;
    std::map<std::string, double> customDur;
    std::set<std::string> holdIds, upperIds;
    std::vector<std::string> warnings;
};
inline AnimOv &anim_ov()
{
    static AnimOv ov;
    return ov;
}
inline void ov_clear()
{
    anim_ov() = AnimOv{};
}
inline std::vector<std::string> ov_tabs(std::string_view line)
{
    std::vector<std::string> cols;
    size_t pos = 0;
    while (pos <= line.size())
    {
        size_t tab = line.find('\t', pos);
        if (tab == std::string_view::npos)
        {
            cols.emplace_back(line.substr(pos));
            break;
        }
        cols.emplace_back(line.substr(pos, tab - pos));
        pos = tab + 1;
    }
    return cols;
}
inline double ov_dbl(const std::string &s, double def)
{
    if (s.empty())
        return def;
    char *end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    return (end != s.c_str() && std::isfinite(v)) ? v : def;
}
inline int ov_int(const std::string &s, int def)
{
    if (s.empty())
        return def;
    char *end = nullptr;
    long v = std::strtol(s.c_str(), &end, 10);
    return end != s.c_str() ? static_cast<int>(v) : def;
}
inline std::string ac_lf(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char ch : s)
        out += ((ch > ' ' && ch < 0x7F && ch != '"' && ch != '\\' && ch != '=') ? ch : '_');
    return out;
}
inline void ov_load_actions(std::string_view tsv)
{
    struct Row
    {
        std::string match, fam, target, slotHint;
        double dur = 0.0;
        bool isPath = false, exact = false, suppress = false, hold = false, upper = false;
    };
    std::vector<Row> rows;
    bool first = true;
    size_t pos = 0;
    while (pos <= tsv.size())
    {
        size_t nl = tsv.find('\n', pos);
        std::string_view ln = (nl == std::string_view::npos) ? tsv.substr(pos) : tsv.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? tsv.size() + 1 : nl + 1;
        if (!ln.empty() && ln.back() == '\r')
            ln.remove_suffix(1);
        if (ln.empty() || ln[0] == '#')
            continue;
        auto cols = ov_tabs(ln);
        if (first)
        {
            first = false;
            if (!cols.empty() && det_lower(cols[0]) == "match")
                continue;
        }
        if (cols.size() < 3 || cols[0].empty() || cols[2].empty())
            continue;
        Row r;
        r.match = det_lower(cols[0]);
        if (!r.match.empty() && r.match[0] == '=')
        {
            r.match.erase(0, 1);
            r.exact = true;
        }
        if (r.match.empty())
            continue;
        r.fam = (cols[1].empty() || cols[1] == "*") ? std::string("any") : det_lower(cols[1]);
        r.target = cols[2];
        r.suppress = (r.target == "-");
        r.isPath = !r.suppress && r.target.find('/') != std::string::npos;
        r.slotHint = cols.size() >= 4 ? det_lower(cols[3]) : std::string();
        r.dur = cols.size() >= 5 ? ov_dbl(cols[4], 0.0) : 0.0;
        r.hold = cols.size() >= 6 && det_lower(cols[5]) == "hold";
        r.upper = cols.size() >= 7 && det_lower(cols[6]) == "upper";
        rows.push_back(std::move(r));
    }
    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
        if (a.exact != b.exact)
            return a.exact;
        if (a.match.size() != b.match.size())
            return a.match.size() > b.match.size();
        if (a.match != b.match)
            return a.match < b.match;
        if (a.suppress != b.suppress)
            return a.suppress;
        return a.fam < b.fam;
    });
    AnimOv &ov = anim_ov();
    ov.rules.clear();
    ov.acts.clear();
    ov.customDur.clear();
    ov.holdIds.clear();
    ov.upperIds.clear();
    ov.warnings.clear();
    std::map<std::string, std::string> explicitOwner; // legacy x/y slot -> first match that claimed it
    std::map<std::string, std::string> matchSlot;     // match -> stable custom slot id
    for (const Row &r : rows)
    {
        std::string slot;
        if (!r.isPath)
        {
            if (!r.suppress)
            {
                std::string t = det_lower(r.target);
                if (t.size() == 2 &&
                    (is_custom_ac(t) || (std::islower((unsigned char)t[0]) && std::islower((unsigned char)t[1]))))
                    slot = t;
            }
        }
        else
        {
            auto own = matchSlot.find(r.match);
            if (own != matchSlot.end())
                slot = own->second;
            else
            {
                slot = r.slotHint;
                if (!slot.empty() && !is_custom_ac(slot))
                    slot.clear();
                if (!slot.empty() && is_legacy_ac(slot))
                {
                    auto it = explicitOwner.find(slot);
                    if (it == explicitOwner.end())
                        explicitOwner.emplace(slot, r.match);
                    else if (it->second != r.match)
                    {
                        ov.warnings.push_back(fmt("slot=%s owner=%s claimant=%s fallback=%s", slot.c_str(),
                                                  ac_lf(it->second).c_str(), ac_lf(r.match).c_str(),
                                                  ac_hash_id(r.match).c_str()));
                        slot.clear();
                    }
                }
                if (slot.empty())
                    slot = ac_hash_id(r.match);
                matchSlot.emplace(r.match, slot);
            }
            ov.acts.emplace_back();
            PaDyn &d = ov.acts.back();
            d.st = "ac" + slot;
            d.fam = r.fam;
            d.rel = r.target;
            d.dur = r.dur > 0.0 ? r.dur : 0.0;
            d.add = false;
            d.view = PaEnt{d.st.c_str(), d.fam.c_str(), d.rel.c_str(), d.dur, d.add};
            if (r.dur > 0.0)
                ov.customDur[slot] = r.dur;
        }
        if (slot.empty())
        {
            const ActRule *back = ov.rules.empty() ? nullptr : &ov.rules.back();
            if (r.suppress && (!back || back->match != r.match || !back->suppress))
                ov.rules.push_back(ActRule{r.match, r.fam, std::string(), r.dur, true, r.exact, r.hold, r.upper});
            continue;
        }
        if (r.hold)
            ov.holdIds.insert(slot);
        if (r.upper)
            ov.upperIds.insert(slot);
        const ActRule *back = ov.rules.empty() ? nullptr : &ov.rules.back();
        if (!back || back->match != r.match || back->slot != slot || back->suppress)
            ov.rules.push_back(ActRule{r.match, r.fam, slot, r.dur, false, r.exact, r.hold, r.upper});
    }
}
inline void ov_load_wreload(std::string_view tsv)
{
    AnimOv &ov = anim_ov();
    ov.wrl.clear();
    bool first = true;
    size_t pos = 0;
    while (pos <= tsv.size())
    {
        size_t nl = tsv.find('\n', pos);
        std::string_view ln = (nl == std::string_view::npos) ? tsv.substr(pos) : tsv.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? tsv.size() + 1 : nl + 1;
        if (!ln.empty() && ln.back() == '\r')
            ln.remove_suffix(1);
        if (ln.empty() || ln[0] == '#')
            continue;
        auto cols = ov_tabs(ln);
        if (first)
        {
            first = false;
            if (!cols.empty() && det_lower(cols[0]) == "skel")
                continue;
        }
        if (cols.size() < 2 || cols[0].empty() || cols[1].empty())
            continue;
        ov.wrl.emplace_back();
        WrlDyn &d = ov.wrl.back();
        d.skel = cols[0];
        d.chr = pa_path(cols[1]);
        d.wpn = (cols.size() >= 3 && !cols[2].empty()) ? pa_path(cols[2]) : std::string();
        d.add = cols.size() >= 4 ? ov_int(cols[3], 1) : 1;
        d.len = cols.size() >= 5 ? ov_dbl(cols[4], 3.6667) : 3.6667;
        d.rate = cols.size() >= 6 ? ov_dbl(cols[5], 1.0) : 1.0;
        d.view = WrlEnt{d.skel.c_str(), d.chr.c_str(), d.wpn.c_str(), d.add, d.len, d.rate};
    }
}
inline void ov_load_wshot(std::string_view tsv)
{
    AnimOv &ov = anim_ov();
    ov.wsh.clear();
    bool first = true;
    size_t pos = 0;
    while (pos <= tsv.size())
    {
        size_t nl = tsv.find('\n', pos);
        std::string_view ln = (nl == std::string_view::npos) ? tsv.substr(pos) : tsv.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? tsv.size() + 1 : nl + 1;
        if (!ln.empty() && ln.back() == '\r')
            ln.remove_suffix(1);
        if (ln.empty() || ln[0] == '#')
            continue;
        auto cols = ov_tabs(ln);
        if (first)
        {
            first = false;
            if (!cols.empty() && det_lower(cols[0]) == "skel")
                continue;
        }
        if (cols.size() < 2 || cols[0].empty() || cols[1].empty())
            continue;
        ov.wsh.emplace_back();
        WshDyn &d = ov.wsh.back();
        d.skel = cols[0];
        d.chr = pa_path(cols[1]);
        d.add = cols.size() >= 3 ? ov_int(cols[2], 2) : 2;
        d.len = cols.size() >= 4 ? ov_dbl(cols[3], 0.1333) : 0.1333;
        d.rate = cols.size() >= 5 ? ov_dbl(cols[4], 1.0) : 1.0;
        d.wpn = (cols.size() >= 6 && !cols[5].empty()) ? pa_path(cols[5]) : std::string();
        d.bi = cols.size() >= 7 ? ov_dbl(cols[6], 0.025) : 0.025;
        d.bo = cols.size() >= 8 ? ov_dbl(cols[7], 0.025) : 0.025;
        d.view = WshEnt{d.skel.c_str(), d.chr.c_str(), d.add, d.len, d.rate, d.wpn.c_str(), d.bi, d.bo};
    }
}
inline const char *ac_flag(const std::string &id)
{
    if (is_custom_ac(id))
        return "pacustom";
    if (id == "rl")
        return "parl";
    if (id == "ml")
        return "paml";
    if (id == "th")
        return "pathr";
    if (id == "hl" || id == "hi" || id == "hf" || id == "hd")
        return "pahl";
    if (id == "ia" || id == "lt" || id == "pk" || id == "lh" || id == "li" || id == "lo")
        return "paia";
    if (id == "gf" || id == "gb" || id == "gl" || id == "gr")
        return "pahit";
    if (id.size() == 2 && id[0] == 'q' && id[1] >= 'a' && id[1] <= 'l')
        return "pahit";
    if (id == "vt")
        return "pavt";
    if (id == "pd" || id == "pi" || id == "ph" || id == "po")
        return "papda";
    if (id == "rv")
        return "revnative";
    return nullptr;
}
inline bool ac_on(const Ctx &C, const std::string &id)
{
    const char *f = ac_flag(id);
    return f && C.f(f, 1) == 1;
}
inline bool ac_is_hold(const std::string &id)
{
    return anim_ov().holdIds.count(id) != 0;
}
inline bool ac_is_upper(const std::string &id)
{
    return anim_ov().upperIds.count(id) != 0;
}
// A real shot preempts an action clip that is not driving the downed/revive pose: waiting out a
// door, flinch or pickup clip leaves the third-person gunfire animation unplayed (src=busy).
// Downed (`acdn`) and revive (`acrv`) states stay unpreempted so a shot cannot break the rescue pose.
inline bool ac_shoot_cancelable(std::string_view st)
{
    return st == "acrl" || st == "acia" || st == "acgf" || st == "acpk";
}
inline std::optional<std::string> ac_of(const Ctx &C, const std::string &mont)
{
    std::string s = mont;
    for (char &ch : s)
        ch = (char)std::tolower((unsigned char)ch);
    for (const auto &r : anim_ov().rules)
    {
        if (r.match.empty())
            continue;
        bool hit = r.exact ? (s == r.match) : (s.find(r.match) != std::string::npos);
        if (!hit)
            continue;
        if (r.suppress)
            return std::nullopt;
        return ac_on(C, r.slot) ? std::optional<std::string>(r.slot) : std::nullopt;
    }
    for (const auto &k : kAcKey)
        if (s.find(k[0]) != std::string::npos)
            return ac_on(C, k[1]) ? std::optional<std::string>(k[1]) : std::nullopt;
    return std::nullopt;
}
inline bool ac_suppressed(const std::string &mont)
{
    std::string s = mont;
    for (char &ch : s)
        ch = (char)std::tolower((unsigned char)ch);
    for (const auto &r : anim_ov().rules)
    {
        if (!r.suppress || r.match.empty())
            continue;
        if (r.exact ? (s == r.match) : (s.find(r.match) != std::string::npos))
            return true;
    }
    return false;
}
inline const PaEnt *ac_ent(const std::string &st, const std::string &fam)
{
    const auto &dyn = anim_ov().acts;
    for (auto it = dyn.rbegin(); it != dyn.rend(); ++it)
        if (st == it->st && fam == it->fam)
            return &it->view;
    for (const auto &e : kPaAct)
        if (st == e.st && fam == e.fam)
            return &e;
    for (auto it = dyn.rbegin(); it != dyn.rend(); ++it)
        if (st == it->st && it->fam == "any")
            return &it->view;
    for (const auto &e : kPaAct)
        if (st == e.st && std::strcmp(e.fam, "any") == 0)
            return &e;
    return nullptr;
}
inline std::optional<std::string> ac_rel(const std::string &id, const std::string &fam)
{
    const PaEnt *e = ac_ent("ac" + id, fam);
    return e ? std::optional<std::string>(e->rel) : std::nullopt;
}
struct AcTx
{
    std::string last;
    int seq = 0;
    std::optional<std::string> id;
    double at = -100;
    double ixAt = -100;
    std::string thName;
    bool thOpen = false;
    bool thFree = false;
    double thLast = -100;
    bool vlast = false;
    bool lhOn = false, lhSeen = false, lhInit = false;
    double lhX = 0, lhY = 0, lhHp = -1, lhEnd = -100;
    std::string lhName;
    bool pdOn = false, pdPrev = false;
    bool holdOn = false;
};
inline bool ac_world(const std::string &id)
{
    return id == "ia" || id == "lt" || id == "pk";
}
inline bool ac_th_free(const Ctx &C, const AcTx &T, double now)
{
    return T.id && *T.id == "th" && T.thFree && now - T.at < C.f("thopen", 8);
}
inline double ac_th_at(const Ctx &C, const AcTx &T, double now)
{
    return ac_th_free(C, T, now) ? now : T.thLast;
}
inline bool ac_feed(const Ctx &C, AcTx &T, const std::string &key, const std::string &name, double now)
{
    if (key == T.last)
        return false;
    T.last = key;
    if (key.empty())
        return false;
    auto id = ac_of(C, name);
    if (!id)
        return false;
    if (ac_world(*id) && now - T.ixAt < C.f("pacwin", 2))
        return false;
    if (*id == "th")
    {
        bool prevTh = T.id && *T.id == "th";
        if (prevTh && T.thOpen && name != T.thName && (now - T.at < C.f("pathgap", 2.5) || ac_th_free(C, T, now)))
        {
            T.thOpen = false;
            T.thLast = now;
            return false;
        }
        if (prevTh && now - T.thLast < C.f("thgap", 1.0))
            return false;
        T.thName = name;
        T.thOpen = true;
        T.thFree = true;
        T.thLast = now;
    }
    T.seq = T.seq % 999 + 1;
    T.id = id;
    T.at = now;
    return true;
}
inline bool ac_force(const Ctx &C, AcTx &T, const std::string &id, double now, double gap)
{
    if (!ac_on(C, id))
        return false;
    if (id == "th" && ac_th_free(C, T, now))
    {
        T.thFree = false;
        T.thLast = now;
        return false;
    }
    double ref = id == "th" && T.thLast > T.at ? T.thLast : T.at;
    if (T.id && *T.id == id && now - ref < gap)
        return false;
    if (id == "th")
    {
        T.thName.clear();
        T.thOpen = false;
        T.thFree = false;
        T.thLast = now;
    }
    T.seq = T.seq % 999 + 1;
    T.id = id;
    T.at = now;
    return true;
}
inline std::optional<std::string> ix_id(const Ctx &C, const std::string &actor)
{
    auto id = ac_of(C, actor);
    if (id && ac_world(*id))
        return id;
    std::string s = actor;
    for (char &ch : s)
        ch = (char)std::tolower((unsigned char)ch);
    return ac_of(C, s.find("item") != std::string::npos ? "pickup" : "interact");
}
inline std::string ix_body(const Ctx &C, const std::string &name, bool obj, bool alive)
{
    if (name.empty() || !obj || alive || C.f("palt", 1) != 1)
        return name;
    return "dead_body " + name;
}
inline bool lh_want(const Ctx &C, const std::string &actor)
{
    return C.f("palthold", 1) == 1 && actor.rfind("dead_body ", 0) != 0;
}
inline bool ac_ix(const Ctx &C, AcTx &T, const std::string &actor, double now)
{
    if (C.f("paix", 1) != 1 || actor.empty() || now - T.ixAt < 0.5)
        return false;
    auto id = ix_id(C, actor);
    if (!id)
        return false;
    bool hold = *id == "lt" && lh_want(C, actor);
    if (hold && actor == T.lhName && ((T.lhOn && T.id && *T.id == "lh") || now - T.lhEnd < C.f("palhgap", 1)))
        return false;
    if (hold)
    {
        id = std::string("lh");
        T.lhSeen = false;
        T.lhInit = false;
        T.lhName = actor;
    }
    T.lhOn = hold;
    T.seq = T.seq % 999 + 1;
    T.id = id;
    T.at = now;
    T.ixAt = now;
    return true;
}
struct HitSt
{
    double hp = -1;
    double at = -100;
};
inline const char *hit_side(double rel)
{
    double a = std::fabs(rel);
    if (a <= 45)
        return "f";
    if (a >= 135)
        return "b";
    return rel > 0 ? "r" : "l";
}
inline std::optional<double> hit_enum_deg(int e)
{
    static const double k[] = {0, 180, -90, 90, -45, 45, -135, 135};
    if (e < 1 || e > 8)
        return std::nullopt;
    return k[e - 1];
}
inline const char *hit_enum(int e)
{
    auto d = hit_enum_deg(e);
    return d ? hit_side(*d) : nullptr;
}
// Hit zone for the light-flinch table: 0 head/neck, 3 trunk and legs, otherwise 1 (left) or 2 (right) by bearing.
inline int hit_zone(const std::string &bone, double rel)
{
    auto has = [&](const char *s) { return bone.find(s) != std::string::npos; };
    if (has("head") || has("neck"))
        return 0;
    if (has("spine_01") || has("pelvis") || has("thigh") || has("calf") || has("foot"))
        return 3;
    return rel > 0 ? 2 : 1;
}
inline const char *hit_partner(double rel, double bodyYaw, double partnerYaw)
{
    return hit_side(ang_diff(bodyYaw + rel, partnerYaw));
}
inline std::string hit_light_id(int zone, const char *side)
{
    int z = zone <= 0 ? 0 : (zone <= 2 ? 1 : 2);
    int d = side[0] == 'f' ? 0 : (side[0] == 'b' ? 1 : (side[0] == 'l' ? 2 : 3));
    return std::string("q") + (char)('a' + z * 4 + d);
}
inline bool hit_big(const Ctx &C, double amount)
{
    return C.f("pahitlt", 1) != 1 || amount >= C.f("pahitbig", 30);
}
inline bool hit_gate(const Ctx &C, double &at, double amount, double now, double cd = -1)
{
    if (cd < 0)
        cd = C.f("pahitcd", 2);
    if (C.f("pahit", 1) != 1 || amount < C.f("pahitmin", 2) || now - at < cd)
        return false;
    at = now;
    return true;
}
inline bool hit_feed(const Ctx &C, HitSt &H, double hp, double now)
{
    double prev = H.hp;
    H.hp = hp;
    if (prev < 0 || hp < 0)
        return false;
    return hit_gate(C, H.at, prev - hp, now);
}
inline bool ac_hit(const Ctx &C, AcTx &T, const char *side, double now)
{
    if (!side || C.f("pahit", 1) != 1)
        return false;
    T.seq = T.seq % 999 + 1;
    T.id = std::string("g") + side;
    T.at = now;
    return true;
}
inline bool ac_vault(const Ctx &C, AcTx &T, bool v, double now)
{
    bool rise = v && !T.vlast;
    T.vlast = v;
    if (!rise || !ac_on(C, "vt"))
        return false;
    T.seq = T.seq % 999 + 1;
    T.id = std::string("vt");
    T.at = now;
    return true;
}
struct VzScan
{
    bool ok = false;
    double d0 = 0, d1 = 0, top = 0;
};
inline VzScan vz_scan(const std::vector<std::pair<double, std::optional<double>>> &pts, double feet, double up,
                      double minh)
{
    VzScan S;
    for (const auto &p : pts)
    {
        double h = p.second ? *p.second - feet : -1e9;
        bool obst = p.second && h >= minh && h <= up - 5;
        if (!obst)
        {
            if (S.ok)
                break;
            continue;
        }
        if (!S.ok)
        {
            S.ok = true;
            S.d0 = p.first;
            S.top = *p.second;
        }
        S.d1 = p.first;
        S.top = std::max(S.top, *p.second);
    }
    return S;
}
inline double vz_arc(double s, double d0, double d1, double reach, double ramp)
{
    double a = d0 - reach, b = d1 + reach;
    if (s >= a && s <= b)
        return 1;
    if (ramp <= 0)
        return 0;
    double u = s < a ? (s - (a - ramp)) / ramp : ((b + ramp) - s) / ramp;
    u = std::max(0.0, std::min(1.0, u));
    return u * u * (3 - 2 * u);
}
inline double vz_lift(const VzScan &S, double s, double feet, double reach, double ramp, double margin)
{
    if (!S.ok)
        return 0;
    return vz_arc(s, S.d0, S.d1, reach, ramp) * std::max(0.0, S.top + margin - feet);
}
inline double vz_step(double cur, double want, double dt, double rate)
{
    double m = rate * std::max(0.0, std::min(dt, 0.25));
    if (want > cur)
        return std::min(want, cur + m);
    return std::max(want, cur - m);
}
struct VzRange
{
    bool on = false;
    double z0 = 0, lo = 0, hi = 0, t0 = 0;
};
inline bool vz_track(VzRange &R, bool v, double z, double now)
{
    if (v)
    {
        if (!R.on)
        {
            R.on = true;
            R.z0 = R.lo = R.hi = z;
            R.t0 = now;
        }
        else
        {
            R.lo = std::min(R.lo, z);
            R.hi = std::max(R.hi, z);
        }
        return false;
    }
    bool end = R.on;
    R.on = false;
    return end;
}
inline const char *lh_tick(const Ctx &C, AcTx &T, bool open, bool hasPos, double x, double y, double hp, double now)
{
    if (!T.lhOn)
        return nullptr;
    const char *why = nullptr;
    if (!T.id || *T.id != "lh")
        why = "other_act";
    else
    {
        if (!T.lhInit)
        {
            T.lhInit = true;
            T.lhX = x;
            T.lhY = y;
            T.lhHp = hp;
        }
        if (open)
            T.lhSeen = true;
        if (hp >= 0 && T.lhHp >= 0 && hp > T.lhHp)
            T.lhHp = hp;
        if (T.lhSeen && !open)
            why = "window_closed";
        else if (!T.lhSeen && now - T.at >= C.f("palhwait", 4))
            why = "window_timeout";
        else if (hasPos && std::hypot(x - T.lhX, y - T.lhY) > C.f("palhwalk", 150))
            why = "walked_away";
        else if (hp >= 0 && T.lhHp >= 0 && T.lhHp - hp >= C.f("pahitmin", 2))
            why = "took_damage";
        else if (now - T.at >= C.f("palhmax", 300))
            why = "timeout";
    }
    if (why)
    {
        T.lhOn = false;
        T.lhEnd = now;
    }
    return why;
}
inline const char *ac_pda_tick(const Ctx &C, AcTx &T, bool pdaOpen, double now)
{
    if (C.f("papda", 1) != 1 || !pdaOpen)
    {
        T.pdPrev = false;
        if (T.pdOn)
        {
            T.pdOn = false;
            if (T.id && *T.id == "pd")
                T.id.reset();
            return C.f("papda", 1) != 1 ? "disabled" : "closed";
        }
        return nullptr;
    }
    if (T.pdOn && (!T.id || *T.id != "pd"))
        T.pdOn = false;
    if (!T.pdPrev)
    {
        T.pdPrev = true;
        if (!T.lhOn)
        {
            T.pdOn = true;
            T.seq = T.seq % 999 + 1;
            T.id = std::string("pd");
            T.at = now;
            return "start";
        }
    }
    return nullptr;
}
inline std::string ac_token(const Ctx &C, const AcTx &T, double now)
{
    if (T.id && *T.id == "lh")
        return T.lhOn && ac_on(C, "lh") ? *T.id + inum(T.seq) : std::string();
    if (T.id && *T.id == "pd")
        return T.pdOn && ac_on(C, "pd") ? *T.id + inum(T.seq) : std::string();
    // A hold action only ever emits while the hold is latched. Once the hold is dropped
    // (montage_done / a suppress rule) it must not fall through to the pacwin timed tail, otherwise
    // the remote keeps the hold token alive for up to pacwin after the montage is gone.
    if (T.id && ac_is_hold(*T.id))
        return T.holdOn && ac_on(C, *T.id) ? *T.id + inum(T.seq) : std::string();
    if (!T.id || now - T.at >= C.f("pacwin", 2) || !ac_on(C, *T.id))
        return std::string();
    return *T.id + inum(T.seq);
}
// A released or suppressed hold montage lingers as GetCurrentActiveMontage while it
// blends out, so it may only replay the same hold once the release window has elapsed.
inline bool ac_hold_replay(bool sameDone, bool playing, double sinceDone, double win)
{
    return sameDone && playing && sinceDone >= win;
}
inline bool ac_tok_ok(const std::string &t)
{
    const size_t n = static_cast<size_t>(ac_id_len(t));
    if (t.size() < n + 1 || t.size() > n + 3)
        return false;
    std::string_view head(t.data(), n);
    bool okHead =
        is_custom_ac(head) || (n == 2 && std::islower((unsigned char)t[0]) && std::islower((unsigned char)t[1]));
    if (!okHead)
        return false;
    for (size_t i = n; i < t.size(); i++)
        if (t[i] < '0' || t[i] > '9')
            return false;
    return true;
}
struct AcRx
{
    std::optional<std::string> last;
};
inline std::optional<std::string> ac_rx(const Ctx &C, AcRx &R, const std::optional<std::string> &tok)
{
    if (!tok || !ac_tok_ok(*tok))
        return std::nullopt;
    if (R.last && *R.last == *tok)
        return std::nullopt;
    R.last = tok;
    std::string id = tok->substr(0, static_cast<size_t>(ac_id_len(*tok)));
    if (!ac_on(C, id))
        return std::nullopt;
    return id;
}
inline std::optional<std::string> hit_local(const Ctx &C, std::optional<std::string> &tok)
{
    std::optional<std::string> t = tok;
    tok.reset();
    if (!t || !ac_tok_ok(*t) || ((*t)[0] != 'g' && (*t)[0] != 'q'))
        return std::nullopt;
    std::string id = t->substr(0, 2);
    if (!ac_on(C, id))
        return std::nullopt;
    return id;
}
struct LhRx
{
    int ph = 0;
    std::string tok;
    double t0 = 0, until = 0;
};
inline const char *lh_st(int ph)
{
    return ph == 1 ? "acli" : ph == 2 ? "aclh" : ph == 3 ? "aclo" : nullptr;
}
inline bool lh_is(const std::string &st)
{
    return st == "acli" || st == "aclh" || st == "aclo";
}
inline const char *pd_st(int ph)
{
    return ph == 1 ? "acpi" : ph == 2 ? "acph" : ph == 3 ? "acpo" : nullptr;
}
inline bool pd_is(const std::string &st)
{
    return st == "acpi" || st == "acph" || st == "acpo";
}
inline bool ac_loop(const std::string &st)
{
    if (st == "aclh" || st == "acph")
        return true;
    return st.size() >= 4 && st.compare(0, 2, "ac") == 0 && ac_is_hold(st.substr(2));
}
struct CustHoldRx
{
    bool on = false;
    std::string id, tok;
    double t0 = 0;
    bool upper = false;
    std::string done; // released token: never restart on the same wire token
};
inline const char *cust_hold_step(const Ctx &C, CustHoldRx &R, const std::optional<std::string> &cur, double age,
                                  double now)
{
    std::string id, tok;
    if (cur && ac_tok_ok(*cur))
    {
        tok = *cur;
        id = tok.substr(0, static_cast<size_t>(ac_id_len(tok)));
    }
    if (!id.empty() && ac_is_hold(id))
    {
        if (R.tok == tok && tok == R.done)
            return nullptr;
        if (!R.on || R.tok != tok || R.id != id)
        {
            R.on = true;
            R.id = id;
            R.tok = tok;
            R.t0 = now;
            R.upper = ac_is_upper(id);
            return "start";
        }
        if (age >= C.f("palhstale", 1.5))
        {
            R.on = false;
            R.done = tok;
            return "stale_remote";
        }
        if (now - R.t0 >= C.f("palhmax", 300.0))
        {
            R.on = false;
            R.done = tok;
            return "timeout";
        }
        return nullptr;
    }
    if (R.on)
    {
        R.on = false;
        R.done = R.tok;
        return id.empty() ? "window_closed" : "replaced";
    }
    return nullptr;
}
inline double lh_len(const Ctx &C, double len)
{
    double bo = C.f("pablendout", 0.25);
    return C.f("pablendearly", 1) == 1 && len > 3.0 * bo ? len - bo : len;
}
inline void lh_go(LhRx &R, const std::string &tok, double now, double inLen)
{
    R.ph = 1;
    R.tok = tok;
    R.t0 = now;
    R.until = now + inLen;
}
inline const char *lh_rx(const Ctx &C, LhRx &R, const std::optional<std::string> &cur, double age, double now,
                         double outLen)
{
    if (!R.ph)
        return nullptr;
    if (R.ph == 3)
    {
        if (now < R.until)
            return nullptr;
        R.ph = 0;
        return "out_done";
    }
    bool stale = age >= C.f("palhstale", 2);
    bool held = cur && *cur == R.tok && !stale;
    if (!held || now - R.t0 >= C.f("palhmax", 300))
    {
        R.ph = 3;
        R.until = now + outLen;
        return stale ? "stale_remote" : !held ? "window_closed" : "timeout";
    }
    if (R.ph == 1 && now >= R.until)
    {
        R.ph = 2;
        return "loop";
    }
    return nullptr;
}
inline bool pa_ac_live(const Ctx &C, const std::string &st, const std::string &fam, const std::string &base)
{
    if (st.size() < 4 || st.compare(0, 2, "ac") != 0 || base == "ladder" || (base == "fall" && st != "acvt"))
        return false;
    return ac_on(C, st.substr(2)) && ac_ent(st, fam);
}
inline std::string pa_use(const std::string &base, const std::optional<std::string> &eq, double eqUntil,
                          const std::optional<std::string> &ac, double acUntil, double now)
{
    if (ac && now < acUntil && base != "ladder" && (base != "fall" || *ac == "acvt"))
        return *ac;
    if (eq && now < eqUntil)
        return *eq;
    return base;
}
inline std::optional<ClipPick> pa_clip(const Ctx &C, std::string st, const std::string &fam,
                                       const std::function<bool(const PaEnt &)> &load, bool bhHeldItem = true)
{
    if (st.size() >= 4 && st.compare(0, 2, "ac") == 0)
    {
        const PaEnt *e = ac_on(C, st.substr(2)) ? ac_ent(st, fam) : nullptr;
        if (e && load(*e))
            return ClipPick{e, st};
        return std::nullopt;
    }
    if (C.f("paladder", 1) == 1)
        for (const auto &s : kPaLadder)
            if (st == s.st && load(s))
                return ClipPick{&s, st};
    if (C.f("paequip", 1) == 1)
        for (const auto &s : kPaEquip)
            if (st == s.st && load(s))
                return ClipPick{&s, st};
    for (int i = 0; i < 5; i++)
    {
        if (!pa_row(st))
            return std::nullopt;
        if (C.f("pacwalk", 0) == 1)
            for (const auto &s : kPaCWalk)
                if (st == s.st && load(s))
                    return ClipPick{&s, st};
        if (C.f("paidlee", 0) == 1)
            for (const auto &s : kPaIdleE)
                if (st == s.st && fam == s.fam && load(s))
                    return ClipPick{&s, st};
        if (C.f("paaimmv", 1) == 1)
            for (const auto &s : kPaAimMv)
                if (st == s.st && load(s))
                    return ClipPick{&s, st};
        const PaEnt *e = nullptr;
        if (fam == "bh" && C.f("pabh", 0) == 1)
            e = pa_ent(st, "bhn");
        else if (fam == "bh" && C.f("pabhloco", 1) == 1)
        {
            if (st == "cidle")
                e = (bhHeldItem || C.f("pabhsquat", 0) != 1) ? pa_ent("cidle", "pt") : pa_ent("cidle", "bhn");
            else
                e = pa_ent(st, "bhn");
        }
        if (!e)
            e = pa_ent(st, fam.c_str());
        if (!e && fam == "pt" && C.f("papt", 1) == 1)
            e = pa_ent(st, "bhn");
        if (!e)
            e = pa_ent(st, "any");
        // No sprint clip for this family: the assault-rifle one is the only sprint there is, and it
        // matches the ground speed better than the run clip the fallback chain lands on.
        if (!e && st == "sprint" && fam != "ar" && C.f("pasprintany", 1) == 1)
            e = pa_ent(st, "ar");
        if (e && load(*e))
            return ClipPick{e, st};
        const char *fb = pa_fb(st);
        if (!fb)
            return std::nullopt;
        st = fb;
    }
    return std::nullopt;
}

struct Mv
{
    std::optional<std::string> c, a, f, l, act;
};
inline Mv mv_parse(const std::string &s)
{
    Mv m;
    auto dig = [](char ch) { return ch >= '0' && ch <= '9'; };
    if (s.size() < 3 || !dig(s[0]) || s[1] != ',' || !dig(s[2]))
        return m;
    m.c = s.substr(0, 1);
    m.a = s.substr(2, 1);
    size_t i = 3;
    if (i < s.size() && s[i] == ',')
        i++;
    if (i < s.size() && dig(s[i]))
        m.f = s.substr(i, 1);
    else
        m.f = std::string();
    if (i + 2 < s.size() && dig(s[i]) && s[i + 1] == ',' && dig(s[i + 2]))
        m.l = s.substr(i + 2, 1);
    if (m.l && i + 4 < s.size() && s[i + 3] == ',')
    {
        std::string t = s.substr(i + 4);
        if (ac_tok_ok(t))
            m.act = t;
    }
    return m;
}
inline int mv_lval(const Mv &m)
{
    if (!m.l || m.l->empty())
        return 0;
    char ch = (*m.l)[0];
    return (ch >= '0' && ch <= '7') ? (ch - '0') : 0;
}
inline bool mv_ladder(const Mv &m)
{
    return (mv_lval(m) & 3) == 1;
}
inline bool mv_flash(const Mv &m)
{
    return (mv_lval(m) & 4) != 0;
}
inline int mv_lean(const Mv &m)
{
    int v = mv_lval(m) & 3;
    if (v == 2)
        return -1;
    if (v == 3)
        return 1;
    return 0;
}
inline int mv_lcode(bool ladder, int lean, bool fl = false)
{
    int base = ladder ? 1 : (lean < 0 ? 2 : (lean > 0 ? 3 : 0));
    return base | (fl ? 4 : 0);
}
// The local pawn's gameplay reads (vault, PDA, montage polls) are only safe while the body gate is
// open. `bodysafe` is the master flag: with it off the gate never blocks.
inline bool gate_pass(double bodysafe, bool open)
{
    return bodysafe != 1.0 || open;
}

// One received MV state, kept compact so a ring of them costs no allocation. `f` is 0 when the
// string carried an empty fall field, `l` is 0 when it carried no lean/flash code, `act` is empty
// when it carried no action token (tokens are 3-8 chars, see ac_tok_ok).
struct MvRec
{
    double t = 0;
    bool ok = false;
    char c = '0', a = '0', f = 0, l = 0;
    char act[9] = {};
    std::optional<double> yaw;
};
inline MvRec mv_rec(double t, const Mv &m, std::optional<double> yaw)
{
    MvRec r;
    r.t = t;
    r.yaw = yaw;
    if (!m.c || m.c->empty() || !m.a || m.a->empty())
        return r;
    r.ok = true;
    r.c = (*m.c)[0];
    r.a = (*m.a)[0];
    r.f = (m.f && !m.f->empty()) ? (*m.f)[0] : 0;
    r.l = (m.l && !m.l->empty()) ? (*m.l)[0] : 0;
    if (m.act)
    {
        const size_t n = std::min<size_t>(m.act->size(), sizeof r.act - 1);
        std::memcpy(r.act, m.act->data(), n);
        r.act[n] = 0;
    }
    return r;
}
inline Mv mv_unrec(const MvRec &r)
{
    Mv m;
    if (!r.ok)
        return m;
    m.c = std::string(1, r.c);
    m.a = std::string(1, r.a);
    m.f = r.f ? std::string(1, r.f) : std::string();
    if (r.l)
        m.l = std::string(1, r.l);
    if (r.act[0])
        m.act = std::string(r.act);
    return m;
}
inline bool mv_rec_same(const MvRec &x, const MvRec &y)
{
    return x.ok == y.ok && x.c == y.c && x.a == y.a && x.f == y.f && x.l == y.l && std::strcmp(x.act, y.act) == 0;
}
// Time-ordered ring of MV states (plus the remote yaw), so the animation can follow the same delayed
// timeline as the interpolated position. Newest is at the back.
struct MvRing
{
    static constexpr size_t kCap = 48;
    static constexpr double kMinGap = 0.05;
    MvRec r[kCap];
    size_t head = 0, n = 0;
    void clear()
    {
        head = 0;
        n = 0;
    }
    const MvRec *back() const
    {
        return n ? &r[(head + n - 1) % kCap] : nullptr;
    }
    // A state identical to the newest one inside kMinGap adds nothing; anything else is appended. A
    // timestamp that goes backwards drops the ring (a restarted peer must not mix two timelines).
    void push(const MvRec &x)
    {
        const MvRec *b = back();
        if (b && x.t < b->t)
            clear();
        else if (b && x.t - b->t < kMinGap && mv_rec_same(*b, x))
            return;
        if (n == kCap)
        {
            head = (head + 1) % kCap;
            n--;
        }
        r[(head + n) % kCap] = x;
        n++;
    }
    // The state in force at time `tq`: the newest entry stamped at or before it, else the oldest entry
    // (the ring has not reached back that far yet), else null.
    const MvRec *at(double tq) const
    {
        const MvRec *best = nullptr;
        for (size_t i = 0; i < n; i++)
        {
            const MvRec &e = r[(head + i) % kCap];
            if (e.t <= tq)
                best = &e;
            else
                break;
        }
        return best ? best : (n ? &r[head] : nullptr);
    }
};
struct LRot
{
    double p = 0, y = 0, r = 0;
};
inline void rot_axes(const LRot &R, double X[3], double Y[3], double Z[3])
{
    const double k = nola::math::kDegToRad;
    double sp = std::sin(R.p * k), cp = std::cos(R.p * k), sy = std::sin(R.y * k), cy = std::cos(R.y * k),
           sr = std::sin(R.r * k), cr = std::cos(R.r * k);
    X[0] = cp * cy;
    X[1] = cp * sy;
    X[2] = sp;
    Y[0] = sr * sp * cy - cr * sy;
    Y[1] = sr * sp * sy + cr * cy;
    Y[2] = -sr * cp;
    Z[0] = -(cr * sp * cy + sr * sy);
    Z[1] = cy * sr - cr * sp * sy;
    Z[2] = cr * cp;
}
inline LRot rot_of(const double X[3], const double Y[3], const double Z[3])
{
    const double k = nola::math::kRadToDeg;
    LRot R;
    R.p = std::atan2(X[2], std::sqrt(X[0] * X[0] + X[1] * X[1])) * k;
    R.y = std::atan2(X[1], X[0]) * k;
    double sx[3], sy[3], sz[3];
    rot_axes(LRot{R.p, R.y, 0}, sx, sy, sz);
    R.r = std::atan2(Z[0] * sy[0] + Z[1] * sy[1] + Z[2] * sy[2], Y[0] * sy[0] + Y[1] * sy[1] + Y[2] * sy[2]) * k;
    return R;
}
inline LRot lean_rot(const LRot &base, double deg)
{
    double X[3], Y[3], Z[3];
    rot_axes(base, X, Y, Z);
    double a = deg * nola::math::kDegToRad, s = std::sin(a), c = std::cos(a);
    double *v[3] = {X, Y, Z};
    for (double *e : v)
    {
        double y = e[1] * c + e[2] * s, z = -e[1] * s + e[2] * c;
        e[1] = y;
        e[2] = z;
    }
    return rot_of(X, Y, Z);
}
inline double lean_step(double cur, double tgt, double dt, double rate)
{
    double d = tgt - cur, m = std::max(0.0, rate * dt);
    if (std::fabs(d) <= m)
        return tgt;
    return cur + (d > 0 ? m : -m);
}

struct LnTf
{
    double q[4];
    double t[4];
    double s[4];
};
static_assert(sizeof(LnTf) == 0x60, "FTransform double layout");
struct LnStage
{
    int pivot = -1;
    std::vector<int> bones;
};
inline void ln_axis(const LRot &base, double ax[3])
{
    double X[3], Y[3], Z[3];
    rot_axes(base, X, Y, Z);
    ax[0] = X[0];
    ax[1] = Y[0];
    ax[2] = Z[0];
}
inline void ln_qmul(const double a[4], const double b[4], double o[4])
{
    double x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    double y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    double z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    double w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    o[0] = x;
    o[1] = y;
    o[2] = z;
    o[3] = w;
}
inline void ln_qrot(const double q[4], const double v[3], double o[3])
{
    double tx = 2 * (q[1] * v[2] - q[2] * v[1]), ty = 2 * (q[2] * v[0] - q[0] * v[2]),
           tz = 2 * (q[0] * v[1] - q[1] * v[0]);
    o[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
    o[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
    o[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
}
inline std::vector<LnStage> ln_stages(const std::vector<int> &parent, const std::vector<std::string> &names)
{
    int n = (int)parent.size();
    auto idx = [&](const char *s) {
        for (int i = 0; i < n && i < (int)names.size(); i++)
            if (names[i] == s)
                return i;
        return -1;
    };
    int root = idx("jnt_root"), hips = idx("jnt_hips"), foot = idx("jnt_ik_foot_root");
    const char *sp[3] = {"jnt_spine_01", "jnt_spine_02", "jnt_spine_03"};
    std::vector<LnStage> out;
    if (root < 0 || hips < 0)
        return out;
    auto under = [&](int i, int a) {
        for (int k = 0; i >= 0 && k <= n; k++, i = parent[i])
            if (i == a)
                return true;
        return false;
    };
    std::vector<int> extra;
    for (int i = 0; i < n; i++)
    {
        if (i == root || under(i, hips) || (foot >= 0 && under(i, foot)))
            continue;
        if (under(i, root))
            extra.push_back(i);
    }
    for (const char *s : sp)
    {
        int p = idx(s);
        if (p < 0 || !under(p, hips))
            return {};
        LnStage st;
        st.pivot = p;
        for (int i = 0; i < n; i++)
            if (under(i, p))
                st.bones.push_back(i);
        st.bones.insert(st.bones.end(), extra.begin(), extra.end());
        out.push_back(std::move(st));
    }
    return out;
}
inline void ln_apply(LnTf *b, int n, const std::vector<LnStage> &st, const double ax[3], double deg)
{
    if (st.empty() || n <= 0)
        return;
    double a = -deg * nola::math::kDegToRad / (double)st.size();
    double s = std::sin(a / 2), c = std::cos(a / 2);
    double q[4] = {ax[0] * s, ax[1] * s, ax[2] * s, c};
    for (const LnStage &g : st)
    {
        if (g.pivot < 0 || g.pivot >= n)
            continue;
        double P[3] = {b[g.pivot].t[0], b[g.pivot].t[1], b[g.pivot].t[2]};
        for (int i : g.bones)
        {
            if (i < 0 || i >= n)
                continue;
            LnTf &x = b[i];
            double d[3] = {x.t[0] - P[0], x.t[1] - P[1], x.t[2] - P[2]}, r[3];
            ln_qrot(q, d, r);
            x.t[0] = P[0] + r[0];
            x.t[1] = P[1] + r[1];
            x.t[2] = P[2] + r[2];
            double o[4];
            ln_qmul(q, x.q, o);
            if (nola::math::qnorm(o))
                for (int k = 0; k < 4; k++)
                    x.q[k] = o[k];
        }
    }
}

struct PaState
{
    std::optional<double> ry, rt, recv;
    std::optional<std::string> turn;
    std::optional<double> turn_until;
    std::optional<std::string> cand;
    int cn = 0;
    std::optional<std::string> st, face;
};
inline void pa_turn_feed(const Ctx &C, PaState &Q, std::optional<double> ry, std::optional<double> rt, double recv,
                         double now)
{
    if (!ry || (Q.recv && *Q.recv == recv))
        return;
    double t = rt ? *rt : recv;
    if (Q.ry && Q.rt && t > *Q.rt)
    {
        double w = ang_diff(*ry, *Q.ry) / std::max(0.05, t - *Q.rt);
        if (std::fabs(w) >= C.f("patrn", 45))
        {
            Q.turn = w > 0 ? "turnr" : "turnl";
            Q.turn_until = now + 0.4;
        }
    }
    Q.ry = ry;
    Q.rt = t;
    Q.recv = recv;
}
inline std::optional<std::string> pa_turn_now(const PaState &Q, double now)
{
    if (Q.turn_until && now < *Q.turn_until)
        return Q.turn;
    return std::nullopt;
}
inline void pa_hold(const Ctx &C, PaState &Q, const std::string &st, const std::string &face)
{
    std::string key = st + "|" + face;
    if (Q.cand && *Q.cand == key)
        Q.cn = Q.cn + 1;
    else
    {
        Q.cand = key;
        Q.cn = 1;
    }
    if (!Q.st || Q.cn >= C.f("pahold", 2))
    {
        Q.st = st;
        Q.face = face;
    }
}
struct YawHold
{
    std::optional<double> held;
    int dir = 0;
    double until = 0;
};
inline bool pa_still(const std::optional<std::string> &st)
{
    return st && (*st == "idle" || *st == "cidle" || *st == "turnl" || *st == "turnr");
}
inline std::optional<double> yaw_hold(const Ctx &C, YawHold &H, bool still, std::optional<double> want,
                                      std::optional<double> cur, double now)
{
    if (C.f("pupyawhold", 1) != 1 || !still || !want)
    {
        H.held.reset();
        H.dir = 0;
        return want;
    }
    if (H.dir != 0)
    {
        H.held = *want;
        if (now >= H.until && (!cur || std::fabs(ang_diff(*want, *cur)) <= C.f("pupyawdone", 5)))
            H.dir = 0;
        return want;
    }
    if (!H.held)
        H.held = cur ? *cur : *want;
    double d = ang_diff(*want, *H.held);
    if (std::fabs(d) >= C.f("pupyawmax", 45))
    {
        H.dir = d > 0 ? 1 : -1;
        H.until = now + C.f("pupyawt", 0.4);
        H.held = *want;
        return want;
    }
    return H.held;
}
inline std::optional<std::string> yaw_hold_turn(const Ctx &C, const YawHold &H, const std::optional<std::string> &feed)
{
    if (C.f("pupyawhold", 1) != 1)
        return feed;
    if (H.dir > 0)
        return std::string("turnr");
    if (H.dir < 0)
        return std::string("turnl");
    return std::nullopt;
}
inline std::string pa_pistol_run(const Ctx &C, const std::string &st, const std::string &sec, double speed,
                                 const std::string &fam)
{
    const char *ps = pa_sec(sec);
    if (C.f("pabh", 0) != 1 && speed >= kWalkMax && ps && st == ps)
    {
        if ((fam == "pt" && C.f("papt", 1) == 1) || (fam == "bh" && C.f("pabhloco", 1) == 1))
            return "r" + st;
    }
    return st;
}
inline double bhn_nat_speed(const char *rel)
{
    if (!rel)
        return 0.0;
    if (std::strstr(rel, "AS_tp_bh_walk_") != nullptr)
        return 114.0;
    if (std::strstr(rel, "AS_tp_bh_run_") != nullptr)
        return 285.0;
    return 0.0;
}
inline double pa_rate(const Ctx &C, const PaEnt &e, double speed)
{
    double nat = e.has_nat ? e.nat : 0.0;
    if (nat <= 0.0 && C.f("pabh", 0) != 1 && C.f("pabhloco", 1) == 1)
        nat = bhn_nat_speed(e.rel);
    double rate = 1.0;
    if (nat > 0.0 && speed >= 30)
        rate = std::max(0.6, std::min(C.f("pamaxr", 2.5), speed / nat));
    return rate;
}
inline int fall_hold(const Ctx &C, double &fallSince, bool falling, bool jumping, bool ladder, double now)
{
    if (ladder)
    {
        fallSince = -1.0;
        return 0;
    }
    if (jumping)
    {
        fallSince = 0.0;
        return 1;
    }
    if (falling)
    {
        if (fallSince < 0.0)
            fallSince = now;
        if (fallSince == 0.0)
            return 1;
        const double hold = C.f("pafallhold", 0.12);
        return (hold <= 0.0 || now - fallSince + 1e-9 >= hold) ? 1 : 0;
    }
    fallSince = -1.0;
    return 0;
}

struct PfState
{
    int n = 0;
    std::optional<double> hh, own;
};
inline double pf_z(const Ctx &C, double z, const std::optional<std::string> &fh, std::optional<double> own_read,
                   std::optional<double> &pfH, PfState &F)
{
    if (C.f("pupfeet", 0) != 1)
        return z;
    auto hh = tonum(fh ? *fh : std::string());
    if (!hh || *hh < 10 || *hh > 200)
        return z;
    std::optional<double> own = own_read;
    if (own && *own >= 10 && *own <= 200)
        pfH = own;
    else
        own = pfH;
    if (!own)
        return z;
    if (!F.hh || std::fabs(*F.hh - *hh) > 1 || std::fabs(*F.own - *own) > 1)
    {
        F.n = F.n + 1;
        F.hh = hh;
        F.own = own;
        if (F.n <= 30 || F.n % 50 == 0)
            C.say(fmt("body.pupfeet src_hh=%.1f pup_hh=%.1f dz_cm=%+.1f count=%d", *hh, *own, *own - *hh, F.n));
    }
    return z - *hh + *own;
}

inline std::optional<int> tgt_mode(const Ctx &C, std::optional<int> mm, bool forced)
{
    if (!mm || C.f("tgtnone", 1) == 1)
        return std::nullopt;
    if (C.f("tgtwalk", 1) == 1)
        return *mm == 2 ? std::optional<int>(1) : std::nullopt;
    return forced && *mm == 1 ? std::optional<int>(2) : std::nullopt;
}

inline std::optional<bool> tgt_cmc(const Ctx &C, std::optional<bool> active, bool ours)
{
    if (!active)
        return std::nullopt;
    if (C.f("tgtnone", 1) == 1)
        return *active ? std::optional<bool>(false) : std::nullopt;
    return !*active && ours ? std::optional<bool>(true) : std::nullopt;
}

// The invisible target hit proxy keeps CharacterMovement deactivated, so ACharacter::Crouch() is a
// silent no-op. Crouch is applied to the capsule directly: half-height shrinks by `drop` and the
// mesh is lifted by the same amount, which keeps the feet on the ground while the capsule top (and
// with it the head/shoulder hit volume) drops with the remote player.
struct CrouchPose
{
    double hh = 0;
    double mesh_dz = 0;
    bool clamped = false;
};

inline CrouchPose tgt_crouch_pose(double baseHh, double drop, bool crouch)
{
    CrouchPose o;
    if (!(baseHh > 1) || !(drop > 0))
    {
        o.hh = baseHh;
        return o;
    }
    const double minHh = baseHh * 0.5;
    const double want = crouch ? baseHh - drop : baseHh;
    o.clamped = want < minHh;
    o.hh = o.clamped ? minHh : want;
    o.mesh_dz = baseHh - o.hh;
    return o;
}

// Bullet hits resolve to a bone only when the hit mesh owns kinematic PhysicsAsset bodies, and those
// bodies only exist while the component has a usable collision setup: QueryAndPhysics creates them,
// while the engine's "Custom" profile name carries no channel responses at all (copying that name is
// a no-op). A real named project profile is the only portable way to copy a live NPC mesh's setup.
inline bool tgt_ce_ok(int collisionEnabled)
{
    return collisionEnabled == 3; // ECollisionEnabled::QueryAndPhysics
}

// The invisible hit proxy needs three different collision answers at once. An actor whose collision
// flag is cleared makes the engine report NoCollision for every component under it regardless of the
// component's own mode, so the actor flag stays on and only the capsule is switched off; that capsule
// is what would otherwise push the local player and answer interaction traces. The mesh keeps a mode
// that creates the kinematic PhysicsAsset bodies bullets resolve per bone.
//
// The capsule is the only part the local player's movement sweep can be blocked by, because the
// visible puppet is non-colliding by design: it is ON while the player stands clear of the proxy and
// OFF only while the player overlaps it (75/95 cm hysteresis) or a cinematic parks the proxy. Turning
// it off everywhere made the remote player walk-through for the client.
struct TgtCollPolicy
{
    bool actor = true;
    bool capsule =
        true;     // CapsuleComponent QueryAndPhysics (+ tgt_capsule_override()) when true, NoCollision when false
    int mesh = 3; // QueryAndPhysics on every SkeletalMeshComponent
};

inline TgtCollPolicy tgt_coll_policy(bool collide, bool overlap)
{
    TgtCollPolicy p;
    if (!collide)
    {
        p.actor = false;
        p.capsule = false;
        p.mesh = 0;
        return p;
    }
    p.capsule = !overlap;
    return p;
}

// A component's reported collision mode is only meaningful while its owning actor still has collision
// enabled, so a zero read-back has to be attributed to the actor flag before forcing the component.
inline int tgt_ce_effective(int componentCe, bool actorCollisionEnabled)
{
    return actorCollisionEnabled ? componentCe : 0;
}

inline bool tgt_ce_needs_fix(int componentCe, bool actorCollisionEnabled)
{
    return !tgt_ce_ok(tgt_ce_effective(componentCe, actorCollisionEnabled));
}

inline bool tgt_prof_usable(std::string_view name)
{
    return !name.empty() && name != "nil" && name != "Custom" && name != "NoCollision";
}

// Preference order: the live human NPC mesh's own profile, then an explicit fallback name, then the
// per-channel table below.
inline std::string tgt_prof_choice(std::string_view npcProfile, std::string_view fallback)
{
    if (tgt_prof_usable(npcProfile))
        return std::string(npcProfile);
    if (tgt_prof_usable(fallback))
        return std::string(fallback);
    return std::string();
}

// Fallback channel responses for a hit proxy whose reference mesh could not be read: every trace a
// bullet can use blocks, while the channels that would let an invisible body push the local player
// around (Pawn), hold up vehicles, behave as scenery or answer an interaction prompt stay ignored.
// Channel 15 is the interaction trace the wound-hold path enables on a real wounded body; an invisible
// twin that blocked it would answer [F] prompts for ladders, doors and loot from behind the player.
inline int tgt_interact_channel()
{
    return 15;
}

inline int tgt_channel_response(int channel)
{
    if (channel == tgt_interact_channel())
        return 0; // ECR_Ignore
    switch (channel)
    {
    case 2:       // Pawn
    case 6:       // Vehicle
    case 7:       // Destructible
        return 0; // ECR_Ignore
    default:
        return 2; // ECR_Block
    }
}

inline bool tgt_channel_blocked(int channel)
{
    return tgt_channel_response(channel) == 2;
}

// The proxy's capsule keeps its native responses (bullets resolved on the mesh bones with them before
// the capsule was ever parked) and pins only two channels while it is ON: Pawn blocks, so the local
// player cannot walk through the remote player, and the interaction channel ignores, so the invisible
// twin never answers [F] prompts.
inline constexpr int kTgtCapsuleOverrides[2] = {2, 15}; // Pawn, tgt_interact_channel()

inline int tgt_capsule_override(int channel)
{
    return channel == tgt_interact_channel() ? 0 /* ECR_Ignore */ : 2 /* ECR_Block */;
}

// A hit proxy must never be leader-posed: the engine refuses to create physics state on a
// leader-posed skeletal mesh, which destroys every PhysicsAsset body the bone hitboxes come from.
// Mirroring replays the puppet's clip on the proxy's own AnimInstance instead; the leader mode is
// kept only as an explicit A/B switch.
enum class TgtPoseMode : uint8_t
{
    off = 0,
    mirror = 1,
    leader = 2
};

inline TgtPoseMode tgt_pose_mode(int flag)
{
    switch (flag)
    {
    case 0:
        return TgtPoseMode::off;
    case 2:
        return TgtPoseMode::leader;
    default:
        return TgtPoseMode::mirror;
    }
}

enum class TgtPoseAct : uint8_t
{
    keep,
    play,
    stop
};

// One decision per pose sync: start the clip the puppet is playing, stop a clip that ended, leave an
// unchanged clip alone (replaying it every tick would restart the pose from frame zero). `tgtPlaying`
// reports whether the proxy's own AnimInstance is still running that clip: a hit-react or an anim
// state transition ends it while the puppet keeps playing, and keeping a stopped montage would freeze
// the skeleton at the last pose, so it is replayed instead.
inline TgtPoseAct tgt_pose_act(bool haveCurrent, bool currentIsWant, bool wantValid, bool tgtPlaying)
{
    if (wantValid)
    {
        if (!haveCurrent || !currentIsWant)
            return TgtPoseAct::play;
        return tgtPlaying ? TgtPoseAct::keep : TgtPoseAct::play;
    }
    return haveCurrent ? TgtPoseAct::stop : TgtPoseAct::keep;
}

// Which clip the hit proxy mirrors. Normally the puppet's current montage at the puppet's own play
// rate. A sleeping peer lies in bed on a dedicated sleep montage while the puppet's ordinary clip
// state is cleared, so that montage has to become the source - otherwise the hit bodies stay standing
// upright beside the bed. It plays at a fixed rate and starts on its idle section, matching how the
// puppet is put to sleep.
struct TgtPoseSrc
{
    bool ok = false;
    bool sleep = false;
    double rate = 1.0;
    const char *section = nullptr;
};

inline TgtPoseSrc tgt_pose_src(bool sleepAnim, bool sleepMonValid, bool clipValid, std::optional<double> clipRate)
{
    TgtPoseSrc o;
    if (sleepAnim)
    {
        o.ok = sleepMonValid;
        o.sleep = true;
        o.rate = 1.0;
        o.section = "idle_a";
        return o;
    }
    o.ok = clipValid;
    o.rate = clipRate.value_or(1.0);
    return o;
}

// The proxy mirrors the puppet's own montage positions on a timer. A long clip drifts behind the
// shooter's pose when one instance drops frames, so an active locomotion/action frame is resynced
// often; an idle body with no action clip only needs the slow correction.
inline constexpr double kTgtResyncActive = 0.05;
inline constexpr double kTgtResyncIdle = 0.25;

inline double tgt_resync_gap(bool moving, bool action)
{
    return (moving || action) ? kTgtResyncActive : kTgtResyncIdle;
}

// Per-bone drift between the proxy and the puppet: one entry per sampled bone, in cm apart.
struct BoneDelta
{
    std::string name;
    double cm = 0.0;
};

struct BoneDiffSummary
{
    int n = 0;
    double p95Cm = 0.0;
    double maxCm = 0.0;
    std::string top; // up to topK worst bones: "jnt_r_fore_arm:18.2,jnt_r_hand:14.1"
};

// Worst-first order (ties by name) keeps the summary deterministic. p95 is the value at index
// floor(0.05*(n-1)) of that descending order: the worst bone for n <= 20, the fifth worst for n = 100.
inline BoneDiffSummary summarize_bone_deltas(std::vector<BoneDelta> deltas, int topK = 3)
{
    BoneDiffSummary s;
    if (deltas.empty())
    {
        s.top = "-";
        return s;
    }
    std::sort(deltas.begin(), deltas.end(),
              [](const BoneDelta &a, const BoneDelta &b) { return a.cm != b.cm ? a.cm > b.cm : a.name < b.name; });
    s.n = (int)deltas.size();
    s.maxCm = deltas[0].cm;
    s.p95Cm = deltas[(size_t)std::floor(0.05 * (double)(deltas.size() - 1))].cm;
    const size_t k = std::min(deltas.size(), (size_t)std::max(topK, 0));
    for (size_t i = 0; i < k; i++)
    {
        char num[32];
        std::snprintf(num, sizeof num, "%.1f", deltas[i].cm);
        if (i)
            s.top += ',';
        s.top += deltas[i].name + ':' + num;
    }
    if (s.top.empty())
        s.top = "-";
    return s;
}

// One overlay slot the puppet is currently driving (detector pose, rifle-stance blend, a mod's
// ContextualSlot action). The key is the asset/profile identity; a changed key means the slot clip
// was replaced and the proxy must restart it.
struct OvWant
{
    std::string slot;
    std::string key;
};

struct OvCur
{
    std::string key;
    bool monOk = false;
    int bad = 0;
};

enum class OvAct : uint8_t
{
    keep,
    play,
    stop
};

struct OvStep
{
    std::string slot;
    std::string key;
    OvAct act;
};

// Decide per overlay slot whether the proxy should start the slot montage, leave it alone, or stop a
// slot the puppet no longer drives. `monOk` is false when the proxy's own montage vanished (clip
// interrupt), which replays the slot instead of leaving the pose frozen on the last frame.
inline std::vector<OvStep> tgt_ov_plan(const std::vector<OvWant> &want, const std::map<std::string, OvCur> &cur)
{
    std::vector<OvStep> out;
    std::set<std::string> keep;
    for (const OvWant &w : want)
    {
        keep.insert(w.slot);
        auto it = cur.find(w.slot);
        const bool same = it != cur.end() && it->second.key == w.key && (it->second.bad >= 5 || it->second.monOk);
        out.push_back({w.slot, w.key, same ? OvAct::keep : OvAct::play});
    }
    for (const auto &kv : cur)
        if (!keep.count(kv.first))
            out.push_back({kv.first, kv.second.key, OvAct::stop});
    return out;
}

// The third-person weapon, its attachments and a held detector hang off the puppet's mesh sockets, so
// a downed peer keeps a floating gun beside the body through the whole fall/wake cycle. They stay
// hidden until the peer is fully standing again, and the first standing frame is the one that arms an
// equip clip so the gun does not snap back into the hands without animation.
struct WdWpn
{
    bool hide = false;
    bool equip = false;
    double until = 0.0;
};

inline WdWpn wd_wpn_step(bool down, bool waking, double now, double healUntil, bool wasHidden, double equipSecs)
{
    WdWpn o;
    o.hide = down || waking || now < healUntil;
    o.equip = wasHidden && !o.hide;
    o.until = o.equip ? now + equipSecs : 0.0;
    return o;
}

// The downed/wake hide pass remembers which weapon components it already turned invisible. A weapon
// rebuild can install a fresh set with the same count, so a count-only cache skips those meshes and
// leaves the gun floating beside the body. Compare the cached addresses with the live list instead.
inline bool wpn_addrs_changed(const std::vector<uint64_t> &prev, const std::vector<uint64_t> &cur)
{
    if (prev.size() != cur.size())
        return true;
    return !std::equal(prev.begin(), prev.end(), cur.begin());
}

// Compact address signature for the per-tick hide cache; 0 is reserved for "nothing hidden yet".
inline uint64_t wpn_addr_sig(const std::vector<uint64_t> &addrs)
{
    uint64_t h = 1469598103934665603ull;
    for (uint64_t a : addrs)
    {
        h ^= a;
        h *= 1099511628211ull;
    }
    h ^= static_cast<uint64_t>(addrs.size());
    h *= 1099511628211ull;
    return h ? h : 1;
}

// Only weapon families that ship a third-person equip clip get one; bare hands have nothing to equip.
inline std::optional<std::string> wd_wpn_equip(const Ctx &C, const std::string &fam)
{
    if (fam.empty() || C.f("paequip", 1) != 1)
        return std::nullopt;
    std::string tok = "eq" + fam;
    for (const auto &e : kPaEquip)
        if (tok == e.st)
            return tok;
    return std::nullopt;
}

// A hit-target that is one of our own body proxies (the visual puppet or the co-located invisible
// target) is not "some other actor": counting it as such restored the downed-peer prompt's NameText
// between polls and let the empty-NameTextKey error string through.
inline bool wd_other_actor(bool hasTgt, bool tgtBody, bool hasAct, bool actBody, bool hasComp, bool compBody)
{
    return (hasTgt && !tgtBody) || (hasAct && !actBody) || (hasComp && !compBody);
}

// `matched`: an interaction target is the wounded pawn itself. `fallback`: a downed peer is within
// reach. `other`: the player is hovering a third-party actor. `viewVisible`: the prompt widget is
// on screen. The prompt belongs to us only when nothing else claims the reticle.
inline bool wd_prompt_show(bool matched, bool fallback, bool other, bool viewVisible)
{
    if (matched)
        return true;
    if (other || !fallback)
        return false;
    return viewVisible;
}

struct RSnap
{
    uint64_t seq = 0;
    double x = 0, y = 0, z = 0, vx = 0, vy = 0;
    std::optional<double> yaw;
    std::optional<double> t;
    double recv = 0;
};

struct RVel
{
    bool init = false;
    int der = 0, sent = 0;
    double at = 0;
    std::optional<uint64_t> r;
    std::optional<double> t, x, y, vx, vy;
};
inline std::pair<double, double> r_vel(const Ctx &C, RVel &D, const RSnap &r, double now)
{
    double sx = r.vx, sy = r.vy;
    if (!D.init)
    {
        D = RVel{};
        D.init = true;
        D.at = now;
    }
    double t = r.t ? *r.t : r.recv;
    if (!D.r || *D.r != r.seq)
    {
        double vx = 0, vy = 0;
        if (D.t && t > *D.t)
        {
            double dt = t - *D.t;
            if (dt >= 0.02 && dt <= 1)
            {
                vx = (r.x - *D.x) / dt;
                vy = (r.y - *D.y) / dt;
                double mx = C.f("nsvmax", 1500);
                if (vx * vx + vy * vy > mx * mx)
                {
                    vx = 0;
                    vy = 0;
                }
            }
        }
        if (!(D.t && t <= *D.t))
        {
            D.vx = vx;
            D.vy = vy;
        }
        D.r = r.seq;
        D.t = t;
        D.x = r.x;
        D.y = r.y;
        if (sx * sx + sy * sy < 25 && vx * vx + vy * vy >= 900)
            D.der = D.der + 1;
        else if (sx * sx + sy * sy >= 25)
            D.sent = D.sent + 1;
        if (now - D.at >= 10)
        {
            if (D.der > 0)
                C.say(fmt("body.rvel_stat10 derived=%d sent=%d rvder=%s", D.der, D.sent, C.s("rvder").c_str()));
            D.der = 0;
            D.sent = 0;
            D.at = now;
        }
    }
    if (C.f("rvder", 0) != 1 || sx * sx + sy * sy >= 25)
        return {sx, sy};
    double dx = D.vx.value_or(0), dy = D.vy.value_or(0);
    if (dx * dx + dy * dy >= 900)
        return {dx, dy};
    return {sx, sy};
}

struct HPt
{
    double t, x, y, z;
};
struct HPtRing
{
    static constexpr size_t kCap = 128;
    HPt buf[kCap]{};
    size_t head = 0;
    size_t len = 0;

    size_t size() const
    {
        return len;
    }
    bool empty() const
    {
        return len == 0;
    }
    void clear()
    {
        head = 0;
        len = 0;
    }
    HPt &front()
    {
        return buf[head];
    }
    const HPt &front() const
    {
        return buf[head];
    }
    HPt &back()
    {
        return buf[(head + len - 1) % kCap];
    }
    const HPt &back() const
    {
        return buf[(head + len - 1) % kCap];
    }
    HPt &operator[](size_t i)
    {
        return buf[(head + i) % kCap];
    }
    const HPt &operator[](size_t i) const
    {
        return buf[(head + i) % kCap];
    }
    void push_back(const HPt &pt)
    {
        if (len == kCap)
        {
            buf[head] = pt;
            head = (head + 1) % kCap;
        }
        else
        {
            buf[(head + len) % kCap] = pt;
            ++len;
        }
    }
    void pop_front()
    {
        if (len == 0)
            return;
        head = (head + 1) % kCap;
        --len;
    }
    HPtRing &operator=(std::initializer_list<HPt> il)
    {
        clear();
        for (const auto &pt : il)
            push_back(pt);
        return *this;
    }
};
struct JitterRing
{
    static constexpr size_t kCap = 128;
    struct Entry
    {
        double at = 0.0;
        double j = 0.0;
    };
    Entry buf[kCap]{};
    size_t head = 0;
    size_t len = 0;

    void clear()
    {
        head = 0;
        len = 0;
    }
    void push(double at, double j)
    {
        if (len == kCap)
        {
            buf[head] = Entry{at, j};
            head = (head + 1) % kCap;
        }
        else
        {
            buf[(head + len) % kCap] = Entry{at, j};
            ++len;
        }
    }
    double p90(double now, double win_s = 2.0) const
    {
        double scratch[kCap];
        size_t cnt = 0;
        for (size_t i = 0; i < len; ++i)
        {
            const Entry &e = buf[(head + i) % kCap];
            if (e.at <= now && (now - e.at) <= win_s)
                scratch[cnt++] = e.j;
        }
        if (cnt == 0)
            return 0.0;
        const size_t idx = (cnt - 1) * 9 / 10;
        std::nth_element(scratch, scratch + idx, scratch + cnt);
        return scratch[idx];
    }
};
struct Mover
{
    bool has = false;
    double x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0, st = 0;
    std::optional<double> ts, yaw;
    HPtRing h;
    JitterRing jit_ring;
    std::optional<double> hAt, off, T, dx, dy, mvAt, at, nbvx, nbvy, rt;
    bool stopped = false;
    bool drive = false;
    bool fr = false;
    bool av = false;
    double jit = 0, svx = 0, svy = 0, svz = 0;
};

struct NB
{
    bool init = false;
    double at = 0, lag = 0, t_sum = 0, jit_sum = 0, ffv_sum = 0;
    int ip = 0, fim = 0, cut = 0, slow = 0, ff_n = 0;
};
inline NB &nb_st(const Ctx &C, NB &B, double now)
{
    if (!B.init)
    {
        B = NB{};
        B.init = true;
        B.at = now;
    }
    if (now - B.at >= 10)
    {
        if (B.ip > 0 || B.cut > 0 || B.slow > 0)
            C.say(fmt("body.nsip_stat10 steps=%d end=%d lag_ms=%.0f T_ms=%.1f jit_ms=%.1f ff_v=%.0f cut=%d slow=%d "
                      "nsip=%s nsnoback=%s nscap=%s",
                      B.ip, B.fim, B.lag / std::max(1, B.ip) * 1000, B.t_sum / std::max(1, B.ip) * 1000,
                      B.jit_sum / std::max(1, B.ip) * 1000, B.ffv_sum / std::max(1, B.ff_n), B.cut, B.slow,
                      C.s("nsip").c_str(), C.s("nsnoback").c_str(), C.s("nscap").c_str()));
        B.at = now;
        B.ip = 0;
        B.fim = 0;
        B.cut = 0;
        B.slow = 0;
        B.lag = 0;
        B.t_sum = 0;
        B.jit_sum = 0;
        B.ffv_sum = 0;
        B.ff_n = 0;
    }
    return B;
}

inline void ns_hist(Mover &K, double x, double y, double z, std::optional<double> ts, double now, bool fresh,
                    double xcap = 0)
{
    K.fr = fresh;
    double t = ts ? *ts : now;
    auto &h = K.h;
    bool hasL = !h.empty();
    HPt L = hasL ? h.back() : HPt{0, 0, 0, 0};
    bool moved = !hasL || (x - L.x) * (x - L.x) + (y - L.y) * (y - L.y) + (z - L.z) * (z - L.z) >= 0.25;
    if (!moved && !(fresh && now - K.hAt.value_or(-10) >= 0.2))
        return;
    if (hasL && t < L.t - 1)
    {
        h.clear();
        K.jit_ring.clear();
        K.jit = 0.0;
        K.off.reset();
        hasL = false;
    }
    if (hasL && t <= L.t)
    {
        if (t == L.t && moved)
        {
            h.back().x = x;
            h.back().y = y;
            h.back().z = z;
        }
        return;
    }
    static constexpr double kOffTau = 4.949831645250911; // -0.1 / log(0.98): matches 0.02 step at 10 Hz
    static constexpr double kIntervalTau = 0.28;         // matches ~0.30 weight at 10 Hz
    static constexpr double kHistKeepS = 1.0;
    const double dt_arr = K.hAt ? std::clamp(now - *K.hAt, 0.0, 1.0) : 0.1;
    double o = now - t;
    if (!K.off || o < *K.off)
        K.off = o;
    else
    {
        const double a_off = -std::expm1(-dt_arr / kOffTau);
        K.off = *K.off + (o - *K.off) * a_off;
    }
    {
        double j = std::max(0.0, o - *K.off);
        K.jit_ring.push(now, j);
        K.jit = K.jit_ring.p90(now, 2.0);
    }
    if (hasL)
    {
        double g = t - L.t, T = K.T.value_or(0.05);
        if (moved && g > std::max(2.5 * T, 0.4) && !(fresh && xcap > 0))
            h.push_back({t - T, L.x, L.y, L.z});
        else if (moved && g > 0.004 && g < 0.25)
        {
            const double a_t = -std::expm1(-std::clamp(g, 0.0, 1.0) / kIntervalTau);
            K.T = T + (g - T) * a_t;
        }
        if (moved)
        {
            K.dx = x - L.x;
            K.dy = y - L.y;
            K.mvAt = now;
        }
    }
    else
        K.mvAt = now;
    h.push_back({t, x, y, z});
    K.hAt = now;
    while (h.size() > 12 && (t - h.front().t) > kHistKeepS)
        h.pop_front();
}

struct PathPt
{
    double x, y, z, g, dx, dy;
    double vx = 0, vy = 0, vz = 0;
};
// How far behind the newest sample the interpolated mover plays out, in seconds.
inline double mover_playout_delay_s(const Ctx &C, const Mover &K)
{
    double D = std::min(std::max(K.T.value_or(0.05), 0.025), C.f("nsipmax", 0.5)) + C.f("nsippad", 0.05);
    if (K.av)
        D += std::min(K.jit * C.f("avjit", 1), C.f("avjitmax", 0.15));
    return D;
}
// The delay the animation must follow: only an interpolating mover plays behind the newest sample.
inline double anim_playout_delay_s(const Ctx &C, const Mover &K)
{
    return (C.f("nsip", 0) == 1 && K.off) ? mover_playout_delay_s(C, K) : 0.0;
}
inline std::optional<PathPt> ns_path(const Ctx &C, NB &B, Mover &K, double now)
{
    auto &h = K.h;
    size_t n = h.size();
    if (n == 0 || !K.off)
        return std::nullopt;
    double D = mover_playout_delay_s(C, K);
    double xtra = K.av ? C.f("avxtra", 0.25) : 0.0;
    double rt = now - *K.off - D;
    NB &S = nb_st(C, B, now);
    S.ip = S.ip + 1;
    S.lag = S.lag + D;
    S.t_sum += K.T.value_or(0.05);
    S.jit_sum += K.jit;
    double nsvmax = C.f("nsvmax", 1500);
    auto clamp_v = [&](double &vx, double &vy, double &vz) {
        double sp = std::sqrt(vx * vx + vy * vy + vz * vz);
        if (sp > nsvmax && sp > 0)
        {
            double sc = nsvmax / sp;
            vx *= sc;
            vy *= sc;
            vz *= sc;
        }
    };
    const HPt &L = h[n - 1];
    if (n == 1 || rt >= L.t)
    {
        S.fim = S.fim + 1;
        if (n >= 2)
        {
            const HPt &P = h[n - 2];
            double xcap = C.f("nsxcap", 1.0);
            if (K.fr && xcap > 0 && L.t > P.t && now - K.st > C.f("nsxstale", 0.25))
            {
                double dt = std::max(L.t - P.t, 0.02);
                double over = std::min(rt - L.t, xcap);
                double u = over / dt;
                double vx = (rt - L.t < xcap) ? (L.x - P.x) / dt : 0.0;
                double vy = (rt - L.t < xcap) ? (L.y - P.y) / dt : 0.0;
                double vz = 0.0;
                clamp_v(vx, vy, vz);
                return PathPt{L.x + (L.x - P.x) * u, L.y + (L.y - P.y) * u, L.z, 1, L.x - P.x, L.y - P.y, vx, vy, vz};
            }
            double gp = L.t - P.t;
            bool rest = K.ts && *K.ts > L.t && (K.x - L.x) * (K.x - L.x) + (K.y - L.y) * (K.y - L.y) < 0.25;
            if (xtra > 0 && !rest && gp > 0.02 && gp < 0.6)
            {
                double cap_over = std::min(xtra, 0.5 * (xtra + 0.05));
                double over = std::min(rt - L.t, cap_over);
                double u = over / gp;
                double fade = 1.0 - over / (xtra + 0.05);
                double vscale = (rt - L.t < cap_over) ? std::max(0.0, 1.0 - 2.0 * over / (xtra + 0.05)) : 0.0;
                double vx = ((L.x - P.x) / gp) * vscale;
                double vy = ((L.y - P.y) / gp) * vscale;
                double vz = 0.0;
                clamp_v(vx, vy, vz);
                return PathPt{L.x + (L.x - P.x) * u * fade,
                              L.y + (L.y - P.y) * u * fade,
                              L.z,
                              1,
                              L.x - P.x,
                              L.y - P.y,
                              vx,
                              vy,
                              vz};
            }
            return PathPt{L.x, L.y, L.z, 0.9, L.x - P.x, L.y - P.y, 0.0, 0.0, 0.0};
        }
        if (n == 1 && K.fr && C.f("nsxcap", 1.0) > 0 && now - K.st < 0.6)
        {
            double vx = K.vx, vy = K.vy, vz = 0.0;
            clamp_v(vx, vy, vz);
            return PathPt{L.x, L.y, L.z, 0.9, 0, 0, vx, vy, vz};
        }
        return PathPt{L.x, L.y, L.z, 0.9, 0, 0, 0.0, 0.0, 0.0};
    }
    for (size_t i = n - 1; i >= 1; i--)
    {
        const HPt &P = h[i - 1];
        if (rt >= P.t || i == 1)
        {
            const HPt &Q = h[i];
            double dt = std::max(Q.t - P.t, 0.02);
            double u = std::max(0.0, (rt - P.t) / dt);
            double vx = 0.0, vy = 0.0, vz = 0.0;
            if (rt >= P.t)
            {
                vx = (Q.x - P.x) / dt;
                vy = (Q.y - P.y) / dt;
                vz = (Q.z - P.z) / dt;
                clamp_v(vx, vy, vz);
            }
            return PathPt{P.x + (Q.x - P.x) * u,
                          P.y + (Q.y - P.y) * u,
                          P.z + (Q.z - P.z) * u,
                          1,
                          Q.x - P.x,
                          Q.y - P.y,
                          vx,
                          vy,
                          vz};
        }
    }
    return std::nullopt;
}

inline std::pair<double, double> ns_noback(const Ctx &C, NB &B, const Mover &K, double vx, double vy,
                                           std::optional<double> dx, std::optional<double> dy, double now,
                                           std::optional<double> ox, std::optional<double> oy)
{
    if (ox && *ox * *ox + *oy * *oy > 900)
    {
        auto v = ns_noback(C, B, K, vx, vy, dx, dy, now, std::nullopt, std::nullopt);
        vx = v.first;
        vy = v.second;
        double ddx = *ox, ddy = *oy;
        if (now - K.mvAt.value_or(-10) >= C.f("nsbhold", 0.5))
            return {vx, vy};
        double d = std::sqrt(ddx * ddx + ddy * ddy);
        double a = (vx * ddx + vy * ddy) / d;
        double lim = -C.f("nsbmax", 60);
        if (a < lim)
        {
            NB &S = nb_st(C, B, now);
            S.slow = S.slow + 1;
            vx = vx + (lim - a) * ddx / d;
            vy = vy + (lim - a) * ddy / d;
        }
        return {vx, vy};
    }
    double d2 = dx.value_or(0) * dx.value_or(0) + dy.value_or(0) * dy.value_or(0);
    if (d2 < 1)
        return {vx, vy};
    double d = std::sqrt(d2);
    double ux = *dx / d, uy = *dy / d;
    double a = vx * ux + vy * uy;
    if (a >= 0)
        return {vx, vy};
    double lim = (now - K.mvAt.value_or(-10) < C.f("nsbhold", 0.5)) ? 0 : -C.f("nsbmax", 60);
    if (a >= lim)
        return {vx, vy};
    NB &S = nb_st(C, B, now);
    if (lim == 0)
        S.cut = S.cut + 1;
    else
        S.slow = S.slow + 1;
    return {vx + (lim - a) * ux, vy + (lim - a) * uy};
}

inline bool ns_sample(const Ctx &C, Mover &K, double x, double y, double z, std::optional<double> yaw,
                      std::optional<double> ts, double now, std::optional<double> vx, std::optional<double> vy,
                      std::optional<double> vz, bool still)
{
    ns_hist(K, x, y, z, ts, now, vx.has_value(), C.f("nsxcap", 1.0));
    if (yaw)
        K.yaw = yaw;
    if (vx)
    {
        K.has = true;
        K.x = x;
        K.y = y;
        K.z = z;
        K.vx = *vx;
        K.vy = vy.value_or(0);
        K.vz = vz.value_or(0);
        K.st = now;
        K.ts = ts;
        return true;
    }
    if (!K.has)
    {
        K.has = true;
        K.x = x;
        K.y = y;
        K.z = z;
        K.vx = 0;
        K.vy = 0;
        K.vz = 0;
        K.st = now;
        K.ts = ts;
        return true;
    }
    double dx = x - K.x, dy = y - K.y, dz = z - K.z;
    if (dx * dx + dy * dy + dz * dz < 0.25)
    {
        if (still)
        {
            K.vx = 0;
            K.vy = 0;
            K.vz = 0;
            K.st = now;
        }
        return false;
    }
    double dt = (K.ts && ts) ? (*ts - *K.ts) : 0;
    double vx2 = 0, vy2 = 0, vz2 = 0;
    if (dt > 0.004 && dt < 1)
    {
        vx2 = dx / dt;
        vy2 = dy / dt;
        vz2 = dz / dt;
    }
    double mx = C.f("nsvmax", 1500);
    if (vx2 * vx2 + vy2 * vy2 + vz2 * vz2 > mx * mx)
    {
        vx2 = 0;
        vy2 = 0;
        vz2 = 0;
    }
    K.x = x;
    K.y = y;
    K.z = z;
    K.vx = vx2;
    K.vy = vy2;
    K.vz = vz2;
    K.st = now;
    K.ts = ts;
    return true;
}

struct NsS
{
    double at = 0;
    int n = 0, dr = 0, sn = 0, en = 0, mk = 0, fail = 0, pup = 0, smp = 0, smp20 = 0, ip_n = 0;
    double es = 0, emax = 0, ms = 0, msmax = 0, t_sum = 0, jit_sum = 0, ffv_sum = 0;
};
inline NsS ns_s0(double now)
{
    NsS s;
    s.at = now;
    return s;
}

struct DriveOut
{
    bool ok = false;
    bool snap = false;
    double sx = 0, sy = 0, sz = 0;
    double vx = 0, vy = 0, vz = 0;
    bool rot = false;
    double yaw = 0;
};
inline DriveOut ns_drive(const Ctx &C, NB &B, NsS &S, Mover &K, std::optional<double> ax, double ay, double az,
                         std::optional<double> cur_yaw, double now)
{
    DriveOut o;
    if (!K.has)
        return o;
    if (!ax)
        return o;
    double prevAt = K.at.value_or(now - 0.1);
    bool wasStopped = K.stopped;
    double dtT = std::min(std::max(now - prevAt, 0.05), 0.3);
    K.at = now;
    K.stopped = false;
    double cap = C.f("nscap", 250) / 1000;
    double age = std::max(0.0, now - K.st);
    double ext = std::min(age, cap);
    double tx = K.x + K.vx * ext, ty = K.y + K.vy * ext, tz = K.z + K.vz * ext;
    std::optional<PathPt> ip;
    if (C.f("nsip", 0) == 1)
        ip = ns_path(C, B, K, now);
    if (ip)
    {
        tx = ip->x;
        ty = ip->y;
        tz = ip->z;
    }
    double ex = tx - *ax, ey = ty - ay, ez = tz - az;
    double e = std::sqrt(ex * ex + ey * ey + ez * ez);
    S.dr = S.dr + 1;
    S.es = S.es + e;
    S.en = S.en + 1;
    if (e > S.emax)
        S.emax = e;
    double snapAt = K.av && C.f("avsnap", 0) > 0 ? C.f("avsnap", 0) : C.f("nssnap", 300);
    if (e > snapAt)
    {
        o.snap = true;
        o.sx = tx;
        o.sy = ty;
        o.sz = tz;
        ex = 0;
        ey = 0;
        ez = 0;
        S.sn = S.sn + 1;
    }
    double f = std::max(0.0, std::min(1.0, (cap - age) / dtT));
    double k = std::min(C.f("nsgain", 7), 0.9 / dtT);
    double vx = K.vx * f + ex * k, vy = K.vy * f + ey * k, vz = K.vz * f + ez * k;
    if (ip)
    {
        vx = ip->vx + ex * ip->g / 0.1;
        vy = ip->vy + ey * ip->g / 0.1;
        vz = ip->vz + ez * ip->g / 0.1;
        double ffv = std::sqrt(ip->vx * ip->vx + ip->vy * ip->vy + ip->vz * ip->vz);
        B.ffv_sum += ffv;
        B.ff_n++;
        S.t_sum += K.T.value_or(0.05);
        S.jit_sum += K.jit;
        S.ffv_sum += ffv;
        S.ip_n++;
    }
    if (C.f("nsnoback", 0) == 1)
    {
        std::optional<double> ddx = ip ? std::optional<double>(ip->dx) : K.dx;
        std::optional<double> ddy = ip ? std::optional<double>(ip->dy) : K.dy;
        auto v = ns_noback(C, B, K, vx, vy, ddx, ddy, now, K.nbvx, K.nbvy);
        vx = v.first;
        vy = v.second;
        K.nbvx = vx;
        K.nbvy = vy;
    }
    double dz = C.f("nsdead", 3);
    if (K.vx * K.vx + K.vy * K.vy + K.vz * K.vz < 25 && ex * ex + ey * ey + ez * ez < dz * dz)
    {
        vx = 0;
        vy = 0;
        vz = 0;
    }
    double sp = std::sqrt(vx * vx + vy * vy + vz * vz), mx = C.f("nsvmax", 1500);
    if (sp > mx)
    {
        vx = vx * mx / sp;
        vy = vy * mx / sp;
        vz = vz * mx / sp;
    }
    double amax = K.av ? C.f("avacc", 0) : 0;
    if (amax > 0)
    {
        double rdt = std::min(std::max(now - prevAt, 0.001), 0.25);
        if (wasStopped || now - prevAt > 0.25 || o.snap)
        {
            K.svx = vx;
            K.svy = vy;
            K.svz = vz;
        }
        else
        {
            double dvx = vx - K.svx, dvy = vy - K.svy, dvz = vz - K.svz,
                   dm = std::sqrt(dvx * dvx + dvy * dvy + dvz * dvz), lim = amax * rdt;
            if (dm > lim)
            {
                dvx *= lim / dm;
                dvy *= lim / dm;
                dvz *= lim / dm;
            }
            K.svx += dvx;
            K.svy += dvy;
            K.svz += dvz;
            vx = K.svx;
            vy = K.svy;
            vz = K.svz;
        }
    }
    o.vx = vx;
    o.vy = vy;
    o.vz = vz;
    if (K.yaw && cur_yaw)
    {
        double d = ang_diff(*K.yaw, *cur_yaw);
        if (std::fabs(d) > 0.3)
        {
            o.rot = true;
            o.yaw = *cur_yaw + d * (1 - std::exp(-dtT * C.f("nsyawgain", 10)));
        }
    }
    o.ok = true;
    return o;
}

struct PupPos
{
    bool has = false;
    double x = 0, y = 0, z = 0;
};
struct PupStepIn
{
    double now = 0, recv = 0, rx = 0, ry = 0;
    std::optional<double> ryaw;
    double vx = 0, vy = 0;
    double tz = 0;
    double offx = 0, offy = 0;
    std::optional<double> pa_yaw;
};
struct PupStepOut
{
    double vx = 0, vy = 0, speed = 0, step = 0, dt = 0;
    bool jump = false;
    double jump_m = 0;
};
inline PupStepOut pup_step(const Ctx &C, PupPos &pos, std::optional<double> &yaw, std::optional<double> &lastT,
                           const PupStepIn &in)
{
    PupStepOut o;
    double now = in.now;
    double dt = std::min(std::max(now - lastT.value_or(now), 0.001), 0.25);
    lastT = now;
    o.dt = dt;
    double age = now - in.recv;
    double vx = in.vx, vy = in.vy;
    if (age > 0.6)
    {
        vx = 0;
        vy = 0;
    }
    else
    {
        const double vmax = C.f("nsvmax", 1500);
        const double v2 = vx * vx + vy * vy;
        if (vmax > 0 && v2 > vmax * vmax)
        {
            const double s = vmax / std::sqrt(v2);
            vx *= s;
            vy *= s;
        }
    }
    double ex = std::min(age, C.f("smooth", 0) == 1 ? 0.6 : 0.3) + C.f("avlead", 200) / 1000;
    double tx = in.rx + vx * ex + C.f("avoffx", 0) + in.offx, ty = in.ry + vy * ex + in.offy, tz = in.tz;
    if (!pos.has)
    {
        pos.has = true;
        pos.x = tx;
        pos.y = ty;
        pos.z = tz;
    }
    double dx = tx - pos.x, dy = ty - pos.y;
    double k = 1 - std::exp(-dt * C.f("avgain", 30));
    if (dx * dx + dy * dy > 2000.0 * 2000.0)
    {
        k = 1;
        o.jump = true;
        o.jump_m = std::sqrt(dx * dx + dy * dy) / 100;
    }
    double ox = pos.x, oy = pos.y;
    if (C.f("smooth", 0) == 1 && k < 1)
    {
        double nx = pos.x + vx * dt, ny = pos.y + vy * dt;
        double ex2 = tx - nx, ey2 = ty - ny;
        double ss = C.f("smoothsnap", 300);
        double kc = (ex2 * ex2 + ey2 * ey2 > ss * ss) ? 1 : (1 - std::exp(-dt * C.f("smoothgain", 4)));
        double nz = pos.z + (tz - pos.z) * (1 - std::exp(-dt * 10));
        pos.x = nx + ex2 * kc;
        pos.y = ny + ey2 * kc;
        pos.z = nz;
    }
    else
    {
        double nz = pos.z + (tz - pos.z) * k;
        pos.x = pos.x + dx * k;
        pos.y = pos.y + dy * k;
        pos.z = nz;
    }
    o.step = std::sqrt((pos.x - ox) * (pos.x - ox) + (pos.y - oy) * (pos.y - oy));
    double speed = std::sqrt(vx * vx + vy * vy);
    double want;
    if (in.pa_yaw)
        want = *in.pa_yaw;
    else if (speed > 100)
        want = datan2(vy, vx);
    else if (in.ryaw)
        want = *in.ryaw;
    else if (yaw)
        want = *yaw;
    else
        want = 0;
    double base = yaw ? *yaw : want;
    yaw = base + ang_diff(want, base) * (1 - std::exp(-dt * 10));
    o.vx = vx;
    o.vy = vy;
    o.speed = speed;
    return o;
}

struct FarPos
{
    bool has = false;
    double x = 0, y = 0, z = 0;
    std::optional<double> yaw, lastT;
};
struct FarOut
{
    double x = 0, y = 0, z = 0, yaw = 0, speed = 0;
};
inline FarOut far_step(const Ctx &C, FarPos &F, double now, double recv, double rx, double ry, double rz,
                       std::optional<double> ryaw, double vx, double vy)
{
    double dt = std::min(std::max(now - F.lastT.value_or(now), 0.001), 0.25);
    F.lastT = now;
    double age = now - recv;
    if (age > 0.6)
    {
        vx = 0;
        vy = 0;
    }
    double ex = std::min(age, 0.3) + C.f("avlead", 200) / 1000;
    double tx = rx + vx * ex, ty = ry + vy * ex, tz = rz - 90;
    if (!F.has || (tx - F.x) * (tx - F.x) + (ty - F.y) * (ty - F.y) > 2000.0 * 2000.0)
    {
        F.has = true;
        F.x = tx;
        F.y = ty;
        F.z = tz;
    }
    double k = 1 - std::exp(-dt * C.f("avgain", 30));
    F.x = F.x + (tx - F.x) * k;
    F.y = F.y + (ty - F.y) * k;
    F.z = F.z + (tz - F.z) * k;
    double speed = std::sqrt(vx * vx + vy * vy);
    double want;
    if (speed > 100)
        want = datan2(vy, vx);
    else if (ryaw)
        want = *ryaw;
    else if (F.yaw)
        want = *F.yaw;
    else
        want = 0;
    double base = F.yaw ? *F.yaw : want;
    F.yaw = base + ang_diff(want, base) * (1 - std::exp(-dt * 10));
    FarOut o;
    o.x = F.x;
    o.y = F.y;
    o.z = F.z;
    o.yaw = *F.yaw;
    o.speed = speed;
    return o;
}

// Far-body mesh choice. Meshes that are not visible on the source pawn (dummy heads, hidden armour
// parts) are dropped before the cap so they can never evict a visible one.
// The game's modular parts are named by slot prefix (SK_fac_* face, SK_glo_*/SK_han_* gloves, SK_hea_*
// headgear, SK_mas_* mask), so the asset leaf is matched on those prefixes as well as on plain words.
// Order: main body, head/face, hands, helmet/mask, everything else.
inline bool far_leaf_slot(const std::string &leaf, const char *slot)
{
    const std::string s(slot);
    return leaf.rfind(s, 0) == 0 || leaf.rfind("sk_" + s, 0) == 0;
}
inline int far_mesh_prio(bool main, const std::string &path)
{
    if (main)
        return 0;
    std::string low = det_lower(path);
    size_t sl = low.find_last_of('/');
    const std::string leaf = sl == std::string::npos ? low : low.substr(sl + 1);
    if (low.find("head") != std::string::npos || low.find("face") != std::string::npos ||
        low.find("hair") != std::string::npos || far_leaf_slot(leaf, "fac_"))
        return 1;
    if (far_leaf_slot(leaf, "glo_") || far_leaf_slot(leaf, "han_") || low.find("glove") != std::string::npos ||
        low.find("hand") != std::string::npos)
        return 2;
    if (low.find("helmet") != std::string::npos || low.find("mask") != std::string::npos ||
        low.find("hood") != std::string::npos || far_leaf_slot(leaf, "hea_") || far_leaf_slot(leaf, "mas_"))
        return 3;
    return 4;
}
constexpr size_t kFarMeshMax = 3;
template <class E> inline void far_trim(std::vector<E> &list)
{
    list.erase(std::remove_if(list.begin(), list.end(), [](const E &e) { return !e.vis; }), list.end());
    std::stable_sort(list.begin(), list.end(), [](const E &x, const E &y) {
        return far_mesh_prio(x.main, x.path) < far_mesh_prio(y.main, y.path);
    });
    if (list.size() > kFarMeshMax)
        list.resize(kFarMeshMax);
}

// A rejected far-body capture (nothing visible to copy) keeps the near puppet, hidden, and retries
// with a growing wait; after kFarCapMaxFails misses the near puppet is released as before.
constexpr int kFarCapMaxFails = 4;
inline double far_cap_backoff(int fails)
{
    return std::min(8.0, 0.5 * double(1 << std::min(std::max(fails, 0), 4)));
}
enum class FarCap
{
    capture,
    wait,
    giveup
};
inline FarCap far_cap_next(int fails, double now, double retryAt)
{
    if (fails >= kFarCapMaxFails)
        return FarCap::giveup;
    return now < retryAt ? FarCap::wait : FarCap::capture;
}

// Far-body footstep rate: the loop clip has a natural ground speed, so the rate follows the remote's.
inline double far_rate(const Ctx &C, const std::string &st, double speed)
{
    const auto nat = pup_nat(st);
    if (!nat || *nat <= 0.0 || speed < 30)
        return 1.0;
    return std::max(0.6, std::min(C.f("pamaxr", 2.5), speed / *nat));
}

// Far to near hand-off: the far body keeps moving until the respawned near puppet is in place.
enum class FarHand
{
    keep,
    done,
    abort
};
// While the near puppet's spawn is still pending the far body is the only body the remote has, so the
// wait runs to the spawn window (`pendS`) instead of the short hand-off bound (`maxS`).
inline FarHand far_handoff_step(bool actorValid, bool puppetReady, bool away, double now, double since, double maxS,
                                bool spawnPending = false, double pendS = 0)
{
    if (!actorValid || away)
        return FarHand::abort;
    if (puppetReady)
        return FarHand::done;
    const double lim = spawnPending ? std::max(maxS, pendS) : maxS;
    return now - since >= lim ? FarHand::abort : FarHand::keep;
}
// The duplicate guard hides a far body that lingers while the near body is in use. A far body that is
// handing over is the placeholder for a near puppet that is not placed yet: it stays.
inline bool dup_hides_farbody(bool farOn, bool handoff, bool actorValid)
{
    return actorValid && !farOn && !handoff;
}
// Puppet adoption range: around the local player, or, while a spawn is pending, around the point it
// was asked for (the player keeps moving, the spawned pawn does not).
constexpr double kAdoptAnchorR = 1500;
inline bool adopt_in_range(double qx, double qy, double lx, double ly, double r, bool anchored, double ax, double ay,
                           double anchorR)
{
    if ((qx - lx) * (qx - lx) + (qy - ly) * (qy - ly) <= r * r)
        return true;
    return anchored && (qx - ax) * (qx - ax) + (qy - ay) * (qy - ay) <= anchorR * anchorR;
}
struct XY
{
    double x = 0, y = 0, z = 0;
};
// Where the puppet is asked for: at the remote when it is within `range` of the local player,
// otherwise next to the local player.
inline XY spawn_point(double rx, double ry, double rz, double lx, double ly, double lz, double range)
{
    if ((rx - lx) * (rx - lx) + (ry - ly) * (ry - ly) > range * range)
        return XY{lx + 300, ly, lz};
    return XY{rx, ry, rz};
}
// Why puppet candidates were not adopted, for the spawn diagnostics.
struct FindRej
{
    int cand = 0, hp = 0, alive = 0, bad = 0, mesh = 0, dist = 0;
    std::string str() const
    {
        char b[96];
        std::snprintf(b, sizeof b, "cand=%d hp=%d alive=%d bad=%d mesh=%d dist=%d", cand, hp, alive, bad, mesh, dist);
        return b;
    }
};

struct SmStat
{
    bool init = false;
    double at = 0, max = 0;
    int st[6] = {0, 0, 0, 0, 0, 0};
    int iv[4] = {0, 0, 0, 0};
    std::optional<double> recv;
};
inline void sm_stat(const Ctx &C, SmStat &S, double recv, double now, double step)
{
    if (C.f("smoothlog", 0) != 1)
        return;
    if (!S.init)
    {
        S = SmStat{};
        S.init = true;
        S.at = now;
    }
    if (!S.recv || *S.recv != recv)
    {
        if (S.recv)
        {
            double ms = (recv - *S.recv) * 1000;
            int b = ms < 110 ? 0 : ms < 160 ? 1 : ms < 250 ? 2 : 3;
            S.iv[b]++;
        }
        S.recv = recv;
    }
    int b = step < 1 ? 0 : step < 5 ? 1 : step < 15 ? 2 : step < 30 ? 3 : step < 60 ? 4 : 5;
    S.st[b]++;
    if (step > S.max)
        S.max = step;
    if (now - S.at >= 10)
    {
        if (S.st[2] + S.st[3] + S.st[4] + S.st[5] > 0)
            C.say(fmt("body.smooth_stat10 mode=%s s0=%d s1=%d s5=%d s15=%d s30=%d s60=%d max_cm=%.0f iv0=%d iv110=%d "
                      "iv160=%d iv250=%d",
                      C.f("smooth", 0) == 1 ? "smooth" : "legacy", S.st[0], S.st[1], S.st[2], S.st[3], S.st[4], S.st[5],
                      S.max, S.iv[0], S.iv[1], S.iv[2], S.iv[3]));
        S.at = now;
        for (int &x : S.st)
            x = 0;
        for (int &x : S.iv)
            x = 0;
        S.max = 0;
    }
}

struct PfxH
{
    bool init = false;
    std::string path;
    bool has_path = false;
    std::optional<int64_t> uid;
    std::vector<double> t;
    bool cap = false;
};
enum class Pfx
{
    keep,
    recycle
};
inline Pfx pfx_tick(const Ctx &C, PfxH &H, std::vector<double> &R, const std::optional<std::string> &path,
                    std::optional<int64_t> uid, double f, double ax, double ay, double az, double speed, double now)
{
    if (f <= C.f("pupfixcm", 150))
        return Pfx::keep;
    bool same = H.init && H.has_path == path.has_value() && (!path || H.path == *path) && H.uid == uid;
    if (!same)
    {
        H = PfxH{};
        H.init = true;
        H.has_path = path.has_value();
        H.path = path.value_or("");
        H.uid = uid;
    }
    std::vector<double> t;
    for (double x : H.t)
        if (now - x < 10)
            t.push_back(x);
    t.push_back(now);
    H.t = t;
    if ((double)t.size() < C.f("pupfixn", 3))
        return Pfx::keep;
    std::vector<double> k;
    for (double x : R)
        if (now - x < 600)
            k.push_back(x);
    R = k;
    if ((double)k.size() >= C.f("pupfixmax", 3))
    {
        if (!H.cap)
        {
            H.cap = true;
            C.say(fmt("body.pupfix act=keep why=cap dist_cm=%.0f swaps=%d win_s=600", f, (int)k.size()));
        }
        return Pfx::keep;
    }
    R.push_back(now);
    C.say(fmt("body.pupfix act=recycle dist_cm=%.0f hits=%d anchor=%.0f,%.0f,%.0f speed=%.0f swaps=%d max=%d win_s=600",
              f, (int)t.size(), ax, ay, az, speed, (int)R.size(), (int)C.f("pupfixmax", 3)));
    return Pfx::recycle;
}

struct Shot
{
    double at = 0, ox = 0, oy = 0, oz = 0, dx = 0, dy = 0, dz = 0;
};
struct Quiet
{
    double x = 0, y = 0, r = 0, until = 0;
};
struct HitIn
{
    double ref = 0, hp = 0, now = 0;
    double px = 0, py = 0, pz = 0;
    std::optional<double> jump_until;
    std::optional<Quiet> quiet;
    std::optional<Shot> shot;
};
inline std::optional<std::string> hit_why(const Ctx &C, const HitIn &in, double amount, std::optional<double> &realAt)
{
    double now = in.now;
    if ((in.ref - in.hp) >= kTgtHp * 0.9)
        return std::string("full_hit_script");
    if (now < in.jump_until.value_or(0))
        return std::string("jump");
    if (in.quiet && now < in.quiet->until &&
        (in.px - in.quiet->x) * (in.px - in.quiet->x) + (in.py - in.quiet->y) * (in.py - in.quiet->y) <
            in.quiet->r * in.quiet->r)
        return std::string("mirror_anom");
    std::optional<std::string> why;
    if (in.shot && now - in.shot->at < 0.6)
    {
        const Shot &L = *in.shot;
        double t = (in.px - L.ox) * L.dx + (in.py - L.oy) * L.dy + (in.pz - L.oz) * L.dz;
        if (t > 0)
        {
            double hx = L.ox + L.dx * t, hy = L.oy + L.dy * t, hz = L.oz + L.dz * t;
            if (std::sqrt((hx - in.px) * (hx - in.px) + (hy - in.py) * (hy - in.py)) < 120 &&
                std::fabs(hz - in.pz) < 140)
                why = std::string("local_shot");
        }
    }
    double dmin = C.f("dmgmin", 1);
    if (!why && dmin > 0)
    {
        if (amount >= dmin)
            realAt = now;
        else if (now - realAt.value_or(-10) > 2)
            why = "tick_lt_" + C.s("dmgmin");
    }
    return why;
}

struct WPart
{
    bool ok = false;
    std::string pth, mats, pname, psock;
};
inline bool w1_split(const std::string &x1, std::string &part, std::string &statics)
{
    if (x1.compare(0, 3, "W1~") != 0)
        return false;
    size_t k = x1.find('~', 3);
    if (k == std::string::npos)
        return false;
    part = x1.substr(3, k - 3);
    statics = x1.substr(k + 1);
    return true;
}
inline std::optional<std::string> pa_equip_swap(const Ctx &C, const std::string &oldW, const std::string &newW)
{
    std::string op, os, np, ns;
    if (w1_split(oldW, op, os) && w1_split(newW, np, ns) && op == np)
        return std::nullopt;
    return pa_equip(C, pa_famc(C, oldW), pa_famc(C, newW));
}
inline WPart w_part(const std::string &part)
{
    WPart w;
    size_t a = part.find('@');
    if (a == std::string::npos)
        return w;
    size_t b = part.find('@', a + 1);
    if (b == std::string::npos)
        return w;
    w.pth = part.substr(0, a);
    w.mats = part.substr(a + 1, b - a - 1);
    std::string rest = part.substr(b + 1);
    size_t c = rest.find('@');
    if (c == std::string::npos)
    {
        w.pname = rest;
        w.psock = "";
    }
    else
    {
        w.pname = rest.substr(0, c);
        w.psock = rest.substr(c + 1);
    }
    w.ok = true;
    return w;
}
inline bool w_rl_hand(const Ctx &C, const std::optional<std::string> &acSt, bool isAc, const std::string &fam)
{
    double m = C.f("pwrlhand", 1);
    if (fam != "pt" || m < 1)
        return false;
    return m >= 2 || (isAc && acSt && *acSt == "acrl");
}
inline std::string pa_rl_base(const Ctx &C, const std::string &base, bool addLive)
{
    if (!addLive || C.f("pawrlcb", 1) != 1)
        return base;
    if (base == "idle")
        return "aidle";
    if (base == "walk")
        return "awalk";
    return base;
}
inline bool w_rl_ar(const Ctx &C, const std::string &fam, bool clipLive)
{
    return clipLive && !fam.empty() && fam != "pt" && C.f("pwrlar", 1) == 1;
}
inline bool w_rl_rifle_ms(const Ctx &C, const std::string &fam)
{
    return !fam.empty() && fam != "pt" && C.f("pwrlms", 0) == 1;
}
inline bool w_rl_stock(const Ctx &C, bool clipLive, const std::string &fam)
{
    int m = (int)C.f("pwrlstk", 1);
    return clipLive && (m >= 2 || (m == 1 && fam == "pt") || w_rl_rifle_ms(C, fam));
}
inline const char *w_cls(const Ctx &C)
{
    return C.f("pwskel", 1) == 1 ? "/Script/Engine.SkeletalMeshComponent" : "/Script/Engine.PoseableMeshComponent";
}
inline bool ac_layer(const Ctx &C, int addType)
{
    return C.f("paadd", 1) == 1 && addType > 0;
}
inline const WrlEnt kWrl[] = {
#define X(a, b, c, d, e, f) {a, b, c, d, e, f},
#include "s2m_wrl_tab.inc"
#undef X
};
inline const WrlEnt *wrl_ent(const std::string &skel)
{
    if (skel.empty())
        return nullptr;
    const auto &dyn = anim_ov().wrl;
    for (auto it = dyn.rbegin(); it != dyn.rend(); ++it)
        if (skel == it->skel)
            return &it->view;
    for (const auto &e : kWrl)
        if (skel == e.skel)
            return &e;
    return nullptr;
}
inline const WrlEnt *wrl_pick(const Ctx &C, const std::string &id, const std::string &skel)
{
    if (id != "rl" || C.f("pawrl", 1) != 1)
        return nullptr;
    return wrl_ent(skel);
}
inline const char *wrl_chr(const Ctx &C, const WrlEnt *e)
{
    if (!e || e->add <= 0 || C.f("pawrlchr", 1) != 1)
        return nullptr;
    return e->chr;
}
inline const char *wrl_ms(const Ctx &C, const WrlEnt *e, const std::string &fam)
{
    if (!e || !w_rl_rifle_ms(C, fam))
        return nullptr;
    return e->chr;
}
inline const char *wrl_body(const Ctx &C, const WrlEnt *e, const std::string &fam)
{
    if (!e || e->add > 0 || fam != "pt" || C.f("pwrlpchr", 1) != 1)
        return nullptr;
    return e->chr;
}
inline const WshEnt kWsh[] = {
#define X(a, b, c, d, e, f, g, h) {a, b, c, d, e, f, g, h},
#include "s2m_wsh_tab.inc"
#undef X
};
inline const WshEnt *wsh_ent(const std::string &skel)
{
    if (skel.empty())
        return nullptr;
    const auto &dyn = anim_ov().wsh;
    for (auto it = dyn.rbegin(); it != dyn.rend(); ++it)
        if (skel == it->skel)
            return &it->view;
    for (const auto &e : kWsh)
        if (skel == e.skel)
            return &e;
    return nullptr;
}
inline const char *w_pose_clip(const std::string &skel)
{
    if (const WrlEnt *r = wrl_ent(skel))
        return (r->wpn && *r->wpn) ? r->wpn : nullptr;
    if (const WshEnt *s = wsh_ent(skel))
        return (s->wpn && *s->wpn) ? s->wpn : nullptr;
    return nullptr;
}
inline const WshEnt *wsh_pick(const Ctx &C, const std::string &skel, const std::string &fam)
{
    if (C.f("pashoot", 1) != 1 || (fam != "pt" && fam != "ar"))
        return nullptr;
    if (const WshEnt *e = wsh_ent(skel))
        return e;
    if (C.f("pashootfb", 1) != 1)
        return nullptr;
    return wsh_ent(fam == "pt" ? "SK_pm_Skeleton" : "SK_AK74_Skeleton");
}
inline const char *wsh_gun(const Ctx &C, const WshEnt *e, const std::string &skel)
{
    if (!e || C.f("pashgun", 1) != 1 || !e->wpn || !*e->wpn || e != wsh_ent(skel))
        return nullptr;
    return e->wpn;
}
inline double wsh_blend(const Ctx &C, const char *flag, double stock)
{
    double v = C.f(flag, -1);
    return v >= 0 ? v : stock;
}
inline bool wsh_new(int &seen, int n)
{
    if (seen < 0 || n < seen)
    {
        seen = n;
        return false;
    }
    if (n == seen)
        return false;
    seen = n;
    return true;
}
inline bool wsh_go(double now, double wrlUntil, bool acLive, bool lad)
{
    return !lad && !acLive && now >= wrlUntil;
}
inline bool w_rl_cancel(const Ctx &C, const std::string &fam, bool hand)
{
    return hand && fam == "pt" && C.f("pwrlcan", 1) == 1;
}
inline bool w_same_part(const std::string &oldW, const std::string &newW)
{
    if (oldW.compare(0, 3, "W1~") != 0 || newW.compare(0, 3, "W1~") != 0)
        return false;
    size_t a = oldW.find('~', 3), b = newW.find('~', 3);
    if (a == std::string::npos || b == std::string::npos || a == 3)
        return false;
    return oldW.compare(3, a - 3, newW, 3, b - 3) == 0;
}
inline bool wrl_hold(const Ctx &C, const std::string &oldW, const std::string &newW, bool clipLive)
{
    return clipLive && C.f("pawrlhold", 1) == 1 && w_same_part(oldW, newW);
}
inline bool w_det_hand(const Ctx &C, bool det, const std::string &fam)
{
    return det && fam == "pt" && C.f("padetg", 1) == 1 && C.f("pwrlhand", 1) >= 1;
}
inline bool w_bolt(const Ctx &C, const std::string &pth)
{
    return C.f("pabolt", 1) == 1 && det_lower(pth).find("/weapons/bolt/") != std::string::npos;
}
inline bool w_knife(const Ctx &C, const std::string &pth)
{
    return C.f("paknife", 1) == 1 && C.f("pwhand", 1) == 1 &&
           det_lower(pth).find("/weapons/knifes/") != std::string::npos;
}
inline double ac_dur(const Ctx &C, const std::string &id, bool knife, double d)
{
    const auto &cd = anim_ov().customDur;
    auto it = cd.find(id);
    if (it != cd.end() && it->second > 0.0)
        return it->second;
    double k = C.f("paknml", 1.5);
    return (id == "ml" && knife && k > 0) ? std::min(d, k) : d;
}
inline std::string w_sock(const Ctx &C, const std::string &pth, const std::string &psock)
{
    std::string p = pth;
    for (char &ch : p)
        ch = (char)std::tolower((unsigned char)ch);
    if (w_knife(C, pth))
        return "jnt_r_hand";
    if (C.f("pwhand", 1) == 1 && p.find("/weapons/knifes/") != std::string::npos)
        return "jnt_r_weapon";
    if (w_bolt(C, pth))
        return C.f("pabarm", 1) == 1 ? "jnt_r_hand" : "jnt_r_weapon";
    return psock.empty() ? std::string("GripPointTPP") : psock;
}
struct WStatic
{
    bool ok = false;
    std::string nm, par, sock, path;
    std::vector<std::optional<double>> v;
};
inline WStatic w_static(const std::string &ent)
{
    WStatic s;
    size_t p[4];
    size_t from = 0;
    for (int i = 0; i < 4; i++)
    {
        p[i] = ent.find('>', from);
        if (p[i] == std::string::npos)
            return s;
        from = p[i] + 1;
    }
    s.nm = ent.substr(0, p[0]);
    s.par = ent.substr(p[0] + 1, p[1] - p[0] - 1);
    s.sock = ent.substr(p[1] + 1, p[2] - p[1] - 1);
    s.path = ent.substr(p[2] + 1, p[3] - p[2] - 1);
    std::string tr = ent.substr(p[3] + 1);
    size_t i = 0;
    while (i < tr.size())
    {
        if (tr[i] == ',')
        {
            i++;
            continue;
        }
        size_t j = tr.find(',', i);
        if (j == std::string::npos)
            j = tr.size();
        s.v.push_back(tonum(tr.substr(i, j - i)));
        i = j;
    }
    s.ok = true;
    return s;
}
inline std::vector<std::string> split_nonempty(const std::string &s, char sep)
{
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size())
    {
        if (s[i] == sep)
        {
            i++;
            continue;
        }
        size_t j = s.find(sep, i);
        if (j == std::string::npos)
            j = s.size();
        out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

inline int offt_want(double k)
{
    return (int)std::ceil(k * 4 / 3);
}

inline std::optional<std::string> remote_life(const std::optional<std::string> &part)
{
    if (!part)
        return std::nullopt;
    const std::string &s = *part;
    if (s.size() < 2 || !std::isalpha((unsigned char)s[0]) || s[1] != ',')
        return std::nullopt;
    auto numrun = [&](size_t i) {
        size_t j = i;
        while (j < s.size() && (s[j] == '-' || s[j] == '.' || (s[j] >= '0' && s[j] <= '9')))
            j++;
        return j;
    };
    size_t j = numrun(2);
    if (j == 2 || j >= s.size() || s[j] != ',')
        return std::nullopt;
    size_t k = numrun(j + 1);
    if (k == j + 1)
        return std::nullopt;
    return s.substr(0, 1);
}

inline bool remote_sleeping(const std::optional<std::string> &sl)
{
    if (!sl || sl->empty())
        return false;
    std::string_view sv = *sl;
    if (sv.size() >= 4 && sv.substr(0, 4) == "#SL:")
        sv.remove_prefix(4);
    int idx = 0;
    size_t pos = 0;
    std::string_view f1, f6;
    while (pos <= sv.size())
    {
        size_t comma = sv.find(',', pos);
        std::string_view tok = comma == std::string_view::npos ? sv.substr(pos) : sv.substr(pos, comma - pos);
        if (idx == 1)
            f1 = tok;
        else if (idx == 6)
            f6 = tok;
        if (comma == std::string_view::npos)
            break;
        pos = comma + 1;
        idx++;
    }
    return idx >= 6 && (f1 == "S" || f6 == "Y");
}

struct Hold
{
    bool held = false;
    bool logged = false;
    std::optional<double> at;
    int last_q = -1;
    std::optional<double> same_at;
};
inline void hold_arm(Hold &h, bool on, double now)
{
    h.held = on;
    h.logged = false;
    h.last_q = -1;
    h.same_at.reset();
    if (on)
        h.at = now;
    else
        h.at.reset();
}
inline std::string hold_step(Hold &h, bool on, bool stable, int q, double now, double maxs, double stall = 0)
{
    if (h.held && !on)
        h.held = false;
    if (!h.held || !stable)
    {
        h.same_at.reset();
        return std::string();
    }
    double w = now - h.at.value_or(now);
    if (q <= 0)
    {
        h.held = false;
        return fmt("body.qhold act=release why=empty nodes=%d wait_s=%.1f", q, w);
    }
    if (w > maxs)
    {
        h.held = false;
        return fmt("body.qhold act=release why=qholdmax nodes=%d wait_s=%.0f", q, w);
    }
    if (stall > 0 && q <= 5)
    {
        h.last_q = q;
        if (!h.same_at)
            h.same_at = now;
        else if (now - *h.same_at >= stall)
        {
            double st = now - *h.same_at;
            h.held = false;
            return fmt("body.qhold act=release why=qholdstall nodes=%d stall_s=%.0f wait_s=%.0f", q, st, w);
        }
    }
    else
    {
        h.last_q = q;
        h.same_at.reset();
    }
    if (!h.logged)
    {
        h.logged = true;
        return fmt("body.qhold act=hold nodes=%d", q);
    }
    return std::string();
}
inline const char *view_why(bool multi, int v, int views, bool snapOk, bool left, bool bye)
{
    if (!multi)
        return "no_hub";
    if (v >= views)
        return "view_closed";
    if (!snapOk)
        return "no_snap";
    if (left)
        return bye ? "bye" : "left";
    return nullptr;
}

// Latched downed but the pawn stands (state 0) or wake-up is running (3): true once that lasted > secs.
inline bool wd_stuck(double &since, int st, double now, double secs = 1.0)
{
    if (st != 0 && st != 3)
    {
        since = 0;
        return false;
    }
    if (since <= 0)
    {
        since = now;
        return false;
    }
    if (now - since <= secs)
        return false;
    since = 0;
    return true;
}

struct WdWatch
{
    double at = -1;
    int n = 0;
    bool woke = false;
};
inline void wd_arm(WdWatch &w, double now)
{
    w.at = now;
    w.n = 0;
    w.woke = false;
}
inline std::string wd_watch(WdWatch &w, int st, double hp, double now, double wakeHp)
{
    if (w.at < 0 || w.woke)
        return std::string();
    double t = now - w.at;
    if (st == 0 || st == 3)
    {
        w.woke = true;
        return fmt("body.puppet_woke dt_s=%.1f state=%d hp=%.0f%s", t, st, hp, hp >= wakeHp ? " why=regen_hp" : "");
    }
    static const double marks[] = {2, 10, 25};
    if (w.n < 3 && t >= marks[w.n])
    {
        w.n++;
        return fmt("body.puppet_down down_s=%.0f state=%d hp=%.0f", marks[w.n - 1], st, hp);
    }
    return std::string();
}

inline bool pend_hit(bool needNew, bool inBefore, double mh, double lo, double hi, double dx, double dy, double r)
{
    if (needNew && inBefore)
        return false;
    if (mh < lo || mh > hi)
        return false;
    return dx * dx + dy * dy < r * r;
}

inline bool spawn_turn(int me, const bool *spawning, int n)
{
    for (int v = 0; v < n; ++v)
        if (v != me && spawning[v])
            return false;
    return true;
}

inline void ns_jump_reset(Mover &K)
{
    K.h.clear();
    K.jit_ring.clear();
    K.jit = 0.0;
    K.T.reset();
    K.dx.reset();
    K.dy.reset();
    K.nbvx.reset();
    K.nbvy.reset();
    K.svx = 0;
    K.svy = 0;
    K.svz = 0;
}

inline double next_spawn_poll(double askedAt, double now)
{
    static constexpr double kSteps[] = {0.3, 0.6, 1.0, 1.5};
    for (double s : kSteps)
    {
        if (askedAt + s > now + 1e-3)
            return askedAt + s;
    }
    return now + 1.0;
}

struct JgGate
{
    std::optional<double> at;
    std::optional<int> ses;
    bool capped = false;
};
inline bool jg_hold(JgGate &g, bool tagOn, int ses, double now, double cap_s = 15.0, bool *justCapped = nullptr)
{
    if (justCapped)
        *justCapped = false;
    if (!g.ses || *g.ses != ses)
    {
        g.ses = ses;
        g.at.reset();
        g.capped = false;
    }
    if (!tagOn)
    {
        g.at.reset();
        g.capped = false;
        return false;
    }
    if (!g.at)
        g.at = now;
    if (g.capped || now - *g.at >= cap_s)
    {
        if (!g.capped)
        {
            g.capped = true;
            if (justCapped)
                *justCapped = true;
        }
        return false;
    }
    return true;
}

inline double clamp_pupfar(double v)
{
    if (!std::isfinite(v))
        return 11500.0;
    return std::max(1500.0, std::min(v, 11500.0));
}

enum class NullMeshAct
{
    ok,
    redress,
    recycle
};
inline NullMeshAct null_mesh_step(std::optional<double> &nullAt, bool hasAsset, double now, double grace = 2.0)
{
    if (hasAsset)
    {
        nullAt.reset();
        return NullMeshAct::ok;
    }
    if (!nullAt)
    {
        nullAt = now;
        return NullMeshAct::redress;
    }
    if (now - *nullAt >= grace)
        return NullMeshAct::recycle;
    return NullMeshAct::ok;
}

// Puppet body-part audit. The armor redress swaps the generator picks (body, face/mask, gloves, ...)
// on the puppet, and the native rebuild can leave a pick without a visible skeletal component (the
// head or the arms vanish while the hit proxy keeps working). `picks` is the generator pick list
// ("Ful_x/Fac_y/Glo_z"). The shortage test is count-based because asset leaf names are not a stable
// function of the pick name; leaf names are only used to choose which hidden part to show again.
inline std::vector<std::string> parts_picks(const std::string &picks)
{
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= picks.size())
    {
        size_t j = picks.find('/', i);
        if (j == std::string::npos)
            j = picks.size();
        std::string t = det_lower(picks.substr(i, j - i));
        if (!t.empty() && t != "-" && t != "empty")
            out.push_back(std::move(t));
        i = j + 1;
    }
    return out;
}
struct PartSt
{
    std::string leaf; // lower-case asset leaf, empty without an asset
    bool asset = false;
    bool shown = true; // visible, not hidden in game, not owner-no-see
};
struct PartPlan
{
    int picks = 0;
    int shown = 0;  // parts with an asset that render
    int hidden = 0; // parts with an asset that do not render
    int bare = 0;   // parts without an asset
    int lack = 0;   // picks that no rendering part can stand for, after the reshow list is applied
    std::vector<size_t> reshow;
};
inline bool part_matches_pick(const std::string &leaf, const std::vector<std::string> &picks)
{
    if (leaf.empty())
        return false;
    for (const std::string &p : picks)
        if (leaf.find(p) != std::string::npos)
            return true;
    return false;
}
inline PartPlan parts_plan(const std::vector<std::string> &picks, const std::vector<PartSt> &parts)
{
    PartPlan o;
    o.picks = (int)picks.size();
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const PartSt &p = parts[i];
        if (!p.asset)
            o.bare++;
        else if (p.shown)
            o.shown++;
        else
        {
            o.hidden++;
            if (part_matches_pick(p.leaf, picks))
                o.reshow.push_back(i);
        }
    }
    o.lack = std::max(0, o.picks - o.shown - (int)o.reshow.size());
    return o;
}
// Audit schedule: a burst of checks after the puppet is adopted or re-dressed (the native rebuild
// can finish a frame or more later), then a slow tick that only restores visibility. A shortage has
// to be seen on two checks in a row before the puppet is re-dressed, and re-dressing is bounded.
constexpr int kPartBurst = 4;
constexpr double kPartBurstAt[kPartBurst] = {1.0, 2.0, 4.0, 8.0};
constexpr double kPartIdleS = 5.0;
constexpr int kPartRedressMax = 2;
struct PartWatch
{
    double from = -1;
    double nextAt = 0;
    int chk = 0;
    int shortRuns = 0;
    int redress = 0;
    bool gaveUp = false;
};
enum class PartAct
{
    ok,
    reshow,
    redress,
    giveup
};
inline const char *part_act_name(PartAct a)
{
    switch (a)
    {
    case PartAct::reshow:
        return "reshow";
    case PartAct::redress:
        return "redress";
    case PartAct::giveup:
        return "giveup";
    default:
        return "ok";
    }
}
// `fresh`: a new body (clears the redress budget); otherwise only the check burst restarts.
inline void parts_arm(PartWatch &w, double now, bool fresh)
{
    if (fresh)
    {
        w.redress = 0;
        w.gaveUp = false;
    }
    w.from = now;
    w.chk = 0;
    w.shortRuns = 0;
    w.nextAt = now + kPartBurstAt[0];
}
inline bool parts_due(const PartWatch &w, double now)
{
    return w.from >= 0 && now >= w.nextAt;
}
inline PartAct parts_step(PartWatch &w, double now, const PartPlan &p)
{
    const bool burst = w.chk < kPartBurst;
    w.chk++;
    w.nextAt = w.chk < kPartBurst ? w.from + kPartBurstAt[w.chk] : now + kPartIdleS;
    if (!p.reshow.empty())
    {
        w.shortRuns = 0;
        return PartAct::reshow;
    }
    if (p.lack <= 0)
    {
        w.shortRuns = 0;
        w.redress = 0;
        w.gaveUp = false;
        return PartAct::ok;
    }
    if (++w.shortRuns < 2)
        return PartAct::ok;
    if (!burst || w.redress >= kPartRedressMax)
    {
        if (w.gaveUp)
            return PartAct::ok;
        w.gaveUp = true;
        return PartAct::giveup;
    }
    w.shortRuns = 0;
    w.redress++;
    return PartAct::redress;
}

// Dress list. The EQ tag carries the worn items ("6=Suit,5=Helmet") and, when the sender can read
// its own body, one more token "P=Ful_x/Fac_y/..." with the generator picks that body holds right
// now. The receiver dresses the sender's puppet from that list as it is, so any suit works,
// including suits the item-to-generator table has never seen. Older peers skip the token (it has
// no numeric slot), and a sender or receiver without a list keeps the table-driven dressing.
constexpr size_t kEqPicksMax = 48;
constexpr size_t kEqPicksChars = 320;
inline bool eq_pick_ok(const std::string &s)
{
    if (s.empty() || s.size() > 95)
        return false;
    for (char c : s)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
              c == '.'))
            return false;
    return true;
}
inline bool eq_pick_has_prefix(const std::string &t, const char *lowerPrefix)
{
    const std::string l = det_lower(t);
    return l.rfind(lowerPrefix, 0) == 0;
}
// "a/b/-/Empty" -> "a/b". A malformed token, too many picks or too long a list rejects the whole list.
// A list is only good for dressing a puppet when it holds NPC-style parts: a player body generator has
// one body pick and no face or head, so `Player_*` picks are dropped and a list without a `Fac_` or
// `Hea_` pick is no list at all (the receiver then dresses from its own table).
inline std::string eq_picks_clean(const std::string &raw)
{
    std::string out;
    size_t n = 0, i = 0;
    bool head = false;
    while (i <= raw.size())
    {
        size_t j = raw.find('/', i);
        if (j == std::string::npos)
            j = raw.size();
        const std::string t = raw.substr(i, j - i);
        i = j + 1;
        if (t.empty() || t == "-" || det_lower(t) == "empty")
            continue;
        if (!eq_pick_ok(t) || ++n > kEqPicksMax)
            return {};
        if (eq_pick_has_prefix(t, "player_"))
            continue;
        head = head || eq_pick_has_prefix(t, "fac_") || eq_pick_has_prefix(t, "hea_");
        if (!out.empty())
            out += '/';
        out += t;
    }
    return head && out.size() <= kEqPicksChars ? out : std::string();
}
struct EqSplit
{
    std::string worn;  // the worn-items string an older peer understands
    std::string picks; // generator picks, '/'-joined; empty when the sender sent none
};
inline EqSplit eq_split(const std::string &eqs)
{
    EqSplit o;
    size_t i = 0;
    while (i <= eqs.size())
    {
        size_t j = eqs.find(',', i);
        if (j == std::string::npos)
            j = eqs.size();
        const std::string t = eqs.substr(i, j - i);
        i = j + 1;
        if (t.rfind("P=", 0) == 0)
        {
            if (o.picks.empty())
                o.picks = eq_picks_clean(t.substr(2));
        }
        else if (!t.empty())
        {
            if (!o.worn.empty())
                o.worn += ',';
            o.worn += t;
        }
    }
    return o;
}
inline std::string eq_join(const std::string &worn, const std::string &picks)
{
    return picks.empty() ? worn : worn + ",P=" + picks;
}
// What the receiver dresses the puppet with. With a list the suit generator only seeds the rebuild
// (the default one when the item is unknown), the helmet mesh rule is not used and the picks are
// applied as sent. `key` changes exactly when the dressing must be redone: the order of the picks
// does not count.
struct Dress
{
    s2m_armor::ResolvedArmor armor;
    std::string picks;
    std::string key() const
    {
        if (picks.empty())
            return armor.key();
        std::vector<std::string> v;
        size_t i = 0;
        while (i <= picks.size())
        {
            size_t j = picks.find('/', i);
            if (j == std::string::npos)
                j = picks.size();
            v.push_back(picks.substr(i, j - i));
            i = j + 1;
        }
        std::sort(v.begin(), v.end());
        std::string k = armor.key() + "|L:";
        for (const std::string &t : v)
            k += t + "/";
        return k;
    }
};
inline Dress armor_dress(const std::string &eqs, const std::unordered_map<std::string, std::string> &gmap, bool useList)
{
    const EqSplit sp = eq_split(eqs);
    Dress d;
    d.armor = s2m_armor::resolve_worn(sp.worn, gmap);
    if (useList && !sp.picks.empty())
    {
        d.picks = sp.picks;
        if (!d.armor.mapped || d.armor.suitGen.empty())
            d.armor.suitGen = s2m_armor::kDefaultSuitGen;
        d.armor.helmetMesh.clear();
        d.armor.mapped = true;
    }
    return d;
}
// Sender side: the picks are read on every EQ poll, but a list is published only once the same
// non-empty reading came twice in a row. A change of the worn items holds the previous publication
// until the new body is readable or the wait runs out (a body that cannot be read publishes no
// list). After that a different stable reading replaces the list; an empty reading never does.
constexpr int kEqPicksWait = 4;
// The token is not on every tick: it is on the wire for `kEqPicksOpenS` after the list changes and
// again every `kEqPicksEveryS`, so a peer that joins or reloads still gets it. The receiver keeps
// the last list while the worn items stay the same (EqLatch).
constexpr double kEqPicksOpenS = 4.0;
constexpr double kEqPicksEveryS = 30.0;
struct EqPicks
{
    std::string worn, cand, stable, sent;
    int seen = 0, waited = 0;
    bool ready = false;
    double openAt = -1e9;
};
// True while the stable list is to be on the wire.
inline bool eq_picks_window(EqPicks &s, double now)
{
    if (s.stable.empty())
    {
        s.sent.clear();
        return false;
    }
    if (s.sent != s.stable || now - s.openAt >= kEqPicksEveryS)
    {
        s.sent = s.stable;
        s.openAt = now;
    }
    return now - s.openAt < kEqPicksOpenS;
}
// Receiver side: the list latched from the last EQ value that carried one. It applies again to a value
// without the token as long as the worn items are the same. Returns the value to dress from.
struct EqLatch
{
    std::string worn, picks;
};
inline std::string eq_latch(EqLatch &l, const std::string &eqs)
{
    EqSplit sp = eq_split(eqs);
    if (!sp.picks.empty())
    {
        l.worn = sp.worn;
        l.picks = sp.picks;
    }
    else if (!l.picks.empty() && l.worn == sp.worn)
        sp.picks = l.picks;
    else
        l = EqLatch{};
    return eq_join(sp.worn, sp.picks);
}
inline void eq_picks_step(EqPicks &s, const std::string &worn, const std::string &sample)
{
    if (worn != s.worn)
    {
        s = EqPicks{};
        s.worn = worn;
    }
    ++s.waited;
    if (sample.empty())
    {
        s.cand.clear();
        s.seen = 0;
    }
    else if (sample == s.cand)
        ++s.seen;
    else
    {
        s.cand = sample;
        s.seen = 1;
    }
    if (s.seen >= 2)
    {
        s.stable = s.cand;
        s.ready = true;
    }
    else if (!s.ready && s.waited >= kEqPicksWait)
        s.ready = true;
}

// A body keeps its last `uid` after its pawn is gone (body_remove / view_gone only clear the pawn),
// and the engine recycles UIDs, so a consumer that acts on that value can address a stranger.
// Only a body whose pawn is still valid has a live uid.
inline std::optional<int64_t> live_uid(const std::optional<int64_t> &uid, bool pawnValid)
{
    return pawnValid ? uid : std::nullopt;
}

struct KeepBody
{
    bool pawnValid = false;
    std::optional<int64_t> uid;
};

// UIDs the corpse/centre cache must keep pinned: every live body's positive uid, capped at `cap`.
inline size_t keep_uid_collect(const KeepBody *bodies, size_t n, uint32_t *out, size_t cap)
{
    size_t k = 0;
    for (size_t i = 0; i < n && k < cap; ++i)
    {
        const std::optional<int64_t> u = live_uid(bodies[i].uid, bodies[i].pawnValid);
        if (u && *u > 0)
            out[k++] = static_cast<uint32_t>(*u);
    }
    return k;
}

// Registered own-body checks (pop's vend check, ...) may call back into is_own_body, either through a
// different module's check (legitimate: pop's vend build asks is_own_body_except(r, {pop, x0}) so the
// loot-body check still runs) or around a cycle. `active` is a bitmask of the modules whose check is
// on the call stack right now: a module already in it is skipped (a real cycle, reported through
// `reentered`) while every other module still runs. The structural checks are plain reads and always
// run. `entries` holds {module, check} pairs, `skip` the modules the caller excludes.
template <class Structural, class Entries, class Skip, class Arg>
inline bool own_body_run(uint32_t &active, bool &reentered, Structural &&structural, const Entries &entries,
                         const Skip &skip, const Arg &r)
{
    reentered = false;
    if (structural())
        return true;
    for (const auto &e : entries)
    {
        if (!e.second || std::find(skip.begin(), skip.end(), e.first) != skip.end())
            continue;
        const uint32_t bit = 1u << static_cast<unsigned>(e.first);
        if (active & bit)
        {
            reentered = true;
            continue;
        }
        active |= bit;
        struct Leave
        {
            uint32_t &a;
            uint32_t b;
            ~Leave()
            {
                a &= ~b;
            }
        } leave{active, bit};
        if (e.second(r))
            return true;
    }
    return false;
}
} // namespace m01::lg
