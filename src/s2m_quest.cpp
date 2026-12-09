#include "s2m_quest.h"
#include "s2m_dlgview.h"
#include "s2m_evstream.h"
#include "s2m_text.h"
#include "s2x_fr.h"
#include "s2x_hot_logic.h"
#include "nola_diag.h"
#include "nola_strmap.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <set>
#include <unordered_map>

#undef near
#undef far

namespace s2m_quest
{
    namespace
    {
        Env* E = nullptr;
        Hooks g_hooks;
        SceneBridge g_sb;
        void (*g_io_urgent)(const char*) = nullptr;

        std::string F(const char* f, ...)
        {
            char b[2048];
            va_list a;
            va_start(a, f);
            int n = std::vsnprintf(b, sizeof b, f, a);
            va_end(a);
            if (n < 0) return {};
            if (static_cast<size_t>(n) < sizeof b) return std::string(b, static_cast<size_t>(n));
            std::string s(static_cast<size_t>(n) + 1, '\0');
            va_start(a, f);
            std::vsnprintf(s.data(), s.size(), f, a);
            va_end(a);
            s.resize(static_cast<size_t>(n));
            return s;
        }

        std::string num(double v)
        {
            if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 1e15) return F("%lld", static_cast<long long>(v));
            return F("%.14g", v);
        }

        const char* tf(bool b) { return b ? "true" : "false"; }

