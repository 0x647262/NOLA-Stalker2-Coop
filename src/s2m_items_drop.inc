bool dropHas(Obj o)
{
    if (!g_st) return false;
    Drop& D = S().drop;
    for (auto& l : D.loc) if (l.o == o) return true;
    for (auto& p : D.pre) if (p.o == o) return true;
    return false;
}
bool dropSeen(Obj o)
{
    if (dropHas(o)) return true;
    Drop& D = S().drop;
    return D.done.count(o) != 0;
}
bool dropTbl()
{
    Drop& D = S().drop;
    if (D.loaded) return !D.m2s.empty();
    D.loaded = true;
    std::string text;
    if (!E().dataText("s2u_drop.tsv", text))
    {
        LOGW("drop.tbl ok=0 why=missing file=s2u_drop.tsv");
        return false;
    }
    for (auto& l : lines(text))
    {
        auto f = splitAll(l, '\t');
        if (f.size() < 2 || f[0].empty() || f[1].empty() || f[0] == "sid") continue;
        D.m2s[f[1]].push_back(f[0]);
        D.s2m[f[0]] = f[1];
    }
    LOG(sf("drop.tbl ok=1 meshes=%d items=%d", (int)D.m2s.size(), (int)D.s2m.size()));
    return !D.m2s.empty();
}
std::string dKey(Obj o) { return sf("%llu|%s", (unsigned long long)E().addr(o), E().name(o).c_str()); }
std::string dStOk(const std::string& s)
{
    std::vector<s2x_is::IState> v;
    return s2x_is::decList(s, v) ? s : std::string();
}
std::string dropState(Obj pw, Obj ground, const std::string& sid, long long n)
{
    if (!isOn()) return "";
    Drop& D = S().drop;
    bool ok = false;
    auto g = s2x_is::ofSid(s2x_is::expand(isRead(ground, InvWhere::Ground, ok), true), sid);
    std::vector<s2x_is::IState> r;
    InvWhere src = InvWhere::Ground;
    if (ok && !g.empty()) r = g;
    else
    {
        src = InvWhere::Pawn;
        auto now = isRead(pw, InvWhere::Pawn, ok, false);
        if (!ok) return "";
        std::set<uint32_t> have;
        for (auto& i : now) have.insert(i.uid);
        for (auto it = D.binst.begin(); it != D.binst.end() && (long long)r.size() < n;)
        {
            if (it->second.st.sid != sid || have.count(it->first)) { ++it; continue; }
            r.push_back(it->second.st);
            it = D.binst.erase(it);
        }
    }
    if ((long long)r.size() > n) r.resize((size_t)n);
    std::string e = s2x_is::encList(r);
    if (!e.empty()) LOG(sf("drop.state where=%s sid=%s state=%s", inv_where_name(src), sid.c_str(), lf_q(isShow(r)).c_str()));
    return e;
}
void dropIset(DLoc& L)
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
    if (!ok) return;
    L.iset = true;
    std::vector<std::string> lg;
    s2x_is::Plan p = s2x_is::plan(want, hv);
    for (auto& a : p.apply)
    {
        bool r = E().natApplyI(hv[(size_t)a.first].uid, a.second);
        lg.push_back("={" + s2x_is::show(hv[(size_t)a.first].st) + "}->{" + s2x_is::show(a.second) + "}" + (r ? "" : "(err)"));
    }
    LOG(sf("drop.mirror_state where=%s id=%s exact=%d ops=%s", inv_where_name(InvWhere::Ground), L.id.c_str(), p.keep.size() == want.size() ? 1 : 0, lf_q(join(lg, " ")).c_str()));
}
std::vector<s2x_is::Inst> dNew(Obj pw, const DClaim& C, bool& ok)
{
    std::vector<s2x_is::Inst> r;
    auto v = isRead(pw, InvWhere::Pawn, ok);
    if (!ok) return r;
    for (auto& i : v)
        if (i.st.sid == C.sid && !C.before.count(i.uid)) r.push_back(i);
    return r;
}

