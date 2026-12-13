#include "s2m_items.h"
#include "s2m_worn.h"
#include "s2m_equip_parse.h"
#include "s2x_extern.h"
#include "s2x_hot_logic.h"
#include "nola_diag.h"
#include "nola_parse.h"
#include "nola_time.h"
#include "s2m_items_a4_logic.h"
#include "s2m_items_saveflush_logic.h"

#include "s2m_items_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace s2m_items
{
using namespace detail;
using namespace pure;

namespace detail
{
bool artTaken(int i, const std::string &who);
bool artAuthClaim(const std::string &hostKey, const std::string &sid, int pid);
bool apIsFakeSid(const std::string &s)
{
    return s.size() >= 5 && s.compare(s.size() - 5, 5, "_Fake") == 0;
}
bool apIsWeirdSid(const std::string &s)
{
    return s.rfind("AArtifactWeird", 0) == 0;
}
// Artifact inventory count when a mirror was bound. A later increase means the local pickup
// completed while the mirror actor itself was still alive, so the destroyed/parked actor check
// alone would miss the claim and a later #AR could spawn a second, takeable mirror.
static std::map<std::string, long long> mirrorInv0;
struct Quat4
{
    double x = 0, y = 0, z = 0, w = 1;
};
Quat4 rotQuat(const Rot3 &r)
{
    constexpr double h = 3.14159265358979323846 / 360.0;
    double sp = std::sin(r.pitch * h), cp = std::cos(r.pitch * h);
    double sy = std::sin(r.yaw * h), cy = std::cos(r.yaw * h);
    double sr = std::sin(r.roll * h), cr = std::cos(r.roll * h);
    return Quat4{cr * sp * sy - sr * cp * cy, -cr * sp * cy - sr * cp * sy, cr * cp * sy - sr * sp * cy,
                 cr * cp * cy + sr * sp * sy};
}
Rot3 quatRot(const Quat4 &q)
{
    constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
    double st = q.z * q.x - q.w * q.y;
    double yawY = 2.0 * (q.w * q.z + q.x * q.y);
    double yawX = 1.0 - 2.0 * (q.y * q.y + q.z * q.z);
    Rot3 out;
    out.yaw = std::atan2(yawY, yawX) * kRadToDeg;
    if (st < -0.4999995)
    {
        out.pitch = -90.0;
        out.roll = std::remainder(-out.yaw - 2.0 * std::atan2(q.x, q.w) * kRadToDeg, 360.0);
    }
    else if (st > 0.4999995)
    {
        out.pitch = 90.0;
        out.roll = std::remainder(out.yaw - 2.0 * std::atan2(q.x, q.w) * kRadToDeg, 360.0);
    }
    else
    {
        double s2 = 2.0 * st;
        if (s2 < -1.0)
            s2 = -1.0;
        if (s2 > 1.0)
            s2 = 1.0;
        out.pitch = std::asin(s2) * kRadToDeg;
        out.roll = std::atan2(-2.0 * (q.w * q.x + q.y * q.z), 1.0 - 2.0 * (q.x * q.x + q.y * q.y)) * kRadToDeg;
    }
    return out;
}
Rot3 nlerpRot(const Rot3 &a, const Rot3 &b, double t)
{
    Quat4 qa = rotQuat(a);
    Quat4 qb = rotQuat(b);
    double dot = qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w;
    if (dot < 0.0)
    {
        qb.x = -qb.x;
        qb.y = -qb.y;
        qb.z = -qb.z;
        qb.w = -qb.w;
    }
    Quat4 r{qa.x + (qb.x - qa.x) * t, qa.y + (qb.y - qa.y) * t, qa.z + (qb.z - qa.z) * t, qa.w + (qb.w - qa.w) * t};
    double n = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    if (n > 1e-12)
    {
        r.x /= n;
        r.y /= n;
        r.z /= n;
        r.w /= n;
    }
    return quatRot(r);
}
double rotAngleDeg(const Rot3 &a, const Rot3 &b)
{
    Quat4 qa = rotQuat(a);
    Quat4 qb = rotQuat(b);
    double dot = std::fabs(qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w);
    if (dot > 1.0)
        dot = 1.0;
    return 2.0 * std::acos(dot) * (180.0 / 3.14159265358979323846);
}
long long quantDeg10(double deg)
{
    if (!std::isfinite(deg))
        return 0;
    return std::llround(std::remainder(deg, 360.0) * 10.0);
}
double apDetSuppressRad(const Ap &P);
bool apIsInspectActor(const Ap &P, Obj o, const std::string &name, Obj pw);
void apSilence(Ap &P, const std::string &id, Obj o, bool on);
V3 apParkPos(const V3 &orig, double parkOffset);
bool apNeedsRepark(const V3 &q, const V3 &orig, double parkThresh);
bool apRetireActor(Ap &P, const std::string &nm, Obj o, double parkOffset, V3 *outOrig);
static bool isSpawnerSid(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}
Ap &apInit()
{
    Ap &P = S().ap;
    if (P.init)
        return P;
    P.init = true;
    std::string text;
    if (E().readText("s2u_artspawn.tsv", text))
        for (auto &l : lines(text))
        {
            auto f = splitAll(l, '\t');
            if (f.size() < 5 || f[0].empty() || f[0] == "sid" || !allOf(f[0], isSpawnerSid))
                continue;
            ApPlace p;
            if (!fullNum(f[2], p.x) || !fullNum(f[3], p.y) || !numPrefix(f[4], p.z))
                continue;
            p.sid = f[0];
            p.proto = f[1];
            p.single = f[1].rfind("Weird", 0) == 0;
            P.places.push_back(p);
        }
    std::map<std::string, double> detWork;
    std::string detText;
    if (E().dataText("s2u_detector.tsv", detText) || E().readText("s2u_detector.tsv", detText))
    {
        detText.erase(std::remove(detText.begin(), detText.end(), '\r'), detText.end());
        for (auto &l : lines(detText))
        {
            auto f = splitAll(l, '\t');
            if (f.size() < 3 || f[0].empty() || f[0] == "sid")
                continue;
            std::string w = f[2];
            while (!w.empty() && (w.back() == 'f' || w.back() == 'F'))
                w.pop_back();
            double wr = 0.0;
            if (fullNum(w, wr) && std::isfinite(wr) && wr > 0.0)
                detWork[f[0]] = wr;
            if (f.size() >= 4 && !f[3].empty())
            {
                std::string sr = f[3];
                while (!sr.empty() && (sr.back() == 'f' || sr.back() == 'F'))
                    sr.pop_back();
                double srv = 0.0;
                if (fullNum(sr, srv) && std::isfinite(srv) && srv > 0.0)
                    P.detShowRad[f[0]] = srv;
            }
        }
    }
    // Mod paks that ship ItemPrototypes detector `{bpatch}` blocks win over the embedded table, so
    // every reveal / flee / suppress / re-hide distance follows the radii the game actually loads.
    std::vector<DetCfgOverride> detOvs;
    E().detectorCfgOverrides(detOvs);
    int ovShow = 0, ovWork = 0;
    for (const auto &o : detOvs)
    {
        if (o.sid.empty())
            continue;
        if (o.hasShow && std::isfinite(o.showRad) && o.showRad > 0.0)
        {
            P.detShowRad[o.sid] = o.showRad;
            ++ovShow;
        }
        if (o.hasWork && std::isfinite(o.workRad) && o.workRad > 0.0)
        {
            detWork[o.sid] = o.workRad;
            ++ovWork;
        }
    }
    double maxDet = 0.0;
    for (const auto &kv : detWork)
        maxDet = std::max(maxDet, kv.second);
    P.maxDetWork = maxDet > 0.0 ? maxDet : 10000.0;
    if (ovShow || ovWork)
        LOG(fmt("items.det_cfg_override count=%d show=%d work=%d maxwork=%.0f", (int)detOvs.size(), ovShow, ovWork,
                P.maxDetWork));
    if (HOST())
    {
        s2m_vault_cloud_ensure_restored();
        std::string t2;
        if (E().readText("art_taken.txt", t2))
            for (auto &l : lines(t2))
            {
                auto f = splitAll(l, '\t');
                double u;
                if (f.size() < 2 || !allOf(f[0], isD) || !numPrefix(f[1], u))
                    continue;
                int place = (int)numOr(f[0], 0);
                int cnt = 1;
                int myC = 0;
                if (f.size() >= 3 && allOf(f[2], isD))
                    cnt = std::max(1, (int)numOr(f[2], 1));
                if (f.size() >= 4 && allOf(f[3], isD))
                    myC = std::max(0, (int)numOr(f[3], 0));
                P.taken[place] = ApTake{u, cnt, myC};
                if (myC > 0)
                    P.myCount[place] = myC;
            }
    }
    LOG("items.art_load ok=1 file=s2u_artspawn.tsv places=" + std::to_string(P.places.size()));
    return P;
}
double apDetSuppressRad(const Ap &P)
{
    double mult = F("artdetmult", 1.25);
    if (!std::isfinite(mult) || mult <= 0.0)
        mult = 1.25;
    double det = (std::isfinite(P.maxDetWork) && P.maxDetWork > 0.0) ? P.maxDetWork : 10000.0;
    return det * mult;
}
double apDetShowRad(const Ap &P, const std::string &sid)
{
    if (!sid.empty())
    {
        auto it = P.detShowRad.find(sid);
        if (it != P.detShowRad.end() && it->second > 0.0)
            return it->second;
    }
    return 250.0;
}
bool apDropPendingArtifact(Obj o, const V3 &q)
{
    if (dropSeen(o))
        return true;
    const std::string dk = dKey(o);
    for (const auto &L : S().drop.loc)
    {
        if (L.wait && !L.o && !L.before.count(dk) && sq(q.x - L.p.x) + sq(q.y - L.p.y) <= sq(250.0))
            return true;
    }
    return false;
}
// Set when the pre-save restore has run; any later parking (below) invalidates it.
saveflush::Gate g_saveFlush;
V3 apParkPos(const V3 &orig, double parkOffset)
{
    return V3{orig.x + parkOffset, orig.y + parkOffset, orig.z + parkOffset};
}
bool apNeedsRepark(const V3 &q, const V3 &orig, double parkThresh)
{
    return q.z < orig.z + parkThresh || q.x < orig.x + parkThresh || q.y < orig.y + parkThresh;
}
bool apRetireActor(Ap &P, const std::string &nm, Obj o, double parkOffset, V3 *outOrig)
{
    if (!VAL(o))
        return false;
    g_saveFlush.invalidate();
    gHide(o);
    E().setArtifactPhysics(o, false);
    apSilence(P, nm, o, true);
    V3 q;
    if (E().loc(o, q) && std::fabs(q.x) + std::fabs(q.y) >= 1000)
    {
        if (outOrig)
            *outOrig = q;
        E().setLoc(o, apParkPos(q, parkOffset));
    }
    return E().destroyActor(o);
}
void apUnparkActor(Ap &P, const std::string &id, Obj o, const V3 &orig)
{
    V3 q;
    if (E().loc(o, q) && dDist(q, orig) > 1.0)
        E().setLoc(o, orig);
    apSilence(P, id, o, false);
    E().setHidden(o, false);
    E().setCollision(o, true);
    E().setArtifactPhysics(o, true);
}
void apUpdateInspectActor(Ap &P, Obj pw, const V3 &ppv, bool hasPp, double now)
{
    const uint64_t ep = E().localEpoch();
    const std::string wk = E().worldKey();
    if ((ep && P.inspEpoch && ep != P.inspEpoch) || (!P.inspWk.empty() && !wk.empty() && wk != P.inspWk))
    {
        P.inspOn = false;
        P.inspStartAt = -1e9;
        P.inspActorName.clear();
        P.firstSeenAt.clear();
    }
    if (ep)
        P.inspEpoch = ep;
    if (!wk.empty())
        P.inspWk = wk;

    if (!VAL(pw))
    {
        P.inspOn = false;
        P.inspActorName.clear();
        return;
    }

    const std::vector<Obj> arts = E().all("Artifact");
    std::set<std::string> present;
    struct Cand
    {
        Obj o;
        std::string nm;
        V3 q;
        double seenAt;
    };
    std::vector<Cand> cands;
    cands.reserve(arts.size());
    const Drop &D = S().drop;
    for (Obj o : arts)
    {
        if (!VAL(o))
            continue;
        std::string nm = E().name(o);
        if (nm.empty())
            continue;
        present.insert(nm);
        if (!P.firstSeenAt.count(nm))
            P.firstSeenAt[nm] = now;
        if (P.authMirrorObjs.count(o) || P.retiredMirrors.count(nm) || D.parked.count(nm) || D.parkedObjs.count(o))
            continue;
        V3 q;
        if (!E().loc(o, q))
            continue;
        if (auto pit = P.authParked.find(nm); pit != P.authParked.end())
            q = pit->second.origPos;
        else if (auto oit = P.origPos.find(nm); oit != P.origPos.end())
            q = oit->second;
        cands.push_back(Cand{o, nm, q, P.firstSeenAt[nm]});
    }
    for (auto it = P.firstSeenAt.begin(); it != P.firstSeenAt.end();)
        if (!present.count(it->first))
            it = P.firstSeenAt.erase(it);
        else
            ++it;

    const bool on = E().pawnInspectingArtifact(pw);
    if (!on)
    {
        P.inspOn = false;
        P.inspActorName.clear();
        return;
    }
    if (!P.inspOn)
    {
        P.inspOn = true;
        P.inspStartAt = now;
        P.inspActorName.clear();
    }
    if (!P.inspActorName.empty() && present.count(P.inspActorName))
        return;
    P.inspActorName.clear();

    for (const Cand &c : cands)
    {
        if (E().actorAttachedToPawn(c.o, pw))
        {
            P.inspActorName = c.nm;
            return;
        }
    }
    if (!hasPp)
        return;
    bool bestAttached = false;
    double bestD2 = 1e18;
    std::string bestNm;
    for (const Cand &c : cands)
    {
        bool inDrop = false;
        for (const auto &L : D.loc)
        {
            if (L.o == c.o)
            {
                inDrop = true;
                break;
            }
            if (L.wait && !L.o && dDist(c.q, L.p) <= 120.0)
            {
                inDrop = true;
                break;
            }
        }
        if (inDrop || D.done.count(c.o))
            continue;
        bool attached = E().actorAttachedToPawn(c.o, pw);
        if (!attached && c.seenAt < P.inspStartAt - 0.35)
            continue;
        double d2 = sq(c.q.x - ppv.x) + sq(c.q.y - ppv.y);
        double dz = c.q.z - ppv.z;
        if (!attached && (d2 > sq(180.0) || dz < -20.0 || dz > 160.0))
            continue;
        if ((attached && !bestAttached) || (attached == bestAttached && d2 < bestD2))
        {
            bestAttached = attached;
            bestD2 = d2;
            bestNm = c.nm;
        }
    }
    P.inspActorName = bestNm;
}
bool apIsInspectActor(const Ap &P, Obj o, const std::string &name, Obj pw)
{
    if (VAL(pw) && E().actorAttachedToPawn(o, pw))
        return true;
    return P.inspOn && !P.inspActorName.empty() && name == P.inspActorName;
}
void apAddHopPoint(std::vector<V3> &hops, const V3 &q)
{
    if (hops.size() >= 16)
        return;
    for (const V3 &hp : hops)
    {
        if (std::sqrt(sq(q.x - hp.x) + sq(q.y - hp.y) + sq(q.z - hp.z)) <= 100.0)
            return;
    }
    hops.push_back(q);
}
void apApplyMirrorStealth(Ap &P, AuthMirror &M, Obj pw, const V3 &ppv, bool hasPp, bool initialBind, double now)
{
    if (!M.o || !VAL(M.o))
        return;
    // Chase hysteresis: every detected move (>10 cm) opens a 2 s grace window so a hop that lands
    // just outside the detector radius does not blink the mirror invisible between hops.
    if (M.revealed && hasPp)
    {
        if (!M.hasHopAnchor || dDist(M.pos, M.hopAnchor) > 10.0)
        {
            M.hopAnchor = M.pos;
            M.hasHopAnchor = true;
            M.hopGraceUntil = now + 2.0;
        }
    }
    else if (!M.hasHopAnchor)
    {
        M.hopAnchor = M.pos;
        M.hasHopAnchor = true;
    }

    bool detInRange = false;
    bool detHeld = false;
    double keepRad = 0.0;
    const bool hopLerping = M.hasVisPos && dDist(M.visPos, M.pos) > 5.0;
    if (!M.hostRev && hasPp)
    {
        std::string detSid;
        if (E().detectorInHands(pw, detSid))
        {
            detHeld = true;
            const double showRad = apDetShowRad(P, detSid);
            keepRad = showRad * 1.35 + 450.0;
            const double detRad = showRad * 1.25;
            if (dDist(ppv, M.pos) <= detRad || (hopLerping && dDist(ppv, M.visPos) <= detRad))
                detInRange = true;
        }
    }
    M.clientDetRevealed = detInRange;
    // Keep the mirror visible while its hop arc is still lerping away from the client.
    const bool hopping = M.revealed && hopLerping;
    bool nextRev = M.weird || M.hostRev || M.clientDetRevealed || hopping;
    if (!nextRev && M.revealed && !M.weird && !M.hostRev && detHeld)
    {
        // Still inside the detector's chase window, or inside the post-hop grace window.
        const double d = std::min(dDist(ppv, M.pos), M.hasVisPos ? dDist(ppv, M.visPos) : 1e18);
        if (d <= keepRad || now < M.hopGraceUntil)
            nextRev = true;
    }
    // The ~2 s 1P pickup/inspect animation takes the artifact into the local pawn's
    // hands while the host's remote detector goes false (the detector is holstered) and its
    // #AR goes rev=0. Hiding the mirror then empties the hand mid-animation. Keep it
    // revealed while it is the local inspect/attached actor.
    bool held = false;
    if (!nextRev && (initialBind || M.revealed))
    {
        const std::string hnm = E().name(M.o);
        held = apIsInspectActor(P, M.o, hnm, pw) || (P.inspOn && hasPp && dDist(ppv, M.pos) <= 250.0);
    }
    nextRev = nextRev || held;
    const bool changed = (M.revealed != nextRev);
    const bool transitioned = (!M.revealed && nextRev);
    M.revealed = nextRev;
    // `[F] Take` and local physics stay off while the host is still fleeing: enabling them lets the
    // client start a pickup (or run a native hop) exactly as the host fires `items.art_flee`.
    const bool takeable = M.hostRev || M.weird;
    if (!initialBind && !changed && takeable == M.takeableOn)
        return;
    M.takeableOn = takeable;
    std::string nm = E().name(M.o);
    E().setHidden(M.o, false);
    apSilence(P, nm, M.o, false);
    if (M.revealed)
    {
        E().setCollision(M.o, true);
        E().setArtVisible(M.o, true);
        E().setInteraction(M.o, takeable);
        // The bolt never runs native artifact physics locally.
        E().setArtifactPhysics(M.o, takeable && M.sid != "AArtifactWeirdBolt");
        if (transitioned)
            LOG(fmt("items.art_auth_reveal hostKey=%s sid=%s by=%s", M.hostKey.c_str(), M.sid.c_str(),
                    M.hostRev ? "host" : "detector"));
    }
    else
    {
        E().setCollision(M.o, false);
        E().setArtVisible(M.o, false);
        E().setInteraction(M.o, false);
        E().setArtifactPhysics(M.o, false);
    }
}
void apFlushNearbyDrop(Obj pw, double now, const V3 &ppv, bool hasPp, bool &flushed, Obj o, const V3 &q)
{
    if (flushed || !hasPp || !VAL(pw) || !FON("idrop"))
        return;
    const Drop &D = S().drop;
    if (!D.armed || dropHas(o) || D.known.count(o))
        return;
    bool h = false;
    if (E().hidden(o, h) && h)
        return;
    const double r = F("idropr", 500);
    if (sq(q.x - ppv.x) + sq(q.y - ppv.y) + sq(q.z - ppv.z) > sq(r))
        return;
    flushed = true;
    dropScan(pw, now, true);
}
double apClock()
{
    auto g = E().gameSecs();
    return g ? *g : E().wallSecs();
}
void apSave(Ap &P)
{
    std::string out;
    for (auto &kv : P.taken)
        out += fmt("%d\t%.0f\t%d\t%d\n", kv.first, kv.second.until, kv.second.count, kv.second.myCount);
    E().writeText("art_taken.txt", out);
    if (HOST())
        s2m_vault_cloud_mirror_file("art_taken.txt");
}
std::optional<int> apPlace(Ap &P, double x, double y)
{
    std::optional<int> best;
    double bd = sq(F("artrad", 3500));
    for (size_t i = 0; i < P.places.size(); ++i)
    {
        double d = sq(P.places[i].x - x) + sq(P.places[i].y - y);
        if (d <= bd)
        {
            best = (int)i + 1;
            bd = d;
        }
    }
    return best;
}
bool artTaken(int i, const std::string &who)
{
    if (F("artsync", 0) != 2 || !HOST())
        return false;
    Ap &P = apInit();
    if (i < 1 || i > (int)P.places.size())
        return false;
    const ApPlace &pl = P.places[(size_t)(i - 1)];
    ApTake &tk = P.taken[i];
    tk.until = pl.single ? 1e15 : (apClock() + F("artcool", 5400));
    tk.count += 1;
    if (who == "host")
    {
        P.myCount[i] += 1;
        tk.myCount = P.myCount[i];
    }
    apSave(P);
    if (pl.proto == "WeirdKettleArtifactSpawner")
        E().disableMistTeleport();
    LOG(fmt("items.art_empty place=%d sid=%s who=%s n=%d cool_s=%lld", i, pl.sid.substr(0, 8).c_str(), who.c_str(),
            tk.count, FI("artcool", 5400)));
    return true;
}
std::string apOut()
{
    Ap &P = apInit();
    if (!HOST())
        return "";
    std::vector<std::string> t;
    for (auto &kv : P.taken)
    {
        if (kv.second.count > 1)
            t.push_back(std::to_string(kv.first) + ":" + std::to_string(kv.second.count));
        else
            t.push_back(std::to_string(kv.first));
    }
    // The relay erases an empty tag, so an emptied list would never reach the client. `-` is an explicit
    // empty snapshot (same sentinel as #QH:); a peer that predates it parses `-` as one invalid token.
    return t.empty() ? std::string("#AL:-") : "#AL:" + join(t, ".");
}

const char *ART_QUIET[] = {"/Script/AkAudio.AkComponent", "/Script/Niagara.NiagaraComponent",
                           "/Script/Stalker2.PhysicsInteractionComponent",
                           "/Script/Stalker2.ArtifactInteractableComponent"};
void apSilence(Ap &P, const std::string &id, Obj o, bool on)
{
    if (!FON("artmute"))
        return;
    int n = 0;
    if (on)
    {
        std::map<std::string, std::vector<bool>> was;
        for (const char *cp : ART_QUIET)
        {
            auto &w = was[cp];
            for (Obj c : E().comps(o, cp))
            {
                bool act = true;
                bool a2;
                if (E().compActive(c, a2))
                    act = a2;
                w.push_back(act);
                if (E().compQuiet(c, has(cp, "AkComponent")))
                    ++n;
            }
        }
        P.was[id] = was;
        E().setActorTick(o, false);
    }
    else
    {
        E().setActorTick(o, true);
        std::map<std::string, std::vector<bool>> was;
        auto f = P.was.find(id);
        if (f != P.was.end())
        {
            was = f->second;
            P.was.erase(f);
        }
        for (const char *cp : ART_QUIET)
        {
            auto list = E().comps(o, cp);
            auto wc = was.find(cp);
            for (size_t i = 0; i < list.size(); ++i)
            {
                bool act = (wc == was.end() && !has(cp, "ArtifactInteractable")) ||
                           (wc != was.end() && i < wc->second.size() && wc->second[i]);
                if (E().compWake(list[i], act))
                    ++n;
            }
        }
    }
    LOG(fmt("items.art_mute act=%s id=%s comps=%d", on ? "mute" : "wake", lf_q(id).c_str(), n));
}
void apTick()
{
    Ap &P = apInit();
    double now = NOW();
    if (now < P.at)
        return;
    P.at = now + 1;
    g_saveFlush.invalidate();
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    bool host = HOST();
    if (host)
    {
        double gs = apClock();
        bool ch = false;
        double cool = F("artcool", 5400);
        for (auto it = P.taken.begin(); it != P.taken.end();)
        {
            const bool single =
                it->first >= 1 && it->first <= (int)P.places.size() && P.places[(size_t)(it->first - 1)].single;
            if (!single && (gs >= it->second.until || it->second.until - gs > cool + 60))
            {
                int i = it->first;
                it = P.taken.erase(it);
                P.myCount.erase(i);
                ch = true;
                LOG("items.art_reopen place=" + std::to_string(i));
            }
            else
                ++it;
        }
        if (ch)
            apSave(P);
    }
    else
    {
        std::string sg;
        if (PART("AL", sg))
        {
            if (sg == "-")
                sg.clear();
            std::map<int, ApTake> t;
            for (auto &tok : splitNE(sg, '.'))
            {
                size_t col = tok.find(':');
                std::string pStr = col == std::string::npos ? tok : tok.substr(0, col);
                if (pStr.empty() || !allOf(pStr, isD))
                    continue;
                int place = (int)std::strtoll(pStr.c_str(), nullptr, 10);
                int cnt = 1;
                if (col != std::string::npos)
                {
                    std::string cStr = tok.substr(col + 1);
                    if (!cStr.empty() && allOf(cStr, isD))
                        cnt = std::max(1, (int)std::strtoll(cStr.c_str(), nullptr, 10));
                }
                t[place] = ApTake{1.0, cnt, 0};
            }
            for (const auto &kv : P.taken)
            {
                if (!t.count(kv.first))
                {
                    P.myCount.erase(kv.first);
                    P.myPend.erase(kv.first);
                }
            }
            P.taken = std::move(t);
            for (auto it = P.myPend.begin(); it != P.myPend.end();)
            {
                auto tit = P.taken.find(it->first);
                if ((tit != P.taken.end() && tit->second.count >= it->second.first) || now >= it->second.second)
                    it = P.myPend.erase(it);
                else
                    ++it;
            }
        }
    }
    std::set<std::string> live;
    V3 ppv;
    bool hasPp = E().loc(pw, ppv);
    uint64_t paddr = E().addr(pw);
    if (hasPp)
    {
        if (!P.paddr || paddr != *P.paddr || (P.pp && sq(ppv.x - P.pp->x) + sq(ppv.y - P.pp->y) > sq(5000)))
            P.quiet = now + F("artquiet", 20);
        P.pp = ppv;
        P.paddr = paddr;
    }
    auto recordPickup = [&](const std::string &id, ApTrack &T, const char *how) {
        T.done = true;
        if (now < P.quiet)
        {
            LOG(fmt("items.art_skip why=quiet_window place=%d how=%s", *T.place, how));
            return;
        }
        if (T.pd.value_or(1e9) > F("artreach", 600))
        {
            LOG(fmt("items.art_skip why=out_of_reach place=%d how=%s dist_cm=%.0f", *T.place, how, T.pd.value_or(0)));
            return;
        }
        if (P.hid.count(id))
            return;
        int pl = *T.place;
        if (host)
            artTaken(pl, "host");
        else
        {
            P.myCount[pl] += 1;
            auto tit = P.taken.find(pl);
            int curTot = tit != P.taken.end() ? tit->second.count : 0;
            auto pit = P.myPend.find(pl);
            int expTot = std::max(curTot, pit != P.myPend.end() ? pit->second.first : 0) + 1;
            P.myPend[pl] = {expTot, now + 5.0};
            itemSendI("A", std::to_string(pl), "x", "1", true);
        }
        LOG(fmt("items.art_take place=%d how=%s mine=%d", pl, how, P.myCount[pl]));
    };
    struct LiveArt
    {
        std::string id;
        Obj o;
    };
    const double detSuppressRad = apDetSuppressRad(P);
    const double parkOffset = std::max(50000.0, detSuppressRad);
    const double parkThresh = parkOffset * 0.5;
    std::map<int, std::vector<LiveArt>> byPlace;
    std::vector<LiveArt> noPlace;
    bool flushedDrop = false;
    for (Obj o : E().all("Artifact"))
    {
        if (!VAL(o))
            continue;
        std::string id = E().name(o);
        if (P.retiredMirrors.count(id) || S().drop.parked.count(id))
            continue;
        if (apIsInspectActor(P, o, id, pw))
        {
            if (P.hid.count(id))
            {
                P.hid.erase(id);
                auto oit = P.origPos.find(id);
                if (oit != P.origPos.end())
                {
                    V3 orig = oit->second;
                    P.origPos.erase(oit);
                    apUnparkActor(P, id, o, orig);
                }
                else
                {
                    apSilence(P, id, o, false);
                    E().setHidden(o, false);
                    E().setCollision(o, true);
                    E().setArtifactPhysics(o, true);
                }
                P.track.erase(id);
            }
            continue;
        }
        V3 q;
        if (!E().loc(o, q))
            continue;
        apFlushNearbyDrop(pw, now, ppv, hasPp, flushedDrop, o, q);
        if (dropHas(o) || dropSeen(o))
            continue;
        bool h = false;
        if (!P.hid.count(id) && E().hidden(o, h) && h)
            continue;
        if (apDropPendingArtifact(o, q))
            continue;
        live.insert(id);
        auto Tf = P.track.find(id);
        if (std::fabs(q.x) + std::fabs(q.y) < 1000)
        {
            if (Tf != P.track.end() && Tf->second.place && !Tf->second.done)
                recordPickup(id, Tf->second, "vanished");
            continue;
        }
        ApTrack &T = P.track[id];
        if (!P.hid.count(id) || !T.place)
            T.place = apPlace(P, q.x, q.y);
        if (hasPp)
            T.pd = std::sqrt(sq(q.x - ppv.x) + sq(q.y - ppv.y) + sq(q.z - ppv.z));
        else
            T.pd.reset();
        if (T.place)
            byPlace[*T.place].push_back(LiveArt{id, o});
        else
            noPlace.push_back(LiveArt{id, o});
    }
    auto restoreZ = [&](const std::string &id, Obj o) {
        auto oit = P.origPos.find(id);
        if (oit != P.origPos.end())
        {
            V3 orig = oit->second;
            P.origPos.erase(oit);
            apUnparkActor(P, id, o, orig);
        }
        else
        {
            apSilence(P, id, o, false);
            E().setHidden(o, false);
            E().setCollision(o, true);
        }
    };
    for (auto it = P.track.begin(); it != P.track.end();)
    {
        if (!live.count(it->first))
        {
            if (it->second.place && !it->second.done && !P.hid.count(it->first))
                recordPickup(it->first, it->second, "left_world");
            P.hid.erase(it->first);
            P.was.erase(it->first);
            P.origPos.erase(it->first);
            it = P.track.erase(it);
        }
        else
            ++it;
    }
    for (const auto &a : noPlace)
    {
        if (P.hid.count(a.id))
        {
            P.hid.erase(a.id);
            restoreZ(a.id, a.o);
        }
    }
    const bool perPlayer = FI("artperplayer", 0) == 1;
    for (auto &kv : byPlace)
    {
        int place = kv.first;
        auto &list = kv.second;
        std::sort(list.begin(), list.end(), [](const LiveArt &a, const LiveArt &b) { return a.id < b.id; });
        auto tit = P.taken.find(place);
        int totalTaken = tit != P.taken.end() ? tit->second.count : 0;
        if (!host)
        {
            auto pit = P.myPend.find(place);
            if (pit != P.myPend.end() && now < pit->second.second)
                totalTaken = std::max(totalTaken, pit->second.first);
        }
        auto mit = P.myCount.find(place);
        int mine = mit != P.myCount.end() ? mit->second : 0;
        int hideTarget = perPlayer ? (mine >= 1 ? (int)list.size() : 0) : std::max(0, totalTaken - mine);
        if (hideTarget > (int)list.size())
            hideTarget = (int)list.size();

        int curHid = 0;
        for (const auto &a : list)
            if (P.hid.count(a.id))
                ++curHid;

        if (curHid < hideTarget)
        {
            for (const auto &a : list)
            {
                if (curHid >= hideTarget)
                    break;
                if (P.hid.count(a.id))
                    continue;
                P.hid[a.id] = a.o;
                gHide(a.o);
                E().setArtifactPhysics(a.o, false);
                apSilence(P, a.id, a.o, true);
                {
                    V3 q;
                    if (E().loc(a.o, q))
                    {
                        V3 orig = q;
                        auto oit = P.origPos.find(a.id);
                        if (oit != P.origPos.end())
                        {
                            orig = oit->second;
                        }
                        else
                        {
                            if (place >= 1 && place <= (int)P.places.size())
                            {
                                double placeZ = P.places[(size_t)(place - 1)].z;
                                if (std::isfinite(placeZ) && q.z > placeZ + parkThresh)
                                    orig.z = placeZ;
                            }
                            P.origPos[a.id] = orig;
                        }
                        if (apNeedsRepark(q, orig, parkThresh) && !E().setLoc(a.o, apParkPos(orig, parkOffset)))
                            P.origPos.erase(a.id);
                    }
                }
                ++curHid;
            }
        }
        else if (curHid > hideTarget)
        {
            for (size_t i = list.size(); i-- > 0 && curHid > hideTarget;)
            {
                const auto &a = list[i];
                if (!P.hid.count(a.id))
                    continue;
                P.hid.erase(a.id);
                restoreZ(a.id, a.o);
                --curHid;
            }
        }
        for (const auto &a : list)
        {
            if (!P.hid.count(a.id))
                continue;
            auto oit = P.origPos.find(a.id);
            if (oit == P.origPos.end())
                continue;
            V3 q;
            if (E().loc(a.o, q) && apNeedsRepark(q, oit->second, parkThresh))
            {
                E().setArtifactPhysics(a.o, false);
                E().setLoc(a.o, apParkPos(oit->second, parkOffset));
            }
        }
    }
}

void apAuthClear(Ap &P, const char *why, bool restoreParked)
{
    if (restoreParked)
    {
        for (const auto &kv : P.authParked)
        {
            Obj o = kv.second.o;
            if (!VAL(o))
                continue;
            apUnparkActor(P, kv.first, o, kv.second.origPos);
        }
        P.authParked.clear();
    }
    const double parkOffset = std::max(50000.0, apDetSuppressRad(P));
    for (const auto &kv : P.authMirrors)
    {
        Obj mo = kv.second.o;
        if (mo && VAL(mo))
        {
            std::string nm = E().name(mo);
            apRetireActor(P, nm, mo, parkOffset);
            P.retiredMirrors.insert(nm);
        }
    }
    if (!P.authMirrors.empty() || !P.authLive.empty() || !P.authParked.empty())
        LOG(fmt("items.art_auth_clear why=%s mirrors=%d live=%d parked=%d", lf_q(why).c_str(),
                (int)P.authMirrors.size(), (int)P.authLive.size(), (int)P.authParked.size()));
    P.authMirrors.clear();
    P.authMirrorObjs.clear();
    P.authClaimedKeys.clear();
    mirrorInv0.clear();
    P.authRevSeen.clear();
    P.authLive.clear();
    P.authByActor.clear();
    P.authClaimedActors.clear();
    P.authWinners.clear();
    P.authRevokes.clear();
    P.authSkippedActors.clear();
    if (why && std::strcmp(why, "epoch_or_world_changed") == 0)
        P.retiredMirrors.clear();
}

void apModeSwitch(Ap &P, int newMode)
{
    if (P.lastMode == newMode)
        return;
    int oldMode = P.lastMode;
    if (oldMode == 2)
    {
        for (const auto &kv : P.hid)
        {
            Obj o = kv.second;
            if (!VAL(o))
                continue;
            auto oit = P.origPos.find(kv.first);
            if (oit != P.origPos.end())
                apUnparkActor(P, kv.first, o, oit->second);
            else
            {
                apSilence(P, kv.first, o, false);
                E().setHidden(o, false);
                E().setCollision(o, true);
            }
        }
        P.hid.clear();
        P.origPos.clear();
        P.track.clear();
        P.myPend.clear();
    }
    else if (oldMode == 3)
    {
        apAuthClear(P, "mode_switch", true);
    }
    P.lastMode = newMode;
    LOG(fmt("items.art_mode from=%d to=%d", oldMode, newMode));
}

std::string apAuthTokForPid(int pid)
{
    for (int v = 0; v < E().views(); ++v)
        if (E().viewPid(v) == pid)
            return vTok(v);
    return std::to_string(pid);
}

bool artAuthClaim(const std::string &hostKey, const std::string &sid, int pid)
{
    if (F("artsync", 0) != 3 || !HOST())
        return false;
    if (!allOf(hostKey, isD) || !s2x_is::sidOk(sid))
        return false;
    Ap &P = apInit();
    double now = NOW();
    auto lit = P.authLive.find(hostKey);
    if (lit != P.authLive.end())
    {
        AuthArt a = lit->second;
        P.authLive.erase(lit);
        P.authByActor.erase(a.actorName);
        P.authWinners[hostKey] = AuthWinner{pid, a.sid, now};
        P.authClaimedActors.insert(a.actorName);
        if (VAL(a.o))
        {
            const double parkOffset = std::max(50000.0, apDetSuppressRad(P));
            V3 orig = a.pos;
            const bool destroyed = apRetireActor(P, a.actorName, a.o, parkOffset, &orig);
            if (!destroyed)
                P.authParked[a.actorName] = AuthParked{a.o, orig};
        }
        if (a.sid == "AArtifactWeirdKettle")
            E().disableMistTeleport();
        LOG(fmt("items.art_auth_win hostKey=%s pid=%d sid=%s", hostKey.c_str(), pid, a.sid.c_str()));
        return true;
    }
    auto wit = P.authWinners.find(hostKey);
    if (wit != P.authWinners.end() && wit->second.pid == pid)
        return true;
    long long rseq = ++P.authRevSeq;
    std::string tok = apAuthTokForPid(pid);
    P.authRevokes.push_back(AuthRevoke{rseq, pid, tok, hostKey, sid, now});
    LOG(fmt("items.art_auth_lose hostKey=%s pid=%d tok=%s sid=%s rev=%lld", hostKey.c_str(), pid, tok.c_str(),
            sid.c_str(), rseq));
    return true;
}

std::string apAuthOutAR()
{
    Ap &P = apInit();
    if (!HOST() || F("artsync", 0) != 3)
        return "";
    std::vector<std::string> items;
    for (const auto &kv : P.authLive)
    {
        const AuthArt &a = kv.second;
        if (a.revealed)
            items.push_back(fmt("%s;%s;%.0f;%.0f;%.0f", a.hostKey.c_str(), a.sid.c_str(), a.pos.x, a.pos.y, a.pos.z));
        else
            items.push_back(fmt("%s;%s;%.0f;%.0f;%.0f;0", a.hostKey.c_str(), a.sid.c_str(), a.pos.x, a.pos.y, a.pos.z));
    }
    return items.empty() ? std::string("#AR:-") : "#AR:" + join(items, "|");
}

std::string apAuthOutAL()
{
    Ap &P = apInit();
    if (!HOST() || F("artsync", 0) != 3)
        return "";
    double now = NOW();
    double win = F("resend", 6);
    std::vector<AuthRevoke> keep;
    std::vector<std::string> items;
    for (const auto &r : P.authRevokes)
    {
        if (now - r.t >= win)
            continue;
        keep.push_back(r);
        items.push_back(fmt("%lld;%d;%s;%s;%s", r.seq, r.pid, r.tok.c_str(), r.hostKey.c_str(), r.sid.c_str()));
    }
    P.authRevokes = std::move(keep);
    return items.empty() ? std::string() : "#AL:" + join(items, "|");
}

double apMinPlayerDist(const V3 &ppv, bool hasPp, const V3 &q, double now)
{
    double d = hasPp ? dDist(ppv, q) : 1e9;
    for (int v = 0; v < E().views(); ++v)
    {
        double rx = 0, ry = 0, rz = 0, recv = -1;
        if (E().remoteV3(v, rx, ry, rz, recv) && recv >= 0 && now - recv <= 5.0)
            d = std::min(d, dDist(V3{rx, ry, rz}, q));
    }
    return d;
}

void apHostAuthTick()
{
    Ap &P = apInit();
    g_saveFlush.invalidate();
    dropTbl();
    const uint64_t ep = E().localEpoch();
    const std::string wk = E().worldKey();
    if ((ep && P.authEpoch && ep != P.authEpoch) || (!P.authWk.empty() && !wk.empty() && wk != P.authWk))
        apAuthClear(P, "epoch_or_world_changed", true);
    if (ep)
        P.authEpoch = ep;
    if (!wk.empty())
        P.authWk = wk;

    double now = NOW();
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    V3 ppv;
    bool hasPp = E().loc(pw, ppv);
    const double detSuppressRad = std::max(10000.0, apDetSuppressRad(P));
    const double parkOffset = std::max(50000.0, detSuppressRad);
    const double parkThresh = parkOffset * 0.5;
    if (HOST())
    {
        double win = F("resend", 6);
        for (size_t i = P.authRevokes.size(); i-- > 0;)
            if (now - P.authRevokes[i].t >= win)
                P.authRevokes.erase(P.authRevokes.begin() + (long)i);
        for (auto it = P.authWinners.begin(); it != P.authWinners.end();)
            if (now - it->second.t > 60.0)
                it = P.authWinners.erase(it);
            else
                ++it;

        auto pickNonFake = [&](const std::vector<std::string> &sids) -> std::string {
            std::string pick;
            for (const auto &s : sids)
            {
                if (qs(s))
                    continue;
                if (pick.empty() || (apIsFakeSid(pick) && !apIsFakeSid(s)))
                    pick = s;
            }
            return pick;
        };
        auto resolveArtSid = [&](Obj o, const std::string &cls) -> std::string {
            if (isOn())
            {
                bool gok = false;
                auto ginst = isRead(o, InvWhere::Ground, gok, false);
                if (gok && !ginst.empty())
                {
                    std::string pick;
                    for (const auto &gi : ginst)
                    {
                        if (gi.st.sid.empty() || qs(gi.st.sid) || !s2x_is::sidOk(gi.st.sid))
                            continue;
                        if (pick.empty() || (apIsFakeSid(pick) && !apIsFakeSid(gi.st.sid)))
                            pick = gi.st.sid;
                    }
                    if (!pick.empty())
                        return pick;
                }
            }
            const Drop &D = S().drop;
            if (!cls.empty())
            {
                auto bp = D.bp2s.find(cls);
                if (bp != D.bp2s.end())
                {
                    std::string pick = pickNonFake(bp->second);
                    if (!pick.empty())
                        return pick;
                }
            }
            std::string m = meshOf(o);
            auto mit = D.m2s.find(m);
            if (mit != D.m2s.end())
            {
                std::string pick = pickNonFake(mit->second);
                if (!pick.empty())
                    return pick;
            }
            return {};
        };

        std::set<std::string> liveActors;
        std::set<std::string> allArtNames;
        bool flushedDrop = false;
        for (Obj o : E().all("Artifact"))
        {
            if (!VAL(o))
                continue;
            std::string name = E().name(o);
            allArtNames.insert(name);
            if (P.retiredMirrors.count(name) || S().drop.parked.count(name))
                continue;
            if (apIsInspectActor(P, o, name, pw))
            {
                if (auto bit = P.authByActor.find(name); bit != P.authByActor.end())
                {
                    P.authLive.erase(bit->second);
                    P.authByActor.erase(bit);
                }
                continue;
            }
            if (P.authClaimedActors.count(name))
            {
                if (!P.authParked.count(name))
                {
                    V3 q;
                    if (E().loc(o, q) && std::fabs(q.x) + std::fabs(q.y) >= 1000)
                    {
                        V3 orig = q;
                        if (!apRetireActor(P, name, o, parkOffset, &orig))
                            P.authParked[name] = AuthParked{o, orig};
                    }
                }
                continue;
            }
            if (P.authParked.count(name))
                continue;
            bool h = false;
            if (E().hidden(o, h) && h && F("artauthhid", 1) != 1)
                continue;
            V3 q;
            if (!E().loc(o, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
                continue;
            apFlushNearbyDrop(pw, now, ppv, hasPp, flushedDrop, o, q);
            if (dropHas(o) || dropSeen(o))
                continue;
            if (apDropPendingArtifact(o, q))
                continue;
            bool rev = !h;
            bool ar = false;
            if (E().artRevealed(o, ar))
                rev = ar;
            liveActors.insert(name);
            auto bit = P.authByActor.find(name);
            if (bit != P.authByActor.end())
            {
                auto ait = P.authLive.find(bit->second);
                if (ait != P.authLive.end())
                {
                    AuthArt &A = ait->second;
                    A.o = o;
                    // steady-state false->true wake-up from afar is a stale detect: keep hidden unless a player is near
                    if (A.weird)
                        rev = true;
                    else if (A.remoteDetRev)
                        rev = true;
                    else if (A.hidByUs)
                        rev = false; // we re-hid it: stay hidden until a detector comes back
                    else if (!A.revealed && rev && apMinPlayerDist(ppv, hasPp, q, now) > 1200.0)
                        rev = false;
                    // Remember a host-detector reveal so the unified re-hide also covers
                    // artifacts the host's own native detector popped out.
                    if (!A.revealed && rev && hasPp)
                    {
                        std::string hd;
                        if (E().detectorInHands(pw, hd) && dDist(ppv, q) <= apDetShowRad(P, hd))
                            A.detByHost = true;
                    }
                    A.revealed = rev;
                    A.t = now;
                    apAddHopPoint(A.hopPoints, q);
                    const double natMove = dDist(q, A.pos);
                    // A large native discontinuity is the engine's own hop; NOLA flee hops wait
                    // for it to settle instead of stacking on top of it.
                    if (natMove > 300.0)
                        A.natHopAt = now;
                    const pure::ArtMove mv = pure::artMoveOf(A.sid, natMove);
                    if (dDist(q, A.moveLogPos) > 15.0 && now - A.moveLogAt >= pure::artMoveLogGap(mv))
                    {
                        LOG(fmt("items.art_auth_move hostKey=%s sid=%s from=%.0f,%.0f,%.0f to=%.0f,%.0f,%.0f",
                                A.hostKey.c_str(), A.sid.c_str(), A.moveLogPos.x, A.moveLogPos.y, A.moveLogPos.z, q.x,
                                q.y, q.z));
                        A.moveLogPos = q;
                        A.moveLogAt = now;
                    }
                    A.pos = q;
                    continue;
                }
            }
            std::string cls = E().cls(o);
            std::string sid = resolveArtSid(o, cls);
            if (sid.empty())
            {
                if (P.authSkippedActors.insert(name).second)
                    LOG(fmt("items.art_auth_skip why=no_sid actor=%s cls=%s", lf_q(name).c_str(), lf_q(cls).c_str()));
                continue;
            }
            bool detReq = true;
            const bool weird = apIsWeirdSid(sid) || (E().artDetectorRequired(o, detReq) && !detReq);
            double minPlayerDist = apMinPlayerDist(ppv, hasPp, q, now);
            if (weird)
                rev = true;
            else if (rev && minPlayerDist > 600.0)
                rev = false;
            std::vector<V3> hops{q};
            for (Obj ao : E().all("Anomaly"))
            {
                V3 aq;
                if (VAL(ao) && E().loc(ao, aq) && dDist(aq, q) > 200.0 && dDist(aq, q) <= 1500.0)
                    apAddHopPoint(hops, aq);
            }
            for (const ApPlace &pl : P.places)
            {
                V3 pq{pl.x, pl.y, pl.z};
                if (dDist(pq, q) > 200.0 && dDist(pq, q) <= 1500.0)
                    apAddHopPoint(hops, pq);
            }
            std::string hk = std::to_string(++P.authSeq);
            uint32_t fhash = 2166136261u;
            for (unsigned char c : name)
            {
                fhash ^= c;
                fhash *= 16777619u;
            }
            for (unsigned char c : sid)
            {
                fhash ^= c;
                fhash *= 16777619u;
            }
            AuthArt A;
            A.hostKey = hk;
            A.actorName = name;
            A.o = o;
            A.sid = sid;
            A.cls = cls;
            A.pos = q;
            A.moveLogPos = q;
            A.t = now;
            A.revealed = rev;
            A.hopPoints = std::move(hops);
            A.fleeAt = -1e9;
            A.weird = weird;
            A.fleeLeft = weird ? 0 : (2 + (int)(fhash % 7u));
            P.authLive[hk] = std::move(A);
            P.authByActor[name] = hk;
            LOG(fmt("items.art_auth_reg hostKey=%s sid=%s rev=%d pos=%.0f,%.0f,%.0f", hk.c_str(), sid.c_str(),
                    rev ? 1 : 0, q.x, q.y, q.z));
        }
        for (auto it = P.authParked.begin(); it != P.authParked.end();)
        {
            if (!allArtNames.count(it->first) || !VAL(it->second.o))
            {
                P.was.erase(it->first);
                it = P.authParked.erase(it);
                continue;
            }
            V3 q;
            if (E().loc(it->second.o, q) && apNeedsRepark(q, it->second.origPos, parkThresh))
            {
                E().setArtifactPhysics(it->second.o, false);
                E().setLoc(it->second.o, apParkPos(it->second.origPos, parkOffset));
            }
            ++it;
        }
        for (auto it = P.authByActor.begin(); it != P.authByActor.end();)
        {
            if (!liveActors.count(it->first))
            {
                std::string hk = it->second;
                auto lit = P.authLive.find(hk);
                if (lit != P.authLive.end())
                {
                    if (lit->second.sid == "AArtifactWeirdKettle")
                    {
                        long long kcnt = 0;
                        const bool hasK =
                            E().invReadable(pw) && E().count(pw, "AArtifactWeirdKettle", kcnt) && kcnt > 0;
                        const bool nearK = hasPp && dDist(ppv, lit->second.pos) <= F("artreach", 600);
                        if (hasK || nearK)
                            E().disableMistTeleport();
                    }
                    P.authWinners[hk] = AuthWinner{0, lit->second.sid, now};
                    P.authLive.erase(lit);
                }
                it = P.authByActor.erase(it);
            }
            else
                ++it;
        }
        // Client flee + remote_detector reveal + out-of-range re-hide parity on Host.
        for (auto &kv : P.authLive)
        {
            AuthArt &a = kv.second;
            if (!VAL(a.o))
                continue;
            if (a.revealed)
            {
                // Unified re-hide for both detector reveals. It used to run only for
                // client detector reveals (remoteDetRev), so a host-detector reveal stayed
                // visible forever once both players left the field (the native AArtifact never
                // re-hides by itself). Only artifacts a detector actually popped out are
                // re-hidden; a natively visible artifact is left alone.
                if (!a.weird && !a.hidByUs && (a.remoteDetRev || a.detByHost))
                {
                    bool keepVis = false;
                    std::string hDetSid;
                    if (hasPp && E().detectorInHands(pw, hDetSid) &&
                        dDist(ppv, a.pos) <= apDetShowRad(P, hDetSid) * 1.35)
                        keepVis = true;
                    for (int v = 0; !keepVis && v < E().views(); ++v)
                    {
                        double rx = 0, ry = 0, rz = 0, recv = -1;
                        if (!E().remoteV3(v, rx, ry, rz, recv) || recv < 0 || now - recv > 5.0)
                            continue;
                        std::string detSid;
                        if (E().remoteDetector(v, detSid) &&
                            dDist(V3{rx, ry, rz}, a.pos) <= apDetShowRad(P, detSid) * 1.35)
                            keepVis = true;
                    }
                    if (!keepVis)
                    {
                        E().setArtVisible(a.o, false);
                        E().setInteraction(a.o, false);
                        E().setArtifactPhysics(a.o, false);
                        a.revealed = false;
                        a.remoteDetRev = false;
                        a.detByHost = false;
                        a.hidByUs = true;
                        E().ioUrgent("ar");
                        LOG(fmt("items.art_auth_hide hostKey=%s sid=%s why=out_of_range", a.hostKey.c_str(),
                                a.sid.c_str()));
                    }
                }
                continue;
            }
            auto revealArt = [&](int v) {
                a.revealed = true;
                a.remoteDetRev = true;
                a.detByHost = (v < 0);
                a.hidByUs = false;
                a.revAt = now;
                E().setArtVisible(a.o, true);
                E().setInteraction(a.o, true);
                E().setArtifactPhysics(a.o, true);
                E().ioUrgent("ar");
                LOG(fmt("items.art_auth_reveal hostKey=%s sid=%s by=remote_detector view=%d", a.hostKey.c_str(),
                        a.sid.c_str(), v));
            };
            // A re-hidden artifact must come back for the host's own detector too.
            // Throttled: the native state can lag our reveal by a few ticks.
            if (a.hidByUs && hasPp && now - a.revAt >= 1.0)
            {
                std::string hDetSid;
                if (E().detectorInHands(pw, hDetSid) && dDist(ppv, a.pos) <= apDetShowRad(P, hDetSid))
                {
                    revealArt(-1);
                    continue;
                }
            }
            // Never flee out of a player's hands: once any peer is inside pickup/interact range the
            // artifact is about to be taken, and a hop at that moment desyncs the client mirror
            // into a second takeable copy. A pending claim for this hostKey wins for the same
            // reason. Both cases reveal instead so the peer can take it.
            const bool claimedKey = P.authWinners.count(a.hostKey) != 0;
            const bool peerClose = apMinPlayerDist(ppv, hasPp, a.pos, now) <= 200.0;
            for (int v = 0; v < E().views(); ++v)
            {
                double rx = 0, ry = 0, rz = 0, recv = -1;
                if (!E().remoteV3(v, rx, ry, rz, recv) || recv < 0 || now - recv > 5.0)
                    continue;
                V3 cpos{rx, ry, rz};
                std::string detSid;
                const bool hasDet = E().remoteDetector(v, detSid);
                if (!hasDet)
                    continue;
                const double dist = dDist(cpos, a.pos);
                const double showRad = apDetShowRad(P, detSid);
                // The client reveals at showRad*1.25, so fleeing at the old 450 cm
                // floor teleported the artifact away before it was ever visible. This loop
                // only runs when !a.revealed, so gate flee strictly on dist <= showRad.
                // A native hop that just moved the artifact must settle first: fleeing on top of
                // it stacked two jumps and the client mirror snapped between them.
                if (!a.weird && a.fleeLeft > 0 && !peerClose && !claimedKey && dist <= showRad &&
                    now - a.natHopAt >= 1.5)
                {
                    if (now - a.fleeAt >= 1.5)
                    {
                        V3 farthest = a.pos;
                        if (a.hopPoints.size() >= 2)
                        {
                            double bestClientDist = -1.0;
                            for (const V3 &hp : a.hopPoints)
                            {
                                double dc = dDist(hp, cpos);
                                if (dc > bestClientDist)
                                {
                                    bestClientDist = dc;
                                    farthest = hp;
                                }
                            }
                        }
                        else
                        {
                            const double dx = a.pos.x - cpos.x;
                            const double dy = a.pos.y - cpos.y;
                            const double len = std::hypot(dx, dy);
                            const double ux = len > 1.0 ? dx / len : 1.0;
                            const double uy = len > 1.0 ? dy / len : 0.0;
                            farthest = V3{a.pos.x + ux * 500.0, a.pos.y + uy * 500.0, a.pos.z};
                            apAddHopPoint(a.hopPoints, farthest);
                        }
                        if (dDist(farthest, a.pos) > 200.0)
                        {
                            // A 380 cm hop fits the client mirror's smooth-arc budget, so the
                            // client sees it arc away instead of snapping out of view.
                            V3 tgt = farthest;
                            const double hopDist = dDist(tgt, a.pos);
                            if (hopDist > 380.0)
                            {
                                const double k = 380.0 / hopDist;
                                tgt = V3{a.pos.x + (tgt.x - a.pos.x) * k, a.pos.y + (tgt.y - a.pos.y) * k,
                                         a.pos.z + (tgt.z - a.pos.z) * k};
                            }
                            E().setLoc(a.o, tgt);
                            a.pos = tgt;
                            a.fleeAt = now;
                            a.fleeLeft -= 1;
                            E().ioUrgent("ar");
                            LOG(fmt("items.art_flee hostKey=%s sid=%s view=%d left=%d to=%.0f,%.0f,%.0f",
                                    a.hostKey.c_str(), a.sid.c_str(), v, a.fleeLeft, tgt.x, tgt.y, tgt.z));
                            break;
                        }
                        if (dist <= showRad)
                        {
                            revealArt(v);
                            break;
                        }
                    }
                }
                else if (dist <= showRad && (a.weird || a.fleeLeft <= 0 || peerClose || claimedKey))
                {
                    revealArt(v);
                    break;
                }
            }
        }
        return;
    }

    // Client path
    if (E().peerSilent())
    {
        apAuthClear(P, "peer_silent", true);
        return;
    }

    // 1. Targeted loser revokes from #AL:
    {
        std::string al;
        if (PART("AL", al) && !al.empty() && al != "-")
        {
            int me = E().myPid();
            for (const auto &ent : splitNE(al, '|'))
            {
                auto f = splitAll(ent, ';');
                double rseq = 0, rpid = -1;
                if (f.size() != 5 || !fullInt(f[0], rseq) || !fullInt(f[1], rpid))
                    continue;
                if ((int)rpid != me || f[3].empty() || !s2x_is::sidOk(f[4]))
                    continue;
                std::string rkey = std::to_string((long long)rseq) + ":" + f[3];
                if (P.authRevSeen.count(rkey))
                    continue;
                long long rm = 0;
                bool ok = E().removeItem(pw, f[4], 1, rm);
                if (ok)
                {
                    P.authRevSeen[rkey] = now;
                    // The Host explicitly denied this claim: only now may the key be rebound.
                    P.authClaimedKeys.erase(f[3]);
                    mirrorInv0.erase(f[3]);
                }
                LOG(fmt("items.art_auth_revoke hostKey=%s sid=%s ok=%d rm=%lld", f[3].c_str(), f[4].c_str(), ok ? 1 : 0,
                        rm));
            }
        }
        for (auto it = P.authRevSeen.begin(); it != P.authRevSeen.end();)
            if (now - it->second > 60.0)
                it = P.authRevSeen.erase(it);
            else
                ++it;
    }

    // 2. Detect mirror pickups before applying #AR:
    // A local pickup has to be claimed as soon as it is observable, not on a later sweep: until the
    // claim lands the Host keeps fleeing its own snapshot, and an #AR for that hostKey would spawn
    // a second, takeable mirror the player could grab on top of the item already in hand.
    auto claimMirror = [&](AuthMirror &M, const char *sid) {
        itemSendI("AA", M.hostKey, sid, "1", true);
        P.authClaimedKeys[M.hostKey] = now;
        mirrorInv0.erase(M.hostKey);
        E().ioUrgent("item_claim");
        if (std::string(sid) == "AArtifactWeirdKettle")
            E().disableMistTeleport();
        LOG(fmt("items.art_auth_claim hostKey=%s sid=%s", M.hostKey.c_str(), sid));
    };
    for (auto it = P.authMirrors.begin(); it != P.authMirrors.end();)
    {
        AuthMirror &M = it->second;
        if (!M.o)
        {
            if (M.sid == "AArtifactWeirdBolt" && M.localObj)
            {
                V3 q;
                bool gone = !VAL(M.localObj) || (E().loc(M.localObj, q) && std::fabs(q.x) + std::fabs(q.y) < 1000);
                if (!gone)
                {
                    M.lastLocalPos = q;
                    M.hasLastLocalPos = true;
                    ++it;
                    continue;
                }
                M.localObj = 0;
                if (hasPp && M.hasLastLocalPos && dDist(ppv, M.lastLocalPos) <= F("artreach", 600))
                {
                    claimMirror(M, "AArtifactWeirdBolt");
                    it = P.authMirrors.erase(it);
                    continue;
                }
            }
            ++it;
            continue;
        }
        V3 q;
        bool gone = !VAL(M.o) || (E().loc(M.o, q) && std::fabs(q.x) + std::fabs(q.y) < 1000);
        if (!gone && M.takeableOn)
        {
            // The engine hides the container while the native [F] pickup animation runs. Our own
            // stealth only ever hides the render target, never the actor, so a hidden takeable
            // mirror is a completed local pickup.
            bool hid = false;
            if (E().hidden(M.o, hid) && hid)
                gone = true;
        }
        if (!gone && M.takeableOn)
        {
            auto b0 = mirrorInv0.find(M.hostKey);
            long long cnt = 0;
            if (b0 != mirrorInv0.end() && E().invReadable(pw) && E().count(pw, M.sid, cnt) && cnt > b0->second)
                gone = true;
        }
        if (!gone)
        {
            ++it;
            continue;
        }
        P.authMirrorObjs.erase(M.o);
        M.o = 0;
        M.wait = false;
        if (hasPp && dDist(ppv, M.pos) <= F("artreach", 600))
        {
            claimMirror(M, M.sid.c_str());
            it = P.authMirrors.erase(it);
            continue;
        }
        ++it;
    }
    // A claim stays latched until the Host explicitly denies it (targeted #AL revoke) or the auth
    // state resets. Expiring it after a timeout re-armed a fresh mirror for a hostKey the peer had
    // already taken.

    // 3. Reconcile #AR: snapshot from Host
    auto tryBindMirror = [&](AuthMirror &M) -> bool {
        const Drop &D = S().drop;
        auto bpIt = D.s2bp.find(M.sid);
        Obj found = 0;
        double bd = 0;
        bool foundBp = false;
        V3 bq{};
        for (Obj o : E().all("Artifact"))
        {
            if (!VAL(o) || dropHas(o) || dropSeen(o) || P.authMirrorObjs.count(o))
                continue;
            std::string nm = E().name(o);
            if (P.authParked.count(nm) || P.retiredMirrors.count(nm))
                continue;
            if (M.before.count(dKey(o)))
                continue;
            bool h = false;
            if (E().hidden(o, h) && h)
                continue;
            V3 q;
            if (!dFar(o, q))
                continue;
            double d = std::sqrt(sq(q.x - M.spawnPos.x) + sq(q.y - M.spawnPos.y));
            if (d > 250.0)
                continue;
            bool bpMatch = (bpIt != D.s2bp.end() && !bpIt->second.empty() && E().cls(o) == bpIt->second);
            if (found)
            {
                if (foundBp && !bpMatch)
                    continue;
                if (foundBp == bpMatch && d >= bd)
                    continue;
            }
            found = o;
            bd = d;
            foundBp = bpMatch;
            bq = q;
        }
        if (!found)
            return false;
        M.o = found;
        M.wait = false;
        M.before.clear();
        M.pos = bq;
        M.visPos = bq;
        M.hasVisPos = true;
        M.arcFrom = bq;
        M.arcTo = bq;
        M.arcLen = 0.0;
        M.arcT = 1.0;
        M.hopAnchor = bq;
        M.hasHopAnchor = true;
        M.clientDetRevealed = false;
        M.weird = M.weird || apIsWeirdSid(M.sid);
        M.revealed = M.weird || M.hostRev;
        P.authMirrorObjs.insert(found);
        {
            long long inv0 = 0;
            if (E().invReadable(pw) && E().count(pw, M.sid, inv0))
                mirrorInv0[M.hostKey] = inv0;
            else
                mirrorInv0.erase(M.hostKey);
        }
        apApplyMirrorStealth(P, M, pw, ppv, hasPp, true, now);
        LOG(fmt("items.art_auth_bind hostKey=%s sid=%s actor=%s rev=%d dist_cm=%.0f", M.hostKey.c_str(), M.sid.c_str(),
                E().name(found).c_str(), M.revealed ? 1 : 0, bd));
        return true;
    };

    const bool frameActive = (P.lastFrameAt >= 0.0 && now - P.lastFrameAt < 0.5);
    std::string ar;
    if (PART("AR", ar))
    {
        if (ar == "-")
            ar.clear();
        struct SnapE
        {
            std::string sid;
            V3 pos;
            bool rev = true;
        };
        std::map<std::string, SnapE> snap;
        for (const auto &ent : splitNE(ar, '|'))
        {
            auto f = splitAll(ent, ';');
            double x = 0, y = 0, z = 0;
            if ((f.size() != 5 && f.size() != 6) || !allOf(f[0], isD) || !s2x_is::sidOk(f[1]) || !fullNum(f[2], x) ||
                !fullNum(f[3], y) || !fullNum(f[4], z))
                continue;
            bool rev = true;
            if (f.size() == 6)
            {
                if (f[5] == "0")
                    rev = false;
                else if (f[5] == "1")
                    rev = true;
                else
                    continue;
            }
            snap[f[0]] = SnapE{f[1], V3{x, y, z}, rev};
        }
        for (auto it = P.authMirrors.begin(); it != P.authMirrors.end();)
        {
            if (snap.count(it->first))
            {
                ++it;
                continue;
            }
            if (it->second.sid == "AArtifactWeirdKettle")
            {
                long long kcnt = 0;
                bool nearK = E().invReadable(pw) && E().count(pw, "AArtifactWeirdKettle", kcnt) && kcnt > 0;
                if (!nearK && hasPp && dDist(ppv, it->second.pos) <= 1200.0)
                    nearK = true;
                for (int v = 0; !nearK && v < E().views(); ++v)
                {
                    double rx = 0, ry = 0, rz = 0, recv = -1;
                    if (E().remoteV3(v, rx, ry, rz, recv) && recv >= 0 && now - recv <= 5.0 &&
                        dDist(V3{rx, ry, rz}, it->second.pos) <= 1200.0)
                        nearK = true;
                }
                if (nearK)
                    E().disableMistTeleport();
            }
            Obj mo = it->second.o;
            if (mo)
            {
                P.authMirrorObjs.erase(mo);
                if (VAL(mo))
                {
                    std::string nm = E().name(mo);
                    apRetireActor(P, nm, mo, parkOffset);
                    P.retiredMirrors.insert(nm);
                }
            }
            else if (it->second.sid == "AArtifactWeirdBolt" && it->second.localObj && VAL(it->second.localObj))
            {
                std::string nm = E().name(it->second.localObj);
                apRetireActor(P, nm, it->second.localObj, parkOffset);
                P.retiredMirrors.insert(nm);
            }
            it = P.authMirrors.erase(it);
        }
        for (const auto &kv : snap)
        {
            const std::string &hk = kv.first;
            const SnapE &se = kv.second;
            if (P.authClaimedKeys.count(hk))
                continue;
            auto mit = P.authMirrors.find(hk);
            if (mit == P.authMirrors.end())
            {
                AuthMirror m;
                m.hostKey = hk;
                m.sid = se.sid;
                m.pos = se.pos;
                m.spawnPos = se.pos;
                m.visPos = se.pos;
                m.hasVisPos = true;
                m.weird = apIsWeirdSid(se.sid);
                m.hostRev = se.rev || m.weird;
                m.revealed = m.hostRev;
                P.authMirrors[hk] = m;
            }
            else
            {
                AuthMirror &M = mit->second;
                M.weird = M.weird || apIsWeirdSid(M.sid);
                M.hostRev = se.rev || M.weird;
                if (M.o && VAL(M.o))
                {
                    if (frameActive)
                    {
                        M.pos = se.pos;
                        if (M.revealed && dDist(M.visPos, M.pos) <= 1.0)
                        {
                            V3 curQ;
                            if (E().loc(M.o, curQ) && dDist(curQ, M.pos) > 15.0)
                                E().setLoc(M.o, M.pos);
                        }
                    }
                    else if (dDist(se.pos, M.pos) > 15.0)
                    {
                        M.pos = se.pos;
                        M.visPos = se.pos;
                        M.hasVisPos = true;
                        E().setLoc(M.o, M.pos);
                    }
                    else
                    {
                        V3 curQ;
                        if (E().loc(M.o, curQ) && dDist(curQ, M.pos) > 15.0)
                            E().setLoc(M.o, M.pos);
                    }
                }
                else
                {
                    M.pos = se.pos;
                    M.visPos = se.pos;
                }
            }
        }
        const double spawnR = std::max(15000.0, detSuppressRad);
        for (auto &kv : P.authMirrors)
        {
            AuthMirror &M = kv.second;
            if (M.o || M.sid == "AArtifactWeirdBolt")
                continue;
            if (!M.wait)
            {
                if (!E().worldOpen() || !hasPp || dDist(M.pos, ppv) > spawnR)
                    continue;
                M.before.clear();
                for (Obj o : E().all("Artifact"))
                    if (VAL(o))
                        M.before.insert(dKey(o));
                if (E().spawnItem(M.sid, M.pos.x, M.pos.y, M.pos.z))
                {
                    M.spawnPos = M.pos;
                    M.wait = true;
                    M.spawnT = now;
                    tryBindMirror(M);
                }
            }
            else
            {
                if (!tryBindMirror(M) && now - M.spawnT > 5.0)
                    M.wait = false;
            }
        }
    }
    for (auto &kv : P.authMirrors)
    {
        AuthMirror &M = kv.second;
        if (!M.o || !VAL(M.o))
            continue;
        apApplyMirrorStealth(P, M, pw, ppv, hasPp, false, now);
        if (!M.revealed)
        {
            E().setArtVisible(M.o, false);
            E().setInteraction(M.o, false);
        }
    }

    // 4. Suppress non-mirror local native artifacts within detSuppressRad on Client
    std::set<std::string> liveNatives;
    bool flushedDrop = false;
    auto apIsWeirdBoltActor = [&](Obj ao) -> bool {
        std::string c = E().cls(ao);
        if (c == "BP_AArtifactBolt_C")
            return true;
        auto sbit = S().drop.s2bp.find("AArtifactWeirdBolt");
        return sbit != S().drop.s2bp.end() && !sbit->second.empty() && c == sbit->second;
    };
    for (Obj o : E().all("Artifact"))
    {
        if (!VAL(o))
            continue;
        if (P.authMirrorObjs.count(o))
            continue;
        std::string nm = E().name(o);
        if (P.retiredMirrors.count(nm) || S().drop.parked.count(nm))
            continue;
        if (apIsInspectActor(P, o, nm, pw))
        {
            if (auto pit = P.authParked.find(nm); pit != P.authParked.end())
            {
                V3 orig = pit->second.origPos;
                P.authParked.erase(pit);
                apUnparkActor(P, nm, o, orig);
            }
            continue;
        }
        V3 q;
        if (!E().loc(o, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
            continue;
        apFlushNearbyDrop(pw, now, ppv, hasPp, flushedDrop, o, q);
        if (dropHas(o) || dropSeen(o))
            continue;
        if (apDropPendingArtifact(o, q))
            continue;
        const std::string dk = dKey(o);
        bool mirPending = false;
        for (const auto &kv : P.authMirrors)
        {
            const AuthMirror &M = kv.second;
            if (M.wait && !M.o && !M.before.count(dk) && sq(q.x - M.spawnPos.x) + sq(q.y - M.spawnPos.y) <= sq(250.0))
            {
                mirPending = true;
                break;
            }
        }
        if (mirPending)
            continue;
        liveNatives.insert(nm);
        auto pit = P.authParked.find(nm);
        const V3 checkPos = (pit != P.authParked.end()) ? pit->second.origPos : q;
        const bool isWeirdBolt = apIsWeirdBoltActor(o);
        if (isWeirdBolt)
        {
            for (auto &mkv : P.authMirrors)
            {
                if (mkv.second.sid == "AArtifactWeirdBolt")
                {
                    mkv.second.localObj = o;
                    mkv.second.lastLocalPos = checkPos;
                    mkv.second.hasLastLocalPos = true;
                }
            }
        }
        bool inRad = !isWeirdBolt && hasPp && (sq(checkPos.x - ppv.x) + sq(checkPos.y - ppv.y) <= sq(detSuppressRad));
        if (inRad)
        {
            if (pit == P.authParked.end())
            {
                P.authParked[nm] = AuthParked{o, q};
                gHide(o);
                E().setArtifactPhysics(o, false);
                apSilence(P, nm, o, true);
                if (!E().setLoc(o, apParkPos(q, parkOffset)))
                    P.authParked.erase(nm);
            }
            else
            {
                pit->second.o = o;
                if (apNeedsRepark(q, pit->second.origPos, parkThresh))
                {
                    E().setArtifactPhysics(o, false);
                    E().setLoc(o, apParkPos(pit->second.origPos, parkOffset));
                }
            }
        }
        else if (pit != P.authParked.end())
        {
            V3 orig = pit->second.origPos;
            P.authParked.erase(pit);
            apUnparkActor(P, nm, o, orig);
        }
    }
    for (auto it = P.authParked.begin(); it != P.authParked.end();)
    {
        if (!liveNatives.count(it->first))
        {
            P.was.erase(it->first);
            it = P.authParked.erase(it);
        }
        else
            ++it;
    }
}

void apBeforeSave()
{
    if (!g_env || !g_st)
        return;
    if (!E().onGameThread())
        return;
    Ap &P = g_st->ap;
    if (P.origPos.empty() && P.authParked.empty())
        return;
    const double now = NOW();
    if (!g_saveFlush.due(now))
        return;
    g_saveFlush.done(now);
    int restored = 0;
    for (const auto &kv : P.origPos)
    {
        auto hit = P.hid.find(kv.first);
        if (hit == P.hid.end())
            continue;
        Obj o = hit->second;
        if (!VAL(o))
            continue;
        V3 q;
        if (E().loc(o, q) && dDist(q, kv.second) > 1.0)
        {
            if (E().setLoc(o, kv.second))
                ++restored;
        }
    }
    for (const auto &kv : P.authParked)
    {
        Obj o = kv.second.o;
        if (!VAL(o))
            continue;
        V3 q;
        if (E().loc(o, q) && dDist(q, kv.second.origPos) > 1.0)
        {
            if (E().setLoc(o, kv.second.origPos))
                ++restored;
        }
    }
    if (restored > 0)
        LOG(fmt("items.art_before_save restored=%d", restored));
}

} // namespace detail

namespace pure
{
double hopSeconds(double len)
{
    if (!(len > 0.0))
        return 0.0;
    return std::clamp(len / 1400.0, 0.18, 0.55);
}
double hopAdvance(double t, double len, double dt)
{
    const double dur = hopSeconds(len);
    if (dur <= 0.0)
        return 1.0;
    if (!(dt > 0.0))
        return std::clamp(t, 0.0, 1.0);
    return std::min(1.0, std::clamp(t, 0.0, 1.0) + std::clamp(dt, 0.0, 0.1) / dur);
}
V3 hopAt(const V3 &from, const V3 &to, double t)
{
    const double p = std::clamp(t, 0.0, 1.0);
    const double e = p * p * (3.0 - 2.0 * p);
    const double len = std::sqrt(sq(to.x - from.x) + sq(to.y - from.y) + sq(to.z - from.z));
    const double lift = std::min(160.0, len * 0.12) * std::sin(3.14159265358979323846 * p);
    return V3{from.x + (to.x - from.x) * e, from.y + (to.y - from.y) * e, from.z + (to.z - from.z) * e + lift};
}
ArtMove artMoveOf(const std::string &sid, double dist)
{
    const bool bolt = sid == "AArtifactWeirdBolt";
    // A native hop or teleport stays a jump even on the bolt; anything shorter is the carried
    // artifact sliding along with the anomaly and must not wake the wire 60 times a second.
    const bool big = dist > (bolt ? 300.0 : 15.0);
    return ArtMove{big, bolt && !big && dist > 1.0};
}
double artMoveLogGap(const ArtMove &m)
{
    return m.carry ? 5.0 : 1.0;
}
double artMoveUrgentGap(const ArtMove &m)
{
    return (m.jump || !m.carry) ? 0.1 : 0.2;
}
} // namespace pure

std::string outArt()
{
    if (!g_env)
        return "";
    int mode = (int)F("artsync", 0);
    if (mode == 2)
        return outGuard([] { return apOut(); });
    if (mode == 3)
        return outGuard([] { return apAuthOutAL(); });
    return "";
}
std::string outArtAR()
{
    if (!g_env || !HOST() || F("artsync", 0) != 3)
        return "";
    return outGuard([] { return apAuthOutAR(); });
}
bool artPlaceTaken(int place, const std::string &who)
{
    return artTaken(place, who);
}
} // namespace s2m_items
