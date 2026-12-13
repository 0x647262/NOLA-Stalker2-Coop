#include "s2m_items.h"
#include "s2m_worn.h"
#include "s2m_equip_parse.h"
#include "s2x_extern.h"
#include "s2x_hot_logic.h"
#include "nola_diag.h"
#include "nola_fnv.h"
#include "nola_parse.h"
#include "nola_time.h"
#include "s2m_items_a4_logic.h"
#include "s2n_nat_api.h"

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
void clCount(Obj o, bool quest, Counts &t, Counts &q);

bool clList(const std::string &s)
{
    for (char c : s)
        if (!(isW(c) || c == '*' || c == '.' || c == '-'))
            return false;
    return true;
}
bool lsNoG(Obj o);

void lootHotIn(Loot &L)
{
    if (L.hotIn)
        return;
    L.hotIn = true;
    auto k = x0::hot::logic::unpack(x0::hot::logic::take("LOOT"));
    if (!k.ok)
        return;
    double t = NOW();
    L.seq = std::max(L.seq, k.seq);
    for (auto &s : k.keys)
    {
        std::string v = s.substr(1);
        if (s[0] == 'd')
            L.done[numOr(v, 0)] = t;
        else if (s[0] == 'a')
            L.applied[numOr(v, 0)] = t;
        else if (s[0] == 'g')
            L.given.insert(v);
        else if (s[0] == 'k')
            L.qkeep.insert(v);
    }
    LOG(fmt("items.hot_keep ok=1 seq=%lld keys=%d", L.seq, (int)k.keys.size()));
}

void lootHotOut(Loot &L)
{
    std::vector<std::string> keys;
    keys.reserve(L.done.size() + L.applied.size() + L.given.size() + L.qkeep.size());
    for (auto &kv : L.done)
        keys.push_back("d" + lld((long long)kv.first));
    for (auto &kv : L.applied)
        keys.push_back("a" + lld((long long)kv.first));
    for (auto &g : L.given)
        keys.push_back("g" + g);
    for (auto &q : L.qkeep)
        keys.push_back("k" + q);
    std::string p = x0::hot::logic::pack(L.seq, keys);
    if (!x0::hot::logic::keep("LOOT", p))
        LOGW(fmt("items.hot_keep ok=0 why=env_limit_trunc len_b=%d", (int)p.size()));
}

void lootTickRun();

void tkXIntake(State &st, Loot &L, double now)
{
    std::string xs;
    PART("X", xs);
    std::vector<std::string> xk;
    uint64_t epoch = 0;
    std::string xc = tkTag(xs, xk, epoch);
    if (!xc.empty())
    {
        if (st.tk.cid && *st.tk.cid != xc)
            tkReset("host_campaign_changed:" + *st.tk.cid + "->" + xc);
        st.tk.cid = xc;
        if (epoch > 0)
        {
            if (st.tk.peerEpoch > 0 && epoch != st.tk.peerEpoch)
            {
                LOG(fmt("items.taken_resync act=host_gen_changed prev=%llu cur=%llu",
                        (unsigned long long)st.tk.peerEpoch, (unsigned long long)epoch));
                st.tk.set.clear();
                st.tk.list.clear();
                st.tk.born.clear();
                ++st.tk.gen;
            }
            st.tk.peerEpoch = epoch;
        }
    }
    int tkAdded = 0;
    for (auto &k : xk)
        if (!takenHas(k) && takenAdd(k))
            ++tkAdded;
    if (tkAdded > 0)
        L.tkLogBatch += tkAdded;
    if (L.tkLogBatch > 0 && now - L.tkLogAt >= 1.0)
    {
        LOG(fmt("items.taken_sync count=%d total=%zu", L.tkLogBatch, st.tk.list.size()));
        L.tkLogAt = now;
        L.tkLogBatch = 0;
    }
}

void lootTick()
{
    lootHotIn(S().loot);
    lootTickRun();
}

void lootTickRun()
{
    if (!FON("loot"))
        return;
    State &st = S();
    Loot &L = st.loot;
    L.init = true;
    double now = NOW();
    if (!st.tk.loaded)
        takenLoad();
    if (!HOST())
        tkXIntake(st, L, now);
    Obj lp = E().pawn();
    if (!VAL(lp))
        return;
    if (HOST())
    {
        if (F("cloot", 0) == 1)
            L.corpses.clear();
        else if (now - L.lastScan >= 1)
        {
            L.lastScan = now;
            V3 lpos;
            E().loc(lp, lpos);
            std::vector<std::string> r;
            for (Obj o : E().all("Pawn"))
            {
                if (!VAL(o))
                    continue;
                if (r.size() < 4 && o != lp && !E().isOwnBody(o) && !aliveOr(o, true))
                {
                    auto nm = humanName(E().full(o));
                    if (nm && L.given.count(*nm))
                        nola::diag::note("A3|corpse|" + *nm, "excluded-delivered", now,
                                         [&] { return "loot.exclude why=already_delivered corpse=" + lf_q(*nm); });
                    if (nm && !takenHas(corpseKey(o)) && !lsNoG(o))
                    {
                        V3 q;
                        E().loc(o, q);
                        if (sq(q.x - lpos.x) + sq(q.y - lpos.y) < sq(3000))
                            r.push_back(fmt("%s@%.0f,%.0f,%.0f", nm->c_str(), q.x, q.y, q.z));
                    }
                }
            }
            L.corpses = join(r, "|");
        }
        std::string tk;
        int tkAdded = 0;
        if (MC())
        {
            for (int v = 0; v < E().views(); ++v)
                if (PARTV("T", tk, v) && !tk.empty() && FON("taken"))
                    for (auto &k : splitNE(tk, '|'))
                        if (tIn(k, E().viewPid(v)))
                            ++tkAdded;
        }
        else if (PART("T", tk) && !tk.empty() && FON("taken"))
            for (auto &k : splitNE(tk, '|'))
                if (tIn(k, -1))
                    ++tkAdded;
        if (tkAdded > 0)
            LOG(fmt("items.taken_sync count=%d total=%zu", tkAdded, st.tk.list.size()));
        std::string q;
        if (PART("Q", q))
        {
            size_t sc = q.find(';');
            std::string ss = sc == std::string::npos ? "" : q.substr(0, sc);
            std::string id = sc == std::string::npos ? "" : q.substr(sc + 1);
            if (allOf(ss, isD) && isHumanId(id))
            {
                double seq = numOr(ss, 0);
                if (!L.done.count(seq))
                {
                    L.done[seq] = now;
                    long long sqn = (long long)seq;
                    Obj o = findPawnByName(id);
                    if (!o)
                        LOGW("loot.req ok=0 why=pawn_not_found corpse=" + id + " seq=" + lld(sqn));
                    else if (aliveOr(o, false))
                        LOGW("loot.req ok=0 why=still_alive corpse=" + id + " seq=" + lld(sqn));
                    else if (L.given.count(id) || takenHas(corpseKey(o)))
                        LOGW("loot.req ok=0 why=already_delivered corpse=" + id + " seq=" + lld(sqn));
                    else
                    {
                        double t0 = NOW();
                        std::vector<std::string> items;
                        Counts c, qItems;
                        bool wantQi = FI("qitem", 0) != 1 && FI("qimirror", 0) == 1;
                        if (wantQi)
                            clCount(o, true, c, qItems);
                        else
                            c = countAll(o, false);
                        for (auto &kv : c)
                            if (kv.second > 0)
                                items.push_back(kv.first + "x" + lld(kv.second));
                        L.given.insert(id);
                        bool hasQi = false;
                        if (FI("qitem", 0) == 1)
                            hasQi = E().qiCorpse(o, id);
                        else if (wantQi)
                            hasQi = !qItems.empty();
                        if (hasQi)
                            L.qkeep.insert(id);
                        else
                            takenAdd(corpseKey(o));
                        L.replyQ.push_back(LootReply{sqn, id, join(items, "|"), std::nullopt});
                        LOG(fmt("loot.req ok=1 corpse=%s seq=%lld items=%d dt_ms=%.1f list=%s", id.c_str(), sqn,
                                (int)items.size(), (NOW() - t0) * 1000.0, lf_q(join(items, " ")).c_str()));
                        nola::diag::note("A3|reply|" + id, "reply", NOW(), [&] {
                            return "loot.reply act=counts_only corpse=" + id + " seq=" + lld(sqn) +
                                   " items=" + std::to_string(items.size()) +
                                   " resend_s=" + std::to_string((long long)F("resend", 6));
                        });
                    }
                }
            }
        }
        if (!L.given.empty())
        {
            Obj ia = interacted(E().controller());
            if (ia)
            {
                auto nm = humanName(E().full(ia));
                if (nm && L.given.count(*nm) && !L.qkeep.count(*nm))
                {
                    bool vis = false;
                    for (Obj w : E().invWidgets())
                    {
                        bool v = false;
                        if (VAL(w) && E().visible(w, v) && v)
                        {
                            vis = true;
                            break;
                        }
                    }
                    if (vis)
                    {
                        bool ok = E().closeLoot(E().controller());
                        NOLA_CEN_EV("lootclose", "body_given", *nm);
                        LOG(fmt("loot.close ok=%d why=body_given corpse=%s", ok ? 1 : 0, nm->c_str()));
                        nola::diag::note("A3|host|" + *nm, ok ? "loot-close-ok" : "loot-close-failed", now, [&] {
                            return std::string("loot.close_diag ok=") + (ok ? "1" : "0") +
                                   " why=body_given corpse=" + *nm;
                        });
                    }
                }
            }
        }
    }
    else
    {
        std::optional<std::pair<std::string, double>> near;
        V3 lpos;
        E().loc(lp, lpos);
        std::string cs;
        bool hasC = PART("C", cs);
        for (auto &ent : splitNE(cs, '|'))
        {
            size_t at = ent.find('@');
            if (at == std::string::npos)
                continue;
            std::string id = ent.substr(0, at);
            auto f = splitAll(ent.substr(at + 1), ',');
            double x, y, z;
            if (!isHumanId(id) || f.size() != 3 || !fullNum(f[0], x) || !fullNum(f[1], y) || !fullNum(f[2], z))
                continue;
            double d = std::sqrt(sq(x - lpos.x) + sq(y - lpos.y));
            if (d < F("lootr", 700) && (!near || d < near->second))
                near = std::make_pair(id, d);
        }
        bool down = E().keyDownG();
        auto latch = E().keyLatch();
        bool latched = latch && (now - *latch) < 1.0 && (!L.latchUsed || *L.latchUsed != *latch);
        if (latched)
            L.latchUsed = latch;
        double lr = F("lootreq", 0);
        bool want = latched || (down && !L.keyDown) || (lr != 0 && lr != L.reqSeen);
        L.keyDown = down;
        L.reqSeen = lr;
        if (want)
        {
            if (near)
            {
                L.seq += 1;
                L.req = LootReq{L.seq, near->first, now + 3};
                LOG(fmt("loot.req_send seq=%lld corpse=%s dist_cm=%.0f", L.seq, near->first.c_str(), near->second));
                nola::diag::note("A3|req|" + near->first, "request", now, [&] {
                    return fmt("loot.req_diag seq=%lld corpse=%s dist_cm=%.1f", L.seq, near->first.c_str(),
                               near->second);
                });
            }
            else
                LOG(fmt("loot.req_none why=out_of_range rad_cm=%.0f host_list=%s", F("lootr", 700),
                        lf_q(hasC ? cs : std::string("nil")).c_str()));
        }
        std::string r;
        if (PART("R", r))
        {
            size_t a = r.find(';');
            size_t b = a == std::string::npos ? std::string::npos : r.find(';', a + 1);
            if (b != std::string::npos)
            {
                std::string ss = r.substr(0, a), id = r.substr(a + 1, b - a - 1), items = r.substr(b + 1);
                if (allOf(ss, isD) && isHumanId(id))
                {
                    double seq = numOr(ss, 0);
                    if (!L.applied.count(seq))
                    {
                        L.applied[seq] = now;
                        std::vector<std::string> got;
                        for (auto &ent : splitNE(items, '|'))
                        {
                            std::string sid;
                            long long n;
                            if (!exactXN(ent, sid, n))
                                continue;
                            long long b4 = 0, af = 0;
                            if (E().invReadable(lp))
                                E().count(lp, sid, b4);
                            else
                                ++S().invGuard;
                            bool ok = E().createItem(sid, 0, n);
                            if (E().invReadable(lp))
                                E().count(lp, sid, af);
                            else
                                ++S().invGuard;
                            got.push_back(fmt("%s+%lld(%lld->%lld,ok=%d)", sid.c_str(), n, b4, af, ok ? 1 : 0));
                        }
                        LOG("loot.got seq=" + lld((long long)seq) + " corpse=" + id + " items=" + lf_q(join(got, ";")));
                        nola::diag::note("A3|got|" + id, "applied", now, [&] {
                            return "loot.got_diag seq=" + lld((long long)seq) + " corpse=" + id +
                                   " mode=pristine items=" + lf_q(join(got, ";"));
                        });
                    }
                }
            }
        }
    }
}

std::string lootOutI()
{
    State &st = S();
    Loot &L = st.loot;
    if (!L.init || !FON("loot"))
        return "";
    double now = NOW();
    std::string s;
    if (HOST())
    {
        auto &TL = st.tk.list;
        std::string cid = E().campaign();
        if (cid.empty() && TL.empty() && L.xUrgent.empty())
        {
            L.xCached.clear();
            L.xUrgent.clear();
            L.xWinAt = -1e9;
        }
        else
        {
            const bool fast = (now < L.xFastUntil);
            constexpr double kXPulse = 0.25;
            const double xPeriod = fast ? 0.10 : 0.45;
            const long long xMaxKeys = fast ? 24 : 12;
            const size_t xMaxBytes = fast ? 600 : 400;
            const double elapsed = now - L.xWinAt;
            if (L.xWinAt < -1e8 || elapsed < 0 || elapsed >= xPeriod - 1e-6)
            {
                std::vector<std::string> part;
                size_t bytes = 3; // "#X:"
                if (!cid.empty())
                {
                    std::string cp = "=" + cid;
                    bytes += cp.size();
                    part.push_back(std::move(cp));
                    std::string gp = "g=" + std::to_string(st.tk.epoch);
                    bytes += gp.size() + 1;
                    part.push_back(std::move(gp));
                }
                std::set<std::string> included;
                long long emitted = 0;
                for (auto it = L.xUrgent.begin(); it != L.xUrgent.end();)
                {
                    if (now >= it->second)
                        it = L.xUrgent.erase(it);
                    else
                        ++it;
                }
                std::vector<std::pair<std::string, double>> requeue;
                while (!L.xUrgent.empty())
                {
                    const auto &u = L.xUrgent.front();
                    if (included.count(u.first))
                    {
                        requeue.push_back(std::move(L.xUrgent.front()));
                        L.xUrgent.pop_front();
                        continue;
                    }
                    size_t add = (part.empty() ? 0 : 1) + u.first.size();
                    if (emitted > 0 && bytes + add > xMaxBytes)
                        break;
                    bytes += add;
                    part.push_back(u.first);
                    included.insert(u.first);
                    ++emitted;
                    requeue.push_back(std::move(L.xUrgent.front()));
                    L.xUrgent.pop_front();
                }
                for (auto &u : requeue)
                    L.xUrgent.push_back(std::move(u));
                if (!TL.empty() && emitted < xMaxKeys)
                {
                    long long n = (long long)TL.size();
                    if (L.xi < 0 || L.xi >= n)
                        L.xi = 0;
                    long long stepped = 0;
                    for (long long i = 0; i < n && emitted < xMaxKeys; ++i)
                    {
                        const std::string &ent = TL[(size_t)((L.xi + i) % n)];
                        if (included.count(ent))
                        {
                            ++stepped;
                            continue;
                        }
                        size_t add = (part.empty() ? 0 : 1) + ent.size();
                        if (emitted > 0 && bytes + add > xMaxBytes)
                            break;
                        bytes += add;
                        part.push_back(ent);
                        included.insert(ent);
                        ++emitted;
                        ++stepped;
                    }
                    L.xi = (L.xi + stepped) % n;
                }
                L.xCached = part.empty() ? std::string() : ("#X:" + join(part, "|"));
                L.xWinAt = now;
                L.xAt = now;
                ++L.xBatches;
                if (L.xCached.size() > L.xPeakBytes)
                    L.xPeakBytes = L.xCached.size();
            }
            if (now - L.xWinAt < kXPulse)
            {
                if (!L.xCached.empty())
                    s += L.xCached;
            }
            else
            {
                ++L.xSuppressed;
            }
        }
        if (!L.corpses.empty())
            s += "#C:" + L.corpses;
        auto &Q = L.replyQ;
        if (!Q.empty())
        {
            LootReply *h = &Q.front();
            if (!h->at)
                h->at = now;
            if (now >= *h->at + F("resend", 6))
            {
                std::string eid = h->id;
                long long eseq = h->seq;
                nola::diag::note("A3|ack|" + eid, "expired", now, [&] {
                    return "loot.ack_expire why=no_ack seq=" + lld(eseq) + " corpse=" + eid +
                           " resend_s=" + std::to_string((long long)F("resend", 6));
                });
                Q.pop_front();
                h = Q.empty() ? nullptr : &Q.front();
                if (h)
                    h->at = now;
            }
            if (h)
                s += fmt("#R:%lld;%s;%s", h->seq, h->id.c_str(), h->str.c_str());
        }
    }
    else
    {
        if (L.req && now < L.req->untilT)
            s += fmt("#Q:%lld;%s", L.req->seq, L.req->id.c_str());
        if (st.tOut)
        {
            st.tList.push_back(TOut{st.tOut->id, now + F("resend", 6)});
            st.tOut.reset();
        }
        if (!st.tList.empty())
        {
            std::vector<TOut> keep;
            std::vector<std::string> ids;
            for (auto &e : st.tList)
                if (now < e.untilT)
                {
                    keep.push_back(e);
                    ids.push_back(e.id);
                }
            st.tList = keep;
            if (!ids.empty())
                s += "#T:" + join(ids, "|");
        }
    }
    return s;
}

void notifyLootLocked(double now)
{
    Lock &K = S().lock;
    if (now >= K.toastAt && now - K.toastAt < 3.0)
        return;
    K.toastAt = now;
    E().screen("lock_loot", "", 3.0);
}