bool dFar(Obj o, V3& q) { return E().loc(o, q) && std::fabs(q.x) + std::fabs(q.y) > 1000; }
double dDist(const V3& a, const V3& b) { return std::sqrt(sq(a.x - b.x) + sq(a.y - b.y) + sq(a.z - b.z)); }
bool dCount(Obj pw, const std::string& sid, long long& n)
{
    n = 0;
    return VAL(pw) && E().invReadable(pw) && E().count(pw, sid, n);
}
bool dCountR(Obj pw, const std::string& sid, long long& n, bool readable)
{
    n = 0;
    return readable && E().count(pw, sid, n);
}
long long dWornN(const std::map<std::string, long long>& w, const std::string& sid)
{
    auto it = w.find(sid);
    return it == w.end() ? 0 : it->second;
}
const DEnt* dEnt(const std::string& id)
{
    for (auto& e : S().drop.ents) if (e.id == id) return &e;
    return nullptr;
}
const DTake* dTake(const std::string& id)
{
    for (auto& t : S().drop.takes) if (t.id == id) return &t;
    return nullptr;
}
std::string dropHostAdd(int owner, long long seq, const std::string& tok, const std::string& sid, const std::string& mesh, long long n, double x, double y, double z, const std::string& st)
{
    Drop& D = S().drop;
    std::string id = tok + "." + lld(seq);
    if (dEnt(id)) return id;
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
    if (auto g = E().gameSecs()) e.gs = *g;
    D.ents.push_back(e);
    D.ever = true;
    D.nReg += 1;
    LOG(sf("drop.reg_add id=%s pid=%d sid=%s n=%lld mesh=%s pos=%.0f,%.0f,%.0f total=%d", id.c_str(), owner, sid.c_str(), n, mesh.c_str(), x, y, z, (int)D.ents.size()));
    if (!st.empty()) LOG("drop.reg_state id=" + id + " state=" + lf_q(st));
    long long mx = FI("idropmax", 60);
    while ((long long)D.ents.size() > mx)
    {
        LOGW("drop.reg_drop why=registry_full id=" + D.ents.front().id);
        D.ents.erase(D.ents.begin());
    }
    return id;
}
void dropClear(const char* why)
{
    Drop& D = S().drop;
    if (D.loc.empty() && D.ents.empty() && D.pre.empty() && D.cl.empty() && D.takes.empty())
    {
        D.lastBody.clear();
        D.lastRaw.clear();
        return;
    }
    LOG(sf("drop.clear why=%s local=%d reg=%d claims=%d", lf_q(why).c_str(), (int)D.loc.size(), (int)D.ents.size(), (int)D.cl.size()));
    D.loc.clear();
    D.ents.clear();
    D.pre.clear();
    D.cl.clear();
    D.takes.clear();
    D.kept.clear();
    D.rbAt = 0;
    D.rbGsOk = false;
    D.known.clear();
    D.winKnown.clear();
    D.rej.clear();
    D.done.clear();
    D.binst.clear();
    D.tbi.clear();
    D.armed = false;
    D.snap = false;
    D.snapEpoch.clear();
    D.snapSeq = 0;
    D.snapSeen = -1;
    D.lastBody.clear();
    D.lastRaw.clear();
    D.ever = false;
}
void dropRegister(DPre& p, double now)
{
    Drop& D = S().drop;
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
    if (HOST()) L.id = dropHostAdd(0, L.seq, "0.0", L.sid, L.mesh, L.n, L.p.x, L.p.y, L.p.z, L.st);
    else LOG(sf("drop.send seq=%lld sid=%s n=%lld mesh=%s pos=%.0f,%.0f,%.0f", L.seq, L.sid.c_str(), L.n, L.mesh.c_str(), L.p.x, L.p.y, L.p.z));
    D.loc.push_back(L);
}
void dropPre(double now)
{
    Drop& D = S().drop;
    double settle = F("idropsettle", 1.0);
    for (size_t i = D.pre.size(); i-- > 0;)
    {
        DPre& p = D.pre[i];
        V3 q;
        if (!VAL(p.o) || !E().loc(p.o, q) || std::fabs(q.x) + std::fabs(q.y) < 1000)
        {
            LOG(sf("drop.pre_cancel why=taken_before_settle sid=%s n=%lld", p.sid.c_str(), p.n));
            D.done[p.o] = now;
            D.pre.erase(D.pre.begin() + (long)i);
            continue;
        }
        if (dDist(q, p.p) > 5)
        {
            p.p = q;
            p.since = now;
        }
        if (now - p.since >= settle || now - p.born > 15)
        {
            p.p = q;
            DPre c = p;
            D.pre.erase(D.pre.begin() + (long)i);
            dropRegister(c, now);
        }
    }
}
void dropScan(Obj pw, double now)
{
    Drop& D = S().drop;
    bool open = true;
    if (F("idropui", 1) == 1)
    {
        int state = invWidgetState();
        open = (state == 2);
        if (state != D.wState)
        {
            D.wState = state;
            LOG(sf("drop.ui_state state=%s", inv_ui_state_name(state)));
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
    else D.wasOpen = false;
    if (!(open || now - D.lastOpen < F("idropwin", 6)))
    {
        if (now - D.lastOpen >= F("idropidle", 60)) D.armed = false;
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
                for (const auto& i : insts)
                    if (!i.st.sid.empty() && i.n > 0) base[i.st.sid] += i.n;
            }
        }
        if (!natBase) base = countAll(pw);
        for (auto& kv : wn) base[kv.first] += kv.second;
        for (auto& kv : base)
        {
            long long& b = D.base[kv.first];
            if (kv.second > b) b = kv.second;
        }
        if (isOn())
        {
            bool ok = false;
            for (auto& i : isRead(pw, InvWhere::Pawn, ok, true))
                if (!i.st.plain()) D.binst[i.uid] = i;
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
    if (now - D.scanAt < F("idropscan", 0.5)) return;
    D.scanAt = now;
    V3 pp;
    if (!E().loc(pw, pp)) return;
    double R = F("idropr", 500);
    const double R2 = sq(R);
    struct Cd
    {
        Obj o;
        std::string mesh;
        V3 q;
    };
    std::vector<Cd> cds;
    const bool windowStart = !D.armed;
    for (Obj o : E().all("BP_StaticItemContainer_C"))
    {
        if (!VAL(o)) continue;
        bool h = false;
        if (E().hidden(o, h) && h) continue;
        V3 q;
        if (!E().loc(o, q)) continue;
        bool far = std::fabs(q.x) + std::fabs(q.y) > 1000;
        if (windowStart) D.winKnown.insert(o);
        auto it = D.known.find(o);
        bool was = it != D.known.end() && it->second;
        D.known[o] = far;
        if (!D.armed || !far || was || D.winKnown.count(o) || dropHas(o)) continue;
        if (sq(q.x - pp.x) + sq(q.y - pp.y) + sq(q.z - pp.z) > R2) continue;
        bool spawning = false;
        for (auto& L : D.loc) if (L.wait && !L.o && sq(q.x - L.p.x) + sq(q.y - L.p.y) < sq(300)) spawning = true;
        if (spawning) continue;
        cds.push_back(Cd{o, meshOf(o), q});
    }
    D.armed = true;
    if (cds.empty()) return;
    struct Pick
    {
        size_t ci;
        std::string sid;
        long long dec, cur;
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
                for (const auto& gi : ginst)
                {
                    const std::string& s = gi.st.sid;
                    if (s.empty() || qs(s) || !s2x_is::sidOk(s)) continue;
                    long long cur = 0;
                    if (!dCount(pw, s, cur)) continue;
                    cur += dWornN(wn, s);
                    long long dec = g0(D.base, s) - cur;
                    if (dec > best.dec) best = Pick{i, s, dec, cur};
                }
                if (best.dec > 0)
                {
                    picks.push_back(best);
                    ok = true;
                }
            }
        }
        auto m = D.m2s.find(cds[i].mesh);
        if (!ok && m != D.m2s.end())
        {
            Pick best{i, "", 0, 0};
            for (auto& s : m->second)
            {
                if (qs(s)) continue;
                long long cur = 0;
                if (!dCount(pw, s, cur)) continue;
                cur += dWornN(wn, s);
                long long dec = g0(D.base, s) - cur;
                if (dec > best.dec) best = Pick{i, s, dec, cur};
            }
            if (best.dec > 0)
            {
                picks.push_back(best);
                ok = true;
            }
        }
        if (!ok)
        {
            int& r = D.rej[cds[i].o];
            r += 1;
            if ((m != D.m2s.end() || isOn()) && r < 6) D.known[cds[i].o] = false;
        }
    }
    std::map<std::string, std::vector<size_t>> bySid;
    for (size_t k = 0; k < picks.size(); ++k) bySid[picks[k].sid].push_back(k);
    for (auto& kv : bySid)
    {
        long long total = picks[kv.second[0]].dec;
        long long k = (long long)kv.second.size();
        if (total < k) k = total;
        for (size_t j = 0; j < kv.second.size(); ++j)
        {
            Pick& pk = picks[kv.second[j]];
            if ((long long)j >= k) continue;
            long long n = total / k + ((long long)j < total % k ? 1 : 0);
            Cd& c = cds[pk.ci];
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
            LOG(sf("drop.seen sid=%s n=%lld mesh=%s pos=%.0f,%.0f,%.0f", p.sid.c_str(), n, p.mesh.c_str(), c.q.x, c.q.y, c.q.z));
        }
        D.base[kv.first] = picks[kv.second[0]].cur;
    }
}
std::string dropTok(int v) { return vTok(v); }
void dropIntake(double now)
{
    Drop& D = S().drop;
    for (int v = 0; v < E().views(); ++v)
    {
        std::string s;
        if (!PARTV("IDR", s, v) || s.empty()) continue;
        std::string tok = dropTok(v);
        int pid = E().viewPid(v);
        for (auto& ent : splitNE(s, '|'))
        {
            auto f = splitAll(ent, ';');
            if (f.size() != 7 && f.size() != 8) continue;
            std::string key = tok + ":" + f[0];
            if (D.rseen.count(key)) continue;
            D.rseen[key] = now;
            double seq, n, x, y, z;
            if (!fullInt(f[0], seq) || !s2x_is::sidOk(f[1]) || !fullInt(f[2], n) || !fullNum(f[3], x) || !fullNum(f[4], y) || !fullNum(f[5], z) || !wq(f[6])) continue;
            if (n < 1 || n > 100000 || qs(f[1]) || (!isOn() && !D.s2m.count(f[1]))) continue;
            dropHostAdd(pid, (long long)seq, tok, f[1], f[6], (long long)n, x, y, z, f.size() == 8 ? dStOk(f[7]) : std::string());
        }
    }
}
void dropClaimsIn(double now)
{
    Drop& D = S().drop;
    for (int v = 0; v < E().views(); ++v)
    {
        std::string s;
        if (!PARTV("IDU", s, v) || s.empty()) continue;
        std::string tok = dropTok(v);
        int pid = E().viewPid(v);
        for (auto& ent : splitNE(s, '|'))
        {
            auto f = splitAll(ent, ';');
            if (f.size() != 2 || f[1].empty()) continue;
            std::string key = tok + ":" + f[0];
            if (D.useen.count(key)) continue;
            D.useen[key] = now;
            const std::string id = f[1];
            bool okId = true;
            for (char c : id) if (!(isD(c) || c == '.')) okId = false;
            if (!okId) continue;
            if (pid < 0) continue;
            bool found = false;
            for (size_t i = 0; i < D.ents.size(); ++i)
            {
                if (D.ents[i].id != id) continue;
                found = true;
                D.ents.erase(D.ents.begin() + (long)i);
                for (size_t q = D.kept.size(); q-- > 0;)
                    if (D.kept[q].e.id == id) D.kept.erase(D.kept.begin() + (long)q);
                for (size_t q = D.takes.size(); q-- > 0;)
                    if (D.takes[q].id == id) D.takes.erase(D.takes.begin() + (long)q);
                D.takes.push_back(DTake{id, pid, now});
                LOG(sf("drop.take ok=1 pid=%d id=%s%s", pid, id.c_str(), ST().c_str()));
                break;
            }
            if (!found)
            {
                // A claim must name an entity the host actually registered. Accepting an
                // unknown id would let a client pre-claim a future/dropped-away item and
                // suppress it for everyone.
                const DTake* t = dTake(id);
                if (t && t->pid != pid)
                    LOGW(sf("drop.take ok=0 why=late pid=%d id=%s winner_pid=%d%s", pid, id.c_str(), t->pid, ST().c_str()));
                else if (!t)
                    LOGW(sf("drop.take ok=0 why=unknown_id pid=%d id=%s%s", pid, id.c_str(), ST().c_str()));
            }
        }
    }
}
void dropSnapIn()
{
    Drop& D = S().drop;
    std::string s;
    if (E().peerSilent())
    {
        if (nola::diag::enabled() && NOW() - D.silentAt >= 10.0)
        {
            D.silentAt = NOW();
            nola::diag::note("A4|ids|skip", "peer-silent", NOW(), [] {
                return std::string("drop.snap_skip why=peer_silent") + ST();
            });
        }
        return;
    }
    if (!PART("IDS", s) || s.empty()) return;
    if (D.snap && s == D.lastRaw) return;
    std::vector<DEnt> ents;
    std::vector<DTake> takes;
    std::string epoch;
    long long seq = -1;
    bool hasVer = false;
    int bad = 0;
    double now = NOW();
    if (s != "-")
    {
        for (auto& ent : splitNE(s, '|'))
        {
            auto f = splitAll(ent, ';');
            if (f.size() == 3 && f[0] == "V")
            {
                double v = 0;
                if (!f[1].empty() && fullInt(f[2], v)) { epoch = f[1]; seq = (long long)v; hasVer = true; }
                else ++bad;
                continue;
            }
            if ((f.size() == 10 || f.size() == 11) && f[0] == "E")
            {
                double owner, seqE, n, x, y, z;
                if (!fullInt(f[2], owner) || !fullInt(f[3], seqE) || !fullInt(f[5], n) || !fullNum(f[6], x) || !fullNum(f[7], y) || !fullNum(f[8], z)) { ++bad; continue; }
                if (!allOf(f[4], isW) || !wq(f[9]) || f[1].empty()) { ++bad; continue; }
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
                if (f.size() == 11) e.st = dStOk(f[10]);
                ents.push_back(e);
            }
            else if (f.size() == 3 && f[0] == "T")
            {
                double pid;
                if (!fullInt(f[2], pid) || f[1].empty()) { ++bad; continue; }
                takes.push_back(DTake{f[1], (int)pid, now});
            }
            else ++bad;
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
            return "drop.snap_skip why=bad_entry bad=" + std::to_string(bad) + " ents=" + std::to_string((int)ents.size()) + " takes=" + std::to_string((int)takes.size());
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
bool dRbOn() { return E().fnum("idroprb", 1) != 0; }
void dropRollback(double now)
{
    Drop& D = S().drop;
    if (D.rbAt <= 0 || now < D.rbAt) return;
    if (!HOST() || !dRbOn() || (D.kept.empty() && D.ents.empty()))
    {
        D.rbAt = 0;
        D.kept.clear();
        return;
    }
    std::optional<double> gt;
    if (D.rbGsOk) gt = D.rbGs;
    else gt = E().gameSecs();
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
        const DEnt& e = D.ents[i];
        if (e.gs <= 0 || e.gs <= *gt) continue;
        std::string did = e.id;
        int downer = e.owner;
        double dgs = e.gs;
        D.ents.erase(D.ents.begin() + (long)i);
        D.takes.push_back(DTake{did, 0, now});
        D.fail.erase(did);
        for (size_t j = D.cl.size(); j-- > 0;)
            if (D.cl[j].id == did) D.cl.erase(D.cl.begin() + (long)j);
        ++pruned;
        LOG(sf("drop.rb_prune id=%s pid=%d gt_s=%.0f drop_gt_s=%.0f", did.c_str(), downer, *gt, dgs));
    }
    if (pruned) LOG(sf("drop.rb_prune_sum n=%d", pruned));
    int back = 0;
    for (auto& k : D.kept)
    {
        if (k.restored)
        {
            if (*gt < k.gs) continue;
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
                LOG(sf("drop.rb_reapply id=%s gt_s=%.0f take_gt_s=%.0f", k.e.id.c_str(), *gt, k.gs));
            }
            continue;
        }
        if (k.gs <= *gt) continue;
        if (k.e.gs > 0 && k.e.gs > *gt) continue;
        const DTake* t = dTake(k.e.id);
        if (dEnt(k.e.id) || (t && t->pid != 0)) continue;
        for (size_t i = D.takes.size(); i-- > 0;)
            if (D.takes[i].id == k.e.id) D.takes.erase(D.takes.begin() + (long)i);
        for (size_t i = D.cl.size(); i-- > 0;)
            if (D.cl[i].id == k.e.id) D.cl.erase(D.cl.begin() + (long)i);
        D.fail.erase(k.e.id);
        DEnt e = k.e;
        e.t = now;
        D.ents.push_back(e);
        k.restored = true;
        ++back;
        LOG(sf("drop.rb_restore id=%s gt_s=%.0f take_gt_s=%.0f", e.id.c_str(), *gt, k.gs));
    }
    if (back) LOG(sf("drop.rb_restore_sum n=%d", back));
}
void dropClaim(DLoc& L, double now)
{
    Drop& D = S().drop;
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
        if (wornOk) cur += dWornN(wn, L.sid);
        C.base = cur - L.n;
    }
    {
        long long pc = 0;
        if (dCount(pw, L.sid, pc) && wornOk) pc += dWornN(wn, L.sid);
        C.peak = std::max(C.base, pc);
    }
    if (HOST())
    {
        bool had = false;
        for (size_t i = 0; i < D.ents.size(); ++i)
            if (D.ents[i].id == C.id)
            {
                auto gs = E().gameSecs();
                for (size_t q = D.kept.size(); q-- > 0;)
                    if (D.kept[q].e.id == C.id) D.kept.erase(D.kept.begin() + (long)q);
                if (dRbOn() && gs)
                {
                    D.kept.push_back(DKept{D.ents[i], *gs});
                    while (D.kept.size() > 64) D.kept.erase(D.kept.begin());
                }
                D.ents.erase(D.ents.begin() + (long)i);
                had = true;
                break;
            }
        if (had)
        {
            D.takes.push_back(DTake{C.id, 0, now});
            C.verdict = 1;
            LOG(sf("drop.claim_host ok=1 id=%s%s", C.id.c_str(), ST().c_str()));
        }
        else
        {
            C.verdict = -1;
            LOGW(sf("drop.claim_host ok=0 why=already_gone act=undo id=%s", C.id.c_str()));
        }
    }
    else
    {
        C.cseq = ++D.cseq;
        LOG(sf("drop.claim_req id=%s seq=%lld", C.id.c_str(), C.cseq));
    }
    D.cl.push_back(C);
}
bool dropClaimPending(double x, double y, double z, const std::string &mesh, Obj actor, const std::string &dkey,
                      double now)
{
    if (!g_st || !FON("idrop")) return false;
    Drop& D = S().drop;
    if (D.loc.empty()) return false;
    size_t bestIdx = D.loc.size();
    double bestD = 0;
    bool bestExactMesh = false;
    const V3 pos{x, y, z};
    for (size_t i = 0; i < D.loc.size(); ++i)
    {
        const DLoc& L = D.loc[i];
        if (!L.wait || L.o || L.gone || L.id.empty()) continue;
        if (!dkey.empty() && L.before.count(dkey)) continue;
        if (!L.mesh.empty() && L.mesh != mesh) continue;
        double dxy = std::sqrt(sq(x - L.p.x) + sq(y - L.p.y));
        double d3 = dDist(pos, L.p);
        if (dxy > 250.0 || d3 > 300.0) continue;
        bool exactMesh = !L.mesh.empty() && L.mesh == mesh;
        if (bestIdx == D.loc.size() || (exactMesh && !bestExactMesh) || (exactMesh == bestExactMesh && d3 < bestD))
        {
            bestIdx = i;
            bestD = d3;
            bestExactMesh = exactMesh;
        }
    }
    if (bestIdx == D.loc.size()) return false;
    DLoc L = D.loc[bestIdx];
    dropClaim(L, now);
    D.loc.erase(D.loc.begin() + (long)bestIdx);
    if (actor) D.done[actor] = now;
    LOG(sf("drop.claim_pending id=%s mesh=%s dist_cm=%.0f", L.id.c_str(), mesh.c_str(), bestD));
    return true;
}
bool dClaimHas(const std::string& id)
{
    for (auto& c : S().drop.cl) if (c.id == id) return true;
    return false;
}
void dropGone(Obj pw, double now)
{
    Drop& D = S().drop;
    if (D.loc.empty()) return;
    V3 pp;
    bool hp = E().loc(pw, pp);
    double nearR = F("idropnear", 600);
    for (size_t i = D.loc.size(); i-- > 0;)
    {
        DLoc& L = D.loc[i];
        if (L.gone)
        {
            if (!L.id.empty())
            {
                dropClaim(L, now);
                D.loc.erase(D.loc.begin() + (long)i);
            }
            else if (now - L.born > 20)
            {
                LOGW(sf("drop.gone_giveup why=no_host_id seq=%lld", L.seq));
                D.loc.erase(D.loc.begin() + (long)i);
            }
            continue;
        }
        if (!L.o) continue;
        bool gone = false;
        V3 q;
        if (!VAL(L.o)) gone = true;
        else if (E().loc(L.o, q))
        {
            if (std::fabs(q.x) + std::fabs(q.y) < 1000) gone = true;
            else L.last = q;
        }
        if (!gone) continue;
        Obj o = L.o;
        D.done[o] = now;
        L.o = 0;
        L.wait = false;
        bool near = hp && dDist(pp, L.last) < nearR;
        if (!near)
        {
            L.tries = 0;
            L.nextT = now + 2;
            LOG(sf("drop.stream_out id=%s act=respawn", L.id.c_str()));
            if (L.mine && L.id.empty()) D.loc.erase(D.loc.begin() + (long)i);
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
bool dropBind(DLoc& L)
{
    Drop& D = S().drop;
    Obj found = 0;
    double bd = 0;
    bool foundMesh = false;
    for (Obj o : E().all("BP_StaticItemContainer_C"))
    {
        if (!VAL(o) || dropHas(o) || D.done.count(o)) continue;
        bool h = false;
        if (E().hidden(o, h) && h) continue;
        V3 q;
        if (!dFar(o, q)) continue;
        if (L.before.count(dKey(o))) continue;
        double d = std::sqrt(sq(q.x - L.p.x) + sq(q.y - L.p.y));
        if (d > 250) continue;
        bool mMatch = !L.mesh.empty() && meshOf(o) == L.mesh;
        if (found)
        {
            if (foundMesh && !mMatch) continue;
            if (foundMesh == mMatch && d >= bd) continue;
        }
        found = o;
        bd = d;
        foundMesh = mMatch;
    }
    if (!found) return false;
    L.o = found;
    L.wait = false;
    L.before.clear();
    V3 q;
    if (E().loc(found, q)) L.last = q;
    std::string m = meshOf(found);
    LOG(sf("drop.bind id=%s actor=%s mesh=%s mesh_match=%d dist_cm=%.0f", L.id.c_str(), E().name(found).c_str(), m.c_str(), m == L.mesh ? 1 : 0, bd));
    dropIset(L);
    return true;
}
bool dropAdopt(DLoc& L)
{
    Drop& D = S().drop;
    Obj found = 0;
    double bd = 0;
    V3 bq{};
    for (Obj o : E().all("BP_StaticItemContainer_C"))
    {
        if (!VAL(o) || dropHas(o) || D.done.count(o)) continue;
        bool h = false;
        if (E().hidden(o, h) && h) continue;
        V3 q;
        if (!dFar(o, q)) continue;
        double d = dDist(q, L.p);
        if (d > 150.0 || (found && d >= bd)) continue;
        std::string m = meshOf(o);
        if (!L.mesh.empty() && m != L.mesh) continue;
        if (isOn())
        {
            bool ok = false;
            auto hv = isRead(o, InvWhere::Ground, ok, false);
            if (ok && !hv.empty())
            {
                bool sidMatch = false;
                for (const auto& inst : hv)
                    if (inst.st.sid == L.sid) { sidMatch = true; break; }
                if (!sidMatch) continue;
            }
            else if (L.mesh.empty()) continue;
        }
        else if (L.mesh.empty()) continue;
        found = o;
        bd = d;
        bq = q;
    }
    if (!found) return false;
    L.o = found;
    L.wait = false;
    L.before.clear();
    L.last = bq;
    L.tries = 0;
    D.known[found] = true;
    LOG(sf("drop.adopt id=%s actor=%s mesh=%s dist_cm=%.0f", L.id.c_str(), E().name(found).c_str(), meshOf(found).c_str(), bd));
    dropIset(L);
    return true;
}
void dropSync(Obj pw, double now)
{
    Drop& D = S().drop;
    if (D.loc.empty() && D.ents.empty() && D.fail.empty()) return;
    int me = E().myPid();
    bool valid = HOST() || D.snap;
    if (valid)
    {
        for (auto& L : D.loc)
        {
            if (!L.id.empty() || !L.mine) continue;
            for (auto& e : D.ents)
                if (e.owner == me && e.seq == L.seq && e.sid == L.sid && dDist(V3{e.x, e.y, e.z}, L.p) < 150)
                {
                    L.id = e.id;
                    LOG(sf("drop.local_id seq=%lld id=%s", L.seq, e.id.c_str()));
                    break;
                }
        }
        for (size_t i = D.loc.size(); i-- > 0;)
        {
            DLoc& L = D.loc[i];
            if (L.id.empty() || dEnt(L.id)) continue;
            if (VAL(L.o))
            {
                gHide(L.o);
                D.done[L.o] = now;
            }
            LOG(sf("drop.local_hide why=gone_from_registry id=%s", L.id.c_str()));
            D.loc.erase(D.loc.begin() + (long)i);
        }
    }
    V3 pp;
    bool hp = E().loc(pw, pp);
    bool open = E().worldOpen();
    for (auto it = D.fail.begin(); it != D.fail.end();)
        if (now > it->second) it = D.fail.erase(it); else ++it;
    if (valid && hp && open)
    {
        double rng = F("idropspawn", 4000);
        for (auto& e : D.ents)
        {
            bool have = false;
            for (auto& L : D.loc) if (L.id == e.id) have = true;
            if (have || dClaimHas(e.id) || dTake(e.id) || D.fail.count(e.id)) continue;
            if (dDist(V3{e.x, e.y, e.z}, pp) > rng) continue;
            if ((long long)D.loc.size() >= FI("idropmax", 60)) break;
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
            D.loc.push_back(L);
        }
    }
    for (size_t i = D.loc.size(); i-- > 0;)
    {
        DLoc& L = D.loc[i];
        if (L.o && !L.iset && now >= L.nextT)
        {
            L.nextT = now + 1;
            dropIset(L);
        }
        if (L.o || L.gone || L.id.empty()) continue;
        if (!L.wait)
        {
            if (now < L.nextT || !open || !hp || dDist(L.p, pp) > F("idropspawn", 4000)) continue;
            if (dropAdopt(L)) continue;
            L.before.clear();
            for (Obj o : E().all("BP_StaticItemContainer_C")) if (VAL(o)) L.before.insert(dKey(o));
            std::vector<s2x_is::IState> sw;
            bool si = isOn() && !L.st.empty() && s2x_is::decList(L.st, sw) && !sw.empty() && sw[0].sid == L.sid;
            bool sp = si ? E().natSpawnI(sw[0], L.p.x, L.p.y, L.p.z + F("idropz", 30)) : E().spawnItem(L.sid, L.p.x, L.p.y, L.p.z + F("idropz", 30));
            if (si && sp)
            {
                L.iset = true;
                LOG(sf("drop.spawn_state id=%s state=%s", L.id.c_str(), lf_q(s2x_is::show(sw[0])).c_str()));
            }
            if (!sp)

            {
                L.tries += 1;
                L.nextT = now + 3;
                LOGW(sf("drop.spawn_fail ok=0 sid=%s id=%s try=%d", L.sid.c_str(), L.id.c_str(), L.tries));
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
        if (dropBind(L)) continue;
        if (now - L.spawnT > 5)
        {
            L.wait = false;
            L.tries += 1;
            L.nextT = now + 2;
            LOGW(sf("drop.spawn_timeout ok=0 id=%s wait_s=5 try=%d", L.id.c_str(), L.tries));
            if (L.tries >= 3)
            {
                D.fail[L.id] = now + 30;
                D.loc.erase(D.loc.begin() + (long)i);
            }
        }
    }
}
std::vector<DClaim*> dGroup(DClaim& C, bool& pend, double now)
{
    std::vector<DClaim*> g{&C};
    pend = false;
    if (F("idropgrp", 1) != 1) return g;
    Drop& D = S().drop;
    std::vector<DClaim*> all;
    for (auto& X : D.cl)
        if (!X.done && X.sid == C.sid) all.push_back(&X);
    std::stable_sort(all.begin(), all.end(), [](const DClaim* a, const DClaim* b) { return a->t < b->t; });
    double gap = F("idropfix", 0.8);
    std::vector<DClaim*> cl;
    for (DClaim* X : all)
    {
        if (!cl.empty() && X->t - cl.back()->t > gap)
        {
            if (std::find(cl.begin(), cl.end(), &C) != cl.end()) break;
            cl.clear();
        }
        cl.push_back(X);
    }
    g.clear();
    for (DClaim* X : cl)
    {
        if (X->verdict == 0 || now - X->t < gap) pend = true;
        if (X->verdict == C.verdict) g.push_back(X);
    }
    return g;
}
void dResolve(DClaim& C, int me, double now)
{
    if (C.verdict != 0) return;
    Drop& D = S().drop;
    if ((HOST() || D.snap) && dTake(C.id))
    {
        const DTake* t = dTake(C.id);
        C.verdict = t->pid == me ? 1 : -1;
        LOG(sf("drop.verdict ok=%d id=%s res=%s", C.verdict > 0 ? 1 : 0, C.id.c_str(), C.verdict > 0 ? "mine" : "lost"));
    }
    else if (now - C.t > F("idropverdict", 12))
    {
        if (!C.baseKnown || C.peak <= C.base)
        {
            C.verdict = -1;
            LOGW(sf("drop.verdict ok=0 why=%s act=drop_claim id=%s",
                    !C.baseKnown ? "no_pre_sample" : "no_count_gain", C.id.c_str()));
        }
        else
        {
            C.verdict = 1;
            LOGW(sf("drop.verdict ok=1 why=timeout act=keep id=%s", C.id.c_str()));
        }
    }
}
void dropSettle(Obj pw, double now)
{
    Drop& D = S().drop;
    int me = E().myPid();
    bool grp = F("idropgrp", 1) == 1;
    if (grp)
        for (auto& C : D.cl) dResolve(C, me, now);
    for (auto& C0 : D.cl)
    {
        if (!grp) dResolve(C0, me, now);
        if (C0.verdict == 0 || C0.done || now - C0.t < F("idropfix", 0.8)) continue;
        bool pend = false;
        std::vector<DClaim*> G = dGroup(C0, pend, now);
        if (pend) continue;
        DClaim& C = *G.front();
        for (DClaim* g : G) g->done = true;
        long long n = 0, base = C.base;
        std::vector<std::string> gids;
        for (DClaim* g : G)
        {
            n += g->n;
            base = std::min(base, g->base);
            gids.push_back(g->id);
        }
        long long cur = 0;
        if (!dCount(pw, C.sid, cur))
        {
            LOGW(sf("drop.settle ok=0 why=count_unreadable id=%s", C.id.c_str()));
            continue;
        }
        {
            std::map<std::string, long long> wn;
            if (wornCounts(pw, wn)) cur += dWornN(wn, C.sid);
        }
        bool pkOn = F("idroppeak", 1) == 1;
        long long peak = cur;
        if (pkOn)
            for (DClaim* g : G) peak = std::max(peak, g->peak);
        long long got = (pkOn ? peak : cur) - base;
        long long gone = pkOn && cur < peak ? peak - cur : 0;
        if (G.size() > 1) LOG(sf("drop.settle_group ids=%s claims=%d sid=%s n=%lld base=%lld cur=%lld", join(gids, ",").c_str(), (int)G.size(), C.sid.c_str(), n, base, cur));
        std::vector<s2x_is::IState> want;
        std::vector<s2x_is::Inst> nw;
        bool iso = isOn() && C.hasBefore;
        for (DClaim* g : G)
        {
            std::vector<s2x_is::IState> w;
            if (g->st.empty() || !s2x_is::decList(g->st, w) || w.empty())
            {
                iso = false;
                break;
            }
            want.insert(want.end(), w.begin(), w.end());
        }
        if (iso && want.empty()) iso = false;
        if (iso) nw = dNew(pw, C, iso);
        std::vector<std::string> ilg;
        if (C.verdict > 0)
        {
            D.nTake += (long long)G.size();
            if (got <= 0) LOG(sf("drop.settle ok=1 act=keep why=no_delta id=%s sid=%s base=%lld cur=%lld", C.id.c_str(), C.sid.c_str(), base, cur));
            else if (got < n)
            {
                std::vector<s2x_is::IState> mk = iso ? s2x_is::minus(want, s2x_is::common(want, s2x_is::expand(nw, false))) : std::vector<s2x_is::IState>();
                if ((long long)mk.size() > n - got) mk.resize((size_t)(n - got));
                long long k = iso ? isPutN(pw, InvWhere::Pawn, C.sid, n - got, mk, ilg) : 0;
                if (n - got - k > 0) E().createItem(C.sid, 0, n - got - k);
                D.nFix += 1;
                LOG(sf("drop.settle ok=1 act=add id=%s sid=%s got=%lld want=%lld add=%lld", C.id.c_str(), C.sid.c_str(), got, n, n - got));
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
                if (rmn - k > 0) rmP(C.sid, rmn - k);
                D.nFix += 1;
                LOG(sf("drop.settle ok=1 act=remove id=%s sid=%s got=%lld want=%lld rm=%lld", C.id.c_str(), C.sid.c_str(), got, n, rmn));
            }
            else LOG(sf("drop.settle ok=1 act=exact id=%s sid=%s got=%lld", C.id.c_str(), C.sid.c_str(), got));
            if (iso && got > 0)
            {
                bool ok = false;
                auto nw2 = dNew(pw, C, ok);
                if (ok)
                {
                    s2x_is::Plan p = s2x_is::plan(want, nw2);
                    for (auto& a : p.apply)
                    {
                        bool r = E().natApplyI(nw2[(size_t)a.first].uid, a.second);
                        ilg.push_back("={" + s2x_is::show(nw2[(size_t)a.first].st) + "}->{" + s2x_is::show(a.second) + "}" + (r ? "" : "(err)"));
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
                    for (auto& i : nw) left.push_back(i.n);
                    k = isRmN(pw, InvWhere::Pawn, C.sid, tk, want, nw, left, ilg);
                }
                if (tk - k > 0) rmP(C.sid, tk - k);
                LOG(sf("drop.settle_lose act=take_back id=%s sid=%s rm=%lld", C.id.c_str(), C.sid.c_str(), tk));
            }
            else LOG(sf("drop.settle_lose act=noop id=%s sid=%s", C.id.c_str(), C.sid.c_str()));
        }
        if (!ilg.empty()) LOG(sf("drop.settle_state id=%s ops=%s", C.id.c_str(), lf_q(join(ilg, " ")).c_str()));
    }
    for (size_t i = D.cl.size(); i-- > 0;)
        if (D.cl[i].done && now - D.cl[i].t > 20) D.cl.erase(D.cl.begin() + (long)i);
}
void dropTick()
{
    State& st = S();
    Drop& D = st.drop;
    if (!FON("idrop"))
    {
        dropClear("idrop=0");
        return;
    }
    Obj pw = E().pawn();
    if (!VAL(pw)) return;
    if (!dropTbl() && !isOn()) return;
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
            D.baseAt = -1e9;
            D.armed = false;
        }
        D.snapEpoch.clear();
        D.snapSeq = 0;
        D.snapSeen = -1;
        D.lastBody.clear();
        D.lastRaw.clear();
        if (!D.wk.empty() && HOST() && dRbOn() && (!D.kept.empty() || !D.ents.empty()))
        {
            D.rbAt = now + F("idroprbsec", 3);
            auto g0 = E().gameSecs();
            D.rbGsOk = g0.has_value();
            if (g0) D.rbGs = *g0;
        }
        D.wk = wk;
    }
    if (HOST()) dropRollback(now);
    dropPre(now);
    dropScan(pw, now);
    if (HOST())
    {
        dropIntake(now);
        dropClaimsIn(now);
    }
    else dropSnapIn();
    dropGone(pw, now);
    dropSync(pw, now);
    dropSettle(pw, now);
    std::set<std::string> want;
    for (auto& L : D.loc) if (L.o) want.insert(L.sid);
    std::set<std::string> pk;
    if (F("idroppeak", 1) == 1)
        for (auto& C : D.cl) if (!C.done) pk.insert(C.sid);
    Counts tb;
    if (!want.empty() || !pk.empty())
    {
        const bool readable = E().invReadable(pw);
        if (nola::diag::enabled())
            nola::diag::note("P1|drop|tb", readable ? "readable" : "unreadable", NOW(), [&] {
                return std::string("drop.tb ok=") + (readable ? "1" : "0") + " where=" + inv_where_name(InvWhere::Pawn) +
                       " want=" + std::to_string(want.size()) + " pk=" + std::to_string(pk.size());
            });
        if (readable)
        {
            Counts natCur;
            const bool hasNat = E().natItems(pw, inv_where_id(InvWhere::Pawn), true, natCur);
            std::map<std::string, long long> wn;
            const bool wornOk = wornCounts(pw, wn);
            auto getCount = [&](const std::string& s, long long& out) -> bool {
                if (hasNat)
                {
                    auto it = natCur.find(s);
                    out = it == natCur.end() ? 0 : it->second;
                }
                else if (!dCountR(pw, s, out, readable))
                    return false;
                if (wornOk) out += dWornN(wn, s);
                return true;
            };
            for (auto& s : want)
            {
                long long c = 0;
                if (getCount(s, c)) tb[s] = c;
            }
            for (auto& s : pk)
            {
                auto it = tb.find(s);
                long long c = 0;
                if (it != tb.end())
                {
                    c = it->second;
                    if (nola::diag::enabled())
                        nola::diag::note("P1|drop|tb", "reuse", NOW(), [&] {
                            return "drop.tb act=reuse sid=" + s + " n=" + std::to_string(c);
                        });
                }
                else if (!getCount(s, c))
                    continue;
                else
                {
                    tb[s] = c;
                    if (nola::diag::enabled())
                        nola::diag::note("P1|drop|tb", "fallback", NOW(), [&] {
                            return "drop.tb act=fallback sid=" + s + " n=" + std::to_string(c);
                        });
                }
                for (auto& C : D.cl) if (!C.done && C.sid == s && c > C.peak) C.peak = c;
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
            for (auto& s : want) D.tbi[s];
            for (auto& i : v)
                if (want.count(i.st.sid)) D.tbi[i.st.sid].insert(i.uid);
        }
    }
    auto prune = [&](std::map<std::string, double>& m, double age) {
        for (auto it = m.begin(); it != m.end();)
            if (now - it->second > age) it = m.erase(it); else ++it;
    };
    prune(D.rseen, 300);
    prune(D.useen, 300);
    for (auto it = D.done.begin(); it != D.done.end();)
        if (now - it->second > 10) it = D.done.erase(it); else ++it;
    for (size_t i = D.takes.size(); i-- > 0;)
        if (HOST() && now - D.takes[i].t > 90) D.takes.erase(D.takes.begin() + (long)i);
}
std::string dropOutR()
{
    if (!g_env || HOST() || !FON("idrop")) return "";
    Drop& D = S().drop;
    double now = NOW();
    std::vector<std::string> r;
    for (auto& L : D.loc)
    {
        if (!L.mine || !L.id.empty() || now - L.born > 20) continue;
        r.push_back(sf("%lld;%s;%lld;%.0f;%.0f;%.0f;%s", L.seq, L.sid.c_str(), L.n, L.p.x, L.p.y, L.p.z, L.mesh.c_str()) + (L.st.empty() ? std::string() : ";" + L.st));
    }
    return r.empty() ? std::string() : "#IDR:" + join(r, "|");
}
std::string dropOutU()
{
    if (!g_env || HOST() || !FON("idrop")) return "";
    Drop& D = S().drop;
    double now = NOW();
    std::vector<std::string> r;
    for (auto& C : D.cl)
    {
        // A claim needs a real pre-vanish sample and a count gain. Without the
        // sample, base = cur - n makes "got == n" by construction, which hides a
        // container the player never actually picked up.
        if (!C.baseKnown || C.peak <= C.base) continue;
        if (C.verdict == 0 && now - C.t < F("idropverdict", 12)) r.push_back(sf("%lld;%s", C.cseq, C.id.c_str()));
    }
    return r.empty() ? std::string() : "#IDU:" + join(r, "|");
}
std::string dropOutS()
{
    if (!g_env || !HOST() || !FON("idrop")) return "";
    Drop& D = S().drop;
    double now = NOW();
    std::vector<std::string> r;
    for (auto& e : D.ents) r.push_back(sf("E;%s;%d;%lld;%s;%lld;%.0f;%.0f;%.0f;%s", e.id.c_str(), e.owner, e.seq, e.sid.c_str(), e.n, e.x, e.y, e.z, e.mesh.c_str()) + (e.st.empty() ? std::string() : ";" + e.st));
    for (auto& t : D.takes) if (now - t.t < 60) r.push_back(sf("T;%s;%d", t.id.c_str(), t.pid));
    if (r.empty() && !D.ever) return std::string();
    if (D.snapEpoch.empty()) D.snapEpoch = std::to_string((long long)(now * 1000.0)) + "-" + std::to_string((long long)E().addr(E().pawn()));
    std::string body = join(r, "|");
    if (D.snapSeq == 0 || body != D.lastBody)
    {
        ++D.snapSeq;
        D.lastBody = body;
    }
    std::string ver = "V;" + D.snapEpoch + ";" + std::to_string(D.snapSeq);
    return body.empty() ? "#IDS:" + ver : "#IDS:" + ver + "|" + body;
}
