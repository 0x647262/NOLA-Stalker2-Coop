#include "s2m_quest_internal.h"

#include "s2m_solo_logic.h"

namespace s2m_quest
{
namespace detail
{
bool vaultRestoreEvKind(const std::string &type)
{
    return type == "OnPlayerGetItem" || type == "OnPlayerLostItem" || type == "OnMoneyAmountReached" ||
           type == "OnGetCompatibleAttachment";
}
void evCmd(const std::vector<std::string> &w)
{
    if (fl("qevent", 0) != 1)
        return;
    if (w.size() < 2)
    {
        log(nola::LogLevel::Warn, "quest.qev_cmd ok=0 why=missing_sid");
        return;
    }
    const std::string &sid = w[1];
    const EvRow *r = evRow(sid);
    if (!r)
    {
        log("quest.qev_skip why=not_listed sid=" + lf_q(sid));
        return;
    }
    Trig &T = trigSt();
    double t = now();
    if (host())
    {
        T.sent[sid] = t;
        T.hfire[sid] = t;
        log(fmt("quest.qev_fire role=host sid=%s type=%s quest=%s", sid.c_str(), lf_q(r->type).c_str(),
                lf_q(r->q).c_str()));
        return;
    }
    // A vault.restore re-creates the items, money and modded attachments the player already carried before
    // the save/load. Those re-materialisations fire vanilla inventory/money/attachment events that were never new
    // progress for this timeline, so they must not be relayed to the Host (which would advance the quest branch).
    if (vaultRestoreEvKind(r->type) && E->vault_restore_busy())
    {
        log(fmt("quest.qev_skip why=vault_restore sid=%s type=%s quest=%s", sid.c_str(), r->type.c_str(),
                lf_q(r->q).c_str()));
        return;
    }
    if (fl("qdmir", 1) == 1 && S.qc)
    {
        auto m = S.qc->mir.find(sid);
        if (m != S.qc->mir.end() && t - m->second <= fl("qcatchgap", 5))
        {
            S.qc->mir.erase(m);
            log(fmt("quest.qev_skip why=catchup_echo sid=%s", sid.c_str()));
            return;
        }
    }
    if (haEchoEnd(sid, t))
    {
        log(fmt("quest.qev_skip why=active_set_echo sid=%s", sid.c_str()));
        return;
    }
    auto sv = T.sent.find(sid);
    if (t - (sv == T.sent.end() ? -1000.0 : sv->second) <= evReWindow(sid))
    {
        log(fmt("quest.qev_skip why=cooldown sid=%s age_s=%.1f", sid.c_str(), t - sv->second));
        return;
    }
    T.qn += 1;
    T.sent[sid] = t;
    T.out.push_back({sid, t, T.qn, haRelayN(sid)});
    log(fmt("quest.qev_fire role=client sid=%s seq=%lld type=%s quest=%s", sid.c_str(), T.qn, lf_q(r->type).c_str(),
            lf_q(r->q).c_str()));
}
void qdClient(Qd &D, double t)
{
    std::string s;
    if (has_part("QD", s) && starts(s, "h,"))
    {
        D.peer = true;
        size_t sc = s.find(';');
        std::string head = sc == std::string::npos ? s : s.substr(0, sc);
        std::string list = sc == std::string::npos ? std::string() : s.substr(sc + 1);
        auto p = split_keep(head, ',');
        std::optional<long long> rn;
        std::optional<std::string> rsid;
        std::string hr;
        bool okp = (p.size() == 4 || p.size() == 5) && p[0] == "h" && all_digits(p[2]);
        if (okp && p.size() == 5 && !p[4].empty() && !all_digits(p[4]))
            okp = false;
        if (okp)
        {
            D.peerJ = p[1];
            rn = std::atoll(p[2].c_str());
            rsid = p[3];
            hr = p.size() == 5 ? p[4] : std::string();
        }
        else
            D.peerJ.reset();
        if (!hr.empty())
            D.hrep = std::atoll(hr.c_str());
        else
            D.hrep.reset();
        D.hpend.clear();
        for (auto &sid : gm(list, '|'))
            D.hpend.insert(sid);
        int sess = E->peer_sessions();
        if (rn && (!D.hsess || *D.hsess != sess))
        {
            D.hsess = sess;
            D.rnDone = *rn;
        }
        else if (rn && *rn < D.rnDone)
            D.rnDone = *rn;
        else if (rn && *rn > D.rnDone)
        {
            D.rnDone = *rn;
            D.nroll += 1;
            if (S.trig && rsid && *rsid != "-")
            {
                S.trig->sent.erase(*rsid);
                auto it = S.trig->bySid.find(*rsid);
                if (it != S.trig->bySid.end() && it->second < S.trig->insideIdx.size())
                    S.trig->insideIdx[it->second] = 0;
            }
            if (S.trig && fl("qdroll1", 1) == 1 && !S.trig->sent.empty())
            {
                log(fmt("quest.qdiv act=drop_steps why=rollback rn=%lld count=%d", *rn,
                        static_cast<int>(S.trig->sent.size())));
                D.ndrop += static_cast<int>(S.trig->sent.size());
                S.trig->sent.clear();
            }
            QdRoll R;
            R.sid = rsid ? *rsid : std::string("-");
            R.rn = *rn;
            R.at = t;
            D.roll = R;
        }
    }
    else
    {
        D.peer = false;
        D.peerJ.reset();
        D.hpend.clear();
    }
    if (D.roll)
        qdRoll(D, t);
    Id pw = E->pawn();
    if (pw && pw != D.pawnAt)
    {
        if (D.pawnAt && S.trig && fl("qdroll1", 1) == 1)
        {
            int n = 0;
            for (auto it = S.trig->sent.begin(); it != S.trig->sent.end();)
            {
                if (it->second < t)
                {
                    it = S.trig->sent.erase(it);
                    ++n;
                }
                else
                    ++it;
            }
            if (n > 0)
            {
                D.ndrop += n;
                log(fmt("quest.qdiv act=drop_steps why=new_pawn count=%d", n));
            }
        }
        D.pawnAt = pw;
    }
    bool hold = false;
    double young = fl("qdivm", 20) + 15;
    if (S.trig)
    {
        for (auto &[sid, at] : S.trig->sent)
        {
            if (t - at < young || D.hpend.count(sid))
            {
                hold = true;
                break;
            }
        }
    }
    if (hold || D.roll)
    {
        auto &Q = SQ();
        Q.csNext = std::max(Q.csNextSet ? Q.csNext : 0.0, t + 2);
        Q.csNextSet = true;
    }
    D.hold = hold;
}
uint32_t qcHash(std::string_view s)
{
    uint32_t h = 5381;
    for (unsigned char c : s)
        h = h * 33u + c;
    return h;
}
Qc &qcSt()
{
    if (!S.qc)
        S.qc.emplace();
    return *S.qc;
}
bool qcTab(Qc &C)
{
    if (C.loaded != 0)
        return C.loaded > 0;
    C.loaded = -1;
    std::string text;
    if (!E->data("s2u_qcatch.tsv", text))
    {
        log(nola::LogLevel::Warn, "quest.qcatch_load ok=0 why=not_found file=s2u_qcatch.tsv");
        return false;
    }
    for (auto &ln : lines(text))
    {
        auto c = split_keep(ln, '\t');
        if (c.size() < 3 || c[0].empty())
            continue;
        QcRow r;
        r.q = c[1];
        if (c[2] != "-")
            r.nodes = words(c[2]);
        r.add = c.size() > 3 && c[3] == "A";
        if (c.size() > 4 && c[4] != "-")
            for (auto &w : words(c[4]))
            {
                size_t e = w.find('='), k = w.rfind(':');
                if (e == std::string::npos || k == std::string::npos || k < e)
                    continue;
                r.item[w.substr(0, e)] = {w.substr(e + 1, k - e - 1), std::max(1, std::atoi(w.c_str() + k + 1))};
            }
        if (r.nodes.empty() && !r.add)
            continue;
        C.byH[qcHash(c[0])] = c[0];
        C.tab[c[0]] = std::move(r);
    }
    if (C.tab.empty())
    {
        log(nola::LogLevel::Warn, "quest.qcatch_load ok=0 why=empty file=s2u_qcatch.tsv");
        return false;
    }
    C.loaded = 1;
    return true;
}
// The scene follow owns exactly the `V` rows of qmute_client.txt. A relayed or save.quest
// copy of one of those nodes starts the same video the scene follow starts, so with
// qscenevid on it must not be replayed here. The list is the same file solo loads, so the
// two owners can never disagree; without it the old replay behaviour is kept.
const std::set<std::string> *sceneVideoSids()
{
    static std::set<std::string> sids;
    static bool loaded = false;
    if (loaded)
        return sids.empty() ? nullptr : &sids;
    loaded = true;
    std::string text;
    if (!E->data("qmute_client.txt", text))
        return nullptr;
    for (auto &ln : lines(text))
    {
        auto c = split_keep(ln, '\t');
        if (c.size() < 2 || c[0] != "V" || c[1].empty())
            continue;
        sids.insert(c[1]);
    }
    return sids.empty() ? nullptr : &sids;
}
bool playVideoSceneOwned(const std::optional<std::string> &sid)
{
    if (!sid || fl("qscene", 1) != 1 || fl("qscenevid", 1) != 1 || !solo::is_playvideo_node(*sid))
        return false;
    const std::set<std::string> *vs = sceneVideoSids();
    return vs && vs->count(*sid) > 0;
}
void qcReach(const std::string &sid)
{
    if (fl("qcatch", 1) != 1)
        return;
    qcSt().own[sid] = now();
}
bool qcPeerUp(int v)
{
    return v == 0 ? E->peer_state() == 1 : E->peer_state_v(v) == 1;
}
void qcPeer(Qc &C, int v, const std::string &s, double t)
{
    std::map<std::string, double> nw;
    auto &old = C.peer[static_cast<size_t>(v)];
    size_t sc = s.find(';');
    std::string list = sc == std::string::npos ? std::string() : s.substr(sc + 1);
    for (auto &ent : gm(list, '|'))
    {
        size_t c = ent.find(':');
        if (c != 8)
            continue;
        std::string h = ent.substr(0, c), a = ent.substr(c + 1);
        bool hex = all_digits(a);
        for (char ch : h)
            if (!std::isxdigit(static_cast<unsigned char>(ch)))
                hex = false;
        if (!hex)
            continue;
        auto it = C.byH.find(static_cast<uint32_t>(std::strtoul(h.c_str(), nullptr, 16)));
        if (it == C.byH.end())
            continue;
        double tp = t - std::atof(a.c_str());
        auto o = old.find(it->second);
        if (o != old.end() && std::fabs(o->second - tp) <= 3)
            tp = o->second;
        nw[it->second] = tp;
    }
    old = std::move(nw);
}
void qcBuild(Qc &C, double t)
{
    struct A
    {
        const std::string *sid;
        double age;
    };
    std::vector<A> arr;
    double keep = fl("qcatchkeep", 600);
    for (auto &[sid, at] : C.own)
    {
        double age = t - at;
        if (age >= 0 && age <= keep && C.tab.count(sid))
            arr.push_back({&sid, age});
    }
    std::stable_sort(arr.begin(), arr.end(), [](const A &a, const A &b) { return a.age < b.age; });
    std::vector<std::string> v;
    size_t lim = static_cast<size_t>(std::max(0.0, fl("qcatchn", 32)));
    for (size_t i = 0; i < arr.size() && i < lim; ++i)
        v.push_back(fmt("%08x:%d", qcHash(*arr[i].sid), static_cast<int>(std::floor(arr[i].age))));
    C.out = fmt("#QF:%d;%s", static_cast<int>(v.size()), join(v, "|").c_str());
    C.outAt = t;
}
bool qcHeld(const std::string &sid)
{
    if (!S.qd)
        return false;
    if (host())
        return S.qd->pend.count(sid) > 0 || S.qd->wonV.count(sid) > 0;
    return S.qd->roll.has_value();
}
bool qcSynced(const Qc &C, const std::string &sid, double tp)
{
    double keep = fl("qcatchkeep", 600);
    auto o = C.own.find(sid);
    if (o != C.own.end() && o->second >= tp - keep)
        return true;
    auto d = C.done.find(sid);
    return d != C.done.end() && tp <= d->second + keep;
}
void qcEnd(Qc &C, bool ok, double t, const std::string &why)
{
    QcEp P = *C.cur;
    C.cur.reset();
    C.done[P.sid] = P.tp;
    auto it = C.tab.find(P.sid);
    std::string q = it != C.tab.end() ? it->second.q : std::string("?");
    std::string ns = it != C.tab.end() ? join(it->second.nodes, ",") : std::string("-");
    if (ok)
        C.nok += 1;
    else
        C.nmiss += 1;
    log(fmt(
        "quest.qcatch ok=%d why=%s role=%s sid=%s quest=%s%s age_s=%.0f rounds=%d nodes=%s item_held=%d item_add=%d",
        ok ? 1 : 0, ok ? "caught_up" : lf_q(why).c_str(), host() ? "host" : "client", P.sid.c_str(), q.c_str(),
        vwho(P.v).c_str(), t - P.tp, P.rounds, ns.empty() ? "-" : lf_q(ns).c_str(), P.iheld, P.added ? 1 : 0));
}
bool qcItemWait(const QcRow &R, const std::string &n, QcEp &P, double t)
{
    auto f = R.item.find(n);
    if (f == R.item.end() || fl("qcatchitem", 30) <= 0)
        return false;
    Id pw = E->pawn();
    if (!pw || E->count(pw, f->second.first) >= f->second.second)
        return false;
    if (t - P.first >= fl("qcatchitem", 30))
        return false;
    if (!P.iw.count(n))
    {
        P.iw.insert(n);
        P.iheld += 1;
        qcSt().nitem += 1;
    }
    return true;
}
bool qcBusy(Qc &C)
{
    std::string why;
    if (!E->busy(why))
    {
        C.busy.clear();
        return false;
    }
    if (C.busy.empty())
        C.ndefer += 1;
    C.busy = why.empty() ? std::string("busy") : why;
    return true;
}
void qcRound(Qc &C, double t)
{
    QcEp &P = *C.cur;
    auto o = C.own.find(P.sid);
    if (o != C.own.end() && o->second >= P.first - 1)
    {
        qcEnd(C, true, t, "");
        return;
    }
    if (t - P.last < fl("qcatchgap", 5))
        return;
    auto it = C.tab.find(P.sid);
    if (it == C.tab.end())
    {
        qcEnd(C, false, t, "not_listed");
        return;
    }
    const QcRow &R = it->second;
    int tries = static_cast<int>(fl("qcatchtry", 3));
    bool iw = false;
    for (auto &n : R.nodes)
        if (qcItemWait(R, n, P, t))
            iw = true;
    bool last = false;
    if (P.rounds >= tries || R.nodes.empty())
    {
        if (iw)
            return;
        if (P.iheld > 0 && !P.flush)
            last = true;
        else if (R.add && !P.added && fl("qcatchs2c", 1) == 1 && C.s2c.count(P.sid) && C.s2c[P.sid] >= P.tp - 30)
        {
            qcEnd(C, false, t, "itemadd_ran_s2c");
            return;
        }
        else if (R.add && !P.added && fl("qcatchadd", 1) == 1)
        {
            if (qcBusy(C))
                return;
            std::string e;
            P.added = true;
            P.last = t;
            if (aaCall("XStartQuestNodeBySID", P.sid, e))
                C.nadd += 1;
            else
                P.err = e;
            return;
        }
        else
        {
            qcEnd(C, false, t,
                  P.added     ? (P.err.empty() ? std::string("itemadd_no_effect") : "itemadd_failed:" + P.err)
                  : P.ok == 0 ? "call_failed:" + P.err
                              : std::string("no_active_node"));
            return;
        }
    }
    if (qcBusy(C))
        return;
    if (last)
        P.flush = true;
    else
        P.rounds += 1;
    P.last = t;
    for (auto &n : R.nodes)
    {
        if (!last && qcItemWait(R, n, P, t))
            continue;
        std::string e;
        if (P.rounds == 1 && host() && on("cjoin", 0) && E->mq_sid(n))
            E->cj_cause(n);
        if (!host() && fl("qdmir", 1) == 1)
            C.mir[n] = t;
        if (aaCall("XEndQuestNodeBySID", n, e))
        {
            P.ok += 1;
            if (host() && S.trig)
                S.trig->fired[n] = t;
        }
        else
            P.err = e;
    }
}
void qcTick()
{
    if (fl("qcatch", 1) != 1)
    {
        if (S.qc)
        {
            S.qc->cur.reset();
            S.qc->out.clear();
        }
        return;
    }
    Qc &C = qcSt();
    double t = now();
    Id pw = E->pawn();
    if (!pw && C.goneAt < 0)
        C.goneAt = t;
    if (pw && pw != C.pawnAt)
    {
        if (C.cur)
            qcEnd(C, false, t, "reloaded");
        double cut = C.goneAt >= 0 ? C.goneAt : t;
        for (auto it = C.own.begin(); it != C.own.end();)
            it = it->second < cut ? C.own.erase(it) : std::next(it);
        for (auto it = C.s2c.begin(); it != C.s2c.end();)
            it = it->second < cut ? C.s2c.erase(it) : std::next(it);
        C.done.clear();
        C.hostOnly.clear();
        C.divMuted.clear();
        C.pawnAt = pw;
        C.loadAt = t;
    }
    if (pw)
        C.goneAt = -1;
    int NV = host() ? nv() : 1;
    bool up = false;
    for (int v = 0; v < NV; ++v)
    {
        if (!qcPeerUp(v))
        {
            C.peer[static_cast<size_t>(v)].clear();
            if (C.cur && C.cur->v == v)
                qcEnd(C, false, t, "peer_left");
            continue;
        }
        up = true;
        std::string s;
        if (has_partv(v, "QF", s) && qcTab(C))
            qcPeer(C, v, s, t);
    }
    if (!up)
    {
        C.out.clear();
        C.busy.clear();
        return;
    }
    if (!qcTab(C))
        return;
    if (t - C.buildAt >= 2)
    {
        C.buildAt = t;
        qcBuild(C, t);
    }
    if (C.cur)
    {
        qcRound(C, t);
        return;
    }
    if (!pw || !E->ql_settled() || t - C.loadAt < fl("qcatchsettle", 30) || SQ().rbWait || !E->n7_idle())
    {
        C.busy.clear();
        return;
    }
    double wait = fl("qcatchwait", 25);
    std::optional<QcEp> best;
    for (int v = 0; v < NV; ++v)
        for (auto &[sid, tp] : C.peer[static_cast<size_t>(v)])
        {
            if (tp < C.loadAt || t - tp < wait || qcSynced(C, sid, tp) || qcHeld(sid))
                continue;
            if (!host())
            {
                auto r = C.tab.find(sid);
                if (r != C.tab.end() && E->quest_muted(r->second.q))
                {
                    if (C.hostOnly.insert(sid).second)
                        log(fmt("quest.qcatch_skip why=host_only sid=%s quest=%s", sid.c_str(), r->second.q.c_str()));
                    continue;
                }
            }
            if (!best || tp < best->tp)
            {
                QcEp e;
                e.sid = sid;
                e.v = v;
                e.tp = tp;
                best = e;
            }
        }
    if (!best)
    {
        C.busy.clear();
        return;
    }
    if (qcBusy(C))
        return;
    best->first = t;
    C.cur = best;
    qcRound(C, t);
}
std::string qcOut()
{
    if (fl("qcatch", 1) != 1 || !S.qc || now() - S.qc->outAt > 5)
        return "";
    return S.qc->out;
}
void qcDiv(std::vector<std::string> &div, double t)
{
    if (!S.qc || fl("qcatch", 1) != 1)
        return;
    Qc &C = *S.qc;
    std::string b = C.busy.empty() ? std::string() : ":defer=" + C.busy;
    if (C.cur)
        div.push_back(fmt("%s:catchup_r%d%s", C.cur->sid.c_str(), C.cur->rounds, b.c_str()));
    std::set<std::string> seen;
    int more = 0;
    for (auto &pm : C.peer)
        for (auto &[sid, tp] : pm)
        {
            if ((C.cur && C.cur->sid == sid) || seen.count(sid) || tp < C.loadAt || t - tp < fl("qdivm", 20) ||
                qcSynced(C, sid, tp))
                continue;
            if (!host() && fl("qdivmute", 1) == 1)
            {
                auto r = C.tab.find(sid);
                if (r != C.tab.end() && E->quest_muted(r->second.q))
                {
                    if (C.divMuted.insert(sid).second)
                        log(fmt("quest.qdiv_skip why=host_only sid=%s quest=%s", sid.c_str(), r->second.q.c_str()));
                    continue;
                }
            }
            seen.insert(sid);
            if (seen.size() > 4)
            {
                more += 1;
                continue;
            }
            div.push_back(fmt("%s:behind_%.0fs%s", sid.c_str(), t - tp, b.c_str()));
        }
    if (more > 0)
        div.push_back(fmt("more_%d", more));
}
void qbPeer(Qb &B, const std::string &s, double t)
{
    std::string_view body(s);
    if (body.rfind("#QB:", 0) == 0)
        body.remove_prefix(4);
    auto sec = split_keep(body, ';');
    if (sec.size() < 3)
        return;
    S2FR(x0::fr::handled("QB", body));
    const std::string &ep = sec[0];
    std::map<std::string, QbRec> nw, na;
    for (auto &ent : gm(sec[1], '|'))
    {
        auto p = split_keep(ent, ':');
        if (p.size() != 5 || !all_digits(p[0]) || p[1].size() != 8 || !all_digits(p[4]))
            continue;
        auto h = B.byH.find(static_cast<uint32_t>(std::strtoul(p[1].c_str(), nullptr, 16)));
        if (h == B.byH.end())
            continue;
        QbRec r;
        r.key = ep + ":" + p[0];
        r.seq = std::atoll(p[0].c_str());
        r.node = h->second;
        r.pin = std::atoi(p[2].c_str());
        r.fin = p[3] == "1";
        const double wireTp = t - std::atof(p[4].c_str());
        auto o = B.peer.find(r.key);
        // A timestamp from before the last reload belongs to the old pawn: re-anchor it to the host's age.
        r.tp = o != B.peer.end() && o->second.tp >= B.loadAt ? o->second.tp : wireTp;
        nw[r.key] = r;
    }
    for (auto &ent : gm(sec[2], '|'))
    {
        auto p = split_keep(ent, ':');
        if (p.size() != 3 || !all_digits(p[0]) || p[1].size() != 8 || !all_digits(p[2]))
            continue;
        auto h = B.ansH.find(static_cast<uint32_t>(std::strtoul(p[1].c_str(), nullptr, 16)));
        if (h == B.ansH.end())
            continue;
        QbRec r;
        r.key = ep + ":a" + p[0];
        r.seq = std::atoll(p[0].c_str());
        r.node = h->second;
        auto o = B.peerA.find(r.key);
        // A timestamp from before the last reload belongs to the old pawn: re-anchor it to the host's age.
        r.tp = o != B.peerA.end() && o->second.tp >= B.loadAt ? o->second.tp : t - std::atof(p[2].c_str());
        na[r.key] = r;
    }
    std::set<std::string> u;
    for (auto &k : B.used)
        if (nw.count(k) || na.count(k))
            u.insert(k);
    B.used = std::move(u);
    std::map<std::string, std::pair<double, int>> tr;
    for (auto &[k, v] : B.tries)
        if (nw.count(k))
            tr[k] = v;
    B.tries = std::move(tr);
    B.peer = std::move(nw);
    B.peerA = std::move(na);
}
void qbRelease(Qb &B, const std::string &why)
{
    for (auto &[k, h] : B.held)
    {
        std::string e;
        int r = qbForce(B, h.node, h.pin, h.fin, e);
        B.nrel += 1;
        log(fmt("qbranch.release ok=%d why=%s node=%s pin=%s%s", r > 0 ? 1 : 0, lf_q(why).c_str(), h.node.c_str(),
                qbShow(h.pin).c_str(),
                r > 0    ? ""
                : r == 0 ? " state=inactive"
                         : (" err=" + lf_q(e)).c_str()));
    }
    B.held.clear();
}
void qbMids(Qb &B, const QbRec &fin, const QbNode &N)
{
    std::vector<const QbRec *> m;
    for (auto &[k, r] : B.peer)
        if (!r.fin && r.node == fin.node && r.seq < fin.seq && !B.used.count(k))
            m.push_back(&r);
    std::sort(m.begin(), m.end(), [](const QbRec *a, const QbRec *b) { return a->seq < b->seq; });
    for (const QbRec *r : m)
    {
        std::string pin = qbPinS(N, r->pin), e;
        B.used.insert(r->key);
        int ok = qbForce(B, r->node, pin, false, e);
        log(fmt("qbranch.mid ok=%d kind=%s node=%s quest=%s pin=%s%s", ok > 0 ? 1 : 0, qbKind(N.kind), r->node.c_str(),
                N.q.c_str(), qbShow(pin).c_str(), ok > 0 ? "" : (" err=" + lf_q(e)).c_str()));
    }
}
void qbTick()
{
    if (fl("qbranch", 1) != 1)
    {
        if (S.qb && !S.qb->held.empty())
            qbRelease(*S.qb, "qbranch_off");
        return;
    }
    if (!E->pawn())
        return;
    Qb &B = qbSt();
    if (!qbTab(B) || host())
        return;
    double t = now();
    Id pw = E->pawn();
    if (pw && pw != B.pawnAt)
    {
        if (B.pawnAt)
            log(fmt("qbranch.reset why=reload dropped=%d", static_cast<int>(B.held.size())));
        B.pawnAt = pw;
        B.loadAt = t;
        B.held.clear();
        B.used.clear();
        B.done.clear();
        B.tries.clear();
        B.spam.clear();
        B.hasRx = false;
        B.rxBuf.clear();
        B.lastRaw.clear();
        B.lastSess = -1;
        B.ffScene.clear();
        B.ffCount = 0;
        if (S.qp)
            S.qp->loc.clear();
    }
    if (!qcPeerUp(0))
    {
        B.hasRx = false;
        B.rxBuf.clear();
        if (!B.held.empty())
            qbRelease(B, "host_left");
        return;
    }
    std::string s;
    bool gotQb = false;
    bool fromRx = false;
    if (B.hasRx)
    {
        s = std::move(B.rxBuf);
        B.rxBuf.clear();
        B.hasRx = false;
        gotQb = true;
        fromRx = true;
    }
    else if (E->part("QB", s))
    {
        gotQb = true;
    }
    if (gotQb)
    {
        const int qsess = E->peer_sessions_v(0);
        if (qsess != B.lastSess)
        {
            B.lastSess = qsess;
            B.lastRaw.clear();
            if (nola::diag::enabled())
                nola::diag::note("P1|quest|qb", "session", t,
                                 [&] { return fmt("qbranch.cache act=clear sess=%d", qsess); });
        }
        const std::string sig = qbSig(s);
        if (sig != B.lastRaw || fromRx)
        {
            const bool changed = (sig != B.lastRaw);
            B.lastRaw = sig;
            qbPeer(B, s, t);
            if (nola::diag::enabled())
                nola::diag::note("P1|quest|qb", changed ? "miss" : "pulse", t, [&] {
                    return fmt("qbranch.cache act=%s bytes=%zu peer=%zu answers=%zu", changed ? "parse" : "pulse",
                               s.size(), B.peer.size(), B.peerA.size());
                });
        }
        else if (nola::diag::enabled())
            nola::diag::note("P1|quest|qb", "hit", t, [&] {
                return fmt("qbranch.cache act=hit bytes=%zu peer=%zu answers=%zu", s.size(), B.peer.size(),
                           B.peerA.size());
            });
    }
    if (fl("qbmirror", 1) == 1)
    {
        for (auto &[k, r] : B.peerA)
        {
            if (B.used.count(k) || r.tp < B.loadAt || t - r.tp > fl("qbkeep", 900) || !qbCanMirror(B, r.node) ||
                !E->dlg_has(r.node))
                continue;
            std::string e;
            B.used.insert(k);
            B.mirror = r.node;
            bool ok = E->dlg_pick(r.node, e);
            B.mirror.clear();
            if (ok)
                B.nmir += 1;
            else
                B.nerr += 1;
            log(fmt("qbranch.mirror ok=%d act=poll phrase=%s dlg=%s%s", ok ? 1 : 0, r.node.c_str(),
                    B.ans[r.node].c_str(), ok ? "" : (" err=" + lf_q(e)).c_str()));
        }
        const bool inSceneTake = g_sb.scene_take && g_sb.scene_take();
        if (!inSceneTake)
        {
            B.ffScene.clear();
            B.ffCount = 0;
        }
        else if (fl("qbff", 1) == 1 && !(g_sb.in_vendor && g_sb.in_vendor()) && g_sb.dlg_active && g_sb.dlg_active() &&
                 !(g_sb.has_shown_answers && g_sb.has_shown_answers()) && g_sb.skip_dialog_line &&
                 g_sb.scene_start_at && g_sb.scene_node)
        {
            const std::string scNode = g_sb.scene_node();
            const double scAt = g_sb.scene_start_at();
            if (!scNode.empty() && scAt > 0.0)
            {
                const std::string scLow = qbLc(scNode);
                if (scLow != B.ffScene)
                {
                    B.ffScene = scLow;
                    B.ffCount = 0;
                }
                if (B.ffCount < 15 && t - B.ffAt >= 0.25)
                {
                    for (auto &[k, r] : B.peerA)
                    {
                        if (B.used.count(k) || r.tp < B.loadAt || t - r.tp > fl("qbkeep", 900))
                            continue;
                        if (r.tp < scAt - 5.0)
                            continue;
                        auto da = B.ans.find(r.node);
                        if (da == B.ans.end() || qbLc(da->second) != scLow)
                            continue;
                        if (E->dlg_has(r.node))
                            continue;
                        B.ffAt = t;
                        if (g_sb.skip_dialog_line())
                        {
                            ++B.ffCount;
                            ++B.ffTotal;
                            log(fmt("qbranch.ff count=%d phrase=%s scene=%s", B.ffCount, r.node.c_str(),
                                    scNode.c_str()));
                        }
                        break;
                    }
                }
            }
        }
    }
    std::vector<std::string> gone;
    auto noteDefer = [&](const char *site) {
        if (!nola::diag::enabled() || t - B.deferLogAt < 10.0)
            return;
        B.deferLogAt = t;
        log(nola::LogLevel::Debug,
            fmt("qbranch.defer site=%s why=%s", site, lf_q(B.busy.empty() ? "busy" : B.busy).c_str()));
    };
    for (auto &[k, h] : B.held)
    {
        auto it = B.tab.find(h.node);
        if (it == B.tab.end())
        {
            gone.push_back(k);
            continue;
        }
        const QbNode &N = it->second;
        const QbRec *r = qbFind(B, h.node, h.fin);
        double holdLim = (N.kind == 'D' || N.kind == 'T') ? fl("qbholddlg", 300) : fl("qbhold", 120);
        if (r && qbBusy(B))
        {
            // A dialogue busy holds the record for the whole window; other busy reasons force the host's pin at
            // holdLim.
            if (B.busy == "dialog" || holdLim <= 0 || t - h.at < holdLim)
            {
                noteDefer("held");
                h.defer += 1;
                continue;
            }
        }
        else if (!r && (holdLim <= 0 || t - h.at < holdLim))
            continue;
        if (r)
        {
            std::string pin = qbPinS(N, r->pin), e;
            B.used.insert(r->key);
            QbRec rc = *r;
            int ok = qbForce(B, h.node, pin, h.fin, e);
            log(fmt("qbranch.force ok=%d act=held kind=%s node=%s quest=%s pin=%s was=%s%s", ok > 0 ? 1 : 0,
                    qbKind(N.kind), h.node.c_str(), N.q.c_str(), qbShow(pin).c_str(), qbShow(h.pin).c_str(),
                    ok > 0    ? ""
                    : ok == 0 ? " state=inactive"
                              : (" err=" + lf_q(e)).c_str()));
            if (ok > 0 && h.fin)
                qbMids(B, rc, N);
            gone.push_back(k);
            continue;
        }
        std::string e;
        int ok = qbForce(B, h.node, h.pin, h.fin, e);
        B.nrel += 1;
        log(fmt("qbranch.release ok=%d why=timeout kind=%s node=%s quest=%s pin=%s wait_s=%.0f%s", ok > 0 ? 1 : 0,
                qbKind(N.kind), h.node.c_str(), N.q.c_str(), qbShow(h.pin).c_str(), t - h.at,
                ok > 0    ? ""
                : ok == 0 ? " state=inactive"
                          : (" err=" + lf_q(e)).c_str()));
        gone.push_back(k);
    }
    for (auto &k : gone)
        B.held.erase(k);
    if (t - B.loadAt < fl("qbsettle", 10))
        return;
    std::vector<QbRec> todo;
    for (auto &[k, r] : B.peer)
    {
        if (!r.fin || B.used.count(k) || r.tp < B.loadAt || t - r.tp < fl("qbwait", 10) || t - r.tp > fl("qbkeep", 900))
            continue;
        auto it = B.tab.find(r.node);
        if (it == B.tab.end() || it->second.kind == 'C' || E->quest_muted(it->second.q) ||
            B.held.count(qbHeldKey(r.node, "", true)))
            continue;
        auto tr = B.tries.find(k);
        if (tr != B.tries.end() && t - tr->second.first < fl("qbretry", 5))
            continue;
        todo.push_back(r);
    }
    std::sort(todo.begin(), todo.end(), [](const QbRec &a, const QbRec &b) { return a.seq < b.seq; });
    for (auto &r : todo)
    {
        if (B.used.count(r.key))
            continue;
        if (qbBusy(B))
        {
            noteDefer("todo");
            return;
        }
        const QbNode &N = B.tab[r.node];
        std::string pin = qbPinS(N, r.pin), e;
        auto &tr = B.tries[r.key];
        tr.first = t;
        int ok = qbForce(B, r.node, pin, true, e);
        if (ok == 0)
            continue;
        if (ok < 0 && ++tr.second < static_cast<int>(fl("qbtries", 3)))
            continue;
        B.used.insert(r.key);
        if (ok > 0)
            log(fmt("qbranch.force ok=1 act=proactive kind=%s node=%s quest=%s pin=%s age_s=%.0f", qbKind(N.kind),
                    r.node.c_str(), N.q.c_str(), qbShow(pin).c_str(), t - r.tp));
        else
            log(nola::LogLevel::Warn,
                fmt("qbranch.force ok=0 act=proactive kind=%s node=%s quest=%s pin=%s tries=%d err=%s", qbKind(N.kind),
                    r.node.c_str(), N.q.c_str(), qbShow(pin).c_str(), tr.second, lf_q(e).c_str()));
        if (ok > 0)
            qbMids(B, r, N);
    }
}
double g_qskipAt = -1e9; // last s2c_skip.txt read attempt (retry backoff until it is mounted)
bool g_qskipErr = false;
bool qskipLoad()
{
    if (S.qskip)
        return true;
    if (!E)
        return false;
    const double t = now();
    if (t - g_qskipAt < 5.0)
        return false;
    g_qskipAt = t;
    std::string text;
    if (!E->data("s2c_skip.txt", text))
    {
        if (!g_qskipErr)
        {
            g_qskipErr = true;
            log(nola::LogLevel::Debug, "quest.skip_load ok=0 file=s2c_skip.txt why=not_found");
        }
        return false;
    }
    S.qskip.emplace();
    for (auto &ln : lines(text))
    {
        auto w = words(ln);
        if (!w.empty())
            S.qskip->insert(w[0]);
    }
    log("quest.skip_load ok=1 count=" + std::to_string(S.qskip->size()) + " file=s2c_skip.txt");
    return true;
}
void qskipWarm()
{
    if (!E || host() || S.qskip)
        return;
    (void)qskipLoad();
}
bool qskip(const std::optional<std::string> &sid)
{
    if (!qskipLoad())
        return false;
    return sid && S.qskip->count(*sid) > 0;
}
void haTick()
{
    if (host() || fl("qhact", 1) != 1 || fl("qlisten", 1) != 1 || fl("qsync", 0) != 1)
        return;
    Ha &H = S.ha;
    Id pw = E->pawn_pc();
    if (!pw)
        return;
    if (pw != H.pawnAt)
    {
        H.pawnAt = pw;
        H.started.clear();
        H.ended.clear();
        H.lastRaw.clear();
        H.pend = true;
        log("quest.qh_reset why=new_world");
    }
    if (E->join_pending() || !E->aa_present())
        return;
    std::string raw;
    if (!E->part("QH", raw))
        return;
    if (raw == H.lastRaw && !H.pend)
        return;
    std::map<std::string, EvRow> *tab = evTab();
    if (!tab)
        return;
    if (H.byHash.empty())
        for (auto &kv : *tab)
        {
            auto ins = H.byHash.emplace(haFnv(kv.first), kv.first);
            if (!ins.second)
                ins.first->second.clear();
        }
    std::map<std::string, int> want;
    if (raw != "-")
        for (auto &ent : gm(raw, '|'))
        {
            if (ent.size() < 10 || ent[8] != '.')
                continue;
            char *end = nullptr;
            unsigned long hv = std::strtoul(ent.substr(0, 8).c_str(), &end, 16);
            if (!end || *end != '\0')
                continue;
            auto it = H.byHash.find(static_cast<uint32_t>(hv));
            if (it == H.byHash.end() || it->second.empty())
                continue;
            want[it->second] = std::atoi(ent.c_str() + 9);
        }
    int budget = std::max(1, static_cast<int>(fl("qhbudget", 20)));
    double t = now();
    for (auto it = H.ended.begin(); it != H.ended.end();)
        it = t - it->second > 60 ? H.ended.erase(it) : std::next(it);
    for (auto it = H.started.begin(); it != H.started.end() && budget > 0;)
    {
        auto w = want.find(it->first);
        if (w != want.end() && w->second == it->second)
        {
            ++it;
            continue;
        }
        std::string e;
        H.ended[it->first] = t;
        if (w != want.end() && fl("qhrestart", 1) == 1)
        {
            H.nre += 1;
            log(fmt("quest.qh_restart sid=%s n=%d", it->first.c_str(), w->second));
        }
        E->aa("XEndQuestNodeBySID", it->first + "_S2C", e);
        H.nend += 1;
        budget -= 1;
        it = H.started.erase(it);
    }
    for (auto &[sid, n] : want)
    {
        if (budget <= 0)
            break;
        if (H.started.count(sid))
            continue;
        std::string e;
        int r = E->aa("XStartQuestNodeBySID", sid + "_S2C", e);
        budget -= 1;
        if (r == call_ok)
        {
            H.started[sid] = n;
            H.nstart += 1;
            qcSt().s2c[sid] = t;
        }
        else
        {
            H.nerr += 1;
            if (H.nerr <= 5)
                log(nola::LogLevel::Warn, "quest.qh_start ok=0 sid=" + lf_q(sid + "_S2C") + " err=" + lf_q(e));
        }
    }
    bool more = false;
    for (auto &[sid, n] : want)
        if (!H.started.count(sid))
            more = true;
    for (auto &kv : H.started)
        if (!want.count(kv.first))
            more = true;
    if (!more || H.pend)
        log(fmt("quest.qh_sync want=%d started=%d ended=%d restarted=%d more=%d", static_cast<int>(want.size()),
                H.nstart, H.nend, H.nre, more ? 1 : 0));
    H.pend = more;
    H.lastRaw = raw;
}
bool qiSkip(const std::optional<std::string> &sid)
{
    if (sid && E->qi_npcadd(*sid))
        return false;
    if ((fl("qitem", 0) != 1 && fl("qimirror", 0) != 1) || host() || !sid)
        return false;
    QiTab *T = qiTab();
    if (!T)
        return false;
    auto it = T->skip.find(*sid);
    return it != T->skip.end() && it->second == 1;
}
void safeZoneTrack(const std::string &sid)
{
    if (host())
        return;
    for (const auto &sz : S.activeSafeZones)
        if (sz.sid == sid)
            return;
    const double t = now();
    S.activeSafeZones.push_back(
        {sid, safeZoneQuestPrefix(sid), isCutsceneSid(sid), t, S.szCineOn ? -1.0 : t, 0, nullptr});
}
template <class Pred> void safeZoneEndIf(Pred &&pred, const char *why)
{
    if (host() || S.activeSafeZones.empty() || !E)
        return;
    for (auto it = S.activeSafeZones.begin(); it != S.activeSafeZones.end();)
    {
        if (!pred(*it))
        {
            ++it;
            continue;
        }
        const char *reason = why ? why : (it->pendingWhy ? it->pendingWhy : "retry");
        std::string e;
        int r = E->aa("XEndQuestNodeBySID", it->sid + "_S2C", e);
        log(fmt("quest.safezone_end ok=%d sid=%s why=%s", r == call_ok ? 1 : 0, lf_q(it->sid).c_str(), reason));
        if (r == call_ok || ++it->retries >= 5)
            it = S.activeSafeZones.erase(it);
        else
        {
            it->pendingWhy = reason;
            ++it;
        }
    }
}
void safeZoneEndForQuest(const std::string &quest)
{
    if (quest.empty())
        return;
    const std::string pre = quest + "_";
    safeZoneEndIf(
        [&](const ActiveSafeZone &sz) {
            if (asciiLower(sz.sid).find("hub") != std::string::npos)
                return false;
            return sz.questPrefix == quest || starts(sz.sid, pre);
        },
        "quest_end");
}
void safeZoneTick()
{
    if (host() || !E)
    {
        S.szCineOn = false;
        return;
    }
    bool cineNow = false;
    std::string v;
    if (E->part("V", v) && !v.empty() && v[0] == '1')
    {
        auto p = split_keep(v, ',');
        if (p.size() < 3 || p[2] != "d")
            cineNow = true;
    }
    if (!cineNow)
    {
        std::string why;
        if (E->busy(why) && why == "cinematic")
            cineNow = true;
    }
    const bool fell = S.szCineOn && !cineNow;
    S.szCineOn = cineNow;
    if (S.activeSafeZones.empty())
        return;
    const double t = now();
    for (auto &sz : S.activeSafeZones)
    {
        if (!sz.isCutscene)
            continue;
        if (cineNow)
            sz.nonCineSince = -1.0;
        else if (sz.nonCineSince < 0.0)
            sz.nonCineSince = t;
    }
    safeZoneEndIf([](const ActiveSafeZone &sz) { return sz.pendingWhy != nullptr; }, nullptr);
    if (fell)
        safeZoneEndIf([](const ActiveSafeZone &sz) { return sz.isCutscene && sz.pendingWhy == nullptr; },
                      "cutscene_end");
    if (!cineNow)
        safeZoneEndIf(
            [t](const ActiveSafeZone &sz) {
                return sz.isCutscene && sz.pendingWhy == nullptr && sz.nonCineSince >= 0.0 &&
                       t - sz.nonCineSince >= 3.0;
            },
            "cutscene_timeout");
}
Applied questApplyI(const std::string &kind, const std::optional<std::string> &a, const std::optional<std::string> &b,
                    const std::optional<std::string> &c, const std::optional<std::string> &sid, bool live)
{
    Applied R;
    auto ret = [&](int r, std::optional<std::string> why) {
        R.r = r;
        R.why = std::move(why);
        return R;
    };
    auto thrown = [&](const std::string &e) {
        R.ok = false;
        R.r = -1;
        R.why.reset();
        R.err = e;
        return R;
    };
    if (kind == "Z")
        return ret(-1, std::string("listener_end_host_only"));
    if (kind == "H" && fl("qhact", 1) == 1 && fl("qlisten", 1) == 1)
        return ret(-1, std::string("listener_h_active_set"));
    if (qiSkip(sid))
        return ret(-1, std::string("quest_item_host_only"));
    // Under natnpc the host arms its own encounter spawners and replicates the copies; a
    // client that also started the arming signal spawns a duplicate wave for pop.alife to
    // chase. Only arming receivers are filtered: despawn receivers and story signals relay.
    if (fl("natnpc", 0) == 1 && sid && solo::is_npc_spawner_signal(*sid))
    {
        static int spawnSkips = 0;
        ++spawnSkips;
        if (spawnSkips <= 3 || spawnSkips % 25 == 0)
            log(fmt("quest.natnpc_skip why=spawner_signal sid=%s count=%d", sid->c_str(), spawnSkips));
        return ret(-1, std::string("natnpc_spawner_host_only"));
    }
    // With scene video follow on, `solo.scene_start` is the sole owner of a listed scene
    // video. Replaying the relayed or save.quest copy here starts the same video twice.
    if (kind == "V" && playVideoSceneOwned(sid))
        return ret(-1, std::string("video_scene_owner"));
    if (fl("natnpc", 0) == 1 && sid)
    {
        auto g = E->qr_npc(*sid);
        if (g)
        {
            bool hit = false;
            try
            {
                hit = E->nat_guid_listed(*g);
            }
            catch (...)
            {
                hit = false;
            }
            if (hit)
            {
                S.qrN += 1;
                return ret(-1, "natnpc_skip_" + std::to_string(S.qrN));
            }
        }
    }
    if (qpSkipI(sid))
        return ret(-1, std::string("already_ran_qpick"));
    if (qskip(sid) && !(live && fl("qskipcatch", 1) == 1))
        return ret(-1, std::string("s2c_skip"));
    if (sid && isHubAutoDoorNodeSid(*sid))
        return ret(-1, std::string("hub_autodoor_local"));
    bool cp = copyKind(kind);
    if (cp)
    {
        const char *f = kind == "R" ? "qcopyr" : kind == "V" ? "qcopyv" : "qlisten";
        if (fl(f, 1) != 1)
            return ret(-1, std::string("copy_off_") + f);
        if (kind != "R" && g_cuApply)
        {
            S.cuVN += 1;
            if (S.cuVN <= 3 || S.cuVN % 25 == 0)
                log(fmt("quest.cu_skip why=moment_effect kind=%s sid=%s count=%d", kind.c_str(),
                        sid ? sid->c_str() : "-", S.cuVN));
            if (kind == "V" && sid && sid->find("_ItemRemove_") != std::string::npos)
            {
                S.cuIRN += 1;
                if (S.cuIRN <= 3 || S.cuIRN % 25 == 0)
                    log(fmt("quest.cu_skip why=item_remove sid=%s count=%d", sid->c_str(), S.cuIRN));
            }
            return ret(-1, std::string("moment_effect_no_catchup"));
        }
    }
    bool isRadioDlg = false;
    if (!cp && fl("qnodlg", 1) == 1 && sid && sid->find("Dialog") != std::string::npos)
    {
        if (live && !g_cuApply && is_radio_dialog_sid(*sid))
            isRadioDlg = true;
        else
            return ret(-1, std::string("dialog_host_only"));
    }
    if (kind == "W" && fl("qworld", 1) != 1)
        return ret(-1, std::string("world_event_off"));
    if (kind == "W" && sid && g_cuApply && isSafeZoneSpawnSid(*sid) && isCutsceneSid(*sid))
        return ret(-1, std::string("cutscene_safezone_no_catchup"));
    if (kind == "X" && fl("qextra", 0) != 1)
        return ret(-1, std::string("extra_event_off"));
    if (fl("qnode", 0) == 1 && sid && *sid != "-")
    {
        if (!E->aa_present())
            return ret(0, std::string("no_aa_mgr"));
        if (on("cjoin", 0) && E->mq_sid(*sid))
        {
            try
            {
                E->cj_before(*sid);
            }
            catch (...)
            {
            }
        }
        if (isRadioDlg && g_allow_radio)
            g_allow_radio(sid->c_str());
        std::string e;
        int r = E->aa("XStartQuestNodeBySID", *sid + "_S2C", e);
        if (r != call_ok)
            return thrown(r == mgr_missing ? std::string("no_aa_mgr") : e);
        qcSt().s2c[*sid] = now();
        if (kind == "W" && isSafeZoneSpawnSid(*sid))
            safeZoneTrack(*sid);
        if (kind == "J" && a && (!b || *b == "-") && c && (*c == "Finish" || *c == "Fail" || *c == "Cancel"))
            safeZoneEndForQuest(*a);
        return ret(1, "node:" + *sid + "_S2C");
    }
    if (kind == "J")
    {
        std::string e;
        const std::string A = a ? *a : std::string();
        const std::string *B = (b && *b != "-") ? &*b : nullptr;
        if (c && *c == "Start")
        {
            int r = E->dk(B ? "XDKStartQuestStage" : "XDKStartQuest", A, B, -1, e);
            if (r == mgr_missing)
                return ret(0, std::string("no_dk_mgr"));
            if (r != call_ok)
                return thrown(e);
            return ret(1, std::nullopt);
        }
        if (c && (*c == "Finish" || *c == "Fail" || *c == "Cancel"))
        {
            int r = E->dk(B ? "XDKFinishQuestStage" : "XDKFinishQuest", A, B, *c == "Finish" ? 1 : 0, e);
            if (r == mgr_missing)
                return ret(0, std::string("no_dk_mgr"));
            if (r != call_ok)
                return thrown(e);
            if (!B)
                safeZoneEndForQuest(A);
            return ret(1, std::nullopt);
        }
        return ret(0, "unknown_act_" + (c ? *c : std::string("nil")));
    }
    if (kind == "G" && b && *b == "Set" && c && (*c == "true" || *c == "false" || *c == "True" || *c == "False"))
    {
        std::string e;
        int r = E->rk_bool(a ? *a : std::string(), *c == "true" || *c == "True", e);
        if (r == mgr_missing)
            return ret(0, std::string("no_rk_mgr"));
        if (r != call_ok)
            return thrown(e);
        return ret(1, std::nullopt);
    }
    return ret(-1, std::string("needs_qnode_1"));
}
Applied questApplyEv(const std::string &e, bool live)
{
    auto f = gm(e, ',');
    auto at = [&](size_t i) -> std::optional<std::string> {
        if (i < f.size())
            return f[i];
        return std::nullopt;
    };
    std::string k = f.empty() ? std::string() : f[0];
    try
    {
        if (k == "N" || k == "W" || k == "X" || copyKind(k))
            return questApplyI(k, std::nullopt, std::nullopt, std::nullopt, at(1), live);
        return questApplyI(k, at(1), at(2), at(3), at(4), live);
    }
    catch (const std::exception &x)
    {
        Applied R;
        R.ok = false;
        R.err = x.what();
        return R;
    }
}
bool qpSkipI(const std::optional<std::string> &sid)
{
    if (fl("qpick", 0) != 1 || host() || !sid)
        return false;
    if (!S.qp)
        return false;
    Qp &P = *S.qp;
    auto it = P.loc.find(*sid);
    if (it == P.loc.end() || it->second.n <= 0)
        return false;
    if (now() - it->second.at > fl("qplkeep", 900))
    {
        P.loc.erase(it);
        return false;
    }
    it->second.n -= 1;
    P.skip += 1;
    return true;
}
} // namespace detail
} // namespace s2m_quest