bool lsHold(const std::string &k);
const std::map<std::string, LsRow> &lsRows()
{
    Ls &S_ = S().ls;
    if (S_.rowsLoaded)
        return S_.rows;
    S_.rowsLoaded = true;
    int n = 0;
    for (const auto &c : ensureContParsed())
    {
        if (c.kind != "DeadBody")
            continue;
        S_.rows[c.sid] = LsRow{c.x, c.y, c.z};
        ++n;
    }
    LOG("loot.ls_load ok=1 file=s2u_cont.tsv bodies=" + std::to_string(n));
    return S_.rows;
}
std::optional<std::string> lsBody(const std::string &id)
{
    if (!startsWith(id, "BP_AI_Human_C@"))
        return std::nullopt;
    auto sid = contSidOfId(id);
    if (sid && lsRows().count(*sid))
        return sid;
    return std::nullopt;
}
Counts lsCount(Obj o)
{
    return countAll(o, false);
}
Ls &lsScan()
{
    State &st = S();
    Ls &L = st.ls;
    if (!st.tk.loaded)
        return L;
    if (L.ix > st.tk.list.size())
        L.ix = 0;
    int loaded = 0;
    while (L.ix < st.tk.list.size())
    {
        L.ix += 1;
        std::string k = st.tk.list[L.ix - 1];
        std::string sid, lst;
        if (keyLsc(k, sid, lst))
        {
            if (!L.canon.count(sid))
            {
                L.canon[sid] = lst;
                ++loaded;
                auto m = L.mine.find(sid);
                if (m != L.mine.end() && m->second == lst)
                    L.done.insert(sid);
                else
                {
                    L.done.erase(sid);
                    if (m != L.mine.end())
                        LOGD("loot.ls_canon act=diff_from_mine sid=" + sid + " list=" + lf_q(lst));
                }
                LOGD(fmt("loot.ls_canon act=%s sid=%s list=%s", L.done.count(sid) ? "already_match" : "will_sync",
                         sid.c_str(), lf_q(lst).c_str()));
            }
        }
        else if (HOST())
        {
            std::string s2, l2;
            if (keyLsl(k, s2, l2))
            {
                if (!L.canon.count(s2))
                {
                    LOG("loot.ls_client_first ok=1 sid=" + s2);
                    takenAdd("lsc@" + s2 + ";" + l2);
                }
                else
                    LOG("loot.ls_client_first ok=0 why=already_has_canon sid=" + s2);
            }
        }
    }
    if (loaded > 0)
        LOG(fmt("loot.ls_loaded count=%d total=%zu", loaded, L.canon.size()));
    return L;
}
Counts lsTarget(const std::string &sid, std::vector<std::string> &keys)
{
    State &st = S();
    auto c = st.ls.canon.find(sid);
    Counts t = lsDec(c == st.ls.canon.end() ? std::string() : c->second);
    if (!st.tk.loaded)
        return t;
    bool dep = depOn();
    for (auto &k : st.tk.list)
    {
        std::string s2, items;
        int sg = keyCdelta(k, s2, items);
        if (sg == 0 || s2 != sid || (sg > 0 && !dep))
            continue;
        keys.push_back(k);
        for (auto &it : xItems(items))
            t[it.sid] = g0(t, it.sid) + sg * it.n;
    }
    return t;
}
bool lsFix(const std::string &sid, Obj o)
{
    State &st = S();
    Ls &L = st.ls;
    if (!VAL(o))
        return false;
    if (!st.it.run.empty())
        return false;
    Counts cur = lsCount(o);
    std::vector<std::string> keys;
    Counts tgt = lsTarget(sid, keys);
    std::optional<long long> uid = E().guid(o);
    Obj rk = E().first("CustomConsoleManagerRK");
    std::vector<std::string> add, rm;
    std::set<std::string> all;
    for (auto &kv : tgt)
        all.insert(kv.first);
    for (auto &kv : cur)
        all.insert(kv.first);
    for (auto &it : all)
    {
        long long d = std::max<long long>(0, g0(tgt, it)) - g0(cur, it);
        if (qs(it))
        {
        }
        else if (d > 0)
        {
            if (uid && *uid != 0 && VAL(rk))
            {
                bool ok = E().createItem(it, *uid, d);
                add.push_back(it + "x" + lld(d) + (ok ? "" : "(err)"));
            }
            else
                add.push_back(it + "x" + lld(d) + "(no_uid)");
        }
        else if (d < 0)
        {
            rmC(sid, it, -d);
            rm.push_back(it + "x" + lld(-d));
        }
    }
    for (auto &k : keys)
        st.pt.applied.insert(k);
    L.done.insert(sid);
    std::sort(add.begin(), add.end());
    std::sort(rm.begin(), rm.end());
    LOG(fmt("loot.ls_sync sid=%s uid=%s takes=%d add=%s rm=%s", sid.c_str(), uidStr(uid).c_str(), (int)keys.size(),
            lf_q(join(add, " ")).c_str(), lf_q(join(rm, " ")).c_str()));
    return true;
}
const std::map<std::string, CkRow> &lsCrows();
bool lsHold(const std::string &k)
{
    if (!FON("lootshare"))
        return false;
    std::string sid;
    if (!keyCtakeSid(k, sid))
        return false;
    Ls &L = S().ls;
    if (depOn() && !lsRows().count(sid))
        return true;
    if (FON("lscont") && lsCrows().count(sid))
        return !L.cb.count(sid);
    if (contGenOn() && genSid(sid))
        return true;
    return L.canon.count(sid) && !L.done.count(sid);
}
bool lsSame(const std::string &sid, Obj o)
{
    Counts cur = lsCount(o);
    std::vector<std::string> keys;
    Counts tgt = lsTarget(sid, keys);
    std::set<std::string> all;
    for (auto &kv : tgt)
        all.insert(kv.first);
    for (auto &kv : cur)
        all.insert(kv.first);
    for (auto &it : all)
        if (!qs(it) && std::max<long long>(0, g0(tgt, it)) != g0(cur, it))
            return false;
    return true;
}
void lsCopen(const std::string &id, Obj pw);
void lsOpen(const std::string &id, Obj pw)
{
    if (!FON("lootshare"))
        return;
    auto sid = lsBody(id);
    if (!sid)
    {
        lsCopen(id, pw);
        return;
    }
    Ls &L = lsScan();
    Obj o = interacted(pw);
    bool dep = depOn();
    if (L.canon.count(*sid) || L.mine.count(*sid))
    {
        if (dep)
        {
            if (!L.crd)
                L.crd = LsRead{*sid, id, NOW() + F("lsctake", 0.3), true};
            return;
        }
        if (!L.canon.count(*sid))
            return;
        if (L.done.count(*sid) && (!o || lsSame(*sid, o)))
            return;
        if (L.done.count(*sid))
        {
            if (L.rc.count(*sid))
                return;
            L.rc.insert(*sid);
        }
        if (!L.crd)
            L.crd = LsRead{*sid, id, NOW() + F("lsctake", 0.3), true};
        return;
    }
    if (!o)
        return;
    std::string Ls_ = lsEnc(lsCount(o));
    L.mine[*sid] = Ls_;
    L.done.insert(*sid);
    if (HOST())
        takenAdd("lsc@" + *sid + ";" + Ls_);
    else
        S().tList.push_back(TOut{"lsl@" + *sid + ";c;" + Ls_, NOW() + F("resend", 6)});
    LOG(fmt("loot.ls_open sid=%s role=%s list=%s", sid->c_str(), ROLE(), lf_q(Ls_).c_str()));
    if (dep && !L.crd)
        L.crd = LsRead{*sid, id, NOW() + F("lsctake", 0.3), true};
}
bool lsNoG(Obj o)
{
    if (F("cloot", 0) == 1)
        return true;
    if (!FON("lsnog"))
        return false;
    V3 q;
    E().loc(o, q);
    Ls &L = S().ls;
    std::string key = fmt("%.0f,%.0f,%.0f", q.x / 100, q.y / 100, q.z / 100);
    auto f = L.nog.find(key);
    if (f == L.nog.end())
    {
        auto sid = contSidXYZ(q.x, q.y, q.z);
        bool v = sid && lsRows().count(*sid);
        L.nog[key] = v;
        if (v)
            LOG("loot.ls_nog sid=" + *sid + " act=skip_g_list");
        return v;
    }
    return f->second;
}
void lsCread();
void lsCsync();
bool lsWorldReset(Ls &L, const char *why)
{
    const uint64_t e = E().localEpoch();
    if (!e)
        return false;
    if (!L.worldEpoch)
    {
        L.worldEpoch = e;
        return false;
    }
    if (e == L.worldEpoch)
        return false;
    const uint64_t old = L.worldEpoch;
    L.worldEpoch = e;
    L.canon.clear();
    L.mine.clear();
    L.cb.clear();
    L.done.clear();
    L.rc.clear();
    L.emp.clear();
    L.nog.clear();
    L.hold.clear();
    L.tookBySid.clear();
    L.ix = 0;
    L.crd.reset();
    L.at = 0;
    L.err = 0;
    if (nola::diag::enabled())
        nola::diag::note("A5|epoch", "reset", NOW(), [&] {
            return "loot.ls_epoch why=" + lf_q(why) + " from=" + std::to_string(old) + " to=" + std::to_string(e) +
                   " rows=" + std::to_string(L.rows.size());
        });
    return true;
}

void lsTick()
{
    if (!FON("lootshare"))
        return;
    State &st = S();
    Ls &L = st.ls;
    lsWorldReset(L, "lsTick");
    double now = NOW();
    if (L.crd)
    {
        try
        {
            lsCread();
        }
        catch (const std::exception &e)
        {
            L.crd.reset();
            LOGE("loot.ls_err ok=0 act=lscont err=" + lf_q(e.what()));
        }
    }
    if (now < L.at)
        return;
    L.at = now + F("lsper", 1);
    try
    {
        lsScan();
        if (FON("lscont") && !depOn())
            lsCsync();
        Obj pw = E().pawn();
        if (!VAL(pw))
            return;
        const auto &R = lsRows();
        V3 q;
        E().loc(pw, q);
        std::optional<std::string> bsid;
        if (st.lock.mine)
            bsid = lsBody(*st.lock.mine);
        std::vector<std::string> want;
        double r2 = sq(F("lsr", 3000));
        for (auto &kv : L.canon)
        {
            auto r = R.find(kv.first);
            if (!L.done.count(kv.first) && r != R.end() && (!bsid || kv.first != *bsid) &&
                sq(r->second.x - q.x) + sq(r->second.y - q.y) <= r2)
                want.push_back(kv.first);
        }
        if (want.empty() || !st.it.run.empty())
            return;
        double rc = sq(F("icontr", 300));
        for (Obj o : E().all("BP_AI_Human_C"))
        {
            if (want.empty())
                break;
            if (!VAL(o) || aliveOr(o, true))
                continue;
            V3 p;
            if (!E().loc(o, p))
                continue;
            for (size_t i = 0; i < want.size(); ++i)
            {
                const LsRow &r = R.at(want[i]);
                if (sq(r.x - p.x) + sq(r.y - p.y) + sq(r.z - p.z) <= rc)
                {
                    std::string sid = want[i];
                    want.erase(want.begin() + (long)i);
                    lsFix(sid, o);
                    break;
                }
            }
        }
    }
    catch (const std::exception &e)
    {
        L.err += 1;
        if (L.err <= 5)
            LOGE("loot.ls_err ok=0 act=tick err=" + lf_q(e.what()));
    }
}
const std::map<std::string, CkRow> &lsCrows()
{
    static const std::map<std::string, CkRow> empty;
    Ls &L = S().ls;
    if (L.ckLoaded)
        return L.ck;
    double rt = F("crowsretry", 30);
    if (rt > 0 && NOW() < L.ckAt)
        return empty;
    std::map<std::string, CkRow> R;
    int n = 0;
    std::string text;
    if (tabText("s2u_contk.tsv", text))
        for (auto &l : lines(text))
        {
            auto f = splitAll(l, '\t');
            if (f.size() < 6 || !allOf(f[0], isX))
                continue;
            CkRow r;
            if (!fullNum(f[1], r.x) || !fullNum(f[2], r.y) || !fullNum(f[3], r.z))
                continue;
            std::string its = firstTok(f[5]);
            if (its.empty())
                continue;
            for (auto &it : splitNE(its, ','))
                r.set.insert(it);
            R[f[0]] = r;
            ++n;
        }
    L.ck = R;
    if (rt <= 0)
        L.ckLoaded = true;
    else if (n > 0)
        L.ckLoaded = true;
    else
        L.ckAt = NOW() + rt;
    if (n > 0)
        LOG("loot.ls_cont_load ok=1 file=s2u_contk.tsv conts=" + std::to_string(n));
    else
        LOGW("loot.ls_cont_load ok=0 why=missing_or_empty file=s2u_contk.tsv retry_s=" + numStr(rt));
    return L.ck;
}
std::optional<std::string> lsCid(const std::string &id)
{
    if (startsWith(id, "BP_AI_Human_C") || has(id, "PlayerStash"))
        return std::nullopt;
    double a, b, c;
    if (!idCoords(id, a, b, c))
        return std::nullopt;
    double x = a * 10, y = b * 10, z = c * 10;
    std::optional<std::string> best;
    double bd = sq(F("lscr", 150));
    for (auto &kv : lsCrows())
    {
        double d = sq(kv.second.x - x) + sq(kv.second.y - y) + sq(kv.second.z - z);
        if (d <= bd)
        {
            best = kv.first;
            bd = d;
        }
    }
    if (!best)
        if (auto k = contKey(id); k && (genSid(*k) || (depOn() && !lsRows().count(*k))))
            return k;
    return best;
}
void lsCopen(const std::string &id, Obj)
{
    if (!FON("lscont"))
        return;
    auto sid = lsCid(id);
    if (!sid)
        return;
    State &st = S();
    Ls &L = st.ls;
    if (L.crd || (!depOn() && L.cb.count(*sid) && !genSid(*sid)))
        return;
    if (!st.lock.psid || *st.lock.psid != *sid)
    {
        LOG("loot.ls_cont_noptake sid=" + *sid + " psid=" + (st.lock.psid ? *st.lock.psid : std::string("nil")));
        return;
    }
    L.crd = LsRead{*sid, id, NOW() + F("lsctake", 0.3), false};
}
Counts lsLoot(const Counts &c)
{
    Counts r;
    for (auto &kv : c)
        if (kv.second > 0 && syncableSid(kv.first))
            r[kv.first] = kv.second;
    return r;
}
void lsDelta(const std::string &sid, Counts &took, Counts &lost)
{
    took.clear();
    lost.clear();
    State &st = S();
    Lock &K = st.lock;
    if (!K.psid || *K.psid != sid || !K.psnap || K.psnapInf)
        return;
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    long long m = 0;
    Counts before = *K.psnap;
    Counts now = invSnapI(pw, m);
    Counts afterWorn;
    if (K.hasWorn && wornCounts(pw, afterWorn))
    {
        for (auto &kv : K.wornSnap)
            before[kv.first] += kv.second;
        for (auto &kv : afterWorn)
            now[kv.first] += kv.second;
    }
    for (auto &kv : now)
    {
        long long d = kv.second - g0(before, kv.first);
        if (d > 0)
            took[kv.first] = d;
    }
    for (auto &kv : before)
    {
        long long d = kv.second - g0(now, kv.first);
        if (d > 0)
            lost[kv.first] = d;
    }
}
Obj lootWin()
{
    InvUi &U = S().invUi;
    if (VAL(U.visWidget))
        return U.visWidget;
    Obj w = S().lock.widget;
    if (VAL(w))
        return w;
    invWidgetState();
    return VAL(U.visWidget) ? U.visWidget : S().lock.widget;
}
bool lsEqWin(const char *what, const std::string &name, Obj w, const Counts &cur, Counts t,
             const std::vector<std::string> &keys)
{
    {
        Ls &Lx = S().ls;
        if (lsWorldReset(Lx, "lsEqWin"))
            return false;
        auto gt = E().gameSecs();
        std::string cause = "canon=" + std::to_string(Lx.canon.size()) + " mine=" + std::to_string(Lx.mine.size()) +
                            " done=" + std::to_string(Lx.done.size()) + " loaded=" + std::to_string(S().tk.loaded) +
                            " gs=" + (gt ? std::to_string((long long)*gt) : std::string("nil"));
        if (nola::diag::enabled())
            nola::diag::note("A5|ls|" + name + "|" + what, cause, NOW(), [&] {
                return std::string("loot.ls_stat kind=") + what + " sid=" + name +
                       " canon=" + std::to_string(Lx.canon.size()) + " mine=" + std::to_string(Lx.mine.size()) +
                       " done=" + std::to_string(Lx.done.size()) +
                       " gt_s=" + (gt ? std::to_string((long long)*gt) : std::string("nil")) +
                       " tk_loaded=" + std::to_string(S().tk.loaded ? 1 : 0) +
                       " cid=" + (S().tk.cid ? *S().tk.cid : std::string("nil"));
            });
    }
    Counts took, lost;
    lsDelta(name, took, lost);
    for (auto &kv : took)
        t[kv.first] = g0(t, kv.first) - kv.second;
    bool dep = depOn();
    Lock &K = S().lock;
    if (dep)
    {
        K.ceq.clear();
        K.cpre.clear();
        for (auto &kv : lost)
        {
            if (!syncableSid(kv.first))
                continue;
            long long tt = std::max<long long>(0, g0(t, kv.first));
            long long a = std::min<long long>(kv.second, std::max<long long>(0, g0(cur, kv.first) - tt));
            if (a <= 0)
                continue;
            t[kv.first] = tt + a;
            K.cpre[kv.first] = a;
        }
    }
    std::set<std::string> all;
    for (auto &kv : t)
        all.insert(kv.first);
    for (auto &kv : cur)
        all.insert(kv.first);
    std::vector<std::string> add, rm, ilg;
    bool ok = true;
    bool iso = dep && isOn();
    std::vector<s2x_is::IState> iwant, igone;
    std::vector<s2x_is::Inst> hv;
    s2x_is::Plan ip;
    bool hok = false;
    if (iso)
    {
        isNet(name, iwant, igone);
        if (!iwant.empty() || !igone.empty())
            hv = isRead(w, InvWhere::Container, hok);
        if (hok)
            ip = s2x_is::plan(iwant, hv);
    }
    for (auto &it : all)
    {
        if (!syncableSid(it))
            continue;
        long long d = std::max<long long>(0, g0(t, it)) - g0(cur, it);
        if (d == 0)
            continue;
        long long done = 0, k = 0;
        if (hok && d > 0)
            k = isPutN(w, InvWhere::Container, it, d, ip.create, ilg);
        if (hok && d < 0)
            k = -isRmN(w, InvWhere::Container, it, -d, igone, hv, ip.left, ilg);
        bool r = true;
        if (d - k != 0)
            r = E().natPut(w, it, d - k, done);
        done += k;
        if (!r)
            ok = false;
        else if (dep)
            K.ceq[it] += d > 0 ? std::llabs(done) : -std::llabs(done);
        (d > 0 ? add : rm).push_back(it + "x" + lld(d > 0 ? d : -d) + (r ? "" : "(err)"));
    }
    if (hok)
        isFix(name, w, InvWhere::Container, iwant, ilg);
    if (!ilg.empty())
    {
        LOG(fmt("items.istate_win where=%s sid=%s ops=%s", inv_where_name(InvWhere::Container), name.c_str(),
                lf_q(join(ilg, " ")).c_str()));
        if (add.empty() && rm.empty())
            E().natRefresh(w);
    }
    if (dep && !K.cpre.empty())
    {
        std::vector<std::string> pre;
        for (auto &kv : K.cpre)
            pre.push_back(kv.first + "x" + lld(kv.second));
        LOG(fmt("items.cdeposit_keep sid=%s items=%s", name.c_str(), lf_q(join(pre, " ")).c_str()));
    }
    if (!add.empty() || !rm.empty())
        E().natRefresh(w);
    for (auto &k : keys)
        S().pt.applied.insert(k);
    std::sort(add.begin(), add.end());
    std::sort(rm.begin(), rm.end());
    LOG(fmt("loot.ls_win kind=%s where=%s sid=%s takes=%d add=%s rm=%s", what, inv_where_name(InvWhere::Container),
            name.c_str(), (int)keys.size(), lf_q(join(add, " ")).c_str(), lf_q(join(rm, " ")).c_str()));
    return ok;
}
Counts lsCtgt(const std::string &sid, const std::string &list, std::vector<std::string> &keys)
{
    State &st = S();
    Counts t = lsDec(list);
    if (!st.tk.loaded)
        return t;
    bool dep = depOn();
    for (auto &k : st.tk.list)
    {
        std::string s2, items;
        int sg = keyCdelta(k, s2, items);
        if (sg == 0 || s2 != sid || (sg > 0 && !dep))
            continue;
        keys.push_back(k);
        for (auto &it : xItems(items))
            t[it.sid] = g0(t, it.sid) + sg * it.n;
    }
    return t;
}
bool lsFix(const std::string &sid, Obj o);
void lsGenNew(const std::string &sid, Obj w, const Counts &cur)
{
    State &st = S();
    Counts want;
    std::vector<std::string> keys;
    std::vector<s2x_is::IState> its;
    if (st.tk.loaded)
        for (auto &k : st.tk.list)
        {
            std::string s2, items;
            if (!keyCtake(k, s2, items) || s2 != sid || st.pt.applied.count(k))
                continue;
            keys.push_back(k);
            for (auto &it : xItems(items))
                want[it.sid] += it.n;
            for (auto &s : keyStates(k))
                its.push_back(s);
        }
    std::vector<std::string> rm, ilg;
    bool hok = false;
    std::vector<s2x_is::Inst> hv;
    std::vector<long long> left;
    if (isOn() && !its.empty())
    {
        hv = isRead(w, InvWhere::Container, hok);
        for (auto &h : hv)
            left.push_back(h.n);
    }
    for (auto &kv : want)
    {
        if (!syncableSid(kv.first))
            continue;
        long long n = std::min<long long>(kv.second, g0(cur, kv.first));
        if (n <= 0)
            continue;
        long long done = 0, k = 0;
        if (hok)
            k = isRmN(w, InvWhere::Container, kv.first, n, its, hv, left, ilg);
        bool r = true;
        if (n - k > 0)
            r = E().natPut(w, kv.first, -(n - k), done);
        rm.push_back(kv.first + "x" + lld(n) + (r ? "" : "(err)"));
    }
    if (!ilg.empty())
        LOG(fmt("items.istate_rm where=%s sid=%s ops=%s", inv_where_name(InvWhere::Container), sid.c_str(),
                lf_q(join(ilg, " ")).c_str()));
    if (!rm.empty())
        E().natRefresh(w);
    for (auto &k : keys)
        st.pt.applied.insert(k);
    std::sort(rm.begin(), rm.end());
    LOG(fmt("loot.ls_cont_reopen where=%s sid=%s takes=%d rm=%s", inv_where_name(InvWhere::Container), sid.c_str(),
            (int)keys.size(), lf_q(join(rm, " ")).c_str()));
}
bool lsPend(const std::string &sid)
{
    std::string a = "S2U_C_" + sid + "_", b = "S2U_K_" + sid + "_";
    for (auto &n : S().it.run)
        if (startsWith(n, a.c_str()) || startsWith(n, b.c_str()))
            return true;
    return false;
}
void lsMark(const std::string &sid, const Counts &cur)
{
    State &st = S();
    Lock &K = st.lock;
    if (!K.psid || *K.psid != sid)
        return;
    K.cfirst = cur;
    Counts c = cur;
    for (auto &kv : K.ceq)
        c[kv.first] = g0(c, kv.first) + kv.second;
    K.clast = c;
    K.cix = st.tk.loaded ? st.tk.list.size() : 0;
    Obj pw = E().pawn();
    Counts p;
    if (VAL(pw) && E().natItems(pw, inv_where_id(InvWhere::Pawn), true, p))
    {
        K.plast = p;
        K.hasPlastWorn = wornCounts(pw, K.plastWorn);
    }
    else
    {
        K.plast.reset();
        K.plastWorn.clear();
        K.hasPlastWorn = false;
    }
}
void lsDelta(const std::string &sid, Counts &took, Counts &lost);
Obj lootWin();