        std::string lf_q(std::string_view s)
        {
            if (s.empty()) return "\"\"";
            bool need = false;
            for (unsigned char c : s)
                if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '=') { need = true; break; }
            if (!need) return std::string(s);
            std::string o;
            o.reserve(s.size() + 2);
            o.push_back('"');
            for (unsigned char c : s)
            {
                if (c == '"' || c == '\\') { o.push_back('\\'); o.push_back((char)c); }
                else if (c == '\n') o += "\\n";
                else if (c == '\r') o += "\\r";
                else if (c == '\t') o += "\\t";
                else o.push_back((char)c);
            }
            o.push_back('"');
            return o;
        }

        std::string lf_info(const std::string& e)
        {
            if (e.empty()) return {};
            size_t sp = e.find(' ');
            size_t eq = e.find('=');
            if (eq != std::string::npos && (sp == std::string::npos || eq < sp))
            {
                // Rename trigger-object pid= to obj_pid= so it never collides with peer pid= from vwho().
                std::string out = " " + e;
                size_t pos = 0;
                while ((pos = out.find(" pid=", pos)) != std::string::npos)
                {
                    out.replace(pos, 5, " obj_pid=");
                    pos += 9;
                }
                return out;
            }
            return " detail=" + lf_q(e);
        }

        enum TrigRc : int
        {
            kTrigUnset = -100,
            kTrigNoGuid = -11,
            kTrigNoNative = -10,
            kTrigOffThread = -9,
            kTrigSehExc = -8,
            kTrigNotEntered = -7,
            kTrigNotLoaded = -6,
            kTrigNoMgr = -5,
            kTrigWrongUnit = -4,
            kTrigNoUnit = -3,
            kTrigBadBuild = -2,
            kTrigBadGuid = -1,
            kTrigAlready = 0,
            kTrigOk = 1,
            kTrigChanged = 2,
            kTrigStillIn = 3,
        };

        constexpr const char* trig_rc_name(int rc)
        {
            switch (rc)
            {
            case kTrigUnset: return "unset";
            case kTrigNoGuid: return "no_guid";
            case kTrigNoNative: return "no_native";
            case kTrigOffThread: return "off_thread";
            case kTrigSehExc: return "seh_exc";
            case kTrigNotEntered: return "not_entered";
            case kTrigNotLoaded: return "not_loaded";
            case kTrigNoMgr: return "no_mgr";
            case kTrigWrongUnit: return "wrong_unit";
            case kTrigNoUnit: return "no_unit";
            case kTrigBadBuild: return "bad_build";
            case kTrigBadGuid: return "bad_guid";
            case kTrigAlready: return "already";
            case kTrigOk: return "ok";
            case kTrigChanged: return "trig_changed";
            case kTrigStillIn: return "still_in";
            default: return "unknown";
            }
        }

        bool lspace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r'; }
        bool ldigit(char c) { return c >= '0' && c <= '9'; }
        bool lalnum(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }

        bool tonum(std::string_view s, double& out)
        {
            size_t a = 0, b = s.size();
            while (a < b && lspace(s[a])) ++a;
            while (b > a && lspace(s[b - 1])) --b;
            if (a == b) return false;
            std::string t(s.substr(a, b - a));
            for (char c : t)
                if (c == 'i' || c == 'I' || c == 'n' || c == 'N') return false;
            char* end = nullptr;
            double v = std::strtod(t.c_str(), &end);
            if (!end || *end != '\0') return false;
            out = v;
            return true;
        }

        bool all_digits(std::string_view s)
        {
            if (s.empty()) return false;
            for (char c : s)
                if (!ldigit(c)) return false;
            return true;
        }

        std::vector<std::string> words(std::string_view s)
        {
            std::vector<std::string> r;
            size_t i = 0;
            while (i < s.size())
            {
                while (i < s.size() && lspace(s[i])) ++i;
                size_t j = i;
                while (j < s.size() && !lspace(s[j])) ++j;
                if (j > i) r.emplace_back(s.substr(i, j - i));
                i = j;
            }
            return r;
        }

        std::vector<std::string> gm(std::string_view s, char sep)
        {
            std::vector<std::string> r;
            size_t i = 0;
            while (i < s.size())
            {
                size_t j = s.find(sep, i);
                if (j == std::string_view::npos) j = s.size();
                if (j > i) r.emplace_back(s.substr(i, j - i));
                i = j + 1;
            }
            return r;
        }

        std::vector<std::string> split_keep(std::string_view s, char sep)
        {
            std::vector<std::string> r;
            size_t i = 0;
            for (;;)
            {
                size_t j = s.find(sep, i);
                if (j == std::string_view::npos)
                {
                    r.emplace_back(s.substr(i));
                    break;
                }
                r.emplace_back(s.substr(i, j - i));
                i = j + 1;
            }
            return r;
        }

        std::vector<std::string> lines(std::string_view s)
        {
            std::vector<std::string> r;
            size_t i = 0;
            while (i < s.size())
            {
                size_t j = s.find('\n', i);
                if (j == std::string_view::npos) j = s.size();
                std::string ln(s.substr(i, j - i));
                if (!ln.empty() && ln.back() == '\r') ln.pop_back();
                r.push_back(std::move(ln));
                i = j + 1;
            }
            return r;
        }

        std::string join(const std::vector<std::string>& v, const char* sep)
        {
            std::string r;
            for (size_t i = 0; i < v.size(); ++i)
            {
                if (i) r += sep;
                r += v[i];
            }
            return r;
        }

        bool starts(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(0, p.size()) == p; }

        bool parse3(std::string_view e, std::string& seq, std::string& mid, std::string& n)
        {
            size_t c1 = e.find(',');
            if (c1 == std::string_view::npos) return false;
            size_t c2 = e.find(',', c1 + 1);
            if (c2 == std::string_view::npos) return false;
            if (e.find(',', c2 + 1) != std::string_view::npos) return false;
            std::string_view a = e.substr(0, c1), b = e.substr(c1 + 1, c2 - c1 - 1), c = e.substr(c2 + 1);
            if (!all_digits(a) || b.empty() || !all_digits(c)) return false;
            seq = std::string(a);
            mid = std::string(b);
            n = std::string(c);
            return true;
        }

        double fl(const char* k, double d) { return E->fl(k, d); }
        bool on(const char* k, double d) { return E->fl(k, d) == 1; }
        bool host() { return E->host(); }
        double now() { return E->now(); }
        void log(const std::string& s) { E->log(s); }
        void log(nola::LogLevel lvl, const std::string& s) { E->log(lvl, s); }
        std::string part(const char* tag)
        {
            std::string s;
            if (!E->part(tag, s)) return {};
            return s;
        }
        bool has_part(const char* tag, std::string& out) { return E->part(tag, out); }
        int nv()
        {
            if (!host() || !on("mcquest", 1)) return 1;
            return std::max(1, std::min(4, E->nviews()));
        }
        bool has_partv(int v, const char* tag, std::string& out) { return v == 0 ? E->part(tag, out) : E->part_v(v, tag, out); }
        std::string partv(int v, const char* tag)
        {
            std::string s;
            if (!has_partv(v, tag, s)) return {};
            return s;
        }
        std::string vpfx(int v) { return nv() > 1 ? std::to_string(E->view_pid(v)) + ":" : std::string(); }
        std::string vwho(int v) { return nv() > 1 ? " pid=" + std::to_string(E->view_pid(v)) : std::string(); }

        struct QiTab
        {
            std::map<std::string, int> S;
            nola::StrMap<int> S_idx;
            std::set<std::string> norm;
            std::map<std::string, double> skip;
            struct Pos
            {
                double x = 0, y = 0, z = 0;
                std::string guid, type, sids;
            };
            std::vector<Pos> pos;
            std::vector<std::string> list;
            void set_S(const std::string& k, int v)
            {
                S[k] = v;
                S_idx[k] = v;
            }
        };

        struct D1Row
        {
            std::vector<std::string> key;
            char t = 's';
            std::string v;
        };

        std::string d1_unesc(std::string_view s)
        {
            std::string r;
            r.reserve(s.size());
            for (size_t i = 0; i < s.size(); ++i)
            {
                if (s[i] == '\\' && i + 1 < s.size())
                {
                    char c = s[i + 1];
                    if (c == '\\') { r += '\\'; ++i; continue; }
                    if (c == 't') { r += '\t'; ++i; continue; }
                    if (c == 'r') { r += '\r'; ++i; continue; }
                    if (c == 'n') { r += '\n'; ++i; continue; }
                }
                r += s[i];
            }
            return r;
        }

        bool d1_parse(std::string_view text, std::vector<D1Row>& rows, std::string& err)
        {
            auto ls = lines(text);
            if (ls.empty()) { err = "empty"; return false; }
            auto head = split_keep(ls[0], '\t');
            if (head.size() < 3 || head[head.size() - 2] != "t" || head.back() != "v") { err = "bad_header"; return false; }
            size_t depth = head.size() - 2;
            for (size_t li = 1; li < ls.size(); ++li)
            {
                if (ls[li].empty()) continue;
                auto c = split_keep(ls[li], '\t');
                if (c.size() != depth + 2) { err = F("bad_line_%zu", li + 1); return false; }
                D1Row r;
                for (size_t k = 0; k < depth; ++k)
                {
                    if (c[k].empty()) break;
                    r.key.push_back(d1_unesc(std::string_view(c[k]).substr(1)));
                }
                r.t = c[depth].empty() ? 's' : c[depth][0];
                r.v = d1_unesc(c[depth + 1]);
                rows.push_back(std::move(r));
            }
            return true;
        }

        int g_qitLoaded = 0;
        QiTab g_qit;

        QiTab* qiTab()
        {
            if (g_qitLoaded != 0) return g_qitLoaded > 0 ? &g_qit : nullptr;
            g_qitLoaded = -1;
            std::string text, err;
            std::vector<D1Row> rows;
            if (!E->data("s2u_qitems.tsv", text)) err = "not_found";
            else if (!d1_parse(text, rows, err)) {}
            if (!err.empty())
            {
                log(nola::LogLevel::Warn, "quest.qitem_load ok=0 file=s2u_qitems.tsv err=" + lf_q(err));
                return nullptr;
            }
            QiTab T;
            std::map<long long, QiTab::Pos> pos;
            bool hasS = false;
            for (auto& r : rows)
            {
                if (r.key.size() >= 2 && r.key[0] == "S") { double v = 0; tonum(r.v, v); T.set_S(r.key[1], static_cast<int>(v)); hasS = true; }
                else if (r.key.size() >= 2 && r.key[0] == "norm") T.norm.insert(r.key[1]);
                else if (r.key.size() >= 2 && r.key[0] == "skip") { double v = 0; tonum(r.v, v); T.skip[r.key[1]] = v; }
                else if (r.key.size() >= 3 && r.key[0] == "pos")
                {
                    long long i = std::atoll(r.key[1].c_str());
                    long long f = std::atoll(r.key[2].c_str());
                    auto& p = pos[i];
                    double v = 0;
                    if (f == 1 && tonum(r.v, v)) p.x = v;
                    else if (f == 2 && tonum(r.v, v)) p.y = v;
                    else if (f == 3 && tonum(r.v, v)) p.z = v;
                    else if (f == 4) p.guid = r.v;
                    else if (f == 5) p.type = r.v;
                    else if (f == 6) p.sids = r.v;
                }
            }
            if (!hasS)
            {
                log(nola::LogLevel::Warn, "quest.qitem_load ok=0 file=s2u_qitems.tsv err=missing_S");
                return nullptr;
            }
            for (long long i = 1; pos.count(i); ++i) T.pos.push_back(pos[i]);
            for (auto& [s, n] : T.S) T.list.push_back(s);
            g_qit = std::move(T);
            g_qitLoaded = 1;
            log(F("quest.qitem_load ok=1 items=%d skip=%d pos=%d",
                  static_cast<int>(g_qit.list.size()), static_cast<int>(g_qit.skip.size()), static_cast<int>(g_qit.pos.size())));
            return &g_qit;
        }

        int qiCount(Id obj, const std::string& sid)
        {
            if (!obj) return 0;
            return E->count(obj, sid);
        }

        struct Sent
        {
            double at = 0;
            int n = 0;
        };
        struct QiOut
        {
            std::string e;
            std::optional<double> untilT;
        };
        struct NAt
        {
            int n = 0;
            double at = 0;
        };
        struct Qi
        {
            std::vector<QiOut> out;
            std::map<std::string, Sent> sent;
            std::map<std::string, double> seen;
            long long seq = 0;
            size_t i = 0;
            double at = 0;
            bool based = false;
            int bn = 0;
            std::map<std::string, NAt> pend;
            std::map<std::string, double> hold;
            std::map<std::string, NAt> re;
            std::map<std::string, int> agr;
            std::optional<Id> pAddr;
            std::optional<double> ldWait;
            int ldN = 0;
            std::map<std::string, bool> keep;
            bool hotIn = false;
            std::string hotKept;
            std::string hotKeptX;
            uint64_t authVer = 0;
            std::map<std::string, int> authInv;
            std::string authOut;
            int authSess = -1;
        };

        struct TrigRow
        {
            std::string sid, q;
            double x = 0, y = 0, z = 0, yaw = 0, sx = 100, sy = 100, sz = 100;
            double bound = 0;
            std::string shape = "Box";
            std::string guid;
            bool cond = false;
            bool dist = false;
        };
        struct DistIn
        {
            std::set<int> views;
            int rc = kTrigUnset;
            double last = -1e9;
        };
        struct TrigOut
        {
            std::string sid;
            double at = 0;
            long long seq = 0;
            int n = -1;
            bool leave = false;
        };
        struct CondIn
        {
            std::set<int> views;
            std::string guid;
            int rc = kTrigUnset;
        };
        struct TrigRt
        {
            std::string sid, q, who, how;
            double t0 = 0;
            size_t n0 = 0;
            int h0 = -1;
        };
        struct TrigPend
        {
            std::string sid, seq, guid, qid, who;
            int view = -1, tr = kTrigNoGuid, tries = 0;
            int sess = -1;
            int n0 = -1;
            size_t qn0 = 0;
            double next = 0;
        };
        struct Trig
        {
            std::vector<TrigRt> rt;
            std::vector<TrigPend> pend;
            bool rowsLoaded = false;
            bool indexBuilt = false;
            std::vector<TrigRow> rows;
            nola::StrMap<size_t> bySid;
            std::vector<size_t> normRows, condRows;
            std::vector<uint8_t> insideIdx;
            std::vector<double> condReIdx;
            std::vector<TrigOut> out;
            std::map<std::string, double> sent, seen, qseen, fired, selfLog, hfire;
            std::map<std::string, CondIn> condIn;
            double condAt = -100;
            std::map<std::string, DistIn> distIn;
            double distAt = -100;
            long long qn = 0;
            bool joinWait = false;
            double nearAt = -100, nearCondAt = -100, tickAt = 0;
            V3 nearCondPos{};
            int sessV[4] = {-1, -1, -1, -1};
            uint64_t worldEpoch = 0;
            std::string qnRaw[4];
            double qnCacheLogAt = -1e9;
            unsigned long long qnHits = 0, qnMisses = 0;
            size_t qnMaxB = 0;
            double dupAt = -1e9, dupLogAt = -1e9;
            long long dupN = 0;
            std::vector<size_t> near, nearCond;
        };

        struct QdPend
        {
            double first = 0, stepT = 0;
            size_t n0 = 0;
            std::string q;
            std::optional<std::string> why;
            std::set<int> views;
        };
        struct QdHist
        {
            double at = 0;
            size_t n = 0;
        };
        struct QdRoll
        {
            std::string sid;
            long long rn = 0;
            double at = 0;
            bool said = false;
            bool held = false;
        };
        struct Qd
        {
            std::map<std::string, QdPend> pend;
            std::map<std::string, double> done, rep;
            std::vector<QdHist> hist;
            std::set<std::string> hpend;
            long long rn = 0;
            std::string rsid = "-";
            long long rnDone = 0;
            int nrep = 0, nroll = 0, nlast = 0;
            double logAt = 0;
            std::string out;
            double outAt = -1e9, buildAt = -1e9;
            std::optional<double> histAt;
            bool peer = false;
            std::optional<std::string> peerJ, myJ;
            bool qmapSet = false;
            std::map<std::string, std::string> qmap;
            std::optional<long long> hrep;
            std::optional<int> hsess;
            std::optional<QdRoll> roll;
            double rollAt = -1e9;
            bool hold = false;
            std::optional<long long> hnLast;
            std::optional<int> rxLast;
            std::array<long long, 4> vrn{};
            std::array<std::string, 4> vrsid{"-", "-", "-", "-"};
            std::array<std::string, 4> vout;
            std::map<std::string, std::set<int>> wonV;
            std::array<long long, 4> ack{};
            Id pawnAt = 0;
            int ndrop = 0;
        };

        struct LogE
        {
            double t = 0;
            std::string e;
            bool live = false;
        };
        struct ListE
        {
            double t = 0;
            std::string s;
        };
        struct Cu
        {
            size_t n = 0;
            std::vector<std::string> chunks, hashes;
            size_t rr = 0;
            std::string txKey;
            double txPulseAt = -1e9;
        };
        struct CuV
        {
            std::optional<int> session;
            std::optional<double> until;
            std::optional<size_t> n;
            std::optional<std::string> loads;
            std::optional<Cu> cu;
        };
        struct Qs
        {
            long long seq = 0;
            std::vector<ListE> list;
            int got = 0, sent = 0;
            bool logLoaded = false;
            std::vector<LogE> log;
            std::optional<std::vector<std::string>> pend;
            std::optional<Id> dedAddr;
            std::optional<double> dedUntil;
            int dedN = 0;
            std::optional<double> ngAt;
            std::optional<double> rbLast;
            int rbHits = 0;
            std::map<std::string, std::pair<double, int>> hzBurst;
            std::optional<Cu> cu;
            std::optional<int> cuSession;
            std::optional<double> cuUntil;
            std::optional<size_t> cuN;
            std::optional<std::string> cuLoads;
            std::array<CuV, 4> cuv;
            std::string cu0;
            std::optional<std::string> cid;
            std::optional<long long> gen;
            std::optional<std::string> campTag;
            std::optional<std::string> campSlot;
            std::optional<Id> rbAddr;
            std::optional<double> rbCheckAt;
            std::optional<long long> rbSeen;
            int cuEmit = 0, cuSkip = 0;
        };

        struct QpOwn
        {
            int n = 0;
            double at = 0;
        };
        struct QpOut
        {
            std::string e;
            double at = 0;
        };
        struct QpQ
        {
            std::string sid;
            long long k = 0;
            std::string key, seq;
            double at = 0;
        };
        struct Qp
        {
            long long seq = 0;
            std::vector<QpOut> out;
            std::map<std::string, double> seen;
            std::map<std::string, QpOwn> own;
            std::map<std::string, double> ownS;
            std::map<std::string, QpOwn> loc;
            std::vector<QpQ> q;
            double leadUntil = -1e9, pruneAt = 0;
            int nsent = 0, ran = 0, dup = 0, div = 0, skip = 0, nolead = 0;
        };

        struct Qdh
        {
            int n = 0;
            std::optional<std::string> st;
            std::map<std::string, int> held;
            double t0 = 0;
            Id hv = 0;
            std::optional<Id> addr;
            bool needUp = false;
            std::optional<double> used;
            std::optional<double> callAt, chkEnd, relAt;
            double capT = 0;
            std::string via;
            int drops = 0, calls = 0, fb = 0, err = 0;
        };
        struct QdrTab
        {
            std::vector<std::string> list;
        };

        struct RwSnap
        {
            double t = 0;
            std::map<std::string, int> items;
            double money = 0;
        };
        struct RwPend
        {
            std::string q;
            double at = 0;
        };
        struct RwOut
        {
            std::string e;
            double untilT = 0;
        };
        struct RwLed
        {
            long long seq = 0;
            size_t logN = 0;
            std::string q;
            long long dm = 0;
            std::string items;
        };
        struct Rw
        {
            long long seq = 0;
            std::vector<RwSnap> snaps;
            std::vector<RwPend> pend;
            std::vector<RwOut> out;
            std::map<std::string, double> seen;
            double snapAt = 0;
            bool hotIn = false;
            std::string hotKept;
            bool ledLoaded = false;
            std::vector<RwLed> ledger;
            bool seenLoaded = false;
            std::set<std::string> seenDisk;
            int peerSess[4] = {-1, -1, -1, -1};
            double replayUntil = -1e9;
        };

        struct QcRow
        {
            std::string q;
            std::vector<std::string> nodes;
            bool add = false;
            std::map<std::string, std::pair<std::string, int>> item;
        };
        struct QcEp
        {
            std::string sid;
            int v = 0;
            double tp = 0, first = 0, last = -1e9;
            int rounds = 0, ok = 0, iheld = 0;
            bool flush = false, added = false;
            std::set<std::string> iw;
            std::string err;
        };
        struct Qc
        {
            int loaded = 0;
            std::map<std::string, QcRow> tab;
            std::map<uint32_t, std::string> byH;
            std::map<std::string, double> own;
            Id pawnAt = 0;
            double loadAt = -1e9, goneAt = -1;
            std::array<std::map<std::string, double>, 4> peer;
            std::map<std::string, double> done, mir, s2c;
            std::set<std::string> hostOnly, divMuted;
            std::optional<QcEp> cur;
            std::string busy;
            int nok = 0, nmiss = 0, ndefer = 0, nadd = 0, nitem = 0;
            std::string out;
            double outAt = -1e9, buildAt = -1e9;
        };

        struct QbNode
        {
            char kind = 'I';
            std::string q;
            std::vector<std::string> pins;
        };
        struct QbRec
        {
            std::string key, node;
            long long seq = 0;
            int pin = -1;
            bool fin = true;
            double tp = 0;
        };
        struct QbHeld
        {
            std::string node, pin;
            bool fin = true;
            double at = 0;
            int n = 0, defer = 0;
        };
        struct QbSpam
        {
            std::string pin;
            int fin = 0;
            double lastAt = -1e9;
            int streak = 0;
            double winAt = -1e9;
            int winCnt = 0;
        };
        struct Qb
        {
            int loaded = 0;
            std::map<std::string, QbNode> tab;
            std::map<uint32_t, std::string> byH;
            std::map<std::string, std::string> ans;
            std::map<uint32_t, std::string> ansH;
            std::map<std::string, std::string> lcN, lcA;
            long long epoch = 0, seq = 0;
            std::vector<QbRec> mine, picks;
            std::map<std::string, QbRec> peer, peerA;
            std::set<std::string> used, done;
            std::map<std::string, std::pair<double, int>> tries;
            std::map<std::string, QbHeld> held;
            std::map<std::string, double> refAt;
            std::map<std::string, QbSpam> spam;
            double noteAt = -1e9;
            std::string forcing, mirror, busy;
            std::string lastRaw;
            int lastSess = -1;
            Id pawnAt = 0;
            Id hostPawnAt = 0;
            double loadAt = -1e9;
            int nrec = 0, nsub = 0, nok = 0, nhold = 0, nforce = 0, nrel = 0, nref = 0, nmir = 0, nerr = 0, ndefer = 0, ndup = 0;
            int ncoal = 0, ntxPulse = 0, nrxLatch = 0;
            std::string rxBuf;
            bool hasRx = false;
            long long txEpoch = -1, txSeq = -1;
            size_t txMine = 0, txPicks = 0;
            int txPeerKey = -1;
            double txPulseAt = -1e9;
            int txEmit = 0, txSkip = 0;
            double ffAt = -1e9;
            int ffCount = 0, ffTotal = 0;
            std::string ffScene;
        };

        struct HaNode
        {
            bool on = false;
            int n = 0;
            size_t lastIdx = 0;
        };
        struct Ha
        {
            std::map<std::string, HaNode> st;
            size_t folded = 0;
            double sigT = 0;
            std::string sigE;
            std::string out;
            size_t ver = 1, outVer = 0;
            int dropped = 0, cut = 0, nstart = 0, nend = 0, nre = 0, nerr = 0;
            std::map<std::string, int> started;
            std::map<std::string, double> ended;
            std::map<uint32_t, std::string> byHash;
            std::string lastRaw;
            Id pawnAt = 0;
            bool pend = false;
        };

        struct State
        {
            Qi qi;
            Ha ha;
            std::optional<Trig> trig;
            std::optional<Qd> qd;
            Qs qs;
            std::optional<Qp> qp;
            std::optional<Qdh> qdh;
            int qdrLoaded = 0;
            QdrTab qdrt;
            std::optional<double> qdrKeyAt;
            std::optional<Rw> rw;
            std::optional<Qc> qc;
            std::optional<Qb> qb;
            std::optional<std::set<std::string>> qskip;
            s2m_evstream::Host evHost;
            s2m_evstream::Client evCli;
            bool evSynced = false;
            int qrN = 0, cuVN = 0, cuIRN = 0;
            long long beat = 0;
            int b6err = 0, c22err = 0;
        };
        State S;
        std::optional<double> g_qlogBase;
        std::optional<std::string> g_qdropKey;

        s2m_save::QState& SQ() { return E->sq(); }

        Trig& trigSt()
        {
            if (!S.trig)
            {
                S.trig.emplace();
            }
            return *S.trig;
        }

        bool isDist(const std::string& sid) { return sid.size() > 9 && sid.compare(sid.size() - 9, 9, "_CondDist") == 0; }

        void trigLoad(std::vector<TrigRow>& rows)
        {
            std::string text;
            if (E->data("s2u_triggers.tsv", text))
            {
                for (auto& ln : lines(text))
                {
                    auto c = split_keep(ln, '\t');
                    double x, y, z;
                    if (c.size() >= 5 && tonum(c[2], x) && tonum(c[3], y) && tonum(c[4], z))
                    {
                        TrigRow r;
                        r.sid = c[0];
                        r.q = c[1];
                        r.x = x;
                        r.y = y;
                        r.z = z;
                        double v;
                        r.yaw = c.size() >= 6 && tonum(c[5], v) ? v : 0;
                        r.sx = c.size() >= 7 && tonum(c[6], v) ? v : 100;
                        r.sy = c.size() >= 8 && tonum(c[7], v) ? v : 100;
                        r.sz = c.size() >= 9 && tonum(c[8], v) ? v : 100;
                        r.shape = c.size() >= 10 ? c[9] : std::string("Box");
                        if (c.size() >= 11 && c[10].size() == 32) r.guid = c[10];
                        r.dist = isDist(r.sid);
                        r.cond = r.dist || r.sid.find("_CondTrigger") != std::string::npos;
                        r.bound = r.dist ? std::fabs(r.sx) : (r.shape == "Box" ? std::hypot(r.sx, r.sy) : std::fabs(r.sx));
                        rows.push_back(std::move(r));
                    }
                }
            }
            log("quest.trig_load ok=1 count=" + std::to_string(rows.size()) + " file=s2u_triggers.tsv");
        }

        void trigBuildIndex(Trig& T)
        {
            T.bySid.clear();
            T.bySid.reserve(T.rows.size());
            T.normRows.clear();
            T.condRows.clear();
            for (size_t i = 0; i < T.rows.size(); ++i)
            {
                T.bySid.emplace(T.rows[i].sid, i);
                if (T.rows[i].cond || T.rows[i].dist) T.condRows.push_back(i);
                else T.normRows.push_back(i);
            }
            T.insideIdx.assign(T.rows.size(), 0);
            T.condReIdx.assign(T.rows.size(), 0.0);
            T.indexBuilt = true;
        }

        std::vector<TrigRow>& trigRows(Trig& T)
        {
            if (!T.rowsLoaded)
            {
                T.rowsLoaded = true;
                trigLoad(T.rows);
                trigBuildIndex(T);
            }
            else if (!T.indexBuilt)
            {
                trigBuildIndex(T);
            }
            return T.rows;
        }

        bool trigInside(const TrigRow& r, const V3& q, double m)
        {
            double dx = q.x - r.x, dy = q.y - r.y, dz = q.z - r.z;
            if (r.dist) return dx * dx + dy * dy + dz * dz <= r.sx * r.sx;
            if (r.shape != "Box") return dx * dx + dy * dy < (r.sx + m) * (r.sx + m) && std::fabs(dz) < r.sz + m + 100;
            double a = -(r.yaw * 3.14159265358979323846 / 180.0);
            double c = std::cos(a), s = std::sin(a);
            double lx = dx * c - dy * s, ly = dx * s + dy * c;
            return std::fabs(lx) <= r.sx + m && std::fabs(ly) <= r.sy + m && std::fabs(dz) <= r.sz + m + 100;
        }

        bool trSelf(Trig& T, const std::string& sid, const std::string& seq, double t)
        {
            if (fl("trigself", 0) != 1 || fl("lead", 0) != 1) return false;
            auto it = T.sent.find(sid);
            if (it == T.sent.end() || t - it->second > fl("trigre", 30)) return false;
            double at = it->second;
            auto sl = T.selfLog.find(sid);
            if (sl == T.selfLog.end() || sl->second != at)
            {
                T.selfLog[sid] = at;
                log(F("quest.qn_skip why=host_entered sid=%s seq=%s age_s=%.1f", sid.c_str(), seq.c_str(), t - at));
            }
            return true;
        }

        bool trLate(Trig& T, const std::string& sid, double t)
        {
            if (fl("trigself", 0) != 1 || fl("lead", 0) != 1 || !host()) return false;
            auto it = T.fired.find(sid);
            if (it == T.fired.end() || t - it->second > fl("trigre", 30)) return false;
            log(F("quest.trig_late sid=%s age_s=%.1f", sid.c_str(), t - it->second));
            return true;
        }

        const TrigRow* condRow(Trig& T, std::string_view sid)
        {
            auto& rows = trigRows(T);
            auto it = T.bySid.find(sid);
            if (it != T.bySid.end() && rows[it->second].cond) return &rows[it->second];
            return nullptr;
        }

        void condHold(const std::string& sid, CondIn& c)
        {
            std::string e;
            int r = E->trig_enter(c.guid, 1, e);
            if (r == c.rc) return;
            c.rc = r;
            log(F("quest.qcond act=hold rc=%s sid=%s guid=%s%s", trig_rc_name(r), sid.c_str(), c.guid.c_str(), lf_info(e).c_str()));
        }

        void condRelease(const std::string& sid, CondIn& c, const char* why)
        {
            std::string e;
            int r = E->trig_enter(c.guid, 2, e);
            log(F("quest.qcond act=release rc=%s why=%s sid=%s guid=%s%s", trig_rc_name(r), why, sid.c_str(), c.guid.c_str(), lf_info(e).c_str()));
        }

        void condSyncHold(const Trig& T)
        {
            std::set<std::string> gs;
            for (const auto& kv : T.condIn)
                if (!kv.second.views.empty() && !kv.second.guid.empty()) gs.insert(kv.second.guid);
            E->trig_hold_set(gs);
        }

        void condEnter(Trig& T, int v, const std::string& sid)
        {
            const TrigRow* row = condRow(T, sid);
            if (!row || row->guid.empty()) return;
            CondIn& c = T.condIn[sid];
            c.guid = row->guid;
            if (c.views.empty()) c.rc = kTrigUnset;
            if (!c.views.insert(v).second) return;
            log(F("quest.qcond act=enter sid=%s%s in=%d", sid.c_str(), vwho(v).c_str(), static_cast<int>(c.views.size())));
            condSyncHold(T);
            condHold(sid, c);
        }

        void condLeave(Trig& T, int v, const std::string& sid)
        {
            auto it = T.condIn.find(sid);
            if (it == T.condIn.end() || !it->second.views.erase(v)) return;
            log(F("quest.qcond act=leave sid=%s%s in=%d", sid.c_str(), vwho(v).c_str(), static_cast<int>(it->second.views.size())));
            if (it->second.views.empty())
            {
                CondIn c = it->second;
                T.condIn.erase(it);
                condSyncHold(T);
                condRelease(sid, c, "client_left");
            }
        }

        void condTick(Trig& T, double t, int NV)
        {
            if (T.condIn.empty()) return;
            const bool live = fl("qcondtrig", 1) == 1;
            if (live && t - T.condAt < 0.5) return;
            T.condAt = t;
            bool changed = false;
            for (auto it = T.condIn.begin(); it != T.condIn.end();)
            {
                CondIn& c = it->second;
                for (auto v = c.views.begin(); v != c.views.end();)
                {
                    const bool up = *v < NV && (*v == 0 ? E->peer_state() == 1 : E->peer_state_v(*v) == 1);
                    if (live && up)
                    {
                        ++v;
                        continue;
                    }
                    log(F("quest.qcond act=drop why=%s sid=%s%s in=%d", live ? "peer_down" : "flag_off", it->first.c_str(), vwho(*v).c_str(), static_cast<int>(c.views.size()) - 1));
                    v = c.views.erase(v);
                }
                if (c.views.empty())
                {
                    std::string k = it->first;
                    CondIn rel = c;
                    it = T.condIn.erase(it);
                    changed = true;
                    condSyncHold(T);
                    condRelease(k, rel, live ? "peer_down" : "flag_off");
                    continue;
                }
                condHold(it->first, c);
                ++it;
            }
            if (changed) condSyncHold(T);
        }

        struct EvRow
        {
            std::string q, type;
            bool rep = false;
        };
        int g_evLoaded = 0;
        std::map<std::string, EvRow> g_ev;
        bool g_cuApply = false;

        bool copyKind(const std::string& k) { return k == "R" || k == "V" || k == "H"; }

        std::map<std::string, EvRow>* evTab()
        {
            if (g_evLoaded != 0) return g_evLoaded > 0 ? &g_ev : nullptr;
            g_evLoaded = -1;
            std::string text, err;
            std::vector<D1Row> rows;
            if (!E->data("s2u_qevent.tsv", text)) err = "not_found";
            else if (!d1_parse(text, rows, err)) {}
            if (!err.empty())
            {
                log(nola::LogLevel::Warn, "quest.qev_load ok=0 file=s2u_qevent.tsv err=" + lf_q(err));
                return nullptr;
            }
            for (auto& r : rows)
            {
                if (r.key.size() < 2 || r.key[0] != "ev") continue;
                auto w = words(r.v);
                if (w.size() < 3) continue;
                g_ev[r.key[1]] = {w[0], w[1], w[2] == "1"};
            }
            g_evLoaded = 1;
            log(F("quest.qev_load ok=1 count=%d file=s2u_qevent.tsv", static_cast<int>(g_ev.size())));
            return &g_ev;
        }

        const EvRow* evRow(const std::string& sid)
        {
            if (fl("qevent", 0) != 1) return nullptr;
            auto* tab = evTab();
            if (!tab) return nullptr;
            auto it = tab->find(sid);
            return it == tab->end() ? nullptr : &it->second;
        }

        bool haStale(const std::string& sid, int n);
        bool haKnown(const std::string& sid);
        int haCount(const std::string& sid);
        int haRelayN(const std::string& sid);
        bool haEchoEnd(const std::string& sid, double t);
        void haZ(const std::string& sid);

        bool evEcho(Trig& T, const std::string& sid, const std::string& seq, double t)
        {
            const EvRow* r = evRow(sid);
            if (!r) return false;
            auto h = T.hfire.find(sid);
            if (h == T.hfire.end()) return false;
            if (r->rep && t - h->second > fl("trigre", 30)) return false;
            log(F("quest.qev_skip why=host_fired sid=%s seq=%s age_s=%.1f", sid.c_str(), seq.c_str(), t - h->second));
            return true;
        }

        void evCmd(const std::vector<std::string>& w)
        {
            if (fl("qevent", 0) != 1) return;
            if (w.size() < 2)
            {
                log(nola::LogLevel::Warn, "quest.qev_cmd ok=0 why=missing_sid");
                return;
            }
            const std::string& sid = w[1];
            const EvRow* r = evRow(sid);
            if (!r)
            {
                log("quest.qev_skip why=not_listed sid=" + lf_q(sid));
                return;
            }
            Trig& T = trigSt();
            double t = now();
            if (host())
            {
                T.sent[sid] = t;
                T.hfire[sid] = t;
                log(F("quest.qev_fire role=host sid=%s type=%s quest=%s", sid.c_str(), lf_q(r->type).c_str(), lf_q(r->q).c_str()));
                return;
            }
            if (fl("qdmir", 1) == 1 && S.qc)
            {
                auto m = S.qc->mir.find(sid);
                if (m != S.qc->mir.end() && t - m->second <= fl("qcatchgap", 5))
                {
                    S.qc->mir.erase(m);
                    log(F("quest.qev_skip why=catchup_echo sid=%s", sid.c_str()));
                    return;
                }
            }
            if (haEchoEnd(sid, t))
            {
                log(F("quest.qev_skip why=active_set_echo sid=%s", sid.c_str()));
                return;
            }
            auto sv = T.sent.find(sid);
            if (t - (sv == T.sent.end() ? -1000.0 : sv->second) <= fl("trigre", 30))
            {
                log(F("quest.qev_skip why=cooldown sid=%s age_s=%.1f", sid.c_str(), t - sv->second));
                return;
            }
            T.qn += 1;
            T.sent[sid] = t;
            T.out.push_back({sid, t, T.qn, haRelayN(sid)});
            log(F("quest.qev_fire role=client sid=%s seq=%lld type=%s quest=%s", sid.c_str(), T.qn, lf_q(r->type).c_str(), lf_q(r->q).c_str()));
        }

        bool aaCall(const char* fn, const std::string& sid, std::string& e)
        {
            int r = E->aa(fn, sid, e);
            if (r == mgr_missing)
            {
                e = "no_aa_mgr";
                return false;
            }
            return r == call_ok;
        }

        std::string distNode(const std::string& sid) { return sid.substr(0, sid.size() - 9); }

        void distFire(const std::string& sid, DistIn& d, double t)
        {
            d.last = t;
            if (fl("qdisthold", 1) == 1 && E->world_held())
            {
                if (d.rc == kTrigNoUnit) return;
                d.rc = kTrigNoUnit;
                log(nola::LogLevel::Debug, F("quest.qdist act=defer why=world_held node=%s", distNode(sid).c_str()));
                return;
            }
            std::string e;
            const bool ok = aaCall("XEndQuestNodeBySID", distNode(sid), e);
            const int r = ok ? 1 : 0;
            if (r == d.rc) return;
            d.rc = r;
            log(nola::LogLevel::Debug, F("quest.qdist act=end ok=%d node=%s%s", ok ? 1 : 0, distNode(sid).c_str(), ok ? "" : (" err=" + lf_q(e)).c_str()));
        }

        void distEnter(Trig& T, int v, const std::string& sid)
        {
            DistIn& d = T.distIn[sid];
            const bool first = d.views.empty();
            if (!d.views.insert(v).second) return;
            if (first) d.rc = kTrigUnset;
            double rad = 0;
            auto& rows = trigRows(T);
            auto rit = T.bySid.find(sid);
            if (rit != T.bySid.end() && rows[rit->second].dist) rad = rows[rit->second].sx;
            log(nola::LogLevel::Debug, F("quest.qdist act=enter node=%s%s rad_cm=%.0f in=%d", distNode(sid).c_str(), vwho(v).c_str(), rad,
                  static_cast<int>(d.views.size())));
            distFire(sid, d, now());
        }

        void distLeave(Trig& T, int v, const std::string& sid)
        {
            auto it = T.distIn.find(sid);
            if (it == T.distIn.end() || !it->second.views.erase(v)) return;
            log(nola::LogLevel::Debug, F("quest.qdist act=leave node=%s%s in=%d", distNode(sid).c_str(), vwho(v).c_str(), static_cast<int>(it->second.views.size())));
            if (it->second.views.empty()) T.distIn.erase(it);
        }

        void distTick(Trig& T, double t, int NV)
        {
            if (T.distIn.empty()) return;
            const bool live = fl("qdist", 1) == 1;
            if (live && t - T.distAt < 0.5) return;
            T.distAt = t;
            for (auto it = T.distIn.begin(); it != T.distIn.end();)
            {
                DistIn& d = it->second;
                for (auto v = d.views.begin(); v != d.views.end();)
                {
                    const bool up = *v < NV && (*v == 0 ? E->peer_state() == 1 : E->peer_state_v(*v) == 1);
                    if (live && up)
                    {
                        ++v;
                        continue;
                    }
                    log(nola::LogLevel::Debug, F("quest.qdist act=drop why=%s node=%s%s in=%d", live ? "peer_down" : "flag_off", distNode(it->first).c_str(), vwho(*v).c_str(),
                          static_cast<int>(d.views.size()) - 1));
                    v = d.views.erase(v);
                }
                if (d.views.empty())
                {
                    it = T.distIn.erase(it);
                    continue;
                }
                if (t - d.last >= fl("qdistre", 2)) distFire(it->first, d, t);
                ++it;
            }
        }

        bool trigRetryable(int r) { return r == kTrigNoUnit || r == kTrigWrongUnit || r == kTrigNoMgr || r == kTrigNotLoaded; }

        void trigQueued(Trig& T, const TrigPend& p, double t, const std::string& how)
        {
            std::string qid = p.qid;
            if (qid.empty())
            {
                size_t q = p.sid.find("_On");
                if (q == std::string::npos) q = p.sid.find("_Trigger");
                if (q != std::string::npos && q > 0) qid = p.sid.substr(0, q);
            }
            bool queued = false;
            if (!qid.empty())
            {
                queued = true;
                bool dup = false;
                for (auto& x : T.rt) if (x.sid == p.sid) dup = true;
                if (!dup) T.rt.push_back({p.sid, qid, p.who, how, t, p.qn0, p.n0});
            }
            if (!queued && fl("qhact", 1) == 1 && haKnown(p.sid) && !(fl("qrearm", 1) == 1 && haCount(p.sid) != p.n0)) haZ(p.sid);
        }

        void trigPendTick(Trig& T, double t)
        {
            if (T.pend.empty()) return;
            const int maxTries = static_cast<int>(std::max(1.0, fl("qntries", 3)));
            const double gap = std::max(0.1, fl("qnretrygap", 1));
            for (size_t i = 0; i < T.pend.size();)
            {
                TrigPend& p = T.pend[i];
                if (p.sess >= 0 && p.view >= 0 && E->peer_sessions_v(p.view) != p.sess)
                {
                    log(F("quest.qn_retry act=clear why=session_changed sid=%s seq=%s%s", p.sid.c_str(), p.seq.c_str(), p.who.c_str()));
                    T.pend.erase(T.pend.begin() + static_cast<std::ptrdiff_t>(i));
                    continue;
                }
                if (t < p.next) { ++i; continue; }
                std::string e;
                int tr = E->trig_enter(p.guid, 0, e);
                if (tr >= 0)
                {
                    log(F("quest.qn_retry ok=1 rc=%s sid=%s seq=%s%s", trig_rc_name(tr), p.sid.c_str(), p.seq.c_str(), p.who.c_str()));
                    trigQueued(T, p, t, "TriggerManager");
                    T.pend.erase(T.pend.begin() + static_cast<std::ptrdiff_t>(i));
                    continue;
                }
                if (trigRetryable(tr) && p.tries + 1 < maxTries)
                {
                    p.tries += 1;
                    p.tr = tr;
                    p.next = t + gap;
                    log(F("quest.qn_retry ok=0 act=retry rc=%s sid=%s seq=%s%s next_try=%d max=%d wait_s=%.1f",
                          trig_rc_name(tr), p.sid.c_str(), p.seq.c_str(), p.who.c_str(), p.tries + 1, maxTries, gap));
                    ++i;
                    continue;
                }
                if (trigRetryable(tr))
                {
                    // A trigger that never entered the host TriggerManager has no
                    // graph node to end here: p.sid is the trigger event, not a quest
                    // node. The old XEndQuestNodeBySID fallback reported ok=true while
                    // the host graph did not advance, and could end a listener for a
                    // step that never ran (double progression/lost progression).
                    // Leave the graph untouched and let the client copy/recovery own
                    // the presentation; the receipt stays deduped so it cannot loop.
                    log(nola::LogLevel::Warn, F("quest.qn_retry ok=0 act=giveup rc=%s sid=%s seq=%s%s tries=%d",
                                                trig_rc_name(tr), p.sid.c_str(), p.seq.c_str(), p.who.c_str(), p.tries + 1));
                    nola::diag::note("B2|trig|" + p.sid, "retry-giveup-" + std::to_string(tr), t, [&] {
                        return F("quest.qn_retry ok=0 act=giveup rc=%s sid=%s seq=%s view=%d", trig_rc_name(tr), p.sid.c_str(), p.seq.c_str(), p.view);
                    });
                }
                else
                {
                    log(nola::LogLevel::Warn, F("quest.qn_retry ok=0 act=drop rc=%s sid=%s seq=%s%s",
                                                trig_rc_name(tr), p.sid.c_str(), p.seq.c_str(), p.who.c_str()));
                    nola::diag::note("B2|trig|" + p.sid, "retry-terminal-" + std::to_string(tr), t, [&] {
                        return F("quest.qn_retry ok=0 act=drop rc=%s sid=%s seq=%s view=%d", trig_rc_name(tr), p.sid.c_str(), p.seq.c_str(), p.view);
                    });
                }
                T.pend.erase(T.pend.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }

        void trigTick()
        {
            if (fl("ctrig", 1) != 1) return;
            Trig& T = trigSt();
            double t = now();
            const uint64_t epoch = E->localEpoch();
            if (epoch && T.worldEpoch && epoch != T.worldEpoch)
            {
                std::fill(T.insideIdx.begin(), T.insideIdx.end(), 0);
                std::fill(T.condReIdx.begin(), T.condReIdx.end(), 0.0);
                T.out.clear();
                T.sent.clear();
                T.seen.clear();
                T.qseen.clear();
                T.fired.clear();
                T.selfLog.clear();
                T.hfire.clear();
                T.condIn.clear();
                condSyncHold(T);
                T.distIn.clear();
                T.rt.clear();
                T.pend.clear();
                for (auto& r : T.qnRaw) r.clear();
                T.joinWait = false;
                T.nearAt = -100;
                T.nearCondAt = -100;
                T.near.clear();
                T.nearCond.clear();
                T.tickAt = 0;
                T.condAt = -100;
                T.distAt = -100;
                T.dupAt = -1e9;
                T.dupLogAt = -1e9;
                T.dupN = 0;
                T.qnCacheLogAt = -1e9;
                T.qnHits = 0;
                T.qnMisses = 0;
                T.qnMaxB = 0;
                if (nola::diag::enabled())
                    nola::diag::note("B1|epoch", "reset", t, [&] {
                        return F("quest.trig_epoch from=%llu to=%llu qn=%lld rows=%zu",
                                 static_cast<unsigned long long>(T.worldEpoch), static_cast<unsigned long long>(epoch), T.qn, T.rows.size());
                    });
            }
            if (epoch) T.worldEpoch = epoch;
            bool sessCh[4] = {};
            bool sessReset = false;
            const int nvNow = std::min(4, std::max(1, nv()));
            for (int v = 0; v < nvNow; ++v)
            {
                const int sv = E->peer_sessions_v(v);
                if (T.sessV[v] < 0) T.sessV[v] = sv;
                else if (sv != T.sessV[v]) { T.sessV[v] = sv; sessCh[v] = true; sessReset = true; }
            }
            if (sessReset)
            {
                for (int v = 0; v < nvNow; ++v)
                {
                    if (!sessCh[v]) continue;
                    for (auto it = T.condIn.begin(); it != T.condIn.end();)
                    {
                        it->second.views.erase(v);
                        it = it->second.views.empty() ? T.condIn.erase(it) : std::next(it);
                    }
                    for (auto it = T.distIn.begin(); it != T.distIn.end();)
                    {
                        it->second.views.erase(v);
                        it = it->second.views.empty() ? T.distIn.erase(it) : std::next(it);
                    }
                    condSyncHold(T);
                    T.qnRaw[v].clear();
                    T.pend.erase(std::remove_if(T.pend.begin(), T.pend.end(), [v](const TrigPend& p) { return p.view == v; }), T.pend.end());
                    if (nvNow <= 1)
                    {
                        T.qseen.clear();
                        T.rt.clear();
                    }
                    else
                    {
                        const std::string pfx = vpfx(v);
                        for (auto it = T.qseen.begin(); it != T.qseen.end();)
                            if (it->first.size() >= pfx.size() && it->first.compare(0, pfx.size(), pfx) == 0) it = T.qseen.erase(it);
                            else ++it;
                        const std::string who = vwho(v);
                        T.rt.erase(std::remove_if(T.rt.begin(), T.rt.end(), [&who](const TrigRt& r) { return r.who == who; }), T.rt.end());
                    }
                }
                log("quest.qn_reset why=session_changed");
            }
            if (host())
            {
                int NV = nv();
                auto endRt = [&](const TrigRt& r) {
                    if (r.h0 >= 0 && fl("qhact", 1) == 1 && haKnown(r.sid) && !haStale(r.sid, r.h0)) haZ(r.sid);
                };
                for (size_t i = 0; i < T.rt.size();)
                {
                    TrigRt& r = T.rt[i];
                    bool prog = false;
                    for (size_t k = r.n0; k < S.qs.log.size() && !prog; ++k)
                    {
                        const std::string& le = S.qs.log[k].e;
                        if (le.size() > 1 && (le[0] == 'Z' || le[0] == 'H') && le[1] == ',') continue;
                        if (le.find(r.q) != std::string::npos) prog = true;
                    }
                    const bool hOn = r.h0 >= 0 && fl("qhact", 1) == 1 && haKnown(r.sid);
                    if (!prog && hOn && haCount(r.sid) != r.h0) prog = true;
                    if (prog)
                    {
                        log(F("quest.qn_verdict ok=1 sid=%s%s via=%s quest=%s dt_s=%.1f", r.sid.c_str(), r.who.c_str(), r.how.c_str(), r.q.c_str(), t - r.t0));
                        endRt(r);
                        T.rt.erase(T.rt.begin() + static_cast<std::ptrdiff_t>(i));
                        continue;
                    }
                    if (t - r.t0 >= fl("qnrwin", 12))
                    {
                        log(F("quest.qn_verdict ok=0 why=timeout sid=%s%s via=%s quest=%s dt_s=%.0f", r.sid.c_str(), r.who.c_str(), r.how.c_str(), r.q.c_str(), t - r.t0));
                        endRt(r);
                        T.rt.erase(T.rt.begin() + static_cast<std::ptrdiff_t>(i));
                        continue;
                    }
                    if (hOn && fl("qrearm", 1) == 1 && haStale(r.sid, r.h0))
                    {
                        log(F("quest.qn_verdict ok=0 why=listener_stale sid=%s%s via=%s", r.sid.c_str(), r.who.c_str(), r.how.c_str()));
                        T.rt.erase(T.rt.begin() + static_cast<std::ptrdiff_t>(i));
                        continue;
                    }
                    ++i;
                }
                condTick(T, t, NV);
                distTick(T, t, NV);
                for (int v = 0; v < NV; ++v)
                {
                    std::string qn = partv(v, "QN");
                    if (qn == T.qnRaw[v])
                    {
                        ++T.qnHits;
                        continue;
                    }
                    T.qnRaw[v] = qn;
                    ++T.qnMisses;
                    if (qn.size() > T.qnMaxB) T.qnMaxB = qn.size();
                for (auto& ent : gm(qn, '|'))
                {
                    if (ent.size() < 5 || (ent[0] != 'h' && ent[0] != 'c' && ent[0] != 'x') || ent[1] != ',') continue;
                    size_t c2 = ent.find(',', 2);
                    if (c2 == std::string::npos) continue;
                    std::string seq = ent.substr(2, c2 - 2), sid = ent.substr(c2 + 1);
                    if (!all_digits(seq) || sid.empty()) continue;
                    int rn = -1;
                    {
                        size_t at = sid.rfind('@');
                        if (at != std::string::npos && all_digits(std::string_view(sid).substr(at + 1)))
                        {
                            rn = std::atoi(sid.c_str() + at + 1);
                            sid.resize(at);
                            if (sid.empty()) continue;
                        }
                    }
                    if (ent[0] == 'x')
                    {
                        std::string key = vpfx(v) + sid + ":x" + seq;
                        if (!T.qseen.count(key))
                        {
                            T.qseen[key] = t;
                            if (isDist(sid)) distLeave(T, v, sid);
                            else if (fl("qcondtrig", 1) == 1) condLeave(T, v, sid);
                        }
                    }
                    else if (ent[0] == 'c')
                    {
                        std::string key = vpfx(v) + sid + ":" + seq;
                        if (!T.qseen.count(key))
                        {
                            T.qseen[key] = t;
                            if (isDist(sid))
                            {
                                if (fl("qdist", 1) == 1) distEnter(T, v, sid);
                            }
                            else if (fl("qcondtrig", 1) == 1 && sid.find("_CondTrigger") != std::string::npos) condEnter(T, v, sid);
                            else if (fl("qhstale", 1) == 1 && fl("qhact", 1) == 1 && haStale(sid, rn))
                            {
                                S.ha.dropped += 1;
                                log(F("quest.qn_skip why=stale_listener sid=%s seq=%s%s rn=%d dropped=%d", sid.c_str(), seq.c_str(),
                                      vwho(v).c_str(), rn, S.ha.dropped));
                            }
                            else if (E->trig_deny(sid, seq)) T.seen[sid] = t;
                            else if (evEcho(T, sid, seq, t)) T.seen[sid] = t;
                            else if (trSelf(T, sid, seq, t)) T.seen[sid] = t;
                            else
                            {
                                auto sv = T.seen.find(sid);
                                if (t - (sv == T.seen.end() ? -1000.0 : sv->second) > fl("trigre", 30))
                                {
                                    T.seen[sid] = t;
                                    T.fired[sid] = t;
                                    std::string e;
                                    if (on("cjoin", 0) && E->mq_sid(sid)) E->cj_cause(sid);
                                    const int n0 = fl("qhact", 1) == 1 ? haCount(sid) : -1;
                                    const size_t qn0 = S.qs.log.size();
                                    std::string qid, guid;
                                    auto& rows = trigRows(T);
                                    auto rit = T.bySid.find(sid);
                                    if (rit != T.bySid.end()) { qid = rows[rit->second].q; guid = rows[rit->second].guid; }
                                    bool ok = false;
                                    std::string how;
                                    int tr = kTrigNoGuid;
                                    if (fl("qtrigin", 1) == 1 && !guid.empty())
                                    {
                                        how = "TriggerManager";
                                        tr = E->trig_enter(guid, 0, e);
                                        ok = tr >= 0;
                                        log(F("quest.qn_trig ok=%d rc=%s sid=%s seq=%s guid=%s%s%s", ok ? 1 : 0, trig_rc_name(tr), sid.c_str(), seq.c_str(),
                                              guid.c_str(), vwho(v).c_str(), lf_info(e).c_str()));
                                        e.clear();
                                    }
                                    const int maxTries = static_cast<int>(std::max(1.0, fl("qntries", 3)));
                                    const bool retry = !ok && fl("qnretry", 1) == 1 && maxTries > 1 && trigRetryable(tr);
                                    if (!retry && (tr == kTrigNoGuid || tr == kTrigNoNative || tr == kTrigOffThread || tr == kTrigBadBuild || tr == kTrigBadGuid))
                                    {
                                        how = "XEndQuestNodeBySID";
                                        ok = aaCall("XEndQuestNodeBySID", sid, e);
                                        log(F("quest.qn_end ok=%d sid=%s seq=%s%s%s", ok ? 1 : 0, sid.c_str(), seq.c_str(), vwho(v).c_str(),
                                              ok ? "" : (" err=" + lf_q(e)).c_str()));
                                    }
                                    if (!ok && retry)
                                    {
                                        bool have = false;
                                        for (auto& x : T.pend) if (x.view == v && x.sid == sid && x.seq == seq) have = true;
                                        if (!have)
                                        {
                                            TrigPend p;
                                            p.sid = sid;
                                            p.seq = seq;
                                            p.guid = guid;
                                            p.qid = qid;
                                            p.who = vwho(v);
                                            p.view = v;
                                            p.sess = E->peer_sessions_v(v);
                                            p.tr = tr;
                                            p.n0 = n0;
                                            p.qn0 = qn0;
                                            p.next = t + std::max(0.1, fl("qnretrygap", 1));
                                            p.tries = 1;
                                            T.pend.push_back(p);
                                            log(F("quest.qn_retry act=queue rc=%s sid=%s seq=%s view=%d%s max=%d wait_s=%.1f",
                                                  trig_rc_name(tr), sid.c_str(), seq.c_str(), v, vwho(v).c_str(),
                                                  static_cast<int>(std::max(1.0, fl("qntries", 3))), std::max(0.1, fl("qnretrygap", 1))));
                                            nola::diag::note("B2|trig|" + sid, "retry-" + std::to_string(tr), t, [&] {
                                                return F("quest.qn_retry act=queue rc=%s sid=%s seq=%s view=%d", trig_rc_name(tr), sid.c_str(), seq.c_str(), v);
                                            });
                                        }
                                    }
                                    else
                                    {
                                        bool queued = false;
                                        if (ok)
                                        {
                                            if (qid.empty())
                                            {
                                                size_t p = sid.find("_On");
                                                if (p == std::string::npos) p = sid.find("_Trigger");
                                                if (p != std::string::npos && p > 0) qid = sid.substr(0, p);
                                            }
                                            if (!qid.empty())
                                            {
                                                queued = true;
                                                bool dup = false;
                                                for (auto& x : T.rt) if (x.sid == sid) dup = true;
                                                if (!dup) T.rt.push_back({sid, qid, vwho(v), how, t, qn0, n0});
                                            }
                                        }
                                        if (!queued && ok && fl("qhact", 1) == 1 && haKnown(sid) && !(fl("qrearm", 1) == 1 && haCount(sid) != n0)) haZ(sid);
                                        if (!ok)
                                            nola::diag::note("B2|trig|" + sid, "fail-" + std::to_string(tr), t, [&] {
                                                return F("quest.qn_fail rc=%s sid=%s seq=%s view=%d path=%s", trig_rc_name(tr), sid.c_str(), seq.c_str(), v,
                                                         how.empty() ? "none" : how.c_str());
                                            });
                                    }
                                }
                                else if (NV > 1)
                                {
                                    if (t - T.dupLogAt >= 10.0)
                                    {
                                        T.dupLogAt = t;
                                        log(F("quest.qn_skip why=cooldown sid=%s seq=%s%s age_s=%.1f", sid.c_str(), seq.c_str(), vwho(v).c_str(),
                                              t - sv->second));
                                    }
                                }
                            }
                        }
                        else
                        {
                            // Receipt dedupe is separate from entry success: the bounded
                            // retry queue owns retries, so retransmits are dropped here.
                            // Rate-limit the diagnostic so a repeating sender cannot flood it.
                            T.dupN++;
                            if (t - T.dupAt >= 10.0)
                            {
                                T.dupAt = t;
                                const long long n = T.dupN;
                                T.dupN = 0;
                                nola::diag::note("B2|qseen", "dup", t, [&] {
                                    return F("quest.qn_dup sid=%s seq=%s view=%d count=%lld", sid.c_str(), seq.c_str(), v, n);
                                });
                            }
                        }
                    }
                    else
                        log(F("quest.qn_skip why=host_echo sid=%s seq=%s%s", sid.c_str(), seq.c_str(), vwho(v).c_str()));
                }
                }
                if (nola::diag::enabled() && t - T.qnCacheLogAt >= 60.0 && (T.qnHits || T.qnMisses))
                {
                    T.qnCacheLogAt = t;
                    log(nola::LogLevel::Debug, F("quest.qn_cache hits=%llu misses=%llu max_b=%zu views=%d",
                                                 T.qnHits, T.qnMisses, T.qnMaxB, NV));
                    T.qnHits = 0;
                    T.qnMisses = 0;
                    T.qnMaxB = 0;
                }
                trigPendTick(T, t);
                if (fl("lead", 0) != 1) return;
            }
            if (fl("qnsrc", 0) != 0) return;
            if (t - T.tickAt < 0.5) return;
            T.tickAt = t;
            Id pw = E->pawn();
            if (!pw) return;
            if (!host() && fl("trigjoin", 1) == 1 && E->join_pending())
            {
                if (!T.joinWait)
                {
                    T.joinWait = true;
                    log("quest.trig_wait why=join_pending");
                }
                return;
            }
            if (T.joinWait)
            {
                T.joinWait = false;
                T.nearAt = -1e9;
                T.nearCondAt = -1e9;
                log("quest.trig_ready why=join_done");
            }
            V3 q;
            if (!E->pos(pw, q)) return;
            double margin = fl("trigmargin", 150);
            double tn = fl("trignear", 40000);
            auto& rows = trigRows(T);
            if (t - T.nearAt > 5)
            {
                T.nearAt = t;
                T.near.clear();
                const double r2 = tn * tn;
                for (size_t i : T.normRows)
                {
                    const TrigRow& rw = rows[i];
                    const double dx = rw.x - q.x, dy = rw.y - q.y;
                    if (dx * dx + dy * dy < r2) T.near.push_back(i);
                }
            }
            const double moveLim = std::min(5000.0, 0.25 * tn);
            const double mdx = q.x - T.nearCondPos.x, mdy = q.y - T.nearCondPos.y;
            if (t - T.nearCondAt > 5 || mdx * mdx + mdy * mdy > moveLim * moveLim)
            {
                T.nearCondAt = t;
                T.nearCondPos = q;
                T.nearCond.clear();
                const bool condOn = fl("qcondtrig", 1) == 1;
                const bool distOn = !host() && fl("qdist", 1) == 1;
                for (size_t i : T.condRows)
                {
                    const TrigRow& rw = rows[i];
                    const double dx = rw.x - q.x, dy = rw.y - q.y;
                    const double d2 = dx * dx + dy * dy;
                    if (rw.dist)
                    {
                        if (distOn)
                        {
                            const double lim = tn + rw.bound;
                            if (T.insideIdx[i] || d2 <= lim * lim) T.nearCond.push_back(i);
                        }
                        else if (!host())
                        {
                            if (T.insideIdx[i])
                            {
                                T.insideIdx[i] = 0;
                                T.qn += 1;
                                T.out.push_back({rw.sid, t, T.qn, -1, true});
                            }
                        }
                    }
                    else if (condOn)
                    {
                        const double lim = tn + rw.bound + 2.0 * margin;
                        if (T.insideIdx[i] || d2 <= lim * lim) T.nearCond.push_back(i);
                    }
                }
            }
            auto evalNear = [&](const std::vector<size_t>& list) {
                for (size_t idx : list)
                {
                    const TrigRow& r = T.rows[idx];
                    bool inside = trigInside(r, q, margin);
                    const bool was = T.insideIdx[idx] != 0;
                    if (r.cond)
                    {
                        if (inside != was)
                        {
                            T.qn += 1;
                            T.condReIdx[idx] = t;
                            if (!host()) T.out.push_back({r.sid, t, T.qn, -1, !inside});
                            log(nola::LogLevel::Debug, F("quest.trig_cond act=%s sid=%s quest=%s", inside ? "enter" : "leave", r.sid.c_str(), r.q.c_str()));
                        }
                        else if (inside && !host() && t - T.condReIdx[idx] >= fl("qcondre", 5))
                        {
                            T.qn += 1;
                            T.condReIdx[idx] = t;
                            T.out.push_back({r.sid, t, T.qn, -1, false});
                        }
                    }
                    else if (inside && !was)
                    {
                        auto sv = T.sent.find(r.sid);
                        if (t - (sv == T.sent.end() ? -1000.0 : sv->second) > fl("trigre", 30))
                        {
                            T.qn += 1;
                            T.sent[r.sid] = t;
                            if (!host()) T.out.push_back({r.sid, t, T.qn});
                            if (!trLate(T, r.sid, t))
                            {
                                try { E->trig_entered(r.sid, r.x, r.y, r.z); } catch (...) {}
                            }
                            log(F("quest.trig_enter sid=%s quest=%s dist_cm=%.0f", r.sid.c_str(), r.q.c_str(),
                                  std::sqrt((r.x - q.x) * (r.x - q.x) + (r.y - q.y) * (r.y - q.y))));
                        }
                    }
                    T.insideIdx[idx] = inside ? 1 : 0;
                }
            };
            evalNear(T.near);
            evalNear(T.nearCond);
        }

        std::string trigOut()
        {
            if (!S.trig || host()) return "";
            Trig& T = *S.trig;
            double t = now();
            double hold = fl("qnkeep", 1) == 1 ? std::max(3.0, fl("peersilent", 10) + 2) : 3.0;
            std::vector<TrigOut> keep;
            for (auto& e : T.out)
                if (t - e.at < hold) keep.push_back(e);
            T.out = keep;
            if (keep.empty()) return "";
            if (fl("qrelay", 1) != 1) return "";
            std::vector<std::string> q;
            for (auto& e : keep)
                q.push_back(e.leave ? F("x,%lld,%s", e.seq, e.sid.c_str()) : e.n >= 0 ? F("c,%lld,%s@%d", e.seq, e.sid.c_str(), e.n) : F("c,%lld,%s", e.seq, e.sid.c_str()));
            return "#QN:" + join(q, "|");
        }

        void qlogLoad();

        Qd& qdSt()
        {
            if (!S.qd)
            {
                S.qd.emplace();
                S.qd->logAt = now();
            }
            return *S.qd;
        }

        std::string qdJ()
        {
            if (fl("qdivj", 0) != 1) return "-";
            int c[4] = {0, 0, 0, 0};
            if (!E->journal(c)) return "-";
            return F("%d.%d.%d.%d", c[0], c[1], c[2], c[3]);
        }

        std::string qdQuest(const std::string& sid)
        {
            Qd& D = qdSt();
            if (!D.qmapSet)
            {
                D.qmapSet = true;
                if (S.trig)
                {
                    for (auto& r : trigRows(*S.trig)) D.qmap[r.sid] = r.q;
                }
                else
                {
                    std::vector<TrigRow> tmp;
                    trigLoad(tmp);
                    for (auto& r : tmp) D.qmap[r.sid] = r.q;
                }
            }
            auto it = D.qmap.find(sid);
            if (it != D.qmap.end()) return it->second;
            if (const EvRow* er = evRow(sid)) return er->q;
            size_t p = sid.find("_OnTrigger");
            if (p != std::string::npos) return sid.substr(0, p);
            size_t u = sid.find('_');
            if (u != 0)
            {
                if (u == std::string::npos) return sid;
                return sid.substr(0, u);
            }
            return sid;
        }

        size_t qdN0(Qd& D, double stepT, size_t n)
        {
            size_t v = D.hist.empty() ? n : D.hist[0].n;
            for (auto& h : D.hist)
            {
                if (h.at <= stepT) v = h.n;
                else break;
            }
            return v;
        }

        bool qdConf(const std::string& q, std::optional<size_t> n0, std::string& ev)
        {
            auto& L = S.qs.log;
            std::string pre = q + "_";
            for (size_t i = (n0 ? *n0 : L.size()) + 1; i <= L.size(); ++i)
            {
                const std::string& e = L[i - 1].e;
                auto f = gm(e, ',');
                std::optional<std::string> sid;
                bool jg = !f.empty() && (f[0] == "J" || f[0] == "G");
                if (jg && f.size() >= 5) sid = f[4];
                else if (f.size() >= 2) sid = f[1];
                if ((!f.empty() && f[0] == "J" && f.size() >= 2 && f[1] == q) || (sid && starts(*sid, pre)))
                {
                    ev = e;
                    return true;
                }
            }
            return false;
        }

        bool qdOpen(const Qd& D, int v)
        {
            if (fl("qdroll1", 1) != 1 || v < 0 || v >= 4) return false;
            return (v == 0 ? D.rn : D.vrn[(size_t)v]) > D.ack[(size_t)v];
        }

        void qdRollV(Qd& D, const std::string& sid, const std::set<int>& views, const std::string& q, const std::string& ev)
        {
            std::vector<std::string> who;
            for (int v : views)
            {
                if (v < 0 || v >= 4 || D.wonV[sid].count(v)) continue;
                D.wonV[sid].insert(v);
                if (qdOpen(D, v)) continue;
                if (v == 0)
                {
                    D.rn += 1;
                    D.rsid = sid;
                }
                else
                {
                    D.vrn[(size_t)v] += 1;
                    D.vrsid[(size_t)v] = sid;
                }
                who.push_back(F("%d:#%lld", E->view_pid(v), v == 0 ? D.rn : D.vrn[(size_t)v]));
            }
            if (who.empty()) return;
            log(F("quest.qdiv act=host_win sid=%s quest=%s why=%s targets=%s", sid.c_str(), q.c_str(), lf_q(ev).c_str(), lf_q(join(who, ",")).c_str()));
        }

        void qdFix(Qd& D, const std::string& sid, QdPend p, double t)
        {
            bool test = starts(sid, "S2QDIVTEST_");
            bool conf;
            std::string ev;
            if (test)
            {
                conf = starts(sid, "S2QDIVTEST_C");
                ev = "test_s1";
            }
            else
            {
                conf = qdConf(p.q, p.n0, ev);
                if (!conf) ev = "nil";
            }
            D.done[sid] = p.stepT;
            D.pend.erase(sid);
            if (!conf)
            {
                bool ok = true;
                std::string e = "test_s1_skip";
                if (!test)
                {
                    if (S.trig)
                    {
                        S.trig->seen[sid] = t;
                        S.trig->fired[sid] = t;
                    }
                    if (on("cjoin", 0) && E->mq_sid(sid)) E->cj_cause(sid);
                    e.clear();
                    ok = aaCall("XEndQuestNodeBySID", sid, e);
                }
                if (ok)
                {
                    D.rep[sid] = t;
                    D.nrep += 1;
                    log(F("quest.qdiv act=repair ok=1 sid=%s quest=%s age_s=%.0f%s", sid.c_str(), p.q.c_str(),
                          t - p.stepT, test ? (" why=" + e).c_str() : ""));
                    return;
                }
                ev = "repeat_failed:" + e;
            }
            if (fl("qdivroll", 1) != 1)
            {
                log(F("quest.qdiv act=log_only why=qdivroll_off sid=%s quest=%s ev=%s", sid.c_str(), p.q.c_str(), lf_q(ev).c_str()));
                return;
            }
            if (nv() > 1)
            {
                D.nroll += 1;
                qdRollV(D, sid, p.views, p.q, ev);
                return;
            }
            D.rn += 1;
            D.rsid = sid;
            D.nroll += 1;
            log(F("quest.qdiv act=host_win sid=%s quest=%s rn=%lld ev=%s", sid.c_str(), p.q.c_str(), D.rn, lf_q(ev).c_str()));
        }

        void qdHost(Qd& D, double t)
        {
            auto& L = S.qs.log;
            if (t - (D.histAt ? *D.histAt : -1e9) >= 5)
            {
                D.histAt = t;
                D.hist.push_back({t, L.size()});
                while (D.hist.size() >= 2 && t - D.hist[0].at > fl("qdivkeep", 600) + 60) D.hist.erase(D.hist.begin());
            }
            int NV = nv();
            struct Cand
            {
                std::string sid;
                double age = 0;
                int v = 0;
            };
            std::vector<Cand> cand;
            std::map<std::string, std::set<int>> seenV;
            bool any = false;
            for (int v = 0; v < NV; ++v)
            {
                std::string s;
                if (!has_partv(v, "QD", s) || !starts(s, "c,"))
                {
                    if (v == 0) D.peerJ.reset();
                    continue;
                }
                any = true;
                size_t sc = s.find(';');
                std::string head = sc == std::string::npos ? s : s.substr(0, sc);
                std::string list = sc == std::string::npos ? std::string() : s.substr(sc + 1);
                if (v == 0)
                {
                    std::string r = head.substr(2);
                    size_t c = r.find(',');
                    D.peerJ = c == std::string::npos ? r : r.substr(0, c);
                }
                auto hp = split_keep(head, ',');
                if (v < 4 && hp.size() >= 3 && all_digits(hp[2])) D.ack[(size_t)v] = std::atoll(hp[2].c_str());
                for (auto& ent : gm(list, '|'))
                {
                    size_t c = ent.rfind(':');
                    if (c == std::string::npos || c == 0) continue;
                    std::string sid = ent.substr(0, c), ages = ent.substr(c + 1);
                    if (!all_digits(ages)) continue;
                    seenV[sid].insert(v);
                    cand.push_back({sid, std::atof(ages.c_str()), v});
                }
            }
            if (!any)
            {
                D.peerJ.reset();
                D.peer = false;
                return;
            }
            D.peer = true;
            bool lead = E->lead_mine();
            std::vector<std::string> fix;
            for (auto& cd : cand)
            {
                const std::string& sid = cd.sid;
                double age = cd.age;
                double stepT = t - age;
                double cov = -1e9;
                if (S.trig)
                {
                    auto f = S.trig->fired.find(sid);
                    if (f != S.trig->fired.end()) cov = std::max(cov, f->second);
                    auto se = S.trig->sent.find(sid);
                    if (se != S.trig->sent.end()) cov = std::max(cov, se->second);
                }
                auto rp = D.rep.find(sid);
                if (rp != D.rep.end()) cov = std::max(cov, rp->second);
                auto dn = D.done.find(sid);
                bool own = false;
                if (S.trig && fl("qdmir", 1) == 1)
                {
                    auto h = S.trig->hfire.find(sid);
                    const EvRow* er = h != S.trig->hfire.end() ? evRow(sid) : nullptr;
                    own = er && (!er->rep || stepT - h->second <= fl("trigre", 30));
                }
                if (qdOpen(D, cd.v))
                {
                    auto pi = D.pend.find(sid);
                    if (pi != D.pend.end())
                    {
                        pi->second.views.erase(cd.v);
                        if (pi->second.views.empty()) D.pend.erase(pi);
                    }
                    continue;
                }
                if (own || cov >= stepT - fl("trigre", 30) || (dn != D.done.end() && dn->second >= stepT - 15))
                {
                    auto wv = D.wonV.find(sid);
                    if (NV > 1 && wv != D.wonV.end() && !wv->second.count(cd.v) && age >= fl("qdivm", 20)) qdRollV(D, sid, {cd.v}, qdQuest(sid), "host_already_won");
                    D.pend.erase(sid);
                }
                else if (age >= fl("qdivm", 20))
                {
                    auto pi = D.pend.find(sid);
                    if (pi == D.pend.end())
                    {
                        QdPend p;
                        p.first = t;
                        p.stepT = stepT;
                        p.n0 = qdN0(D, stepT, L.size());
                        p.q = qdQuest(sid);
                        pi = D.pend.emplace(sid, p).first;
                        log(F("quest.qdiv act=detect sid=%s quest=%s age_s=%d%s", sid.c_str(), pi->second.q.c_str(), static_cast<int>(age),
                              vwho(cd.v).c_str()));
                    }
                    pi->second.views.insert(cd.v);
                    if (fl("lead", 0) != 1) pi->second.why = "lead_off";
                    else if (lead) pi->second.why = "host_leads";
                    else if (NV == 1) qdFix(D, sid, pi->second, t);
                    else if (std::find(fix.begin(), fix.end(), sid) == fix.end()) fix.push_back(sid);
                }
            }
            for (auto& sid : fix)
            {
                auto pi = D.pend.find(sid);
                if (pi != D.pend.end()) qdFix(D, sid, pi->second, t);
            }
            for (auto it = D.pend.begin(); it != D.pend.end();)
            {
                auto sv = seenV.find(it->first);
                if (sv == seenV.end()) it = D.pend.erase(it);
                else
                {
                    if (NV > 1)
                    {
                        std::set<int> keep;
                        for (int v : it->second.views)
                            if (sv->second.count(v)) keep.insert(v);
                        it->second.views = keep;
                    }
                    ++it;
                }
            }
        }

        void qdRoll(Qd& D, double t)
        {
            if (!D.roll) return;
            QdRoll& R = *D.roll;
            std::string sid = R.sid;
            if (starts(sid, "S2QDIVTEST_"))
            {
                D.roll.reset();
                log("quest.qdiv act=roll_test sid=" + lf_q(sid));
                return;
            }
            if (fl("qdivroll", 1) != 1 || fl("n7", 0) != 1 || fl("csave", 0) != 1 || fl("qrollback", 0) != 1)
            {
                D.roll.reset();
                log("quest.qdiv act=roll_skip why=flags_off sid=" + lf_q(sid));
                return;
            }
            double gap = fl("qdivgap", 90);
            if (t < D.rollAt + gap)
            {
                if (!R.held)
                {
                    R.held = true;
                    log(F("quest.qdiv act=roll_hold sid=%s rn=%lld dt_s=%.0f gap_s=%.0f", sid.c_str(), R.rn, t - D.rollAt, gap));
                }
                R.at = t;
                return;
            }
            if (!E->n7_idle() || SQ().rbWait)
            {
                if (t - R.at > 120)
                {
                    D.roll.reset();
                    log("quest.qdiv act=roll_giveup why=n7_busy sid=" + lf_q(sid));
                }
                return;
            }
            if (!R.said)
            {
                R.said = true;
                log(F("quest.qdiv act=roll_start sid=%s rn=%lld", sid.c_str(), R.rn));
            }
            double at = R.at;
            E->n7_follow();
            if (!E->n7_idle()) { D.roll.reset(); D.rollAt = t; }
            else if (t - at > 120)
            {
                D.roll.reset();
                log("quest.qdiv act=roll_giveup why=timeout sid=" + lf_q(sid));
            }
        }

        void qdClient(Qd& D, double t)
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
                if (okp && p.size() == 5 && !p[4].empty() && !all_digits(p[4])) okp = false;
                if (okp)
                {
                    D.peerJ = p[1];
                    rn = std::atoll(p[2].c_str());
                    rsid = p[3];
                    hr = p.size() == 5 ? p[4] : std::string();
                }
                else D.peerJ.reset();
                if (!hr.empty()) D.hrep = std::atoll(hr.c_str());
                else D.hrep.reset();
                D.hpend.clear();
                for (auto& sid : gm(list, '|')) D.hpend.insert(sid);
                int sess = E->peer_sessions();
                if (rn && (!D.hsess || *D.hsess != sess))
                {
                    D.hsess = sess;
                    D.rnDone = *rn;
                }
                else if (rn && *rn < D.rnDone) D.rnDone = *rn;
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
                        log(F("quest.qdiv act=drop_steps why=rollback rn=%lld count=%d", *rn,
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
            if (D.roll) qdRoll(D, t);
            Id pw = E->pawn();
            if (pw && pw != D.pawnAt)
            {
                if (D.pawnAt && S.trig && fl("qdroll1", 1) == 1)
                {
                    int n = 0;
                    for (auto it = S.trig->sent.begin(); it != S.trig->sent.end();)
                    {
                        if (it->second < t) { it = S.trig->sent.erase(it); ++n; }
                        else ++it;
                    }
                    if (n > 0)
                    {
                        D.ndrop += n;
                        log(F("quest.qdiv act=drop_steps why=new_pawn count=%d", n));
                    }
                }
                D.pawnAt = pw;
            }
            bool hold = false;
            double young = fl("qdivm", 20) + 15;
            if (S.trig)
            {
                for (auto& [sid, at] : S.trig->sent)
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
                auto& Q = SQ();
                Q.csNext = std::max(Q.csNextSet ? Q.csNext : 0.0, t + 2);
                Q.csNextSet = true;
            }
            D.hold = hold;
        }

        void qdBuild(Qd& D, double t)
        {
            std::string j = qdJ();
            D.myJ = j;
            if (host())
            {
                int NV = nv();
                if (NV > 1)
                {
                    for (int v = 0; v < NV; ++v)
                    {
                        std::vector<std::string> p;
                        for (auto& [sid, x] : D.pend)
                            if (x.views.count(v)) p.push_back(sid);
                        std::sort(p.begin(), p.end());
                        std::string o = F("#QD:h,%s,%lld,%s,%d;%s", j.c_str(), v == 0 ? D.rn : D.vrn[(size_t)v], v == 0 ? D.rsid.c_str() : D.vrsid[(size_t)v].c_str(), D.nrep,
                                          join(p, "|").c_str());
                        if (v == 0) D.out = o;
                        else D.vout[(size_t)v] = o;
                    }
                }
                else
                {
                    std::vector<std::string> p;
                    for (auto& [sid, x] : D.pend) p.push_back(sid);
                    std::sort(p.begin(), p.end());
                    D.out = F("#QD:h,%s,%lld,%s,%d;%s", j.c_str(), D.rn, D.rsid.c_str(), D.nrep, join(p, "|").c_str());
                }
            }
            else
            {
                struct A
                {
                    std::string sid;
                    double age;
                };
                std::vector<A> arr;
                if (S.trig)
                {
                    for (auto& [sid, at] : S.trig->sent)
                    {
                        double age = t - at;
                        if (age >= 0 && age <= fl("qdivkeep", 600)) arr.push_back({sid, age});
                    }
                }
                std::stable_sort(arr.begin(), arr.end(), [](const A& a, const A& b) { return a.age < b.age; });
                std::vector<std::string> v;
                size_t lim = static_cast<size_t>(std::max(0.0, fl("qdivn", 12)));
                for (size_t i = 0; i < arr.size() && i < lim; ++i) v.push_back(F("%s:%d", arr[i].sid.c_str(), static_cast<int>(std::floor(arr[i].age))));
                D.out = F("#QD:c,%s,%lld;%s", j.c_str(), D.rnDone, join(v, "|").c_str());
            }
            D.outAt = t;
        }

        uint32_t qcHash(std::string_view s)
        {
            uint32_t h = 5381;
            for (unsigned char c : s) h = h * 33u + c;
            return h;
        }

        Qc& qcSt()
        {
            if (!S.qc) S.qc.emplace();
            return *S.qc;
        }

        bool qcTab(Qc& C)
        {
            if (C.loaded != 0) return C.loaded > 0;
            C.loaded = -1;
            std::string text;
            if (!E->data("s2u_qcatch.tsv", text))
            {
                log(nola::LogLevel::Warn, "quest.qcatch_load ok=0 why=not_found file=s2u_qcatch.tsv");
                return false;
            }
            for (auto& ln : lines(text))
            {
                auto c = split_keep(ln, '\t');
                if (c.size() < 3 || c[0].empty()) continue;
                QcRow r;
                r.q = c[1];
                if (c[2] != "-") r.nodes = words(c[2]);
                r.add = c.size() > 3 && c[3] == "A";
                if (c.size() > 4 && c[4] != "-")
                    for (auto& w : words(c[4]))
                    {
                        size_t e = w.find('='), k = w.rfind(':');
                        if (e == std::string::npos || k == std::string::npos || k < e) continue;
                        r.item[w.substr(0, e)] = {w.substr(e + 1, k - e - 1), std::max(1, std::atoi(w.c_str() + k + 1))};
                    }
                if (r.nodes.empty() && !r.add) continue;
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

        void qcReach(const std::string& sid)
        {
            if (fl("qcatch", 1) != 1) return;
            qcSt().own[sid] = now();
        }

        bool qcPeerUp(int v) { return v == 0 ? E->peer_state() == 1 : E->peer_state_v(v) == 1; }

        void qcPeer(Qc& C, int v, const std::string& s, double t)
        {
            std::map<std::string, double> nw;
            auto& old = C.peer[static_cast<size_t>(v)];
            size_t sc = s.find(';');
            std::string list = sc == std::string::npos ? std::string() : s.substr(sc + 1);
            for (auto& ent : gm(list, '|'))
            {
                size_t c = ent.find(':');
                if (c != 8) continue;
                std::string h = ent.substr(0, c), a = ent.substr(c + 1);
                bool hex = all_digits(a);
                for (char ch : h)
                    if (!std::isxdigit(static_cast<unsigned char>(ch))) hex = false;
                if (!hex) continue;
                auto it = C.byH.find(static_cast<uint32_t>(std::strtoul(h.c_str(), nullptr, 16)));
                if (it == C.byH.end()) continue;
                double tp = t - std::atof(a.c_str());
                auto o = old.find(it->second);
                if (o != old.end() && std::fabs(o->second - tp) <= 3) tp = o->second;
                nw[it->second] = tp;
            }
            old = std::move(nw);
        }

        void qcBuild(Qc& C, double t)
        {
            struct A
            {
                const std::string* sid;
                double age;
            };
            std::vector<A> arr;
            double keep = fl("qcatchkeep", 600);
            for (auto& [sid, at] : C.own)
            {
                double age = t - at;
                if (age >= 0 && age <= keep && C.tab.count(sid)) arr.push_back({&sid, age});
            }
            std::stable_sort(arr.begin(), arr.end(), [](const A& a, const A& b) { return a.age < b.age; });
            std::vector<std::string> v;
            size_t lim = static_cast<size_t>(std::max(0.0, fl("qcatchn", 32)));
            for (size_t i = 0; i < arr.size() && i < lim; ++i) v.push_back(F("%08x:%d", qcHash(*arr[i].sid), static_cast<int>(std::floor(arr[i].age))));
            C.out = F("#QF:%d;%s", static_cast<int>(v.size()), join(v, "|").c_str());
            C.outAt = t;
        }

        bool qcHeld(const std::string& sid)
        {
            if (!S.qd) return false;
            if (host()) return S.qd->pend.count(sid) > 0 || S.qd->wonV.count(sid) > 0;
            return S.qd->roll.has_value();
        }

        bool qcSynced(const Qc& C, const std::string& sid, double tp)
        {
            double keep = fl("qcatchkeep", 600);
            auto o = C.own.find(sid);
            if (o != C.own.end() && o->second >= tp - keep) return true;
            auto d = C.done.find(sid);
            return d != C.done.end() && tp <= d->second + keep;
        }

        void qcEnd(Qc& C, bool ok, double t, const std::string& why)
        {
            QcEp P = *C.cur;
            C.cur.reset();
            C.done[P.sid] = P.tp;
            auto it = C.tab.find(P.sid);
            std::string q = it != C.tab.end() ? it->second.q : std::string("?");
            std::string ns = it != C.tab.end() ? join(it->second.nodes, ",") : std::string("-");
            if (ok) C.nok += 1;
            else C.nmiss += 1;
            log(F("quest.qcatch ok=%d why=%s role=%s sid=%s quest=%s%s age_s=%.0f rounds=%d nodes=%s item_held=%d item_add=%d",
                  ok ? 1 : 0, ok ? "caught_up" : lf_q(why).c_str(), host() ? "host" : "client",
                  P.sid.c_str(), q.c_str(), vwho(P.v).c_str(), t - P.tp, P.rounds,
                  ns.empty() ? "-" : lf_q(ns).c_str(), P.iheld, P.added ? 1 : 0));
        }

        bool qcItemWait(const QcRow& R, const std::string& n, QcEp& P, double t)
        {
            auto f = R.item.find(n);
            if (f == R.item.end() || fl("qcatchitem", 30) <= 0) return false;
            Id pw = E->pawn();
            if (!pw || E->count(pw, f->second.first) >= f->second.second) return false;
            if (t - P.first >= fl("qcatchitem", 30)) return false;
            if (!P.iw.count(n))
            {
                P.iw.insert(n);
                P.iheld += 1;
                qcSt().nitem += 1;
            }
            return true;
        }

        bool qcBusy(Qc& C)
        {
            std::string why;
            if (!E->busy(why))
            {
                C.busy.clear();
                return false;
            }
            if (C.busy.empty()) C.ndefer += 1;
            C.busy = why.empty() ? std::string("busy") : why;
            return true;
        }

        void qcRound(Qc& C, double t)
        {
            QcEp& P = *C.cur;
            auto o = C.own.find(P.sid);
            if (o != C.own.end() && o->second >= P.first - 1)
            {
                qcEnd(C, true, t, "");
                return;
            }
            if (t - P.last < fl("qcatchgap", 5)) return;
            auto it = C.tab.find(P.sid);
            if (it == C.tab.end())
            {
                qcEnd(C, false, t, "not_listed");
                return;
            }
            const QcRow& R = it->second;
            int tries = static_cast<int>(fl("qcatchtry", 3));
            bool iw = false;
            for (auto& n : R.nodes)
                if (qcItemWait(R, n, P, t)) iw = true;
            bool last = false;
            if (P.rounds >= tries || R.nodes.empty())
            {
                if (iw) return;
                if (P.iheld > 0 && !P.flush) last = true;
                else if (R.add && !P.added && fl("qcatchs2c", 1) == 1 && C.s2c.count(P.sid) && C.s2c[P.sid] >= P.tp - 30)
                {
                    qcEnd(C, false, t, "itemadd_ran_s2c");
                    return;
                }
                else if (R.add && !P.added && fl("qcatchadd", 1) == 1)
                {
                    if (qcBusy(C)) return;
                    std::string e;
                    P.added = true;
                    P.last = t;
                    if (aaCall("XStartQuestNodeBySID", P.sid, e)) C.nadd += 1;
                    else P.err = e;
                    return;
                }
                else
                {
                    qcEnd(C, false, t, P.added ? (P.err.empty() ? std::string("itemadd_no_effect") : "itemadd_failed:" + P.err)
                                       : P.ok == 0 ? "call_failed:" + P.err : std::string("no_active_node"));
                    return;
                }
            }
            if (qcBusy(C)) return;
            if (last) P.flush = true;
            else P.rounds += 1;
            P.last = t;
            for (auto& n : R.nodes)
            {
                if (!last && qcItemWait(R, n, P, t)) continue;
                std::string e;
                if (P.rounds == 1 && host() && on("cjoin", 0) && E->mq_sid(n)) E->cj_cause(n);
                if (!host() && fl("qdmir", 1) == 1) C.mir[n] = t;
                if (aaCall("XEndQuestNodeBySID", n, e))
                {
                    P.ok += 1;
                    if (host() && S.trig) S.trig->fired[n] = t;
                }
                else P.err = e;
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
            Qc& C = qcSt();
            double t = now();
            Id pw = E->pawn();
            if (!pw && C.goneAt < 0) C.goneAt = t;
            if (pw && pw != C.pawnAt)
            {
                if (C.cur) qcEnd(C, false, t, "reloaded");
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
            if (pw) C.goneAt = -1;
            int NV = host() ? nv() : 1;
            bool up = false;
            for (int v = 0; v < NV; ++v)
            {
                if (!qcPeerUp(v))
                {
                    C.peer[static_cast<size_t>(v)].clear();
                    if (C.cur && C.cur->v == v) qcEnd(C, false, t, "peer_left");
                    continue;
                }
                up = true;
                std::string s;
                if (has_partv(v, "QF", s) && qcTab(C)) qcPeer(C, v, s, t);
            }
            if (!up)
            {
                C.out.clear();
                C.busy.clear();
                return;
            }
            if (!qcTab(C)) return;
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
                for (auto& [sid, tp] : C.peer[static_cast<size_t>(v)])
                {
                    if (tp < C.loadAt || t - tp < wait || qcSynced(C, sid, tp) || qcHeld(sid)) continue;
                    if (!host())
                    {
                        auto r = C.tab.find(sid);
                        if (r != C.tab.end() && E->quest_muted(r->second.q))
                        {
                            if (C.hostOnly.insert(sid).second)
                                log(F("quest.qcatch_skip why=host_only sid=%s quest=%s", sid.c_str(),
                                      r->second.q.c_str()));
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
            if (qcBusy(C)) return;
            best->first = t;
            C.cur = best;
            qcRound(C, t);
        }

        std::string qcOut()
        {
            if (fl("qcatch", 1) != 1 || !S.qc || now() - S.qc->outAt > 5) return "";
            return S.qc->out;
        }

        void qcDiv(std::vector<std::string>& div, double t)
        {
            if (!S.qc || fl("qcatch", 1) != 1) return;
            Qc& C = *S.qc;
            std::string b = C.busy.empty() ? std::string() : ":defer=" + C.busy;
            if (C.cur) div.push_back(F("%s:catchup_r%d%s", C.cur->sid.c_str(), C.cur->rounds, b.c_str()));
            std::set<std::string> seen;
            int more = 0;
            for (auto& pm : C.peer)
                for (auto& [sid, tp] : pm)
                {
                    if ((C.cur && C.cur->sid == sid) || seen.count(sid) || tp < C.loadAt || t - tp < fl("qdivm", 20) || qcSynced(C, sid, tp)) continue;
                    if (!host() && fl("qdivmute", 1) == 1)
                    {
                        auto r = C.tab.find(sid);
                        if (r != C.tab.end() && E->quest_muted(r->second.q))
                        {
                            if (C.divMuted.insert(sid).second)
                                log(F("quest.qdiv_skip why=host_only sid=%s quest=%s", sid.c_str(), r->second.q.c_str()));
                            continue;
                        }
                    }
                    seen.insert(sid);
                    if (seen.size() > 4)
                    {
                        more += 1;
                        continue;
                    }
                    div.push_back(F("%s:behind_%.0fs%s", sid.c_str(), t - tp, b.c_str()));
                }
            if (more > 0) div.push_back(F("more_%d", more));
        }

        Qb& qbSt()
        {
            if (!S.qb)
            {
                S.qb.emplace();
                S.qb->epoch = E->unix_time() % 1000000;
            }
            return *S.qb;
        }

        std::string qbLc(const std::string& s)
        {
            std::string o = s;
            for (auto& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return o;
        }

        bool qbTab(Qb& B)
        {
            if (B.loaded != 0) return B.loaded > 0;
            B.loaded = -1;
            std::string text;
            if (!E->data("s2u_qbranch.tsv", text))
            {
                log(nola::LogLevel::Warn, "qbranch.load ok=0 why=not_found file=s2u_qbranch.tsv");
                return false;
            }
            for (auto& ln : lines(text))
            {
                auto c = split_keep(ln, '\t');
                if (c.size() >= 5 && c[0] == "N" && !c[1].empty() && c[2].size() == 1)
                {
                    QbNode n;
                    n.kind = c[2][0];
                    n.q = c[3];
                    if (c[4] != "-") n.pins = words(c[4]);
                    B.byH[qcHash(c[1])] = c[1];
                    B.lcN[qbLc(c[1])] = c[1];
                    B.tab[c[1]] = std::move(n);
                }
                else if (c.size() >= 3 && c[0] == "A" && !c[1].empty())
                {
                    B.ans[c[1]] = c[2];
                    B.ansH[qcHash(c[1])] = c[1];
                    B.lcA[qbLc(c[1])] = c[1];
                }
            }
            if (B.tab.empty())
            {
                log(nola::LogLevel::Warn, "qbranch.load ok=0 why=empty file=s2u_qbranch.tsv");
                return false;
            }
            B.loaded = 1;
            return true;
        }

        bool qbOn() { return E && fl("qbranch", 1) == 1 && qbTab(qbSt()); }

        const char* qbKind(char k)
        {
            switch (k)
            {
            case 'D': return "dialog";
            case 'I': return "if";
            case 'R': return "random";
            case 'B': return "behavior";
            case 'C': return "container";
            case 'E': return "bridge_event";
            case 'W': return "tutorial";
            case 'T': return "infotopic";
            default: return "node";
            }
        }

        const std::string* qbName(const std::map<std::string, std::string>& lc, const std::string& s)
        {
            auto it = lc.find(qbLc(s));
            return it == lc.end() ? nullptr : &it->second;
        }

        int qbPin(const QbNode& N, const std::string& pin)
        {
            if (pin.empty()) return -1;
            std::string p = qbLc(pin);
            for (size_t i = 0; i < N.pins.size(); ++i)
                if (qbLc(N.pins[i]) == p) return static_cast<int>(i);
            return -2;
        }

        std::string qbPinS(const QbNode& N, int k) { return k >= 0 && k < static_cast<int>(N.pins.size()) ? N.pins[static_cast<size_t>(k)] : std::string(); }

        std::string qbShow(const std::string& p) { return p.empty() ? std::string("none") : p; }

        void qbTrim(std::vector<QbRec>& v, double t)
        {
            double keep = fl("qbkeep", 900);
            size_t lim = static_cast<size_t>(std::max(1.0, fl("qbn", 48)));
            size_t per = static_cast<size_t>(std::max(1.0, fl("qbper", 4)));
            std::map<std::string, size_t> n;
            std::vector<QbRec> k;
            for (auto it = v.rbegin(); it != v.rend(); ++it)
            {
                if (t - it->tp > keep || k.size() >= lim || n[it->node] >= per) continue;
                n[it->node] += 1;
                k.push_back(*it);
            }
            v.assign(k.rbegin(), k.rend());
        }

        const QbRec* qbFind(Qb& B, const std::string& node, bool fin)
        {
            const QbRec* best = nullptr;
            for (auto& [k, r] : B.peer)
                if (r.node == node && r.fin == fin && !B.used.count(k) && r.tp >= B.loadAt && (!best || r.seq < best->seq)) best = &r;
            return best;
        }

        bool qbBusy(Qb& B)
        {
            std::string why;
            if (!E->busy(why))
            {
                B.busy.clear();
                return false;
            }
            if (B.busy.empty()) B.ndefer += 1;
            B.busy = why.empty() ? std::string("busy") : why;
            return true;
        }

        std::string qbHeldKey(const std::string& node, const std::string& pin, bool fin) { return fin ? node + "#" : node + "#" + qbLc(pin); }

        int qbForce(Qb& B, const std::string& node, const std::string& pin, bool fin, std::string& err)
        {
            B.forcing = node;
            int r = E->qb_force(node, B.tab[node].q, pin, fin, err);
            B.forcing.clear();
            if (r > 0)
            {
                B.nforce += 1;
                B.done.insert(qbHeldKey(node, pin, fin));
            }
            else if (r < 0) B.nerr += 1;
            return r;
        }

        int qbFire(const std::string& node0, const std::string& pin, bool fin, std::string& sub)
        {
            if (!qbOn()) return 0;
            Qb& B = qbSt();
            const std::string* nm = qbName(B.lcN, node0);
            if (!nm || qbLc(B.forcing) == qbLc(*nm)) return 0;
            const std::string node = *nm;
            const QbNode& N = B.tab[node];
            if (pin.empty() && N.kind != 'T') return 0;
            int k = qbPin(N, pin);
            if (k == -2) return 0;
            double t = now();
            if (host())
            {
                Id pw = E->pawn();
                if (pw && pw != B.hostPawnAt)
                {
                    if (B.hostPawnAt)
                    {
                        B.spam.clear();
                        B.txPulseAt = -1e9;
                    }
                    B.hostPawnAt = pw;
                }
                const int qbper = static_cast<int>(std::max(1.0, fl("qbper", 4)));
                const int qbmaxhz = static_cast<int>(std::max(1.0, fl("qbmaxhz", 16)));
                const std::string cpin = qbPinS(N, k);
                const int cfin = fin ? 1 : 0;
                QbSpam& sp = B.spam[node];
                const bool same = (sp.streak > 0 && sp.pin == cpin && sp.fin == cfin);
                if (t - sp.winAt >= 1.0)
                {
                    sp.winAt = t;
                    sp.winCnt = 0;
                }
                sp.winCnt += 1;
                if (!same)
                {
                    // Pin/fin flip or first fire: never coalesce; record & transmit immediately.
                    sp.pin = cpin;
                    sp.fin = cfin;
                    sp.streak = 1;
                    sp.lastAt = t;
                }
                else
                {
                    const double dt = t - sp.lastAt;
                    if (dt < 0.5) sp.streak += 1;
                    else sp.streak = 1;
                    if ((dt < 0.5 && sp.streak >= qbper) || sp.winCnt > qbmaxhz)
                    {
                        // Only coalesce if a matching (node, pin, fin) entry still exists in B.mine
                        // (prevents qbn=48 eviction blackhole).
                        auto it = B.mine.end();
                        for (auto rit = B.mine.rbegin(); rit != B.mine.rend(); ++rit)
                        {
                            if (rit->node == node && rit->pin == k && rit->fin == fin)
                            {
                                it = rit.base() - 1;
                                break;
                            }
                        }
                        if (it != B.mine.end())
                        {
                            it->tp = t;
                            sp.lastAt = t;
                            B.ncoal += 1;
                            return 0;
                        }
                    }
                    sp.lastAt = t;
                }
                B.seq += 1;
                QbRec r;
                r.key = std::to_string(B.seq);
                r.seq = B.seq;
                r.node = node;
                r.pin = k;
                r.fin = fin;
                r.tp = t;
                B.mine.push_back(r);
                qbTrim(B.mine, t);
                B.nrec += 1;
                return 0;
            }
            if (!qcPeerUp(0)) return 0;
            std::string hk = qbHeldKey(node, pin, fin);
            if (const QbRec* r = qbFind(B, node, fin))
            {
                B.used.insert(r->key);
                B.held.erase(hk);
                if (r->pin == k)
                {
                    B.nok += 1;
                    return 0;
                }
                sub = qbPinS(N, r->pin);
                B.nsub += 1;
                B.done.insert(qbHeldKey(node, sub, fin));
                log(F("qbranch.sub kind=%s node=%s quest=%s from=%s to=%s", qbKind(N.kind), node.c_str(), N.q.c_str(),
                      qbShow(pin).c_str(), qbShow(sub).c_str()));
                return 1;
            }
            if (!fin && B.done.count(hk))
            {
                B.ndup += 1;
                return 2;
            }
            QbHeld& h = B.held[hk];
            if (h.n == 0)
            {
                h.node = node;
                h.at = t;
                B.nhold += 1;
                log(F("qbranch.hold kind=%s node=%s quest=%s pin=%s", qbKind(N.kind), node.c_str(), N.q.c_str(), qbShow(pin).c_str()));
            }
            h.n += 1;
            h.pin = qbPinS(N, k);
            h.fin = fin;
            return 2;
        }

        bool qbAnswer(const std::string& phrase0)
        {
            if (!host() && E->in_scene() && qcPeerUp(0))
            {
                Qb& B = qbSt();
                if (qbLc(B.mirror) != qbLc(phrase0))
                {
                    double t = now();
                    B.nref += 1;
                    if (t - B.noteAt >= 4)
                    {
                        B.noteAt = t;
                        E->screen("s2m_session_qb", nola_text::tx(nola_text::T::qb_host_only), 6);
                    }
                    return false;
                }
                return true;
            }
            if (!qbOn() || fl("qbgate", 1) != 1) return true;
            Qb& B = qbSt();
            const std::string* nm = qbName(B.lcA, phrase0);
            if (!nm) return true;
            const std::string phrase = *nm;
            const std::string& dlg = B.ans[phrase];
            double t = now();
            if (host())
            {
                B.seq += 1;
                QbRec r;
                r.key = std::to_string(B.seq);
                r.seq = B.seq;
                r.node = phrase;
                r.tp = t;
                B.picks.push_back(r);
                qbTrim(B.picks, t);
                if (g_io_urgent) g_io_urgent("qb_pick");
                return true;
            }
            if (!qcPeerUp(0) || B.mirror == phrase) return true;
            B.nref += 1;
            if (t - B.noteAt >= 4)
            {
                B.noteAt = t;
                E->screen("s2m_session_qb", nola_text::tx(nola_text::T::qb_host_only), 6);
            }
            auto f = B.refAt.find(phrase);
            if (f == B.refAt.end() || t - f->second >= 10)
            {
                log(F("qbranch.refuse phrase=%s dlg=%s why=host_only", phrase.c_str(), dlg.c_str()));
                B.refAt[phrase] = t;
            }
            return false;
        }

        bool qbCanMirror(const Qb& B, const std::string& phrase)
        {
            if (g_sb.in_vendor && g_sb.in_vendor()) return false;
            auto da = B.ans.find(phrase);
            if (da != B.ans.end())
            {
                auto nt = B.tab.find(da->second);
                if (nt != B.tab.end() && E->quest_muted(nt->second.q))
                    return g_sb.scene_take && g_sb.scene_take();
            }
            return true;
        }

        void qbOnShow(const std::string& phrase0)
        {
            if (host() || !qbOn() || fl("qbmirror", 1) != 1 || !qcPeerUp(0)) return;
            Qb& B = qbSt();
            const std::string* nm = qbName(B.lcA, phrase0);
            if (!nm) return;
            const std::string phrase = *nm;
            if (!qbCanMirror(B, phrase)) return;
            double t = now();
            for (auto& [k, r] : B.peerA)
            {
                if (r.node != phrase || B.used.count(k) || r.tp < B.loadAt || t - r.tp > fl("qbkeep", 900)) continue;
                B.used.insert(k);
                std::string ph = r.node;
                std::string dlg = B.ans[ph];
                E->post_dlg_pick(ph, [ph, dlg]() {
                    if (!E || !S.qb || !E->dlg_has(ph)) return;
                    Qb& B2 = *S.qb;
                    if (!qbCanMirror(B2, ph)) return;
                    std::string e;
                    B2.mirror = ph;
                    bool ok = E->dlg_pick(ph, e);
                    B2.mirror.clear();
                    if (ok) B2.nmir += 1;
                    else B2.nerr += 1;
                    log(F("qbranch.mirror ok=%d act=immediate phrase=%s dlg=%s%s", ok ? 1 : 0, ph.c_str(), dlg.c_str(),
                          ok ? "" : (" err=" + lf_q(e)).c_str()));
                });
                break;
            }
        }

        std::string qbSig(const std::string& s)
        {
            std::string_view body(s);
            if (body.rfind("#QB:", 0) == 0) body.remove_prefix(4);
            auto sec = split_keep(body, ';');
            if (sec.size() < 3) return s;
            std::string out = sec[0];
            out.push_back(';');
            auto stripAge = [&](const std::string& list) {
                bool first = true;
                for (const auto& ent : gm(list, '|'))
                {
                    if (!first) out.push_back('|');
                    first = false;
                    size_t c = ent.rfind(':');
                    out.append(c == std::string::npos ? ent : ent.substr(0, c));
                }
            };
            stripAge(sec[1]);
            out.push_back(';');
            stripAge(sec[2]);
            return out;
        }

        void qbPeer(Qb& B, const std::string& s, double t)
        {
            std::string_view body(s);
            if (body.rfind("#QB:", 0) == 0) body.remove_prefix(4);
            auto sec = split_keep(body, ';');
            if (sec.size() < 3) return;
            S2FR(x0::fr::handled("QB", body));
            const std::string& ep = sec[0];
            std::map<std::string, QbRec> nw, na;
            for (auto& ent : gm(sec[1], '|'))
            {
                auto p = split_keep(ent, ':');
                if (p.size() != 5 || !all_digits(p[0]) || p[1].size() != 8 || !all_digits(p[4])) continue;
                auto h = B.byH.find(static_cast<uint32_t>(std::strtoul(p[1].c_str(), nullptr, 16)));
                if (h == B.byH.end()) continue;
                QbRec r;
                r.key = ep + ":" + p[0];
                r.seq = std::atoll(p[0].c_str());
                r.node = h->second;
                r.pin = std::atoi(p[2].c_str());
                r.fin = p[3] == "1";
                const double wireTp = t - std::atof(p[4].c_str());
                auto o = B.peer.find(r.key);
                if (o != B.peer.end())
                {
                    r.tp = o->second.tp;
                    if (wireTp > r.tp + 2.0) r.tp = wireTp;
                }
                else
                {
                    r.tp = wireTp;
                }
                nw[r.key] = r;
            }
            for (auto& ent : gm(sec[2], '|'))
            {
                auto p = split_keep(ent, ':');
                if (p.size() != 3 || !all_digits(p[0]) || p[1].size() != 8 || !all_digits(p[2])) continue;
                auto h = B.ansH.find(static_cast<uint32_t>(std::strtoul(p[1].c_str(), nullptr, 16)));
                if (h == B.ansH.end()) continue;
                QbRec r;
                r.key = ep + ":a" + p[0];
                r.seq = std::atoll(p[0].c_str());
                r.node = h->second;
                auto o = B.peerA.find(r.key);
                r.tp = o != B.peerA.end() ? o->second.tp : t - std::atof(p[2].c_str());
                na[r.key] = r;
            }
            std::set<std::string> u;
            for (auto& k : B.used)
                if (nw.count(k) || na.count(k)) u.insert(k);
            B.used = std::move(u);
            std::map<std::string, std::pair<double, int>> tr;
            for (auto& [k, v] : B.tries)
                if (nw.count(k)) tr[k] = v;
            B.tries = std::move(tr);
            B.peer = std::move(nw);
            B.peerA = std::move(na);
        }

        void qbRelease(Qb& B, const std::string& why)
        {
            for (auto& [k, h] : B.held)
            {
                std::string e;
                int r = qbForce(B, h.node, h.pin, h.fin, e);
                B.nrel += 1;
                log(F("qbranch.release ok=%d why=%s node=%s pin=%s%s", r > 0 ? 1 : 0, lf_q(why).c_str(), h.node.c_str(), qbShow(h.pin).c_str(),
                      r > 0 ? "" : r == 0 ? " state=inactive" : (" err=" + lf_q(e)).c_str()));
            }
            B.held.clear();
        }

        void qbMids(Qb& B, const QbRec& fin, const QbNode& N)
        {
            std::vector<const QbRec*> m;
            for (auto& [k, r] : B.peer)
                if (!r.fin && r.node == fin.node && r.seq < fin.seq && !B.used.count(k)) m.push_back(&r);
            std::sort(m.begin(), m.end(), [](const QbRec* a, const QbRec* b) { return a->seq < b->seq; });
            for (const QbRec* r : m)
            {
                std::string pin = qbPinS(N, r->pin), e;
                B.used.insert(r->key);
                int ok = qbForce(B, r->node, pin, false, e);
                log(F("qbranch.mid ok=%d kind=%s node=%s quest=%s pin=%s%s", ok > 0 ? 1 : 0, qbKind(N.kind), r->node.c_str(), N.q.c_str(), qbShow(pin).c_str(),
                      ok > 0 ? "" : (" err=" + lf_q(e)).c_str()));
            }
        }

        void qbTick()
        {
            if (fl("qbranch", 1) != 1)
            {
                if (S.qb && !S.qb->held.empty()) qbRelease(*S.qb, "qbranch_off");
                return;
            }
            Qb& B = qbSt();
            if (!qbTab(B) || host()) return;
            double t = now();
            Id pw = E->pawn();
            if (pw && pw != B.pawnAt)
            {
                if (B.pawnAt) log(F("qbranch.reset why=reload dropped=%d", static_cast<int>(B.held.size())));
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
                if (S.qp) S.qp->loc.clear();
            }
            if (!qcPeerUp(0))
            {
                B.hasRx = false;
                B.rxBuf.clear();
                if (!B.held.empty()) qbRelease(B, "host_left");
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
                        nola::diag::note("P1|quest|qb", "session", t, [&] {
                            return F("qbranch.cache act=clear sess=%d", qsess);
                        });
                }
                const std::string sig = qbSig(s);
                if (sig != B.lastRaw || fromRx)
                {
                    const bool changed = (sig != B.lastRaw);
                    B.lastRaw = sig;
                    qbPeer(B, s, t);
                    if (nola::diag::enabled())
                        nola::diag::note("P1|quest|qb", changed ? "miss" : "pulse", t, [&] {
                            return F("qbranch.cache act=%s bytes=%zu peer=%zu answers=%zu", changed ? "parse" : "pulse", s.size(), B.peer.size(), B.peerA.size());
                        });
                }
                else if (nola::diag::enabled())
                    nola::diag::note("P1|quest|qb", "hit", t, [&] {
                        return F("qbranch.cache act=hit bytes=%zu peer=%zu answers=%zu", s.size(), B.peer.size(), B.peerA.size());
                    });
            }
            if (fl("qbmirror", 1) == 1)
            {
                for (auto& [k, r] : B.peerA)
                {
                    if (B.used.count(k) || r.tp < B.loadAt || t - r.tp > fl("qbkeep", 900) || !qbCanMirror(B, r.node) || !E->dlg_has(r.node)) continue;
                    std::string e;
                    B.used.insert(k);
                    B.mirror = r.node;
                    bool ok = E->dlg_pick(r.node, e);
                    B.mirror.clear();
                    if (ok) B.nmir += 1;
                    else B.nerr += 1;
                    log(F("qbranch.mirror ok=%d act=poll phrase=%s dlg=%s%s", ok ? 1 : 0, r.node.c_str(), B.ans[r.node].c_str(),
                          ok ? "" : (" err=" + lf_q(e)).c_str()));
                }
                const bool inSceneTake = g_sb.scene_take && g_sb.scene_take();
                if (!inSceneTake)
                {
                    B.ffScene.clear();
                    B.ffCount = 0;
                }
                else if (fl("qbff", 1) == 1 && !(g_sb.in_vendor && g_sb.in_vendor()) &&
                         g_sb.dlg_active && g_sb.dlg_active() &&
                         !(g_sb.has_shown_answers && g_sb.has_shown_answers()) &&
                         g_sb.skip_dialog_line && g_sb.scene_start_at && g_sb.scene_node)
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
                            for (auto& [k, r] : B.peerA)
                            {
                                if (B.used.count(k) || r.tp < B.loadAt || t - r.tp > fl("qbkeep", 900)) continue;
                                if (r.tp < scAt - 5.0) continue;
                                auto da = B.ans.find(r.node);
                                if (da == B.ans.end() || qbLc(da->second) != scLow) continue;
                                if (E->dlg_has(r.node)) continue;
                                B.ffAt = t;
                                if (g_sb.skip_dialog_line())
                                {
                                    ++B.ffCount;
                                    ++B.ffTotal;
                                    log(F("qbranch.ff count=%d phrase=%s scene=%s", B.ffCount, r.node.c_str(), scNode.c_str()));
                                }
                                break;
                            }
                        }
                    }
                }
            }
            std::vector<std::string> gone;
            for (auto& [k, h] : B.held)
            {
                auto it = B.tab.find(h.node);
                if (it == B.tab.end())
                {
                    gone.push_back(k);
                    continue;
                }
                const QbNode& N = it->second;
                const QbRec* r = qbFind(B, h.node, h.fin);
                if (r)
                {
                    if (qbBusy(B))
                    {
                        h.defer += 1;
                        continue;
                    }
                    std::string pin = qbPinS(N, r->pin), e;
                    B.used.insert(r->key);
                    QbRec rc = *r;
                    int ok = qbForce(B, h.node, pin, h.fin, e);
                    log(F("qbranch.force ok=%d act=held kind=%s node=%s quest=%s pin=%s was=%s%s", ok > 0 ? 1 : 0, qbKind(N.kind), h.node.c_str(), N.q.c_str(),
                          qbShow(pin).c_str(), qbShow(h.pin).c_str(), ok > 0 ? "" : ok == 0 ? " state=inactive" : (" err=" + lf_q(e)).c_str()));
                    if (ok > 0 && h.fin) qbMids(B, rc, N);
                    gone.push_back(k);
                    continue;
                }
                double holdLim = (N.kind == 'D' || N.kind == 'T') ? fl("qbholddlg", 300) : fl("qbhold", 120);
                if (holdLim <= 0 || t - h.at < holdLim) continue;
                std::string e;
                int ok = qbForce(B, h.node, h.pin, h.fin, e);
                B.nrel += 1;
                log(F("qbranch.release ok=%d why=timeout kind=%s node=%s quest=%s pin=%s wait_s=%.0f%s", ok > 0 ? 1 : 0, qbKind(N.kind), h.node.c_str(), N.q.c_str(),
                      qbShow(h.pin).c_str(), t - h.at, ok > 0 ? "" : ok == 0 ? " state=inactive" : (" err=" + lf_q(e)).c_str()));
                gone.push_back(k);
            }
            for (auto& k : gone) B.held.erase(k);
            if (t - B.loadAt < fl("qbsettle", 10)) return;
            std::vector<QbRec> todo;
            for (auto& [k, r] : B.peer)
            {
                if (!r.fin || B.used.count(k) || r.tp < B.loadAt || t - r.tp < fl("qbwait", 10) || t - r.tp > fl("qbkeep", 900)) continue;
                auto it = B.tab.find(r.node);
                if (it == B.tab.end() || it->second.kind == 'C' || E->quest_muted(it->second.q) || B.held.count(qbHeldKey(r.node, "", true))) continue;
                auto tr = B.tries.find(k);
                if (tr != B.tries.end() && t - tr->second.first < fl("qbretry", 5)) continue;
                todo.push_back(r);
            }
            std::sort(todo.begin(), todo.end(), [](const QbRec& a, const QbRec& b) { return a.seq < b.seq; });
            for (auto& r : todo)
            {
                if (B.used.count(r.key)) continue;
                if (qbBusy(B)) return;
                const QbNode& N = B.tab[r.node];
                std::string pin = qbPinS(N, r.pin), e;
                auto& tr = B.tries[r.key];
                tr.first = t;
                int ok = qbForce(B, r.node, pin, true, e);
                if (ok == 0) continue;
                if (ok < 0 && ++tr.second < static_cast<int>(fl("qbtries", 3))) continue;
                B.used.insert(r.key);
                if (ok > 0)
                    log(F("qbranch.force ok=1 act=proactive kind=%s node=%s quest=%s pin=%s age_s=%.0f", qbKind(N.kind), r.node.c_str(), N.q.c_str(), qbShow(pin).c_str(),
                          t - r.tp));
                else
                    log(nola::LogLevel::Warn, F("qbranch.force ok=0 act=proactive kind=%s node=%s quest=%s pin=%s tries=%d err=%s", qbKind(N.kind), r.node.c_str(), N.q.c_str(),
                          qbShow(pin).c_str(), tr.second, lf_q(e).c_str()));
                if (ok > 0) qbMids(B, r, N);
            }
        }

        std::string qbOut()
        {
            if (!E || !host() || fl("qbranch", 1) != 1 || !S.qb || S.qb->loaded <= 0) return "";
            Qb& B = *S.qb;
            double t = now();
            int psk = 0;
            const int nviews = nv();
            for (int v = 0; v < nviews; ++v)
                psk = psk * 131 + E->peer_state_v(v) * 31 + E->peer_sessions_v(v);
            psk = psk * 131 + nviews;
            Id pw = E->pawn();
            const bool hostReload = (pw && B.hostPawnAt && pw != B.hostPawnAt);
            if (pw && pw != B.hostPawnAt)
            {
                if (B.hostPawnAt) B.spam.clear();
                B.hostPawnAt = pw;
            }
            if (B.mine.empty() && B.picks.empty())
            {
                B.txEpoch = -1;
                B.txSeq = -1;
                B.txMine = 0;
                B.txPicks = 0;
                B.txPeerKey = psk;
                B.txPulseAt = -1e9;
                return "";
            }
            const bool changed = (B.epoch != B.txEpoch || B.seq != B.txSeq || B.mine.size() != B.txMine || B.picks.size() != B.txPicks);
            const bool peerChanged = (psk != B.txPeerKey);
            const double pulse = fl("qbkeypulse", 0.15);
            const double period = fl("qbperiod", 2.5);
            const bool duePeriodic = (!changed && !peerChanged && !hostReload && (t - B.txPulseAt >= period - 1e-3));
            if (changed || peerChanged || hostReload || duePeriodic)
            {
                qbTrim(B.mine, t);
                qbTrim(B.picks, t);
                if (B.mine.empty() && B.picks.empty())
                {
                    B.txEpoch = -1;
                    B.txSeq = -1;
                    B.txMine = 0;
                    B.txPicks = 0;
                    B.txPeerKey = psk;
                    B.txPulseAt = -1e9;
                    return "";
                }
                B.txEpoch = B.epoch;
                B.txSeq = B.seq;
                B.txMine = B.mine.size();
                B.txPicks = B.picks.size();
                B.txPeerKey = psk;
                B.txPulseAt = t;
                if (duePeriodic) ++B.ntxPulse;
            }
            if (t - B.txPulseAt > pulse + 1e-6)
            {
                ++B.txSkip;
                return "";
            }
            ++B.txEmit;
            std::vector<std::string> a, b;
            for (auto& r : B.mine)
                a.push_back(F("%lld:%08x:%d:%d:%d", r.seq, qcHash(r.node), r.pin, r.fin ? 1 : 0, static_cast<int>(std::floor(t - r.tp))));
            for (auto& r : B.picks) b.push_back(F("%lld:%08x:%d", r.seq, qcHash(r.node), static_cast<int>(std::floor(t - r.tp))));
            return F("#QB:%lld;%s;%s", B.epoch, join(a, "|").c_str(), join(b, "|").c_str());
        }

        void qdLog(Qd& D, double t)
        {
            if (t - D.logAt < fl("qdivlog", 30)) return;
            D.logAt = t;
            int fixed = D.nrep + D.nroll - D.nlast;
            D.nlast = D.nrep + D.nroll;
            std::vector<std::string> div;
            if (host())
            {
                for (auto& [sid, p] : D.pend) div.push_back(sid + ":" + (p.why ? *p.why : std::string("waiting")));
            }
            else
            {
                for (auto& sid : D.hpend) div.push_back(sid + ":host_missing");
                if (D.roll) div.push_back("roll_pend:" + D.roll->sid);
                if (fl("qnohold", 0) != 1)
                {
                    auto& Q = SQ();
                    size_t held = (Q.rbQueue ? Q.rbQueue->size() : 0) + (Q.csQueue ? Q.csQueue->size() : 0);
                    bool hasW = Q.rbWait.has_value() || Q.csWait.has_value();
                    double wat = Q.rbWait ? Q.rbWait->at : (Q.csWait ? Q.csWait->at : 0);
                    if (held > 0) div.push_back(F("held_%d:%s_%.0fs", static_cast<int>(held), Q.rbWait ? "rbWait" : "csWait", hasW ? (t - wat) : 0.0));
                    std::optional<long long> hn;
                    {
                        std::string b = part("B");
                        size_t c = b.find(',');
                        if (c != std::string::npos && c > 0 && all_digits(b.substr(0, c)))
                        {
                            size_t e = c + 1;
                            while (e < b.size() && ldigit(b[e])) ++e;
                            if (e > c + 1) hn = std::atoll(b.substr(c + 1, e - c - 1).c_str());
                        }
                    }
                    int rx = Q.rx;
                    if (hn && D.hnLast && held == 0 && *hn - *D.hnLast >= 2 && D.rxLast && rx == *D.rxLast)
                    {
                        div.push_back(F("host_ahead_%lld", *hn - *D.hnLast));
                        if (fl("qdivfix", 0) == 1 && t >= Q.gapAt && !Q.rbWait)
                        {
                            Q.gapAt = t + 60;
                            Q.csLoads += 1;
                            Q.cuDone = false;
                            log("quest.qdiv act=re_catchup loads=" + std::to_string(Q.csLoads));
                        }
                    }
                    D.hnLast = hn;
                    D.rxLast = rx;
                }
            }
            qcDiv(div, t);
            std::sort(div.begin(), div.end());
            std::string jd;
            if (D.myJ && D.peerJ && *D.myJ != "-" && *D.peerJ != "-" && *D.myJ != *D.peerJ) jd = F(" j_local=%s j_peer=%s", D.myJ->c_str(), D.peerJ->c_str());
            const char* st = !div.empty() ? "diverged" : (fixed > 0 ? "repaired" : "in_sync");
            log(F("quest.qdiv_stat state=%s interval_s=%d rep=%d roll=%d peer=%d%s%s", st, static_cast<int>(fl("qdivlog", 30)),
                  D.nrep, D.nroll, D.peer ? 1 : 0,
                  div.empty() ? "" : (" div=" + lf_q(join(div, ","))).c_str(), jd.c_str()));
        }

        void qdTick()
        {
            if (fl("qdiv", 0) != 1) return;
            Qd& D = qdSt();
            double t = now();
            bool up = E->peer_state() == 1;
            for (int v = 1, NV = nv(); v < NV && !up; ++v) up = E->peer_state_v(v) == 1;
            if (!up) return;
            if (host()) qdHost(D, t);
            else qdClient(D, t);
            if (t - D.buildAt >= fl("qdivs", 2))
            {
                D.buildAt = t;
                qdBuild(D, t);
            }
            qdLog(D, t);
        }

        std::string qdOut()
        {
            if (fl("qdiv", 0) != 1) return "";
            if (!S.qd || now() - S.qd->outAt > 5) return "";
            return S.qd->out;
        }

        std::string qdOutV(int v)
        {
            if (v == 0 || nv() == 1) return qdOut();
            if (fl("qdiv", 0) != 1 || v < 0 || v >= 4 || v >= nv()) return "";
            if (!S.qd || now() - S.qd->outAt > 5) return "";
            return S.qd->vout[(size_t)v];
        }

        const char* QLOG = "quest_log.txt";

        void qlogLoad()
        {
            Qs& Q = S.qs;
            if (Q.logLoaded) return;
            Q.logLoaded = true;
            Q.log.clear();
            std::string text;
            if (!E->read(QLOG, text)) return;
            for (auto& ln : lines(text))
            {
                size_t tab = ln.find('\t');
                if (tab == std::string::npos || tab == 0 || tab + 1 >= ln.size()) continue;
                bool okc = true;
                for (size_t i = 0; i < tab; ++i)
                    if (!ldigit(ln[i]) && ln[i] != '.') okc = false;
                if (!okc) continue;
                double tv;
                if (!tonum(ln.substr(0, tab), tv)) continue;
                Q.log.push_back({tv, ln.substr(tab + 1), false});
            }
            log("quest.log_load ok=1 events=" + std::to_string(Q.log.size()));
        }

        void qlogRewrite()
        {
            std::string s;
            for (auto& x : S.qs.log) s += F("%.1f\t%s\n", x.t, x.e.c_str());
            E->write(QLOG, s);
        }

        std::string firstLine(const std::string& text, bool& had)
        {
            had = !text.empty();
            size_t n = text.find('\n');
            std::string l = n == std::string::npos ? text : text.substr(0, n);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            return l;
        }

        std::string campId()
        {
            Qs& Q = S.qs;
            if (Q.cid) return *Q.cid;
            std::string text, v;
            bool had = false;
            if (E->read("quest_log.id", text)) v = firstLine(text, had);
            bool good = !v.empty();
            for (char c : v)
                if (!lalnum(c)) good = false;
            if (!good)
            {
                v = F("c%llx%04x", static_cast<long long>(E->unix_time()), E->rnd(0, 65535));
                E->write("quest_log.id", v + "\n");
                log("quest.camp_id act=create cid=" + lf_q(v));
            }
            Q.cid = v;
            return v;
        }

        long long rbGen()
        {
            Qs& Q = S.qs;
            if (!Q.gen)
            {
                std::string text;
                double v = 0;
                bool had = false;
                if (E->read("quest_log.gen", text) && tonum(firstLine(text, had), v)) Q.gen = static_cast<long long>(v);
                else Q.gen = 0;
            }
            return *Q.gen;
        }

        void rbBumpI(const std::string& why)
        {
            if (fl("qrollback", 0) != 1 || !host()) return;
            Qs& Q = S.qs;
            Q.gen = rbGen() + 1;
            E->write("quest_log.gen", std::to_string(*Q.gen) + "\n");
            Q.cu.reset();
            Q.cuN = Q.log.size();
            Q.cuUntil = now() + fl("qrbwindow", 300);
            for (size_t v = 1; v < Q.cuv.size(); ++v)
            {
                Q.cuv[v].cu.reset();
                Q.cuv[v].n = Q.log.size();
                Q.cuv[v].until = now() + fl("qrbwindow", 300);
            }
            log(F("quest.rb_bump why=%s gen=%lld events=%d window_s=%d", lf_q(why).c_str(), *Q.gen,
                  static_cast<int>(Q.log.size()), static_cast<int>(fl("qrbwindow", 300))));
        }

        void campRotateI(const std::string& why)
        {
            if (!host()) return;
            Qs& Q = S.qs;
            qlogLoad();
            std::string old = campId();
            size_t n = Q.log.size();
            for (const char* p : {"quest_log.txt", "taken.txt", "art_taken.txt", "taken_mine.txt", "stash_ledger.txt", "rw_ledger.txt"})
            {
                if (E->exists(p))
                {
                    E->remove(std::string(p) + "." + old);
                    E->rename(p, std::string(p) + "." + old);
                }
            }
            if (S.rw)
            {
                S.rw->ledger.clear();
                S.rw->ledLoaded = true;
            }
            S.evHost.reset(static_cast<uint64_t>(rbGen() + 2), 0);
            S.evSynced = false;
            E->remove("quest_log.id");
            Q.cid.reset();
            Q.log.clear();
            Q.logLoaded = true;
            Q.pend.reset();
            Q.cu.reset();
            for (auto& c : Q.cuv) c.cu.reset();
            g_qlogBase.reset();
            Q.rbLast.reset();
            Q.rbHits = 0;
            Q.rbCheckAt.reset();
            SQ().rbCheckPending = false;
            std::string nw = campId();
            try { E->campaign_rotated(); } catch (...) {}
            log(F("quest.camp_rotate why=%s from=%s to=%s events=%d", lf_q(why).c_str(), old.c_str(), nw.c_str(),
                  static_cast<int>(n)));
            rbBumpI("new_campaign");
        }

        void campFlag()
        {
            std::string want = E->fls("campaign");
            if (want.empty() || !host()) return;
            Qs& Q = S.qs;
            if (!Q.campTag)
            {
                std::string text;
                bool had = false;
                Q.campTag = E->read("quest_log.camp", text) ? firstLine(text, had) : std::string();
            }
            if (want == *Q.campTag) return;
            campRotateI("flag_campaign:" + want);
            Q.campTag = want;
            E->write("quest_log.camp", want + "\n");
        }

        void slotFlag()
        {
            if (!host() || E->pawn_pc() == 0 || !E->fls("campaign").empty()) return;
            std::string cur = E->campaign_slot();
            if (cur.empty()) return;
            Qs& Q = S.qs;
            if (!Q.campSlot)
            {
                std::string text;
                bool had = false;
                Q.campSlot = E->read("quest_log.slot", text) ? firstLine(text, had) : std::string();
            }
            if (Q.campSlot->empty())
            {
                Q.campSlot = cur;
                E->write("quest_log.slot", cur + "\n");
                return;
            }
            if (cur == *Q.campSlot) return;
            campRotateI("campaign_slot_changed");
            Q.campSlot = cur;
            E->write("quest_log.slot", cur + "\n");
        }

        void qpCmd(const std::vector<std::string>& t);
        void questFinishedI(const std::string& quest);

        void questCmd(std::string_view full)
        {
            Qs& Q = S.qs;
            auto t = words(full);
            if (!t.empty() && t[0] == "s2q") t.erase(t.begin());
            if (!host() && !t.empty() && (t[0] == "G" || t[0] == "J" || t[0] == "N" || t[0] == "W" || t[0] == "X" || t[0] == "Z" || copyKind(t[0]))) return;
            try
            {
                std::optional<std::string> ms;
                if (!t.empty() && t[0] == "G") { if (t.size() >= 5) ms = t[4]; }
                else if (t.size() >= 2) ms = t[1];
                if (ms) E->mq_seen(*ms);
            }
            catch (...) {}
            if (t.size() >= 2 && t[0] == "L")
            {
                try { qcReach(t[1]); } catch (...) {}
            }
            if (!t.empty() && (t[0] == "D" || t[0] == "L"))
            {
                try { qpCmd(t); } catch (...) {}
                return;
            }
            if (!t.empty() && t[0] == "E")
            {
                try { evCmd(t); } catch (...) {}
                return;
            }
            std::string kind = t.empty() ? std::string() : t[0];
            std::string e;
            bool has = false;
            if ((kind == "J" || kind == "G") && t.size() >= 4)
            {
                e = kind + "," + t[1] + "," + t[2] + "," + t[3] + "," + (t.size() >= 5 ? t[4] : std::string("-"));
                has = true;
            }
            else if ((kind == "N" || kind == "W" || kind == "X" || kind == "Z" || copyKind(kind)) && t.size() >= 2)
            {
                e = kind + "," + t[1];
                has = true;
            }
            if (!has)
            {
                log(nola::LogLevel::Warn, "quest.cmd ok=0 why=invalid_line line=" + lf_q(full));
                return;
            }
            Q.got += 1;
            if (fl("qsync", 0) != 1) return;
            if (host() && kind == "H" && t.size() >= 3 && t[2] == "r" && fl("qrearm", 1) != 1) return;
            if (host() && (kind == "H" || kind == "Z") && fl("qhzrate", 1) == 1)
            {
                double bt = now();
                if (Q.hzBurst.size() > 64)
                {
                    for (auto it = Q.hzBurst.begin(); it != Q.hzBurst.end();)
                        it = (bt - it->second.first > 1.0) ? Q.hzBurst.erase(it) : std::next(it);
                }
                auto& b = Q.hzBurst[kind + t[1]];
                if (bt - b.first > 1.0) b = {bt, 0};
                b.second += 1;
                if (b.second > 8)
                {
                    if (b.second == 9) log(nola::LogLevel::Warn, "quest.hz_drop kind=" + kind + " sid=" + lf_q(t[1]) + " why=rate_limit");
                    return;
                }
            }
            const bool zk = kind == "Z";
            if (zk && (fl("qhact", 1) != 1 || fl("qlisten", 1) != 1)) return;
            if (host() && copyKind(kind) && fl("qhostcopy", 1) == 1)
            {
                const bool on = kind == "R" ? fl("qcopyr", 1) == 1 : kind == "V" ? fl("qcopyv", 1) == 1 : fl("qlisten", 1) == 1;
                if (!on) return;
            }
            double tnow = now();
            if (host() && fl("newgame", 1) == 1 && kind == "G" && t.size() >= 5 && t[4] == "EQ101_P_SetGlobalVariable_CA_Disable_EQ101_False_NewStart")
            {
                double gt = E->game_secs().value_or(0);
                if (gt < fl("newgamesecs", 600) && tnow - (Q.ngAt ? *Q.ngAt : -1e9) > 120)
                {
                    Q.ngAt = tnow;
                    campRotateI(F("new_game_%.0fs", gt));
                }
            }
            if (host() && fl("qbootdedupe", 1) == 1 && kind == "J")
            {
                Id addr = E->pawn_pc();
                if (addr && (!Q.dedAddr || addr != *Q.dedAddr))
                {
                    Q.dedAddr = addr;
                    Q.dedUntil = tnow + fl("qbootwin", 30);
                }
                if (!addr || tnow < (Q.dedUntil ? *Q.dedUntil : 0))
                {
                    qlogLoad();
                    bool dup = false;
                    for (auto& x : Q.log)
                        if (x.e == e) { dup = true; break; }
                    if (!dup && Q.pend)
                        for (auto& x : *Q.pend)
                            if (x == e) { dup = true; break; }
                    if (dup)
                    {
                        Q.dedN += 1;
                        log("quest.boot_dedupe ev=" + lf_q(e) + " count=" + std::to_string(Q.dedN));
                        return;
                    }
                }
            }
            if (!zk) Q.seq += 1;
            std::string str = zk ? e : std::to_string(Q.seq) + "," + e;
            if (!zk) Q.list.push_back({tnow, str});
            if (host())
            {
                qlogLoad();
                double gt = E->game_secs().value_or(0);
                if (gt <= 0 && fl("qbootdedupe", 1) == 1)
                {
                    if (!Q.pend) Q.pend.emplace();
                    Q.pend->push_back(e);
                }
                else
                {
                    Q.log.push_back({gt, e, true});
                    E->append(QLOG, F("%.1f\t%s\n", gt, e.c_str()));
                }
                if (kind == "J" && t[2] == "-" && t[3] == "Finish")
                {
                    try { questFinishedI(t[1]); } catch (...) {}
                }
            }
            log("quest.host ev=" + lf_q(str));
        }

        void qlogFlush()
        {
            Qs& Q = S.qs;
            if (!host() || !Q.pend || Q.pend->empty()) return;
            auto gs = E->game_secs();
            if (!gs || *gs <= 0) return;
            double gt = *gs;
            qlogLoad();
            std::string s;
            for (auto& x : *Q.pend)
            {
                Q.log.push_back({gt, x, true});
                s += F("%.1f\t%s\n", gt, x.c_str());
            }
            E->append(QLOG, s);
            log(F("quest.log_flush count=%d game_s=%.1f", static_cast<int>(Q.pend->size()), gt));
            Q.pend.reset();
        }

        void questRollback()
        {
            if (!host() || fl("qsync", 0) != 1) return;
            try { slotFlag(); } catch (...) {}
            Qs& Q = S.qs;
            qlogLoad();
            auto gs = E->game_secs();
            if (!gs || *gs <= 0 || (Q.rbLast && *gs <= *Q.rbLast))
            {
                Q.rbLast = gs;
                Q.rbHits = 0;
                return;
            }
            double gt = *gs;
            Q.rbLast = gt;
            if (!g_qlogBase) g_qlogBase = gt;
            double base = *g_qlogBase;
            double newest = 0;
            for (auto& x : Q.log)
                if (!x.live && x.t > newest) newest = x.t;
            if (Q.log.empty() || newest <= base + 60)
            {
                Q.rbHits = 0;
                SQ().qlOk = true;
                return;
            }
            Q.rbHits += 1;
            if (Q.rbHits < 3) return;
            Q.rbHits = 0;
            std::vector<LogE> keep;
            for (auto& x : Q.log)
                if (x.live || x.t <= base) keep.push_back(x);
            log(F("quest.log_trunc why=older_save game_s=%.0f newest_s=%.0f dropped=%d", gt, newest, static_cast<int>(Q.log.size() - keep.size())));
            Q.log = keep;
            qlogRewrite();
            S.evHost.truncate(Q.log.size(), static_cast<uint64_t>(rbGen() + 2));
            S.evSynced = false;
            if (S.rw && !S.rw->ledger.empty())
            {
                size_t before = S.rw->ledger.size();
                S.rw->ledger.erase(std::remove_if(S.rw->ledger.begin(), S.rw->ledger.end(), [&](const RwLed& l) { return l.logN > Q.log.size(); }), S.rw->ledger.end());
                if (S.rw->ledger.size() != before)
                {
                    std::string txt;
                    for (const auto& l : S.rw->ledger)
                        txt += F("%lld\t%zu\t%s\t%lld\t%s\n", l.seq, l.logN, l.q.c_str(), l.dm, l.items.c_str());
                    E->write("rw_ledger.txt", txt);
                    log(F("quest.reward_trunc dropped=%zu log=%zu", before - S.rw->ledger.size(), Q.log.size()));
                }
            }
            Q.cu.reset();
            for (auto& c : Q.cuv) c.cu.reset();
            rbBumpI("clock_rewound");
        }

        std::string questOutJ()
        {
            Qs& Q = S.qs;
            double t = now();
            std::vector<ListE> keep;
            std::vector<std::string> parts;
            for (auto& e : Q.list)
                if (t - e.t < 2)
                {
                    keep.push_back(e);
                    parts.push_back(e.s);
                }
            Q.list = keep;
            if (!parts.empty())
            {
                Q.sent += 1;
                return "#J:" + join(parts, "|");
            }
            return "";
        }

        bool qskip(const std::optional<std::string>& sid)
        {
            if (!S.qskip)
            {
                S.qskip.emplace();
                int n = 0;
                std::string text;
                if (E->data("s2c_skip.txt", text))
                {
                    for (auto& ln : lines(text))
                    {
                        auto w = words(ln);
                        if (!w.empty())
                        {
                            S.qskip->insert(w[0]);
                            ++n;
                        }
                    }
                }
                log("quest.skip_load ok=1 count=" + std::to_string(n) + " file=s2c_skip.txt");
            }
            return sid && S.qskip->count(*sid) > 0;
        }

        uint32_t haFnv(const std::string& s)
        {
            uint32_t h = 2166136261u;
            for (unsigned char c : s)
            {
                h ^= c;
                h *= 16777619u;
            }
            return h;
        }

        void haFold()
        {
            Ha& H = S.ha;
            Qs& Q = S.qs;
            qlogLoad();
            bool ok = H.folded <= Q.log.size();
            if (ok && H.folded > 0)
            {
                const LogE& l = Q.log[H.folded - 1];
                ok = l.t == H.sigT && l.e == H.sigE;
            }
            if (!ok)
            {
                H.st.clear();
                H.folded = 0;
                H.ver += 1;
            }
            std::map<std::string, EvRow>* tab = nullptr;
            for (; H.folded < Q.log.size(); ++H.folded)
            {
                const std::string& e = Q.log[H.folded].e;
                if (e.size() > 2 && e[1] == ',' && (e[0] == 'H' || e[0] == 'Z'))
                {
                    HaNode& n = H.st[e.substr(2)];
                    if (e[0] == 'H')
                    {
                        n.on = true;
                        n.n += 1;
                        n.lastIdx = H.folded + 1;
                    }
                    else n.on = false;
                    H.ver += 1;
                }
                else if (e.size() > 4 && e[0] == 'J' && e[1] == ',' && e.find(",-,") != std::string::npos)
                {
                    auto f = gm(e, ',');
                    if (f.size() >= 4 && f[2] == "-" && (f[3] == "Finish" || f[3] == "Fail" || f[3] == "Cancel"))
                    {
                        if (!tab) tab = evTab();
                        if (tab)
                            for (auto& [sid, nd] : H.st)
                            {
                                if (!nd.on) continue;
                                auto it = tab->find(sid);
                                if (it != tab->end() && it->second.q == f[1])
                                {
                                    nd.on = false;
                                    H.ver += 1;
                                }
                            }
                    }
                }
            }
            if (H.folded > 0)
            {
                H.sigT = Q.log[H.folded - 1].t;
                H.sigE = Q.log[H.folded - 1].e;
            }
        }

        std::string haOut()
        {
            if (!host() || fl("qhact", 1) != 1 || fl("qlisten", 1) != 1 || fl("qsync", 0) != 1 || !E->ql_settled()) return "";
            Ha& H = S.ha;
            haFold();
            if (H.outVer != H.ver)
            {
                H.outVer = H.ver;
                std::vector<std::pair<size_t, std::string>> active;
                const size_t cap = static_cast<size_t>(std::max(1.0, fl("qhmax", 200)));
                for (auto& [sid, nd] : H.st)
                {
                    if (!nd.on) continue;
                    active.emplace_back(nd.lastIdx, F("%08x.%d", haFnv(sid), nd.n));
                }
                const size_t on = active.size();
                if (active.size() > cap)
                {
                    std::sort(active.begin(), active.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
                    active.resize(cap);
                }
                std::vector<std::string> v;
                v.reserve(active.size());
                for (auto& kv : active) v.push_back(std::move(kv.second));
                H.out = v.empty() ? std::string("-") : join(v, "|");
                H.cut = on > v.size() ? static_cast<int>(on - v.size()) : 0;
                log(F("quest.qh_host active=%d sent=%d cut=%d cap=%d", static_cast<int>(on), static_cast<int>(v.size()),
                      H.cut, static_cast<int>(cap)));
            }
            return H.out;
        }

        bool haKnown(const std::string& sid)
        {
            haFold();
            return S.ha.st.count(sid) > 0;
        }

        int haCount(const std::string& sid)
        {
            haFold();
            auto it = S.ha.st.find(sid);
            return it == S.ha.st.end() ? -1 : it->second.n;
        }

        bool haStale(const std::string& sid, int n)
        {
            haFold();
            auto it = S.ha.st.find(sid);
            if (it == S.ha.st.end()) return false;
            if (!it->second.on) return true;
            return n >= 0 && n != it->second.n;
        }

        void haZ(const std::string& sid) { questCmd("s2q Z " + sid); }

        int haRelayN(const std::string& sid)
        {
            if (fl("qhact", 1) != 1 || fl("qhstale", 1) != 1) return -1;
            auto it = S.ha.started.find(sid);
            return it == S.ha.started.end() ? -1 : it->second;
        }

        bool haEchoEnd(const std::string& sid, double t)
        {
            if (fl("qhact", 1) != 1) return false;
            auto it = S.ha.ended.find(sid);
            if (it == S.ha.ended.end()) return false;
            bool hit = t - it->second <= fl("qcatchgap", 5);
            S.ha.ended.erase(it);
            return hit;
        }

        void haTick()
        {
            if (host() || fl("qhact", 1) != 1 || fl("qlisten", 1) != 1 || fl("qsync", 0) != 1) return;
            Ha& H = S.ha;
            Id pw = E->pawn_pc();
            if (!pw) return;
            if (pw != H.pawnAt)
            {
                H.pawnAt = pw;
                H.started.clear();
                H.ended.clear();
                H.lastRaw.clear();
                H.pend = true;
                log("quest.qh_reset why=new_world");
            }
            if (E->join_pending() || !E->aa_present()) return;
            std::string raw;
            if (!E->part("QH", raw)) return;
            if (raw == H.lastRaw && !H.pend) return;
            std::map<std::string, EvRow>* tab = evTab();
            if (!tab) return;
            if (H.byHash.empty())
                for (auto& kv : *tab)
                {
                    auto ins = H.byHash.emplace(haFnv(kv.first), kv.first);
                    if (!ins.second) ins.first->second.clear();
                }
            std::map<std::string, int> want;
            if (raw != "-")
                for (auto& ent : gm(raw, '|'))
                {
                    if (ent.size() < 10 || ent[8] != '.') continue;
                    char* end = nullptr;
                    unsigned long hv = std::strtoul(ent.substr(0, 8).c_str(), &end, 16);
                    if (!end || *end != '\0') continue;
                    auto it = H.byHash.find(static_cast<uint32_t>(hv));
                    if (it == H.byHash.end() || it->second.empty()) continue;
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
                    log(F("quest.qh_restart sid=%s n=%d", it->first.c_str(), w->second));
                }
                E->aa("XEndQuestNodeBySID", it->first + "_S2C", e);
                H.nend += 1;
                budget -= 1;
                it = H.started.erase(it);
            }
            for (auto& [sid, n] : want)
            {
                if (budget <= 0) break;
                if (H.started.count(sid)) continue;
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
                    if (H.nerr <= 5) log(nola::LogLevel::Warn, "quest.qh_start ok=0 sid=" + lf_q(sid + "_S2C") + " err=" + lf_q(e));
                }
            }
            bool more = false;
            for (auto& [sid, n] : want)
                if (!H.started.count(sid)) more = true;
            for (auto& kv : H.started)
                if (!want.count(kv.first)) more = true;
            if (!more || H.pend)
                log(F("quest.qh_sync want=%d started=%d ended=%d restarted=%d more=%d", static_cast<int>(want.size()), H.nstart, H.nend, H.nre, more ? 1 : 0));
            H.pend = more;
            H.lastRaw = raw;
        }

        bool qiSkip(const std::optional<std::string>& sid)
        {
            if (sid && E->qi_npcadd(*sid)) return false;
            if ((fl("qitem", 0) != 1 && fl("qimirror", 0) != 1) || host() || !sid) return false;
            QiTab* T = qiTab();
            if (!T) return false;
            auto it = T->skip.find(*sid);
            return it != T->skip.end() && it->second == 1;
        }

        bool qpSkipI(const std::optional<std::string>& sid);

        Applied questApplyI(const std::string& kind, const std::optional<std::string>& a, const std::optional<std::string>& b,
                            const std::optional<std::string>& c, const std::optional<std::string>& sid, bool live)
        {
            Applied R;
            auto ret = [&](int r, std::optional<std::string> why) {
                R.r = r;
                R.why = std::move(why);
                return R;
            };
            auto thrown = [&](const std::string& e) {
                R.ok = false;
                R.r = -1;
                R.why.reset();
                R.err = e;
                return R;
            };
            if (kind == "Z") return ret(-1, std::string("listener_end_host_only"));
            if (kind == "H" && fl("qhact", 1) == 1 && fl("qlisten", 1) == 1) return ret(-1, std::string("listener_h_active_set"));
            if (qiSkip(sid)) return ret(-1, std::string("quest_item_host_only"));
            if (fl("natnpc", 0) == 1 && sid)
            {
                auto g = E->qr_npc(*sid);
                if (g)
                {
                    bool hit = false;
                    try { hit = E->nat_guid_listed(*g); } catch (...) { hit = false; }
                    if (hit)
                    {
                        S.qrN += 1;
                        return ret(-1, "natnpc_skip_" + std::to_string(S.qrN));
                    }
                }
            }
            if (qpSkipI(sid)) return ret(-1, std::string("already_ran_qpick"));
            if (qskip(sid) && !(live && fl("qskipcatch", 1) == 1)) return ret(-1, std::string("s2c_skip"));
            bool cp = copyKind(kind);
            if (cp)
            {
                const char* f = kind == "R" ? "qcopyr" : kind == "V" ? "qcopyv" : "qlisten";
                if (fl(f, 1) != 1) return ret(-1, std::string("copy_off_") + f);
                if (kind != "R" && g_cuApply)
                {
                    S.cuVN += 1;
                    if (S.cuVN <= 3 || S.cuVN % 25 == 0)
                        log(F("quest.cu_skip why=moment_effect kind=%s sid=%s count=%d", kind.c_str(), sid ? sid->c_str() : "-", S.cuVN));
                    if (kind == "V" && sid && sid->find("_ItemRemove_") != std::string::npos)
                    {
                        S.cuIRN += 1;
                        if (S.cuIRN <= 3 || S.cuIRN % 25 == 0)
                            log(F("quest.cu_skip why=item_remove sid=%s count=%d", sid->c_str(), S.cuIRN));
                    }
                    return ret(-1, std::string("moment_effect_no_catchup"));
                }
            }
            if (!cp && fl("qnodlg", 1) == 1 && sid && sid->find("Dialog") != std::string::npos) return ret(-1, std::string("dialog_host_only"));
            if (kind == "W" && fl("qworld", 1) != 1) return ret(-1, std::string("world_event_off"));
            if (kind == "X" && fl("qextra", 0) != 1) return ret(-1, std::string("extra_event_off"));
            if (fl("qnode", 0) == 1 && sid && *sid != "-")
            {
                if (!E->aa_present()) return ret(0, std::string("no_aa_mgr"));
                if (on("cjoin", 0) && E->mq_sid(*sid))
                {
                    try { E->cj_before(*sid); } catch (...) {}
                }
                std::string e;
                int r = E->aa("XStartQuestNodeBySID", *sid + "_S2C", e);
                if (r != call_ok) return thrown(r == mgr_missing ? std::string("no_aa_mgr") : e);
                qcSt().s2c[*sid] = now();
                return ret(1, "node:" + *sid + "_S2C");
            }
            if (kind == "J")
            {
                std::string e;
                const std::string A = a ? *a : std::string();
                const std::string* B = (b && *b != "-") ? &*b : nullptr;
                if (c && *c == "Start")
                {
                    int r = E->dk(B ? "XDKStartQuestStage" : "XDKStartQuest", A, B, -1, e);
                    if (r == mgr_missing) return ret(0, std::string("no_dk_mgr"));
                    if (r != call_ok) return thrown(e);
                    return ret(1, std::nullopt);
                }
                if (c && (*c == "Finish" || *c == "Fail" || *c == "Cancel"))
                {
                    int r = E->dk(B ? "XDKFinishQuestStage" : "XDKFinishQuest", A, B, *c == "Finish" ? 1 : 0, e);
                    if (r == mgr_missing) return ret(0, std::string("no_dk_mgr"));
                    if (r != call_ok) return thrown(e);
                    return ret(1, std::nullopt);
                }
                return ret(0, "unknown_act_" + (c ? *c : std::string("nil")));
            }
            if (kind == "G" && b && *b == "Set" && c && (*c == "true" || *c == "false" || *c == "True" || *c == "False"))
            {
                std::string e;
                int r = E->rk_bool(a ? *a : std::string(), *c == "true" || *c == "True", e);
                if (r == mgr_missing) return ret(0, std::string("no_rk_mgr"));
                if (r != call_ok) return thrown(e);
                return ret(1, std::nullopt);
            }
            return ret(-1, std::string("needs_qnode_1"));
        }

        Applied questApplyEv(const std::string& e, bool live)
        {
            auto f = gm(e, ',');
            auto at = [&](size_t i) -> std::optional<std::string> {
                if (i < f.size()) return f[i];
                return std::nullopt;
            };
            std::string k = f.empty() ? std::string() : f[0];
            try
            {
                if (k == "N" || k == "W" || k == "X" || copyKind(k)) return questApplyI(k, std::nullopt, std::nullopt, std::nullopt, at(1), live);
                return questApplyI(k, at(1), at(2), at(3), at(4), live);
            }
            catch (const std::exception& x)
            {
                Applied R;
                R.ok = false;
                R.err = x.what();
                return R;
            }
        }

        std::string cuServe(std::optional<Cu>& cu, size_t cuN, int v);

        std::string catchupOut()
        {
            if (!host() || fl("qsync", 0) != 1 || !E->look_ok()) return "";
            Qs& Q = S.qs;
            double t = now();
            qlogLoad();
            if (!E->ql_settled()) return "";
            int ps = E->peer_state();
            int sess = E->peer_sessions();
            if ((!Q.cuSession || sess != *Q.cuSession) && ps == 1 && !E->peer_loopback())
            {
                Q.cuSession = sess;
                Q.cuUntil = t + fl("qcatchup", 60);
                Q.cu.reset();
                Q.cuN = Q.log.size();
                std::string nl;
                if (has_part("N", nl)) Q.cuLoads = nl;
                else Q.cuLoads.reset();
            }
            std::string nl;
            bool hasN = has_part("N", nl);
            if (hasN && Q.cuLoads && nl != *Q.cuLoads && ps == 1)
            {
                Q.cuLoads = nl;
                Q.cuUntil = t + fl("qcatchup", 60);
                Q.cu.reset();
                Q.cuN = Q.log.size();
                log("quest.catchup act=reoffer why=client_load loads=" + lf_q(nl));
            }
            else if (hasN && !Q.cuLoads) Q.cuLoads = nl;
            if (!Q.cuUntil || t > *Q.cuUntil || (Q.cuN ? *Q.cuN : 0) == 0 || Q.log.empty()) return "";
            return cuServe(Q.cu, *Q.cuN, -1);
        }

        bool cuDrop(const std::string& e)
        {
            if (e.size() < 2 || e[1] != ',' || fl("qcuflags", 1) != 1) return false;
            if (e[0] == 'R') return fl("qcopyr", 1) != 1;
            if (e[0] == 'V') return fl("qcopyv", 1) != 1;
            if (e[0] == 'H') return fl("qlisten", 1) != 1;
            return false;
        }

        size_t cuLogN()
        {
            Qs& Q = S.qs;
            if (fl("qcuflags", 1) != 1 || (fl("qcopyr", 1) == 1 && fl("qcopyv", 1) == 1 && fl("qlisten", 1) == 1)) return Q.log.size();
            size_t n = 0;
            for (auto& x : Q.log)
                if (!cuDrop(x.e)) ++n;
            return n;
        }

        std::string cuServe(std::optional<Cu>& cu, size_t cuN, int v)
        {
            Qs& Q = S.qs;
            if (!cu)
            {
                std::vector<std::string> chunks, cur;
                size_t size = 0, kept = 0;
                for (size_t i = 1; i <= Q.log.size(); ++i)
                {
                    if (i > cuN) break;
                    const std::string& e = Q.log[i - 1].e;
                    if (cuDrop(e)) continue;
                    ++kept;
                    if (size + e.size() + 1 > 1200 && !cur.empty())
                    {
                        chunks.push_back(join(cur, ";"));
                        cur.clear();
                        size = 0;
                    }
                    cur.push_back(e);
                    size += e.size() + 1;
                }
                if (!cur.empty()) chunks.push_back(join(cur, ";"));
                Cu C;
                C.n = kept;
                C.chunks = chunks;
                for (size_t i = 0; i < chunks.size(); ++i) C.hashes.push_back(E->look_put("QL" + std::to_string(i + 1) + "~" + chunks[i]));
                cu = C;
                const size_t cut = std::min(cuN, Q.log.size()) - kept;
                log(F("quest.catchup act=offer events=%d chunks=%d%s%s", static_cast<int>(C.n), static_cast<int>(chunks.size()), v < 0 ? "" : vwho(v).c_str(),
                      cut > 0 ? F(" omitted=%d", static_cast<int>(cut)).c_str() : ""));
            }
            Cu& C = *cu;
            size_t nc = C.chunks.size();
            if (nc > 0)
            {
                size_t reps = std::min(nc, std::max<size_t>(2, (nc + 14) / 15));
                for (size_t k = 0; k < reps; ++k)
                {
                    C.rr = C.rr % nc + 1;
                    E->look_put("QL" + std::to_string(C.rr) + "~" + C.chunks[C.rr - 1]);
                }
            }
            const size_t cutN = std::min(cuN, Q.log.size()) - C.n;
            const std::string tag = "#S:" + std::to_string(C.n) + "," + join(C.hashes, ".") + (cutN > 0 ? "," + std::to_string(cutN) : std::string());
            const double t = now();
            const double pulse = fl("qspulse", 0.25);
#ifdef S2M_QUEST_STANDALONE
            const double period = fl("qsperiod", 1.0);
#else
            const double period = fl("qsperiod", 1.2);
#endif
            if (tag != C.txKey || t - C.txPulseAt >= period - 1e-3)
            {
                C.txKey = tag;
                C.txPulseAt = t;
            }
            if (t - C.txPulseAt > pulse + 1e-6)
            {
                ++Q.cuSkip;
                return "";
            }
            ++Q.cuEmit;
            return tag;
        }

        std::string catchupOutV(int v)
        {
            if (v == 0) return S.qs.cu0 = catchupOut();
            if (nv() == 1) return v > 0 && v < 4 ? S.qs.cu0 : std::string();
            if (!host() || fl("qsync", 0) != 1 || !E->look_ok() || v < 0 || v >= 4 || v >= nv()) return "";
            Qs& Q = S.qs;
            CuV& C = Q.cuv[(size_t)v];
            double t = now();
            qlogLoad();
            if (!E->ql_settled()) return "";
            int ps = E->peer_state_v(v);
            int sess = E->peer_sessions_v(v);
            if ((!C.session || sess != *C.session) && ps == 1 && !E->peer_loopback_v(v))
            {
                C.session = sess;
                C.until = t + fl("qcatchup", 60);
                C.cu.reset();
                C.n = Q.log.size();
                std::string nl;
                if (has_partv(v, "N", nl)) C.loads = nl;
                else C.loads.reset();
                log(F("quest.catchup act=open why=new_session%s events=%d window_s=%.0f", vwho(v).c_str(), static_cast<int>(Q.log.size()), fl("qcatchup", 60)));
            }
            std::string nl;
            bool hasN = has_partv(v, "N", nl);
            if (hasN && C.loads && nl != *C.loads && ps == 1)
            {
                C.loads = nl;
                C.until = t + fl("qcatchup", 60);
                C.cu.reset();
                C.n = Q.log.size();
                log("quest.catchup act=reoffer why=client_load" + vwho(v) + " loads=" + lf_q(nl));
            }
            else if (hasN && !C.loads) C.loads = nl;
            if (!C.until || t > *C.until || (C.n ? *C.n : 0) == 0 || Q.log.empty()) return "";
            return cuServe(C.cu, *C.n, v);
        }

        std::string rbOut()
        {
            if (fl("qrollback", 0) != 1 || !host() || fl("qsync", 0) != 1) return "";
            qlogLoad();
            if (!E->ql_settled()) return "";
            return F("#B:%lld,%d,%s", rbGen(), static_cast<int>(cuLogN()), campId().c_str()) + E->n7_b();
        }

        bool rbReadyI()
        {
            auto& Q = SQ();
            if (!Q.rbWait) return true;
            auto& W = *Q.rbWait;
            double t = now();
            Id pw = E->pawn_pc();
            if (pw && pw != W.addr && !W.readyAt) W.readyAt = t + fl("qrbdelay", 12);
            return W.readyAt.has_value() && t >= *W.readyAt;
        }

        void rbDoneI(const std::string& why)
        {
            auto& Q = SQ();
            if (!Q.rbWait) return;
            size_t n = Q.rbQueue ? Q.rbQueue->size() : 0;
            int okN = 0;
            auto& ap = E->applied();
            std::vector<std::string> queue = Q.rbQueue ? *Q.rbQueue : std::vector<std::string>();
            for (auto& rest : queue)
            {
                if (ap.count(rest) && ap[rest] > 0) continue;
                Applied r = questApplyEv(rest, false);
                if (r.ok && r.r == 1) ++okN;
                if (r.ok && (r.r == 1 || r.r == -1))
                {
                    ap[rest] += 1;
                    Q.csDirty = true;
                    Q.csAt = now();
                }
            }
            log(F("quest.rb_done why=%s dt_s=%.0f queued=%d applied=%d", lf_q(why).c_str(), now() - Q.rbWait->at, static_cast<int>(n), okN));
            Q.rbWait.reset();
            Q.rbQueue.reset();
        }

        void rbTick()
        {
            if (fl("qsync", 0) != 1) return;
            Qs& Q = S.qs;
            double t = now();
            if (host())
            {
                try { campFlag(); } catch (...) {}
                try { slotFlag(); } catch (...) {}
                if (fl("qrollback", 0) != 1) return;
                Id addr = E->pawn_pc();
                if (!addr) return;
                if (!Q.rbAddr) Q.rbAddr = addr;
                else if (addr != *Q.rbAddr)
                {
                    Q.rbAddr = addr;
                    Q.rbCheckAt = t + 12;
                }
                SQ().rbAddrKnown = true;
                SQ().rbCheckPending = Q.rbCheckAt.has_value();
                if (Q.rbCheckAt && t >= *Q.rbCheckAt)
                {
                    Q.rbCheckAt.reset();
                    SQ().rbCheckPending = false;
                    qlogLoad();
                    auto gs = E->game_secs();
                    double newest = 0;
                    for (auto& x : Q.log)
                        if (x.t > newest) newest = x.t;
                    if (gs && *gs > 0 && newest > *gs + 1)
                    {
                        double gt = *gs;
                        std::vector<LogE> keep;
                        for (auto& x : Q.log)
                            if (x.t <= gt) keep.push_back(x);
                        log(F("quest.log_trunc why=host_new_pawn game_s=%.0f newest_s=%.0f dropped=%d", gt, newest, static_cast<int>(Q.log.size() - keep.size())));
                        Q.log = keep;
                        qlogRewrite();
                        rbBumpI("host_new_pawn");
                    }
                }
                return;
            }
            auto& M = SQ();
            if (fl("qrollback", 0) != 1)
            {
                if (M.rbWait) rbDoneI("qrollback_off");
                return;
            }
            std::string b = part("B");
            std::optional<long long> g, n;
            {
                size_t c = b.find(',');
                if (c != std::string::npos && c > 0 && all_digits(b.substr(0, c)))
                {
                    size_t e = c + 1;
                    while (e < b.size() && ldigit(b[e])) ++e;
                    if (e > c + 1)
                    {
                        g = std::atoll(b.substr(0, c).c_str());
                        n = std::atoll(b.substr(c + 1, e - c - 1).c_str());
                    }
                }
            }
            if (g)
            {
                if (!Q.rbSeen) Q.rbSeen = *g;
                else if (*g != *Q.rbSeen)
                {
                    Q.rbSeen = *g;
                    if (fl("qrbmode", 1) != 1 || fl("csave", 0) == 1)
                    {
                        if (fl("csave", 0) == 1)
                        {
                            M.csRb = true;
                            M.cuDone = false;
                        }
                        log(F("quest.rb_skip why=no_reload gen=%lld events=%lld", *g, *n));
                    }
                    else if (!M.rbWait)
                    {
                        Id pw = E->pawn_pc();
                        try { E->cp_flush("before_reload"); } catch (...) {}
                        M.cuDone = false;
                        M.seen.clear();
                        s2m_save::RbWait W;
                        W.at = t;
                        W.addr = pw;
                        W.n = static_cast<int>(*n);
                        M.rbWait = W;
                        M.rbQueue.emplace();
                        std::string e;
                        bool ok = E->load_last_save(e);
                        log(F("quest.rb_load ok=%d gen=%lld events=%lld%s", ok ? 1 : 0, *g, *n, ok ? "" : (" err=" + lf_q(e)).c_str()));
                        if (!ok) rbDoneI("load_last_save_failed");
                    }
                }
            }
            {
                std::optional<std::string> bcid;
                auto p = split_keep(b, ',');
                if (p.size() >= 3 && all_digits(p[0]) && all_digits(p[1]))
                {
                    std::string w;
                    for (char ch : p[2])
                    {
                        if (!lalnum(ch)) break;
                        w += ch;
                    }
                    if (!w.empty()) bcid = w;
                }
                if (bcid && fl("csave", 0) == 1 && M.apCid && *bcid != *M.apCid)
                {
                    auto& ap = E->applied();
                    int had = static_cast<int>(ap.size());
                    ap.clear();
                    log(F("quest.csave_reset why=campaign_changed from=%s to=%s dropped=%d", M.apCid->c_str(), bcid->c_str(), had));
                    M.apCid = *bcid;
                    M.csAhead.reset();
                    M.csRb = false;
                    M.cuDone = false;
                    M.csDirty = true;
                    M.csAt = now();
                }
            }
            if (M.rbWait)
            {
                auto& W = *M.rbWait;
                if (n) W.n = static_cast<int>(*n);
                if (W.n == 0 && rbReadyI()) rbDoneI("host_log_empty");
                else if (M.rbWait && fl("qnohold", 0) != 1 && W.addr && t - W.at > fl("qrbnl", 30) && E->pawn_pc() == W.addr && E->pawn_pc() != 0)
                    rbDoneI("no_save_loaded_" + num(fl("qrbnl", 30)) + "s");
                else if (M.rbWait && t - W.at > fl("qrbmax", 240)) rbDoneI("timeout");
            }
        }

        Qp& qpSt()
        {
            if (!S.qp) S.qp.emplace();
            return *S.qp;
        }

        void qpCmd(const std::vector<std::string>& t)
        {
            if (fl("qpick", 0) != 1) return;
            Qp& P = qpSt();
            double tn = now();
            if (t[0] == "L" && t.size() >= 2)
            {
                if (host()) return;
                auto& e = P.loc[t[1]];
                e.n += 1;
                e.at = tn;
                log(F("quest.qpick act=local_node node=%s count=%d", t[1].c_str(), e.n));
                return;
            }
            double kd = 0;
            if (t[0] != "D" || t.size() < 3 || !tonum(t[2], kd)) return;
            std::string ks = num(kd);
            std::string key = t[1] + "#" + ks;
            if (host())
            {
                auto& o = P.own[key];
                o.n += 1;
                o.at = tn;
                P.ownS[t[1]] = tn;
                log(F("quest.qpick act=host_pin node=%s pin=%s", t[1].c_str(), ks.c_str()));
                return;
            }
            if (qbOn())
            {
                log(F("quest.qpick act=skip why=qbranch_on node=%s pin=%s", t[1].c_str(), ks.c_str()));
                return;
            }
            log(F("quest.qpick act=skip why=qpick_removed node=%s pin=%s", t[1].c_str(), ks.c_str()));
        }

        bool qpSkipI(const std::optional<std::string>& sid)
        {
            if (fl("qpick", 0) != 1 || host() || !sid) return false;
            if (!S.qp) return false;
            Qp& P = *S.qp;
            auto it = P.loc.find(*sid);
            if (it == P.loc.end() || it->second.n <= 0) return false;
            if (now() - it->second.at > fl("qplkeep", 900))
            {
                P.loc.erase(it);
                return false;
            }
            it->second.n -= 1;
            P.skip += 1;
            return true;
        }

        std::string qpOut()
        {
            if (fl("qpick", 0) != 1 || host() || !S.qp) return "";
            Qp& P = *S.qp;
            double t = now();
            std::vector<QpOut> keep;
            std::vector<std::string> r;
            for (auto& o : P.out)
                if (t - o.at < 3)
                {
                    keep.push_back(o);
                    r.push_back(o.e);
                }
            P.out = keep;
            return r.empty() ? std::string() : "#QP:" + join(r, "|");
        }

        void qpTick()
        {
            if (fl("qpick", 0) != 1) return;
            Qp& P = qpSt();
            double t = now();
            if (!host())
            {
                if (E->lead_dlg()) P.leadUntil = t + fl("qplead", 5);
            }
            else
            {
                for (int v = 0, NV = nv(); v < NV; ++v)
                for (auto& ent : gm(partv(v, "QP"), '|'))
                {
                    std::string seq, sid, k;
                    if (!parse3(ent, seq, sid, k)) continue;
                    std::string sk = vpfx(v) + seq + ":" + sid + "#" + k;
                    if (P.seen.count(sk)) continue;
                    P.seen[sk] = t;
                    double kd = 0;
                    tonum(k, kd);
                    QpQ q;
                    q.sid = sid;
                    q.k = static_cast<long long>(kd);
                    q.key = sid + "#" + k;
                    q.seq = seq;
                    q.at = t;
                    P.q.push_back(q);
                    log(F("quest.qpick act=rx sid=%s pin=%s seq=%s%s wait_s=%s", sid.c_str(), k.c_str(), seq.c_str(), vwho(v).c_str(),
                          num(fl("qpwait", 8)).c_str()));
                }
                std::vector<QpQ> keep;
                for (auto& it : P.q)
                {
                    bool done = false;
                    auto o = P.own.find(it.key);
                    auto os = P.ownS.find(it.sid);
                    if (o != P.own.end() && o->second.n > 0 && t - o->second.at <= fl("qpkeep", 600))
                    {
                        o->second.n -= 1;
                        P.dup += 1;
                        done = true;
                        log(F("quest.qpick act=dup sid=%s pin=%lld seq=%s", it.sid.c_str(), it.k, it.seq.c_str()));
                    }
                    else if (os != P.ownS.end() && t - os->second <= fl("qpwait", 8) + (t - it.at))
                    {
                        P.div += 1;
                        done = true;
                        log(nola::LogLevel::Warn, F("quest.qpick act=div sid=%s pin=%lld seq=%s", it.sid.c_str(), it.k, it.seq.c_str()));
                    }
                    else if (t - it.at >= fl("qpwait", 8) && !(E->host_dlg_open() && t - it.at < fl("qpmax", 120)))
                    {
                        done = true;
                        log(F("quest.qpick act=drop why=qpick_removed sid=%s pin=%lld seq=%s", it.sid.c_str(), it.k, it.seq.c_str()));
                    }
                    if (!done) keep.push_back(it);
                }
                P.q = keep;
            }
            if (t - P.pruneAt >= 5)
            {
                P.pruneAt = t;
                for (auto it = P.seen.begin(); it != P.seen.end();) it = t - it->second > 60 ? P.seen.erase(it) : std::next(it);
                for (auto it = P.own.begin(); it != P.own.end();) it = t - it->second.at > fl("qpkeep", 600) ? P.own.erase(it) : std::next(it);
                for (auto it = P.ownS.begin(); it != P.ownS.end();) it = t - it->second > fl("qpkeep", 600) ? P.ownS.erase(it) : std::next(it);
                for (auto it = P.loc.begin(); it != P.loc.end();) it = (it->second.n <= 0 || t - it->second.at > fl("qplkeep", 900)) ? P.loc.erase(it) : std::next(it);
            }
        }

        std::string qiGive(const std::string& sid, int n, const std::string& why, bool match)
        {
            QiTab* T = qiTab();
            if (!T || fl("qigive", 1) != 1) return "ok=0 why=qigive_off";
            Id pw = E->pawn();
            if (!pw) return "ok=0 why=no_pawn";
            auto it = T->S.find(sid);
            int need = it != T->S.end() ? it->second : 1;
            int have = qiCount(pw, sid);
            int give = match ? (std::min(n, need) - have) : std::min(n, need - have);
            if (give <= 0) return F("ok=1 why=already_have have=%d need=%d", have, need);
            std::string e;
            bool ok = E->give(sid, give, e);
            int after = qiCount(pw, sid);
            return F("ok=%d have=%d after=%d req=%d need=%d via=%s%s", ok ? 1 : 0, have, after, give, need, lf_q(why).c_str(),
                     ok ? "" : (" err=" + lf_q(e)).c_str());
        }

        template <class T> void hotIn(T& X, const char* name, double t)
        {
            if (X.hotIn) return;
            X.hotIn = true;
            auto k = x0::hot::logic::unpack(x0::hot::logic::take(name));
            if (!k.ok) return;
            X.seq = std::max(X.seq, k.seq);
            for (auto& s : k.keys) X.seen[s] = t;
            log(F("quest.hot_in name=%s seq=%lld keys=%d", name, X.seq, static_cast<int>(k.keys.size())));
        }

        template <class T> void hotOut(T& X, const char* name)
        {
            if (x0::hot::logic::cur_gen() <= 0) return;
            std::string p = x0::hot::logic::pack(X.seq, x0::hot::logic::keys_of(X.seen));
            if (p == X.hotKept) return;
            X.hotKept = p;
            if (!x0::hot::logic::keep(name, p)) log(nola::LogLevel::Warn, F("quest.hot_out ok=0 why=over_limit name=%s bytes=%d", name, static_cast<int>(p.size())));
        }

        void qixIn(Qi& Q)
        {
            bool ok = false;
            auto x = x0::hot::logic::qix_unpack(x0::hot::logic::take("QIX"), ok);
            if (!ok) return;
            Q.based = x.based;
            for (auto& [sid, at, n] : x.sent) Q.sent[sid] = {at, n};
            for (auto& [e, has, t] : x.out) Q.out.push_back({e, has ? std::optional<double>(t) : std::nullopt});
            log(F("quest.hot_in name=QIX based=%d sent=%d queued=%d", Q.based ? 1 : 0, static_cast<int>(x.sent.size()), static_cast<int>(x.out.size())));
        }

        void qixOut(Qi& Q)
        {
            if (x0::hot::logic::cur_gen() <= 0) return;
            x0::hot::logic::QiX x;
            x.based = Q.based;
            for (auto& [sid, s] : Q.sent) x.sent.emplace_back(sid, s.at, s.n);
            for (auto& o : Q.out) x.out.emplace_back(o.e, o.untilT.has_value(), o.untilT.value_or(0.0));
            std::string p = x0::hot::logic::qix_pack(x);
            if (p == Q.hotKeptX) return;
            Q.hotKeptX = p;
            if (!x0::hot::logic::keep("QIX", p)) log(nola::LogLevel::Warn, F("quest.hot_out ok=0 why=over_limit name=QIX bytes=%d", static_cast<int>(p.size())));
        }

        DeadRes qgDead(Id pw, bool rebase)
        {
            DeadRes r;
            try { r = E->qg_dead(pw, rebase); } catch (...) { return DeadRes{}; }
            Qi& Q = S.qi;
            if (r.drop_pending) Q.pend.clear();
            if (r.rebase)
            {
                Q.based = false;
                Q.bn = 0;
                Q.sent.clear();
                Q.pend.clear();
            }
            return r;
        }

        void qiFwd(Qi& Q, const std::string& sid, int n, int v, const char* what)
        {
            Q.seq += 1;
            Q.out.push_back({std::to_string(Q.seq) + "," + sid + "," + std::to_string(n), std::nullopt});
            log(F("quest.qi_fwd mode=%s sid=%s n=%d pid=%d seq=%lld", what, sid.c_str(), n, E->view_pid(v), Q.seq));
        }

        void qmApply(QiTab& T, Qi& Q, const std::string& sid, int tc, const std::string& seq, double t)
        {
            Id pw = E->pawn();
            if (!pw) return;
            int have = qiCount(pw, sid);
            Q.pend.erase(sid);
            Q.re.erase(sid);
            Q.hold[sid] = t + 2 * fl("qmset", 3);
            std::string r;
            bool okApply = false;
            if (tc == have) { r = "act=noop"; okApply = true; }
            else if (tc > have)
            {
                std::string e;
                bool ok = E->give(sid, tc - have, e);
                okApply = ok;
                r = F("act=give ok=%d delta=%d%s", ok ? 1 : 0, tc - have, ok ? "" : (" err=" + lf_q(e)).c_str());
            }
            else if (host() && fl("qmrmhost", 0) != 1)
            {
                Q.sent[sid] = {t, have};
                Q.hold.erase(sid);
                log(F("quest.qimirror act=skip why=qmrmhost_off sid=%s target=%d have=%d seq=%s", sid.c_str(), tc, have, seq.c_str()));
                return;
            }
            else
            {
                int need = have - tc;
                int done = 0;
                if (fl("qinatrm", 1) == 1 && E->nat_rm(pw, sid, need, done) && done >= need)
                {
                    okApply = true;
                    r = F("act=nat_rm ok=1 removed=%d", done);
                }
                else if (T.norm.count(sid))
                {
                    Q.sent[sid] = {t, have};
                    Q.hold.erase(sid);
                    log(F("quest.qimirror act=skip why=no_rm_node sid=%s target=%d have=%d seq=%s", sid.c_str(), tc, have, seq.c_str()));
                    return;
                }
                else
                {
                    std::string e;
                    bool ok = aaCall("XStartQuestNodeBySID", "S2QI_" + sid, e);
                    okApply = ok;
                    if (ok && tc > 0) Q.re[sid] = {tc, t + fl("qmre", 1)};
                    r = F("act=s2qi_rm ok=%d%s%s", ok ? 1 : 0, ok ? "" : (" err=" + lf_q(e)).c_str(), (ok && tc > 0) ? F(" regive=%d", tc).c_str() : "");
                }
            }
            Q.sent[sid] = {t, okApply ? tc : have};
            if (!okApply) Q.hold.erase(sid);
            log(F("quest.qimirror %s sid=%s target=%d have=%d seq=%s", r.c_str(), sid.c_str(), tc, have, seq.c_str()));
        }

        bool qmLoad(Qi& Q, Id pw, double t)
        {
            Id a = pw;
            if (!Q.pAddr)
            {
                Q.pAddr = a;
                return false;
            }
            if (a != *Q.pAddr)
            {
                Q.pAddr = a;
                std::map<std::string, int> agr;
                int n = 0;
                if (!host() && E->n7_idle() && fl("qmagr", 0) == 1)
                {
                    for (auto& [sid, s] : Q.sent)
                        if (s.n > 0)
                        {
                            agr[sid] = s.n;
                            ++n;
                        }
                }
                Q.agr = agr;
                Q.based = false;
                Q.bn = 0;
                Q.sent.clear();
                Q.pend.clear();
                Q.hold.clear();
                Q.re.clear();
                Q.ldWait = t + fl("qmloadw", 8);
                Q.ldN += 1;
                log(F("quest.qmload act=new_pawn load=%d wait_s=%.0f restore=%d", Q.ldN, fl("qmloadw", 8), n));
            }
            if (Q.ldWait)
            {
                if (t < *Q.ldWait) return true;
                Q.ldWait.reset();
            }
            return false;
        }

        int qmTop(Qi& Q, const std::string& sid, int n, double t)
        {
            auto it = Q.agr.find(sid);
            if (it == Q.agr.end()) return n;
            int want = it->second;
            Q.agr.erase(it);
            if (n >= want) return n;
            std::string e;
            bool ok = E->give(sid, want - n, e);
            Q.hold[sid] = t + 2 * fl("qmset", 3);
            log(F("quest.qmload act=restore ok=%d sid=%s from=%d to=%d%s", ok ? 1 : 0, sid.c_str(), n, want, ok ? "" : (" err=" + lf_q(e)).c_str()));
            return ok ? want : n;
        }

        struct QiSnap
        {
            Id pw = 0;
            std::map<std::string, int> nat;
            bool has = false;
            explicit QiSnap(Id p) : pw(p) { if (pw) has = E->inv_counts(pw, nat); }
            int get(const std::string& sid) const
            {
                if (!has) return qiCount(pw, sid);
                auto it = nat.find(sid);
                return it != nat.end() ? it->second : 0;
            }
        };

        bool parseQiAuth(const std::string& ent, uint64_t& ver, std::map<std::string, int>& inv)
        {
            if (ent.size() < 3 || ent[0] != 'v' || ent[1] != ',') return false;
            size_t sc = ent.find(';', 2);
            if (sc == std::string::npos) return false;
            std::string vs = ent.substr(2, sc - 2);
            if (!all_digits(vs)) return false;
            ver = std::strtoull(vs.c_str(), nullptr, 10);
            inv.clear();
            for (const auto& kv : gm(ent.substr(sc + 1), ','))
            {
                size_t eq = kv.find('=');
                if (eq == std::string::npos || eq == 0 || eq + 1 >= kv.size()) continue;
                std::string sid = kv.substr(0, eq), ns = kv.substr(eq + 1);
                if (!all_digits(ns)) continue;
                int n = std::atoi(ns.c_str());
                if (n > 0) inv[sid] = n;
            }
            return true;
        }

        bool parseQiClaim(const std::string& ent, std::string& seq, std::string& sid, int& n)
        {
            if (ent.size() < 5 || ent[0] != 'c' || ent[1] != ',') return false;
            std::string ns;
            if (!parse3(ent.substr(2), seq, sid, ns)) return false;
            n = std::atoi(ns.c_str());
            return n > 0;
        }

        void qmTick(QiTab& T, Qi& Q, double t)
        {
            double set = fl("qmset", 3);
            const bool authMode = fl("qihostauth", 0) == 1;
            int NV = nv();
            if (authMode)
            {
                int sess = E->peer_sessions();
                if (Q.authSess != sess)
                {
                    Q.authSess = sess;
                    if (!host()) Q.authVer = 0;
                }
            }
            for (int v = 0; v < NV; ++v)
            for (auto& ent : gm(partv(v, "QI"), '|'))
            {
                if (authMode && !host() && ent.size() >= 3 && ent[0] == 'v' && ent[1] == ',')
                {
                    uint64_t ver = 0;
                    std::map<std::string, int> hinv;
                    if (parseQiAuth(ent, ver, hinv) && ver != Q.authVer)
                    {
                        Id pw = E->pawn();
                        if (pw && !qgDead(pw, false).skip)
                        {
                            QiSnap snap(pw);
                            std::set<std::string> keys;
                            for (const auto& kv : hinv)
                            {
                                keys.insert(kv.first);
                                if (!T.S.count(kv.first)) T.set_S(kv.first, std::max(1, kv.second));
                            }
                            if (snap.has)
                            {
                                for (const auto& kv : snap.nat)
                                    if (kv.second > 0 && T.S.count(kv.first)) keys.insert(kv.first);
                            }
                            for (const auto& kv : Q.sent)
                                if (kv.second.n > 0) keys.insert(kv.first);
                            for (const auto& sid : keys)
                            {
                                int want = hinv.count(sid) ? hinv[sid] : 0;
                                int have = snap.get(sid);
                                if (have != want) qmApply(T, Q, sid, want, "v" + std::to_string(ver), t);
                                else Q.sent[sid] = {t, have};
                            }
                            Q.authVer = ver;
                            Q.authInv = std::move(hinv);
                        }
                    }
                    continue;
                }
                std::string sk = vpfx(v) + ent;
                if (Q.seen.count(sk)) continue;
                Q.seen[sk] = t;
                std::string seq, sid, n;
                int cnt = 0;
                if (authMode && host() && parseQiClaim(ent, seq, sid, cnt))
                {
                    if (!T.S.count(sid)) T.set_S(sid, std::max(1, cnt));
                    Id pw = E->pawn();
                    int have = pw ? qiCount(pw, sid) : 0;
                    if (cnt > have) qmApply(T, Q, sid, cnt, "c" + seq, t);
                    continue;
                }
                if (parse3(ent, seq, sid, n) && T.S.count(sid))
                {
                    int target = std::atoi(n.c_str());
                    if (authMode && !host()) continue;
                    int had = NV > 1 && E->pawn() ? qiCount(E->pawn(), sid) : 0;
                    qmApply(T, Q, sid, target, seq, t);
                    if (NV > 1 && !authMode && E->pawn() && had != target) qiFwd(Q, sid, target, v, "qimirror");
                }
                else if (parse3(ent, seq, sid, n)) log("quest.qimirror act=skip why=not_listed raw=" + lf_q(ent));
            }
            for (auto it = Q.seen.begin(); it != Q.seen.end();) it = t - it->second > 60 ? Q.seen.erase(it) : std::next(it);
            for (auto it = Q.re.begin(); it != Q.re.end();)
            {
                if (t >= it->second.at)
                {
                    std::string sid = it->first, e;
                    int n = it->second.n;
                    it = Q.re.erase(it);
                    bool ok = E->give(sid, n, e);
                    log(F("quest.qimirror act=regive ok=%d sid=%s n=%d", ok ? 1 : 0, sid.c_str(), n));
                }
                else ++it;
            }
            if (t < Q.at) return;
            Q.at = t + fl("qisec", 0.5);
            Id pw = E->pawn();
            if (!pw) return;
            if (fl("qmload", 1) == 1 && qmLoad(Q, pw, t)) return;
            if (qgDead(pw, true).skip) return;
            size_t nL = T.list.size();
            if (nL == 0) return;
            if (fl("qilivebit", 1) == 1)
            {
                std::vector<std::string> liveQ;
                if (E->nat_quest_sids(pw, liveQ))
                    for (const auto& s : liveQ)
                        if (!T.S.count(s))
                        {
                            T.set_S(s, 1);
                            T.list.push_back(s);
                            nL = T.list.size();
                        }
            }
            QiSnap snap(pw);
            std::set<std::string> look;
            std::vector<std::string> order;
            auto add = [&](const std::string& sid) {
                if (look.insert(sid).second) order.push_back(sid);
            };
            if (snap.has)
            {
                if (!Q.based)
                {
                    for (const auto& [sid, cnt] : snap.nat)
                    {
                        if (!T.S.count(sid)) continue;
                        int n = cnt;
                        if (Q.agr.count(sid))
                        {
                            n = qmTop(Q, sid, n, t);
                            snap.nat[sid] = n;
                        }
                        if (n > 0) Q.sent[sid] = {t, n};
                    }
                    for (auto it = Q.agr.begin(); it != Q.agr.end();)
                    {
                        std::string sid = it->first;
                        ++it;
                        if (!T.S.count(sid)) continue;
                        int n = qmTop(Q, sid, 0, t);
                        if (n > 0) { snap.nat[sid] = n; Q.sent[sid] = {t, n}; }
                    }
                    Q.bn = static_cast<int>(nL);
                    Q.based = true;
                    log("quest.qimirror act=base_ready native=1 items=" + std::to_string(nL));
                }
                else
                {
                    for (const auto& [sid, cnt] : snap.nat)
                        if (cnt > 0 && T.S.count(sid)) add(sid);
                }
            }
            else
            {
                size_t lim = std::min(static_cast<size_t>(std::max(0.0, fl("qiper", 80))), nL);
                for (size_t k = 0; k < lim; ++k)
                {
                    Q.i = Q.i % nL + 1;
                    const std::string& sid = T.list[Q.i - 1];
                    if (!Q.based)
                    {
                        int n = snap.get(sid);
                        if (Q.agr.count(sid))
                        {
                            n = qmTop(Q, sid, n, t);
                            if (snap.has) snap.nat[sid] = n;
                        }
                        if (n > 0) Q.sent[sid] = {t, n};
                        Q.bn += 1;
                        if (static_cast<size_t>(Q.bn) >= nL)
                        {
                            Q.based = true;
                            log("quest.qimirror act=base_ready native=0 items=" + std::to_string(nL));
                        }
                    }
                    else add(sid);
                }
            }
            if (!Q.based) return;
            for (auto& [sid, s] : Q.sent)
                if (s.n > 0) add(sid);
            for (auto& [sid, p] : Q.pend) add(sid);
            for (auto& sid : order)
            {
                int n = snap.get(sid);
                auto si = Q.sent.find(sid);
                int base = si != Q.sent.end() ? si->second.n : 0;
                auto h = Q.hold.find(sid);
                if ((h != Q.hold.end() && h->second > t) || Q.re.count(sid)) {}
                else if (n != base)
                {
                    auto p = Q.pend.find(sid);
                    if (p == Q.pend.end() || p->second.n != n) Q.pend[sid] = {n, t};
                    else if (t - p->second.at >= set)
                    {
                        Q.pend.erase(p);
                        Q.sent[sid] = {t, n};
                        if (authMode)
                        {
                            if (!host())
                            {
                                int hKnown = Q.authInv.count(sid) ? Q.authInv[sid] : 0;
                                if (n > hKnown)
                                {
                                    Q.seq += 1;
                                    Q.out.push_back({"c," + std::to_string(Q.seq) + "," + sid + "," + std::to_string(n), std::nullopt});
                                    log(F("quest.qimirror act=claim sid=%s n=%d seq=%lld", sid.c_str(), n, Q.seq));
                                }
                            }
                        }
                        else
                        {
                            Q.seq += 1;
                            Q.out.push_back({std::to_string(Q.seq) + "," + sid + "," + std::to_string(n), std::nullopt});
                            log(F("quest.qimirror act=tx sid=%s from=%d to=%d settle_s=%.0f seq=%lld", sid.c_str(), base, n, set, Q.seq));
                        }
                    }
                }
                else if (Q.pend.count(sid))
                {
                    Q.pend.erase(sid);
                    log(F("quest.qimirror act=revert sid=%s n=%d settle_s=%.0f", sid.c_str(), n, set));
                }
            }
            if (authMode && host())
            {
                std::map<std::string, int> cur;
                if (snap.has)
                {
                    for (const auto& [sid, cnt] : snap.nat)
                        if (cnt > 0 && T.S.count(sid)) cur[sid] = cnt;
                }
                else
                {
                    for (const auto& [sid, s] : Q.sent)
                        if (s.n > 0) cur[sid] = s.n;
                }
                if (Q.authVer == 0 || cur != Q.authInv)
                {
                    Q.authInv = std::move(cur);
                    Q.authVer += 1;
                    std::string s = "v," + std::to_string(Q.authVer) + ";";
                    bool first = true;
                    for (const auto& kv : Q.authInv)
                    {
                        if (!first) s.push_back(',');
                        first = false;
                        s += kv.first + "=" + std::to_string(kv.second);
                    }
                    Q.authOut = std::move(s);
                }
            }
        }

        void ldQi(QiTab& T, Qi& Q, double t)
        {
            if (fl("qimirror", 0) == 1)
            {
                qmTick(T, Q, t);
                return;
            }
            int NV = nv();
            for (int v = 0; v < NV; ++v)
            for (auto& ent : gm(partv(v, "QI"), '|'))
            {
                std::string sk = vpfx(v) + ent;
                if (Q.seen.count(sk)) continue;
                Q.seen[sk] = t;
                std::string seq, sid, ns;
                if (parse3(ent, seq, sid, ns) && T.S.count(sid))
                {
                    int n = std::atoi(ns.c_str());
                    int had = NV > 1 && E->pawn() ? qiCount(E->pawn(), sid) : 0;
                    std::string r = qiGive(sid, n, "peer_copy", true);
                    int c = qiCount(E->pawn(), sid);
                    Q.sent[sid] = {t, std::max(c, std::min(n, T.S[sid]))};
                    log(F("quest.qi_copy act=rx sid=%s n=%d seq=%s%s %s", sid.c_str(), n, seq.c_str(), vwho(v).c_str(), r.c_str()));
                    if (NV > 1 && n > had) qiFwd(Q, sid, n, v, "lead");
                }
                else if (parse3(ent, seq, sid, ns)) log("quest.qi_copy act=skip why=not_listed raw=" + lf_q(ent));
            }
            for (auto it = Q.seen.begin(); it != Q.seen.end();) it = t - it->second > 60 ? Q.seen.erase(it) : std::next(it);
            if (t < Q.at) return;
            Q.at = t + fl("qisec", 0.5);
            Id pw = E->pawn();
            if (!pw) return;
            if (qgDead(pw, true).skip) return;
            size_t nL = T.list.size();
            if (nL == 0) return;
            QiSnap snap(pw);
            size_t lim = std::min(static_cast<size_t>(std::max(0.0, fl("qiper", 80))), nL);
            for (size_t k = 0; k < lim; ++k)
            {
                Q.i = Q.i % nL + 1;
                const std::string& sid = T.list[Q.i - 1];
                int n = snap.get(sid);
                auto si = Q.sent.find(sid);
                if (!Q.based)
                {
                    if (n > 0) Q.sent[sid] = {t, n};
                    Q.bn += 1;
                    if (static_cast<size_t>(Q.bn) >= nL)
                    {
                        Q.based = true;
                        log("quest.qi_copy act=base_ready items=" + std::to_string(nL));
                    }
                }
                else if (n > (si != Q.sent.end() ? si->second.n : 0))
                {
                    Q.sent[sid] = {t, n};
                    Q.seq += 1;
                    Q.out.push_back({std::to_string(Q.seq) + "," + sid + "," + std::to_string(n), std::nullopt});
                    log(F("quest.qi_copy act=tx sid=%s n=%d seq=%lld", sid.c_str(), n, Q.seq));
                }
                else if (si != Q.sent.end() && n < si->second.n) si->second.n = n;
            }
        }

        void qiTickRun()
        {
            if (fl("qitem", 0) != 1 && fl("lead", 0) != 1) return;
            QiTab* T = qiTab();
            if (!T) return;
            Qi& Q = S.qi;
            double t = now();
            if (fl("lead", 0) == 1)
            {
                ldQi(*T, Q, t);
                return;
            }
            if (host())
            {
                for (int v = 0, NV = nv(); v < NV; ++v)
                for (auto& ent : gm(partv(v, "QI"), '|'))
                {
                    std::string sk = vpfx(v) + ent;
                    if (Q.seen.count(sk)) continue;
                    Q.seen[sk] = t;
                    std::string seq, sid, n;
                    if (parse3(ent, seq, sid, n) && T->S.count(sid))
                        log(F("quest.qitem act=rx sid=%s n=%s seq=%s%s %s", sid.c_str(), n.c_str(), seq.c_str(), vwho(v).c_str(),
                              qiGive(sid, std::atoi(n.c_str()), "client_relay", false).c_str()));
                    else if (parse3(ent, seq, sid, n)) log("quest.qitem act=skip why=not_listed raw=" + lf_q(ent));
                }
                for (auto it = Q.seen.begin(); it != Q.seen.end();) it = t - it->second > 60 ? Q.seen.erase(it) : std::next(it);
                return;
            }
            if (t < Q.at) return;
            Q.at = t + fl("qisec", 0.5);
            Id pw = E->pawn();
            if (!pw) return;
            if (qgDead(pw, false).skip) return;
            size_t nL = T->list.size();
            if (nL == 0) return;
            size_t lim = std::min(static_cast<size_t>(std::max(0.0, fl("qiper", 80))), nL);
            QiSnap snap(pw);
            for (size_t k = 0; k < lim; ++k)
            {
                Q.i = Q.i % nL + 1;
                const std::string& sid = T->list[Q.i - 1];
                int n = snap.get(sid);
                auto si = Q.sent.find(sid);
                if (n > 0)
                {
                    bool had = si != Q.sent.end();
                    if (!had || t - si->second.at > fl("qire", 20) || n > si->second.n)
                    {
                        Q.sent[sid] = {t, n};
                        Q.seq += 1;
                        Q.out.push_back({std::to_string(Q.seq) + "," + sid + "," + std::to_string(n), std::nullopt});
                        std::string rm = "rm=off";
                        if (fl("qirm", 1) == 1)
                        {
                            int done = 0;
                            if (fl("qinatrm", 1) == 1 && E->nat_rm(pw, sid, n, done) && done >= n)
                                rm = F("rm=nat_rm removed=%d", done);
                            else if (T->norm.count(sid))
                                rm = "rm=no_node";
                            else
                            {
                                std::string e;
                                bool ok = aaCall("XStartQuestNodeBySID", "S2QI_" + sid, e);
                                rm = F("rm=s2qi ok=%d%s", ok ? 1 : 0, ok ? "" : (" err=" + lf_q(e)).c_str());
                            }
                        }
                        else if (T->norm.count(sid)) rm = "rm=no_node";
                        log(F("quest.qitem act=tx sid=%s n=%d seq=%lld repeat=%d %s", sid.c_str(), n, Q.seq, had ? 1 : 0, rm.c_str()));
                    }
                }
                else if (si != Q.sent.end() && si->second.n > 0)
                {
                    log(F("quest.qitem act=gone sid=%s dt_s=%.1f", sid.c_str(), t - si->second.at));
                    si->second.n = 0;
                }
            }
        }

        void qiTick()
        {
            bool first = !S.qi.hotIn;
            hotIn(S.qi, "QI", now());
            if (first) qixIn(S.qi);
            qiTickRun();
            hotOut(S.qi, "QI");
            qixOut(S.qi);
        }

        std::string qiOut()
        {
            if (fl("lead", 0) != 1 && (fl("qitem", 0) != 1 || host())) return "";
            Qi& Q = S.qi;
            double t = now();
            std::vector<QiOut> keep;
            std::vector<std::string> r;
            if (host() && fl("qihostauth", 0) == 1 && !Q.authOut.empty()) r.push_back(Q.authOut);
            for (auto& o : Q.out)
            {
                if (r.size() < 8 && !o.untilT) o.untilT = t + fl("resend", 4);
                if (!o.untilT) keep.push_back(o);
                else if (t < *o.untilT)
                {
                    keep.push_back(o);
                    r.push_back(o.e);
                }
            }
            Q.out = keep;
            return r.empty() ? std::string() : "#QI:" + join(r, "|");
        }

        QdrTab* qdrTab()
        {
            if (S.qdrLoaded != 0) return S.qdrLoaded > 0 ? &S.qdrt : nullptr;
            S.qdrLoaded = -1;
            std::string text, err;
            std::vector<D1Row> rows;
            if (!E->data("s2u_qdrop.tsv", text)) err = "not_found";
            else if (!d1_parse(text, rows, err)) {}
            QdrTab T;
            std::set<std::string> ids;
            bool hasD = false;
            if (err.empty())
                for (auto& r : rows)
                    if (r.key.size() >= 2 && r.key[0] == "D")
                    {
                        ids.insert(r.key[1]);
                        hasD = true;
                    }
            if (err.empty() && !hasD) err = "missing_D";
            if (!err.empty())
            {
                log(nola::LogLevel::Warn, "quest.qdrop_load ok=0 file=s2u_qdrop.tsv err=" + lf_q(err));
                return nullptr;
            }
            T.list.assign(ids.begin(), ids.end());
            S.qdrt = std::move(T);
            S.qdrLoaded = 1;
            log(F("quest.qdrop_load ok=1 items=%d", static_cast<int>(S.qdrt.list.size())));
            return &S.qdrt;
        }

        std::pair<int, int> qdrSet(Qdh& Q, bool onv)
        {
            int n = 0, okN = 0;
            bool aa = E->aa_present();
            for (auto& [sid, c] : Q.held)
            {
                ++n;
                std::string e;
                if (aa && E->aa("XStartQuestNodeBySID", (onv ? "S2QD0_" : "S2QD1_") + sid, e) == call_ok) ++okN;
            }
            return {okN, n};
        }

        void qdrEnd(Qdh& Q, const std::string& why)
        {
            if (Q.st && (*Q.st == "drop" || *Q.st == "win"))
            {
                auto [okN, n] = qdrSet(Q, false);
                log(F("quest.qdrop act=end why=%s restored=%d total=%d", lf_q(why).c_str(), okN, n));
            }
            else log("quest.qdrop act=cancel why=" + lf_q(why));
            Q.st.reset();
            Q.held.clear();
            Q.needUp = E->key_d();
        }

        void qdrRun(Qdh& Q)
        {
            QdrTab* T = qdrTab();
            if (!T) return;
            if (!g_qdropKey)
            {
                g_qdropKey = E->bind_d();
                log("quest.qdrop act=bind_key key=D res=" + lf_q(*g_qdropKey));
            }
            double t = now();
            Id addr = E->pawn();
            if (Q.st && (!Q.addr || addr != *Q.addr))
            {
                if (!addr) return;
                qdrEnd(Q, "new_pawn");
                return;
            }
            if (!addr) return;
            std::optional<double> kAt = S.qdrKeyAt;
            if (!Q.st)
            {
                if (Q.needUp)
                {
                    if (E->key_d())
                    {
                        Q.used = kAt;
                        return;
                    }
                    Q.needUp = false;
                }
                if (!kAt || (Q.used && *kAt == *Q.used)) return;
                Q.used = kAt;
                if (t - *kAt > 0.5) return;
                if (!E->inv_open()) return;
                Id hv = E->hovered();
                if (!hv) return;
                std::map<std::string, int> held;
                int nh = 0;
                QiSnap snap(addr);
                for (auto& sid : T->list)
                {
                    int n = snap.get(sid);
                    if (n > 0)
                    {
                        held[sid] = n;
                        ++nh;
                    }
                }
                if (nh == 0) return;
                Q.st = "hold";
                Q.t0 = *kAt;
                Q.hv = hv;
                Q.held = held;
                Q.addr = addr;
                Q.n += 1;
                try { E->qf_arm("qdrop"); } catch (...) {}
                return;
            }
            Q.used = kAt;
            bool w = E->inv_open();
            if (*Q.st == "hold")
            {
                if (!E->key_d())
                {
                    qdrEnd(Q, F("key_up_early_%dms", static_cast<int>(fl("qdrophold", 1000))));
                    return;
                }
                if (!w || E->hovered() != Q.hv)
                {
                    qdrEnd(Q, "inv_closed_or_hover_changed");
                    return;
                }
                if ((t - Q.t0) * 1000 < fl("qdrophold", 1000)) return;
                auto [okN, n] = qdrSet(Q, true);
                Q.st = "drop";
                Q.callAt = t + 0.1;
                Q.chkEnd.reset();
                Q.capT = t + fl("qdropwin", 4) + 10;
                Q.via = "?";
                log(F("quest.qdrop act=unlock n=%d unlocked=%d total=%d", Q.n, okN, n));
                return;
            }
            {
                QiSnap snap(addr);
                for (auto& [sid, n0] : Q.held)
                {
                    int n = snap.get(sid);
                    if (n < n0)
                    {
                        Q.drops += 1;
                        std::string why = F("dropped:%s:%d->%d:#%d:%s", sid.c_str(), n0, n, Q.drops, Q.via.c_str());
                        qdrEnd(Q, why);
                        return;
                    }
                }
            }
            if (!w)
            {
                qdrEnd(Q, "inv_closed");
                return;
            }
            if (t >= Q.capT)
            {
                qdrEnd(Q, "timeout");
                return;
            }
            if (*Q.st == "drop")
            {
                if (Q.callAt && t >= *Q.callAt)
                {
                    Q.callAt.reset();
                    Q.chkEnd = t + 0.6;
                    double fnI = fl("qdropfn", 1);
                    const char* fn = fnI == 1 ? "UIInventoryDropItem" : (fnI == 2 ? "OnDropItemHoldTriggered" : nullptr);
                    if (!fn)
                    {
                        Q.chkEnd = t;
                        return;
                    }
                    if (E->hovered() != Q.hv)
                    {
                        log("quest.qdrop act=skip why=hover_changed");
                        Q.chkEnd = t;
                        return;
                    }
                    std::string e;
                    bool ok = E->inv_call(fn, e);
                    Q.via = fn;
                    Q.calls += 1;
                    if (!ok) log(nola::LogLevel::Warn, F("quest.qdrop act=call ok=0 fn=%s err=%s", fn, lf_q(e).c_str()));
                }
                else if (Q.chkEnd && t >= *Q.chkEnd)
                {
                    Q.st = "win";
                    Q.relAt.reset();
                    Q.via = "tap_window";
                    Q.fb += 1;
                    log(F("quest.qdrop act=window win_s=%d", static_cast<int>(fl("qdropwin", 4))));
                }
                return;
            }
            if (E->key_d()) Q.relAt.reset();
            else if (!Q.relAt) Q.relAt = t;
            if (Q.relAt && t - *Q.relAt >= fl("qdropwin", 4)) qdrEnd(Q, "window_expired");
        }

        void qdrTick()
        {
            if (fl("qdrop", 1) != 1) return;
            if (!S.qdh) S.qdh.emplace();
            Qdh& Q = *S.qdh;
            try
            {
                qdrRun(Q);
            }
            catch (const std::exception& e)
            {
                Q.err += 1;
                if (Q.err <= 5) log(nola::LogLevel::Error, "quest.qdrop ok=0 err=" + lf_q(e.what()));
            }
        }

        Rw& rwInit()
        {
            if (!S.rw) S.rw.emplace();
            return *S.rw;
        }

        void questFinishedI(const std::string& quest)
        {
            Rw& R = rwInit();
            R.pend.push_back({quest, now()});
        }

        std::string invDelta(const std::map<std::string, int>& a, const std::map<std::string, int>& b)
        {
            QiTab* qt = qiTab();
            std::vector<std::string> r;
            for (auto& [s, n] : b)
            {
                if (qt && qt->S.count(s)) continue;
                auto it = a.find(s);
                int d = n - (it != a.end() ? it->second : 0);
                if (d > 0) r.push_back(s + "x" + std::to_string(d));
            }
            std::sort(r.begin(), r.end());
            return join(r, ",");
        }

        void rewardTickRun();

        void rewardTick()
        {
            if (fl("qreward", 1) != 1) return;
            hotIn(rwInit(), "RW", now());
            rewardTickRun();
            hotOut(rwInit(), "RW");
        }

        void rwLedgerLoad(Rw& R)
        {
            if (R.ledLoaded) return;
            R.ledLoaded = true;
            std::string txt;
            if (!E->read("rw_ledger.txt", txt)) return;
            for (const auto& ln : lines(txt))
            {
                auto c = split_keep(ln, '\t');
                if (c.size() < 5 || !all_digits(c[0]) || !all_digits(c[1]) || !all_digits(c[3])) continue;
                RwLed l;
                l.seq = std::atoll(c[0].c_str());
                l.logN = static_cast<size_t>(std::strtoull(c[1].c_str(), nullptr, 10));
                l.q = c[2];
                l.dm = std::atoll(c[3].c_str());
                l.items = c[4];
                if (l.seq > R.seq) R.seq = l.seq;
                R.ledger.push_back(std::move(l));
            }
        }

        void rwSeenLoad(Rw& R)
        {
            if (R.seenLoaded) return;
            R.seenLoaded = true;
            std::string txt;
            if (!E->read("rw_seen.txt", txt)) return;
            for (const auto& ln : lines(txt))
                if (!ln.empty()) R.seenDisk.insert(ln);
        }

        std::string rwPeerCid()
        {
            std::string b = part("B");
            auto p = split_keep(b, ',');
            return p.size() >= 6 && !p[5].empty() && p[5] != "-" ? p[5] : std::string("c0");
        }

        void rewardTickRun()
        {
            Rw& R = rwInit();
            double t = now();
            Id pw = E->pawn();
            if (!pw) return;
            const bool ledOn = fl("qrwledger", 0) == 1;
            if (host())
            {
                if (ledOn)
                {
                    rwLedgerLoad(R);
                    int NV = std::min(4, std::max(1, nv()));
                    for (int v = 0; v < NV; ++v)
                    {
                        int sv = E->peer_sessions_v(v);
                        if (sv != R.peerSess[v])
                        {
                            R.peerSess[v] = sv;
                            if (sv > 0 && !R.ledger.empty()) R.replayUntil = t + 15.0;
                        }
                    }
                }
                if (t >= R.snapAt)
                {
                    R.snapAt = t + 3;
                    Inv iv = E->inv_snap(pw);
                    R.snaps.push_back({t, iv.items, iv.money});
                    while (R.snaps.size() > 8) R.snaps.erase(R.snaps.begin());
                }
                for (size_t i = R.pend.size(); i-- > 0;)
                {
                    RwPend p = R.pend[i];
                    if (t - p.at >= 3)
                    {
                        R.pend.erase(R.pend.begin() + static_cast<long>(i));
                        const RwSnap* base = nullptr;
                        for (auto& s : R.snaps)
                            if (s.t <= p.at - 6) base = &s;
                        if (!base && !R.snaps.empty()) base = &R.snaps[0];
                        if (base)
                        {
                            Inv iv = E->inv_snap(pw);
                            std::string items = invDelta(base->items, iv.items);
                            long long dm = static_cast<long long>(std::floor((iv.money - base->money) + 0.5));
                            if (dm < 0) dm = 0;
                            if (dm == 0 && items.empty()) log("quest.reward act=skip why=no_gain quest=" + lf_q(p.q));
                            else
                            {
                                R.seq += 1;
                                std::string e = F("%lld;%s;%lld;%s", R.seq, p.q.c_str(), dm, items.c_str());
                                R.out.push_back({e, t + fl("resend", 6)});
                                if (ledOn)
                                {
                                    qlogLoad();
                                    RwLed l{R.seq, S.qs.log.size(), p.q, dm, items};
                                    R.ledger.push_back(l);
                                    E->append("rw_ledger.txt", F("%lld\t%zu\t%s\t%lld\t%s\n", l.seq, l.logN, l.q.c_str(), l.dm, l.items.c_str()));
                                }
                                log(F("quest.reward act=tx quest=%s base_s=%.0f money=%lld items=%s", p.q.c_str(), p.at - base->t, dm,
                                      items.empty() ? "-" : lf_q(items).c_str()));
                            }
                        }
                    }
                }
            }
            if (!host() || fl("rwtest", 0) == 1)
            {
                if (ledOn && !host()) rwSeenLoad(R);
                std::string cid = ledOn ? rwPeerCid() : std::string();
                for (auto& ent : gm(part("W"), '|'))
                {
                    if (R.seen.count(ent)) continue;
                    R.seen[ent] = t;
                    auto p = split_keep(ent, ';');
                    if (p.size() < 4) continue;
                    std::string items = ent.substr(p[0].size() + p[1].size() + p[2].size() + 3);
                    if (!all_digits(p[0]) || p[1].empty() || !all_digits(p[2])) continue;
                    const std::string& q = p[1];
                    std::string dkey = cid + ":" + p[0] + ":" + q;
                    if (ledOn && !host() && R.seenDisk.count(dkey)) continue;
                    if (E->n7_rw(q)) continue;
                    if (ledOn && !host())
                    {
                        R.seenDisk.insert(dkey);
                        E->append("rw_seen.txt", dkey + "\n");
                    }
                    double m0 = E->money(pw);
                    long long dm = std::atoll(p[2].c_str());
                    if (dm > 0) E->add_money(pw, dm);
                    double m1 = E->money(pw);
                    std::vector<std::string> got;
                    size_t i = 0;
                    auto w = [](char c) { return lalnum(c) || c == '_' || c == '-'; };
                    while (i < items.size())
                    {
                        if (!w(items[i]))
                        {
                            ++i;
                            continue;
                        }
                        size_t j = i;
                        while (j < items.size() && w(items[j])) ++j;
                        size_t k = j;
                        while (k > i + 1 && !(items[k - 1] == 'x' && k < j && ldigit(items[k]))) --k;
                        if (k <= i + 1)
                        {
                            i = j;
                            continue;
                        }
                        size_t xk = k - 1, d = k;
                        while (d < items.size() && ldigit(items[d])) ++d;
                        std::string sid = items.substr(i, xk - i), nn = items.substr(k, d - k), e;
                        bool ok = E->give(sid, std::atoi(nn.c_str()), e);
                        got.push_back(sid + "+" + nn + (ok ? "" : ":err"));
                        i = d;
                    }
                    log(F("quest.reward act=rx quest=%s money_from=%.0f money_to=%.0f items=%s", q.c_str(), m0, m1, got.empty() ? "-" : lf_q(join(got, ",")).c_str()));
                }
                for (auto it = R.seen.begin(); it != R.seen.end();) it = t - it->second > 30 ? R.seen.erase(it) : std::next(it);
            }
        }

        std::string rewardOut()
        {
            if (!S.rw || fl("qreward", 1) != 1 || !host()) return "";
            double t = now();
            std::vector<std::string> r;
            std::set<std::string> dup;
            for (auto& o : S.rw->out)
                if (t < o.untilT && dup.insert(o.e).second) r.push_back(o.e);
            if (fl("qrwledger", 0) == 1 && t < S.rw->replayUntil && !S.rw->ledger.empty())
            {
                size_t start = S.rw->ledger.size() > 16 ? S.rw->ledger.size() - 16 : 0;
                for (size_t i = start; i < S.rw->ledger.size(); ++i)
                {
                    const auto& l = S.rw->ledger[i];
                    std::string e = F("%lld;%s;%lld;%s", l.seq, l.q.c_str(), l.dm, l.items.c_str());
                    if (dup.insert(e).second) r.push_back(std::move(e));
                }
            }
            return r.empty() ? std::string() : "#W:" + join(r, "|");
        }

        template <class Fn> void guarded(const char* name, int* counter, const char*, Fn&& fn)
        {
            try
            {
                fn();
            }
            catch (const std::exception& e)
            {
                if (!counter) return;
                *counter += 1;
                if (*counter <= 5) log(nola::LogLevel::Error, F("quest.err fn=%s err=%s", name, lf_q(e.what()).c_str()));
            }
            catch (...)
            {
                if (!counter) return;
                *counter += 1;
                if (*counter <= 5) log(nola::LogLevel::Error, F("quest.err fn=%s err=unknown", name));
            }
        }
    }

    Hooks& hooks() { return g_hooks; }
    bool busy_of(const BusyIn& in, std::string& why)
    {
        bool view = false;
        for (const auto& v : in.views)
            if (s2m_dlgview::shown(v.first, v.second)) view = true;
        if (in.lead_dlg || in.host_dlg || view)
        {
            why = "dialog";
            return true;
        }
        if (in.cine || in.pc_cine)
        {
            why = "cinematic";
            return true;
        }
        return false;
    }
    void bind(Env* env) { E = env; }
    Env* env() { return E; }

    void reset()
    {
        S = State();
        g_qitLoaded = 0;
        g_qit = QiTab();
        g_qlogBase.reset();
        g_qdropKey.reset();
        g_evLoaded = 0;
        g_ev.clear();
        g_cuApply = false;
        if (E) E->reset_qg();
    }

    void role_changed()
    {
        if (E)
        {
            E->trig_hold_set({});
            E->reset_qg();
        }
        bool trigLoaded = S.trig && S.trig->rowsLoaded;
        std::vector<TrigRow> trigRowsSaved;
        if (trigLoaded) trigRowsSaved = std::move(S.trig->rows);

        int qdrLoaded = S.qdrLoaded;
        QdrTab qdrtSaved = std::move(S.qdrt);
        auto qskipSaved = std::move(S.qskip);

        int qcLoaded = S.qc ? S.qc->loaded : 0;
        std::map<std::string, QcRow> qcTab;
        std::map<uint32_t, std::string> qcByH;
        if (qcLoaded > 0)
        {
            qcTab = std::move(S.qc->tab);
            qcByH = std::move(S.qc->byH);
        }

        int qbLoaded = S.qb ? S.qb->loaded : 0;
        std::map<std::string, QbNode> qbTab;
        std::map<uint32_t, std::string> qbByH;
        std::map<std::string, std::string> qbAns, qbLcN, qbLcA;
        std::map<uint32_t, std::string> qbAnsH;
        if (qbLoaded > 0)
        {
            qbTab = std::move(S.qb->tab);
            qbByH = std::move(S.qb->byH);
            qbAns = std::move(S.qb->ans);
            qbAnsH = std::move(S.qb->ansH);
            qbLcN = std::move(S.qb->lcN);
            qbLcA = std::move(S.qb->lcA);
        }

        S = State();
        g_qlogBase.reset();
        g_qdropKey.reset();
        g_cuApply = false;

        if (trigLoaded)
        {
            S.trig.emplace();
            S.trig->rowsLoaded = true;
            S.trig->rows = std::move(trigRowsSaved);
        }
        S.qdrLoaded = qdrLoaded;
        S.qdrt = std::move(qdrtSaved);
        S.qskip = std::move(qskipSaved);
        if (qcLoaded != 0)
        {
            S.qc.emplace();
            S.qc->loaded = qcLoaded;
            S.qc->tab = std::move(qcTab);
            S.qc->byH = std::move(qcByH);
        }
        if (qbLoaded != 0)
        {
            S.qb.emplace();
            S.qb->loaded = qbLoaded;
            S.qb->tab = std::move(qbTab);
            S.qb->byH = std::move(qbByH);
            S.qb->ans = std::move(qbAns);
            S.qb->ansH = std::move(qbAnsH);
            S.qb->lcN = std::move(qbLcN);
            S.qb->lcA = std::move(qbLcA);
        }
        if (E) log(std::string("quest.role to=") + (host() ? "host" : "client") + " reset=1");
    }

    void tick100()
    {
        tick100_rb();
        tick100_trig();
        tick100_qp();
        tick100_qi();
        tick100_qb();
    }

        void evStreamTick()
        {
            if (fl("qevstream", 0) != 1 || fl("qsync", 0) != 1) return;
            if (host())
            {
                qlogLoad();
                const uint64_t ep = static_cast<uint64_t>(std::max<long long>(1, rbGen() + 1));
                if (!S.evSynced || S.evHost.log.size() != S.qs.log.size() || S.evHost.epoch != ep)
                {
                    std::vector<std::string> items;
                    items.reserve(S.qs.log.size());
                    uint64_t kh = 0;
                    for (size_t i = 0; i < S.qs.log.size(); ++i)
                    {
                        items.push_back(S.qs.log[i].e);
                        if (!S.qs.log[i].live) kh = static_cast<uint64_t>(i + 1);
                    }
                    S.evHost.sync_from_log(items, ep);
                    S.evHost.set_save_kh(kh);
                    S.evSynced = true;
                }
                int NV = std::min(4, std::max(1, nv()));
                for (int v = 0; v < NV; ++v)
                {
                    std::string ea;
                    if (has_partv(v, "EA", ea)) S.evHost.on_ack(v, ea);
                }
                return;
            }
            if (!rbReadyI()) return;
            std::string evp;
            if (!E->part("EV", evp) || evp.empty()) return;
            uint64_t skh = 0;
            S.evCli.ingest(evp, skh);
            auto& ap = E->applied();
            S.evCli.drain([&](uint64_t /*seq*/, const std::string& ev, bool live) -> bool {
                if (ap[ev] > 0) return true;
                Applied r = questApplyEv(ev, live);
                if (r.ok && (r.r == 1 || r.r == -1))
                {
                    ap[ev] += 1;
                    return true;
                }
                return false;
            }, 8);
        }

        std::string evOutV(int v)
        {
            if (!host() || fl("qevstream", 0) != 1 || fl("qsync", 0) != 1) return "";
            if (v < 0 || v >= 4) return "";
            return S.evHost.emit(v);
        }

        std::string eaOut()
        {
            if (host() || fl("qevstream", 0) != 1 || fl("qsync", 0) != 1) return "";
            return S.evCli.ack();
        }

        void tick100_rb()
        {
            if (!E) return;
            guarded("rbTick", &S.b6err, "", [] { rbTick(); });
            guarded("evStreamTick", nullptr, "", [] { evStreamTick(); });
            guarded("rewardTick", &S.c22err, "", [] { rewardTick(); });
        }

    void tick100_trig()
    {
        if (!E) return;
        guarded("trigTick", nullptr, "", [] { trigTick(); });
        guarded("haTick", nullptr, "", [] { haTick(); });
    }

    void tick100_qp()
    {
        if (!E) return;
        guarded("qpTick", nullptr, "", [] { qpTick(); });
    }

    void tick100_qb()
    {
        if (!E) return;
        guarded("qbTick", nullptr, "", [] { qbTick(); });
    }

    int qb_fire(const std::string& node, const std::string& pin, bool fin, std::string& sub)
    {
        if (!E) return 0;
        int r = 0;
        guarded("qbFire", nullptr, "", [&] { r = qbFire(node, pin, fin, sub); });
        return r;
    }

    bool qb_answer(const std::string& phrase)
    {
        if (!E) return true;
        bool r = true;
        guarded("qbAnswer", nullptr, "", [&] { r = qbAnswer(phrase); });
        return r;
    }

    void qb_on_show(const std::string& phrase)
    {
        if (!E) return;
        guarded("qbOnShow", nullptr, "", [&] { qbOnShow(phrase); });
    }

    bool qb_on() { return E && qbOn(); }

    void tick100_qi()
    {
        if (!E) return;
        guarded("qiTick", nullptr, "", [] { qiTick(); });
        guarded("qdrTick", nullptr, "", [] { qdrTick(); });
    }

    void tick1000()
    {
        if (!E) return;
        S.beat += 1;
        if (S.beat % 5 == 0) guarded("questRollback", nullptr, "", [] { questRollback(); });
        guarded("qlogFlush", nullptr, "", [] { qlogFlush(); });
        guarded("qdTick", nullptr, "", [] { qdTick(); });
        guarded("qcTick", nullptr, "", [] { qcTick(); });
    }

    void console(std::string_view full)
    {
        if (!E) return;
        guarded("questCmd", nullptr, "", [&] { questCmd(full); });
    }

    void key_d_pressed()
    {
        if (!E) return;
        S.qdrKeyAt = now();
    }

    std::string out_qn() { return E ? trigOut() : std::string(); }
    std::string out_w() { return E ? rewardOut() : std::string(); }
    std::string out_j() { return E ? questOutJ() : std::string(); }
    std::string out_qd() { return E ? qdOut() : std::string(); }
    std::string out_qh() { return E ? haOut() : std::string(); }
    std::string out_s() { return E ? catchupOut() : std::string(); }
    std::string out_qd_v(int v) { return E ? qdOutV(v) : std::string(); }
    std::string out_s_v(int v) { return E ? catchupOutV(v) : std::string(); }
    std::string out_b() { return E ? rbOut() : std::string(); }
    std::string out_qi() { return E ? qiOut() : std::string(); }
    std::string out_qp() { return E ? qpOut() : std::string(); }
    std::string out_qf() { return E ? qcOut() : std::string(); }
    std::string out_qb() { return E ? qbOut() : std::string(); }
    std::string out_ev() { return E ? evOutV(0) : std::string(); }
    std::string out_ev_v(int v) { return E ? evOutV(v) : std::string(); }
    std::string out_ea() { return E ? eaOut() : std::string(); }

    bool qi_table_on() { return E && qiTab() != nullptr; }
    bool is_quest_item(std::string_view sid)
    {
        if (!E) return false;
        QiTab* T = qiTab();
        return T && T->S_idx.count(sid) > 0;
    }
    int qi_need(std::string_view sid)
    {
        if (!E) return 0;
        QiTab* T = qiTab();
        if (!T) return 0;
        auto it = T->S_idx.find(sid);
        return it == T->S_idx.end() ? 0 : it->second;
    }
    const std::vector<std::string>& qi_list()
    {
        static const std::vector<std::string> none;
        if (!E) return none;
        QiTab* T = qiTab();
        return T ? T->list : none;
    }
    const std::map<std::string, int>& qi_needs()
    {
        static const std::map<std::string, int> none;
        if (!E) return none;
        QiTab* T = qiTab();
        return T ? T->S : none;
    }

    bool qi_corpse(Id o, const std::string& id)
    {
        if (!E || fl("qitem", 0) != 1) return false;
        QiTab* T = qiTab();
        if (!T) return false;
        std::vector<std::pair<std::string, int>> got;
        for (auto& s : T->list)
        {
            int n = qiCount(o, s);
            if (n > 0) got.push_back({s, n});
        }
        if (got.empty()) return false;
        for (auto& g : got)
            log(F("quest.qitem act=corpse id=%s sid=%s n=%d %s", lf_q(id).c_str(), g.first.c_str(), g.second,
                  qiGive(g.first, g.second, "client_loot", false).c_str()));
        log("quest.qitem act=corpse_keep id=" + lf_q(id));
        return true;
    }

    bool qi_host_keep(const std::string& id, Id pw)
    {
        if (!E || fl("qitem", 0) != 1 || !host() || id.empty()) return false;
        QiTab* T = qiTab();
        if (!T) return false;
        Qi& Q = S.qi;
        auto k = Q.keep.find(id);
        if (k != Q.keep.end()) return k->second;
        std::optional<std::string> keep;
        for (size_t at = id.find('@'); at != std::string::npos && !keep; at = id.find('@', at + 1))
        {
            auto p = split_keep(std::string_view(id).substr(at + 1), ',');
            if (p.size() != 3) continue;
            bool good = true;
            for (auto& s : p)
            {
                if (s.empty()) good = false;
                for (char c : s)
                    if (!ldigit(c) && c != '-' && c != '.') good = false;
            }
            if (!good) continue;
            double a, b, c;
            if (!tonum(p[0], a) || !tonum(p[1], b) || !tonum(p[2], c)) break;
            double x = a * 10, y = b * 10, z = c * 10, r = fl("qir", 400), r2 = r * r;
            for (auto& ps : T->pos)
                if ((ps.x - x) * (ps.x - x) + (ps.y - y) * (ps.y - y) + (ps.z - z) * (ps.z - z) <= r2)
                {
                    keep = ps.guid + " " + ps.sids;
                    break;
                }
            break;
        }
        if (!keep && starts(id, "BP_AI_Human_C"))
        {
            Id o = pw ? E->interacted(pw) : 0;
            if (o)
                for (auto& s : T->list)
                    if (qiCount(o, s) > 0)
                    {
                        keep = "corpse:" + s;
                        break;
                    }
        }
        Q.keep[id] = keep.has_value();
        if (keep) log("quest.qitem act=host_keep id=" + lf_q(id) + " match=" + lf_q(*keep));
        return Q.keep[id];
    }

    void qi_reset()
    {
        Qi& Q = S.qi;
        Q.based = false;
        Q.bn = 0;
        Q.sent.clear();
        Q.pend.clear();
        Q.hold.clear();
        Q.re.clear();
    }

    Applied quest_apply(const std::string& kind, const std::optional<std::string>& a, const std::optional<std::string>& b, const std::optional<std::string>& c,
                        const std::optional<std::string>& sid, bool live)
    {
        if (!E) return Applied{false, -1, std::nullopt, "no_env"};
        try
        {
            return questApplyI(kind, a, b, c, sid, live);
        }
        catch (const std::exception& x)
        {
            return Applied{false, -1, std::nullopt, x.what()};
        }
    }
    Applied quest_apply_ev(const std::string& ev, bool live)
    {
        if (!E) return Applied{false, -1, std::nullopt, "no_env"};
        g_cuApply = true;
        Applied r;
        try { r = questApplyEv(ev, live); }
        catch (...)
        {
            g_cuApply = false;
            throw;
        }
        g_cuApply = false;
        return r;
    }
    void rb_done(const std::string& why)
    {
        if (E) rbDoneI(why);
    }
    bool rb_ready() { return E ? rbReadyI() : true; }
    void rb_bump(const std::string& why)
    {
        if (E) rbBumpI(why);
    }
    void camp_rotate(const std::string& why)
    {
        if (E) campRotateI(why);
    }
    std::string camp_id()
    {
        if (!E || !host()) return std::string();
        return campId();
    }
    std::size_t host_log_size()
    {
        if (!E) return 0;
        qlogLoad();
        return S.qs.log.size();
    }
    std::optional<int64_t> host_gen()
    {
        if (!S.qs.gen) return std::nullopt;
        return static_cast<int64_t>(*S.qs.gen);
    }
    void quest_finished(const std::string& quest)
    {
        if (E) questFinishedI(quest);
    }
    bool qp_skip(const std::string& sid) { return E ? qpSkipI(sid) : false; }

    std::string status()
    {
        std::string s = F("quest: seq=%lld got=%d sent=%d log=%d qi.seq=%lld qi.out=%d", S.qs.seq, S.qs.got, S.qs.sent, static_cast<int>(S.qs.log.size()), S.qi.seq,
                          static_cast<int>(S.qi.out.size()));
        if (S.trig) s += F(" trig.qn=%lld out=%d", S.trig->qn, static_cast<int>(S.trig->out.size()));
        if (S.qd) s += F(" qdiv rn=%lld rep=%d roll=%d", S.qd->rn, S.qd->nrep, S.qd->nroll);
        if (S.qp) s += F(" qpick sent=%d ran=%d dup=%d div=%d skip=%d", S.qp->nsent, S.qp->ran, S.qp->dup, S.qp->div, S.qp->skip);
        if (S.qc) s += F(" qcatch ok=%d miss=%d defer=%d own=%d%s%s", S.qc->nok, S.qc->nmiss, S.qc->ndefer, static_cast<int>(S.qc->own.size()),
                         S.qc->nadd || S.qc->nitem ? F(" add=%d item=%d", S.qc->nadd, S.qc->nitem).c_str() : "", S.qc->cur ? (" cur=" + S.qc->cur->sid).c_str() : "");
        if (S.qb && S.qb->loaded > 0)
            s += F(" qbranch nos=%d respostas=%d rec=%d ok=%d sub=%d hold=%d force=%d rel=%d ref=%d mir=%d err=%d defer=%d dup=%d held=%d", static_cast<int>(S.qb->tab.size()), static_cast<int>(S.qb->ans.size()), S.qb->nrec, S.qb->nok, S.qb->nsub, S.qb->nhold, S.qb->nforce,
                   S.qb->nrel, S.qb->nref, S.qb->nmir, S.qb->nerr, S.qb->ndefer, S.qb->ndup, static_cast<int>(S.qb->held.size()));
#ifndef S2M_QUEST_STANDALONE
        if (S.qs.cuEmit || S.qs.cuSkip)
            s += F(" s_tx=%d/%d", S.qs.cuEmit, S.qs.cuEmit + S.qs.cuSkip);
        if (S.qb && S.qb->loaded > 0 && (S.qb->txEmit || S.qb->txSkip || S.qb->ffTotal || S.qb->ncoal || S.qb->ntxPulse || S.qb->nrxLatch))
            s += F(" qb_tx=%d/%d ff=%d coal=%d tx_pulse=%d rx_latch=%d", S.qb->txEmit, S.qb->txEmit + S.qb->txSkip, S.qb->ffTotal, S.qb->ncoal, S.qb->ntxPulse, S.qb->nrxLatch);
#endif
        return s;
    }

    SceneBridge& scene_bridge() { return g_sb; }
    void set_io_urgent(void (*fn)(const char*)) { g_io_urgent = fn; }
    void qbOnRx(std::string_view val)
    {
        if (!E || host() || fl("qbranch", 1) != 1 || val.empty()) return;
        Qb& B = qbSt();
        B.rxBuf.assign(val.data(), val.size());
        B.hasRx = true;
        B.nrxLatch += 1;
    }
}
