#include "s2m_items_internal.h"

namespace s2m_items
{
namespace detail
{
        void qgLoad()
        {
            Qg& Q = S().qg;
            if (Q.loaded) return;
            Q.loaded = true;
            Q.mine.clear();
            std::string text;
            if (E().readText(qgMineFile(), text))
            {
                for (auto& l : lines(text))
                {
                    std::string k = stripWs(l);
                    if (!k.empty()) Q.mine.insert(k);
                }
                Q.fresh = false;
            }
            else
            {
                Q.fresh = true;
                Q.freshAt = -1e9;
                Q.freshCid = false;
                E().writeText(qgMineFile(), "");
            }
            LOG(sf("qshare.load marks=%d fresh=%d file=%s", (int)Q.mine.size(), Q.fresh ? 1 : 0, qgMineFile()));
        }
        void qgMark(const std::string& tag, const std::string& k, std::string* batch = nullptr)
        {
            Qg& Q = S().qg;
            std::string m = tag + "|" + k;
            if (!Q.mine.insert(m).second) return;
            if (batch)
            {
                *batch += m;
                *batch += '\n';
            }
            else E().appendText(qgMineFile(), m + "\n");
        }
        void qgReset(const char* why)
        {
            Qg& Q = S().qg;
            Q.ix = 0;
            Q.led.clear();
            Q.todo.clear();
            Q.rel.clear();
            Q.freshAt = -1e9;
            Q.freshCid = false;
            Q.seenC.clear();
            Q.win.reset();
            Q.g.clear();
            Q.hold.clear();
            Q.put.clear();
            Q.based = false;
            LOG("qshare.reset why=" + lf_q(why));
        }
        std::string qgWho() { return HOST() ? std::string("h") : "c" + std::to_string(E().myPid()); }
        std::string qgWhoBase(const std::string& w)
        {
            size_t d = w.find('.');
            return d == std::string::npos ? w : w.substr(0, d);
        }
        std::optional<std::string> qgSrcWin()
        {
            State& st = S();
            if (st.ss.open) return std::nullopt;
            if (st.cl && st.cl->open) return "b" + *st.cl->open;
            if (!st.lock.mine) return std::nullopt;
            const std::string& id = *st.lock.mine;
            if (has(id, "PlayerStash")) return std::nullopt;
            if (auto c = lsCid(id)) return "c" + *c;
            if (auto c = contSidOfId(id)) return "c" + *c;
            return "w" + id;
        }
        bool qgInv(Obj pw, Counts& out)
        {
            out.clear();
            Counts all;
            Qg& Q = S().qg;
            if (E().natItems(pw, inv_where_id(InvWhere::Pawn), true, all))
            {
                for (auto& kv : all)
                    if (kv.second > 0 && qsh(kv.first)) out[kv.first] = kv.second;
                Q.nat = true;
                return true;
            }
            Q.nat = false;
            if (!E().invReadable(pw)) return false;
            for (auto& s : S().qList)
            {
                long long n = 0;
                if (E().count(pw, s, n) && n > 0) out[s] = n;
            }
            return true;
        }
        void qgScan()
        {
            State& st = S();
            Qg& Q = st.qg;
            if (!st.tk.loaded) return;
            if (Q.ix > st.tk.list.size()) qgReset("taken_list_shrunk");
            const double now = NOW();
            const bool anyNew = Q.ix < st.tk.list.size();
            bool old = Q.fresh;
            if (Q.fresh)
            {
                if (HOST())
                {
                    Q.fresh = false;
                }
                else
                {
                    if (st.tk.cid && !Q.freshCid)
                    {
                        Q.freshCid = true;
                        Q.freshAt = now;
                    }
                    if (Q.freshCid)
                    {
                        if (now - Q.freshAt >= 2.0)
                        {
                            Q.fresh = false;
                            old = false;
                        }
                        else if (anyNew)
                        {
                            Q.freshAt = now;
                        }
                    }
                }
            }
            std::string markBatch;
            while (Q.ix < st.tk.list.size())
            {
                const std::string& k = st.tk.list[Q.ix++];
                std::string kind, src, sid, who;
                long long n = 0, tot = 0;
                if (!qgParse(k, kind, src, sid, n, tot, who) || kind != "qg") continue;
                Q.led[src + ";" + sid].push_back(k);
                if (old && !Q.mine.count("c|" + src + ";" + sid))
                {
                    if (!Q.mine.count("o|" + k)) LOG("qshare.old key=" + lf_q(k) + " why=fresh_mine_file");
                    qgMark("o", k, &markBatch);
                    continue;
                }
                Q.todo.push_back(k);
            }
            if (!markBatch.empty()) E().appendText(qgMineFile(), markBatch);
        }
        void qgClaim(const std::string& k, int pid)
        {
            if (!qshareOn()) return;
            std::string kind, src, sid, who;
            long long n = 0, tot = 0;
            if (!qgParse(k, kind, src, sid, n, tot, who) || kind != "qc") return;
            Qg& Q = S().qg;
            if (!Q.loaded) qgLoad();
            if (!S().tk.loaded) takenLoad();
            if (Q.seenC.count(k)) return;
            if (Q.seenC.size() > 256) Q.seenC.erase(Q.seenC.begin());
            Q.seenC.insert(k);
            qgScan();
            std::string lk = src + ";" + sid;
            auto f = Q.led.find(lk);
            size_t had = 0;
            if (f != Q.led.end())
            {
                for (auto& e : f->second)
                {
                    std::string k2, s2, i2, w2;
                    long long n2 = 0, t2 = 0;
                    if (qgParse(e, k2, s2, i2, n2, t2, w2) && qgWhoBase(w2) == who) ++had;
                }
                if (had == 0)
                {
                    Q.dups += 1;
                    LOGW(sf("qshare.dup ok=0 why=already_claimed pid=%d sid=%s n=%lld src=%s who=%s winner=%s", pid, sid.c_str(), n,
                            lf_q(src).c_str(), who.c_str(), lf_q(f->second.front()).c_str()));
                    return;
                }
            }
            std::string g = qgKey("qg", src, sid, n, tot, who + "." + std::to_string(had + 1));
            takenAdd(g);
            LOG(sf("qshare.ledger act=add pid=%d sid=%s n=%lld src=%s who=%s", pid, sid.c_str(), n, lf_q(src).c_str(), who.c_str()));
            qgScan();
        }
        void qgClaimMine(const std::string& src, const std::string& sid, long long n, long long tot)
        {
            State& st = S();
            Qg& Q = st.qg;
            qgMark("c", src + ";" + sid);
            Q.claims += 1;
            std::string k = qgKey("qc", src, sid, n, tot, qgWho());
            LOG(sf("qshare.claim act=%s sid=%s n=%lld src=%s total=%lld", HOST() ? "host_ledger" : "ask_host", sid.c_str(), n, lf_q(src).c_str(), tot));
            if (HOST()) qgClaim(k, 0);
            else st.tList.push_back(TOut{k, NOW() + F("resend", 6)});
        }
        bool qgRelease(const std::string& src, const std::string& sid, long long n, const std::optional<std::string>& win)
        {
            if (src.empty() || src[0] == 'b' || src[0] == 'g') return true;
            if (!win || *win != src) return false;
            Obj w = lootWin();
            Counts wc;
            if (!VAL(w) || !E().natItems(w, inv_where_id(InvWhere::Container), true, wc)) return false;
            long long r = std::min(n, g0(wc, sid));
            long long done = 0;
            if (r > 0 && E().natPut(w, sid, -r, done)) E().natRefresh(w);
            S().qg.rms += done < 0 ? -done : done;
            LOG(sf("qshare.release where=%s sid=%s n=%lld src=%s", inv_where_name(InvWhere::Container), sid.c_str(), r, lf_q(src).c_str()));
            return true;
        }
        void qgApply(Counts& inv, const std::optional<std::string>& win)
        {
            State& st = S();
            Qg& Q = st.qg;
            std::string markBatch;
            if (win)
            {
                auto it = Q.rel.find(*win);
                if (it != Q.rel.end())
                {
                    std::vector<std::string> rkeep;
                    for (auto& k : it->second)
                    {
                        std::string kind, src, sid, who;
                        long long n = 0, tot = 0;
                        if (!qgParse(k, kind, src, sid, n, tot, who)) continue;
                        if (Q.mine.count("r|" + k)) continue;
                        if (qgRelease(src, sid, n, win)) qgMark("r", k, &markBatch);
                        else rkeep.push_back(k);
                    }
                    if (rkeep.empty()) Q.rel.erase(it);
                    else it->second = std::move(rkeep);
                }
            }
            std::vector<std::string> keep;
            for (auto& k : Q.todo)
            {
                std::string kind, src, sid, who;
                long long n = 0, tot = 0;
                if (!qgParse(k, kind, src, sid, n, tot, who)) continue;
                std::string lk = src + ";" + sid;
                if (Q.mine.count("c|" + lk) || Q.mine.count("o|" + k))
                {
                    if (Q.mine.count("c|" + lk) && !Q.mine.count("s|" + k))
                    {
                        qgMark("s", k, &markBatch);
                        LOG("qshare.self key=" + lf_q(k) + " act=skip");
                    }
                    continue;
                }
                bool gd = Q.mine.count("g|" + k) != 0;
                if (!gd)
                {
                    long long have = g0(inv, sid);
                    long long g = qgGive(n, tot, have);
                    bool ok = g <= 0 || E().createItem(sid, 0, g);
                    if (ok)
                    {
                        qgMark("g", k, &markBatch);
                        gd = true;
                        if (g > 0)
                        {
                            inv[sid] = have + g;
                            Q.base[sid] = have + g;
                            Q.grants += 1;
                        }
                        LOG(sf("qshare.grant ok=1 act=%s sid=%s n=%lld src=%s who=%s have=%lld add=%lld",
                               g > 0 ? "create" : "already_have", sid.c_str(), n, lf_q(src).c_str(), qgWhoBase(who).c_str(), have, g > 0 ? g : 0LL));
                    }
                    else LOGW(sf("qshare.grant ok=0 err=create_failed sid=%s n=%lld", sid.c_str(), g));
                }
                bool rd = Q.mine.count("r|" + k) != 0;
                if (!rd && qgRelease(src, sid, n, win))
                {
                    qgMark("r", k, &markBatch);
                    rd = true;
                }
                if (!gd) keep.push_back(k);
                else if (!rd) Q.rel[src].push_back(k);
            }
            if (!markBatch.empty()) E().appendText(qgMineFile(), markBatch);
            Q.todo = keep;
        }
        void qgTick()
        {
            if (!qshareOn()) return;
            State& st = S();
            Qg& Q = st.qg;
            if (!Q.loaded) qgLoad();
            if (!st.tk.loaded) takenLoad();
            qgScan();
            double now = NOW();
            Obj pw = E().pawn();
            if (!VAL(pw) || !E().worldOpen()) return;
            auto win = qgSrcWin();
            if (!win && !Q.win && Q.hold.empty() && Q.todo.empty() && now < Q.at) return;
            Q.at = now + (Q.nat ? F("qgsec", 0.5) : F("qgslow", 2));
            uint64_t a = E().addr(pw);
            if (!Q.pAddr || *Q.pAddr != a)
            {
                bool first = !Q.pAddr;
                Q.pAddr = a;
                Q.based = false;
                Q.waitT = first ? now : now + F("qgloadw", 8);
                if (!first) LOG("qshare.pawn_reset act=rebaseline wait_s=" + numStr(F("qgloadw", 8)));
            }
            if (now < Q.waitT)
            {
                Q.win.reset();
                return;
            }
            Counts inv;
            if (!qgInv(pw, inv)) return;
            Counts wc;
            bool hasW = false;
            if (win)
            {
                Obj w = lootWin();
                hasW = VAL(w) && E().natItems(w, inv_where_id(InvWhere::Container), true, wc);
            }
            if (!Q.based)
            {
                Q.base = inv;
                Q.based = true;
                Q.put.clear();
                Q.hold.clear();
                Q.win.reset();
                LOG(sf("qshare.base items=%d mode=%s", (int)inv.size(), Q.nat ? "native" : "count"));
                qgApply(inv, win);
                return;
            }
            if (win && Q.win && Q.win->src != *win) Q.win.reset();
            std::set<std::string> all;
            for (auto& kv : inv) all.insert(kv.first);
            for (auto& kv : Q.base) all.insert(kv.first);
            double qw = F("qgwin", 2);
            for (auto& sid : all)
            {
                long long cur = g0(inv, sid), b = g0(Q.base, sid);
                if (cur == b)
                {
                    Q.hold.erase(sid);
                    continue;
                }
                if (cur < b)
                {
                    if (win && hasW && Q.win && Q.win->hasC)
                    {
                        long long up = g0(wc, sid) - g0(Q.win->c, sid);
                        if (up > 0) Q.put[sid] += std::min(b - cur, up);
                    }
                    Q.hold.erase(sid);
                    if (cur > 0) Q.base[sid] = cur;
                    else Q.base.erase(sid);
                    continue;
                }
                long long d = cur - b;
                long long use = std::min(d, g0(Q.put, sid));
                if (use > 0)
                {
                    Q.put[sid] -= use;
                    d -= use;
                    LOG(sf("qshare.return_own sid=%s n=%lld act=skip", sid.c_str(), use));
                }
                std::optional<std::string> src;
                long long n = d;
                if (d > 0 && win && Q.win && Q.win->src == *win)
                {
                    if (hasW && Q.win->hasC)
                    {
                        long long dn = g0(Q.win->c, sid) - g0(wc, sid);
                        if (dn > 0)
                        {
                            src = *win;
                            n = std::min(d, dn);
                        }
                    }
                    else src = *win;
                }
                else if (d > 0 && !win && Q.win && now - Q.win->at <= qw && (!Q.win->hasC || g0(Q.win->c, sid) > 0))
                {
                    src = Q.win->src;
                    if (Q.win->hasC) n = std::min(d, g0(Q.win->c, sid));
                }
                else if (d > 0 && !Q.g.empty())
                {
                    while (!Q.g.empty() && now - Q.g.front().second > qw) Q.g.erase(Q.g.begin());
                    if (!Q.g.empty())
                    {
                        src = Q.g.front().first;
                        Q.g.erase(Q.g.begin());
                    }
                }
                if (d > 0 && !src)
                {
                    auto h = Q.hold.find(sid);
                    if (h == Q.hold.end())
                    {
                        Q.hold[sid] = now;
                        continue;
                    }
                    if (now - h->second <= qw) continue;
                }
                Q.hold.erase(sid);
                Q.base[sid] = cur;
                if (d <= 0) continue;
                if (!src)
                {
                    Q.nosrc += 1;
                    LOG(sf("qshare.nosrc sid=%s n=%lld act=skip", sid.c_str(), d));
                    continue;
                }
                qgClaimMine(*src, sid, n, cur);
            }
            if (win) Q.win = QgWin{*win, wc, now, hasW};
            else if (Q.win && now - Q.win->at > qw) Q.win.reset();
            qgApply(inv, win);
        }
} // namespace detail
} // namespace s2m_items