Counts lsThrowFilter(const Counts &src)
{
    Counts out;
    for (const auto &kv : src)
        if (kv.second > 0 && syncableSid(kv.first))
            out[kv.first] = kv.second;
    return out;
}

LsHold &lsHoldTouch(Ls &L, const std::string &sid)
{
    auto it = L.hold.find(sid);
    if (it != L.hold.end())
    {
        it->second.lru = ++L.holdTick;
        return it->second;
    }
    if (L.hold.size() >= Ls::kHoldCap)
    {
        auto oldest = L.hold.begin();
        for (auto cur = L.hold.begin(); cur != L.hold.end(); ++cur)
            if (cur->second.lru < oldest->second.lru)
                oldest = cur;
        L.tookBySid.erase(oldest->first);
        L.hold.erase(oldest);
    }
    LsHold &h = L.hold[sid];
    h.lru = ++L.holdTick;
    return h;
}

void lsThrowNote(const std::string &sid, const Counts &postEq, const Counts *preTook)
{
    Ls &L = S().ls;
    Counts cur = lsThrowFilter(postEq);
    Counts base = cur;
    if (preTook)
    {
        for (const auto &kv : *preTook)
            if (kv.second > 0 && syncableSid(kv.first))
                base[kv.first] += kv.second;
    }
    LsHold &h = lsHoldTouch(L, sid);
    h.snap = std::move(base);
    h.last = std::move(cur);
    h.hasLast = true;
    h.openActive = true;
    L.tookBySid.erase(sid);
}

void lsThrowAnchor(const LsRead &R, Obj w, const Counts &fallbackCur)
{
    if (has(R.id, "PlayerStash"))
        return;
    Counts postEq, preTook, preLost;
    lsDelta(R.sid, preTook, preLost);
    if (!VAL(w) || !E().natItems(w, inv_where_id(InvWhere::Container), false, postEq))
        postEq = fallbackCur;
    lsThrowNote(R.sid, postEq, &preTook);
}

void lsThrowSample(const std::string &sid)
{
    Obj w = lootWin();
    Counts raw;
    if (!VAL(w) || !E().natItems(w, inv_where_id(InvWhere::Container), false, raw))
        return;
    Counts cur = lsThrowFilter(raw);
    Ls &L = S().ls;
    auto it = L.hold.find(sid);
    if (it == L.hold.end() || !it->second.openActive)
    {
        Counts took, lost;
        lsDelta(sid, took, lost);
        lsThrowNote(sid, cur, &took);
        return;
    }
    it->second.last = std::move(cur);
    it->second.hasLast = true;
    it->second.lru = ++L.holdTick;
}

void lsThrowAdjust(const std::string &sid, const std::string &itemSid, long long delta)
{
    if (delta == 0 || !syncableSid(itemSid))
        return;
    Ls &L = S().ls;
    auto it = L.hold.find(sid);
    if (it == L.hold.end() || !it->second.openActive)
        return;
    long long nv = g0(it->second.snap, itemSid) + delta;
    if (nv > 0)
        it->second.snap[itemSid] = nv;
    else
        it->second.snap.erase(itemSid);
    it->second.lru = ++L.holdTick;
}

void lsThrowCancel(const std::string &sid)
{
    Ls &L = S().ls;
    auto it = L.hold.find(sid);
    if (it != L.hold.end())
        it->second.openActive = false;
    L.tookBySid.erase(sid);
}

void lsThrowDiff(const std::string &sid, const std::string &mine, const Lock &K, const Counts &after,
                 const Counts *afterWorn)
{
    if (has(mine, "PlayerStash") || E().restoreSuppress() || !FON("ptake") || !FON("taken") || K.psnapInf || !K.psnap)
    {
        lsThrowCancel(sid);
        return;
    }
    Ls &L = S().ls;
    auto itH = L.hold.find(sid);
    if (itH == L.hold.end() || !itH->second.openActive)
    {
        L.tookBySid.erase(sid);
        return;
    }
    LsHold &h = itH->second;
    h.openActive = false;
    h.lru = ++L.holdTick;
    Obj w = lootWin();
    Counts liveCur;
    if (VAL(w) && E().natItems(w, inv_where_id(InvWhere::Container), false, liveCur))
    {
        h.last = lsThrowFilter(liveCur);
        h.hasLast = true;
    }
    if (!h.hasLast)
    {
        L.tookBySid.erase(sid);
        return;
    }
    Counts before = *K.psnap;
    Counts cur = after;
    if (K.hasWorn && afterWorn)
    {
        for (const auto &kv : K.wornSnap)
            before[kv.first] += kv.second;
        for (const auto &kv : *afterWorn)
            cur[kv.first] += kv.second;
    }
    Counts sessionGain;
    for (const auto &kv : cur)
    {
        long long d = kv.second - g0(before, kv.first);
        if (d > 0 && syncableSid(kv.first))
            sessionGain[kv.first] = d;
    }
    Counts priorTook;
    if (auto itT = L.tookBySid.find(sid); itT != L.tookBySid.end())
        priorTook = itT->second;
    Counts nextTook;
    std::vector<std::string> parts;
    for (const auto &kv : h.snap)
    {
        const std::string &item = kv.first;
        if (kv.second <= 0 || !syncableSid(item))
            continue;
        long long drop = kv.second - g0(h.last, item);
        long long acct = g0(sessionGain, item) + g0(priorTook, item);
        if (drop > acct)
            parts.push_back(item + "x" + lld(drop - acct));
        else if (drop > 0 && acct > drop)
            nextTook[item] = acct - drop;
        else if (drop <= 0 && acct > 0)
            nextTook[item] = acct;
    }
    h.snap = h.last;
    if (nextTook.empty())
        L.tookBySid.erase(sid);
    else
        L.tookBySid[sid] = std::move(nextTook);
    if (parts.empty())
        return;
    std::sort(parts.begin(), parts.end());
    std::string thrown = join(parts, ",");
    ++L.throwSeq;
    std::string key =
        fmt("ctake@%s;t%d:%llu;%s", sid.c_str(), E().myPid(), (unsigned long long)L.throwSeq, thrown.c_str());
    State &st = S();
    st.pt.applied.insert(key);
    if (HOST())
        takenAdd(key);
    else
    {
        st.tList.push_back(TOut{key, NOW() + F("resend", 6)});
        takenAdd(key);
    }
    LOG("items.lsthrow_take sid=" + sid + " key=" + lf_q(key) + " items=" + lf_q(thrown));
}

void lsCreadDep(const LsRead &R, Obj w, const Counts &cur)
{
    State &st = S();
    Ls &L = st.ls;
    if (!L.canon.count(R.sid) && !L.mine.count(R.sid))
    {
        Counts loot = lsLoot(cur);
        Counts full = loot;
        Counts took, lost;
        lsDelta(R.sid, took, lost);
        for (auto &kv : took)
            if (syncableSid(kv.first))
                full[kv.first] += kv.second;
        for (auto &kv : lost)
        {
            long long a = std::min<long long>(kv.second, g0(loot, kv.first));
            if (a > 0)
                full[kv.first] -= a;
        }
        int mk = 0;
        if (st.tk.loaded)
            for (auto &k : st.tk.list)
            {
                std::string s2, items;
                int sg = keyCdelta(k, s2, items);
                if (sg == 0 || s2 != R.sid || (!st.pt.applied.count(k) && !st.pt.base.count(k)))
                    continue;
                ++mk;
                for (auto &it : xItems(items))
                    if (syncableSid(it.sid))
                        full[it.sid] = g0(full, it.sid) - sg * it.n;
            }
        std::string Lst = lsEnc(full);
        if (Lst == "-")
        {
            L.emp.insert(R.sid);
            LOG("loot.ls_cont_empty sid=" + R.sid + " cdeposit=1");
        }
        else
        {
            L.mine[R.sid] = Lst;
            if (HOST())
            {
                takenAdd("lsc@" + R.sid + ";" + Lst);
                lsScan();
            }
            else
                st.tList.push_back(TOut{"lsl@" + R.sid + ";c;" + Lst, NOW() + F("resend", 6)});
            LOG(fmt("loot.ls_cont_open sid=%s role=%s cdeposit_back=%d list=%s", R.sid.c_str(), ROLE(), mk,
                    lf_q(Lst).c_str()));
        }
    }
    auto c = L.canon.find(R.sid);
    auto m = L.mine.find(R.sid);
    bool has = c != L.canon.end() || m != L.mine.end();
    std::string tl = c != L.canon.end() ? c->second : m != L.mine.end() ? m->second : std::string("-");
    std::vector<std::string> keys;
    Counts t = lsCtgt(R.sid, tl, keys);
    const uint64_t ep0 = L.worldEpoch;
    lsEqWin("lscont", R.sid, w, cur, t, keys);
    if (L.worldEpoch != ep0)
        return;
    if (has)
        L.cb[R.sid] = tl;
    lsMark(R.sid, cur);
    lsThrowAnchor(R, w, cur);
}
void lsCread()
{
    State &st = S();
    Ls &L = st.ls;
    if (!L.crd)
        return;
    LsRead R = *L.crd;
    Lock &K = st.lock;
    if (!K.mine || *K.mine != R.id || !VAL(E().pawn()))
    {
        L.crd.reset();
        LOGW("loot.ls_cont_closed ok=0 why=closed_before_read sid=" + R.sid);
        return;
    }
    if (NOW() < R.ta)
        return;
    bool dep = depOn();
    if (dep && lsPend(R.sid))
    {
        L.crd->ta = NOW() + F("lsctake", 0.3);
        return;
    }
    L.crd.reset();
    Obj w = lootWin();
    Counts cur;
    bool nat = VAL(w) && E().natItems(w, inv_where_id(InvWhere::Container), false, cur);
    if (R.body)
    {
        std::vector<std::string> keys;
        Counts tgt;
        if (dep)
        {
            auto c = L.canon.find(R.sid);
            auto m = L.mine.find(R.sid);
            tgt = lsCtgt(R.sid,
                         c != L.canon.end()  ? c->second
                         : m != L.mine.end() ? m->second
                                             : std::string("-"),
                         keys);
        }
        else
            tgt = lsTarget(R.sid, keys);
        if (nat)
        {
            const uint64_t ep0 = L.worldEpoch;
            lsEqWin("lootshare", R.sid, w, cur, tgt, keys);
            if (L.worldEpoch != ep0)
                return;
            if (dep)
                lsMark(R.sid, cur);
            lsThrowAnchor(R, w, cur);
        }
        else
        {
            bool r = lsFix(R.sid, interacted(E().pawn()));
            LOGW(fmt("loot.ls_nonat ok=%d kind=body sid=%s act=node_fallback", r ? 1 : 0, R.sid.c_str()));
        }
        L.done.insert(R.sid);
        return;
    }
    if (!nat)
    {
        LOGW("loot.ls_nonat ok=0 kind=container sid=" + R.sid + " act=keep_local");
        return;
    }
    lsScan();
    if (dep)
    {
        lsCreadDep(R, w, cur);
        return;
    }
    if (L.cb.count(R.sid))
    {
        auto c = L.canon.find(R.sid);
        if (c != L.canon.end() && c->second != L.cb[R.sid])
        {
            std::string cs = c->second;
            std::vector<std::string> keys;
            Counts t = lsCtgt(R.sid, cs, keys);
            const uint64_t ep0 = L.worldEpoch;
            lsEqWin("lscont", R.sid, w, cur, t, keys);
            if (L.worldEpoch != ep0)
                return;
            L.cb[R.sid] = cs;
        }
        else
            lsGenNew(R.sid, w, cur);
        lsThrowAnchor(R, w, cur);
        return;
    }
    if (!L.canon.count(R.sid) && !L.mine.count(R.sid))
    {
        Counts full = lsLoot(cur);
        Counts took, lost;
        lsDelta(R.sid, took, lost);
        for (auto &kv : took)
            if (syncableSid(kv.first))
                full[kv.first] += kv.second;
        std::string Lst = lsEnc(full);
        if (Lst == "-")
        {
            LOG("loot.ls_cont_empty sid=" + R.sid + " cdeposit=0");
            return;
        }
        L.mine[R.sid] = Lst;
        if (HOST())
        {
            takenAdd("lsc@" + R.sid + ";" + Lst);
            lsScan();
        }
        else
            st.tList.push_back(TOut{"lsl@" + R.sid + ";c;" + Lst, NOW() + F("resend", 6)});
        LOG(fmt("loot.ls_cont_open sid=%s role=%s list=%s", R.sid.c_str(), ROLE(), lf_q(Lst).c_str()));
    }
    auto c = L.canon.find(R.sid);
    std::string tl = c != L.canon.end() ? c->second : L.mine[R.sid];
    std::vector<std::string> keys;
    Counts t = lsCtgt(R.sid, tl, keys);
    const uint64_t ep0 = L.worldEpoch;
    lsEqWin("lscont", R.sid, w, cur, t, keys);
    if (L.worldEpoch != ep0)
        return;
    L.cb[R.sid] = tl;
    lsThrowAnchor(R, w, cur);
}
bool lsCfill(const std::string &sid, const std::string &newL, const std::optional<std::string> &oldL)
{
    State &st = S();
    Ls &L = st.ls;
    const auto &rows = lsCrows();
    auto row = rows.find(sid);
    if (row == rows.end())
        return false;
    Counts t = lsDec(newL);
    std::vector<std::string> keys;
    if (oldL)
    {
        for (auto &kv : lsDec(*oldL))
            t[kv.first] = g0(t, kv.first) - kv.second;
    }
    else if (st.tk.loaded)
    {
        for (auto &k : st.tk.list)
        {
            std::string s2, items;
            if (keyCtake(k, s2, items) && s2 == sid)
            {
                keys.push_back(k);
                for (auto &it : xItems(items))
                    t[it.sid] = g0(t, it.sid) - it.n;
            }
        }
    }
    std::vector<std::string> add, rm;
    for (auto &kv : t)
    {
        const std::string &it = kv.first;
        long long d = kv.second;
        if (qs(it))
        {
        }
        else if (d > 0)
        {
            if (row->second.set.count(it))
            {
                long long k = std::min<long long>(d, FI("icmax", 1000));
                for (long long j = 0; j < k; ++j)
                    st.it.run.push_back("S2U_K_" + sid + "_" + it + "_1");
                add.push_back(it + "x" + lld(d));
            }
            else
                add.push_back(it + "x" + lld(d) + "(no_k_node)");
        }
        else if (d < 0 && oldL)
        {
            rmC(sid, it, -d);
            rm.push_back(it + "x" + lld(-d));
        }
    }
    for (auto &k : keys)
        st.pt.applied.insert(k);
    L.cb[sid] = newL;
    std::sort(add.begin(), add.end());
    std::sort(rm.begin(), rm.end());
    LOG(fmt("loot.ls_cont_fill act=%s sid=%s takes=%d add=%s rm=%s", oldL ? "fix_to_host" : "fill_canon", sid.c_str(),
            (int)keys.size(), lf_q(join(add, " ")).c_str(), lf_q(join(rm, " ")).c_str()));
    return true;
}
void lsCsync()
{
    Ls &L = S().ls;
    auto cb = L.cb;
    for (auto &kv : cb)
    {
        auto c = L.canon.find(kv.first);
        if (c != L.canon.end() && c->second != kv.second)
            lsCfill(kv.first, c->second, kv.second);
    }
}

