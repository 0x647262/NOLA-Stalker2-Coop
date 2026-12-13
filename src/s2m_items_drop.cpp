#include "s2m_items_internal.h"

namespace s2m_items
{
namespace detail
{
bool dropHas(Obj o)
{
    if (!g_st)
        return false;
    Drop &D = S().drop;
    for (auto &l : D.loc)
        if (l.o == o)
            return true;
    for (auto &p : D.pre)
        if (p.o == o)
            return true;
    return false;
}
static std::string normMeshBase(const std::string &raw)
{
    if (raw.empty() || raw == "?")
        return {};
    size_t start = 0;
    for (size_t i = raw.size(); i-- > 0;)
    {
        if (raw[i] == '/' || raw[i] == '\\' || raw[i] == ' ' || raw[i] == '\'')
        {
            start = i + 1;
            break;
        }
    }
    size_t end = raw.find('.', start);
    if (end == std::string::npos)
        end = raw.size();
    while (end > start && (raw[end - 1] == '\'' || raw[end - 1] == '"'))
        --end;
    std::string out;
    out.reserve(end - start);
    for (size_t i = start; i < end; ++i)
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(raw[i])));
    return out;
}
static bool sameMesh(const std::string &a, const std::string &b)
{
    if (a.empty() || b.empty() || a == "?" || b == "?")
        return false;
    if (a == b)
        return true;
    const std::string na = normMeshBase(a);
    const std::string nb = normMeshBase(b);
    return !na.empty() && na == nb;
}
bool dropSeen(Obj o)
{
    if (dropHas(o))
        return true;
    Drop &D = S().drop;
    return D.done.count(o) != 0;
}
bool dropTbl()
{
    Drop &D = S().drop;
    if (D.loaded)
        return !D.m2s.empty() || !D.bp2s.empty();
    D.loaded = true;
    std::string text;
    if (!E().dataText("s2u_drop.tsv", text))
    {
        LOGW("drop.tbl ok=0 why=missing file=s2u_drop.tsv");
        return false;
    }
    for (auto &l : lines(text))
    {
        auto f = splitAll(l, '\t');
        if (f.size() < 2 || f[0].empty() || f[1].empty() || f[0] == "sid")
            continue;
        D.m2s[f[1]].push_back(f[0]);
        D.s2m[f[0]] = f[1];
        if (f.size() >= 5 && !f[4].empty())
        {
            D.bp2s[f[4]].push_back(f[0]);
            D.s2bp[f[0]] = f[4];
        }
    }
    LOG(fmt("drop.tbl ok=1 meshes=%d items=%d", (int)D.m2s.size(), (int)D.s2m.size()));
    return !D.m2s.empty() || !D.bp2s.empty();
}
std::vector<Obj> dropActors()
{
    std::vector<Obj> out;
    std::unordered_set<Obj> seen;
    const Ap &P = S().ap;
    const Drop &D = S().drop;
    for (const char *cls : {"BP_StaticItemContainer_C", "Artifact"})
    {
        for (Obj o : E().all(cls))
        {
            if (P.authMirrorObjs.count(o) || D.parkedObjs.count(o))
                continue;
            if (!P.retiredMirrors.empty() || !D.parked.empty())
            {
                std::string nm = E().name(o);
                if (P.retiredMirrors.count(nm) || D.parked.count(nm))
                    continue;
            }
            if (seen.insert(o).second)
                out.push_back(o);
        }
    }
    return out;
}
bool isArtifactActor(Obj o)
{
    if (!o)
        return false;
    for (Obj ao : E().all("Artifact"))
        if (ao == o)
            return true;
    return false;
}
void dropWakeArtifact(Obj o)
{
    if (!VAL(o) || !isArtifactActor(o))
        return;
    E().setHidden(o, false);
    E().setCollision(o, true);
    E().setInteraction(o, true);
    E().setArtifactPhysics(o, true);
    // An XSpawnObjBySID mirror keeps the anomaly-field collision profile and ignores
    // the weapon/projectile trace channel, so peers could not shoot each other's dropped
    // artifacts. Apply the vanilla dropped-artifact profile (physics + block-all-channels).
    E().setArtShootable(o);
    apSilence(S().ap, E().name(o), o, false);
}
// What a retire left behind, for the log: whether the actor outlived its destroy call, whether it is out of the
// scene (gone, or hidden and parked far from where it was), and where it is now.
struct DRetire
{
    bool validAfterDestroy = false;
    bool retired = true;
    bool hasPos = false;
    V3 pos{};
};
static std::string dRetirePos(const DRetire &r)
{
    return r.hasPos ? fmt("%.0f,%.0f,%.0f", r.pos.x, r.pos.y, r.pos.z) : std::string("-");
}
// `destroy` false: hide, switch collision and interaction off and park, without `K2_DestroyActor`. The game
// recreates some containers when they are destroyed, so a copy that keeps coming back is only parked.
static DRetire dropRetireHidden(Obj o, double now, bool destroy = true)
{
    DRetire r;
    if (!VAL(o))
        return r;
    Drop &D = S().drop;
    V3 before{};
    const bool hadPos = E().loc(o, before);
    gHide(o);
    D.done[o] = now;
    if (!isArtifactActor(o))
    {
        if (destroy)
            E().destroyActor(o);
        r.validAfterDestroy = VAL(o);
        // GSC item containers are Blueprint-managed and can ignore `K2_DestroyActor()`. Cancelling
        // collision and interaction alone left their child meshes rendered on the floor: visible,
        // uninteractable ghosts after the other player already took the item. Force the visuals
        // off and park the survivor out of the scene.
        if (r.validAfterDestroy)
            E().retireGroundActor(o);
    }
    else
    {
        std::string nm = E().name(o);
        S().ap.retiredMirrors.insert(nm);
        const double parkOffset = std::max(50000.0, apDetSuppressRad(S().ap));
        V3 orig{};
        const bool destroyed = apRetireActor(S().ap, nm, o, parkOffset, &orig);
        if (!destroyed && (std::fabs(orig.x) + std::fabs(orig.y) >= 1000))
        {
            auto it = D.parked.find(nm);
            if (it != D.parked.end())
                orig = it->second.origPos;
            D.parked[nm] = AuthParked{o, orig};
            D.parkedObjs.insert(o);
        }
        r.validAfterDestroy = VAL(o);
    }
    if (VAL(o))
    {
        bool hid = false;
        r.hasPos = E().loc(o, r.pos);
        const bool parked =
            !r.hasPos || std::fabs(r.pos.x) + std::fabs(r.pos.y) < 1000 || (hadPos && r.pos.z < before.z - 1000.0);
        r.retired = E().hidden(o, hid) && hid && parked;
    }
    return r;
}
std::string dKey(Obj o)
{
    return fmt("%llu|%s", (unsigned long long)E().addr(o), E().name(o).c_str());
}
std::string dStOk(const std::string &s)
{
    std::vector<s2x_is::IState> v;
    return s2x_is::decList(s, v) ? s : std::string();
}
std::string dropState(Obj pw, Obj ground, const std::string &sid, long long n)
{
    if (!isOn())
        return "";
    Drop &D = S().drop;
    bool ok = false;
    auto g = s2x_is::ofSid(s2x_is::expand(isRead(ground, InvWhere::Ground, ok), true), sid);
    std::vector<s2x_is::IState> r;
    InvWhere src = InvWhere::Ground;
    if (ok && !g.empty())
        r = g;
    else
    {
        src = InvWhere::Pawn;
        auto now = isRead(pw, InvWhere::Pawn, ok, false);
        if (!ok)
            return "";
        std::set<uint32_t> have;
        for (auto &i : now)
            have.insert(i.uid);
        for (auto it = D.binst.begin(); it != D.binst.end() && (long long)r.size() < n;)
        {
            if (it->second.st.sid != sid || have.count(it->first))
            {
                ++it;
                continue;
            }
            r.push_back(it->second.st);
            it = D.binst.erase(it);
        }
    }
    if ((long long)r.size() > n)
        r.resize((size_t)n);
    std::string e = isEnc(r, "drop");
    if (!e.empty())
        LOG(fmt("drop.state where=%s sid=%s state=%s", inv_where_name(src), sid.c_str(), lf_q(isShow(r)).c_str()));
    return e;
}
void dropIset(DLoc &L)
{
    if (L.iset || L.st.empty() || !isOn() || !VAL(L.o))
    {
        L.iset = true;
        return;
    }
    std::vector<s2x_is::IState> want;
    if (!s2x_is::decList(L.st, want) || want.empty())
    {
        L.iset = true;
        return;
    }
    bool ok = false;
    auto hv = isRead(L.o, InvWhere::Ground, ok);
    if (!ok)
        return;
    L.iset = true;
    std::vector<std::string> lg;
    s2x_is::Plan p = s2x_is::plan(want, hv);
    for (auto &a : p.apply)
    {
        bool r = E().natApplyI(hv[(size_t)a.first].uid, a.second);
        lg.push_back("={" + s2x_is::show(hv[(size_t)a.first].st) + "}->{" + s2x_is::show(a.second) + "}" +
                     (r ? "" : "(err)"));
    }
    LOG(fmt("drop.mirror_state where=%s id=%s exact=%d ops=%s", inv_where_name(InvWhere::Ground), L.id.c_str(),
            p.keep.size() == want.size() ? 1 : 0, lf_q(join(lg, " ")).c_str()));
    dropWakeArtifact(L.o);
}
std::vector<s2x_is::Inst> dNew(Obj pw, const DClaim &C, bool &ok)
{
    std::vector<s2x_is::Inst> r;
    auto v = isRead(pw, InvWhere::Pawn, ok);
    if (!ok)
        return r;
    for (auto &i : v)
        if (i.st.sid == C.sid && !C.before.count(i.uid))
            r.push_back(i);
    return r;
}