bool clIs(Obj pw);
const Counts &boxLoad()
{
    Ss &Sx = S().ss;
    if (Sx.boxLoaded)
        return Sx.box;
    Sx.boxLoaded = true;
    std::string text;
    if (E().readText("ss_box.txt", text))
        for (auto &l : lines(text))
        {
            auto f = splitAll(l, '\t');
            if (f.size() != 2 || !allOf(f[0], isW) || !allOf(f[1], isD))
                continue;
            Sx.box[f[0]] = (long long)numOr(f[1], 0);
        }
    return Sx.box;
}
void boxSave()
{
    if (!FON("ssbox") || HOST())
        return;
    const Counts &bx = S().ss.box;
    std::string out;
    for (auto &kv : bx)
        out += kv.first + "\t" + lld(kv.second) + "\n";
    E().writeText("ss_box.txt", out);
}
void boxAdd(const std::string &sid, long long n, bool flush = true)
{
    if (!FON("ssbox") || HOST())
        return;
    boxLoad();
    Counts &bx = S().ss.box;
    long long v = g0(bx, sid) + n;
    if (v > 0)
        bx[sid] = v;
    else
        bx.erase(sid);
    if (flush)
        boxSave();
}
void ssRewrite()
{
    std::string out;
    for (auto &h : S().ss.hist)
        out += fmt("%.1f\t%s\n", h.t, h.op.c_str());
    E().writeText("stash_ledger.txt", out);
}
Ss &ssInit()
{
    Ss &Sx = S().ss;
    if (Sx.init)
        return Sx;
    Sx.init = true;
    if (HOST())
    {
        std::string text;
        if (E().readText("stash_ledger.txt", text))
            for (auto &l : lines(text))
            {
                size_t tb = l.find('\t');
                if (tb == std::string::npos || tb == 0 || tb + 1 >= l.size())
                    continue;
                std::string ts = l.substr(0, tb);
                bool ok = true;
                for (char c : ts)
                    if (!(isD(c) || c == '.'))
                        ok = false;
                auto t = tonum(ts);
                if (!ok || !t)
                    continue;
                std::string op = l.substr(tb + 1);
                Sx.hist.push_back(SsHist{*t, op});
                ssOps(Sx.led, op);
            }
        LOG("stash.load ok=1 file=stash_ledger.txt ops=" + std::to_string(Sx.hist.size()));
    }
    return Sx;
}
void ssRecord(Ss &Sx, const std::string &op)
{
    if (!HOST())
        return;
    double gt = E().gameSecs().value_or(0);
    Sx.hist.push_back(SsHist{gt, op});
    E().appendText("stash_ledger.txt", fmt("%.1f\t%s\n", gt, op.c_str()));
    Sx.yl.reset();
}
void ssQueue(const std::string &prefix, const std::string &sid, long long n)
{
    for (auto &s : nodeBits(prefix, sid, n))
        S().it.run.push_back(s);
}
bool sstashOn()
{
    return FON("sstash") && !FON("sharedstash");
}
void ssNoteSuppressed()
{
    if (FON("sstash") && FON("sharedstash") && !S().ss.suppressedLog)
    {
        S().ss.suppressedLog = true;
        LOG("stash.suppress why=sharedstash_enabled");
    }
}
std::string stashNoteI(const std::string &ops)
{
    if (FON("sharedstash"))
    {
        ssNoteSuppressed();
        return "";
    }
    Ss &Sx = ssInit();
    ssOps(Sx.led, ops);
    ssRecord(Sx, ops);
    Sx.seq += 1;
    Sx.out.push_back(ItOutE{NOW(), lld(Sx.seq) + "," + ops});
    LOG("stash.note ops=" + lf_q(ops));
    return ssText(Sx.led);
}
std::string ssOutI()
{
    if (!sstashOn())
    {
        ssNoteSuppressed();
        return "";
    }
    Ss &Sx = ssInit();
    double now = NOW();
    std::vector<ItOutE> keep;
    std::vector<std::string> parts;
    for (auto &e : Sx.out)
        if (now - e.t < 2)
        {
            keep.push_back(e);
            parts.push_back(e.s);
        }
    Sx.out = keep;
    std::string r = parts.empty() ? std::string() : "#Y:" + join(parts, "|");
    if (HOST() && E().lookOn())
    {
        if (!Sx.yl)
        {
            SsYl y;
            y.chunks = ylChunks(ssText(Sx.led));
            for (size_t i = 0; i < y.chunks.size(); ++i)
                y.hashes.push_back(E().lookPut("YL" + std::to_string(i + 1) + "~" + y.chunks[i]));
            Sx.yl = y;
        }
        SsYl &Y = *Sx.yl;
        Y.rr = Y.rr % Y.chunks.size() + 1;
        E().lookPut("YL" + std::to_string(Y.rr) + "~" + Y.chunks[Y.rr - 1]);
        r += "#YL:" + std::to_string(Y.chunks.size()) + "," + join(Y.hashes, ".");
    }
    return r;
}
long long ylIndex(const std::string &t)
{
    if (!startsWith(t, "YL"))
        return 0;
    size_t i = 2;
    while (i < t.size() && isD(t[i]))
        ++i;
    return std::strtoll(t.substr(2, i - 2).c_str(), nullptr, 10);
}
std::string ylBody(const std::string &t)
{
    if (!startsWith(t, "YL"))
        return t;
    size_t i = 2;
    while (i < t.size() && isD(t[i]))
        ++i;
    if (i == 2 || i >= t.size() || t[i] != '~')
        return t;
    return t.substr(i + 1);
}
void ssTick()
{
    if (!sstashOn())
    {
        ssNoteSuppressed();
        S().ss.open.reset();
        S().ss.out.clear();
        S().mc.yr.clear();
        return;
    }
    State &st = S();
    Ss &Sx = ssInit();
    double now = NOW();
    Obj pw = E().pawn();
    if (!VAL(pw))
        return;
    uint64_t addr = E().addr(pw);
    if (!Sx.addr || *Sx.addr != addr)
    {
        Sx.addr = addr;
        Sx.addrAt = now;
        Sx.addrN += 1;
        Sx.open.reset();
    }
    if (HOST() && !Sx.hist.empty() && now >= Sx.rbAt)
    {
        Sx.rbAt = now + 5;
        auto gt = E().gameSecs();
        double last = Sx.hist.back().t;
        bool newPawn = Sx.addrN > 1 && (!Sx.rbAddr || *Sx.rbAddr != addr) && now - Sx.addrAt >= 12;
        if (gt && (last > *gt + 60 || (newPawn && last > *gt + 1)))
        {
            std::vector<SsHist> keep;
            Sx.led.clear();
            for (auto &h : Sx.hist)
                if (h.t <= *gt)
                {
                    keep.push_back(h);
                    ssOps(Sx.led, h.op);
                }
            LOGW(fmt("stash.rollback why=older_host_save dropped=%d", (int)(Sx.hist.size() - keep.size())));
            Sx.hist = keep;
            ssRewrite();
            Sx.yl.reset();
        }
        if (now - Sx.addrAt >= 12)
            Sx.rbAddr = addr;
    }
    const std::optional<std::string> &mine = st.lock.mine;
    bool isBox = mine && has(*mine, "PlayerStash");
    if (isBox && !Sx.open)
    {
        long long m;
        SsOpen o;
        o.id = *mine;
        o.snap = invSnapI(pw, m);
        o.hasWorn = wornCounts(pw, o.wornSnap);
        Obj ia = interacted(pw);
        std::string g;
        if (ia && E().guidHex(ia, g))
            o.guid = g;
        Sx.open = o;
        LOG("stash.open key=" + lf_q(o.id));
        long long nsnap = 0;
        for (auto &kv : o.snap)
            nsnap += kv.second;
        nola::diag::note("A1|stashbox|" + o.id, "open", now, [&] {
            return "stash.open_diag key=" + lf_q(o.id) + " sids=" + std::to_string(o.snap.size()) +
                   " items=" + std::to_string(nsnap);
        });
    }
    else if (Sx.open && (!mine || *mine != Sx.open->id))
    {
        long long m;
        Counts before = Sx.open->snap;
        Counts after = invSnapI(pw, m);
        Counts afterWorn;
        if (Sx.open->hasWorn && wornCounts(pw, afterWorn))
        {
            for (auto &kv : Sx.open->wornSnap)
                before[kv.first] += kv.second;
            for (auto &kv : afterWorn)
                after[kv.first] += kv.second;
        }
        std::vector<std::string> ops;
        long long ghost = 0;
        bool boxDirty = false;
        std::set<std::string> keys;
        for (auto &kv : before)
            keys.insert(kv.first);
        for (auto &kv : after)
            keys.insert(kv.first);
        for (auto &sid : keys)
        {
            if (!syncableSid(sid) || qsh(sid))
                continue;
            long long d = g0(after, sid) - g0(before, sid);
            if (d != 0 && FON("ssbox"))
            {
                boxAdd(sid, -d, false);
                boxDirty = true;
            }
            if (d != 0)
                nola::diag::note("A1|stash|" + sid, d > 0 ? "removed" : "added", now, [&] {
                    return std::string("stash.book act=") + (d > 0 ? "remove" : "add") + " sid=" + sid +
                           " n=" + lld(d > 0 ? d : -d) + " key=" + lf_q(Sx.open->id);
                });
            if (d > 0)
            {
                long long have = g0(Sx.led, sid);
                if (d > have)
                {
                    if (!HOST() || FON("ssstrict"))
                    {
                        rmP(sid, d - have);
                        ghost += d - have;
                    }
                    d = have;
                }
                if (d > 0)
                    ops.push_back("-" + sid + "x" + lld(d));
            }
            else if (d < 0)
                ops.push_back("+" + sid + "x" + lld(-d));
        }
        if (boxDirty)
            boxSave();
        SsOpen opened = *Sx.open;
        Sx.open.reset();
        if (!ops.empty())
        {
            std::string op = join(ops, ".");
            ssOps(Sx.led, op);
            ssRecord(Sx, op);
            Sx.seq += 1;
            Sx.out.push_back(
                ItOutE{now, lld(Sx.seq) + "," + op + (opened.guid ? (".@" + *opened.guid) : std::string())});
        }
        LOG(fmt("stash.close ops=%s ghost_rm=%lld", ops.empty() ? "none" : lf_q(join(ops, " ")).c_str(), ghost));
    }
    if (now - Sx.pruneAt.value_or(-10) >= 1)
    {
        Sx.pruneAt = now;
        for (auto it = Sx.seen.begin(); it != Sx.seen.end();)
            if (now - it->second > 5)
                it = Sx.seen.erase(it);
            else
                ++it;
    }
    bool echo = E().peerLoopback();
    struct YIn
    {
        std::string ev, tok;
        int pid = -1;
    };
    std::vector<YIn> yins;
    bool mc = MC();
    Mc &M = st.mc;
    if (mc && now - M.yPrune.value_or(-10) >= 1)
    {
        M.yPrune = now;
        for (auto it = M.yseen.begin(); it != M.yseen.end();)
            if (now - it->second > 5)
                it = M.yseen.erase(it);
            else
                ++it;
    }
    std::string ys;
    if (mc && HOST())
    {
        for (int v = 0; !echo && v < E().views(); ++v)
        {
            if (!PARTV("Y", ys, v))
                continue;
            std::string tok = vTok(v);
            for (auto &ev : splitNE(ys, '|'))
                yins.push_back(YIn{ev, tok, E().viewPid(v)});
        }
    }
    else
    {
        if (!echo)
        {
            if (mc)
                ys = mcRelIn("Y");
            else
                PART("Y", ys);
        }
        for (auto &ev : splitNE(ys, '|'))
            yins.push_back(YIn{ev, std::string(), -1});
        if (mc && !echo)
        {
            std::string yr = mcRelIn("YR");
            int me = E().myPid();
            for (auto &ev : splitNE(yr, '|'))
            {
                size_t c0 = ev.find(',');
                if (c0 == std::string::npos)
                    continue;
                int pid = tokPid(ev.substr(0, c0));
                if (pid < 0 || pid == me)
                    continue;
                yins.push_back(YIn{ev.substr(c0 + 1), ev.substr(0, c0), pid});
            }
        }
    }
    for (auto &yi : yins)
    {
        const std::string &ev = yi.ev;
        size_t cm = ev.find(',');
        if (cm == std::string::npos || cm == 0 || cm + 1 >= ev.size() || !allOf(ev.substr(0, cm), isD))
            continue;
        double seq = numOr(ev.substr(0, cm), 0);
        std::string op = ev.substr(cm + 1);
        if (!yi.tok.empty())
        {
            std::string key = yi.tok + ":" + ev.substr(0, cm);
            bool was = M.yseen.count(key) != 0;
            M.yseen[key] = now;
            if (was)
                continue;
            M.yIn += 1;
            if (HOST())
                M.yr.push_back(McRel{now, yi.tok + "," + ev});
            LOG(fmt("stash.peer_op pid=%d seq=%s", yi.pid, ev.substr(0, cm).c_str()));
        }
        else
        {
            bool was = Sx.seen.count(seq) != 0;
            Sx.seen[seq] = now;
            if (was)
                continue;
        }
        ssOps(Sx.led, op);
        ssRecord(Sx, stripGuid(op));
        bool boxDirty = false;
        for (auto &it : signItems(op))
        {
            if (it.sign == '+')
            {
                ssQueue("S2U_SA_", it.sid, it.n);
                if (FON("ssbox"))
                {
                    boxAdd(it.sid, it.n, false);
                    boxDirty = true;
                }
            }
        }
        if (boxDirty)
            boxSave();
        LOG(fmt("stash.apply_op op=%s", lf_q(op).c_str()));
    }
    if (!HOST() && E().lookOn())
    {
        std::string sg;
        if (PART("YL", sg) && !Sx.open)
        {
            if (!Sx.ylSeen || sg != *Sx.ylSeen)
            {
                std::vector<std::string> parts;
                int miss = 0;
                size_t cm = sg.find(',');
                std::string hs;
                if (cm != std::string::npos && cm > 0 && allOf(sg.substr(0, cm), isD) && cm + 1 < sg.size())
                    hs = sg.substr(cm + 1);
                for (auto &h : splitNE(hs, '.'))
                {
                    std::string t;
                    if (E().lookGet(h, t))
                        parts.push_back(t);
                    else
                        ++miss;
                }
                if (miss == 0 && !parts.empty())
                {
                    std::stable_sort(parts.begin(), parts.end(), [](const std::string &a, const std::string &b) {
                        return ylIndex(a) < ylIndex(b);
                    });
                    Counts led;
                    for (auto &t : parts)
                        for (auto &it : xItems(ylBody(t)))
                            led[it.sid] = it.n;
                    Sx.led = led;
                    Sx.ylSeen = sg;
                    Sx.ylOk = true;
                }
            }
            if (Sx.ylOk && (!Sx.fillAddr || *Sx.fillAddr != addr) && now - Sx.addrAt >= F("ssdelay", 10))
            {
                Sx.fillAddr = addr;
                long long n = 0, kinds = 0;
                bool useBx = FON("ssbox") && FON("csave");
                Counts bx;
                if (useBx)
                    bx = boxLoad();
                Counts led = Sx.led;
                bool boxDirty = false;
                for (auto &kv : led)
                {
                    long long d = useBx ? kv.second - g0(bx, kv.first) : kv.second;
                    if (d > 0)
                    {
                        ssQueue("S2U_SA_", kv.first, d);
                        n += d;
                        kinds += 1;
                        if (useBx)
                        {
                            boxAdd(kv.first, d, false);
                            boxDirty = true;
                        }
                    }
                }
                if (boxDirty)
                    boxSave();
                LOG(fmt("stash.fill items=%lld kinds=%lld", n, kinds));
            }
        }
    }
}

const std::map<std::string, EqRow> &eqTab()
{
    State &st = S();
    if (st.eqLoaded)
        return st.eq;
    st.eqLoaded = true;
    int nList = 0;
    std::string text;
    if (E().readText("s2u_equip.tsv", text))
        s2m_equip::parse(text, [&](s2m_equip::Row &&row) {
            EqRow r;
            r.kind = std::move(row.kind);
            r.ammo = std::move(row.ammo);
            if (row.max)
                r.max = static_cast<double>(*row.max);
            st.eq[std::move(row.sid)] = std::move(r);
            ++nList;
        });
    LOG(fmt("items.equip_load ok=%d file=s2u_equip.tsv items=%d", st.eq.empty() ? 0 : 1, nList));
    if (st.eq.empty())
        LOGW("loot.cl_noequip ok=0 why=missing_or_empty file=s2u_equip.tsv");
    return st.eq;
}
Counts clHoldI(const Counts &want)
{
    if (FI("clammo", 0) != 1)
        return Counts();
    return clHold(want, eqTab(), true);
}
bool clVis(const std::string &str)
{
    if (str == "-")
        return false;
    if (FI("clammo", 0) != 1)
        return true;
    Counts want = clDec(str);
    Counts held = clHoldI(want);
    for (auto &kv : want)
        if (kv.second > g0(held, kv.first))
            return true;
    return false;
}

// Compass dead-mark key. Standard-basis hash; the compass ignores a key of 0, so a hash of 0 maps to 1.
uint64_t fnv64(const std::string &s)
{
    return s2m_items::cl::dead_mark_key(nola::fnv::hash(s));
}
Obj clGet(Cl &C, double now, uint64_t ad, const std::string &nm);
void clPushDeadMarks(Cl &C)
{
    if (HOST())
        return;
    std::vector<DeadMark> marks;
    if (!C.silent)
    {
        const double now = NOW();
        for (const auto &kv : C.R)
        {
            const ClR &R = kv.second;
            if (!R.gone && R.str != "-" && clVis(R.str))
            {
                double mx = R.x, my = R.y, mz = R.z;
                int32_t luid = 0;
                auto bi = C.B.find(kv.first);
                if (bi != C.B.end() && bi->second.st == "live" && bi->second.ad)
                {
                    Obj o = clGet(C, now, bi->second.ad, bi->second.nm);
                    if (VAL(o))
                    {
                        V3 q;
                        if (E().loc(o, q) && std::fabs(q.x) + std::fabs(q.y) >= 100.0)
                        {
                            mx = q.x;
                            my = q.y;
                            mz = q.z;
                        }
                        if (auto g = E().guid(o); g && *g > 0 && *g <= 0x7fffffffLL)
                            luid = static_cast<int32_t>(*g);
                    }
                    if (luid == 0 && bi->second.uid && *bi->second.uid > 0 && *bi->second.uid <= 0x7fffffffLL)
                        luid = static_cast<int32_t>(*bi->second.uid);
                }
                if (luid == 0 && R.uid > 0 && R.uid <= 0x7fffffffLL)
                    luid = static_cast<int32_t>(R.uid);
                marks.push_back(DeadMark{fnv64(kv.first), mx, my, mz, luid});
            }
        }
    }
    E().setDeadMarkers(marks);
}
double clRange()
{
    double r = F("clr", 4000);
    return r == 2500.0 ? 4000.0 : r;
}

Cl &clSt()
{
    State &st = S();
    std::string wk = E().worldKey();
    if (st.cl && st.cl->wk != wk)
    {
        if (st.cl->B.size() + st.cl->K.size() > 0)
            LOG(fmt("loot.cl_world_clear why=world_changed bodies=%d host_bodies=%d", (int)st.cl->B.size(),
                    (int)st.cl->K.size()));
        if (!st.cl->gcLast.empty() && st.cl->gcLast != "0")
            E().gcFeed(0, {});
        E().setDeadMarkers({});
        st.cl.reset();
    }
    if (!st.cl)
    {
        st.cl.emplace();
        Cl &C = *st.cl;
        C.wk = wk;
        C.nonce = lld((long long)std::floor(NOW() * 1000) % 1000000);
        C.s = ClStat();
        C.s.at = NOW();
    }
    return *st.cl;
}
void clCount(Obj o, bool quest, Counts &t, Counts &q)
{
    t.clear();
    q.clear();
    if (!VAL(o))
        return;
    if (!E().invReadable(o))
    {
        ++S().invGuard;
        return;
    }
    bool useQ = quest && qtOk();
    Counts raw;
    if (E().natItems(o, inv_where_id(InvWhere::Pawn), false, raw))
    {
        for (auto &kv : raw)
        {
            if (kv.second <= 0)
                continue;
            if (useQ && qs(kv.first))
                q[kv.first] = kv.second;
            else if (syncableSid(kv.first))
                t[kv.first] = kv.second;
            else if (useQ && qsh(kv.first))
                q[kv.first] = kv.second;
        }
        return;
    }
    for (auto &s : sids())
    {
        long long n = 0;
        if (E().count(o, s, n) && n > 0)
        {
            if (useQ && qs(s))
                q[s] = n;
            else
                t[s] = n;
        }
    }
    if (useQ)
        for (auto &s : S().qList)
        {
            if (t.count(s) || q.count(s))
                continue;
            long long n = 0;
            if (E().count(o, s, n) && n > 0)
                q[s] = n;
        }
}
const std::unordered_map<uint64_t, Obj> &clMap(Cl &C, double now)
{
    if (C.mapOk && C.mapAt == now)
        return C.map;
    C.map.clear();
    for (Obj o : E().all("Pawn"))
        if (VAL(o))
            C.map[E().addr(o)] = o;
    C.mapOk = true;
    C.mapAt = now;
    return C.map;
}
Obj clGet(Cl &C, double now, uint64_t ad, const std::string &nm)
{
    const auto &m = clMap(C, now);
    auto f = m.find(ad);
    if (f == m.end() || !VAL(f->second))
        return 0;
    return E().name(f->second) == nm ? f->second : 0;
}
void clInert(Obj o)
{
    E().setHidden(o, true);
    E().setCollision(o, false);
    E().setInteraction(o, false);
}
bool clOwn(Obj o)
{
    State &st = S();
    if (!st.cl || st.cl->own.empty())
        return false;
    if (!VAL(o))
        return false;
    auto f = st.cl->own.find(E().addr(o));
    return f != st.cl->own.end() && f->second == E().name(o);
}
bool clIs(Obj pw)
{
    if (F("cloot", 0) != 1 || !S().cl)
        return false;
    Obj a = interacted(pw);
    if (!a)
        return false;
    if (clOwn(a))
        return true;
    uint64_t ad = E().addr(a);
    for (auto &kv : S().cl->B)
        if (kv.second.nat && kv.second.ad == ad)
            return true;
    return false;
}
bool clMeshHide(const std::string &hid)
{
    if (F("clvis", 0) != 0)
        return false;
    if (!has(hid, "BP_AI_Human_"))
        return true;
    if (HOST())
        return true;
    if (E().natOn() && E().natDead(hid))
        return true;
    return F("clmir", 1) != 1;
}
void clClose(Obj lp, Cl &C, const std::string &hid, const char *why)
{
    if (!E().closeLoot(lp))
        E().closeLoot(E().controller());
    NOLA_CEN_EV("lootclose", why, hid);
    C.s.deny += 1;
    double now = NOW();
    if (now - C.denyLog > 2)
    {
        C.denyLog = now;
        LOGW("loot.cl_close why=" + lf_q(why) + " hid=" + hid);
    }
}
std::optional<uint64_t> clOpenAddr(Obj lp)
{
    if (invWidgetState() != 2)
        return std::nullopt;
    Obj a = interacted(lp);
    if (!a)
        return std::nullopt;
    return E().addr(a);
}
void clZFree(Cl &C, std::map<std::string, ClZ>::iterator it, double now)
{
    Obj o = clGet(C, now, it->second.ad, it->second.nm);
    if (o)
    {
        clInert(o);
        if (it->second.uid)
            E().destroyModel(*it->second.uid);
    }
    C.Z.erase(it);
}
void clZTick(Cl &C, double now)
{
    if (C.Z.empty())
        return;
    for (auto it = C.Z.begin(); it != C.Z.end();)
    {
        Obj o = clGet(C, now, it->second.ad, it->second.nm);
        if (!o)
        {
            it = C.Z.erase(it);
            continue;
        }
        bool vis = false;
        if (E().meshVisible(o, vis) && !vis)
            E().setMeshVisible(o, true);
        E().setInteraction(o, false);
        ++it;
    }
    long long cap = std::max(1LL, (long long)F("clkeepmax", 12));
    while ((long long)C.Z.size() > cap)
    {
        auto old = C.Z.begin();
        for (auto it = C.Z.begin(); it != C.Z.end(); ++it)
            if (it->second.at < old->second.at)
                old = it;
        clZFree(C, old, now);
    }
}
bool clXOn()
{
    return F("clmark", 1) == 1 && !S().markLatch.off;
}
// A corpse whose loot just changed has a stale compass marker until the game re-evaluates it.
void clXEval(const std::string &hid, Obj o)
{
    if (!o || !clXOn())
        return;
    switch (E().lootMark(o))
    {
    case Env::MarkResult::Called:
        S().markLatch.ok();
        if (FON("cllog"))
            LOG("loot.cl_mark ok=1 hid=" + hid);
        break;
    case Env::MarkResult::Skipped:
        S().markLatch.ok();
        break;
    case Env::MarkResult::Fault:
        if (S().markLatch.fault())
            LOGW("loot.cl_mark ok=0 why=disabled faults=" + std::to_string(s2m_items::cl::MarkLatch::kLimit) +
                 " hid=" + hid);
        break;
    }
}
// Empties a local native corpse the host reports as empty and refreshes its marker. Quest items stay: the
// host list is the authority for what the client may loot, not for what the client's own world rolled.
bool clXEmpty(Cl &C, const std::string &hid, Obj o)
{
    if (!o || !clXOn() || (C.open && *C.open == hid) || !E().invReadable(o))
        return false;
    Counts t, q;
    clCount(o, true, t, q);
    for (auto &kv : t)
    {
        long long r = 0;
        if (E().removeItem(o, kv.first, kv.second, r))
            C.s.rmv += r;
    }
    clXEval(hid, o);
    return true;
}
bool clKeep(Cl &C, const std::string &hid, ClB &B, Obj o, double now)
{
    if (HOST() || !B.uid || !o || F("clkeep", 1) != 1)
        return false;
    auto z = C.Z.find(hid);
    if (z != C.Z.end())
        clZFree(C, z, now);
    ClZ Z;
    Z.ad = B.ad;
    Z.nm = B.nm;
    Z.uid = B.uid;
    Z.at = now;
    C.Z[hid] = Z;
    E().setHidden(o, false);
    E().setCollision(o, false);
    E().setInteraction(o, false);
    E().setMeshVisible(o, true);
    return true;
}
void clDrop(Cl &C, const std::string &hid, double now, const char *why)
{
    auto f = C.B.find(hid);
    if (f == C.B.end())
        return;
    ClB &B = f->second;
    Obj o = clGet(C, now, B.ad, B.nm);
    if (B.nat)
    {
        if (o)
            E().setInteraction(o, false);
        E().natClOwn(B.ad, false);
        C.B.erase(f);
        C.s.drop += 1;
        if (FON("cllog"))
            LOG("loot.cl_drop why=" + lf_q(why) + " mode=native hid=" + hid);
        return;
    }
    if (o && std::string(why) == "empty" && clKeep(C, hid, B, o, now))
    {
        clXEmpty(C, hid, o);
        C.B.erase(f);
        C.s.drop += 1;
        if (FON("cllog"))
            LOG("loot.cl_drop why=empty mode=keep_inert hid=" + hid);
        return;
    }
    if (o)
    {
        clInert(o);
        if (B.uid)
            E().destroyModel(*B.uid);
    }
    C.B.erase(f);
    C.s.drop += 1;
    if (FON("cllog"))
        LOG("loot.cl_drop why=" + lf_q(why) + " mode=proxy hid=" + hid);
}
std::string addrKey(uint64_t ad, const std::string &nm, const char *sep)
{
    return fmt("%llu", (unsigned long long)ad) + sep + nm;
}
bool clNatOn()
{
    return F("clnat", 1) == 1;
}
bool clGcOn()
{
    return F("clhostgc", 1) == 1;
}
Obj clAt(Cl &C, double now, uint64_t ad)
{
    if (!ad)
        return 0;
    const auto &m = clMap(C, now);
    auto f = m.find(ad);
    return f == m.end() || !VAL(f->second) ? 0 : f->second;
}
void clMark(Cl &C, const std::string &hid, Obj o, double now)
{
    if (!clGcOn() || !o)
        return;
    uint64_t ad = E().addr(o);
    auto f = C.M.find(hid);
    if (f != C.M.end() && f->second.ad == ad)
        return;
    ClM m;
    m.ad = ad;
    m.nm = E().name(o);
    m.at = now;
    C.M[hid] = m;
    long long cap = std::max(1LL, (long long)F("clgcmax", 32));
    while ((long long)C.M.size() > cap)
    {
        auto old = C.M.begin();
        for (auto it = C.M.begin(); it != C.M.end(); ++it)
            if (it->second.at < old->second.at)
                old = it;
        C.M.erase(old);
    }
}
Obj clNative(Cl &C, const std::string &hid, double now, bool &wait)
{
    wait = false;
    bool restoring = false;
    if (E().natOn())
    {
        int st = 0;
        Obj o = clAt(C, now, E().natBody(hid, st));
        if (o && st == 3 && !aliveOr(o, true))
            return o;
        if (o)
            wait = true;
        // A remade corpse's replacement is on its way: wait for it (bounded)
        // instead of standing up a proxy corpse in its place.
        if (st == s2nat::kBodyRestoring)
            restoring = wait = true;
    }
    if (C.tw)
    {
        auto f = C.tw->find(hid);
        if (f != C.tw->end())
        {
            Obj o = clAt(C, now, f->second);
            if (o && !aliveOr(o, true))
                return o;
        }
    }
    if (FON("clcopy") && !C.cp.count(hid))
        wait = true;
    auto R = C.R.find(hid);
    const double cap = F("clnatwait", 5) + (restoring ? s2nat::kBodyRestoringExtraWaitS : 0.0);
    if (R == C.R.end() || now - R->second.first > cap)
        wait = false;
    return 0;
}
std::pair<long long, long long> clNatApply(Obj o, ClB &B, const std::string &str, bool all, bool &bad)
{
    Counts t, q;
    clCount(o, true, t, q);
    Counts have = clAdd(t, q), want = clDec(str);
    std::set<std::string> am;
    if (!all)
    {
        const auto &eq = eqTab();
        for (auto &kv : want)
        {
            auto e = eq.find(kv.first);
            if (e != eq.end() && e->second.ammo && e->second.max.value_or(0) > 0 && g0(have, kv.first) < kv.second)
                am.insert(*e->second.ammo);
        }
    }
    long long rm = 0, add = 0;
    for (auto &kv : have)
    {
        long long w = g0(want, kv.first);
        if (kv.second <= w)
            continue;
        long long r = 0;
        if (E().removeItem(o, kv.first, kv.second - w, r))
            rm += r;
        else
            bad = true;
    }
    if (bad)
        return {rm, add};
    for (auto &kv : want)
    {
        long long h = g0(have, kv.first);
        if (kv.second > h && !am.count(kv.first))
        {
            E().createItem(kv.first, *B.uid, kv.second - h);
            add += kv.second - h;
        }
    }
    return {rm, add};
}
bool clAdopt(Cl &C, const std::string &hid, const ClW &W, Obj o, double now)
{
    auto u = E().guid(o);
    if (!u)
        return false;
    ClB B;
    B.ad = E().addr(o);
    B.nm = E().name(o);
    B.uid = u;
    B.nat = true;
    B.st = "n1";
    B.wstr = W.str;
    B.ver = W.ver;
    B.at = now;
    E().setInteraction(o, false);
    E().natClOwn(B.ad, true);
    bool bad = false;
    auto r = clNatApply(o, B, W.str, false, bad);
    if (bad)
    {
        E().natClOwn(B.ad, false);
        C.natNo.insert(hid);
        LOGW("loot.cl_nat_bind ok=0 why=native_remove_unavail hid=" + hid + " actor=" + B.nm);
        return false;
    }
    C.B[hid] = B;
    C.tries.erase(hid);
    clMark(C, hid, o, now);
    C.s.nat += 1;
    C.s.rmv += r.first;
    if (FON("cllog"))
        LOG(fmt("loot.cl_nat_bind ok=1 hid=%s uid=%s actor=%s rm=%lld add=%lld list=%s", hid.c_str(),
                uidStr(B.uid).c_str(), B.nm.c_str(), r.first, r.second, lf_q(W.str).c_str()));
    if (r.first + r.second > 0)
        clXEval(hid, o);
    return true;
}
// When a corpse remake gap forced loot.cl onto a mode=proxy human stand-in, the
// entry stayed on that proxy forever even after the replacement native corpse appeared, so
// the real corpse was never lootable on the client. Poll for the native corpse and rebind.
bool clRebindNative(Cl &C, const std::string &hid, const ClW &W, double now)
{
    auto bf = C.B.find(hid);
    if (bf == C.B.end())
        return false;
    ClB &B = bf->second;
    if (B.nat || B.st != "live")
        return false;
    if (now - B.natAt < F("clnatpoll", 2.0))
        return false;
    B.natAt = now;
    // Never tear down the proxy corpse while the local player currently has its loot UI open.
    Obj lp = E().pawn();
    if (auto openAd = lp ? clOpenAddr(lp) : std::nullopt; openAd && *openAd == B.ad)
        return false;
    bool wait = false;
    Obj o = clNative(C, hid, now, wait);
    if (!o)
        return false;
    const uint64_t pAd = B.ad;
    const std::string pNm = B.nm;
    const std::optional<long long> pUid = B.uid;
    if (!clAdopt(C, hid, W, o, now))
        return false;
    // Only release the proxy after the native bind succeeded: a failed bind keeps it.
    Obj po = clGet(C, now, pAd, pNm);
    if (po)
        clInert(po);
    if (pUid)
        E().destroyModel(*pUid);
    if (FON("cllog"))
        LOG(fmt("loot.cl_nat_rebind hid=%s proxy=%s actor=%s", hid.c_str(), po ? pNm.c_str() : "gone",
                C.B[hid].nm.c_str()));
    return true;
}
// True while the corpse at `ad` is open in the loot UI or has takes in flight:
// replacing it would break the panel or duplicate/drop items.
bool lootCorpseBusy(uint64_t ad)
{
    State &st = S();
    if (!st.cl || !ad)
        return false;
    Cl &C = *st.cl;
    Obj lp = E().pawn();
    if (lp)
        if (auto openAd = clOpenAddr(lp); openAd && *openAd == ad)
            return true;
    for (auto &kv : C.B)
    {
        if (kv.second.ad != ad)
            continue;
        const std::string &hid = kv.first;
        if (C.open && *C.open == hid)
            return true;
        if (C.cnt && C.cnt->hid == hid)
            return true;
        for (const ClTk &t : C.T)
            if (t.hid == hid)
                return true;
    }
    return false;
}
// The NAT layer is replacing the corpse at `ad`: drop its loot binding so the
// replacement is adopted through the normal native bind (which re-applies the
// host's inventory) once it exists.
void lootCorpseRemade(uint64_t ad)
{
    State &st = S();
    if (!st.cl || !ad)
        return;
    Cl &C = *st.cl;
    for (auto it = C.B.begin(); it != C.B.end();)
    {
        if (!it->second.nat || it->second.ad != ad)
        {
            ++it;
            continue;
        }
        const std::string hid = it->first;
        if (Obj o = clGet(C, NOW(), it->second.ad, it->second.nm))
            E().setInteraction(o, false);
        C.tries.erase(hid);
        it = C.B.erase(it);
        C.s.drop += 1;
        if (FON("cllog"))
            LOG("loot.cl_nat_unbind why=corpse_remake hid=" + hid);
    }
    // The replacement is a new actor: an emptied native twin at the old address is emptied again.
    for (auto it = C.xe.begin(); it != C.xe.end();)
    {
        if (it->second.ad != ad)
        {
            ++it;
            continue;
        }
        C.xeSince[it->first] = -1e9;
        it = C.xe.erase(it);
    }
    E().natClOwn(ad, false);
}
void clNatStep(Cl &C, const std::string &hid, ClB &B, double now)
{
    Obj o = clGet(C, now, B.ad, B.nm);
    if (!o)
    {
        E().natClOwn(B.ad, false);
        C.B.erase(hid);
        return;
    }
    E().setInteraction(o, false);
    if (now - B.at < 0.5)
        return;
    if (B.st == "n1")
    {
        bool bad = false;
        auto r = clNatApply(o, B, B.wstr, true, bad);
        C.s.rmv += r.first;
        B.st = "n2";
        B.at = now;
        if (r.first + r.second > 0)
            clXEval(hid, o);
        return;
    }
    Counts t, q;
    clCount(o, true, t, q);
    B.gv = clAdd(t, q);
    B.hasGv = true;
    B.hstr = clEnc(B.gv);
    B.st = "live";
    C.s.live += 1;
    // The proxy path arms the corpse's own dead-body interaction when it becomes lootable; the
    // native path only hid interaction while it staged the list and never turned it back on, so
    // the client could only loot by picking the body up and dropping it again. Arm it here for a
    // corpse that still holds loot; an emptied corpse keeps its stale prompt off. Armed once per
    // bind: the state is the game's own, nothing re-asserts it afterwards.
    if (!B.gv.empty())
    {
        E().setInteractionDeadBody(o, true);
        B.interArmed = true;
    }
    if (FON("cllog"))
        LOG(fmt("loot.cl_ready mode=native hid=%s actor=%s partial=%d list=%s want=%s", hid.c_str(), B.nm.c_str(),
                B.hstr != B.wstr ? 1 : 0, lf_q(B.hstr).c_str(), lf_q(B.wstr).c_str()));
}
void clGone(Cl &C, const std::string &hid, double now)
{
    if (C.xdone.count(hid))
        return;
    C.xdone[hid] = now;
    std::set<uint64_t> done;
    int n = 0;
    auto kill = [&](Obj o) {
        if (!o)
            return;
        uint64_t ad = E().addr(o);
        if (done.count(ad))
            return;
        done.insert(ad);
        clInert(o);
        E().natClOwn(ad, false);
        auto u = E().guid(o);
        if (u)
            E().destroyModel(*u);
        ++n;
    };
    auto bf = C.B.find(hid);
    if (bf != C.B.end())
    {
        Obj o = clGet(C, now, bf->second.ad, bf->second.nm);
        if (bf->second.nat)
        {
            kill(o);
            C.B.erase(bf);
        }
        else
        {
            if (o)
            {
                done.insert(E().addr(o));
                ++n;
            }
            clDrop(C, hid, now, "host_removed");
        }
    }
    auto z = C.Z.find(hid);
    if (z != C.Z.end())
    {
        Obj o = clGet(C, now, z->second.ad, z->second.nm);
        if (o && !done.count(E().addr(o)))
        {
            done.insert(E().addr(o));
            ++n;
        }
        clZFree(C, z, now);
    }
    auto m = C.M.find(hid);
    if (m != C.M.end())
    {
        kill(clGet(C, now, m->second.ad, m->second.nm));
        C.M.erase(m);
    }
    if (E().natOn())
    {
        int st = 0;
        Obj o = clAt(C, now, E().natBody(hid, st));
        if (o && st == 3)
            kill(o);
    }
    if (C.tw)
    {
        auto f = C.tw->find(hid);
        if (f != C.tw->end())
        {
            Obj o = clAt(C, now, f->second);
            if (o && !aliveOr(o, true))
                kill(o);
            C.tw->erase(f);
        }
    }
    C.R.erase(hid);
    C.fail[hid] = now + 1e9;
    C.s.gone += 1;
    LOG(fmt("loot.cl_gone hid=%s removed=%d", hid.c_str(), n));
}
void clGcFeed(Cl &C, double now)
{
    if (HOST() || !clGcOn())
    {
        if (C.gcLast != "0")
        {
            if (!C.gcLast.empty())
                E().gcFeed(0, {});
            C.gcLast = "0";
        }
        return;
    }
    for (auto &kv : C.R)
    {
        if (kv.second.gone)
            continue;
        bool wait = false;
        Obj o = clNative(C, kv.first, now, wait);
        if (o)
            clMark(C, kv.first, o, now);
    }
    for (auto &kv : C.B)
        if (kv.second.st == "live")
        {
            Obj o = clGet(C, now, kv.second.ad, kv.second.nm);
            if (o)
                clMark(C, kv.first, o, now);
        }
    std::vector<uint64_t> keep;
    for (auto it = C.M.begin(); it != C.M.end();)
    {
        if (!clGet(C, now, it->second.ad, it->second.nm))
        {
            it = C.M.erase(it);
            continue;
        }
        keep.push_back(it->second.ad);
        ++it;
    }
    if (E().natOn())
        E().natGcKeep(keep);
    std::sort(keep.begin(), keep.end());
    std::string k = "2";
    for (uint64_t a : keep)
        k += fmt(",%llx", (unsigned long long)a);
    if (k == C.gcLast)
        return;
    C.gcLast = k;
    E().gcFeed(2, keep);
}
void clSpawn(Cl &C, const std::string &hid, ClW W, double now)
{
    V3 nc;
    if (E().natOn() && E().natCorpse(hid, nc))
    {
        W.x = nc.x;
        W.y = nc.y;
        W.z = nc.z;
    }
    auto zk = C.Z.find(hid);
    if (zk != C.Z.end())
        clZFree(C, zk, now);
    std::set<std::string> before;
    for (Obj o : E().all("BP_AI_Human_C"))
        if (VAL(o))
            before.insert(addrKey(E().addr(o), E().name(o), "|"));
    C.gap = now + 1.5;
    C.s.spawn += 1;
    std::string clsid = E().fstr("clsid", "Nola_LootBody");
    std::string err;
    bool spawned = E().spawnObj(clsid, W.x, W.y, W.z + 50, err);
    if (!spawned && clsid == "Nola_LootBody" && E().spawnObj("Nola_RemoteTarget", W.x, W.y, W.z + 50, err))
    {
        // schema-1 pak: the dedicated Nola_LootBody ObjPrototype does not exist yet.
        LOGW("loot.cl_spawn act=fallback from=Nola_LootBody to=Nola_RemoteTarget hid=" + hid);
        clsid = "Nola_RemoteTarget";
        spawned = true;
    }
    if (!spawned)
    {
        C.fail[hid] = now + 10;
        C.s.fail += 1;
        LOGE("loot.cl_spawn ok=0 sid=" + lf_q(clsid) + " hid=" + hid + " err=" + lf_q(err));
        return;
    }
    ClPend p;
    p.hid = hid;
    p.st = "ask";
    p.at = now;
    p.x = W.x;
    p.y = W.y;
    p.z = W.z;
    p.str = W.str;
    p.ver = W.ver;
    p.before = before;
    C.pend = p;
}
void clFillLog(Cl &C, const std::string &hid, ClB &B, ClPend &P)
{
    Counts want = clDec(P.str), over;
    for (auto &kv : B.gv)
        if (kv.second > g0(want, kv.first))
            over[kv.first] = kv.second - g0(want, kv.first);
    if (B.held.empty() && over.empty())
        return;
    C.s.hold += 1;
    if (FON("cllog"))
        LOG(fmt("loot.cl_held hid=%s held=%s over=%s", hid.c_str(), lf_q(clEnc(B.held)).c_str(),
                lf_q(clEnc(over)).c_str()));
}
void clFill1(Cl &C, ClPend &P, ClB &B, double now)
{
    (void)C;
    Counts want = clDec(P.str);
    Counts held = clHoldI(want);
    const auto &eq = eqTab();
    std::set<std::string> am;
    for (auto &kv : want)
    {
        auto e = eq.find(kv.first);
        if (e != eq.end() && e->second.ammo && e->second.max.value_or(0) > 0 && kv.second > g0(held, kv.first))
            am.insert(*e->second.ammo);
    }
    for (auto &kv : want)
    {
        long long k = kv.second - g0(held, kv.first);
        if (k > 0 && !am.count(kv.first))
            E().createItem(kv.first, *B.uid, k);
    }
    P.want = want;
    P.am = am;
    B.held = held;
    P.st = am.empty() ? "fill" : "fill1";
    P.at = now;
}
void clFill2(Cl &C, ClPend &P, ClB &B, Obj o, double now)
{
    (void)C;
    if (now - P.at < 0.5)
        return;
    Counts t, q;
    clCount(o, HOST() || b164on(), t, q);
    Counts have = clAdd(t, q);
    for (auto &sid : P.am)
    {
        long long d = g0(P.want, sid) - g0(have, sid);
        if (d > 0)
            E().createItem(sid, *B.uid, d);
    }
    P.st = "fill";
    P.at = now;
}
void clStep(Cl &C, Obj lp, double now)
{
    (void)lp;
    ClPend &P = *C.pend;
    std::string hid = P.hid;
    if (P.st == "ask")
    {
        if (now - P.at > 6)
        {
            ClPend Pc = P;
            C.pend.reset();
            int nt = ++C.tries[hid];
            C.fail[hid] = nt >= 3 ? now + 1e9 : now + 10;
            C.s.fail += 1;
            LOGW(fmt("loot.cl_spawn_timeout ok=0 hid=%s wait_s=6 tries=%d giveup=%d clsid=%s", hid.c_str(), nt,
                     nt >= 3 ? 1 : 0, lf_q(E().fstr("clsid", "Nola_LootBody")).c_str()));
            if (F("cllate", 1) == 1)
            {
                if (!C.late)
                    C.late.emplace();
                C.late->push_back(ClLate{hid, Pc.before, Pc.x, Pc.y, now + 60});
                if (C.late->size() > 4)
                    C.late->erase(C.late->begin());
            }
            return;
        }
        if (now < P.nx)
            return;
        P.nx = now + 0.5;
        Obj best = 0;
        std::optional<double> bd;
        Obj tp = E().targetPawn(), pp = E().puppetPawn();
        for (Obj o : E().all("BP_AI_Human_C"))
        {
            if (!VAL(o) || o == tp || o == pp)
                continue;
            if (P.before.count(addrKey(E().addr(o), E().name(o), "|")))
                continue;
            double mh = 0;
            if (!E().maxHp(o, mh) || mh < kProxyHpMin || mh > kProxyHpMax)
                continue;
            V3 q;
            if (!E().loc(o, q))
                continue;
            double d = sq(q.x - P.x) + sq(q.y - P.y);
            if (d < sq(800) && (!bd || d < *bd))
            {
                best = o;
                bd = d;
            }
        }
        if (!best)
            return;
        ClB B;
        B.ad = E().addr(best);
        B.nm = E().name(best);
        B.st = "kill";
        B.wstr = P.str;
        B.ver = P.ver;
        B.uid = E().guid(best);
        C.own[B.ad] = B.nm;
        E().setHidden(best, true);
        E().setCollision(best, false);
        E().setInteraction(best, false);
        B.mh = clMeshHide(hid) || (b164on() && C.tw && C.tw->count(hid));
        if (B.mh)
            E().setMeshVisible(best, false);
        E().setLoc(best, V3{P.x, P.y, P.z});
        bool noUid = !B.uid;
        C.B[hid] = B;
        C.tries.erase(hid);
        if (noUid)
        {
            clDrop(C, hid, now, "no_uid");
            C.pend.reset();
            C.fail[hid] = now + 30;
            C.s.fail += 1;
            return;
        }
        E().killUid(*C.B[hid].uid);
        P.st = "kill";
        P.at = now;
        P.kills = 1;
        return;
    }
    auto bf = C.B.find(hid);
    Obj o = bf != C.B.end() ? clGet(C, now, bf->second.ad, bf->second.nm) : 0;
    if (!o)
    {
        C.pend.reset();
        if (bf != C.B.end())
        {
            if (!bf->second.nat && bf->second.uid)
                E().destroyModel(*bf->second.uid);
            C.own.erase(bf->second.ad);
            C.B.erase(bf);
        }
        C.fail[hid] = now + 10;
        C.s.fail += 1;
        LOGW("loot.cl_vanished ok=0 hid=" + hid);
        return;
    }
    ClB &B = bf->second;
    if (P.st == "kill")
    {
        bool alive = aliveOr(o, true);
        if (!alive)
        {
            E().setHidden(o, false);
            E().setCollision(o, true);
            if (FI("clammo", 0) >= 1)
            {
                clFill1(C, P, B, now);
                return;
            }
            for (auto &kv : clDec(P.str))
                E().createItem(kv.first, *B.uid, kv.second);
            P.st = "fill";
            P.at = now;
        }
        else if (now - P.at > 5)
        {
            clDrop(C, hid, now, "kill_timeout");
            C.pend.reset();
            C.fail[hid] = now + 30;
            C.s.fail += 1;
        }
        else if (now - P.at > 1.5 && P.kills == 1)
        {
            P.kills = 2;
            E().setUnkillable(*B.uid, false);
            E().killUid(*B.uid);
        }
    }
    else if (P.st == "fill1")
        clFill2(C, P, B, o, now);
    else if (P.st == "fill")
    {
        if (now - P.at < 0.5)
            return;
        Counts t, q;
        clCount(o, HOST() || b164on(), t, q);
        ClPend Pc = P;
        B.hstr = clEnc(clAdd(t, q));
        B.wstr = Pc.str;
        B.st = "live";
        C.pend.reset();
        B.gv = clAdd(t, q);
        B.hasGv = true;
        if (FI("clammo", 0) >= 1)
            clFillLog(C, hid, B, Pc);
        C.s.live += 1;
        if (!HOST() && b164on() && E().natOn() && has(hid, "BP_AI_Human_"))
        {
            uint64_t tw = 0;
            if (C.tw)
            {
                auto f = C.tw->find(hid);
                if (f != C.tw->end())
                    tw = f->second;
            }
            if (E().clSwap(hid, B.ad, tw))
            {
                B.sw = true;
                B.mh = false;
            }
        }
        if (FON("cllog"))
            LOG(fmt("loot.cl_ready mode=proxy hid=%s uid=%s actor=%s partial=%d list=%s want=%s", hid.c_str(),
                    uidStr(B.uid).c_str(), B.nm.c_str(), B.hstr != Pc.str ? 1 : 0, lf_q(B.hstr).c_str(),
                    lf_q(Pc.str).c_str()));
    }
}
void clRecount(Cl &C, const std::string &hid, double now, const char *why)
{
    auto f = C.K.find(hid);
    if (f == C.K.end())
        return;
    ClE &E_ = f->second;
    Obj o = clGet(C, now, E_.ad, hid);
    if (!o)
        return;
    E_.rc = now;
    C.s.rc += 1;
    // An unreadable inventory counts as empty; keep the last list instead of publishing that.
    if (!E().invReadable(o))
        return;
    Counts t, q;
    clCount(o, true, t, q);
    std::string s = clEnc(t);
    if (s != E_.str || clEnc(q) != clEnc(E_.q))
    {
        E_.canon = t;
        E_.q = q;
        E_.str = s;
        E_.ver += 1;
        E_.emptyRead = true;
        if (FON("cllog"))
            LOG(fmt("loot.cl_recount why=%s hid=%s ver=%lld list=%s", lf_q(why).c_str(), hid.c_str(), E_.ver,
                    lf_q(s).c_str()));
    }
    else if (s == "-" && !E_.emptyRead)
    {
        // The first count of an empty corpse may have been an unreadable one; a read that agrees confirms it.
        E_.ver += 1;
        E_.emptyRead = true;
        if (FON("cllog"))
            LOG(fmt("loot.cl_recount why=%s hid=%s ver=%lld list=%s confirmed=1", lf_q(why).c_str(), hid.c_str(),
                    E_.ver, lf_q(s).c_str()));
    }
}
bool clTakeNat(Cl &C, const std::string &hid, ClE &E_, const std::string &list)
{
    double now = NOW();
    Obj o = clGet(C, now, E_.ad, hid);
    if (!o)
        return false;
    Counts t, q;
    clCount(o, true, t, q);
    Counts have = clAdd(t, q), want = clDec(list);
    long long rm = 0, add = 0;
    bool bad = false;
    for (auto &kv : have)
    {
        long long w = g0(want, kv.first);
        if (kv.second <= w)
            continue;
        long long r = 0;
        if (E().removeItem(o, kv.first, kv.second - w, r))
            rm += r;
        else
            bad = true;
    }
    if (bad)
    {
        LOGW("loot.cl_take_nat ok=0 why=native_remove_unavail hid=" + hid);
        return false;
    }
    auto u = E().guid(o);
    for (auto &kv : want)
    {
        long long h = g0(have, kv.first);
        if (kv.second > h && u)
        {
            E().createItem(kv.first, *u, kv.second - h);
            add += kv.second - h;
        }
    }
    clCount(o, true, t, q);
    E_.canon = t;
    E_.q = q;
    E_.str = clEnc(t);
    E_.ver += 1;
    E_.rc = now;
    C.s.tin += 1;
    C.s.hrm += rm;
    if (FON("cllog"))
        LOG(fmt("loot.cl_take_nat ok=1 hid=%s rm=%lld add=%lld ver=%lld list=%s", hid.c_str(), rm, add, E_.ver,
                lf_q(clEnc(clAdd(t, q))).c_str()));
    if (rm + add > 0)
        clXEval(hid, o);
    return true;
}
void clAckAdd(ClE &E_, const std::string &id)
{
    E_.acks.push_back(id);
    if (E_.acks.size() > 4)
        E_.acks.erase(E_.acks.begin());
}
void clTake(Cl &C, const std::string &hid, long long ver, const std::string &list, const std::string &id)
{
    auto f = C.K.find(hid);
    if (f == C.K.end() || ver != f->second.ver)
    {
        C.s.trej += 1;
        LOGW(fmt("loot.cl_take ok=0 why=%s hid=%s ver=%lld host_ver=%s", f == C.K.end() ? "no_body" : "ver_mismatch",
                 hid.c_str(), ver, f != C.K.end() ? lld(f->second.ver).c_str() : "none"));
        return;
    }
    ClE &E_ = f->second;
    if (clNatOn() && !E_.sw && clTakeNat(C, hid, E_, list))
    {
        clAckAdd(E_, id);
        return;
    }
    E_.canon = clDec(list);
    E_.str = clEnc(E_.canon);
    E_.ver += 1;
    clAckAdd(E_, id);
    if (b164on())
    {
        E_.q.clear();
        for (auto it = E_.canon.begin(); it != E_.canon.end();)
        {
            if (qs(it->first))
            {
                E_.q[it->first] = it->second;
                it = E_.canon.erase(it);
            }
            else
                ++it;
        }
        E_.str = clEnc(E_.canon);
    }
    C.s.tin += 1;
    if (!E_.sw)
    {
        E_.sw = true;
        LOG("loot.cl_swap hid=" + hid + " act=proxy_fallback");
    }
    if (FON("cllog"))
        LOG(fmt("loot.cl_take ok=1 hid=%s ver=%lld list=%s", hid.c_str(), E_.ver, lf_q(E_.str).c_str()));
}
void clClosed(Cl &C, double now, const std::string &hid, const std::string &kind)
{
    if (kind == "c")
    {
        clRecount(C, hid, now, "window_closed");
        return;
    }
    auto bf = C.B.find(hid);
    if (bf == C.B.end())
        return;
    ClB &B = bf->second;
    Obj o = clGet(C, now, B.ad, B.nm);
    if (!o)
        return;
    bool host = HOST();
    Counts t, q;
    clCount(o, host || b164on(), t, q);
    std::string s = clEnc(clAdd(t, q));
    if (s == B.hstr)
        return;
    B.hstr = s;
    if (host)
    {
        auto ef = C.K.find(hid);
        if (ef != C.K.end() && FI("clammo", 0) >= 1 && B.hasGv)
        {
            std::set<std::string> Q;
            for (auto &kv : ef->second.q)
                Q.insert(kv.first);
            auto r = clRest(B.gv, clAdd(ef->second.canon, ef->second.q), t, q, &Q);
            t = r.first;
            q = r.second;
            s = clEnc(clAdd(t, q));
        }
        if (ef != C.K.end())
        {
            ClE &E_ = ef->second;
            E_.canon = t;
            E_.q = q;
            E_.str = clEnc(t);
            E_.ver += 1;
            B.wstr = s;
            B.ver = E_.ver;
        }
        if (FON("cllog"))
            LOG(fmt("loot.cl_host_take hid=%s ver=%s list=%s", hid.c_str(),
                    ef != C.K.end() ? lld(ef->second.ver).c_str() : "?", lf_q(s).c_str()));
    }
    else
    {
        if (FI("clammo", 0) >= 1 && B.hasGv)
        {
            auto r = clRest(B.gv, clDec(B.wstr), t, q, nullptr);
            s = clEnc(clAdd(r.first, r.second));
            B.wstr = s;
        }
        C.seq += 1;
        ClTk tk{C.nonce + "." + lld(C.seq), hid, s, B.ver, now};
        C.T.push_back(tk);
        B.ver += 1;
        C.s.take += 1;
        if (FON("cllog"))
            LOG(fmt("loot.cl_client_take hid=%s id=%s ver=%lld list=%s", hid.c_str(), tk.id.c_str(), tk.ver,
                    lf_q(s).c_str()));
    }
}
bool clByClient(const Cl &C, const std::string &hid)
{
    if (!MC())
        return C.co && *C.co == hid;
    auto w = mcHolder(S().mc.co, hid);
    return w && *w != 0;
}
bool clAckIds(const std::string &s, std::vector<std::string> &ids)
{
    ids.clear();
    if (s == "-")
        return true;
    for (auto &id : splitAll(s, '+'))
    {
        if (id.empty())
            return false;
        for (char c : id)
            if (!(isD(c) || c == '.'))
                return false;
        ids.push_back(id);
    }
    return true;
}
bool clByOther(const std::string &hid)
{
    if (!MC())
        return false;
    auto &m = S().mc.clh;
    auto f = m.find(hid);
    return f != m.end() && f->second != E().myPid();
}
// The game can put its own state back on a copy (search on, or the hold and container prompts off) after it was
// armed. The corpse the player looks at is checked against the target state: a corpse already there is left alone,
// one that differs is moved back before the tap. Only the focused corpse, a few times a second.
void clFocusArm(Cl &C, Obj lp, double now)
{
    if (HOST() || !clNatOn())
        return;
    Obj a = interacted(lp);
    if (!a)
        return;
    const uint64_t ad = E().addr(a);
    for (auto &kv : C.B)
    {
        ClB &B = kv.second;
        if (!B.nat || B.ad != ad || B.st != "live" || B.gv.empty() || !B.interArmed)
            continue;
        if (now - B.refocusAt >= 0.25)
        {
            B.refocusAt = now;
            E().setInteractionDeadBody(a, true, true);
        }
        return;
    }
}
void clLight(Cl &C, Obj lp, double now)
{
    bool host = HOST();
    bool mc = MC();
    if (host && mc)
    {
        std::vector<std::pair<int, std::string>> claims;
        if (C.open)
            claims.push_back({0, *C.open});
        for (int v = 0; v < E().views(); ++v)
        {
            int pid = E().viewPid(v);
            std::string co;
            PARTV("CO", co, v);
            if (b164on() && E().natOn())
            {
                double rx, ry, rr;
                bool hasR = E().remoteV(v, rx, ry, rr);
                co = E().lkHold(fmt("rco%d", pid), co, hasR ? now - rr : 1e9, F("cllease", 3), F("clholdmax", 120));
            }
            if (!co.empty())
                claims.push_back({pid, co});
        }
        const std::vector<McHold> prevCo = S().mc.co;
        mcArb(S().mc.co, claims, false, "corpse");
        if (!sameHolds(prevCo, S().mc.co))
            E().ioUrgent("item_claim");
        C.co.reset();
    }
    else if (host)
    {
        std::string co;
        if (PART("CO", co))
            C.co = co;
        else
            C.co.reset();
        if (b164on() && E().natOn())
        {
            double rx, ry, rr;
            bool hasR = E().remote(rx, ry, rr);
            std::string h =
                E().lkHold("rco", C.co.value_or(""), hasR ? now - rr : 1e9, F("cllease", 3), F("clholdmax", 120));
            if (!h.empty())
                C.co = h;
            else
                C.co.reset();
        }
    }
    if (host)
    {
        std::vector<std::string> raws;
        std::string raw;
        if (mc)
        {
            for (int v = 0; v < E().views(); ++v)
                if (PARTV("CLT", raw, v) && !raw.empty())
                    raws.push_back(raw);
        }
        else if (PART("CLT", raw) && !raw.empty())
            raws.push_back(raw);
        for (auto &rw : raws)
            for (auto &ent : splitNE(rw, ';'))
            {
                auto f = splitAll(ent, ',');
                if (f.size() != 4)
                    continue;
                bool okId = !f[0].empty();
                for (char c : f[0])
                    if (!(isD(c) || c == '.'))
                        okId = false;
                if (!okId || !allOf(f[1], isW) || !allOf(f[2], isD) || !clList(f[3]))
                    continue;
                if (C.done.count(f[0]))
                    continue;
                C.done[f[0]] = now;
                clTake(C, f[1], (long long)numOr(f[2], 0), f[3], f[0]);
            }
    }
    else
    {
        std::string raw;
        if (mc)
        {
            std::map<std::string, int> &clh = S().mc.clh;
            clh.clear();
            if (PART("CLH", raw))
                for (auto &h : mcHoldIn(raw))
                    clh[h.key] = h.pid;
        }
        bool present = PART("CL", raw);
        if (present && raw == "-")
            raw.clear();
        C.silent = !present;
        if (present && (!C.raw || raw != *C.raw))
        {
            C.raw = raw;
            std::set<std::string> seen;
            for (auto &ent : splitNE(raw, ';'))
            {
                auto f = splitAll(ent, ',');
                if (f.size() != 8 && f.size() != 9)
                    continue;
                double x, y, z;
                bool uidOk = !f[4].empty();
                {
                    size_t i = (f[4].size() && f[4][0] == '-') ? 1 : 0;
                    if (i >= f[4].size())
                        uidOk = false;
                    for (; i < f[4].size(); ++i)
                        if (!isD(f[4][i]))
                            uidOk = false;
                }
                if (!allOf(f[0], isW) || !fullNum(f[1], x) || !fullNum(f[2], y) || !fullNum(f[3], z) || !uidOk ||
                    !allOf(f[5], isD) || (f[6] != "0" && f[6] != "1") || !clList(f[7]))
                    continue;
                std::vector<std::string> acks;
                const bool hasAck = f.size() == 9;
                if (hasAck && !clAckIds(f[8], acks))
                    continue;
                bool fresh = !C.R.count(f[0]);
                ClR &R = C.R[f[0]];
                if (fresh)
                    R.first = now;
                R.x = x;
                R.y = y;
                R.z = z;
                R.uid = (long long)numOr(f[4], 0);
                R.ver = (long long)numOr(f[5], 0);
                R.o = f[6] == "1";
                R.str = f[7].empty() ? std::string("-") : f[7];
                R.hasAck = hasAck;
                R.ack = acks;
                R.gone.reset();
                seen.insert(f[0]);
            }
            for (auto &kv : C.R)
                if (!kv.second.gone && !seen.count(kv.first))
                    kv.second.gone = now;
        }
        std::string xr;
        if (clGcOn() && PART("CLX", xr) && !xr.empty())
            for (auto &h : splitNE(xr, ';'))
                if (allOf(h, isW))
                    clGone(C, h, now);
        for (auto it = C.xdone.begin(); it != C.xdone.end();)
            if (now - it->second > 120)
                it = C.xdone.erase(it);
            else
                ++it;
        double cg = F("clgone", 4);
        for (auto it = C.R.begin(); it != C.R.end();)
            if (it->second.gone && now - *it->second.gone > cg)
                it = C.R.erase(it);
            else
                ++it;
        std::vector<ClTk> keep;
        for (auto &tk : C.T)
        {
            auto R = C.R.find(tk.hid);
            if (R != C.R.end() && R->second.ver > tk.ver)
            {
                const std::vector<std::string> &ack = R->second.ack;
                if (R->second.hasAck && std::find(ack.begin(), ack.end(), tk.id) == ack.end())
                    LOGW("loot.cl_take_rejected ok=0 why=competing_take id=" + tk.id + " hid=" + tk.hid +
                         " ver=" + lld(R->second.ver));
            }
            else if (R == C.R.end() || now - tk.at > 20)
                LOGW("loot.cl_take_timeout ok=0 why=no_host_ack id=" + tk.id + " hid=" + tk.hid);
            else
                keep.push_back(tk);
        }
        C.T = keep;
        clPushDeadMarks(C);
    }
    auto ad = clOpenAddr(lp);
    std::optional<std::string> hid, kind;
    if (ad)
    {
        for (auto &kv : C.B)
            if (kv.second.ad == *ad && kv.second.st == "live")
            {
                hid = kv.first;
                kind = std::string("b");
            }
        if (!hid && host)
            for (auto &kv : C.K)
                if (kv.second.ad == *ad)
                {
                    hid = kv.first;
                    kind = std::string("c");
                }
    }
    const std::optional<std::string> prevOpen = C.open;
    if (C.open && (!hid || *C.open != *hid))
    {
        auto bf = C.B.find(*C.open);
        if (bf != C.B.end())
            bf->second.open = false;
        C.cnt = ClCnt{*C.open, C.openK.value_or(""), now + 0.3};
        C.open.reset();
        C.openK.reset();
    }
    if (hid && (!C.open || *C.open != *hid))
    {
        bool other = (host && clByClient(C, *hid));
        if (!host)
        {
            auto R = C.R.find(*hid);
            other = (R != C.R.end() && R->second.o) || clByOther(*hid);
        }
        if (other)
        {
            clClose(lp, C, *hid, "peer_open");
            notifyLootLocked(now);
        }
        else
        {
            C.open = hid;
            C.openK = kind;
            if (*kind == "b")
                C.B[*hid].open = true;
        }
    }
    else if (hid && !host && C.R.count(*hid) && (C.R[*hid].o || clByOther(*hid)))
    {
        clClose(lp, C, *hid, C.R[*hid].o ? "host_wins_open" : "other_peer_open");
        notifyLootLocked(now);
        auto bf = C.B.find(*hid);
        if (bf != C.B.end())
            bf->second.open = false;
        C.cnt = ClCnt{*hid, kind.value_or(""), now + 0.3};
        C.open.reset();
        C.openK.reset();
    }
    if (C.open != prevOpen)
        E().ioUrgent("item_claim");
    if (C.cnt && now >= C.cnt->at)
    {
        ClCnt c = *C.cnt;
        C.cnt.reset();
        clClosed(C, now, c.hid, c.kind);
    }
    if (C.pend)
        clStep(C, lp, now);
}
bool clNatEmpty(Cl &C, const std::string &hk, Obj o, const std::string &hid)
{
    Counts c;
    bool ok = E().natItems(o, inv_where_id(InvWhere::Pawn), false, c);
    if (ok && c.empty())
        return true;
    if (C.left.size() > 512)
        C.left.erase(C.left.begin());
    if (C.left.insert(hk).second)
        LOG(fmt("loot.cl_not_empty where=%s nat=%d hid=%s rem=%s", inv_where_name(InvWhere::Pawn), ok ? 1 : 0,
                hid.c_str(), ok ? lf_q(clEnc(c)).c_str() : "unreadable"));
    return false;
}
void clHostScan(Cl &C, Obj lp, double now)
{
    double rx = 0, ry = 0, rr = -1e9;
    bool hasR = E().remote(rx, ry, rr);
    bool rok = hasR && (now - rr) < 15;
    std::vector<std::pair<double, double>> rps;
    bool mc = MC();
    if (mc)
    {
        for (int v = 0; v < E().views(); ++v)
        {
            double vx, vy, vr;
            if (E().remoteV(v, vx, vy, vr) && now - vr < 15)
                rps.push_back({vx, vy});
        }
        rok = !rps.empty();
    }
    double send = F("clsend", 4000), send2 = sq(send);
    std::set<std::string> seen, dseen;
    int nNew = 0;
    bool gc = clGcOn();
    if (clNatOn() && b164on() && E().natOn())
        E().lkOff(0, 0, F("cllease", 3));
    for (Obj o : E().all("Pawn"))
    {
        if (!VAL(o) || o == lp)
            continue;
        bool alive = aliveOr(o, true);
        if (alive || E().isOwnBody(o))
            continue;
        std::string full = E().full(o);
        if (has(full, "Stalker2Character"))
            continue;
        V3 q;
        if (!E().loc(o, q))
        {
            dseen.insert(E().name(o));
            continue;
        }
        if (std::fabs(q.x) < 100 && std::fabs(q.y) < 100)
            continue;
        std::string hid = E().name(o);
        dseen.insert(hid);
        uint64_t ad = E().addr(o);
        auto f = C.K.find(hid);
        if (f != C.K.end() && f->second.ad != ad)
        {
            C.K.erase(f);
            f = C.K.end();
        }
        double d2 = rok ? sq(q.x - rx) + sq(q.y - ry) : 1e18;
        if (mc)
        {
            d2 = 1e18;
            for (auto &p : rps)
                d2 = std::min(d2, sq(q.x - p.first) + sq(q.y - p.second));
        }
        if (f == C.K.end())
        {
            if (d2 > send2 || nNew >= 2)
                continue;
            std::string lk = addrKey(ad, hid, ":");
            auto lb = C.lsb.find(lk);
            if (lb == C.lsb.end())
                lb = C.lsb
                         .emplace(
                             lk,
                             has(full, "BP_AI_Human_C") &&
                                 lsBody(fmt("BP_AI_Human_C@%.0f,%.0f,%.0f", q.x / 10, q.y / 10, q.z / 10)).has_value())
                         .first;
            if (lb->second)
                continue;
            ClE e;
            e.ad = ad;
            e.uid = E().npcUid(ad, hid).value_or(0);
            e.ver = 1;
            clCount(o, true, e.canon, e.q);
            e.str = clEnc(e.canon);
            e.rc = now;
            f = C.K.emplace(hid, e).first;
            nNew += 1;
            C.s.rc += 1;
            if (FON("cllog") && e.str != "-")
                LOG(fmt("loot.cl_list hid=%s uid=%lld list=%s", hid.c_str(), e.uid, lf_q(e.str).c_str()));
        }
        ClE &E_ = f->second;
        E_.x = q.x;
        E_.y = q.y;
        E_.z = q.z;
        E_.d2 = d2;
        E_.hasD2 = true;
        seen.insert(hid);
        if (gc)
            C.L[hid] = ad;
        std::string hk = addrKey(ad, hid, ":");
        bool nonEmpty = clEnc(clAdd(E_.canon, E_.q)) != "-";
        if (nonEmpty)
            C.had.insert(hk);
        bool emptied = !nonEmpty && F("clnoint", 1) == 1 && C.had.count(hk) > 0 && clNatEmpty(C, hk, o, hid);
        if (C.had.size() > 512)
            C.had.erase(C.had.begin());
        if (E_.sw || clByClient(C, hid))
        {
            E().setInteraction(o, false);
            E_.off = true;
            if (b164on() && E().natOn())
                E().lkOff(ad, 1, F("cllease", 3));
        }
        else if (emptied)
        {
            E().setInteraction(o, false);
            E_.off = true;
        }
        else if (E_.off)
        {
            E().setInteraction(o, true);
            E_.off = false;
        }
    }
    for (auto it = C.K.begin(); it != C.K.end();)
    {
        if (!seen.count(it->first) || (!it->second.sw && it->second.d2 > sq(2 * send)))
            it = C.K.erase(it);
        else
            ++it;
    }
    if (gc)
    {
        for (auto it = C.L.begin(); it != C.L.end();)
        {
            if (dseen.count(it->first))
            {
                ++it;
                continue;
            }
            Obj o = clGet(C, now, it->second, it->first);
            if (!o || !aliveOr(o, false))
            {
                C.X[it->first] = now;
                if (FON("cllog"))
                    LOG("loot.cl_host_gone act=emit_clx hid=" + it->first);
            }
            it = C.L.erase(it);
        }
        while (C.L.size() > 256)
            C.L.erase(C.L.begin());
        for (auto it = C.X.begin(); it != C.X.end();)
            if (now - it->second > 20)
                it = C.X.erase(it);
            else
                ++it;
    }
    std::optional<std::string> best;
    double bt = 0;
    double clrc = F("clrc", 5);
    for (auto &kv : C.K)
    {
        const ClE &e = kv.second;
        if (!e.sw && e.d2 <= send2 && (!C.open || *C.open != kv.first) && now - e.rc >= clrc && (!best || e.rc < bt))
        {
            best = kv.first;
            bt = e.rc;
        }
    }
    if (!clNatOn() && b164on() && E().natOn())
        E().lkOff(0, 0, F("cllease", 3));
    if (best)
        clRecount(C, *best, now, "periodic");
}
std::map<std::string, ClW> clWant(Cl &C)
{
    std::map<std::string, ClW> w;
    if (HOST())
    {
        for (auto &kv : C.K)
            if (kv.second.sw)
                w[kv.first] = ClW{kv.second.x,   kv.second.y,
                                  kv.second.z,   clEnc(clAdd(kv.second.canon, kv.second.q)),
                                  kv.second.ver, clByClient(C, kv.first)};
    }
    else
    {
        std::set<std::string> tk;
        for (auto &t : C.T)
            tk.insert(t.hid);
        for (auto &kv : C.R)
        {
            const ClR &R = kv.second;
            w[kv.first] = ClW{
                R.x,   R.y,   R.z,
                R.str, R.ver, R.o || C.silent || R.gone.has_value() || tk.count(kv.first) != 0 || clByOther(kv.first)};
        }
    }
    return w;
}
void clBodies(Cl &C, Obj lp, double now)
{
    auto w = clWant(C);
    V3 me;
    E().loc(lp, me);
    auto d2 = [&](const ClW &W) { return sq(W.x - me.x) + sq(W.y - me.y); };
    // A local corpse can come to rest metres away from the host's (ragdoll, held dead pose), and the
    // player loots the one on their own screen: measure the poll range from either position.
    auto pollNear = [&](const ClW &W, Obj o) {
        const double r2 = sq(F("clpollr", 600));
        if (d2(W) <= r2)
            return true;
        V3 q;
        return E().loc(o, q) && sq(q.x - me.x) + sq(q.y - me.y) <= r2;
    };
    std::vector<std::string> keys;
    for (auto &kv : C.B)
        keys.push_back(kv.first);
    for (auto &hid : keys)
    {
        auto bf = C.B.find(hid);
        if (bf != C.B.end() && bf->second.nat && bf->second.st != "live")
        {
            clNatStep(C, hid, bf->second, now);
            continue;
        }
        if (bf == C.B.end() || bf->second.st != "live")
            continue;
        ClB &B = bf->second;
        auto wf = w.find(hid);
        const ClW *W = wf == w.end() ? nullptr : &wf->second;
        const char *why = nullptr;
        if (!W)
            why = "off_list";
        else if (W->str == "-" || !clVis(W->str))
            why = "empty";
        else if (d2(*W) > sq(clRange() + 1500))
            why = "far";
        else if (W->str != B.wstr && W->str != B.hstr && !W->block)
            why = "list_changed";
        if (why && B.nat && (!C.open || *C.open != hid) &&
            (std::string(why) == "empty" || std::string(why) == "list_changed"))
        {
            Obj o = clGet(C, now, B.ad, B.nm);
            if (!o)
            {
                E().natClOwn(B.ad, false);
                C.B.erase(hid);
                continue;
            }
            E().setInteraction(o, false);
            if (std::string(why) == "empty")
            {
                if (W->str == "-" && B.hstr != "-")
                {
                    bool bad = false;
                    auto r = clNatApply(o, B, "-", true, bad);
                    C.s.rmv += r.first;
                    Counts t, q;
                    clCount(o, true, t, q);
                    B.hstr = clEnc(clAdd(t, q));
                    B.wstr = "-";
                    B.ver = std::max(B.ver, W->ver);
                    if (FON("cllog"))
                        LOG("loot.cl_nat_empty hid=" + hid);
                    if (r.first > 0)
                        clXEval(hid, o);
                }
                continue;
            }
            bool bad = false;
            B.wstr = W->str;
            B.ver = W->ver;
            B.st = "n1";
            B.at = now;
            auto r = clNatApply(o, B, W->str, false, bad);
            C.s.rmv += r.first;
            if (FON("cllog"))
                LOG(fmt("loot.cl_nat_sync hid=%s rm=%lld add=%lld list=%s", hid.c_str(), r.first, r.second,
                        lf_q(W->str).c_str()));
            if (r.first + r.second > 0)
                clXEval(hid, o);
            continue;
        }
        if (why && (!C.open || *C.open != hid))
            clDrop(C, hid, now, why);
        else
        {
            if (W && W->str == B.hstr)
            {
                B.wstr = W->str;
                B.ver = std::max(B.ver, W->ver);
            }
            Obj o = clGet(C, now, B.ad, B.nm);
            if (!o)
                C.B.erase(hid);
            else
            {
                bool on = W && !W->block && W->str != "-" && (W->str == B.wstr || W->str == B.hstr);
                if (B.nat && on && B.st == "live")
                {
                    if (!B.interArmed)
                    {
                        E().setInteractionDeadBody(o, true);
                        B.interArmed = true;
                    }
                }
                else
                {
                    if (!on)
                        B.interArmed = false;
                    E().setInteraction(o, on);
                }
                if (!HOST() && on && B.nat && !B.hstr.empty() && (!C.open || *C.open != hid) &&
                    (!C.cnt || C.cnt->hid != hid) && pollNear(*W, o) && now - B.rcAt >= F("clpolls", 1.0) &&
                    E().invReadable(o))
                {
                    B.rcAt = now;
                    Counts ct, cq;
                    clCount(o, true, ct, cq);
                    std::string cur = clEnc(clAdd(ct, cq));
                    if (cur != B.hstr)
                    {
                        if (FON("cllog"))
                            LOG(fmt("loot.cl_passive_take hid=%s from=%s to=%s", hid.c_str(), lf_q(B.hstr).c_str(),
                                    lf_q(cur).c_str()));
                        clClosed(C, now, hid, "b");
                    }
                }
                if (!B.nat)
                {
                    bool hide = clMeshHide(hid);
                    bool vis = false;
                    bool vok = E().meshVisible(o, vis);
                    B.mh = hide;
                    if (vok && vis == hide)
                        E().setMeshVisible(o, !hide);
                }
            }
        }
    }
    if (!HOST() && clNatOn() && clXOn())
    {
        // Local native corpses nobody adopted still show their marker once the host has emptied them.
        // The empty list must hold past one host recount first.
        const double xeHold = F("clrc", 5) + 1.0;
        int n = 0;
        for (auto &kv : w)
        {
            if (kv.second.str != "-")
            {
                C.xe.erase(kv.first);
                C.xeSince.erase(kv.first);
                continue;
            }
            auto xf = C.xe.find(kv.first);
            if (xf != C.xe.end())
            {
                if (clGet(C, now, xf->second.ad, xf->second.nm))
                    continue;
                // The emptied actor is gone; whatever carries the hid now is a new copy.
                C.xe.erase(xf);
                C.xeSince[kv.first] = -1e9;
            }
            // Version 1 is the host's first count, which may not have been readable: wait for a recount.
            if (kv.second.ver <= 1)
                continue;
            const double since = C.xeSince.emplace(kv.first, now).first->second;
            if (n >= 2 || (C.open && *C.open == kv.first) || now - since < xeHold)
                continue;
            auto bf = C.B.find(kv.first);
            if (bf != C.B.end() && bf->second.nat)
                continue;
            bool wait = false;
            Obj o = clNative(C, kv.first, now, wait);
            if (!o || !clXEmpty(C, kv.first, o))
                continue;
            if (C.xe.size() >= 256)
                C.xe.erase(C.xe.begin());
            C.xe[kv.first] = ClXe{E().addr(o), E().name(o)};
            ++n;
            if (FON("cllog"))
                LOG("loot.cl_mark_empty hid=" + kv.first + " actor=" + E().name(o));
        }
        for (auto it = C.xe.begin(); it != C.xe.end();)
            it = w.count(it->first) ? std::next(it) : C.xe.erase(it);
        for (auto it = C.xeSince.begin(); it != C.xeSince.end();)
            it = w.count(it->first) && !C.xe.count(it->first) ? std::next(it) : C.xeSince.erase(it);
    }
    bool gate = (!FON("bodysafe") || E().worldOpen()) && !E().bodySpawning();
    if (!gate)
        return;
    int nb = 0;
    for (auto &kv : C.B)
        if (!kv.second.nat)
            ++nb;
    bool canSpawn = !C.pend && now >= C.gap && (double)nb < F("clmax", 6);
    bool nat = !HOST() && clNatOn();
    if (!canSpawn && !nat)
        return;
    if (nat)
    {
        // Hand a proxy-mode corpse back to the replacement native corpse once it
        // exists. Capped like new adopts so a full scene cannot burst.
        int rebinds = 0;
        for (auto &kv : C.B)
        {
            if (rebinds >= 2)
                break;
            ClB &B = kv.second;
            if (B.nat || B.st != "live" || !B.uid || C.natNo.count(kv.first))
                continue;
            auto wf = w.find(kv.first);
            if (wf == w.end() || wf->second.block || wf->second.str == "-" || !clVis(wf->second.str))
                continue;
            if (clRebindNative(C, kv.first, wf->second, now))
                ++rebinds;
        }
    }
    std::vector<std::pair<double, std::string>> cand;
    double clr2 = sq(clRange());
    for (auto &kv : w)
    {
        const ClW &W = kv.second;
        auto fl = C.fail.find(kv.first);
        if (!C.B.count(kv.first) && W.str != "-" && !W.block && clVis(W.str) &&
            now >= (fl == C.fail.end() ? 0 : fl->second))
        {
            double d = d2(W);
            if (d < clr2)
                cand.push_back({d, kv.first});
        }
    }
    std::stable_sort(cand.begin(), cand.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    int adopted = 0;
    for (auto &c : cand)
    {
        const std::string &hid = c.second;
        if (nat && !C.natNo.count(hid))
        {
            if (adopted >= 2)
                continue;
            bool wait = false;
            Obj o = clNative(C, hid, now, wait);
            if (o && clAdopt(C, hid, w[hid], o, now))
            {
                ++adopted;
                continue;
            }
            if (wait)
                continue;
        }
        if (canSpawn)
        {
            clSpawn(C, hid, w[hid], now);
            return;
        }
    }
}
void clCopy(Cl &C, Obj lp, [[maybe_unused]] double now)
{
    std::vector<std::string> todo, tw0;
    for (auto &kv : C.R)
    {
        const ClR &R = kv.second;
        if (R.uid > 0 && !C.cp.count(kv.first) && !R.gone && todo.size() < 2)
            todo.push_back(kv.first);
        if (R.uid == 0 && !C.cp.count(kv.first) && !R.gone && tw0.size() < 2 && b164on())
            tw0.push_back(kv.first);
    }
    if (todo.empty() && tw0.empty())
        return;
    int calls = 0;
    std::vector<Obj> live, dead;
    bool nat = clNatOn();
    for (Obj o : E().all("Pawn"))
    {
        if (!VAL(o) || o == lp || E().isOwnBody(o))
            continue;
        bool al;
        if (!E().alive(o, al))
            continue;
        if (!al)
        {
            if ((!tw0.empty() || (nat && !todo.empty())) && !has(E().full(o), "Stalker2Character"))
                dead.push_back(o);
            continue;
        }
        live.push_back(o);
    }
    if (!C.tw)
        C.tw.emplace();
    for (auto &hid : tw0)
    {
        ClR &R = C.R[hid];
        Obj hit = 0;
        for (Obj o : dead)
        {
            if (hit)
                break;
            V3 q;
            if (E().loc(o, q) && sq(q.x - R.x) + sq(q.y - R.y) <= sq(150) && std::fabs(q.z - R.z) <= 250)
                hit = o;
        }
        R.twTry += 1;
        if (hit)
        {
            (*C.tw)[hid] = E().addr(hit);
            E().setInteraction(hit, false);
            C.cp[hid] = "twin";
            C.s.copy += 1;
            LOG("loot.cl_twin hid=" + hid + " actor=" + E().name(hit));
        }
        else if (R.twTry >= 3)
            C.cp[hid] = "none";
    }
    for (auto &hid : todo)
    {
        ClR &R = C.R[hid];
        Obj hit = 0;
        if (nat)
        {
            for (Obj o : dead)
            {
                if (hit)
                    break;
                V3 q;
                if (!E().loc(o, q) || sq(q.x - R.x) + sq(q.y - R.y) > sq(5000))
                    continue;
                uint64_t ad = E().addr(o);
                std::optional<long long> u = E().npcUid(ad, E().name(o));
                if ((!u || *u == 0) && calls < 12)
                {
                    calls += 1;
                    auto g = E().guid(o);
                    if (g)
                        u = g;
                }
                if (u && *u == R.uid)
                    hit = o;
            }
            if (hit)
            {
                (*C.tw)[hid] = E().addr(hit);
                E().setInteraction(hit, false);
                C.cp[hid] = "twin";
                C.s.copy += 1;
                LOG(fmt("loot.cl_local_bind hid=%s uid=%lld actor=%s", hid.c_str(), R.uid, E().name(hit).c_str()));
                continue;
            }
        }
        for (Obj o : live)
        {
            if (hit)
                break;
            V3 q;
            if (!E().loc(o, q))
                continue;
            if (sq(q.x - R.x) + sq(q.y - R.y) > sq(5000))
                continue;
            uint64_t ad = E().addr(o);
            std::optional<long long> u = E().npcUid(ad, E().name(o));
            if ((!u || *u == 0) && calls < 12)
            {
                calls += 1;
                auto g = E().guid(o);
                if (g)
                    u = g;
            }
            if (u && *u == R.uid)
                hit = o;
        }
        R.cpTry += 1;
        if (hit)
        {
            bool story = E().storyNpc(hit);
            if (!story)
                E().killUid(R.uid);
            int nst = 0;
            uint64_t nb = nat && E().natOn() ? E().natBody(hid, nst) : 0;
            if (story || !b164on() || (nb && nb != E().addr(hit)))
                clInert(hit);
            else
            {
                (*C.tw)[hid] = E().addr(hit);
                E().setInteraction(hit, false);
            }
            C.cp[hid] = story ? "story" : "killed";
            C.s.copy += 1;
            LOG(fmt("loot.cl_local_inert hid=%s uid=%lld story=%d", hid.c_str(), R.uid, story ? 1 : 0));
        }
        else if (R.cpTry >= 3)
            C.cp[hid] = "none";
    }
}
bool clGuard(Cl &C, uint64_t ad)
{
    for (auto &kv : C.B)
        if (kv.second.nat && kv.second.ad == ad)
            return true;
    for (auto &kv : C.M)
        if (kv.second.ad == ad && !C.own.count(ad))
            return true;
    if (C.tw)
        for (auto &kv : *C.tw)
            if (kv.second == ad)
                return true;
    return false;
}
void clSweep(Cl &C)
{
    long long n = 0;
    long long k = 0;
    Obj tp = E().targetPawn();
    for (Obj o : E().all("BP_AI_Human_C"))
    {
        if (!VAL(o) || o == tp)
            continue;
        bool al;
        if (!E().alive(o, al) || al)
            continue;
        double mh = 0;
        if (!E().maxHp(o, mh) || std::fabs(mh - kProxyHp) > 0.5)
            continue;
        uint64_t ad = E().addr(o);
        std::string nm = E().name(o);
        auto f = C.own.find(ad);
        if (f != C.own.end() && f->second == nm)
            continue;
        if (clGuard(C, ad))
            continue;
        clInert(o);
        C.own[ad] = nm;
        ++n;
        if (F("clsweepdel", 1) == 1)
        {
            auto u = E().guid(o);
            if (u && E().destroyModel(*u))
                ++k;
        }
    }
    C.s.inert += n;
    if (n > 0 && F("clsweepdel", 1) == 1)
        LOG(fmt("loot.cl_sweep inert=%lld destroyed=%lld", n, k));
    else if (n > 0)
        LOG(fmt("loot.cl_sweep inert=%lld destroyed=0", n));
}
void clLate(Cl &C, double now)
{
    auto &L = *C.late;
    for (size_t i = L.size(); i-- > 0;)
        if (now > L[i].to)
            L.erase(L.begin() + (long)i);
    if (L.empty())
    {
        C.late.reset();
        return;
    }
    if (E().bodySpawning())
        return;
    long long n = 0;
    Obj tp = E().targetPawn(), pp = E().puppetPawn();
    for (Obj o : E().all("BP_AI_Human_C"))
    {
        if (!VAL(o) || o == tp || o == pp)
            continue;
        uint64_t ad = E().addr(o);
        std::string nm = E().name(o);
        auto f = C.own.find(ad);
        if (f != C.own.end() && f->second == nm)
            continue;
        if (clGuard(C, ad))
            continue;
        double mh = 0;
        if (!E().maxHp(o, mh) || mh < kProxyHpMin || mh > kProxyHpMax)
            continue;
        std::string k = addrKey(ad, nm, "|");
        V3 q;
        if (!E().loc(o, q))
            continue;
        for (auto &e : L)
        {
            if (!e.before.count(k) && sq(q.x - e.x) + sq(q.y - e.y) < sq(800))
            {
                clInert(o);
                C.own[ad] = nm;
                ++n;
                auto u = E().guid(o);
                if (u)
                    E().destroyModel(*u);
                LOG(fmt("loot.cl_late_inert hid=%s actor=%s maxhp=%s", e.hid.c_str(), nm.c_str(), luaF(mh).c_str()));
                break;
            }
        }
    }
    C.s.inert += n;
}
void clHeavy(Cl &C, Obj lp, double now)
{
    if (HOST())
        clHostScan(C, lp, now);
    else if (FON("clcopy"))
        clCopy(C, lp, now);
    clBodies(C, lp, now);
    clZTick(C, now);
    clGcFeed(C, now);
    if (!HOST() && b164on() && E().natOn())
        E().clSwapTick();
    for (auto it = C.done.begin(); it != C.done.end();)
        if (now - it->second > 120)
            it = C.done.erase(it);
        else
            ++it;
    if (C.late && !C.pend)
        clLate(C, now);
    if (!C.pend && (!FON("bodysafe") || E().worldOpen()) && C.swN < 2)
    {
        if (!C.swAt)
            C.swAt = now + 5;
        if (now >= *C.swAt)
        {
            clSweep(C);
            C.swN += 1;
            C.swAt = now + 30;
        }
    }
}
void clOff(Cl &C)
{
    double now = NOW();
    std::vector<std::string> keys;
    for (auto &kv : C.B)
        keys.push_back(kv.first);
    for (auto &h : keys)
        clDrop(C, h, now, "cloot_off");
    while (!C.Z.empty())
        clZFree(C, C.Z.begin(), now);
    for (auto &kv : C.K)
        if (kv.second.off)
        {
            Obj o = clGet(C, now, kv.second.ad, kv.first);
            if (o)
                E().setInteraction(o, true);
        }
    if (!C.gcLast.empty() && C.gcLast != "0")
        E().gcFeed(0, {});
    E().setDeadMarkers({});
    C.map.clear();
    C.mapOk = false;
    S().cl.reset();
    LOG("loot.cl_off act=dropped");
}
void clStats(Cl &C, double now)
{
    ClStat &s = C.s;
    if (FON("cllog") &&
        (s.spawn + s.drop + s.take + s.tin + s.trej + s.deny + s.copy + s.inert + s.fail > 0 || !C.B.empty()))
        LOG(fmt("loot.cl_stat10 role=%s entries=%d bodies=%d spawn=%lld live=%lld drop=%lld fail=%lld take=%lld "
                "tin=%lld trej=%lld rc=%lld deny=%lld copy=%lld inert=%lld dur_ms=%.1f",
                ROLE(), (int)(HOST() ? C.K.size() : C.R.size()), (int)C.B.size(), s.spawn, s.live, s.drop, s.fail,
                s.take, s.tin, s.trej, s.rc, s.deny, s.copy, s.inert, s.ms) +
            (s.nat + s.rmv + s.gone + s.hrm > 0 || !C.M.empty() || !C.X.empty()
                 ? fmt(" nat=%lld rm=%lld hrm=%lld gone=%lld kept=%d clx=%d gc=%s", s.nat, s.rmv, s.hrm, s.gone,
                       (int)C.M.size(), (int)C.X.size(), lf_q(E().gcStat()).c_str())
                 : std::string()));
    C.s = ClStat();
    C.s.at = now;
}
void clTick()
{
    State &st = S();
    if (F("cloot", 0) != 1)
    {
        if (st.cl)
        {
            try
            {
                clOff(*st.cl);
            }
            catch (const std::exception &)
            {
            }
            st.cl.reset();
        }
        return;
    }
    Obj lp = E().pawn();
    if (!VAL(lp))
        return;
    Cl &C = clSt();
    double now = NOW();
    if (now < C.lt)
        return;
    C.lt = now + s2m_items::cl::light_period(F("cllight", s2m_items::cl::kLightDefault));
    bool ok = true;
    std::string err;
    try
    {
        clLight(C, lp, now);
        clFocusArm(C, lp, now);
    }
    catch (const std::exception &e)
    {
        ok = false;
        err = e.what();
    }
    if (ok && now >= C.ht)
    {
        C.ht = now + s2m_items::cl::heavy_period(F("clheavy", s2m_items::cl::kHeavyDefault));
        try
        {
            clHeavy(C, lp, now);
        }
        catch (const std::exception &e)
        {
            ok = false;
            err = e.what();
        }
    }
    C.map.clear();
    C.mapOk = false;
    if (!ok)
    {
        C.err += 1;
        if (C.err <= 5)
            LOGE("loot.cl_err ok=0 act=tick err=" + lf_q(err));
    }
    C.s.ms += (NOW() - now) * 1000;
    if (now - C.s.at >= 10)
        clStats(C, now);
}
std::string clOutI()
{
    State &st = S();
    if (F("cloot", 0) != 1 || !st.cl)
        return "";
    Cl &C = *st.cl;
    double send2 = sq(F("clsend", 4000));
    if (HOST())
    {
        std::vector<std::pair<std::string, const ClE *>> l;
        for (auto &kv : C.K)
            if (kv.second.hasD2 && kv.second.d2 <= send2)
                l.push_back({kv.first, &kv.second});
        std::stable_sort(l.begin(), l.end(), [](const auto &a, const auto &b) { return a.second->d2 < b.second->d2; });
        bool hk = !b164on() || !E().natOn() ||
                  !E().lkHold("lopen", C.open.value_or(""), 0, F("cllease", 3), F("clholdmax", 120)).empty();
        std::vector<std::string> t;
        for (size_t i = 0; i < std::min<size_t>(l.size(), 12); ++i)
        {
            const std::string &hid = l[i].first;
            const ClE &e = *l[i].second;
            int o = (C.open && *C.open == hid && hk) ? 1 : 0;
            std::string list = b164on() ? clEnc(clAdd(e.canon, e.q)) : e.str;
            std::string row =
                fmt("%s,%.0f,%.0f,%.0f,%lld,%lld,%d,%s", hid.c_str(), e.x, e.y, e.z, e.uid, e.ver, o, list.c_str());
            if (e.ver > 1 || !e.acks.empty())
                row += "," + (e.acks.empty() ? std::string("-") : join(e.acks, "+"));
            t.push_back(row);
        }
        std::string x;
        if (clGcOn() && !C.X.empty())
        {
            std::vector<std::string> xs;
            for (auto &kv : C.X)
                xs.push_back(kv.first);
            x = "#CLX:" + join(xs, ";");
        }
        // `-` = explicit empty snapshot; the relay erases an empty payload, which would leave the client's last
        // corpse entries unpruned.
        return "#CL:" + (t.empty() ? std::string("-") : join(t, ";")) + x;
    }
    std::string s;
    if (C.open && C.openK && *C.openK == "b")
        s = "#CO:" + *C.open;
    if (!C.T.empty())
    {
        std::vector<std::string> t;
        for (auto &tk : C.T)
            t.push_back(fmt("%s,%s,%lld,%s", tk.id.c_str(), tk.hid.c_str(), tk.ver, tk.str.c_str()));
        s += "#CLT:" + join(t, ";");
    }
    return s;
}

} // namespace detail