bool dFar(Obj o, V3 &q)
{
    return E().loc(o, q) && std::fabs(q.x) + std::fabs(q.y) > 1000;
}
double dDist(const V3 &a, const V3 &b)
{
    return std::sqrt(sq(a.x - b.x) + sq(a.y - b.y) + sq(a.z - b.z));
}
bool dCount(Obj pw, const std::string &sid, long long &n)
{
    n = 0;
    return VAL(pw) && E().invReadable(pw) && E().count(pw, sid, n);
}
bool dCountR(Obj pw, const std::string &sid, long long &n, bool readable)
{
    n = 0;
    return readable && E().count(pw, sid, n);
}
long long dWornN(const std::map<std::string, long long> &w, const std::string &sid)
{
    auto it = w.find(sid);
    return it == w.end() ? 0 : it->second;
}
const DEnt *dEnt(const std::string &id)
{
    for (auto &e : S().drop.ents)
        if (e.id == id)
            return &e;
    return nullptr;
}
const DTake *dTake(const std::string &id)
{
    for (auto &t : S().drop.takes)
        if (t.id == id)
            return &t;
    return nullptr;
}
// Registry size limit. A bare #IDS entry is about 80 bytes, but entries that carry an item state (weapons with
// attachments) run to several hundred: a registry of 60-100 live drops measured about 27 KB, so a full one is
// ~70 KB, sent in fragments. The snapshot is only rebuilt when the registry changes (moved items are published as
// #IDM rows and folded into the snapshot once they settle), so the size costs a keyframe, not a stream. The limit
// has to hold a whole inventory dropped at once (117 drops measured live), hence the default well above one pack's
// worth of stacks.
static long long dropCap()
{
    return FI("idropmax", 200);
}
// The registry hit its limit. A live drop a peer can see must not vanish, so only an entry beyond spawn range of
// every known player position may go (the farthest first); npos when no entry qualifies and the newcomer is refused.
// Player positions known to the host: its own pawn and, per remote owner, that owner's newest drop.
static size_t dropEvictPick(const Drop &D, const std::string &keepId)
{
    std::vector<V3> anchors;
    V3 pp;
    Obj pw = E().pawn();
    if (VAL(pw) && E().loc(pw, pp))
        anchors.push_back(pp);
    std::map<int, V3> newest;
    for (const auto &e : D.ents)
        if (e.owner > 0)
            newest[e.owner] = V3{e.x, e.y, e.z};
    for (const auto &kv : newest)
        anchors.push_back(kv.second);
    if (anchors.empty())
        return std::string::npos;
    const double rng = F("idropspawn", 4000);
    size_t best = std::string::npos;
    double bestD = rng;
    for (size_t i = 0; i < D.ents.size(); ++i)
    {
        const DEnt &e = D.ents[i];
        if (e.id == keepId)
            continue;
        double dmin = 1e30;
        for (const V3 &a : anchors)
            dmin = std::min(dmin, dDist(V3{e.x, e.y, e.z}, a));
        if (dmin > bestD)
        {
            bestD = dmin;
            best = i;
        }
    }
    return best;
}
std::string dropHostAdd(int owner, long long seq, const std::string &tok, const std::string &sid,
                        const std::string &mesh, long long n, double x, double y, double z, const std::string &st)
{
    Drop &D = S().drop;
    std::string id = tok + "." + lld(seq);
    if (dEnt(id))
        return id;
    DEnt e;
    e.id = id;
    e.owner = owner;
    e.seq = seq;
    e.sid = sid;
    e.mesh = mesh;
    e.n = n;
    e.x = x;
    e.y = y;
    e.z = z;
    e.st = st;
    e.t = NOW();
    if (auto g = E().gameSecs())
        e.gs = *g;
    D.ents.push_back(e);
    D.ever = true;
    D.nReg += 1;
    LOG(fmt("drop.reg_add id=%s pid=%d sid=%s n=%lld mesh=%s pos=%.0f,%.0f,%.0f total=%d", id.c_str(), owner,
            sid.c_str(), n, mesh.c_str(), x, y, z, (int)D.ents.size()));
    if (!st.empty())
        LOG("drop.reg_state id=" + id + " state=" + lf_q(st));
    const long long mx = dropCap();
    if ((long long)D.ents.size() >= mx - mx / 6 && NOW() - D.nearCapAt >= 10.0)
    {
        D.nearCapAt = NOW();
        LOGW(fmt("drop.registry_near_cap count=%d cap=%lld", (int)D.ents.size(), mx));
    }
    while ((long long)D.ents.size() > mx)
    {
        const size_t v = dropEvictPick(D, id);
        if (v == std::string::npos)
        {
            // Every entry is still in play: keep what peers show and refuse the newcomer.
            LOGW("drop.reg_drop why=registry_full act=refuse id=" + id);
            for (size_t i = D.ents.size(); i-- > 0;)
                if (D.ents[i].id == id)
                {
                    D.ents.erase(D.ents.begin() + (long)i);
                    break;
                }
            break;
        }
        LOGW("drop.reg_drop why=registry_full act=evict_far id=" + D.ents[v].id);
        D.ents.erase(D.ents.begin() + (long)v);
    }
    return id;
}
void dropClear(const char *why)
{
    Drop &D = S().drop;
    // Dedupe memory belongs to the registry generation it was built for; a reload must not
    // suppress fresh drops, so it clears with the registry on every path.
    D.rseen.clear();
    if (D.loc.empty() && D.ents.empty() && D.pre.empty() && D.cl.empty() && D.takes.empty() && D.parked.empty())
    {
        D.lastBody.clear();
        D.lastRaw.clear();
        D.frameIdrRaw.clear();
        D.frameIdmRaw.clear();
        D.mot.clear();
        return;
    }
    LOG(fmt("drop.clear why=%s local=%d reg=%d claims=%d", lf_q(why).c_str(), (int)D.loc.size(), (int)D.ents.size(),
            (int)D.cl.size()));
    D.loc.clear();
    D.ents.clear();
    D.reloadBf.clear();
    D.pre.clear();
    D.cl.clear();
    D.takes.clear();
    D.kept.clear();
    D.saves.clear();
    D.rbAt = 0;
    D.rbGsOk = false;
    D.known.clear();
    D.winKnown.clear();
    D.rej.clear();
    D.done.clear();
    D.parked.clear();
    D.parkedObjs.clear();
    D.binst.clear();
    D.tbi.clear();
    D.armed = false;
    D.snap = false;
    D.snapEpoch.clear();
    D.snapSeq = 0;
    D.snapSeen = -1;
    D.lastBody.clear();
    D.lastRaw.clear();
    D.frameIdrRaw.clear();
    D.frameIdmRaw.clear();
    D.mot.clear();
    D.ever = false;
}
void dropRegister(DPre &p, double now)
{
    Drop &D = S().drop;
    DLoc L;
    L.seq = ++D.seq;
    L.o = p.o;
    L.mine = true;
    L.sid = p.sid;
    L.mesh = p.mesh;
    L.st = p.st;
    L.iset = true;
    L.n = p.n;
    L.p = p.p;
    L.last = p.p;
    L.born = now;
    L.bindAt = now;
    L.posBase = p.p;
    L.posBaseSet = true;
    if (HOST())
        L.id = dropHostAdd(0, L.seq, "0.0", L.sid, L.mesh, L.n, L.p.x, L.p.y, L.p.z, L.st);
    else
        LOG(fmt("drop.send seq=%lld sid=%s n=%lld mesh=%s pos=%.0f,%.0f,%.0f", L.seq, L.sid.c_str(), L.n,
                L.mesh.c_str(), L.p.x, L.p.y, L.p.z));
    D.loc.push_back(L);
}
// The drop is never larger than what its container holds of the item: the count the pawn lost can include something
// that left another way, and the registry must not invent the difference. The container is read here, after the
// settle wait, because the game fills a new one over a few frames; a read that finds none of the item is ignored.
static void dropCapToContainer(DPre &p)
{
    if (!isOn() || !VAL(p.o))
        return;
    bool ok = false;
    long long held = 0;
    for (const auto &gi : isRead(p.o, InvWhere::Ground, ok, false))
        if (gi.st.sid == p.sid)
            held += std::max<long long>(gi.n, 1);
    if (!ok || held <= 0 || p.n <= held)
        return;
    LOG(fmt("drop.cap sid=%s n=%lld held=%lld", p.sid.c_str(), p.n, held));
    p.n = held;
    std::vector<s2x_is::IState> st;
    if (!p.st.empty() && s2x_is::decList(p.st, st) && (long long)st.size() > held)
    {
        st.resize((size_t)held);
        p.st = s2x_is::encList(st);
    }
}
void dropPre(double now)
{
    Drop &D = S().drop;
    double settle = F("idropsettle", 1.0);
    double maxWait = F("idropmaxwait", 2.5);
    Obj pw = E().pawn();
    for (size_t i = D.pre.size(); i-- > 0;)
    {
        DPre &p = D.pre[i];
        if (VAL(p.o) && isArtifactActor(p.o) && apIsInspectActor(S().ap, p.o, E().name(p.o), pw))
        {
            D.pre.erase(D.pre.begin() + (long)i);
            continue;
        }
        V3 q;
        if (!VAL(p.o) || !E().loc(p.o, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
        {
            LOG(fmt("drop.pre_cancel why=taken_before_settle sid=%s n=%lld", p.sid.c_str(), p.n));
            D.done[p.o] = now;
            D.pre.erase(D.pre.begin() + (long)i);
            continue;
        }
        double deadband = isArtifactActor(p.o) ? 15.0 : 5.0;
        if (dDist(q, p.p) > deadband)
        {
            p.p = q;
            p.since = now;
        }
        if (now - p.since >= settle || now - p.born > maxWait)
        {
            p.p = q;
            dropCapToContainer(p);
            DPre c = p;
            D.pre.erase(D.pre.begin() + (long)i);
            dropRegister(c, now);
        }
    }
}
void dropScan(Obj pw, double now, bool force = false)
{
    Drop &D = S().drop;
    bool open = true;
    if (F("idropui", 1) == 1)
    {
        int state = invWidgetState();
        open = (state == 2);
        if (state != D.wState)
        {
            D.wState = state;
            LOG(fmt("drop.ui_state state=%s", inv_ui_state_name(state)));
        }
    }
    if (open)
    {
        if (!D.wasOpen)
        {
            D.wasOpen = true;
            D.armed = false;
            D.winKnown.clear();
            D.scanAt = -1e9;
            if (now - D.lastOpen >= F("idropidle", 60))
            {
                D.known.clear();
                D.rej.clear();
                D.base.clear();
                D.binst.clear();
                D.baseAt = -1e9;
            }
        }
        D.lastOpen = now;
    }
    else
        D.wasOpen = false;
    if (!(open || now - D.lastOpen < F("idropwin", 6)))
    {
        if (now - D.lastOpen >= F("idropidle", 60))
            D.armed = false;
        return;
    }
    std::map<std::string, long long> wn;
    bool wornOk = wornCounts(pw, wn);
    if (open && wornOk && now - D.baseAt >= F("idropbase", 1.5))
    {
        D.baseAt = now;
        Counts base;
        bool natBase = false;
        if (isOn())
        {
            auto insts = isRead(pw, InvWhere::Pawn, natBase, false);
            if (natBase)
            {
                for (const auto &i : insts)
                    if (!i.st.sid.empty() && i.n > 0)
                        base[i.st.sid] += i.n;
            }
        }
        if (!natBase)
            base = countAll(pw);
        for (auto &kv : wn)
            base[kv.first] += kv.second;
        for (auto &kv : base)
        {
            long long &b = D.base[kv.first];
            if (kv.second > b)
                b = kv.second;
        }
        if (isOn())
        {
            bool ok = false;
            for (auto &i : isRead(pw, InvWhere::Pawn, ok, true))
                if (!i.st.plain())
                    D.binst[i.uid] = i;
        }
    }
    if (!wornOk)
    {
        if (!D.wornWarn)
        {
            D.wornWarn = true;
            LOGW("drop.worn ok=0 act=pause why=equipped_unreadable");
        }
        return;
    }
    if (D.wornWarn)
    {
        D.wornWarn = false;
        LOG("drop.worn ok=1 act=resume");
    }
    if (!force && now - D.scanAt < F("idropscan", 0.5))
        return;
    D.scanAt = now;
    V3 pp;
    if (!E().loc(pw, pp))
        return;
    double R = F("idropr", 500);
    const double R2 = sq(R);
    struct Cd
    {
        Obj o;
        std::string mesh;
        std::string cls;
        V3 q;
    };
    std::vector<Cd> cds;
    const bool windowStart = !D.armed;
    for (Obj o : dropActors())
    {
        if (!VAL(o))
            continue;
        if (isArtifactActor(o) && apIsInspectActor(S().ap, o, E().name(o), pw))
            continue;
        bool h = false;
        if (E().hidden(o, h) && h)
            continue;
        V3 q;
        if (!E().loc(o, q))
            continue;
        bool far = std::fabs(q.x) + std::fabs(q.y) > 1000;
        if (windowStart)
            D.winKnown.insert(o);
        auto it = D.known.find(o);
        bool was = it != D.known.end() && it->second;
        D.known[o] = far;
        if (!D.armed || !far || was || D.winKnown.count(o) || dropHas(o))
            continue;
        if (sq(q.x - pp.x) + sq(q.y - pp.y) + sq(q.z - pp.z) > R2)
            continue;
        bool spawning = false;
        for (auto &L : D.loc)
            if (L.wait && !L.o && sq(q.x - L.p.x) + sq(q.y - L.p.y) < sq(300))
                spawning = true;
        if (spawning)
            continue;
        cds.push_back(Cd{o, meshOf(o), E().cls(o), q});
    }
    D.armed = true;
    if (cds.empty())
        return;
    struct Pick
    {
        size_t ci;
        std::string sid;
        long long dec, cur;
    };
    auto pickList = [&](size_t ci, const std::vector<std::string> &sids, Pick &best) {
        for (const auto &s : sids)
        {
            if (qs(s))
                continue;
            long long cur = 0;
            if (!dCount(pw, s, cur))
                continue;
            cur += dWornN(wn, s);
            long long dec = g0(D.base, s) - cur;
            if (dec <= 0)
                continue;
            if (dec > best.dec || (dec == best.dec && !best.sid.empty() && apIsFakeSid(best.sid) && !apIsFakeSid(s)))
                best = Pick{ci, s, dec, cur};
        }
    };
    std::vector<Pick> picks;
    for (size_t i = 0; i < cds.size(); ++i)
    {
        bool ok = false;
        if (isOn())
        {
            bool gok = false;
            auto ginst = isRead(cds[i].o, InvWhere::Ground, gok, false);
            if (gok && !ginst.empty())
            {
                Pick best{i, "", 0, 0};
                for (const auto &gi : ginst)
                {
                    const std::string &s = gi.st.sid;
                    if (s.empty() || qs(s) || !s2x_is::sidOk(s))
                        continue;
                    long long cur = 0;
                    if (!dCount(pw, s, cur))
                        continue;
                    cur += dWornN(wn, s);
                    long long dec = g0(D.base, s) - cur;
                    if (dec > best.dec ||
                        (dec > 0 && dec == best.dec && !best.sid.empty() && apIsFakeSid(best.sid) && !apIsFakeSid(s)))
                        best = Pick{i, s, dec, cur};
                }
                if (best.dec > 0)
                {
                    picks.push_back(best);
                    ok = true;
                }
            }
        }
        auto bp = D.bp2s.find(cds[i].cls);
        if (!ok && bp != D.bp2s.end())
        {
            Pick best{i, "", 0, 0};
            pickList(i, bp->second, best);
            if (best.dec > 0)
            {
                picks.push_back(best);
                ok = true;
            }
        }
        auto m = D.m2s.find(cds[i].mesh);
        if (!ok && m != D.m2s.end())
        {
            Pick best{i, "", 0, 0};
            pickList(i, m->second, best);
            if (best.dec > 0)
            {
                picks.push_back(best);
                ok = true;
            }
        }
        if (!ok)
        {
            int &r = D.rej[cds[i].o];
            r += 1;
            if ((bp != D.bp2s.end() || m != D.m2s.end() || isOn()) && r < 6)
                D.known[cds[i].o] = false;
        }
    }
    std::map<std::string, std::vector<size_t>> bySid;
    for (size_t k = 0; k < picks.size(); ++k)
        bySid[picks[k].sid].push_back(k);
    for (auto &kv : bySid)
    {
        long long total = picks[kv.second[0]].dec;
        long long k = (long long)kv.second.size();
        if (total < k)
            k = total;
        for (size_t j = 0; j < kv.second.size(); ++j)
        {
            Pick &pk = picks[kv.second[j]];
            if ((long long)j >= k)
                continue;
            long long n = total / k + ((long long)j < total % k ? 1 : 0);
            Cd &c = cds[pk.ci];
            DPre p;
            p.o = c.o;
            p.sid = pk.sid;
            p.mesh = c.mesh;
            p.n = n;
            p.p = c.q;
            p.since = now;
            p.born = now;
            p.st = dropState(pw, c.o, pk.sid, n);
            D.pre.push_back(p);
            LOG(fmt("drop.seen sid=%s n=%lld mesh=%s pos=%.0f,%.0f,%.0f", p.sid.c_str(), n, p.mesh.c_str(), c.q.x,
                    c.q.y, c.q.z));
        }
        D.base[kv.first] = picks[kv.second[0]].cur;
    }
}
std::string dropTok(int v)
{
    return vTok(v);
}
bool dropParseMoveFields(const std::vector<std::string> &f, double &x, double &y, double &z, Rot3 &rr, bool &hasRr)
{
    if ((f.size() != 6 && f.size() != 9) || f[0] != "M" || f[1].empty())
        return false;
    double cseq = 0;
    if (!fullInt(f[2], cseq) || !fullNum(f[3], x) || !fullNum(f[4], y) || !fullNum(f[5], z))
        return false;
    rr = Rot3{};
    hasRr = false;
    if (f.size() == 9)
    {
        double rp = 0, ry = 0, rrl = 0;
        if (!fullInt(f[6], rp) || !fullInt(f[7], ry) || !fullInt(f[8], rrl))
            return false;
        rr = Rot3{rp * 0.1, ry * 0.1, rrl * 0.1};
        hasRr = true;
    }
    return true;
}
void dropApplyMoveEnt(Drop &D, const std::string &tok, int pid, const std::vector<std::string> &f, double now,
                      bool urgent)
{
    double x = 0, y = 0, z = 0;
    Rot3 rr{};
    bool hasRr = false;
    if (!dropParseMoveFields(f, x, y, z, rr, hasRr))
        return;
    std::string key = tok + ":M:" + f[1] + ":" + f[2];
    if (D.rseen.count(key))
        return;
    D.rseen[key] = now;
    for (auto &e : D.ents)
    {
        if (e.id == f[1])
        {
            e.x = x;
            e.y = y;
            e.z = z;
            e.rot = rr;
            e.hasRot = hasRr;
            e.posSeq += 1;
            e.movePid = pid;
            if (urgent)
                E().ioUrgent("idrop");
            if (now - e.posLogAt >= 0.5)
            {
                e.posLogAt = now;
                LOG(fmt("drop.pos_recv id=%s pid=%d seq=%lld pos=%.0f,%.0f,%.0f", e.id.c_str(), pid, e.posSeq, x, y,
                        z));
            }
            break;
        }
    }
}
void dropIntake(double now)
{
    Drop &D = S().drop;
    auto intake = [&](int v, const char *tag) {
        std::string s;
        if (!PARTV(tag, s, v) || s.empty())
            return;
        std::string tok = dropTok(v);
        int pid = E().viewPid(v);
        for (auto &ent : splitNE(s, '|'))
        {
            auto f = splitAll(ent, ';');
            if ((f.size() == 6 || f.size() == 9) && f[0] == "M")
            {
                if (F("idroppos", 1) == 1)
                    dropApplyMoveEnt(D, tok, pid, f, now, false);
                continue;
            }
            if (f.size() != 7 && f.size() != 8)
                continue;
            std::string key = tok + ":" + f[0];
            if (D.rseen.count(key))
                continue;
            D.rseen[key] = now;
            double seq, n, x, y, z;
            if (!fullInt(f[0], seq) || !s2x_is::sidOk(f[1]) || !fullInt(f[2], n) || !fullNum(f[3], x) ||
                !fullNum(f[4], y) || !fullNum(f[5], z) || !wq(f[6]))
                continue;
            if (n < 1 || n > 100000 || qs(f[1]) || (!isOn() && !D.s2m.count(f[1])))
                continue;
            dropHostAdd(pid, (long long)seq, tok, f[1], f[6], (long long)n, x, y, z,
                        f.size() == 8 ? dStOk(f[7]) : std::string());
        }
    };
    for (int v = 0; v < E().views(); ++v)
    {
        // Rolling M; positions ride unreliable #IDM; legacy #IDR still parsed.
        intake(v, "IDR");
        intake(v, "IDM");
    }
}
void dropClaimsIn(double now)
{
    Drop &D = S().drop;
    for (int v = 0; v < E().views(); ++v)
    {
        std::string s;
        if (!PARTV("IDU", s, v) || s.empty())
            continue;
        std::string tok = dropTok(v);
        int pid = E().viewPid(v);
        for (auto &ent : splitNE(s, '|'))
        {
            auto f = splitAll(ent, ';');
            if (f.size() != 2 || f[1].empty())
                continue;
            std::string key = tok + ":" + f[0];
            if (D.useen.count(key))
                continue;
            D.useen[key] = now;
            const std::string &id = f[1];
            bool okId = true;
            for (char c : id)
                if (!(isD(c) || c == '.'))
                    okId = false;
            if (!okId)
                continue;
            if (pid < 0)
                continue;
            bool found = false;
            for (size_t i = 0; i < D.ents.size(); ++i)
            {
                if (D.ents[i].id != id)
                    continue;
                found = true;
                D.ents.erase(D.ents.begin() + (long)i);
                for (size_t q = D.kept.size(); q-- > 0;)
                    if (D.kept[q].e.id == id)
                        D.kept.erase(D.kept.begin() + (long)q);
                for (size_t q = D.takes.size(); q-- > 0;)
                    if (D.takes[q].id == id)
                        D.takes.erase(D.takes.begin() + (long)q);
                D.takes.push_back(DTake{id, pid, now});
                LOG(fmt("drop.take ok=1 pid=%d id=%s%s", pid, id.c_str(), ST().c_str()));
                break;
            }
            if (!found)
            {
                // A claim must name an entity the host actually registered. Accepting an
                // unknown id would let a client pre-claim a future/dropped-away item and
                // suppress it for everyone.
                const DTake *t = dTake(id);
                if (t && t->pid != pid)
                    LOGW(fmt("drop.take ok=0 why=late pid=%d id=%s winner_pid=%d%s", pid, id.c_str(), t->pid,
                             ST().c_str()));
                else if (!t)
                    LOGW(fmt("drop.take ok=0 why=unknown_id pid=%d id=%s%s", pid, id.c_str(), ST().c_str()));
            }
        }
    }
}
void dropSnapIn()
{
    Drop &D = S().drop;
    std::string s;
    if (E().peerSilent())
    {
        if (nola::diag::enabled() && NOW() - D.silentAt >= 10.0)
        {
            D.silentAt = NOW();
            nola::diag::note("A4|ids|skip", "peer-silent", NOW(),
                             [] { return std::string("drop.snap_skip why=peer_silent") + ST(); });
        }
        return;
    }
    if (!PART("IDS", s) || s.empty())
        return;
    if (D.snap && s == D.lastRaw)
        return;
    std::vector<DEnt> ents;
    std::vector<DTake> takes;
    struct PosMeta
    {
        long long seq = 0;
        int movePid = -1;
        Rot3 rot{};
        bool hasRot = false;
    };
    std::map<std::string, PosMeta> posMeta;
    std::string epoch;
    long long seq = -1;
    bool hasVer = false;
    int bad = 0;
    double now = NOW();
    if (!D.reloadBf.empty() && now - D.reloadBfT > 30.0)
        D.reloadBf.clear();
    if (s != "-")
    {
        for (auto &ent : splitNE(s, '|'))
        {
            auto f = splitAll(ent, ';');
            if (f.size() == 3 && f[0] == "V")
            {
                double v = 0;
                if (!f[1].empty() && fullInt(f[2], v))
                {
                    epoch = f[1];
                    seq = (long long)v;
                    hasVer = true;
                }
                else
                    ++bad;
                continue;
            }
            if ((f.size() == 10 || f.size() == 11) && f[0] == "E")
            {
                double owner, seqE, n, x, y, z;
                if (!fullInt(f[2], owner) || !fullInt(f[3], seqE) || !fullInt(f[5], n) || !fullNum(f[6], x) ||
                    !fullNum(f[7], y) || !fullNum(f[8], z))
                {
                    ++bad;
                    continue;
                }
                if (!allOf(f[4], isW) || !wq(f[9]) || f[1].empty())
                {
                    ++bad;
                    continue;
                }
                DEnt e;
                e.id = f[1];
                e.owner = (int)owner;
                e.seq = (long long)seqE;
                e.sid = f[4];
                e.n = (long long)n;
                e.x = x;
                e.y = y;
                e.z = z;
                e.mesh = f[9];
                if (f.size() == 11)
                    e.st = dStOk(f[10]);
                ents.push_back(e);
            }
            else if ((f.size() == 4 || f.size() == 7) && f[0] == "P")
            {
                double ps = 0, mp = -1;
                if (!f[1].empty() && fullInt(f[2], ps) && fullInt(f[3], mp))
                {
                    PosMeta pm{(long long)ps, (int)mp, Rot3{}, false};
                    if (f.size() == 7)
                    {
                        double rp = 0, ry = 0, rrl = 0;
                        if (fullInt(f[4], rp) && fullInt(f[5], ry) && fullInt(f[6], rrl))
                        {
                            pm.rot = Rot3{rp * 0.1, ry * 0.1, rrl * 0.1};
                            pm.hasRot = true;
                        }
                        else
                        {
                            ++bad;
                            continue;
                        }
                    }
                    posMeta[f[1]] = pm;
                }
                else
                    ++bad;
            }
            else if (f.size() == 3 && f[0] == "T")
            {
                double pid;
                if (!fullInt(f[2], pid) || f[1].empty())
                {
                    ++bad;
                    continue;
                }
                takes.push_back(DTake{f[1], (int)pid, now});
            }
            else
                ++bad;
        }
        for (auto &e : ents)
        {
            auto pm = posMeta.find(e.id);
            if (pm != posMeta.end())
            {
                e.posSeq = pm->second.seq;
                e.movePid = pm->second.movePid;
                e.rot = pm->second.rot;
                e.hasRot = pm->second.hasRot;
            }
            if (!D.snap && !D.ever && (seq > 1 || ents.size() > 1 || now >= 5.0))
                e.bf = true;
            if (!D.reloadBf.empty() && D.reloadBf.count(e.id))
                e.bf = true;
        }
    }
    const auto ver = a4::version_ok(hasVer, epoch, seq, D.snapEpoch, D.snapSeen);
    if (ver == a4::Verdict::missing)
    {
        // Without a version row this is not a current snapshot. Never rebuild
        // drop state from an unversioned frame; wait for the host's next #IDS.
        nola::diag::note("A4|ids|skip", "missing-ver", now, [&] {
            return "drop.snap_skip why=missing_ver len_b=" + std::to_string((int)s.size()) + ST();
        });
        return;
    }
    if (ver == a4::Verdict::stale)
    {
        nola::diag::note("A4|ids|skip", "stale-ver", now, [&] {
            return "drop.snap_skip why=stale_ver seq=" + std::to_string(seq) + " seen=" + std::to_string(D.snapSeen) +
                   " epoch=" + lf_q(epoch) + ST();
        });
        return;
    }
    D.snapEpoch = epoch;
    D.snapSeen = seq;
    if (bad > 0 && nola::diag::enabled())
        nola::diag::note("A4|ids|skip", "bad-entry", now, [&] {
            return "drop.snap_skip why=bad_entry bad=" + std::to_string(bad) +
                   " ents=" + std::to_string((int)ents.size()) + " takes=" + std::to_string((int)takes.size());
        });
    D.ents = ents;
    D.takes = takes;
    D.snap = true;
    D.lastRaw = s;
    nola::diag::note("A4|ids|apply", "applied", now, [&] {
        return "drop.snap_apply act=rebuild seq=" + std::to_string(seq) + " epoch=" + lf_q(epoch) +
               " ents=" + std::to_string((int)ents.size()) + " takes=" + std::to_string((int)takes.size()) + ST();
    });
}
bool dRbOn()
{
    return E().fnum("idroprb", 1) != 0;
}
// A load lands within this many game seconds of the time its save was written.
constexpr double kSaveMarkTolS = 3.0;
constexpr size_t kSaveMarkMax = 32;
// Called when a save is about to be written. While a taken drop is remembered for rollback, the save is noted with
// the remembered drops that lie on the ground, so a later load of it is not mistaken for a load of an older one.
void dropBeforeSave()
{
    Drop &D = S().drop;
    if (D.kept.empty() || !HOST() || !dRbOn() || !E().onGameThread())
        return;
    const double now = NOW();
    if (now - D.saveMarkAt < 1.0)
        return;
    auto gs = E().gameSecs();
    if (!gs)
        return;
    D.saveMarkAt = now;
    DSaveMark m;
    m.gs = *gs;
    for (const auto &k : D.kept)
        if (dEnt(k.e.id))
            m.onGround.insert(k.e.id);
    if (!D.saves.empty() && std::fabs(D.saves.back().gs - m.gs) < 1.0)
        D.saves.pop_back();
    D.saves.push_back(std::move(m));
    if (D.saves.size() > kSaveMarkMax)
        D.saves.erase(D.saves.begin());
}
// The newest save noted at the loaded game time, or null when none was noted there.
static const DSaveMark *dSaveAt(double gt)
{
    const Drop &D = S().drop;
    for (size_t i = D.saves.size(); i-- > 0;)
        if (std::fabs(D.saves[i].gs - gt) <= kSaveMarkTolS)
            return &D.saves[i];
    return nullptr;
}
void dropRollback(double now)
{
    Drop &D = S().drop;
    if (D.rbAt <= 0 || now < D.rbAt)
        return;
    if (!HOST() || !dRbOn() || (D.kept.empty() && D.ents.empty()))
    {
        D.rbAt = 0;
        D.kept.clear();
        return;
    }
    std::optional<double> gt;
    if (D.rbGsOk)
        gt = D.rbGs;
    else
        gt = E().gameSecs();
    if (!gt)
    {
        if (now > D.rbAt + 30)
        {
            D.rbAt = 0;
            D.rbGsOk = false;
        }
        return;
    }
    D.rbAt = 0;
    D.rbGsOk = false;
    int pruned = 0;
    for (size_t i = D.ents.size(); i-- > 0;)
    {
        const DEnt &e = D.ents[i];
        if (e.gs <= 0 || e.gs <= *gt)
            continue;
        std::string did = e.id;
        int downer = e.owner;
        double dgs = e.gs;
        D.ents.erase(D.ents.begin() + (long)i);
        D.takes.push_back(DTake{did, 0, now});
        D.fail.erase(did);
        for (size_t j = D.cl.size(); j-- > 0;)
            if (D.cl[j].id == did)
                D.cl.erase(D.cl.begin() + (long)j);
        ++pruned;
        LOG(fmt("drop.rb_prune id=%s pid=%d gt_s=%.0f drop_gt_s=%.0f", did.c_str(), downer, *gt, dgs));
    }
    if (pruned)
        LOG(fmt("drop.rb_prune_sum n=%d", pruned));
    int back = 0;
    for (auto &k : D.kept)
    {
        if (k.restored)
        {
            if (*gt < k.gs)
                continue;
            // A save written after the drop came back, while it still lay on the ground, holds the item: it is a
            // live drop again, not a take to replay.
            if (const DSaveMark *m = dSaveAt(*gt); m && m->onGround.count(k.e.id))
            {
                k.restored = false;
                k.gs = 0;
                LOG(fmt("drop.rb_keep id=%s gt_s=%.0f", k.e.id.c_str(), *gt));
                continue;
            }
            bool removed = false;
            for (size_t i = D.ents.size(); i-- > 0;)
                if (D.ents[i].id == k.e.id)
                {
                    D.ents.erase(D.ents.begin() + (long)i);
                    removed = true;
                }
            k.restored = false;
            if (removed)
            {
                D.takes.push_back(DTake{k.e.id, 0, now});
                LOG(fmt("drop.rb_reapply id=%s gt_s=%.0f take_gt_s=%.0f", k.e.id.c_str(), *gt, k.gs));
            }
            continue;
        }
        if (k.gs <= *gt)
            continue;
        if (k.e.gs > 0 && k.e.gs > *gt)
            continue;
        const DTake *t = dTake(k.e.id);
        if (dEnt(k.e.id) || (t && t->pid != 0))
            continue;
        for (size_t i = D.takes.size(); i-- > 0;)
            if (D.takes[i].id == k.e.id)
                D.takes.erase(D.takes.begin() + (long)i);
        for (size_t i = D.cl.size(); i-- > 0;)
            if (D.cl[i].id == k.e.id)
                D.cl.erase(D.cl.begin() + (long)i);
        D.fail.erase(k.e.id);
        DEnt e = k.e;
        e.t = now;
        D.ents.push_back(e);
        k.restored = true;
        ++back;
        LOG(fmt("drop.rb_restore id=%s gt_s=%.0f take_gt_s=%.0f", e.id.c_str(), *gt, k.gs));
    }
    if (back)
        LOG(fmt("drop.rb_restore_sum n=%d", back));
}
static bool hostCommitClaim(Drop &D, DClaim &C, double now)
{
    bool had = false;
    for (size_t i = 0; i < D.ents.size(); ++i)
        if (D.ents[i].id == C.id)
        {
            auto gs = E().gameSecs();
            for (size_t q = D.kept.size(); q-- > 0;)
                if (D.kept[q].e.id == C.id)
                    D.kept.erase(D.kept.begin() + (long)q);
            if (dRbOn() && gs)
            {
                D.kept.push_back(DKept{D.ents[i], *gs});
                while (D.kept.size() > 64)
                    D.kept.erase(D.kept.begin());
            }
            D.ents.erase(D.ents.begin() + (long)i);
            had = true;
            break;
        }
    if (had)
    {
        D.takes.push_back(DTake{C.id, 0, now});
        C.verdict = 1;
        LOG(fmt("drop.claim_host ok=1 id=%s%s", C.id.c_str(), ST().c_str()));
        return true;
    }
    C.verdict = -1;
    LOGW(fmt("drop.claim_host ok=0 why=already_gone act=undo id=%s", C.id.c_str()));
    return false;
}
static void hostClaimWaitTick(Obj pw, double now)
{
    if (!HOST() || F("idropclaimwait", 1) != 1)
        return;
    Drop &D = S().drop;
    if (D.cl.empty())
        return;
    std::map<std::string, long long> wn;
    const bool wornOk = wornCounts(pw, wn);
    const double waitS = F("idropclaimwait_s", 2.0);
    for (size_t i = D.cl.size(); i-- > 0;)
    {
        DClaim &C = D.cl[i];
        if (!C.hostPend || C.done || C.verdict != 0)
            continue;
        long long cur = 0;
        if (dCount(pw, C.sid, cur))
        {
            if (wornOk)
                cur += dWornN(wn, C.sid);
            if (cur > C.peak)
                C.peak = cur;
        }
        if (const DTake *tk = dTake(C.id))
        {
            C.hostPend = false;
            C.verdict = (tk->pid == E().myPid()) ? 1 : -1;
            LOG(fmt("drop.claim_host ok=%d why=remote_won id=%s", C.verdict > 0 ? 1 : 0, C.id.c_str()));
            continue;
        }
        if (C.peak > C.base)
        {
            C.hostPend = false;
            hostCommitClaim(D, C, now);
            continue;
        }
        if (now - C.t >= waitS)
        {
            LOGW(fmt("drop.claim_host ok=0 why=false_vanish act=respawn id=%s wait_s=%.1f", C.id.c_str(), waitS));
            D.cl.erase(D.cl.begin() + (long)i);
        }
    }
}
void dropClaim(DLoc &L, double now)
{
    Drop &D = S().drop;
    DClaim C;
    C.id = L.id;
    C.sid = L.sid;
    C.st = L.st;
    C.n = L.n;
    C.t = now;
    auto bi = D.tbi.find(L.sid);
    if (bi != D.tbi.end())
    {
        C.before = bi->second;
        C.hasBefore = true;
    }
    Obj pw = E().pawn();
    std::map<std::string, long long> wn;
    const bool wornOk = wornCounts(pw, wn);
    auto tb = D.tb.find(L.sid);
    if (tb != D.tb.end())
    {
        C.base = tb->second;
        C.baseKnown = true;
    }
    else
    {
        long long cur = 0;
        dCount(pw, L.sid, cur);
        if (wornOk)
            cur += dWornN(wn, L.sid);
        C.base = cur - L.n;
    }
    {
        long long pc = 0;
        if (dCount(pw, L.sid, pc) && wornOk)
            pc += dWornN(wn, L.sid);
        C.peak = std::max(C.base, pc);
    }
    if (HOST())
    {
        if (F("idropclaimwait", 1) == 1 && C.baseKnown && C.peak <= C.base)
        {
            C.hostPend = true;
            C.verdict = 0;
            LOG(fmt("drop.claim_host act=wait id=%s base=%lld peak=%lld", C.id.c_str(), C.base, C.peak));
        }
        else
        {
            hostCommitClaim(D, C, now);
        }
    }
    else
    {
        C.cseq = ++D.cseq;
        LOG(fmt("drop.claim_req id=%s seq=%lld", C.id.c_str(), C.cseq));
    }
    D.cl.push_back(C);
}
bool dropClaimPending(double x, double y, double z, const std::string &mesh, Obj actor, const std::string &dkey,
                      double now)
{
    if (!g_st || !FON("idrop"))
        return false;
    Drop &D = S().drop;
    if (D.loc.empty())
        return false;
    size_t bestIdx = D.loc.size();
    double bestD = 0;
    bool bestExactMesh = false;
    const V3 pos{x, y, z};
    for (size_t i = 0; i < D.loc.size(); ++i)
    {
        const DLoc &L = D.loc[i];
        if (!L.wait || L.o || L.gone || L.id.empty())
            continue;
        if (!dkey.empty() && L.before.count(dkey))
            continue;
        if (!L.mesh.empty() && !sameMesh(L.mesh, mesh))
            continue;
        double dxy = std::sqrt(sq(x - L.p.x) + sq(y - L.p.y));
        double d3 = dDist(pos, L.p);
        if (dxy > 250.0 || d3 > 300.0)
            continue;
        bool exactMesh = !L.mesh.empty() && sameMesh(L.mesh, mesh);
        if (bestIdx == D.loc.size() || (exactMesh && !bestExactMesh) || (exactMesh == bestExactMesh && d3 < bestD))
        {
            bestIdx = i;
            bestD = d3;
            bestExactMesh = exactMesh;
        }
    }
    if (bestIdx == D.loc.size())
        return false;
    DLoc L = D.loc[bestIdx];
    dropClaim(L, now);
    D.loc.erase(D.loc.begin() + (long)bestIdx);
    if (actor)
        D.done[actor] = now;
    LOG(fmt("drop.claim_pending id=%s mesh=%s dist_cm=%.0f", L.id.c_str(), mesh.c_str(), bestD));
    return true;
}
bool dClaimHas(const std::string &id)
{
    for (auto &c : S().drop.cl)
        if (c.id == id)
            return true;
    return false;
}
void dropGone(Obj pw, double now)
{
    Drop &D = S().drop;
    if (D.loc.empty())
        return;
    V3 pp;
    bool hp = E().loc(pw, pp);
    double nearR = F("idropnear", 600);
    for (size_t i = D.loc.size(); i-- > 0;)
    {
        DLoc &L = D.loc[i];
        if (L.gone)
        {
            if (!L.id.empty())
            {
                dropClaim(L, now);
                D.loc.erase(D.loc.begin() + (long)i);
            }
            else if (now - L.born > 20)
            {
                LOGW(fmt("drop.gone_giveup why=no_host_id seq=%lld", L.seq));
                D.loc.erase(D.loc.begin() + (long)i);
            }
            continue;
        }
        if (!L.o)
            continue;
        bool gone = false;
        V3 q;
        if (!VAL(L.o))
            gone = true;
        else if (E().loc(L.o, q))
        {
            if (std::fabs(q.x) + std::fabs(q.y) < 1000)
                gone = true;
            else
                L.last = q;
        }
        if (!gone)
            continue;
        Obj o = L.o;
        D.done[o] = now;
        L.o = 0;
        L.wait = false;
        bool near = hp && dDist(pp, L.last) < nearR;
        if (!near)
        {
            L.tries = 0;
            L.nextT = now + 2;
            L.left = true;
            L.leftAt = now;
            LOG(fmt("drop.stream_out id=%s act=respawn", L.id.c_str()));
            if (L.mine && L.id.empty())
                D.loc.erase(D.loc.begin() + (long)i);
            continue;
        }
        if (L.id.empty())
        {
            L.gone = true;
            continue;
        }
        dropClaim(L, now);
        D.loc.erase(D.loc.begin() + (long)i);
    }
}
// One line with what keeps a bound container out of sight: hidden, collision, physics, its height and the local
// pawn's foot height. Property reads only. Written at the bind and a second later, so a container that was seen
// and then hidden, parked or dropped through the floor shows in the log.
static void dropVisLog(const DLoc &L, const char *act)
{
    DropVis v;
    if (!VAL(L.o) || !E().dropVis(L.o, E().pawn(), v))
        return;
    const std::string line =
        fmt("drop.vis act=%s id=%s actor=%s hidden=%d collision=%d phys=%d z=%.0f floor_z=%.0f", act, L.id.c_str(),
            E().name(L.o).c_str(), v.hidden, v.collision, v.phys, v.hasZ ? v.z : 0.0, v.floorZ);
    // Only a container that is hidden, has no collision or sits well below the ground is worth an Info line.
    if (v.hidden == 1 || v.collision == 0 || (v.hasZ && v.z < v.floorZ - 300.0))
        LOG(line);
    else
        LOGD(line);
}
bool dropBind(DLoc &L, DropBindDiag *diag = nullptr)
{
    Drop &D = S().drop;
    Obj found = 0;
    double bd = 0;
    bool foundMesh = false;
    auto bpIt = D.s2bp.find(L.sid);
    const std::vector<Obj> actors = dropActors();
    if (diag)
        diag->nCand = (int)actors.size();
    auto rej = [&](double d, const std::string &m) {
        if (!diag || (diag->bestDist >= 0 && d >= diag->bestDist))
            return;
        diag->bestDist = d;
        diag->bestMesh = m;
    };
    for (Obj o : actors)
    {
        if (!VAL(o) || dropHas(o) || D.done.count(o))
            continue;
        bool h = false;
        if (E().hidden(o, h) && h)
            continue;
        V3 q;
        if (!dFar(o, q))
            continue;
        if (L.before.count(dKey(o)))
        {
            if (diag)
                ++diag->nBefore;
            continue;
        }
        double d = std::sqrt(sq(q.x - L.p.x) + sq(q.y - L.p.y));
        if (d > 250)
        {
            if (diag)
            {
                ++diag->nDistRej;
                rej(d, meshOf(o));
            }
            continue;
        }
        std::string gotMesh = meshOf(o);
        const bool knownWant = !L.mesh.empty();
        const bool knownGot = !gotMesh.empty() && gotMesh != "?";
        // A static mesh identifies the dropped item, so a known different mesh belongs to some other
        // ground actor. Binding it would steal that actor (an armor suit's mesh consumed by a
        // consumable drop, leaving the wrong item retired/duplicated), so only mesh strings that
        // agree -- or a side without a mesh to compare -- may bind.
        if (knownWant && knownGot && !sameMesh(gotMesh, L.mesh))
        {
            if (diag)
            {
                ++diag->nMeshRej;
                rej(d, gotMesh);
            }
            continue;
        }
        bool bpMatch = (bpIt != D.s2bp.end() && !bpIt->second.empty() && E().cls(o) == bpIt->second);
        bool mMatch = bpMatch || (knownWant && sameMesh(gotMesh, L.mesh));
        if (found)
        {
            if (foundMesh && !mMatch)
                continue;
            if (foundMesh == mMatch && d >= bd)
                continue;
        }
        found = o;
        bd = d;
        foundMesh = mMatch;
    }
    if (!found)
        return false;
    L.o = found;
    L.wait = false;
    L.left = false;
    L.leftAt = 0.0;
    L.bf = false;
    L.before.clear();
    L.bindAt = NOW();
    L.posBaseSet = false;
    L.rebaseAfterSuppress = false;
    L.hasRot = false;
    L.hasVisRot = false;
    L.suppressMoveUntil = -1e9;
    L.sentPosSeq = 0;
    V3 q;
    if (E().loc(found, q))
        L.last = q;
    std::string m = meshOf(found);
    LOG(fmt("drop.bind id=%s actor=%s mesh=%s mesh_match=%d dist_cm=%.0f", L.id.c_str(), E().name(found).c_str(),
            m.c_str(), sameMesh(m, L.mesh) ? 1 : 0, bd));
    dropWakeArtifact(found);
    dropIset(L);
    dropVisLog(L, "bind");
    L.visAt = L.bindAt + 1.0;
    return true;
}
bool dropAdopt(DLoc &L)
{
    Drop &D = S().drop;
    Obj found = 0;
    double bd = 0;
    V3 bq{};
    auto bpIt = D.s2bp.find(L.sid);
    for (Obj o : dropActors())
    {
        if (!VAL(o) || dropHas(o) || D.done.count(o))
            continue;
        bool h = false;
        if (E().hidden(o, h) && h)
            continue;
        V3 q;
        if (!dFar(o, q))
            continue;
        double d = dDist(q, L.p);
        if (d > 150.0 || (found && d >= bd))
            continue;
        std::string m = meshOf(o);
        bool bpMatch = (bpIt != D.s2bp.end() && !bpIt->second.empty() && E().cls(o) == bpIt->second);
        if (!bpMatch && !L.mesh.empty() && !sameMesh(m, L.mesh))
            continue;
        if (isOn())
        {
            bool ok = false;
            auto hv = isRead(o, InvWhere::Ground, ok, false);
            if (ok && !hv.empty())
            {
                bool sidMatch = false;
                for (const auto &inst : hv)
                    if (inst.st.sid == L.sid)
                    {
                        sidMatch = true;
                        break;
                    }
                if (!sidMatch)
                    continue;
            }
            else if (L.mesh.empty() && !bpMatch)
                continue;
        }
        else if (L.mesh.empty() && !bpMatch)
            continue;
        found = o;
        bd = d;
        bq = q;
    }
    if (!found)
        return false;
    L.o = found;
    L.wait = false;
    L.left = false;
    L.leftAt = 0.0;
    L.bf = false;
    L.before.clear();
    L.last = bq;
    L.bindAt = NOW();
    L.posBaseSet = false;
    L.rebaseAfterSuppress = false;
    L.hasRot = false;
    L.hasVisRot = false;
    L.suppressMoveUntil = -1e9;
    L.sentPosSeq = 0;
    L.tries = 0;
    D.known[found] = true;
    LOG(fmt("drop.adopt id=%s actor=%s mesh=%s dist_cm=%.0f", L.id.c_str(), E().name(found).c_str(),
            meshOf(found).c_str(), bd));
    dropWakeArtifact(found);
    dropIset(L);
    return true;
}
// Publishes one position change of a drop this peer simulates: the host writes it into its registry, a client
// queues it on #IDM for the host.
static void dropPosCommit(Drop &D, DLoc &L, const V3 &q, bool hasQr, const Rot3 &qr, double now, bool finalLog, int me)
{
    L.p = q;
    L.posBase = q;
    if (hasQr)
    {
        L.rot = qr;
        L.hasRot = true;
    }
    L.posSendAt = now;
    L.moveSince = 0;
    L.posSeq += 1;
    dropmot::noteSend(D.mot.loc[L.id], now);
    const bool doLog = finalLog || (now - L.posLogAt >= 0.5);
    if (doLog)
        L.posLogAt = now;
    if (HOST())
    {
        for (auto &e : D.ents)
        {
            if (e.id == L.id)
            {
                e.x = q.x;
                e.y = q.y;
                e.z = q.z;
                if (hasQr)
                {
                    e.rot = qr;
                    e.hasRot = true;
                }
                e.posSeq += 1;
                e.movePid = me;
                L.appliedPosSeq = e.posSeq;
                L.sentPosSeq = L.posSeq;
                E().ioUrgent("idrop");
                if (doLog)
                    LOG(fmt("drop.pos_update id=%s seq=%lld pid=%d pos=%.0f,%.0f,%.0f", L.id.c_str(), e.posSeq, me, q.x,
                            q.y, q.z));
                break;
            }
        }
    }
    else
    {
        L.movePos = q;
        if (hasQr)
        {
            L.moveRot = qr;
            L.hasRot = true;
        }
        L.movePending = true;
        L.moveSendT = now;
        E().ioUrgent("idrop");
        if (doLog)
            LOG(fmt("drop.pos_send id=%s seq=%lld pos=%.0f,%.0f,%.0f", L.id.c_str(), L.posSeq, q.x, q.y, q.z));
    }
}
// A drop that dropped through the map goes back to its last rest point with physics off. The guard repeats a few
// times when the item falls again; after that the drop is left alone and sends nothing more.
static void dropFallRestore(Drop &D, DLoc &L, dropmot::Motion &M, const V3 &q, bool hasQr, const Rot3 &qr, double now,
                            int me)
{
    constexpr int kMaxRestores = 3;
    if (M.restores >= kMaxRestores)
    {
        if (M.restores == kMaxRestores)
        {
            M.restores += 1;
            LOGW(fmt("drop.fall_giveup id=%s z=%.0f rest_z=%.0f", L.id.c_str(), q.z, M.restZ));
        }
        return;
    }
    M.restores += 1;
    const V3 to{M.restX, M.restY, M.restZ};
    LOG(fmt("drop.fall_restore id=%s from_z=%.0f to_z=%.0f n=%d", L.id.c_str(), q.z, to.z, M.restores));
    E().setLoc(L.o, to);
    E().setPhysSim(L.o, false);
    L.rolling = false;
    dropmot::noteMoving(M);
    dropPosCommit(D, L, to, hasQr, qr, now, true, me);
}
void dropPosTx(double now, bool fromFrame)
{
    Drop &D = S().drop;
    const int me = E().myPid();
    const bool frameActive = (D.lastFrameAt >= 0.0 && now - D.lastFrameAt < 0.5);
    const double fallCm = F("idropfall", 1500);
    const double slideAfter = F("idropslide", 10);
    const double slideGap = F("idropslidegap", 0.5);
    for (auto &L : D.loc)
    {
        if (frameActive && L.rolling != fromFrame && !L.rebaseAfterSuppress)
            continue; // frame owns active rolls (25 Hz); T100 only wakes rest items
        if (!L.o || !VAL(L.o) || L.id.empty() || L.bindAt < 0 || now - L.bindAt < 0.2 || now < L.suppressMoveUntil)
            continue;
        const DEnt *eCur = dEnt(L.id);
        V3 q;
        if (!E().loc(L.o, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
            continue;
        Rot3 qr{};
        const bool hasQr = E().rot(L.o, qr);
        dropmot::Motion &M = D.mot.loc[L.id];
        dropmot::bind(M, L.bindAt, q.x, q.y, q.z);
        if (dropmot::fell(M, q.z, fallCm))
        {
            dropFallRestore(D, L, M, q, hasQr, qr, now, me);
            continue;
        }
        if (L.rebaseAfterSuppress)
        {
            L.posBase = q;
            L.posBaseSet = true;
            if (hasQr)
            {
                L.rot = qr;
                L.hasRot = true;
            }
            L.rebaseAfterSuppress = false;
            continue;
        }
        if (!L.posBaseSet)
        {
            const DEnt *e0 = eCur;
            const double xyDrift = e0 ? std::hypot(q.x - e0->x, q.y - e0->y) : 0.0;
            if (e0 && xyDrift > 30.0)
            {
                L.posBase = V3{e0->x, e0->y, q.z};
                L.posBaseSet = true;
                if (hasQr)
                {
                    L.rot = e0->hasRot ? e0->rot : qr;
                    L.hasRot = true;
                }
            }
            else
            {
                L.posBase = q;
                L.posBaseSet = true;
                if (hasQr)
                {
                    L.rot = qr;
                    L.hasRot = true;
                }
                continue;
            }
        }
        const double moved = dDist(q, L.posBase);
        const double rotMoved = (hasQr && L.hasRot) ? rotAngleDeg(qr, L.rot) : 0.0;
        const bool settledFinal = (L.rolling && now - L.lastRollAt >= 0.4 && (moved > 0.5 || rotMoved > 1.0));
        if (moved <= (L.rolling ? 1.0 : 3.0) && rotMoved <= (L.rolling ? 2.0 : 5.0) && !settledFinal)
        {
            if (L.rolling && now - L.lastRollAt >= 0.4)
                L.rolling = false;
            dropmot::noteStill(M, now, q.x, q.y, q.z);
            continue;
        }
        dropmot::noteMoving(M);
        // A drop that has been moving for a long time is sliding or jittering: every update, the settle one
        // included, waits for the capped gap.
        const double baseGap = frameActive ? 0.04 : 0.08;
        const double gap = dropmot::sendGap(M, now, baseGap, slideAfter, slideGap);
        if ((!settledFinal || gap > baseGap) && now - L.posSendAt < gap)
            continue;
        const bool finalLog = settledFinal;
        if (settledFinal)
            L.rolling = false;
        else
        {
            L.rolling = true;
            L.lastRollAt = now;
        }
        dropPosCommit(D, L, q, hasQr, qr, now, finalLog, me);
    }
    if (D.mot.loc.size() > D.loc.size())
    {
        for (auto it = D.mot.loc.begin(); it != D.mot.loc.end();)
        {
            bool live = false;
            for (auto &L : D.loc)
                if (L.id == it->first)
                {
                    live = true;
                    break;
                }
            it = live ? std::next(it) : D.mot.loc.erase(it);
        }
    }
}
void dropApplyPosTargets(double now)
{
    Drop &D = S().drop;
    if (F("idroppos", 1) != 1)
        return;
    const int me = E().myPid();
    const bool frameActive = (D.lastFrameAt >= 0.0 && now - D.lastFrameAt < 0.5);
    for (auto &L : D.loc)
    {
        if (L.id.empty())
            continue;
        const DEnt *e = dEnt(L.id);
        if (!e || e->posSeq <= L.appliedPosSeq)
            continue;
        L.appliedPosSeq = e->posSeq;
        V3 tgt{e->x, e->y, e->z};
        const bool selfEcho = (e->movePid == me && L.sentPosSeq > 0);
        if (selfEcho)
        {
            if (L.posSeq <= L.sentPosSeq && dDist(tgt, L.movePos) <= 2.0)
                L.movePending = false;
            continue;
        }
        L.sentPosSeq = 0;
        L.p = tgt;
        L.posBase = tgt;
        L.posBaseSet = true;
        {
            auto mit = D.mot.loc.find(L.id);
            if (mit != D.mot.loc.end() && mit->second.bindAt == L.bindAt &&
                !dropmot::fell(mit->second, tgt.z, F("idropfall", 1500)))
                dropmot::setRest(mit->second, tgt.x, tgt.y, tgt.z);
        }
        L.rebaseAfterSuppress = false;
        if (e->hasRot)
        {
            L.rot = e->rot;
            L.hasRot = true;
        }
        L.movePending = false;
        L.moveSince = 0;
        if (L.o && VAL(L.o))
        {
            V3 cur;
            const bool hasCur = E().loc(L.o, cur);
            const double dist = hasCur ? dDist(cur, tgt) : 9999.0;
            const bool rotMoved = e->hasRot && (!L.hasVisRot || rotAngleDeg(L.visRot, e->rot) > 2.0);
            if (e->movePid != me || dist > 15.0 || rotMoved)
            {
                L.suppressMoveUntil = now + 1.0;
                L.prevRecvAt = L.recvAt;
                L.recvAt = now;
                if (frameActive && hasCur && dist <= 400.0)
                {
                    if (!L.physPaused)
                    {
                        E().setPhysSim(L.o, false);
                        L.physPaused = true;
                    }
                    L.prevVisPos = L.hasVisPos ? L.visPos : cur;
                    L.visPos = L.prevVisPos;
                    L.hasVisPos = true;
                    if (e->hasRot)
                    {
                        Rot3 curR{};
                        if (L.hasVisRot)
                            L.prevVisRot = L.visRot;
                        else if (E().rot(L.o, curR))
                            L.prevVisRot = curR;
                        else
                            L.prevVisRot = e->rot;
                        L.visRot = L.prevVisRot;
                        L.hasVisRot = true;
                    }
                }
                else if (!hasCur || dist > 15.0 || rotMoved)
                {
                    E().setLoc(L.o, tgt);
                    L.visPos = tgt;
                    L.prevVisPos = tgt;
                    L.hasVisPos = true;
                    if (e->hasRot)
                    {
                        E().setRot(L.o, e->rot);
                        L.visRot = e->rot;
                        L.prevVisRot = e->rot;
                        L.hasVisRot = true;
                    }
                }
                L.last = tgt;
                L.moveAnchor = tgt;
                if (e->movePid != me && (!frameActive || now - L.posLogAt >= 0.5 || dist > 100.0))
                {
                    L.posLogAt = now;
                    LOG(fmt("drop.pos_apply id=%s seq=%lld pid=%d pos=%.0f,%.0f,%.0f", L.id.c_str(), e->posSeq,
                            e->movePid, tgt.x, tgt.y, tgt.z));
                }
            }
        }
        else if (e->movePid != me)
        {
            L.suppressMoveUntil = now + 1.0;
        }
    }
}
// Client: rolling positions the host relays on #IDM (M;id;seq;x;y;z[;pitch;yaw;roll];pid). The registry snapshot
// carries a moved item's position only once it settles, so these rows are the live path. A row older than the
// entry's sequence is a repeat or a reordered datagram.
static void dropHostMovesIn(Drop &D)
{
    std::string s;
    if (F("idroppos", 1) != 1 || E().peerSilent() || !PART("IDM", s) || s.empty())
        return;
    for (auto &ent : splitNE(s, '|'))
    {
        auto f = splitAll(ent, ';');
        if ((f.size() != 7 && f.size() != 10) || f[0] != "M" || f[1].empty())
            continue;
        double seq = 0, x = 0, y = 0, z = 0, pid = 0;
        if (!fullInt(f[2], seq) || !fullNum(f[3], x) || !fullNum(f[4], y) || !fullNum(f[5], z) ||
            !fullInt(f.back(), pid))
            continue;
        Rot3 rr{};
        bool hasRr = false;
        if (f.size() == 10)
        {
            double rp = 0, ry = 0, rrl = 0;
            if (!fullInt(f[6], rp) || !fullInt(f[7], ry) || !fullInt(f[8], rrl))
                continue;
            rr = Rot3{rp * 0.1, ry * 0.1, rrl * 0.1};
            hasRr = true;
        }
        for (auto &e : D.ents)
        {
            if (e.id != f[1])
                continue;
            if ((long long)seq > e.posSeq)
            {
                e.x = x;
                e.y = y;
                e.z = z;
                e.rot = rr;
                e.hasRot = hasRr;
                e.posSeq = (long long)seq;
                e.movePid = (int)pid;
            }
            break;
        }
    }
}
void dropPosRxDrain(double now)
{
    Drop &D = S().drop;
    if (!FON("idrop") || (!D.loaded && !isOn()))
        return;
    if (HOST())
    {
        for (int v = 0; v < E().views(); ++v)
        {
            // Rolling positions arrive on unreliable #IDM (latest-wins), while
            // legacy clients may still put M; on reliable #IDR.
            std::string sm;
            if (PARTV("IDM", sm, v) && !sm.empty())
            {
                auto fit = D.frameIdmRaw.find(v);
                if (fit == D.frameIdmRaw.end() || fit->second != sm)
                {
                    D.frameIdmRaw[v] = sm;
                    std::string tok = dropTok(v);
                    int pid = E().viewPid(v);
                    for (auto &ent : splitNE(sm, '|'))
                    {
                        auto f = splitAll(ent, ';');
                        if ((f.size() == 6 || f.size() == 9) && f[0] == "M")
                            dropApplyMoveEnt(D, tok, pid, f, now, true);
                    }
                }
            }
            std::string s;
            if (!PARTV("IDR", s, v) || s.empty())
                continue;
            auto fit = D.frameIdrRaw.find(v);
            if (fit != D.frameIdrRaw.end() && fit->second == s)
                continue;
            D.frameIdrRaw[v] = s;
            std::string tok = dropTok(v);
            int pid = E().viewPid(v);
            for (auto &ent : splitNE(s, '|'))
            {
                auto f = splitAll(ent, ';');
                if ((f.size() == 6 || f.size() == 9) && f[0] == "M")
                    dropApplyMoveEnt(D, tok, pid, f, now, true);
            }
        }
    }
    else if (D.snap)
    {
        dropSnapIn();
        dropHostMovesIn(D);
    }
    if (HOST() || D.snap)
        dropApplyPosTargets(now);
}
// The other player took this local drop: remember where it rested so a ghost of it can be retired too. A drop that
// is waiting for its actor to spawn leaves one as well, because that actor may still arrive. Artifacts keep their
// own park logic.
static void dropTombAdd(const DLoc &L, double now)
{
    if (F("idroptomb", 1) != 1)
        return;
    Obj o = L.o;
    if (VAL(o) && isArtifactActor(o))
        return;
    droptomb::Tomb t;
    t.sid = L.sid;
    t.mesh = L.mesh;
    V3 q = L.last;
    if (VAL(o))
    {
        t.obj = o;
        t.actor = E().name(o);
        V3 live{};
        if (dFar(o, live))
            q = live;
    }
    if (std::fabs(q.x) + std::fabs(q.y) < 1000)
        q = L.p;
    t.x = q.x;
    t.y = q.y;
    t.z = q.z;
    for (Obj c : E().all("BP_StaticItemContainer_C"))
    {
        V3 cq;
        if (t.pre.size() >= droptomb::kMaxPre)
            break;
        if (c != o && VAL(c) && dFar(c, cq) && droptomb::dist(t, cq.x, cq.y, cq.z) <= droptomb::kRadiusCm)
            t.pre.insert(E().addr(c));
    }
    droptomb::add(S().drop.mot.tomb, std::move(t), now);
}
// Tombstone a ground container falls under (nullptr: none). `same` is set when it is the actor that was retired.
static droptomb::Tomb *dropTombFor(Drop &D, Obj o, const V3 &q, double &distCm, bool &same)
{
    droptomb::Tomb *best = nullptr;
    bool bestSame = false;
    std::string mesh, cls, name;
    bool known = false;
    for (auto &t : D.mot.tomb.t)
    {
        const double d = droptomb::dist(t, q.x, q.y, q.z);
        if (d > droptomb::kRadiusCm)
            continue;
        if (!known)
        {
            known = true;
            mesh = meshOf(o);
            cls = E().cls(o);
            name = E().name(o);
        }
        const bool isSame = t.obj == o && t.actor == name;
        if (!isSame)
        {
            if (t.pre.count(E().addr(o)))
                continue;
            bool ok = sameMesh(t.mesh, mesh);
            if (!ok)
            {
                auto m = D.m2s.find(mesh);
                ok = m != D.m2s.end() && std::find(m->second.begin(), m->second.end(), t.sid) != m->second.end();
            }
            if (!ok)
            {
                auto bp = D.s2bp.find(t.sid);
                ok = bp != D.s2bp.end() && !bp->second.empty() && bp->second == cls;
            }
            if (!ok)
                continue;
        }
        if (!best || (isSame && !bestSame) || (isSame == bestSame && d < distCm))
        {
            best = &t;
            bestSame = isSame;
            distCm = d;
        }
    }
    same = bestSame;
    return best;
}
// Retires a ground container that is the item whose local drop was already retired (see dropTombAdd). Returns true
// when it was retired now.
static bool dropTombRetire(Obj o, double now)
{
    Drop &D = S().drop;
    droptomb::Set &T = D.mot.tomb;
    V3 q;
    if (!VAL(o) || !dFar(o, q))
        return false;
    double d = 0;
    bool same = false;
    droptomb::Tomb *t = dropTombFor(D, o, q, d, same);
    // An actor the drop registry binds, or that ground sync keeps for a ground item, is NOLA's own.
    if (!t || dropHas(o) || S().ground.usedLocal.count(gLocal(o)))
        return false;
    int items = -1;
    if (!same)
    {
        bool hid = false;
        if (E().hidden(o, hid) && hid)
            return false;
        // A drop still waiting for its actor is not a ghost.
        for (const auto &L : D.loc)
            if (L.wait && !L.o && sq(q.x - L.p.x) + sq(q.y - L.p.y) < sq(droptomb::kRadiusCm))
                return false;
        if (isOn())
        {
            bool ok = false;
            auto hv = isRead(o, InvWhere::Ground, ok, false);
            if (ok && !hv.empty() &&
                std::none_of(hv.begin(), hv.end(), [&](const auto &i) { return i.st.sid == t->sid; }))
                return false;
            if (ok)
                items = (int)hv.size();
        }
        if (!droptomb::settled(T, E().addr(o), now))
            return false;
    }
    // The tombstone already retired its leftover copy and another one came: something recreates the drop, and
    // destroying it again is what makes it come back. The copy is only hidden and parked (so it can never be picked
    // up) and the loop is reported once.
    const bool destroy = droptomb::mayRetire(*t, same);
    if (!destroy && !t->loopLogged)
    {
        t->loopLogged = true;
        LOGW(fmt("drop.tombstone_loop act=park sid=%s actor=%s dist_cm=%.0f replaced=%d age_s=%.0f", t->sid.c_str(),
                 E().name(o).c_str(), d, t->replaced, now - t->at));
    }
    const std::string actor = E().name(o);
    const DRetire r = dropRetireHidden(o, now, destroy);
    if (!same && destroy)
        ++t->replaced;
    if (droptomb::firstReport(T, actor))
        LOG(fmt("drop.local_hide act=rehide why=tombstone actor=%s dist_cm=%.0f same=%d valid_after_destroy=%d "
                "retired=%d pos=%s age_s=%.1f items=%d destroyed=%d",
                actor.c_str(), d, same ? 1 : 0, r.validAfterDestroy ? 1 : 0, r.retired ? 1 : 0, dRetirePos(r).c_str(),
                now - t->at, items, destroy ? 1 : 0));
    return true;
}
// Looks for a retired drop's ghost: the container the player is looking at every call, and once per kScanSec every
// container near a tombstone. Nothing runs while no tombstone lives.
static void dropTombTick(Obj pw, double now)
{
    droptomb::Set &T = S().drop.mot.tomb;
    droptomb::expire(T, now);
    if (T.t.empty() || F("idroptomb", 1) != 1)
        return;
    static const char *const kCls = "BP_StaticItemContainer_C";
    Obj focus = interacted(pw);
    if (focus && E().cls(focus) == kCls)
        dropTombRetire(focus, now);
    if (now - T.scanAt < droptomb::kScanSec)
        return;
    T.scanAt = now;
    for (Obj o : E().all(kCls))
        if (o != focus)
            dropTombRetire(o, now);
}
void dropSync(Obj pw, double now)
{
    Drop &D = S().drop;
    if (!D.parked.empty())
    {
        const double parkOffset = std::max(50000.0, apDetSuppressRad(S().ap));
        const double parkThresh = parkOffset * 0.5;
        for (auto it = D.parked.begin(); it != D.parked.end();)
        {
            Obj o = it->second.o;
            V3 q;
            if (!VAL(o) || !E().loc(o, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
            {
                D.parkedObjs.erase(o);
                it = D.parked.erase(it);
                continue;
            }
            if (apNeedsRepark(q, it->second.origPos, parkThresh))
            {
                E().setArtifactPhysics(o, false);
                E().setLoc(o, apParkPos(it->second.origPos, parkOffset));
            }
            ++it;
        }
    }
    if (D.loc.empty() && D.ents.empty() && D.fail.empty())
        return;
    int me = E().myPid();
    bool valid = HOST() || D.snap;
    if (valid)
    {
        for (auto &L : D.loc)
        {
            if (!L.id.empty() || !L.mine)
                continue;
            for (auto &e : D.ents)
                if (e.owner == me && e.seq == L.seq && e.sid == L.sid && dDist(V3{e.x, e.y, e.z}, L.p) < 150)
                {
                    L.id = e.id;
                    LOG(fmt("drop.local_id seq=%lld id=%s", L.seq, e.id.c_str()));
                    break;
                }
        }
        for (size_t i = D.loc.size(); i-- > 0;)
        {
            DLoc &L = D.loc[i];
            if (L.id.empty() || dEnt(L.id))
                continue;
            DRetire r;
            std::string actor = "-";
            // A leftover copy is only expected after the other player took the item. An entry that left the
            // registry any other way (a rebuild, an eviction) or that this player took back leaves no tombstone.
            const DTake *tk = dTake(L.id);
            const bool takenByOther = tk && tk->pid != me;
            if (VAL(L.o))
            {
                actor = E().name(L.o);
                if (takenByOther)
                    dropTombAdd(L, now);
                r = dropRetireHidden(L.o, now);
            }
            else if (L.wait && takenByOther)
                dropTombAdd(L, now);
            LOG(fmt("drop.local_hide why=gone_from_registry id=%s actor=%s valid_after_destroy=%d retired=%d pos=%s",
                    L.id.c_str(), actor.c_str(), r.validAfterDestroy ? 1 : 0, r.retired ? 1 : 0,
                    dRetirePos(r).c_str()));
            D.loc.erase(D.loc.begin() + (long)i);
        }
        dropApplyPosTargets(now);
    }
    V3 pp;
    bool hp = E().loc(pw, pp);
    bool open = E().worldOpen();
    for (auto it = D.fail.begin(); it != D.fail.end();)
        if (now > it->second)
            it = D.fail.erase(it);
        else
            ++it;
    if (valid && hp && open)
    {
        double rng = F("idropspawn", 4000);
        for (auto &e : D.ents)
        {
            bool have = false;
            for (auto &L : D.loc)
                if (L.id == e.id)
                    have = true;
            if (have || dClaimHas(e.id) || dTake(e.id) || D.fail.count(e.id))
                continue;
            if (dDist(V3{e.x, e.y, e.z}, pp) > rng)
                continue;
            const long long cap = dropCap();
            if ((long long)D.loc.size() >= cap)
            {
                size_t evict = D.loc.size();
                double oldestAt = 1e30;
                for (size_t k = 0; k < D.loc.size(); ++k)
                {
                    if (D.loc[k].left && D.loc[k].leftAt < oldestAt)
                    {
                        oldestAt = D.loc[k].leftAt;
                        evict = k;
                    }
                }
                if (evict == D.loc.size())
                {
                    for (size_t k = 0; k < D.loc.size(); ++k)
                    {
                        if (!D.loc[k].o && !D.loc[k].wait && !D.loc[k].mine && D.loc[k].born < oldestAt)
                        {
                            oldestAt = D.loc[k].born;
                            evict = k;
                        }
                    }
                }
                if (evict == D.loc.size())
                    break;
                D.loc.erase(D.loc.begin() + (long)evict);
            }
            DLoc L;
            L.id = e.id;
            L.sid = e.sid;
            L.mesh = e.mesh;
            L.st = e.st;
            L.iset = e.st.empty();
            L.n = e.n;
            L.p = V3{e.x, e.y, e.z};
            L.last = L.p;
            L.born = now;
            L.bf = e.bf;
            D.loc.push_back(L);
        }
    }
    for (size_t i = D.loc.size(); i-- > 0;)
    {
        DLoc &L = D.loc[i];
        if (L.o && !L.iset && now >= L.nextT)
        {
            L.nextT = now + 1;
            dropIset(L);
        }
        if (L.o && L.visAt > 0.0 && now >= L.visAt)
        {
            L.visAt = -1e9;
            dropVisLog(L, "late");
        }
        if (L.o || L.gone || L.id.empty())
            continue;
        if (!L.wait)
        {
            if (now < L.nextT || !open || !hp || dDist(L.p, pp) > F("idropspawn", 4000))
                continue;
            if (dropAdopt(L))
                continue;
            if (F("idropbf", 1) == 1 && (L.left || L.bf))
            {
                const double refT = L.left ? L.leftAt : L.born;
                if (now - refT < F("idropbfwait", 3.0))
                    continue;
            }
            L.before.clear();
            for (Obj o : dropActors())
                if (VAL(o))
                    L.before.insert(dKey(o));
            std::vector<s2x_is::IState> sw;
            bool si = isOn() && !L.st.empty() && s2x_is::decList(L.st, sw) && !sw.empty() && sw[0].sid == L.sid;
            bool sp = si ? E().natSpawnI(sw[0], L.p.x, L.p.y, L.p.z + F("idropz", 30))
                         : E().spawnItem(L.sid, L.p.x, L.p.y, L.p.z + F("idropz", 30));
            if (si && sp)
            {
                L.iset = true;
                LOG(fmt("drop.spawn_state id=%s state=%s", L.id.c_str(), lf_q(s2x_is::show(sw[0])).c_str()));
            }
            if (!sp)

            {
                L.tries += 1;
                L.nextT = now + 3;
                LOGW(fmt("drop.spawn_fail ok=0 sid=%s id=%s try=%d", L.sid.c_str(), L.id.c_str(), L.tries));
                if (L.tries >= 3)
                {
                    D.fail[L.id] = now + 30;
                    D.loc.erase(D.loc.begin() + (long)i);
                }
                continue;
            }
            L.wait = true;
            L.spawnT = now;
            L.nextT = now;
            D.nSpawn += 1;
        }
        DropBindDiag diag;
        const bool timedOut = now - L.spawnT > 5;
        if (dropBind(L, timedOut ? &diag : nullptr))
            continue;
        if (timedOut)
        {
            L.wait = false;
            L.tries += 1;
            L.nextT = now + 2;
            LOGW(
                fmt("drop.spawn_timeout ok=0 id=%s wait_s=5 try=%d sid=%s want_mesh=%s n_cand=%d before=%d dist_rej=%d "
                    "mesh_rej=%d best_d=%.0f best_mesh=%s",
                    L.id.c_str(), L.tries, lf_q(L.sid).c_str(), lf_q(L.mesh.empty() ? "-" : L.mesh).c_str(), diag.nCand,
                    diag.nBefore, diag.nDistRej, diag.nMeshRej, diag.bestDist,
                    lf_q(diag.bestMesh.empty() ? "-" : diag.bestMesh).c_str()));
            if (L.tries >= 3)
            {
                D.fail[L.id] = now + 30;
                D.loc.erase(D.loc.begin() + (long)i);
            }
        }
    }
    if (valid && F("idroppos", 1) == 1)
        dropPosTx(now, false);
}
std::vector<DClaim *> dGroup(DClaim &C, bool &pend, double now)
{
    std::vector<DClaim *> g{&C};
    pend = false;
    if (F("idropgrp", 1) != 1)
        return g;
    Drop &D = S().drop;
    std::vector<DClaim *> all;
    for (auto &X : D.cl)
        if (!X.done && X.sid == C.sid)
            all.push_back(&X);
    std::stable_sort(all.begin(), all.end(), [](const DClaim *a, const DClaim *b) { return a->t < b->t; });
    double gap = F("idropfix", 0.8);
    std::vector<DClaim *> cl;
    for (DClaim *X : all)
    {
        if (!cl.empty() && X->t - cl.back()->t > gap)
        {
            if (std::find(cl.begin(), cl.end(), &C) != cl.end())
                break;
            cl.clear();
        }
        cl.push_back(X);
    }
    g.clear();
    for (DClaim *X : cl)
    {
        if (X->verdict == 0 || now - X->t < gap)
            pend = true;
        if (X->verdict == C.verdict)
            g.push_back(X);
    }
    return g;
}
void dResolve(DClaim &C, int me, double now)
{
    if (C.verdict != 0 || C.hostPend)
        return;
    Drop &D = S().drop;
    if ((HOST() || D.snap) && dTake(C.id))
    {
        const DTake *t = dTake(C.id);
        C.verdict = t->pid == me ? 1 : -1;
        LOG(fmt("drop.verdict ok=%d id=%s res=%s", C.verdict > 0 ? 1 : 0, C.id.c_str(),
                C.verdict > 0 ? "mine" : "lost"));
    }
    else if (now - C.t > F("idropverdict", 12))
    {
        if (!C.baseKnown || C.peak <= C.base)
        {
            C.verdict = -1;
            LOGW(fmt("drop.verdict ok=0 why=%s act=drop_claim id=%s", !C.baseKnown ? "no_pre_sample" : "no_count_gain",
                     C.id.c_str()));
        }
        else
        {
            C.verdict = 1;
            LOGW(fmt("drop.verdict ok=1 why=timeout act=keep id=%s", C.id.c_str()));
        }
    }
}
void dropSettle(Obj pw, double now)
{
    Drop &D = S().drop;
    hostClaimWaitTick(pw, now);
    int me = E().myPid();
    bool grp = F("idropgrp", 1) == 1;
    if (grp)
        for (auto &C : D.cl)
            dResolve(C, me, now);
    for (auto &C0 : D.cl)
    {
        if (!grp)
            dResolve(C0, me, now);
        if (C0.verdict == 0 || C0.done || now - C0.t < F("idropfix", 0.8))
            continue;
        bool pend = false;
        std::vector<DClaim *> G = dGroup(C0, pend, now);
        if (pend)
            continue;
        DClaim &C = *G.front();
        for (DClaim *g : G)
            g->done = true;
        long long n = 0, base = C.base;
        std::vector<std::string> gids;
        for (DClaim *g : G)
        {
            n += g->n;
            base = std::min(base, g->base);
            gids.push_back(g->id);
        }
        long long cur = 0;
        if (!dCount(pw, C.sid, cur))
        {
            LOGW(fmt("drop.settle ok=0 why=count_unreadable id=%s", C.id.c_str()));
            continue;
        }
        {
            std::map<std::string, long long> wn;
            if (wornCounts(pw, wn))
                cur += dWornN(wn, C.sid);
        }
        bool pkOn = F("idroppeak", 1) == 1;
        long long peak = cur;
        if (pkOn)
            for (DClaim *g : G)
                peak = std::max(peak, g->peak);
        long long got = (pkOn ? peak : cur) - base;
        long long gone = pkOn && cur < peak ? peak - cur : 0;
        if (G.size() > 1)
            LOG(fmt("drop.settle_group ids=%s claims=%d sid=%s n=%lld base=%lld cur=%lld", join(gids, ",").c_str(),
                    (int)G.size(), C.sid.c_str(), n, base, cur));
        std::vector<s2x_is::IState> want;
        std::vector<s2x_is::Inst> nw;
        bool iso = isOn() && C.hasBefore;
        for (DClaim *g : G)
        {
            std::vector<s2x_is::IState> w;
            if (g->st.empty() || !s2x_is::decList(g->st, w) || w.empty())
            {
                iso = false;
                break;
            }
            want.insert(want.end(), w.begin(), w.end());
        }
        if (iso && want.empty())
            iso = false;
        if (iso)
            nw = dNew(pw, C, iso);
        std::vector<std::string> ilg;
        if (C.verdict > 0)
        {
            D.nTake += (long long)G.size();
            if (got <= 0)
                LOG(fmt("drop.settle ok=1 act=keep why=no_delta id=%s sid=%s base=%lld cur=%lld", C.id.c_str(),
                        C.sid.c_str(), base, cur));
            else if (got < n)
            {
                std::vector<s2x_is::IState> mk =
                    iso ? s2x_is::minus(want, s2x_is::common(want, s2x_is::expand(nw, false)))
                        : std::vector<s2x_is::IState>();
                if ((long long)mk.size() > n - got)
                    mk.resize((size_t)(n - got));
                long long k = iso ? isPutN(pw, InvWhere::Pawn, C.sid, n - got, mk, ilg) : 0;
                if (n - got - k > 0)
                    E().createItem(C.sid, 0, n - got - k);
                D.nFix += 1;
                LOG(fmt("drop.settle ok=1 act=add id=%s sid=%s got=%lld want=%lld add=%lld", C.id.c_str(),
                        C.sid.c_str(), got, n, n - got));
            }
            else if (got > n)
            {
                long long rmn = std::max(0LL, got - n - gone);
                long long k = 0;
                if (iso && rmn > 0)
                {
                    s2x_is::Plan p = s2x_is::plan(want, nw);
                    k = isRmN(pw, InvWhere::Pawn, C.sid, rmn, {}, nw, p.left, ilg);
                }
                if (rmn - k > 0)
                    rmP(C.sid, rmn - k);
                D.nFix += 1;
                LOG(fmt("drop.settle ok=1 act=remove id=%s sid=%s got=%lld want=%lld rm=%lld", C.id.c_str(),
                        C.sid.c_str(), got, n, rmn));
            }
            else
                LOG(fmt("drop.settle ok=1 act=exact id=%s sid=%s got=%lld", C.id.c_str(), C.sid.c_str(), got));
            if (iso && got > 0)
            {
                bool ok = false;
                auto nw2 = dNew(pw, C, ok);
                if (ok)
                {
                    s2x_is::Plan p = s2x_is::plan(want, nw2);
                    for (auto &a : p.apply)
                    {
                        bool r = E().natApplyI(nw2[(size_t)a.first].uid, a.second);
                        ilg.push_back("={" + s2x_is::show(nw2[(size_t)a.first].st) + "}->{" + s2x_is::show(a.second) +
                                      "}" + (r ? "" : "(err)"));
                    }
                }
            }
        }
        else
        {
            D.nLose += (long long)G.size();
            long long tk = std::max(0LL, got - gone);
            if (tk > 0)
            {
                long long k = 0;
                if (iso)
                {
                    std::vector<long long> left;
                    for (auto &i : nw)
                        left.push_back(i.n);
                    k = isRmN(pw, InvWhere::Pawn, C.sid, tk, want, nw, left, ilg);
                }
                if (tk - k > 0)
                    rmP(C.sid, tk - k);
                LOG(fmt("drop.settle_lose act=take_back id=%s sid=%s rm=%lld", C.id.c_str(), C.sid.c_str(), tk));
            }
            else
                LOG(fmt("drop.settle_lose act=noop id=%s sid=%s", C.id.c_str(), C.sid.c_str()));
        }
        if (!ilg.empty())
            LOG(fmt("drop.settle_state id=%s ops=%s", C.id.c_str(), lf_q(join(ilg, " ")).c_str()));
    }
    for (size_t i = D.cl.size(); i-- > 0;)
        if (D.cl[i].done && now - D.cl[i].t > 20)
            D.cl.erase(D.cl.begin() + (long)i);
}
void dropTick()
{
    State &st = S();
    Drop &D = st.drop;
    if (!FON("idrop"))
    {
        dropClear("idrop=0");
        return;
    }
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    if (!dropTbl() && !isOn())
        return;
    double now = NOW();
    std::string wk = E().worldKey();
    if (wk != D.wk)
    {
        if (!D.wk.empty())
        {
            if (!D.loc.empty() || !D.pre.empty())
            {
                LOG("drop.world_clear why=world_changed");
                D.loc.clear();
                D.pre.clear();
            }
            D.cl.clear();
            D.known.clear();
            D.winKnown.clear();
            D.base.clear();
            D.binst.clear();
            D.rej.clear();
            D.tb.clear();
            D.tbi.clear();
            D.parked.clear();
            D.parkedObjs.clear();
            D.baseAt = -1e9;
            D.armed = false;
        }
        D.snapEpoch.clear();
        D.snapSeq = 0;
        D.snapSeen = -1;
        D.lastBody.clear();
        D.lastRaw.clear();
        D.frameIdrRaw.clear();
        D.frameIdmRaw.clear();
        D.mot.clear();
        if (!D.wk.empty() && !HOST())
        {
            // The registry is replaced by the next snapshot, which would carry no mark, so the ids
            // are latched and re-applied when it is parsed.
            D.reloadBf.clear();
            for (auto &e : D.ents)
            {
                e.bf = true;
                D.reloadBf.insert(e.id);
            }
            D.reloadBfT = now;
        }
        if (!D.wk.empty() && HOST() && dRbOn() && (!D.kept.empty() || !D.ents.empty()))
        {
            D.rbAt = now + F("idroprbsec", 3);
            auto g0 = E().gameSecs();
            D.rbGsOk = g0.has_value();
            if (g0)
                D.rbGs = *g0;
        }
        D.rseen.clear();
        D.wk = wk;
    }
    if (HOST())
        dropRollback(now);
    dropPre(now);
    dropScan(pw, now);
    if (HOST())
    {
        dropIntake(now);
        dropClaimsIn(now);
    }
    else
        dropSnapIn();
    dropGone(pw, now);
    dropSync(pw, now);
    dropTombTick(pw, now);
    dropSettle(pw, now);
    std::set<std::string> want;
    for (auto &L : D.loc)
        if (L.o)
            want.insert(L.sid);
    std::set<std::string> pk;
    if (F("idroppeak", 1) == 1)
        for (auto &C : D.cl)
            if (!C.done)
                pk.insert(C.sid);
    Counts tb;
    if (!want.empty() || !pk.empty())
    {
        const bool readable = E().invReadable(pw);
        if (nola::diag::enabled())
            nola::diag::note("P1|drop|tb", readable ? "readable" : "unreadable", NOW(), [&] {
                return std::string("drop.tb ok=") + (readable ? "1" : "0") +
                       " where=" + inv_where_name(InvWhere::Pawn) + " want=" + std::to_string(want.size()) +
                       " pk=" + std::to_string(pk.size());
            });
        if (readable)
        {
            Counts natCur;
            const bool hasNat = E().natItems(pw, inv_where_id(InvWhere::Pawn), true, natCur);
            std::map<std::string, long long> wn;
            const bool wornOk = wornCounts(pw, wn);
            auto getCount = [&](const std::string &s, long long &out) -> bool {
                if (hasNat)
                {
                    auto it = natCur.find(s);
                    out = it == natCur.end() ? 0 : it->second;
                }
                else if (!dCountR(pw, s, out, readable))
                    return false;
                if (wornOk)
                    out += dWornN(wn, s);
                return true;
            };
            for (auto &s : want)
            {
                long long c = 0;
                if (getCount(s, c))
                    tb[s] = c;
            }
            int reuseCnt = 0, fallCnt = 0;
            for (auto &s : pk)
            {
                auto it = tb.find(s);
                long long c = 0;
                if (it != tb.end())
                {
                    c = it->second;
                    ++reuseCnt;
                }
                else if (!getCount(s, c))
                    continue;
                else
                {
                    tb[s] = c;
                    ++fallCnt;
                }
                for (auto &C : D.cl)
                    if (!C.done && C.sid == s && c > C.peak)
                        C.peak = c;
            }
            if (nola::diag::enabled() && (reuseCnt > 0 || fallCnt > 0))
            {
                std::string stTag = "r=" + std::to_string(reuseCnt) + ",f=" + std::to_string(fallCnt);
                nola::diag::note("P1|drop|tb_sum", stTag, NOW(), [&] {
                    return "drop.tb act=summary reuse=" + std::to_string(reuseCnt) +
                           " fallback=" + std::to_string(fallCnt);
                });
            }
        }
    }
    D.tb = tb;
    D.tbi.clear();
    if (isOn() && !want.empty())
    {
        bool ok = false;
        auto v = isRead(pw, InvWhere::Pawn, ok, false);
        if (ok)
        {
            for (auto &s : want)
                D.tbi[s];
            for (auto &i : v)
                if (want.count(i.st.sid))
                    D.tbi[i.st.sid].insert(i.uid);
        }
    }
    auto prune = [&](std::map<std::string, double> &m, double age) {
        for (auto it = m.begin(); it != m.end();)
            if (now - it->second > age)
                it = m.erase(it);
            else
                ++it;
    };
    prune(D.rseen, 300);
    prune(D.useen, 300);
    for (auto it = D.done.begin(); it != D.done.end();)
        if (now - it->second > 10)
            it = D.done.erase(it);
        else
            ++it;
    for (size_t i = D.takes.size(); i-- > 0;)
        if (HOST() && now - D.takes[i].t > 90)
            D.takes.erase(D.takes.begin() + (long)i);
}
std::string dropOutR()
{
    if (!g_env || HOST() || !FON("idrop"))
        return "";
    Drop &D = S().drop;
    double now = NOW();
    std::vector<std::string> r;
    for (auto &L : D.loc)
    {
        if (L.mine && L.id.empty() && now - L.born <= 20)
            r.push_back(
                fmt("%lld;%s;%lld;%.0f;%.0f;%.0f;%s", L.seq, L.sid.c_str(), L.n, L.p.x, L.p.y, L.p.z, L.mesh.c_str()) +
                (L.st.empty() ? std::string() : ";" + L.st));
    }
    return r.empty() ? std::string() : "#IDR:" + join(r, "|");
}
// Rolling 25 Hz positions must not ride a reliable tag. #IDR is in nr_tag, so every
// repeated M; entry for the same item queued as a resend (net.rel10 resend_max=948, 302
// net.rel_resend lines). Positions are latest-wins by nature: send them on #IDM
// (srelay=0, slane=1, NOT in nr_tag) and keep registration on reliable #IDR.
// Host: the positions of drops that moved, for every client (latest wins). One repeat of each row covers a lost
// datagram; the registry snapshot folds the position in once the drop settles.
static std::string dropOutMHost(Drop &D, double now)
{
    if (F("idropdelta", 1) != 1)
        return "";
    auto &em = D.mot.em;
    if (em.size() > D.ents.size())
    {
        for (auto it = em.begin(); it != em.end();)
            it = dEnt(it->first) ? std::next(it) : em.erase(it);
    }
    std::vector<std::pair<double, const DEnt *>> due;
    for (auto &e : D.ents)
    {
        auto ins = em.emplace(e.id, dropmot::EmitRow{e.posSeq, now, true});
        if (ins.second || e.posSeq <= 0)
            continue;
        const dropmot::EmitRow &r = ins.first->second;
        if (e.posSeq != r.seq || (!r.repeated && now - r.at >= dropmot::kEmitRepeatSec))
            due.push_back({r.at, &e});
    }
    std::stable_sort(due.begin(), due.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    if (due.size() > dropmot::kEmitRowMax)
        due.resize(dropmot::kEmitRowMax);
    std::vector<std::string> r;
    for (auto &d : due)
    {
        const DEnt &e = *d.second;
        dropmot::EmitRow &er = em[e.id];
        er.repeated = e.posSeq == er.seq;
        er.seq = e.posSeq;
        er.at = now;
        if (e.hasRot)
            r.push_back(fmt("M;%s;%lld;%.0f;%.0f;%.0f;%lld;%lld;%lld;%d", e.id.c_str(), e.posSeq, e.x, e.y, e.z,
                            quantDeg10(e.rot.pitch), quantDeg10(e.rot.yaw), quantDeg10(e.rot.roll), e.movePid));
        else
            r.push_back(fmt("M;%s;%lld;%.0f;%.0f;%.0f;%d", e.id.c_str(), e.posSeq, e.x, e.y, e.z, e.movePid));
    }
    return r.empty() ? std::string() : "#IDM:" + join(r, "|");
}
std::string dropOutM()
{
    if (!g_env || !FON("idrop") || F("idroppos", 1) != 1)
        return "";
    Drop &D = S().drop;
    double now = NOW();
    if (HOST())
        return dropOutMHost(D, now);
    std::vector<std::string> r;
    for (auto &L : D.loc)
    {
        if (!L.movePending || L.id.empty())
            continue;
        if (now - L.moveSendT >= F("resend", 6))
        {
            L.movePending = false;
            continue;
        }
        L.sentPosSeq = L.posSeq;
        if (L.hasRot)
            r.push_back(fmt("M;%s;%lld;%.0f;%.0f;%.0f;%lld;%lld;%lld", L.id.c_str(), L.posSeq, L.movePos.x, L.movePos.y,
                            L.movePos.z, quantDeg10(L.moveRot.pitch), quantDeg10(L.moveRot.yaw),
                            quantDeg10(L.moveRot.roll)));
        else
            r.push_back(fmt("M;%s;%lld;%.0f;%.0f;%.0f", L.id.c_str(), L.posSeq, L.movePos.x, L.movePos.y, L.movePos.z));
    }
    return r.empty() ? std::string() : "#IDM:" + join(r, "|");
}
std::string dropOutU()
{
    if (!g_env || HOST() || !FON("idrop"))
        return "";
    Drop &D = S().drop;
    double now = NOW();
    std::vector<std::string> r;
    for (auto &C : D.cl)
    {
        // A claim needs a real pre-vanish sample and a count gain. Without the
        // sample, base = cur - n makes "got == n" by construction, which hides a
        // container the player never actually picked up.
        if (!C.baseKnown || C.peak <= C.base)
            continue;
        if (C.verdict == 0 && now - C.t < F("idropverdict", 12))
            r.push_back(fmt("%lld;%s", C.cseq, C.id.c_str()));
    }
    return r.empty() ? std::string() : "#IDU:" + join(r, "|");
}
std::string dropOutS()
{
    if (!g_env || !HOST() || !FON("idrop"))
        return "";
    Drop &D = S().drop;
    double now = NOW();
    std::vector<std::string> r;
    // Entries are published with the position of their last snapshot refresh, not the live one: a drop that is
    // still moving travels on #IDM, and the snapshot only changes when its position is folded in (it settled, or
    // the keyframe came round). idropdelta=0 publishes live positions, so every move rebuilds the whole body.
    const bool delta = F("idropdelta", 1) == 1;
    dropmot::State &M = D.mot;
    const bool keyTick = delta && now - M.pubAt >= dropmot::kKeyframeSec;
    const bool settleTick = delta && now - M.scanAt >= dropmot::kSettleScanSec;
    if (delta && M.pub.size() > D.ents.size())
    {
        for (auto it = M.pub.begin(); it != M.pub.end();)
            it = dEnt(it->first) ? std::next(it) : M.pub.erase(it);
    }
    for (auto &e : D.ents)
    {
        double px = e.x, py = e.y, pz = e.z;
        Rot3 pr = e.rot;
        bool phasRot = e.hasRot;
        long long pposSeq = e.posSeq;
        int pmovePid = e.movePid;
        if (delta)
        {
            auto ins = M.pub.emplace(e.id, dropmot::PubRow{});
            dropmot::PubRow &p = ins.first->second;
            if (ins.second || p.entSeq != e.seq || p.sid != e.sid ||
                dropmot::pubStale(p, e.posSeq, now, settleTick, keyTick))
            {
                p.entSeq = e.seq;
                p.sid = e.sid;
                p.x = e.x;
                p.y = e.y;
                p.z = e.z;
                p.pitch = e.rot.pitch;
                p.yaw = e.rot.yaw;
                p.roll = e.rot.roll;
                p.hasRot = e.hasRot;
                p.posSeq = e.posSeq;
                p.movePid = e.movePid;
                p.seenSeq = e.posSeq;
                p.seenAt = now;
            }
            px = p.x;
            py = p.y;
            pz = p.z;
            pr = Rot3{p.pitch, p.yaw, p.roll};
            phasRot = p.hasRot;
            pposSeq = p.posSeq;
            pmovePid = p.movePid;
        }
        r.push_back(fmt("E;%s;%d;%lld;%s;%lld;%.0f;%.0f;%.0f;%s", e.id.c_str(), e.owner, e.seq, e.sid.c_str(), e.n, px,
                        py, pz, e.mesh.c_str()) +
                    (e.st.empty() ? std::string() : ";" + e.st));
        if (F("idroppos", 1) == 1 && pposSeq > 0)
        {
            if (phasRot)
                r.push_back(fmt("P;%s;%lld;%d;%lld;%lld;%lld", e.id.c_str(), pposSeq, pmovePid, quantDeg10(pr.pitch),
                                quantDeg10(pr.yaw), quantDeg10(pr.roll)));
            else
                r.push_back(fmt("P;%s;%lld;%d", e.id.c_str(), pposSeq, pmovePid));
        }
    }
    if (keyTick)
        M.pubAt = now;
    if (settleTick)
        M.scanAt = now;
    for (auto &t : D.takes)
        if (now - t.t < 60)
            r.push_back(fmt("T;%s;%d", t.id.c_str(), t.pid));
    if (r.empty() && !D.ever)
        return std::string();
    if (D.snapEpoch.empty())
        D.snapEpoch = std::to_string((long long)(now * 1000.0)) + "-" + std::to_string((long long)E().addr(E().pawn()));
    std::string body = join(r, "|");
    if (D.snapSeq == 0 || body != D.lastBody)
    {
        ++D.snapSeq;
        D.lastBody = body;
    }
    std::string ver = "V;" + D.snapEpoch + ";" + std::to_string(D.snapSeq);
    return body.empty() ? "#IDS:" + ver : "#IDS:" + ver + "|" + body;
}
} // namespace detail
} // namespace s2m_items