namespace pure
{
std::string lsEnc(const Counts &t)
{
    std::vector<std::string> r;
    for (auto &kv : t)
        if (kv.second > 0)
            r.push_back(kv.first + "x" + lld(kv.second));
    std::sort(r.begin(), r.end());
    if (r.empty())
        return "-";
    std::string s;
    for (size_t i = 0; i < r.size(); ++i)
        s += (i ? "," : "") + r[i];
    return s;
}
Counts lsDec(const std::string &s)
{
    Counts t;
    for (auto &it : xItems(s))
        t[it.sid] += it.n;
    return t;
}
std::string clEnc(const Counts &t)
{
    std::vector<std::string> r;
    for (auto &kv : t)
        if (kv.second > 0)
            r.push_back(kv.first + "*" + lld(kv.second));
    std::sort(r.begin(), r.end());
    if (r.empty())
        return "-";
    std::string s;
    for (size_t i = 0; i < r.size(); ++i)
        s += (i ? "." : "") + r[i];
    return s;
}
Counts clDec(const std::string &s)
{
    Counts t;
    for (auto &it : starItems(s))
        t[it.sid] += it.n;
    return t;
}
Counts clAdd(const Counts &a, const Counts &b)
{
    Counts t = a;
    for (auto &kv : b)
        t[kv.first] += kv.second;
    return t;
}
Counts clHold(const Counts &want, const std::map<std::string, EqRow> &eq, bool clammo1)
{
    Counts held;
    if (!clammo1)
        return held;
    std::vector<std::string> ws;
    for (auto &kv : want)
    {
        auto e = eq.find(kv.first);
        if (e != eq.end() && e->second.ammo && e->second.max.value_or(0) > 0 && kv.second > 0)
            ws.push_back(kv.first);
    }
    std::sort(ws.begin(), ws.end(), [&](const std::string &a, const std::string &b) {
        double ma = *eq.at(a).max, mb = *eq.at(b).max;
        if (ma != mb)
            return ma < mb;
        return a < b;
    });
    std::map<std::string, double> bud;
    for (auto &sid : ws)
    {
        const EqRow &e = eq.at(sid);
        if (!bud.count(*e.ammo))
        {
            auto w = want.find(*e.ammo);
            bud[*e.ammo] = w == want.end() ? 0 : (double)w->second;
        }
        long long k = std::min<long long>(want.at(sid), (long long)std::floor(bud[*e.ammo] / *e.max));
        bud[*e.ammo] -= k * *e.max;
        if (k < want.at(sid))
            held[sid] = want.at(sid) - k;
    }
    return held;
}
std::pair<Counts, Counts> clRest(Counts &gv, const Counts &want, const Counts &t, const Counts &q,
                                 const std::set<std::string> *Q)
{
    Counts now = clAdd(t, q), t2, q2;
    for (auto &kv : clAdd(want, now))
    {
        const std::string &sid = kv.first;
        auto g = [](const Counts &c, const std::string &k) {
            auto i = c.find(k);
            return i == c.end() ? 0LL : i->second;
        };
        long long n = std::max<long long>(0, g(want, sid) + g(now, sid) - g(gv, sid));
        if (n > 0)
        {
            if ((Q && Q->count(sid)) || q.count(sid))
                q2[sid] = n;
            else
                t2[sid] = n;
        }
    }
    gv = now;
    return {t2, q2};
}
} // namespace pure

std::string outLoot()
{
    return g_env ? outGuard([] { return lootOutI(); }) : "";
}
std::string outStash()
{
    return g_env ? outGuard([] { return ssOutI(); }) : "";
}
std::string outCl()
{
    if (!g_env)
        return "";
    try
    {
        return clOutI();
    }
    catch (const std::exception &e)
    {
        State &st = S();
        st.clOutErr += 1;
        if (st.clOutErr <= 5)
            LOGE("loot.cl_err ok=0 act=out_x1 err=" + lf_q(e.what()));
        return "";
    }
}
std::string outCLH()
{
    if (!mcHostOut() || F("cloot", 0) != 1 || S().mc.co.empty())
        return "";
    return "#CLH:" + mcHoldOut(S().mc.co);
}

const std::vector<std::string> &lootSids()
{
    static const std::vector<std::string> none;
    return g_env ? sids() : none;
}
std::string stashNote(const std::string &ops)
{
    return stashNoteI(ops);
}
bool stashOpen()
{
    return g_env && (S().ss.open.has_value() || S().invUi.stashWidget != 0);
}
bool openStash(uintptr_t *outCtr, uint64_t *outWidget)
{
    if (outCtr)
        *outCtr = 0;
    if (outWidget)
        *outWidget = 0;
    if (!g_env)
        return false;
    InvUi &U = S().invUi;
    if (!U.open || !VAL(U.stashWidget))
        return false;
    bool vis = false;
    if (!E().visible(U.stashWidget, vis) || !vis)
    {
        U.stashWidget = 0;
        U.stashCtr = 0;
        return false;
    }
    uintptr_t ctr = E().widgetCtr(U.stashWidget);
    if (!ctr)
        return false;
    U.stashCtr = ctr;
    if (outCtr)
        *outCtr = ctr;
    if (outWidget)
        *outWidget = E().addr(U.stashWidget);
    return true;
}
bool lootPending()
{
    return g_env && S().cl && S().cl->pend.has_value();
}
bool isLootBody(Obj o)
{
    return g_env && clOwn(o);
}
bool lootBodySeen(Obj o)
{
    if (!g_env || !clOwn(o))
        return false;
    lootReshow(o);
    return true;
}
void lootReshow(Obj o)
{
    if (!g_env)
        return;
    bool h = false;
    if (E().hidden(o, h) && h)
    {
        bool covered = false;
        if (F("natnpc", 0) == 1)
        {
            uint64_t ad = E().addr(o);
            bool mine = false;
            if (S().cl)
                for (auto &kv : S().cl->B)
                    if (kv.second.ad == ad)
                        mine = true;
            covered = !mine;
        }
        if (!covered)
        {
            E().setHidden(o, false);
            LOG("items.avatar_show why=loot_body_hidden actor=" + E().name(o));
        }
    }
}
std::string idropNow(const std::string &sid, long long n)
{
    if (!g_env)
        return "idropnow: no env";
    Obj pw = E().pawn();
    V3 pp;
    if (!VAL(pw) || !E().loc(pw, pp))
        return "idropnow: no pawn";
    std::vector<s2x_is::Inst> v;
    if (!E().natInst(pw, inv_where_id(InvWhere::Pawn), false, v))
        return "idropnow: inventory unreadable";
    long long left = n, done = 0;
    for (auto &in : v)
    {
        if (left <= 0)
            break;
        if (in.st.sid != sid || in.n <= 0)
            continue;
        long long take = std::min(left, in.n);
        if (!E().uiDrop(in.uid, take))
            break;
        done += take;
        left -= take;
    }
    LOG(fmt("drop.dev_drop sid=%s n=%lld want=%lld", sid.c_str(), done, n));
    return fmt("idropnow: dropped %lld of %lld %s", done, n, sid.c_str());
}
} // namespace s2m_items

extern "C" bool s2m_items_corpse_busy(uint64_t addr)
{
    return s2m_items::detail::lootCorpseBusy(addr);
}

extern "C" void s2m_items_corpse_remade(uint64_t addr)
{
    s2m_items::detail::lootCorpseRemade(addr);
}
